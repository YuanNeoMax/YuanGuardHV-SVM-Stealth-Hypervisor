/*
 * yghv_tlb.c -- 9.734. See yghv_tlb.h for why this records rather than
 * intercepts.
 *
 * Kept in its own file rather than folded into yghv_pt.c because the two call
 * sites live in protect.c and mem_selfmap.c: a counter that a flusher has to
 * reach into a page-table module to find is a counter nobody calls from the next
 * flush site.
 */

#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_tlb.h"

static volatile LONG64 g_invlpg_n;
static volatile LONG64 g_invlpga_n;
static volatile LONG64 g_last_invlpg_va;
static volatile LONG64 g_last_invlpga_va;
static volatile LONG64 g_last_invlpga_asid;
static volatile LONG64 g_asid_bitmap;

void yghv_tlb_note_invlpg(uint64_t va)
{
    InterlockedIncrement64(&g_invlpg_n);
    InterlockedExchange64(&g_last_invlpg_va, (LONG64)va);
}

void yghv_tlb_note_invlpga(uint64_t va, uint32_t asid)
{
    InterlockedIncrement64(&g_invlpga_n);
    InterlockedExchange64(&g_last_invlpga_va, (LONG64)va);
    InterlockedExchange64(&g_last_invlpga_asid, (LONG64)asid);
    /* A 32-bit bitmap answers the only question the vendored VMCB's single
     * guest_asid raises: did we ever target more than one. */
    if (asid < 32) {
        LONG64 bit = (LONG64)1 << asid;
        LONG64 cur, next;
        do {
            cur = g_asid_bitmap;
            next = cur | bit;
            if (next == cur) break;
        } while (InterlockedCompareExchange64(&g_asid_bitmap, next, cur) != cur);
    }
}

void yghv_tlb_stats(uint64_t *o)
{
    LONG64 bm;
    uint32_t distinct = 0;
    int i;
    o[0] = (uint64_t)InterlockedCompareExchange64(&g_invlpg_n, 0, 0);
    o[1] = (uint64_t)InterlockedCompareExchange64(&g_invlpga_n, 0, 0);
    o[2] = (uint64_t)InterlockedCompareExchange64(&g_last_invlpg_va, 0, 0);
    o[3] = (uint64_t)InterlockedCompareExchange64(&g_last_invlpga_va, 0, 0);
    o[4] = (uint64_t)InterlockedCompareExchange64(&g_last_invlpga_asid, 0, 0);
    bm = InterlockedCompareExchange64(&g_asid_bitmap, 0, 0);
    for (i = 0; i < 32; i++) { if (bm & ((LONG64)1 << i)) distinct++; }
    o[5] = (uint64_t)distinct;
    o[6] = (uint64_t)bm;
    o[7] = 0;
}