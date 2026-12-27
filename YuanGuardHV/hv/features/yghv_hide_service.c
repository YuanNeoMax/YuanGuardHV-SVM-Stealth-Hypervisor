/*
 * yghv_hide_service.c -- ARCH-04 M5 phase-2: typed shared service for HIDEPAGE.
 *
 * Thin, stateless facade over the hide engine. It owns no state, allocates
 * nothing, takes no lock and performs no channel checks; it only turns a typed
 * operation into the matching yghv_hide_* call and fills the typed response.
 * Wire parsing, length checks, projection and the registry reason mapping stay
 * in the adapters; the ERESOURCE, the IRQL gate and the record/counter/zero
 * page lifecycle stay in yghv_hide.c. Call order and arguments match the
 * pre-migration adapters exactly, including passing zero va/pid through to the
 * engine so its own refusal decides the answer.
 */
#include <ntifs.h>
#include <stdint.h>
#include "common/yghv_hide_service.h"
#include "common/yghv_hide.h"
#include "common/yghv_xpage.h"

int yghv_hide_svc_exec(const yghv_hide_svc_req_t *req, yghv_hide_svc_rsp_t *rsp) {
    if (rsp == NULL)
        return YGHV_HIDE_SVC_BAD_REQ;
    RtlZeroMemory(rsp, sizeof(*rsp));

    if (req == NULL)
        return YGHV_HIDE_SVC_BAD_REQ;

    /*
     * if/else chain rather than switch: op_table_check.ps1 treats every
     * 'case YGHV_*_OP_*' as a wire op label, while these are internal
     * service selectors (not wire values). The semantics are identical.
     */
    if (req->op == YGHV_HIDE_SVC_OP_HIDE) {
        uint64_t why = 0;
        int ok = yghv_hide_page(req->gpa, req->va, req->pid, req->decoy, &why);
        rsp->ok = (int32_t)ok;
        rsp->why = why;
        rsp->count = yghv_hide_count();
        rsp->zero_page = yghv_hide_zero_page();
        rsp->last_risk = yghv_hide_last_risk();
        rsp->xpage_last_stage = yghv_xpage_last_stage();
        return ok;
    } else if (req->op == YGHV_HIDE_SVC_OP_UNHIDE) {
        uint64_t why = 0;
        int ok = yghv_unhide_page(req->gpa, &why);
        rsp->ok = (int32_t)ok;
        rsp->why = why;
        rsp->count = yghv_hide_count();
        return ok;
    } else if (req->op == YGHV_HIDE_SVC_OP_STATS) {
        uint64_t ins = 0, res = 0, fail = 0, live = 0;
        yghv_hide_stats(&ins, &res, &fail, &live);
        rsp->ok = 1;
        rsp->installs = ins;
        rsp->restores = res;
        rsp->failures = fail;
        rsp->live = live;
        return 1;
    } else if (req->op == YGHV_HIDE_SVC_OP_COUNT) {
        rsp->ok = 1;
        rsp->count = yghv_hide_count();
        return 1;
    }
    return YGHV_HIDE_SVC_BAD_REQ;
}
