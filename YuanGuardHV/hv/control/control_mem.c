/*
 * control_mem.c -- 2026-12-26 M6 拆分：mem 域 IOCTL 处理器从 control_device.c 迁出（函数整体搬迁，签名不变）。
 * 包含：mem_write/mem_engine/mem_bench/mem_scan/selfmap/cache/win/sentry/pa/guest_start/virt_counts/
 * handler_cost/exit_codes/exitmask/pa_to_section/mem_scan_rev。
 * 迁移约束：g_protect 对齐与 *_bare 状态所有权不变；仅移动定义位置，不改任何调用点；
 * 回复契约（info 字段语义、out 布局）不变，以 ioctl_buffer_size.ps1/ioctl_output_bounds.ps1/ioctl_parity.ps1 为准。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include "common/control_ioctl.h"
#include "common/protect.h"
#include "common/mem_engine.h"
#include "common/mem_cache.h"
#include "common/mem_pte.h"
#include "common/mem_selfmap.h"
#include "common/mem_pa.h"
#include "mem/mem_bench.h"
#include "common/yghv_sentry.h"
#include "features/yghv_sections.h"
#include "common/yghv_win.h"
#include "debug.h"

/* 2026-12-26 M6 拆分: yghv_hv_* extern 声明，原在 control_device.c 头部。 */
extern int    yghv_hv_bp_int3_intercept(UINT32 on);
extern int    yghv_hv_bp_int3_intercept_get(void);
extern int    yghv_hv_bp_int3_apply_all(void);
extern int    yghv_hv_tsc_offset_set(UINT64 offset);
extern UINT64 yghv_hv_tsc_offset_get(void);
extern int    yghv_hv_tsc_freeze(UINT32 on, UINT64 cr3, UINT32 max_ms);
extern void   yghv_hv_tsc_stats(UINT64 *out);
extern int    yghv_hv_tsc_armed(void);
extern void   yghv_hv_tsc_probe(UINT64 *out);
extern void     yghv_npt_pa_range(UINT64 *lo, UINT64 *hi);
extern int      yghv_npt_is_our_page(UINT64 pa);
extern UINT64   yghv_npt_alloc_count(void);
extern UINT64   yghv_ut_page_pa(void);
extern UINT32   yghv_ut_last_step(void);
extern UINT64   yghv_ut_last_value(void);
extern int    yghv_hv_cpuid_view_set(UINT32 level);
extern void   yghv_hv_cpuid_view_stats(UINT64 *out);
extern UINT64 yghv_hv_last_hit(void);
extern LONG   yghv_hv_apply_extra_intercepts(VOID);
extern VOID   yghv_hv_set_extra_intercepts(UINT32 m1, UINT32 m2);
extern VOID   yghv_hv_get_extra_intercepts(UINT32 *m1, UINT32 *m2);
extern LONG   yghv_hv_exit_codes_observed(VOID);
extern void   yghv_hv_guest_start_record(UINT64 *ripSet, UINT64 *rspSet, UINT64 *firstExitRip, UINT64 *realMode, UINT64 *writers, UINT64 *exitTaken);
extern void   yghv_hv_guest_start_reset(VOID);
extern LONG   yghv_hv_guest_state(UINT64 *out);
extern void   yghv_hv_handler_tsc_read(UINT64 *total, UINT64 *count);
extern void   yghv_hv_handler_tsc_reset(VOID);
extern UINT32 yghv_hv_preset_quiet_m1(VOID);
extern UINT32 yghv_hv_preset_quiet_m2(VOID);
extern UINT32 yghv_hv_preset_full_m1(VOID);
extern UINT32 yghv_hv_preset_full_m2(VOID);
extern UINT32 yghv_hv_preset_events_m1(VOID);
extern UINT32 yghv_hv_preset_events_m2(VOID);
extern UINT32 yghv_hv_preset_host_m1(VOID);
extern UINT32 yghv_hv_preset_host_m2(VOID);
extern void   yghv_hv_virtualize_counts(UINT64 *entries, UINT64 *early, UINT64 *secondPass, UINT64 *disagrees);
extern LONG64 yghv_hv_vmmcalls_count(VOID);
extern int    yghv_hv_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask);
extern PVOID  yghv_pa_driver_start(void);
extern uint32_t yghv_pa_driver_size(void);
extern void   yghv_hv_cpuid_view_stats(UINT64 *out);

extern yghv_protect_state_t g_protect;
extern FAST_MUTEX g_protect_lock;

NTSTATUS yghv_ctl_op_mem_write(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 3 (2026-10-11): typed cross-process access via either engine.
     *
     * METHOD_BUFFERED shares ONE SystemBuffer, so the header is saved to
     * a local BEFORE any store — writing the reply would otherwise
     * clobber the request fields we still need (the bug hit in Phase 1).
     *
     * MEM_READ reply: 8-qword header, then the payload.
     * MEM_WRITE reply: 8-qword header only. */
    if (in_len >= sizeof(yghv_ioctl_mem_req_t) &&
        out_len >= YGHV_MEM_HDR_BYTES) {
        yghv_ioctl_mem_req_t *req = (yghv_ioctl_mem_req_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG  req_pid    = req->pid;
        ULONG  req_type   = req->type;
        ULONG  req_count  = req->count;
        ULONG  req_engine = req->engine;
        ULONG_PTR req_va  = req->va;
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        SIZE_T want, done = 0;
        yghv_engine_t used = YGHV_ENGINE_AUTO;
        BOOLEAN is_read = (code == IOCTL_YGHV_MEM_READ);

        /* Payload size: fixed types derive it; strings/bytes take count. */
        if (req_type == YGHV_T_STR_ASCII || req_type == YGHV_T_STR_UTF8 ||
            req_type == YGHV_T_BYTES) {
            want = req_count;
        } else if (req_type == YGHV_T_STR_UTF16) {
            want = (SIZE_T)req_count * 2;
        } else {
            want = (SIZE_T)yghv_mem_type_size(req_type) * req_count;
        }
        if (want == 0 || want > YGHV_MEM_MAX_PAYLOAD) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || !proc) {
            out[0] = 0; out[1] = 0; out[2] = 0;
            out[3] = req_type; out[4] = req_count; out[5] = YGHV_MEM_HDR_BYTES;
            out[6] = 0; out[7] = 0;
            info = YGHV_MEM_HDR_BYTES;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        /* Engine 0 means "use the current selection" — do NOT overwrite
         * it with AUTO, or a mem-engine <sel> set earlier in the session
         * would be undone by the very next read/write. Only an explicit
         * 1/2/3 in the request overrides for this call. */
        /* 9.326 FIX: the condition used to be `req_engine <= SELFMAP`,
         * which is true for 0 as well — so every read and write carrying
         * the default (0) called set(AUTO) and silently undid an earlier
         * `mem-engine pte`. That is why bp_add saw a non-PTE engine right
         * after the user selected one: a single baseline read reset it.
         * AUTO must mean "keep what is selected", exactly as the comment
         * above says. */
        if (req_engine != YGHV_ENGINE_AUTO &&
            req_engine <= YGHV_ENGINE_PTE_SELFMAP)
            yghv_mem_engine_set((yghv_engine_t)req_engine);

        if (is_read) {
            /* Read the payload into a stack staging area first: the reply
             * header is written into the same buffer. */
            UCHAR stage[YGHV_MEM_MAX_PAYLOAD];
            if (want > sizeof(stage)) {
                ObDereferenceObject(proc);
                status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
            }
            lst = yghv_mem_read(proc, (uint64_t)req_va, stage, want, &done, &used);
            out[0] = NT_SUCCESS(lst) ? 1 : 0;
            out[1] = (UINT64)used;
            out[2] = (UINT64)done;
            out[3] = req_type;
            out[4] = req_count;
            out[5] = YGHV_MEM_HDR_BYTES;
            out[6] = NT_SUCCESS(lst) ? 0 : (UINT64)lst;
            out[7] = 0;
            if (NT_SUCCESS(lst) && done) {
                if (out_len >= YGHV_MEM_HDR_BYTES + done)
                    RtlCopyMemory((UCHAR *)buf + YGHV_MEM_HDR_BYTES, stage, done);
                else
                    done = 0;
            }
            info = (ULONG)(YGHV_MEM_HDR_BYTES + done);
        } else {
            UCHAR stage[YGHV_MEM_MAX_PAYLOAD];
            if (want > sizeof(stage) || in_len < YGHV_MEM_HDR_BYTES + want) {
                ObDereferenceObject(proc);
                status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
            }
            RtlCopyMemory(stage, (UCHAR *)buf + YGHV_MEM_HDR_BYTES, want);
            lst = yghv_mem_write(proc, (uint64_t)req_va, stage, want, &done, &used);
            out[0] = NT_SUCCESS(lst) ? 1 : 0;
            out[1] = (UINT64)used;
            out[2] = (UINT64)done;
            out[3] = req_type;
            out[4] = req_count;
            out[5] = YGHV_MEM_HDR_BYTES;
            out[6] = NT_SUCCESS(lst) ? 0 : (UINT64)lst;
            out[7] = 0;
            info = YGHV_MEM_HDR_BYTES;
        }

        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_mem_engine(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 3: engine selection + diagnostics.
     * Zero-length input = reset stats; 4-byte input = set selection. */
    if (in_len == 0 && out_len >= YGHV_MEM_ENGINE_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_mem_stats_t ms;
        yghv_pa_stats_t ps;

        yghv_mem_stats_get(&ms);
        yghv_pa_stats_get(&ps);
        out[0]  = (UINT64)yghv_mem_engine_get();
        out[1]  = ms.api_reads;       out[2]  = ms.api_writes;
        out[3]  = ms.api_fail;
        out[4]  = ms.pte_reads;       out[5]  = ms.pte_writes;
        out[6]  = ms.pte_fail;
        out[7]  = ms.fallbacks;
        out[8]  = ms.auto_choices_api; out[9] = ms.auto_choices_pte;
        out[10] = ps.reads;           out[11] = ps.reads_failed;
        out[12] = ps.writes;          out[13] = ps.writes_failed;
        out[14] = ps.bytes_read;      out[15] = ps.map_failures;
        /* Engine B write-failure breakdown (added after a wrong mapping
         * API made every B write fall back silently). */
        out[16] = ms.pte_wfail_irql;
        out[17] = ms.pte_wfail_walk;
        out[18] = ms.pte_wfail_pa;
        info = YGHV_MEM_ENGINE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG) && in_len < sizeof(yghv_ioctl_mem_req_t)) {
        ULONG sel = *(ULONG *)buf;
        if (sel > YGHV_ENGINE_PTE_SELFMAP)
            sel = YGHV_ENGINE_AUTO;
        yghv_mem_engine_set((yghv_engine_t)sel);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len == 0) {
        yghv_mem_stats_reset();
        yghv_pa_stats_reset();
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_mem_bench(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.449 (Tier 1.5): Engine A vs Engine B on the same range.
     *
     * PASSIVE_LEVEL only: yghv_mem_bench allocates a page buffer and calls
     * MmCopyVirtualMemory, neither of which is legal at DISPATCH.
     */
    if (in_len >= sizeof(yghv_ioctl_bench_req_t) &&
        out_len >= YGHV_BENCH_OUT_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_bench_req_t *req = (yghv_ioctl_bench_req_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG req_pid = req->pid;
        ULONG req_pat = req->pat_len;
        ULONG req_budget = req->page_budget;
        ULONG_PTR req_start = req->range_start;
        ULONG_PTR req_end = req->range_end;
        UCHAR pat[64], msk[64];
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        yghv_bench_result_t bres;

        /* Copy the pattern out of the shared buffer BEFORE writing any
         * reply: METHOD_BUFFERED gives input and output the same memory, so
         * a reply store would overwrite the request (the note at the top of
         * this file's MEM_READ handler exists because this was learned once
         * already). */
        RtlCopyMemory(pat, req->pattern, 64);
        RtlCopyMemory(msk, req->mask, 64);

        if (req_pat == 0 || req_pat > 64) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }
        if (req_start >= req_end) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || proc == NULL) {
            status = STATUS_INVALID_CID;
    r->info = info;
    return status;
        }

        if (!yghv_mem_bench(proc, (uint64_t)req_start, (uint64_t)req_end,
                            pat, msk, req_pat, (uint64_t)req_budget, &bres)) {
            ObDereferenceObject(proc);
            status = STATUS_UNSUCCESSFUL;
    r->info = info;
    return status;
        }

        ObDereferenceObject(proc);

        out[0] = bres.a_cycles;
        out[1] = bres.a_reads;
        out[2] = bres.a_bytes;
        out[3] = bres.a_hits;
        out[4] = bres.b_cycles;
        out[5] = bres.b_reads;
        out[6] = bres.b_bytes;
        out[7] = bres.b_hits;
        out[8] = bres.pages_visited;
        out[9] = bres.speedup_x100;
        /*
         * 9.449: the CR3 the walk actually used.
         *
         * The first two runs reported `pages visited = 0` alongside a 26,594x
         * "speedup" - an artefact, because B had done no work and the timing
         * could not tell the difference between "fast" and "idle". Exposing the
         * CR3 lets a caller see WHY the walk found nothing: 0 means we could not
         * read the target's DTB at all.
         */
        out[10] = bres.walk_cr3;
        info = YGHV_BENCH_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_mem_scan(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 4 (2026-10-11): page-table driven signature scan. */
    if (in_len >= sizeof(yghv_ioctl_scan_req_t) &&
        out_len >= YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_scan_req_t *req = (yghv_ioctl_scan_req_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG req_pid = req->pid;
        ULONG req_pat = req->pat_len;
        ULONG req_max = req->max_results;
        ULONG req_flags = req->flags;
        ULONG_PTR req_start = req->range_start;
        ULONG_PTR req_end   = req->range_end;
        ULONG64 req_align   = req->align;
        UCHAR pat[64], msk[64];
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        uint32_t max_va, found;
        uint64_t *hits = NULL;
        uint64_t pr = 0, psk = 0, bs = 0;

        if (req_pat == 0 || req_pat > 64) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }
        RtlCopyMemory(pat, req->pattern, 64);
        RtlCopyMemory(msk, req->mask, 64);

        /* How many VAs fit after the header? */
        max_va = (ULONG)((out_len - YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64)) /
                         sizeof(UINT64));
        if (req_max && req_max < max_va)
            max_va = req_max;
        if (max_va == 0) {
            status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
        }

        if (!req_start)
            req_start = (ULONG_PTR)YGHV_USER_VA_MIN;
        if (!req_end)
            req_end = (ULONG_PTR)YGHV_USER_VA_MAX;

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || !proc) {
            out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 0; out[4] = 0;
            info = YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        hits = (uint64_t *)ExAllocatePoolWithTag(
            NonPagedPoolNx, (SIZE_T)max_va * sizeof(uint64_t), 'TSHS');
        if (hits) {
            found = yghv_mem_scan(proc, (uint64_t)req_start, (uint64_t)req_end,
                                  pat, msk, req_pat, (uint64_t)req_align,
                                  req_flags, hits, max_va, &pr, &psk, &bs);
            out[0] = 1;
            out[1] = (UINT64)found;
            out[2] = pr;
            out[3] = psk;
            out[4] = bs;
            if (found) {
                RtlCopyMemory(out + YGHV_SCAN_OUT_HDR_QWORDS, hits,
                              (SIZE_T)found * sizeof(uint64_t));
            }
            info = (ULONG)(YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64) +
                           (SIZE_T)found * sizeof(uint64_t));
            ExFreePoolWithTag(hits, 'TSHS');
        } else {
            out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 0; out[4] = 0;
            info = YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64);
        }
        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_selfmap(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 2b (2026-10-11): self-built physical mapping window.
     *   in_len == 0            -> read diagnostics (11 qwords)
     *   in_len >= 4 {ULONG op} -> 0 stop, 1 init, 2 reset stats
     *
     * init/stop are PASSIVE_LEVEL operations (reserve VA, lock MDL,
     * map) so they belong here rather than in the island. */
    if (in_len == 0 && out_len >= YGHV_SELFMAP_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_selfmap_stats_t ss;
        yghv_selfmap_stats_get(&ss);
        out[0]  = (UINT64)(yghv_selfmap_ready() ? 1 : 0);
        out[1]  = yghv_selfmap_window_va();
        out[2]  = ss.inits;
        out[3]  = ss.retargets;
        out[4]  = ss.reads;
        out[5]  = ss.writes;
        out[6]  = ss.failures;
        out[7]  = ss.tlb_flushes;
        out[8]  = (UINT64)yghv_mem_engine_get();
        out[9]  = 0;
        out[10] = 0;
        info = YGHV_SELFMAP_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG)) {
        ULONG op = *(ULONG *)buf;
        if (op == 1) {
            status = yghv_selfmap_init() ? STATUS_SUCCESS
                                         : STATUS_UNSUCCESSFUL;
    r->info = info;
    return status;
        }
        if (op == 0) {
            yghv_selfmap_stop();
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        if (op == 2) {
            yghv_selfmap_stats_reset();
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_cache(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 4.7: cache behaviour control.
     * Zero-length input = diagnostics.
     * 32-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     *   op 0 = set(gpa, mode)    op 1 = set_alt(gpa, mode)
     *   op 2 = reset(gpa) */
    if (in_len == 0 && out_len >= 6 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_cache_stats_t cs;
        yghv_cache_stats_get(&cs);
        out[0] = 1;
        out[1] = 0;
        out[2] = cs.tracked;
        out[3] = cs.sets;
        out[4] = cs.resets;
        out[5] = cs.failures;
        info = 6 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        int ok = 0;

        switch (op) {
        case 0: ok = yghv_cache_set((uint64_t)a, (uint32_t)b); break;
        case 1: ok = yghv_cache_set_alt((uint64_t)a, (uint32_t)b); break;
        case 2: ok = yghv_cache_reset((uint64_t)a); break;
        case 3: {
            /* 9.329: read the NPT entry back and report the real bits.
             * "The call returned success" is not evidence that PWT/PCD
             * landed in the table — that was the only proof Tier 4.7 had. */
            int pwt = 0, pcd = 0;
            uint64_t raw = 0;
            ok = yghv_cache_verify((uint64_t)a, &pwt, &pcd, &raw);
            out[0] = (UINT64)(ok ? 1 : 0);
            out[1] = (UINT64)pwt;
            out[2] = (UINT64)pcd;
            out[3] = raw;
            info = 32;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        default: ok = 0; break;
        }
        if (op != 3) {
            out[0] = (UINT64)(ok ? 1 : 0);
            info = 8;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_sentry(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 7.4/7.5/7.6: what is being attempted against us, how slow our
     * exits are, and what we currently expose. */
    UINT64 *out = (UINT64 *)buf;
    ULONG op = 0;
    if (in_len >= 32)
        op = (ULONG)((UINT64 *)buf)[0];

    if (op == 1) {
        yghv_sentry_surface_entry_t se[YGHV_SENTRY_MAX_SURFACE];
        uint32_t n, i;
        n = yghv_sentry_surface_list(se, YGHV_SENTRY_MAX_SURFACE);
        out[0] = n;
        for (i = 0; i < n && (1 + (i + 1) * 3) <= (out_len / sizeof(UINT64)); i++) {
            UINT64 *e = &out[1 + i * 3];
            RtlCopyMemory(&e[0], se[i].name, 16);
            e[2] = (se[i].is_ioctl ? 1ULL : 0ULL) | ((UINT64)se[i].count << 8);
        }
        info = (ULONG)(8 + (SIZE_T)n * 3 * sizeof(UINT64));
        if (info > out_len)
            info = out_len;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 2) {
        yghv_sentry_reset();
        out[0] = 1;
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.368 (A4, Tier 5.4): the CPUID view lives here because it is the same
     * subject 7.6 already owns — "what does the guest get to observe". It is
     * a policy over the attack surface, not a new mechanism.
     *
     *   op 3  read  -> out[0]=level out[1]=how many times it was set
     *                        out[2]=how many CPUID answers it actually ALTERED
     *   op 4  write <- in[1]=level (0 honest / 1 no-vendor-bit / 2 off)
     *
     * `altered` is the one field that cannot be faked by returning a constant:
     * a policy that never fires leaves it at 0 while the level reads back as
     * whatever was set.
     */
    if (op == 3 && out_len >= 3 * sizeof(UINT64)) {
        UINT64 st[3];
        yghv_hv_cpuid_view_stats(st);
        out[0] = st[0];
        out[1] = st[1];
        out[2] = st[2];
        info = 3 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 4 && in_len >= 32) {
        UINT64 lvl = ((UINT64 *)buf)[1];
        out[0] = (UINT64)(INT64)yghv_hv_cpuid_view_set((UINT32)lvl);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.368 (B1/B2, Tier 5.1): the guest's clock.
     *
     *   op 5  read -> out[0]=offset out[1]=mode(0 normal / 1 frozen)
     *                 out[2]=frozen_at out[3]=rdtsc exits handled
     *                 out[4]=answers changed out[5]=intercept bit armed
     *                 out[6]=real rdtsc now
     *   op 6  set offset <- in[1]
     *   op 7  freeze    <- in[1] (1 freeze / 0 thaw)
     *
     * `intercept bit armed` is the field that separates the two mechanisms:
     * an OFFSET needs no intercept (hardware applies it), a FREEZE cannot work
     * without one. So (mode=1, armed=0) is a policy that will not take effect,
     * and this readout says so instead of leaving it to be discovered.
     */
    if (op == 5 && out_len >= 17 * sizeof(UINT64)) {
        UINT64 st[17];
        yghv_hv_tsc_stats(st);
        out[0]  = st[0];  out[1]  = st[1];  out[2]  = st[2];
        out[3]  = st[3];  out[4]  = st[4];  out[5]  = st[5];
        out[6]  = st[6];  out[7]  = st[7];  out[8]  = st[8];
        out[9]  = st[9];  out[10] = st[10]; out[11] = st[11];
        out[12] = st[12]; out[13] = st[13]; out[14] = st[14];
        out[15] = st[15]; out[16] = st[16];
        info = 17 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 6 && in_len >= 32) {
        UINT64 v = ((UINT64 *)buf)[1];
        out[0] = (UINT64)(INT64)yghv_hv_tsc_offset_set(v);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /* 9.372 (C1): the #BP intercept flag, in the same IOCTL as the rest of
     * what the guest can observe.
     *   op 9  read  -> out[0]=intercept on/off
     *   op 10 write <- in[1]=1 on / 0 off
     */
    if (op == 9 && out_len >= sizeof(UINT64)) {
        out[0] = (UINT64)yghv_hv_bp_int3_intercept_get();
        info = 8;
        /*
         * 9.683: the read used to answer with the flag alone, so the only
         * way to learn what the cores had DONE was to write the flag again.
         * The probe that judges the INT3 path therefore read a verdict it
         * could never satisfy (it waited for `applied:` from a read, which
         * only the write path printed) and reported FAIL on a run where the
         * breakpoint had fired 14 times and the shadow leaf had flipped.
         * A read now answers with the same two counters when the caller
         * offers room for them.
         */
        if (out_len >= 4 * sizeof(UINT64)) {
            extern int yghv_hv_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask);
            UINT64 aligns = 0, mask = 0;
            (void)yghv_hv_bp_int3_align_stats(&aligns, &mask);
            out[2] = aligns;
            out[3] = mask;
            info = 32;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 10 && in_len >= 32) {
        UINT64 onv = ((UINT64 *)buf)[1];
        int ok = yghv_hv_bp_int3_intercept((UINT32)(onv ? 1 : 0));
        /*
         * 9.670: THE FLAG IS THE WHOLE OPERATION NOW.
         *
         * This used to also call yghv_hv_bp_int3_apply_all() and report
         * success only if that walk worked. The walk has been disabled since
         * 9.374 (two 0x139s), so this path reported 0 for a request that had
         * in fact been recorded -- and the INT3 breakpoint could never fire
         * because no core ever set the bit. Each core now applies the flag on
         * its own VMCB before its next VMRUN, so setting it is complete:
         * out[1] reports the flag rather than a walk that does not happen.
         */
        (void)yghv_hv_bp_int3_apply_all();
        out[0] = (UINT64)(ok ? 1 : 0);
        out[1] = (UINT64)yghv_hv_bp_int3_intercept_get();
        /*
         * 9.671: the flag says what was ASKED; these say what the cores DID.
         * out[2] counts (core, flip) pairs, out[3] is the bitmap of cores that
         * have flipped their own bit. Both are written on the VMRUN path, so a
         * zero mask with traffic present means the policy never reached a core
         * -- the exact failure that hid for four revisions behind a green flag.
         */
        {
            extern int yghv_hv_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask);
            UINT64 aligns = 0, mask = 0;
            (void)yghv_hv_bp_int3_align_stats(&aligns, &mask);
            out[2] = aligns;
            out[3] = mask;
        }
        info = 32;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 8 && out_len >= 3 * sizeof(UINT64)) {
        /* 9.370c: walk every core and VALIDATE the VPD pointer, arming nothing.
         * The previous attempt at this walk faulted at +0x36 because the
         * handshake returned a physical address that the caller dereferenced. */
        UINT64 pr[3];
        yghv_hv_tsc_probe(pr);
        out[0] = pr[0]; out[1] = pr[1]; out[2] = pr[2];
        info = 3 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 7 && in_len >= 32) {
        /* 9.369: freeze now takes a SCOPE and a DEADLINE.
         *   in[1] = on (1/0)  in[2] = cr3 to freeze (0 = refused)
         *   in[3] = max_ms     (clamped to [1,10000])
         * A global freeze is refused: it stopped the OS and hung the machine
         * with no dump, and refusing the shape costs less than remembering. */
        UINT64 on    = ((UINT64 *)buf)[1];
        UINT64 cr3   = ((UINT64 *)buf)[2];
        UINT64 maxms = ((UINT64 *)buf)[3];
        out[0] = (UINT64)(INT64)yghv_hv_tsc_freeze((UINT32)(on ? 1 : 0),
                                                     cr3, (UINT32)maxms);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (out_len >= YGHV_SENTRY_OUT_QWORDS * sizeof(UINT64)) {
        yghv_sentry_escape_stats_t es;
        yghv_sentry_timing_t tt;
        int i;
        yghv_sentry_escape_stats_get(&es);
        yghv_sentry_timing_get(&tt);
        for (i = 0; i < 6; i++)
            out[i] = es.escapes[i];
        out[6] = es.escapes_total;
        out[7] = es.last_kind;
        out[8] = es.last_detail;
        out[9] = es.last_a;
        out[10] = es.last_b;
        out[11] = tt.exits;
        out[12] = tt.worst_cycles;
        out[13] = tt.total_cycles;
        info = YGHV_SENTRY_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_pa(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.338: physical frame read/write. PASSIVE (pa_write uses an MDL). */
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        uint64_t pa = (uint64_t)in[1];

        /*
         * 9.384, op 5: THE NPT PAGE RANGE.
         *
         * Fifteen restarts, three of them landing on two ADJACENT pages that
         * looked like NPT tables. "Looks like" is not a measurement, so this
         * reports the physical addresses the driver actually allocated for NPT
         * - recorded at the single allocation site - and lets a faulting address
         * be checked by arithmetic instead of guessed from a symbol table.
         *
         * out[0] = count, out[1] = lowest PA, out[2] = highest PA
         */
        if (op == 5) {
            uint64_t lo = 0, hi = 0;
            yghv_npt_pa_range(&lo, &hi);
            out[0] = yghv_npt_alloc_count();
            out[1] = lo;
            out[2] = hi;
            info = 24;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        /*
         * 9.390, op 7: the unload-progress page address and its last stamp.
         *
         * out[0] = page PA, out[1] = last step, out[2] = step's value.
         *
         * This exists so the record can be confirmed working on a LIVE machine:
         * if this reads 0 here, no dump will show anything either, and finding
         * that out by crashing would be a wasted restart.
         */
        if (op == 7) {
            out[0] = yghv_ut_page_pa();
            out[1] = (UINT64)yghv_ut_last_step();
            out[2] = yghv_ut_last_value();
            info = 24;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        /* op 6: is this address one of ours? in[1] = the faulting address. */
        if (op == 6) {
            out[0] = (UINT64)(yghv_npt_is_our_page(pa) ? 1 : 0);
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        if (op == 0) {
            uint32_t len = (uint32_t)in[2];
            uint32_t off = (uint32_t)in[3];
            uint32_t want;
            if (len == 0 || len > 256)
                len = 256;
            want = len;
            /*
             * 9.783: REFUSE INSTEAD OF SUBTRACTING. `out_len` is a ULONG and
             * nothing above rejects a value below 8, so `out_len - 8`
             * UNDERFLOWED to ~0xFFFFFFF8 and the cast kept it: `want` became a
             * ~4 GiB length handed to yghv_pa_read with dst at out+1 inside a
             * 32-byte system buffer. Measured trigger: cbOutBuffer 0..7 on
             * IOCTL_YGHV_PA with in_len>=32 and in[0]==0.
             *
             * The header is 8 bytes, so a request that cannot hold it has no
             * valid answer to give: say so rather than compute a wrapped length.
             */
            if (out_len <= 8) {
                out[0] = 0;
                info = 8;
                status = STATUS_BUFFER_TOO_SMALL;
                r->info = info;
                return status;
            }
            if ((SIZE_T)(8 + want) > out_len)
                want = (uint32_t)(out_len - 8);
            if (yghv_pa_read(pa + off, (void *)(out + 1), want)) {
                out[0] = (UINT64)want;
                info = (ULONG)(8 + want);
                status = STATUS_SUCCESS;
            } else {
                out[0] = 0;
                info = 8;
                status = STATUS_UNSUCCESSFUL;
            }
    r->info = info;
    return status;
        }
        if (op == 1) {
            uint64_t v = (uint64_t)in[2];
            out[0] = (UINT64)(yghv_pa_write(pa, &v, sizeof(v)) ? 1 : 0);
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        if (op == 2) {
            uint32_t len = (uint32_t)in[2];
            if (len > 0 && len <= 4096 && in_len >= (ULONG)(24 + len)) {
                out[0] = (UINT64)(yghv_pa_write(pa, (uint8_t *)&in[3], len) ? 1 : 0);
            } else {
                out[0] = 0;
            }
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        out[0] = 0;
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_guest_start(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.546: where the guest really started. Read-only record, first core wins.
     */
    extern void yghv_hv_guest_start_record(UINT64 *ripSet, UINT64 *rspSet,
                                              UINT64 *firstExitRip, UINT64 *realMode,
                                              UINT64 *writers, UINT64 *exitTaken);
    extern void yghv_hv_guest_start_reset(VOID);

    if (out_len < YGHV_GUEST_START_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 op = 0;
        UINT64 ripSet = 0, rspSet = 0, firstExit = 0, realMode = 0;
        UINT64 writers = 0, exitTaken = 0;

        if (in_len >= sizeof(UINT64)) op = *(UINT64 *)buf;

        yghv_hv_guest_start_record(&ripSet, &rspSet, &firstExit, &realMode,
                                     &writers, &exitTaken);

        out[0] = ripSet;    out[1] = rspSet;   out[2] = firstExit;
        out[3] = realMode;  out[4] = writers;  out[5] = exitTaken;

        if (op == 1) yghv_hv_guest_start_reset();

        info = YGHV_GUEST_START_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_virt_counts(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.543: reachability of the early-return path.
     *
     * SvVirtualizeProcessor already contains the reference implementation's
     * RtlCaptureContext + early-return shape. Whether it is REACHED is what
     * decides if iretq can be safe here, so it is counted rather than assumed.
     */
    extern void yghv_hv_virtualize_counts(UINT64 *entries, UINT64 *early,
                                          UINT64 *secondPass, UINT64 *disagrees);

    if (out_len < YGHV_VIRT_COUNTS_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 entries = 0, early = 0, secondPass = 0, disagrees = 0;
        yghv_hv_virtualize_counts(&entries, &early, &secondPass, &disagrees);
        out[2] = secondPass;
        out[3] = disagrees;
        out[0] = entries;
        out[1] = early;
        info = YGHV_VIRT_COUNTS_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_handler_cost(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.521: how many TSC ticks one #VMEXIT costs inside the handler.
     *
     * Read and (optionally) reset in the same call: the reply carries the
     * values from BEFORE the reset, so a caller can report a window and
     * start the next one without a gap where samples are lost.
     */
    extern void yghv_hv_handler_tsc_read(UINT64 *total, UINT64 *count);
    extern void yghv_hv_handler_tsc_reset(VOID);

    if (out_len < YGHV_HANDLER_COST_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 total = 0, count = 0;
        UINT64 op = 0;

        if (in_len >= sizeof(UINT64)) {
            op = *(UINT64 *)buf;
        }

        yghv_hv_handler_tsc_read(&total, &count);
        out[0] = total;
        out[1] = count;
        out[2] = __rdtsc();

        if (op == 1) {
            yghv_hv_handler_tsc_reset();
        }
        info = YGHV_HANDLER_COST_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_exit_codes(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.515: per-exit-code counters - the instrument that was missing.
     *
     * 9.513 measured 22,816 exits/s of which vmmcall was 539/s and called the
     * rest "CPUID" BY INFERENCE (a comment says those are the two armed
     * codes, therefore everything else must be the other one). That
     * inference became load-bearing in 9.514, when a pure `hlt` stub was
     * expected to park and instead raised the exit rate 45x with C1 still at
     * zero. The question "which codes are actually firing" is answerable -
     * the counters have been in the kernel since 9.448 and simply had no
     * command. Read-only: nothing here changes a mask or a VMCB.
     */
    extern LONG64 yghv_hv_exit_count_of(UINT64 code);

    if (out_len < YGHV_EXIT_CODES_HDR_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 base = YGHV_EXIT_CODES_LO;
        UINT64 span = (YGHV_EXIT_CODES_HI - YGHV_EXIT_CODES_LO) + 1;
        UINT64 cap = (out_len / sizeof(UINT64)) - YGHV_EXIT_CODES_HDR_QWORDS;
        UINT64 n = 0, i;

        for (i = 0; i < span && n < cap; i++) {
            out[YGHV_EXIT_CODES_HDR_QWORDS + n] =
                (UINT64)yghv_hv_exit_count_of(base + i);
            n++;
        }

        out[0] = base;
        out[1] = n;
        info = (ULONG)((YGHV_EXIT_CODES_HDR_QWORDS + n) * sizeof(UINT64));
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

NTSTATUS yghv_ctl_op_exitmask(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.448: exit-coverage control and measurement.
     *
     * The 206 handler now covers 35 exit codes. Which of them are ARMED
     * decides which can ever fire, and until this IOCTL there was no way to
     * change that set or to read back what fired. See the definition in
     * control_ioctl.h for the wire layout.
     */
    extern void  yghv_hv_set_extra_intercepts(UINT32 m1, UINT32 m2);
    extern void  yghv_hv_get_extra_intercepts(UINT32 *m1, UINT32 *m2);
    extern LONG  yghv_hv_apply_extra_intercepts(void);
    extern LONG  yghv_hv_exit_codes_observed(void);
    extern LONG64 yghv_hv_exits_count(void);
    extern UINT32 yghv_hv_preset_quiet_m1(void);
    extern UINT32 yghv_hv_preset_quiet_m2(void);
    extern UINT32 yghv_hv_preset_full_m1(void);
    extern UINT32 yghv_hv_preset_full_m2(void);
    extern UINT32 yghv_hv_preset_events_m1(void);
    extern UINT32 yghv_hv_preset_events_m2(void);
    extern UINT32 yghv_hv_preset_host_m1(void);
    extern UINT32 yghv_hv_preset_host_m2(void);

    ULONG op = 0;
    ULONG m1 = 0, m2 = 0;
    LONG applied = -1;   /* -1 = no set/clear happened this call */

    if (in_len >= 16) {
        UINT64 *in = (UINT64 *)buf;
        op = (ULONG)in[0];
        m1 = (ULONG)in[1];
        m2 = (ULONG)in[2];
    }

    switch (op) {
    case 1:   /* set explicit mask */
        yghv_hv_set_extra_intercepts(m1, m2);
    r->info = info;
    return status;
    case 2:   /* clear back to the default set */
        yghv_hv_set_extra_intercepts(0, 0);
    r->info = info;
    return status;
    case 3:   /* quiet preset: HLT + PAUSE */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_quiet_m1(),
                                       yghv_hv_preset_quiet_m2());
    r->info = info;
    return status;
    case 4:   /* full preset: every bit a GUEST can execute */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_full_m1(),
                                       yghv_hv_preset_full_m2());
    r->info = info;
    return status;
    case 5:   /* events preset: hardware event re-delivery. EXPERIMENTAL. */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_events_m1(),
                                       yghv_hv_preset_events_m2());
    r->info = info;
    return status;
    case 6:   /* host-insn preset: traps our own VMSAVE/STGI. Self-inflicted. */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_host_m1(),
                                       yghv_hv_preset_host_m2());
    r->info = info;
    return status;
    case 0:
    default:
        break;   /* read back only */
    }

    if (op >= 1 && op <= 6) {
        applied = yghv_hv_apply_extra_intercepts();
    }

    if (out_len >= YGHV_EXITMASK_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        UINT32 rm1 = 0, rm2 = 0;
        yghv_hv_get_extra_intercepts(&rm1, &rm2);
        out[0] = (UINT64)rm1;
        out[1] = (UINT64)rm2;
        out[2] = (UINT64)(INT64)yghv_hv_exit_codes_observed();
        out[3] = (UINT64)yghv_hv_exits_count();
        /*
         * 9.448b: HOW MANY LIVE VMCBs THE CHANGE REACHED.
         *
         * -1 means this call was a read-back and changed nothing. 0 means a
         * change was requested but no core is virtualized, so it is only in
         * the statics for the next prepare. A positive number is the count of
         * VMCB control areas rewritten. Reporting it is the difference between
         * "the mask took effect" and "the mask was accepted" - the first
         * version of this command reported the latter and called it the former.
         */
        out[4] = (UINT64)(INT64)applied;

        /*
         * 9.464: THE VMMCALL COUNT, BECAUSE IT IS THE ONLY DIRECT PROOF THAT
         * THE GUEST STUB IS RUNNING AT ALL.
         *
         * Chasing the hlt change I had no way to tell "the stub is parked and
         * the exits come from somewhere else" apart from "the stub is still
         * spinning". Both produce a large `total exits` and neither shows up
         * in `distinct exit codes observed`, which reported 2 either way
         * (CPUID and VMMCALL are both armed by default, so the count of
         * DISTINCT codes is 2 no matter which of them dominates).
         *
         * vmmcalls counts only the stub's own instruction. If this number does
         * not grow, the stub is not executing and every hypothesis about hlt
         * or pause inside it is irrelevant.
         */
        {
            extern LONG64 yghv_hv_vmmcalls_count(VOID);
            out[5] = (UINT64)yghv_hv_vmmcalls_count();
        }

        /*
         * 9.464: the live guest state of one core, because "hlt does nothing"
         * has three causes and they need different fixes. See
         * yghv_hv_guest_state in yghv_hv.cpp for what each field
         * rules out.
         */
        {
            extern LONG yghv_hv_guest_state(UINT64 *out);
            UINT64 gs[5] = { 0, 0, 0, 0, 0 };

            if (yghv_hv_guest_state(gs) && out_len >= 11 * sizeof(UINT64)) {
                out[6] = gs[0];   /* Rflags */
                out[7] = gs[1];   /* VIntr */
                out[8] = gs[2];   /* InterruptShadow */
                out[9] = gs[3];   /* EventInj */
                out[10] = gs[4];  /* core index */
                info = 11 * sizeof(UINT64);
            } else {
                info = 6 * sizeof(UINT64);
            }
        }
        status = STATUS_SUCCESS;
    } else {
        /* The set/clear half-succeeded; the read-back did not fit. Reporting
         * STATUS_BUFFER_TOO_SMALL keeps a caller from believing it read a
         * mask it never received. */
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}
NTSTATUS yghv_ctl_op_pa_to_section(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.508 (Tier 7.1): the join between "which section" and "which page".
     *
     * WHY THIS EXISTS AT ALL: 9.455 built the section report so the .data hide
     * could tell data from code. That report speaks RVA. The NPT speaks PA. The
     * translation needs the image's load address, which only the kernel has - so
     * the hide would have been guessing, and guessing which page is data is the
     * exact way 9.458 crashed (hid its own IAT, rip=0 from `call [IAT slot]`).
     *
     * READ ONLY. No NPT write, no allocation, no lock - so it may be called on a
     * page that is mid-hide without changing the answer it is asked for.
     */
    extern PVOID yghv_pa_driver_start(void);
    extern uint32_t yghv_pa_driver_size(void);
    extern PHYSICAL_ADDRESS MmGetPhysicalAddress(void *BaseAddress);

    uint8_t *base = (uint8_t *)yghv_pa_driver_start();
    uint32_t size = yghv_pa_driver_size();
    yghv_section_info_t si[YGHV_SECTIONS_MAX];
    uint32_t nsec = 0, pflags = 0, iat_unplaced = 0, i;
    int parsed = 0;
    uint64_t base_pa = 0, want_pa = 0;
    uint32_t found = (uint32_t)YGHV_PA2SEC_NONE;

    if (out_len < YGHV_PA2SEC_HDR_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in_len < sizeof(ULONG_PTR)) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }

    want_pa = (uint64_t)(*(ULONG_PTR *)buf) & ~(uint64_t)0xFFFULL;

    if (base && size) {
        parsed = yghv_sections_report(base, size, si, YGHV_SECTIONS_MAX,
                                      &nsec, &pflags, &iat_unplaced);
        if (parsed) {
            base_pa = (uint64_t)MmGetPhysicalAddress((void *)base).QuadPart;
            /*
             * The match is done on the arithmetic span, and the FIRST matching
             * section wins. Sections do not overlap in RVA space, so "first" is
             * "the only" for a well-formed image; a corrupt one gets an answer
             * rather than a walk past the table.
             */
            for (i = 0; i < nsec; i++) {
                uint64_t lo = base_pa + (uint64_t)si[i].va;
                uint64_t hi = lo + (uint64_t)si[i].size;
                if (si[i].size && want_pa >= lo && want_pa < hi) {
                    found = i;
                    break;
                }
            }
        }
    }

    {
        UINT64 *out = (UINT64 *)buf;
        out[0] = (UINT64)(parsed ? 1 : 0);
        out[1] = (UINT64)pflags;
        out[2] = (UINT64)nsec;
        out[3] = (UINT64)base_pa;
        out[4] = (UINT64)(parsed ? (base_pa + (uint64_t)size) : 0);
        out[5] = (UINT64)found;

        if (parsed) {
            for (i = 0; i < nsec; i++) {
                UINT64 *e = &out[YGHV_PA2SEC_HDR_QWORDS +
                                 i * YGHV_PA2SEC_PER_ENTRY];
                uint64_t lo;
                uint64_t flags;

                if (YGHV_PA2SEC_HDR_QWORDS + (i + 1) * YGHV_PA2SEC_PER_ENTRY >
                    out_len / sizeof(UINT64)) {
                    break;
                }

                lo = base_pa + (uint64_t)si[i].va;
                flags = ((uint64_t)si[i].executable << 0) |
                        ((uint64_t)si[i].writable   << 1) |
                        ((uint64_t)si[i].has_iat    << 2);

                e[0] = (UINT64)lo;
                e[1] = (UINT64)(lo + (uint64_t)si[i].size);
                e[2] = (UINT64)si[i].va;
                e[3] = (UINT64)si[i].size;
                e[4] = flags;
            }
        }

        info = (ULONG)(YGHV_PA2SEC_HDR_QWORDS * sizeof(UINT64) +
                       (SIZE_T)nsec * YGHV_PA2SEC_PER_ENTRY * sizeof(UINT64));
        if (info > out_len) {
            info = out_len;
        }
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}
NTSTATUS yghv_ctl_op_mem_scan_rev(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 4b (2026-10-11): reverse scan — every VA mapping a frame. */
    if (in_len >= sizeof(yghv_ioctl_scan_rev_t) &&
        out_len >= YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_scan_rev_t *req = (yghv_ioctl_scan_rev_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG  req_pid = req->pid;
        ULONG  req_max = req->max_results;
        ULONG_PTR req_pa = req->target_pa;
        ULONG_PTR req_s = req->range_start;
        ULONG_PTR req_e = req->range_end;
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        uint32_t max_va, found;
        uint64_t *hits;
        uint64_t visited = 0;

        max_va = (ULONG)((out_len - YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64)) /
                         sizeof(UINT64));
        if (req_max && req_max < max_va)
            max_va = req_max;
        if (max_va == 0) {
            status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
        }

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || !proc) {
            out[0] = 0; out[1] = 0; out[2] = 0;
            info = YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        hits = (uint64_t *)ExAllocatePoolWithTag(
            NonPagedPoolNx, (SIZE_T)max_va * sizeof(uint64_t), 'TSRV');
        if (hits) {
            found = yghv_mem_scan_reverse(proc, (uint64_t)req_pa,
                                          (uint64_t)req_s, (uint64_t)req_e,
                                          hits, max_va, &visited);
            out[0] = 1;
            out[1] = (UINT64)found;
            out[2] = visited;
            if (found)
                RtlCopyMemory(out + YGHV_SCAN_REV_OUT_HDR_QWORDS, hits,
                              (SIZE_T)found * sizeof(uint64_t));
            info = (ULONG)(YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64) +
                           (SIZE_T)found * sizeof(uint64_t));
            ExFreePoolWithTag(hits, 'TSRV');
        } else {
            out[0] = 0; out[1] = 0; out[2] = 0;
            info = YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64);
        }
        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}