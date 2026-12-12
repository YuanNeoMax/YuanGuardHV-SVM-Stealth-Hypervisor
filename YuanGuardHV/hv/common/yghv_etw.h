/*
 * yghv_etw.h -- 9.765: turn the kernel's own system-call tracing off, from
 * inside, without patching a single byte of code.
 *
 * WHY THIS SHAPE AND NOT THE OBVIOUS ONE
 *
 *   The project has carried "ETW suppression" as PLAN 37 (patch EtwEventWrite)
 *   and PLAN 38 (patch NtTraceEvent) since the plan was written. Both are code
 *   patches, and code patches in this tree are expensive in a way that has
 *   nothing to do with effort:
 *
 *     - 9.757 recorded what a conditional check at a hot asm site costs (0x139);
 *     - 9.416 recorded what four inline instructions cost at the same site;
 *     - mem_bp.c already carries an INT3 slot machine and a shadow-frame
 *       registry whose whole purpose is to make code patches survivable.
 *
 *   Adding two more patch sites would mean adding two more entries to that
 *   machine, on a machine that has produced four memory_corruption bugchecks
 *   after unload.
 *
 *   There is a third way, and it needs no code page at all: Windows' traced
 *   system-call stream is produced by a single logger session -- the Circular
 *   Kernel Context Logger (CKCL) -- and its mode is a FIELD, not a code path.
 *   The control entry point for that field is reachable from the kernel, and
 *   clearing EVENT_TRACE_FLAG_SYSTEMCALL there stops the events at the source.
 *
 * WHAT THIS MODULE THEREFORE DOES
 *
 *   1. Resolves the trace-control entry point. It is not in any WDK header and
 *      is not an import a driver can bind to, so it is resolved the way the
 *      rest of this tree resolves unexported calls (yghv_nt.h's rule): find the
 *      address at runtime, refuse to run if it is not found, and never carry a
 *      hard-coded address.
 *   2. Queries the CKCL session to learn its CURRENT flags. That read is the
 *      baseline -- without it, "after" would have nothing to be compared to,
 *      and the module could report success while having changed nothing.
 *   3. Clears the system-call flag on the session.
 *   4. Queries again and REPORTS the difference. The caller decides what to
 *      believe; the module never claims success on its own.
 *
 * WHAT IT DELIBERATELY DOES NOT DO
 *
 *   - It does not patch code, and it does not touch the IDT, so it cannot
 *     produce the 0x139 / 0x7F family this tree has already paid for.
 *   - It does not create a logger. Creating one is a much larger change to the
 *     system's tracing configuration and its side effects outlive the driver.
 *   - It does not assume it worked. The restore path puts back exactly the
 *     flags it read, and if it never read them it refuses to restore rather
 *     than guessing.
 *
 * REFUSAL REASONS ARE FIRST-CLASS
 *   Every failure names itself in yghv_etw_reason_t. The project's rule is that
 *   a refusal with no reason code is indistinguishable from a feature that was
 *   never called, and that has cost this tree several rounds already.
 */
#ifndef YGHV_ETW_H
#define YGHV_ETW_H

#include <ntddk.h>
#include <stdint.h>

/* What happened. 0 is success; every other value is a distinct refusal. */
typedef enum _YGHV_ETW_REASON {
    YGHV_ETW_OK            = 0,
    YGHV_ETW_IRQL          = 1,   /* not at PASSIVE -- the trace control path blocks */
    YGHV_ETW_NO_ENTRY      = 2,   /* the control entry point could not be resolved */
    YGHV_ETW_NO_SESSION    = 3,   /* the CKCL session is not active on this machine */
    YGHV_ETW_QUERY_FAIL    = 4,   /* the baseline read failed */
    YGHV_ETW_UPDATE_FAIL   = 5,   /* the write was refused */
    YGHV_ETW_VERIFY_FAIL   = 6,   /* the write was accepted but the flag is still set */
    YGHV_ETW_NO_BASELINE   = 7,   /* restore asked for with nothing saved */
    YGHV_ETW_BAD_ARG       = 8
} yghv_etw_reason_t;

/*
 * The readings a caller gets back. Every field is a measurement, not a claim:
 *   flags_before / flags_after  what the session reported, twice
 *   changed                     how many bits actually differ
 *   reason                      why the call ended the way it did
 *   updates                     how many times this module has asked for an update
 *   queries                     how many times it has asked for a state read
 *   restores                    how many times it put the baseline back
 */
typedef struct _YGHV_ETW_STATE {
    uint64_t flags_before;
    uint64_t flags_after;
    uint64_t changed;
    uint64_t reason;
    uint64_t updates;
    uint64_t queries;
    uint64_t restores;
    uint64_t entry_va;
} yghv_etw_state_t;

/* Resolve the entry point once. Idempotent. Returns 1 on success. */
int yghv_etw_init(void);

/* Read the session's current flags. Returns a yghv_etw_reason_t. */
int yghv_etw_query(uint64_t *flags_out);

/*
 * Baseline + clear the system-call flag + re-read.
 * mode 0 = clear the system-call flag, 1 = restore the saved baseline.
 * Returns a yghv_etw_reason_t and fills *state.
 */
int yghv_etw_apply(int mode, yghv_etw_state_t *state);

/* Counters for the unload readout. */
void yghv_etw_stats(uint64_t *updates, uint64_t *queries, uint64_t *restores,
                    uint64_t *last_reason);

/*
 * 9.765: the RAW status of the last trace-control call, as a number.
 *
 * "QUERY_FAIL" says a call was refused; it does not say why, and the answers
 * differ in kind: STATUS_INVALID_PARAMETER means our buffer is wrong,
 * STATUS_WMI_INSTANCE_NOT_FOUND means the session does not exist on this
 * machine, and STATUS_ACCESS_DENIED means the session exists and we may not
 * touch it. The first on-machine run of this module answered reason=4 with no
 * further information, which cost a structural review of WNODE_HEADER that a
 * single NTSTATUS would have aimed in one step.
 */
uint64_t yghv_etw_last_status(void);

#endif /* YGHV_ETW_H */
