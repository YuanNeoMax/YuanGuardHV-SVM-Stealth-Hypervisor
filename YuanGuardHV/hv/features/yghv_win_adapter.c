/*
 * yghv_win_adapter.c -- WIN IOCTL adapter (M6 features/ domain migration, slice D).
 *
 * Moved verbatim out of control/control_mem.c (was already non-static yghv_ctl_op_win; linkage unchanged).
 */
#include <ntddk.h>
#include "common/control_ioctl.h"
#include "common/yghv_win.h"

NTSTATUS yghv_ctl_op_win(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    ULONG winInfo = 0;
    if (in_len < sizeof(yghv_ioctl_win_req_t)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_win_dispatch(buf, buf, out_len, &winInfo);
    if (NT_SUCCESS(status)) info = winInfo;
    r->info = info;
    return status;
}
