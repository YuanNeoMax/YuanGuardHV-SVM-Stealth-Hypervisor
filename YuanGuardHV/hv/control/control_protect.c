/*
 * control_protect.c -- 2026-12-26 M6 拆分：protect 域 IOCTL 处理器从 control_device.c 迁出（函数整体搬迁，签名不变）。
 * 包含：set_target/get_target/add_page/remove_page/start_protect/stop_protect/get_state/get_pages/
 * get_hooks/get_targets/get_lasthit/clear/set_config/get_config/install_hook/remove_hook/
 * add_page_for_pid/remove_page_for_pid/set_fake_mode/set_fake_tlb/set_sync/pte_probe。
 * 迁移约束：g_protect 对齐与 *_bare 状态所有权不变；仅移动定义位置，不改任何调用点；
 * 回复契约（info 字段语义、out 布局）不变，以 ioctl_buffer_size.ps1/ioctl_output_bounds.ps1/ioctl_parity.ps1 为准。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include "common/control_ioctl.h"
#include "common/protect.h"
#include "common/mem_pte.h"
#include "common/yghv_nt.h"
#include "debug.h"

extern yghv_protect_state_t g_protect;
extern FAST_MUTEX g_protect_lock;
extern yghv_protect_hook_t g_protect_hooks[YGHV_PROTECT_MAX_HOOKS];

NTSTATUS yghv_ctl_op_set_target(yghv_ctl_req_t *r) {
    yghv_ioctl_set_target_t *in = (yghv_ioctl_set_target_t *)r->buf;
    if (r->in_len < sizeof(*in)) return STATUS_BUFFER_TOO_SMALL;
    return yghv_protect_set_target(in->pid);
}

NTSTATUS yghv_ctl_op_get_target(yghv_ctl_req_t *r) {
    yghv_protect_target_info_t *out = (yghv_protect_target_info_t *)r->buf;
    if (r->out_len < sizeof(*out)) return STATUS_BUFFER_TOO_SMALL;
    yghv_protect_get_target(&out->active, &out->pid, &out->cr3,
        &out->page_count, &out->hook_count);
    r->info = sizeof(*out);
    return STATUS_SUCCESS;
}

NTSTATUS yghv_ctl_op_add_page(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_va_t *in = (yghv_ioctl_va_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_add_page_for(caller_cr3, in->target_va);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_remove_page(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_va_t *in = (yghv_ioctl_va_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_remove_page_for(caller_cr3, in->target_va);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_start_protect(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    status = yghv_protect_start();
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_stop_protect(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    status = yghv_protect_stop();
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_get_state(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_state_t *out = (yghv_ioctl_state_t *)buf;
    ULONG active, pid, page_count;
    if (out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    yghv_protect_get_state(&active, &pid, &page_count);
    out->active = active;
    out->pid = pid;
    out->page_count = page_count;
    info = sizeof(*out);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_get_pages(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_pages_info_t *out = (yghv_protect_pages_info_t *)buf;
    /*
     * 9.748: THE BUFFER CHECK USES THE OLD, SHORTER SIZE ON PURPOSE.
     *
     * The reply grew four ULONGs at the tail. If this compared against
     * sizeof(*out) as it used to, every client built before 9.748 would start
     * getting STATUS_BUFFER_TOO_SMALL -- a working query turned into a refusal
     * for a reason the caller cannot act on. The old prefix is still valid, so
     * the minimum is the prefix, and the appended fields are filled only when
     * out_len proves the room exists.
     */
    if (in_len < YGHV_PROTECT_PAGES_INFO_V1_BYTES ||
        out_len < YGHV_PROTECT_PAGES_INFO_V1_BYTES) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (out->count > YGHV_PROTECT_MAX_PAGES)
        out->count = YGHV_PROTECT_MAX_PAGES;
    yghv_protect_get_pages_info(out);
    if (out_len >= sizeof(*out)) {
        uint32_t listed = 0, cap = 0;
        uint64_t refused = 0;
        yghv_protect_armed_mirror_stats(&listed, &cap, &refused);
        out->armed_mirror_listed = listed;
        out->armed_mirror_cap = cap;
        out->armed_mirror_refused_lo = (ULONG)(refused & 0xFFFFFFFFull);
        out->armed_mirror_refused_hi = (ULONG)(refused >> 32);
        info = sizeof(*out);
    } else {
        /* Old-size caller: the prefix is what it asked for. */
        info = YGHV_PROTECT_PAGES_INFO_V1_BYTES;
    }
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_get_hooks(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_hooks_info_t *out = (yghv_protect_hooks_info_t *)buf;
    if (in_len < sizeof(*out) || out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (out->count > YGHV_PROTECT_MAX_HOOKS)
        out->count = YGHV_PROTECT_MAX_HOOKS;
    yghv_protect_get_hooks_info(out);
    info = sizeof(*out);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_get_targets(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_targets_info_t *out =
        (yghv_protect_targets_info_t *)buf;
    if (in_len < sizeof(*out) || out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (out->count > YGHV_PROTECT_MAX_TARGETS)
        out->count = YGHV_PROTECT_MAX_TARGETS;
    yghv_protect_get_targets_info(out);
    info = sizeof(*out);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_get_lasthit(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.258 (206-C3): control-plane read of the last protection hit
     * (exact faulting gpa recorded at ALLOW/DENY verdict time). The
     * getter lives in the vendored 206 TU — default builds have no
     * case here (unknown-code path). */
    UINT64 *out = (UINT64 *)buf;
    if (out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    { extern UINT64 yghv_hv_last_hit(void); *out = yghv_hv_last_hit(); }
    info = sizeof(*out);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_clear(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    status = yghv_protect_clear();
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_set_config(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_config_t *in = (yghv_protect_config_t *)buf;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_set_config(in);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_get_config(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_config_t *out = (yghv_protect_config_t *)buf;
    if (out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    yghv_protect_get_config(out);
    info = sizeof(*out);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_install_hook(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_install_hook_info_t *in =
        (yghv_protect_install_hook_info_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    uint64_t va;
    BOOLEAN terminated = FALSE;
    ULONG i;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in->hook_id >= YGHV_PROTECT_MAX_HOOKS) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (!yghv_protect_is_target_cr3(caller_cr3)) {
        status = yghv_protect_set_target(
            (uint32_t)(ULONG_PTR)yghv_proc_id(req_proc));
        if (!NT_SUCCESS(status))
    r->info = info;
    return status;
    }
    for (i = 0; i < 64; i++) {
        if (in->name[i] == 0) {
            terminated = TRUE;
            break;
        }
    }
    if (!terminated) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    va = in->func_va;
    if (!va)
        va = yghv_protect_find_func_pattern(in->name, NULL, 0);
    if (!va) {
        status = STATUS_NOT_FOUND;
    r->info = info;
    return status;
    }
    status = yghv_protect_install_hook((uint8_t)in->hook_id, va);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_remove_hook(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_remove_hook_info_t *in =
        (yghv_protect_remove_hook_info_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in->hook_id >= YGHV_PROTECT_MAX_HOOKS) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (!yghv_protect_is_target_cr3(caller_cr3)) {
        status = STATUS_ACCESS_DENIED;
    r->info = info;
    return status;
    }
    status = yghv_protect_remove_hook((uint8_t)in->hook_id);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_add_page_for_pid(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 206-C4: cross-process arm — the caller is the external controller;
     * the target slot is resolved by pid, not by the caller's CR3. Both
     * handlers live in protect.c (always compiled) — no 206 gating here,
     * a default-build LNK2019 is the failure mode gating avoids. */
    yghv_ioctl_va_pid_t *in = (yghv_ioctl_va_pid_t *)buf;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_add_page_for_pid(in->pid, in->target_va);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_remove_page_for_pid(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_va_pid_t *in = (yghv_ioctl_va_pid_t *)buf;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_remove_page_for_pid(in->pid, in->target_va);
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_set_fake_mode(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.275 (C6): shadow fake-write mode for foreign KERNEL writes
     * (cpl=0, non-target CR3). Default OFF. Dual mode: 4-byte input sets
     * the flag; zero-length input reads diagnostics {mode, attempts, ok,
     * last_reject} (9.277). */
    if (in_len == 0 && out_len >= 40) {
        UINT64 *out = (UINT64 *)buf;
        yghv_protect_fake_diag(out);
        info = 40;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(yghv_ioctl_fake_mode_t)) {
        yghv_ioctl_fake_mode_t *in = (yghv_ioctl_fake_mode_t *)buf;
        yghv_protect_fake_mode_set(in->enable ? 1 : 0);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_set_fake_tlb(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.297 (A'): runtime TLB-flush strategy for the fake-write path.
     * Zero-length input = read back {mode, times_consulted}. 4-byte input
     * sets the mode (0..3). See protect.c for the strategy table. */
    if (in_len == 0 && out_len >= 16) {
        UINT64 *out = (UINT64 *)buf;
        out[0] = (UINT64)yghv_protect_fake_tlb_get();
        out[1] = (UINT64)yghv_protect_fake_tlb_seen();
        info = 16;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG)) {
        ULONG *in = (ULONG *)buf;
        yghv_protect_fake_tlb_set((int)in[0]);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_set_sync(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.299 (C line): sync guard — snapshot + poll, no NPT flip.
     * Zero-length input reads {mode, polls, hits, interval_ms, running, pages}.
     * 8-byte input {ULONG enable, ULONG interval_ms} sets them. */
    if (in_len == 0 && out_len >= 64) {
        UINT64 *out = (UINT64 *)buf;
        yghv_protect_sync_diag(out);
        info = 64;
    r->info = info;
    return status;
    }
    if (in_len >= 8) {
        ULONG *in = (ULONG *)buf;
        yghv_protect_sync_set_interval((int)in[1]);
        /* Master switch; per-page snapshots are taken inside the setter. */
        yghv_protect_sync_mode_set(in[0] ? 1 : 0);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_pte_probe(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 1 (2026-10-11): exercise the hand-rolled page-table walk.
     * Read: {ULONG pid, ULONG pad, ULONG_PTR va} -> 16 qwords of result.
     * Write: zero-length input -> reset the walk statistics.
     * Nothing is read from the target process — this only translates.
     *
     * METHOD_BUFFERED shares ONE SystemBuffer between input and output,
     * so the reply overwrites the request as it is written. Everything we
     * still need (pid, va) must be read out BEFORE the first store. */
    if (in_len == 0) {
        yghv_pte_stats_reset();
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.693: the length must be EXACTLY the probe request.
     *
     * A 32-byte request from a client that meant to talk to a different
     * device function used to be accepted here, and this handler would
     * answer its own question with the other request's fields -- pid 5's
     * CR3 and the VA echoed back, read as procs and tables. Refusing the
     * shape turns a wrong question into an error instead of an answer.
     */
    if (in_len != sizeof(yghv_ioctl_pte_probe_t)) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (out_len >= YGHV_PTE_PROBE_OUT_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_pte_probe_t *req = (yghv_ioctl_pte_probe_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        PEPROCESS proc = NULL;
        uint64_t cr3 = 0;
        uint32_t req_pid = req->pid;          /* read BEFORE any store */
        uint64_t req_va  = (uint64_t)req->va; /* ditto */
        yghv_pte_info_t pi;
        yghv_pte_stats_t st;
        NTSTATUS lst;

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        RtlZeroMemory(&pi, sizeof(pi));
        if (NT_SUCCESS(lst) && proc) {
            /* KPROCESS.DirectoryTableBase is at offset 0x028 on 19045 —
             * the same offset the protect path uses (protect.c set_target). */
            cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);
            yghv_pte_walk(cr3, req_va, &pi);
        }

        out[0] = pi.pa ? 1 : 0;
        out[1] = cr3;
        out[2] = req_va;
        out[3] = pi.pa;
        out[4] = pi.page_base;
        out[5] = pi.page_size;
        out[6] = (UINT64)pi.kind;
        out[7] = (UINT64)pi.levels;
        out[8] = ((UINT64)pi.present)
               | ((UINT64)pi.writable  << 1)
               | ((UINT64)pi.user      << 2)
               | ((UINT64)pi.accessed  << 3)
               | ((UINT64)pi.dirty     << 4)
               | ((UINT64)pi.nx        << 5)
               | ((UINT64)pi.global    << 6);
        yghv_pte_stats_get(&st);
        out[9]  = st.walks;       out[10] = st.hit_4k;
        out[11] = st.hit_2m;      out[12] = st.hit_1g;
        out[13] = st.not_present; out[14] = st.bad_cr3;
        out[15] = st.table_reads;

        if (NT_SUCCESS(lst) && proc)
            ObDereferenceObject(proc);
        info = YGHV_PTE_PROBE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}