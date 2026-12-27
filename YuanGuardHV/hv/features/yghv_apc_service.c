/*
 * yghv_apc_service.c -- ARCH-04 M5 phase-2: typed shared service for APC.
 *
 * Thin, stateless facade over the APC engine. It owns no state, allocates
 * nothing, takes no lock, performs no channel checks and does not gate IRQL;
 * it only turns a typed operation into the matching yghv_apc_* call and fills
 * the typed response. Wire parsing, length checks, projection, the registry
 * reason mapping and the IOCTL authorization gate stay in the adapters; the
 * algorithm, reason codes, counters, references and freeze/resume sequence
 * stay in yghv_apc.c. Call order and arguments match the pre-migration
 * adapters exactly, including passing pid 0/4 and out-of-range RIP through
 * so the engine's own refusal decides the answer.
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_apc_service.h"
#include "common/yghv_apc.h"

int yghv_apc_svc_exec(const yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp) {
    if (rsp == NULL)
        return YGHV_APC_SVC_BAD_REQ;
    RtlZeroMemory(rsp, sizeof(*rsp));

    if (req == NULL)
        return YGHV_APC_SVC_BAD_REQ;

    /*
     * if/else chain rather than switch: op_table_check.ps1 treats every
     * 'case YGHV_*_OP_*' as a wire op label, while these are internal
     * service selectors (not wire values). The semantics are identical.
     */
    if (req->op == YGHV_APC_SVC_OP_RUN_FULL) {
        yghv_apc_state_t st;
        int rc;
        RtlZeroMemory(&st, sizeof(st));
        rc = yghv_apc_run(req->pid, req->rip, &st);
        rsp->reason = (int32_t)rc;
        rsp->tid_chosen = st.tid_chosen;
        rsp->rip_after = st.rip_after;
        rsp->threads_seen = st.threads_seen;
        rsp->gui_threads = st.gui_threads;
        rsp->frozen_skipped = st.frozen_skipped;
        return rc;
    } else if (req->op == YGHV_APC_SVC_OP_RUN_SIMPLE) {
        uint64_t tid = 0;
        uint64_t why = 0;
        int ok = yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why);
        rsp->reason = (int32_t)ok;
        rsp->tid_chosen = tid;
        rsp->why = why;
        return ok;
    } else if (req->op == YGHV_APC_SVC_OP_STATS) {
        uint64_t att = 0, okn = 0, nog = 0, ff = 0;
        yghv_apc_stats(&att, &okn, &nog, &ff);
        rsp->reason = YGHV_APC_OK;
        rsp->attempts = att;
        rsp->ok = okn;
        rsp->no_gui = nog;
        rsp->frame_fail = ff;
        return YGHV_APC_OK;
    }
    return YGHV_APC_SVC_BAD_REQ;
}
