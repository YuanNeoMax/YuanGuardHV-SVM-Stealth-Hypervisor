/*
 * yghv_tlb.h -- 9.734: what our OWN TLB invalidations actually did.
 *
 * WHAT THIS IS NOT
 *   Not an interceptor. INVLPG and INVLPGA are NOT intercepted in the VMCB
 *   (measured: svm_defs.h defines SVM_INTERCEPT_INVLPG/INVLPGA, but
 *   yghv_core.c never sets those bits in general1_intercepts), so the
 *   SVM_EXIT_INVLPG / SVM_EXIT_INVLPGA cases in vmexit.c are DEAD CODE today.
 *
 *   Turning those intercepts on would VMEXIT on every guest TLB invalidation --
 *   Windows does that many thousands of times a second, and the cost lands on
 *   every core. Not worth it to answer a question this file answers for free.
 *
 * WHAT THIS IS
 *   A counter on the invalidations WE issue. There are exactly two call sites in
 *   the tree today (one INVLPGA in protect.c, one INVLPG in mem_selfmap.c), and
 *   are places where a stale translation means a wrong answer rather than a slow
 *   one. Recording them answers the question that matters when a mapping change
 *   does not take effect: did we actually invalidate, and with which ASID / VA?
 *
 *   A zero here after a mapping change IS the finding -- it says the flush never
 *   ran, which is a different bug from "the flush ran and did not work", and
 *   those two look identical from the outside.
 */
#ifndef YGHV_TLB_H
#define YGHV_TLB_H

/*
 * 9.734 -- NO <ntifs.h> HERE, and it is not an oversight.
 *
 * Including it from a header pulled ntifs.h into mem_selfmap.c AFTER ntddk.h had
 * already defined PEPROCESS/PETHREAD, and clang-cl stopped the build with
 * "typedef redefinition with different types ('struct _KPROCESS *' vs
 * 'struct _EPROCESS *')". A header that only declares plain-integer interfaces
 * has no business dragging the kernel's type soup into every translation unit
 * that includes it.
 */
#include <stdint.h>

void yghv_tlb_note_invlpg(uint64_t va);
void yghv_tlb_note_invlpga(uint64_t va, uint32_t asid);

/* Fills 8 qwords:
 *   [0] invlpg count    [1] invlpga count
 *   [2] last invlpg va  [3] last invlpga va
 *   [4] last invlpga asid
 *   [5] distinct asids seen   [6] bitmap of asids 0..31   [7] reserved
 */
void yghv_tlb_stats(uint64_t *o);

#endif