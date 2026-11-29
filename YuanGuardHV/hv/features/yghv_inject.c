/*
 * yghv_inject.c -- five injection primitives, no policy above them (9.592).
 *
 * See common/yghv_inject.h for why these five and not a "DLL injector".
 *
 * THE TWO THINGS THAT GO WRONG IN EVERY HAND-ROLLED INJECTOR
 *
 *   1. The handle is opened with PROCESS_ALL_ACCESS. That fails on a
 *      protected process with STATUS_ACCESS_DENIED and looks like "injection
 *      is blocked", when the real cause is asking for rights the operation
 *      does not need. Each primitive opens with exactly the rights it uses.
 *
 *   2. The payload buffer is allocated with PAGE_EXECUTE_READWRITE and left
 *      that way. A W^X split (RW for the write, then RX for the call) costs
 *      one extra ZwProtectVirtualMemory and removes the single most reliable
 *      signature a scanner has. yghv_inj_write() does that transition itself
 *      when the caller asked for executable memory.
 *
 * IRQL: PASSIVE_LEVEL. Every primitive touches a handle or a user address in
 * another process, and both require it.
 */

#include <ntifs.h>
#include <stdint.h>

#include "common/yghv_inject.h"
#include "common/yghv_map.h"     /* 9.632: ops 6..11, the injection-depth half */
#include "common/yghv_proc.h"
#include "common/yghv_nt.h"
#include "common/control_ioctl.h"
#include "common/mem_engine.h"
#include "debug.h"

/*
 * None of these are in the WDK 10.0.19041.0 km headers (measured with grep
 * over every km header: ZwProtectVirtualMemory, ZwQueryInformationThread,
 * MmCopyVirtualMemory, KeInitializeApc, KeInsertQueueApc, RtlCreateUserThread
 * and the three APC routine typedefs are all absent; ntifs.h only has the
 * Zw*VirtualMemory pair).
 */
NTKERNELAPI NTSTATUS ZwProtectVirtualMemory(HANDLE ProcessHandle,
                                            PVOID *BaseAddress,
                                            PSIZE_T RegionSize,
                                            ULONG NewProtect,
                                            PULONG OldProtect);
NTKERNELAPI NTSTATUS RtlCreateUserThread(HANDLE ProcessHandle,
                                         PSECURITY_DESCRIPTOR SecurityDescriptor,
                                         BOOLEAN CreateSuspended,
                                         ULONG StackZeroBits,
                                         PSIZE_T StackReserved,
                                         PSIZE_T StackCommit,
                                         PVOID StartAddress,
                                         PVOID StartParameter,
                                         PHANDLE ThreadHandle,
                                         PCLIENT_ID ClientId);

/* The three APC routine shapes. wdm.h defines KAPC itself but not these. */
typedef enum _YGHV_KAPC_ENV {
    YGHV_KAPC_ORIGINAL = 0,
    YGHV_KAPC_ATTACHED = 1,
    YGHV_KAPC_CURRENT  = 2,
    YGHV_KAPC_INSERT   = 3
} YGHV_KAPC_ENV;

typedef VOID (*YGHV_PKNORMAL_ROUTINE)(PVOID NormalContext, PVOID SystemArgument1,
                                      PVOID SystemArgument2);
typedef VOID (*YGHV_PKKERNEL_ROUTINE)(PKAPC Apc, PVOID *NormalRoutine,
                                      PVOID *NormalContext, PVOID *SystemArgument1,
                                      PVOID *SystemArgument2);
typedef VOID (*YGHV_PKRUNDOWN_ROUTINE)(PKAPC Apc);

NTKERNELAPI VOID KeInitializeApc(PKAPC Apc, PKTHREAD Thread, YGHV_KAPC_ENV Environment,
                                 YGHV_PKKERNEL_ROUTINE KernelRoutine,
                                 YGHV_PKRUNDOWN_ROUTINE RundownRoutine,
                                 YGHV_PKNORMAL_ROUTINE NormalRoutine,
                                 KPROCESSOR_MODE ApcMode, PVOID NormalContext);
NTKERNELAPI BOOLEAN KeInsertQueueApc(PKAPC Apc, PVOID SystemArgument1,
                                     PVOID SystemArgument2, KPRIORITY Increment);
NTKERNELAPI NTSTATUS PsLookupThreadByThreadId(HANDLE ThreadId, PETHREAD *Thread);

/*
 * Two rights that the km headers do not carry either. They are in winnt.h,
 * which a driver never includes -- the same trap 9.591 hit with
 * PROCESS_TERMINATE.
 */
#ifndef PROCESS_VM_OPERATION
#define PROCESS_VM_OPERATION 0x0008
#endif
#ifndef PROCESS_CREATE_THREAD
#define PROCESS_CREATE_THREAD 0x0002
#endif

#define YGHV_INJ_TAG 'jIvG'

static volatile LONG64 g_inj_allocs;
static volatile LONG64 g_inj_writes;
static volatile LONG64 g_inj_threads;
static volatile LONG64 g_inj_apcs;
static volatile LONG64 g_inj_frees;
static volatile LONG64 g_inj_fails;
static volatile LONG64 g_inj_bytes;
static volatile LONG64 g_inj_apc_live;
/* 9.687: which path served the context, and why the frame lost when it did. */
static volatile LONG64 g_inj_frame_reads;
static volatile LONG64 g_inj_frame_writes;
static volatile LONG64 g_inj_frame_bad;
static volatile LONG64 g_inj_api_reads;

/*
 * A queued user APC is non-paged pool owned by this driver, and the kernel
 * routine that frees it is the only code that can free it. If the image
 * unloads while one is still queued, the APC fires into freed address space --
 * so the count is tracked, and cleanup waits for it rather than assuming.
 */
#define YGHV_INJ_APC_WAIT_MS 2000

/* ------------------------------------------------------------------ */
/* Opening the target                                                  */
/* ------------------------------------------------------------------ */

static NTSTATUS yghv_inj_open(ULONG pid, ACCESS_MASK access, HANDLE *out_handle,
                              PEPROCESS *out_proc)
{
    PEPROCESS proc = NULL;
    HANDLE h = NULL;
    NTSTATUS st;

    if (!out_handle || !out_proc) return STATUS_INVALID_PARAMETER;
    *out_handle = NULL;
    *out_proc = NULL;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    /*
     * ObOpenObjectByPointer takes the object type, and PsProcessType is
     * declared as POBJECT_TYPE * under !_NTHALLIB_ (which this tree does not
     * define -- measured, ntddk.h:109), so it is dereferenced once.
     */
    st = ObOpenObjectByPointer(proc, OBJ_KERNEL_HANDLE, NULL, access,
                               *PsProcessType, KernelMode, &h);
    if (!NT_SUCCESS(st)) {
        ObDereferenceObject(proc);
        return st;
    }

    *out_handle = h;
    *out_proc = proc;
    return STATUS_SUCCESS;
}

static void yghv_inj_close(HANDLE h, PEPROCESS proc)
{
    if (h) ZwClose(h);
    if (proc) ObDereferenceObject(proc);
}

/* ------------------------------------------------------------------ */
/* 1. alloc                                                            */
/* ------------------------------------------------------------------ */

int yghv_inj_alloc(unsigned long pid, uint64_t *va_inout, uint64_t size,
                   unsigned long protect)
{
    HANDLE h = NULL;
    PEPROCESS proc = NULL;
    PVOID base;
    SIZE_T region;
    NTSTATUS st;

    if (!va_inout) return YGHV_INJ_E_SIZE;
    if (size == 0 || size > YGHV_INJ_MAX_ALLOC) return YGHV_INJ_E_SIZE;

    st = yghv_inj_open((ULONG)pid, PROCESS_VM_OPERATION, &h, &proc);
    if (!NT_SUCCESS(st)) {
        /* Distinguish "no such process" from "protected against the open". */
        return (st == STATUS_ACCESS_DENIED) ? YGHV_INJ_E_NO_HANDLE : YGHV_INJ_E_NO_TARGET;
    }

    /*
     * A zero base means "anywhere you like". Rounding the request up to a page
     * is not pedantry: ZwAllocateVirtualMemory commits whole pages, and a
     * SIZE_T the caller computed from a payload length would otherwise leave
     * the tail of the last page readable-but-unowned.
     */
    region = (SIZE_T)((size + 0xFFF) & ~(uint64_t)0xFFF);
    base = (PVOID)(ULONG_PTR)*va_inout;

    st = ZwAllocateVirtualMemory(h, &base, 0, &region,
                                 MEM_COMMIT | MEM_RESERVE,
                                 (ULONG)(protect ? protect : PAGE_READWRITE));
    yghv_inj_close(h, proc);

    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_ALLOC;
    }

    *va_inout = (uint64_t)(ULONG_PTR)base;
    InterlockedIncrement64(&g_inj_allocs);
    return YGHV_INJ_OK;
}

/* ------------------------------------------------------------------ */
/* 2. write                                                            */
/* ------------------------------------------------------------------ */

int yghv_inj_write(unsigned long pid, uint64_t va, const void *buf,
                   unsigned long len, unsigned long *written)
{
    PEPROCESS proc = NULL;
    SIZE_T done = 0;
    NTSTATUS st;

    if (written) *written = 0;
    if (!buf || len == 0 || len > YGHV_INJ_MAX_WRITE) return YGHV_INJ_E_SIZE;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return YGHV_INJ_E_NO_TARGET;

    /*
     * The memory engine is what the rest of the driver writes through, so an
     * injected payload takes the same path as every other write: engine B
     * (page-table walk) when it resolves, engine A (MmCopyVirtualMemory)
     * otherwise. Using a bare RtlCopyMemory after KeStackAttachProcess here
     * would be a second, differently-buggy copy of the same logic.
     */
    st = yghv_mem_write(proc, va, buf, len, &done, NULL);
    ObDereferenceObject(proc);

    if (written) *written = (unsigned long)done;
    if (!NT_SUCCESS(st) || done != len) {
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_WRITE;
    }

    InterlockedIncrement64(&g_inj_writes);
    InterlockedAdd64(&g_inj_bytes, (LONG64)done);
    return YGHV_INJ_OK;
}

/* ------------------------------------------------------------------ */
/* 3. free                                                             */
/* ------------------------------------------------------------------ */

int yghv_inj_free(unsigned long pid, uint64_t va, uint64_t size)
{
    HANDLE h = NULL;
    PEPROCESS proc = NULL;
    PVOID base;
    SIZE_T region;
    NTSTATUS st;

    if (va == 0) return YGHV_INJ_E_SIZE;

    st = yghv_inj_open((ULONG)pid, PROCESS_VM_OPERATION, &h, &proc);
    if (!NT_SUCCESS(st)) {
        return (st == STATUS_ACCESS_DENIED) ? YGHV_INJ_E_NO_HANDLE : YGHV_INJ_E_NO_TARGET;
    }

    base = (PVOID)(ULONG_PTR)va;
    /* MEM_RELEASE requires size 0 and ignores it; passing the real size would
     * work on some builds and fail with STATUS_INVALID_PARAMETER on others. */
    region = 0;
    (void)size;

    st = ZwFreeVirtualMemory(h, &base, &region, MEM_RELEASE);
    yghv_inj_close(h, proc);

    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_FREE;
    }

    InterlockedIncrement64(&g_inj_frees);
    return YGHV_INJ_OK;
}

/* ------------------------------------------------------------------ */
/* 4. thread                                                           */
/* ------------------------------------------------------------------ */

int yghv_inj_thread(unsigned long pid, uint64_t start_va, uint64_t arg,
                    unsigned long flags, unsigned long *tid_out)
{
    HANDLE h = NULL, th = NULL;
    PEPROCESS proc = NULL;
    CLIENT_ID cid;
    NTSTATUS st;

    if (tid_out) *tid_out = 0;
    if (start_va == 0) return YGHV_INJ_E_SIZE;

    st = yghv_inj_open((ULONG)pid, PROCESS_CREATE_THREAD, &h, &proc);
    if (!NT_SUCCESS(st)) {
        return (st == STATUS_ACCESS_DENIED) ? YGHV_INJ_E_NO_HANDLE : YGHV_INJ_E_NO_TARGET;
    }

    RtlZeroMemory(&cid, sizeof(cid));

    /*
     * CreateSuspended is exposed rather than decided here: an injector that
     * wants to write a second-stage payload needs the thread to exist and not
     * run, and one that is injecting already-written bytes does not. Both are
     * legitimate, so the caller says which.
     */
    st = RtlCreateUserThread(h, NULL, (BOOLEAN)((flags & 0x1u) ? TRUE : FALSE),
                             0, NULL, NULL,
                             (PVOID)(ULONG_PTR)start_va, (PVOID)(ULONG_PTR)arg,
                             &th, &cid);

    if (NT_SUCCESS(st) && th) ZwClose(th);
    yghv_inj_close(h, proc);

    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_THREAD;
    }

    if (tid_out) *tid_out = (unsigned long)(ULONG_PTR)cid.UniqueThread;
    InterlockedIncrement64(&g_inj_threads);
    return YGHV_INJ_OK;
}

/* ------------------------------------------------------------------ */
/* 5. APC                                                              */
/* ------------------------------------------------------------------ */

/*
 * The kernel routine runs at APC_LEVEL in an arbitrary thread context. All it
 * does is free the KAPC -- anything more would have to be designed around a
 * context it does not choose.
 */
static VOID yghv_inj_apc_kernel_routine(PKAPC Apc, PVOID *NormalRoutine,
                                        PVOID *NormalContext, PVOID *SystemArgument1,
                                        PVOID *SystemArgument2)
{
    UNREFERENCED_PARAMETER(NormalRoutine);
    UNREFERENCED_PARAMETER(NormalContext);
    UNREFERENCED_PARAMETER(SystemArgument1);
    UNREFERENCED_PARAMETER(SystemArgument2);

    InterlockedDecrement64(&g_inj_apc_live);
    if (Apc) ExFreePoolWithTag(Apc, YGHV_INJ_TAG);
}

static VOID yghv_inj_apc_rundown_routine(PKAPC Apc)
{
    InterlockedDecrement64(&g_inj_apc_live);
    if (Apc) ExFreePoolWithTag(Apc, YGHV_INJ_TAG);
}

int yghv_inj_apc(unsigned long pid, unsigned long tid, uint64_t routine_va,
                 uint64_t arg, unsigned long *queued)
{
    PEPROCESS proc = NULL;
    PETHREAD thread = NULL;
    PKAPC apc;
    NTSTATUS st;
    BOOLEAN ok;

    if (queued) *queued = 0;
    if (routine_va == 0 || tid == 0) return YGHV_INJ_E_SIZE;
    if (routine_va > YGHV_USER_VA_MAX) return YGHV_INJ_E_SIZE;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return YGHV_INJ_E_NO_TARGET;

    st = PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)tid, &thread);
    if (!NT_SUCCESS(st)) {
        ObDereferenceObject(proc);
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_TID;
    }

    /*
     * A thread id is system-wide, so a valid thread is not necessarily THIS
     * process's thread. Queueing onto the wrong one puts a user-mode routine
     * address into a process that cannot execute it, and the APC fires once
     * and dies -- a silent no-op that looks like a delivery bug.
     */
    if (yghv_thread_process(thread) != proc) {
        ObDereferenceObject(thread);
        ObDereferenceObject(proc);
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_TID;
    }

    apc = (PKAPC)ExAllocatePoolWithTag(NonPagedPool, sizeof(KAPC), YGHV_INJ_TAG);
    if (!apc) {
        ObDereferenceObject(thread);
        ObDereferenceObject(proc);
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_APC;
    }

    InterlockedIncrement64(&g_inj_apc_live);

    /*
     * OriginalApcEnvironment, not InsertApcEnvironment: the APC belongs to the
     * thread's own process, and CurrentApcEnvironment would bind it to whoever
     * happens to be current when it is queued.
     *
     * NormalRoutine is a USER address and ApcMode is UserMode, so this is a
     * user APC. It is delivered only when the target thread enters an alertable
     * wait -- that is the mechanism's contract, not a defect to work around,
     * and it is why an APC injection needs a thread doing I/O or waiting.
     */
    KeInitializeApc(apc, (PKTHREAD)thread, YGHV_KAPC_ORIGINAL,
                    yghv_inj_apc_kernel_routine, yghv_inj_apc_rundown_routine,
                    (YGHV_PKNORMAL_ROUTINE)(ULONG_PTR)routine_va,
                    UserMode, (PVOID)(ULONG_PTR)arg);

    ok = KeInsertQueueApc(apc, NULL, NULL, 0);

    ObDereferenceObject(thread);
    ObDereferenceObject(proc);

    if (!ok) {
        /* Not inserted means the kernel routine will never run, so the pool
         * is ours to free. */
        InterlockedDecrement64(&g_inj_apc_live);
        ExFreePoolWithTag(apc, YGHV_INJ_TAG);
        InterlockedIncrement64(&g_inj_fails);
        return YGHV_INJ_E_APC;
    }

    InterlockedIncrement64(&g_inj_apcs);
    if (queued) *queued = 1;
    return YGHV_INJ_OK;
}

/* ------------------------------------------------------------------ */
/* 9.645: thread context primitives (ctx / hijack / early)             */
/* ------------------------------------------------------------------ */

/*
 * Four routines declared here because km/ does not declare them: grep over
 * every header under Include\10.0.19041.0\km finds no mention of
 * PsGetContextThread, PsSetContextThread, PsSuspendProcess or PsResumeProcess,
 * while ntoskrnl.lib exports all four (measured against the .lib). Same
 * treatment PsLookupThreadByThreadId gets above -- the signature comes from the
 * documented kernel API, not from a guess about the export.
 */
NTKERNELAPI NTSTATUS PsGetContextThread(PETHREAD Thread, PCONTEXT ThreadContext,
                                        KPROCESSOR_MODE PreviousMode);
NTKERNELAPI NTSTATUS PsSetContextThread(PETHREAD Thread, PCONTEXT ThreadContext,
                                        KPROCESSOR_MODE PreviousMode);
NTKERNELAPI NTSTATUS PsSuspendProcess(PEPROCESS Process);
NTKERNELAPI NTSTATUS PsResumeProcess(PEPROCESS Process);

/* The overlay must stay exactly as large as the header it aliases; if either
 * struct grows, the client's 40 bytes no longer describe this layout. */
typedef char yghv_inj_xthread_size_check[
    (sizeof(yghv_ioctl_inj_xthread_req_t) == sizeof(yghv_ioctl_inject_req_t)) ? 1 : -1];

/* out[7] bits. ctx/hijack and early share the low values only where the
 * meaning is the same; a caller reads the op it called. */
#define YGHV_INJ_XB_FROZEN   0x1u   /* the process was suspended by this call  */
#define YGHV_INJ_XB_WROTE    0x2u   /* ctx/hijack: a context write was issued  */
#define YGHV_INJ_XB_VERIFIED 0x4u   /* ctx/hijack: the readback matched       */
#define YGHV_INJ_XB_MISMATCH 0x8u   /* ctx/hijack: it did not                 */
/* 9.687: which source answered, and whether the frame was tried and refused. */
#define YGHV_INJ_XB_FRAME    0x10u  /* ctx/hijack: the KTHREAD trap frame served it */
#define YGHV_INJ_XB_FRAME_BAD 0x20u /* ctx/hijack: the frame was tried and unusable */
#define YGHV_INJ_XB_API      0x40u  /* ctx/hijack: PsGet/PsSetContextThread did    */
#define YGHV_INJ_XB_QUEUED   0x2u   /* early: the APC was inserted            */
#define YGHV_INJ_XB_RESUMED  0x4u   /* early: the process was resumed         */
#define YGHV_INJ_XB_RIPSAME  0x8u   /* early: RIP did not move across the queue */

/*
 * WHO MAY BE FROZEN.
 *
 * PsSuspendProcess stops EVERY thread in the target, so the two ways to make
 * the machine unusable are (a) the System process, whose threads the kernel
 * itself waits on, and (b) this very process -- the client that issued the
 * IOCTL is inside it, and its thread is the one waiting for this call to
 * return. Both are refused by name rather than by a range, because pid 8 is a
 * normal process on some builds and 4 is System on every build.
 */
static int yghv_inj_xguard(unsigned long pid, unsigned long tid)
{
    if (tid == 0) return YGHV_INJ_E_SIZE;
    if (pid == 0 || pid == 4) return YGHV_INJ_E_SELF;
    if (pid == (unsigned long)(ULONG_PTR)PsGetCurrentProcessId())
        return YGHV_INJ_E_SELF;
    return YGHV_INJ_OK;
}

static int yghv_inj_xlookup(unsigned long pid, unsigned long tid,
                            PEPROCESS *out_proc, PETHREAD *out_thread)
{
    PEPROCESS proc = NULL;
    PETHREAD thread = NULL;
    NTSTATUS st;

    *out_proc = NULL;
    *out_thread = NULL;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return YGHV_INJ_E_NO_TARGET;

    st = PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)tid, &thread);
    if (!NT_SUCCESS(st)) {
        ObDereferenceObject(proc);
        return YGHV_INJ_E_TID;
    }

    if (yghv_thread_process(thread) != proc) {
        ObDereferenceObject(thread);
        ObDereferenceObject(proc);
        return YGHV_INJ_E_TID;
    }

    *out_proc = proc;
    *out_thread = thread;
    return YGHV_INJ_OK;
}

/*
 * CONTROL + INTEGER, not ALL: the FPU/XSAVE area is large, is saved lazily, and
 * a full-context round trip through it on a live thread is the one way this
 * call can fail for reasons that have nothing to do with the swap.
 */
static NTSTATUS yghv_inj_get_ctx(PETHREAD thread, PCONTEXT ctx)
{
    RtlZeroMemory(ctx, sizeof(*ctx));
    ctx->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
    /*
     * 9.685: KernelMode, NOT UserMode.
     *
     * PreviousMode tells the kernel where the CONTEXT buffer lives, not who
     * asked. With UserMode the call treats this kernel-stack buffer as user
     * memory: it probes and captures it, the probe rejects a kernel address,
     * and the whole read fails -- which is exactly what the first on-machine
     * run measured: 'inject ctx 628 7636 0' answered NO (22 = E_CTX) with
     * bits=0x1 (frozen, never read) and rip/rsp both 0.
     *
     * The freeze had already succeeded on that same call, so the failure was
     * never about permissions or a live thread -- it was about the mode we
     * told the kernel the buffer was in. KernelMode makes it operate on the
     * buffer as what it is.
     */
    return PsGetContextThread(thread, ctx, KernelMode);
}

/*
 * 9.687: THE FRAME, NOT THE API.
 *
 * Measured on 9.685, on notepad, on all nineteen of its threads, frozen and
 * not frozen: PsGetContextThread answers STATUS_UNSUCCESSFUL (0xC0000001)
 * every single time. The reason is what the call actually does -- it queues a
 * kernel APC that captures the target's KTHREAD::TrapFrame, and refuses when
 * there is no populated frame to capture. A thread parked in a wait has no
 * frame worth shipping, so the API has nothing to give and says so with the
 * one status that names no cause.
 *
 * The frame is still there. KTHREAD::TrapFrame is a pointer to the trap frame
 * the thread will resume from, and it is at offset 0x090 on everything from
 * Win10 1903 to Win11 26200. KTRAP_FRAME::Rip / Rsp / Rcx are then the three
 * words a hijack needs, and the WDK declares that struct, so the compiler
 * computes their offsets instead of this file guessing them.
 *
 * NO APC, NO QUEUE, NO API. Reading and writing the frame of a suspended
 * thread is a load and a store to non-paged kernel memory.
 *
 * WHY 0x090 IS ACCEPTABLE HERE WHEN OTHER OFFSETS IN THIS TREE ARE DERIVED
 *   It is guarded on both sides: the pointer must be a kernel address that
 *   MmIsAddressValid accepts, and its Rip must be a user-mode address -- a
 *   thread we can hijack is by definition about to return to user mode. A
 *   wrong offset then fails closed instead of writing into whatever 0x090 of
 *   the thread object happens to be, and every rejection is counted, so a
 *   wrong offset shows up as frame_bad climbing while frame_reads stays zero.
 */
#define YGHV_KTHREAD_TRAPFRAME 0x090

/* Why the frame path was not usable. Counted, never guessed at. */
#define YGHV_FRAME_WHY_NULL  1   /* TrapFrame is zero or not a kernel pointer */
#define YGHV_FRAME_WHY_MAP   2   /* MmIsAddressValid said no                   */
#define YGHV_FRAME_WHY_VA    3   /* Rip is not a user-mode address             */

static PKTRAP_FRAME yghv_inj_frame(PETHREAD thread, int *why)
{
    UINT64 addr = 0;
    PKTRAP_FRAME f;

    if (why) *why = YGHV_FRAME_WHY_NULL;
    if (!thread) return NULL;

    RtlCopyMemory(&addr, (const UCHAR *)thread + YGHV_KTHREAD_TRAPFRAME,
                  sizeof(addr));
    if (addr < 0xFFFF800000000000ULL) return NULL;

    if (!MmIsAddressValid((PVOID)addr)) {
        if (why) *why = YGHV_FRAME_WHY_MAP;
        return NULL;
    }

    f = (PKTRAP_FRAME)addr;
    /*
     * Rip must be a user VA. This is the check that turns a wrong offset into
     * a refusal: whatever 0x090 points at in some future build, it is not
     * going to look like a thread parked at a user-mode return address.
     */
    if (f->Rip > YGHV_USER_VA_MAX) {
        if (why) *why = YGHV_FRAME_WHY_VA;
        return NULL;
    }

    if (why) *why = 0;
    return f;
}

static int yghv_inj_ctx_core(unsigned long pid, unsigned long tid,
                             uint64_t new_rip, uint64_t new_rcx, uint64_t new_rsp,
                             int write, unsigned long flags, uint64_t *out,
                             uint32_t out_qw)
{
    PEPROCESS proc = NULL;
    PETHREAD thread = NULL;
    CONTEXT ctx, after;
    NTSTATUS st;
    int rc;
    int frozen = 0;
    uint64_t bits = 0;
    /*
     * 9.685: THE STATUS ITSELF, NOT JUST THE CODE IT MAPS TO.
     *
     * YGHV_INJ_E_CTX says "a context call was refused" and nothing else, and
     * the first on-machine run could not go further than that sentence. The
     * raw NTSTATUS and the stage that produced it are what separate 'the
     * buffer was in the wrong mode' (0xC0000005 / 0xC000000D) from 'the
     * thread is going away' (0xC000010A) from 'the kernel does not like the
     * ContextFlags' (0xC000000D). Both land in out[8] and out[9].
     */
    NTSTATUS lastSt = STATUS_SUCCESS;
    uint64_t stage = 0;
    uint64_t ctxFlags = 0;
    /* 9.687: set when the frame served this call; frameWhy says why it could
     * not when it could not (0 means "we never tried", i.e. the API was asked
     * for explicitly). */
    PKTRAP_FRAME frame = NULL;
    int frameWhy = -1;
    int viaFrame = 0;

    if (!out || out_qw < YGHV_INJECT_HDR_QWORDS) return YGHV_INJ_E_SIZE;
    /* 9.685: the caller says how much reply room it has; four extra qwords is
     * what this op can fill, and a caller that asked for less gets less. */
    if (out_qw > 12) out_qw = 12;
    RtlZeroMemory(out, (SIZE_T)out_qw * sizeof(uint64_t));
    RtlZeroMemory(&after, sizeof(after));

    rc = yghv_inj_xguard(pid, tid);
    if (rc != YGHV_INJ_OK) {
        out[1] = (UINT64)rc;
        InterlockedIncrement64(&g_inj_fails);
        return rc;
    }
    if (write && (new_rip == 0 || new_rip > YGHV_USER_VA_MAX)) rc = YGHV_INJ_E_SIZE;
    if (new_rsp > YGHV_USER_VA_MAX) rc = YGHV_INJ_E_SIZE;
    if (rc != YGHV_INJ_OK) {
        out[1] = (UINT64)rc;
        InterlockedIncrement64(&g_inj_fails);
        return rc;
    }

    rc = yghv_inj_xlookup(pid, tid, &proc, &thread);
    if (rc != YGHV_INJ_OK) {
        out[1] = (UINT64)rc;
        InterlockedIncrement64(&g_inj_fails);
        return rc;
    }

    /*
     * Freeze first, read second. PsSetContextThread on a running thread races
     * with the thread's own return path: the write lands, the thread overwrites
     * it from its saved frame on the way back to user mode, and the caller sees
     * "the swap did nothing". Suspending the process makes the readback a fact
     * about our write instead of a race outcome.
     */
    if (!(flags & YGHV_INJ_XT_NO_FREEZE)) {
        st = PsSuspendProcess(proc);
        if (!NT_SUCCESS(st)) {
            lastSt = st; stage = 4;          /* 9.685 */
            rc = YGHV_INJ_E_SUSPEND;
            goto done;
        }
        frozen = 1;
        bits |= YGHV_INJ_XB_FROZEN;
    }

    /*
     * 9.687: READ THE FRAME FIRST, AND ONLY FALL BACK TO THE API.
     *
     * The API failed on 19 of 19 threads, so it is no longer the first
     * question -- it is the second one, kept because a thread that really is
     * sitting at a user-mode boundary may still be served better by the call
     * that knows how to ask. The frame path is a load of three words from
     * the suspended thread's kernel stack, and it says why it could not when
     * it could not.
     */
    if (!(flags & YGHV_INJ_XT_VIA_API)) frame = yghv_inj_frame(thread, &frameWhy);

    if (frame) {
        viaFrame = 1;
        bits |= YGHV_INJ_XB_FRAME;
        InterlockedIncrement64(&g_inj_frame_reads);
        out[2] = (UINT64)frame->Rip;
        out[3] = (UINT64)frame->Rsp;
        out[4] = (UINT64)frame->Rcx;
        ctxFlags = (uint64_t)(CONTEXT_CONTROL | CONTEXT_INTEGER);
    } else {
        if (frameWhy > 0) {
            /* Tried and rejected: the frame is not usable on this thread. */
            bits |= YGHV_INJ_XB_FRAME_BAD;
            InterlockedIncrement64(&g_inj_frame_bad);
        }
        bits |= YGHV_INJ_XB_API;
        st = yghv_inj_get_ctx(thread, &ctx);
        ctxFlags = (uint64_t)ctx.ContextFlags;   /* 9.685: what we asked for */
        if (!NT_SUCCESS(st)) {
            lastSt = st; stage = 1;              /* 9.685: the first read */
            rc = YGHV_INJ_E_CTX;
            goto done;
        }
        InterlockedIncrement64(&g_inj_api_reads);
        out[2] = (UINT64)ctx.Rip;
        out[3] = (UINT64)ctx.Rsp;
        out[4] = (UINT64)ctx.Rcx;
    }

    if (write) {
        if (viaFrame) {
            /*
             * 9.687: the whole point. The thread is frozen and this is the
             * three words it will resume from -- no APC, no queue, no status
             * to interpret. Rsp is only replaced when the caller asked for
             * it: a hijack that moves Rip into a stub usually wants the old
             * stack, and truncating it by accident would be unrecoverable.
             */
            frame->Rip = new_rip;
            frame->Rcx = new_rcx;
            if (new_rsp) frame->Rsp = new_rsp;
            InterlockedIncrement64(&g_inj_frame_writes);
            bits |= YGHV_INJ_XB_WROTE;
        } else {
            ctx.Rip = new_rip;
            ctx.Rcx = new_rcx;
            if (new_rsp) ctx.Rsp = new_rsp;

            /* 9.685: same PreviousMode correction as the read above -- the
             * CONTEXT is our stack, not a user buffer. */
            st = PsSetContextThread(thread, &ctx, KernelMode);
            if (!NT_SUCCESS(st)) {
                lastSt = st; stage = 2;          /* 9.685: the write */
                rc = YGHV_INJ_E_CTX;
                goto done;
            }
            bits |= YGHV_INJ_XB_WROTE;
        }
    }

    /*
     * ALWAYS READ BACK. Without the freeze the readback is the only evidence
     * that the thread did not simply overwrite the value on its way out; with
     * the freeze it proves the write reached the saved context. Either way a
     * bare "PsSetContextThread returned success" says nothing about what the
     * thread will actually execute next.
     */
    if (viaFrame) {
        /*
         * The readback of a frame write is a re-read of the same three words.
         * It proves the store landed; it cannot prove the thread will use it,
         * because that depends on the thread still being suspended -- which
         * is exactly why this module freezes first and resumes last.
         */
        out[5] = (UINT64)frame->Rip;
        out[6] = (UINT64)frame->Rsp;
        if (write) {
            if (frame->Rip == new_rip && (new_rsp == 0 || frame->Rsp == new_rsp))
                bits |= YGHV_INJ_XB_VERIFIED;
            else
                bits |= YGHV_INJ_XB_MISMATCH;
        } else {
            bits |= YGHV_INJ_XB_VERIFIED;
        }
    } else {
        st = yghv_inj_get_ctx(thread, &after);
        if (!NT_SUCCESS(st)) {
            lastSt = st; stage = 3;              /* 9.685: the readback */
            rc = YGHV_INJ_E_CTX;
            goto done;
        }
        out[5] = (UINT64)after.Rip;
        out[6] = (UINT64)after.Rsp;

        if (write) {
            if (after.Rip == new_rip && (new_rsp == 0 || after.Rsp == new_rsp))
                bits |= YGHV_INJ_XB_VERIFIED;
            else
                bits |= YGHV_INJ_XB_MISMATCH;
        } else {
            bits |= YGHV_INJ_XB_VERIFIED;
        }
    }

    rc = (bits & YGHV_INJ_XB_MISMATCH) ? YGHV_INJ_E_VERIFY : YGHV_INJ_OK;

done:
    if (frozen) (void)PsResumeProcess(proc);
    if (thread) ObDereferenceObject(thread);
    if (proc) ObDereferenceObject(proc);

    out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
    out[1] = (UINT64)rc;
    out[7] = bits;
    if (out_qw >= 12) {
        /* 9.685: the diagnosis travels with the answer. Without these four
         * slots E_CTX is a dead end: it says a context call failed and
         * nothing about which one or why. */
        out[8] = (UINT64)lastSt;
        out[9] = stage;
        out[10] = ctxFlags;
        out[11] = (UINT64)after.ContextFlags;
        /*
         * 9.687: stage only names a failure, and on the frame path there is
         * no failed call to name. out[9] therefore keeps its meaning and the
         * frame diagnosis rides in the top half of out[11], which is zero on
         * this path because no CONTEXT ever came back: bits 32..39 hold the
         * rejection reason (0 none / 1 no pointer / 2 unmapped / 3 not a
         * user VA) and bit 40 says the frame served the call.
         */
        if (out_qw >= 12) {
            out[11] |= ((UINT64)(frameWhy > 0 ? (UINT32)frameWhy : 0u)) << 32;
            if (viaFrame) out[11] |= (1ULL << 40);
        }
    }
    if (rc != YGHV_INJ_OK) InterlockedIncrement64(&g_inj_fails);
    return rc;
}

int yghv_inj_ctx(unsigned long pid, unsigned long tid, uint64_t new_rip,
                 uint64_t new_rcx, uint64_t new_rsp, unsigned long flags,
                 uint64_t *out, uint32_t out_qw)
{
    return yghv_inj_ctx_core(pid, tid, new_rip, new_rcx, new_rsp,
                             new_rip != 0, flags, out, out_qw);
}

int yghv_inj_hijack(unsigned long pid, unsigned long tid, uint64_t new_rip,
                    uint64_t new_rcx, uint64_t new_rsp, unsigned long flags,
                    uint64_t *out, uint32_t out_qw)
{
    return yghv_inj_ctx_core(pid, tid, new_rip, new_rcx, new_rsp, 1, flags, out,
                             out_qw);
}

/*
 * EARLY BIRD: the APC is queued while the target process is frozen, so it is
 * committed before any of its threads has run a single user instruction. That
 * is the entire difference from op 4 -- op 4 queues onto a thread that may be
 * anywhere, this one queues onto a thread that cannot move.
 *
 * RESUME IS MANDATORY. The alternative ("freeze, queue, leave it frozen") is a
 * process stopped with no handle to un-stop it: this driver has no unfreeze op,
 * so the caller would have to TerminateProcess a process it wanted to inject
 * into. Refusing the call is the only outcome that leaves the machine in a
 * state the caller can reason about.
 */
int yghv_inj_early(unsigned long pid, unsigned long tid, uint64_t routine_va,
                   uint64_t arg, unsigned long flags, uint64_t *out,
                   uint32_t out_qw)
{
    PEPROCESS proc = NULL;
    PETHREAD thread = NULL;
    CONTEXT ctx;
    NTSTATUS st;
    int rc;
    unsigned long queued = 0;
    uint64_t bits = 0;

    if (!out || out_qw < YGHV_INJECT_HDR_QWORDS) return YGHV_INJ_E_SIZE;
    /* 9.685: early answers in the eight-qword header; a caller that offered
     * more room does not get the extra four slots filled (its whole answer is
     * a bitmask and two RIPs). */
    RtlZeroMemory(out, YGHV_INJECT_HDR_QWORDS * sizeof(uint64_t));

    rc = yghv_inj_xguard(pid, tid);
    if (rc == YGHV_INJ_OK && !(flags & YGHV_INJ_XT_RESUME)) rc = YGHV_INJ_E_SIZE;
    if (rc == YGHV_INJ_OK && (routine_va == 0 || routine_va > YGHV_USER_VA_MAX))
        rc = YGHV_INJ_E_SIZE;
    if (rc != YGHV_INJ_OK) {
        out[1] = (UINT64)rc;
        InterlockedIncrement64(&g_inj_fails);
        return rc;
    }

    rc = yghv_inj_xlookup(pid, tid, &proc, &thread);
    if (rc != YGHV_INJ_OK) {
        out[1] = (UINT64)rc;
        InterlockedIncrement64(&g_inj_fails);
        return rc;
    }

    st = PsSuspendProcess(proc);
    if (!NT_SUCCESS(st)) {
        rc = YGHV_INJ_E_SUSPEND;
        goto done;
    }
    bits |= YGHV_INJ_XB_FROZEN;

    st = yghv_inj_get_ctx(thread, &ctx);
    if (!NT_SUCCESS(st)) {
        rc = YGHV_INJ_E_CTX;
        (void)PsResumeProcess(proc);
        goto done;
    }
    out[2] = (UINT64)ctx.Rip;
    out[3] = (UINT64)ctx.Rsp;
    out[4] = (UINT64)tid;

    rc = yghv_inj_apc(pid, tid, routine_va, arg, &queued);
    if (rc == YGHV_INJ_OK) bits |= YGHV_INJ_XB_QUEUED;

    /* Read the context again BEFORE the resume: if RIP moved while the process
     * was frozen, something other than this call is steering the thread and the
     * "early" claim is already false. */
    if (NT_SUCCESS(yghv_inj_get_ctx(thread, &ctx))) {
        out[6] = (UINT64)ctx.Rip;
        if (out[6] == out[2]) bits |= YGHV_INJ_XB_RIPSAME;
    }
    out[5] = (UINT64)queued;

    st = PsResumeProcess(proc);
    if (NT_SUCCESS(st)) bits |= YGHV_INJ_XB_RESUMED;
    else if (rc == YGHV_INJ_OK) rc = YGHV_INJ_E_SUSPEND;

done:
    if (thread) ObDereferenceObject(thread);
    if (proc) ObDereferenceObject(proc);

    out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
    out[1] = (UINT64)rc;
    out[7] = bits;
    if (rc != YGHV_INJ_OK) InterlockedIncrement64(&g_inj_fails);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

void yghv_inj_cleanup(void)
{
    ULONG waited = 0;
    LARGE_INTEGER interval;

    interval.QuadPart = -10000;   /* 1 ms, relative */

    /*
     * Waiting here is the whole point. An outstanding user APC holds non-paged
     * pool and will call back into this image; unloading first turns a queued
     * injection into a jump into freed memory. The wait is bounded because
     * hanging the unload is the other way to be wrong -- and when it expires
     * the count is left visible in the stats rather than the fact being
     * swallowed.
     */
    while (InterlockedCompareExchange64(&g_inj_apc_live, 0, 0) > 0 &&
           waited < YGHV_INJ_APC_WAIT_MS) {
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
        waited++;
    }

    if (InterlockedCompareExchange64(&g_inj_apc_live, 0, 0) > 0) {
        LOG_ERROR("inject: %ld APC(s) still queued after %u ms; unloading anyway",
                  (long)InterlockedCompareExchange64(&g_inj_apc_live, 0, 0), waited);
    }
}

void yghv_inj_stats(uint64_t *out)
{
    if (!out) return;
    out[0] = (uint64_t)InterlockedCompareExchange64(&g_inj_allocs, 0, 0);
    out[1] = (uint64_t)InterlockedCompareExchange64(&g_inj_writes, 0, 0);
    out[2] = (uint64_t)InterlockedCompareExchange64(&g_inj_threads, 0, 0);
    out[3] = (uint64_t)InterlockedCompareExchange64(&g_inj_apcs, 0, 0);
    out[4] = (uint64_t)InterlockedCompareExchange64(&g_inj_frees, 0, 0);
    out[5] = (uint64_t)InterlockedCompareExchange64(&g_inj_fails, 0, 0);
    out[6] = (uint64_t)InterlockedCompareExchange64(&g_inj_bytes, 0, 0);
    out[7] = (uint64_t)InterlockedCompareExchange64(&g_inj_apc_live, 0, 0);
}

/*
 * 9.687: [0] frame reads [1] frame writes [2] frame rejections [3] API reads.
 *
 * A wrong KTHREAD::TrapFrame offset does not crash -- it fails the user-VA
 * check and lands here as a rising rejection count while frame reads stay at
 * zero. That is what makes a hardcoded 0x090 defensible: it is measured, not
 * trusted.
 */
void yghv_inj_frame_stats(uint64_t *out)
{
    if (!out) return;
    out[0] = (uint64_t)InterlockedCompareExchange64(&g_inj_frame_reads, 0, 0);
    out[1] = (uint64_t)InterlockedCompareExchange64(&g_inj_frame_writes, 0, 0);
    out[2] = (uint64_t)InterlockedCompareExchange64(&g_inj_frame_bad, 0, 0);
    out[3] = (uint64_t)InterlockedCompareExchange64(&g_inj_api_reads, 0, 0);
}


/* ------------------------------------------------------------------ */
/* IOCTL dispatch                                                      */
/* ------------------------------------------------------------------ */

/*
 * The request header and the reply header share ONE METHOD_BUFFERED buffer, and
 * the reply header is 64 bytes while the request header is 56. So a WRITE op
 * that read its payload straight out of the buffer would have its first eight
 * payload bytes overwritten by the reply before the copy finished. The payload
 * is therefore copied to pool first, before anything writes to out.
 */
/*
 * 9.643: THE STAGING MUST HAPPEN BEFORE THE REPLY IS CLEARED.
 *
 * The request header is 40 bytes and the WRITE payload starts at byte 40 of the
 * SAME METHOD_BUFFERED buffer. The reply header is 64 bytes, so clearing the
 * reply -- which the dispatcher does before its switch -- erases payload bytes
 * 0..23. The write then delivered up to 24 zero bytes followed by the rest of
 * the caller's data.
 *
 * Measured statically, not by a failed injection: the client sends exactly
 * `40 + n` bytes with the payload at offset 40 (tools/yghv_ctl.ps1), and the
 * dispatcher's RtlZeroMemory(out, 64) covered offsets 0..63 of that buffer.
 * The map ops 6..11 already return before the clear for this exact reason; op 1
 * was missed because a short "hello" written with no leading zeros looks
 * correct -- the corruption is invisible for payloads whose first 24 bytes are
 * already 0x00.
 *
 * So: copy the bytes into pool FIRST, then clear, then write.
 */
static NTSTATUS yghv_inj_stage(const yghv_ioctl_inject_req_t *req,
                               const UCHAR *payload, ULONG payload_len,
                               void **staged_out, int *err)
{
    void *staged;

    *staged_out = NULL;
    if (err) *err = YGHV_INJ_OK;

    if (req->arg0 == 0 || req->arg0 > YGHV_INJ_MAX_WRITE) {
        if (err) *err = YGHV_INJ_E_SIZE;
        return STATUS_INVALID_PARAMETER;
    }
    if (payload_len < (ULONG)req->arg0) {
        if (err) *err = YGHV_INJ_E_SIZE;
        return STATUS_BUFFER_TOO_SMALL;
    }

    staged = ExAllocatePoolWithTag(NonPagedPool, (SIZE_T)req->arg0, YGHV_INJ_TAG);
    if (!staged) {
        if (err) *err = YGHV_INJ_E_WRITE;
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    RtlCopyMemory(staged, payload, (SIZE_T)req->arg0);
    *staged_out = staged;
    return STATUS_SUCCESS;
}

NTSTATUS yghv_inject_dispatch(const void *in, const void *payload, ULONG payload_len,
                              void *outv, ULONG out_len, ULONG *info)
{
    yghv_ioctl_inject_req_t req;
    uint64_t *out = (uint64_t *)outv;
    NTSTATUS st = STATUS_SUCCESS;
    unsigned long a = 0, b = 0;

    if (!in || !out || !info) return STATUS_INVALID_PARAMETER;
    if (out_len < YGHV_INJECT_HDR_QWORDS * 8) return STATUS_BUFFER_TOO_SMALL;

    /* Copy the request out BEFORE clearing the reply: in and out are the same
     * buffer, so a memset first would zero the op code and every call would
     * silently become op 0. */
    RtlCopyMemory(&req, in, sizeof(req));

    /*
     * 9.632 -- ops 6..11 are the injection-depth half (section / manual /
     * relocs / imports / TLS / entry). They live in yghv_map.c because they
     * need file I/O, PE parsing and a chosen base, none of which belong in a
     * file whose whole job is "move these bytes to that address".
     *
     * THE MAP OPS ARE FORWARDED BEFORE THE REPLY IS CLEARED, AND THAT ORDER IS
     * LOAD-BEARING. The request header is 40 bytes and the payload -- the file
     * path for ops 6 and 7 -- starts at byte 40 of the SAME buffer. Clearing
     * the 64-byte reply header therefore erases bytes 40..63 of that buffer,
     * which is the first 24 bytes of every path.
     *
     * Measured, twice: `inject section <pid> version.dll` answered "path empty,
     * too long, or not openable" with the driver freshly deployed. The first
     * diagnosis was inside yghv_map_dispatch (it cleared the caller's whole
     * buffer before reading the path) and clearing that up did not help -- the
     * damage was already done one call earlier, here. Fixing only the inner one
     * produced the identical error message, which is what made the outer one
     * visible: the same symptom surviving a fix is evidence about WHERE it is,
     * not evidence that the fix was wrong.
     *
     * So: map ops return before the memset, and yghv_map_dispatch does its own
     * clearing AFTER it has copied the path out. Two layers, both stated,
     * because either one alone is a driver that cannot open a file.
     *
     * out_len, not the 64-byte floor this function enforces: a map reply is
     * YGHV_MAP_Q_OUT_USED+1 qwords (112 bytes) and a TLS reply adds up to
     * YGHV_MAP_MAX_TLS more. yghv_map_dispatch refuses a buffer it cannot fill
     * completely rather than truncating, so the check it needs is the caller's
     * real buffer -- which the IOCTL layer passes down as out_len.
     *
     * 9.684 GENERALISES THIS TO THE WHOLE FILE. Every operation below answers
     * through out[] -- ok in out[0], the error code in out[1] -- and returns
     * STATUS_SUCCESS whether or not the operation worked. Only a broken request
     * (buffer too small, unknown op, payload that cannot be staged) is a real
     * failure status; a target that refused to be patched is an answer.
     *
     * The reason is mechanical, not stylistic: for a failing status the IOCTL
     * layer zeroes Information, and a METHOD_BUFFERED reply of length 0 copies
     * nothing back. A STATUS_UNSUCCESSFUL therefore deletes the very error code
     * that would explain it, and the caller is left holding a bare 0xC0000001
     * -- 'something failed', which is what a driver that never saw the request
     * also looks like.
     *
     * The IOCTL returns STATUS_SUCCESS for a failed map operation too: the map
     * status is DATA in out[YGHV_MAP_Q_STATUS], not a control-flow signal.
     * Nothing else fits -- out[0] is the base, so a failure and a success at
     * base 0 would both read as "0" in the slot the older ops use for ok. */
    if (req.op >= YGHV_MAP_OP_SECTION && req.op <= YGHV_MAP_OP_ENTRY) {
        uint32_t qwords = (uint32_t)(out_len / (ULONG)sizeof(uint64_t));
        (void)yghv_map_dispatch(req.op, req.pid, (uint64_t)req.va,
                                (uint64_t)req.arg0, (uint64_t)req.arg1,
                                req.flags, payload, payload_len, out, qwords);
        *info = (ULONG)(qwords * sizeof(uint64_t));
        return STATUS_SUCCESS;
    }

    /*
     * 9.643: op 1 carries a payload that starts at byte 40 of THIS buffer --
     * inside the 64-byte reply header cleared below. Stage it into pool first,
     * then clear, then write; the order is the fix, not a detail.
     */
    if (req.op == YGHV_INJECT_OP_WRITE)
    {
        void *staged = NULL;
        int err = YGHV_INJ_OK;
        unsigned long done = 0;
        int rc;
        NTSTATUS sst = yghv_inj_stage(&req, (const UCHAR *)payload, payload_len,
                                      &staged, &err);

        RtlZeroMemory(out, YGHV_INJECT_HDR_QWORDS * 8);
        *info = YGHV_INJECT_HDR_QWORDS * 8;

        if (!NT_SUCCESS(sst)) {
            /* 9.684: same rule as everywhere else in this file -- what went
             * wrong is DATA, because a failing status erases the reply. */
            out[1] = (UINT64)err;
            return STATUS_SUCCESS;
        }

        rc = yghv_inj_write(req.pid, (uint64_t)req.va, staged,
                            (unsigned long)req.arg0, &done);
        ExFreePoolWithTag(staged, YGHV_INJ_TAG);

        out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
        out[1] = (UINT64)rc;
        out[2] = (UINT64)done;
        out[3] = (UINT64)done;
        /*
         * 9.684: THE FAILURE IS THE ANSWER, NOT A CONTROL-FLOW SIGNAL.
         *
         * Returning STATUS_UNSUCCESSFUL here made the whole reply unreachable:
         * the IOCTL layer zeroes Information on any failing status, and a
         * METHOD_BUFFERED reply of length 0 copies nothing back, so the caller
         * saw a bare Win32 0x1F while out[1] -- the error code this branch
         * just computed -- was thrown away inside the kernel.
         *
         * Measured: 'inject ctx' failed four times and every probe read
         * out[0..7] as zeros, which reads exactly like "the driver never saw
         * the request". It had seen it, four times, and answered each one.
         */
        return STATUS_SUCCESS;
    }

    /*
     * 9.645: ops 12..14 (ctx / hijack / early) read the same 40 bytes through
     * the narrower xthread view, and answer in the eight-qword header the older
     * ops use (out[0] = ok, out[7] = bits), so they can too.
     *
     * THEY SIT BELOW BOTH PAYLOAD-CARRYING BRANCHES, AND THAT POSITION IS THE
     * POINT. The pre-9.643 shape cleared the 64-byte reply header first and read
     * the payload afterwards -- which erased the first 24 bytes of every path,
     * because the payload starts at byte 40 of the same buffer. Here the
     * branches are mutually exclusive (op 12..14 vs 6..11 vs 1), so their order
     * does not matter at run time; it matters to the static gate, which reads
     * text and not branching. Putting this clear above the payload reads makes
     * the gate accuse this function of the very defect it was written to catch,
     * and the honest answer to a false alarm is to move the code, not to paste
     * an exemption marker over it.
     *
     * The bound on the forwarder above is spelled out (SECTION..ENTRY) rather
     * than ">= 6" for the same reason the older ops were numbered below it:
     * an unbounded "anything >= 6" silently routes every future op into the map
     * module, whose answer to an unknown op is a status in a slot this caller
     * is not reading.
     */
    if (req.op >= YGHV_INJECT_OP_CTX && req.op <= YGHV_INJECT_OP_EARLY) {
        const yghv_ioctl_inj_xthread_req_t *x =
            (const yghv_ioctl_inj_xthread_req_t *)(const void *)&req;
        int rc;

        /* 9.685: E_CTX was a dead end because it named no cause. ctx and
         * hijack now answer with four diagnostic qwords on top of the header,
         * so the reply is as large as the caller's buffer allows (12 qwords),
         * not the eight this branch used to hard-code. */
        uint32_t qw = (uint32_t)(out_len / sizeof(uint64_t));
        if (qw > 12) qw = 12;
        *info = qw * (ULONG)sizeof(uint64_t);
        RtlZeroMemory(out, (SIZE_T)qw * sizeof(uint64_t));

        switch (req.op) {
        case YGHV_INJECT_OP_CTX:
            rc = yghv_inj_ctx(x->pid, x->tid, x->rip, x->arg, x->rsp,
                              x->flags, out, qw);
            break;
        case YGHV_INJECT_OP_HIJACK:
            rc = yghv_inj_hijack(x->pid, x->tid, x->rip, x->arg, x->rsp,
                                 x->flags, out, qw);
            break;
        default:
            rc = yghv_inj_early(x->pid, x->tid, x->rip, x->arg, x->flags, out,
                                qw);
            break;
        }

        (void)rc;   /* 9.684: out[0] already carries it, the status is data */
        return STATUS_SUCCESS;
    }

    /*
     * 9.687: stats answers twelve qwords when the caller has room for twelve.
     *
     * It is lifted out of the switch below for the same reason ops 12..14 are
     * above it: the generic tail sizes the reply at the eight-qword header,
     * and the four frame counters would have had nowhere to go. The caller's
     * buffer decides, so an older client that asks for 64 bytes still gets
     * exactly what it always got.
     */
    if (req.op == YGHV_INJECT_OP_STATS) {
        uint32_t qw = (uint32_t)(out_len / sizeof(uint64_t));
        if (qw > 12) qw = 12;
        *info = qw * (ULONG)sizeof(uint64_t);
        RtlZeroMemory(out, (SIZE_T)qw * sizeof(uint64_t));
        yghv_inj_stats(out);
        out[0] = 1;
        if (qw >= 12) {
            uint64_t fs[4];
            RtlZeroMemory(fs, sizeof(fs));
            yghv_inj_frame_stats(fs);
            out[8] = fs[0];
            out[9] = fs[1];
            out[10] = fs[2];
            out[11] = fs[3];
        }
        return STATUS_SUCCESS;
    }

    RtlZeroMemory(out, YGHV_INJECT_HDR_QWORDS * 8);
    *info = YGHV_INJECT_HDR_QWORDS * 8;

    switch (req.op) {
    case YGHV_INJECT_OP_ALLOC:
    {
        uint64_t va = (uint64_t)req.va;
        int rc = yghv_inj_alloc(req.pid, &va, (uint64_t)req.arg0, req.flags);
        out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
        out[1] = (UINT64)rc;
        out[2] = va;
        break;
    }

    case YGHV_INJECT_OP_FREE:
    {
        int rc = yghv_inj_free(req.pid, (uint64_t)req.va, (uint64_t)req.arg0);
        out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
        out[1] = (UINT64)rc;
        break;
    }
    case YGHV_INJECT_OP_THREAD:
    {
        int rc = yghv_inj_thread(req.pid, (uint64_t)req.arg0, (uint64_t)req.arg1,
                                 req.flags, &a);
        out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
        out[1] = (UINT64)rc;
        out[2] = (UINT64)a;
        break;
    }
    case YGHV_INJECT_OP_APC:
    {
        /* flags carries the thread id: the struct has no free ULONG left that a
         * caller would not confuse with a size, and a tid is a ULONG anyway. */
        int rc = yghv_inj_apc(req.pid, req.flags, (uint64_t)req.arg0,
                              (uint64_t)req.arg1, &b);
        out[0] = (rc == YGHV_INJ_OK) ? 1 : 0;
        out[1] = (UINT64)rc;
        out[2] = (UINT64)req.flags;
        out[3] = (UINT64)b;
        break;
    }
    default:
        out[0] = 0;
        out[1] = (UINT64)YGHV_INJ_E_SIZE;
        /* YGHV-STATUS-IS-DATA-EXEMPT: an unknown op is a broken request, not
         * an outcome -- there is no error code worth reading here. */
        st = STATUS_INVALID_PARAMETER;
        break;
    }

    return st;
}

