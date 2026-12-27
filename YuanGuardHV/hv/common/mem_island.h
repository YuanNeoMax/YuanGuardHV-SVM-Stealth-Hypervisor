/*
 * mem_island.h - Phase 6 + M4 ARCH-02a: island (VMEXIT-context) memory access.
 *
 * The NPF/CR-write path runs at DISPATCH with GIF=0 and must not block, lock,
 * allocate, log, or call MM translation helpers. The only legal primitive is
 * the kernel direct map: kernel_va = direct_map_base + pa, accessed with
 * plain loads/stores after the PASSIVE-discovered base and the host RAM
 * ranges have been validated and published.
 *
 * ARCH-02a hardening: the hot bounded read (yghv_ctx_phys_read) checks length,
 * alignment, 64-bit PA/VA wrap, a single validated RAM range [lo,hi), page
 * crossing (unless the caller explicitly splits) and canonical high-half VA.
 * Each read also checks MmIsAddressValid() for its first and last direct-map
 * byte (<= DISPATCH, pure PTE inspection): RAM-range membership alone does not
 * prove a frame is mapped in the direct map (t35 field crash). Any failure is
 * fail-closed (return 0); it never guesses an address and never falls back to
 * MmGetPhysicalAddress/MmGetVirtualForPhysical.
 */
#ifndef YGHV_MEM_ISLAND_H
#define YGHV_MEM_ISLAND_H

#include "svm_defs.h"
#include <ntddk.h>

#ifdef __cplusplus
extern "C" {
#endif

#define YGHV_CTX_MAX_READ        16u  /* max instruction 15B / PT entry 8B */
#define YGHV_CTX_MAX_RAM_RANGES  32u  /* fixed; overflow => not published */

typedef struct { uint64_t lo, hi; } yghv_ctx_phys_range_t; /* [lo,hi) */
typedef struct {
    volatile LONG64 valid;       /* 1 only after all fields are published */
    uint64_t base;               /* direct-map base, canonical high half, page aligned */
    uint64_t max_phys;           /* highest validated PA end */
    uint32_t nranges;
    yghv_ctx_phys_range_t ranges[YGHV_CTX_MAX_RAM_RANGES];
    volatile LONG64 generation;  /* init/reset counter, diagnostics */
} yghv_ctx_dm_cache_t;

/* PASSIVE only. Discover direct-map base from two known (VA,PA) probe pairs
 * and enumerate/validate host RAM ranges. Returns 1 only when the cache was
 * published; otherwise valid stays 0 (fail-closed).
 *
 * t70 (ARCH-02a review N1): ONE-SHOT. Only the first call after load resets
 * the cache and rebuilds it; a re-entrant call (the runtime legacy control
 * IOCTL self-test still reaches this through yghv_island_init) never writes
 * valid/base/max_phys/nranges/ranges. It only counts itself and returns the
 * final state: 1 when the first call published a ready cache, else 0. */
int yghv_ctx_dm_init(uint64_t probe_va_a, uint64_t probe_pa_a,
                     uint64_t probe_va_b, uint64_t probe_pa_b);

/* Legacy Phase-6 entry (control/self-test): delegates to yghv_ctx_dm_init and
 * inherits its one-shot rule (no cache reset after the first call). */
int yghv_island_init(uint64_t probe_va_a, uint64_t probe_pa_a,
                     uint64_t probe_va_b, uint64_t probe_pa_b);

/* Is the bounded context cache valid/published? (diagnostics/PASSIVE) */
int yghv_ctx_dm_ready(void);
int yghv_island_ready(void);
uint64_t yghv_island_base(void);

/* Island-safe bounded physical read (plain loads only; no MM/locks/waits/alloc).
 * len 1..YGHV_CTX_MAX_READ. align must be 0/1 or a power of two (8 for PT
 * entries). allow_cross_page==0 also refuses a read crossing a 4KB page. */
int yghv_ctx_phys_read(uint64_t pa, void *dst, SIZE_T len, uint32_t align,
                       int allow_cross_page);

/* Island-safe guest page-table walk using bounded direct-map reads only.
 * Returns 1 and writes *out_gpa on success; 0 (out_gpa untouched) on failure.
 * Preserves the 1GB/2MB/4KB leaf formulas of yghv_protect_guest_va_to_pa. */
int yghv_ctx_guest_va_to_pa(uint64_t cr3, uint64_t va, uint64_t *out_gpa);

/* Island-safe linear guest read: len 1..16, split into guest-page segments
 * (at most 2 pages), each walked separately and read page-locally through the
 * bounded direct-map reader. Whole operation fails closed (returns 0) if any
 * page walk/read fails. On success writes *out_got = len and returns 1. */
int yghv_ctx_read_guest_linear(uint64_t cr3, uint64_t va, void *dst,
                               uint32_t len, uint32_t *out_got);

/* Legacy host-side API for the Phase-6 control self-test. Kept as exported
 * wrappers with the same signatures; they use the same bounded RAM-range
 * checks. yghv_island_write is for host/PASSIVE self-test only (never called
 * from a VMEXIT/island path). */
int yghv_island_read(uint64_t pa, void *dst, SIZE_T len);
int yghv_island_write(uint64_t pa, const void *src, SIZE_T len);

/* Diagnostics */
typedef struct {
    uint64_t base;
    uint64_t reads;
    uint64_t writes;
    uint64_t refusals;      /* island not ready / out of range / bad bounds */
    uint64_t probes;        /* how many (PA,VA) pairs were checked */
    uint64_t ram_ranges;
    uint64_t max_phys;
    uint64_t generation;
    uint64_t ctx_reads;     /* yghv_ctx_phys_read successes */
    uint64_t ctx_refusals;  /* yghv_ctx_phys_read refusals */
    uint64_t walk_failures; /* guest walk/linear-read failures */
    uint64_t init_failures; /* yghv_ctx_dm_init fail-closed results */
    uint64_t init_fail_stage; /* t39: last failed init checkpoint (1..N; 0=ok/not run) */
    uint64_t init_reentries;  /* t70/N1: yghv_ctx_dm_init calls refused as non-first (cache untouched) */
} yghv_island_stats_t;

void yghv_island_stats_get(yghv_island_stats_t *out);
void yghv_island_stats_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* YGHV_MEM_ISLAND_H */
