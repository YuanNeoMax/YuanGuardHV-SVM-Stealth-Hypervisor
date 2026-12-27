/*
 * yghv_etw_adapter.c -- ETW IOCTL adapter (M6 features/ domain migration, slice A).
 *
 * Moved out of control/control_device.c (was static yghv_ctl_op_etw). Body,
 * projection, reply lengths and error codes are unchanged; linkage only.
 */
#include <ntddk.h>
#include "control_ioctl.h"
#include "common/yghv_etw_service.h"

/* ---- ETW ---------------------------------------------------------- */
NTSTATUS yghv_ctl_op_etw(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    yghv_ioctl_3req_t in;
    UINT64 *o = (UINT64 *)buf;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;
    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&in, buf, sizeof(in));

    /* ARCH-04 M5: typed service; this handler only translates and projects. */
    switch (in.op) {
    case YGHV_ETW_OP_QUERY: {
        yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_QUERY, 0 };
        yghv_etw_svc_rsp_t srsp;
        int reason = yghv_etw_svc_exec(&sreq, &srsp);
        if (reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = srsp.flags;
        o[1] = (UINT64)(uint32_t)srsp.reason;
        o[2] = srsp.last_status;
        info = 3 * sizeof(UINT64);
        break;
    }
    case YGHV_ETW_OP_CLEAR:
    case YGHV_ETW_OP_RESTORE: {
        yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_APPLY,
                                    (in.op == YGHV_ETW_OP_CLEAR) ? 0 : 1 };
        yghv_etw_svc_rsp_t srsp;
        int reason = yghv_etw_svc_exec(&sreq, &srsp);
        if (reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = srsp.flags_before;
        o[1] = srsp.flags_after;
        o[2] = srsp.changed;
        o[3] = (UINT64)(uint32_t)srsp.reason;
        o[4] = srsp.queries;
        o[5] = srsp.updates;
        o[6] = srsp.restores;
        o[7] = srsp.entry_va;
        info = 8 * sizeof(UINT64);
        break;
    }
    case YGHV_ETW_OP_STATS: {
        yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_STATS, 0 };
        yghv_etw_svc_rsp_t srsp;
        int reason = yghv_etw_svc_exec(&sreq, &srsp);
        if (reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        o[0] = srsp.updates; o[1] = srsp.queries; o[2] = srsp.restores; o[3] = srsp.last_reason;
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
