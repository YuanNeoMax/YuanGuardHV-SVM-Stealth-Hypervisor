/*
 * yghv_cid.c -- does a pid still resolve through the CID table? (9.634)
 *
 * See common/yghv_cid.h for why this asks an exported function instead of
 * locating and walking the handle table. The short version: six rounds of
 * pattern work produced plausible addresses and never the table, while
 * PsLookupProcessByProcessId already answers the only question 271 needs.
 *
 * WHY THE STATUS HAS TO COME BACK, NOT JUST A BOOLEAN
 *
 *   "Does not resolve" has two causes that mean opposite things here:
 *
 *     STATUS_INVALID_CID / no such process -> the pid is genuinely absent, which
 *         is what a successful hide looks like;
 *     STATUS_ACCESS_DENIED / other refusal  -> the lookup was blocked by a
 *         protection rule, which means the process is very much PRESENT and the
 *         caller learned nothing about the enumeration.
 *
 *   Collapsing both to 0 would let a protection refusal read as a successful
 *   hide -- the exact judgement error this tree keeps paying for. So the raw
 *   status is part of the answer.
 *
 * IRQL: PASSIVE_LEVEL. Every call takes and releases an object reference.
 */

#include <ntifs.h>
#include <stdint.h>

#include "common/yghv_cid.h"
#include "debug.h"

int yghv_cid_pid_resolvable(uint32_t pid, long *status_out)
{
    PEPROCESS proc = NULL;
    NTSTATUS st;

    if (status_out) *status_out = 0;
    if (pid == 0)
        return 0;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (status_out) *status_out = (long)st;

    if (!NT_SUCCESS(st) || !proc)
        return 0;

    /* The reference is what makes this a read rather than a leak. */
    ObDereferenceObject(proc);
    return 1;
}

uint32_t yghv_cid_sweep(uint32_t max_pid, yghv_cid_stats_t *stats)
{
    yghv_cid_stats_t st;
    uint32_t pid;
    uint32_t probe_cap;

    RtlZeroMemory(&st, sizeof(st));

    if (max_pid < 4u)
        max_pid = 4u;

    st.max_pid = max_pid;

    /*
     * Bound the WORK, not the answer: a caller that asks for pid 60000 gets the
     * first YGHV_CID_MAX_SWEEP pids from 4 upward rather than 60000 lookups
     * inside one IOCTL. 'probed' reports how many actually ran, so a truncated
     * sweep is visible instead of silently partial.
     */
    probe_cap = max_pid - 3u;
    if (probe_cap > YGHV_CID_MAX_SWEEP)
        probe_cap = YGHV_CID_MAX_SWEEP;

    for (pid = 4; pid < 4u + probe_cap; pid++) {
        /* 9.634: two different things are both called "status" here and the
         * first version used one name for both -- the compiler caught it. The
         * per-pid NTSTATUS and the running totals are separate. */
        long pid_status = 0;

        st.probed++;
        if (yghv_cid_pid_resolvable(pid, &pid_status)) {
            st.resolved++;
        } else if (pid_status == (long)0xC000000FL) {   /* STATUS_INVALID_CID */
            st.missing++;
        } else if (pid_status == (long)0xC0000022L) {   /* STATUS_ACCESS_DENIED */
            st.denied++;
        } else {
            st.missing++;                              /* no such process, or similar */
        }
    }

    if (stats) *stats = st;
    return st.resolved;
}
