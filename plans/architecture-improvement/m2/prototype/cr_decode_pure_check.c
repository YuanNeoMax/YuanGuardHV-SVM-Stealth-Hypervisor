/* Standalone compile check for the ARCH-02 pure decode prototype (not driver code).
 * Build (actual): clang-cl /nologo /c /TC /W4 /WX cr_decode_pure_check.c /Fo:%TEMP%\yghv_crd_check.obj */
#include "cr_decode_pure.h"
int cr_decode_proto_anchor(void);
int cr_decode_proto_anchor(void) {
    static const uint8_t b1[3] = { 0x0F, 0x22, 0xD8 };
    static const uint8_t b2[4] = { 0x41, 0x0F, 0x22, 0xC8 };
    static const uint8_t b3[3] = { 0x0F, 0x22, 0xE4 };
    yghv_cr_decode_t a = yghv_crd_decode(0x13, 0, b1, 3);
    yghv_cr_decode_t b = yghv_crd_decode(0x13, 0, b2, 4);
    yghv_cr_decode_t c = yghv_crd_decode(0x13, (3ULL << 6), b3, 3);
    yghv_cr_decode_t d = yghv_crd_decode(0x13, (1ULL << 63) | (2ULL << 8), NULL, 0);
    return (a.status == YGHV_CRD_OK && a.gpr == 0) &&
           (b.status == YGHV_CRD_OK && b.gpr == 8) &&
           (c.status == YGHV_CRD_HW_FALLBACK && c.gpr == 3) &&
           (d.status == YGHV_CRD_HW_FALLBACK && d.gpr == 10);
}
#ifdef YGHV_CRD_HOST_TEST
#include <assert.h>
#include <stdio.h>
int main(void) { int ok = cr_decode_proto_anchor(); printf("CR_PROTO_SELFTEST=%s\n", ok ? "PASS" : "FAIL"); return ok ? 0 : 1; }
#endif
