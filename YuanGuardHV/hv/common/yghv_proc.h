/*
 * yghv_proc.h -- process and thread control on top of the derived offsets (9.591).
 *
 * WHY THIS FILE EXISTS AS A SEPARATE MODULE
 *   yghv_offsets.c answers "where is the field". mem_engine.c answers "move
 *   these bytes". Neither of them is allowed to decide POLICY -- what may be
 *   suspended, whose protection byte may be rewritten, which process may be
 *   unlinked from the list. Putting the policy here, behind one entry point,
 *   means the rules are in one place that can be read in a sitting, and the
 *   IOCTL dispatcher stays a switch that validates its buffer and calls in.
 *
 * WHAT IS DERIVED VS WHAT IS ASSUMED HERE
 *   Every EPROCESS field this file touches comes from g_yghv_off through the
 *   accessors in yghv_nt.h. A field that was not derived reads as 0 and every
 *   accessor returns NULL, so a build where the probe failed disables the
 *   feature instead of writing to the object header.
 *
 *   The ONE thing that is not in the offset table is DirectoryTableBase, at
 *   KPROCESS+0x028. It is used the same way existing call sites use it
 *   (control_device.c:500, :551, :569, :922 and protect.c), so it is a
 *   convention already established in this tree rather than a new guess.
 *
 * IRQL: PASSIVE_LEVEL. Every entry point here does handle-based work
 *   (ZwOpenProcess, ZwQueryInformationThread, pool allocation) and several of
 *   them wait. The IOCTL dispatcher already runs at PASSIVE.
 */
#ifndef YGHV_PROC_H
#define YGHV_PROC_H

#include <ntddk.h>
#include <stdint.h>
#include "yghv_nt.h"

/*
 * One dispatch entry point. `in` is the raw METHOD_BUFFERED request (the
 * caller has already checked in_len), `out` the same buffer, and *info the
 * byte count to report back. Returns the NTSTATUS for the IRP.
 */
NTSTATUS yghv_proc_dispatch(const void *in, ULONG in_len,
                            void *out, ULONG out_len, ULONG *info);

/*
 * Find the two field pairs that no export can tell us: ETHREAD.ThreadListEntry
 * with EPROCESS.ThreadListHead, and EPROCESS.Token. Runs AFTER
 * yghv_offsets_init(), because the probes read through the accessors that one
 * fills in. Returns the number of probes that succeeded; 0 means the features
 * built on them report "not implemented" instead of guessing.
 *
 * It lives here rather than in yghv_offsets.c to keep the dependency one-way:
 * offsets knows nothing about proc.
 */
int yghv_proc_init(void);

/* 9.663: callback addresses, for the "is our registration still there" scan. */
uint64_t yghv_proc_notify_ex_addr(void);
uint64_t yghv_proc_notify_thread_addr(void);
uint64_t yghv_proc_notify_image_addr(void);

/* 9.664: load-image callback counters. Returns 1 when the hook is installed. */
int yghv_proc_image_stats(uint64_t *events, uint64_t *pid, uint64_t *base,
                          uint64_t *size);

/* Release every APC and event this module still owns. Called at unload so a
 * frozen thread is never left waiting on an event inside a dead image. */
void yghv_proc_cleanup(void);

/* 9.608b: unregister the thread-notify callback. MUST be called during unload,
 * before the image can go away -- the kernel calls that callback from
 * PspExitThread, and a registered callback outliving its driver is 0xCE. */
void yghv_proc_thread_notify_off(void);

/* Diagnostics: [0] ops [1] fails [2] freezes [3] thaws [4] injects
 *               [5] hides  [6] steals [7] terminates */
void yghv_proc_stats(uint64_t *out);

/*
 * 9.620: the newer counters, kept out of yghv_proc_stats so the offsets that
 * function already publishes do not move.
 *   [0] process events pushed   [1] terminates that a forced retry won
 *   [2] 1 = the Ex notify variant is live   [3] 1 = any variant is live
 *   [4] image-name rewrites
 */
void yghv_proc_stats2(uint64_t *out);

/* error codes reported in out[1] when out[0] == 0 */
#define YGHV_PROC_E_OK         0
#define YGHV_PROC_E_BAD_ARG    1
#define YGHV_PROC_E_NO_TARGET  2
#define YGHV_PROC_E_OFFSETS    3
#define YGHV_PROC_E_DENIED     4
/* 5: token hand-off refused. A token field is an EX_FAST_REF whose nibble is
 * a borrower count, not a reference the object manager knows about; writing it
 * by hand over-decrements the token and bugchecks 0x18 later, in PspReaper,
 * with no frame of ours on the stack. Read still works; write never will. */
#define YGHV_PROC_E_TOKEN_UNSAFE 5

/*
 * 9.692 -- the active process list as PIDS, for callers that need to know which
 * address spaces exist rather than what is inside one of them.
 *
 * The list walk used to exist only inside the snapshot op. A reverse physical
 * page lookup needs the same walk with a different reply shape, and a second
 * copy of the list arithmetic would be a second place for the filter documented
 * in yghv_proc.c above yghv_proc_sane() to empty the list without anyone
 * noticing.
 *
 * Returns the number of pids written (<= max). *walked_out receives the number
 * of list nodes VISITED: a caller that sees three pids and three nodes knows the
 * system is small, while three pids and four thousand nodes means the walk is
 * reading something that is not a process list. Nodes whose pid reads 0 or
 * >= 0x100000 are visited but not written: an untrustworthy pid cannot be
 * handed to PsLookupProcessByProcessId, which is the only thing this list is
 * for.
 */
int yghv_proc_pids(uint64_t *pids, uint32_t max, uint32_t *walked_out);

#endif /* YGHV_PROC_H */
