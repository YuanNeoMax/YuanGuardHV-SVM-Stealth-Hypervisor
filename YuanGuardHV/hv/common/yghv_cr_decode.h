/*
 * yghv_cr_decode.h - ARCH-02b pure CR-write decode core (header-only).
 *
 * Inputs are only the exit snapshot values and caller-provided byte/window
 * buffers. No globals, allocation, locks, waits or MM/translation calls; safe
 * for the GIF=0/DISPATCH VMEXIT path and for standalone host tests.
 *
 * Canonical hardware fallback (AMD APM Vol2 15.8.1 Table 15-2 / KVM / Xen):
 * MOV-to-CR ExitInfo1 has bit63=1, bits[62:4]=0 and the complete 0..15 GPR
 * number in bits[3:0]. The old partial bits[7:6] / bits[9:8] interpretation
 * is NOT accepted here. RSP (gpr 4) is a legal source; its saved value lives
 * in StateSaveArea.Rsp, not in PUSHAQ's -1 placeholder.
 */
#ifndef YGHV_CR_DECODE_H
#define YGHV_CR_DECODE_H
#include <stdint.h>
#include <stddef.h>

typedef enum {
    YGHV_CRD_OK_BYTES = 0,   /* instruction bytes decoded; gpr valid */
    YGHV_CRD_OK_HW    = 1,   /* canonical architectural ExitInfo1 decoded */
    YGHV_CRD_BAD_BYTES = 2,
    YGHV_CRD_BAD_HW    = 3
} yghv_crd_status_t;

typedef struct {
    uint8_t ok;        /* 1 iff gpr is valid */
    uint8_t gpr;       /* 0..15: RAX..R15 in x86 encoding order */
    uint8_t via_bytes; /* 1 iff gpr came from instruction bytes */
    uint8_t status;    /* diagnostic yghv_crd_status_t */
} yghv_crd_result_t;

typedef struct {
    uint8_t ok;
    uint8_t index;     /* CR number 0..15; valid iff ok */
} yghv_cri_result_t;

typedef struct {
    uint8_t ok;
    uint8_t reason;    /* 0 ok; 1 length; 2 empty window; 3 page_size; 4 addr wrap;
                          5 window wrap; 6 outside; 7 cross-page */
} yghv_range_result_t;

static inline yghv_cri_result_t cr_index_from_exit_code(uint64_t exit_code)
{
    yghv_cri_result_t r = {0u, 0u};
    /* APM: CR writes are 0x10..0x1F. Reads 0x00..0x0F are NOT writes. */
    if (exit_code >= 0x10ULL && exit_code <= 0x1FULL) {
        r.ok = 1u;
        r.index = (uint8_t)(exit_code & 0xFULL);
    }
    return r;
}

static inline yghv_crd_result_t decode_cr_write_gpr(
    const uint8_t *bytes, uint8_t n, uint64_t exit_code,
    uint64_t exit_info1, uint8_t decode_assists_supported)
{
    yghv_crd_result_t r = {0u, 0u, 0u, (uint8_t)YGHV_CRD_BAD_BYTES};
    yghv_cri_result_t ci = cr_index_from_exit_code(exit_code);
    const uint8_t *modrm = NULL;
    uint8_t rex = 0u;

    /* Form A: 0F 22 /r - no REX. Form B: 40..4F 0F 22 /r.
       n is the exact number of valid bytes in the local buffer (<= 8). */
    if (ci.ok && bytes != NULL && n >= 3u && n <= 8u) {
        if (bytes[0] == 0x0F && bytes[1] == 0x22) {
            modrm = &bytes[2];
        } else if (n >= 4u && (bytes[0] & 0xF0u) == 0x40u &&
                   bytes[1] == 0x0F && bytes[2] == 0x22) {
            rex = bytes[0];
            modrm = &bytes[3];
        }
    }
    /* MOV CRn, r64: ModRM.reg (bits 5:3) must name the CR from ExitCode;
       ModRM.mod is ignored by hardware. REX.R must be 0 for CR3/CR4.
       REX.B extends r/m: rm=4 with B=0 is RSP (legal), B=1 is R12. */
    if (modrm != NULL && (rex & 0x04u) == 0u &&
        (uint8_t)((modrm[0] >> 3) & 7u) == ci.index) {
        r.ok = 1u;
        r.gpr = (uint8_t)((modrm[0] & 7u) | ((rex & 1u) << 3));
        r.via_bytes = 1u;
        r.status = (uint8_t)YGHV_CRD_OK_BYTES;
        return r;
    }

    /* Canonical hardware fallback only when the capability is present and
       the architectural fields are valid: CPUID 0x8000000A.EDX[7], bit63=1
       (MOV CRx), bits[62:4]=0 reserved, bits[3:0]=full 4-bit GPR number. */
    if (ci.ok && decode_assists_supported != 0u &&
        (exit_info1 & (1ULL << 63)) != 0ULL &&
        (exit_info1 & 0x7FFFFFFFFFFFFFF0ULL) == 0ULL) {
        r.ok = 1u;
        r.gpr = (uint8_t)(exit_info1 & 0xFULL);
        r.via_bytes = 0u;
        r.status = (uint8_t)YGHV_CRD_OK_HW;
        return r;
    }
    r.status = (uint8_t)YGHV_CRD_BAD_HW;
    return r;
}

/* Half-open [addr, addr+len) contained in [win_start, win_start+win_size),
   with representable last-byte coordinates (fail closed at 64-bit wrap). */
static inline yghv_range_result_t range_ok(
    uint64_t addr, uint32_t len, uint64_t win_start, uint64_t win_size,
    uint32_t page_size, uint8_t allow_cross_page)
{
    const uint64_t u64max = ~(uint64_t)0;
    yghv_range_result_t r = {0u, 0u};
    uint64_t last, win_last;
    if (len == 0u || len > 8u) { r.reason = 1u; return r; }
    if (win_size == 0ULL) { r.reason = 2u; return r; }
    if (page_size == 0u || (page_size & (page_size - 1u)) != 0u) {
        r.reason = 3u; return r;
    }
    if (addr > u64max - (uint64_t)(len - 1u)) { r.reason = 4u; return r; }
    last = addr + (uint64_t)(len - 1u);
    if (win_start > u64max - (win_size - 1ULL)) { r.reason = 5u; return r; }
    win_last = win_start + (win_size - 1ULL);
    if (addr < win_start || last > win_last) { r.reason = 6u; return r; }
    if (allow_cross_page == 0u &&
        ((addr & (uint64_t)(page_size - 1u)) + (uint64_t)len) > (uint64_t)page_size) {
        r.reason = 7u; return r;
    }
    r.ok = 1u;
    return r;
}
#endif /* YGHV_CR_DECODE_H */
