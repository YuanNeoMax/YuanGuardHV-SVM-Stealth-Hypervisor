/*
 * mem_view.h — Tier 4.1 + 4.3: split-view memory and cross-process aliasing.
 *
 * What these are
 * --------------
 * 4.1 split-view: the SAME guest-physical page presents DIFFERENT content
 *     depending on who is looking. The target sees its real frame; a
 *     detector (or our own reader) sees a decoy frame.
 *
 * 4.3 aliasing: process A's VA is made to point at process B's frame —
 *     established unilaterally, with no IPC, no shared section, no handle,
 *     and without either process being told.
 *
 * Both reduce to the same primitive, and 9.311 proved it works on this CPU:
 * rewriting an NPT entry so a GPA resolves to a different SPA IS observed by
 * the guest. (9.297/9.298's "NPT translations ignore software flushes" finding
 * was about PERMISSION flips; address remaps behave differently — measured.)
 *
 * How the view is selected
 * ------------------------
 * The NPT base is per-VCPU (VMCB ControlArea.NCr3). Switching it per-VCPU is
 * a whole-table switch, which is too coarse for "who is reading". Instead:
 *
 *   - The MAIN NPT carries the real mapping.
 *   - The ALT NPT carries the decoy mapping for the same GPA.
 *   - A VMEXIT hook picks the NPT for the next run based on the guest's CR3:
 *     if CR3 belongs to a registered "observer" process, run on ALT;
 *     otherwise run on MAIN.
 *
 * The switch happens at VMRUN, so it costs one store per exit, not per
 * access. That is the only way to do this without a per-access hook.
 *
 * Honest limits
 * -------------
 *   - The choice is per-CORE, not per-access: if the target and an observer
 *     run on the same core in the same time slice, the last VMRUN wins. For
 *     the intended use (detector runs in its own process, usually its own
 *     time slice) this is fine; it is NOT instruction-granular.
 *   - 9.311's remap works, but whether a GPA->SPA change is picked up WITHOUT
 *     a TLB flush depends on the CPU not having the old translation cached.
 *     We therefore flush the relevant entry (INVLPGA for the GVA, or a full
 *     flush) when a view is installed — the same mechanism the C-line guard
 *     abandoned for permissions, but remaps are re-read (9.311).
 */
#ifndef YGHV_MEM_VIEW_H
#define YGHV_MEM_VIEW_H

#include "svm_defs.h"
#include <ntddk.h>
#include "mem_pte.h"

#define YGHV_VIEW_MAX_OBSERVERS  8
#define YGHV_VIEW_MAX_PAGES      32

/* One split page: a GPA whose SPA differs between the two views. */
typedef struct {
    uint64_t gpa;          /* guest physical page (page-aligned) */
    uint64_t real_spa;     /* what the target sees (main NPT) */
    uint64_t decoy_spa;    /* what observers see (alt NPT) */
    volatile LONG active;
} yghv_view_page_t;

/* Diagnostics */
typedef struct {
    uint64_t pages;            /* split pages installed */
    uint64_t observers;        /* observer CR3s registered */
    uint64_t switches_to_alt;  /* times a run was started on the decoy view */
    uint64_t switches_to_main;
    uint64_t installs;
    uint64_t failures;
    /* 9.683: the two numbers that would have explained a silent split refusal. */
    uint64_t not_ready;        /* splits refused because the view was down */
    uint64_t lazy_init;        /* splits that brought the view up themselves */
} yghv_view_stats_t;

/*
 * Bring the split view up. Clones the main NPT into the alt table (identity),
 * so the alt starts as an exact copy and only the split pages differ.
 * PASSIVE_LEVEL. Returns 1 on success.
 */
int yghv_view_init(void);

void yghv_view_stop(void);
int  yghv_view_ready(void);

/*
 * Split one GPA: real_spa for everyone, decoy_spa for registered observers.
 *
 * Requires yghv_view_init() first. PASSIVE_LEVEL.
 * Returns 1 on success.
 */
int yghv_view_add(uint64_t gpa, uint64_t real_spa, uint64_t decoy_spa);

/*
 * 9.683: WHY the split said no.
 *
 * yghv_view_add() answers 0/1, and measured on 9.680 that 0 could mean any of
 * seven things -- the one that actually happened (the view was never up) did not
 * even move the failure counter. This variant hands the reason back so a probe
 * can print it instead of "split refused".
 *
 * It also brings the view up itself when it is down: yghv_view_init() only
 * flips g_view_up after confirming the alt table exists (no allocation), and a
 * caller that has to send op 0 first is a caller that will forget.
 */
#define YGHV_VIEW_ADD_OK          0
#define YGHV_VIEW_ADD_NOT_READY   1   /* no alt NPT at all -- see protect init */
#define YGHV_VIEW_ADD_BAD_ARG     2   /* gpa or decoy is 0 */
#define YGHV_VIEW_ADD_IRQL        3   /* not PASSIVE */
#define YGHV_VIEW_ADD_FOREIGN     4   /* decoy is not a frame we own */
#define YGHV_VIEW_ADD_FULL        5   /* 32 split slots in use */
#define YGHV_VIEW_ADD_MAIN_FAIL   6   /* identity remap in MAIN failed */
#define YGHV_VIEW_ADD_ALT_FAIL    7   /* decoy remap in ALT failed */
int yghv_view_add_ex(uint64_t gpa, uint64_t real_spa, uint64_t decoy_spa, uint64_t *why);

/* Remove a split page (restores identity in both tables). */
int yghv_view_remove(uint64_t gpa);

/* Register a process (by CR3) as an observer: it sees decoy pages. */
int yghv_view_add_observer(uint64_t cr3);
int yghv_view_remove_observer(uint64_t cr3);

/*
 * Called from the VMEXIT path (or a per-core callback) to decide which NPT
 * the next run should use, given the guest's current CR3.
 *
 * Returns the NPT base PA to program into VMCB ControlArea.NCr3.
 * Lock-free (the island constraint): reads only nonpaged arrays.
 */
uint64_t yghv_view_pick_ncr3(uint64_t guest_cr3);

/* The two table bases (0 if not ready). */
uint64_t yghv_view_main_pa(void);
uint64_t yghv_view_alt_pa(void);

void yghv_view_stats_get(yghv_view_stats_t *out);
void yghv_view_stats_reset(void);

/*
 * 9.633: compare the MAIN and ALT leaves for one GPA.
 *
 * Returns 1 when the read succeeded (whether or not the tables differ), 0 when
 * the view is not up or the GPA is unusable. out[2]/out[3] are the two frames,
 * out[4]/out[5] their present bits, and out[6] is the DIFFERENCE -- kept in its
 * own slot because "the tables are identical" is a legitimate answer that must
 * not look like a failure. PASSIVE_LEVEL.
 */
int yghv_view_diff(uint64_t gpa, uint64_t *out);

/*
 * 9.637 (P0-a): FRAME OWNERSHIP.
 *
 * The 0x1C7 bugchecks (three of them: 19:56, 21:00 and 00:05 on 2026-11-21/22)
 * all reduce to one sentence from the store's own verifier -- "chunk heap
 * buffer's hash doesn't match" -- which can only happen if something OTHER than
 * the store wrote that frame. A decoy frame that gets freed while an ALT leaf
 * still points at it is exactly that: the store recycles the frame, the guest's
 * ALT view still resolves to it, and the next write lands in the store's data.
 *
 * So a decoy must be a frame THIS DRIVER allocated and still holds. Callers
 * register the frame here when they allocate it and release it only after the
 * split is removed.
 *
 * yghv_view_allow_foreign() is the deliberate escape hatch for the manual
 * "split this page to this frame" test path -- off by default, and a refused
 * add is counted in stats.failures so a silent regression cannot hide.
 */
int  yghv_view_own_frame(uint64_t spa, uint32_t tag);
int  yghv_view_disown_frame(uint64_t spa);
int  yghv_view_is_owned(uint64_t spa);
void yghv_view_allow_foreign(int allow);
int  yghv_view_foreign_allowed(void);
uint64_t yghv_view_owned_count(void);
uint64_t yghv_view_refusals(void);

/*
 * 9.637 (P0-b): AN OBSERVER HAS A LIFETIME.
 *
 * Registering a bare CR3 was the second half of the same defect: a CR3 belongs
 * to a process, and when the process dies its CR3 is handed to the next one.
 * Measured during the 9.636 probe: to_alt kept climbing for a process that had
 * already exited (2400 hits), i.e. the pick was honouring a dead address space.
 * Every registration therefore carries the pid that owns it, the process-exit
 * notify removes it, and pick() skips an entry marked dead even if the removal
 * has not run yet.
 *
 * pid 0 means "legacy / unnamed registration": still honoured (the manual test
 * path uses it), never subject to the dead flag.
 */
int yghv_view_add_observer_pid(uint64_t cr3, uint64_t pid);
int yghv_view_pid_exit(uint64_t pid);
int yghv_view_observer_at(int index, uint64_t *cr3, uint64_t *pid, uint64_t *dead);

#endif /* YGHV_MEM_VIEW_H */
