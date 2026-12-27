/*
 * yghv_hide_adapter.c -- HIDEPAGE IOCTL adapter (M6 features/ domain migration, slice B).
 *
 * Moved out of control/control_device.c (was static yghv_ctl_op_hidepage). Body,
 * projection, reply lengths and error codes are unchanged; linkage only.
 */
#include <ntddk.h>
#include "control_ioctl.h"
#include "common/yghv_hide_service.h"

/* ---- HIDEPAGE ----------------------------------------------------- */
NTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    yghv_ioctl_hidereq_t in;
    UINT64 *o = (UINT64 *)buf;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;
    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&in, buf, sizeof(in));

    /* ARCH-04 M5 phase-2: typed service; this handler only translates and projects. */
    switch (in.op) {
    case YGHV_HIDE_OP_HIDE: {
        yghv_hide_svc_req_t sreq;
        yghv_hide_svc_rsp_t srsp;
        int rc;
        RtlZeroMemory(&sreq, sizeof(sreq));
        sreq.op = YGHV_HIDE_SVC_OP_HIDE;
        /* By FIELD NAME: wire is gpa,va,decoy,pid; the typed request is gpa,va,pid,decoy. */
        sreq.gpa = (uint64_t)in.gpa;
        sreq.va = (uint64_t)in.va;
        sreq.pid = (uint64_t)in.pid;
        sreq.decoy = (uint64_t)in.decoy;
        rc = yghv_hide_svc_exec(&sreq, &srsp);
        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = (UINT64)(uint32_t)srsp.ok;
        o[1] = srsp.why;
        o[2] = srsp.count;
        o[3] = srsp.zero_page;
        /* 9.765: the GRADE, so "refused for exec risk" says which signal fired. */
        o[4] = srsp.last_risk;
        o[5] = srsp.xpage_last_stage;
        info = 6 * sizeof(UINT64);
        /* 9.765: o[0] is the verdict, o[1] the reason -- the transport status
         * must not carry the feature's answer. */
        break;
    }
    case YGHV_HIDE_OP_UNHIDE: {
        yghv_hide_svc_req_t sreq;
        yghv_hide_svc_rsp_t srsp;
        int rc;
        RtlZeroMemory(&sreq, sizeof(sreq));
        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;
        sreq.gpa = (uint64_t)in.gpa;
        rc = yghv_hide_svc_exec(&sreq, &srsp);
        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = (UINT64)(uint32_t)srsp.ok;
        o[1] = srsp.why;
        o[2] = srsp.count;
        info = 3 * sizeof(UINT64);
        break;
    }
    case YGHV_HIDE_OP_STATS: {
        yghv_hide_svc_req_t sreq;
        yghv_hide_svc_rsp_t srsp;
        int rc;
        RtlZeroMemory(&sreq, sizeof(sreq));
        sreq.op = YGHV_HIDE_SVC_OP_STATS;
        rc = yghv_hide_svc_exec(&sreq, &srsp);
        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = srsp.installs; o[1] = srsp.restores; o[2] = srsp.failures; o[3] = srsp.live;
        info = 4 * sizeof(UINT64);
        break;
    }
    case YGHV_HIDE_OP_COUNT: {
        yghv_hide_svc_req_t sreq;
        yghv_hide_svc_rsp_t srsp;
        int rc;
        RtlZeroMemory(&sreq, sizeof(sreq));
        sreq.op = YGHV_HIDE_SVC_OP_COUNT;
        rc = yghv_hide_svc_exec(&sreq, &srsp);
        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = srsp.count;
        info = sizeof(UINT64);
        break;
    }
    default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    r->info = info;
    return status;
}
