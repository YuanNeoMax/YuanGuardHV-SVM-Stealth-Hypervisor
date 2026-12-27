/*
 * yghv_inject_adapter.c -- INJECT IOCTL adapter (M6 features/ domain migration, slice F).
 *
 * Moved out of control/control_device.c (was static yghv_ctl_op_inject). Body, projection, reply lengths and error codes are unchanged; linkage only.
 */
#include <ntddk.h>
#include "common/control_ioctl.h"
#include "common/yghv_inject.h"

NTSTATUS yghv_ctl_op_inject(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    if (in_len < sizeof(yghv_ioctl_inject_req_t)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    {
        ULONG injInfo = 0;
        const UCHAR *injPayload = (const UCHAR *)buf + sizeof(yghv_ioctl_inject_req_t);
        ULONG injPayloadLen = in_len - (ULONG)sizeof(yghv_ioctl_inject_req_t);

        status = yghv_inject_dispatch(buf, injPayload, injPayloadLen,
                                      buf, out_len, &injInfo);
        /*
         * 9.684: THIS LINE IS WHY A FAILING OPERATION MUST NOT FAIL.
         *
         * On a failing status the reply length stays 0, and a
         * METHOD_BUFFERED reply of length 0 copies nothing back -- so the
         * error code the callee wrote into out[1] is discarded along with
         * the status. The caller then sees a bare failure and cannot tell
         * it apart from a request the driver never received.
         *
         * yghv_inject_dispatch therefore answers STATUS_SUCCESS for every
         * operation-level outcome and reports it in out[0]/out[1]; only a
         * broken request (short header, unstageable payload, unknown op)
         * comes back here as a failure, and for those there is nothing in
         * the reply worth reading.
         */
        if (NT_SUCCESS(status)) info = injInfo;
    }
    r->info = info;
    return status;
}
