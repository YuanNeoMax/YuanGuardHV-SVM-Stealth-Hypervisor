/* ENG-07: compile-time probe of VIEW ABI using the real control_ioctl.h.
 * Compiled (not linked) by the same clang-cl + WDK km headers as the driver.
 * Every _Static_assert below must hold for this translation unit to compile;
 * a mismatch is reported by the compiler with the actual value. */
#include <ntddk.h>
#include "control_ioctl.h"

#define YGHV_ASSERT(name, expr) typedef char yghv_assert_##name[(expr) ? 1 : -1]

YGHV_ASSERT(ioctl_view_size, sizeof(yghv_ioctl_view_t) == 32);
YGHV_ASSERT(off_op, __builtin_offsetof(yghv_ioctl_view_t, op) == 0);
YGHV_ASSERT(off_pad, __builtin_offsetof(yghv_ioctl_view_t, _pad) == 4);
YGHV_ASSERT(off_a, __builtin_offsetof(yghv_ioctl_view_t, a) == 8);
YGHV_ASSERT(off_b, __builtin_offsetof(yghv_ioctl_view_t, b) == 16);
YGHV_ASSERT(off_c, __builtin_offsetof(yghv_ioctl_view_t, c) == 24);
YGHV_ASSERT(view_code, IOCTL_YGHV_VIEW == 0x5947207CU);
YGHV_ASSERT(view_out_qwords, YGHV_VIEW_OUT_QWORDS == 8);
YGHV_ASSERT(device_type, YGHV_IOCTL_DEVICE_TYPE == 0x5947);
YGHV_ASSERT(method_buffered, YGHV_METHOD_BUFFERED == 0);
YGHV_ASSERT(file_any_access, YGHV_FILE_ANY_ACCESS == 0);
YGHV_ASSERT(state_code, IOCTL_YGHV_GET_STATE == 0x59472014U);
YGHV_ASSERT(get_pages_code, IOCTL_YGHV_GET_PAGES == 0x5947201CU);
YGHV_ASSERT(get_targets_code, IOCTL_YGHV_GET_TARGETS == 0x59472038U);
YGHV_ASSERT(get_config_code, IOCTL_YGHV_GET_CONFIG == 0x5947202CU);

int yghv_view_layout_probe_anchor(void);
int yghv_view_layout_probe_anchor(void) { return (int)sizeof(yghv_ioctl_view_t) + (int)IOCTL_YGHV_VIEW; }
