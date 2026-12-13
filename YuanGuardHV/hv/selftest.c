/*
 * selftest.c -- 9.697
 *
 * The in-driver self-tests, moved out of main.c: page write-protection, three hook
 * shapes (install / resident / boundary), a real function-pattern hook, and the
 * CPUID stealth probe -- about 486 lines that were sitting between the loader and
 * the NPT setup.
 *
 * Same bodies, same names, same call sites. This commit is a MOVE: if a behaviour
 * test fails after it, the move is the suspect, and that is the only way a split
 * of this size stays reviewable.
 */

#include <ntddk.h>
#include "common/yghv_selftest.h"
#include "common/npt.h"
#include "common/protect.h"
#include "common/control_plane.h"
#include "debug.h"

/* The trampoline entry points the self-tests jump into (main.c declares the same); */

extern const uint8_t yghv_tramp_test_prot_write[];
extern const uint8_t yghv_tramp_test_prot_write_resume[];
extern const uint8_t yghv_tramp_test_prot_write_end[];
extern const uint8_t yghv_tramp_test_hook_guest[];
extern const uint8_t yghv_tramp_test_hook_guest_end[];
extern const uint8_t yghv_tramp_test_cpuid_guest[];
extern const uint8_t yghv_tramp_test_cpuid_guest_end[];
extern npt_mgr_t g_npt;
extern uint64_t g_vmmcall_auth_cookie;
extern yghv_protect_state_t g_protect;
extern yghv_protect_hook_t g_protect_hooks[YGHV_PROTECT_MAX_HOOKS];

NTSTATUS yghv_protect_test(void) {
    void *buf;
    uint64_t buf_pa, buf_va;
    uint64_t entry_after;
    svm_vcpu_t *v;
    NTSTATUS st;
    int ok = 1;

    /* Phase B: policy matrix (synthetic) */
    g_protect.targets[0].cr3 = 0x1000ULL;   /* fake target CR3 */
    if (!yghv_protect_is_target_cr3(0x1000ULL)) ok = 0;
    if (yghv_protect_is_target_cr3(0x2000ULL)) ok = 0;
    LOG_ERROR("protect test: policy %s", ok ? "PASS" : "FAIL");
    if (!ok) return STATUS_UNSUCCESSFUL;

    /* Phase C: real write trap, target = System (current process) */
    st = yghv_protect_set_target((uint32_t)(ULONG_PTR)PsGetCurrentProcessId());
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect test: set_target FAILED 0x%x", st);
        g_protect.targets[0].cr3 = 0;   /* don't leave the synthetic policy CR3 behind */
        return st;
    }
    buf = MmAllocateContiguousMemory(HV_PAGE_SIZE,
        (PHYSICAL_ADDRESS){ .QuadPart = 0xFFFFFFFF });
    if (!buf) {
        yghv_protect_cleanup();
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    RtlZeroMemory(buf, HV_PAGE_SIZE);
    buf_va = (uint64_t)buf;
    buf_pa = MmGetPhysicalAddress(buf).QuadPart;
    st = yghv_protect_add_page(buf_va);
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect test: setup FAILED 0x%x", st);
        MmFreeContiguousMemory(buf);
        return st;
    }
    st = yghv_protect_start();
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect test: setup FAILED 0x%x", st);
        yghv_protect_stop();
        yghv_protect_remove_page(buf_va);
        MmFreeContiguousMemory(buf);
        return st;
    }
    entry_after = npt_read_entry(&g_npt, buf_pa);
    if (entry_after & NPT_PERM_WRITABLE) {
        LOG_ERROR("protect test: page still writable after arm");
        ok = 0;
    }

    v = svm_core_get_vcpu(0);
    /* 9.783f: the accessor is DOCUMENTED to return NULL, and svm_core_cleanup()
     * sets every g_vcpus[i] to NULL. Today every DriverEntry branch that runs
     * cleanup also returns, so these tests are only reached with core 0 alive --
     * but a single added `continue` upstream would turn that into a 0xD1 here
     * instead of a reported failure. Refuse instead of dereferencing. */
    if (v == NULL)
        return STATUS_NOT_FOUND;
    v->regs.rdi = buf_va;
    v->regs.rcx = g_vmmcall_auth_cookie;
    v->vmcb->state.rip = (uint64_t)yghv_tramp_test_prot_write;
    v->vmcb->state.rax = 0;
    /* Resident exit from the NPT test clears intercepts + NPT; restore them
       so the write is trapped and STOP_INTERNAL VMMCALL can stop the loop. */
    v->vmcb->control.general2_intercepts =
        INTR_GEN2(SVM_INTERCEPT_VMRUN) | INTR_GEN2(SVM_INTERCEPT_VMMCALL);
    if (!NT_SUCCESS(svm_core_set_npt(0, g_npt.pml4_pa))) {
        LOG_ERROR("protect test: npt restore FAILED");
        yghv_protect_stop();
        yghv_protect_remove_page(buf_va);
        MmFreeContiguousMemory(buf);
        return STATUS_UNSUCCESSFUL;
    }
    svm_core_enter_resident_current(0);
    entry_after = npt_read_entry(&g_npt, buf_pa);
    if (entry_after & NPT_PERM_WRITABLE) {
        LOG_ERROR("protect test: page not re-armed after write");
        ok = 0;
    }
    LOG_ERROR("protect test: real write %s", ok ? "PASS" : "FAIL");

    /* Second write to the same page: TLB flush + re-arm must keep trapping. */
    v->regs.rdi = buf_va;
    v->regs.rcx = g_vmmcall_auth_cookie;
    v->vmcb->state.rip = (uint64_t)yghv_tramp_test_prot_write;
    v->vmcb->state.rax = 0;
    v->vmcb->control.general2_intercepts =
        INTR_GEN2(SVM_INTERCEPT_VMRUN) | INTR_GEN2(SVM_INTERCEPT_VMMCALL);
    if (!NT_SUCCESS(svm_core_set_npt(0, g_npt.pml4_pa))) {
        LOG_ERROR("protect test: npt restore #2 FAILED");
        yghv_protect_stop();
        yghv_protect_remove_page(buf_va);
        MmFreeContiguousMemory(buf);
        return STATUS_UNSUCCESSFUL;
    }
    svm_core_enter_resident_current(0);
    entry_after = npt_read_entry(&g_npt, buf_pa);
    if (entry_after & NPT_PERM_WRITABLE) {
        LOG_ERROR("protect test: page not re-armed after second write");
        ok = 0;
    }
    LOG_ERROR("protect test: real write #2 %s", ok ? "PASS" : "FAIL");
    st = yghv_protect_stop();
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect test: stop FAILED 0x%x", st);
        yghv_protect_remove_page(buf_va);
        MmFreeContiguousMemory(buf);
        return st;
    }
    st = yghv_protect_remove_page(buf_va);
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect test: remove_page FAILED 0x%x", st);
        MmFreeContiguousMemory(buf);
        return st;
    }
    MmFreeContiguousMemory(buf);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

__attribute__((naked, noinline)) void yghv_hook_test_dummy(void) {
    __asm__ volatile(
        "nop; nop; nop; nop; nop; nop; nop; nop;"
        "nop; nop; nop; nop; nop; nop; nop; nop;"
        "ret");
}

__attribute__((naked, noinline)) void yghv_hook_test_dummy2(void) {
    __asm__ volatile(
        "nop; nop; nop; nop; nop; nop; nop; nop;"
        "nop; nop; nop; nop; nop; nop; nop; nop;"
        "ret");
}

NTSTATUS yghv_hook_test(void) {
    uint64_t term;
    uint64_t open;
    uint64_t dummy;
    uint64_t dummy2;
    uint64_t dummy_page_va;
    uint64_t dummy2_page_va;
    uint64_t gpa;
    uint64_t gpa2;
    uint64_t entry_before, entry_after;
    int ok = 1;

    yghv_trace("hook test start");
    term = yghv_protect_find_func_pattern(L"ZwTerminateProcess", NULL, 0);
    LOG_ERROR("protect hook test: [api]=0x%llx", term);
    open = yghv_protect_find_func_pattern(L"NtOpenProcess", NULL, 0);
    LOG_ERROR("protect hook test: NtOpenProcess=0x%llx", open);
    dummy = (uint64_t)yghv_hook_test_dummy;
    dummy_page_va = dummy & ~(HV_PAGE_SIZE - 1);
    gpa = MmGetPhysicalAddress((PVOID)dummy_page_va).QuadPart;
    if (yghv_protect_install_hook(0, (uint64_t)yghv_hook_test_dummy)) {
        LOG_ERROR("protect hook test: install FAILED");
        return STATUS_UNSUCCESSFUL;
    }
    entry_before = npt_read_entry(&g_npt, gpa);
    if (entry_before & NPT_PERM_WRITABLE) ok = 0;

    if (yghv_protect_on_hook_query(0, g_protect.targets[0].cr3) != YGHV_STATUS_OK) ok = 0;
    if (yghv_protect_on_hook_query(0, g_protect.targets[0].cr3 + 0x1000) != YGHV_STATUS_DENIED) ok = 0;

    if (!NT_SUCCESS(yghv_protect_remove_hook(0))) {
        LOG_ERROR("protect hook test: remove FAILED");
        ok = 0;
    }
    entry_after = npt_read_entry(&g_npt, gpa);
    if (!(entry_after & NPT_PERM_WRITABLE)) ok = 0;
    if (memcmp((void *)dummy, &g_protect_hooks[0].original,
               g_protect_hooks[0].patch_len) != 0) ok = 0;

    dummy2 = (uint64_t)yghv_hook_test_dummy2;
    dummy2_page_va = dummy2 & ~(HV_PAGE_SIZE - 1);
    gpa2 = MmGetPhysicalAddress((PVOID)dummy2_page_va).QuadPart;
    if (yghv_protect_install_hook(1, (uint64_t)yghv_hook_test_dummy2)) {
        LOG_ERROR("protect hook test: install1 FAILED");
        ok = 0;
    } else {
        entry_before = npt_read_entry(&g_npt, gpa2);
        if (entry_before & NPT_PERM_WRITABLE) ok = 0;

        if (yghv_protect_on_hook_query(1, g_protect.targets[0].cr3) != YGHV_STATUS_OK) ok = 0;
        if (yghv_protect_on_hook_query(1, g_protect.targets[0].cr3 + 0x1000) != YGHV_STATUS_DENIED) ok = 0;

        if (!NT_SUCCESS(yghv_protect_remove_hook(1))) {
            LOG_ERROR("protect hook test: remove1 FAILED");
            ok = 0;
        }
        entry_after = npt_read_entry(&g_npt, gpa2);
        if (!(entry_after & NPT_PERM_WRITABLE)) ok = 0;
        if (memcmp((void *)dummy2, &g_protect_hooks[1].original,
                   g_protect_hooks[1].patch_len) != 0) ok = 0;
    }

    LOG_ERROR("protect hook test: %s", ok ? "PASS" : "FAIL");
    yghv_trace(ok ? "hook test pass" : "hook test fail");
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

NTSTATUS yghv_hook_resident_test(void) {
    uint64_t dummy = (uint64_t)yghv_hook_test_dummy;
    uint64_t real_cr3;
    svm_vcpu_t *v;
    NTSTATUS st;
    int ok = 1;

    yghv_trace("hook resident start");
    st = yghv_protect_set_target((uint32_t)(ULONG_PTR)PsGetCurrentProcessId());
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("hook resident test: set_target FAILED 0x%x", st);
        return st;
    }
    if (yghv_protect_install_hook(0, dummy)) {
        LOG_ERROR("hook resident test: install FAILED");
        return STATUS_UNSUCCESSFUL;
    }
    real_cr3 = g_protect.targets[0].cr3;

    v = svm_core_get_vcpu(0);
    /* 9.783f: the accessor is DOCUMENTED to return NULL, and svm_core_cleanup()
     * sets every g_vcpus[i] to NULL. Today every DriverEntry branch that runs
     * cleanup also returns, so these tests are only reached with core 0 alive --
     * but a single added `continue` upstream would turn that into a 0xD1 here
     * instead of a reported failure. Refuse instead of dereferencing. */
    if (v == NULL)
        return STATUS_NOT_FOUND;
    v->regs.rsi = dummy;
    v->regs.rcx = g_vmmcall_auth_cookie;
    v->vmcb->state.cr3 = real_cr3;
    v->vmcb->state.rip = (uint64_t)yghv_tramp_test_hook_guest;
    v->vmcb->state.rax = 0;
    v->regs.rax = 0;
    v->vmcb->control.general2_intercepts =
        INTR_GEN2(SVM_INTERCEPT_VMRUN) | INTR_GEN2(SVM_INTERCEPT_VMMCALL);
    if (!NT_SUCCESS(svm_core_set_npt(0, g_npt.pml4_pa))) {
        LOG_ERROR("hook resident test: npt restore FAILED");
        yghv_protect_remove_hook(0);
        return STATUS_UNSUCCESSFUL;
    }
    svm_core_enter_resident_current(0);
    LOG_ERROR("hook resident test: allow rdx=0x%llx", v->regs.rdx);
    yghv_trace_u64("hook resident allow", v->regs.rdx);
    if (v->regs.rdx == 0xC0000022ULL)
        ok = 0;

    /* Deny: keep guest CR3 valid, shift g_protect.targets[0].cr3 out of match. */
    g_protect.targets[0].cr3 = real_cr3 + 0x1000;
    v->regs.rsi = dummy;
    v->regs.rcx = g_vmmcall_auth_cookie;
    v->vmcb->state.cr3 = real_cr3;
    v->vmcb->state.rip = (uint64_t)yghv_tramp_test_hook_guest;
    v->vmcb->state.rax = 0;
    v->regs.rax = 0;
    v->vmcb->control.general2_intercepts =
        INTR_GEN2(SVM_INTERCEPT_VMRUN) | INTR_GEN2(SVM_INTERCEPT_VMMCALL);
    if (!NT_SUCCESS(svm_core_set_npt(0, g_npt.pml4_pa))) {
        LOG_ERROR("hook resident test: npt restore #2 FAILED");
        g_protect.targets[0].cr3 = real_cr3;
        yghv_protect_remove_hook(0);
        return STATUS_UNSUCCESSFUL;
    }
#ifdef YGHV_R1_EXCLUDE_PRIVATE
    v->vmcb->control.exception_intercepts = 0xFFFFFFFFULL;
    v->vmcb->control.general1_intercepts |= INTR_GEN1(SVM_INTERCEPT_HLT);
    g_v102_catchall = TRUE;
#endif
    svm_core_enter_resident_current(0);
#ifdef YGHV_R1_EXCLUDE_PRIVATE
    g_v102_catchall = FALSE;
#endif
    LOG_ERROR("hook resident test: deny rdx=0x%llx", v->regs.rdx);
    yghv_trace_u64("hook resident deny", v->regs.rdx);
    if (v->regs.rdx != 0xC0000022ULL)
        ok = 0;
    g_protect.targets[0].cr3 = real_cr3;

    st = yghv_protect_remove_hook(0);
    yghv_trace_u64("hook resident remove", (uint64_t)st);
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("hook resident test: remove FAILED 0x%x", st);
        ok = 0;
    }
    LOG_ERROR("hook resident test: %s", ok ? "PASS" : "FAIL");
    yghv_trace(ok ? "hook resident pass" : "hook resident fail");
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

NTSTATUS yghv_hook_boundary_test(void) {
    void *buf;
    uint64_t va;
    int ok = 1;
    int i;

    yghv_trace("hook boundary start");
    buf = MmAllocateContiguousMemory(
        HV_PAGE_SIZE * 2, (PHYSICAL_ADDRESS){ .QuadPart = 0xFFFFFFFF });
    if (!buf)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(buf, HV_PAGE_SIZE * 2);
    va = ((uint64_t)buf + HV_PAGE_SIZE - 1) & ~(uint64_t)(HV_PAGE_SIZE - 1);

    /* valid target: 16 NOPs then ret -> 12-byte patch */
    RtlFillMemory((void *)va, 16, 0x90);
    *(uint8_t *)(va + 16) = 0xC3;
    if (yghv_protect_validate_hook_target(va) != YGHV_PROTECT_PATCH_MIN)
        ok = 0;

    /* variable boundary: 11 NOPs + ret -> resume at offset 12 */
    RtlZeroMemory((void *)va, 32);
    RtlFillMemory((void *)va, 11, 0x90);
    *(uint8_t *)(va + 11) = 0xC3;
    if (yghv_protect_validate_hook_target(va) != YGHV_PROTECT_PATCH_MIN)
        ok = 0;

    /* patch region crossing the 4KB page boundary must be rejected */
    if (yghv_protect_validate_hook_target(va + HV_PAGE_SIZE - 8) != -1)
        ok = 0;

    /* relative branch inside the copied region (11 NOPs + E9 rel32) rejected */
    RtlZeroMemory((void *)va, 32);
    RtlFillMemory((void *)va, 11, 0x90);
    *(uint8_t *)(va + 11) = 0xE9;
    *(uint8_t *)(va + 15) = 0x01;
    if (yghv_protect_validate_hook_target(va) != -1)
        ok = 0;

    /* RIP-relative first instruction rejected */
    RtlZeroMemory((void *)va, 32);
    ((uint8_t *)va)[0] = 0x48; ((uint8_t *)va)[1] = 0x8D;
    ((uint8_t *)va)[2] = 0x05; ((uint8_t *)va)[3] = 0x01;
    ((uint8_t *)va)[4] = 0x00; ((uint8_t *)va)[5] = 0x00;
    ((uint8_t *)va)[6] = 0x00;
    if (yghv_protect_validate_hook_target(va) != -1)
        ok = 0;

    /* REV-037 decoder regression cases (all must decode to boundary 12): */

    /* B8 imm32 (no REX, mov eax,imm32, 5 bytes) + mov [rsp+8],rbx (5) +
       ret (1) + nop -> boundaries 5,10,11,12 */
    RtlZeroMemory((void *)va, 32);
    ((uint8_t *)va)[0] = 0xB8;
    ((uint8_t *)va)[1] = 0x34; ((uint8_t *)va)[2] = 0x12;
    ((uint8_t *)va)[3] = 0x00; ((uint8_t *)va)[4] = 0x00;
    ((uint8_t *)va)[5] = 0x48; ((uint8_t *)va)[6] = 0x89;
    ((uint8_t *)va)[7] = 0x5C; ((uint8_t *)va)[8] = 0x24;
    ((uint8_t *)va)[9] = 0x08;
    ((uint8_t *)va)[10] = 0xC3;
    ((uint8_t *)va)[11] = 0x90;
    if (yghv_protect_validate_hook_target(va) != 12)
        ok = 0;

    /* 48 B8 imm64 (movabs rax,imm64, 10 bytes) + ret + nop -> 12 */
    RtlZeroMemory((void *)va, 32);
    ((uint8_t *)va)[0] = 0x48; ((uint8_t *)va)[1] = 0xB8;
    for (i = 2; i < 10; i++)
        ((uint8_t *)va)[i] = 0xAA;
    ((uint8_t *)va)[10] = 0xC3;
    ((uint8_t *)va)[11] = 0x90;
    if (yghv_protect_validate_hook_target(va) != 12)
        ok = 0;

    /* 0F 38 F0 C0 (pshufb xmm0,xmm0, 4 bytes) + 8 NOPs -> 12 */
    RtlZeroMemory((void *)va, 32);
    ((uint8_t *)va)[0] = 0x0F; ((uint8_t *)va)[1] = 0x38;
    ((uint8_t *)va)[2] = 0xF0; ((uint8_t *)va)[3] = 0xC0;
    RtlFillMemory((void *)(va + 4), 8, 0x90);
    if (yghv_protect_validate_hook_target(va) != 12)
        ok = 0;

    /* F6 /0 (test byte [rdi],imm8, 3 bytes) + 9 NOPs -> 12 */
    RtlZeroMemory((void *)va, 32);
    ((uint8_t *)va)[0] = 0xF6; ((uint8_t *)va)[1] = 0x07;
    ((uint8_t *)va)[2] = 0x01;
    RtlFillMemory((void *)(va + 3), 9, 0x90);
    if (yghv_protect_validate_hook_target(va) != 12)
        ok = 0;

    /* F7 /2 (not qword ptr [rdi], no immediate, 3 bytes) + 9 NOPs -> 12 */
    RtlZeroMemory((void *)va, 32);
    ((uint8_t *)va)[0] = 0x48; ((uint8_t *)va)[1] = 0xF7;
    ((uint8_t *)va)[2] = 0x17;
    RtlFillMemory((void *)(va + 3), 9, 0x90);
    if (yghv_protect_validate_hook_target(va) != 12)
        ok = 0;

    LOG_ERROR("hook boundary test: %s", ok ? "PASS" : "FAIL");
    yghv_trace(ok ? "hook boundary pass" : "hook boundary fail");
    MmFreeContiguousMemory(buf);
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

#if YGHV_REAL_HOOK_TEST
NTSTATUS yghv_real_hook_test(void) {
    uint64_t term, open;
    uint64_t real_cr3;
    NTSTATUS st, deny_st;
    int ok = 1;

    yghv_trace("real hook start");
    term = yghv_protect_find_func_pattern(L"ZwTerminateProcess", NULL, 0);
    open = yghv_protect_find_func_pattern(L"ZwOpenProcess", NULL, 0);
    LOG_ERROR("real hook test: [api]=0x%llx [api]=0x%llx",
        term, open);
    if (!term || !open) {
        LOG_ERROR("real hook test: exported functions not found");
        return STATUS_NOT_FOUND;
    }

    st = yghv_protect_set_target((uint32_t)(ULONG_PTR)PsGetCurrentProcessId());
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("real hook test: set_target FAILED 0x%x", st);
        return st;
    }
    real_cr3 = g_protect.targets[0].cr3;

    /* install/remove validation on the handle-open function first. */
    if (yghv_protect_install_hook(1, open)) {
        LOG_ERROR("real hook test: install [api] FAILED");
        ok = 0;
    } else {
        st = yghv_protect_remove_hook(1);
        yghv_trace("real hook open ok");
        if (!NT_SUCCESS(st)) {
            LOG_ERROR("real hook test: remove [api] FAILED 0x%x", st);
            ok = 0;
        }
    }

    if (yghv_protect_install_hook(0, term)) {
        LOG_ERROR("real hook test: install [api] FAILED");
        ok = 0;
    } else {
        NTSTATUS (*fn)(HANDLE) = (NTSTATUS (*)(HANDLE))term;

        /* Allow: current process CR3 matches the protected target. */
        st = fn((HANDLE)(ULONG_PTR)0xDEADBEEFULL);
        LOG_ERROR("real hook test: allow st=0x%x", st);
        yghv_trace_u64("real hook allow", (uint64_t)st);
        if (st == 0xC0000022L)
            ok = 0;

        /* Deny: shift g_protect.targets[0].cr3 out of match, guest CR3 stays real. */
        g_protect.targets[0].cr3 = real_cr3 + 0x1000;
        deny_st = fn((HANDLE)(ULONG_PTR)0xDEADBEEFULL);
        LOG_ERROR("real hook test: deny st=0x%x", deny_st);
        yghv_trace_u64("real hook deny", (uint64_t)deny_st);
        if (deny_st != 0xC0000022L)
            ok = 0;
        g_protect.targets[0].cr3 = real_cr3;

        st = yghv_protect_remove_hook(0);
        if (!NT_SUCCESS(st)) {
            LOG_ERROR("real hook test: remove [api] FAILED 0x%x",
                st);
            ok = 0;
        }
    }

    LOG_ERROR("real hook test: %s", ok ? "PASS" : "FAIL");
    yghv_trace(ok ? "real hook pass" : "real hook fail");
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
#endif

NTSTATUS yghv_cpuid_stealth_test(void) {
    svm_vcpu_t *v;
    int ok = 1;

    v = svm_core_get_vcpu(0);
    /* 9.783f: the accessor is DOCUMENTED to return NULL, and svm_core_cleanup()
     * sets every g_vcpus[i] to NULL. Today every DriverEntry branch that runs
     * cleanup also returns, so these tests are only reached with core 0 alive --
     * but a single added `continue` upstream would turn that into a 0xD1 here
     * instead of a reported failure. Refuse instead of dereferencing. */
    if (v == NULL)
        return STATUS_NOT_FOUND;
    v->regs.rcx = g_vmmcall_auth_cookie;
    v->regs.rax = 0;
    v->vmcb->state.rip = (uint64_t)yghv_tramp_test_cpuid_guest;
    v->vmcb->state.rax = 0;
    v->vmcb->control.general1_intercepts = INTERCEPT_CPUID;
    v->vmcb->control.general2_intercepts =
        INTR_GEN2(SVM_INTERCEPT_VMRUN) | INTR_GEN2(SVM_INTERCEPT_VMMCALL);
    if (!NT_SUCCESS(svm_core_set_npt(0, g_npt.pml4_pa))) {
        LOG_ERROR("cpuid stealth test: npt restore FAILED");
        return STATUS_UNSUCCESSFUL;
    }
    svm_core_enter_resident_current(0);
    LOG_ERROR("cpuid stealth test: leaf1_ecx=0x%llx hyper=0x%llx/0x%llx/0x%llx/0x%llx svm_ecx=0x%llx svm_leaf_eax=0x%llx",
        v->regs.r14,
        v->regs.r8, v->regs.r9, v->regs.r10, v->regs.r11,
        v->regs.r12, v->regs.r13);
    if (v->regs.r14 & (1ULL << 31))
        ok = 0;
    if (v->regs.r8 != 0 || v->regs.r9 != 0 || v->regs.r10 != 0 ||
        v->regs.r11 != 0)
        ok = 0;
    if (v->regs.r12 & (1ULL << 2))
        ok = 0;
    if (v->regs.r13 != 0)
        ok = 0;
    LOG_ERROR("cpuid stealth test: %s", ok ? "PASS" : "FAIL");
    return ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
