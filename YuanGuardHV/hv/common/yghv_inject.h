/*
 * yghv_inject.h -- code injection primitives (9.592).
 *
 * WHAT THIS IS
 *   Five primitives, and nothing above them. Every "injection technique" is a
 *   composition of these:
 *
 *     alloc   reserve + commit memory in the target, with a chose protection
 *     write   copy bytes into that memory (delegates to the memory engine)
 *     thread  start a thread at a given VA with one argument
 *     apc     queue a user-mode APC onto one of the target's existing threads
 *     free    release the reservation again
 *
 *   A DLL injection is alloc + write(path) + thread(LoadLibraryW, path). A
 *   shellcode injection is alloc + write(bytes) + thread(bytes). Neither is a
 *   separate kernel feature, and writing them as separate features is how a
 *   driver ends up with five copies of the same allocation bug.
 *
 * WHY THE FUNCTION ADDRESS IS A PARAMETER
 *   The kernel does NOT resolve user-mode exports. Walking the target's PEB to
 *   find kernel32!LoadLibraryW needs three more structure offsets (PEB.Ldr,
 *   LDR_DATA_TABLE_ENTRY.DllBase, IMAGE_EXPORT_DIRECTORY), each of which is a
 *   build-specific guess that fails silently when wrong. The client already
 *   runs in user mode where GetProcAddress is exact, so it passes the address
 *   in. One number crosses the boundary instead of three guesses.
 *
 * THE RULE, SAME AS EVERYWHERE ELSE IN THIS TREE
 *   Fail closed with a distinct status. A target that cannot be opened, a
 *   thread id that does not belong to the process, a size above the cap -- each
 *   returns its own code and writes nothing. Nothing here retries silently.
 */

#ifndef YGHV_INJECT_H
#define YGHV_INJECT_H

#include <ntddk.h>
#include <stdint.h>

/* Ceilings. These are policy: a driver that will map 1 GB into any process on
 * request is a weapon, and one that will not is still a tool. */
#define YGHV_INJ_MAX_ALLOC   (1024u * 1024u)     /* one megabyte per call */
#define YGHV_INJ_MAX_WRITE   (64u * 1024u)       /* one chunk of payload */
#define YGHV_INJ_MAX_PAYLOAD 56u                 /* inline bytes in the IOCTL */

/* Status codes this module returns beyond the NTSTATUS set. 0 means success. */
#define YGHV_INJ_OK          0
#define YGHV_INJ_E_NO_TARGET 1   /* PsLookupProcessByProcessId failed */
#define YGHV_INJ_E_NO_HANDLE 2   /* ObOpenObjectByPointer refused (PP/PPL) */
#define YGHV_INJ_E_SIZE      3   /* zero or above the cap */
#define YGHV_INJ_E_ALLOC     4   /* ZwAllocateVirtualMemory failed */
#define YGHV_INJ_E_WRITE     5   /* the memory engine could not deliver */
#define YGHV_INJ_E_THREAD    6   /* RtlCreateUserThread failed */
#define YGHV_INJ_E_TID       7   /* thread id does not belong to this process */
#define YGHV_INJ_E_APC       8   /* KeInsertQueueApc refused */
#define YGHV_INJ_E_FREE      9   /* ZwFreeVirtualMemory failed */
#define YGHV_INJ_E_OFFSETS   10  /* the offset table is not ready */

/* 9.645 -- these continue the YGHV_MAP_E_* range (11..21) instead of reusing a
 * number, because the client has ONE translator over both tables. */
#define YGHV_INJ_E_CTX       22  /* PsGet/PsSetContextThread refused */
#define YGHV_INJ_E_SUSPEND   23  /* PsSuspendProcess refused */
#define YGHV_INJ_E_SELF      24  /* pid 0/4, or this very process */
#define YGHV_INJ_E_VERIFY    25  /* the swap did not stick (readback differs) */

#ifdef __cplusplus
extern "C" {
#endif

/* Open the target with the rights the requested operation needs.
 * Returns an NTSTATUS; on success *handle must be closed with ZwClose. */
typedef struct {
    void *handle;      /* HANDLE */
    void *process;     /* PEPROCESS, dereferenced already */
    uint64_t base;     /* image base, for reporting only */
} yghv_inj_target_t;

/* All five primitives take the pid directly: the open is cheap and doing it
 * inside keeps the handle lifetime inside one call -- a handle held across
 * calls is a handle that leaks when a client disconnects mid-sequence. */

int yghv_inj_alloc(unsigned long pid, uint64_t *va_inout, uint64_t size,
                   unsigned long protect);

int yghv_inj_write(unsigned long pid, uint64_t va, const void *buf,
                   unsigned long len, unsigned long *written);

int yghv_inj_free(unsigned long pid, uint64_t va, uint64_t size);

int yghv_inj_thread(unsigned long pid, uint64_t start_va, uint64_t arg,
                    unsigned long flags, unsigned long *tid_out);

int yghv_inj_apc(unsigned long pid, unsigned long tid, uint64_t routine_va,
                 uint64_t arg, unsigned long *queued);

/*
 * 9.645: the thread primitives -- op 12 ctx, op 13 hijack, op 14 early.
 *
 * All three answer in eight qwords:
 *   [0] ok  [1] status  [2] RIP before  [3] RSP before  [4] RCX before
 *   [5] RIP after  [6] RSP after  [7] bits
 *
 * bits (ctx / hijack): 1 frozen, 2 written, 4 verified, 8 verify mismatch
 *                      16 the trap frame served it, 32 frame tried+unusable,
 *                      64 the context API served it (9.687)
 * bits (early):        1 frozen, 2 APC queued, 4 resumed, 8 RIP unchanged
 *
 * yghv_inj_ctx()    new_rip 0 means read-only.
 * yghv_inj_hijack()  must write, and always reads the context back afterwards.
 * yghv_inj_early()   queues a user APC while the process is still frozen.
 */
/*
 * 9.685: out_qw is how many qwords of reply room the caller has. ctx and
 * hijack fill four more when it is >= 12:
 *   [8] raw NTSTATUS of the failed kernel call (0 when none failed)
 *   [9] which call: 1 first read, 2 write, 3 readback, 4 suspend
 *  [10] CONTEXT flags this module asked for
 *  [11] CONTEXT flags the kernel left behind (frame path: bits 32..39 hold the
 *       frame rejection reason, bit 40 says the frame served the call)
 * E_CTX alone names no cause; those four slots are the cause.
 *
 * 9.687: THE FRAME IS THE DEFAULT SOURCE, THE API IS THE FALLBACK.
 * PsGetContextThread answered STATUS_UNSUCCESSFUL on 19 of 19 notepad threads
 * (measured on 9.685), because it captures KTHREAD::TrapFrame through a kernel
 * APC and refuses when no frame is populated. The frame pointer itself is
 * readable, so ctx/hijack read and write KTRAP_FRAME::Rip/Rsp/Rcx directly on
 * the suspended thread, after validating the pointer and that Rip is a user VA.
 * YGHV_INJ_XT_VIA_API forces the old path so both can be measured back to back.
 */
int yghv_inj_ctx(unsigned long pid, unsigned long tid, uint64_t new_rip,
                 uint64_t new_rcx, uint64_t new_rsp, unsigned long flags,
                 uint64_t *out, uint32_t out_qw);
int yghv_inj_hijack(unsigned long pid, unsigned long tid, uint64_t new_rip,
                    uint64_t new_rcx, uint64_t new_rsp, unsigned long flags,
                    uint64_t *out, uint32_t out_qw);
int yghv_inj_early(unsigned long pid, unsigned long tid, uint64_t routine_va,
                   uint64_t arg, unsigned long flags, uint64_t *out,
                   uint32_t out_qw);

/* Diagnostics: [0] allocs [1] writes [2] threads [3] apcs [4] frees
 *              [5] fails  [6] bytes written [7] apcs still in flight */
void yghv_inj_stats(uint64_t *out);

/* 9.687: [0] frame reads [1] frame writes [2] frame rejections [3] API reads.
 * A hardcoded KTHREAD::TrapFrame offset is only defensible because a wrong one
 * lands here as rejections, not as a crash. */
void yghv_inj_frame_stats(uint64_t *out);

/*
 * IOCTL arm. Kept in this file rather than in control_device.c because the
 * buffer aliasing rules it obeys (request header and reply header share one
 * METHOD_BUFFERED buffer, and the WRITE payload sits between them) are facts
 * about this module's request layout, not about the device.
 */
NTSTATUS yghv_inject_dispatch(const void *in, const void *payload, ULONG payload_len,
                              void *out, ULONG out_len, ULONG *info);

/* Release every KAPC still queued and not yet freed by its kernel routine.
 * Called from the unload path: a KAPC is non-paged pool owned by the system,
 * and the kernel routine that frees it lives in an image that is about to
 * disappear. */
void yghv_inj_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif /* YGHV_INJECT_H */
