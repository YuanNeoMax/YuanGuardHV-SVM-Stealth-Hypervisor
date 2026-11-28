/*

 * yghv_selftest.h -- 9.697

 *

 * The drivers own self-tests, callable from main.c but defined in selftest.c.

 * Each returns STATUS_SUCCESS on pass; main.c logs and continues.

 *

 * The two dummies are plain naked functions used as hook targets -- they are

 * declared here because main.c also plants them into guest RIP/RBX for the

 * Msv/AVIC experiments.

 */

#ifndef YGHV_SELFTEST_H

#define YGHV_SELFTEST_H



#include <ntddk.h>



NTSTATUS yghv_protect_test(void);

NTSTATUS yghv_hook_test(void);

NTSTATUS yghv_hook_resident_test(void);

NTSTATUS yghv_hook_boundary_test(void);

NTSTATUS yghv_real_hook_test(void);

NTSTATUS yghv_cpuid_stealth_test(void);



void yghv_hook_test_dummy(void);

void yghv_hook_test_dummy2(void);



#endif /* YGHV_SELFTEST_H */
