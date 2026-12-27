/*
 * yghv_pt_adapter.c -- PT IOCTL adapter (M6 features/ domain migration, slice G).
 *
 * Moved out of control/control_device.c (was static yghv_ctl_op_pt). Body, projection, reply lengths and error codes are unchanged; linkage only.
 */
#include <ntddk.h>
#include "common/control_ioctl.h"
#include "common/yghv_pt.h"

NTSTATUS yghv_ctl_op_pt(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.593: CR3 decode / per-level tree / range shape / page list.
     * The op dispatch lives in yghv_pt.c; this arm only validates the
     * buffer shape, same as PROC and INJECT. */
    if (in_len < sizeof(yghv_ioctl_pt_req_t)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    {
        ULONG ptInfo = 0;
        status = yghv_pt_dispatch(buf, buf, out_len, &ptInfo);
        if (NT_SUCCESS(status)) info = ptInfo;
    }
    r->info = info;
    return status;
}
