/*
 * yghv_apc_adapter.c -- APC IOCTL adapter (M6 features/ domain migration, slice C).
 *
 * Moved out of control/control_device.c (was static yghv_ctl_op_apc). Body,
 * projection, reply lengths and error codes are unchanged; linkage only.
 */
#include <ntddk.h>
#include "control_ioctl.h"
#include "common/yghv_apc_service.h"

/* ---- APC ---------------------------------------------------------- */
NTSTATUS yghv_ctl_op_apc(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    yghv_ioctl_3req_t in;
    UINT64 *o = (UINT64 *)buf;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;
    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&in, buf, sizeof(in));

    switch (in.op) {
    case YGHV_APC_OP_RUN: {
        /* ARCH-04 M5 phase-2: typed service; this handler only translates and projects. */
        yghv_apc_svc_req_t sreq;
        yghv_apc_svc_rsp_t srsp;
        int rc;
        RtlZeroMemory(&sreq, sizeof(sreq));
        sreq.op = YGHV_APC_SVC_OP_RUN_FULL;
        sreq.pid = (uint64_t)in.a;   /* full wire pid, never truncated */
        sreq.rip = (uint64_t)in.b;   /* full user RIP */
        rc = yghv_apc_svc_exec(&sreq, &srsp);
        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {
            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */
            break;
        }
        o[0] = (UINT64)(uint32_t)srsp.reason;  /* raw engine reason 0..10, not a boolean */
        o[1] = srsp.tid_chosen;
        o[2] = srsp.rip_after;
        o[3] = srsp.threads_seen;
        o[4] = srsp.gui_threads;
        o[5] = srsp.frozen_skipped;
        o[6] = 0;
        o[7] = 0;
        info = 8 * sizeof(UINT64);
        /* 9.765: o[0] is the verdict and the reason codes are the point of this
         * op -- refusing the transport would hide them. */
        break;
    }
    case YGHV_APC_OP_STATS: {
        /* ARCH-04 M5 phase-2: typed service; this handler only translates and projects. */
        yghv_apc_svc_req_t sreq;
        yghv_apc_svc_rsp_t srsp;
        int rc;
        RtlZeroMemory(&sreq, sizeof(sreq));
        sreq.op = YGHV_APC_SVC_OP_STATS;
        rc = yghv_apc_svc_exec(&sreq, &srsp);
        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {
            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */
            break;
        }
        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;
        info = 4 * sizeof(UINT64);
        break;
    }
    default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    r->info = info;
    return status;
}
