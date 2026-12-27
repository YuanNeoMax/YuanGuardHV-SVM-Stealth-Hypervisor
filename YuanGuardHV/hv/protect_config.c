/*
 * protect_config.c -- 2026-12-26 M6 拆分：配置持久化从 protect.c 迁出（函数整体搬迁，签名不变）。
 * 包含：yghv_protect_config_save、yghv_reg_read_dword、yghv_protect_config_load。
 * 调用点保持在 protect.c（DriverEntry/protect_init 链路）。
 * 迁移约束：g_protect 对齐与 *_bare 状态所有权不变；仅移动定义位置，不改任何调用点。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include "common/protect.h"
#include "debug.h"

extern yghv_protect_state_t g_protect;
#define YGHV_REG_VAL_SYNC  L"SyncEnable"
#define YGHV_REG_VAL_MS    L"SyncIntervalMs"
extern HANDLE yghv_reg_open(int create);
extern void yghv_protect_sync_set_interval(int ms);
extern void yghv_protect_sync_mode_set(int on);
extern BOOLEAN yghv_protect_is_target_cr3_locked(uint64_t cr3);
extern yghv_protect_page_t *yghv_protect_find_page_locked(uint64_t gpa);
extern NTSTATUS yghv_protect_add_page_for_locked(yghv_protect_target_t *t, uint64_t target_va);
extern NTSTATUS yghv_protect_remove_page_for_locked(yghv_protect_target_t *t, uint64_t target_va);
extern int yghv_protect_arm_page_locked(yghv_protect_page_t *p);
extern int yghv_protect_disarm_page_locked(yghv_protect_page_t *p);

void yghv_protect_config_save(void) {
    HANDLE h;
    UNICODE_STRING name;
    ULONG v;

    h = yghv_reg_open(1);
    if (!h)
        return;                                  /* best-effort */

    v = g_protect.config.sync_enable;
    RtlInitUnicodeString(&name, YGHV_REG_VAL_SYNC);
    (void)ZwSetValueKey(h, &name, 0, REG_DWORD, &v, sizeof(v));

    v = g_protect.config.sync_interval_ms;
    RtlInitUnicodeString(&name, YGHV_REG_VAL_MS);
    (void)ZwSetValueKey(h, &name, 0, REG_DWORD, &v, sizeof(v));

    ZwClose(h);
    LOG_ERROR("config: persisted sync=%u ms=%u",
              g_protect.config.sync_enable, g_protect.config.sync_interval_ms);
}

/* Read one REG_DWORD out of the driver's Parameters key.
 *
 * 9.304 FIX: the first version dereferenced Data directly as a ULONG*. Two
 * things were wrong with that:
 *   1. KEY_VALUE_PARTIAL_INFORMATION.Data is a flexible array member sitting
 *      at offset 20 in the structure, so the read is UNALIGNED. The compiler
 *      is free to vectorise it into a movaps, which faults (#GP -> 0x7E
 *      SYSTEM_THREAD_EXCEPTION_NOT_HANDLED) — that is exactly the crash at
 *      yghv_a6+0x12e13, and the disassembly shows movaps [rcx-10],xmm0.
 *   2. No type or length validation: a value stored under the wrong type (or
 *      truncated) would be read past its end.
 * RtlCopyMemory into an aligned local fixes both, and the type/size check
 * makes a malformed value fall back to the default instead of misreading. */
static int yghv_reg_read_dword(HANDLE h, PCWSTR value_name, ULONG *out) {
    UNICODE_STRING name;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    ULONG len = 0;
    KEY_VALUE_PARTIAL_INFORMATION *kv = (KEY_VALUE_PARTIAL_INFORMATION *)buf;

    if (!h || !value_name || !out)
        return 0;

    RtlZeroMemory(buf, sizeof(buf));
    RtlInitUnicodeString(&name, value_name);
    if (!NT_SUCCESS(ZwQueryValueKey(h, &name, KeyValuePartialInformation,
                                    buf, sizeof(buf), &len)))
        return 0;

    if (kv->Type != REG_DWORD || kv->DataLength != sizeof(ULONG))
        return 0;

    RtlCopyMemory(out, kv->Data, sizeof(ULONG));
    return 1;
}

void yghv_protect_config_load(void) {
    HANDLE h;
    ULONG v;
    int got_sync = 0, got_ms = 0;

    h = yghv_reg_open(0);
    if (!h)
        return;                                  /* first run: keep defaults */

    if (yghv_reg_read_dword(h, YGHV_REG_VAL_SYNC, &v) && v <= 1) {
        g_protect.config.sync_enable = v;
        got_sync = 1;
    }
    if (yghv_reg_read_dword(h, YGHV_REG_VAL_MS, &v) && v >= 1 && v <= 5000) {
        g_protect.config.sync_interval_ms = v;
        got_ms = 1;
    }
    ZwClose(h);

    if (got_sync || got_ms)
        LOG_ERROR("config: loaded sync=%u ms=%u", g_protect.config.sync_enable,
                  g_protect.config.sync_interval_ms);

    /* Apply the restored values. Both helpers are lock-free and safe here. */
    yghv_protect_sync_set_interval((int)g_protect.config.sync_interval_ms);
    if (g_protect.config.sync_enable)
        yghv_protect_sync_mode_set(1);
}