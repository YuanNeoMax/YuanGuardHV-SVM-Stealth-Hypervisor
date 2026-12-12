/*
 * yghv_apc.c -- 9.765. See common/yghv_apc.h for why thread SELECTION was the
 * missing piece and why the frame is the execution mechanism, not the APC.
 *
 * THE SHAPE OF THIS FUNCTION, IN ORDER, AND WHY EACH STEP CANNOT MOVE
 *
 *   1. Refuse early: IRQL, pid 0/4, self, non-user rip. Nothing has been
 *      touched yet, so every one of these is free.
 *   2. Require the Win32Thread offset. Without it there is no way to tell a
 *      pump thread from a parked one, and "any thread" is the 9.685 failure.
 *      Refusing here is the honest answer; guessing is the expensive one.
 *   3. Walk the process's thread list ONCE, counting what was seen and how
 *      many were GUI threads. A walk that finds zero threads and a walk that
 *      finds threads but no GUI ones are different facts and get different
 *      reasons (PROC_GONE vs NO_GUI_THREAD).
 *   4. Pick, then validate the frame BEFORE writing it. The validation is the
 *      same three-part test the injection path uses: the TrapFrame pointer must
 *      be a kernel address, it must be mapped, and its Rip must be a user
 *      address. A frame that fails any of those is counted and skipped -- it is
 *      never written and hoped over.
 *   5. Write Rip, read it back, compare. A write that cannot be read back is
 *      not evidence of anything, which is why the reply carries rip_after and
 *      not just "ok".
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_apc.h"
#include "common/yghv_nt.h"
#include "debug.h"

/* KTHREAD.TrapFrame, the same offset yghv_inject.c documents at length. */
#define YGHV_APC_KTHREAD_TRAPFRAME 0x090

/*
 * 9.765: THE GUI-THREAD TEST IS AN EXPORT, NOT AN OFFSET.
 *
 * PsGetThreadWin32Thread is exported by ntoskrnl but declared by no header in
 * the 19041 WDK; yghv_win.c carries the same declaration and records the
 * measured encoding (48 8b 81 c8 01 00 00 c3 -> [rcx+0x1C8]).
 *
 * Using the accessor rather than a derived offset is not a shortcut, it is the
 * rule this tree already follows: derive only what has no accessor (9.589's
 * note in yghv_nt.h), and never keep a second way to ask a question that
 * already has one -- two answers that can disagree is exactly what 9.311 cost.
 */
NTKERNELAPI PVOID PsGetThreadWin32Thread(PETHREAD Thread);

/*
 * 9.765: freezing is part of the contract, not a nicety.
 *
 * A trap frame is a LIVE data structure: the thread it belongs to overwrites it
 * from its own saved state every time it crosses back to user mode. Writing Rip
 * into a running thread therefore races its own return path, and the caller sees
 * "the write did nothing" with no error to point at -- exactly what the comment
 * at yghv_inject.c:676 records having measured.
 *
 * So every write below happens between PsSuspendProcess and PsResumeProcess. The
 * frame is re-read AFTER the write, while the thread is still frozen, which is
 * what makes the readback a fact about our write instead of a race outcome.
 */
NTKERNELAPI NTSTATUS PsSuspendProcess(PEPROCESS Process);
NTKERNELAPI NTSTATUS PsResumeProcess(PEPROCESS Process);

/* Same declaration yghv_proc.c carries: exported by ntoskrnl, declared by no
 * header in this WDK. A thread already frozen by somebody else is skipped rather
 * than written to -- the freeze counter is how that is known without guessing. */
NTKERNELAPI ULONG PsGetThreadFreezeCount(PETHREAD Thread);

#define YGHV_APC_MAX_THREADS 64

static uint64_t g_apc_attempts;
static uint64_t g_apc_ok;
static uint64_t g_apc_no_gui;
static uint64_t g_apc_frame_fail;

/* A user-mode RIP ceiling. Same rule the injection path applies: a hijack target
 * that is not a user address is not a hijack, it is a kernel write request. */
#define YGHV_APC_USER_VA_MAX 0x00007FFFFFFFFFFFULL

typedef struct _YGHV_APC_CAND {
    PETHREAD thread;
    ULONG    tid;
    int      gui;
    int      frozen;
} YGHV_APC_CAND;

static __declspec(noinline) PKTRAP_FRAME yghv_apc_frame(PETHREAD thread, int *why)
{
    UINT64 addr = 0;
    PKTRAP_FRAME f;

    if (why) *why = 1;
    if (!thread) return NULL;

    __try {
        RtlCopyMemory(&addr, (const UCHAR *)thread + YGHV_APC_KTHREAD_TRAPFRAME,
                      sizeof(addr));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }

    if (addr < 0xFFFF800000000000ULL) return NULL;
    if (!MmIsAddressValid((PVOID)addr)) {
        if (why) *why = 2;
        return NULL;
    }

    f = (PKTRAP_FRAME)addr;

    /*
     * Rip must be a user VA. This is the check that turns a wrong offset into a
     * refusal: whatever the offset points at on a future build, it will not look
     * like a thread parked at a user-mode return address.
     */
    if (f->Rip > YGHV_APC_USER_VA_MAX) {
        if (why) *why = 3;
        return NULL;
    }

    if (why) *why = 0;
    return f;
}

static int yghv_apc_is_self(ULONG pid)
{
    return pid == (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
}

/*
 * Collect candidates: one pass, no writes, bounded count.
 *
 * The walk is wrapped in __try and every hop is checked to still belong to the
 * process we asked about (PsGetThreadProcess), which is the same belt the
 * existing thread enumerator wears. A list that changes under us cannot make
 * this write into a thread that belongs to somebody else.
 */
static int yghv_apc_collect(PEPROCESS proc, YGHV_APC_CAND *out, int cap,
                            yghv_apc_state_t *st)
{
    PLIST_ENTRY head, cur;
    int n = 0;

    head = (PLIST_ENTRY)((PUCHAR)proc + g_yghv_off.thread_list_head);
    cur = head->Flink;

    while (cur != head && n < cap) {
        PETHREAD t = (PETHREAD)((PUCHAR)cur - g_yghv_off.thread_list_entry);
        PLIST_ENTRY next;   /* list node, not a thread -- cur->Flink is a node */

        if (!MmIsAddressValid(t)) break;

        if (PsGetThreadProcess(t) == proc) {
            YGHV_APC_CAND *c = &out[n];
            PVOID w32 = NULL;

            st->threads_seen++;
            /*
             * 9.783: HOLD A REFERENCE, OR THE POINTER DIES UNDER US.
             *
             * The check above (PsGetThreadProcess(t) == proc) is a fact about
             * THIS INSTANT. The thread object was not referenced, so nothing
             * stopped it from terminating between here and the write: a thread
             * that exits drops the last reference on its ETHREAD and the pool
             * goes back to the allocator.
             *
             * yghv_apc_run() then reads cand[chosen].thread's TrapFrame and
             * stores into it (f->Rip = rip). That is a kernel write into freed
             * pool, and even when it does not fault the read-back the reply
             * carries came from memory that no longer describes a thread.
             *
             * ObReferenceObject keeps the object alive until the matching
             * ObDereferenceObject in yghv_apc_run's epilogue. Referencing also
             * makes the PsGetThreadId read below safe, which is why it moved
             * after this call.
             */
            /* ObReferenceObject() returns the referenced POINTER, not a status --
             * ObReferenceObjectByPointer is the form that reports success, and it
             * fails the way this wants when the object is already being deleted. */
            if (NT_SUCCESS(ObReferenceObjectByPointer(t, 0, *PsThreadType,
                                                    KernelMode))) {
                c->thread = t;
                c->tid = (ULONG)(ULONG_PTR)PsGetThreadId(t);
                c->frozen = (PsGetThreadFreezeCount(t) != 0);
            } else {
                /* Already dying: it cannot be a candidate, and it must not be
                 * counted as one. Skip without touching the list walk. */
                st->threads_seen--;
                next = cur->Flink;
                if (!MmIsAddressValid(next)) break;
                cur = next;
                continue;
            }

            /*
             * One export call, and it is safe to make here: it reads one field
             * of a thread object we have already checked belongs to the process
             * we asked about. A thread that is being torn down answers NULL,
             * which is exactly the answer this wants.
             */
            __try {
                w32 = PsGetThreadWin32Thread(t);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                w32 = NULL;
            }
            c->gui = (w32 != NULL);
            if (c->gui) st->gui_threads++;
            n++;
        }

        next = cur->Flink;
        if (!MmIsAddressValid(next)) break;
        cur = next;
    }
    return n;
}

int yghv_apc_run(uint64_t pid, uint64_t rip, yghv_apc_state_t *state)
{
    PEPROCESS proc = NULL;
    NTSTATUS st;
    YGHV_APC_CAND cand[YGHV_APC_MAX_THREADS];

    /* 9.783: zeroed because the release loop at `deref:` walks the whole array
     * up to n and must be able to tell 'referenced' from 'never touched'. A
     * stack array is not zeroed for us. */
    RtlZeroMemory(cand, sizeof(cand));
    int n = 0, i;
    int reason = YGHV_APC_OK;
    int chosen = -1;

    if (state == NULL) return YGHV_APC_BAD_ARG;
    RtlZeroMemory(state, sizeof(*state));
    InterlockedIncrement64((volatile LONG64 *)&g_apc_attempts);

    if (KeAreAllApcsDisabled()) {
        reason = YGHV_APC_IRQL;
        goto out;
    }
    if (pid == 0 || pid == 4 || rip == 0 || rip > YGHV_APC_USER_VA_MAX) {
        reason = YGHV_APC_BAD_ARG;
        goto out;
    }
    if (yghv_apc_is_self((ULONG)pid)) {
        reason = YGHV_APC_GUARD_REFUSED;
        goto out;
    }

    /*
     * No "is the Win32Thread offset available" test any more: the export either
     * exists (and the linker resolved it, because this build runs on 19045 where
     * it is exported) or the driver would not load at all. What still needs
     * checking is the thread-list pair, which is derived by a structural probe
     * and therefore CAN be unavailable.
     */

    /* The thread list pair is derived by a structural probe, so require it the
     * same way every other consumer does. */
    if (!YGHV_OFF_OK(YGHV_OFF_TLIST) || g_yghv_off.thread_list_head == 0 ||
        g_yghv_off.thread_list_entry == 0) {
        reason = YGHV_APC_NO_W32_OFFSET;
        goto out;
    }

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) {
        reason = YGHV_APC_PROC_GONE;
        goto out;
    }

    RtlZeroMemory(cand, sizeof(cand));

    __try {
        n = yghv_apc_collect(proc, cand, YGHV_APC_MAX_THREADS, state);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = 0;
        reason = YGHV_APC_PROC_GONE;
        goto deref;
    }

    if (n == 0) {
        reason = YGHV_APC_PROC_GONE;      /* the list had nothing we could use */
        goto deref;
    }
    if (state->gui_threads == 0) {
        reason = YGHV_APC_NO_GUI_THREAD;
        InterlockedIncrement64((volatile LONG64 *)&g_apc_no_gui);
        goto deref;
    }

    /*
     * Prefer a GUI thread that is not frozen. Frozen means somebody else is
     * holding it still, and writing a frame under a freeze is a race with
     * whoever asked for the freeze.
     */
    for (i = 0; i < n; i++) {
        if (!cand[i].gui) continue;
        if (cand[i].frozen) {
            state->frozen_skipped++;
            continue;
        }
        chosen = i;
        break;
    }
    if (chosen < 0) {
        reason = YGHV_APC_ALL_BUSY;
        goto deref;
    }

    state->tid_chosen = (uint64_t)cand[chosen].tid;

    /* ---- validate BEFORE writing ---- */
    {
        int why = 0;
        PKTRAP_FRAME f;

        /*
         * 9.783: RE-CHECK THAT THE THREAD IS STILL OURS, NOW THAT WE HOLD IT.
         *
         * The reference taken in yghv_apc_collect keeps the ETHREAD alive, but
         * alive is not the same as 'still a thread of this process': the object
         * can be mid-teardown, with its process link already cleared. Asking the
         * same question again, after the reference, is what makes the earlier
         * answer hold for the write below.
         */
        if (PsGetThreadProcess(cand[chosen].thread) != proc) {
            InterlockedIncrement64((volatile LONG64 *)&g_apc_frame_fail);
            reason = YGHV_APC_FRAME_FAIL;
            goto deref;
        }
        f = yghv_apc_frame(cand[chosen].thread, &why);

        if (f == NULL) {
            InterlockedIncrement64((volatile LONG64 *)&g_apc_frame_fail);
            reason = YGHV_APC_FRAME_FAIL;
            goto deref;
        }

        /*
         * FREEZE, THEN WRITE. Not the other way round, and not optional.
         *
         * PsSuspendProcess stops every thread in the target, including the one
         * whose frame we are about to change. Without it the write lands and the
         * thread's own return path overwrites it from the saved state -- the
         * caller then reads "the swap did nothing", which is indistinguishable
         * from a wrong offset.
         *
         * The freeze is released on every path out of this block, including the
         * failure ones, because leaving a process suspended is a worse outcome
         * than refusing the write.
         */
        st = PsSuspendProcess(proc);
        if (!NT_SUCCESS(st)) {
            reason = YGHV_APC_SUSPEND_FAIL;
            goto deref;
        }

        __try {
            f->Rip = rip;
            /* Read back while still frozen: the reply carries the value that is
             * ACTUALLY there, and the comparison below is the verdict. */
            state->rip_after = (uint64_t)f->Rip;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            state->rip_after = 0;
        }

        (void)PsResumeProcess(proc);

        if (state->rip_after != rip) {
            reason = YGHV_APC_WRITE_FAIL;
            goto deref;
        }
    }

    InterlockedIncrement64((volatile LONG64 *)&g_apc_ok);
    reason = YGHV_APC_OK;

deref:
    /*
     * 9.783: RELEASE EVERY THREAD REFERENCE TAKEN BY yghv_apc_collect.
     *
     * The collect loop references each accepted candidate, not just the chosen
     * one -- a candidate that lost the choice still holds a reference, and the
     * loop does not know which one will win. Releasing only cand[chosen] would
     * leak a reference on every other candidate, which is worse than the bug
     * this change fixes: a permanently unkillable thread.
     */
    for (i = 0; i < n; i++) {
        if (cand[i].thread != NULL)
            ObDereferenceObject(cand[i].thread);
    }
    ObDereferenceObject(proc);

out:
    state->reason = (uint64_t)reason;
    return reason;
}

int yghv_apc_run_simple(ULONG pid, uint64_t rip, uint64_t *tid, uint64_t *why)
{
    yghv_apc_state_t st;
    int rc = yghv_apc_run(pid, rip, &st);

    if (tid) *tid = st.tid_chosen;
    if (why) *why = (uint64_t)rc;
    return rc == YGHV_APC_OK ? 1 : 0;
}

void yghv_apc_stats(uint64_t *attempts, uint64_t *ok, uint64_t *no_gui,
                    uint64_t *frame_fail)
{
    if (attempts)   *attempts = g_apc_attempts;
    if (ok)         *ok = g_apc_ok;
    if (no_gui)     *no_gui = g_apc_no_gui;
    if (frame_fail) *frame_fail = g_apc_frame_fail;
}
