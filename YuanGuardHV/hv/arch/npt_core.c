#include <ntddk.h>

/* 9.381b: how often a PT lookup missed the registry. This used to be silent
 * because the fallback returned something (possibly garbage); now it is a number
 * a test can read. */
static volatile LONG64 g_npt_pt_miss;

/* 9.745: registrations refused because the registry had no slot. Non-zero here
 * means a split was refused rather than silently half-completed; it replaces the
 * silent drop 9.739 described. Readable from user mode so a test can force the
 * registry full and assert the refusal instead of inferring it from a leak. */
static volatile LONG64 g_npt_pt_reg_full;

/* 9.677: how often an island path asked for a split that would have allocated a
 * page table. A refusal is a lost hide/arm (visible as "the operation did not
 * take"); the alternative was 0x139 from inside an exit. Read at unload. */
static volatile LONG g_npt_split_refusals;
#include "npt.h"
#include "debug.h"
/* YGHV_DEBUG_LOG is provided by build.bat; do not redefine locally. */

/* 9.280 (C6 v2): every table this mgr allocates keeps its DIRECT VA recorded
 * (pdpt_va/pd_va for the identity map's p4==0 layout, pt_reg for split PTs).
 * Table access NEVER goes through MmGetVirtualForPhysical (selectively broken
 * on this build: 9.271-9.273). MmAllocateContiguousMemory keeps table PAs
 * under 4GB; the direct-map-free design makes the alt-NPT clone safe. */

/*
 * 9.384: RECORD EVERY NPT PAGE'S PHYSICAL ADDRESS, SO A CRASH ADDRESS CAN BE
 * ANSWERED WITHOUT SYMBOLS.
 *
 * Fifteen restarts, and the last three ended with the same signature: a 0xD1
 * whose faulting addresses were two ADJACENT pages (0x194bfd000/0x194bfe000, then
 * 0x2187f6000/0x2187f7000). Those look like NPT tables, but "look like" is not a
 * measurement, and the .map could not name the crashing instruction reliably
 * (import thunk table around 0x24120 makes any offset in that range ambiguous).
 *
 * This table turns the question into arithmetic: is the faulting address inside
 * the range this driver allocated? Recorded at the ONE place NPT pages are
 * allocated, so it cannot miss a page.
 */
#define YGHV_NPT_PA_MAX 512
static volatile LONG64 g_npt_pa_count;
static DECLSPEC_ALIGN(8) uint64_t g_npt_pa[YGHV_NPT_PA_MAX];

static void yghv_npt_note_pa(uint64_t pa) {
    LONG i = InterlockedIncrement64(&g_npt_pa_count) - 1;
    if (i >= 0 && i < YGHV_NPT_PA_MAX)
        g_npt_pa[i] = pa;
}

int yghv_npt_is_our_page(uint64_t pa) {
    uint64_t page = pa & ~(uint64_t)0xFFFULL;
    LONG n = (LONG)InterlockedCompareExchange64(&g_npt_pa_count, 0, 0);
    LONG i;
    if (n > YGHV_NPT_PA_MAX) n = YGHV_NPT_PA_MAX;
    for (i = 0; i < n; i++)
        if (g_npt_pa[i] == page) return 1;
    return 0;
}

uint64_t yghv_npt_alloc_count(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_npt_pa_count, 0, 0);
}

void yghv_npt_pa_range(uint64_t *lo, uint64_t *hi) {
    uint64_t l = ~(uint64_t)0, h = 0;
    LONG n = (LONG)InterlockedCompareExchange64(&g_npt_pa_count, 0, 0);
    LONG i;
    if (n > YGHV_NPT_PA_MAX) n = YGHV_NPT_PA_MAX;
    for (i = 0; i < n; i++) {
        if (g_npt_pa[i] < l) l = g_npt_pa[i];
        if (g_npt_pa[i] > h) h = g_npt_pa[i];
    }
    if (lo) *lo = (n > 0) ? l : 0;
    if (hi) *hi = (n > 0) ? h : 0;
}

static npt_entry_t *npt_alloc_table(void) {
    npt_entry_t*t=(npt_entry_t*)MmAllocateContiguousMemory(HV_PAGE_SIZE,(PHYSICAL_ADDRESS){.QuadPart=0xFFFFFFFF});
    if(t){
        RtlZeroMemory(t,HV_PAGE_SIZE);
        /* 9.384: note the physical address of every NPT page, so a bugcheck's
         * faulting address can be checked against them arithmetically instead of
         * being guessed from a symbol table that cannot name it. */
        yghv_npt_note_pa(MmGetPhysicalAddress(t).QuadPart);
    }
    return t;
}
static uint64_t npt_va_to_pa(void*va){return MmGetPhysicalAddress(va).QuadPart;}

/*
 * 9.677: A POOL OF PAGE-TABLE PAGES THE ISLAND CAN TAKE FROM WITHOUT ALLOCATING.
 *
 * The first shape of this fix refused to split whenever the caller had APCs
 * disabled -- and irql_contract_check.ps1 rejected it by name, for the reason it
 * was written: at DISPATCH that predicate is always true, so an island function
 * built on it answers the same thing whether there is work to do or not. The
 * gate was right and the mechanism was wrong.
 *
 * The real requirement is not "detect the island", it is "the island must not
 * allocate". So the pages are allocated HERE, once, at PASSIVE load time, and an
 * island split takes one off this list instead of calling the allocator. No
 * context test exists anywhere in the path, so nothing can be misdetected: when
 * the pool is empty the split is REFUSED and counted, at any IRQL, and a caller
 * that is about to lose a hide/arm says so through the refusal count.
 *
 * Unused pages are freed by npt_reserve_release() at unload; pages already taken
 * are ordinary page tables by then and are freed by npt_cleanup's walk, which is
 * why release only walks what is still in the array.
 */
#define YGHV_NPT_RESERVE_PAGES 512
static npt_entry_t *g_npt_res_va[YGHV_NPT_RESERVE_PAGES];
static volatile LONG g_npt_res_free;

void npt_reserve_init(void) {
    LONG i;
    for (i = 0; i < YGHV_NPT_RESERVE_PAGES; i++) {
        npt_entry_t *p = (npt_entry_t *)MmAllocateContiguousMemory(HV_PAGE_SIZE,
                            (PHYSICAL_ADDRESS){.QuadPart = 0xFFFFFFFF});
        if (!p) break;
        RtlZeroMemory(p, HV_PAGE_SIZE);
        g_npt_res_va[i] = p;
    }
    InterlockedExchange(&g_npt_res_free, i);
}

int npt_reserve_free_count(void) {
    return (int)InterlockedCompareExchange(&g_npt_res_free, 0, 0);
}

/*
 * 9.678: THE POOL HAD NO WAY BACK UP.
 *
 * 9.677 made the island allocation-free by taking page-table pages off a pool
 * filled once at load. That closed the reboot, and it left a slower failure in
 * its place: every split that happens after the 512th one is REFUSED, for the
 * rest of the session, with nothing to distinguish "we are out of pages" from
 * "this split is illegal". A hide or an arm that keeps working for an hour and
 * then stops is harder to explain than one that never worked.
 *
 * So there is a refill, and its shape is the whole point: it runs at PASSIVE,
 * from the IOCTL entry, because that is the only context in this driver where
 * waiting and allocating is allowed. It cannot be reached from a VMEXIT and
 * island_alloc_check.ps1 would fail the build if it were.
 *
 * It only runs below a low-water mark. Refilling on every IOCTL would allocate
 * 2MB of contiguous memory per call in the worst case for no reason: the pool is
 * consumed in bursts (an arm splits the pages it needs), so the useful moment to
 * refill is after a burst, not before each request.
 */
#define YGHV_NPT_RESERVE_LOW 64
static volatile LONG64 g_npt_res_refills;
static volatile LONG64 g_npt_res_refill_fail;
static volatile LONG g_npt_res_busy;
static volatile LONG64 g_npt_res_busy_skips;

/*
 * 9.679: TWO IOCTLS CAN ARRIVE AT THE SAME TIME, AND THIS IS NOT A QUEUE.
 *
 * Dispatch is not serialized - two threads can be inside npt_reserve_topup at
 * once - and the 9.678 version had each of them start at the same free index and
 * walk the same slots. The second writer overwrote g_npt_res_va[i] with a fresh
 * page and dropped the first one (4 KB of contiguous memory leaked per overlap),
 * and both incremented g_npt_res_free for the same slot, so the count claimed
 * pages that were never stored. A caller then took a NULL slot - refused, at
 * random, while the pool looked full. That is the same shape as the bug the pool
 * was built to remove: a refusal whose reason does not match reality.
 *
 * One filler at a time, and the loser leaves immediately instead of waiting: a
 * second thread that blocks here would be holding an IRP while the first one is
 * inside the allocator. The skip is counted, so "the refill ran but found the
 * pool already being filled" is a reading and not a guess.
 */
void npt_reserve_topup(void) {
    LONG have;
    LONG i;
    if (InterlockedCompareExchange(&g_npt_res_busy, 1, 0) != 0) {
        InterlockedIncrement64(&g_npt_res_busy_skips);
        return;
    }
    have = (LONG)InterlockedCompareExchange(&g_npt_res_free, 0, 0);
    if (have < 0) have = 0;
    if (have >= YGHV_NPT_RESERVE_PAGES) {
        InterlockedExchange(&g_npt_res_busy, 0);
        return;
    }
    if (have < YGHV_NPT_RESERVE_LOW) {
        for (i = have; i < YGHV_NPT_RESERVE_PAGES; i++) {
            npt_entry_t *p = (npt_entry_t *)MmAllocateContiguousMemory(HV_PAGE_SIZE,
                                (PHYSICAL_ADDRESS){.QuadPart = 0xFFFFFFFF});
            if (!p) { InterlockedIncrement64(&g_npt_res_refill_fail); break; }
            RtlZeroMemory(p, HV_PAGE_SIZE);
            g_npt_res_va[i] = p;
            InterlockedIncrement(&g_npt_res_free);
        }
        InterlockedIncrement64(&g_npt_res_refills);
    }
    InterlockedExchange(&g_npt_res_busy, 0);
}

int npt_reserve_busy_skip_count(void) {
    return (int)InterlockedCompareExchange64(&g_npt_res_busy_skips, 0, 0);
}

int npt_reserve_refill_count(void) {
    return (int)InterlockedCompareExchange64(&g_npt_res_refills, 0, 0);
}

int npt_reserve_refill_fail_count(void) {
    return (int)InterlockedCompareExchange64(&g_npt_res_refill_fail, 0, 0);
}

void npt_reserve_release(void) {
    LONG i, n = (LONG)InterlockedCompareExchange(&g_npt_res_free, 0, 0);
    if (n < 0) n = 0;
    if (n > YGHV_NPT_RESERVE_PAGES) n = YGHV_NPT_RESERVE_PAGES;
    for (i = 0; i < n; i++) {
        if (g_npt_res_va[i]) { MmFreeContiguousMemory(g_npt_res_va[i]); g_npt_res_va[i] = NULL; }
    }
    InterlockedExchange(&g_npt_res_free, 0);
}

/* Take one page off the pool. Non-blocking, allocation-free, safe with GIF=0. */
static npt_entry_t *npt_reserve_take(void) {
    LONG n = InterlockedDecrement(&g_npt_res_free);
    npt_entry_t *p;
    if (n < 0 || n >= YGHV_NPT_RESERVE_PAGES) {
        InterlockedIncrement(&g_npt_res_free);
        return NULL;
    }
    p = g_npt_res_va[n];
    g_npt_res_va[n] = NULL;
    if (!p) {
        InterlockedIncrement(&g_npt_res_free);
        return NULL;
    }
    return p;
}

/*
 * 9.745: hand a page back to the pool after a split refusal.
 *
 * npt_split_4k_safe takes a page before it knows whether the registry will
 * accept its registration. Without this, a refusal would burn a pool page every
 * time -- the same "success-shaped bookkeeping" failure the registry fix is
 * about, one layer down. Puts it back at the top of the free range, which is
 * where npt_reserve_topup() resumes filling, so no slot is stranded.
 *
 * If the range is somehow full (a concurrent topup won), free the page instead
 * of overwriting a live slot.
 */
static void npt_reserve_give_back(npt_entry_t *p) {
    LONG n;
    if (!p) return;
    n = InterlockedIncrement(&g_npt_res_free) - 1;
    if (n < 0 || n >= YGHV_NPT_RESERVE_PAGES || g_npt_res_va[n]) {
        InterlockedDecrement(&g_npt_res_free);
        MmFreeContiguousMemory(p);
        return;
    }
    g_npt_res_va[n] = p;
}

static npt_entry_t *npt_get_pdpt(npt_mgr_t *m, uint32_t p4) {
    if (!m || !m->pml4_va || !m->pml4_va[p4].present) return NULL;
    if (p4 < 512 && m->pdpt_va[p4]) return m->pdpt_va[p4];
    return (npt_entry_t*)MmGetVirtualForPhysical(
        (PHYSICAL_ADDRESS){ .QuadPart = (uint64_t)m->pml4_va[p4].pfn << 12 });
}

static npt_entry_t *npt_get_pd(npt_mgr_t *m, uint32_t p4, uint32_t p2) {
    npt_entry_t *pdpt = npt_get_pdpt(m, p4);
    if (!pdpt || !pdpt[p2].present) return NULL;
    if (p4 == 0 && p2 < 512 && m->pd_va[p2]) return m->pd_va[p2];
    return (npt_entry_t*)MmGetVirtualForPhysical(
        (PHYSICAL_ADDRESS){ .QuadPart = (uint64_t)pdpt[p2].pfn << 12 });
}

static npt_entry_t *npt_get_pt(npt_mgr_t *m, uint32_t p4, uint32_t p2, uint32_t p1) {
    npt_entry_t *pd = npt_get_pd(m, p4, p2);
    uint32_t i;
    uint64_t pt_pa;
    if (!pd || !pd[p1].present || pd[p1].large_page) return NULL;
    pt_pa = (uint64_t)pd[p1].pfn << 12;
    for (i = 0; i < m->pt_reg_count; i++)
        if (m->pt_reg[i].pa == pt_pa) return m->pt_reg[i].va;
    /*
     * 9.381b: NO MmGetVirtualForPhysical FALLBACK.
     *
     * The registry is supposed to hold every split PT, so a miss means either the
     * registry is full or the entry was invalidated - and in both cases the honest
     * answer is "I do not know where this page is", not a translation attempt.
     *
     * mem_pa.c's header states why: "MmGetVirtualForPhysical is not reliable for
     * arbitrary physical pages" - it returns a pointer for some and NULL for
     * others, and a lookup that succeeds at PML4 can silently read garbage deeper
     * down (that is the 9.299 FIX-2 lesson, and it is why mem_pte.c exists).
     *
     * After 9.381 the invalidated slots are reused, so a miss is now genuinely
     * exceptional rather than routine. Returning NULL makes it visible instead of
     * turning it into a bogus pointer.
     */
    InterlockedIncrement64(&g_npt_pt_miss);
    return NULL;
}

/*
 * 9.381: THE REGISTRY REUSES SLOTS, AND THE CLEANUP MUST INVALIDATE THEM.
 *
 * Measured (11th restart, 0xD1 at DISPATCH writing 8 bytes to 0x180e31000 - two
 * adjacent NPT pages): npt_cleanup freed each split PT with
 * MmFreeContiguousMemory(pt) and left pt_reg[r].pa / .va untouched. The registry
 * is PA -> VA memory, so after that free any later lookup for the same PA hands
 * back a VIRTUAL ADDRESS THAT NO LONGER EXISTS.
 *
 * 9.283 (the note at the end of npt_cleanup) fixed DOUBLE FREE. That is a
 * different failure from USE AFTER FREE, and it is the second one that fired:
 *
 *   same VA freed twice                        -> fixed by 9.283
 *   VA taken from pt_reg after its page is gone -> NOT fixed, this is 9.381
 *
 * Two changes, and they have to be made together: invalidating without slot
 * reuse leaves pt_reg_count climbing until the table is full and every lookup
 * falls through to MmGetVirtualForPhysical; reusing without invalidating keeps
 * handing out dead VAs.
 */
static int npt_reg_pt(npt_mgr_t *m, uint64_t pa, npt_entry_t *va) {
    uint32_t i;

    /* Reuse a slot that was invalidated by npt_cleanup (S9.381) before growing.
     *
     * HISTORY, because the next reader will otherwise re-derive it: 9.739
     * measured what happened when this function ran out of slots under the 9.381b
     * world (no MmGetVirtualForPhysical fallback). npt_reg_pt dropped the entry
     * silently, npt_get_pt then answered NULL for that PT, and npt_cleanup's PD
     * walk -- which frees a PT only when the registry still names it, npt_core.c
     * ~796 -- skipped that page. The guest side never noticed, because
     * npt_split_fill rewrites the PDE before registering; what was lost was the
     * driver's own bookkeeping: one contiguous 4 KB page per split past the limit,
     * with no counter anywhere. The default load already consumes ~3 slots
     * (main.c:5585, main.c:581 via the merge helper, plus the hook path), so the
     * budget was not theoretical.
     *
     * 9.745 CLOSED IT: this function now reports the refusal (return 0, counted in
     * g_npt_pt_reg_full) and every caller undoes its split, so "split succeeded"
     * and "the registry knows this PT" can no longer disagree. */
    for (i = 0; i < m->pt_reg_count; i++) {
        if (m->pt_reg[i].pa == 0 && m->pt_reg[i].va == NULL) {
            m->pt_reg[i].pa = pa;
            m->pt_reg[i].va = va;
            return 1;
        }
    }
    if (m->pt_reg_count < NPT_PT_REG_CAP) {
        m->pt_reg[m->pt_reg_count].pa = pa;
        m->pt_reg[m->pt_reg_count].va = va;
        m->pt_reg_count++;
        return 1;
    }
    /*
     * 9.745: REFUSE INSTEAD OF DROPPING (replaces 9.739's silent path).
     *
     * The caller must undo its split. It is allowed to: npt_split_fill rewrote
     * pd[p1] to point at the new PT only moments ago and still has the original
     * 2MB entry in hand, so the region can be put back exactly. Leaving the drop
     * here would hand the caller STATUS_SUCCESS for a region whose PT the
     * registry cannot name, and npt_cleanup would then skip that page's free --
     * one contiguous 4 KB page lost per split past the limit, silently.
     */
    InterlockedIncrement64(&g_npt_pt_reg_full);
    return 0;
}

/*
 * 9.745: is there room for one more registration right now?
 *
 * Called BEFORE a split touches any page table, which is what makes the
 * refusal safe. Two callers can still race the check (dispatch is not
 * serialized), so npt_reg_pt keeps its own refusal path; this only stops the
 * common case from allocating a PT page it would have to throw away.
 */
static int npt_reg_has_room(npt_mgr_t *m) {
    uint32_t i;
    for (i = 0; i < m->pt_reg_count; i++)
        if (m->pt_reg[i].pa == 0 && m->pt_reg[i].va == NULL) return 1;
    return m->pt_reg_count < NPT_PT_REG_CAP;
}

void npt_pt_reg_stats(npt_mgr_t *m, uint32_t *count_out, uint32_t *cap_out,
                      uint64_t *dropped_out, uint64_t *miss_out) {
    if (count_out) *count_out = (m && m->pml4_va) ? m->pt_reg_count : 0;
    if (cap_out) *cap_out = NPT_PT_REG_CAP;
    if (dropped_out) *dropped_out = (uint64_t)InterlockedCompareExchange64(&g_npt_pt_reg_full, 0, 0);
    if (miss_out) *miss_out = (uint64_t)InterlockedCompareExchange64(&g_npt_pt_miss, 0, 0);
}

int npt_init(npt_mgr_t*m,uint64_t mp){
    RtlZeroMemory(m,sizeof(*m));
    m->pml4_va=npt_alloc_table();
    if(!m->pml4_va)return STATUS_INSUFFICIENT_RESOURCES;
    m->pml4_pa=npt_va_to_pa(m->pml4_va);
    if(mp)return npt_identity_map_range(m,0,mp);
    return STATUS_SUCCESS;
}

int npt_identity_map_range(npt_mgr_t*m,uint64_t s,uint64_t e){
    uint64_t pa=s&~(HV_LARGE_PAGE_SIZE-1);
    uint64_t ae=(e+HV_LARGE_PAGE_SIZE-1)&~(HV_LARGE_PAGE_SIZE-1);
    /*
     * 9.489: REFUSE A RANGE THAT LEAVES PML4[0], BECAUSE CLEANUP CANNOT FREE IT.
     *
     * `m->pd_va[]` records a PD page VA ONLY for p4==0 and p2<512 (see the store
     * below and the note in npt.h: "the identity map (0..512GB) only uses p4==0").
     * `npt_cleanup` walks with `pd = m->pd_va[j]` and does `continue` when that is
     * NULL - so every PD allocated under p4 > 0 is UNREACHABLE AT TEARDOWN and is
     * never freed, along with every split PT hanging under it.
     *
     * Measured: the current call site maps 0 .. 0x8000000000 = 512GB, exactly one
     * PML4 entry, so p4 stays 0 and nothing leaks today. The hazard is that the
     * signature invites any end address: this project's own notes describe GNPT as
     * covering 0..1TB, and mapping that would build p4=1, silently leak ~512 PD
     * pages plus their PTs on EVERY unload, and present as "non-paged pool slowly
     * grows" with no error anywhere.
     *
     * Refusing is the honest answer. A caller that genuinely needs >512GB must
     * teach npt_cleanup and the pd_va recording about p4>0 - a deliberate change,
     * not something to discover through a leak.
     */
    if(ae > (uint64_t)NPT_PML4_ENTRY_SPAN)
        return STATUS_INVALID_PARAMETER;

    for(;pa<ae;pa+=HV_LARGE_PAGE_SIZE){
        uint32_t p4=(uint32_t)NPT_PML4_INDEX(pa),p2=(uint32_t)NPT_PDPT_INDEX(pa),p1=(uint32_t)NPT_PD_INDEX(pa);
        if(!m->pml4_va[p4].present){
            npt_entry_t*d=npt_alloc_table();
            if(!d)return STATUS_INSUFFICIENT_RESOURCES;
            m->pml4_va[p4].all=npt_va_to_pa(d)|NPT_4K_PAGE_FLAGS;
            if(p4<512)m->pdpt_va[p4]=d;
        }
        npt_entry_t*d=(p4<512)?m->pdpt_va[p4]:NULL;
        if(!d){
            d=(npt_entry_t*)MmGetVirtualForPhysical((PHYSICAL_ADDRESS){.QuadPart=(uint64_t)m->pml4_va[p4].pfn<<12});
            if(!d)continue;
        }
        if(!d[p2].present){
            npt_entry_t*e2=npt_alloc_table();
            if(!e2)return STATUS_INSUFFICIENT_RESOURCES;
            d[p2].all=npt_va_to_pa(e2)|NPT_4K_PAGE_FLAGS;
            if(p4==0&&p2<512)m->pd_va[p2]=e2;
        }
        npt_entry_t*e2=(p4==0&&p2<512)?m->pd_va[p2]:NULL;
        if(!e2){
            e2=(npt_entry_t*)MmGetVirtualForPhysical((PHYSICAL_ADDRESS){.QuadPart=d[p2].pfn<<12});
            if(!e2)continue;
        }
        e2[p1].all=pa|NPT_LARGE_PAGE_FLAGS;
        m->total_mapped_2mb_pages++;
    }
    m->total_mapped_pages=m->total_mapped_2mb_pages*(HV_LARGE_PAGE_SIZE/HV_PAGE_SIZE);
    return STATUS_SUCCESS;
}

/*
 * 9.677: the last steps of a split, shared by the two entry points below.
 *
 * The two differ in ONE respect -- where the PT page comes from -- and that is
 * the whole fix, so it is the only thing not shared: npt_split_2mb_to_4kb()
 * allocates (PASSIVE callers, load-time mapping), npt_split_4k_safe() takes
 * from the pool. Keeping the rest identical means a fix to the fill logic cannot
 * reach one caller and miss the other.
 */
static int npt_split_fill(npt_mgr_t*m,npt_entry_t*pd,uint32_t p1,npt_entry_t*pt){
    uint64_t base_pa, common, saved;
    uint32_t i;

    /*
     * 9.745: KEEP THE PRE-SPLIT ENTRY. The registration below can refuse, and
     * undoing the split is only possible while the original 2MB entry still
     * exists somewhere. This is 9.742's lesson applied one level up: once
     * pd[p1] names the 4KB page table, pd[p1].pfn no longer means "the 2MB
     * frame", so the 2MB value has to be captured BEFORE the rewrite.
     */
    saved = pd[p1].all;
    base_pa=NPT_PFN_2MB(pd[p1].all)<<21;
    common=pd[p1].all & ((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<3)|
                          (1ULL<<4)|(1ULL<<5)|(1ULL<<6)|(1ULL<<8)|(1ULL<<63));
    for(i=0;i<512;i++){
        pt[i].all=(base_pa+((uint64_t)i<<12))|common;
    }
    pd[p1].all=npt_va_to_pa(pt)|NPT_4K_PAGE_FLAGS;
    if (!npt_reg_pt(m,pd[p1].pfn<<12,pt)) {
        /* Put the 2MB entry back verbatim. The guest never observed the
         * intermediate state: this runs in the caller's context with the tables
         * being edited, and no exit can interleave inside a single C statement
         * sequence that does not yield. */
        pd[p1].all = saved;
        return 0;
    }
    return 1;
}

int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g);

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    if(!pd[p1].large_page)return STATUS_SUCCESS;

    /*
     * 9.745: ASK THE REGISTRY FIRST. Allocating a PT page the registry will
     * refuse is exactly the leak 9.739 found, so the capacity check runs before
     * the allocation, and the post-registration refusal (the racing case) frees
     * what was allocated instead of stranding it.
     */
    if(!npt_reg_has_room(m)) {
        InterlockedIncrement64(&g_npt_pt_reg_full);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    pt=npt_alloc_table();
    if(!pt)return STATUS_INSUFFICIENT_RESOURCES;

    if(!npt_split_fill(m,pd,p1,pt)) {
        MmFreeContiguousMemory(pt);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

/*
 * 9.742: COLLAPSE 512 LEAVES BACK INTO ONE 2MB ENTRY -- the thing PLAN 49 was
 * waiting for. The bit flip is the easy part; the conditions are the work.
 *
 * WHY IT RE-CHECKS INSTEAD OF TRUSTING THE CALLER
 *   Sharing "the caller already asked canmerge" works exactly until someone
 *   calls this from a new path. The four conditions cost four page-table reads
 *   per 2MB region, and checking them here means the primitive is safe alone.
 *
 * WHY THE PT PAGE IS FREED HERE AND NOT BY npt_cleanup
 *   npt_cleanup finds a split PT by walking the PD and only descends into
 *   entries with present && !large_page. Once this function writes a 2MB entry,
 *   that predicate is false -- the walk will never see the page, so if it is not
 *   freed here it leaks for the whole session.
 *
 *   Ownership is single at that moment: npt_reserve_take() sets the pool slot to
 *   NULL when it hands a page out (npt_core.c:227), and the PDE no longer names
 *   it. So this cannot be the 0x19/0x22 double free npt_cleanup warns about --
 *   that one was about freeing pt_reg's entries a second time.
 *
 * ORDER, and why: capture the PT's PA, look it up, rewrite the PDE, then
 * invalidate and free. See the note at the capture site -- reading the PA after
 * the rewrite yields the 2MB frame and would free the wrong page.
 */
int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {
    npt_entry_t *pd, *pt = NULL;
    uint32_t p4 = (uint32_t)NPT_PML4_INDEX(g), p2 = (uint32_t)NPT_PDPT_INDEX(g), p1 = (uint32_t)NPT_PD_INDEX(g);
    uint64_t base, first, cur, refFlags, pt_pa;
    uint64_t accA = 0, accD = 0;
    uint32_t i, pt_slot = 0;

    if (fail_idx) *fail_idx = 0;
    if (detail) *detail = 0;
    if (!m || !m->pml4_va) return STATUS_INVALID_PARAMETER;

    base = g & ~(uint64_t)(HV_LARGE_PAGE_SIZE - 1);
    pd = npt_get_pd(m, p4, p2);
    if (!pd) return STATUS_NOT_FOUND;
    if (!pd[p1].present) return STATUS_NOT_FOUND;

    /* Already one entry: nothing to do, and that is a success, not an error. */
    if (pd[p1].large_page) return STATUS_SUCCESS;

    if (!NT_SUCCESS(npt_get_entry(m, base, &first))) return STATUS_NOT_FOUND;

    /*
     * 9.741's lesson applied here: mask the ADDRESS FIELD as well as A/D.
     * Comparing the whole entry minus A/D made every leaf after the first look
     * different, because the frame is base + i*0x1000 by construction. The
     * reading that caught it was "xor = 0x1000" -- exactly one page of address.
     */
    refFlags = first & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6));

    for (i = 0; i < NPT_ENTRIES_PER_TABLE; i++) {
        uint64_t vg = base + ((uint64_t)i << 12);
        if (!NT_SUCCESS(npt_get_entry(m, vg, &cur))) {
            if (fail_idx) *fail_idx = i;
            return STATUS_NOT_FOUND;
        }
        if (!((cur >> 0) & 1ULL)) {                 /* not present */
            if (fail_idx) *fail_idx = i;
            return STATUS_INVALID_PARAMETER;
        }
        if ((cur >> 7) & 1ULL) {                    /* a larger leaf appeared */
            if (fail_idx) *fail_idx = i;
            if (detail) *detail = cur;
            return STATUS_INVALID_PARAMETER;
        }
        if ((cur & 0x000FFFFFFFFFF000ULL) != (vg & 0x000FFFFFFFFFF000ULL)) {
            /* a remap or redirect lives here; a collapse would drop it silently */
            if (fail_idx) *fail_idx = i;
            if (detail) *detail = cur & 0x000FFFFFFFFFF000ULL;
            return STATUS_INVALID_PARAMETER;
        }
        if ((cur & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6))) != refFlags) {
            if (fail_idx) *fail_idx = i;
            if (detail) *detail = (cur & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6))) ^ refFlags;
            return STATUS_INVALID_PARAMETER;
        }
        /* A/D accumulate on the way up: "was this region touched" must survive
         * the collapse, or the 2MB entry would claim the whole region was never
         * read when some page inside it was. Cleared bits stay cleared. */
        accA |= ((cur >> 5) & 1ULL);
        accD |= ((cur >> 6) & 1ULL);
    }
    first |= (accA << 5) | (accD << 6);

    /*
     * 9.742 -- CAPTURE THE PT's PA BEFORE REWRITING THE PDE.
     *
     * I found this by reading my own first draft: after
     *     pd[p1].all = <2MB entry>
     * the pfn field belongs to the 2MB frame, so pd[p1].pfn<<12 stops naming the
     * page table and starts naming the 2MB region. Recovering the PT from the
     * PDE afterwards would produce a plausible wrong address and free it.
     */
    pt_pa = (uint64_t)pd[p1].pfn << 12;
    for (i = 0; i < m->pt_reg_count; i++) {
        if (m->pt_reg[i].pa == pt_pa && m->pt_reg[i].va) {
            pt = m->pt_reg[i].va;
            pt_slot = i;
            break;
        }
    }
    if (!pt) {
        /* The PDE names a PT the registry does not know: 9.739's silent-drop case
         * (registration past the 256-slot limit). Merging would free a page we
         * cannot account for, so refuse and leave the table exactly as it was. */
        if (fail_idx) *fail_idx = 0;
        return STATUS_NOT_FOUND;
    }

    /* Rewrite the PDE as one 2MB entry: the agreed flags plus PS. */
    pd[p1].all = (base & 0x000FFFFFFFE00000ULL) | refFlags | NPT_LARGE_PAGE_FLAGS;

    /* Invalidate the slot BEFORE the free, so no lookup can observe the page in
     * between -- that gap was the 9.381 use-after-free. */
    m->pt_reg[pt_slot].pa = 0;
    m->pt_reg[pt_slot].va = NULL;

    MmFreeContiguousMemory(pt);
    return STATUS_SUCCESS;
}

/*
 * 9.676: granularity only -- no split, no allocation, safe with GIF=0.
 * Returns 1 when the containing entry is a 2MB page (so npt_map_page would
 * allocate), 0 when a 4KB leaf already exists or no page table is present yet.
 */
int npt_page_is_large(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g);

    if(!m||!m->pml4_va)return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd||!pd[p1].present)return 0;
    return pd[p1].large_page?1:0;
}

/*
 * 9.677: SPLIT, OR REFUSE -- the island must never allocate.
 *
 * 9.676 fixed ONE call site (the #BP leaf flip) by asking npt_page_is_large()
 * and refusing. The same allocation stayed reachable from four other island
 * paths -- yghv_guard_remap_bare, yghv_guard_decoy_bare,
 * yghv_guard_reopen_bare and yghv_protect_arm_page_bare / yghv_bp_rearm_bare --
 * each of which calls npt_split_2mb_to_4kb() (or npt_map_page(), which calls it)
 * directly. They worked only because the arming path happened to split the page
 * earlier at PASSIVE; nothing checked that, and a page armed by any path that
 * skipped the split would reboot the machine from inside an exit -- the 10:02
 * crash shape, with shadow_switches still 0.
 *
 * So the rule moves out of the call sites and into the primitive: a page still
 * under a 2MB entry is split only from the pre-allocated pool, and an empty pool
 * is a refusal, not an allocation. The first version of this gate tested
 * KeAreAllApcsDisabled() and irql_contract_check.ps1 refused it by name -- at
 * DISPATCH that test is always true, so it could not distinguish "nothing to do"
 * from "cannot do it", which is the 15th crash's shape. The pool removes the
 * question instead of answering it.
 */
int npt_split_4k_safe(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g);

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    /* Nothing to split: the common case, and it costs one PD read. */
    if(!pd[p1].large_page)return STATUS_SUCCESS;

    /*
     * Nothing here asks what context it is in -- see the pool comment above. The
     * page comes from memory that already exists, so this is safe with GIF=0, and
     * an empty pool is an ordinary error return rather than a way to tell
     * contexts apart.
     */
    /* 9.745: capacity first, so a refusal costs no pool page. */
    if(!npt_reg_has_room(m)) {
        InterlockedIncrement64(&g_npt_pt_reg_full);
        InterlockedIncrement((volatile LONG*)&g_npt_split_refusals);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    pt=npt_reserve_take();
    if(!pt){
        InterlockedIncrement((volatile LONG*)&g_npt_split_refusals);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    if(!npt_split_fill(m,pd,p1,pt)) {
        npt_reserve_give_back(pt);
        InterlockedIncrement((volatile LONG*)&g_npt_split_refusals);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_SUCCESS;
}

int npt_split_refusal_count(void){
    return (int)InterlockedCompareExchange((volatile LONG*)&g_npt_split_refusals,0,0);
}

int npt_map_page(npt_mgr_t*m,uint64_t g,uint64_t spa,uint64_t flags){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    int st;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    st=npt_split_4k_safe(m,g);
    if(!NT_SUCCESS(st))return st;
    pd=npt_get_pd(m,p4,p2);
    if(!pd||!pd[p1].present)return STATUS_NOT_FOUND;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return STATUS_NOT_FOUND;
    pt[p0].all=(spa&~0xFFFULL)|(flags&0xFFFULL)|(flags&(1ULL<<63));
    return STATUS_SUCCESS;
}

int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    npt_entry_t *e;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(pd[p1].large_page){
        e=&pd[p1];
    }else if(pd[p1].present){
        pt=npt_get_pt(m,p4,p2,p1);
        if(!pt)return STATUS_NOT_FOUND;
        e=&pt[p0];
    }else{
        return STATUS_NOT_FOUND;
    }

    if(f&NPT_PERM_PRESENT)e->all|=1;else e->all&=~1ULL;
    if(f&NPT_PERM_WRITABLE)e->all|=(1ULL<<1);else e->all&=~(1ULL<<1);
    if(f&NPT_PERM_NX)e->all|=(1ULL<<63);else e->all&=~(1ULL<<63);
    return STATUS_SUCCESS;
}

int npt_set_page_perm_range(npt_mgr_t*m,uint64_t g,uint64_t s,uint64_t f){
    uint64_t start=g&~(HV_PAGE_SIZE-1);
    uint64_t end=g+s;
    uint64_t pa;
    /* Iterate per 4K page so a split (4K) region is fully covered and a large
       page is not over-applied beyond the requested range. */
    for(pa=start;pa<end;pa+=HV_PAGE_SIZE){
        int st=npt_split_2mb_to_4kb(m,pa);
        if(st)return st;
        st=npt_set_page_perm(m,pa,f);
        if(st)return st;
    }
    return STATUS_SUCCESS;
}

uint64_t npt_translate(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    if(!m||!m->pml4_va)return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return 0;
    /* Present must be checked before the large-page branch: a non-present
       large page must not return a translation. */
    if(!pd[p1].present)return 0;
    if(pd[p1].large_page){
        return (NPT_PFN_2MB(pd[p1].all)<<21)|(g&(HV_LARGE_PAGE_SIZE-1));
    }
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt||!pt[p0].present)return 0;
    return ((uint64_t)pt[p0].pfn<<12)|(g&0xFFF);
}

/* 9.275: raw-entry writeback (C6 fake-write shadow restore). Armed pages are
 * always 4K (split before arm), so a large-page PDE here is an error. */
int npt_write_entry(npt_mgr_t*m,uint64_t g,uint64_t v){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(pd[p1].large_page)return STATUS_NOT_FOUND;
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return STATUS_NOT_FOUND;
    pt[p0].all=v;
    return STATUS_SUCCESS;
}

uint64_t npt_read_entry(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    if(!m||!m->pml4_va)return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return 0;
    if(pd[p1].large_page)return pd[p1].all;
    if(!pd[p1].present)return 0;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return 0;
    return pt[p0].all;
}

int npt_exclude_pa(npt_mgr_t*m,uint64_t g){
    int st=npt_split_2mb_to_4kb(m,g);
    if(st)return st;
    return npt_set_page_perm(m,g,0);
}

int npt_exclude_range(npt_mgr_t*m,uint64_t g,uint64_t s){
    uint64_t end=g+s;
    uint64_t pa=g&~(HV_PAGE_SIZE-1);
    for(;pa<end;pa+=HV_PAGE_SIZE){
        int st=npt_exclude_pa(m,pa);
        if(st&&st!=STATUS_SUCCESS)return st;
    }
    return STATUS_SUCCESS;
}

int npt_exclude_self(npt_mgr_t*m){
    uint32_t p4,p2,p1;
    npt_entry_t *pdpt,*pd,*pt;
    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    npt_exclude_pa(m,m->pml4_pa);
    for(p4=0;p4<512;p4++){
        if(!m->pml4_va[p4].present)continue;
        pdpt=npt_get_pdpt(m,p4);
        if(!pdpt)continue;
        npt_exclude_pa(m,(uint64_t)m->pml4_va[p4].pfn<<12);
        for(p2=0;p2<512;p2++){
            if(!pdpt[p2].present)continue;
            pd=npt_get_pd(m,p4,p2);
            if(!pd)continue;
            npt_exclude_pa(m,(uint64_t)pdpt[p2].pfn<<12);
            for(p1=0;p1<512;p1++){
                if(!pd[p1].present)continue;
                if(!pd[p1].large_page){
                    pt=npt_get_pt(m,p4,p2,p1);
                    if(pt)npt_exclude_pa(m,(uint64_t)pd[p1].pfn<<12);
                }
            }
        }
    }
    return STATUS_SUCCESS;
}

int npt_cleanup(npt_mgr_t*m){
    /* 9.280: free via the recorded direct VAs (no MmGetVirtualForPhysical). */
    uint32_t i;
    if(m->pml4_va){
        for(i=0;i<512;i++){
            npt_entry_t *pdpt=(i<512)?m->pdpt_va[i]:NULL;
            uint32_t j;
            if(!pdpt)continue;
            for(j=0;j<512;j++){
                if(pdpt[j].present&&!pdpt[j].large_page){
                    uint32_t k;
                    /* PD VAs: recorded only for p4==0 (identity map scope) */
                    npt_entry_t *pd=m->pd_va[j];
                    if(!pd)continue;
                    for(k=0;k<512;k++){
                        if(pd[k].present&&!pd[k].large_page){
                            uint32_t r;
                            npt_entry_t *pt=NULL;
                            uint32_t pt_slot = 0;
                            uint64_t pt_pa=(uint64_t)pd[k].pfn<<12;
                            for(r=0;r<m->pt_reg_count;r++)
                                if(m->pt_reg[r].pa==pt_pa){pt=m->pt_reg[r].va;pt_slot=r;break;}
                            if(pt){
                                MmFreeContiguousMemory(pt);
                                /*
                                 * 9.381: INVALIDATE THE SLOT, or the registry keeps
                                 * handing this dead VA out. Measured consequence:
                                 * 0xD1 writing 8 bytes at DISPATCH to 0x180e31000.
                                 */
                                m->pt_reg[pt_slot].pa = 0;
                                m->pt_reg[pt_slot].va = NULL;
                            }
                        }
                    }
                    MmFreeContiguousMemory(pd);
                }
            }
            MmFreeContiguousMemory(pdpt);
        }
        /* 9.283: do NOT free pt_reg here — every split PT is reachable from
         * its PD and was already freed by the PD walk above; freeing them
         * again is a double free (0x19/0x22 in ExRemovePoolTag at unload,
         * dump 101126-35203-01). pt_reg exists for VA lookup only. */
    }
    if(m->pml4_va)MmFreeContiguousMemory(m->pml4_va);
    RtlZeroMemory(m,sizeof(*m));
    return STATUS_SUCCESS;
}

/*
 * 9.329: read one leaf entry back.
 *
 * npt_set_page_perm() changes bits and returns only a status, so nothing
 * verified that a permission or cache-attribute change actually landed in the
 * table. Tier 4.7 (PWT/PCD) was written exactly that way and never observed —
 * "the call returned success" was the whole evidence. This exposes the entry so
 * a test can assert on the bits themselves.
 *
 * For a 2MB large page the PDE is returned (large_page set), which is the entry
 * a permission change would have hit.
 */
int npt_get_entry(npt_mgr_t*m,uint64_t g,uint64_t*out){
    npt_entry_t *pd, *pt;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);

    if(!m||!m->pml4_va||!out)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(pd[p1].large_page){ *out=pd[p1].all; return STATUS_SUCCESS; }
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    pt=npt_get_pt(m,p4,p2,p1);
    if(!pt)return STATUS_NOT_FOUND;
    *out=pt[p0].all;
    return STATUS_SUCCESS;
}