/*
 * yghv_trace.c -- 2026-12-26 M6 split: trace/诊断辅助从 main.c 拆出。
 *
 * 拆分边界（依据 reports/ARCH-04-M5-device-20261226.md §9.7.1 调用图）：
 *   - g_trace_file 是本文件唯一所有者（main.c 之外无直接使用者）；
 *   - yghv_trace / yghv_trace_u64 签名不变（extern 声明分散在 vmexit.c、
 *     yghv_hv.cpp、debug.h，均已存在）；
 *   - yghv_trace_init / yghv_trace_close 由 static 转非 static，生命周期
 *     仍由 main.c 的 DriverEntry/DriverUnload 独占调用（调用点未改）。
 *
 * 行为不变量：g_trace_file 指向 \SystemRoot\yghv_progress.log，写入 CRLF
 * 结尾、写后 ZwFlushBuffersFile 写穿；close 后 g_trace_file 置 NULL；
 * yghv_trace 不做 IRQL 门（9.490 审计结论：调用者均为 PASSIVE 上下文）。
 */
#include <ntifs.h>
#include <ntstrsafe.h>
#include <stdint.h>
#include "debug.h"

static HANDLE g_trace_file = NULL;

void yghv_trace_init(void) {
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    NTSTATUS st;

    RtlInitUnicodeString(&name, L"\\SystemRoot\\yghv_progress.log");
    InitializeObjectAttributes(&oa, &name,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&g_trace_file, GENERIC_WRITE, &oa, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OVERWRITE_IF,
        FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st))
        LOG_ERROR("yghv_trace_init failed 0x%x", st);
}

void yghv_trace(const char *msg) {
    IO_STATUS_BLOCK iosb;
    size_t msg_len = 0;
    char buf[256];

    if (!g_trace_file) return;
    if (!NT_SUCCESS(RtlStringCchLengthA(msg, sizeof(buf) - 2, &msg_len))) return;
    RtlCopyMemory(buf, msg, msg_len);
    buf[msg_len] = '\r';
    buf[msg_len + 1] = '\n';
    ZwWriteFile(g_trace_file, NULL, NULL, NULL, &iosb, buf, (ULONG)(msg_len + 2), NULL, NULL);
    /* Write-through: a hard freeze must leave the last milestone on disk. */
    ZwFlushBuffersFile(g_trace_file, &iosb);
}

void yghv_trace_u64(const char *label, uint64_t v) {
    static const char hex[] = "0123456789abcdef";
    char buf[64];
    size_t n = 0;
    int i;
    size_t max_label = sizeof(buf) - 20;   /* '=' + "0x" + 16 hex + NUL */
    while (label[n] && n < max_label) {
        buf[n] = label[n];
        n++;
    }
    buf[n++] = '=';
    buf[n++] = '0';
    buf[n++] = 'x';
    for (i = 15; i >= 0; i--)
        buf[n++] = hex[(v >> (i * 4)) & 0xF];
    buf[n] = 0;
    yghv_trace(buf);
}

void yghv_trace_close(void) {
    if (g_trace_file) {
        ZwClose(g_trace_file);
        g_trace_file = NULL;
    }
}