/*
 * yghv_etw_service.c -- ARCH-04 M5 phase-2: typed shared service for ETW.
 *
 * Thin, stateless facade over the ETW engine. It owns no state, allocates
 * nothing and performs no channel checks; it only turns a typed operation
 * into the matching yghv_etw_* call and fills the typed response. Wire
 * parsing, length checks, projection and the registry reason mapping stay in
 * the adapters.
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_etw_service.h"

int yghv_etw_svc_exec(const yghv_etw_svc_req_t *req, yghv_etw_svc_rsp_t *rsp) {
    int reason;

    if (rsp == NULL)
        return YGHV_ETW_SVC_BAD_REQ;
    RtlZeroMemory(rsp, sizeof(*rsp));

    if (req == NULL)
        return YGHV_ETW_SVC_BAD_REQ;

    /*
     * if/else chain rather than switch: op_table_check.ps1 treats every
     * 'case YGHV_*_OP_*' as a wire op label, while these are internal
     * service selectors (not wire values). The semantics are identical.
     */
    if (req->op == YGHV_ETW_SVC_OP_QUERY) {
        uint64_t flags = 0;
        reason = yghv_etw_query(&flags);
        rsp->reason = (int32_t)reason;
        rsp->flags = flags;
        rsp->last_status = yghv_etw_last_status();
        return reason;
    } else if (req->op == YGHV_ETW_SVC_OP_APPLY) {
        yghv_etw_state_t st;
        RtlZeroMemory(&st, sizeof(st));
        reason = yghv_etw_apply((int)req->mode, &st);
        rsp->reason = (int32_t)reason;
        rsp->flags_before = st.flags_before;
        rsp->flags_after = st.flags_after;
        rsp->changed = st.changed;
        rsp->queries = st.queries;
        rsp->updates = st.updates;
        rsp->restores = st.restores;
        rsp->entry_va = st.entry_va;
        return reason;
    } else if (req->op == YGHV_ETW_SVC_OP_STATS) {
        uint64_t updates = 0, queries = 0, restores = 0, last = 0;
        yghv_etw_stats(&updates, &queries, &restores, &last);
        rsp->reason = YGHV_ETW_OK;
        rsp->updates = updates;
        rsp->queries = queries;
        rsp->restores = restores;
        rsp->last_reason = last;
        return YGHV_ETW_OK;
    }
    return YGHV_ETW_SVC_BAD_REQ;
}
