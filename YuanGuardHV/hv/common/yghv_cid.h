/*
 * yghv_cid.h -- is a pid still enumerable through the CID table? (9.634)
 *
 * WHAT THIS ANSWERS, AND WHY IT IS NOT A TABLE WALK
 *
 *   PLAN 271-274 exist because an EPROCESS cannot be unlinked from
 *   ActiveProcessLinks while it is alive (PspExitProcess walks that list to join
 *   sibling threads). The alternative is to leave the object where it is and
 *   change what an ENUMERATION reports -- but there is more than one enumeration,
 *   and hiding from one while another still answers is a half-measure that looks
 *   like a feature.
 *
 *   The second enumeration is the CID table, and its observable meaning is
 *   exactly: "does this pid resolve". PsLookupProcessByProcessId() is exported and
 *   consults nothing else to answer it. So the probe asks THAT question, per pid,
 *   instead of locating the table by byte pattern and decoding a layout.
 *
 *   Six rounds of pattern work produced plausible numbers and never the table.
 *   An exported function that already answers the question is not a shortcut,
 *   it is the better instrument: it cannot be wrong about a structure it never
 *   reads, and it fails with a documented status instead of a decoded bitfield.
 *
 * WHAT IT CANNOT TELL YOU
 *
 *   Whether a pid WOULD be hidden -- this reports the present state, so a caller
 *   uses it as the criterion for a hiding feature rather than as the feature.
 *   That is the point: 271 has to be judged against something, and before this
 *   there was nothing to judge it against.
 *
 * IRQL: PASSIVE_LEVEL (it takes object references and releases them).
 */
#ifndef YGHV_CID_H
#define YGHV_CID_H

#include <ntddk.h>
#include <stdint.h>

/* A pid sweep is bounded so a reply cannot be sized by the pid space. */
#define YGHV_CID_MAX_SWEEP 512u

typedef struct {
    uint32_t probed;      /* pids actually looked up */
    uint32_t resolved;    /* pids the CID table still answers for */
    uint32_t denied;      /* lookups refused (protected / terminating) */
    uint32_t missing;     /* no such process */
    uint32_t max_pid;     /* high-water mark of the swept range */
} yghv_cid_stats_t;

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Is ONE pid still resolvable through the CID table?
 *
 * Returns 1 when PsLookupProcessByProcessId succeeded (the pid is enumerable),
 * 0 when it did not. 'status_out' receives the raw NTSTATUS so a caller can
 * separate "no such process" from "refused" -- two answers that both read as
 * zero and mean opposite things about a hiding feature.
 */
int yghv_cid_pid_resolvable(uint32_t pid, long *status_out);

/*
 * Sweep pid 4 .. max_pid, counting what the CID table still answers for.
 *
 * This is the shape a detector's own enumeration has: ask for each pid, see
 * which ones answer. Returns the number that RESOLVED. Stats are optional.
 */
uint32_t yghv_cid_sweep(uint32_t max_pid, yghv_cid_stats_t *stats);

#ifdef __cplusplus
}
#endif

#endif /* YGHV_CID_H */
