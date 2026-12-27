/*
 * mem_island.c - Phase 6 + M4 ARCH-02a: island-context physical access via the
 * direct map. See common/mem_island.h for the contract.
 *
 * PASSIVE init discovers the direct-map base from two known (VA,PA) pairs and
 * validates it against the host RAM ranges published by the memory manager.
 * The island path only does bounded range checks + plain volatile loads; it
 * never calls MmGetPhysicalAddress/MmGetVirtualForPhysical, locks, waits or
 * allocates.
 */

#include "mem_island.h"
#include "mem_pa.h"

#define YGHV_DIRECTMAP_MIN   0xFFFF800000000000ULL
#define YGHV_DIRECTMAP_MAX   0xFFFFFFFFFFFFFFFFULL
#define YGHV_PT_ADDR_MASK    0x000FFFFFFFFFF000ULL
#define YGHV_U64_MAX         (~(uint64_t)0)

static yghv_ctx_dm_cache_t g_ctx_dm;

static volatile LONG64 g_island_reads;
static volatile LONG64 g_island_writes;
static volatile LONG64 g_island_refusals;
static volatile LONG64 g_island_probes;
static volatile LONG64 g_ctx_reads;
static volatile LONG64 g_ctx_refusals;
static volatile LONG64 g_ctx_walk_failures;
static volatile LONG64 g_ctx_init_failures;
static volatile LONG64 g_ctx_init_fail_stage; /* t39: 1..N failure checkpoint */

/*
 * t70 (ARCH-02a review N1): one-shot init gate. IDLE -> ARMED only for the
 * first caller; ARMED -> PUBLISHED on success or ARMED -> FAILED on any
 * fail-closed exit. Terminal states never return to IDLE, so a re-entrant
 * call (runtime legacy control IOCTL self-test) can never reset valid or
 * rebuild the cache fields while a VMEXIT reader may be using them. The
 * gate is plain loader-zeroed BSS: each image load gets exactly one shot.
 */
#define YGHV_CTX_INIT_IDLE      0
#define YGHV_CTX_INIT_ARMED     1
#define YGHV_CTX_INIT_PUBLISHED 2
#define YGHV_CTX_INIT_FAILED    3
static volatile LONG64 g_ctx_dm_init_state;
static volatile LONG64 g_ctx_init_reentries; /* non-first calls refused, cache untouched */

int yghv_ctx_dm_ready(void) {
    return (InterlockedCompareExchange64(&g_ctx_dm.valid, 0, 0) == 1 &&
            InterlockedCompareExchange64((volatile LONG64 *)&g_ctx_dm.base, 0, 0) != 0) ? 1 : 0;
}

int yghv_island_ready(void) {
    return yghv_ctx_dm_ready();
}

uint64_t yghv_island_base(void) {
    if (!yghv_ctx_dm_ready())
        return 0;
    return (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&g_ctx_dm.base, 0, 0);
}

/* PASSIVE-only direct-map base + host RAM-range publisher. */
int yghv_ctx_dm_init(uint64_t probe_va_a, uint64_t probe_pa_a,
                     uint64_t probe_va_b, uint64_t probe_pa_b) {
    PPHYSICAL_MEMORY_RANGE pmr = NULL;
    yghv_ctx_phys_range_t tmp[YGHV_CTX_MAX_RAM_RANGES];
    uint32_t n = 0, i, j;
    ULONG k;
    uint64_t base_a, base_b, base, max_phys = 0;
    uint64_t pa_a_page, pa_b_page;
    int overflow = 0, found_a = 0, found_b = 0, full_list = 1;
    LONG64 prior;

    /*
     * t70/N1 one-shot gate: only the first caller may reset and rebuild the
     * cache. Any later or concurrent caller returns the final state without
     * touching valid/base/max_phys/nranges/ranges: 1 only if the first call
     * already published a ready cache (idempotent success), otherwise 0
     * (fail-closed while ARMED or after FAILED).
     */
    prior = InterlockedCompareExchange64(&g_ctx_dm_init_state,
                                         YGHV_CTX_INIT_ARMED, YGHV_CTX_INIT_IDLE);
    if (prior != YGHV_CTX_INIT_IDLE) {
        InterlockedIncrement64(&g_ctx_init_reentries);
        if (prior == YGHV_CTX_INIT_PUBLISHED && yghv_ctx_dm_ready())
            return 1;
        return 0;
    }

    /* Reset valid first so no island reader can observe partially updated fields. */
    InterlockedExchange64(&g_ctx_dm.valid, 0);
    InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.base, 0);
    InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.max_phys, 0);
    g_ctx_dm.nranges = 0;
    for (i = 0; i < YGHV_CTX_MAX_RAM_RANGES; i++) {
        g_ctx_dm.ranges[i].lo = 0;
        g_ctx_dm.ranges[i].hi = 0;
    }
    InterlockedIncrement64(&g_ctx_dm.generation);
    InterlockedExchange64(&g_island_probes, 2);
    InterlockedExchange64(&g_ctx_init_fail_stage, 0);

    if (!probe_va_a || !probe_va_b || !probe_pa_a || !probe_pa_b)
        { InterlockedExchange64(&g_ctx_init_fail_stage, 1); goto failed; }

    base_a = (probe_va_a & ~(uint64_t)0xFFFULL) - (probe_pa_a & ~(uint64_t)0xFFFULL);
    base_b = (probe_va_b & ~(uint64_t)0xFFFULL) - (probe_pa_b & ~(uint64_t)0xFFFULL);
    if (base_a != base_b) { InterlockedExchange64(&g_ctx_init_fail_stage, 2); goto failed; }
    base = base_a;
    if ((base & 0xFFFULL) != 0) { InterlockedExchange64(&g_ctx_init_fail_stage, 3); goto failed; }
    if (base < YGHV_DIRECTMAP_MIN) { InterlockedExchange64(&g_ctx_init_fail_stage, 4); goto failed; }
    pa_a_page = probe_pa_a & ~(uint64_t)0xFFFULL;
    pa_b_page = probe_pa_b & ~(uint64_t)0xFFFULL;
    if (pa_a_page > YGHV_U64_MAX - base) { InterlockedExchange64(&g_ctx_init_fail_stage, 5); goto failed; }
    if (pa_b_page > YGHV_U64_MAX - base) { InterlockedExchange64(&g_ctx_init_fail_stage, 6); goto failed; }
    if ((probe_va_a & ~(uint64_t)0xFFFULL) != base + pa_a_page)
        { InterlockedExchange64(&g_ctx_init_fail_stage, 7); goto failed; }
    if ((probe_va_b & ~(uint64_t)0xFFFULL) != base + pa_b_page)
        { InterlockedExchange64(&g_ctx_init_fail_stage, 8); goto failed; }

    pmr = MmGetPhysicalMemoryRanges();
    if (!pmr) { InterlockedExchange64(&g_ctx_init_fail_stage, 9); goto failed; }

    for (k = 0; k < YGHV_CTX_MAX_RAM_RANGES; k++) {
        uint64_t lo, bytes;
        if (pmr[k].NumberOfBytes.QuadPart == 0) {
            full_list = 0;
            break;
        }
        if (pmr[k].BaseAddress.QuadPart < 0 || pmr[k].NumberOfBytes.QuadPart <= 0) {
            InterlockedExchange64(&g_ctx_init_fail_stage, 10);
            overflow = 1;
            break;
        }
        lo = (uint64_t)pmr[k].BaseAddress.QuadPart;
        bytes = (uint64_t)pmr[k].NumberOfBytes.QuadPart;
        if (bytes == 0 || bytes > YGHV_U64_MAX - lo) {
            InterlockedExchange64(&g_ctx_init_fail_stage, 11);
            overflow = 1;
            break;
        }
        tmp[n].lo = lo;
        tmp[n].hi = lo + bytes;
        n++;
    }
    if (overflow || n == 0) {
        if (n == 0) InterlockedExchange64(&g_ctx_init_fail_stage, 12);
        goto failed;
    }
    /* The entry at index MAX must still be the zero terminator; a non-zero one
     * means there are more than YGHV_CTX_MAX_RAM_RANGES ranges. */
    if (full_list && pmr[YGHV_CTX_MAX_RAM_RANGES].NumberOfBytes.QuadPart != 0) {
        InterlockedExchange64(&g_ctx_init_fail_stage, 13);
        goto failed;
    }

    /* insertion sort by lo; merge overlapping/adjacent ranges */
    for (i = 1; i < n; i++) {
        yghv_ctx_phys_range_t key = tmp[i];
        j = i;
        while (j > 0 && tmp[j - 1].lo > key.lo) {
            tmp[j] = tmp[j - 1];
            j--;
        }
        tmp[j] = key;
    }
    {
        uint32_t m = 0;
        for (i = 0; i < n; i++) {
            if (m == 0 || tmp[i].lo > tmp[m - 1].hi) {
                if (m >= YGHV_CTX_MAX_RAM_RANGES) { InterlockedExchange64(&g_ctx_init_fail_stage, 14); goto failed; }
                tmp[m++] = tmp[i];
            } else if (tmp[i].hi > tmp[m - 1].hi) {
                tmp[m - 1].hi = tmp[i].hi;
            }
        }
        n = m;
    }
    if (n == 0 || n > YGHV_CTX_MAX_RAM_RANGES) { InterlockedExchange64(&g_ctx_init_fail_stage, 15); goto failed; }

    for (i = 0; i < n; i++) {
        if (tmp[i].lo <= pa_a_page && pa_a_page + 0x1000ULL <= tmp[i].hi)
            found_a = 1;
        if (tmp[i].lo <= pa_b_page && pa_b_page + 0x1000ULL <= tmp[i].hi)
            found_b = 1;
        if (tmp[i].hi > max_phys)
            max_phys = tmp[i].hi;
        if (tmp[i].hi > YGHV_U64_MAX - base)
            { InterlockedExchange64(&g_ctx_init_fail_stage, 16); goto failed; } /* direct-map addition would wrap */
    }
    if (!found_a || !found_b || max_phys == 0) { InterlockedExchange64(&g_ctx_init_fail_stage, 17); goto failed; }
    if (max_phys > YGHV_U64_MAX - base) { InterlockedExchange64(&g_ctx_init_fail_stage, 18); goto failed; }

    /* Publish all fields, then valid=1 as the release marker. */
    InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.base, (LONG64)base);
    InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.max_phys, (LONG64)max_phys);
    g_ctx_dm.nranges = n;
    for (i = 0; i < n; i++) {
        g_ctx_dm.ranges[i].lo = tmp[i].lo;
        g_ctx_dm.ranges[i].hi = tmp[i].hi;
    }
    ExFreePool(pmr);
    InterlockedExchange64(&g_ctx_dm.valid, 1);
    InterlockedExchange64(&g_ctx_dm_init_state, YGHV_CTX_INIT_PUBLISHED);
    return 1;

failed:
    if (pmr)
        ExFreePool(pmr);
    InterlockedExchange64(&g_ctx_dm.valid, 0);
    g_ctx_dm.nranges = 0;
    InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.base, 0);
    InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.max_phys, 0);
    /* Publish the terminal FAILED state only after the fail-closed cleanup. */
    InterlockedExchange64(&g_ctx_dm_init_state, YGHV_CTX_INIT_FAILED);
    InterlockedIncrement64(&g_ctx_init_failures);
    return 0;
}

int yghv_island_init(uint64_t probe_va_a, uint64_t probe_pa_a,
                     uint64_t probe_va_b, uint64_t probe_pa_b) {
    return yghv_ctx_dm_init(probe_va_a, probe_pa_a, probe_va_b, probe_pa_b);
}

/*
 * Bounded direct-map address check. Also reached from the legacy host-side
 * write wrapper; callable at DISPATCH/GIF=0. Besides arithmetic/RAM-range
 * checks it asks MmIsAddressValid() (<= DISPATCH, PTE inspection, no lock)
 * for the first and last direct-map bytes: RAM-range membership does NOT
 * prove the frame is direct-mapped (t35). Never calls MmGet*.
 */
static int yghv_ctx_phys_check(uint64_t pa, SIZE_T len, uint32_t align,
                               int allow_cross_page, uint8_t **out_va) {
    uint64_t base, end, last, va, va_last;
    uint32_t i, n;
    int in_ram = 0;

    if (!out_va) return 0;
    if (InterlockedCompareExchange64(&g_ctx_dm.valid, 0, 0) != 1) return 0;
    base = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&g_ctx_dm.base, 0, 0);
    if (!base || base < YGHV_DIRECTMAP_MIN) return 0;
    if (len == 0 || len > YGHV_CTX_MAX_READ) return 0;
    if (pa == 0) return 0;
    if (align > 1) {
        if ((align & (align - 1)) != 0) return 0;
        if ((pa & ((uint64_t)align - 1)) != 0) return 0;
    }
    if ((uint64_t)len > YGHV_U64_MAX - pa) return 0;
    end = pa + (uint64_t)len;
    if (end <= pa) return 0;
    {
        uint64_t max_phys = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&g_ctx_dm.max_phys, 0, 0);
        if (max_phys == 0 || end > max_phys) return 0;
    }
    if (!allow_cross_page) {
        if ((uint64_t)(pa & 0xFFFULL) + (uint64_t)len > 0x1000ULL) return 0;
    }
    n = g_ctx_dm.nranges;
    if (n == 0 || n > YGHV_CTX_MAX_RAM_RANGES) return 0;
    for (i = 0; i < n; i++) {
        uint64_t lo = g_ctx_dm.ranges[i].lo;
        uint64_t hi = g_ctx_dm.ranges[i].hi;
        if (lo <= pa && end <= hi) {
            in_ram = 1;
            break;
        }
    }
    if (!in_ram) return 0;
    if (base > YGHV_U64_MAX - pa) return 0;
    va = base + pa;
    if (va < YGHV_DIRECTMAP_MIN || va < base) return 0;
    if ((uint64_t)len > YGHV_U64_MAX - va) return 0;
    last = va + (uint64_t)len - 1ULL;
    if (last < va || last < YGHV_DIRECTMAP_MIN) return 0;
    /*
     * ARCH-02a crash fix (t35): the direct map does NOT cover every frame in
     * MmGetPhysicalMemoryRanges. The 9.321 field record in mem_pa.c shows a
     * base+PA load faulting 0x50 on a high frame; RAM-range membership alone
     * therefore cannot prove the direct-map VA is mapped. Ask the paging
     * structures about both the first and the last byte before any load.
     * MmIsAddressValid is _IRQL_requires_max_(DISPATCH_LEVEL): this is pure
     * PTE inspection, no lock/wait/allocation, callable at DISPATCH/GIF=0.
     * It is a check, not a pin: an unmapped frame is refused (fail-closed).
     */
    if (!MmIsAddressValid((PVOID)(ULONG_PTR)va)) return 0;
    if (!MmIsAddressValid((PVOID)(ULONG_PTR)last)) return 0;
    *out_va = (uint8_t *)(ULONG_PTR)va;
    return 1;
}

int yghv_ctx_phys_read(uint64_t pa, void *dst, SIZE_T len, uint32_t align,
                       int allow_cross_page) {
    uint8_t *src = NULL;
    volatile const uint8_t *s;
    volatile uint8_t *d;
    SIZE_T i;

    if (!dst || !yghv_ctx_phys_check(pa, len, align, allow_cross_page, &src)) {
        InterlockedIncrement64(&g_ctx_refusals);
        return 0;
    }
    s = (volatile const uint8_t *)src;
    d = (volatile uint8_t *)dst;
    for (i = 0; i < len; i++)
        d[i] = s[i];
    InterlockedIncrement64(&g_ctx_reads);
    return 1;
}

/* Bounded guest page-table walk: only 8-byte aligned reads of PT entries. */
int yghv_ctx_guest_va_to_pa(uint64_t cr3, uint64_t va, uint64_t *out_gpa) {
    uint64_t pml4_pa, e, next, gpa = 0;
    uint32_t i;
    int ok = 0;

    if (!out_gpa) {
        InterlockedIncrement64(&g_ctx_walk_failures);
        return 0;
    }
    pml4_pa = cr3 & YGHV_PT_ADDR_MASK;
    if (!pml4_pa) goto done;

    /* PML4E */
    i = (uint32_t)((va >> 39) & 0x1FFULL);
    if (!yghv_ctx_phys_read(pml4_pa + ((uint64_t)i << 3), &e, 8, 8, 0)) goto done;
    if (!(e & 1ULL)) goto done;
    next = e & YGHV_PT_ADDR_MASK;
    if (!next) goto done;

    /* PDPTE */
    i = (uint32_t)((va >> 30) & 0x1FFULL);
    if (!yghv_ctx_phys_read(next + ((uint64_t)i << 3), &e, 8, 8, 0)) goto done;
    if (!(e & 1ULL)) goto done;
    if (e & (1ULL << 7)) {
        gpa = (e & 0x000FFFFFC0000000ULL) | (va & 0x3FFFFFFFULL);
        goto check_gpa;
    }
    next = e & YGHV_PT_ADDR_MASK;
    if (!next) goto done;

    /* PDE */
    i = (uint32_t)((va >> 21) & 0x1FFULL);
    if (!yghv_ctx_phys_read(next + ((uint64_t)i << 3), &e, 8, 8, 0)) goto done;
    if (!(e & 1ULL)) goto done;
    if (e & (1ULL << 7)) {
        gpa = (e & 0x000FFFFFFFE00000ULL) | (va & 0x1FFFFFULL);
        goto check_gpa;
    }
    next = e & YGHV_PT_ADDR_MASK;
    if (!next) goto done;

    /* PTE */
    i = (uint32_t)((va >> 12) & 0x1FFULL);
    if (!yghv_ctx_phys_read(next + ((uint64_t)i << 3), &e, 8, 8, 0)) goto done;
    if (!(e & 1ULL)) goto done;
    gpa = (e & YGHV_PT_ADDR_MASK) | (va & 0xFFFULL);

check_gpa:
    {
        uint64_t gpa_end = gpa + 1ULL;
        uint32_t n, r;
        if (gpa_end <= gpa) goto done;
        if (InterlockedCompareExchange64(&g_ctx_dm.valid, 0, 0) != 1) goto done;
        n = g_ctx_dm.nranges;
        if (n == 0 || n > YGHV_CTX_MAX_RAM_RANGES) goto done;
        for (r = 0; r < n; r++) {
            if (g_ctx_dm.ranges[r].lo <= gpa && gpa_end <= g_ctx_dm.ranges[r].hi) {
                *out_gpa = gpa;
                ok = 1;
                break;
            }
        }
    }

done:
    if (!ok)
        InterlockedIncrement64(&g_ctx_walk_failures);
    return ok;
}

int yghv_ctx_read_guest_linear(uint64_t cr3, uint64_t va, void *dst,
                               uint32_t len, uint32_t *out_got) {
    uint64_t cur = va, gpa;
    uint32_t rem = len, done = 0, pages = 0;
    uint8_t *d = (uint8_t *)dst;

    if (out_got) *out_got = 0;
    if (!dst || !out_got || len == 0 || len > YGHV_CTX_MAX_READ) {
        InterlockedIncrement64(&g_ctx_walk_failures);
        return 0;
    }
    while (rem > 0) {
        uint32_t off, part;
        if (++pages > 2) goto failed;
        if (!yghv_ctx_guest_va_to_pa(cr3, cur, &gpa)) goto failed;
        off = (uint32_t)(gpa & 0xFFFULL);
        part = 0x1000u - off;
        if (part > rem) part = rem;
        if (part == 0) goto failed;
        if (!yghv_ctx_phys_read(gpa, d + done, part, 1, 0)) goto failed;
        done += part;
        rem -= part;
        if (rem) {
            if (cur > YGHV_U64_MAX - (uint64_t)part) goto failed;
            cur += (uint64_t)part;
        }
    }
    *out_got = done;
    return 1;
failed:
    InterlockedIncrement64(&g_ctx_walk_failures);
    return 0;
}

/* Legacy Phase-6 host read/write wrappers: same bounded RAM checks, chunked
 * into <=16-byte page-local pieces. Never called from an island path. */
int yghv_island_read(uint64_t pa, void *dst, SIZE_T len) {
    uint8_t *d = (uint8_t *)dst;
    SIZE_T done = 0;

    if (!dst || len == 0) {
        InterlockedIncrement64(&g_island_refusals);
        return 0;
    }
    while (done < len) {
        SIZE_T rem = len - done;
        uint32_t off;
        SIZE_T part;
        if (pa > YGHV_U64_MAX - (uint64_t)done) {
            InterlockedIncrement64(&g_island_refusals);
            return 0;
        }
        off = (uint32_t)((pa + (uint64_t)done) & 0xFFFULL);
        part = 0x1000u - off;
        if (part > YGHV_CTX_MAX_READ) part = YGHV_CTX_MAX_READ;
        if (part > rem) part = rem;
        if (!yghv_ctx_phys_read(pa + (uint64_t)done, d + done, part, 1, 0)) {
            InterlockedIncrement64(&g_island_refusals);
            return 0;
        }
        done += part;
    }
    InterlockedIncrement64(&g_island_reads);
    return 1;
}

int yghv_island_write(uint64_t pa, const void *src, SIZE_T len) {
    const uint8_t *s = (const uint8_t *)src;
    SIZE_T done = 0;

    if (!src || len == 0) {
        InterlockedIncrement64(&g_island_refusals);
        return 0;
    }
    while (done < len) {
        SIZE_T rem = len - done;
        uint32_t off;
        SIZE_T part;
        uint8_t *p;
        SIZE_T q;
        if (pa > YGHV_U64_MAX - (uint64_t)done) {
            InterlockedIncrement64(&g_island_refusals);
            return 0;
        }
        off = (uint32_t)((pa + (uint64_t)done) & 0xFFFULL);
        part = 0x1000u - off;
        if (part > YGHV_CTX_MAX_READ) part = YGHV_CTX_MAX_READ;
        if (part > rem) part = rem;
        if (!yghv_ctx_phys_check(pa + (uint64_t)done, part, 1, 0, &p)) {
            InterlockedIncrement64(&g_island_refusals);
            return 0;
        }
        for (q = 0; q < part; q++)
            p[q] = s[done + q];
        done += part;
    }
    InterlockedIncrement64(&g_island_writes);
    return 1;
}

void yghv_island_stats_get(yghv_island_stats_t *out) {
    if (!out)
        return;
    out->base     = yghv_island_base();
    out->reads    = (uint64_t)InterlockedCompareExchange64(&g_island_reads, 0, 0);
    out->writes   = (uint64_t)InterlockedCompareExchange64(&g_island_writes, 0, 0);
    out->refusals = (uint64_t)InterlockedCompareExchange64(&g_island_refusals, 0, 0) +
                    (uint64_t)InterlockedCompareExchange64(&g_ctx_refusals, 0, 0);
    out->probes   = (uint64_t)InterlockedCompareExchange64(&g_island_probes, 0, 0);
    out->ram_ranges = (uint64_t)g_ctx_dm.nranges;
    out->max_phys = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&g_ctx_dm.max_phys, 0, 0);
    out->generation = (uint64_t)InterlockedCompareExchange64(&g_ctx_dm.generation, 0, 0);
    out->ctx_reads = (uint64_t)InterlockedCompareExchange64(&g_ctx_reads, 0, 0);
    out->ctx_refusals = (uint64_t)InterlockedCompareExchange64(&g_ctx_refusals, 0, 0);
    out->walk_failures = (uint64_t)InterlockedCompareExchange64(&g_ctx_walk_failures, 0, 0);
    out->init_failures = (uint64_t)InterlockedCompareExchange64(&g_ctx_init_failures, 0, 0);
    out->init_fail_stage = (uint64_t)InterlockedCompareExchange64(&g_ctx_init_fail_stage, 0, 0);
    out->init_reentries = (uint64_t)InterlockedCompareExchange64(&g_ctx_init_reentries, 0, 0);
}

void yghv_island_stats_reset(void) {
    InterlockedExchange64(&g_island_reads, 0);
    InterlockedExchange64(&g_island_writes, 0);
    InterlockedExchange64(&g_island_refusals, 0);
    InterlockedExchange64(&g_island_probes, 0);
    InterlockedExchange64(&g_ctx_reads, 0);
    InterlockedExchange64(&g_ctx_refusals, 0);
    InterlockedExchange64(&g_ctx_walk_failures, 0);
    InterlockedExchange64(&g_ctx_init_failures, 0);
    InterlockedExchange64(&g_ctx_init_fail_stage, 0);
    InterlockedExchange64(&g_ctx_init_reentries, 0);
    /* The one-shot state itself is deliberately NOT reset here: stats_reset is a
     * diagnostics counter reset, not a license to rebuild a published cache. */
}
