/* ARCH-02 design prototype: pure CR-write decode helpers (NOT built into the driver).
 * Inputs are only the exit snapshot; no globals, no allocation, no translation calls.
 * Mirrors current SvHandleVmExit CR-write decode rules so candidates can be diffed
 * offline; MISRA-style single exit with explicit ok flag. */
#ifndef YGHV_CR_DECODE_PURE_H
#define YGHV_CR_DECODE_PURE_H
#include <stdint.h>
#include <stddef.h>

typedef enum { YGHV_CRD_OK = 0, YGHV_CRD_BAD_LENGTH = 1, YGHV_CRD_RSP_SOURCE = 2, YGHV_CRD_BAD_OPCODE = 3, YGHV_CRD_HW_FALLBACK = 4 } yghv_crd_status_t;

typedef struct {
    yghv_crd_status_t status;   /* OK: bytes decoded; HW_FALLBACK: use ExitInfo1 */
    uint8_t  gpr;               /* 0..15: RAX..R15 (valid when status==OK or HW_FALLBACK) */
    uint8_t  via_bytes;         /* 1 when gpr came from instruction bytes */
} yghv_cr_decode_t;

static inline uint8_t yghv_crd_reg_from_exit_info1(uint64_t exit_info1) {
    uint8_t g = (uint8_t)((exit_info1 >> 6) & 3ULL);
    if (exit_info1 & 0x8000000000000000ULL)
        g = (uint8_t)(8 + ((exit_info1 >> 8) & 3ULL));
    return g;
}

static inline yghv_cr_decode_t yghv_crd_decode(uint32_t exit_code, uint64_t exit_info1,
                                               const uint8_t *bytes, uint8_t n) {
    yghv_cr_decode_t r;
    uint8_t rm = 0; uint8_t ok = 0; uint8_t rsp_bad = 0;
    r.status = YGHV_CRD_HW_FALLBACK; r.gpr = 0; r.via_bytes = 0;
    (void)exit_code;
    if (bytes != NULL && n > 0 && n <= 8) {
        if (n >= 3 && bytes[0] == 0x0F && bytes[1] == 0x22) {
            rm = (uint8_t)(bytes[2] & 7); ok = 1;
        } else if (n >= 4 && (bytes[0] & 0xF0) == 0x40 && bytes[1] == 0x0F && bytes[2] == 0x22) {
            uint8_t rex = (uint8_t)(bytes[0] & 0xF);
            rm = (uint8_t)((bytes[3] & 7) | ((rex & 1) << 3)); ok = 1;
        }
    }
    if (ok && rm == 4) rsp_bad = 1;      /* RSP never sources a CR write */
    if (ok && !rsp_bad) {
        r.status = YGHV_CRD_OK; r.gpr = rm; r.via_bytes = 1; return r;
    }
    r.status = YGHV_CRD_HW_FALLBACK; r.gpr = yghv_crd_reg_from_exit_info1(exit_info1);
    return r;
}
#endif
