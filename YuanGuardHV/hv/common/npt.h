#ifndef YGHV_NPT_H
#define YGHV_NPT_H
#include "svm_defs.h"
typedef union { uint64_t all; struct { uint64_t present:1; uint64_t writable:1; uint64_t user:1; uint64_t pwt:1; uint64_t pcd:1; uint64_t accessed:1; uint64_t dirty:1; uint64_t large_page:1; uint64_t global:1; uint64_t _avail_9_11:3; uint64_t pfn:40; uint64_t _rsvd_52_58:7; uint64_t _avail_59_61:3; uint64_t _ignored:1; uint64_t nx:1; }; } npt_entry_t;
_Static_assert(sizeof(npt_entry_t) == 8, "NPT size");
#define NPT_ENTRIES_PER_TABLE 512
#define NPT_PML4_INDEX(a) (((a)>>39)&0x1FF)
#define NPT_PDPT_INDEX(a) (((a)>>30)&0x1FF)
#define NPT_PD_INDEX(a) (((a)>>21)&0x1FF)
#define NPT_PT_INDEX(a) (((a)>>12)&0x1FF)
#define NPT_PAGE_OFFSET(a) ((a)&0xFFF)
/*
 * 9.489: how much address space ONE PML4 entry covers (512 GB).
 *
 * `npt_identity_map_range` refuses an end address above this, because the manager's
 * teardown can only free PD pages recorded for p4==0 - see the comment at that
 * check. A named constant rather than an inline 1ULL<<39 so the check and the index
 * macro cannot drift apart.
 */
#define NPT_PML4_ENTRY_SPAN (1ULL << 39)
#define NPT_LARGE_PAGE_FLAGS ((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<5)|(1ULL<<7))
#define NPT_4K_PAGE_FLAGS ((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<5))
#define NPT_PFN_4K(e)  (((e) >> 12) & 0xFFFFFFFFFULL)
#define NPT_PFN_2MB(e) (((e) >> 21) & 0xFFFFFFFFFULL)
#define NPT_PERM_PRESENT  (1ULL<<0)
#define NPT_PERM_WRITABLE (1ULL<<1)
#define NPT_PERM_NX       (1ULL<<63)
/* 9.280 (C6 v2): the mgr tracks DIRECT VAs for every table it allocates.
 * MmGetVirtualForPhysical is empirically unreliable on this build (selective
 * NULL / wrong aliases, the 9.271-9.273 saga), so table access must never go
 * through it. The identity map (0..512GB) only uses p4==0, so pdpt_va/pd_va
 * indexed by the PML4/PDPT index cover every table; split PTs are recorded in
 * pt_reg. npt_cleanup frees them. */

/*
 * 9.745: THE SLOT COUNT IS A CAP, NOT A TARGET.
 *
 * 9.739 established what happened past the limit: npt_reg_pt dropped the entry
 * without a word, npt_get_pt then answered NULL for that PT (the
 * MmGetVirtualForPhysical fallback was already gone, 9.381b), and npt_cleanup's
 * PD walk -- which frees a PT only when the registry still names it -- skipped
 * the page. The guest side never noticed, because npt_split_fill rewrites the
 * PDE before registering; what was lost was the driver's own bookkeeping, one
 * contiguous 4 KB page per refused split, with no counter to say so.
 *
 * The fix is not a bigger table: a bigger table only moves the same silent
 * boundary. Registration now reports failure, and the split REFUSES before it
 * rewrites anything, so a caller can never be told "split succeeded" about a
 * region the registry does not know.
 */
#define NPT_PT_REG_CAP 256
#define YGHV_NPT_READER_SLOTS 256u   /* ARCH-01c fixed reader-epoch slots per manager */
/* ARCH-01a reserve handle (defined here because an ARCH-01b registry slot
 * records the reserve origin/handle for the later delayed-reclaim step).
 * pa is precomputed at PASSIVE allocation time so the island split never calls
 * MmGetPhysicalAddress; take fills it in, give_back still keys on idx/page/gen. */
typedef struct _YGHV_NPT_RES_HANDLE {
    npt_entry_t *page;
    uint32_t idx;
    uint64_t gen;
    uint64_t pa;
} YGHV_NPT_RES_HANDLE;
/*
 * ARCH-01b registry slot. ctl = (sequence << 3) | state, where state is
 * EMPTY/RESERVED/READY/LEASED/RETIRING. All state transitions are 64-bit
 * interlocked operations on ctl; pa/va/res_valid/res are written only by the
 * RESERVED claim winner before the READY publish and read by lookup only from
 * a stable READY/LEASED snapshot. pt_reg_count is an atomic high-water mark
 * for stats, never a scan bound (all scans walk all NPT_PT_REG_CAP slots).
 */
typedef struct _YGHV_NPT_PT_REG {
    volatile long long ctl;          /* 8 bytes; 64-bit interlocked ops via cast */
    volatile unsigned long long pa;
    npt_entry_t * volatile va;
    volatile long res_valid;
    YGHV_NPT_RES_HANDLE res;
    volatile unsigned long long retire_epoch; /* ARCH-01c: old reader epoch while RETIRING/BROKEN */
    volatile long long access;       /* bit63 merge GATE; low 63 bits active leaf-writer count */
} npt_pt_reg_t;
typedef struct {
    uint64_t pml4_pa;
    npt_entry_t *pml4_va;
    uint64_t total_mapped_pages;
    uint64_t total_mapped_2mb_pages;
    npt_entry_t *pdpt_va[512];   /* PDPT page VA per PML4 index (p4<512) */
    npt_entry_t *pd_va[512];     /* PD page VA per PDPT index (p4==0) */
    npt_pt_reg_t pt_reg[NPT_PT_REG_CAP];   /* ARCH-01b atomic PT registry slots */
    volatile long pt_reg_count;             /* atomic high-water mark for stats */
    volatile long long reader_epoch;        /* ARCH-01c monotone reader generation (63-bit, no wrap) */
    volatile long long reader_slots[YGHV_NPT_READER_SLOTS]; /* 0=free; else active epoch+1 */
} npt_mgr_t;
int npt_init(npt_mgr_t*m,uint64_t x); int npt_identity_map_range(npt_mgr_t*m,uint64_t s,uint64_t e);
int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f); int npt_set_page_perm_range(npt_mgr_t*m,uint64_t g,uint64_t s,uint64_t f);
uint64_t npt_translate(npt_mgr_t*m,uint64_t g); int npt_cleanup(npt_mgr_t*m);
uint64_t npt_read_entry(npt_mgr_t*m,uint64_t g);
int npt_write_entry(npt_mgr_t*m,uint64_t g,uint64_t v);
int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g);
/*
 * 9.742: collapse 512 leaves back into one 2MB entry (PLAN 49).
 *
 * Re-runs every condition itself rather than trusting a prior canmerge -- the
 * four checks cost four page-table reads and make the primitive safe on its own.
 *
 * Returns STATUS_SUCCESS when the region is one 2MB entry afterwards, INCLUDING
 * the already-merged case (idempotent, like the split). On failure *fail_idx and
 * *detail say which leaf refused and why, so a caller can report a reason instead
 * of a bare error.
 *
 * The PT page is freed here: npt_cleanup's walk only descends into
 * present && !large_page entries, so after the rewrite it would never find it.
 */
int npt_merge_4kb_to_2mb(npt_mgr_t*m,uint64_t g,uint32_t*fail_idx,uint64_t*detail);
int npt_map_page(npt_mgr_t*m,uint64_t g,uint64_t spa,uint64_t flags);
int npt_get_entry(npt_mgr_t*m,uint64_t g,uint64_t*out);   /* 9.329: read a leaf entry back */
/*
 * 9.676: ASK GRANULARITY WITHOUT SPLITTING.
 *
 * npt_map_page() splits a 2MB entry on its own, and splitting ALLOCATES a PT
 * (MmAllocateContiguousMemory). That is fine from IOCTL context and fatal from
 * the #BP exit: measured 2026-11-22 10:02, the first INT3 hit on a page still
 * under a 2MB identity entry produced 0x139 MISSING_GSFRAME_STACKPTR with
 * shadow_switches still 0 - the flip never completed, the allocation did not
 * return. The island therefore needs a way to ask "would this allocate?" and
 * refuse instead. This answers that question and touches nothing.
 */
int npt_page_is_large(npt_mgr_t*m,uint64_t g);
/*
 * 9.677: split from a PRE-ALLOCATED pool, never from the allocator. Every
 * island-reachable path (the *_bare helpers, npt_map_page) goes through this, so
 * "the page was pre-split at arm time" stops being an assumption. An empty pool
 * refuses and counts; the context is never tested, because a context test is the
 * thing that cannot be answered honestly at DISPATCH (irql_contract_check).
 * M4 ARCH-01a: the pool is a generation-tagged lock-free free stack; take pops
 * with a handle {page,idx,gen}, give_back validates/claims it, and island paths
 * never allocate, wait, or free (an anomalous/full-stack return is RETIRED for
 * PASSIVE reclaim). Signature, STATUS_INSUFFICIENT_RESOURCES refusal and the
 * g_npt_split_refusals count are unchanged.
 */
int npt_split_4k_safe(npt_mgr_t*m,uint64_t g);
int npt_split_refusal_count(void);
/*
 * 9.745: read the registry's own state, so "the table is full" is a number a
 * test can assert instead of an inference from a missing page. count is the
 * high-water index (slots below it may be invalidated holes), cap is
 * NPT_PT_REG_CAP, dropped counts registrations refused past the limit, and
 * miss is npt_get_pt's unresolved-lookup counter (9.381b).
 */
void npt_pt_reg_stats(npt_mgr_t *m, uint32_t *count_out, uint32_t *cap_out,
                      uint64_t *dropped_out, uint64_t *miss_out);
/*
 * ARCH-01c PASSIVE-only retirement reclaimer. Scans the manager's fixed reader
 * slots and registry slots; only a RETIRING slot whose access==GATE and whose
 * retire_epoch is older than every active reader epoch is claimed, then its PT
 * is returned through ARCH-01a give_back (reserve origin) or freed once
 * (alloc origin) and the slot is reset EMPTY. Never call from island/VMEXIT
 * or at DISPATCH: it performs MmFreeContiguousMemory for alloc-origin pages and
 * reserve give_back, and must only run when callers are at PASSIVE_LEVEL.
 */
int npt_retire_reclaim(npt_mgr_t *m);
/*
 * M4 ARCH-01a reserve observability (signatures unchanged from 9.677/9.678):
 *   npt_reserve_free_count  approximate stack-depth gauge, NOT an ownership or
 *                           emptiness authority (CAS and gauge update are
 *                           separate; transiently off by one, possibly negative).
 *                           Only topup's low-water heuristic and diagnostics use it.
 *   npt_reserve_init/release PASSIVE only (load / post-cleanup unload+rollback).
 *   npt_reserve_topup       PASSIVE only: single-flight; reclaims RETIRED pages,
 *                           then below low-water allocates only EMPTY slots and
 *                           pushes them. refill/busy_skip/refill_fail keep their
 *                           counter meanings (refill = one low-water refill pass).
 */
int npt_reserve_free_count(void);
void npt_reserve_init(void);
void npt_reserve_release(void);
/*
 * 9.678 / ARCH-01a: refill (and PASSIVE reclaim of RETIRED pages) from PASSIVE
 * only. Called at the IOCTL entry, so it stays outside the VMEXIT island
 * (island_alloc_check enforces that).
 */
void npt_reserve_topup(void);
int npt_reserve_refill_count(void);
int npt_reserve_refill_fail_count(void);
int npt_reserve_busy_skip_count(void);
int npt_exclude_pa(npt_mgr_t*m,uint64_t g);
int npt_exclude_range(npt_mgr_t*m,uint64_t g,uint64_t s);
int npt_exclude_self(npt_mgr_t*m);
#endif
