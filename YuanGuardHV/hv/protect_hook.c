/*
 * protect_hook.c -- 2026-12-26 M6 拆分：hook 指令辅助从 protect.c 迁出（静态函数整体搬迁，签名不变）。
 * 包含：map/unmap_writable_page、emit_u64/rel32/abs_jmp、decode_modrm、
 * validate_hook_target、install_hook_locked、remove_hook_locked、get_hook_stub_va
 * 与 g_hook_stub_pages 状态。调用点保持在 protect.c（install_hook/remove_hook 等）。
 * 迁移约束：g_protect 对齐与 *_bare 状态所有权不变；仅移动定义位置，不改任何调用点。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include "common/protect.h"
#include "debug.h"

extern yghv_protect_state_t g_protect;
extern FAST_MUTEX g_protect_lock;
extern yghv_protect_hook_t g_protect_hooks[YGHV_PROTECT_MAX_HOOKS];
extern void yghv_hook_diag_mark(const char *stage, NTSTATUS st);
extern void yghv_hook_diag_flush(void);

/* 2026-12-26 M6 拆分：protect.c 内部 static 函数/变量，签名不变。 */
extern npt_mgr_t g_npt;
extern BOOLEAN yghv_protect_is_target_cr3_locked(uint64_t cr3);
extern NTSTATUS yghv_protect_remove_page_for_locked(yghv_protect_target_t *t, uint64_t target_va);
extern int yghv_protect_arm_page_locked(yghv_protect_page_t *p);
extern int yghv_protect_disarm_page_locked(yghv_protect_page_t *p);
NTSTATUS yghv_protect_remove_hook_locked(uint8_t hook_id);
NTSTATUS yghv_protect_install_hook_locked(uint8_t hook_id, uint64_t func_va);
yghv_protect_page_t *yghv_protect_find_page_locked(uint64_t gpa);
NTSTATUS yghv_protect_add_page_for_locked(yghv_protect_target_t *t, uint64_t target_va);


static uint8_t *g_hook_stub_pages[YGHV_PROTECT_MAX_HOOKS];

static uint8_t *yghv_protect_map_writable_page(uint64_t page_va, PMDL *out_mdl) {
    PMDL mdl;
    PVOID map;

    *out_mdl = NULL;
    mdl = IoAllocateMdl((PVOID)page_va, HV_PAGE_SIZE, FALSE, FALSE, NULL);
    if (!mdl)
        return NULL;
    MmBuildMdlForNonPagedPool(mdl);
    map = MmMapLockedPagesSpecifyCache(mdl, KernelMode, MmCached, NULL,
        HighPagePriority, NormalPagePriority);
    if (!map) {
        IoFreeMdl(mdl);
        return NULL;
    }
    *out_mdl = mdl;
    return (uint8_t *)map;
}

static void yghv_protect_unmap_writable_page(PMDL mdl, uint8_t *map) {
    if (mdl && map)
        MmUnmapLockedPages(map, mdl);
    if (mdl)
        IoFreeMdl(mdl);
}

static void yghv_emit_u64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (i * 8));
}
static void yghv_emit_rel32(uint8_t *p, uint64_t from, uint64_t to) {
    long long d = (long long)(to - (from + 5));
    p[0] = 0xE9;
    for (int i = 0; i < 4; i++) p[1 + i] = (uint8_t)((uint64_t)d >> (i * 8));
}
static void yghv_emit_abs_jmp(uint8_t *p, size_t len, uint64_t target) {
    p[0] = 0x48; p[1] = 0xB8;                  /* movabs rax, imm64 */
    yghv_emit_u64(p + 2, target);
    p[10] = 0xFF; p[11] = 0xE0;                /* jmp rax */
    for (size_t i = 12; i < len; i++)
        p[i] = 0x90;
}

static int yghv_decode_modrm(const uint8_t *p, size_t avail, size_t *pos) {
    uint8_t modrm, mod, rm, sib;
    if (*pos >= avail) return -1;
    modrm = p[*pos];
    (*pos)++;
    mod = modrm >> 6;
    rm = modrm & 7;
    if (mod != 3 && rm == 4) {
        if (*pos >= avail) return -1;
        sib = p[*pos];
        (*pos)++;
        if (mod == 0 && (sib & 7) == 5) {
            if (*pos + 4 > avail) return -1;
            *pos += 4;
        }
    }
    if (mod == 1) {
        if (*pos >= avail) return -1;
        (*pos)++;
    } else if (mod == 2) {
        if (*pos + 4 > avail) return -1;
        *pos += 4;
    } else if (mod == 0 && rm == 5) {
        if (*pos + 4 > avail) return -1;
        *pos += 4;
    }
    return 0;
}

/* Conservative x86-64 instruction length decoder. Returns 0 on any form it
   cannot classify; callers reject such targets instead of guessing. */
static int yghv_inst_len(const uint8_t *p, size_t avail, int *rip_rel) {
    size_t pos = 0;
    int rex = 0;
    int prefixes = 0;
    uint8_t b, op;

    if (rip_rel)
        *rip_rel = 0;

    for (;;) {
        if (pos >= avail) return 0;
        b = p[pos];
        if (b >= 0x40 && b <= 0x4F) {
            if (rex) return 0;
            rex = b;   /* keep the REX byte; bit 3 = W (operand size) */
            pos++;
            continue;
        }
        if (b == 0x66 || b == 0x67 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26 || b == 0x64 ||
            b == 0x65) {
            if (++prefixes > 15) return 0;
            pos++;
            continue;
        }
        break;
    }
    if (pos >= avail) return 0;
    op = p[pos];
    pos++;

    if (op == 0x62 || op == 0xC4 || op == 0xC5)
        return 0;  /* EVEX/VEX prefixes: reject unknown forms */

    /* REV-048: DAA/DAS (0x27/0x2F) and far call/jmp (0x9A/0xEA) are invalid in
       x86-64; reject them instead of falling into the generic ModRM branch and
       mis-decoding. */
    if (op == 0x27 || op == 0x2F || op == 0x9A || op == 0xEA)
        return 0;

    if ((op >= 0x50 && op <= 0x5F) || (op >= 0x90 && op <= 0x9F) ||
        (op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF) ||
        op == 0x37 || op == 0x3F || op == 0x9B || op == 0xC3 || op == 0xC9 ||
        op == 0xCB || op == 0xCC || op == 0xCE || op == 0xCF ||
        op == 0xEC || op == 0xED || op == 0xEE || op == 0xEF ||
        op == 0xF4 || op == 0xF5 || op == 0xF8 || op == 0xF9 || op == 0xFA ||
        op == 0xFB || op == 0xFC || op == 0xFD) {
        return (int)pos;
    }
    if ((op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3) || op == 0xEB) {
        if (pos + 1 > avail) return 0;
        if (rip_rel) *rip_rel = 1;
        return (int)(pos + 1);
    }
    if (op == 0xE8 || op == 0xE9) {
        if (pos + 4 > avail) return 0;
        if (rip_rel) *rip_rel = 1;
        return (int)(pos + 4);
    }
    if (op >= 0xB0 && op <= 0xB7) {
        if (pos + 1 > avail) return 0;
        return (int)(pos + 1);
    }
    if (op >= 0xB8 && op <= 0xBF) {
        /* B8+rd: REX.W -> movabs r64, imm64 (8-byte imm); no REX.W -> mov
           r32, imm32 (4-byte imm).  Every Windows syscall stub begins with
           the no-REX `mov eax, imm32` form, so sizing it as imm64 was a
           wrong-boundary bug. */
        size_t imm = (rex & 0x08) ? 8 : 4;
        if (pos + imm > avail) return 0;
        return (int)(pos + imm);
    }
    if (op >= 0xA0 && op <= 0xA3) {
        size_t sz = (op & 1) ? 8 : 4;
        if (pos + sz > avail) return 0;
        return (int)(pos + sz);
    }
    if (op == 0xA8 || op == 0xA9) {
        size_t sz = (op == 0xA8) ? 1 : 4;
        if (pos + sz > avail) return 0;
        return (int)(pos + sz);
    }
    if (op == 0x68 || op == 0x6A) {
        size_t sz = (op == 0x68) ? 4 : 1;
        if (pos + sz > avail) return 0;
        return (int)(pos + sz);
    }
    if (op == 0xC2 || op == 0xCA) {
        if (pos + 2 > avail) return 0;
        return (int)(pos + 2);
    }
    if (op == 0xCD) {
        if (pos + 1 > avail) return 0;
        return (int)(pos + 1);
    }
    if (op == 0xE4 || op == 0xE5 || op == 0xE6 || op == 0xE7) {
        if (pos + 1 > avail) return 0;
        return (int)(pos + 1);
    }

    if (op == 0x0F) {
        uint8_t op2;
        if (pos >= avail) return 0;
        op2 = p[pos];
        pos++;
        if (op2 >= 0x80 && op2 <= 0x8F) {
            if (pos + 4 > avail) return 0;
            if (rip_rel) *rip_rel = 1;
            return (int)(pos + 4);
        }
        if (op2 == 0x05 || op2 == 0x07 || op2 == 0x08 || op2 == 0x09 ||
            op2 == 0x0B || op2 == 0x0D || op2 == 0x34 || op2 == 0x35 ||
            op2 == 0x77 || op2 == 0xA2 || (op2 >= 0xC8 && op2 <= 0xCF)) {
            return (int)pos;
        }
        if (op2 == 0x38 || op2 == 0x3A) {
            size_t after;
            uint8_t op3;
            if (pos >= avail) return 0;
            op3 = p[pos];
            pos++;
            (void)op3;
            /* `after` must point at the ModRM byte (after op3); previously it
               was captured before pos++ and decode_modrm started on the op3
               opcode itself (off-by-one) and RIP-relative detection probed the
               wrong byte. */
            after = pos;
            if (rip_rel && after < avail && (p[after] & 0xC7) == 0x05)
                *rip_rel = 1;
            if (yghv_decode_modrm(p, avail, &after) < 0) return 0;
            if (op2 == 0x3A) {
                if (after + 1 > avail) return 0;
                after++;
            }
            return (int)after;
        }
        if (op2 == 0x0F || op2 == 0xBA || op2 == 0xC0 || op2 == 0xC1 ||
            op2 == 0xC4 || op2 == 0xC5) {
            size_t after = pos;
            if (rip_rel && after < avail && (p[after] & 0xC7) == 0x05)
                *rip_rel = 1;
            if (yghv_decode_modrm(p, avail, &after) < 0) return 0;
            if (after + 1 > avail) return 0;
            return (int)(after + 1);
        }
        {
            size_t after = pos;
            if (rip_rel && after < avail && (p[after] & 0xC7) == 0x05)
                *rip_rel = 1;
            if (yghv_decode_modrm(p, avail, &after) < 0) return 0;
            return (int)after;
        }
    }

    if (op == 0x69 || op == 0x6B || op == 0x80 || op == 0x81 || op == 0x83 ||
        op == 0xC0 || op == 0xC1 || op == 0xC6 || op == 0xC7) {
        size_t after = pos;
        size_t imm = (op == 0x69 || op == 0x81 || op == 0xC7)
                         ? 4 : 1;
        if (rip_rel && after < avail && (p[after] & 0xC7) == 0x05)
            *rip_rel = 1;
        if (yghv_decode_modrm(p, avail, &after) < 0) return 0;
        if (after + imm > avail) return 0;
        return (int)(after + imm);
    }

    if (op == 0xF6 || op == 0xF7) {
        size_t after = pos;
        size_t imm = 0;
        /* Group-3: only /0 (test) has an immediate; not/neg/mul/imul/div/idiv
           (F6/F7 /2../7) do not. */
        if (after < avail && ((p[after] >> 3) & 7) == 0)
            imm = (op == 0xF7) ? 4 : 1;
        if (rip_rel && after < avail && (p[after] & 0xC7) == 0x05)
            *rip_rel = 1;
        if (yghv_decode_modrm(p, avail, &after) < 0) return 0;
        if (after + imm > avail) return 0;
        return (int)(after + imm);
    }

    {
        size_t after = pos;
        if (rip_rel && after < avail && (p[after] & 0xC7) == 0x05)
            *rip_rel = 1;
        if (yghv_decode_modrm(p, avail, &after) < 0) return 0;
        return (int)after;
    }
}

int yghv_protect_validate_hook_target(uint64_t func_va) {
    const uint8_t *p;
    size_t off = 0;
    size_t avail;

    if (!func_va)
        return -1;
    avail = HV_PAGE_SIZE - (func_va & (HV_PAGE_SIZE - 1));
    if (avail < YGHV_PROTECT_PATCH_MIN)
        return -1;
    p = (const uint8_t *)func_va;
    while (off < YGHV_PROTECT_PATCH_LEN) {
        int rip_rel = 0;
        int len = yghv_inst_len(p + off, avail - off, &rip_rel);
        if (len <= 0)
            return -1;
        if (rip_rel)
            return -1;
        off += (size_t)len;
        if (off >= YGHV_PROTECT_PATCH_MIN &&
            off <= YGHV_PROTECT_PATCH_LEN)
            return (int)off;
        if (off > YGHV_PROTECT_PATCH_LEN)
            return -1;
    }
    return -1;
}

NTSTATUS yghv_protect_install_hook(uint8_t hook_id, uint64_t func_va) {
    NTSTATUS st;
    ExAcquireFastMutex(&g_protect_lock);
    st = yghv_protect_install_hook_locked(hook_id, func_va);
    ExReleaseFastMutex(&g_protect_lock);
    yghv_hook_diag_flush();
    return st;
}

NTSTATUS yghv_protect_install_hook_locked(uint8_t hook_id, uint64_t func_va) {
    uint8_t *stub;
    uint8_t patch[YGHV_PROTECT_PATCH_LEN];
    uint64_t func_pa, page_va, page_pa;
    uint8_t *orig;
    uint8_t *wmap = NULL;
    PMDL wmdl = NULL;
    yghv_protect_page_t *pp;
    yghv_protect_hook_t *h;
    int patch_len;
    NTSTATUS st = STATUS_UNSUCCESSFUL;

    if (hook_id >= YGHV_PROTECT_MAX_HOOKS) return STATUS_INVALID_PARAMETER;
    h = &g_protect_hooks[hook_id];
    if (h->installed) return STATUS_ALREADY_COMMITTED;
    patch_len = yghv_protect_validate_hook_target(func_va);
    if (patch_len < 0) {
        LOG_ERROR("protect hook %u: invalid target va=0x%llx", hook_id, func_va);
        return STATUS_INVALID_PARAMETER;
    }

    func_pa = MmGetPhysicalAddress((PVOID)func_va).QuadPart;
    page_va = func_va & ~(HV_PAGE_SIZE - 1);
    page_pa = MmGetPhysicalAddress((PVOID)page_va).QuadPart;
    h->patch_len = (uint8_t)patch_len;
    RtlCopyMemory(h->original, (void *)func_va, h->patch_len);
    h->func_va = func_va;
    h->func_pa = func_pa;
    h->hook_id = hook_id;

    stub = (uint8_t *)ExAllocatePoolWithTag(NonPagedPool, HV_PAGE_SIZE,
        YGHV_TAG);
    if (!stub) return STATUS_INSUFFICIENT_RESOURCES;
    RtlZeroMemory(stub, HV_PAGE_SIZE);
    g_hook_stub_pages[hook_id] = stub;

    /* entry: push rax/rcx/rbx; compare current CR3 against every target
       slot's CR3 (unrolled), then jump to the original slot. Native callers
       are not in guest mode, so the decision must not depend on VMMCALL. */
    uint8_t *p = stub;
    int off = 0;
    int i;
    int je_pos[YGHV_PROTECT_MAX_TARGETS];
    p[off++]=0x50; p[off++]=0x51; p[off++]=0x53;   /* push rax,rcx,rbx */
    p[off++]=0x48; p[off++]=0x0F; p[off++]=0x20; p[off++]=0xD8; /* mov rax,cr3 */
    p[off++]=0x48; p[off++]=0x25;                  /* and rax,~0xFFF */
    p[off++]=0x00; p[off++]=0xF0; p[off++]=0xFF; p[off++]=0xFF;
    p[off++]=0x48; p[off++]=0xBB;                  /* movabs rbx,&targets */
    yghv_emit_u64(p+off, (uint64_t)&g_protect.targets[0]);
    off += 8;
    for (i = 0; i < YGHV_PROTECT_MAX_TARGETS; i++) {
        uint32_t disp = (uint32_t)(i * sizeof(yghv_protect_target_t) +
            offsetof(yghv_protect_target_t, cr3));
        p[off++]=0x48; p[off++]=0x8B; p[off++]=0x8B; /* mov rcx,[rbx+disp32] */
        p[off++]=(uint8_t)disp; p[off++]=(uint8_t)(disp >> 8);
        p[off++]=(uint8_t)(disp >> 16); p[off++]=(uint8_t)(disp >> 24);
        p[off++]=0x48; p[off++]=0x81; p[off++]=0xE1;
        p[off++]=0x00; p[off++]=0xF0; p[off++]=0xFF; p[off++]=0xFF;
        p[off++]=0x48; p[off++]=0x39; p[off++]=0xC1; /* cmp rax,rcx */
        je_pos[i] = off;
        p[off++]=0x74;                               /* je allow */
        p[off++]=0;
    }
    /* deny fall-through: pop and return deny_status */
    p[off++]=0x5B; p[off++]=0x59; p[off++]=0x58;
    p[off++]=0x48; p[off++]=0xB8;
    yghv_emit_u64(p+off, (uint64_t)&g_protect.config.deny_status);
    off += 8;
    p[off++]=0x8B; p[off++]=0x00;                   /* mov eax,[rax] */
    p[off++]=0xC3;                                  /* ret */
    while (off < 0x80)
        p[off++] = 0x90;
    for (i = 0; i < YGHV_PROTECT_MAX_TARGETS; i++) {
        int disp = 0x80 - (je_pos[i] + 2);
        p[je_pos[i] + 1] = (uint8_t)disp;
    }
    /* allow: pop and jump to original slot */
    p[off++]=0x5B; p[off++]=0x59; p[off++]=0x58;
    yghv_emit_rel32(p + off, (uint64_t)(p + off), (uint64_t)(stub + 0x90));
    off += 5;

    /* original slot at offset 0x90 */
    orig = stub + 0x90;
    RtlCopyMemory(orig, h->original, h->patch_len);
    /* jump back to func_va + patch_len after the copied original bytes */
    orig[h->patch_len] = 0x49; orig[h->patch_len+1] = 0xBB;
    yghv_emit_u64(orig + h->patch_len + 2, func_va + h->patch_len);
    orig[h->patch_len+10] = 0x41; orig[h->patch_len+11] = 0xFF;
    orig[h->patch_len+12] = 0xE3;                   /* jmp r11 */

    /* patch function entry: variable-length absolute jump -> stub */
    yghv_emit_abs_jmp(patch, h->patch_len, (uint64_t)stub);
    wmap = yghv_protect_map_writable_page(page_va, &wmdl);
    if (!wmap) {
        LOG_ERROR("protect hook %u: writable map of function page 0x%llx failed",
            hook_id, page_pa);
        yghv_hook_diag_mark("install:map", st);
        st = STATUS_UNSUCCESSFUL;
        goto fail;
    }
    st = svm_core_pause_residents_for_patch();
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect hook %u: patch rendezvous failed 0x%x", hook_id, st);
        yghv_hook_diag_mark("install:pause", st);
        goto fail;
    }
    RtlCopyMemory(wmap + (func_va & (HV_PAGE_SIZE - 1)), patch,
        h->patch_len);
    KeInvalidateRangeAllCaches((PVOID)func_va, h->patch_len);
    svm_core_resume_residents();

    /* write-protect the function's page in NPT */
    st = npt_split_2mb_to_4kb(&g_npt, page_pa);
    if (st) {
        LOG_ERROR("protect hook %u: split function page failed 0x%x",
            hook_id, st);
        yghv_hook_diag_mark("install:split", st);
        goto fail;
    }
    st = npt_set_page_perm(&g_npt, page_pa, NPT_PERM_PRESENT);
    if (st) {
        LOG_ERROR("protect hook %u: set function page perm failed 0x%x",
            hook_id, st);
        yghv_hook_diag_mark("install:perm", st);
        goto fail;
    }

    /* route writes through the Task 4 NPF policy and arm the page */
    st = yghv_protect_add_page_for_locked(&g_protect.targets[0], h->func_va);
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect hook %u: add function page failed 0x%x",
            hook_id, st);
        yghv_hook_diag_mark("install:addpage", st);
        goto fail;
    }
    pp = yghv_protect_find_page_locked(page_pa);
    if (!pp) {
        LOG_ERROR("protect hook %u: function page missing from table",
            hook_id);
        yghv_hook_diag_mark("install:missing", st);
        yghv_protect_remove_page_for_locked(&g_protect.targets[0], h->func_va);
        st = STATUS_UNSUCCESSFUL;
        goto fail;
    }
    st = yghv_protect_arm_page_locked(pp);
    if (st) {
        LOG_ERROR("protect hook %u: arm function page failed 0x%x",
            hook_id, st);
        yghv_hook_diag_mark("install:arm", st);
        yghv_protect_remove_page_for_locked(&g_protect.targets[0], h->func_va);
        goto fail;
    }

    h->installed = 1;
    LOG_ERROR("protect hook %u installed: va=0x%llx pa=0x%llx len=%u",
        hook_id, func_va, func_pa, h->patch_len);
    return STATUS_SUCCESS;

fail:
    yghv_hook_diag_mark("install:fail", st);
    npt_set_page_perm(&g_npt, page_pa, NPT_PERM_PRESENT | NPT_PERM_WRITABLE);
    for (i = 0; i < SVM_MAX_CORES; i++) {
        if (g_vcpus[i])
            g_vcpus[i]->npt_flush_pending = 1;
    }
    if (wmap) {
        /* REV-040/041: the patch may already be applied with residents resumed;
           re-pause before restoring the original bytes and freeing the stub so
           the guest cannot execute a torn instruction or a freed stub. */
        NTSTATUS pst = svm_core_pause_residents_for_patch();
        RtlCopyMemory(wmap + (func_va & (HV_PAGE_SIZE - 1)), h->original,
            h->patch_len);
        KeInvalidateRangeAllCaches((PVOID)func_va, h->patch_len);
        if (NT_SUCCESS(pst))
            svm_core_resume_residents();
    }
    yghv_protect_unmap_writable_page(wmdl, wmap);
    if (g_hook_stub_pages[hook_id]) {
        ExFreePoolWithTag(g_hook_stub_pages[hook_id], YGHV_TAG);
        g_hook_stub_pages[hook_id] = NULL;
    }
    h->patch_len = 0;
    return st;
}

NTSTATUS yghv_protect_remove_hook(uint8_t hook_id) {
    NTSTATUS st;
    ExAcquireFastMutex(&g_protect_lock);
    st = yghv_protect_remove_hook_locked(hook_id);
    ExReleaseFastMutex(&g_protect_lock);
    yghv_hook_diag_flush();
    return st;
}

NTSTATUS yghv_protect_remove_hook_locked(uint8_t hook_id) {
    yghv_protect_hook_t *h;
    uint8_t *wmap = NULL;
    PMDL wmdl = NULL;
    uint64_t page_pa;
    NTSTATUS st = STATUS_UNSUCCESSFUL;
    if (hook_id >= YGHV_PROTECT_MAX_HOOKS) return STATUS_INVALID_PARAMETER;
    h = &g_protect_hooks[hook_id];
    if (!h->installed) return STATUS_NOT_FOUND;

    page_pa = MmGetPhysicalAddress(
        (PVOID)(h->func_va & ~(HV_PAGE_SIZE - 1))).QuadPart;
    wmap = yghv_protect_map_writable_page(
        h->func_va & ~(HV_PAGE_SIZE - 1), &wmdl);
    if (!wmap) {
        LOG_ERROR(
            "protect remove hook %u: writable map of function page 0x%llx failed",
            hook_id, page_pa);
        yghv_hook_diag_mark("remove:map", st);
        return STATUS_UNSUCCESSFUL;
    }

    /* remove the page from the NPF policy and restore NPT writable first */
    st = yghv_protect_remove_page_for_locked(&g_protect.targets[0], h->func_va);
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect remove hook %u: remove_page failed 0x%x",
            hook_id, st);
        yghv_hook_diag_mark("remove:removepage", st);
        yghv_protect_unmap_writable_page(wmdl, wmap);
        return st;
    }

    st = svm_core_pause_residents_for_patch();
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("protect remove hook %u: patch rendezvous failed 0x%x",
            hook_id, st);
        yghv_hook_diag_mark("remove:pause", st);
        /* REV-038: still restore the original bytes and clear the hook so a
           transient pause failure cannot strand the function permanently
           patched to a stub.  pause_residents_for_patch already resumed
           residents on timeout; restoring under the un-paused guest is
           best-effort (the REV-001 lock/barrier redesign removes this race). */
        RtlCopyMemory(wmap + (h->func_va & (HV_PAGE_SIZE - 1)), h->original,
            h->patch_len);
        KeInvalidateRangeAllCaches((PVOID)h->func_va, h->patch_len);
        yghv_protect_unmap_writable_page(wmdl, wmap);
        if (g_hook_stub_pages[hook_id]) {
            ExFreePoolWithTag(g_hook_stub_pages[hook_id], YGHV_TAG);
            g_hook_stub_pages[hook_id] = NULL;
        }
        h->installed = 0;
        h->patch_len = 0;
        return st;
    }
    RtlCopyMemory(wmap + (h->func_va & (HV_PAGE_SIZE - 1)), h->original,
        h->patch_len);
    KeInvalidateRangeAllCaches((PVOID)h->func_va, h->patch_len);
    svm_core_resume_residents();
    yghv_protect_unmap_writable_page(wmdl, wmap);
    if (g_hook_stub_pages[hook_id]) {
        ExFreePoolWithTag(g_hook_stub_pages[hook_id], YGHV_TAG);
        g_hook_stub_pages[hook_id] = NULL;
    }
    h->installed = 0;
    h->patch_len = 0;
    LOG_ERROR("protect hook %u removed", hook_id);
    return STATUS_SUCCESS;
}

uint64_t yghv_protect_on_hook_query(uint8_t hook_id, uint64_t accessor_cr3) {
    uint64_t result;
    ExAcquireFastMutex(&g_protect_lock);
    if (hook_id >= YGHV_PROTECT_MAX_HOOKS || !g_protect_hooks[hook_id].installed) {
        result = YGHV_STATUS_INVALID;
    } else if (yghv_protect_is_target_cr3_locked(accessor_cr3)) {
        result = YGHV_STATUS_OK;
    } else {
        LOG_ERROR("protect hook %u denied cr3=0x%llx", hook_id, accessor_cr3);
        result = YGHV_STATUS_DENIED;
    }
    ExReleaseFastMutex(&g_protect_lock);
    return result;
}

uint64_t yghv_protect_find_func_pattern(PCWSTR name_hint, uint8_t *pat, SIZE_T pat_len) {
    UNICODE_STRING name;
    (void)pat; (void)pat_len;
    if (!name_hint) return 0;
    RtlInitUnicodeString(&name, name_hint);
    return (uint64_t)MmGetSystemRoutineAddress(&name);
}

/* 9.152: expose the generated stub page VA so main.c can map it into the
   dedicated guest CR3 (the guest calls the hooked dummy -> jumps to the stub). */
uint64_t yghv_protect_get_hook_stub_va(uint8_t hook_id) {
    if (hook_id >= YGHV_PROTECT_MAX_HOOKS)
        return 0;
    return (uint64_t)g_hook_stub_pages[hook_id];
}
