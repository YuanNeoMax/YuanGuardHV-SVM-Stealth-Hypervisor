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
/* ARCH-01b diagnostics (observability only; never replace the legacy counters).
 * reg_claims/reg_aborts count READY publishes and pre-publication invalidations;
 * commit_lost counts split small publish whose READY slot was already invalidated
 * by a racing merge (split linearized before merge: reported SUCCESS);
 * pde_retry_refusals counts bounded PDE writer retries exhausted;
 * reg_seq_bad/reg_anomaly are fail-closed 61-bit sequence/invalidation anomalies. */
static volatile LONG64 g_npt_reg_claims;
static volatile LONG64 g_npt_reg_aborts;
static volatile LONG64 g_npt_reg_commit_lost;
static volatile LONG64 g_npt_reg_commit_fail;  /* ARCH-01c F2: non-race commit failure (fail-closed, never SUCCESS) */
static volatile LONG64 g_npt_pde_retry_refusals;
static volatile LONG64 g_npt_reg_seq_bad;
static volatile LONG64 g_npt_reg_anomaly;
/* ARCH-01c diagnostics (all observational; existing counters unchanged). */
static volatile LONG64 g_npt_reader_active;
static volatile LONG64 g_npt_reader_full;
static volatile LONG64 g_npt_reader_epoch_bad;
static volatile LONG64 g_npt_pt_writer_busy;
static volatile LONG64 g_npt_pt_writer_full;
static volatile LONG64 g_npt_pt_writer_stale;
static volatile LONG64 g_npt_retire_pending;
static volatile LONG64 g_npt_retire_reclaimed;
static volatile LONG64 g_npt_retire_deferred;
static volatile LONG64 g_npt_retire_busy;
static volatile LONG64 g_npt_retire_giveback;
static volatile LONG64 g_npt_retire_to_reserve_retired;
static volatile LONG64 g_npt_retire_giveback_bad;
static volatile LONG64 g_npt_retire_alloc_freed;
static volatile LONG64 g_npt_retire_quarantine_left;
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
 * 9.677 / M4 ARCH-01a: A POOL OF PAGE-TABLE PAGES THE ISLAND CAN TAKE FROM
 * WITHOUT ALLOCATING -- NOW A GENERATION-TAGGED LOCK-FREE FREE STACK.
 *
 * The first shape of the 9.677 fix refused to split whenever the caller had
 * APCs disabled; irql_contract_check.ps1 rejected that by name, and rightly:
 * at DISPATCH that predicate is always true, so it cannot say whether there is
 * work to do. The requirement is not "detect the island", it is "the island
 * must not allocate/free". Pages are therefore allocated here at PASSIVE
 * load time, and an island split takes one from this reserve instead of
 * calling the allocator. When the reserve is empty the split is REFUSED and
 * counted, at any IRQL. No context test exists anywhere in the path.
 *
 * Two earlier reserve shapes are DELETED, not kept:
 *   9.678: g_npt_res_va[] + g_npt_res_free counter, topup filled from the
 *          counter as an array index while take/give_back moved that counter
 *          without the topup lock. M2 found the topup-vs-take and
 *          give-vs-topup counterexamples (free count wrong, a returned page
 *          overwritten and leaked).
 *   9.745: give_back put a page at the counter index and called
 *          MmFreeContiguousMemory when the slot was occupied -- on the
 *          island path (GIF=0) that is a free from inside an exit.
 *
 * M4 ARCH-01a replaces both with the protocol proven in
 * plans/architecture-improvement/m4/reserve_model.py:
 *
 *   head (one 64-bit word, CAS only) = tag:54 | slot index:10
 *     index 0..511 names a slot; 0x3FF is NIL (empty stack).
 *     The tag starts at 1 and NEVER wraps to 0: every successful head CAS
 *     (push or pop) advances it by one. A stale head snapshot therefore fails
 *     the CAS even if the same index is back on top with newer contents (ABA).
 *     At TAG_MAX a take refuses (NULL), a give_back retires the page for
 *     PASSIVE reclaim, and a topup aborts its new page; all fail-closed.
 *
 *   slot { page, state, gen, next }:
 *     EMPTY  --topup(PASSIVE: alloc, exclusive write, CAS push)--> FREE
 *     FREE   --take(CAS pop wins: gen++, state=TAKEN)-------------> TAKEN
 *     TAKEN  --give_back(claim gen CAS g->g+1; state=RETURNING; write next; FREE; CAS push)--> FREE
 *     TAKEN  --give_back(owner-only anomaly/tag-wrap after claim)--> RETIRED
 *     RETIRED --PASSIVE reclaim/release: free page, gen++, EMPTY--> EMPTY
 *
 *   take returns a handle {page, idx, gen}. give_back validates the handle
 *   against a TAKEN slot and claims it with an atomic 64-bit CAS on the slot's
 *   gen word (g -> g+1) followed by state TAKEN->RETURNING, so only a caller
 *   still holding the slot's exact current generation can win. A duplicate,
 *   stale-generation or foreign handle is REJECTED without changing the slot,
 *   freeing anything or setting RETIRED; in particular a giver paused after
 *   validating cannot steal/retire a slot that was returned and re-taken by
 *   someone else meanwhile (its old-gen CAS fails).
 *   Only the exclusive owner may mark its page RETIRED; RETIRED pages are
 *   recorded in a 512-bit pending bitmap (one bit per slot, no allocation)
 *   and freed later ONLY on PASSIVE paths. take/give_back never allocate,
 *   never free and never wait: they are safe with GIF=0 at DISPATCH.
 *
 *   Old 9.678 refill is now PASSIVE-only npt_reserve_topup, still single-
 *   flighted by topup_busy (losers leave immediately and count a busy skip).
 *   It first reclaims RETIRED pages, then -- only below the low-water gauge --
 *   scans for EMPTY slots, allocates a page for each, and pushes it. It never
 *   uses a count as a slot index and never touches FREE/TAKEN/RETIRED slots.
 *
 *   free_gauge is a stack-depth GAUGE, not an ownership authority: the CAS
 *   linearization point and the gauge update are separate instructions, so
 *   concurrent readers may briefly see it off by one (even negative). It only
 *   drives the topup low-water heuristic and the diagnostic trace. take
 *   decides empty from head==NIL; ownership is decided only by head and slot
 *   state. At a quiescent point the gauge equals the reachable stack depth.
 *
 * Known boundary of ARCH-01a only: npt_merge_4kb_to_2mb and npt_cleanup still
 * free taken PT pages directly. Their slots remain TAKEN (not returned to
 * this stack), so release skips them and cannot double-free them; returning
 * them through handles belongs to the later ARCH-01c integration.
 */
#define YGHV_NPT_RESERVE_PAGES 512u
#define YGHV_NPT_RES_SLOTS YGHV_NPT_RESERVE_PAGES
#define YGHV_NPT_RES_IDX_BITS 10u
#define YGHV_NPT_RES_IDX_MASK ((1ULL << YGHV_NPT_RES_IDX_BITS) - 1ULL)
#define YGHV_NPT_RES_NIL 0x3FFu
#define YGHV_NPT_RES_TAG_BITS (64u - YGHV_NPT_RES_IDX_BITS)
#define YGHV_NPT_RES_TAG_MAX ((1ULL << YGHV_NPT_RES_TAG_BITS) - 1ULL)
#define YGHV_NPT_RES_INIT_HEAD ((1ULL << YGHV_NPT_RES_IDX_BITS) | YGHV_NPT_RES_NIL)
#define YGHV_NPT_RES_LOW 64u

static __forceinline uint64_t yghv_res_head(uint32_t idx, uint64_t tag) {
    return ((tag & YGHV_NPT_RES_TAG_MAX) << YGHV_NPT_RES_IDX_BITS) |
           ((uint64_t)idx & YGHV_NPT_RES_IDX_MASK);
}
static __forceinline uint32_t yghv_res_head_idx(uint64_t h) {
    return (uint32_t)(h & YGHV_NPT_RES_IDX_MASK);
}
static __forceinline uint64_t yghv_res_head_tag(uint64_t h) {
    return (h >> YGHV_NPT_RES_IDX_BITS) & YGHV_NPT_RES_TAG_MAX;
}

typedef enum {
    YGHV_NPT_SLOT_EMPTY = 0,
    YGHV_NPT_SLOT_FREE = 1,
    YGHV_NPT_SLOT_TAKEN = 2,
    YGHV_NPT_SLOT_RETIRED = 3,
    YGHV_NPT_SLOT_RETURNING = 4
} YGHV_NPT_SLOT_STATE;

typedef struct _YGHV_NPT_RES_SLOT {
    npt_entry_t *page;
    uint64_t pa;                 /* PASSIVE-precomputed PA; read by take for h->pa */
    volatile LONG state;
    volatile ULONG64 gen;
    volatile ULONG32 next;
} YGHV_NPT_RES_SLOT;

/* YGHV_NPT_RES_HANDLE {page,idx,gen,pa} now lives in npt.h (registry stores it). */

typedef struct _YGHV_NPT_RESERVE {
    YGHV_NPT_RES_SLOT slots[YGHV_NPT_RES_SLOTS];
    volatile LONG64 head;
    volatile LONG free_gauge;
    volatile LONG topup_busy;
    volatile LONG reclaim_busy;
    volatile LONG64 refills;
    volatile LONG64 refill_fail;
    volatile LONG64 busy_skips;
    volatile ULONG64 retired_pending[YGHV_NPT_RES_SLOTS / 64u];
    volatile LONG64 retired_count;
    volatile LONG64 reclaimed_count;
    volatile LONG64 give_rejected;
    volatile LONG64 retired_full;
    volatile LONG64 tag_wrap_stops;
    volatile LONG64 bad_head;
} YGHV_NPT_RESERVE;

static YGHV_NPT_RESERVE g_npt_res;

/* PASSIVE load-time init: prefill slots 0..n-1 as a stack (top n-1), tag=1. */
void npt_reserve_init(void) {
    uint32_t i, n = 0, prev_idx = YGHV_NPT_RES_NIL;
    RtlZeroMemory(&g_npt_res, sizeof(g_npt_res));
    InterlockedExchange64(&g_npt_res.head, (LONG64)YGHV_NPT_RES_INIT_HEAD);
    for (i = 0; i < YGHV_NPT_RES_SLOTS; i++) {
        npt_entry_t *p = (npt_entry_t *)MmAllocateContiguousMemory(HV_PAGE_SIZE,
                            (PHYSICAL_ADDRESS){ .QuadPart = 0xFFFFFFFF });
        if (!p) break;
        RtlZeroMemory(p, HV_PAGE_SIZE);
        g_npt_res.slots[i].page = p;
        g_npt_res.slots[i].pa = (uint64_t)MmGetPhysicalAddress(p).QuadPart;
        g_npt_res.slots[i].state = YGHV_NPT_SLOT_FREE;
        g_npt_res.slots[i].gen = 1;
        g_npt_res.slots[i].next = prev_idx;
        prev_idx = i;
        n++;
    }
    if (n)
        InterlockedExchange64(&g_npt_res.head, (LONG64)yghv_res_head(n - 1, 1));
    InterlockedExchange(&g_npt_res.free_gauge, (LONG)n);
}

/* Gauge only -- see the header comment. Never used for ownership/emptiness. */
int npt_reserve_free_count(void) {
    return (int)InterlockedCompareExchange(&g_npt_res.free_gauge, 0, 0);
}

/*
 * Take one page off the stack and return a handle. Non-blocking,
 * allocation-free, free-free and safe with GIF=0 / at DISPATCH.
 * Only the CAS winner removes the top slot; it owns that slot exclusively
 * until it publishes it TAKEN with the new generation recorded in *out.
 */
static npt_entry_t *npt_reserve_take(YGHV_NPT_RES_HANDLE *out) {
    if (!out) return NULL;
    for (;;) {
        uint64_t old = (uint64_t)InterlockedCompareExchange64(&g_npt_res.head, 0, 0);
        uint32_t idx = yghv_res_head_idx(old);
        uint64_t tag = yghv_res_head_tag(old);
        YGHV_NPT_RES_SLOT *s;
        uint32_t nxt;
        uint64_t newh, ng;
        if (idx == YGHV_NPT_RES_NIL) return NULL;
        if (idx >= YGHV_NPT_RES_SLOTS) {
            InterlockedIncrement64(&g_npt_res.bad_head);
            return NULL;
        }
        if (tag == 0) {
            InterlockedIncrement64(&g_npt_res.bad_head);
            return NULL;
        }
        if (tag >= YGHV_NPT_RES_TAG_MAX) {
            InterlockedIncrement64(&g_npt_res.tag_wrap_stops);
            return NULL;
        }
        s = &g_npt_res.slots[idx];
        if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_FREE) {
            InterlockedIncrement64(&g_npt_res.bad_head);
            return NULL;
        }
        if (s->gen == ~(uint64_t)0) {
            InterlockedIncrement64(&g_npt_res.bad_head);
            return NULL;
        }
        nxt = s->next;
        if (nxt != YGHV_NPT_RES_NIL && nxt >= YGHV_NPT_RES_SLOTS) {
            InterlockedIncrement64(&g_npt_res.bad_head);
            return NULL;
        }
        newh = yghv_res_head(nxt, tag + 1);
        if ((uint64_t)InterlockedCompareExchange64(&g_npt_res.head,
                (LONG64)newh, (LONG64)old) != old)
            continue;
        /* CAS winner: the slot is off the stack and owned by this thread. */
        ng = (uint64_t)InterlockedIncrement64((volatile LONG64 *)&s->gen);
        InterlockedExchange(&s->state, YGHV_NPT_SLOT_TAKEN);
        InterlockedDecrement(&g_npt_res.free_gauge);
        out->page = s->page;
        out->idx = idx;
        out->gen = ng;
        out->pa = s->pa;
        return out->page;
    }
}

typedef enum {
    YGHV_NPT_GB_OK = 0,
    YGHV_NPT_GB_REJECTED = 1,
    YGHV_NPT_GB_RETIRED = 2
} YGHV_NPT_GB_RESULT;

/*
 * Hand a taken page back. Validates state/page/gen, then claims the slot
 * atomically by CAS on the 8-byte-aligned gen word (g -> g+1) and marking
 * state RETURNING. The gen CAS is the ownership condition: a duplicate giver,
 * or an old giver preempted between validation and claim after another giver
 * returned the slot and a taker re-issued it, sees a different gen and is
 * REJECTED with no write at all. Only the gen-CAS winner can reach the
 * recheck/retire/push code. Rejections never change the slot, free, or retire
 * anything. Only the exclusive winner can retire (metadata anomaly after
 * claim, corrupt head, or tag exhausted); retiring only marks RETIRED +
 * pending bit for PASSIVE reclaim -- NO free happens here, so this is safe
 * on the GIF=0 island.
 */
static YGHV_NPT_GB_RESULT npt_reserve_give_back(const YGHV_NPT_RES_HANDLE *h) {
    YGHV_NPT_RES_SLOT *s;
    uint64_t old, tag, newh, cur_gen;
    if (!h || h->idx >= YGHV_NPT_RES_SLOTS || !h->page) {
        InterlockedIncrement64(&g_npt_res.give_rejected);
        return YGHV_NPT_GB_REJECTED;
    }
    s = &g_npt_res.slots[h->idx];
    cur_gen = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&s->gen, 0, 0);
    if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_TAKEN ||
        s->page != h->page || h->gen == ~(uint64_t)0 || cur_gen != h->gen) {
        InterlockedIncrement64(&g_npt_res.give_rejected);
        return YGHV_NPT_GB_REJECTED;
    }
    /* Atomic claim keyed by the generation. Only a caller whose handle still
     * names the slot's exact current generation may advance it g->g+1. After
     * another giver returned the slot and a taker re-issued it (gen >= g+2),
     * or a concurrent giver already claimed it (gen g+1), this CAS fails and
     * returns REJECTED without touching state/page/pending. */
    if ((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&s->gen,
            (LONG64)(h->gen + 1), (LONG64)h->gen) != h->gen) {
        InterlockedIncrement64(&g_npt_res.give_rejected);
        return YGHV_NPT_GB_REJECTED;
    }
    /* From here this caller is the exclusive claim winner: gen is already
     * h->gen+1 and no other giver can match the old generation. Mark RETURNING
     * and recheck owner metadata; a mismatch is now provably an owner-only
     * anomaly (no other owner can exist in this generation), so it may retire. */
    if (InterlockedCompareExchange(&s->state, YGHV_NPT_SLOT_RETURNING,
                                   YGHV_NPT_SLOT_TAKEN) != YGHV_NPT_SLOT_TAKEN ||
        s->page != h->page ||
        (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&s->gen, 0, 0) != h->gen + 1)
        goto retire;
    InterlockedExchange(&s->state, YGHV_NPT_SLOT_FREE);
    for (;;) {
        uint32_t old_idx;
        old = (uint64_t)InterlockedCompareExchange64(&g_npt_res.head, 0, 0);
        tag = yghv_res_head_tag(old);
        old_idx = yghv_res_head_idx(old);
        if (tag == 0 || (old_idx != YGHV_NPT_RES_NIL && old_idx >= YGHV_NPT_RES_SLOTS)) {
            InterlockedIncrement64(&g_npt_res.bad_head);
            goto retire;
        }
        if (tag >= YGHV_NPT_RES_TAG_MAX) {
            InterlockedIncrement64(&g_npt_res.tag_wrap_stops);
            goto retire;
        }
        s->next = old_idx;
        newh = yghv_res_head(h->idx, tag + 1);
        if ((uint64_t)InterlockedCompareExchange64(&g_npt_res.head,
                (LONG64)newh, (LONG64)old) == old) {
            InterlockedIncrement(&g_npt_res.free_gauge);
            return YGHV_NPT_GB_OK;
        }
    }
retire:
    /* Owner-only path: slot is not on the stack; park it for PASSIVE reclaim. */
    InterlockedExchange(&s->state, YGHV_NPT_SLOT_RETIRED);
    {
        uint32_t w = h->idx >> 6;
        uint32_t b = h->idx & 63u;
        LONG64 m = (LONG64)(1ULL << b);
        if (InterlockedOr64((volatile LONG64 *)&g_npt_res.retired_pending[w], m) & m)
            InterlockedIncrement64(&g_npt_res.retired_full);
    }
    InterlockedIncrement64(&g_npt_res.retired_count);
    return YGHV_NPT_GB_RETIRED;
}

/*
 * PASSIVE-only reclaim. Caller serialization: topup holds topup_busy while
 * calling this; release is exclusive at unload/rollback after consumers stop.
 * Only a slot whose pending bit is set AND whose state is RETIRED is freed;
 * a stale bit is cleared without touching the slot. The page is detached
 * before the free and the slot becomes EMPTY only after it, then the bit is
 * cleared -- topup cannot reuse the slot until this scan returns, so a fresh
 * retirement of the same slot cannot race this clear.
 */
static void npt_reserve_reclaim_retired(void) {
    uint32_t w;
    if (InterlockedCompareExchange(&g_npt_res.reclaim_busy, 1, 0) != 0)
        return;
    for (w = 0; w < YGHV_NPT_RES_SLOTS / 64u; w++) {
        uint64_t bits = (uint64_t)InterlockedCompareExchange64(
            (volatile LONG64 *)&g_npt_res.retired_pending[w], 0, 0);
        while (bits != 0) {
            uint64_t t = bits;
            ULONG b = 0;
            uint32_t idx;
            YGHV_NPT_RES_SLOT *s;
            LONG64 m;
            while ((t & 1ULL) == 0) { t >>= 1; b++; }
            idx = w * 64u + b;
            s = &g_npt_res.slots[idx];
            m = (LONG64)(1ULL << b);
            if (InterlockedCompareExchange(&s->state, 0, 0) == YGHV_NPT_SLOT_RETIRED) {
                npt_entry_t *p = s->page;
                s->page = NULL;
                s->pa = 0;
                s->next = YGHV_NPT_RES_NIL;
                if (p) MmFreeContiguousMemory(p);
                else InterlockedIncrement64(&g_npt_res.bad_head);
                InterlockedIncrement64((volatile LONG64 *)&s->gen);
                InterlockedExchange(&s->state, YGHV_NPT_SLOT_EMPTY);
                InterlockedIncrement64(&g_npt_res.reclaimed_count);
            }
            InterlockedAnd64((volatile LONG64 *)&g_npt_res.retired_pending[w], ~m);
            bits &= bits - 1;
        }
    }
    InterlockedExchange(&g_npt_res.reclaim_busy, 0);
}

/* See the header comment for the 9.678 refill shape. PASSIVE only. */
void npt_reserve_topup(void) {
    LONG have;
    uint32_t i;
    if (InterlockedCompareExchange(&g_npt_res.topup_busy, 1, 0) != 0) {
        InterlockedIncrement64(&g_npt_res.busy_skips);
        return;
    }
    npt_reserve_reclaim_retired();
    have = (LONG)InterlockedCompareExchange(&g_npt_res.free_gauge, 0, 0);
    if (have < 0) have = 0;
    if (have >= (LONG)YGHV_NPT_RESERVE_PAGES || have >= (LONG)YGHV_NPT_RES_LOW) {
        InterlockedExchange(&g_npt_res.topup_busy, 0);
        return;
    }
    for (i = 0; i < YGHV_NPT_RES_SLOTS; i++) {
        YGHV_NPT_RES_SLOT *s = &g_npt_res.slots[i];
        npt_entry_t *p;
        int stop_scan = 0;
        if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_EMPTY)
            continue;
        p = (npt_entry_t *)MmAllocateContiguousMemory(HV_PAGE_SIZE,
                (PHYSICAL_ADDRESS){ .QuadPart = 0xFFFFFFFF });
        if (!p) {
            InterlockedIncrement64(&g_npt_res.refill_fail);
            break;
        }
        RtlZeroMemory(p, HV_PAGE_SIZE);
        s->page = p;
        s->pa = (uint64_t)MmGetPhysicalAddress(p).QuadPart;
        s->next = YGHV_NPT_RES_NIL;
        InterlockedIncrement64((volatile LONG64 *)&s->gen);
        for (;;) {
            uint32_t old_idx;
            uint64_t old, tag, newh;
            old = (uint64_t)InterlockedCompareExchange64(&g_npt_res.head, 0, 0);
            tag = yghv_res_head_tag(old);
            old_idx = yghv_res_head_idx(old);
            if (tag == 0 || (old_idx != YGHV_NPT_RES_NIL && old_idx >= YGHV_NPT_RES_SLOTS)) {
                InterlockedIncrement64(&g_npt_res.bad_head);
                stop_scan = 1;
                break;
            }
            if (tag >= YGHV_NPT_RES_TAG_MAX) {
                InterlockedIncrement64(&g_npt_res.tag_wrap_stops);
                stop_scan = 1;
                break;
            }
            s->state = YGHV_NPT_SLOT_FREE;
            s->next = old_idx;
            newh = yghv_res_head(i, tag + 1);
            if ((uint64_t)InterlockedCompareExchange64(&g_npt_res.head,
                    (LONG64)newh, (LONG64)old) == old) {
                InterlockedIncrement(&g_npt_res.free_gauge);
                break;
            }
        }
        if (stop_scan) {
            /* New page was never published: PASSIVE may free it here. */
            s->page = NULL;
            s->pa = 0;
            s->next = YGHV_NPT_RES_NIL;
            InterlockedExchange(&s->state, YGHV_NPT_SLOT_EMPTY);
            MmFreeContiguousMemory(p);
            break;
        }
    }
    InterlockedIncrement64(&g_npt_res.refills);
    InterlockedExchange(&g_npt_res.topup_busy, 0);
}

int npt_reserve_busy_skip_count(void) {
    return (int)InterlockedCompareExchange64(&g_npt_res.busy_skips, 0, 0);
}

int npt_reserve_refill_count(void) {
    return (int)InterlockedCompareExchange64(&g_npt_res.refills, 0, 0);
}

int npt_reserve_refill_fail_count(void) {
    return (int)InterlockedCompareExchange64(&g_npt_res.refill_fail, 0, 0);
}

/*
 * PASSIVE release at unload / failed-entry rollback, after consumers stopped.
 * Frees FREE and RETIRED pages (after reclaim); TAKEN pages belong to
 * npt_cleanup and are left untouched so release can never double-free them.
 * Idempotent: a second call sees only EMPTY/TAKEN and frees nothing further.
 */
void npt_reserve_release(void) {
    uint32_t i, w;
    npt_reserve_reclaim_retired();
    for (i = 0; i < YGHV_NPT_RES_SLOTS; i++) {
        YGHV_NPT_RES_SLOT *s = &g_npt_res.slots[i];
        LONG st = InterlockedCompareExchange(&s->state, 0, 0);
        if (st == YGHV_NPT_SLOT_FREE || st == YGHV_NPT_SLOT_RETIRED) {
            npt_entry_t *p = s->page;
            s->page = NULL;
            s->pa = 0;
            s->next = YGHV_NPT_RES_NIL;
            InterlockedExchange(&s->state, YGHV_NPT_SLOT_EMPTY);
            InterlockedIncrement64((volatile LONG64 *)&s->gen);
            if (p) MmFreeContiguousMemory(p);
            else if (st == YGHV_NPT_SLOT_RETIRED) InterlockedIncrement64(&g_npt_res.bad_head);
            if (st == YGHV_NPT_SLOT_RETIRED) InterlockedIncrement64(&g_npt_res.reclaimed_count);
        } else if (st == YGHV_NPT_SLOT_TAKEN) {
            /* Still referenced by PDE/registry; npt_cleanup owns its free. */
        } else if (st == YGHV_NPT_SLOT_RETURNING) {
            InterlockedIncrement64(&g_npt_res.bad_head);
        } else if (st == YGHV_NPT_SLOT_EMPTY) {
            if (s->page != NULL) InterlockedIncrement64(&g_npt_res.bad_head);
        } else {
            InterlockedIncrement64(&g_npt_res.bad_head);
        }
    }
    for (w = 0; w < YGHV_NPT_RES_SLOTS / 64u; w++)
        InterlockedExchange64((volatile LONG64 *)&g_npt_res.retired_pending[w], 0);
    InterlockedExchange(&g_npt_res.free_gauge, 0);
    InterlockedExchange64(&g_npt_res.head, (LONG64)YGHV_NPT_RES_INIT_HEAD);
}

static npt_entry_t *npt_get_pdpt(npt_mgr_t *m, uint32_t p4) {
    /* ARCH-02a: the manager's cached direct VA is the only mapping source.
     * No MmGetVirtualForPhysical fallback: a missing cache is fail-closed. */
    if (!m || !m->pml4_va || p4 >= 512 || !m->pml4_va[p4].present) return NULL;
    return m->pdpt_va[p4];
}

static npt_entry_t *npt_get_pd(npt_mgr_t *m, uint32_t p4, uint32_t p2) {
    npt_entry_t *pdpt = npt_get_pdpt(m, p4);
    if (!pdpt || p2 >= 512 || !pdpt[p2].present) return NULL;
    /* Only p4==0 identity mappings are cached (NPT_PML4_ENTRY_SPAN <= 512GB). */
    if (p4 == 0) return m->pd_va[p2];
    return NULL;
}

/*
 * M4 ARCH-01b: ATOMIC PT REGISTRY AND STABLE LOOKUP.
 *
 * Old (9.381/9.739/9.745): {pa,va} array scanned up to pt_reg_count; writers wrote
 * pa then va non-atomically and appended with pt_reg_count++ -- two claimants
 * could overwrite each other or lose a count, and a reader could observe a
 * half-written pair. New: each slot has a 64-bit control word
 *     ctl = (sequence << 3) | state, state = EMPTY/RESERVED/READY/LEASED/RETIRING
 * Every transition is an Interlocked*64 CAS/Exchange and bumps sequence by one
 * (61-bit sequence, never wrapped: at SEQ_MAX a transition fails closed and
 * counts g_npt_reg_seq_bad). A claimant wins CAS EMPTY->RESERVED, then as the
 * only owner writes pa/va/res_valid/res privately, updates the high-water
 * pt_reg_count with CAS(max), and publishes READY by Exchange. Readers only
 * trust fields of a slot whose two ctl snapshots are equal and whose state is
 * READY or LEASED; RESERVED/RETIRING/EMPTY are invisible, so a torn or stale
 * pa/va pair can never be returned. Invalidation CASes READY/LEASED->RETIRING
 * (single winner), captures the fields, checks expect_pa, clears the fields and
 * CASes RETIRING->EMPTY. All scans walk the fixed 0..NPT_PT_REG_CAP-1 slots;
 * pt_reg_count is only an atomic high-water stat, never a scan bound.
 */
#define YGHV_NPT_REG_STATE_BITS   3u
#define YGHV_NPT_REG_STATE_MASK   0x7ULL
#define YGHV_NPT_REG_SEQ_MAX      ((1ULL << (64u - YGHV_NPT_REG_STATE_BITS)) - 1ULL)
/* F2 (01c review): reserve the full registry-slot lifecycle at claim time.
 * Longest path after claim: RESERVED(+1), READY(+2), LEASED(+3), RETIRING(+4),
 * RECLAIMING(+5), EMPTY(+6); reserve 8 gives +2 margin so a claimed slot can
 * always commit and retire without exhausting the 61-bit sequence. */
#define YGHV_NPT_REG_CLAIM_RESERVE 8ULL
#define YGHV_NPT_REG_CLAIM_SEQ_MAX (YGHV_NPT_REG_SEQ_MAX - YGHV_NPT_REG_CLAIM_RESERVE)
#define YGHV_NPT_GETPT_RETRIES    4u
#define YGHV_NPT_EPOCH_MAX        ((1ULL << 63) - 1ULL)
#define YGHV_NPT_ACCESS_GATE      (1ULL << 63)
#define YGHV_NPT_ACCESS_COUNT     (YGHV_NPT_ACCESS_GATE - 1ULL)
#define YGHV_NPT_PT_WRITER_MAX    (1ULL << 20)
#define YGHV_NPT_LARGE_BIT        (1ULL << 7)
typedef enum {
    YGHV_NPT_REG_EMPTY    = 0,
    YGHV_NPT_REG_RESERVED = 1,
    YGHV_NPT_REG_READY    = 2,
    YGHV_NPT_REG_LEASED   = 3,
    YGHV_NPT_REG_RETIRING = 4,
    YGHV_NPT_REG_RECLAIMING = 5,
    YGHV_NPT_REG_BROKEN   = 6
} YGHV_NPT_REG_STATE;
static __forceinline uint64_t yghv_reg_ctl(uint64_t seq, uint32_t state) {
    return (seq << YGHV_NPT_REG_STATE_BITS) | ((uint64_t)state & YGHV_NPT_REG_STATE_MASK);
}
static __forceinline uint32_t yghv_reg_state(uint64_t c) {
    return (uint32_t)(c & YGHV_NPT_REG_STATE_MASK);
}
static __forceinline uint64_t yghv_reg_seq(uint64_t c) {
    return c >> YGHV_NPT_REG_STATE_BITS;
}
_Static_assert(sizeof(((npt_pt_reg_t *)0)->ctl) == 8, "reg ctl must be 8 bytes");
_Static_assert(FIELD_OFFSET(npt_pt_reg_t, ctl) % 8 == 0, "reg ctl must be 8-byte aligned");
_Static_assert(sizeof(((npt_pt_reg_t *)0)->access) == 8, "reg access must be 8 bytes");
_Static_assert(FIELD_OFFSET(npt_pt_reg_t, access) % 8 == 0, "reg access must be 8-byte aligned");
_Static_assert(sizeof(((npt_pt_reg_t *)0)->retire_epoch) == 8, "reg retire_epoch must be 8 bytes");
_Static_assert(FIELD_OFFSET(npt_pt_reg_t, retire_epoch) % 8 == 0, "reg retire_epoch must be 8-byte aligned");
_Static_assert(sizeof(((npt_mgr_t *)0)->reader_epoch) == 8, "reader_epoch must be 8 bytes");
_Static_assert(FIELD_OFFSET(npt_mgr_t, reader_epoch) % 8 == 0, "reader_epoch must be 8-byte aligned");
_Static_assert(sizeof(((npt_mgr_t *)0)->reader_slots[0]) == 8, "reader slot must be 8 bytes");
_Static_assert(FIELD_OFFSET(npt_mgr_t, reader_slots) % 8 == 0, "reader slots must be 8-byte aligned");

static void npt_reg_note_highwater(npt_mgr_t *m, uint32_t idx) {
    LONG want = (LONG)(idx + 1);
    for (;;) {
        LONG cur = InterlockedCompareExchange(&m->pt_reg_count, 0, 0);
        if (cur >= want) return;
        if (InterlockedCompareExchange(&m->pt_reg_count, want, cur) == cur) return;
    }
}

/*
 * Claim an EMPTY slot: CAS EMPTY->RESERVED, privately write {pa,va,res_valid,res},
 * note high-water, publish READY. Only the winner touches the fields. If no slot
 * can be claimed, increment g_npt_pt_reg_full and return 0 (this is the
 * authoritative full count; a caller precheck failure increments it separately
 * and never reaches claim). Non-blocking, allocation-free, safe on the island.
 */
static int npt_reg_claim(npt_mgr_t *m, uint64_t pa, npt_entry_t *va,
                         const YGHV_NPT_RES_HANDLE *h, int has_handle,
                         uint32_t *out_idx, uint64_t *out_ready_ctl) {
    uint32_t i;
    for (i = 0; i < NPT_PT_REG_CAP; i++) {
        LONG64 c = InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        uint64_t seq;
        LONG64 rsv, rdy;
        if (yghv_reg_state((uint64_t)c) != YGHV_NPT_REG_EMPTY) continue;
        seq = yghv_reg_seq((uint64_t)c);
        /* F2 (01b+01c review): only claim a slot whose remaining sequence
         * covers the whole lifecycle (claim->commit->retire->reclaim->EMPTY). */
        if (seq > YGHV_NPT_REG_CLAIM_SEQ_MAX) {
            InterlockedIncrement64(&g_npt_reg_seq_bad);
            continue;
        }
        rsv = (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RESERVED);
        if (InterlockedCompareExchange64(&m->pt_reg[i].ctl, rsv, c) != c) continue;
        /* Sole owner while RESERVED: write every field before READY publish. */
        m->pt_reg[i].pa = pa;
        m->pt_reg[i].va = va;
        m->pt_reg[i].res_valid = (has_handle && h) ? 1 : 0;
        m->pt_reg[i].res.page = NULL;
        m->pt_reg[i].res.idx = 0;
        m->pt_reg[i].res.gen = 0;
        m->pt_reg[i].res.pa = 0;
        if (has_handle && h) m->pt_reg[i].res = *h;
        m->pt_reg[i].retire_epoch = 0;
        m->pt_reg[i].access = 0;
        npt_reg_note_highwater(m, i);
        rdy = (LONG64)yghv_reg_ctl(seq + 2, YGHV_NPT_REG_READY);
        InterlockedExchange64(&m->pt_reg[i].ctl, rdy);
        InterlockedIncrement64(&g_npt_reg_claims);
        if (out_idx) *out_idx = i;
        if (out_ready_ctl) *out_ready_ctl = (uint64_t)rdy;
        return 1;
    }
    InterlockedIncrement64(&g_npt_pt_reg_full);
    return 0;
}

/* READY->LEASED, called only after this split's PDE CAS published small PT.
 * Distinguishes: OK; RACED (a merge already turned our READY/LEASED slot to
 * RETIRING/RECLAIMING/BROKEN/EMPTY, so merge owns the PT/handle); SEQ (the
 * sequence guard failed -- must not be reported as a race success); BAD (CAS
 * failed while the slot is still READY/LEASED with another ctl: anomaly). */
typedef enum {
    YGHV_NPT_COMMIT_OK = 0,
    YGHV_NPT_COMMIT_RACED = 1,
    YGHV_NPT_COMMIT_SEQ = 2,
    YGHV_NPT_COMMIT_BAD = 3
} YGHV_NPT_COMMIT_RESULT;
static YGHV_NPT_COMMIT_RESULT npt_reg_commit_leased(npt_mgr_t *m, uint32_t i, uint64_t ready_ctl) {
    uint64_t seq = yghv_reg_seq(ready_ctl);
    LONG64 want;
    /* READY->LEASED->RETIRING->EMPTY needs room for three transitions. */
    if (seq > YGHV_NPT_REG_SEQ_MAX - 3ULL) {
        InterlockedIncrement64(&g_npt_reg_seq_bad);
        return YGHV_NPT_COMMIT_SEQ;
    }
    want = (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_LEASED);
    if (InterlockedCompareExchange64(&m->pt_reg[i].ctl, want, (LONG64)ready_ctl) == (LONG64)ready_ctl)
        return YGHV_NPT_COMMIT_OK;
    {
        uint64_t now = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        uint32_t st = yghv_reg_state(now);
        if (st == YGHV_NPT_REG_RETIRING || st == YGHV_NPT_REG_RECLAIMING ||
            st == YGHV_NPT_REG_BROKEN || st == YGHV_NPT_REG_EMPTY)
            return YGHV_NPT_COMMIT_RACED;
        return YGHV_NPT_COMMIT_BAD;
    }
}

/*
 * Invalidate a READY or LEASED slot (split rollback, merge, cleanup). Only the
 * CAS winner READY/LEASED->RETIRING captures/clears fields and frees nothing
 * itself. expect_pa guards against clearing a reused slot: on mismatch the slot
 * stays RETIRING with its fields intact (fail-closed, counted anomaly). A null
 * out_h with a reserve-origin slot is an anomaly (invalidation still proceeds).
 */
static int npt_reg_invalidate(npt_mgr_t *m, uint32_t i, uint64_t expect_pa,
                              npt_entry_t **out_va, YGHV_NPT_RES_HANDLE *out_h, int *out_has_h) {
    for (;;) {
        LONG64 c = InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        uint32_t st = yghv_reg_state((uint64_t)c);
        uint64_t seq = yghv_reg_seq((uint64_t)c);
        LONG64 retiring;
        if (st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) return 0;
        /* READY->RETIRING->EMPTY needs two transitions: seq <= MAX-2. */
        if (seq > YGHV_NPT_REG_SEQ_MAX - 2ULL) {
            InterlockedIncrement64(&g_npt_reg_seq_bad);
            return 0;
        }
        retiring = (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RETIRING);
        if (InterlockedCompareExchange64(&m->pt_reg[i].ctl, retiring, c) == c) break;
    }
    if (m->pt_reg[i].pa != expect_pa) {
        InterlockedIncrement64(&g_npt_reg_anomaly);
        return 0; /* leave RETIRING fail-closed; do not clear/free another page */
    }
    {
        npt_entry_t *v = m->pt_reg[i].va;
        int has = (m->pt_reg[i].res_valid != 0);
        if (out_va) *out_va = v;
        if (out_has_h) *out_has_h = has;
        if (has) {
            if (out_h) *out_h = m->pt_reg[i].res;
            else InterlockedIncrement64(&g_npt_reg_anomaly);
        }
    }
    m->pt_reg[i].pa = 0;
    m->pt_reg[i].va = NULL;
    m->pt_reg[i].res_valid = 0;
    m->pt_reg[i].res.page = NULL;
    m->pt_reg[i].res.idx = 0;
    m->pt_reg[i].res.gen = 0;
    m->pt_reg[i].res.pa = 0;
    m->pt_reg[i].retire_epoch = 0;
    InterlockedExchange64(&m->pt_reg[i].access, 0);
    {
        LONG64 c = InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        uint64_t seq = yghv_reg_seq((uint64_t)c);
        if (seq < YGHV_NPT_REG_SEQ_MAX)
            (void)InterlockedCompareExchange64(&m->pt_reg[i].ctl,
                (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_EMPTY), c);
        else
            InterlockedIncrement64(&g_npt_reg_seq_bad);
    }
    InterlockedIncrement64(&g_npt_reg_aborts);
    return 1;
}

/* Stable PA lookup for merge/cleanup (same two-ctl-snapshot rule as reader). */
static int npt_reg_find_stable(npt_mgr_t *m, uint64_t pa, uint32_t *out_idx,
                               npt_entry_t **out_va, uint64_t *out_ctl) {
    uint32_t attempt, i;
    for (attempt = 0; attempt < YGHV_NPT_GETPT_RETRIES; attempt++) {
        int inconsistent = 0;
        for (i = 0; i < NPT_PT_REG_CAP; i++) {
            uint64_t c1 = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
            uint32_t st = yghv_reg_state(c1);
            uint64_t slot_pa;
            npt_entry_t *v;
            uint64_t c2;
            if (st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) continue;
            slot_pa = m->pt_reg[i].pa;
            v = m->pt_reg[i].va;
            c2 = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
            if (c1 != c2) { inconsistent = 1; break; }
            if (slot_pa == pa && v != NULL) {
                if (out_idx) *out_idx = i;
                if (out_va) *out_va = v;
                if (out_ctl) *out_ctl = c1;
                return 1;
            }
        }
        if (!inconsistent) return 0;
    }
    return 0;
}

/*
 * M4 ARCH-01c: READER EPOCH + STABLE PT LOOKUP REFERENCE.
 *
 * A reader enters BEFORE any PDE/registry lookup: it snapshots m->reader_epoch
 * and publishes epoch+1 into one of 256 fixed 64-bit reader slots with a CAS
 * from 0 (0=free, v!=0 => active reader with epoch v-1). Exit clears its slot
 * with InterlockedExchange64. Enter/exit are island-safe: fixed scan, CAS,
 * no lock wait, no allocation, no free. Slots full or epoch exhausted fails
 * closed (g_npt_reader_full/g_npt_reader_epoch_bad) -- never waits.
 *
 * Lookup returns a reference {va, pde, slot, pa, pde_snap} only from a stable
 * READY/LEASED registry snapshot with the PDE rechecked (same rule as 01b),
 * and wraps every caller that then touches the PT in a reader cookie. Merge
 * retires the old slot only after its PDE CAS and bumps reader_epoch; reclaim
 * frees the PT only when every active reader's epoch is newer than the slot's
 * retire_epoch. A reader delayed after snapshotting the old epoch cannot get
 * the old VA (PDE already large, old slot no longer READY/LEASED); if it got
 * the VA before retirement its old epoch blocks reclaim until it exits.
 *
 * 9.381b: NO MmGetVirtualForPhysical FALLBACK.
 * The registry is supposed to hold every split PT; a miss means the entry was
 * invalidated or the registry is full. mem_pa.c documents why physical->virtual
 * translation is unreliable here; fail-closed (g_npt_pt_miss++, NULL) is the
 * honest answer. Returning a VA does not pin the page forever: the caller's
 * reader cookie must cover its entire use (010c merge retires and defers free
 * until the cookie exits).
 */
typedef struct _YGHV_NPT_READER_COOKIE {
    uint32_t slot;
    uint64_t epoch;
} YGHV_NPT_READER_COOKIE;

typedef struct _YGHV_NPT_PT_REF {
    npt_entry_t *va;
    npt_entry_t *pde;
    uint32_t slot;
    uint64_t pa;
    uint64_t pde_snap;
} YGHV_NPT_PT_REF;

static int npt_rd_enter_impl(npt_mgr_t *m, YGHV_NPT_READER_COOKIE *out) {
    uint32_t i;
    uint64_t e;
    if (!m || !out) return 0;
    e = (uint64_t)InterlockedCompareExchange64(&m->reader_epoch, 0, 0);
    if (e >= YGHV_NPT_EPOCH_MAX) {
        InterlockedIncrement64(&g_npt_reader_epoch_bad);
        return 0;
    }
    for (i = 0; i < YGHV_NPT_READER_SLOTS; i++) {
        if (InterlockedCompareExchange64(&m->reader_slots[i], 0, 0) != 0) continue;
        if (InterlockedCompareExchange64(&m->reader_slots[i], (LONG64)(e + 1), 0) == 0) {
            out->slot = i;
            out->epoch = e;
            InterlockedIncrement64(&g_npt_reader_active);
            return 1;
        }
    }
    InterlockedIncrement64(&g_npt_reader_full);
    return 0;
}

static void npt_rd_exit_impl(npt_mgr_t *m, const YGHV_NPT_READER_COOKIE *ck) {
    if (!m || !ck || ck->slot >= YGHV_NPT_READER_SLOTS) return;
    if (InterlockedExchange64(&m->reader_slots[ck->slot], 0) != 0)
        InterlockedDecrement64(&g_npt_reader_active);
}

/* Atomically advance reader_epoch and return the old epoch (retire_epoch).
 * Capped at YGHV_NPT_EPOCH_MAX: at the ceiling the epoch cannot advance, new
 * readers already fail closed, and MAX-1 is returned as a conservative retire
 * epoch (it still blocks behind any active reader whose epoch <= MAX-1). */
static uint64_t npt_reader_epoch_advance(npt_mgr_t *m) {
    for (;;) {
        LONG64 e = InterlockedCompareExchange64(&m->reader_epoch, 0, 0);
        if ((uint64_t)e >= YGHV_NPT_EPOCH_MAX) {
            InterlockedIncrement64(&g_npt_reader_epoch_bad);
            return YGHV_NPT_EPOCH_MAX - 1ULL;
        }
        if (InterlockedCompareExchange64(&m->reader_epoch, e + 1, e) == e)
            return (uint64_t)e;
    }
}

static int npt_get_pt_ref(npt_mgr_t *m, uint32_t p4, uint32_t p2, uint32_t p1,
                          YGHV_NPT_PT_REF *out) {
    uint32_t attempt;
    if (!m || !out) return 0;
    out->va = NULL; out->pde = NULL; out->slot = 0; out->pa = 0; out->pde_snap = 0;
    for (attempt = 0; attempt < YGHV_NPT_GETPT_RETRIES; attempt++) {
        npt_entry_t *pd = npt_get_pd(m, p4, p2);
        uint64_t pde1, pt_pa;
        uint32_t i;
        int found = 0, inconsistent = 0;
        npt_entry_t *va = NULL;
        uint32_t found_slot = 0;
        uint64_t found_pa = 0;
        if (!pd) return 0;
        pde1 = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
        if (!(pde1 & 1ULL) || (pde1 & YGHV_NPT_LARGE_BIT)) return 0;
        pt_pa = pde1 & 0x000FFFFFFFFFF000ULL;
        for (i = 0; i < NPT_PT_REG_CAP; i++) {
            uint64_t c1 = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
            uint32_t st = yghv_reg_state(c1);
            uint64_t pa;
            npt_entry_t *v;
            uint64_t c2;
            if (st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) continue;
            pa = m->pt_reg[i].pa;
            v = m->pt_reg[i].va;
            c2 = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
            if (c1 != c2) { inconsistent = 1; break; }
            if (pa == pt_pa && v != NULL) {
                found = 1; va = v; found_slot = i; found_pa = pa; break;
            }
        }
        if (inconsistent) continue;
        if ((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0) != pde1)
            continue;
        if (found) {
            out->va = va;
            out->pde = &pd[p1];
            out->slot = found_slot;
            out->pa = found_pa;
            out->pde_snap = pde1;
            return 1;
        }
        InterlockedIncrement64(&g_npt_pt_miss);
        return 0;
    }
    InterlockedIncrement64(&g_npt_pt_miss);
    return 0;
}

/* Compatibility wrapper for callers already holding a reader cookie. */
static npt_entry_t *npt_get_pt(npt_mgr_t *m, uint32_t p4, uint32_t p2, uint32_t p1) {
    YGHV_NPT_PT_REF r;
    return npt_get_pt_ref(m, p4, p2, p1, &r) ? r.va : NULL;
}

/*
 * 9.745 (now a hint only, adapted to ARCH-01b): is there an EMPTY slot now?
 * The old version scanned up to pt_reg_count and tested pa/va; now every
 * transition is on ctl. Two callers can still race the check (dispatch is not
 * serialized); npt_reg_claim makes the authoritative decision and counts a
 * refused claim in g_npt_pt_reg_full. A false precheck here also increments
 * g_npt_pt_reg_full once in the caller and never reaches claim.
 */
static int npt_reg_has_room(npt_mgr_t *m) {
    uint32_t i;
    if (!m) return 0;
    for (i = 0; i < NPT_PT_REG_CAP; i++) {
        uint64_t c = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        if (yghv_reg_state(c) == YGHV_NPT_REG_EMPTY) return 1;
    }
    return 0;
}

void npt_pt_reg_stats(npt_mgr_t *m, uint32_t *count_out, uint32_t *cap_out,
                      uint64_t *dropped_out, uint64_t *miss_out) {
    if (count_out) *count_out = (m && m->pml4_va) ? (uint32_t)InterlockedCompareExchange(&m->pt_reg_count, 0, 0) : 0;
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
            if(p4>=512)return STATUS_INVALID_PARAMETER;
            /* ARCH-02a: publish the cached VA before the present entry. */
            m->pdpt_va[p4]=d;
            InterlockedExchange64((volatile LONG64 *)&m->pml4_va[p4].all,
                                  (LONG64)(npt_va_to_pa(d)|NPT_4K_PAGE_FLAGS));
        }
        npt_entry_t*d=(p4<512)?m->pdpt_va[p4]:NULL;
        if(!d)return STATUS_UNSUCCESSFUL; /* cache missing: fail-closed, no MM */
        if(!d[p2].present){
            npt_entry_t*e2=npt_alloc_table();
            if(!e2)return STATUS_INSUFFICIENT_RESOURCES;
            if(p4!=0)return STATUS_INVALID_PARAMETER;
            if(p4==0&&p2<512)m->pd_va[p2]=e2;
            InterlockedExchange64((volatile LONG64 *)&d[p2].all,
                                  (LONG64)(npt_va_to_pa(e2)|NPT_4K_PAGE_FLAGS));
        }
        npt_entry_t*e2=(p4==0&&p2<512)?m->pd_va[p2]:NULL;
        if(!e2)return STATUS_UNSUCCESSFUL; /* cache missing: fail-closed, no MM */
        e2[p1].all=pa|NPT_LARGE_PAGE_FLAGS;
        m->total_mapped_2mb_pages++;
    }
    m->total_mapped_pages=m->total_mapped_2mb_pages*(HV_LARGE_PAGE_SIZE/HV_PAGE_SIZE);
    return STATUS_SUCCESS;
}

/*
 * M4 ARCH-01b: split publication protocol shared by both split entry points.
 *
 * Old order (9.677/9.745) filled the PT, wrote pd[p1] small first, THEN
 * registered it -- a concurrent lookup saw small PDE + unregistered PT (miss),
 * and two splits/merge on the same PDE simply overwrote each other. New order:
 *   caller has a private PT page (reserve handle or PASSIVE allocation) and its
 *   PA -> fill 512 leaves from the large PDE snapshot -> npt_reg_claim publishes
 *   the registry slot READY (fields written privately first) -> the ONLY PDE
 *   write is a 64-bit value CAS large(saved) -> small(pt_pa), which linearizes
 *   against every other split/merge of this PDE -> READY->LEASED commit.
 * The caller keeps ownership of the private PT/handle until PUBLISHED or
 * RACE_MERGED; on every other result it reclaims them (PASSIVE free or
 * npt_reserve_give_back). Bounded retry (<=4) only on a changed large value;
 * no lock, no spin-wait, no allocation/free here (island-safe).
 */
typedef enum {
    YGHV_NPT_SP_PUBLISHED = 0,
    YGHV_NPT_SP_RACE_MERGED = 1,
    YGHV_NPT_SP_ALREADY = 2,
    YGHV_NPT_SP_NOT_FOUND = 3,
    YGHV_NPT_SP_REG_FULL = 4,
    YGHV_NPT_SP_RETRY = 5,
    YGHV_NPT_SP_COMMIT_FAIL = 6   /* PDE published small but READY->LEASED failed for non-race reason */
} YGHV_NPT_SP_RESULT;
#define YGHV_NPT_WRITE_RETRIES 4u

static YGHV_NPT_SP_RESULT npt_split_publish(npt_mgr_t *m, npt_entry_t *pd, uint32_t p1,
                                            npt_entry_t *pt, uint64_t pt_pa, npt_entry_t *pt_va,
                                            const YGHV_NPT_RES_HANDLE *h, int has_handle) {
    uint32_t attempt;
    for (attempt = 0; attempt < YGHV_NPT_WRITE_RETRIES; attempt++) {
        uint64_t saved = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
        uint64_t base_pa, common, desired;
        uint32_t i, slot = 0;
        uint64_t ready_ctl = 0;
        LONG64 prev;
        if (!(saved & 1ULL)) return YGHV_NPT_SP_NOT_FOUND;
        if (!(saved & (1ULL << 7))) return YGHV_NPT_SP_ALREADY; /* already small */
        base_pa = NPT_PFN_2MB(saved) << 21;
        common = saved & ((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<3)|
                          (1ULL<<4)|(1ULL<<5)|(1ULL<<6)|(1ULL<<8)|(1ULL<<63));
        for (i = 0; i < NPT_ENTRIES_PER_TABLE; i++)
            pt[i].all = (base_pa + ((uint64_t)i << 12)) | common;
        /* 1) registry READY BEFORE the PDE becomes visible as small. */
        if (!npt_reg_claim(m, pt_pa, pt_va, h, has_handle, &slot, &ready_ctl))
            return YGHV_NPT_SP_REG_FULL;
        /* 2) The sole PDE writer gate: value CAS large(saved) -> small(pt_pa). */
        desired = pt_pa | NPT_4K_PAGE_FLAGS;
        prev = InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,
                                            (LONG64)desired, (LONG64)saved);
        if (prev == (LONG64)saved) {
            /* 3) PDE published. Readers accept READY or LEASED. If a merge
             * already collapsed this region and invalidated our slot before
             * our commit, the merge owns the PT/handle/free: do NOT roll back. */
            YGHV_NPT_COMMIT_RESULT cr = npt_reg_commit_leased(m, slot, ready_ctl);
            if (cr == YGHV_NPT_COMMIT_OK) return YGHV_NPT_SP_PUBLISHED;
            if (cr == YGHV_NPT_COMMIT_RACED) {
                InterlockedIncrement64(&g_npt_reg_commit_lost);
                return YGHV_NPT_SP_RACE_MERGED;
            }
            /* F2: seq/anomaly commit failure is NOT a merge race. PDE already
             * points at our small PT, so fail-closed: leave slot/PT in place
             * (no free/give_back), report an independent failure to the caller. */
            InterlockedIncrement64(&g_npt_reg_commit_fail);
            if (cr == YGHV_NPT_COMMIT_BAD) InterlockedIncrement64(&g_npt_reg_anomaly);
            return YGHV_NPT_SP_COMMIT_FAIL;
        }
        /* PDE CAS failed: our small was never published, so no reader/merge can
         * reference our PT. Roll the registry slot back BEFORE the caller returns
         * the handle or frees the page. Only fields we wrote are cleared. */
        {
            npt_entry_t *dummy_va = NULL;
            YGHV_NPT_RES_HANDLE dummy_h;
            int dummy_has = 0;
            dummy_h.page = NULL; dummy_h.idx = 0; dummy_h.gen = 0; dummy_h.pa = 0;
            (void)npt_reg_invalidate(m, slot, pt_pa, &dummy_va, &dummy_h, &dummy_has);
        }
        {
            uint64_t now = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
            if (!(now & 1ULL)) return YGHV_NPT_SP_NOT_FOUND;
            if (!(now & (1ULL << 7))) return YGHV_NPT_SP_ALREADY; /* another split won */
            /* still large but the value changed (e.g. split+merge cycle): bounded retry */
        }
    }
    return YGHV_NPT_SP_RETRY;
}

int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd, *pt;
    uint64_t pt_pa;
    YGHV_NPT_SP_RESULT r;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g);

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    if(!pd[p1].present)return STATUS_NOT_FOUND;
    if(!pd[p1].large_page)return STATUS_SUCCESS;

    /* 9.745 capacity hint: avoid allocating a private PT the registry will refuse. */
    if(!npt_reg_has_room(m)) {
        InterlockedIncrement64(&g_npt_pt_reg_full);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    pt=npt_alloc_table();
    if(!pt)return STATUS_INSUFFICIENT_RESOURCES;
    pt_pa=npt_va_to_pa(pt);   /* PASSIVE-only path: alloc/refuse, never island */

    r=npt_split_publish(m,pd,p1,pt,pt_pa,pt,NULL,0);
    if(r==YGHV_NPT_SP_COMMIT_FAIL) return STATUS_RETRY; /* F2 fail-closed: PDE owns PT, do not free */
    if(r!=YGHV_NPT_SP_PUBLISHED && r!=YGHV_NPT_SP_RACE_MERGED) {
        /* Not published: our allocated page is still private, free it PASSIVE. */
        MmFreeContiguousMemory(pt);
        if(r==YGHV_NPT_SP_ALREADY) return STATUS_SUCCESS;
        if(r==YGHV_NPT_SP_NOT_FOUND) return STATUS_NOT_FOUND;
        if(r==YGHV_NPT_SP_RETRY) InterlockedIncrement64(&g_npt_pde_retry_refusals);
        return STATUS_INSUFFICIENT_RESOURCES; /* REG_FULL was counted by reg_claim */
    }
    return STATUS_SUCCESS;
}

/*
 * ARCH-01c merge gate: merge is the only holder of access==GATE; it excludes
 * leaf writers (whose shared count>0 makes CAS 0->GATE fail) and other merges.
 * Acquire is a single CAS 0->GATE (no waiting). After winning, verify the slot
 * is still READY/LEASED for pt_pa with a non-null VA and the PDE is the same
 * small snapshot; on any mismatch release GATE back to 0 and fail closed.
 */
static int npt_merge_gate_acquire(npt_mgr_t *m, uint32_t slot, uint64_t pt_pa,
                                  uint64_t pde0, npt_entry_t *pd, uint32_t p1,
                                  npt_entry_t **out_va) {
    npt_pt_reg_t *s = &m->pt_reg[slot];
    if (InterlockedCompareExchange64(&s->access, 0, 0) != 0) {
        InterlockedIncrement64(&g_npt_pt_writer_busy);
        return 0;
    }
    if (InterlockedCompareExchange64(&s->access, (LONG64)YGHV_NPT_ACCESS_GATE, 0) != 0) {
        InterlockedIncrement64(&g_npt_pt_writer_busy);
        return 0;
    }
    {
        LONG64 c = InterlockedCompareExchange64(&s->ctl, 0, 0);
        uint32_t st = yghv_reg_state((uint64_t)c);
        npt_entry_t *v = s->va;
        uint64_t now = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
        if ((st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) ||
            s->pa != pt_pa || v == NULL || now != pde0) {
            InterlockedExchange64(&s->access, 0);
            InterlockedIncrement64(&g_npt_pt_writer_stale);
            return 0;
        }
        *out_va = v;
        return 1;
    }
}

/*
 * 9.742 / M4 ARCH-01b+01c: COLLAPSE 512 LEAVES BACK INTO ONE 2MB ENTRY.
 *
 * ARCH-01b gave every PDE-form writer a complete-64-bit-value CAS gate on
 * pd[p1].all (split large->small, merge small->large). ARCH-01c adds the
 * registry slot's `access` GATE so no leaf writer can modify any of the 512
 * leaves between merge's validation and its PDE CAS, and replaces the direct
 * free with a deferred retirement record:
 *
 *   1. Read small PDE snapshot pde0 and find the stable READY/LEASED slot for
 *      its PT PA; acquire access==GATE (busy => no wait: if PDE already large
 *      return SUCCESS, else STATUS_RETRY + g_npt_pt_writer_busy).
 *   2. Under GATE validate all 512 leaves directly through the slot's cached VA
 *      (present, non-large, identity PA, identical flags; accumulate A/D).
 *      Invalid leaves release GATE->0 and return INVALID_PARAMETER with
 *      fail_idx/detail as before. No leaf writer can run while GATE is held.
 *   3. CAS pd[p1].all small(pde0) -> large(desired). Failure releases GATE and
 *      re-reads: large => another merge won, return SUCCESS (no double retire/
 *      free); different small => bounded revalidate/retry; absent => NOT_FOUND.
 *   4. On success bump m->reader_epoch (retire_epoch = old epoch), store it in
 *      the slot, and CAS ctl READY/LEASED -> RETIRING while KEEPING pa/va/
 *      res_valid/res/retire_epoch and access==GATE. The slot itself is the
 *      retirement record. NOTHING is freed or given back here.
 *
 * Only PASSIVE npt_retire_reclaim() later (access==GATE AND min active reader
 * epoch > retire_epoch) claims RETIRING->RECLAIMING, gives reserve-origin
 * handles back through ARCH-01a (or frees alloc-origin PTs once), clears the
 * fields and returns the slot to EMPTY. A split whose PDE CAS published small
 * before this retirement and whose commit_leased then fails sees RACE_MERGED
 * (SUCCESS) and leaves the PT/handle to this retirement record.
 */
int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {
    npt_entry_t *pd;
    uint32_t p4 = (uint32_t)NPT_PML4_INDEX(g), p2 = (uint32_t)NPT_PDPT_INDEX(g), p1 = (uint32_t)NPT_PD_INDEX(g);
    uint32_t attempt;

    if (fail_idx) *fail_idx = 0;
    if (detail) *detail = 0;
    if (!m || !m->pml4_va) return STATUS_INVALID_PARAMETER;

    pd = npt_get_pd(m, p4, p2);
    if (!pd) return STATUS_NOT_FOUND;

    for (attempt = 0; attempt < YGHV_NPT_WRITE_RETRIES; attempt++) {
        uint64_t pde0, base, first, cur, refFlags, pt_pa, desired_large;
        uint64_t accA = 0, accD = 0;
        uint32_t i, pt_slot = 0;
        npt_entry_t *pt_va = NULL;
        npt_pt_reg_t *slot;

        if (fail_idx) *fail_idx = 0;
        if (detail) *detail = 0;
        pde0 = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
        if (pde0 & YGHV_NPT_LARGE_BIT) return STATUS_SUCCESS;   /* already merged */
        if (!(pde0 & 1ULL)) return STATUS_NOT_FOUND;
        pt_pa = pde0 & 0x000FFFFFFFFFF000ULL;
        base = g & ~(uint64_t)(HV_LARGE_PAGE_SIZE - 1);

        if (!npt_reg_find_stable(m, pt_pa, &pt_slot, NULL, NULL)) {
            uint64_t pde2 = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
            if (pde2 != pde0) {
                if (pde2 & YGHV_NPT_LARGE_BIT) return STATUS_SUCCESS;
                if (!(pde2 & 1ULL)) return STATUS_NOT_FOUND;
                continue; /* another small PT replaced this one: revalidate */
            }
            if (fail_idx) *fail_idx = 0;
            InterlockedIncrement64(&g_npt_pt_miss);
            return STATUS_NOT_FOUND;
        }

        if (!npt_merge_gate_acquire(m, pt_slot, pt_pa, pde0, pd, p1, &pt_va)) {
            uint64_t now = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
            if (now & YGHV_NPT_LARGE_BIT) return STATUS_SUCCESS; /* other merge won */
            if (!(now & 1ULL)) return STATUS_NOT_FOUND;
            if (fail_idx) *fail_idx = 0;
            return STATUS_RETRY; /* gate busy/stale; busy/stale counted, no wait */
        }
        slot = &m->pt_reg[pt_slot];

        /* GATE held: no leaf writer (map/perm/write) and no other merge can modify
         * this PT/PDE. Validate the 512 leaves directly via the cached VA. */
        first = pt_va[0].all;
        refFlags = first & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6));
        for (i = 0; i < NPT_ENTRIES_PER_TABLE; i++) {
            uint64_t vg = base + ((uint64_t)i << 12);
            cur = pt_va[i].all;
            if (!((cur >> 0) & 1ULL)) {
                if (fail_idx) *fail_idx = i;
                InterlockedExchange64(&slot->access, 0);
                return STATUS_INVALID_PARAMETER;
            }
            if ((cur >> 7) & 1ULL) {
                if (fail_idx) *fail_idx = i;
                if (detail) *detail = cur;
                InterlockedExchange64(&slot->access, 0);
                return STATUS_INVALID_PARAMETER;
            }
            if ((cur & 0x000FFFFFFFFFF000ULL) != (vg & 0x000FFFFFFFFFF000ULL)) {
                if (fail_idx) *fail_idx = i;
                if (detail) *detail = cur & 0x000FFFFFFFFFF000ULL;
                InterlockedExchange64(&slot->access, 0);
                return STATUS_INVALID_PARAMETER;
            }
            if ((cur & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6))) != refFlags) {
                if (fail_idx) *fail_idx = i;
                if (detail) *detail = (cur & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6))) ^ refFlags;
                InterlockedExchange64(&slot->access, 0);
                return STATUS_INVALID_PARAMETER;
            }
            accA |= ((cur >> 5) & 1ULL);
            accD |= ((cur >> 6) & 1ULL);
        }
        first |= (accA << 5) | (accD << 6);
        desired_large = (base & 0x000FFFFFFFE00000ULL) | refFlags | NPT_LARGE_PAGE_FLAGS;

        /* Refuse to merge if the 63-bit reader epoch is exhausted: without a new
         * epoch a retire record could not be safely published. Fail-closed before
         * touching the PDE. (Unreachable in practice: 2^63 merges.) */
        if ((uint64_t)InterlockedCompareExchange64(&m->reader_epoch, 0, 0) >= YGHV_NPT_EPOCH_MAX) {
            InterlockedIncrement64(&g_npt_reader_epoch_bad);
            InterlockedExchange64(&slot->access, 0);
            return STATUS_RETRY;
        }

        if (InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,
                                         (LONG64)desired_large, (LONG64)pde0) != (LONG64)pde0) {
            uint64_t now;
            InterlockedExchange64(&slot->access, 0);
            now = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
            if (now & YGHV_NPT_LARGE_BIT) return STATUS_SUCCESS; /* another merge won */
            if (!(now & 1ULL)) return STATUS_NOT_FOUND;
            continue; /* small changed: bounded revalidate/retry */
        }

        /* PDE is now large. Publish the retirement record: epoch++ first, then
         * slot.retire_epoch, then ctl READY/LEASED->RETIRING keeping all fields
         * and access==GATE. No free and no give_back here. */
        {
            uint64_t retire_epoch = npt_reader_epoch_advance(m);
            slot->retire_epoch = retire_epoch;
            for (;;) {
                LONG64 c = InterlockedCompareExchange64(&slot->ctl, 0, 0);
                uint32_t st = yghv_reg_state((uint64_t)c);
                uint64_t seq = yghv_reg_seq((uint64_t)c);
                LONG64 retiring;
                if (st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) {
                    /* Impossible while GATE is held and PDE was small; fail-closed. */
                    InterlockedIncrement64(&g_npt_reg_anomaly);
                    return STATUS_RETRY;
                }
                if (seq > YGHV_NPT_REG_SEQ_MAX - 2ULL) {
                    InterlockedIncrement64(&g_npt_reg_seq_bad);
                    return STATUS_RETRY;
                }
                retiring = (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RETIRING);
                if (InterlockedCompareExchange64(&slot->ctl, retiring, c) == c) {
                    InterlockedIncrement64(&g_npt_retire_pending);
                    return STATUS_SUCCESS;
                }
            }
        }
    }
    InterlockedIncrement64(&g_npt_pde_retry_refusals);
    if (fail_idx) *fail_idx = 0;
    return STATUS_RETRY;
}

/*
 * ARCH-01c leaf-writer gate. Shared count>0 excludes merge GATE; GATE excludes
 * writers. Acquire CASes count++ only when bit63 is clear, bounded to
 * YGHV_NPT_WRITE_RETRIES (no waiting), then validates the slot is still the
 * READY/LEASED object for r->pa/r->va and the PDE still equals r->pde_snap.
 * Stale/busy/full fail closed with counters; a failed validation decrements
 * the count before returning. Release subtracts one (GATE is never set while
 * a writer holds a count). Safe at DISPATCH: only CAS/loads, no alloc/free.
 */
static int npt_pt_writer_acquire_impl(npt_mgr_t *m, const YGHV_NPT_PT_REF *r) {
    uint32_t tries;
    npt_pt_reg_t *s;
    if (!m || !r || r->slot >= NPT_PT_REG_CAP || !r->va || !r->pde) return 0;
    s = &m->pt_reg[r->slot];
    for (tries = 0; tries < YGHV_NPT_WRITE_RETRIES; tries++) {
        LONG64 a = InterlockedCompareExchange64(&s->access, 0, 0);
        if (a & (LONG64)YGHV_NPT_ACCESS_GATE) {
            InterlockedIncrement64(&g_npt_pt_writer_busy);
            return 0;
        }
        if (((uint64_t)a & YGHV_NPT_ACCESS_COUNT) >= YGHV_NPT_PT_WRITER_MAX) {
            InterlockedIncrement64(&g_npt_pt_writer_full);
            return 0;
        }
        if (InterlockedCompareExchange64(&s->access, a + 1, a) == a) {
            LONG64 c = InterlockedCompareExchange64(&s->ctl, 0, 0);
            uint32_t st = yghv_reg_state((uint64_t)c);
            uint64_t pde_now = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&r->pde->all, 0, 0);
            if ((st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) ||
                s->pa != r->pa || s->va != r->va || pde_now != r->pde_snap) {
                (void)InterlockedExchangeAdd64(&s->access, -1);
                InterlockedIncrement64(&g_npt_pt_writer_stale);
                return 0;
            }
            return 1;
        }
    }
    InterlockedIncrement64(&g_npt_pt_writer_busy);
    return 0;
}

static void npt_pt_writer_release_impl(npt_mgr_t *m, const YGHV_NPT_PT_REF *r) {
    if (!m || !r || r->slot >= NPT_PT_REG_CAP) return;
    (void)InterlockedExchangeAdd64(&m->pt_reg[r->slot].access, -1);
}

/*
 * ARCH-01c PASSIVE-only retirement reclaimer.
 *
 * Precondition: PASSIVE_LEVEL, never called from a VMEXIT/island path (it can
 * MmFreeContiguousMemory alloc-origin PT pages and calls reserve give_back).
 * Bounded single scan: 256 reader slots + 256 registry slots. A RETIRING slot
 * is claimed only when access==GATE (merge still owns the exclusion and no leaf
 * writer exists) and min_active_reader_epoch > retire_epoch (no active reader
 * can still hold the old PT VA). CAS RETIRING->RECLAIMING picks one winner.
 *
 * U-02 F-1 (hardening): the min_active sampled before the sweep is a SNAPSHOT,
 * and the claim->free window had no recheck, so the property rested on an
 * unstated invariant of the callers (a reader cannot obtain the old PT VA once
 * the PDE is large). Every current reader call site does hold that invariant:
 * npt_get_pt_ref returns 0 as soon as the PDE is large, and re-reads the PDE
 * after locating a registry slot, retrying if it changed -- so a reader can only
 * take the old PT VA while the PDE is still small. The reclaimer should not
 * depend on that, though: it is a property of callers, not of this function.
 * So the quiescence test is repeated AFTER the claim: if it no longer holds,
 * the claim is rolled back (ctl -> RETIRING, atomic exchange) and the page is
 * NOT freed. Cost is one more 256-slot scan per claimed slot; nothing new is
 * allocated, nothing waits, PASSIVE-only is unchanged.
 *   reserve-origin: ARCH-01a npt_reserve_give_back(h): OK -> page on reserve
 *     FREE stack; RETIRED -> page on reserve retired_pending (freed by PASSIVE
 *     reserve reclaim); REJECTED -> BROKEN quarantine, fields/GATE kept, page
 *     never freed/reused here (fail-closed). No direct MmFree of reserve pages.
 *   alloc-origin: PASSIVE MmFreeContiguousMemory(va) exactly once.
 * Then fields/access are cleared and ctl becomes EMPTY; capacity is restored.
 * No alloc, no lock wait: fixed bounded work only.
 */
int npt_retire_reclaim(npt_mgr_t *m) {
    uint64_t min_active = ~(uint64_t)0;
    uint32_t i;
    int reclaimed = 0;
    if (!m || !m->pml4_va) return 0;
    for (i = 0; i < YGHV_NPT_READER_SLOTS; i++) {
        LONG64 rs = InterlockedCompareExchange64(&m->reader_slots[i], 0, 0);
        if (rs != 0) {
            uint64_t e = (uint64_t)rs - 1ULL;
            if (e < min_active) min_active = e;
        }
    }
    for (i = 0; i < NPT_PT_REG_CAP; i++) {
        npt_pt_reg_t *s = &m->pt_reg[i];
        LONG64 c = InterlockedCompareExchange64(&s->ctl, 0, 0);
        uint64_t seq;
        LONG64 ret;
        npt_entry_t *va;
        YGHV_NPT_RES_HANDLE h;
        int rv;
        if (yghv_reg_state((uint64_t)c) != YGHV_NPT_REG_RETIRING) continue;
        if (InterlockedCompareExchange64(&s->access, 0, 0) != (LONG64)YGHV_NPT_ACCESS_GATE) {
            InterlockedIncrement64(&g_npt_retire_busy);
            continue;
        }
        if (min_active <= s->retire_epoch) {
            InterlockedIncrement64(&g_npt_retire_deferred);
            continue;
        }
        seq = yghv_reg_seq((uint64_t)c);
        /* RECLAIMING(seq+1) and EMPTY(seq+2) must both fit in the 61-bit sequence. */
        if (seq > YGHV_NPT_REG_SEQ_MAX - 2ULL) {
            InterlockedIncrement64(&g_npt_reg_seq_bad);
            continue;
        }
        ret = InterlockedCompareExchange64(&s->ctl,
                (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RECLAIMING), c);
        if (ret != c) continue;
        /* U-02 F-1 hardening: re-test quiescence AFTER the claim. The sample
         * above predates the registry sweep; a reader that became active in
         * between must still block this free. On failure the claim is rolled
         * back with an atomic exchange -- the slot returns to RETIRING with its
         * retire_epoch/fields/GATE intact and can never be left in RECLAIMING
         * (nothing else may write a RECLAIMING slot: npt_cleanup quarantines
         * it), so a later pass retries. No free, no give_back, no field clear. */
        {
            uint64_t recheck = ~(uint64_t)0;
            uint32_t k;
            for (k = 0; k < YGHV_NPT_READER_SLOTS; k++) {
                LONG64 rs = InterlockedCompareExchange64(&m->reader_slots[k], 0, 0);
                if (rs != 0) {
                    uint64_t e = (uint64_t)rs - 1ULL;
                    if (e < recheck) recheck = e;
                }
            }
            if (recheck <= s->retire_epoch) {
                InterlockedExchange64(&s->ctl, c);
                InterlockedIncrement64(&g_npt_retire_deferred);
                continue;
            }
        }
        va = s->va;
        if (s->res_valid) {
            h = s->res;
            rv = (int)npt_reserve_give_back(&h);
            if (rv == (int)YGHV_NPT_GB_REJECTED) {
                /* Quarantine: keep fields, VA, reserve id, GATE; never free/reuse. */
                InterlockedExchange64(&s->ctl, (LONG64)yghv_reg_ctl(seq + 2, YGHV_NPT_REG_BROKEN));
                InterlockedIncrement64(&g_npt_retire_giveback_bad);
                continue;
            }
            InterlockedIncrement64(&g_npt_retire_giveback);
            if (rv == (int)YGHV_NPT_GB_RETIRED)
                InterlockedIncrement64(&g_npt_retire_to_reserve_retired);
            /* OK or RETIRED: page belongs to the reserve pool again; do not free here. */
        } else {
            if (va) MmFreeContiguousMemory(va);
            InterlockedIncrement64(&g_npt_retire_alloc_freed);
        }
        s->pa = 0;
        s->va = NULL;
        s->res_valid = 0;
        s->res.page = NULL;
        s->res.idx = 0;
        s->res.gen = 0;
        s->res.pa = 0;
        s->retire_epoch = 0;
        InterlockedExchange64(&s->access, 0);
        InterlockedExchange64(&s->ctl, (LONG64)yghv_reg_ctl(seq + 2, YGHV_NPT_REG_EMPTY));
        InterlockedIncrement64(&g_npt_retire_reclaimed);
        InterlockedDecrement64(&g_npt_retire_pending);
        reclaimed++;
    }
    return reclaimed;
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
    YGHV_NPT_RES_HANDLE h;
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
    h.page=NULL; h.idx=0; h.gen=0; h.pa=0;
    pt=npt_reserve_take(&h);
    if(!pt){
        InterlockedIncrement((volatile LONG*)&g_npt_split_refusals);
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    /* ARCH-01b: h.pa was precomputed at PASSIVE allocation time (reserve init/
     * topup) and filled by take; this island path never calls
     * MmGetPhysicalAddress. Publish order: fill private PT -> registry READY ->
     * PDE value CAS large->small -> READY->LEASED. */
    {
        YGHV_NPT_SP_RESULT r = npt_split_publish(m, pd, p1, pt, h.pa, pt, &h, 1);
        if (r == YGHV_NPT_SP_COMMIT_FAIL) {
            /* F2 fail-closed: PDE is small and registry slot is READY (still
             * owns the PT/handle); do not roll back or release the handle here. */
            InterlockedIncrement((volatile LONG*)&g_npt_split_refusals);
            return STATUS_RETRY;
        }
        if (r == YGHV_NPT_SP_PUBLISHED || r == YGHV_NPT_SP_RACE_MERGED)
            return STATUS_SUCCESS; /* handle/PT now owned by the region/merge */
        /* Not published (ALREADY/REG_FULL/NOT_FOUND/RETRY): npt_split_publish
         * already invalidated our READY slot before returning. We still own the
         * handle, so return it through ARCH-01a's generation check: OK -> stack,
         * RETIRED -> PASSIVE reclaim, REJECTED -> counted. Never free here. */
        (void)npt_reserve_give_back(&h);
        if (r == YGHV_NPT_SP_ALREADY) return STATUS_SUCCESS; /* another split won */
        if (r == YGHV_NPT_SP_RETRY) InterlockedIncrement64(&g_npt_pde_retry_refusals);
        InterlockedIncrement((volatile LONG*)&g_npt_split_refusals);
        return (r == YGHV_NPT_SP_NOT_FOUND) ? STATUS_NOT_FOUND : STATUS_INSUFFICIENT_RESOURCES;
    }
}

int npt_split_refusal_count(void){
    return (int)InterlockedCompareExchange((volatile LONG*)&g_npt_split_refusals,0,0);
}

int npt_map_page(npt_mgr_t*m,uint64_t g,uint64_t spa,uint64_t flags){
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    uint64_t newval = (spa & ~0xFFFULL) | (flags & 0xFFFULL) | (flags & (1ULL << 63));
    uint32_t attempt;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    /* ARCH-01c: bounded outer retry split -> lookup -> writer GATE -> atomic
     * leaf write. No island alloc/free/wait; if a merge/fold races between
     * split and the leaf write, fail closed after YGHV_NPT_WRITE_RETRIES. */
    for(attempt=0; attempt<YGHV_NPT_WRITE_RETRIES; attempt++){
        YGHV_NPT_READER_COOKIE ck;
        YGHV_NPT_PT_REF r;
        int st;
        if(!npt_rd_enter_impl(m,&ck)) return STATUS_INSUFFICIENT_RESOURCES;
        st=npt_split_4k_safe(m,g);
        if(!NT_SUCCESS(st)){ npt_rd_exit_impl(m,&ck); return st; }
        pd=npt_get_pd(m,p4,p2);
        if(!pd){ npt_rd_exit_impl(m,&ck); return STATUS_NOT_FOUND; }
        if(!npt_get_pt_ref(m,p4,p2,p1,&r)){
            uint64_t now=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
            npt_rd_exit_impl(m,&ck);
            if(now & YGHV_NPT_LARGE_BIT){ if(attempt+1<YGHV_NPT_WRITE_RETRIES) continue; return STATUS_RETRY; }
            return STATUS_NOT_FOUND;
        }
        if(!npt_pt_writer_acquire_impl(m,&r)){
            npt_rd_exit_impl(m,&ck);
            if(attempt+1<YGHV_NPT_WRITE_RETRIES) continue;
            return STATUS_RETRY; /* busy/stale counted by acquire */
        }
        (void)InterlockedExchange64((volatile LONG64 *)&r.va[p0].all,(LONG64)newval);
        npt_pt_writer_release_impl(m,&r);
        npt_rd_exit_impl(m,&ck);
        return STATUS_SUCCESS;
    }
    return STATUS_RETRY;
}

int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    const uint64_t mask = (1ULL << 0) | (1ULL << 1) | (1ULL << 63);
    uint64_t setbits = ((uint64_t)f) & mask;
    uint32_t attempt;

    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    for(attempt=0; attempt<YGHV_NPT_WRITE_RETRIES; attempt++){
        uint64_t pdeval=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
        if(pdeval & YGHV_NPT_LARGE_BIT){
            /* Large PDE: atomic 64-bit value CAS of the flag bits; if a split
             * turns it small first the CAS fails and the loop re-reads. */
            uint64_t nv=(pdeval & ~mask)|setbits;
            if((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,(LONG64)nv,(LONG64)pdeval)==pdeval)
                return STATUS_SUCCESS;
            continue;
        }
        if(!(pdeval & 1ULL)) return STATUS_NOT_FOUND;
        {
            YGHV_NPT_READER_COOKIE ck;
            YGHV_NPT_PT_REF r;
            int ok=0;
            uint32_t t;
            if(!npt_rd_enter_impl(m,&ck)) return STATUS_INSUFFICIENT_RESOURCES;
            if(!npt_get_pt_ref(m,p4,p2,p1,&r)){
                uint64_t now;
                npt_rd_exit_impl(m,&ck);
                now=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
                if(now & YGHV_NPT_LARGE_BIT){ if(attempt+1<YGHV_NPT_WRITE_RETRIES) continue; return STATUS_RETRY; }
                return STATUS_NOT_FOUND;
            }
            if(!npt_pt_writer_acquire_impl(m,&r)){
                npt_rd_exit_impl(m,&ck);
                if(attempt+1<YGHV_NPT_WRITE_RETRIES) continue;
                return STATUS_RETRY;
            }
            /* Small leaf: CAS the masked bits only, preserving all others and
             * never losing a concurrent atomic leaf write. */
            for(t=0; t<YGHV_NPT_WRITE_RETRIES; t++){
                uint64_t old=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&r.va[p0].all,0,0);
                uint64_t nv=(old & ~mask)|setbits;
                if((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&r.va[p0].all,(LONG64)nv,(LONG64)old)==old){ ok=1; break; }
            }
            npt_pt_writer_release_impl(m,&r);
            npt_rd_exit_impl(m,&ck);
            if(ok) return STATUS_SUCCESS;
            InterlockedIncrement64(&g_npt_pt_writer_busy);
            return STATUS_RETRY;
        }
    }
    return STATUS_RETRY;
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
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    YGHV_NPT_READER_COOKIE ck;
    uint64_t pdeval, val;
    YGHV_NPT_PT_REF r;
    if(!m||!m->pml4_va)return 0;
    if(!npt_rd_enter_impl(m,&ck)) return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd){ npt_rd_exit_impl(m,&ck); return 0; }
    pdeval=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
    if(!(pdeval & 1ULL)){ npt_rd_exit_impl(m,&ck); return 0; }
    if(pdeval & YGHV_NPT_LARGE_BIT){
        uint64_t res=(NPT_PFN_2MB(pdeval)<<21)|(g&(HV_LARGE_PAGE_SIZE-1));
        npt_rd_exit_impl(m,&ck); return res;
    }
    if(!npt_get_pt_ref(m,p4,p2,p1,&r)){ npt_rd_exit_impl(m,&ck); return 0; }
    val=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&r.va[p0].all,0,0);
    npt_rd_exit_impl(m,&ck);
    if(!(val & 1ULL)) return 0;
    return (val & 0x000FFFFFFFFFF000ULL) | (g & 0xFFF);
}

/* 9.275: raw-entry writeback (C6 fake-write shadow restore). Armed pages are
 * always 4K (split before arm), so a large-page PDE here is an error. */
int npt_write_entry(npt_mgr_t*m,uint64_t g,uint64_t v){
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    uint32_t attempt;
    if(!m||!m->pml4_va)return STATUS_INVALID_PARAMETER;
    pd=npt_get_pd(m,p4,p2);
    if(!pd)return STATUS_NOT_FOUND;
    for(attempt=0; attempt<YGHV_NPT_WRITE_RETRIES; attempt++){
        uint64_t pdeval=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
        YGHV_NPT_READER_COOKIE ck;
        YGHV_NPT_PT_REF r;
        if(pdeval & YGHV_NPT_LARGE_BIT) return STATUS_NOT_FOUND;
        if(!(pdeval & 1ULL)) return STATUS_NOT_FOUND;
        if(!npt_rd_enter_impl(m,&ck)) return STATUS_INSUFFICIENT_RESOURCES;
        if(!npt_get_pt_ref(m,p4,p2,p1,&r)){ npt_rd_exit_impl(m,&ck); return STATUS_NOT_FOUND; }
        if(!npt_pt_writer_acquire_impl(m,&r)){
            npt_rd_exit_impl(m,&ck);
            if(attempt+1<YGHV_NPT_WRITE_RETRIES) continue;
            return STATUS_RETRY;
        }
        (void)InterlockedExchange64((volatile LONG64 *)&r.va[p0].all,(LONG64)v);
        npt_pt_writer_release_impl(m,&r);
        npt_rd_exit_impl(m,&ck);
        return STATUS_SUCCESS;
    }
    return STATUS_RETRY;
}

uint64_t npt_read_entry(npt_mgr_t*m,uint64_t g){
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    YGHV_NPT_READER_COOKIE ck;
    uint64_t pdeval, val;
    YGHV_NPT_PT_REF r;
    if(!m||!m->pml4_va)return 0;
    if(!npt_rd_enter_impl(m,&ck)) return 0;
    pd=npt_get_pd(m,p4,p2);
    if(!pd){ npt_rd_exit_impl(m,&ck); return 0; }
    pdeval=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
    if(pdeval & YGHV_NPT_LARGE_BIT){ npt_rd_exit_impl(m,&ck); return pdeval; }
    if(!(pdeval & 1ULL)){ npt_rd_exit_impl(m,&ck); return 0; }
    if(!npt_get_pt_ref(m,p4,p2,p1,&r)){ npt_rd_exit_impl(m,&ck); return 0; }
    val=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&r.va[p0].all,0,0);
    npt_rd_exit_impl(m,&ck);
    return val;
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
    npt_entry_t *pdpt,*pd;
    int failed=0;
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
                    YGHV_NPT_READER_COOKIE ck;
                    if(!npt_rd_enter_impl(m,&ck)){ failed=1; continue; }
                    if(npt_get_pt(m,p4,p2,p1))
                        npt_exclude_pa(m,(uint64_t)pd[p1].pfn<<12);
                    npt_rd_exit_impl(m,&ck);
                }
            }
        }
    }
    return failed ? STATUS_INSUFFICIENT_RESOURCES : STATUS_SUCCESS;
}

int npt_cleanup(npt_mgr_t*m){
    /* 9.280 / ARCH-01c: quiescent teardown (world stopped: no readers/writers).
     * 1) Free the non-leaf tables via their recorded direct VAs (PD/PDPT/PML4).
     * 2) Drain every registry slot: READY/LEASED/RETIRING PTs are reclaimed now
     *    (reserve-origin through ARCH-01a give_back, alloc-origin freed once);
     *    BROKEN/RECLAIMING/reserved-as-anomaly slots are left quarantined, never
     *    freed or reused (counted g_npt_retire_quarantine_left).
     * 3) RtlZeroMemory clears reader_epoch/reader_slots/access/ctl for re-init. */
    uint32_t i;
    if(!m) return STATUS_SUCCESS;
    if(m->pml4_va){
        for(i=0;i<512;i++){
            npt_entry_t *pdpt=(i<512)?m->pdpt_va[i]:NULL;
            uint32_t j;
            if(!pdpt)continue;
            for(j=0;j<512;j++){
                if(pdpt[j].present&&!pdpt[j].large_page){
                    npt_entry_t *pd=m->pd_va[j];
                    if(!pd)continue;
                    /* PT pages are drained through registry slots below, once. */
                    MmFreeContiguousMemory(pd);
                }
            }
            MmFreeContiguousMemory(pdpt);
        }
    }
    for(i=0;i<NPT_PT_REG_CAP;i++){
        npt_pt_reg_t *s=&m->pt_reg[i];
        LONG64 c=InterlockedCompareExchange64(&s->ctl,0,0);
        uint32_t st=yghv_reg_state((uint64_t)c);
        uint64_t seq=yghv_reg_seq((uint64_t)c);
        LONG64 a;
        npt_entry_t *va;
        YGHV_NPT_RES_HANDLE h;
        int rv;
        if(st==YGHV_NPT_REG_EMPTY) continue;
        if(st==YGHV_NPT_REG_BROKEN || st==YGHV_NPT_REG_RECLAIMING || st==YGHV_NPT_REG_RESERVED){
            InterlockedIncrement64(&g_npt_retire_quarantine_left);
            continue; /* fail-closed: never free/reuse uncertain slot */
        }
        if(st!=YGHV_NPT_REG_READY && st!=YGHV_NPT_REG_LEASED && st!=YGHV_NPT_REG_RETIRING){
            InterlockedIncrement64(&g_npt_retire_quarantine_left);
            continue;
        }
        a=InterlockedCompareExchange64(&s->access,0,0);
        if(st==YGHV_NPT_REG_RETIRING){
            if(a!=(LONG64)YGHV_NPT_ACCESS_GATE){ InterlockedIncrement64(&g_npt_retire_busy); InterlockedIncrement64(&g_npt_retire_quarantine_left); continue; }
        } else {
            if(a!=0){ InterlockedIncrement64(&g_npt_pt_writer_busy); InterlockedIncrement64(&g_npt_retire_quarantine_left); continue; }
        }
        if(seq>YGHV_NPT_REG_SEQ_MAX-2ULL){ InterlockedIncrement64(&g_npt_reg_seq_bad); InterlockedIncrement64(&g_npt_retire_quarantine_left); continue; }
        if(InterlockedCompareExchange64(&s->ctl,(LONG64)yghv_reg_ctl(seq+1,YGHV_NPT_REG_RECLAIMING),c)!=c) continue;
        va=s->va;
        if(s->res_valid){
            h=s->res;
            rv=(int)npt_reserve_give_back(&h);
            if(rv==(int)YGHV_NPT_GB_REJECTED){
                InterlockedExchange64(&s->access,(LONG64)YGHV_NPT_ACCESS_GATE);
                InterlockedExchange64(&s->ctl,(LONG64)yghv_reg_ctl(seq+2,YGHV_NPT_REG_BROKEN));
                InterlockedIncrement64(&g_npt_retire_giveback_bad);
                InterlockedIncrement64(&g_npt_retire_quarantine_left);
                continue; /* BROKEN quarantine: fields/page kept, not freed */
            }
            InterlockedIncrement64(&g_npt_retire_giveback);
            if(rv==(int)YGHV_NPT_GB_RETIRED) InterlockedIncrement64(&g_npt_retire_to_reserve_retired);
            /* OK -> reserve FREE stack; RETIRED -> reserve pending. Never free here. */
        } else {
            if(va) MmFreeContiguousMemory(va);
            InterlockedIncrement64(&g_npt_retire_alloc_freed);
        }
        if(st==YGHV_NPT_REG_RETIRING) InterlockedDecrement64(&g_npt_retire_pending);
        s->pa=0; s->va=NULL; s->res_valid=0;
        s->res.page=NULL; s->res.idx=0; s->res.gen=0; s->res.pa=0;
        s->retire_epoch=0;
        InterlockedExchange64(&s->access,0);
        InterlockedExchange64(&s->ctl,(LONG64)yghv_reg_ctl(seq+2,YGHV_NPT_REG_EMPTY));
        InterlockedIncrement64(&g_npt_retire_reclaimed);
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
    npt_entry_t *pd;
    uint32_t p4=(uint32_t)NPT_PML4_INDEX(g),p2=(uint32_t)NPT_PDPT_INDEX(g),p1=(uint32_t)NPT_PD_INDEX(g),p0=(uint32_t)NPT_PT_INDEX(g);
    YGHV_NPT_READER_COOKIE ck;
    YGHV_NPT_PT_REF r;
    uint64_t pdeval, val;

    if(!m||!m->pml4_va||!out)return STATUS_INVALID_PARAMETER;
    if(!npt_rd_enter_impl(m,&ck)) return STATUS_INSUFFICIENT_RESOURCES;
    pd=npt_get_pd(m,p4,p2);
    if(!pd){ npt_rd_exit_impl(m,&ck); return STATUS_NOT_FOUND; }
    pdeval=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,0,0);
    if(pdeval & YGHV_NPT_LARGE_BIT){ npt_rd_exit_impl(m,&ck); *out=pdeval; return STATUS_SUCCESS; }
    if(!(pdeval & 1ULL)){ npt_rd_exit_impl(m,&ck); return STATUS_NOT_FOUND; }
    if(!npt_get_pt_ref(m,p4,p2,p1,&r)){ npt_rd_exit_impl(m,&ck); return STATUS_NOT_FOUND; }
    val=(uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&r.va[p0].all,0,0);
    npt_rd_exit_impl(m,&ck);
    *out=val;
    return STATUS_SUCCESS;
}

/* ARCH-01a: the claim is a 64-bit CAS on slot.gen, and head is a 64-bit CAS on
 * g_npt_res.head. Both words must stay naturally 8-byte aligned for Interlocked*;
 * these compile-time assertions freeze that layout property next to the code. */
static_assert(sizeof(((YGHV_NPT_RES_SLOT *)0)->gen) == 8, "reserve slot gen must be 8 bytes");
static_assert(FIELD_OFFSET(YGHV_NPT_RES_SLOT, gen) % 8 == 0, "reserve slot gen must be 8-byte aligned");
static_assert(sizeof(((YGHV_NPT_RESERVE *)0)->head) == 8, "reserve head must be 8 bytes");
static_assert(FIELD_OFFSET(YGHV_NPT_RESERVE, head) % 8 == 0, "reserve head must be 8-byte aligned");
