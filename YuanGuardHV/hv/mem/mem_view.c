/*
 * mem_view.c — Tier 4.1 split-view + 4.3 cross-process aliasing.
 * See common/mem_view.h for the design and the honest limits.
 *
 * The one primitive that matters: rewrite an NPT entry so a GPA resolves to a
 * different SPA. 9.311 measured that the guest DOES observe that (it did not
 * for permission flips — different mechanism).
 */

#include "mem_view.h"
#include "protect.h"

/*
 * 9.344: put this table on a page of its OWN — see mem_bp.c for the full note.
 *
 * The 15th crash was hiding per-PAGE when the object is smaller than the page:
 * g_engine_sel shares 0x2F000 with g_view_pages (62 symbols on that one page),
 * so hiding the view table removed a counter yghv_mem_read touches every call.
 */
/*
 * 9.365: PAGE-EXACT, not merely page-aligned.
 *
 * DECLSPEC_ALIGN(4096) aligns the START without saying anything about the SIZE.
 * Measured on the .map before this change — 13 symbols on g_view_pages' page:
 *
 *     g_view_pages, g_view_page_count, g_view_obs_count, g_view_observers,
 *     g_view_installs, g_view_to_alt, g_view_to_main, g_watch_dropped,
 *     g_watch, g_watch_count, g_ring_head, g_ring_tail, g_ring
 *
 * hidecore hides g_view_pages' page. With those neighbours on it, hiding the
 * TABLE also removes the bookkeeping that says whether the side view is installed
 * (g_view_installs) and how many switches happened (g_view_to_alt/_to_main) —
 * state the fault path and the IOCTL reporting both read.
 *
 * This is the SAME fault the comment above already describes for the 15th crash,
 * one layer up: the crash was per-PAGE hiding when the object is smaller than the
 * page, and this is the same confusion surviving inside the very table that crash
 * was about. Making the object EXACTLY one page removes the remainder the linker
 * was filling.
 */
typedef union {
    yghv_view_page_t entries[YGHV_VIEW_MAX_PAGES];
    uint8_t          page[4096];
} yghv_view_region_t;

DECLSPEC_ALIGN(4096) static yghv_view_region_t g_view_region;
DECLSPEC_ALIGN(4096) static yghv_view_region_t g_view_region_pad;  /* separation */

#define g_view_pages (g_view_region.entries)

typedef char yghv_assert_g_view_pages_fits_page[(sizeof(g_view_pages) <= 4096) ? 1 : -1];
typedef char yghv_assert_g_view_pages_is_one_page[(sizeof(yghv_view_region_t) == 4096) ? 1 : -1];

/*
 * 9.366: THE ISLAND-READ STATE, page-exact.
 *
 * yghv_view_pick_ncr3() runs on EVERY #VMEXIT to choose the NCR3, and it reads
 * g_view_up, g_view_page_count, g_view_observers and writes g_view_to_alt /
 * g_view_to_main. Before this change all of that shared page 0x34000 with
 * mem_watch's hot state (g_watch, g_ring, g_ring_head, g_ring_tail,
 * g_watch_dropped) — 12 symbols, two mechanisms, one page:
 *
 *     g_watch, g_watch_count, g_ring, g_ring_head, g_ring_tail,
 *     g_watch_dropped, g_view_page_count, g_view_obs_count, g_view_observers,
 *     g_view_installs, g_view_to_alt, g_view_to_main
 *
 * The table above (g_view_region) was already made page-exact in 9.365 and this
 * is the same fix one layer down: page-exact for the REGION did not make the
 * module's hot READ state page-exact, so the linker was free to interleave it
 * with the watch module's. Hiding the view table's page would have taken the
 * watch hit ring with it — the 15th crash's condition, relocated.
 */
/*
 * 9.637: ONE OBSERVER IS A PROCESS, NOT A BARE CR3.
 *
 * The 9.636 probe left an observer registered, the process died, and to_alt kept
 * climbing (2400 hits measured) -- the pick was honouring a dead address space,
 * and a CR3 that outlives its process is a CR3 the next process will own. The
 * entry therefore carries the pid and a dead flag the notify sets.
 */
typedef struct {
    uint64_t        cr3;      /* page frame (masked), 0 = free slot */
    uint64_t        pid;      /* owning process, 0 = unnamed / legacy */
    volatile LONG   dead;     /* process exited; pick must ignore this slot */
    volatile LONG   _pad;
} yghv_view_obs_t;

typedef struct {
    volatile LONG   page_count;
    volatile LONG   obs_count;
    volatile LONG   up;
    volatile LONG   _pad;
    volatile LONG64 to_alt;
    volatile LONG64 to_main;
    yghv_view_obs_t obs[YGHV_VIEW_MAX_OBSERVERS];
} yghv_view_hot_t;

typedef union {
    yghv_view_hot_t s;
    uint8_t         page[4096];
} yghv_view_hot_region_t;

DECLSPEC_ALIGN(4096) static yghv_view_hot_region_t g_view_hot;
DECLSPEC_ALIGN(4096) static yghv_view_hot_region_t g_view_hot_pad;  /* separation */

#define g_view_page_count (g_view_hot.s.page_count)
#define g_view_obs_count  (g_view_hot.s.obs_count)
#define g_view_up         (g_view_hot.s.up)
#define g_view_to_alt     (g_view_hot.s.to_alt)
#define g_view_to_main    (g_view_hot.s.to_main)
#define g_view_observers  (g_view_hot.s.obs)
/* 9.783c: a claim marker that can never collide with a real frame (a valid
 * observer cr3 is 4KB-aligned, so 1 is unreachable). Used only between the CAS
 * that claims a slot and the store that publishes the real frame. */
#define YGHV_VIEW_OBS_SENTINEL  ((uint64_t)1)

_Static_assert(sizeof(yghv_view_hot_t) <= 4096, "view hot state fits a page");
_Static_assert(sizeof(yghv_view_hot_region_t) == 4096, "view hot region is exactly one page");

/*
 * 9.637 (P0-a): THE FRAMES WE ARE ALLOWED TO POINT A DECOY AT.
 *
 * Cold state -- touched only when a caller allocates or releases a decoy frame,
 * never by the pick on the exit path -- so it gets its own page for the same
 * reason the hot state did (9.366): hiding one page of this module must not take
 * another module's state with it, and this table must not be interleaved with
 * anything the island reads on every exit.
 *
 * 24 slots: the probe uses 2, mem_bp one per INT3 breakpoint, and the manual
 * path a handful. A full table refuses the add rather than silently accepting an
 * unverifiable frame.
 */
#define YGHV_VIEW_MAX_OWNED 24

typedef struct {
    uint64_t      spa;        /* page frame, 0 = free slot */
    uint32_t      tag;        /* 'VPRL'/'VPDC'/'BPSH' ... who owns it */
    volatile LONG active;
} yghv_view_owned_t;

typedef union {
    yghv_view_owned_t entries[YGHV_VIEW_MAX_OWNED];
    uint8_t           page[4096];
} yghv_view_owned_region_t;

DECLSPEC_ALIGN(4096) static yghv_view_owned_region_t g_view_owned;
DECLSPEC_ALIGN(4096) static yghv_view_owned_region_t g_view_owned_pad;  /* separation */

#define g_view_owned_frames (g_view_owned.entries)

_Static_assert(sizeof(yghv_view_owned_region_t) == 4096, "owned table is exactly one page");

/* Default 0: a decoy must be a frame we allocated. See the header note. */
static volatile LONG g_view_foreign_ok;
static volatile LONG64 g_view_foreign_refused;

/* Cold: only the IOCTL reporting path reads these, never the island. */
static volatile LONG64 g_view_installs;
static volatile LONG64 g_view_fail;
/*
 * 9.683: A REFUSAL THAT WAS NOT COUNTED.
 *
 * "ready=0, alt=0xC7DED000, failures=0, split -> ok=0" was the whole of what a
 * live run could say about a refused split. failures stayed zero because the
 * not-ready branch returned BEFORE any counter, so the one number a caller would
 * look at said nothing happened. The branch also refused a state that repairs
 * itself (see yghv_view_add_ex), which is the actual defect.
 */
static volatile LONG64 g_view_notready;
static volatile LONG64 g_view_lazy_init;

int yghv_view_ready(void) {
    return g_view_up && yghv_protect_fake_alt_pa() != 0;
}

uint64_t yghv_view_main_pa(void) {
    return yghv_protect_fake_main_pa();
}

uint64_t yghv_view_alt_pa(void) {
    return yghv_protect_fake_alt_pa();
}

int yghv_view_init(void) {
    if (yghv_view_ready())
        return 1;

    /* The alt table already exists (built for the C6 fake-write path) and is
     * an identity clone of the main one. Reuse it rather than building a
     * third table: fewer moving parts, and its lifetime is already managed. */
    if (!yghv_protect_fake_alt_pa()) {
        InterlockedIncrement64(&g_view_fail);
        return 0;
    }

    InterlockedExchange(&g_view_up, 1);
    return 1;
}

void yghv_view_stop(void) {
    int i;

    if (!InterlockedExchange(&g_view_up, 0))
        return;

    /* Restore identity for every split page before dropping the registrations,
     * so a still-running guest never sees a half-removed view. */
    for (i = 0; i < YGHV_VIEW_MAX_PAGES; i++) {
        if (InterlockedCompareExchange(&g_view_pages[i].active, 0, 0))
            (void)yghv_view_remove(g_view_pages[i].gpa);
    }
    InterlockedExchange(&g_view_page_count, 0);
    InterlockedExchange(&g_view_obs_count, 0);
    RtlZeroMemory(g_view_observers, sizeof(g_view_observers));
}

/* Is `gpa` already split? Returns the slot index or -1. */
static int yghv_view_find(uint64_t gpa) {
    int i;
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    /*
     * 9.486: SCAN THE WHOLE ARRAY, NOT the LIVE COUNT SLOTS.
     *
     * Same defect as 9.485 in the breakpoint table: this counter is incremented on
     * install and decremented on remove, but the array is NEVER COMPACTED. Removing
     * a slot in the middle leaves table[i].active == 0 while a later slot is
     * still live, and i < n then stops BEFORE that live slot - so the entry
     * becomes invisible to every lookup while still being installed.
     *
     * Validity is decided per slot with active, which this loop already does.
     */
    int n = YGHV_VIEW_MAX_PAGES;

    for (i = 0; i < n && i < YGHV_VIEW_MAX_PAGES; i++) {
        if (InterlockedCompareExchange(&g_view_pages[i].active, 0, 0) &&
            g_view_pages[i].gpa == page)
            return i;
    }
    return -1;
}

/*
 * 9.683: WHY THE SPLIT SAID NO, AND THE STATE THAT NO LONGER SAYS NO.
 *
 * Measured on a fresh boot of 9.680 (device \\.\YuanGuardHV_cbbb0313):
 *
 *     mem-view          -> ready=0 main=0xC7B16000 alt=0xC7DED000
 *                          pages=0 observers=0 to_alt=0 to_main=0 failures=0
 *     mem-view allow 1  -> ok=1
 *     mem-view split    -> ok=0                      (silent, failures still 0)
 *
 * The alt table existed and was fine; g_view_up was 0 because nothing had sent
 * VIEW op 0. yghv_view_ready() therefore answered no, and the function returned
 * at the top without touching a counter -- so the ONE number a caller reads said
 * "nothing happened". tools/yghv_hide_check.ps1 documents that it never sends op
 * 0 ("It never initializes the view subsystem"), and the 9.666 run only worked
 * because a vprobe setup had initialized the view earlier in that boot. A gate
 * that passes because of state left behind by another test is not measuring what
 * it claims to.
 *
 * Two changes, one reason each:
 *
 *  1. INIT IS A PROPERTY, NOT A RITUAL. yghv_view_init() only flips g_view_up
 *     after confirming the alt table exists -- no allocation, no IRQL change.
 *     A split caller that finds the view down can therefore bring it up itself,
 *     which is what every caller already assumed had happened. lazy_init counts
 *     the times that happened, so "it worked without op 0" is visible rather
 *     than folklore.
 *  2. EVERY EXIT SAYS WHY. yghv_view_add_ex() hands back a reason code and the
 *     counters move, so a refusal has a name the client can print. The old
 *     int yghv_view_add() stays as the 0/1 wrapper every existing caller uses.
 */
int yghv_view_add_ex(uint64_t gpa, uint64_t real_spa, uint64_t decoy_spa, uint64_t *why) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int slot;
    int i;
    int reason = YGHV_VIEW_ADD_OK;
    int claimed = 0;   /* 9.783c: this call published the slot, so refuse undoes it */
    int claimedSlot = -1;  /* and WHICH slot, so refuse cannot touch another one */

    if (why)
        *why = YGHV_VIEW_ADD_OK;

    /*
     * PASSIVE-only, and asked FIRST: the answer does not depend on readiness,
     * and a caller at DISPATCH must not be told "not ready" when the truth is
     * "not here". 9.311's lesson in the other direction.
     */
    if (KeAreAllApcsDisabled()) {
        reason = YGHV_VIEW_ADD_IRQL;
        goto refuse;
    }
    if (!page || !decoy_spa) {
        reason = YGHV_VIEW_ADD_BAD_ARG;
        goto refuse;
    }

    if (!yghv_view_ready()) {
        if (!yghv_view_init()) {
            InterlockedIncrement64(&g_view_notready);
            reason = YGHV_VIEW_ADD_NOT_READY;
            goto refuse;
        }
        InterlockedIncrement64(&g_view_lazy_init);
    }

    /*
     * 9.637 (P0-a): THE DECOY MUST BE A FRAME WE STILL OWN.
     *
     * A decoy that came from anywhere else (a user-supplied address, a pool
     * allocation somebody else frees, a frame recycled by the store) is a live
     * NPT leaf pointing at memory we do not control -- the 0x1C7 mechanism. Every
     * in-tree caller now registers its frames; the manual path has to say
     * yghv_view_allow_foreign(1) first, which makes the exception explicit and
     * countable instead of silent.
     */
    if (!yghv_view_foreign_allowed() && !yghv_view_is_owned(decoy_spa)) {
        InterlockedIncrement64(&g_view_foreign_refused);
        reason = YGHV_VIEW_ADD_FOREIGN;
        goto refuse;
    }

    /* Re-splitting an existing page: just update the decoy frame. */
    slot = yghv_view_find(page);
    if (slot >= 0) {
        g_view_pages[slot].decoy_spa = decoy_spa & ~(uint64_t)0xFFFULL;
        if (real_spa)
            g_view_pages[slot].real_spa = real_spa & ~(uint64_t)0xFFFULL;
        goto program;
    }

    for (i = 0; i < YGHV_VIEW_MAX_PAGES; i++) {
        if (!InterlockedCompareExchange(&g_view_pages[i].active, 0, 0)) {
            slot = i;
            goto claim;
        }
    }
    reason = YGHV_VIEW_ADD_FULL;
    goto refuse;                            /* table full */

claim:
    g_view_pages[slot].gpa       = page;
    g_view_pages[slot].real_spa  = real_spa & ~(uint64_t)0xFFFULL;
    g_view_pages[slot].decoy_spa = decoy_spa & ~(uint64_t)0xFFFULL;
    /*
     * 9.783c: REMEMBER THAT THIS CALL PUBLISHED THE SLOT, SO `refuse` CAN UNDO IT.
     *
     * The two remaps below are the only steps that can still fail, and they fail
     * AFTER the slot is visible: active=1 and g_view_page_count were already
     * incremented. Until now `goto refuse` left both alone, so a failed add left
     * the table holding a page whose ALT leaf still pointed at the REAL frame --
     * which makes yghv_view_pick_ncr3 keep handing observers the ALT table: the
     * view is silently ineffective (they see the real page and no counter says
     * so), the slot is consumed permanently, and 32 such failures leave
     * YGHV_VIEW_ADD_FULL with no way back but a reboot.
     *
     * Only a slot claimed by THIS call may be rolled back. A re-split of an
     * existing page arrives at `program` with `claimed` false and keeps its
     * registration.
     */
    claimed = 1;
    claimedSlot = slot;
    /* Publish AFTER the fields are filled  the island scans by count. */
    InterlockedExchange(&g_view_pages[slot].active, 1);
    InterlockedIncrement(&g_view_page_count);

program:
    /*
     * Program BOTH tables explicitly.
     *
     * MAIN keeps the real frame. ALT gets the decoy. We must not rely on the
     * alt still holding an identity mapping: the C6 fake-write path may have
     * repointed the same GPA, and 9.311 showed that a wrong flags argument
     * here is what crashes the box. Use the FULL attribute set
     * (NPT_4K_PAGE_FLAGS), never just the permission bits.
     */
    if (!yghv_protect_npt_remap(page, g_view_pages[slot].real_spa, 0, NULL)) {
        reason = YGHV_VIEW_ADD_MAIN_FAIL;
        goto refuse;
    }
    if (!yghv_protect_npt_remap(page, g_view_pages[slot].decoy_spa, 1, NULL)) {
        reason = YGHV_VIEW_ADD_ALT_FAIL;
        goto refuse;
    }

    InterlockedIncrement64(&g_view_installs);
    return 1;

refuse:
    /*
     * 9.783c: UNDO THE PUBLICATION THE FAILED REMAP LEFT BEHIND.
     *
     * A slot is published (active=1, count++) before the two remaps run, and both
     * can fail -- g_npt_alt not ready, or the 2MB entry's split refused for want
     * of a PT page. Leaving it published let yghv_view_pick_ncr3 treat a
     * half-installed page as a working view (observers got the real frame) and
     * burned a slot until the table was full.
     *
     * The MAIN leaf is restored to identity first: if only the ALT remap failed,
     * MAIN already points at real_spa, which for the in-tree callers IS the
     * identity frame -- but the manual path allows a foreign real frame, so put
     * the page back rather than assume.
     */
    if (claimed && claimedSlot >= 0 && claimedSlot < YGHV_VIEW_MAX_PAGES) {
        (void)yghv_protect_npt_remap(page, page, 0, NULL);
        (void)yghv_protect_npt_remap(page, page, 1, NULL);
        InterlockedExchange(&g_view_pages[claimedSlot].active, 0);
        InterlockedDecrement(&g_view_page_count);
        claimed = 0;
    }
    InterlockedIncrement64(&g_view_fail);
    if (why)
        *why = (uint64_t)reason;
    return 0;
}

int yghv_view_add(uint64_t gpa, uint64_t real_spa, uint64_t decoy_spa) {
    return yghv_view_add_ex(gpa, real_spa, decoy_spa, NULL);
}

int yghv_view_remove(uint64_t gpa) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    int slot = yghv_view_find(page);

    if (slot < 0)
        return 0;
    if (KeAreAllApcsDisabled())
        return 0;

    /* Restore identity in the alt table; main was never changed away from
     * real, so only alt needs the reset. */
    (void)yghv_protect_npt_remap(page, page, 1, NULL);
    InterlockedExchange(&g_view_pages[slot].active, 0);
    InterlockedDecrement(&g_view_page_count);
    return 1;
}

int yghv_view_add_observer_pid(uint64_t cr3, uint64_t pid) {
    int i;
    uint64_t pfn = cr3 & YGHV_PTE_ADDR_MASK;

    if (!yghv_view_ready() || !pfn)
        return 0;

    /* Idempotent: registering twice is a no-op, not a second slot. Re-registering
     * with a pid ANNOTATES the existing slot rather than duplicating it. */
    for (i = 0; i < YGHV_VIEW_MAX_OBSERVERS; i++) {
        if (g_view_observers[i].cr3 == pfn) {
            if (pid)
                g_view_observers[i].pid = pid;
            InterlockedExchange(&g_view_observers[i].dead, 0);
            return 1;
        }
    }
    for (i = 0; i < YGHV_VIEW_MAX_OBSERVERS; i++) {
        /*
         * 9.783c: CLAIM THE SLOT ATOMICALLY, THEN FILL IT.
         *
         * This was 'find an empty slot, write pid/dead, publish cr3', with the
         * empty test and the publication separated by two field writes. Two
         * concurrent observer registrations (an IOCTL has no request-level
         * serialisation) could pass the test on the same index; the second then
         * overwrote the first, g_view_obs_count was incremented twice for one
         * slot, and the displaced observer silently never received the ALT view.
         *
         * YGHV_VIEW_OBS_SENTINEL is a value that can never be a real frame: a
         * valid one is 4KB-aligned, so 1 is free. A CAS from 0 to the sentinel
         * is the claim. Anyone who loses the race moves on to the next index
         * instead of writing over the winner, and a reader that lands between the
         * claim and the publish sees the sentinel -- which matches no
         * guest_cr3 and is skipped, i.e. the slot is simply not an observer yet.
         */
        if ((uint64_t)InterlockedCompareExchange64(
                (volatile LONG64 *)&g_view_observers[i].cr3,
                (LONG64)YGHV_VIEW_OBS_SENTINEL, 0) == 0) {
            g_view_observers[i].pid  = pid;
            InterlockedExchange(&g_view_observers[i].dead, 0);
            /* Publish the frame LAST: it is the slot's validity stamp. */
            InterlockedExchange64((volatile LONG64 *)&g_view_observers[i].cr3,
                                  (LONG64)pfn);
            InterlockedIncrement(&g_view_obs_count);
            return 1;
        }
    }
    InterlockedIncrement64(&g_view_fail);
    return 0;                           /* table full */
}

int yghv_view_add_observer(uint64_t cr3) {
    return yghv_view_add_observer_pid(cr3, 0);
}

int yghv_view_remove_observer(uint64_t cr3) {
    int i;
    uint64_t pfn = cr3 & YGHV_PTE_ADDR_MASK;

    for (i = 0; i < YGHV_VIEW_MAX_OBSERVERS; i++) {
        if (g_view_observers[i].cr3 && g_view_observers[i].cr3 == pfn) {
            InterlockedExchange(&g_view_observers[i].dead, 1);
            InterlockedExchange64((volatile LONG64 *)&g_view_observers[i].cr3, 0);
            g_view_observers[i].pid = 0;
            InterlockedDecrement(&g_view_obs_count);
            return 1;
        }
    }
    return 0;
}

/*
 * 9.637 (P0-b): THE PROCESS THAT OWNED AN OBSERVER SLOT IS GONE.
 *
 * Called from the process-create notify on exit (PASSIVE, before the address
 * space is torn down). Marking dead FIRST means a pick racing this call stops
 * honouring the slot immediately, even before the slot is cleared.
 */
int yghv_view_pid_exit(uint64_t pid) {
    int i, n = 0;

    if (!pid)
        return 0;

    for (i = 0; i < YGHV_VIEW_MAX_OBSERVERS; i++) {
        if (g_view_observers[i].cr3 && g_view_observers[i].pid == pid) {
            InterlockedExchange(&g_view_observers[i].dead, 1);
            g_view_observers[i].cr3 = 0;
            g_view_observers[i].pid = 0;
            InterlockedDecrement(&g_view_obs_count);
            n++;
        }
    }
    return n;
}

int yghv_view_observer_at(int index, uint64_t *cr3, uint64_t *pid, uint64_t *dead) {
    if (index < 0 || index >= YGHV_VIEW_MAX_OBSERVERS)
        return 0;
    if (cr3)  *cr3  = g_view_observers[index].cr3;
    if (pid)  *pid  = g_view_observers[index].pid;
    if (dead) *dead = (uint64_t)InterlockedCompareExchange(&g_view_observers[index].dead, 0, 0);
    return 1;
}

/*
 * Pick the NPT base for the next run.
 *
 * Island-safe: no locks, no allocation, no calls — just a scan of a nonpaged
 * array. Mutations happen only at PASSIVE under the caller's discipline, and
 * a torn read here can only pick the wrong VIEW for one run, never corrupt
 * anything (the worst case is an observer seeing the real page once).
 */
uint64_t yghv_view_pick_ncr3(uint64_t guest_cr3) {
    uint64_t main_pa, alt_pa, pfn;
    int i;

    if (!g_view_up)
        return 0;                       /* caller keeps whatever it had */

    main_pa = yghv_protect_fake_main_pa();
    alt_pa  = yghv_protect_fake_alt_pa();
    if (!main_pa || !alt_pa)
        return 0;

    /* No split pages means the two tables are identical: stay on main so the
     * common case pays nothing. */
    if (InterlockedCompareExchange(&g_view_page_count, 0, 0) <= 0)
        return main_pa;

    pfn = guest_cr3 & YGHV_PTE_ADDR_MASK;
    for (i = 0; i < YGHV_VIEW_MAX_OBSERVERS; i++) {
        if (g_view_observers[i].cr3 && g_view_observers[i].cr3 == pfn) {
            /*
             * 9.637 (P0-b): a slot whose process has exited is NOT an observer.
             *
             * Measured in 9.636: after the observing process died, to_alt kept
             * climbing (2400 hits) because its CR3 still matched, and a CR3 that
             * outlives its process is one the next process gets handed. The dead
             * flag is set by the exit notify before the slot is cleared, so this
             * read is enough even if the clear has not landed yet.
             */
            if (InterlockedCompareExchange(&g_view_observers[i].dead, 0, 0))
                continue;
            InterlockedIncrement64(&g_view_to_alt);
            return alt_pa;
        }
    }

    InterlockedIncrement64(&g_view_to_main);
    return main_pa;
}

/*
 * 9.637 (P0-a): the frame registry. PASSIVE at the call sites that allocate; the
 * lookups are plain array scans with no locks, so a wrong answer can only be
 * "refused", never a torn frame address.
 */
int yghv_view_own_frame(uint64_t spa, uint32_t tag) {
    uint64_t page = spa & ~(uint64_t)0xFFFULL;
    int i;

    if (!page)
        return 0;

    for (i = 0; i < YGHV_VIEW_MAX_OWNED; i++) {
        if (g_view_owned_frames[i].active && g_view_owned_frames[i].spa == page)
            return 1;                   /* already ours */
    }
    for (i = 0; i < YGHV_VIEW_MAX_OWNED; i++) {
        if (!InterlockedCompareExchange(&g_view_owned_frames[i].active, 0, 0)) {
            g_view_owned_frames[i].spa = page;
            g_view_owned_frames[i].tag = tag;
            InterlockedExchange(&g_view_owned_frames[i].active, 1);
            return 1;
        }
    }
    return 0;                           /* registry full: caller must not split */
}

int yghv_view_disown_frame(uint64_t spa) {
    uint64_t page = spa & ~(uint64_t)0xFFFULL;
    int i;

    for (i = 0; i < YGHV_VIEW_MAX_OWNED; i++) {
        if (g_view_owned_frames[i].active && g_view_owned_frames[i].spa == page) {
            InterlockedExchange(&g_view_owned_frames[i].active, 0);
            g_view_owned_frames[i].spa = 0;
            g_view_owned_frames[i].tag = 0;
            return 1;
        }
    }
    return 0;
}

int yghv_view_is_owned(uint64_t spa) {
    uint64_t page = spa & ~(uint64_t)0xFFFULL;
    int i;

    if (!page)
        return 0;
    for (i = 0; i < YGHV_VIEW_MAX_OWNED; i++) {
        if (g_view_owned_frames[i].active && g_view_owned_frames[i].spa == page)
            return 1;
    }
    return 0;
}

void yghv_view_allow_foreign(int allow) {
    InterlockedExchange(&g_view_foreign_ok, allow ? 1 : 0);
}

int yghv_view_foreign_allowed(void) {
    return (int)InterlockedCompareExchange(&g_view_foreign_ok, 0, 0);
}

uint64_t yghv_view_refusals(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_view_foreign_refused, 0, 0);
}

uint64_t yghv_view_owned_count(void) {
    int i, n = 0;

    for (i = 0; i < YGHV_VIEW_MAX_OWNED; i++) {
        if (g_view_owned_frames[i].active)
            n++;
    }
    return (uint64_t)n;
}

void yghv_view_stats_get(yghv_view_stats_t *out) {
    if (!out)
        return;
    out->pages     = (uint64_t)InterlockedCompareExchange(&g_view_page_count, 0, 0);
    out->observers = (uint64_t)InterlockedCompareExchange(&g_view_obs_count, 0, 0);
    out->switches_to_alt  = (uint64_t)InterlockedCompareExchange64(&g_view_to_alt, 0, 0);
    out->switches_to_main = (uint64_t)InterlockedCompareExchange64(&g_view_to_main, 0, 0);
    out->installs  = (uint64_t)InterlockedCompareExchange64(&g_view_installs, 0, 0);
    out->failures  = (uint64_t)InterlockedCompareExchange64(&g_view_fail, 0, 0);
    out->not_ready = (uint64_t)InterlockedCompareExchange64(&g_view_notready, 0, 0);
    out->lazy_init = (uint64_t)InterlockedCompareExchange64(&g_view_lazy_init, 0, 0);
}

void yghv_view_stats_reset(void) {
    InterlockedExchange64(&g_view_to_alt, 0);
    InterlockedExchange64(&g_view_to_main, 0);
    InterlockedExchange64(&g_view_installs, 0);
    InterlockedExchange64(&g_view_fail, 0);
    InterlockedExchange64(&g_view_notready, 0);
    InterlockedExchange64(&g_view_lazy_init, 0);
}


/*
 * 9.633: DIFF ONE GPA BETWEEN MAIN AND ALT.
 *
 * The split view is only meaningful if the two tables actually disagree for a
 * given page, and until this existed there was no way to ask. Everything about
 * 271-274 depends on the answer: "the observer sees a filtered list" is a claim
 * about ALT, and a claim about ALT that nothing can read is a claim nobody can
 * check.
 *
 * Returns 1 when the read succeeded (whether or not the tables differ), 0 when
 * the view is not up or the GPA is unusable. The DIFFERENCE is reported in
 * out[6], because "the tables are identical" is a legitimate answer that must
 * not look like a failure.
 *
 * PASSIVE_LEVEL: it reads the manager through the protect layer, which walks
 * tables the caller has to be able to page in.
 */
int yghv_view_diff(uint64_t gpa, uint64_t *out) {
    uint64_t page = gpa & ~(uint64_t)0xFFFULL;
    uint64_t main_e = 0, alt_e = 0;
    uint64_t main_fr, alt_fr;
    int slot;

    if (!out) return 0;
    RtlZeroMemory(out, 8 * sizeof(uint64_t));
    out[1] = page;
    out[7] = (uint64_t)(INT64)-1;

    if (!yghv_view_ready() || !page)
        return 0;

    slot = yghv_view_find(page);
    out[7] = (uint64_t)(INT64)slot;

    if (!yghv_protect_npt_get_entry_ex(page, 0, &main_e) ||
        !yghv_protect_npt_get_entry_ex(page, 1, &alt_e))
        return 0;

    main_fr = (main_e & YGHV_PTE_ADDR_MASK);
    alt_fr  = (alt_e  & YGHV_PTE_ADDR_MASK);

    out[0] = 1;
    out[2] = main_fr;
    out[3] = alt_fr;
    out[4] = (main_e & 1) ? 1 : 0;
    out[5] = (alt_e  & 1) ? 1 : 0;
    out[6] = (main_fr != alt_fr) ? 1 : 0;
    return 1;
}

/*
 * 9.336 (Tier 7.1): expose the table's address and size so the guard can hide
 * and hash it. This table is ordinary pool memory, guest-reachable, and every
 * newer feature depends on it — main.c's exclude pass predates its existence.
 */
uint64_t *yghv_view_table_va(uint32_t *bytes) {
    if (bytes)
        *bytes = (uint32_t)sizeof(g_view_pages);
    return (uint64_t *)(void *)g_view_pages;
}
