/*
 * protect_diag.c -- 2026-12-26 M6 拆分：hook 诊断缓冲从 protect.c 迁出（函数整体搬迁，签名不变）。
 * 包含：yghv_hook_diag、yghv_hook_diag_mark、yghv_hook_diag_flush。
 * 调用点保持在 protect.c（install_hook/remove_hook/flush 各处）。
 * 迁移约束：g_protect 对齐与 *_bare 状态所有权不变；仅移动定义位置，不改任何调用点。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include "debug.h"

/* M6 F-06: yghv_hook_diag is forward-declared in protect.c and called from
 * yghv_hook_diag_flush below, so it keeps external linkage like _mark/_flush. */
void yghv_hook_diag(const char *stage, NTSTATUS st) {
    static const char hex[] = "0123456789abcdef";
    static ULONG diag_lines = 0;
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    char buf[96];
    size_t n = 0;
    int i;

    /* REV-048: cap the diagnostic log so it cannot grow without bound. */
    if (++diag_lines > 4096)
        return;

    RtlInitUnicodeString(&name, L"\\SystemRoot\\yghv_hook.log");
    InitializeObjectAttributes(&oa, &name,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA, &oa, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
        FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)))
        return;
    while (stage[n] && n < sizeof(buf) - 16) {
        buf[n] = stage[n];
        n++;
    }
    buf[n++] = ' '; buf[n++] = 's'; buf[n++] = 't'; buf[n++] = '=';
    buf[n++] = '0'; buf[n++] = 'x';
    for (i = 7; i >= 0; i--)
        buf[n++] = hex[((uint32_t)st >> (i * 4)) & 0xF];
    buf[n++] = '\r'; buf[n++] = '\n';
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)n, NULL, NULL);
    ZwFlushBuffersFile(h, &iosb);
    ZwClose(h);
}

/* REV-036: yghv_hook_diag performs Zw* file I/O, which requires PASSIVE_LEVEL.
   Every diag call site runs under g_protect_lock (FAST_MUTEX -> APC_LEVEL),
   an IRQL violation on exactly the error paths the diag serves.  Record the
   failure in memory (LOG_ERROR is IRQL-safe) and flush the log after the lock
   is released. */
static const char *g_hook_diag_stage = NULL;
static NTSTATUS g_hook_diag_status = 0;

void yghv_hook_diag_mark(const char *stage, NTSTATUS st) {
    g_hook_diag_stage = stage;
    g_hook_diag_status = st;
    LOG_ERROR("hook diag: %s st=0x%x", stage, (unsigned)st);
}

void yghv_hook_diag_flush(void) {
    if (g_hook_diag_stage) {
        yghv_hook_diag(g_hook_diag_stage, g_hook_diag_status);
        g_hook_diag_stage = NULL;
        g_hook_diag_status = 0;
    }
}