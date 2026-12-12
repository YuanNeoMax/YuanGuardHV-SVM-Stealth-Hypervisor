/*
 * yghv_map.c -- the six injection-depth operations (9.632).
 *
 * WHAT THIS FILE IS
 *
 *   yghv_inject.c moves bytes and starts threads. This file performs the six
 *   steps a loader performs on top of that: map a file as an image section
 *   (op 23), lay a file out by hand at a chosen base (op 24), fix relocations
 *   (25), resolve imports (26), enumerate or run TLS callbacks (27), and call
 *   an entry point with DLL_PROCESS_ATTACH (28).
 *
 *   The PE parsing itself lives in yghv_pe.c. Nothing here parses headers,
 *   walks an import table or applies a relocation by hand: this file decides
 *   WHERE and IN WHAT ORDER, yghv_pe.c decides WHAT THE BYTES MEAN.
 *
 * THE ONE INVARIANT
 *
 *   Every byte that crosses into the target goes through yghv_mem_write() or a
 *   documented primitive from yghv_inject.c, and every byte read out of the
 *   target comes back through yghv_pe_parse() / yghv_mem_read(). This file
 *   never dereferences a target VA: a VA is a number until that process's page
 *   tables say otherwise (the 9.608 lesson).
 *
 * ORDER OF OPERATIONS, AND WHY THE ORDER IS NOT NEGOTIABLE
 *
 *   headers -> sections -> relocations -> imports -> protection -> TLS -> entry
 *
 *   Relocations BEFORE imports: an import thunk is written into the IAT of a
 *   section that has already moved, so resolving first and relocating second
 *   would relocate the addresses the import pass just wrote.
 *
 *   Protection after imports: the import pass writes into .text's IAT, and
 *   .text is PAGE_EXECUTE_READ once it is protected.
 *
 *   TLS after protection: a callback runs real code out of real, final pages.
 *
 * FAILURE POLICY, STATED ONCE
 *
 *   A LAYOUT failure (copy, relocate, import, protect) frees the allocation and
 *   reports the error: a half-built image is not something a caller can use,
 *   and leaving it mapped only hides that it failed.
 *
 *   A RUN failure (TLS, entry) leaves the image alone and reports the error
 *   together with the stage bits: the layout is valid, the code simply did not
 *   finish, and only the caller knows whether the image is worth keeping.
 *
 * IRQL: PASSIVE_LEVEL. Files, sections, process handles, thread creation and
 * the waits below all require it.
 */

#include <ntifs.h>
#include <stdint.h>

#include "common/yghv_map.h"
#include "common/yghv_inject.h"
#include "common/yghv_pe.h"
#include "common/mem_engine.h"
#include "debug.h"

/* ---- what the WDK 10.0.19041.0 km headers do not carry (measured) ----
 *
 * SEC_IMAGE, the four page protections, the four process rights below and the
 * three IMAGE_SCN_MEM_* bits are all winnt.h / ntddk user-mode material. The
 * driver includes neither, so a missing one is a compile error rather than a
 * silently wrong value -- but the guard keeps this file honest if a future WDK
 * starts providing them.
 */

#ifndef SEC_IMAGE
#define SEC_IMAGE 0x01000000
#endif

#ifndef PAGE_READONLY
#define PAGE_READONLY 0x02
#endif
#ifndef PAGE_READWRITE
#define PAGE_READWRITE 0x04
#endif
#ifndef PAGE_EXECUTE_READ
#define PAGE_EXECUTE_READ 0x20
#endif
#ifndef PAGE_EXECUTE_READWRITE
#define PAGE_EXECUTE_READWRITE 0x40
#endif

/*
 * These five are winnt.h constants and a driver does not include winnt.h --
 * the same trap yghv_inject.c:85 documented for two of them. Measured: without
 * the first and the last two, the build stops at "use of undeclared identifier
 * 'PROCESS_VM_OPERATION'" (9.632, first compile of this file).
 */
#ifndef PROCESS_VM_OPERATION
#define PROCESS_VM_OPERATION 0x0008
#endif
#ifndef PROCESS_CREATE_THREAD
#define PROCESS_CREATE_THREAD 0x0002
#endif
#ifndef PROCESS_VM_READ
#define PROCESS_VM_READ 0x0010
#endif
#ifndef PROCESS_VM_WRITE
#define PROCESS_VM_WRITE 0x0020
#endif
#ifndef PROCESS_QUERY_INFORMATION
#define PROCESS_QUERY_INFORMATION 0x0400
#endif

#ifndef IMAGE_SCN_MEM_EXECUTE
#define IMAGE_SCN_MEM_EXECUTE 0x20000000
#endif
#ifndef IMAGE_SCN_MEM_READ
#define IMAGE_SCN_MEM_READ 0x40000000
#endif
#ifndef IMAGE_SCN_MEM_WRITE
#define IMAGE_SCN_MEM_WRITE 0x80000000
#endif

#ifndef STATUS_END_OF_FILE
#define STATUS_END_OF_FILE ((NTSTATUS)0xC0000011L)
#endif

/* Not in the km headers either; yghv_inject.c declares its own copy for the
 * same reason. Same prototype, so a duplicate declaration is legal. */
NTKERNELAPI NTSTATUS ZwProtectVirtualMemory(HANDLE ProcessHandle,
                                            PVOID *BaseAddress,
                                            PSIZE_T RegionSize,
                                            ULONG NewProtect,
                                            PULONG OldProtect);

#define YGHV_MAP_TAG 'vMap'

/* One header window. A PE header plus 16 section entries fits in 1 KiB; this
 * is the same ceiling yghv_pe.c uses so the two cannot disagree. */
#define MAP_HDR_READ (16u * 1024u)

/* Stub stride inside its page: 62 bytes of code, rounded up so a page holds a
 * power-of-two count and no stub can straddle a cache line boundary badly. */
#define MAP_STUB_STRIDE 128u

/* How long a remote call may take before the caller is told it did not finish.
 * A DllMain that is still loading something on a slow disk needs a couple of
 * seconds; anything past this is a hang, not a slow load. */
#define MAP_POLL_MS 5u
#define MAP_WAIT_MS 3000u

/* Delay used while waiting: negative means relative. */
#define MAP_POLL_TICKS (-10000LL * (LONGLONG)MAP_POLL_MS)

/* DLL_PROCESS_ATTACH. Defined here rather than included: the reason value is
 * part of the DllMain ABI, not of any header this file can see. */
#define MAP_DLL_PROCESS_ATTACH 1u

/* ------------------------------------------------------------------ */
/* Small helpers                                                       */
/* ------------------------------------------------------------------ */

static void map_put32(uint8_t *p, uint32_t v)
{
    RtlCopyMemory(p, &v, sizeof(v));
}

static void map_put64(uint8_t *p, uint64_t v)
{
    RtlCopyMemory(p, &v, sizeof(v));
}

/*
 * Build the code that calls one remote function with the (hinst, reason, NULL)
 * triple that both DllMain and a TLS callback take, then records the result.
 *
 * There is no way to call a three-argument function through the one-argument
 * thread-start primitive yghv_inject.c offers, and no way to read a return
 * value out of a thread at all -- so the call is made by a stub that owns both
 * problems: it sets up the ABI arguments, and it writes RAX plus a done flag
 * into a mailbox page the caller allocated and can read back.
 *
 * Encoding, byte for byte:
 *
 *   48 B8 <u64>              mov  rax, entry
 *   48 B9 <u64>              mov  rcx, hinst      ; arg0
 *   48 C7 C2 <u32>           mov  rdx, reason     ; arg1 (sign-extended)
 *   45 31 C0                 xor  r8d, r8d        ; arg2 = NULL
 *   48 83 EC 38              sub  rsp, 0x38       ; shadow space, align, +8 of ours
 *   48 83 7C 24 30 00        cmp  qword [rsp+0x30], 0  ; (dead, see below)
 *   FF D0                    call rax
 *   48 BB <u64>              mov  rbx, mailbox    ; wait -- see the note
 *
 * THE REGISTER THAT SURVIVES A CALL IS NOT THE ONE THAT IS CONVENIENT.
 *
 * This stub first parked the mailbox address in r11 and re-loaded it after the
 * call, on the theory that r11 is volatile so re-loading is enough. It read
 * back 0x7FFBED146B01 -- a plausible-looking pointer -- instead of DllMain's 1.
 * Measured twice on the same image: identical wrong value, so the write itself
 * was landing somewhere consistent and wrong.
 *
 * The ABI answer is the stack, not a register: every volatile register (rax,
 * rcx, rdx, r8-r11) belongs to the callee across a call, and every non-volatile
 * one (rbx, rbp, rdi, rsi, r12-r15) must be preserved BY the callee, which means
 * a stub that clobbers one has to save it first. A qword parked in the stub's
 * own frame is neither: nothing else can name it.
 *
 * So the mailbox goes into [rsp+0x30] before the call and is read back from
 * there afterwards. 0x30 is above the 32 bytes of shadow space the callee is
 * allowed to scribble on, and the frame is 0x38 so the alignment still works.
 *
 * The done flag is written AFTER the value, so a reader that sees 1 is
 * guaranteed to see a complete RAX: that ordering is the whole protocol, and
 * reversing the two stores would let the poller read a stale zero.
 *
 * The thread entry is entered with RSP % 16 == 8 (the runtime called it), so
 * 0x38 of subtraction leaves the call site 16-byte aligned with 32 bytes of
 * shadow space, as the x64 ABI requires.
 */
static uint32_t map_build_stub(uint8_t *p, uint64_t entry, uint64_t hinst,
                               uint64_t mailbox, uint32_t reason)
{
    uint32_t o = 0;

    /* mov rax, entry */
    p[o++] = 0x48; p[o++] = 0xB8; map_put64(p + o, entry);  o += 8;
    /* mov rcx, hinst */
    p[o++] = 0x48; p[o++] = 0xB9; map_put64(p + o, hinst);  o += 8;
    /* mov rdx, reason (imm32, sign-extended) */
    p[o++] = 0x48; p[o++] = 0xC7; p[o++] = 0xC2; map_put32(p + o, reason); o += 4;
    /* xor r8d, r8d -- arg2 = NULL */
    p[o++] = 0x45; p[o++] = 0x31; p[o++] = 0xC0;
    /* sub rsp, 0x38 -- 32 shadow + 8 scratch, keeps 16-byte alignment */
    p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xEC; p[o++] = 0x38;
    /* mov r10, mailbox ; mov [rsp+0x30], r10  -- park it in OUR frame */
    p[o++] = 0x49; p[o++] = 0xBA; map_put64(p + o, mailbox); o += 8;
    p[o++] = 0x4C; p[o++] = 0x89; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x30;
    /* call rax */
    p[o++] = 0xFF; p[o++] = 0xD0;
    /* mov r10, [rsp+0x30] -- reload from OUR frame, not from a register */
    p[o++] = 0x4C; p[o++] = 0x8B; p[o++] = 0x54; p[o++] = 0x24; p[o++] = 0x30;
    /* mov [r10+8], rax -- the return value */
    p[o++] = 0x49; p[o++] = 0x89; p[o++] = 0x42; p[o++] = 0x08;   /* mov [r10+8], rax */
    /* mov qword [r10], 1 -- done flag, LAST */
    p[o++] = 0x49; p[o++] = 0xC7; p[o++] = 0x02; map_put32(p + o, 1); o += 4;
    /* add rsp, 0x38 ; ret */
    p[o++] = 0x48; p[o++] = 0x83; p[o++] = 0xC4; p[o++] = 0x38;
    p[o++] = 0xC3;

    return o;   /* 72 */
}

/*
 * Copy a path out of the IOCTL payload.
 *
 * The payload is a METHOD_BUFFERED byte run, not a C string: its length is the
 * truth and a NUL is optional. Both are accepted -- relying on a NUL that the
 * client did not promise is how a path becomes a read past the buffer.
 */
static int map_path_from_payload(const void *payload, uint32_t len, char *out,
                                 uint32_t cap)
{
    const char *p = (const char *)payload;
    uint32_t n = 0;

    if (!p || !out || cap < 2) return YGHV_MAP_E_PATH;
    if (len >= cap) len = cap - 1;
    if (len == 0) {
        yghv_trace("map: payload length is 0");
        return YGHV_MAP_E_PATH;
    }

    while (n < len && p[n] != 0) n++;
    if (n == 0) {
        yghv_trace_u64("map: payload starts with zero, len", len);
        return YGHV_MAP_E_PATH;
    }

    /* LOG_* goes to DbgPrintEx, which needs a debugger attached; these two
     * write into progress.log so a live failure leaves a trace on disk. */
    yghv_trace_u64("map: path bytes", n);

    RtlCopyMemory(out, p, n);
    out[n] = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Opening the target                                                  */
/* ------------------------------------------------------------------ */

static ACCESS_MASK map_target_access(void)
{
    return PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
           PROCESS_QUERY_INFORMATION | PROCESS_CREATE_THREAD;
}

/*
 * Same shape as yghv_inj_open(): look the process up, then open a handle with
 * exactly the rights this file needs. The rights are one mask rather than
 * per-operation because every operation here writes, reads, allocates or
 * creates a thread -- a narrower mask would be a narrower tool, not a safer one.
 */
static int map_open_target(unsigned long pid, HANDLE *out_handle, PEPROCESS *out_proc)
{
    PEPROCESS proc = NULL;
    HANDLE h = NULL;
    NTSTATUS st;

    *out_handle = NULL;
    *out_proc = NULL;

    st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st) || !proc) return YGHV_MAP_E_ACCESS;

    st = ObOpenObjectByPointer(proc, OBJ_KERNEL_HANDLE, NULL, map_target_access(),
                               *PsProcessType, KernelMode, &h);
    if (!NT_SUCCESS(st) || !h) {
        ObDereferenceObject(proc);
        return YGHV_MAP_E_ACCESS;
    }

    *out_handle = h;
    *out_proc = proc;
    return 0;
}

static void map_close_target(HANDLE h, PEPROCESS proc)
{
    if (h) ZwClose(h);
    if (proc) ObDereferenceObject(proc);
}

/* ------------------------------------------------------------------ */
/* Reading the file                                                    */
/* ------------------------------------------------------------------ */

/*
 * A file path arrives as ASCII from the client, and TWO conversions are needed
 * before the object manager will accept it.
 *
 * 1. ASCII -> UNICODE_STRING (RtlAnsiStringToUnicodeString, allocated).
 *
 * 2. Win32 path -> NT object-manager path. THIS IS THE ONE THAT COSTS A ROUND.
 *    ZwCreateFile takes an object name, not a Win32 path: "C:\Windows\x.dll"
 *    is not a name the object manager can resolve, so it is looked up relative
 *    to the current directory and fails with STATUS_OBJECT_NAME_NOT_FOUND --
 *    which this file reported as "path empty, too long, or not openable", a
 *    message that says nothing about the real cause.
 *
 *    Measured, three deployments: `inject section <pid> version.dll` answered
 *    E_PATH with the path demonstrably at byte 40 of the request. The two
 *    zeroing bugs found on the way were real and are fixed, but this was the
 *    wall behind them: the client was right, the buffer was intact, and the
 *    name simply was not an object-manager name.
 *
 *    So a drive-letter path becomes \??\C:\..., and a path that is already
 *    \??\ or \Device\ is passed through untouched.
 */
static int map_build_path(const char *path, UNICODE_STRING *us)
{
    ANSI_STRING as;
    char full[YGHV_MAP_MAX_PATH + 8];
    uint32_t n = 0;
    uint32_t i;

    if (!path || !path[0]) return YGHV_MAP_E_PATH;
    while (n <= YGHV_MAP_MAX_PATH && path[n]) n++;
    if (n == 0 || n > YGHV_MAP_MAX_PATH) return YGHV_MAP_E_PATH;

    RtlZeroMemory(full, sizeof(full));

    if (path[0] == 0x5C && path[1] == 0x5C && path[2] != 0) {
        /* already \\??\... or \\Device\... */
        for (i = 0; i < n; i++) full[i] = path[i];
        full[n] = 0;
    } else if (n >= 2 && path[1] == 0x3A) {
        /*
         * "C:..." -> "\??\C:..."  (SEE THE MEASUREMENT BELOW)
         *
         * THE PREFIX IS ONE BACKSLASH, NOT TWO, AND THAT COST A ROUND.
         * The first version wrote two, composing "\\??\C:\Windows\..." --
         * and "\\" starts the UNC form, so the object manager read "??" as a
         * SERVER name, refused it, and answered STATUS_OBJECT_NAME_INVALID
         * (0xC0000033) on every call.
         *
         * What made it visible: the composed string was printed into
         * progress.log next to the status. Until then the log could only say
         * "the path arrived, 31 bytes" and "the open failed, 0xC0000033", and
         * the actual name lived in the gap between those two facts.
         *
         * With one backslash "\??" is the local alias for \Device, and the
         * drive letter resolves the way every kernel file open expects.
         */
        full[0] = 0x5C; full[1] = 0x3F; full[2] = 0x3F; full[3] = 0x5C;
        for (i = 0; i < n && (i + 4) < sizeof(full); i++) full[i + 4] = path[i];
        full[i + 4] = 0;
    } else {
        /* a relative name the object manager resolves against the process CWD;
         * accepted as-is rather than guessed at */
        for (i = 0; i < n; i++) full[i] = path[i];
        full[n] = 0;
    }

    /*
     * Print the COMPOSED name, not the input: the previous round could only
     * report "the path arrived" and "the open failed", which left the actual
     * string in the gap between them. This line closes that gap.
     */
    yghv_trace(full);

    RtlInitAnsiString(&as, full);
    if (!NT_SUCCESS(RtlAnsiStringToUnicodeString(us, &as, TRUE))) {
        yghv_trace("map: ansi->unicode conversion failed");
        return YGHV_MAP_E_PATH;
    }
    return 0;
}

static int map_open_file(const char *path, HANDLE *out_handle, uint64_t *out_size)
{
    UNICODE_STRING us;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    FILE_STANDARD_INFORMATION fsi;
    NTSTATUS st;
    HANDLE h = NULL;
    int rc;

    *out_handle = NULL;
    *out_size = 0;

    rc = map_build_path(path, &us);
    if (rc != 0) return rc;

    InitializeObjectAttributes(&oa, &us, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);

    /*
     * Shared read/write, not exclusive: the point of mapping someone else's
     * file is that it is in use. FILE_SYNCHRONOUS_IO_NONALERT makes every read
     * below a blocking call at PASSIVE_LEVEL instead of something that returns
     * STATUS_PENDING against an event this file would have to own.
     */
    st = ZwCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL,
                      FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN,
                      FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE,
                      NULL, 0);
    RtlFreeUnicodeString(&us);
    if (!NT_SUCCESS(st) || !h) {
        /*
         * The status goes to the log, not to the client: one error code cannot
         * carry both "the name did not resolve" and "the file is a directory",
         * and the previous version answered E_PATH for everything, which is the
         * shape of message that sends the next reader to the wrong file.
         */
        yghv_trace_u64("map: file open status", (uint64_t)(ULONG)st);
        return YGHV_MAP_E_PATH;
    }

    RtlZeroMemory(&fsi, sizeof(fsi));
    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    if (!NT_SUCCESS(st)) {
        yghv_trace_u64("map: file size query status", (uint64_t)(ULONG)st);
        ZwClose(h);
        return YGHV_MAP_E_PATH;
    }

    *out_size = (uint64_t)fsi.EndOfFile.QuadPart;
    if (*out_size < sizeof(uint64_t) || *out_size > YGHV_MAP_MAX_FILE) {
        ZwClose(h);
        return YGHV_MAP_E_SPACE;
    }

    *out_handle = h;
    return 0;
}

/* Read at an explicit offset until 'want' bytes or end of file. A short read is
 * not an error -- the caller checks 'got'. */
static int map_read_at(HANDLE fh, uint64_t offset, void *buf, uint32_t want,
                       uint32_t *got)
{
    IO_STATUS_BLOCK iosb;
    LARGE_INTEGER off;
    NTSTATUS st;
    uint32_t total = 0;

    if (got) *got = 0;

    while (total < want) {
        uint32_t chunk = want - total;

        if (chunk > 0x10000u) chunk = 0x10000u;
        off.QuadPart = (LONGLONG)(offset + total);
        RtlZeroMemory(&iosb, sizeof(iosb));
        st = ZwReadFile(fh, NULL, NULL, NULL, &iosb,
                        (uint8_t *)buf + total, chunk, &off, NULL);
        if (st == STATUS_END_OF_FILE) break;
        if (!NT_SUCCESS(st)) return YGHV_MAP_E_PATH;
        if (iosb.Information == 0) break;
        total += (uint32_t)iosb.Information;
    }

    if (got) *got = total;
    if (total == 0) return YGHV_MAP_E_PATH;
    return 0;
}

/*
 * The whole file into pool. Paged pool, not non-paged: this buffer is only ever
 * touched at PASSIVE_LEVEL and 16 MB of non-paged pool would be a rude way to
 * hold a DLL.
 */
static int map_read_all(const char *path, uint8_t **out_buf, uint32_t *out_len)
{
    HANDLE fh = NULL;
    uint8_t *buf = NULL;
    uint64_t size = 0;
    uint32_t got = 0;
    int rc;

    *out_buf = NULL;
    *out_len = 0;

    rc = map_open_file(path, &fh, &size);
    if (rc != 0) return rc;

    buf = (uint8_t *)ExAllocatePoolWithTag(PagedPool, (SIZE_T)size, YGHV_MAP_TAG);
    if (!buf) {
        ZwClose(fh);
        return YGHV_MAP_E_SPACE;
    }

    rc = map_read_at(fh, 0, buf, (uint32_t)size, &got);
    ZwClose(fh);
    if (rc != 0) {
        ExFreePoolWithTag(buf, YGHV_MAP_TAG);
        return rc;
    }

    *out_buf = buf;
    *out_len = got;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Calling one function in the target and reading its return value      */
/* ------------------------------------------------------------------ */

/*
 * Poll the mailbox until the stub writes its done flag.
 *
 * Bounded on purpose: a DllMain that waits on a mutex held by a thread the
 * caller suspended never finishes, and an unbounded wait inside an IOCTL is a
 * machine that stops answering. The caller is told "did not finish" and gets
 * the stub address, so the stuck thread is visible rather than mysterious.
 */
static int map_wait_mailbox(PEPROCESS proc, uint64_t mailbox_va, uint64_t *ret_out)
{
    LARGE_INTEGER interval;
    uint32_t waited = 0;

    interval.QuadPart = MAP_POLL_TICKS;

    while (waited < MAP_WAIT_MS) {
        uint64_t done = 0;
        SIZE_T n = 0;

        if (NT_SUCCESS(yghv_mem_read(proc, mailbox_va, &done, sizeof(done), &n, NULL)) &&
            n == sizeof(done) && done == 1) {
            uint64_t ret = 0;
            SIZE_T n2 = 0;

            /*
             * READ BACK BOTH SLOTS, AND TRACE THEM. On msimg32 this answered
             * 0x7FFBED146B01 for every entry point tried -- including two that
             * differ by one byte, which cannot share a return value unless the
             * value did not come from the callee at all. The trace is what turns
             * "the number looks wrong" into "this is what the page holds".
             */
            if (NT_SUCCESS(yghv_mem_read(proc, mailbox_va + 8, &ret, sizeof(ret),
                                         &n2, NULL)) && n2 == sizeof(ret)) {
                if (ret_out) *ret_out = ret;
            }
            yghv_trace_u64("map: mailbox done", done);
            yghv_trace_u64("map: mailbox ret", ret);
            yghv_trace_u64("map: mailbox va", mailbox_va);
            return 0;
        }

        KeDelayExecutionThread(KernelMode, FALSE, &interval);
        waited += MAP_POLL_MS;
    }

    return 1;
}

/*
 * Allocate a stub page and a mailbox page in the target, call 'entry' with
 * (hinst, reason, NULL), wait for the result, and free both pages when the call
 * finished.
 *
 * When the call does NOT finish, both pages stay allocated and their addresses
 * are reported. Freeing a page while a thread is still executing in it is a
 * bug with a delay fuse: the crash lands later, in whatever the thread does
 * next, and points at nothing.
 */
static int map_call_remote(unsigned long pid, PEPROCESS proc, uint64_t entry,
                           uint64_t hinst, uint32_t reason, uint64_t *ret_out,
                           uint64_t *stub_out, uint64_t *mailbox_out)
{
    uint8_t stub[MAP_STUB_STRIDE];
    uint8_t zeros[16];
    uint64_t stub_va = 0;
    uint64_t mailbox_va = 0;
    uint32_t code_len;
    unsigned long tid = 0;
    SIZE_T n = 0;
    int rc;

    if (ret_out) *ret_out = 0;
    if (stub_out) *stub_out = 0;
    if (mailbox_out) *mailbox_out = 0;
    if (entry == 0) return YGHV_MAP_E_ENTRY;

    rc = yghv_inj_alloc(pid, &stub_va, 0x1000, PAGE_EXECUTE_READWRITE);
    if (rc != YGHV_INJ_OK) return YGHV_MAP_E_SPACE;

    rc = yghv_inj_alloc(pid, &mailbox_va, 0x1000, PAGE_READWRITE);
    if (rc != YGHV_INJ_OK) {
        yghv_inj_free(pid, stub_va, 0x1000);
        return YGHV_MAP_E_SPACE;
    }

    if (stub_out) *stub_out = stub_va;
    if (mailbox_out) *mailbox_out = mailbox_va;

    RtlZeroMemory(stub, sizeof(stub));
    code_len = map_build_stub(stub, entry, hinst, mailbox_va, reason);

    if (!NT_SUCCESS(yghv_mem_write(proc, stub_va, stub, code_len, &n, NULL)) ||
        n != code_len) {
        yghv_inj_free(pid, mailbox_va, 0x1000);
        yghv_inj_free(pid, stub_va, 0x1000);
        if (stub_out) *stub_out = 0;
        if (mailbox_out) *mailbox_out = 0;
        return YGHV_MAP_E_ENTRY;
    }

    /* The done flag must be a definite 0 before the thread starts, or the first
     * poll reads the previous call's flag and reports the wrong result. */
    RtlZeroMemory(zeros, sizeof(zeros));
    if (!NT_SUCCESS(yghv_mem_write(proc, mailbox_va, zeros, sizeof(zeros), &n, NULL))) {
        yghv_inj_free(pid, mailbox_va, 0x1000);
        yghv_inj_free(pid, stub_va, 0x1000);
        if (stub_out) *stub_out = 0;
        if (mailbox_out) *mailbox_out = 0;
        return YGHV_MAP_E_ENTRY;
    }

    rc = yghv_inj_thread(pid, stub_va, 0, 0, &tid);
    if (rc != YGHV_INJ_OK) {
        yghv_inj_free(pid, mailbox_va, 0x1000);
        yghv_inj_free(pid, stub_va, 0x1000);
        if (stub_out) *stub_out = 0;
        if (mailbox_out) *mailbox_out = 0;
        return YGHV_MAP_E_ENTRY;
    }

    if (map_wait_mailbox(proc, mailbox_va, ret_out) != 0) {
        LOG_WARN("map: remote call did not finish entry=0x%llx stub=0x%llx",
                 entry, stub_va);
        return YGHV_MAP_E_ENTRY;    /* pages deliberately kept */
    }

    yghv_inj_free(pid, mailbox_va, 0x1000);
    yghv_inj_free(pid, stub_va, 0x1000);
    if (stub_out) *stub_out = 0;
    if (mailbox_out) *mailbox_out = 0;
    return 0;
}

/* ------------------------------------------------------------------ */
/* Laying an image out by hand                                         */
/* ------------------------------------------------------------------ */

/*
 * Copy a file image into the target at 'base': the headers, then each section's
 * raw bytes at its virtual offset.
 *
 * Bytes that the file does not carry (the tail of a section whose virtual size
 * exceeds its raw size, the whole of a .bss) are left as they are -- which is
 * zero, because the allocation came from a fresh commit. Writing an explicit
 * zero would be the same result for more work, and would also overwrite a
 * neighbouring section if the clamp below ever slipped.
 */
static int map_copy_image(PEPROCESS proc, const uint8_t *file, uint32_t file_len,
                          const yghv_pe_image_t *img, uint64_t base)
{
    uint32_t hdr = img->size_of_headers;
    uint32_t i;
    SIZE_T n = 0;

    if (hdr == 0) hdr = 0x400;
    if (hdr > file_len || hdr > img->size_of_image) return YGHV_MAP_E_PARSE;

    if (!NT_SUCCESS(yghv_mem_write(proc, base, file, hdr, &n, NULL)) || n != hdr) {
        return YGHV_MAP_E_VIEW;
    }

    for (i = 0; i < img->section_count; i++) {
        const yghv_pe_section_t *s = &img->sections[i];
        uint32_t len = s->raw_size;

        if (len == 0) continue;                    /* .bss: already zero */
        if (s->raw_ptr >= file_len) continue;      /* nothing backed by the file */

        if ((uint64_t)s->raw_ptr + len > file_len) {
            len = (uint32_t)(file_len - s->raw_ptr);
        }
        /* A section's virtual extent is what the image believes it owns; a raw
         * size larger than it is a truncated-at-load image, not a bigger one. */
        if (s->vsize && len > s->vsize) len = s->vsize;
        if ((uint64_t)s->va + len > img->size_of_image) {
            if (s->va >= img->size_of_image) return YGHV_MAP_E_PARSE;
            len = img->size_of_image - s->va;
        }
        if (len == 0) continue;

        if (!NT_SUCCESS(yghv_mem_write(proc, base + s->va, file + s->raw_ptr, len,
                                       &n, NULL)) || n != len) {
            LOG_ERROR("map: copy failed at 0x%llx len=0x%x", base + s->va, len);
            return YGHV_MAP_E_VIEW;
        }
    }

    return 0;
}

/* Section characteristics -> the protection a real loader would ask for. */
static ULONG map_section_protect(const yghv_pe_section_t *s)
{
    uint8_t x = (s->characteristics & IMAGE_SCN_MEM_EXECUTE) ? 1 : 0;
    uint8_t w = (s->characteristics & IMAGE_SCN_MEM_WRITE) ? 1 : 0;

    if (x && w) return PAGE_EXECUTE_READWRITE;
    if (x) return PAGE_EXECUTE_READ;
    if (w) return PAGE_READWRITE;
    return PAGE_READONLY;
}

/*
 * Apply the image's own section protections, plus PAGE_READONLY on the headers.
 *
 * .reloc deliberately keeps whatever the image asked for (READONLY, not
 * NOACCESS): a loader that erases it makes op 25 impossible to run afterwards
 * on the same image, and being able to re-run a step against a live image is
 * worth more here than reclaiming one page of address space.
 */
static int map_protect_image(HANDLE ph, uint64_t base, const yghv_pe_image_t *img)
{
    uint32_t i;
    ULONG old = 0;
    PVOID va;
    SIZE_T sz;
    NTSTATUS st;

    if (img->size_of_headers) {
        va = (PVOID)(ULONG_PTR)base;
        sz = img->size_of_headers;
        st = ZwProtectVirtualMemory(ph, &va, &sz, PAGE_READONLY, &old);
        if (!NT_SUCCESS(st)) return YGHV_MAP_E_ACCESS;
    }

    for (i = 0; i < img->section_count; i++) {
        const yghv_pe_section_t *s = &img->sections[i];
        uint32_t len = s->vsize ? s->vsize : s->raw_size;

        if (len == 0) continue;
        if (s->va >= img->size_of_image) continue;
        if ((uint64_t)s->va + len > img->size_of_image) {
            len = img->size_of_image - s->va;
        }

        va = (PVOID)(ULONG_PTR)(base + s->va);
        sz = len;
        st = ZwProtectVirtualMemory(ph, &va, &sz, map_section_protect(s), &old);
        if (!NT_SUCCESS(st)) {
            LOG_ERROR("map: protect failed at 0x%llx rc=0x%x", base + s->va, st);
            return YGHV_MAP_E_ACCESS;
        }
    }

    return 0;
}

/* ------------------------------------------------------------------ */
/* Import resolution policy                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    PEPROCESS proc;
    unsigned long pid;
    uint32_t    loaded;      /* modules brought in by a remote load */
} map_resolve_ctx_t;

static uint64_t map_resolve(void *ctx, uint64_t module_base, const char *name,
                            uint16_t ordinal, uint8_t by_ordinal)
{
    map_resolve_ctx_t *c = (map_resolve_ctx_t *)ctx;
    int err = 0;

    if (!c || !c->proc || !module_base) return 0;

    if (by_ordinal) {
        return yghv_pe_resolve_export_ordinal(c->proc, module_base, ordinal, &err);
    }
    if (!name || !name[0]) return 0;
    return yghv_pe_resolve_export(c->proc, module_base, name, &err);
}

/*
 * Load a module the target does not already have, by asking the target's own
 * loader to do it.
 *
 * This is the one place in this file that runs code the caller did not ask for
 * at that moment, and it is worth its own paragraph. A driver has no
 * LoadLibrary; the only loader that can bring in an arbitrary DLL is the one
 * inside the target process. So the name is widened, written into the target,
 * and a thread is started on the target's own LoadLibraryW -- the same call the
 * process would make itself, with the same caveat: whatever that DLL's DllMain
 * does, it does inside the target.
 *
 * The thread is not joined. What is polled instead is the module LIST, because
 * the list is what the caller needs and the thread may legitimately outlive the
 * module's registration. The wide name is left allocated rather than freed: the
 * loader may still be reading it, a few dozen bytes are not worth a race, and
 * freeing it is the kind of optimisation that produces a crash in a process
 * this driver does not own.
 */
static uint64_t map_load_module(void *ctx, const char *module_name)
{
    map_resolve_ctx_t *c = (map_resolve_ctx_t *)ctx;
    uint64_t loader_va = 0;
    uint64_t wide_va = 0;
    uint64_t found = 0;
    uint8_t *wide = NULL;
    uint32_t name_len = 0;
    uint32_t wide_bytes;
    unsigned long tid = 0;
    LARGE_INTEGER interval;
    uint32_t waited = 0;
    int err = 0;
    SIZE_T n = 0;
    int rc;

    if (!c || !c->proc || !module_name || !module_name[0]) return 0;

    while (name_len < 256u && module_name[name_len]) name_len++;
    if (name_len == 0 || name_len >= 256u) return 0;

    /* The target's own loader entry point: kernel32 first, kernelbase second
     * (Windows 7 and later split it exactly this way). */
    {
        uint64_t h = yghv_pe_find_module(c->proc, "kernel32.dll", &err);
        if (!h) h = yghv_pe_find_module(c->proc, "kernelbase.dll", &err);
        if (!h) return 0;
        loader_va = yghv_pe_resolve_export(c->proc, h, "LoadLibraryW", &err);
        if (!loader_va) return 0;
    }

    wide_bytes = (name_len + 1u) * sizeof(WCHAR);
    wide = (uint8_t *)ExAllocatePoolWithTag(PagedPool, wide_bytes, YGHV_MAP_TAG);
    if (!wide) return 0;

    RtlZeroMemory(wide, wide_bytes);
    {
        ULONG written = 0;
        if (!NT_SUCCESS(RtlMultiByteToUnicodeN((PWCH)wide, wide_bytes, &written,
                                               (PCHAR)module_name, name_len))) {
            ExFreePoolWithTag(wide, YGHV_MAP_TAG);
            return 0;
        }
    }

    rc = yghv_inj_alloc(c->pid, &wide_va, wide_bytes, PAGE_READWRITE);
    if (rc != YGHV_INJ_OK) {
        ExFreePoolWithTag(wide, YGHV_MAP_TAG);
        return 0;
    }

    if (!NT_SUCCESS(yghv_mem_write(c->proc, wide_va, wide, wide_bytes, &n, NULL)) ||
        n != wide_bytes) {
        yghv_inj_free(c->pid, wide_va, wide_bytes);
        ExFreePoolWithTag(wide, YGHV_MAP_TAG);
        return 0;
    }
    ExFreePoolWithTag(wide, YGHV_MAP_TAG);

    rc = yghv_inj_thread(c->pid, loader_va, wide_va, 0, &tid);
    if (rc != YGHV_INJ_OK) {
        yghv_inj_free(c->pid, wide_va, wide_bytes);
        return 0;
    }

    /* The module appears in the target's module list once the loader has
     * inserted it, which is before its DllMain finishes -- exactly the point at
     * which its exports become usable. */
    interval.QuadPart = MAP_POLL_TICKS;
    while (waited < MAP_WAIT_MS) {
        err = 0;
        found = yghv_pe_find_module(c->proc, module_name, &err);
        if (found) break;
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
        waited += MAP_POLL_MS;
    }

    if (found) c->loaded++;
    return found;
}

/* ------------------------------------------------------------------ */
/* 23 -- image section                                                 */
/* ------------------------------------------------------------------ */

int yghv_map_section(unsigned long pid, const char *path, uint64_t *out)
{
    HANDLE fh = NULL;
    HANDLE sh = NULL;
    HANDLE ph = NULL;
    PEPROCESS proc = NULL;
    uint8_t *hdr = NULL;
    uint32_t got = 0;
    uint64_t fsize = 0;
    uint64_t preferred = 0;
    uint64_t landed = 0;
    yghv_pe_image_t img;
    yghv_pe_image_t timg;
    PVOID view;
    SIZE_T vsize;
    NTSTATUS st;
    int rc;
    int verr = 0;

    rc = map_open_file(path, &fh, &fsize);
    if (rc != 0) {
        LOG_ERROR("map: file open failed rc=0x%x", rc);
        return rc;
    }

    hdr = (uint8_t *)ExAllocatePoolWithTag(NonPagedPool, MAP_HDR_READ, YGHV_MAP_TAG);
    if (!hdr) {
        ZwClose(fh);
        return YGHV_MAP_E_SPACE;
    }

    rc = map_read_at(fh, 0, hdr, MAP_HDR_READ, &got);
    if (rc == 0) {
        rc = yghv_pe_parse_buffer(hdr, got, &img);
        if (rc == YGHV_PE_E_READ) rc = YGHV_MAP_E_PARSE;
        else if (rc != YGHV_PE_OK) rc = YGHV_MAP_E_PARSE;
    }
    ExFreePoolWithTag(hdr, YGHV_MAP_TAG);
    hdr = NULL;
    if (rc != 0) {
        ZwClose(fh);
        LOG_ERROR("map: header parse failed rc=0x%x", rc);
        return rc;
    }

    if (img.size_of_image == 0 || img.size_of_image > YGHV_MAP_MAX_IMAGE) {
        ZwClose(fh);
        return YGHV_MAP_E_SPACE;
    }
    preferred = img.image_base;

    /*
     * SEC_IMAGE asks the memory manager to build the section from the file's
     * own layout and to apply the image's relocations, so this operation gets
     * page sharing and a correct image for free -- and gets no import fixup at
     * all, which is why op 26 exists.
     */
    st = ZwCreateSection(&sh, SECTION_ALL_ACCESS, NULL, NULL, PAGE_READONLY,
                         SEC_IMAGE, fh);
    ZwClose(fh);            /* the section holds its own reference to the file */
    fh = NULL;
    if (!NT_SUCCESS(st) || !sh) {
        LOG_ERROR("map: section create failed rc=0x%x", st);
        return YGHV_MAP_E_SECTION;
    }

    rc = map_open_target(pid, &ph, &proc);
    if (rc != 0) {
        ZwClose(sh);
        return rc;
    }

    /*
     * Ask for the preferred base first: an image at its own base needs no
     * relocation at all, its pointers are already right, and a module-stomp
     * address chosen by the caller is honoured. The empty-address retry covers
     * the legitimate case where that range is taken -- the memory manager then
     * relocates, which an image without a relocation directory cannot survive
     * (and reports by failing).
     */
    view = (PVOID)(ULONG_PTR)preferred;
    vsize = 0;
    st = ZwMapViewOfSection(sh, ph, &view, 0, 0, NULL, &vsize, ViewUnmap, 0,
                            PAGE_READONLY);
    if (!NT_SUCCESS(st)) {
        LOG_WARN("map: preferred base busy, retrying anywhere preferred=0x%llx", preferred);
        view = NULL;
        vsize = 0;
        st = ZwMapViewOfSection(sh, ph, &view, 0, 0, NULL, &vsize, ViewUnmap, 0,
                                PAGE_READONLY);
    }
    if (!NT_SUCCESS(st) || !view) {
        LOG_ERROR("map: view failed rc=0x%x", st);
        ZwClose(sh);
        map_close_target(ph, proc);
        return YGHV_MAP_E_VIEW;
    }

    landed = (uint64_t)(ULONG_PTR)view;

    /*
     * Verify by reading the headers back out of the target: a mapping that
     * succeeded is not yet a mapping that says what the file said, and the
     * difference is precisely what the caller is about to rely on.
     */
    RtlZeroMemory(&timg, sizeof(timg));
    if (yghv_pe_parse(proc, landed, &timg) != YGHV_PE_OK) {
        RtlCopyMemory(&timg, &img, sizeof(timg));
        verr = 1;
    }

    out[YGHV_MAP_Q_BASE] = landed;
    out[YGHV_MAP_Q_SIZE] = timg.size_of_image ? timg.size_of_image : img.size_of_image;
    out[YGHV_MAP_Q_SECTIONS] = timg.section_count ? timg.section_count : img.section_count;
    out[YGHV_MAP_Q_ENTRY_VA] = landed + timg.entry_rva;
    out[YGHV_MAP_Q_STAGE] = YGHV_MAP_STAGE_HEADERS | YGHV_MAP_STAGE_SECTIONS;
    out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_STAGE + 1;

    LOG_INFO("map: section mapped base=0x%llx size=0x%x verify=%d",
             landed, timg.size_of_image, verr ? 1 : 0);

    /* The section handle goes, the view stays: a mapped view is a reference of
     * its own, and the image is the deliverable of this operation. */
    ZwClose(sh);
    map_close_target(ph, proc);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 24 -- manual map                                                    */
/* ------------------------------------------------------------------ */

int yghv_map_manual(unsigned long pid, const char *path, uint64_t want_base,
                    unsigned long flags, uint64_t *out)
{
    uint8_t *file = NULL;
    uint32_t file_len = 0;
    HANDLE ph = NULL;
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    yghv_pe_image_t timg;
    yghv_pe_stats_t stats;
    map_resolve_ctx_t rctx;
    uint64_t base = 0;
    uint64_t stage = 0;
    uint64_t preferred = 0;
    int rc;

    rc = map_read_all(path, &file, &file_len);
    if (rc != 0) {
        LOG_ERROR("map: manual read failed rc=0x%x", rc);
        return rc;
    }

    RtlZeroMemory(&img, sizeof(img));
    rc = yghv_pe_parse_buffer(file, file_len, &img);
    if (rc != YGHV_PE_OK) {
        ExFreePoolWithTag(file, YGHV_MAP_TAG);
        LOG_ERROR("map: manual parse failed rc=0x%x", rc);
        return YGHV_MAP_E_PARSE;
    }

    if (img.size_of_image == 0 || img.size_of_image > YGHV_MAP_MAX_IMAGE) {
        ExFreePoolWithTag(file, YGHV_MAP_TAG);
        return YGHV_MAP_E_SPACE;
    }
    preferred = img.image_base;
    stage |= YGHV_MAP_STAGE_HEADERS;

    rc = map_open_target(pid, &ph, &proc);
    if (rc != 0) {
        ExFreePoolWithTag(file, YGHV_MAP_TAG);
        return rc;
    }

    base = want_base;
    rc = yghv_inj_alloc(pid, &base, img.size_of_image, PAGE_READWRITE);
    if (rc != YGHV_INJ_OK) {
        ExFreePoolWithTag(file, YGHV_MAP_TAG);
        map_close_target(ph, proc);
        LOG_ERROR("map: manual allocation failed rc=0x%x want=0x%llx", rc, want_base);
        return YGHV_MAP_E_SECTION;
    }

    /* From here on every failure frees the image: a half-built image is not a
     * result, and leaving it mapped hides that the operation failed. */
    rc = map_copy_image(proc, file, file_len, &img, base);
    if (rc != 0) goto fail_free;
    stage |= YGHV_MAP_STAGE_SECTIONS;

    ExFreePoolWithTag(file, YGHV_MAP_TAG);
    file = NULL;

    RtlZeroMemory(&timg, sizeof(timg));
    if (yghv_pe_parse(proc, base, &timg) != YGHV_PE_OK) {
        rc = YGHV_MAP_E_PARSE;
        goto fail_free;
    }
    if (timg.size_of_image != img.size_of_image ||
        timg.section_count != img.section_count ||
        timg.entry_rva != img.entry_rva) {
        /* The bytes read back do not describe the file that was just written. */
        rc = YGHV_MAP_E_PARSE;
        goto fail_free;
    }

    /*
     * The header still claims the preferred base, and that claim is exactly
     * what the relocation pass needs: the delta is the distance between where
     * the linker thought the image would live and where it actually landed.
     */
    RtlZeroMemory(&stats, sizeof(stats));
    rc = yghv_pe_apply_relocs(proc, base, timg.image_base, &timg, &stats);
    if (rc != YGHV_PE_OK) {
        rc = YGHV_MAP_E_RELOC;
        goto fail_free;
    }
    stage |= YGHV_MAP_STAGE_RELOCS;

    RtlZeroMemory(&rctx, sizeof(rctx));
    rctx.proc = proc;
    rctx.pid = pid;

    rc = yghv_pe_fill_imports(proc, base, &timg, map_load_module, map_resolve,
                              &rctx, &stats);
    if (rc != YGHV_PE_OK) {
        out[YGHV_MAP_Q_BASE] = base;
        out[YGHV_MAP_Q_IMPORT_OK] = stats.imports_resolved;
        out[YGHV_MAP_Q_IMPORT_BAD] = stats.imports_failed;
        out[YGHV_MAP_Q_STAGE] = stage;
        out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_STAGE + 1;
        LOG_ERROR("map: manual import failed missing=0x%x", stats.imports_failed);
        rc = YGHV_MAP_E_IMPORT;
        goto fail_free;
    }
    stage |= YGHV_MAP_STAGE_IMPORTS;

    rc = map_protect_image(ph, base, &timg);
    if (rc != 0) goto fail_free;
    stage |= YGHV_MAP_STAGE_PROTECT;

    out[YGHV_MAP_Q_BASE] = base;
    out[YGHV_MAP_Q_SIZE] = timg.size_of_image;
    out[YGHV_MAP_Q_SECTIONS] = timg.section_count;
    out[YGHV_MAP_Q_ENTRY_VA] = base + timg.entry_rva;
    out[YGHV_MAP_Q_RELOC_OK] = stats.relocs_applied;
    out[YGHV_MAP_Q_RELOC_SKIP] = stats.relocs_skipped;
    out[YGHV_MAP_Q_IMPORT_OK] = stats.imports_resolved;
    out[YGHV_MAP_Q_IMPORT_BAD] = stats.imports_failed;
    out[YGHV_MAP_Q_STAGE] = stage;
    out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_STAGE + 1;

    LOG_INFO("map: manual laid out base=0x%llx size=0x%x reloc=%u/%u imp=%u/%u",
             base, timg.size_of_image, stats.relocs_applied, stats.relocs_skipped,
             stats.imports_resolved, stats.imports_failed);

    /* TLS and the entry point are RUN steps: their failure leaves the image in
     * place, because the layout is intact and only the caller knows whether it
     * still wants it. The stage mask is what separates "the layout is wrong"
     * from "the layout is fine and the code did not finish". */
    if (flags & YGHV_MAP_F_RUN_TLS) {
        uint64_t cb[YGHV_MAP_MAX_TLS];
        uint8_t truncated = 0;
        uint64_t started = 0;
        uint32_t t, have;
        int terr = 0;

        RtlZeroMemory(cb, sizeof(cb));
        have = yghv_pe_tls_callbacks(proc, base, &timg, cb, YGHV_MAP_MAX_TLS,
                                     &truncated, &terr);
        (void)truncated;

        out[YGHV_MAP_Q_TLS_COUNT] = have;

        if (terr != YGHV_PE_OK) {
            out[YGHV_MAP_Q_TLS_STARTED] = 0;
            out[YGHV_MAP_Q_STAGE] = stage;
            map_close_target(ph, proc);
            return YGHV_MAP_E_TLS;
        }

        for (t = 0; t < have; t++) {
            uint64_t ret = 0, stub = 0, box = 0;

            if (map_call_remote(pid, proc, cb[t], base, MAP_DLL_PROCESS_ATTACH,
                                &ret, &stub, &box) != 0) {
                out[YGHV_MAP_Q_TLS_STARTED] = started;
                out[YGHV_MAP_Q_STAGE] = stage;
                map_close_target(ph, proc);
                return YGHV_MAP_E_TLS;
            }
            started++;
        }

        stage |= YGHV_MAP_STAGE_TLS;
        out[YGHV_MAP_Q_TLS_STARTED] = started;
        out[YGHV_MAP_Q_STAGE] = stage;
    }

    if (flags & YGHV_MAP_F_CALL_ENTRY) {
        uint64_t ret = 0, stub = 0, box = 0;

        if (timg.entry_rva == 0) {
            map_close_target(ph, proc);
            return YGHV_MAP_E_ENTRY;
        }
        if (map_call_remote(pid, proc, base + timg.entry_rva, base,
                            MAP_DLL_PROCESS_ATTACH, &ret, &stub, &box) != 0) {
            out[YGHV_MAP_Q_STAGE] = stage;
            map_close_target(ph, proc);
            return YGHV_MAP_E_ENTRY;
        }
        stage |= YGHV_MAP_STAGE_ENTRY;
        out[YGHV_MAP_Q_ENTRY_RET] = ret;
        out[YGHV_MAP_Q_STAGE] = stage;
    }

    map_close_target(ph, proc);
    return 0;

fail_free:
    if (file) ExFreePoolWithTag(file, YGHV_MAP_TAG);
    if (base) yghv_inj_free(pid, base, img.size_of_image);
    map_close_target(ph, proc);
    LOG_ERROR("map: manual aborted stage=0x%llx rc=0x%x", stage, rc);
    return rc;
}

/* ------------------------------------------------------------------ */
/* 25 -- relocations                                                   */
/* ------------------------------------------------------------------ */

int yghv_map_relocs(unsigned long pid, uint64_t base, uint64_t preferred_base,
                    uint64_t *out)
{
    HANDLE ph = NULL;
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    yghv_pe_stats_t stats;
    int rc;

    if (base == 0) return YGHV_MAP_E_RELOC;

    rc = map_open_target(pid, &ph, &proc);
    if (rc != 0) return rc;

    RtlZeroMemory(&img, sizeof(img));
    rc = yghv_pe_parse(proc, base, &img);
    if (rc != YGHV_PE_OK) {
        map_close_target(ph, proc);
        return YGHV_MAP_E_PARSE;
    }

    /* 0 means "the header's own claim", which is what a caller who does not
     * know the preferred base wants. */
    if (preferred_base == 0) preferred_base = img.image_base;

    RtlZeroMemory(&stats, sizeof(stats));
    rc = yghv_pe_apply_relocs(proc, base, preferred_base, &img, &stats);
    map_close_target(ph, proc);
    if (rc != YGHV_PE_OK) {
        LOG_ERROR("map: reloc failed base=0x%llx rc=0x%x", base, rc);
        return YGHV_MAP_E_RELOC;
    }

    out[YGHV_MAP_Q_BASE] = base;
    out[YGHV_MAP_Q_RELOC_OK] = stats.relocs_applied;
    out[YGHV_MAP_Q_RELOC_SKIP] = stats.relocs_skipped;
    out[YGHV_MAP_Q_STAGE] = YGHV_MAP_STAGE_RELOCS;
    out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_STAGE + 1;

    LOG_INFO("map: reloc base=0x%llx preferred=0x%llx applied=%u skipped=%u",
             base, preferred_base, stats.relocs_applied, stats.relocs_skipped);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 26 -- imports                                                       */
/* ------------------------------------------------------------------ */

int yghv_map_imports(unsigned long pid, uint64_t base, uint64_t *out)
{
    HANDLE ph = NULL;
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    yghv_pe_stats_t stats;
    map_resolve_ctx_t rctx;
    int rc;

    if (base == 0) return YGHV_MAP_E_IMPORT;

    rc = map_open_target(pid, &ph, &proc);
    if (rc != 0) return rc;

    RtlZeroMemory(&img, sizeof(img));
    rc = yghv_pe_parse(proc, base, &img);
    if (rc != YGHV_PE_OK) {
        map_close_target(ph, proc);
        return YGHV_MAP_E_PARSE;
    }

    RtlZeroMemory(&stats, sizeof(stats));
    RtlZeroMemory(&rctx, sizeof(rctx));
    rctx.proc = proc;
    rctx.pid = pid;

    rc = yghv_pe_fill_imports(proc, base, &img, map_load_module, map_resolve,
                              &rctx, &stats);
    map_close_target(ph, proc);

    out[YGHV_MAP_Q_BASE] = base;
    out[YGHV_MAP_Q_IMPORT_OK] = stats.imports_resolved;
    out[YGHV_MAP_Q_IMPORT_BAD] = stats.imports_failed;
    out[YGHV_MAP_Q_STAGE] = YGHV_MAP_STAGE_IMPORTS;
    out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_STAGE + 1;

    if (rc != YGHV_PE_OK) {
        LOG_ERROR("map: import failed base=0x%llx ok=%u bad=%u", base,
                  stats.imports_resolved, stats.imports_failed);
        return YGHV_MAP_E_IMPORT;
    }

    LOG_INFO("map: import base=0x%llx resolved=%u loaded=%u", base,
             stats.imports_resolved, rctx.loaded);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 27 -- TLS callbacks                                                 */
/* ------------------------------------------------------------------ */

/*
 * Both DllMain and a TLS callback take (hinst, reason, reserved). The reason for
 * a process attach is the same number in both cases, so the same stub serves
 * both and there is one call path to prove on a machine.
 */
int yghv_map_tls(unsigned long pid, uint64_t base, unsigned long flags, uint64_t *out)
{
    HANDLE ph = NULL;
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    uint64_t cb[YGHV_MAP_MAX_TLS];
    uint32_t have = 0;
    uint32_t i = 0;
    uint32_t started = 0;
    uint8_t truncated = 0;
    int err = 0;
    int rc;

    if (base == 0) return YGHV_MAP_E_TLS;

    rc = map_open_target(pid, &ph, &proc);
    if (rc != 0) return rc;

    RtlZeroMemory(&img, sizeof(img));
    rc = yghv_pe_parse(proc, base, &img);
    if (rc != YGHV_PE_OK) {
        map_close_target(ph, proc);
        return YGHV_MAP_E_PARSE;
    }

    RtlZeroMemory(cb, sizeof(cb));
    have = yghv_pe_tls_callbacks(proc, base, &img, cb, YGHV_MAP_MAX_TLS, &truncated,
                                 &err);
    if (err != YGHV_PE_OK) {
        map_close_target(ph, proc);
        return YGHV_MAP_E_TLS;
    }

    out[YGHV_MAP_Q_BASE] = base;
    out[YGHV_MAP_Q_TLS_COUNT] = have;
    out[YGHV_MAP_Q_STAGE] = YGHV_MAP_STAGE_TLS;
    out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_TLS_FIRST + have;

    for (i = 0; i < have; i++) {
        out[YGHV_MAP_Q_TLS_FIRST + i] = cb[i];
    }

    /* Enumerating is the default: running an image's callbacks executes its
     * arbitrary code, and a caller that has not asked for that yet usually
     * wants the list to decide. */
    if (!(flags & YGHV_MAP_F_RUN_TLS)) {
        map_close_target(ph, proc);
        return 0;
    }

    for (i = 0; i < have; i++) {
        uint64_t ret = 0, stub = 0, box = 0;

        if (map_call_remote(pid, proc, cb[i], base, MAP_DLL_PROCESS_ATTACH, &ret,
                            &stub, &box) != 0) {
            out[YGHV_MAP_Q_TLS_STARTED] = started;
            map_close_target(ph, proc);
            return YGHV_MAP_E_TLS;
        }
        started++;
    }

    out[YGHV_MAP_Q_TLS_STARTED] = started;
    map_close_target(ph, proc);
    LOG_INFO("map: tls base=0x%llx callbacks=%u started=%u", base, have, started);
    return 0;
}

/* ------------------------------------------------------------------ */
/* 28 -- entry point                                                   */
/* ------------------------------------------------------------------ */

int yghv_map_entry(unsigned long pid, uint64_t base, uint64_t entry_va,
                   unsigned long flags, uint64_t *out)
{
    HANDLE ph = NULL;
    PEPROCESS proc = NULL;
    yghv_pe_image_t img;
    uint64_t entry = entry_va;
    uint64_t ret = 0;
    uint64_t stub = 0;
    uint64_t box = 0;
    int rc;

    (void)flags;

    if (base == 0) return YGHV_MAP_E_ENTRY;

    rc = map_open_target(pid, &ph, &proc);
    if (rc != 0) return rc;

    RtlZeroMemory(&img, sizeof(img));
    rc = yghv_pe_parse(proc, base, &img);
    if (rc != YGHV_PE_OK) {
        map_close_target(ph, proc);
        return YGHV_MAP_E_PARSE;
    }

    if (entry == 0) entry = base + img.entry_rva;
    out[YGHV_MAP_Q_BASE] = base;
    out[YGHV_MAP_Q_ENTRY_VA] = entry;
    out[YGHV_MAP_Q_STAGE] = YGHV_MAP_STAGE_ENTRY;
    out[YGHV_MAP_Q_OUT_USED] = YGHV_MAP_Q_STAGE + 1;

    if (entry == base) {
        /* No entry RVA and none supplied: a resource-only image. Not an error
         * in the image, but there is nothing to call. */
        map_close_target(ph, proc);
        return YGHV_MAP_E_ENTRY;
    }

    rc = map_call_remote(pid, proc, entry, base, MAP_DLL_PROCESS_ATTACH, &ret, &stub,
                         &box);
    map_close_target(ph, proc);
    if (rc != 0) {
        out[YGHV_MAP_Q_STAGE] = 0;
        return YGHV_MAP_E_ENTRY;
    }

    out[YGHV_MAP_Q_ENTRY_RET] = ret;
    LOG_INFO("map: entry base=0x%llx entry=0x%llx ret=0x%llx", base, entry, ret);
    return 0;
}

/* ------------------------------------------------------------------ */
/* Dispatch                                                            */
/* ------------------------------------------------------------------ */

/*
 * The six operations share one IOCTL and one request structure, so the client
 * has one reader and one error translator.
 *
 * THE STATUS SLOT
 *
 *   Ops 0..5 put success in out[0] and their code in out[1]. These six cannot:
 *   out[0] is the mapped base, and a successful map of a file whose preferred
 *   base is 0 would be indistinguishable from a failure. So the code lives in
 *   out[YGHV_MAP_Q_STATUS] and every other slot carries data, zero meaning "this
 *   operation did not fill it".
 *
 *   The IOCTL itself therefore succeeds for a failed operation: the status is
 *   data here, not a control-flow decision. A caller that ignored the slot would
 *   read a zero base and an empty stage mask, which is not mistakable for
 *   success.
 */
int yghv_map_dispatch(uint32_t op, uint32_t pid, uint64_t va, uint64_t arg0,
                      uint64_t arg1, uint32_t flags, const void *payload,
                      uint32_t payload_len, uint64_t *out, uint32_t out_qwords)
{
    char path[YGHV_MAP_MAX_PATH + 1];
    int rc;
    int need_path;

    (void)arg1;

    /*
     * 9.783: THE GUARD WAS ONE QWORD SHORT, AND THE HEADER SAID SO.
     *
     * It required `out_qwords >= YGHV_MAP_Q_OUT_USED + 1` = 13, but every arm
     * of the switch below writes out[YGHV_MAP_Q_STATUS] at the end -- index
     * 13, i.e. it needs 14. common/yghv_map.h:213 states the contract as
     * "below YGHV_MAP_Q_STATUS + 1 the call is refused", so the check and the
     * documented contract disagreed by exactly the one qword the status write
     * uses.
     *
     * Trigger: IOCTL 0x839 with in_len=40 and cbOutBuffer=104 (13 qwords). The
     * system buffer is max(40,104)=104 bytes and the status store lands at
     * offset 104..111 -- 8 bytes of nonpaged pool, from any op 8..11, reported
     * as STATUS_SUCCESS because `info` stays inside the buffer.
     *
     * Ask for the number the contract names, not one less.
     */
    if (!out || out_qwords < (YGHV_MAP_Q_STATUS + 1)) return YGHV_MAP_E_ACCESS;
    /*
     * 9.783: AND THE TLS ARM WRITES ABOVE THAT FLOOR.
     *
     * Op 10 stores its callbacks at out[YGHV_MAP_Q_TLS_FIRST] onwards, up to
     * YGHV_MAP_MAX_TLS (32) of them -- offsets 128..383. A caller that passes
     * the 14-qword floor above (112 bytes) would therefore still be overrun by
     * up to 280 bytes. The op is known before the zero-fill, so the capacity it
     * needs is checked here rather than left to the arm.
     */
    if (op == YGHV_MAP_OP_TLS &&
        out_qwords < (YGHV_MAP_Q_TLS_FIRST + YGHV_MAP_MAX_TLS))
        return YGHV_MAP_E_ACCESS;

    /*
     * 9.632b: THE PATH MUST BE COPIED OUT BEFORE THE REPLY IS CLEARED.
     *
     * payload points into the SAME METHOD_BUFFERED buffer as out, forty bytes
     * past its start. Clearing the reply therefore erases the path -- and the
     * clearing covers out_qwords, which is the caller's whole buffer, not just
     * the header. Every byte of the path goes to zero.
     *
     * Measured on the first live run: inject section 3748 version.dll answered
     * "path empty, too long, or not openable". The client sent the path
     * correctly; the driver read it after wiping it, and a legal argument was
     * reported as an illegal one. yghv_inject.c:528 records this exact trap for
     * the request header. This is the same trap one layer down, and it was
     * waiting because the header happened to be copied before the memset while
     * the payload was not.
     */
    need_path = (op == YGHV_MAP_OP_SECTION || op == YGHV_MAP_OP_MANUAL);
    if (need_path) {
        rc = map_path_from_payload(payload, payload_len, path, sizeof(path));
        if (rc != 0) {
            RtlZeroMemory(out, (SIZE_T)out_qwords * sizeof(uint64_t));
            out[YGHV_MAP_Q_STATUS] = (uint64_t)(uint32_t)rc;
            return rc;
        }
    }

    RtlZeroMemory(out, (SIZE_T)out_qwords * sizeof(uint64_t));

    switch (op) {
    case YGHV_MAP_OP_SECTION:
        rc = yghv_map_section(pid, path, out);
        break;

    case YGHV_MAP_OP_MANUAL:
        rc = yghv_map_manual(pid, path, arg0, flags, out);
        break;

    case YGHV_MAP_OP_RELOC:
        rc = yghv_map_relocs(pid, va, arg0, out);
        break;

    case YGHV_MAP_OP_IMPORT:
        rc = yghv_map_imports(pid, va, out);
        break;

    case YGHV_MAP_OP_TLS:
        rc = yghv_map_tls(pid, va, flags, out);
        break;

    case YGHV_MAP_OP_ENTRY:
        rc = yghv_map_entry(pid, va, arg0, flags, out);
        break;

    default:
        rc = YGHV_INJ_E_SIZE;
        break;
    }

    out[YGHV_MAP_Q_STATUS] = (uint64_t)(uint32_t)rc;
    return rc;
}
