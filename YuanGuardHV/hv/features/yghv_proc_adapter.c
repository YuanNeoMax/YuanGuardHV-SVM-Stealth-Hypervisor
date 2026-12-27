/*
 * yghv_proc_adapter.c -- PROC IOCTL adapter (M6 features/ domain migration, slice E).
 *
 * Moved out of control/control_device.c (was static yghv_ctl_op_proc). Body, projection, reply lengths and error codes are unchanged; linkage only.
 */
#include <ntddk.h>
#include "common/control_ioctl.h"
#include "common/yghv_proc.h"

NTSTATUS yghv_ctl_op_proc(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    if (in_len < sizeof(yghv_ioctl_proc_req_t)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    {
        ULONG procInfo = 0;
        status = yghv_proc_dispatch(buf, in_len, buf, out_len, &procInfo);
        if (NT_SUCCESS(status)) info = procInfo;
    }
    r->info = info;
    return status;

    /*
     * 9.592: injection primitives.
     *
     * The WRITE op carries a payload AFTER the request header, inside the same
     * METHOD_BUFFERED buffer. It is passed as an explicit pointer rather than
     * letting the callee recompute it, so the one place that knows where the
     * payload starts is the one place that knows how long the input is.
     */
}
