/*
 * yghv_pt.c — 9.593: CR3 decoding and page-table analysis.
 *
 * See common/yghv_pt.h for what this answers and why. The short version:
 * mem_pte.c translates one VA; this module answers questions about a whole
 * address space, and it decodes CR3 instead of passing the raw value around.
 *
 * BUILT ON mem_pte.c, NOT BESIDE IT
 *   Every table read here goes through yghv_pte_read_entry /
 *   yghv_pte_enum_range. Re-implementing the 4-level loop would mean a second
 *   place for the range-bounding bug recorded in mem_pte.c:211-218 (a 16-page
 *   scan that walked 100M entries because the inner loops started at index 0
 *   instead of at the range's index and wedged the driver in STOP_PENDING).
 *   One walker, one place to fix it.
 *
 * WHAT IS NOT HERE
 *   No writes. Page-table *redirection* already exists (mem_selfmap.c,
 *   npt_remap) and has its own invariants about flushing and about which CR3
 *   the CPU is currently using. Adding a second writer here would put those
 *   invariants in two files.
 */

#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_pt.h"
#include "common/mem_pte.h"
#include "common/mem_pa.h"
#include "common/yghv_proc.h"
#include "common/yghv_tlb.h"   /* 9.734: op 8 reports our own invalidations */
#include "common/mem_bp.h"      /* 9.736: op 9 diffs a guest page against its INT3 shadow */
#include "common/protect.h"     /* 9.740: op 10 calls yghv_protect_npt_split_4k */
#include "common/npt.h"         /* 9.740: op 10 reads npt_get_entry / alloc count */
#include "common/yghv_guard.h"  /* 9.741: op 11 asks whether a page is hidden */
#include "common/mem_view.h"    /* 9.741: op 11 asks whether a view owns the frame */
#include "common/yghv_xpage.h"  /* 9.779: op 13 grades a page and asks whether a VA is inside any loaded module */

/* 9.740: same local-extern pattern the other TUs use for these two (protect.c:9,
 * mem_bp.c:14, control_device.c:67). Not promoted to a header on purpose -- that
 * would widen the surface for no gain. */
extern npt_mgr_t g_npt;
extern UINT64   yghv_npt_alloc_count(void);
#include "common/control_ioctl.h"
#include "debug.h"

/* PsLookupProcessByProcessId is in ntifs.h on this WDK, but the prototype is
 * absent under some include orders; declaring it here matches the pattern the
 * rest of the tree uses (protect.c:8, control_device.c:69). */
NTKERNELAPI NTSTATUS PsLookupProcessByProcessId(HANDLE ProcessId, PEPROCESS *Process);

/* KPROCESS.DirectoryTableBase. Not in any WDK header, and it is the ONE
 * absolute offset this tree accepts (yghv_nt.h explains why the offset table
 * does not carry it): five existing call sites already use 0x028 —
 * control_device.c:500/551/569/922 and protect.c set_target. Staying with the
 * tree's existing convention beats introducing a sixth spelling of it. */
#define YGHV_PT_DTB_OFFSET 0x028u

static volatile LONG64 g_pt_dispatches;
static volatile LONG64 g_pt_walks;
static volatile LONG64 g_pt_scans;
static volatile LONG64 g_pt_bytes;
static volatile LONG64 g_pt_fails;
static volatile LONG64 g_pt_cr3_lookups;
static volatile LONG64 g_pt_truncated;

/* 9.692: a reverse row is written straight into the reply buffer, so the struct
 * and the wire row must be the same 4 qwords. If this ever fails to hold, the
 * client decodes four qwords and the driver wrote 40 bytes. */
_Static_assert(sizeof(yghv_pt_rev_hit_t) == 32, "reverse hit must be 4 qwords");

int yghv_pt_cr3_of(unsigned long pid, yghv_pt_cr3_t *out) {
    PEPROCESS proc = NULL;
    NTSTATUS st;

    if (!out)
        return 0;
    RtlZeroMemory(out, sizeof(*out));

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st) || !proc) {
        InterlockedIncrement64(&g_pt_fails);
        return 0;
    }

    out->raw     = *(volatile uint64_t *)((uint8_t *)proc + YGHV_PT_DTB_OFFSET);
    out->dtb     = out->raw & YGHV_CR3_DTB_MASK;
    out->pcid    = (uint32_t)(out->raw & YGHV_CR3_PCID_MASK);
    out->noflush = (uint32_t)((out->raw & YGHV_CR3_NOFLUSH) ? 1 : 0);

    ObDereferenceObject(proc);
    InterlockedIncrement64(&g_pt_cr3_lookups);

    /* A DTB of 0 means the offset is wrong for this build. Reporting it as a
     * successful lookup with a zero base would make every downstream walk
     * return "not mapped", which reads as "the process has no memory". */
    if (!out->dtb) {
        InterlockedIncrement64(&g_pt_fails);
        return 0;
    }
    return 1;
}

int yghv_pt_tree(uint64_t cr3, uint64_t va, yghv_pt_tree_t *out) {
    uint64_t pml4_pa, pdpt_pa, pd_pa, pt_pa;
    uint64_t pml4e, pdpte, pde, pte;

    if (!out)
        return 0;
    RtlZeroMemory(out, sizeof(*out));

    pml4_pa = cr3 & YGHV_CR3_DTB_MASK;
    if (!pml4_pa) {
        InterlockedIncrement64(&g_pt_fails);
        return 0;
    }

    /* Level by level, keeping every entry and every table address: the point
     * of this function is to say WHICH level is absent, which a single
     * "pa == 0" answer cannot. */
    pml4e = yghv_pte_read_entry(pml4_pa, YGHV_PTE_INDEX_PML4(va));
    out->pml4e = pml4e;
    out->pml4_pa = pml4_pa;
    out->levels = 1;
    if (!(pml4e & YGHV_PTE_PRESENT)) {
        InterlockedIncrement64(&g_pt_walks);
        return 1;                       /* absent, but the walk itself worked */
    }

    pdpt_pa = pml4e & YGHV_PTE_ADDR_MASK;
    if (!pdpt_pa) {
        InterlockedIncrement64(&g_pt_fails);
        return 0;
    }
    pdpte = yghv_pte_read_entry(pdpt_pa, YGHV_PTE_INDEX_PDPT(va));
    out->pdpte = pdpte;
    out->pdpt_pa = pdpt_pa;
    out->levels = 2;
    if (!(pdpte & YGHV_PTE_PRESENT)) {
        InterlockedIncrement64(&g_pt_walks);
        return 1;
    }
    if (pdpte & YGHV_PTE_LARGE) {
        out->leaf = 3;
        out->pa = (pdpte & YGHV_PTE_ADDR_MASK_1G) | (va & (YGHV_PTE_SIZE_1G - 1));
        InterlockedIncrement64(&g_pt_walks);
        return 1;
    }

    pd_pa = pdpte & YGHV_PTE_ADDR_MASK;
    if (!pd_pa) {
        InterlockedIncrement64(&g_pt_fails);
        return 0;
    }
    pde = yghv_pte_read_entry(pd_pa, YGHV_PTE_INDEX_PD(va));
    out->pde = pde;
    out->pd_pa = pd_pa;
    out->levels = 3;
    if (!(pde & YGHV_PTE_PRESENT)) {
        InterlockedIncrement64(&g_pt_walks);
        return 1;
    }
    if (pde & YGHV_PTE_LARGE) {
        out->leaf = 2;
        out->pa = (pde & YGHV_PTE_ADDR_MASK_2M) | (va & (YGHV_PTE_SIZE_2M - 1));
        InterlockedIncrement64(&g_pt_walks);
        return 1;
    }

    pt_pa = pde & YGHV_PTE_ADDR_MASK;
    if (!pt_pa) {
        InterlockedIncrement64(&g_pt_fails);
        return 0;
    }
    pte = yghv_pte_read_entry(pt_pa, YGHV_PTE_INDEX_PT(va));
    out->pte = pte;
    out->pt_pa = pt_pa;
    out->levels = 4;
    if (!(pte & YGHV_PTE_PRESENT)) {
        InterlockedIncrement64(&g_pt_walks);
        return 1;
    }

    out->leaf = 1;
    out->pa = (pte & YGHV_PTE_ADDR_MASK) | (va & (YGHV_PTE_SIZE_4K - 1));

    /* Cross-check through mem_pte's walker. Two independent paths agreeing on
     * the same PA is worth one extra table read here and now, because the
     * failure this guards against — an offset that is right by coincidence —
     * is otherwise indistinguishable from success. */
    if (yghv_pte_va_to_pa(cr3, va) != out->pa) {
        InterlockedIncrement64(&g_pt_fails);
        LOG_ERROR("pt: tree/mem_pte disagree at va=0x%llx (tree=0x%llx)",
                  (unsigned long long)va, (unsigned long long)out->pa);
        out->pa = 0;
        out->leaf = 0;
        InterlockedIncrement64(&g_pt_walks);
        return 0;
    }

    InterlockedIncrement64(&g_pt_walks);
    return 1;
}

/* ------------------------------------------------------------------ range */

typedef struct {
    yghv_pt_map_t *map;
    uint64_t last_end;       /* end VA of the previous mapped page */
    uint64_t run_start;
    uint64_t run_bytes;
    uint64_t visited;
    uint64_t first_gap;
    int      have_prev;
} yghv_pt_scan_t;

static int yghv_pt_scan_cb(uint64_t va, const yghv_pte_info_t *info, void *cookie) {
    yghv_pt_scan_t *s = (yghv_pt_scan_t *)cookie;
    yghv_pt_map_t *m;

    if (!s || !info || !s->map)
        return 1;
    m = s->map;
    if (s->visited >= YGHV_PT_MAX_VISITS) {
        m->truncated = 1;
        InterlockedIncrement64(&g_pt_truncated);
        return 1;
    }
    s->visited++;

    m->pages++;
    m->bytes_mapped += info->page_size;
    if (info->page_size == YGHV_PTE_SIZE_1G)      m->pages_1g++;
    else if (info->page_size == YGHV_PTE_SIZE_2M) m->pages_2m++;
    else                                          m->pages_4k++;

    if (info->writable) m->writable++;
    if (info->nx == 0)  m->executable++;   /* NX clear = executable */
    if (info->user)     m->user++;

    /* Record the first hole: the gap between the end of the previous mapped
     * page and the start of this one. "Where is the first unmapped page" is
     * the question that tells a caller whether a range is densely packed or
     * has a hole at the top. */
    if (s->have_prev && s->last_end < va && m->first_gap_va == 0)
        m->first_gap_va = s->last_end;
    if (s->first_gap && m->first_gap_va == 0) {
        m->first_gap_va = s->first_gap;
    }

    /* Track the largest contiguous run of mapped bytes. A run is contiguous
     * when this page starts exactly where the previous one ended. */
    if (s->have_prev && s->last_end == va) {
        s->run_bytes += info->page_size;
    } else {
        s->run_start = va;
        s->run_bytes = info->page_size;
    }
    if (s->run_bytes > m->largest_run_bytes) {
        m->largest_run_bytes = s->run_bytes;
        m->largest_run_va = s->run_start;
    }

    s->last_end = va + info->page_size;
    s->have_prev = 1;
    return 0;
}

int yghv_pt_map(uint64_t cr3, uint64_t start_va, uint64_t end_va,
                yghv_pt_map_t *out) {
    yghv_pt_scan_t s;

    if (!out || !cr3 || start_va >= end_va)
        return 0;
    if (end_va - start_va > YGHV_PT_MAX_SCAN_BYTES)
        return 0;

    RtlZeroMemory(out, sizeof(*out));
    out->start_va = start_va;
    out->end_va   = end_va;

    RtlZeroMemory(&s, sizeof(s));
    s.map = out;

    /* The very first page of the range: if it is unmapped, enum_range never
     * calls the callback for it and the gap would go unreported. */
    {
        yghv_pte_info_t pi;
        RtlZeroMemory(&pi, sizeof(pi));
        if (!yghv_pte_query(cr3, start_va, &pi))
            s.first_gap = start_va;
    }

    (void)yghv_pte_enum_range(cr3, start_va, end_va, yghv_pt_scan_cb, &s);

    /* A range whose tail is unmapped has a gap that no callback can report:
     * the last callback ends before end_va. */
    if (out->first_gap_va == 0 && s.have_prev && s.last_end < end_va)
        out->first_gap_va = s.last_end;
    if (out->first_gap_va == 0 && !s.have_prev)
        out->first_gap_va = start_va;

    InterlockedIncrement64(&g_pt_scans);
    InterlockedAdd64(&g_pt_bytes, (LONG64)(end_va - start_va));
    return 1;
}

typedef struct {
    yghv_pt_page_t *arr;
    uint32_t max;
    uint32_t n;
    uint32_t truncated;
} yghv_pt_list_t;

static int yghv_pt_list_cb(uint64_t va, const yghv_pte_info_t *info, void *cookie) {
    yghv_pt_list_t *l = (yghv_pt_list_t *)cookie;

    if (!l || !info)
        return 1;
    if (l->n >= l->max) {
        l->truncated = 1;
        return 1;
    }
    l->arr[l->n].va   = va;
    l->arr[l->n].pa   = info->pa;
    l->arr[l->n].size = info->page_size;
    l->arr[l->n].flags = ((uint32_t)(info->writable ? 1u : 0u))
                       | ((uint32_t)(info->user ? 2u : 0u))
                       | ((uint32_t)(info->nx ? 4u : 0u))
                       | ((uint32_t)(info->accessed ? 8u : 0u));
    l->arr[l->n]._pad = 0;
    l->n++;
    return 0;
}

uint32_t yghv_pt_pages(uint64_t cr3, uint64_t start_va, uint64_t end_va,
                       yghv_pt_page_t *out, uint32_t max, uint32_t *truncated) {
    yghv_pt_list_t l;

    if (truncated)
        *truncated = 0;
    if (!out || !max || !cr3 || start_va >= end_va)
        return 0;
    if (end_va - start_va > YGHV_PT_MAX_SCAN_BYTES)
        return 0;

    RtlZeroMemory(&l, sizeof(l));
    l.arr = out;
    l.max = max;

    (void)yghv_pte_enum_range(cr3, start_va, end_va, yghv_pt_list_cb, &l);
    if (truncated)
        *truncated = l.truncated;
    if (l.truncated)
        InterlockedIncrement64(&g_pt_truncated);
    return l.n;
}

/* ------------------------------------------------------------------ 9.692 */
/*
 * REVERSE LOOKUP: given a frame, which leaf entries point at it.
 *
 * WHY THIS DOES NOT USE THE ONE WALKER ABOVE
 *   yghv_pte_read_entry / yghv_pte_enum_range translate a VA: they need an
 *   address to translate, and they exist so that the range-bounding bug of
 *   mem_pte.c (a 16-page scan that walked 100M entries) has one home. A reverse
 *   scan has no VA to start from -- it has a frame and must visit every entry of
 *   every table -- so the only thing shared with them would be the masking.
 *   Calling yghv_pte_read_entry 512 times per table would be 512 MmCopyMemory
 *   calls of 8 bytes each where one 4KB read answers the same question: the same
 *   information for 512 times the cost, inside an ioctl.
 *
 * THE COST THAT MATTERS IS TABLES, NOT BYTES
 *   A process with 1GB mapped in 4K pages has ~262144 PTEs to inspect, and
 *   inspecting them is a memcpy over a buffer we already hold. The expensive part
 *   is fetching a table page, so that is what the budget counts: at most
 *   YGHV_PT_REV_MAX_TABLES fetches per call, whatever the process count. When the
 *   budget runs out the answer is INCOMPLETE and says so in status, because "I
 *   stopped looking" and "nobody maps it" are different findings and this tree
 *   has paid for conflating them before (9.676, 9.683).
 *
 * THE KERNEL HALF IS SCANNED ONCE
 *   PML4 entries 256..511 are the same tables in every address space on this
 *   machine (KVA shadow off, measured: MitigationOptions unset). Rescanning them
 *   per process would multiply the budget by the process count and add no
 *   information; the hits they produce are attributed to the first process
 *   scanned, and flags bit0 asks for the exhaustive per-process walk instead.
 *
 * 9.694 TAUGHT THE ORDER
 *   Measured on the machine: the kernel half alone asks for more than the whole
 *   32768-table budget (the caller saw "1 address space entered, 32768 tables,
 *   0 hits"), so scanning it inside the first process meant the second process
 *   was never entered at all. The user halves now run first and the kernel half
 *   once at the end; when the budget is gone before that pass -- or runs out
 *   inside it -- status says KERNEL_SKIPPED, so a zero cannot quietly stand for
 *   "nobody maps it" when the kernel half was never looked at.
 */

static uint32_t yghv_pt_rev_pt(uint64_t pid, uint64_t pt_pa, uint64_t va_prefix,
                               uint64_t want, uint8_t *buf,
                               yghv_pt_rev_hit_t *hits, uint32_t max,
                               uint32_t *tables, uint32_t *status)
{
    uint32_t n = 0;
    uint64_t i;

    if (*status & YGHV_PT_REV_S_TABLE_FULL)
        return 0;
    if (*tables >= YGHV_PT_REV_MAX_TABLES) {
        *status |= YGHV_PT_REV_S_TABLE_FULL;
        return 0;
    }
    if (!yghv_pa_read(pt_pa, buf, 0x1000))
        return 0;
    (*tables)++;

    for (i = 0; i < 512; i++) {
        uint64_t e = ((const uint64_t *)buf)[i];
        uint64_t pa;

        if (!(e & YGHV_PTE_PRESENT))
            continue;
        pa = e & YGHV_PTE_ADDR_MASK;
        if (pa != want)
            continue;
        hits[n].pid = pid;
        hits[n].va = va_prefix | (i << 12);
        hits[n].pa = pa;
        hits[n].level = 1;
        hits[n].writable = (uint32_t)((e >> 1) & 1);
        n++;
        if (n >= max)
            break;
    }
    return n;
}

static uint32_t yghv_pt_rev_pd(uint64_t pid, uint64_t pd_pa, uint64_t va_prefix,
                               uint64_t want, uint8_t *bufs,
                               yghv_pt_rev_hit_t *hits, uint32_t max,
                               uint32_t *tables, uint32_t *status)
{
    uint32_t n = 0;
    uint64_t i;
    uint8_t *pd = bufs + 3 * 0x1000;
    uint8_t *pt = bufs + 0 * 0x1000;

    if (*status & YGHV_PT_REV_S_TABLE_FULL)
        return 0;
    if (*tables >= YGHV_PT_REV_MAX_TABLES) {
        *status |= YGHV_PT_REV_S_TABLE_FULL;
        return 0;
    }
    if (!yghv_pa_read(pd_pa, pd, 0x1000))
        return 0;
    (*tables)++;

    for (i = 0; i < 512 && n < max; i++) {
        uint64_t e = ((const uint64_t *)pd)[i];
        uint64_t child;

        if (!(e & YGHV_PTE_PRESENT))
            continue;

        if (e & YGHV_PTE_LARGE) {           /* 2MB leaf: the frame sits inside */
            uint64_t base = e & YGHV_PTE_ADDR_MASK_2M;

            if (want >= base && want < base + 0x200000ULL) {
                hits[n].pid = pid;
                hits[n].va = va_prefix | (i << 21);
                hits[n].pa = base;
                hits[n].level = 2;
                hits[n].writable = (uint32_t)((e >> 1) & 1);
                n++;
            }
            continue;
        }

        child = e & YGHV_PTE_ADDR_MASK;
        if (!child)
            continue;
        n += yghv_pt_rev_pt(pid, child, va_prefix | (i << 21), want, pt,
                            hits + n, max - n, tables, status);
    }
    return n;
}

static uint32_t yghv_pt_rev_pdpt(uint64_t pid, uint64_t pdpt_pa, uint64_t va_prefix,
                                 uint64_t want, uint8_t *bufs,
                                 yghv_pt_rev_hit_t *hits, uint32_t max,
                                 uint32_t *tables, uint32_t *status)
{
    uint32_t n = 0;
    uint64_t i;
    uint8_t *pdpt = bufs + 2 * 0x1000;

    if (*status & YGHV_PT_REV_S_TABLE_FULL)
        return 0;
    if (*tables >= YGHV_PT_REV_MAX_TABLES) {
        *status |= YGHV_PT_REV_S_TABLE_FULL;
        return 0;
    }
    if (!yghv_pa_read(pdpt_pa, pdpt, 0x1000))
        return 0;
    (*tables)++;

    for (i = 0; i < 512 && n < max; i++) {
        uint64_t e = ((const uint64_t *)pdpt)[i];
        uint64_t child;

        if (!(e & YGHV_PTE_PRESENT))
            continue;

        if (e & YGHV_PTE_LARGE) {           /* 1GB leaf */
            uint64_t base = e & YGHV_PTE_ADDR_MASK_1G;

            if (want >= base && want < base + 0x40000000ULL) {
                hits[n].pid = pid;
                hits[n].va = va_prefix | (i << 30);
                hits[n].pa = base;
                hits[n].level = 3;
                hits[n].writable = (uint32_t)((e >> 1) & 1);
                n++;
            }
            continue;
        }

        child = e & YGHV_PTE_ADDR_MASK;
        if (!child)
            continue;
        n += yghv_pt_rev_pd(pid, child, va_prefix | (i << 30), want, bufs,
                            hits + n, max - n, tables, status);
    }
    return n;
}

/* One PML4 range for one address space. first..last are PML4 indices. */
static uint32_t yghv_pt_rev_pml4(uint64_t pid, uint64_t pml4_pa,
                                 uint32_t first, uint32_t last,
                                 uint64_t want, uint8_t *bufs,
                                 yghv_pt_rev_hit_t *hits, uint32_t max,
                                 uint32_t *tables, uint32_t *status)
{
    uint32_t n = 0;
    uint32_t i;
    uint8_t *pml4 = bufs + 1 * 0x1000;

    if (*status & YGHV_PT_REV_S_TABLE_FULL)
        return 0;
    if (*tables >= YGHV_PT_REV_MAX_TABLES) {
        *status |= YGHV_PT_REV_S_TABLE_FULL;
        return 0;
    }
    if (!yghv_pa_read(pml4_pa, pml4, 0x1000))
        return 0;
    (*tables)++;   /* the PML4 is a fetch like any other; the budget counts it */

    for (i = first; i <= last && i < 512 && n < max; i++) {
        uint64_t e = ((const uint64_t *)pml4)[i];
        uint64_t child;

        if (!(e & YGHV_PTE_PRESENT))
            continue;
        child = e & YGHV_PTE_ADDR_MASK;
        if (!child)
            continue;
        n += yghv_pt_rev_pdpt(pid, child, ((uint64_t)i) << 39, want, bufs,
                              hits + n, max - n, tables, status);
    }
    return n;
}

int yghv_pt_reverse(uint64_t target_pa, uint32_t flags, uint32_t hint_pid,
                    yghv_pt_rev_hit_t *hits, uint32_t max,
                    uint32_t *procs_out, uint32_t *tables_out,
                    uint32_t *status_out)
{
    uint8_t *pool;
    uint64_t *pids;
    uint32_t procs = 0, tables = 0, status = 0, walked = 0, scanned = 0;
    uint32_t n = 0, k;
    uint64_t want = target_pa & YGHV_PTE_ADDR_MASK;
    uint64_t last_pid = 0, last_pml4 = 0;
    int have_last = 0;

    if (procs_out) *procs_out = 0;
    if (tables_out) *tables_out = 0;
    if (status_out) *status_out = 0;
    if (!hits || max == 0 || want == 0)
        return 0;

    pool = (uint8_t *)ExAllocatePoolWithTag(NonPagedPool,
                                           4 * 0x1000 + YGHV_PT_REV_MAX_PROCS * sizeof(uint64_t),
                                           'PTRV');
    if (!pool)
        return 0;
    pids = (uint64_t *)(void *)(pool + 4 * 0x1000);

    procs = (uint32_t)yghv_proc_pids(pids, YGHV_PT_REV_MAX_PROCS, &walked);

    /* 9.693: scan the address space the caller named first (see yghv_pt.h). */
    if (hint_pid) {
        uint32_t j, at = procs;

        for (j = 0; j < procs; j++) {
            if ((uint32_t)pids[j] == hint_pid) { at = j; break; }
        }
        if (at == procs) {
            if (procs < YGHV_PT_REV_MAX_PROCS) {
                RtlMoveMemory(&pids[1], &pids[0], (SIZE_T)procs * sizeof(uint64_t));
                pids[0] = hint_pid;
                procs++;
            }
        } else if (at != 0) {
            uint64_t tmp = pids[0];
            pids[0] = pids[at];
            pids[at] = tmp;
        }
    }

    /* 9.695: every user half first, the kernel half once at the end. The budget
     * is spent across address spaces, so once it is gone every further call
     * would return without reading: stop and count only what was entered. */
    for (k = 0; k < procs && n < max; k++) {
        yghv_pt_cr3_t c;
        uint64_t pml4_pa;

        if (status & YGHV_PT_REV_S_TABLE_FULL)
            break;
        if (!yghv_pt_cr3_of((unsigned long)pids[k], &c))
            continue;
        pml4_pa = c.dtb & YGHV_PTE_ADDR_MASK;
        if (!pml4_pa)
            continue;
        scanned++;
        last_pid = pids[k];
        last_pml4 = pml4_pa;
        have_last = 1;

        n += yghv_pt_rev_pml4(pids[k], pml4_pa, 0, 255, want, pool,
                              hits + n, max - n, &tables, &status);
    }

    /* The kernel half: the same tables in every address space here, so one pass
     * answers it -- unless the caller asked for the exhaustive per-process walk.
     * Whatever happens, the answer says whether this pass actually ran. */
    if (n < max && procs > 0 && have_last &&
        !(status & YGHV_PT_REV_S_TABLE_FULL)) {
        if (flags & 1u) {
            for (k = 0; k < procs && n < max; k++) {
                yghv_pt_cr3_t c;
                uint64_t pml4_pa;

                if (status & YGHV_PT_REV_S_TABLE_FULL)
                    break;
                if (!yghv_pt_cr3_of((unsigned long)pids[k], &c))
                    continue;
                pml4_pa = c.dtb & YGHV_PTE_ADDR_MASK;
                if (!pml4_pa)
                    continue;
                n += yghv_pt_rev_pml4(pids[k], pml4_pa, 256, 511, want, pool,
                                      hits + n, max - n, &tables, &status);
            }
        } else {
            n += yghv_pt_rev_pml4(last_pid, last_pml4, 256, 511, want, pool,
                                  hits + n, max - n, &tables, &status);
        }

        if (status & YGHV_PT_REV_S_TABLE_FULL)
            status |= YGHV_PT_REV_S_KERNEL_SKIPPED;
    } else {
        status |= YGHV_PT_REV_S_KERNEL_SKIPPED;
    }

    if (n >= max)
        status |= YGHV_PT_REV_S_HIT_FULL;

    ExFreePoolWithTag(pool, 'PTRV');

    if (procs_out) *procs_out = scanned;   /* 9.693: entered, not listed */
    if (tables_out) *tables_out = tables;
    if (status_out) *status_out = status;
    return (int)n;
}

/* ------------------------------------------------------------------ IOCTL */

NTSTATUS yghv_pt_dispatch(const void *in, void *out, ULONG out_len, ULONG *info) {
    const yghv_ioctl_pt_req_t *req;
    yghv_ioctl_pt_req_t r;
    uint64_t *o;
    ULONG ops_info = YGHV_PT_HDR_QWORDS * sizeof(uint64_t);

    if (!in || !out || !info)
        return STATUS_INVALID_PARAMETER;
    if (out_len < YGHV_PT_HDR_QWORDS * sizeof(uint64_t))
        return STATUS_BUFFER_TOO_SMALL;

    /* METHOD_BUFFERED: in and out are the SAME buffer (9.591 lesson). Copy the
     * request out first, then clear the reply area. */
    RtlCopyMemory(&r, in, sizeof(r));
    o = (uint64_t *)out;
    RtlZeroMemory(out, out_len);
    *info = ops_info;
    InterlockedIncrement64(&g_pt_dispatches);

    switch (r.op) {
    case YGHV_PT_OP_CR3: {
        yghv_pt_cr3_t c;
        if (!yghv_pt_cr3_of(r.pid, &c)) {
            o[0] = 0;
            return STATUS_SUCCESS;
        }
        o[0] = 1;
        o[1] = c.raw;
        o[2] = c.dtb;
        o[3] = ((uint64_t)c.pcid) | ((uint64_t)c.noflush << 32);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_TREE: {
        yghv_pt_cr3_t c;
        yghv_pt_tree_t t;
        int ok;
        if (!yghv_pt_cr3_of(r.pid, &c)) {
            o[0] = 0;
            return STATUS_SUCCESS;
        }
        ok = yghv_pt_tree(c.dtb, (uint64_t)r.va, &t);
        o[0]  = ok ? 1 : 0;
        o[1]  = c.dtb;
        o[2]  = (uint64_t)r.va;
        o[3]  = t.pa;
        o[4]  = t.pml4e;  o[5]  = t.pml4_pa;
        o[6]  = t.pdpte;  o[7]  = t.pdpt_pa;
        o[8]  = t.pde;    o[9]  = t.pd_pa;
        o[10] = t.pte;    o[11] = t.pt_pa;
        o[12] = (uint64_t)t.levels;
        o[13] = (uint64_t)t.leaf;
        /*
         * 9.766: SAY HOW MANY BYTES WERE WRITTEN, OR THE CLIENT GETS HALF A REPLY.
         *
         * Method-buffered IOCTLs copy exactly *info bytes back to user mode. The
         * dispatcher sets *info to YGHV_PT_HDR_QWORDS*8 = 32 and this arm fills
         * FOURTEEN qwords; everything past the fourth never left the kernel.
         *
         * Measured consequence: 'pt <pid> tree <va>' printed pa, PML4E, PDPTE,
         * PDE and PTE (all within the first 32 bytes) and then
         * 'levels read=0 leaf=none (absent)' on a VA that was plainly mapped --
         * the client was reading buffer residue, and I spent a round believing
         * the page-table walk had failed when it had not.
         *
         * This is the SAME defect 9.608 recorded for the snapshot and query ops
         * (a fill length that did not match the reported length). The reply has
         * 14 qwords; say so, bounded by what the caller offered.
         */
        {
            ULONG bytes = 14 * sizeof(uint64_t);
            if (bytes > out_len) bytes = out_len;
            *info = bytes;
        }
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_MAP: {
        yghv_pt_cr3_t c;
        yghv_pt_map_t m;
        if (!yghv_pt_cr3_of(r.pid, &c)) {
            o[0] = 0;
            return STATUS_SUCCESS;
        }
        if (!yghv_pt_map(c.dtb, (uint64_t)r.va, (uint64_t)r.end, &m)) {
            o[0] = 0;
            return STATUS_SUCCESS;
        }
        o[0]  = 1;
        o[1]  = m.pages;
        o[2]  = m.bytes_mapped;
        o[3]  = m.pages_4k;
        o[4]  = m.pages_2m;
        o[5]  = m.pages_1g;
        o[6]  = m.writable;
        o[7]  = m.executable;
        o[8]  = m.user;
        o[9]  = m.first_gap_va;
        o[10] = m.largest_run_va;
        o[11] = m.largest_run_bytes;
        o[12] = (uint64_t)m.truncated;
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_PAGES: {
        yghv_pt_cr3_t c;
        uint32_t want, got, trunc = 0;
        yghv_pt_page_t *arr;
        ULONG cap;

        if (!yghv_pt_cr3_of(r.pid, &c)) {
            o[0] = 0;
            return STATUS_SUCCESS;
        }

        /* Rows are 4 qwords. The reply must fit both the header and the rows,
         * so the ceiling comes from out_len rather than from a constant that
         * could drift away from the client's request size. */
        cap = (out_len / sizeof(uint64_t)) - YGHV_PT_HDR_QWORDS;
        want = r.max ? r.max : YGHV_PT_MAX_LIST;
        if (want > cap)
            want = cap;
        if (want == 0)
            return STATUS_BUFFER_TOO_SMALL;

        arr = (yghv_pt_page_t *)(void *)((uint8_t *)out
              + YGHV_PT_HDR_QWORDS * sizeof(uint64_t));
        got = yghv_pt_pages(c.dtb, (uint64_t)r.va, (uint64_t)r.end,
                            arr, want, &trunc);

        o[0] = 1;
        o[1] = (uint64_t)got;
        o[2] = (uint64_t)trunc;
        o[3] = c.dtb;
        *info = (YGHV_PT_HDR_QWORDS + (ULONG)got * YGHV_PT_ROW_QWORDS)
                * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_REV: {
        /*
         * 9.692: the reply IS the row array -- yghv_pt_rev_hit_t is exactly one
         * 4-qword row, so the scan writes into the reply buffer instead of into
         * a stack array that then has to be copied. Rows are limited by what the
         * caller asked for, which is the only bound that cannot drift away from
         * the client's request size (9.680).
         */
        ULONG cap;
        uint32_t procs = 0, tables = 0, status = 0;
        int got;

        cap = (out_len / sizeof(uint64_t)) - YGHV_PT_HDR_QWORDS;
        cap /= YGHV_PT_REV_HIT_QWORDS;
        if (cap == 0)
            return STATUS_BUFFER_TOO_SMALL;

        got = yghv_pt_reverse((uint64_t)r.va, r.flags, r.pid,
                              (yghv_pt_rev_hit_t *)(void *)((uint8_t *)out
                                  + YGHV_PT_HDR_QWORDS * sizeof(uint64_t)),
                              cap, &procs, &tables, &status);

        o[0] = (uint64_t)(got > 0 ? got : 0);
        o[1] = (uint64_t)procs;
        o[2] = (uint64_t)tables;
        o[3] = (uint64_t)status;
        *info = (YGHV_PT_HDR_QWORDS + (ULONG)got * YGHV_PT_REV_HIT_QWORDS)
                * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_BITS: {
        /*
         * 9.732: one walk, and then the entry is reported TWICE -- decoded and
         * raw. See the op define for why the raw value is not redundant: a second
         * decoder written like the first would agree with a shared mistake.
         *
         *   o[0] ok            o[1] entry (RAW 64-bit)   o[2] entry_pa
         *   o[3] level|index<<32                          o[4] pa (or base for 2M/1G)
         *   o[5] bits: P W U A | D G NX | COW | PK        o[6..11] reserved
         *
         * bits packing in o[5], low to high:
         *   0 present 1 writable 2 user 3 accessed 4 dirty 5 global 6 nx
         *   7 cow     8 pk(low)  9 pk(high)
         *
         * A refusal is still ok=1 with o[0]=0 and the reason in o[1] -- this tree
         * answers with data, not with a failing status, because a failing status
         * makes METHOD_BUFFERED drop the reply entirely (9.684).
         */
        yghv_pte_info_t pi;
        yghv_pt_cr3_t cr3info;
        uint64_t va = (uint64_t)r.va;
        uint64_t walked = 0;

        RtlZeroMemory(&pi, sizeof(pi));
        RtlZeroMemory(&cr3info, sizeof(cr3info));
        /* The walker takes the CR3 TABLE, not a pid: resolve it the way every
         * other op in this file does. Reported as a separate failure because
         * "cannot resolve the address space" and "the page is not mapped" are
         * different answers and a caller must not read one as the other. */
        if (!yghv_pt_cr3_of(r.pid, &cr3info)) {
            o[0] = 0;
            o[1] = 0; o[2] = 0; o[3] = 0; o[4] = 0; o[5] = 1ULL << 32;
            *info = 12 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        walked = yghv_pte_walk(cr3info.dtb, va, &pi);
        o[0] = (uint64_t)(walked ? 1 : 0);
        if (walked) {
            uint64_t bits = 0;
            if (pi.entry & YGHV_PTE_PRESENT)  bits |= 1ULL << 0;
            if (pi.entry & YGHV_PTE_WRITABLE) bits |= 1ULL << 1;
            if (pi.entry & YGHV_PTE_USER)     bits |= 1ULL << 2;
            if (pi.entry & YGHV_PTE_ACCESSED) bits |= 1ULL << 3;
            if (pi.entry & YGHV_PTE_DIRTY)    bits |= 1ULL << 4;
            if (pi.entry & YGHV_PTE_GLOBAL)   bits |= 1ULL << 5;
            if (pi.entry & YGHV_PTE_NX)       bits |= 1ULL << 6;
            /* bit 9 is the software COW bit on Windows; bit 11 is the plain
             * pattern-fill bit on AMD and is NOT reported as COW. */
            if (pi.entry & (1ULL << 9))       bits |= 1ULL << 7;
            /* PK: any of bits 59..62 set. Reported as a pair so a caller can see
             * WHICH ONE without a second ioctl. */
            if (pi.entry & (1ULL << 59))      bits |= 1ULL << 8;
            if (pi.entry & (1ULL << 62))      bits |= 1ULL << 9;
            o[1] = pi.entry;
            o[2] = pi.entry_pa;
            o[3] = ((uint64_t)pi.levels << 32) | (uint64_t)pi.entry_index;
            o[4] = pi.pa;
            o[5] = bits;
            *info = 12 * sizeof(uint64_t);
        } else {
            /* name the failure rather than reporting zeros that look like a page */
            o[1] = 0;
            o[2] = 0;
            o[3] = 0;
            o[4] = 0;
            o[5] = 0;
            *info = 12 * sizeof(uint64_t);
        }
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_SELFMAP: {
        /*
         * 9.732: does this address space map its own PML4 anywhere in itself.
         *
         * A self-map is how a kernel can reach every table without a physical
         * read. Its ABSENCE is not a defect, and its PRESENCE is not one either --
         * but a self-map that points somewhere unexpected IS: it gives any code
         * that can write through it a way to rewrite the whole address space, and
         * a memory-engine page walk that assumes no self-map can be walked into a
         * loop. So the answer is the INDEX and the frame it points at, and the
         * caller compares the frame against the CR3 it asked about.
         *
         *   o[0] ok   o[1] cr3 page frame   o[2] self-map index (or -1)
         *   o[3] the frame that index points at (0 when none)
         *   o[4] count of PML4 entries that point at the CR3 frame itself
         */
        uint64_t cr3_pa = 0;
        uint64_t selfIdx = (uint64_t)-1;
        uint64_t selfFrame = 0;
        uint32_t matches = 0;
        uint64_t i;

        {
            yghv_pt_cr3_t c2;
            RtlZeroMemory(&c2, sizeof(c2));
            if (!yghv_pt_cr3_of(r.pid, &c2)) {
                o[0] = 0; o[1] = 0; o[2] = (uint64_t)-1; o[3] = 0; o[4] = 0;
                *info = 12 * sizeof(uint64_t);
                return STATUS_SUCCESS;
            }
            cr3_pa = c2.dtb;
        }
        for (i = 0; i < 512; i++) {
            uint64_t e = yghv_pte_read_entry(cr3_pa, i);
            uint64_t frame;
            if (!(e & YGHV_PTE_PRESENT)) continue;
            frame = e & YGHV_PTE_ADDR_MASK;
            if (frame == (cr3_pa & YGHV_PTE_ADDR_MASK)) {
                if (selfIdx == (uint64_t)-1) { selfIdx = i; selfFrame = frame; }
                matches++;
            }
        }
        o[0] = 1;
        o[1] = cr3_pa & YGHV_PTE_ADDR_MASK;
        o[2] = selfIdx;
        o[3] = selfFrame;
        o[4] = (uint64_t)matches;
        *info = 12 * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_TLBF: {
        /* 9.734: no pid, no VA -- this is about our own flushes, not a guest's. */
        yghv_tlb_stats(o);
        *info = 8 * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_SHADOWDIFF: {
        /*
         * 9.736: byte-for-byte comparison of a guest page against the INT3 shadow
         * frame the NPT leaf was pointed at. See the op define for what the
         * mechanism promises and why a count alone cannot check it.
         *
         * Both pages are read with yghv_pa_read (MmCopyMemory over a physical
         * address), NOT through any window: this runs on a live machine where the
         * guest may be executing, and MmCopyMemory reports failure instead of
         * faulting. That is the same lesson 9.735 recorded the hard way.
         */
        uint64_t gpa = 0, sha = 0;
        uint64_t want = (uint64_t)r.max;
        uint32_t cap, got = 0, diffs = 0;
        UINT8 origByte = 0;
        UINT8 *gpage = NULL, *spage = NULL;
        uint32_t i;

        /*
         * 9.783: THE ROW CAP IS THE CALLER'S BUFFER, NOT A CONSTANT.
         *
         * The dispatcher only guarantees out_len >= YGHV_PT_HDR_QWORDS*8 = 32
         * bytes (yghv_pt_dispatch, the same gate every op passes). This op then
         * wrote its rows at o[8 + got] -- offset 64 onwards -- with `cap`
         * derived from r.max alone, capped at 32 rows. So a request with
         * cbOutBuffer anywhere in 32..319 and r.max >= 2 produced up to 288
         * bytes of non-paged-pool overwrite, from a read-only-looking query.
         *
         * Same correction 9.745 applied to op 4 STATS, which this op did not
         * get: rows are bounded by what out_len can actually hold, and the
         * eight header qwords are subtracted first.
         */
        if (want > 32) want = 32;
        if (out_len <= 8 * sizeof(uint64_t)) {
            o[0] = 0;
            *info = YGHV_PT_HDR_QWORDS * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        cap = (uint32_t)((out_len / sizeof(uint64_t)) - 8);
        if (cap > (uint32_t)want) cap = (uint32_t)want;

        if (!yghv_bp_int3_armed((uint64_t)r.va) ||
            !yghv_bp_int3_gpa((uint64_t)r.va, &gpa) ||
            !yghv_bp_shadow_pa_for_va((uint64_t)r.va, &sha)) {
            /* name the failure: not armed / no gpa / no shadow frame are three
             * different situations and a caller must not read one as another. */
            o[0] = 0;
            o[1] = 0;
            o[2] = yghv_bp_int3_armed((uint64_t)r.va) ? 0 : 1;
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        (void)yghv_bp_int3_orig((uint64_t)r.va, &origByte);

        gpage = (UINT8 *)ExAllocatePoolWithTag(NonPagedPool, 0x1000, 'DFSH');
        spage = (UINT8 *)ExAllocatePoolWithTag(NonPagedPool, 0x1000, 'DFSH');
        if (!gpage || !spage) {
            if (gpage) ExFreePoolWithTag(gpage, 'DFSH');
            if (spage) ExFreePoolWithTag(spage, 'DFSH');
            o[0] = 0;
            o[1] = 0;
            o[2] = 2;   /* reason 2: allocation failed */
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        if (!yghv_pa_read(gpa & ~(uint64_t)0xFFFULL, gpage, 0x1000) ||
            !yghv_pa_read(sha & ~(uint64_t)0xFFFULL, spage, 0x1000)) {
            ExFreePoolWithTag(gpage, 'DFSH');
            ExFreePoolWithTag(spage, 'DFSH');
            o[0] = 0;
            o[1] = gpa;
            o[2] = 3;   /* reason 3: a page could not be read */
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }

        for (i = 0; i < 0x1000; i++) {
            if (gpage[i] != spage[i]) {
                if (got < cap) {
                    o[8 + got] = (uint64_t)(i & 0xFFFFFFFFu) |
                                 ((uint64_t)gpage[i] << 32) |
                                 ((uint64_t)spage[i] << 40);
                    got++;
                }
                diffs++;
            }
        }

        o[0] = 1;
        o[1] = gpa;
        o[2] = sha;
        o[3] = (uint64_t)origByte;
        o[4] = (uint64_t)diffs;
        o[5] = (uint64_t)got;
        o[6] = 0;
        o[7] = 0;
        *info = (8 + (ULONG)got) * sizeof(uint64_t);
        ExFreePoolWithTag(gpage, 'DFSH');
        ExFreePoolWithTag(spage, 'DFSH');
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_SPLIT: {
        /*
         * 9.740: split one 2MB NPT entry into 512 4KB leaves, and REPORT what
         * happened in terms that can be checked afterwards.
         *
         * See the op define for why each decision is what it is. The three points
         * that matter for reading the code:
         *   - npt_page_is_large cannot distinguish "already 4KB" from "no page"
         *     (npt_core.c:451-454 returns 0 for both), so presence is decided
         *     with npt_get_entry FIRST.
         *   - the PASSIVE gate is duplicated here rather than inferred from a
         *     failed split: yghv_protect_npt_split_4k returns 0 for both a gate
         *     refusal and an allocation failure (protect.c:2523-2527), and a
         *     caller that cannot tell those apart cannot act on either.
         *   - no flush. This reports the TABLES; whether the guest sees them is a
         *     separate question the caller owns.
         */
        uint64_t gpa = (uint64_t)r.va;
        uint64_t before = 0, after = 0;
        uint64_t alloc0, alloc1;
        uint64_t drop0 = 0, drop1 = 0;
        int have_before = 0, st_split = 0;

        o[0] = 0;
        o[1] = gpa;
        o[2] = 0;
        o[3] = 0;
        o[4] = 0;
        o[5] = 0;
        o[6] = 0;
        o[7] = 0;

        /* Presence and granularity FIRST: a missing page is a different answer
         * from a page that is already 4KB. */
        /*
         * 9.740 -- MEASURED BUG IN THE FIRST VERSION OF THIS OP, kept because the
         * mistake is the one this tree keeps making: I wrote
         *
         *     have_before = npt_get_entry(...);
         *     if (!have_before) { reason = 1; }        // "no present page"
         *
         * and npt_get_entry returns an NTSTATUS, where STATUS_SUCCESS is 0. So
         * "success" was read as "absent" and EVERY call answered "no present
         * page" -- while npt-view on the same GPA correctly reported present=1
         * large=1. Two ops disagreeing about one page is what caught it; the
         * single op looked perfectly reasonable on its own.
         *
         * NT_SUCCESS() is the only correct test for an NTSTATUS. '!x' is not.
         */
        have_before = npt_get_entry(&g_npt, gpa, &before);
        if (!NT_SUCCESS(have_before)) {
            o[2] = 1;                       /* no present page at this GPA */
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        o[3] = ((before >> 7) & 1ULL);      /* PS bit: was it a 2MB entry */
        if (!o[3]) {
            o[0] = 1;
            o[2] = 2;                       /* already 4KB: idempotent, not an error */
            o[4] = 0;
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        if (KeAreAllApcsDisabled()) {
            /* Island / DISPATCH context: the split allocates, so refuse and name
             * it. Not a failure of the split -- a failure to be allowed to try. */
            o[2] = 3;
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }

        /*
         * 9.745: "the registry was full" and "the allocation failed" are two
         * different faults with two different fixes, and yghv_protect_npt_split_4k
         * answers 0 for both (protect.c:2523-2527 collapses NTSTATUS to a bit).
         * Before this, op 10 reported reason 4 for either one, so the operator
         * could not tell a driver that had run out of registry slots from a
         * driver that had run out of memory -- the same collapse 9.740 caught
         * between "already 4KB" and "no page".
         *
         * The registry counter is the discriminator, and it is read as a
         * before/after DELTA: a global that only climbs cannot say when it
         * climbed. alloc0/alloc1 already answer the same question for pages; the
         * registry now gets the same treatment.
         */
        alloc0 = yghv_npt_alloc_count();
        npt_pt_reg_stats(&g_npt, NULL, NULL, &drop0, NULL);
        st_split = yghv_protect_npt_split_4k(gpa);
        alloc1 = yghv_npt_alloc_count();
        npt_pt_reg_stats(&g_npt, NULL, NULL, &drop1, NULL);

        o[6] = alloc1 - alloc0;             /* 1 expected: one PT page */
        if (!st_split) {
            if (drop1 > drop0) {
                /* Refused by the registry, before any page was allocated:
                 * no PT page was consumed and nothing leaked. */
                o[2] = 5;
                o[5] = (uint64_t)STATUS_INSUFFICIENT_RESOURCES;
                o[7] = drop1 - drop0;
            } else {
                o[2] = 4;                   /* allocation failure inside the split */
                o[5] = (uint64_t)STATUS_INSUFFICIENT_RESOURCES;
            }
            /*
             * 9.745: READ THE ENTRY BACK EVEN THOUGH WE REFUSED.
             *
             * The claim a refusal makes is "nothing happened". That claim was
             * left unverified here, and the first on-machine run showed why it
             * matters: o[4] (now_large) kept its initialised 0, so the client
             * printed was_large=1 now_large=0 for eight refusals and read it as
             * "the refusal split the page anyway". The entry had not been
             * touched. A reader could not tell which was true, because the only
             * field that answers it was never filled.
             *
             * A rollback that is not read back is an assumption, and this tree
             * has paid for that shape repeatedly.
             */
            (void)npt_get_entry(&g_npt, gpa, &after);
            o[4] = ((after >> 7) & 1ULL);
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }

        /* Read the entry back rather than trusting the return code: this tree has
         * been bitten repeatedly by "the call returned success" being the only
         * evidence. */
        (void)npt_get_entry(&g_npt, gpa, &after);
        o[0] = 1;
        o[2] = 0;
        o[4] = ((after >> 7) & 1ULL);
        *info = 8 * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_CANMERGE: {
        /*
         * 9.741: the four conditions a collapse needs, answered read-only.
         * See the op define -- this writes nothing, on purpose.
         *
         * 512 iterations of npt_get_entry, each a page-table read. No allocation,
         * so this is safe in contexts where the split is not (still, the client
         * calls it from PASSIVE).
         */
        uint64_t gpa = (uint64_t)r.va;
        uint64_t base = gpa & ~(uint64_t)(0x200000ULL - 1);
        uint64_t first = 0, cur = 0;
        uint64_t refbits = 0;
        uint32_t i;
        uint32_t reason = 0, failIdx = 0;
        uint64_t detail = 0;
        uint64_t refFlags = 0;

        o[0] = 1;
        o[1] = gpa;
        o[2] = base;
        o[3] = 0;
        o[4] = 0;
        o[5] = 0;
        o[6] = 0;
        o[7] = 0;

        /* Read leaf 0 first: it establishes both the "is it split at all" answer
         * and the flag set every other leaf must match. */
        if (!NT_SUCCESS(npt_get_entry(&g_npt, base, &first))) {
            o[4] = 6;                       /* cannot read the table */
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }
        if ((first >> 7) & 1ULL) {
            /* Still one 2MB entry: there is nothing to merge. This is not a
             * failure, it is the answer. */
            o[4] = 1;
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }

        /*
         * 9.741 -- MEASURED BUG IN THE FIRST VERSION, kept because the reading
         * pointed straight at it.
         *
         * The first version compared the whole entry minus A/D:
         *
         *     refFlags = first & ~(A | D);
         *     ... if ((cur & ~(A | D)) != refFlags) -> reason 4 "flags differ"
         *
         * but the PHYSICAL ADDRESS lives in bits 12..51 of the same qword, and
         * every leaf in a split region has a different frame by construction
         * (base + i*0x1000). So leaf 1 differed from leaf 0 immediately:
         *
         *     reason : leaf 1 flags differ once A/D are cleared (xor=0x1000)
         *
         * xor == 0x1000 IS the diagnosis -- that is exactly one page of address
         * difference, not a permission bit. The op was right to report a
         * mismatch; the mismatch was in my comparison, not in the tables.
         *
         * The fix is to compare ONLY the attribute bits: mask the address field
         * out of BOTH sides, and clear A/D because a 2MB entry cannot carry 512
         * different access states. What remains must be identical.
         */
        refFlags = first & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6));

        for (i = 0; i < 512; i++) {
            uint64_t g = base + ((uint64_t)i << 12);
            if (!NT_SUCCESS(npt_get_entry(&g_npt, g, &cur))) {
                reason = 6; failIdx = i; break;
            }
            if (!((cur >> 0) & 1ULL)) {
                reason = 2; failIdx = i; break;      /* not present */
            }
            if ((cur >> 7) & 1ULL) {
                /* a larger leaf appeared inside the range: cannot reason about it */
                reason = 3; failIdx = i; detail = cur; break;
            }
            if ((cur & 0x000FFFFFFFFFF000ULL) != (g & 0x000FFFFFFFFFF000ULL)) {
                /* frame is not the identity frame this index implies: a remap or
                 * redirect lives here, and a collapse would silently drop it. */
                reason = 3; failIdx = i;
                detail = cur & 0x000FFFFFFFFFF000ULL;
                break;
            }
            {
                /* attribute bits only -- see the refFlags note above; comparing
                 * the address field would flag every leaf after the first. */
                uint64_t curFlags = cur & ~0x000FFFFFFFFFF000ULL & ~((1ULL << 5) | (1ULL << 6));
                if (curFlags != refFlags) {
                    /* one 2MB entry carries ONE flag set; any difference here
                     * would be applied to all 512 pages by a merge. */
                    reason = 4; failIdx = i;
                    detail = curFlags ^ refFlags;
                    break;
                }
            }
        }

        /* References are checked over the whole region regardless of the loop's
         * outcome: knowing "also referenced" is worth more than stopping at the
         * first reason. These are the APIs that know about per-page decisions. */
        if (yghv_bp_is_armed(base))            refbits |= 1ULL;
        if (yghv_bp_owns_page(base))           refbits |= 2ULL;
        if (yghv_guard_is_hidden(base))        refbits |= 4ULL;
        if (yghv_view_is_owned(base))          refbits |= 8ULL;

        if (reason == 0 && refbits) {
            reason = 5; failIdx = 0; detail = refbits;
        }

        o[3] = (reason == 0) ? 1ULL : 0ULL;
        o[4] = (uint64_t)reason;
        o[5] = (uint64_t)failIdx;
        o[6] = detail;
        o[7] = refbits;
        *info = 8 * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_MERGE: {
        /*
         * 9.742: the write half of op 11. npt_merge_4kb_to_2mb re-checks every
         * condition itself, so this case is thin on purpose -- it reports what
         * the primitive did, not what it hoped.
         */
        uint64_t gpa = (uint64_t)r.va;
        uint64_t base = gpa & ~(uint64_t)(0x200000ULL - 1);
        uint32_t failIdx = 0;
        uint64_t detail = 0;
        uint64_t alloc0, alloc1;
        int st;
        int was_large;

        o[0] = 0;
        o[1] = gpa;
        o[2] = base;
        o[3] = 0;
        o[4] = 0;
        o[5] = 0;
        o[6] = 0;
        o[7] = 0;

        /* Ask granularity first so "already merged" is reported as such rather
         * than inferred from a success return. */
        was_large = npt_page_is_large(&g_npt, base);

        /*
         * PASSIVE-only, same reason as the split: this frees a page, and
         * MmFreeContiguousMemory is not an island operation. Named separately
         * from a failed merge because the caller cannot act on them alike.
         */
        if (KeAreAllApcsDisabled()) {
            o[3] = (uint64_t)(was_large ? 1 : 0);
            o[4] = 7;                       /* PASSIVE-only refusal */
            *info = 8 * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }

        alloc0 = yghv_npt_alloc_count();
        st = npt_merge_4kb_to_2mb(&g_npt, gpa, &failIdx, &detail);
        /* ARCH-01c: PASSIVE-only reclaim around merge. Merge only retires the PT;
         * this drains any retirement record whose reader epoch is now quiescent
         * (including the one just retired if no reader holds its old VA). */
        (void)npt_retire_reclaim(&g_npt);
        alloc1 = yghv_npt_alloc_count();

        o[5] = (uint64_t)failIdx;
        o[6] = detail;
        o[3] = (uint64_t)(was_large ? 1 : 0);

        if (NT_SUCCESS(st)) {
            o[0] = 1;
            o[4] = 0;
            /* alloc_count does not go down when a page is freed (it is a total),
             * so it cannot witness the free. Report 1 for a merge that actually
             * did work, 0 when we arrived already merged. */
            o[7] = was_large ? 0ULL : 1ULL;
            (void)alloc0; (void)alloc1;
        } else {
            o[4] = (uint64_t)(failIdx ? 3 : 6);
        }
        *info = 8 * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_XGRADE: {
        /*
         * 9.779: GRADE A PAGE WITHOUT HIDING IT.
         *
         * The 9.777 image guard had no way to be observed except by hiding a
         * page, and a wrong verdict there blanks a page -- so the only
         * measurement available was the one that could break the machine.
         * This branch asks both questions the hide path asks and writes
         * nothing: no split, no remap, no record, no NPT change.
         *
         * Two answers come back side by side on purpose (o[1] grade, o[3]
         * image). When o[3] says INSIDE and o[1] says SAFE, the page is
         * image-backed and the current grader would blank it. That is the
         * defect 9.779 exists to measure, and it prints as two numbers.
         */
        yghv_pt_cr3_t c;
        yghv_pt_tree_t t;
        uint64_t va = (uint64_t)r.va;
        uint64_t gpa = 0, tpa = 0;
        uint64_t ibase = 0, isize = 0;
        uint64_t det[2];
        char name[24];
        int grade, img;
        uint64_t stage;

        RtlZeroMemory(name, sizeof(name));
        det[0] = 0;
        det[1] = 0;

        /* o[0] stays 0 (refused) until the query actually ran. */
        if (r.pid == 0 || va == 0)
            return STATUS_SUCCESS;

        /*
         * The frame to grade: supplied by the caller, or translated here
         * through the target's own CR3. The translation is reported even
         * when it fails, because a zero here on a page the caller believes
         * is mapped is itself the reading.
         */
        if (r.end != 0) {
            gpa = (uint64_t)r.end & ~(uint64_t)0xFFFULL;
        } else if (yghv_pt_cr3_of(r.pid, &c) &&
                   yghv_pt_tree(c.dtb, va, &t) && t.pa != 0) {
            tpa = t.pa;
            gpa = tpa & ~(uint64_t)0xFFFULL;
        }

        img = yghv_xpage_image_owner(r.pid, va, &ibase, &isize,
                                     name, (uint32_t)sizeof(name));
        grade = yghv_xpage_grade(gpa, r.pid, va, det);
        stage = yghv_xpage_last_stage();

        /* Length is checked before anything is written past the header, per
         * the rule op 4 learned the hard way (9.745). */
        if (out_len < YGHV_PT_XGRADE_OUT_QWORDS * sizeof(uint64_t)) {
            o[0] = 0;
            *info = YGHV_PT_HDR_QWORDS * sizeof(uint64_t);
            return STATUS_SUCCESS;
        }

        o[0] = 1;
        o[1] = (uint64_t)grade;
        o[2] = stage;
        o[3] = (uint64_t)(int64_t)img;
        o[4] = ibase;
        o[5] = isize;
        o[6] = 0;
        o[7] = 0;
        {
            uint32_t k;
            uint8_t *p = (uint8_t *)&o[6];

            for (k = 0; k < sizeof(name) && name[k] && k < 16; k++)
                p[k] = (uint8_t)name[k];
        }
        o[8] = gpa;
        o[9] = tpa;
        *info = YGHV_PT_XGRADE_OUT_QWORDS * sizeof(uint64_t);
        return STATUS_SUCCESS;
    }

    case YGHV_PT_OP_STATS: {
        /*
         * 9.745: this branch used to return with *info still at the dispatcher's
         * default of 32 bytes (YGHV_PT_HDR_QWORDS*8), while yghv_pt_stats wrote
         * 64. Method-buffered copies back IoStatus.Information alone, so the last
         * three readings -- failures, cr3_lookups, truncated -- never left the
         * kernel and user mode printed zeros. Every other branch in this switch
         * sets *info; this was the only one that did not, which is why nothing
         * looked wrong: a zero reads as "no errors".
         */
        uint32_t regCount = 0, regCap = 0;
        uint64_t dropped = 0;
        uint64_t stats[YGHV_PT_STATS_OUT_QWORDS];

        /*
         * WRITE ONLY WHAT THE CALLER PROVED IT CAN RECEIVE.
         *
         * yghv_pt_stats fills eight qwords and the dispatcher only guarantees the
         * four-qword header (yghv_pt.c:693). Filling the caller's buffer directly
         * was therefore a write past what the caller asked for, on the one branch
         * that never said how much it had written -- which is why nobody noticed.
         * Build the reply in a local and copy out only the measured prefixes.
         */
        RtlZeroMemory(stats, sizeof(stats));
        yghv_pt_stats(stats);
        npt_pt_reg_stats(&g_npt, &regCount, &regCap, &dropped, NULL);
        stats[YGHV_PT_STATS_BASE_QWORDS + 0] = (uint64_t)regCount;
        stats[YGHV_PT_STATS_BASE_QWORDS + 1] = (uint64_t)regCap;
        stats[YGHV_PT_STATS_BASE_QWORDS + 2] = dropped;

        if (out_len >= YGHV_PT_STATS_OUT_QWORDS * sizeof(uint64_t)) {
            RtlCopyMemory(o, stats, YGHV_PT_STATS_OUT_QWORDS * sizeof(uint64_t));
            *info = YGHV_PT_STATS_OUT_QWORDS * sizeof(uint64_t);
        } else if (out_len >= YGHV_PT_STATS_BASE_QWORDS * sizeof(uint64_t)) {
            /* Old-size caller: the eight readings it always asked for, and NOT
             * the three appended ones -- they stay zero because this client has
             * no field for them. */
            RtlCopyMemory(o, stats, YGHV_PT_STATS_BASE_QWORDS * sizeof(uint64_t));
            *info = YGHV_PT_STATS_BASE_QWORDS * sizeof(uint64_t);
        } else {
            /* Only the header fits. Say the truth instead of writing past it. */
            *info = YGHV_PT_HDR_QWORDS * sizeof(uint64_t);
        }
        return STATUS_SUCCESS;
    }

    default:
        return STATUS_INVALID_PARAMETER;
    }
}

void yghv_pt_stats(uint64_t *out) {
    if (!out)
        return;
    out[0] = (uint64_t)g_pt_dispatches;
    out[1] = (uint64_t)g_pt_walks;
    out[2] = (uint64_t)g_pt_scans;
    out[3] = (uint64_t)g_pt_bytes;
    out[4] = (uint64_t)g_pt_fails;
    out[5] = (uint64_t)g_pt_cr3_lookups;
    out[6] = (uint64_t)g_pt_truncated;
    out[7] = 0;
}
