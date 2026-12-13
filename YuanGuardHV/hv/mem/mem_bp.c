/*
 * mem_bp.c — Tier 4.4: instruction-level access control.
 * See common/mem_bp.h for the three mechanisms and when to use which.
 */

#include "mem_bp.h"
#include "protect.h"
#include "npt.h"
#include "common/mem_engine.h"
#include "mem_pa.h"

/* 9.373: the NPT manager, defined in main.c. Declared here the way multi_core.c
 * does it; there is no header that exports it. */
extern npt_mgr_t g_npt;

/*
 * 9.360: compile-time assert. A negatively-sized array fails the BUILD with a
 * line and a number, which is the form that reads clearly in a build log.
 */
#define YGHV_STATIC_ASSERT_BP(cond, tag) \
    typedef char yghv_assert_##tag[(cond) ? 1 : -1]


/* 9.355: mem_bp.c has its own include scheme, so this is declared directly
 * rather than by including common/yghv_guard.h (which pulls <ntddk.h> in the
 * wrong order and redefines PEPROCESS — measured when wiring the hv translation unit).
 * Used to refuse arming a page when the breakpoint registry itself is hidden. */
extern int yghv_guard_is_hidden(uint64_t gpa);

/*
 * 9.637 (P0-c): the view module's frame registry, declared the same way and for
 * the same reason. The shadow frame an INT3 breakpoint splits its page onto must
 * be a frame the view layer knows we own -- see the note at the allocation site.
 */
extern int yghv_view_own_frame(uint64_t spa, uint32_t tag);
extern int yghv_view_disown_frame(uint64_t spa);

/*
 * 9.588 (P1-1): the hardware half of DR mode lives in yghv_hv.cpp.
 *
 * DR mode needs three things this file cannot do on its own: a writer for the
 * per-core VMCB Dr7 L0-L3 bits, a writer for the PHYSICAL DR0-DR3 (SVM keeps no
 * Dr0-DR3 in the VMCB, so the addresses can only live in the registers), and a
 * #DB path that recognises the B0-B3 bits. All three are in the 206-B unit,
 * the only translation unit that can walk the cores.
 *
 * Compiled out of every non-206 build, exactly like the other yghv_hv_*
 * symbols in protect.c and control_device.c: without the guard the default
 * build fails to link (LNK2019) instead of silently arming nothing.
 */
#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
extern int yghv_hv_dr7_apply_all(void);
#define YGHV_BP_DR_HW() yghv_hv_dr7_apply_all()
/*
 * 9.670: the #BP intercept policy flag. This is now the ONLY door into that
 * intercept, because yghv_hv_bp_int3_apply_all() is disabled (9.374) and the
 * per-core edge in yghv_hv.cpp applies the flag on its own VMCB. Setting
 * it here therefore needs no core walk and cannot repeat the 0x139.
 */
extern int yghv_hv_bp_int3_intercept(UINT32 on);
#define YGHV_BP_INT3_POLICY(on) yghv_hv_bp_int3_intercept(on)
#else
#define YGHV_BP_DR_HW() (0)
#define YGHV_BP_INT3_POLICY(on) (0)
#endif

/*
 * 9.344: put this table on a page of its OWN.
 *
 * THIS IS THE THIRD TIME the same mistake appeared, and the fix is structural
 * rather than another special case.
 *
 * 9.339 fixed it for HASHING: .bss packs unrelated globals into one page, so a
 * whole-page hash reported changes from its neighbours and a whole page could
 * not be hidden without removing them too. Hashing was narrowed to the object's
 * bytes — but HIDING was still per-PAGE, and the 15th crash was exactly that:
 *
 *     yghv_mem_read+0x2A: lock cmpxchg [yghv_g25+0x2fed8], ecx
 *                         0x2fed8 = g_engine_sel
 *
 *   g_engine_sel shares page 0x2F000 with g_view_pages, so hiding the view table
 *   removed the engine selector — a counter yghv_mem_read touches on every call.
 *   Measured: page 0x2F000 held 62 symbols, 0x33000 held 12, 0x35000 held 22.
 *
 * Alignment + padding gives each table its own page, so "hide this object" and
 * "hide this page" become the same statement. Only after that is hiding our own
 * tables a well-defined operation at all.
 *
 * The array is not accessed through a pointer: every use in this file and the
 * extern declarations elsewhere keep compiling unchanged, and DECLSPEC_ALIGN
 * plus the padding forces the layout.
 */
/*
 * 9.360: PAGE-EXACT PLACEMENT, and the assertion that keeps it.
 *
 * DECLSPEC_ALIGN(4096) alone aligns the START, not the SIZE. Measured on the map:
 *
 *     g_bp @ 0x37000, next symbol @ 0x37E00   -> 3584 bytes used, 512 spare
 *     page 0x37000 held g_bp (HOT) AND g_dr_shadow, g_dbg_args,
 *         g_bp_fail_mode/irql/engine (COLD)
 *     page 0x38000 held g_bp_refusals (HOT) AND g_bp_fail_split/table/perm/...
 *
 * The linker fills spare space with whatever fits, and the result is a HOT
 * variable sharing a page with COLD ones. That matters here specifically: the
 * whole point of hot/cold separation is that hiding a HOT page must not remove
 * COLD state that the same fault path needs. A 512-byte gap silently defeats it.
 *
 * The fix is to make each region occupy EXACTLY one page, so there is no spare
 * space and the linker has nothing to put there. A union of the array and a
 * page-sized byte array does it: the union takes the size of its largest member
 * and the alignment of its strictest one, so 4096-aligned + 4096 bytes means the
 * object IS the page.
 *
 * The assertions below are the part that keeps it true -- they fail the BUILD,
 * with a number, rather than leaving a page-sharing condition for a machine to
 * find. Same discipline as 9.347/9.358: the earlier occurrences of this mistake
 * were each paid for with a crash or a hang.
 */
typedef union {
    yghv_bp_t entries[YGHV_BP_MAX];
    uint8_t   page[4096];
} yghv_bp_pageregion_t;

DECLSPEC_ALIGN(4096) static yghv_bp_pageregion_t g_bp_region;
DECLSPEC_ALIGN(4096) static yghv_bp_pageregion_t g_bp_region_pad;   /* separation */

#define g_bp  (g_bp_region.entries)

YGHV_STATIC_ASSERT_BP(sizeof(g_bp) <= 4096, g_bp_fits_one_page);
YGHV_STATIC_ASSERT_BP(sizeof(g_bp_region) == 4096, g_bp_is_exactly_one_page);

/* ============================================================================
 * 9.373: SHADOW FRAMES for INT3 mode - one page per slot, indexed by slot.
 * ==========================================================================*/

/*
 * WHY THIS EXISTS
 *
 * The #BP handler has to make the ORIGINAL instruction execute. The old way was
 * to write the original byte back into the guest frame with yghv_pa_write(), and
 * then #DB wrote 0xCC again. Semantics were right and the mechanism was wrong:
 * yghv_pa_write builds an MDL and calls MmMapLockedPagesSpecifyCache, which may
 * BLOCK, from inside a #BP exit at DISPATCH with GIF=0.
 *
 * Measured: one breakpoint firing once was fine. The same 0xCC executed at 20 Hz
 * produced 0x139 MISSING_GSFRAME_STACKPTR_ERROR and a reboot.
 *
 * The replacement writes no memory at all. Each INT3 slot gets a shadow frame
 * that holds the page WITH the original byte already in place; the handler only
 * flips the NPT leaf to the shadow (npt_map_page - pure arithmetic, the same
 * primitive yghv_guard_decoy_bare already uses from the island), and #DB flips it
 * back. The instruction executes against real bytes, so the breakpoint keeps
 * firing: no semantic loss.
 *
 * WHY A SEPARATE TABLE: putting shadow_pa in yghv_bp_t made g_bp exceed its
 * one-page assertion (64 slots x 8 bytes). The assertion fired at BUILD time,
 * which is exactly its job - the alternative would have been a page that spills
 * into a neighbour the guard later hides.
 */
typedef union {
    uint64_t pa[YGHV_BP_MAX];        /* slot -> shadow frame physical address */
    uint8_t  page[4096];
} yghv_bp_shadow_region_t;

DECLSPEC_ALIGN(4096) static yghv_bp_shadow_region_t g_bp_shadow;
DECLSPEC_ALIGN(4096) static yghv_bp_shadow_region_t g_bp_shadow_pad;  /* separation */

#define g_shadow_pa (g_bp_shadow.pa)

/* The VAs of the same allocations, needed to free them. Kept in its own page for
 * the same reason the PA table is: g_bp is asserted to be exactly one page. */
typedef union {
    void *va[YGHV_BP_MAX];
    uint8_t page[4096];
} yghv_bp_shadowva_region_t;

DECLSPEC_ALIGN(4096) static yghv_bp_shadowva_region_t g_bp_shadow_va;
DECLSPEC_ALIGN(4096) static yghv_bp_shadowva_region_t g_bp_shadow_va_pad;

#define g_bp_shadow_va (g_bp_shadow_va.va)
/* 9.674: defined further down (one release path for every slot owner). */
static void yghv_bp_release_shadow(int slot);

YGHV_STATIC_ASSERT_BP(sizeof(yghv_bp_shadowva_region_t) == 4096,
                      bp_shadowva_is_exactly_one_page);

YGHV_STATIC_ASSERT_BP(sizeof(yghv_bp_shadow_region_t) == 4096,
                      bp_shadow_is_exactly_one_page);
/*
 * ============================================================================
 * 9.359: HOT / COLD SEPARATION.
 *
 * WHY THIS EXISTS, AND WHY IT IS NOT COSMETIC.
 *
 * The guard layer can hide a page of ours by clearing PRESENT in the NPT. Our
 * own next access then faults, the NPF handler recognises the RIP as ours, serves
 * the real frame for one instruction, and the #DB handler re-hides. That works —
 * measured — for pages read from IOCTL context.
 *
 * It does NOT work for a page read from inside the NPF handler itself, and the
 * measurement that settled it was isolating one variable:
 *
 *     hidecore excludes g_bp  ->  breakpoint cycle after hiding PASSES
 *     hidecore includes g_bp  ->  the bp trigger HANGS (driver still answering)
 *
 * The earlier explanation I wrote for this ("the hot path takes a nested VMEXIT
 * round trip") was DISPROVED by the counters: probes stayed at 0, so the guard
 * branch is never entered, so those reads never fault at all. The mechanism that
 * does fit the measurement:
 *
 *     mem-bp add runs from IOCTL (guest mode) and writes g_bp[]; when the page is
 *     hidden those writes land in the decoy and are discarded. The LAST step of
 *     the add clears WRITABLE on the target page, and THAT call runs at PASSIVE,
 *     so it succeeds. The page is then armed with no registered breakpoint. Every
 *     guest write faults, yghv_bp_on_npf finds nothing to match (its g_bp reads
 *     see the same discarded decoy), returns 0, and the fault falls through to
 *     "reflect as PF" — so the guest retries forever.
 *
 *     9.355 added a refusal for exactly that state (-11). This is the other half:
 *     make the state impossible by not letting the two halves of a breakpoint live
 *     on the same page.
 *
 * THE SPLIT.
 *
 * Everything the island reads goes on ONE page, aligned so nothing else shares it:
 *
 *     g_bp        the registry        yghv_bp_find, yghv_bp_on_npf/int3/dr
 *     g_bp_count  slot count          same
 *     g_head      ring write index    yghv_bp_record
 *     g_tail      ring read index     same
 *     g_bp_hits       hit counters    same
 *     g_bp_refusals
 *     g_bp_recorded
 *     g_bp_missed
 *     g_bp_seq
 *     g_ring      the hit records     same
 *
 * Everything only IOCTL context reads stays elsewhere (unaligned, packed):
 * the per-stage failure counters, the DR shadow bank, g_dbg_args.
 *
 * WHY THIS MAKES HIDING g_bp POSSIBLE: the registry and the counters that decide
 * what to do about a fault now move together. There is no cold state on that page
 * whose arming could disagree with the registry's visibility — which is what
 * produced the "armed page with no breakpoint" state above.
 *
 * NOTE ON WHAT IS STILL NOT SOLVED: the NPF handler reading a hidden page is
 * still a fault the handler must serve, and whether THAT is safe for g_bp is
 * exactly what the soak must decide. The split removes the arming/registration
 * divergence; it does not by itself prove the hot read path survives hiding.
 * ============================================================================
 */

/* ---- HOT: read from inside the NPF / #DB / #BP handlers ---- */
/* Hit ring: 6 qwords per entry (single-producer: island appends, PASSIVE drains). */
#define YGHV_BP_RING 128

/*
 * 9.360: the hot scalars are ONE page-exact region, not nine aligned scalars.
 *
 * Declaring each as DECLSPEC_ALIGN(4096) aligns it but does not pad it: a 4-byte
 * counter still leaves 4092 bytes for the linker to fill, and measured, it filled
 * them with COLD state. page 0x38000 held g_bp_refusals (HOT, read by the NPF
 * handler on every breakpoint hit) together with g_bp_fail_split, g_bp_fail_table,
 * g_bp_fail_perm, g_bp_fail_va, g_bp_fail_patch, g_bp_fail_drslot and g_dr_used.
 *
 * Grouping them into one union member set makes the region exactly one page, so
 * hot and cold cannot be interleaved by the linker at all. The assertion below
 * fails the BUILD if the struct ever outgrows a page, because the failure that
 * follows (hiding a hot page removes cold state the same fault path needs) has
 * already cost this project a hang.
 */
typedef struct {
    volatile LONG   head;
    volatile LONG   tail;
    volatile LONG   bp_count;
    volatile LONG64 bp_hits;
    volatile LONG64 bp_refusals;
    volatile LONG64 bp_recorded;
    volatile LONG64 bp_missed;
    volatile LONG64 bp_seq;
} yghv_bp_hot_t;

typedef union {
    yghv_bp_hot_t s;
    uint8_t       page[4096];
} yghv_bp_hot_region_t;

/* ring stride stays 6 qwords per entry; the array is padded to whole pages */
#define YGHV_BP_RING_QWORDS (YGHV_BP_RING * 8)

typedef union {
    uint64_t ring[YGHV_BP_RING_QWORDS];
    uint8_t  page[sizeof(uint64_t) * YGHV_BP_RING_QWORDS];
} yghv_bp_ring_region_t;

/*
 * 9.360: THE HOT REGION IS TWO PAGES, and the assertion is what found that out.
 *
 * The first attempt put the scalars AND the hit ring in one struct with a single
 * page assertion. It failed the BUILD:
 *
 *     error: 'yghv_assert_bp_hot_fits_one_page' declared as an array with a
 *            negative size
 *
 * The ring is YGHV_BP_RING * 6 qwords = 128 * 6 * 8 = 6144 bytes, one and a half
 * pages before the scalars are counted. So "hot state" cannot be one page, and
 * pretending otherwise would have left the ring's second half sharing a page with
 * whatever the linker put there — the exact condition this separation exists to
 * prevent. The assertion caught a design error in the code that was supposed to
 * fix design errors, which is the most useful thing a new assertion can do.
 *
 * The split that matches reality:
 *
 *   PAGE A  the scalars the handlers read on every fault: head, tail, bp_count,
 *           the hit/refusal/recorded/missed counters, the sequence number.
 *   PAGE B  the hit ring, rounded UP to whole pages so its tail leaves no spare
 *           bytes: 128 * 8 qwords = 1024 * 8 = 8192 = exactly two pages.
 *
 * yghv_bp_record still writes e[0..5] per entry; the extra two qwords per entry
 * are padding that exists so the region ends on a page boundary.
 */
DECLSPEC_ALIGN(4096) static yghv_bp_hot_region_t  g_hot;
DECLSPEC_ALIGN(4096) static yghv_bp_ring_region_t g_ring_region;
DECLSPEC_ALIGN(4096) static yghv_bp_hot_region_t  g_hot_pad;   /* separation */
DECLSPEC_ALIGN(4096) static yghv_bp_ring_region_t g_ring_pad;  /* separation */

#define g_head         (g_hot.s.head)
#define g_tail         (g_hot.s.tail)
#define g_bp_count     (g_hot.s.bp_count)
#define g_bp_hits      (g_hot.s.bp_hits)
#define g_bp_refusals  (g_hot.s.bp_refusals)
#define g_bp_recorded  (g_hot.s.bp_recorded)
#define g_bp_missed    (g_hot.s.bp_missed)
#define g_bp_seq       (g_hot.s.bp_seq)
#define g_ring         (g_ring_region.ring)

YGHV_STATIC_ASSERT_BP(sizeof(yghv_bp_hot_t) <= 4096, bp_hot_fits_one_page);
YGHV_STATIC_ASSERT_BP(sizeof(yghv_bp_hot_region_t) == 4096, bp_hot_is_exactly_one_page);
YGHV_STATIC_ASSERT_BP((sizeof(uint64_t) * YGHV_BP_RING_QWORDS) % 4096 == 0, bp_ring_whole_pages);
YGHV_STATIC_ASSERT_BP(sizeof(yghv_bp_ring_region_t) == sizeof(uint64_t) * YGHV_BP_RING_QWORDS, bp_ring_region_exact);
/* ---- COLD: read only from IOCTL context ---- */
static volatile LONG64 g_bp_fail_irql;
static volatile LONG64 g_bp_fail_engine;
static volatile LONG64 g_bp_fail_split;
static volatile LONG64 g_bp_fail_perm;
static volatile LONG64 g_bp_fail_table;
static volatile LONG64 g_bp_fail_mode;
static volatile LONG64 g_bp_fail_va;
static volatile LONG64 g_bp_fail_drslot;
static volatile LONG64 g_bp_fail_patch;
/*
 * 9.669: WHY A SHADOW SWITCH REFUSED — the #BP chain's blind spot.
 *
 * Measured (9.669 run 1, deployed 9.665): "mem-bp int3" armed on 0x274C2000,
 * the guest fetched the 0xCC, the hit counter moved 13 -> 14 and the breakpoint
 * recorded nothing while shadow_switches stayed 0. yghv_bp_shadow_switch() has
 * five ways to return 0 and every one of them ended in the same silent byte:
 * the #BP was reflected, the target died on its own breakpoint, and the only
 * number the operator could read was "leaf flips = 0".
 *
 * So each refusal names itself now, and fail_shadow carries the last reason in
 * its high half. Encoding of g_bp_shadow_why:
 *   1 the gpa was zero          (the caller could not translate the RIP)
 *   2 no INT3 slot owns the page
 *   3 the slot has no shadow frame
 *   4 npt_split_2mb_to_4kb refused
 *   5 npt_map_page refused
 */
static volatile LONG64 g_bp_shadow_fail;
static volatile LONG   g_bp_shadow_why;

#define BP_SHADOW_REFUSE(why) \
    do { InterlockedExchange(&g_bp_shadow_why, (why)); \
         InterlockedIncrement64(&g_bp_shadow_fail); } while (0)
static volatile LONG64 g_bp_shadow_switches;   /* 9.373: leaf flips done */

/*
 * 9.680: the #BP exit's translation failed while the slot remembered a gpa.
 *
 * The handler used to trust the live walk alone. On 2026-11-22 11:34 the walk
 * returned 0 for a slot that had recorded gpa 0x3ef971000 at arm time, and the
 * handler reflected a #BP for an instruction the guest can never get past -
 * after which the reflect itself took the machine down (see the EventInj note
 * in yghv_hv.cpp).
 *
 * live_miss counts every #BP exit whose walk said 0; arm_gpa_used counts the
 * ones serviced from the arm-time gpa instead. arm_gpa_last keeps the value,
 * so "the exit CR3 is the wrong one" and "the page really was not present" can
 * be told apart by the next dump without a rebuild.
 */
static volatile LONG64 g_bp_live_miss;
static volatile LONG64 g_bp_arm_gpa_used;
static UINT64 g_bp_arm_gpa_last;

/*
 * 9.676: WHERE THE ISLAND LAST GOT TO.
 *
 * A crash inside a #VMEXIT leaves no writable file behind - the trace log is
 * flushed from PASSIVE and the machine is gone before it next runs. What does
 * survive is kernel memory, and a bugcheck writes all of it to MEMORY.DMP. So
 * the island writes ONE integer at each step, and after a crash the dump says
 * which step it never left.
 *
 * The value is written with InterlockedExchange and read with
 * InterlockedCompareExchange(,0,0), so it is safe from any IRQL and needs no
 * lock. Stage numbers are documented at the call sites in yghv_hv.cpp.
 */
static volatile LONG g_bp_island_stage;

void yghv_bp_island_stage(int stage) {
    InterlockedExchange(&g_bp_island_stage, (LONG)stage);
}

int yghv_bp_island_stage_get(void) {
    return (int)InterlockedCompareExchange(&g_bp_island_stage, 0, 0);
}

/* Virtual DR bank (9.327; premise corrected 9.588). The original note claimed
 * the guest's DR0-DR3 accesses were intercepted, so the target saw this bank.
 * That was never true: InterceptDrRead/InterceptDrWrite have no writer and no
 * VMEXIT_DR* case exists anywhere in this tree. The bank is now what the
 * HARDWARE is programmed with - g_dr_shadow[s] goes into a physical DRn and the
 * Ln/RW/LEN bits for it go into every core's VMCB Dr7. See
 * yghv_bp_dr_snapshot below; g_dr_used says which slots are live. COLD. */
static uint64_t g_dr_shadow[YGHV_BP_DR_SLOTS];
static volatile LONG g_dr_used;

uint64_t g_dbg_args[8];   /* 9.327: last bp_add_ex arguments, for diagnosis */

/* ---------- lookup ---------- */

static int yghv_bp_find(uint64_t gpa, uint64_t rip) {
    int i;
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    /*
     * 9.485: DO NOT BOUND THE SCAN BY g_bp_count - IT IS A CENSUS, NOT AN EXTENT.
     *
     * g_bp_count counts LIVE slots. It is incremented on arm and decremented on
     * remove, but the SLOTS ARE NOT COMPACTED: removing a slot in the middle
     * leaves g_bp[1].active = 0 while g_bp[2].active = 1. Scanning `i < n` then
     * looks at fewer slots than exist and NEVER REACHES the ones above the hole.
     *
     * Measured consequence, and it is silent: arm three breakpoints, remove the
     * middle one, and the third stops firing. The table still reports count=2, the
     * lists agree, and nothing anywhere says a breakpoint went dark. A debugger
     * that quietly stops breaking is worse than one that errors.
     *
     * The scan must therefore cover the whole array and decide validity per slot
     * with `active`, which is what every caller already tests anyway.
     */
    /* 9.485: SCAN THE WHOLE ARRAY, NOT `g_bp_count` SLOTS.
     * g_bp_count counts LIVE slots but the array is NOT COMPACTED - removing a
     * slot mid-table leaves a hole, and `i < n` then stops before the slots above
     * it. Measured: arm three, remove the middle one, the third stops firing, and
     * nothing anywhere reports it. Validity is decided per slot with `active`. */
    int n = YGHV_BP_MAX;

    for (i = 0; i < n && i < YGHV_BP_MAX; i++) {
        if (!InterlockedCompareExchange(&g_bp[i].active, 0, 0))
            continue;
        if (g_bp[i].mode != YGHV_BP_MODE_NPF)
            continue;
        if (g_bp[i].gpa == page &&
            (g_bp[i].rip == 0 || g_bp[i].rip == rip))
            return i;
    }
    return -1;
}

int yghv_bp_find_int3(uint64_t va) {
    int i;
    /*
     * 9.485: DO NOT BOUND THE SCAN BY g_bp_count - IT IS A CENSUS, NOT AN EXTENT.
     *
     * g_bp_count counts LIVE slots. It is incremented on arm and decremented on
     * remove, but the SLOTS ARE NOT COMPACTED: removing a slot in the middle
     * leaves g_bp[1].active = 0 while g_bp[2].active = 1. Scanning `i < n` then
     * looks at fewer slots than exist and NEVER REACHES the ones above the hole.
     *
     * Measured consequence, and it is silent: arm three breakpoints, remove the
     * middle one, and the third stops firing. The table still reports count=2, the
     * lists agree, and nothing anywhere says a breakpoint went dark. A debugger
     * that quietly stops breaking is worse than one that errors.
     *
     * The scan must therefore cover the whole array and decide validity per slot
     * with `active`, which is what every caller already tests anyway.
     */
    /* 9.485: SCAN THE WHOLE ARRAY, NOT `g_bp_count` SLOTS.
     * g_bp_count counts LIVE slots but the array is NOT COMPACTED - removing a
     * slot mid-table leaves a hole, and `i < n` then stops before the slots above
     * it. Measured: arm three, remove the middle one, the third stops firing, and
     * nothing anywhere reports it. Validity is decided per slot with `active`. */
    int n = YGHV_BP_MAX;

    for (i = 0; i < n && i < YGHV_BP_MAX; i++) {
        if (!InterlockedCompareExchange(&g_bp[i].active, 0, 0))
            continue;
        if (g_bp[i].mode == YGHV_BP_MODE_INT3 && g_bp[i].va == va)
            return i;
    }
    return -1;
}

int yghv_bp_int3_armed(uint64_t va) {
    return yghv_bp_find_int3(va) >= 0 ? 1 : 0;
}

int yghv_bp_int3_orig(uint64_t va, uint8_t *out) {
    int slot = yghv_bp_find_int3(va);
    if (slot < 0 || !out)
        return 0;
    *out = g_bp[slot].orig_byte;
    return 1;
}

/*
 * 9.680: the GPA the slot recorded when it was ARMED.
 *
 * The #BP exit translates the RIP again to find the page whose leaf holds the
 * shadow frame, and on 2026-11-22 11:34 that translation returned 0 while the
 * slot still knew a perfectly good gpa (0x3ef971000) from arm time. Whatever
 * the reason - a stale exit CR3, or the page being not-present for one
 * instant - the consequence was worse than "no hit": the handler fell through
 * to the reflect branch with our 0xCC still in the page, so the guest was
 * handed a #BP for an instruction it can never get past.
 *
 * This lets the island service the breakpoint from the arm-time gpa instead.
 * The gpa can only be stale if the page was remapped or freed since arm, and
 * arm holds a page reference for the shadow's whole life, so the frame behind
 * it is still ours.
 */
int yghv_bp_int3_gpa(uint64_t va, uint64_t *out) {
    int slot = yghv_bp_find_int3(va);
    if (slot < 0 || !out)
        return 0;
    *out = g_bp[slot].gpa;
    return 1;
}

/*
 * 9.736 -- the shadow frame behind an armed INT3 slot. See mem_bp.h for why the
 * two pages are supposed to differ in exactly one byte, and why nothing checked.
 */
int yghv_bp_shadow_pa_for_va(uint64_t va, uint64_t *out) {
    int slot = yghv_bp_find_int3(va);
    if (slot < 0 || !out)
        return 0;
    /* A zero PA means the arm never got a frame; diffing that against a real
     * page would report 4096 differences and look like a catastrophic copy bug
     * instead of a missing shadow. Refuse by name. */
    if (!g_shadow_pa[slot])
        return 0;
    *out = g_shadow_pa[slot];
    return 1;
}

void yghv_bp_translate_miss(void) {
    InterlockedIncrement64(&g_bp_live_miss);
}

void yghv_bp_translate_arm_gpa(uint64_t gpa) {
    InterlockedIncrement64(&g_bp_arm_gpa_used);
    g_bp_arm_gpa_last = gpa;
}

int yghv_bp_translate_stats(uint64_t *miss, uint64_t *used, uint64_t *last_gpa) {
    if (miss)
        *miss = (uint64_t)InterlockedCompareExchange64(&g_bp_live_miss, 0, 0);
    if (used)
        *used = (uint64_t)InterlockedCompareExchange64(&g_bp_arm_gpa_used, 0, 0);
    if (last_gpa)
        *last_gpa = g_bp_arm_gpa_last;
    return 1;
}

int yghv_bp_is_armed(uint64_t gpa) {
    return yghv_bp_find(gpa, 0) >= 0 ? 1 : 0;
}

/*
 * 9.588 (P1-1): compute the Dr7 value and the four addresses the hardware must
 * be programmed with, from the live table.
 *
 * The only caller is the per-core walk in yghv_hv.cpp. The table is read
 * here rather than there so g_bp stays private to this file.
 *
 * ENCODING, and why each choice is the conservative one:
 *
 *   bit 10         always 1. Architecturally reserved, reads back as 1.
 *   bit 8 (LE)     set when any DATA breakpoint is armed; without LE the data
 *                  comparison is not exact.
 *   Ln    (2n)     local enable, set when slot n is in use. G (2n+1) stays 0 -
 *                  a global enable would survive into a host-side task switch.
 *   R/Wn  (16+4n)  00 execute, 01 write, 11 read-or-write. 10 means r/w in I/O
 *                  space and is not usable for a linear address.
 *   LENn  (18+4n)  always 00 = one byte.
 *
 * LEN is the decision worth spelling out. A data breakpoint compares correctly
 * only when the address is aligned to its length, and the caller hands us a byte
 * address inside an arbitrary instruction or structure - so any length above one
 * is a coin flip on alignment, and a misaligned DR7 write is architecturally
 * UNPREDICTABLE, not merely wrong. One byte is legal at every address, and any
 * store whose range covers that byte still fires, so a target writing a 4-byte
 * field trips it - which is the whole point of mem-bp dr <va> w.
 *
 * Returns the number of slots armed (0 = nothing armed; Dr7 is then the bare
 * 0x400 baseline).
 */
int yghv_bp_dr_snapshot(uint64_t *dr7_out, uint64_t *addr_out) {
    uint64_t dr7 = 0x400;
    uint32_t used;
    int s, i, n = 0, data = 0;

    if (!dr7_out || !addr_out)
        return 0;

    used = (uint32_t)InterlockedCompareExchange(&g_dr_used, 0, 0);

    for (s = 0; s < YGHV_BP_DR_SLOTS; s++) {
        uint32_t kinds = 0;

        addr_out[s] = 0;
        if (!(used & (1u << s)))
            continue;

        addr_out[s] = g_dr_shadow[s];

        /* The kind lives on the entry, not the slot. Find it the way every
         * other DR lookup does: scan the table and judge each slot by its own
         * active flag (9.485 - g_bp_count is a census, not an extent). */
        for (i = 0; i < YGHV_BP_MAX; i++) {
            if (InterlockedCompareExchange(&g_bp[i].active, 0, 0) &&
                g_bp[i].mode == YGHV_BP_MODE_DR &&
                g_bp[i].dr_slot == (uint32_t)s) {
                kinds = g_bp[i].kinds;
                break;
            }
        }

        dr7 |= (1ULL << (s * 2));               /* Ln */

        if (kinds & YGHV_BP_EXEC) {
            /* R/W=00: instruction execution. LEN is ignored for this kind. */
        } else if (kinds & YGHV_BP_READ) {
            dr7 |= (3ULL << (16 + s * 4));      /* R/W=11: read or write */
            data = 1;
        } else {
            dr7 |= (1ULL << (16 + s * 4));      /* R/W=01: write only */
            data = 1;
        }
        n++;
    }

    if (data)
        dr7 |= 0x100;                           /* LE */

    *dr7_out = dr7;
    return n;
}

int yghv_bp_dr_slot_for_va(uint64_t va) {
    int i;
    /*
     * 9.485: DO NOT BOUND THE SCAN BY g_bp_count - IT IS A CENSUS, NOT AN EXTENT.
     *
     * g_bp_count counts LIVE slots. It is incremented on arm and decremented on
     * remove, but the SLOTS ARE NOT COMPACTED: removing a slot in the middle
     * leaves g_bp[1].active = 0 while g_bp[2].active = 1. Scanning `i < n` then
     * looks at fewer slots than exist and NEVER REACHES the ones above the hole.
     *
     * Measured consequence, and it is silent: arm three breakpoints, remove the
     * middle one, and the third stops firing. The table still reports count=2, the
     * lists agree, and nothing anywhere says a breakpoint went dark. A debugger
     * that quietly stops breaking is worse than one that errors.
     *
     * The scan must therefore cover the whole array and decide validity per slot
     * with `active`, which is what every caller already tests anyway.
     */
    /* 9.485: SCAN THE WHOLE ARRAY, NOT `g_bp_count` SLOTS.
     * g_bp_count counts LIVE slots but the array is NOT COMPACTED - removing a
     * slot mid-table leaves a hole, and `i < n` then stops before the slots above
     * it. Measured: arm three, remove the middle one, the third stops firing, and
     * nothing anywhere reports it. Validity is decided per slot with `active`. */
    int n = YGHV_BP_MAX;

    for (i = 0; i < n && i < YGHV_BP_MAX; i++) {
        if (InterlockedCompareExchange(&g_bp[i].active, 0, 0) &&
            g_bp[i].mode == YGHV_BP_MODE_DR && g_bp[i].va == va)
            return (int)g_bp[i].dr_slot;
    }
    return -1;
}

/*
 * 9.588: what the #DB handler needs to know about the breakpoint that fired.
 *
 * yghv_bp_on_dr returns a TABLE INDEX, not a slot number, and the handler needs
 * both: the slot to clear the matching DR6 bit, the kinds to decide whether the
 * breakpoint faulted (execution, needs RF) or trapped (data, done). Neither is
 * derivable from DR6 alone - DR7's R/W field would say "exec" for a slot set to
 * 00, but 00 is also what an unused slot reads as, so it cannot distinguish
 * "unarmed" from "execution".
 */
int yghv_bp_dr_slot_at(int idx) {
    if (idx < 0 || idx >= YGHV_BP_MAX)
        return -1;
    if (!InterlockedCompareExchange(&g_bp[idx].active, 0, 0))
        return -1;
    if (g_bp[idx].mode != YGHV_BP_MODE_DR)
        return -1;
    if (g_bp[idx].dr_slot >= YGHV_BP_DR_SLOTS)
        return -1;
    return (int)g_bp[idx].dr_slot;
}

uint32_t yghv_bp_dr_kinds_at(int idx) {
    if (idx < 0 || idx >= YGHV_BP_MAX)
        return 0;
    if (!InterlockedCompareExchange(&g_bp[idx].active, 0, 0))
        return 0;
    if (g_bp[idx].mode != YGHV_BP_MODE_DR)
        return 0;
    return g_bp[idx].kinds;
}

uint64_t yghv_bp_dr_get(int slot) {
    if (slot < 0 || slot >= YGHV_BP_DR_SLOTS)
        return 0;
    return g_dr_shadow[slot];
}

int yghv_bp_dr_set(int slot, uint64_t value) {
    if (slot < 0 || slot >= YGHV_BP_DR_SLOTS)
        return 0;
    g_dr_shadow[slot] = value;
    return 1;
}

/* ---------- record ---------- */

static void yghv_bp_record(uint64_t rip, uint64_t gpa, uint64_t va,
                           uint32_t kind, uint32_t cpl, uint32_t mode,
                           uint64_t cr3) {
    LONG head = InterlockedCompareExchange(&g_head, 0, 0);
    LONG tail = InterlockedCompareExchange(&g_tail, 0, 0);
    uint64_t *e;

    if (((head + 1) & (YGHV_BP_RING - 1)) == (tail & (YGHV_BP_RING - 1))) {
        InterlockedIncrement64(&g_bp_missed);
        return;                         /* full: drop, never block */
    }

    e = &g_ring[(head & (YGHV_BP_RING - 1)) * 6];
    e[0] = rip;
    e[1] = gpa & ~(uint64_t)0xFFFULL;
    e[2] = (uint64_t)kind | ((uint64_t)(cpl & 0xFF) << 8)
                          | ((uint64_t)(mode & 0xFF) << 16);
    e[3] = cr3;
    e[4] = va;
    e[5] = (uint64_t)InterlockedIncrement64(&g_bp_seq);

    InterlockedExchange(&g_head, head + 1);
    InterlockedIncrement64(&g_bp_recorded);
}

/* ---------- add ---------- */

/*
 * 9.670: KEEP THE #BP INTERCEPT BIT IN STEP WITH THE LIVE INT3 SLOTS.
 *
 * The bit must be on whenever any INT3 breakpoint exists (or the 0xCC reaches the
 * guest and kills the target) and off when none does (or every #BP in the system
 * pays an exit for nothing). Arm calls this after publishing its slot; remove and
 * clear_mode call it after dropping theirs, so "last one out turns the light
 * off" needs no separate bookkeeping.
 *
 * No core walk: hatching the flag is enough -- each core applies it on its next
 * VMRUN (yghv_hv.cpp, the 9.670 per-core edge).
 */
static void yghv_bp_int3_policy_sync(void) {
    int i, live = 0;

    for (i = 0; i < YGHV_BP_MAX; i++) {
        if (InterlockedCompareExchange(&g_bp[i].active, 0, 0) &&
            g_bp[i].mode == YGHV_BP_MODE_INT3) {
            live = 1;
            break;
        }
    }
    (void)YGHV_BP_INT3_POLICY(live ? 1u : 0u);
}

int yghv_bp_add(uint64_t gpa, uint64_t rip, uint32_t kinds) {
    return yghv_bp_add_ex(gpa, 0, rip, kinds, YGHV_BP_MODE_NPF);
}

int yghv_bp_add_ex(uint64_t gpa, uint64_t va, uint64_t rip,
                   uint32_t kinds, uint32_t mode) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int slot = -1;
    int i;

    /* 9.327 debug: stash the raw arguments so a single run shows what the
     * driver actually received (the PS side already prints what it sent). */
    g_dbg_args[0] = gpa;
    g_dbg_args[1] = va;
    g_dbg_args[2] = rip;
    g_dbg_args[3] = (uint64_t)kinds | ((uint64_t)mode << 32);

    if (!kinds) {
        InterlockedIncrement64(&g_bp_fail_mode);
        return -10;                     /* 9.327: distinct from a bad mode */
    }
    if (mode != YGHV_BP_MODE_NPF && mode != YGHV_BP_MODE_INT3 &&
        mode != YGHV_BP_MODE_DR) {
        InterlockedIncrement64(&g_bp_fail_mode);
        /* 9.327: encode the offending value so one run names it. */
        return -(20 + (int)(mode & 0xFF));
    }
    if (KeAreAllApcsDisabled()) {
        InterlockedIncrement64(&g_bp_fail_irql);
        return -1;
    }

    /* ---- NPF mode: revoke the page's NPT write permission ---- */
    if (mode == YGHV_BP_MODE_NPF) {
        if (!page) {
            InterlockedIncrement64(&g_bp_fail_mode);
            return -6;
        }
        if (yghv_bp_find(page, rip) >= 0)
            return 1;                   /* idempotent */

        if (yghv_mem_engine_get() != YGHV_ENGINE_PTE) {
            InterlockedIncrement64(&g_bp_fail_engine);
            InterlockedIncrement64(&g_bp_refusals);
            return -2;
        }
        /* 9.319: split first. npt_set_page_perm targets the PDE when the
         * containing entry is a large page, which would make the WHOLE 2MB
         * read-only. */
        if (!yghv_protect_npt_split_4k(page)) {
            InterlockedIncrement64(&g_bp_fail_split);
            return -3;
        }
        /*
         * 9.355: REFUSE to arm a page whose registry we cannot write.
         *
         * MEASURED mechanism (probes=0 ruled out the TLB and hot-path theories):
         *
         *   hidecore UNMAPs the page holding g_bp. This function runs from IOCTL
         *   context — guest mode — so its writes to g_bp[] land in the DECOY and
         *   are discarded. Then the LAST step here clears WRITABLE on the target
         *   page, and that call runs at PASSIVE so it SUCCEEDS.
         *
         *   The page is now armed with NO registered breakpoint: every guest write
         *   faults, yghv_bp_on_npf() finds nothing to match (its g_bp reads see
         *   the same discarded decoy), returns 0, and the fault falls through to
         *   "reflect as #PF". The guest retries forever.
         *
         *   Measured: trigger hung 15s with the driver still answering every other
         *   IOCTL; probes stayed 0; bp drain returned 0 entries; "add OK" was
         *   reported on a breakpoint that never existed.
         *
         * So arming a page and recording the breakpoint are not allowed to
         * disagree. If g_bp's own page is hidden, the registration half cannot
         * complete and the arm must not happen at all.
         */
        if (yghv_guard_is_hidden(MmGetPhysicalAddress(&g_bp[0]).QuadPart)) {
            /*
             * 9.355: a code of its OWN (-11).
             *
             * The first version returned -7 here, which already means "INT3 needs
             * a VA" at the INT3 branch below — so the PS-side message said
             * "FAILED (stage -7: INT3 needs a VA)" for a failure that had nothing
             * to do with INT3. Measured on the y8 verification run. Reusing a
             * stage code makes a diagnosis worse than no diagnosis: it names the
             * wrong cause with full confidence.
             */
            InterlockedIncrement64(&g_bp_fail_table);
            return -11;     /* registry hidden: cannot register, so must not arm */
        }

        /*
         * 9.359: REGISTER FIRST, ARM SECOND -- and verify the registration
         * actually landed before arming.
         *
         * The order here was the other way round: yghv_protect_npt_set_perm()
         * revoked the page's write permission at L332, and only then did the loop
         * below claim a registry slot. That is the precise origin of the "armed
         * page with no breakpoint" state that hung the machine:
         *
         *   if the registry write cannot land (its page is hidden, so the write
         *   goes into the decoy and is discarded), the arm has ALREADY happened.
         *   The page faults on every guest write, yghv_bp_on_npf finds nothing to
         *   match, returns 0, and the fault falls through to "reflect as PF" -
         *   so the guest retries forever, with the driver still answering every
         *   other IOCTL. Measured exactly that: trigger hung 15s, probes stayed 0,
         *   bp drain returned 0 entries, and "add OK" was reported for a
         *   breakpoint that never existed.
         *
         * The -11 refusal above catches that case, but a refusal is a patch over
         * an ordering fault. Doing the work in the order that cannot produce the
         * bad state is the fix: claim and VERIFY the slot first, and only then
         * touch the target page's permissions. If the registration did not land,
         * nothing was armed and there is nothing to undo.
         *
         * The verification is a readback, not a trust in the write: a discarded
         * write leaves no trace, and the whole failure mode here is a write that
         * reported success while changing nothing (9.350's lesson).
         */
        {
            int claimed = -1;
            for (i = 0; i < YGHV_BP_MAX; i++) {
                if (InterlockedCompareExchange(&g_bp[i].active, 0, 0))
                    continue;
                g_bp[i].gpa = page;
                g_bp[i].va = 0;
                g_bp[i].rip = rip;
                g_bp[i].kinds = kinds;
                g_bp[i].mode = mode;
                g_bp[i].orig_byte = 0;
                g_bp[i].dr_slot = YGHV_BP_NO_SLOT;
                g_bp[i].hits = 0;
                InterlockedExchange(&g_bp[i].active, 1);
                claimed = i;
                break;
            }

            if (claimed < 0) {
                InterlockedIncrement64(&g_bp_fail_table);
                return -5;      /* table full: nothing was armed, nothing to undo */
            }

            /*
             * Read the slot back through the SAME path the island will use. If
             * this disagrees with what was just written, the registry is not
             * visible to us and arming would produce an unattended fault.
             */
            if (InterlockedCompareExchange(&g_bp[claimed].active, 0, 0) != 1 ||
                g_bp[claimed].gpa != page) {
                InterlockedExchange(&g_bp[claimed].active, 0);
                InterlockedIncrement64(&g_bp_fail_table);
                return -11;     /* registration did not land: refuse to arm */
            }

            if (!yghv_protect_npt_set_perm(page, NPT_PERM_PRESENT)) {
                /* Arm failed: release the slot so the table does not fill with
                 * registrations that were never enforced. */
                InterlockedExchange(&g_bp[claimed].active, 0);
                InterlockedIncrement64(&g_bp_fail_perm);
                return -4;
            }

            InterlockedIncrement(&g_bp_count);
            return 1;
        }
    }

    /* ---- INT3 mode: overwrite the instruction's first byte ---- */
    if (mode == YGHV_BP_MODE_INT3) {
        uint8_t orig = 0;
        uint64_t off;

        if (!va || !page) {
            InterlockedIncrement64(&g_bp_fail_va);
            return -7;
        }
        if (yghv_bp_find_int3(va) >= 0)
            return 1;                   /* idempotent */

        off = va & 0xFFF;
        /*
         * 9.676: SPLIT THE CONTAINING 2MB ENTRY NOW, WHILE WE MAY BLOCK.
         *
         * The #BP handler flips this page's NPT leaf, and a flip needs a 4KB
         * leaf to exist. NPF mode already splits at arm time for its own
         * reason (a PDE-wide permission change would cover 2MB); INT3 never
         * did, so the split happened inside the island on the first hit and
         * took the machine down. Same failure, same fix, and it belongs at
         * the one place in this file that is allowed to allocate.
         */
        if (!yghv_protect_npt_split_4k(page)) {
            InterlockedIncrement64(&g_bp_fail_split);
            return -3;
        }
        if (!yghv_pa_read(page + off, &orig, 1)) {
            InterlockedIncrement64(&g_bp_fail_patch);
            return -9;
        }
        /* Remember the byte BEFORE patching, so a failure here cannot leave
         * an instruction we cannot restore. (9.588: the no-op self-assignment
         * that used to sit here was there to keep g_dr_shadow referenced; it is
         * now genuinely used by the DR path, so it is gone.) */

        for (i = 0; i < YGHV_BP_MAX; i++) {
            if (InterlockedCompareExchange(&g_bp[i].active, 0, 0))
                continue;
            g_bp[i].gpa = page;
            g_bp[i].va = va;
            g_bp[i].rip = va;
            g_bp[i].kinds = kinds;
            g_bp[i].mode = mode;
            g_bp[i].orig_byte = orig;
            g_bp[i].dr_slot = YGHV_BP_NO_SLOT;
            g_bp[i].hits = 0;
            InterlockedExchange(&g_bp[i].active, 1);
            InterlockedIncrement(&g_bp_count);

            /*
             * 9.373: BUILD THE SHADOW FRAME HERE, IN PASSIVE, BEFORE THE PATCH.
             *
             * The shadow is a copy of the whole page with the ORIGINAL byte at
             * `off` - i.e. exactly what the page looked like before we put 0xCC
             * there. #BP will point the NPT leaf at it so the real instruction
             * executes, and #DB points the leaf back. Both are leaf writes; no
             * MDL, no blocking, nothing that can be called only at PASSIVE.
             *
             * This is the only place that may block, and it is PASSIVE: the arm
             * path. If the copy cannot be made the breakpoint is REFUSED rather
             * than armed without a way back - an armed page whose restore path
             * depends on an MDL inside the island is the exact defect that
             * produced 0x139.
             */
            g_shadow_pa[i] = 0;
            {
                /*
                 * 9.637 (P0-c): A CONTIGUOUS, REGISTERED, PAGE-ALIGNED FRAME.
                 *
                 * Two changes from 9.373, both from the 0x1C7 evidence:
                 *
                 * (a) MmAllocateContiguousMemory instead of a NonPagedPool block.
                 *     Pool memory is not page-aligned and not physically
                 *     contiguous, so the "frame" this page claimed to be was
                 *     neither -- MmGetPhysicalAddress on it names the first byte's
                 *     page, and the copy spans a page boundary. An NPT leaf points
                 *     at a FRAME, so the allocation has to be one.
                 *
                 * (b) It is registered with the view module as OURS. A decoy frame
                 *     that the view layer does not know about is exactly what
                 *     0x1C7 punishes: the guest's ALT leaf keeps pointing at a
                 *     frame nobody owns any more, the store reuses it, and the
                 *     store's own hash check fails later.
                 */
                PHYSICAL_ADDRESS maxPa;
                void *sh;
                maxPa.QuadPart = 0xFFFFFFFFull;
                sh = MmAllocateContiguousMemory((SIZE_T)0x1000, maxPa);
                if (!sh) {
                    InterlockedIncrement64(&g_bp_fail_patch);
                    InterlockedExchange(&g_bp[i].active, 0);
                    InterlockedDecrement(&g_bp_count);
                    return -10;
                }
                RtlZeroMemory(sh, 0x1000);
                if (!yghv_pa_read(page, sh, 0x1000)) {
                    MmFreeContiguousMemory(sh);
                    InterlockedIncrement64(&g_bp_fail_patch);
                    InterlockedExchange(&g_bp[i].active, 0);
                    InterlockedDecrement(&g_bp_count);
                    return -10;
                }
                /* The shadow must carry the ORIGINAL byte, which it already does
                 * because it was copied before the patch. Assert that fact by
                 * writing it explicitly, so a future reorder cannot silently
                 * shadow the 0xCC instead. */
                ((uint8_t *)sh)[off] = orig;
                g_shadow_pa[i] = MmGetPhysicalAddress(sh).QuadPart;
                if (!g_shadow_pa[i] || (g_shadow_pa[i] & 0xFFF)) {
                    MmFreeContiguousMemory(sh);
                    g_shadow_pa[i] = 0;
                    InterlockedIncrement64(&g_bp_fail_patch);
                    InterlockedExchange(&g_bp[i].active, 0);
                    InterlockedDecrement(&g_bp_count);
                    return -10;
                }
                if (!yghv_view_own_frame(g_shadow_pa[i], 'BPSH')) {
                    /* Registry full: refuse the breakpoint rather than split a
                     * page onto a frame the view layer cannot vouch for. */
                    MmFreeContiguousMemory(sh);
                    g_shadow_pa[i] = 0;
                    InterlockedIncrement64(&g_bp_fail_patch);
                    InterlockedExchange(&g_bp[i].active, 0);
                    InterlockedDecrement(&g_bp_count);
                    return -10;
                }
                /* Kept alive for the life of the breakpoint; released by
                 * yghv_bp_remove_locked via the same slot index. */
                g_bp_shadow_va[i] = sh;
            }

            /* Publish the slot BEFORE patching, so the #BP handler can always
             * find it once the 0xCC is in place. */
            {
                uint8_t cc = 0xCC;
                if (!yghv_pa_write(page + off, &cc, 1)) {
                    InterlockedExchange(&g_bp[i].active, 0);
                    InterlockedDecrement(&g_bp_count);
                    /* 9.674: the frame was built before the patch, so this
                     * exit leaks it unless it is released here. */
                    yghv_bp_release_shadow(i);
                    InterlockedIncrement64(&g_bp_fail_patch);
                    return -9;
                }
            }
            /* 9.670: the slot is published and the 0xCC is in place, so the
             * intercept that makes it observable has to be armed too. */
            yghv_bp_int3_policy_sync();
            return 1;
        }
        InterlockedIncrement64(&g_bp_fail_table);
        return -5;
    }

    /* ---- DR mode: real, as of 9.588 (P1-1) -------------------------------
     *
     * WHAT THIS USED TO BE. 9.507 refused every DR request with -12 because
     * 9.506 had measured three independent breaks: no writer for the VMCB Dr7
     * L0-L3 bits, no call to yghv_bp_on_dr from the #DB case, and therefore no
     * recorded hit. "mem-bp dr <va> w" printed "dr OK", diagnostics printed
     * dr=3, the target really wrote that page every 400 ms, and hits never
     * moved - which reads like "the target did not touch the page" and sends you
     * looking for the wrong cause.
     *
     * WHAT CHANGED. All three breaks are closed, and each is named here so a
     * later reader can check it rather than trust it:
     *
     *   (a) yghv_bp_dr_snapshot() above now computes Dr7, and
     *       yghv_hv_dr7_apply_all() walks every core from PASSIVE and writes
     *       it into that core's GuestVmcb.StateSaveArea.Dr7, plus the addresses
     *       into the physical DR0-DR3. VMRUN reloads DR from the VMCB, so one
     *       write per core is enough and it persists across exits.
     *   (b) the #DB case in yghv_hv.cpp now tests DR6's B0-B3 bits and
     *       calls yghv_bp_on_dr. The old objection - "9.413/9.414/9.416 proved
     *       that adding a call inside a VM-exit frame faults (0x139 / 0x7F)" -
     *       does not apply: 9.419 established all three were inside the VMRUN
     *       LOOP body, while the #DB case has always called four C functions, so
     *       that shape is already proven there.
     *   (c) consistency across 12 cores is what the walk provides; a partial walk
     *       fails the arm rather than leaving half the cores armed.
     *
     * 9.608 -- (a) IS NOT TRUE ON THIS MACHINE, AND NOW IT IS MEASURABLE.
     *
     * The walk runs, but every core fails to resolve its VPD, so NO VMCB ever
     * receives Dr7. Measured with a live target writing the watched page ~200
     * times:
     *
     *     mem-bp dr <va> w   -> OK
     *     count=1 dr=1          the slot is claimed
     *     hits=0                the target wrote it and nothing trapped
     *     dr7 cores=0 unresolved=12
     *     walk sawProcessors=12 indexFailures=0
     *
     * The last two lines together are decisive: the callbacks DID run on all
     * twelve processors, and every one of them took the "CPUID handshake did
     * not answer" branch. SvDrApplyOnCore asks for its VPD through
     * CPUID_FAKE_VPD, which is answered in SvHandleVmExit -- i.e. only in GUEST
     * context. SvExecuteOnEachProcessor runs the callback in HOST context, so
     * the CPUID executes natively, ECX is not 'SSV1', and the caller correctly
     * refuses. It cannot be retried into working; the callback is structurally
     * in the wrong context to ask that question.
     *
     * SvTscApplyOnCore and SvFakeNcr3Resync read the same leaf the same way,
     * so both have the same defect.
     *
     * THE FIX (not applied here) is a per-core VPD table filled at
     * virtualization time and read by KeGetCurrentProcessorNumber() from the
     * callback -- no CPUID, no race. That is a change to the vendored entry
     * path and needs a machine that can take a bugcheck to validate.
     *
     * Until then: arming still reports OK because the REQUEST is accepted, but
     * the diagnostics say cores=0, so "dr OK" can no longer be read as "armed".
     *
     * ORDER, and why it is this order. The slot is claimed and re-read BEFORE the
     * hardware is touched (the 9.359 discipline from the NPF branch): if the claim
     * did not land, programming the registers would leave a live breakpoint with
     * no entry to report it. On the other side, a failed hardware programming
     * rolls the slot back, because a slot that records hits nobody armed is the
     * mirror image of the same defect.
     *
     * THE VA IS THE KEY. "mem-bp dr" passes gpa=0 - the CLI sends the VA in the
     * va field and leaves the GPA zero (yghv_ctl.ps1, 9.530: NPF/INT3 take a GPA
     * because they act on the page the CPU translates; DR takes a VA because that
     * is what the hardware compares against). So "page" is 0 here and must not be
     * used as a validity test; the VA is the only key.
     */
    if (mode == YGHV_BP_MODE_DR) {
        uint32_t s;
        uint32_t used;
        uint64_t dr7 = 0;
        uint64_t addr[YGHV_BP_DR_SLOTS];

        if (!va) {
            InterlockedIncrement64(&g_bp_fail_va);
            return -7;
        }

        if (yghv_bp_dr_slot_for_va(va) >= 0)
            return 1;                   /* idempotent */

        /* 9.355: register nothing while the registry page itself is hidden -
         * writes would land in the decoy and be discarded. Same refusal, same
         * counter, as the NPF branch. */
        if (yghv_guard_is_hidden(MmGetPhysicalAddress(&g_bp[0]).QuadPart)) {
            InterlockedIncrement64(&g_bp_fail_table);
            return -11;
        }

        /*
         * 9.783c: CHOOSE AND CLAIM THE DR SLOT IN ONE ATOMIC STEP.
         *
         * This was a check-then-act: read g_dr_used, pick the first clear bit,
         * and only set it much later with InterlockedOr. The control device has
         * no per-request serialisation (only the remove lock), so two concurrent
         * `mem-bp dr` calls could read the same word, both choose slot s, and
         * both proceed. The second then overwrote g_dr_shadow[s] and the first
         * breakpoint silently stopped firing -- no error code, `hits` simply never
         * grew -- and removing either one cleared the bit for both.
         *
         * The loop below claims the bit with a compare-exchange against the value
         * it read; if another caller took the same bit first, the exchange fails
         * and this retries with the fresh word. Claiming here means the failure
         * paths below must RELEASE it, which they now do.
         */
        for (;;) {
            used = (uint32_t)InterlockedCompareExchange(&g_dr_used, 0, 0);
            for (s = 0; s < YGHV_BP_DR_SLOTS; s++) {
                if (!(used & (1u << s)))
                    break;
            }
            if (s >= YGHV_BP_DR_SLOTS) {
                InterlockedIncrement64(&g_bp_fail_drslot);
                return -8;
            }
            if ((uint32_t)InterlockedCompareExchange(
                    &g_dr_used, (LONG)(used | (1u << s)), (LONG)used) == used)
                break;                      /* this call owns slot s now */
        }

        for (i = 0; i < YGHV_BP_MAX; i++) {
            int claimed = i;

            if (InterlockedCompareExchange(&g_bp[i].active, 0, 0))
                continue;

            g_bp[i].gpa = va & ~(uint64_t)0xFFFULL;
            g_bp[i].va = va;
            g_bp[i].rip = va;
            g_bp[i].kinds = kinds;
            g_bp[i].mode = mode;
            g_bp[i].orig_byte = 0;
            g_bp[i].dr_slot = s;
            g_bp[i].hits = 0;
            InterlockedExchange(&g_bp[i].active, 1);

            /* 9.359: read back. A registry page mapped elsewhere, or a reordered
             * store, shows up here - not as a breakpoint that silently never
             * fires. */
            if (InterlockedCompareExchange(&g_bp[claimed].active, 0, 0) != 1 ||
                g_bp[claimed].va != va) {
                InterlockedExchange(&g_bp[claimed].active, 0);
                /* YGHV-SHADOW-FREE: a DR slot never builds a shadow frame (9.674). */
                RtlZeroMemory(&g_bp[claimed], sizeof(g_bp[claimed]));
                /* 9.783c: the slot was claimed at the top of this branch -- release
                 * it here too, or a failed read-back burns a DR slot for good. */
                InterlockedAnd(&g_dr_used, (LONG)~(1u << s));
                InterlockedIncrement64(&g_bp_fail_table);
                return -11;
            }

            /* 9.783c: the bit is already ours (claimed by the CAS above). */
            g_dr_shadow[s] = va;

            /* The entry is visible now, so recompute from the table and hand the
             * result to every core. */
            if (yghv_bp_dr_snapshot(&dr7, addr) <= 0 || YGHV_BP_DR_HW() <= 0) {
                g_dr_shadow[s] = 0;
                InterlockedAnd(&g_dr_used, (LONG)~(1u << s));
                InterlockedExchange(&g_bp[claimed].active, 0);
                /* YGHV-SHADOW-FREE: a DR slot never builds a shadow frame (9.674). */
                RtlZeroMemory(&g_bp[claimed], sizeof(g_bp[claimed]));
                InterlockedIncrement64(&g_bp_fail_drslot);
                return -13;
            }

            InterlockedIncrement(&g_bp_count);
            return 1;
        }

        InterlockedIncrement64(&g_bp_fail_table);
        return -5;
    }

    (void)slot;
    InterlockedIncrement64(&g_bp_fail_mode);
    return -6;
}

/*
 * 9.674: RELEASING A SHADOW FRAME IS ONE OPERATION, SO IT IS ONE FUNCTION.
 *
 * 9.373 gave INT3 mode a per-slot shadow frame and 9.637 taught the release
 * path to point the leaf back at the real page first (a freed frame with a
 * live leaf naming it is the 0x1C7 mechanism). That release lived inside
 * yghv_bp_remove(), and remove is not the only way a slot dies:
 *
 *   - yghv_bp_clear_mode() zeroes the slot in place and `continue`s, so it
 *     never reached the release at all: 4 KB of contiguous memory plus one
 *     24-entry ownership registration leaked per INT3 clear;
 *   - the arm path itself, when the 0xCC write fails after the frame is
 *     already built, returned straight out and leaked the same pair.
 *
 * The ownership registry is the part that bites: it holds YGHV_VIEW_MAX_OWNED
 * frames, and when it is full yghv_view_own_frame() refuses -- which makes
 * every later INT3 arm fail with -10, in the feature this project is trying
 * to certify. A leak that eventually disables the thing being tested reads as
 * a broken feature, which is exactly how it was found.
 *
 * So the four steps (leaf back to identity, disown, free, forget) live here
 * and every path that finishes a slot calls it.
 */
static void yghv_bp_release_shadow(int slot) {
    if (!g_bp_shadow_va[slot])
        return;
    {
        uint64_t page = g_bp[slot].gpa & ~(uint64_t)0xFFFULL;
        if (page)
            (void)npt_map_page(&g_npt, page, page, NPT_4K_PAGE_FLAGS);
    }
    /*
     * 9.783: THE LEAF IS BACK TO IDENTITY, BUT THE CPU DOES NOT KNOW YET.
     *
     * npt_map_page() only stores the new entry (arch/npt_core.c: it writes
     * pt[p0].all and returns). It does not flush, and this is the one caller
     * that cannot tolerate that: the very next statement frees the shadow
     * frame that the STALE translation still points at.
     *
     * Sequence with the flush missing: a guest store hits the INT3 page, the
     * shadow leaf is walked and cached in the NPT TLB; remove/clear then puts
     * the identity entry back, frees the frame, and any core still holding the
     * cached translation keeps writing into memory the allocator has already
     * handed to somebody else. That is a released-frame write, not a slow
     * leak -- and it is invisible at the NPT level, because the tables read
     * back correct (the same shape 9.297/9.298 measured for permission flips
     * and 9.331 recorded as 'the guest was using the translation it cached').
     *
     * Same helper yghv_protect_npt_remap() already uses for exactly this
     * reason: it writes SVM_TLB_CONTROL_FLUSH_ALL into each live VMCB's
     * TlbControl, so the drop happens at that core's next VMRUN (a core cannot
     * be asked to execute INVLPGA on another core's behalf).
     *
     * Cost is on a configuration path: add-rollback, remove, clear, unload.
     */
    yghv_protect_tlb_flush_all();
    (void)yghv_view_disown_frame(g_shadow_pa[slot]);
    MmFreeContiguousMemory(g_bp_shadow_va[slot]);
    g_bp_shadow_va[slot] = NULL;
    g_shadow_pa[slot] = 0;
}

/* ---------- remove ---------- */

int yghv_bp_remove(uint64_t gpa, uint64_t rip) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int slot = yghv_bp_find(page, rip);
    int i;
    int dr_reprogram = 0;   /* 9.588: a DR slot was released, the cores need it */

    if (slot < 0) {
        /* Also try INT3, whose key is the VA not the page. */
        slot = yghv_bp_find_int3(rip);
        if (slot < 0 && gpa)
            slot = yghv_bp_find_int3(gpa);
    }
    if (slot < 0) {
        /* 9.327 FIX: DR entries are keyed by VA too, and were not reachable
         * from remove at all — clear_mode() reported 0 removed because every
         * DR slot lookup failed. */
        int d = yghv_bp_dr_slot_for_va(rip);
        if (d < 0 && gpa)
            d = yghv_bp_dr_slot_for_va(gpa);
        if (d >= 0) {
            for (i = 0; i < YGHV_BP_MAX; i++) {
                if (InterlockedCompareExchange(&g_bp[i].active, 0, 0) &&
                    g_bp[i].mode == YGHV_BP_MODE_DR &&
                    g_bp[i].dr_slot == (uint32_t)d) {
                    slot = i;
                    break;
                }
            }
        }
    }
    if (slot < 0)
        return 0;
    if (KeAreAllApcsDisabled())
        return 0;

    if (g_bp[slot].mode == YGHV_BP_MODE_NPF) {
        /* Give the page its normal access back BEFORE dropping the slot. */
        (void)yghv_protect_npt_set_perm(g_bp[slot].gpa,
                                        NPT_PERM_PRESENT | NPT_PERM_WRITABLE);
    } else if (g_bp[slot].mode == YGHV_BP_MODE_INT3) {
        uint64_t off = g_bp[slot].va & 0xFFF;
        uint8_t orig = g_bp[slot].orig_byte;
        /* Drop the slot FIRST so a concurrent #BP cannot find a half-removed
         * entry, then restore the instruction byte. */
        InterlockedExchange(&g_bp[slot].active, 0);
        InterlockedDecrement(&g_bp_count);
        (void)yghv_pa_write(g_bp[slot].gpa + off, &orig, 1);
        /*
         * 9.373: RELEASE THE SHADOW FRAME.
         *
         * Arm allocates one page per INT3 slot (the copy that carries the
         * ORIGINAL byte, so #BP can point the leaf at real bytes without writing
         * memory). Nothing released it, so every arm/remove cycle leaked 4 KB of
         * non-paged pool - and a leak of non-paged pool is not a cosmetic defect
         * in a driver that also pins pages.
         *
         * The page is freed here rather than in a sweep because this is the one
         * path that knows the slot is finished.
         */
        yghv_bp_release_shadow(slot);
        RtlZeroMemory(&g_bp[slot], sizeof(g_bp[slot]));
        /* 9.670: slot gone -- if it was the last INT3, the intercept goes too. */
        yghv_bp_int3_policy_sync();
        return 1;
    } else if (g_bp[slot].mode == YGHV_BP_MODE_DR) {
        uint32_t s = g_bp[slot].dr_slot;
        if (s < YGHV_BP_DR_SLOTS) {
            g_dr_shadow[s] = 0;
            InterlockedAnd(&g_dr_used, (LONG)~(1u << s));
        }
        dr_reprogram = 1;
    }

    InterlockedExchange(&g_bp[slot].active, 0);
    InterlockedDecrement(&g_bp_count);
    /* YGHV-SHADOW-FREE: only NPF and DR reach this tail - INT3 returned above
     * with yghv_bp_release_shadow() (9.674). */
    RtlZeroMemory(&g_bp[slot], sizeof(g_bp[slot]));

    /*
     * 9.588: the DR slot is gone, so the cores must be told. The snapshot is
     * recomputed from the table, which makes this a plain re-program rather than
     * an undo - the same call disarms the last slot and re-arms the rest. Without
     * it the hardware keeps a breakpoint whose entry no longer exists: it fires,
     * yghv_bp_on_dr finds nothing, and the guest loses the #DB.
     */
    if (dr_reprogram)
        (void)YGHV_BP_DR_HW();

    return 1;
}

int yghv_bp_clear_mode(uint32_t mode) {
    int i, n = 0;
    int dr_released = 0;    /* 9.588: at least one DR slot was freed */

    if (KeAreAllApcsDisabled())
        return 0;

    /*
     * 9.327 FIX: undo each entry HERE instead of delegating to
     * yghv_bp_remove(). remove() looks entries up by (gpa, rip) and, for DR
     * mode, by the VA — a chain that missed half the entries and reported
     * "2 cleared" when 4 were registered. Clearing in place removes the
     * lookup entirely: we already hold the index.
     */
    for (i = 0; i < YGHV_BP_MAX; i++) {
        uint32_t m;

        if (!InterlockedCompareExchange(&g_bp[i].active, 0, 0))
            continue;
        m = g_bp[i].mode;
        if (mode && m != mode)
            continue;

        if (m == YGHV_BP_MODE_NPF) {
            (void)yghv_protect_npt_set_perm(g_bp[i].gpa,
                                            NPT_PERM_PRESENT | NPT_PERM_WRITABLE);
        } else if (m == YGHV_BP_MODE_INT3) {
            uint64_t off = g_bp[i].va & 0xFFF;
            uint8_t orig = g_bp[i].orig_byte;
            InterlockedExchange(&g_bp[i].active, 0);
            InterlockedDecrement(&g_bp_count);
            (void)yghv_pa_write(g_bp[i].gpa + off, &orig, 1);
            /* 9.674: clear is a second way for a slot to die, and it used to be
             * the one that forgot the shadow frame. Same release, one function. */
            yghv_bp_release_shadow(i);
            RtlZeroMemory(&g_bp[i], sizeof(g_bp[i]));
            n++;
            continue;
        } else if (m == YGHV_BP_MODE_DR) {
            uint32_t s = g_bp[i].dr_slot;
            if (s < YGHV_BP_DR_SLOTS) {
                g_dr_shadow[s] = 0;
                InterlockedAnd(&g_dr_used, (LONG)~(1u << s));
            }
            dr_released = 1;
        }

        InterlockedExchange(&g_bp[i].active, 0);
        InterlockedDecrement(&g_bp_count);
        /* YGHV-SHADOW-FREE: only NPF and DR reach this tail - the INT3 branch
         * released its frame and continued (9.674). */
        RtlZeroMemory(&g_bp[i], sizeof(g_bp[i]));
        n++;
    }

    /* 9.588: same reason as in remove - once a DR slot is free the cores have
     * to learn about it, or the hardware keeps firing for an entry that is
     * gone. One re-program at the end of the sweep covers every slot it freed. */
    if (dr_released)
        (void)YGHV_BP_DR_HW();
    /* 9.670: same reason as remove - a sweep can drop the last INT3 slot. */
    if (n)
        yghv_bp_int3_policy_sync();

    return n;
}
/*
 * 9.690: unload released the cores but not what arm had taken.
 *
 * Every path that finishes a SLOT calls yghv_bp_release_shadow(): remove does,
 * clear_mode does, a failing arm does. DriverUnload did not, because there was
 * no unload entry point at all -- so a load/arm/unload cycle freed the CPU and
 * left the 4 KB shadow frame owned, disowned never, freed never, and the slot
 * table pointing into it. Two consequences, both measured by their absence:
 * the ownership registry (YGHV_VIEW_MAX_OWNED, 24 frames) fills up, after
 * which yghv_view_own_frame refuses and every later INT3 arm returns -10 in
 * the very feature this project is trying to certify; and a page still holds
 * 0xCC with no hypervisor left to serve the #BP it raises.
 *
 * The identity restore comes first for the same reason it does in remove:
 * at steady state the leaf points at the real frame, so the original byte has
 * to go back into the page the guest reads. release_shadow() then puts the
 * leaf back to identity and frees the frame.
 *
 * Called from the unload tail where the NPT is already known to be idle (no
 * core inside vmrun) - touching a leaf under a live core is the wider blast
 * radius the caller exists to avoid.
 */
void yghv_bp_unload(uint64_t *frames_out, uint64_t *slots_out) {
    int i;
    uint64_t frames = 0;
    uint64_t slots = 0;

    if (frames_out)
        *frames_out = 0;
    if (slots_out)
        *slots_out = 0;

    if (KeAreAllApcsDisabled())
        return;     /* cannot walk a leaf from here; a leak beats a bad free */

    for (i = 0; i < YGHV_BP_MAX; i++) {
        int live = InterlockedCompareExchange(&g_bp[i].active, 0, 0) != 0;
        uint32_t m;

        if (!live && !g_bp_shadow_va[i])
            continue;
        m = g_bp[i].mode;

        if (live) {
            if (m == YGHV_BP_MODE_INT3) {
                uint64_t off = g_bp[i].va & 0xFFF;
                uint8_t orig = g_bp[i].orig_byte;

                (void)yghv_pa_write(g_bp[i].gpa + off, &orig, 1);
            } else if (m == YGHV_BP_MODE_NPF) {
                (void)yghv_protect_npt_set_perm(g_bp[i].gpa,
                                                NPT_PERM_PRESENT | NPT_PERM_WRITABLE);
            } else if (m == YGHV_BP_MODE_DR) {
                uint32_t s = g_bp[i].dr_slot;

                if (s < YGHV_BP_DR_SLOTS) {
                    g_dr_shadow[s] = 0;
                    InterlockedAnd(&g_dr_used, (LONG)~(1u << s));
                }
            }
            slots++;
        }

        if (g_bp_shadow_va[i]) {
            yghv_bp_release_shadow(i);
            frames++;
        }
        InterlockedExchange(&g_bp[i].active, 0);
        RtlZeroMemory(&g_bp[i], sizeof(g_bp[i]));
    }

    /* No slot survives, so the count cannot survive either: it is what the
     * stats reader and the policy sync both believe. */
    InterlockedExchange(&g_bp_count, 0);

    if (frames_out)
        *frames_out = frames;
    if (slots_out)
        *slots_out = slots;
}
/*
 * 9.672: "does any live breakpoint own this page?"
 *
 * The #DB path in the VMEXIT handler re-arms the page named by
 * GuestPaOfGhcb by calling yghv_bp_rearm_bare(), and that function revokes
 * WRITE on whatever page it is handed - it has no table of its own. The call
 * was made without asking THIS table whether the page still had a slot.
 *
 * The marker is cleared by the #DB that consumes it, not by the teardown, so
 * `mem-bp clear` can leave a core holding a marker for a page that is no
 * longer armed. The next #DB then write-protects an unowned page: the guest
 * faults on it, no slot matches, and the fault is served by the generic path
 * while the guest believes the page is writable. Measured 2026-11-22 08:52:
 * the machine bugchecked 0x139 (nt!KiFastFailDispatch) immediately on
 * `mem-bp clear 1`, with the NPF ring holding 13 hits on the page that had
 * just been cleared.
 *
 * Ownership is the question that has an answer, so the re-arm path asks it.
 * Lock-free and island-safe: reads of a nonpaged array, nothing else.
 */
int yghv_bp_owns_page(uint64_t gpa) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int i;

    for (i = 0; i < YGHV_BP_MAX; i++) {
        if (!InterlockedCompareExchange(&g_bp[i].active, 0, 0))
            continue;
        if (g_bp[i].gpa == page)
            return 1;
    }
    return 0;
}

/* ---------- fault handlers ---------- */

int yghv_bp_on_npf(uint64_t gpa, uint64_t rip, uint32_t kind, uint32_t cpl,
                   uint64_t cr3) {
    int slot;
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    /* 9.485: the early-out asks "is ANY breakpoint armed" - the one question
     * g_bp_count answers correctly. The SCANS must not use it as an extent. */

    int n = (int)InterlockedCompareExchange(&g_bp_count, 0, 0);

    if (n <= 0)
        return 0;

    slot = yghv_bp_find(page, rip);
    if (slot < 0) {
        InterlockedIncrement64(&g_bp_refusals);
        return 0;
    }
    /*
     * 9.330 FIX: do not filter by kind once the page matches.
     *
     * A read-watch removes PRESENT entirely (the NPT has no read-disable bit),
     * so EVERY access to the page faults — writes included. The old code then
     * required (kinds & kind), a read-watch failed the check for a write fault,
     * returned 0, and the caller fell through to "reflect as #PF". The guest
     * retried forever: measured as a 30-second hang on the very first mmf-write
     * after `mem-watch add ... r`.
     *
     * Once a page is guarded, any fault on it is ours to handle and release.
     * The recorded kind is the ACTUAL access, so a read-watch on a page that
     * is also written reports both — which is the honest semantic: the NPT
     * cannot express "read only", so a read-watch is a full-access watch.
     */
    InterlockedIncrement((volatile LONG *)&g_bp[slot].hits);
    InterlockedIncrement64(&g_bp_hits);
    yghv_bp_record(rip, page, 0, kind, cpl, YGHV_BP_MODE_NPF, cr3);
    return 1;
}

/* 9.709: the definition is static now, so this has to stay at FILE scope --
 * the compiler rejected it inside the caller, where a static declaration is illegal. */
static int yghv_bp_find_int3_page(uint64_t page);

/* ============================================================================
 * 9.373: ISLAND-SAFE shadow switch
 * ==========================================================================*/

/*
 * Point the NPT leaf for `gpa` at the shadow frame (to_shadow=1) or back at the
 * real frame (0). Nothing but leaf arithmetic:
 *
 *   npt_page_is_large      reads the PD entry (no walk into a PT it may lack)
 *   npt_map_page           writes one 8-byte entry
 *   VmcbClean / TlbControl are set by the CALLER, which owns the VMCB
 *
 * No allocation, no MDL, no call that can block. That is the whole point: the
 * previous implementation of this step was yghv_pa_write(), and calling it from
 * here is what produced 0x139.
 *
 * 9.676: the list above used to name npt_split_2mb_to_4kb as "table walks in
 * memory we already mapped". It does walk, and then it can ALLOCATE the PT it
 * is missing - MmAllocateContiguousMemory, from the island. That is the same
 * class of call the paragraph above is warning about, and it cost a reboot on
 * 2026-11-22 10:02. The split now happens at arm time; this function refuses
 * (BP_SHADOW_REFUSE(4)) rather than splitting, so the island cannot allocate
 * even if someone arms a page behind this function's back.
 *
 * Returns 1 when the leaf now points where asked, 0 when it could not (no
 * shadow for this page, no NPT entry, split failed). A 0 means the caller must
 * NOT pretend the instruction ran - it should reflect the #BP to the guest.
 */
int yghv_bp_shadow_switch(uint64_t gpa, int to_shadow) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int slot;

    if (!page) {
        BP_SHADOW_REFUSE(1);
        return 0;
    }


    slot = yghv_bp_find_int3_page(page);
    if (slot < 0) {
        BP_SHADOW_REFUSE(2);
        return 0;
    }
    if (!g_shadow_pa[slot]) {
        BP_SHADOW_REFUSE(3);
        return 0;
    }

    /*
     * 9.676: THIS IS THE ISLAND, SO A SPLIT IS NOT ALLOWED HERE.
     *
     * npt_split_2mb_to_4kb() allocates the PT it needs with
     * MmAllocateContiguousMemory(). That call is fine at PASSIVE and fatal
     * inside the #BP exit: measured 2026-11-22 10:02, the FIRST INT3 hit on a
     * page that was still under a 2MB identity entry produced
     * 0x139 MISSING_GSFRAME_STACKPTR (nt!KiFastFailDispatch) with
     * shadow_switches still 0 - the flip never completed because the
     * allocation never returned, and the machine went down with the slot still
     * armed (dump: g_bp_count = 1, slot0 mode = INT3, hits = 1).
     *
     * 9.373's rule for this function is "nothing but leaf arithmetic". A split
     * is not leaf arithmetic, so the page is now split at ARM time (PASSIVE,
     * see the INT3 branch of yghv_bp_add_ex) and this only VERIFIES the
     * granularity. Asking is free; discovering it by allocating is a reboot.
     */
    if (npt_page_is_large(&g_npt, page)) {
        BP_SHADOW_REFUSE(4);
        return 0;
    }

    if (to_shadow) {
        if (!NT_SUCCESS(npt_map_page(&g_npt, page,
                                     g_shadow_pa[slot] & ~(uint64_t)0xFFFULL,
                                     NPT_4K_PAGE_FLAGS))) {
            BP_SHADOW_REFUSE(5);
            return 0;
        }
    } else {
        if (!NT_SUCCESS(npt_map_page(&g_npt, page, page, NPT_4K_PAGE_FLAGS))) {
            BP_SHADOW_REFUSE(5);
            return 0;
        }
    }
    InterlockedIncrement64(&g_bp_shadow_switches);
    return 1;
}

/* Which INT3 slot owns this PAGE? The shadow switch is page-granular, but slots
 * are keyed by VA, so this walks for a matching gpa. */
static int yghv_bp_find_int3_page(uint64_t page) {
    int i;
    /*
     * 9.485: DO NOT BOUND THE SCAN BY g_bp_count - IT IS A CENSUS, NOT AN EXTENT.
     *
     * g_bp_count counts LIVE slots. It is incremented on arm and decremented on
     * remove, but the SLOTS ARE NOT COMPACTED: removing a slot in the middle
     * leaves g_bp[1].active = 0 while g_bp[2].active = 1. Scanning `i < n` then
     * looks at fewer slots than exist and NEVER REACHES the ones above the hole.
     *
     * Measured consequence, and it is silent: arm three breakpoints, remove the
     * middle one, and the third stops firing. The table still reports count=2, the
     * lists agree, and nothing anywhere says a breakpoint went dark. A debugger
     * that quietly stops breaking is worse than one that errors.
     *
     * The scan must therefore cover the whole array and decide validity per slot
     * with `active`, which is what every caller already tests anyway.
     */
    int n = YGHV_BP_MAX;
    for (i = 0; i < n && i < YGHV_BP_MAX; i++) {
        if (InterlockedCompareExchange(&g_bp[i].active, 0, 0) &&
            g_bp[i].mode == YGHV_BP_MODE_INT3 &&
            g_bp[i].gpa == page)
            return i;
    }
    return -1;
}

/*
 * 9.669: gpa_seen is the PA the CALLER translated the faulting RIP to, or 0 if
 * it could not translate it at all. The ring records what the handler actually
 * worked with rather than the slot's arm-time gpa, because those two disagreeing
 * IS the finding: slot 0x274C2000 with a recorded 0 says the #BP arrived for a
 * page we can no longer translate from the CR3 the exit supplied.
 */
int yghv_bp_on_int3(uint64_t va, uint32_t cpl, uint64_t cr3, uint64_t gpa_seen) {
    int slot;
    uint32_t kind = YGHV_BP_EXEC;
    /* 9.485: the early-out asks "is ANY breakpoint armed" - the one question
     * g_bp_count answers correctly. The SCANS must not use it as an extent. */

    int n = (int)InterlockedCompareExchange(&g_bp_count, 0, 0);

    if (n <= 0)
        return 0;

    slot = yghv_bp_find_int3(va);
    if (slot < 0) {
        InterlockedIncrement64(&g_bp_refusals);
        return 0;
    }
    if (!(g_bp[slot].kinds & kind))
        kind = g_bp[slot].kinds;        /* report what it was armed for */

    InterlockedIncrement((volatile LONG *)&g_bp[slot].hits);
    InterlockedIncrement64(&g_bp_hits);
    yghv_bp_record(va, gpa_seen ? gpa_seen : g_bp[slot].gpa, va, kind, cpl,
                   YGHV_BP_MODE_INT3, cr3);
    return 1;
}

int yghv_bp_on_dr(uint64_t dr6, uint64_t rip, uint32_t cpl, uint64_t cr3) {
    int i;
    /*
     * 9.498: THE FOURTH SCAN 9.485 MISSED.
     *
     * 9.485 fixed yghv_bp_find, yghv_bp_find_int3 and yghv_bp_on_npf - the three
     * paths it happened to be looking at. This one is the DR6 path (hardware
     * data breakpoints) and kept the live count as its loop bound while
     * the slot array itself is scanned up to YGHV_BP_MAX.
     *
     * Same defect, same silence, a different exit path: arm three data
     * breakpoints, remove the middle one, and g_bp_count says 2 while slots
     * [1,0,1] are live. A DR6 match on slot 2 is then never found, the CPU
     * reports a debug exception nobody claims, and yghv_bp_on_dr returns -1 -
     * which is a legal answer here, so nothing ever logs it.
     *
     * The census keeps only its one honest job, the early-out below. Validity is
     * decided per slot, as in the other three scans.
     */
    int live = (int)InterlockedCompareExchange(&g_bp_count, 0, 0);

    if (live <= 0)
        return -1;

    /* DR6 bits 0-3 report which of DR0-DR3 matched. */
    for (i = 0; i < YGHV_BP_MAX; i++) {
        uint32_t s;
        if (!InterlockedCompareExchange(&g_bp[i].active, 0, 0))
            continue;
        if (g_bp[i].mode != YGHV_BP_MODE_DR)
            continue;
        s = g_bp[i].dr_slot;
        if (s >= YGHV_BP_DR_SLOTS)
            continue;
        if (!(dr6 & (1ULL << s)))
            continue;
        InterlockedIncrement((volatile LONG *)&g_bp[i].hits);
        InterlockedIncrement64(&g_bp_hits);
        yghv_bp_record(rip, g_bp[i].gpa, g_bp[i].va, g_bp[i].kinds,
                       cpl, YGHV_BP_MODE_DR, cr3);
        return i;
    }
    return -1;
}

/* ---------- drain ---------- */

uint32_t yghv_bp_drain(uint64_t *out, uint32_t max) {
    uint32_t n = 0;
    LONG tail, head;

    if (!out || !max)
        return 0;

    for (;;) {
        tail = InterlockedCompareExchange(&g_tail, 0, 0);
        head = InterlockedCompareExchange(&g_head, 0, 0);
        if (tail == head || n + 6 > max)
            break;
        RtlCopyMemory(out + n, &g_ring[(tail & (YGHV_BP_RING - 1)) * 6],
                      6 * sizeof(uint64_t));
        n += 6;
        InterlockedExchange(&g_tail, tail + 1);
    }
    return n;
}

/* ---------- stats ---------- */

void yghv_bp_stats_get(yghv_bp_stats_t *out) {
    int i;

    if (!out)
        return;
    RtlZeroMemory(out, sizeof(*out));
    out->count    = (uint64_t)InterlockedCompareExchange(&g_bp_count, 0, 0);
    out->hits     = (uint64_t)InterlockedCompareExchange64(&g_bp_hits, 0, 0);
    out->recorded = (uint64_t)InterlockedCompareExchange64(&g_bp_recorded, 0, 0);
    out->missed   = (uint64_t)InterlockedCompareExchange64(&g_bp_missed, 0, 0);
    out->refusals = (uint64_t)InterlockedCompareExchange64(&g_bp_refusals, 0, 0);
    out->fail_irql    = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_irql, 0, 0);
    out->fail_engine  = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_engine, 0, 0);
    out->fail_split   = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_split, 0, 0);
    out->fail_perm    = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_perm, 0, 0);
    out->fail_table   = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_table, 0, 0);
    out->fail_mode    = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_mode, 0, 0);
    out->fail_va      = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_va, 0, 0);
    out->fail_drslot  = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_drslot, 0, 0);
    out->fail_patch   = (uint64_t)InterlockedCompareExchange64(&g_bp_fail_patch, 0, 0);
    out->shadow_switches = (uint64_t)InterlockedCompareExchange64(&g_bp_shadow_switches, 0, 0);
    /* 9.669: failures AND the last reason, so "leaf flips = 0" stops being a
     * dead end. Low 32 bits = refusal count, high 32 bits = last reason (1..5,
     * see g_bp_shadow_why next to g_bp_fail_patch). */
    out->fail_shadow  = (uint64_t)InterlockedCompareExchange64(&g_bp_shadow_fail, 0, 0)
                      | ((uint64_t)(uint32_t)InterlockedCompareExchange(&g_bp_shadow_why, 0, 0) << 32);

    for (i = 0; i < YGHV_BP_MAX; i++) {
        if (!InterlockedCompareExchange(&g_bp[i].active, 0, 0))
            continue;
        if (g_bp[i].mode == YGHV_BP_MODE_NPF)       out->npf++;
        else if (g_bp[i].mode == YGHV_BP_MODE_INT3) out->int3++;
        else if (g_bp[i].mode == YGHV_BP_MODE_DR)   out->dr++;
    }
}

void yghv_bp_stats_reset(void) {
    InterlockedExchange64(&g_bp_hits, 0);
    InterlockedExchange64(&g_bp_recorded, 0);
    InterlockedExchange64(&g_bp_missed, 0);
    InterlockedExchange64(&g_bp_refusals, 0);
    InterlockedExchange64(&g_bp_fail_irql, 0);
    InterlockedExchange64(&g_bp_fail_engine, 0);
    InterlockedExchange64(&g_bp_fail_split, 0);
    InterlockedExchange64(&g_bp_fail_perm, 0);
    InterlockedExchange64(&g_bp_fail_table, 0);
    InterlockedExchange64(&g_bp_fail_mode, 0);
    InterlockedExchange64(&g_bp_fail_va, 0);
    InterlockedExchange64(&g_bp_fail_drslot, 0);
    InterlockedExchange64(&g_bp_fail_patch, 0);
    InterlockedExchange(&g_head, 0);
    InterlockedExchange(&g_tail, 0);
}


/*
 * 9.336 (Tier 7.1): expose the table's address and size so the guard can hide
 * and hash it. This table is ordinary pool memory, guest-reachable, and every
 * newer feature depends on it — main.c's exclude pass predates its existence.
 */
uint64_t *yghv_bp_table_va(uint32_t *bytes) {
    if (bytes)
        *bytes = (uint32_t)sizeof(g_bp);
    return (uint64_t *)(void *)g_bp;
}
