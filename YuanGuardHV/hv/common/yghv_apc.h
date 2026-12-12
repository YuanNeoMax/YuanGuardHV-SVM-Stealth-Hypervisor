/*
 * yghv_apc.h -- 9.765: run code in a process by choosing the RIGHT thread.
 *
 * THE MEASUREMENT THIS FIXES
 *
 *   9.685 queued a kernel APC to every thread of a notepad process and measured
 *   the outcome on all nineteen of them: STATUS_UNSUCCESSFUL, every time. The
 *   cause is not the APC machinery -- it is WHICH THREAD was chosen. An APC is
 *   delivered when the target thread next enters an alertable wait; a thread
 *   that never waits never takes delivery, and the queue entry just sits there
 *   (or is torn down with the thread).
 *
 *   So the missing piece was never "queue an APC". The tree could already do
 *   that. The missing piece is "pick a thread that WILL reach an alertable
 *   wait", and there is an observable property for exactly that:
 *
 *       ETHREAD.Win32Thread != NULL  <=>  the thread belongs to a message loop
 *
 *   A GUI thread runs the message pump, and a pump blocks in an alertable wait
 *   between messages by construction. That is why this module is built on the
 *   offset derivation rather than on a heuristic like "pick thread index 0".
 *
 * WHY IT STILL PASSES THROUGH THE EXISTING GUARD
 *
 *   This module does not define its own notion of "may I touch this process".
 *   It reuses yghv_proc_'s XGUARD (same process / SeDebug / same CR3) that the
 *   injection path already applies, because a second authorization rule that
 *   disagrees with the first one is worse than none: it is a rule whose
 *   refusals cannot be predicted.
 *
 * WHY THE APC IS NOT THE EXECUTION MECHANISM
 *
 *   The APC is only a WAKE-UP. What actually runs is decided by writing the
 *   target thread's trap frame -- the same mechanism ctx/hijack already use,
 *   which 9.685 proved works where the API does not. The APC's job is to make
 *   sure the thread reaches a point where that frame is populated and used.
 *
 *   If the frame cannot be validated (kernel pointer, mapped, Rip in user
 *   space), this refuses. It never writes a frame it has not validated: 9.751
 *   measured what a wrong RSP does, and it does not stop at the driver.
 */
#ifndef YGHV_APC_H
#define YGHV_APC_H

#include <ntddk.h>
#include <stdint.h>

/* Why an attempt ended. 0 = success; every other value names a refusal. */
typedef enum _YGHV_APC_REASON {
    YGHV_APC_OK             = 0,
    YGHV_APC_IRQL           = 1,   /* PASSIVE only: queueing + frame writes */
    YGHV_APC_BAD_ARG        = 2,   /* pid 0/4, or rip not a user address */
    YGHV_APC_NO_W32_OFFSET  = 3,   /* Win32Thread offset not derivable here */
    YGHV_APC_NO_GUI_THREAD  = 4,   /* no thread in the process has one */
    YGHV_APC_ALL_BUSY       = 5,   /* every GUI thread was frozen */
    YGHV_APC_FRAME_FAIL     = 6,   /* the chosen thread's frame did not validate */
    YGHV_APC_WRITE_FAIL     = 7,   /* the frame write did not read back */
    YGHV_APC_GUARD_REFUSED  = 8,   /* the process guard said no */
    YGHV_APC_PROC_GONE      = 9,   /* the process exited under us */
    YGHV_APC_SUSPEND_FAIL   = 10   /* could not freeze the target, so no write */
} yghv_apc_reason_t;

/* Readings for the reply: how the choice was made, not just that it was made. */
typedef struct _YGHV_APC_STATE {
    uint64_t threads_seen;     /* threads walked in the process */
    uint64_t gui_threads;      /* how many had a Win32Thread object */
    uint64_t frozen_skipped;   /* GUI threads skipped because they were frozen */
    uint64_t tid_chosen;       /* the thread the work was aimed at */
    uint64_t rip_after;        /* the Rip read BACK out of the frame */
    uint64_t reason;
} yghv_apc_state_t;

/*
 * Aim execution at 'rip' in process 'pid' by picking a GUI thread.
 * Fills *state (which may not be NULL) and returns a yghv_apc_reason_t.
 */
int yghv_apc_run(uint64_t pid, uint64_t rip, yghv_apc_state_t *state);

/*
 * The short form the registry channel uses: same work, two readings out.
 * Returns 1 on success; *tid and *why are always written.
 */
int yghv_apc_run_simple(ULONG pid, uint64_t rip, uint64_t *tid, uint64_t *why);

void yghv_apc_stats(uint64_t *attempts, uint64_t *ok, uint64_t *no_gui,
                    uint64_t *frame_fail);

#endif /* YGHV_APC_H */
