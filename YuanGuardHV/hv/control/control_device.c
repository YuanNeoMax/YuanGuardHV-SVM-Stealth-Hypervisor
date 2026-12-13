#include <ntddk.h>
#include "control_ioctl.h"
#include "control_device.h"
#include "protect.h"
#include "mem_pte.h"      /* Phase 1: page-table walk (Engine B foundation) */
#include "mem_engine.h"   /* Phase 3: dual-engine typed access */
#include "mem_pa.h"       /* Phase 2: physical frame primitives */
#include "mem/mem_bench.h"    /* Phase 5 (Tier 1.5): Engine A vs B measurement */
#include "mem/mem_share.h"    /* Tier 2.4: zero-copy shared window */
#include "features/yghv_sections.h" /* Tier 7.1: own PE sections (read-only) */
#include "mem_selfmap.h"  /* Phase 2b: self-built mapping window */
#include "mem_coop.h"     /* Phase 7: guard cooperation */
#include "mem_island.h"   /* Phase 6: island (direct-map) access */
#include "mem_view.h"     /* Tier 4.1/4.3: split view + aliasing */
#include "yghv_cid.h"     /* 9.634: the CID table as an independent enumeration */
#include "mem_watch.h"    /* Tier 4.6: NPF watchpoints */
#include "mem_time.h"     /* Tier 4.2: O(1) snapshot/rollback */
#include "mem_cache.h"    /* Tier 4.7: cache behaviour control */
#include "mem_bp.h"       /* Tier 4.4: instruction-level access control */
#include "mem_frame.h"    /* Tier 4.5: frame ownership takeover */
#include "yghv_fail.h"     /* Tier 7.2/7.7: graceful degradation */
#include "yghv_crypto.h"   /* 9.342: SHA-256 */
#include "yghv_guard.h"    /* Tier 7.1/7.3: self-hiding + integrity */
#include "yghv_sentry.h"   /* Tier 7.4/7.5/7.6: timing/escape/surface */
#include "yghv_auth.h"     /* 9.371 (Tier 9.2): authenticated commands */
#include "yghv_etw.h"      /* 9.765: trace-session flags, no code patch */
#include "yghv_hide.h"     /* 9.765: blank a page in BOTH NPT tables */
#include "yghv_apc.h"      /* 9.765: pick a GUI thread, then aim its frame */
#include "common/yghv_nt.h" /* 9.590: pid via derived offset, not the import */
#include "common/yghv_proc.h" /* 9.591: process / thread control policy */
#include "common/yghv_inject.h" /* 9.592: injection primitives */
#include "common/yghv_pt.h"
#include "common/npt.h"      /* 9.678: the page-table pool refilled at PASSIVE */
#include "common/yghv_win.h" /* 9.594: window capture suppression */     /* 9.593: CR3 decode + page-table analysis */
#include "common/yghv_channel.h" /* 9.651: the doorbell's write queue, as numbers */
#include "common/yghv_integrity.h" /* 9.653: IDT / MajorFunction / own .text */
#include "debug.h"

/*
 * 9.368 (A4, Tier 5.4): the CPUID view policy lives in yghv_hv.cpp —
 * the module that owns the CPUID handler. PASSIVE setters, island-safe getters.
 */
extern int    yghv_hv_cpuid_view_set(UINT32 level);
extern UINT32 yghv_hv_cpuid_view_get(void);
extern void   yghv_hv_cpuid_view_stats(UINT64 *out);

/*
 * 9.372 (C1): the #BP exception intercept, opt-in. Default off, because an
 * exception intercept that was never measured is how the 205k #GP block produced
 * a 0xE2 (9.244). See the arming site in yghv_hv.cpp.
 */
extern int    yghv_hv_bp_int3_intercept(UINT32 on);
extern int    yghv_hv_bp_int3_intercept_get(void);
extern int    yghv_hv_bp_int3_apply_all(void);

/*
 * 9.368 (B1/B2, Tier 5.1): the guest's clock, controlled from the same place —
 * what the guest observes is one subject, and 7.6 already owns that subject.
 */
extern int    yghv_hv_tsc_offset_set(UINT64 offset);
extern UINT64 yghv_hv_tsc_offset_get(void);
extern int    yghv_hv_tsc_freeze(UINT32 on, UINT64 cr3, UINT32 max_ms);
extern void   yghv_hv_tsc_stats(UINT64 *out);
extern int    yghv_hv_tsc_armed(void);
extern void   yghv_hv_tsc_probe(UINT64 *out);
/* 9.384: the NPT page inventory, so a bugcheck's faulting address can be checked
 * arithmetically instead of guessed from a symbol. */
extern void     yghv_npt_pa_range(UINT64 *lo, UINT64 *hi);
extern int      yghv_npt_is_our_page(UINT64 pa);
extern UINT64   yghv_npt_alloc_count(void);
/* 9.390: the unload-progress page. Readable AFTER a fatal unload because it is
 * static, non-paged and never hidden. */
extern UINT64   yghv_ut_page_pa(void);
extern UINT32   yghv_ut_last_step(void);
extern UINT64   yghv_ut_last_value(void);

NTKERNELAPI PEPROCESS IoGetRequestorProcess(PIRP Irp);
/* Phase 1: the WDK km headers here do not declare this, so declare it
 * explicitly (the project does the same for the others above). */
NTKERNELAPI NTSTATUS PsLookupProcessByProcessId(HANDLE ProcessId,
                                                PEPROCESS *Process);
NTKERNELAPI NTSTATUS ZwFlushBuffersFile(HANDLE FileHandle,
                                        PIO_STATUS_BLOCK IoStatusBlock);

static PDEVICE_OBJECT g_yghv_device = NULL;

/*
 * 9.457 (Tier 7.1): A REMOVE LOCK, BECAUSE DELETING THE DEVICE DOES NOT CANCEL
 * THE WORK THAT IS STILL USING IT.
 *
 * The crash this fixes: 0x3B C0000005, rip = 0, at
 * yghv_control_dispatch_cleanup+0x2e. The instruction is
 * `call qword ptr [yghv_pa+0x28050]`, and +0x28050 is the eleventh slot of the
 * import address table - `ObfDereferenceObject`. Measured from the dump, that
 * slot read ZERO, so the call jumped to address 0 and took the machine down.
 *
 * A zero IAT slot means the image has already been unmapped: ntoskrnl resolves
 * the IAT when it loads a driver and clears it when it unloads one. So the fault
 * was not a bad function pointer, it was OUR CODE RUNNING AFTER OUR IMAGE WAS
 * GONE - reached through IRP_MJ_CLEANUP, i.e. a file handle being closed.
 *
 * The ordering that produced it: `yghv_control_device_cleanup` called
 * IoDeleteDevice and returned; the driver unloaded; a user-mode handle that had
 * been open all along was then closed, and the I/O manager dispatched CLEANUP to
 * a device object whose driver no longer existed. IoDeleteDevice removes the
 * DEVICE, it does not wait for outstanding IRPs or open handles - that is the
 * driver's job, and nothing here was doing it.
 *
 * So each entry point takes a reference on the way in and releases it on the way
 * out, and the unload path calls IoReleaseRemoveLockAndWait BEFORE deleting
 * anything. After it returns, no dispatch routine is running and none can start.
 *
 * WHY THIS BELONGS IN THE 7.1 ROUND: the section-hide work is what exercises the
 * cleanup path (guard entries are read back through the same handle), and a
 * crash there is indistinguishable from a crash in the hide. Fixing the ordering
 * first is what makes the next `section-hide 1` experiment readable.
 */
static IO_REMOVE_LOCK g_yghv_remove_lock;

/* Acquire for one request. FALSE means the device is being removed: complete
 * with STATUS_DELETE_PENDING rather than touching anything. */
static BOOLEAN yghv_ctl_acquire(PDEVICE_OBJECT dev)
{
    NTSTATUS st;

    if (!dev)
        return FALSE;

    st = IoAcquireRemoveLock(&g_yghv_remove_lock, NULL);
    return NT_SUCCESS(st) ? TRUE : FALSE;
}

static VOID yghv_ctl_release(PDEVICE_OBJECT dev)
{
    if (dev) {
        IoReleaseRemoveLock(&g_yghv_remove_lock, NULL);
    }
}


/*
 * 9.455 (Tier 7.1): the driver's own image range, for the sections report.
 *
 * Registered once at DriverEntry (where the DriverObject is in hand), read by the
 * sections command. Kept here rather than re-derived at IOCTL time because the
 * dispatcher never receives the DriverObject - and because two ways of computing
 * "our image" is two answers waiting to disagree.
 */
static PVOID    g_driver_start = NULL;
static uint32_t g_driver_size = 0;

extern void yghv_pa_set_driver_range(PVOID start, uint32_t size)
{
    InterlockedExchangePointer(&g_driver_start, start);
    InterlockedExchange((volatile LONG *)&g_driver_size, (LONG)size);
}

extern PVOID yghv_pa_driver_start(void)
{
    return InterlockedCompareExchangePointer(&g_driver_start, NULL, NULL);
}

extern uint32_t yghv_pa_driver_size(void)
{
    return (uint32_t)InterlockedCompareExchange((volatile LONG *)&g_driver_size, 0, 0);
}

/*
 * 9.452 (Tier 7.1): symbolic-link hide/enable, and a way to READ which state we
 * are in.
 *
 * `yghv_link_present` resolves the name through the object namespace instead of
 * consulting a flag. The difference matters and is the reason this file does not
 * keep a boolean: a cached flag reports what we asked for, while the namespace
 * reports what IS - and the failure mode Tier 7.1 is about is exactly "we believe
 * it is hidden while it is still resolvable". GiST 9.364 went after that class of
 * bug once already.
 */
static volatile LONG64 g_link_hide_changes = 0;

extern LONG64 yghv_link_hide_changes(void)
{
    return InterlockedCompareExchange64(&g_link_hide_changes, 0, 0);
}

/*
 * 9.452: THE HIDE IS TIMED, AND THAT IS THE WHOLE SAFETY ARGUMENT.
 *
 * Measured the hard way, immediately after building the one-way version:
 * `link-hide on` removes the name the CLIENT ITSELF opens the device through, so
 * `link-hide off` then failed with ERROR_FILE_NOT_FOUND. User mode cannot reach
 * `\Device\YuanGuardHV` directly (no `\\.\` prefix means no IoGetDeviceObject
 * resolution), so there is no second door: a naked removal is a one-way switch
 * that disables its own undo.
 *
 * This driver does have two other channels (the CPUID leaf and the Tier 2.4
 * shared window), but routing the undo through them means the undo path has a
 * DIFFERENT reachability than the do path - and an undo you cannot reach on the
 * same terms as the action is an undo you cannot prove.
 *
 * So the removal CARRIES ITS OWN RESTORE: a timer puts the name back after a
 * bounded interval. Three consequences, each deliberate:
 *
 *   1. The window is observable. A guest or scanner looking during it finds no
 *      name; looking after it finds the name again. That is a real, measurable
 *      property rather than a claim about a state nobody can inspect.
 *   2. The machine cannot be stranded. Even if the caller dies mid-operation,
 *      the timer fires.
 *   3. The client keeps working. It opens the device, asks for the hide, and can
 *      re-open once the timer has run - or simply reload the driver.
 *
 * The default window is short on purpose. Long enough to measure (a scan takes
 * milliseconds), short enough that nobody is locked out for long.
 */
#define YGHV_LINK_HIDE_MS 5000

static KTIMER g_link_timer;
static KDPC   g_link_dpc;
static PIO_WORKITEM g_link_work = NULL;
/* 9.783f: 1 while the item is queued or running. The guard below is documented
 * to be on "queued", not on "allocated", and nothing tracked that before. */
static volatile LONG g_link_queued = 0;
static volatile LONG  g_link_timer_armed = 0;

extern void yghv_link_restore_on_unload(void);

/*
 * The actual restore runs HERE, at PASSIVE, from a work item.
 *
 * The first version called IoCreateSymbolicLink straight from the timer DPC and
 * that is simply illegal: a DPC runs at DISPATCH, and IoCreateSymbolicLink
 * touches the object namespace, which requires PASSIVE. The timer's only job is
 * to notice that the window ended and hand off.
 */
static VOID yghv_link_work_routine(PDEVICE_OBJECT DeviceObject, PVOID Context)
{
    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Context);

    /*
     * 9.453b: DO NOT FREE THE WORK ITEM HERE.
     *
     * The first version freed g_link_work inside this routine and nulled it. Two
     * problems, both real for this code:
     *
     *  - the DPC can fire again while this routine is still running (a second
     *    `link-hide on` before the first window closed), and IoFreeWorkItem on a
     *    work item that is queued or running is undefined behaviour;
     *  - a routine freeing the item it is running on is a lifetime this code
     *    cannot prove - it would have to be certain nothing ever queues it again.
     *
     * So the item is allocated once and released at unload. "Never free" is a
     * strictly safer lifetime than "free under a race", and the memory at stake is
     * one small nonpaged block per driver lifetime.
     */
    /* 9.783f: this item is no longer queued or running, so the next window may
     * queue it again, and unload may free it. */
    InterlockedExchange(&g_link_queued, 0);
    yghv_link_restore_on_unload();
}

static VOID yghv_link_timer_dpc(PKDPC Dpc, PVOID Context, PVOID Arg1, PVOID Arg2)
{
    UNREFERENCED_PARAMETER(Dpc);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Arg1);
    UNREFERENCED_PARAMETER(Arg2);

    InterlockedExchange(&g_link_timer_armed, 0);

    /*
     * Hand off to a work item so the namespace call happens at PASSIVE. If the
     * allocation fails the link simply stays removed until unload - which
     * yghv_link_restore_on_unload also covers, so the failure degrades to "hidden
     * for the rest of this session" rather than "hidden forever".
     */
    /*
     * 9.453b: QUEUE ON EVERY WINDOW, NOT ONLY THE FIRST.
     *
     * The first version queued only when `g_link_work == NULL`, i.e. only the
     * FIRST window ever got a restore. A second `link-hide on` left the name
     * removed with no timer path back - the same one-way trap the whole design
     * exists to avoid, reintroduced by a lifetime check.
     *
     * The item is allocated once and re-QUEUED for each window; IoQueueWorkItem
     * on an item that is already queued would be wrong, so the guard is on
     * "queued", not on "allocated".
     */
    if (g_link_work == NULL) {
        g_link_work = IoAllocateWorkItem(g_yghv_device);
        if (!g_link_work) {
            LOG_ERROR("link restore: [api] failed - name stays "
                      "removed until unload");
            return;
        }
    }
    /*
     * 9.783f: CLAIM THE QUEUE SLOT, DO NOT ASSUME IT IS FREE.
     *
     * The comment above already required this: the guard must be on "queued",
     * not on "allocated", because IoQueueWorkItem on an item that is already
     * queued is undefined behaviour (the routine says so at 9.453b). Two
     * `link-hide on` calls inside one YGHV_LINK_HIDE_MS window re-arm the timer,
     * so the DPC can fire twice and both would queue the same item.
     *
     * The exchange makes the second caller a no-op: the first window is still
     * going to run the restore, so skipping the second queue loses nothing. */
    if (InterlockedCompareExchange(&g_link_queued, 1, 0) != 0)
        return;
    IoQueueWorkItem(g_link_work, yghv_link_work_routine, DelayedWorkQueue, NULL);
}


/*
 * 9.600: dynamic device name.  A fixed \Device\YuanGuardHV is a signature
 * that PCHunter / WinObjEx64 / driverquery can match on.  Generating a random
 * suffix at load time means every boot produces a different name, so a static
 * signature list never matches.
 *
 * The name is written to the registry so the client can discover it:
 *   \Registry\Machine\System\CurrentControlSet\Services\YghvDevice
 *   value  DeviceName  (REG_SZ)
 */
static WCHAR g_dev_name_buf[64];
static WCHAR g_link_name_buf[64];
static UNICODE_STRING g_dev_name_ustr;
static UNICODE_STRING g_link_name_ustr;
static int g_dynname_ready = 0;

static void yghv_init_device_names(void)
{
    LARGE_INTEGER tick;
    ULONG seed;
    int i;

    KeQueryTickCount(&tick);
    seed = (ULONG)(tick.LowPart ^ tick.HighPart) ^ (ULONG)(ULONG_PTR)&tick;

    /* Build \Device\YuanGuardHV_XXXXXXXX */
    wcscpy_s(g_dev_name_buf, sizeof(g_dev_name_buf) / sizeof(g_dev_name_buf[0]), L"\\Device\\YuanGuardHV_");
    wcscpy_s(g_link_name_buf, sizeof(g_link_name_buf) / sizeof(g_link_name_buf[0]), L"\\DosDevices\\YuanGuardHV_");

    for (i = 0; i < 8; i++) {
        WCHAR ch;
        seed = seed * 1103515245 + 12345;
        ch = (WCHAR)(L'0' + ((seed >> 16) & 0xF) % 10);
        if (((seed >> 24) & 1) == 0) ch = (WCHAR)(L'a' + ((seed >> 16) & 0xF) % 6);
        g_dev_name_buf[20 + i] = ch;
        g_link_name_buf[24 + i] = ch;
    }
    g_dev_name_buf[28] = 0;
    g_link_name_buf[32] = 0;

    RtlInitUnicodeString(&g_dev_name_ustr, g_dev_name_buf);
    RtlInitUnicodeString(&g_link_name_ustr, g_link_name_buf);
    g_dynname_ready = 1;

    LOG_INFO("dev: dynamic name %wZ", &g_dev_name_ustr);
}

static const WCHAR *yghv_get_device_name(void) { return g_dynname_ready ? g_dev_name_buf : YGHV_DEVICE_NAME_STRING; }
static const WCHAR *yghv_get_link_name(void)   { return g_dynname_ready ? g_link_name_buf : YGHV_DOS_DEVICE_NAME_STRING; }

extern LONG yghv_link_hide_op(ULONG op)
{
    UNICODE_STRING dev_name, link_name;
    NTSTATUS st;
    LARGE_INTEGER due;

    RtlInitUnicodeString(&dev_name, yghv_get_device_name());
    RtlInitUnicodeString(&link_name, yghv_get_link_name());

    if (op == 1) {
        st = IoDeleteSymbolicLink(&link_name);
        if (NT_SUCCESS(st)) {
            /*
             * Arm the restore timer. KeInitializeTimer/KeSetTimer must not race
             * each other, so the initialize happens once and only the due time is
             * re-armed.
             */
            if (InterlockedCompareExchange(&g_link_timer_armed, 1, 0) == 0) {
                KeInitializeTimer(&g_link_timer);
                KeInitializeDpc(&g_link_dpc, yghv_link_timer_dpc, NULL);
                due.QuadPart = -(LONGLONG)YGHV_LINK_HIDE_MS * 10000;
                KeSetTimer(&g_link_timer, due, &g_link_dpc);
            } else {
                due.QuadPart = -(LONGLONG)YGHV_LINK_HIDE_MS * 10000;
                KeSetTimer(&g_link_timer, due, &g_link_dpc);
            }
        }
    } else if (op == 2) {
        if (InterlockedExchange(&g_link_timer_armed, 0) != 0) {
            KeCancelTimer(&g_link_timer);
        }
        st = IoCreateSymbolicLink(&link_name, &dev_name);
    } else {
        return STATUS_INVALID_PARAMETER;
    }

    InterlockedIncrement64(&g_link_hide_changes);
    return st;
}

/*
 * Is the \??\-space name resolvable right now?
 *
 * ObReferenceObjectByName with a NULL type reads the namespace entry. If it
 * succeeds the link exists; we drop the reference immediately - this is a
 * question, not a use.
 */
static volatile LONG g_link_probe_result = -1;

extern int yghv_link_present(void)
{
    UNICODE_STRING link_name;
    OBJECT_ATTRIBUTES oa;
    NTSTATUS st;
    HANDLE h = NULL;

    /*
     * Resolve the \??\-space name by OPENING it, not by looking at a flag.
     *
     * ObReferenceObjectByName needs a declaration this translation unit does not
     * get from ntddk.h, and inventing one was the first thing tried. ZwOpenSymbolicLinkObject
     * is declared, is exactly the question being asked ("does this name resolve"),
     * and needs PASSIVE - which the METHOD_BUFFERED dispatcher gives us. If it ever
     * moves to a stronger IRQL this probe must move with it rather than silently
     * report "absent".
     */
    RtlInitUnicodeString(&link_name, yghv_get_link_name());
    InitializeObjectAttributes(&oa, &link_name, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE,
                               NULL, NULL);

    st = ZwOpenSymbolicLinkObject(&h, GENERIC_READ, &oa);
    if (NT_SUCCESS(st)) {
        ZwClose(h);
        InterlockedExchange(&g_link_probe_result, 1);
        return 1;
    }

    InterlockedExchange(&g_link_probe_result, 0);
    return 0;
}

/*
 * 9.452: PUT THE LINK BACK. Called from DriverUnload, unconditionally.
 *
 * WHY THIS EXISTS, AND WHY IT IS A BUG FIX RATHER THAN A CONVENIENCE
 *
 * `link-hide on` removes the name that THE CLIENT ITSELF uses to reach the driver
 * (`\\.\YuanGuardHV`). Measured immediately: after `on`, `link-hide off` failed
 * with ERROR_FILE_NOT_FOUND - the client could not open the device in order to
 * ask for the name back. A one-way switch that disables its own undo is not a
 * feature; it is a trap, and I built it.
 *
 * Two ways out of that trap were considered:
 *
 *   (a) a second control channel (the CPUID leaf, or the shared window) that does
 *       not depend on the name. Both exist in this tree, but routing an undo
 *       through them means the undo path has a different reachability than the do
 *       path - exactly the asymmetry that makes recovery hard to prove.
 *   (b) PUT IT BACK ON RELOAD, ALWAYS.
 *
 * (b) is chosen, and the reason is the same one this file already uses for
 * YGHV_NO_DEVICE: the claim has to be MEASURABLE without trading away the ability
 * to keep working. `link-hide on` is a state you can observe; a driver reload is
 * a state you always come back from. The unload path restores the name before the
 * device goes away, so a machine can never be left with a driver whose namespace
 * entry is missing.
 *
 * This also means the hidden state is honest about its scope: it lasts until
 * unload, and unload cleans up. Nothing persists.
 */
extern void yghv_link_restore_on_unload(void)
{
    UNICODE_STRING dev_name, link_name;
    NTSTATUS st;

    RtlInitUnicodeString(&dev_name, yghv_get_device_name());
    RtlInitUnicodeString(&link_name, yghv_get_link_name());

    /*
     * If the link is already present, IoCreateSymbolicLink fails with
     * STATUS_OBJECT_NAME_COLLISION - that is the normal case and is not an error
     * worth logging. Only a genuine failure (a different failure status) is.
     */
    if (!yghv_link_present()) {
        st = IoCreateSymbolicLink(&link_name, &dev_name);
        if (!NT_SUCCESS(st)) {
            LOG_ERROR("link restore on unload failed 0x%x - name stays missing "
                      "until the next load", st);
        } else {
            LOG_INFO("link restore on unload: name back");
        }
    }
}

typedef struct {
    PEPROCESS owner_process;
    uint64_t owner_cr3;
} yghv_ctl_ctx_t;

static void yghv_ioctl_log(const char *dir, ULONG code) {
    static const char hex[] = "0123456789abcdef";
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h;
    char buf[64];
    size_t n = 0;
    int i;
    NTSTATUS st;

    RtlInitUnicodeString(&name, L"\\SystemRoot\\yghv_ioctl.log");
    InitializeObjectAttributes(&oa, &name,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&h, FILE_APPEND_DATA, &oa, &iosb, NULL,
        FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
        FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st))
        return;
    /*
     * 9.783: THE LOOP BODY IS BRACED, AND THAT IS A BUG FIX.
     *
     * This was written without braces:
     *
     *     while (n < sizeof(buf) - 3 && dir[n])
     *         buf[n] = dir[n];
     *         n++;
     *
     * so the body was the assignment only and `n++` ran once, AFTER the loop.
     * `n` therefore never advanced, `dir[n]` never changed, and the condition
     * stayed true forever. Entry requires only that dir[0] is non-NUL, and the
     * sole caller passes "out" -- so EVERY failed IOCTL (an unknown code, a
     * too-small buffer, any handler error) enters an infinite loop at
     * PASSIVE_LEVEL inside the dispatch routine: the thread never returns, the
     * IRP is never completed, and `sc stop` hangs waiting for it. No bugcheck,
     * which is why it would read as a wedged machine rather than a driver fault.
     *
     * Measured by reading the file with cat -A: the three lines carried no '{'.
     */
    while (n < sizeof(buf) - 3 && dir[n]) {
        buf[n] = dir[n];
        n++;
    }
    buf[n++] = ' ';
    buf[n++] = 'i'; buf[n++] = 'o'; buf[n++] = 'c'; buf[n++] = 't';
    buf[n++] = 'l'; buf[n++] = '='; buf[n++] = '0'; buf[n++] = 'x';
    for (i = 7; i >= 0; i--)
        buf[n++] = hex[(code >> (i * 4)) & 0xF];
    buf[n++] = '\r';
    buf[n++] = '\n';
    ZwWriteFile(h, NULL, NULL, NULL, &iosb, buf, (ULONG)n, NULL, NULL);
    ZwFlushBuffersFile(h, &iosb);
    ZwClose(h);
}

static NTSTATUS yghv_control_complete(PIRP irp, NTSTATUS status, ULONG info) {
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS yghv_control_dispatch_default(PDEVICE_OBJECT dev, PIRP irp) {
    if (!yghv_ctl_acquire(dev)) {
        return yghv_control_complete(irp, STATUS_DELETE_PENDING, 0);
    }
    yghv_ctl_release(dev);
    return yghv_control_complete(irp, STATUS_INVALID_DEVICE_REQUEST, 0);
}

static NTSTATUS yghv_control_dispatch_open(PDEVICE_OBJECT dev, PIRP irp) {
    if (!yghv_ctl_acquire(dev)) {
        return yghv_control_complete(irp, STATUS_DELETE_PENDING, 0);
    }
    yghv_ctl_release(dev);
    return yghv_control_complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS yghv_control_dispatch_create(PDEVICE_OBJECT dev, PIRP irp) {
    PIO_STACK_LOCATION stack;
    PEPROCESS proc = IoGetRequestorProcess(irp);
    yghv_ctl_ctx_t *ctx;

    if (!yghv_ctl_acquire(dev)) {
        return yghv_control_complete(irp, STATUS_DELETE_PENDING, 0);
    }
    stack = IoGetCurrentIrpStackLocation(irp);

    if (!proc) {
        LOG_ERROR("control device: create has no requestor process");
        yghv_ctl_release(dev);
        return yghv_control_complete(irp, STATUS_ACCESS_DENIED, 0);
    }
    ctx = (yghv_ctl_ctx_t *)ExAllocatePoolWithTag(
        NonPagedPool, sizeof(*ctx), YGHV_TAG);
    if (!ctx) {
        yghv_ctl_release(dev);
        return yghv_control_complete(irp, STATUS_INSUFFICIENT_RESOURCES, 0);
    }
    ctx->owner_process = proc;
    ctx->owner_cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);
    ObReferenceObject(proc);
    stack->FileObject->FsContext = ctx;
    yghv_ctl_release(dev);
    return yghv_control_complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS yghv_control_dispatch_cleanup(PDEVICE_OBJECT dev, PIRP irp) {
    PIO_STACK_LOCATION stack;
    yghv_ctl_ctx_t *ctx = NULL;

    /*
     * 9.457: THIS IS THE ROUTINE THAT CRASHED, so the guard is not decoration.
     *
     * The fault was `call ObfDereferenceObject` with a zeroed IAT slot at
     * yghv_pa+0x105a8 - i.e. this function running after the image was unmapped.
     * Acquiring first means it either gets a reference (the device is alive, so
     * the IAT is alive) or it returns STATUS_DELETE_PENDING having touched
     * nothing. There is no third state where it proceeds into a dead image.
     */
    if (!yghv_ctl_acquire(dev)) {
        return yghv_control_complete(irp, STATUS_DELETE_PENDING, 0);
    }
    stack = IoGetCurrentIrpStackLocation(irp);

    /*
     * Read FsContext EXACTLY once, into a local, and clear the pointer before
     * using it. Reading it twice is the other half of the same bug class: the
     * second read can see NULL a concurrent close wrote, and then the
     * dereference below is on a pointer nobody owns.
     */
    if (stack->FileObject) {
        ctx = (yghv_ctl_ctx_t *)stack->FileObject->FsContext;
        stack->FileObject->FsContext = NULL;
    }

    if (ctx) {
        if (ctx->owner_process) {
            ObDereferenceObject(ctx->owner_process);
            ctx->owner_process = NULL;
        }
        ExFreePoolWithTag(ctx, YGHV_TAG);
    }
    yghv_ctl_release(dev);
    return yghv_control_complete(irp, STATUS_SUCCESS, 0);
}

static BOOLEAN yghv_control_ioctl_authorized(PIRP irp) {
    PIO_STACK_LOCATION stack = IoGetCurrentIrpStackLocation(irp);
    yghv_ctl_ctx_t *ctx = (yghv_ctl_ctx_t *)stack->FileObject->FsContext;
    PEPROCESS proc = IoGetRequestorProcess(irp);
    uint64_t cr3;

    if (!ctx || !proc || proc != ctx->owner_process)
        return FALSE;
    /* P0 hardening: the controlling client must run with SeDebug enabled
       (elevated debugger-style client), not just any process that opened
       the device. */
    {
        LUID dbg_luid = RtlConvertLongToLuid(SE_DEBUG_PRIVILEGE);
        /* REV-012: PreviousMode=UserMode makes SeSinglePrivilegeCheck RAISE
           STATUS_PRIVILEGE_NOT_HELD on absence (the LOG/return-FALSE lines
           become dead code); KernelMode returns FALSE instead.  The check
           still uses the current thread's token either way. */
        if (!SeSinglePrivilegeCheck(dbg_luid, KernelMode)) {
            LOG_ERROR("control device: caller lacks [api]");
            return FALSE;
        }
    }
    cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);
    return ctx->owner_cr3 != 0 && cr3 == ctx->owner_cr3;
}

/*
 * 9.700: the request context for the IOCTL handlers.
 *
 * The dispatch switch was 3,600 lines of case bodies that all read the same five
 * locals (buf / in_len / out_len / status / info) plus the I/O request packet.
 * The handlers below take exactly that, so a case can become one line and the
 * switch can be a table again.
 *
 * METHOD_BUFFERED: buf is BOTH the input and the output. There is deliberately no
 * separate out pointer -- a handler written against two separate buffers silently
 * reads the wrong thing (9.591 recorded the first time this bit us).
 */
typedef struct {
    void  *buf;
    ULONG  in_len;
    ULONG  out_len;
    ULONG  info;      /* reply length; handlers write it, the tail reads it */
    PIRP   irp;       /* only for IoGetRequestorProcess */
    ULONG  code;      /* the CTL code, for handlers that accept a pair (mem read/write) */
} yghv_ctl_req_t;

static NTSTATUS yghv_ctl_op_set_target(yghv_ctl_req_t *r) {
    yghv_ioctl_set_target_t *in = (yghv_ioctl_set_target_t *)r->buf;
    if (r->in_len < sizeof(*in)) return STATUS_BUFFER_TOO_SMALL;
    return yghv_protect_set_target(in->pid);
}

static NTSTATUS yghv_ctl_op_get_target(yghv_ctl_req_t *r) {
    yghv_protect_target_info_t *out = (yghv_protect_target_info_t *)r->buf;
    if (r->out_len < sizeof(*out)) return STATUS_BUFFER_TOO_SMALL;
    yghv_protect_get_target(&out->active, &out->pid, &out->cr3,
        &out->page_count, &out->hook_count);
    r->info = sizeof(*out);
    return STATUS_SUCCESS;
}

static NTSTATUS yghv_ctl_op_add_page(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_va_t *in = (yghv_ioctl_va_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_add_page_for(caller_cr3, in->target_va);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_remove_page(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_va_t *in = (yghv_ioctl_va_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_remove_page_for(caller_cr3, in->target_va);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_start_protect(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    status = yghv_protect_start();
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_stop_protect(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    status = yghv_protect_stop();
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_get_state(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_state_t *out = (yghv_ioctl_state_t *)buf;
    ULONG active, pid, page_count;
    if (out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    yghv_protect_get_state(&active, &pid, &page_count);
    out->active = active;
    out->pid = pid;
    out->page_count = page_count;
    info = sizeof(*out);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_get_pages(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_pages_info_t *out = (yghv_protect_pages_info_t *)buf;
    /*
     * 9.748: THE BUFFER CHECK USES THE OLD, SHORTER SIZE ON PURPOSE.
     *
     * The reply grew four ULONGs at the tail. If this compared against
     * sizeof(*out) as it used to, every client built before 9.748 would start
     * getting STATUS_BUFFER_TOO_SMALL -- a working query turned into a refusal
     * for a reason the caller cannot act on. The old prefix is still valid, so
     * the minimum is the prefix, and the appended fields are filled only when
     * out_len proves the room exists.
     */
    if (in_len < YGHV_PROTECT_PAGES_INFO_V1_BYTES ||
        out_len < YGHV_PROTECT_PAGES_INFO_V1_BYTES) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (out->count > YGHV_PROTECT_MAX_PAGES)
        out->count = YGHV_PROTECT_MAX_PAGES;
    yghv_protect_get_pages_info(out);
    if (out_len >= sizeof(*out)) {
        uint32_t listed = 0, cap = 0;
        uint64_t refused = 0;
        yghv_protect_armed_mirror_stats(&listed, &cap, &refused);
        out->armed_mirror_listed = listed;
        out->armed_mirror_cap = cap;
        out->armed_mirror_refused_lo = (ULONG)(refused & 0xFFFFFFFFull);
        out->armed_mirror_refused_hi = (ULONG)(refused >> 32);
        info = sizeof(*out);
    } else {
        /* Old-size caller: the prefix is what it asked for. */
        info = YGHV_PROTECT_PAGES_INFO_V1_BYTES;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_get_hooks(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_hooks_info_t *out = (yghv_protect_hooks_info_t *)buf;
    if (in_len < sizeof(*out) || out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (out->count > YGHV_PROTECT_MAX_HOOKS)
        out->count = YGHV_PROTECT_MAX_HOOKS;
    yghv_protect_get_hooks_info(out);
    info = sizeof(*out);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_get_targets(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_targets_info_t *out =
        (yghv_protect_targets_info_t *)buf;
    if (in_len < sizeof(*out) || out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (out->count > YGHV_PROTECT_MAX_TARGETS)
        out->count = YGHV_PROTECT_MAX_TARGETS;
    yghv_protect_get_targets_info(out);
    info = sizeof(*out);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_get_lasthit(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.258 (206-C3): control-plane read of the last protection hit
     * (exact faulting gpa recorded at ALLOW/DENY verdict time). The
     * getter lives in the vendored 206 TU — default builds have no
     * case here (unknown-code path). */
    UINT64 *out = (UINT64 *)buf;
    if (out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    { extern UINT64 yghv_hv_last_hit(void); *out = yghv_hv_last_hit(); }
    info = sizeof(*out);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_clear(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    status = yghv_protect_clear();
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_set_config(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_config_t *in = (yghv_protect_config_t *)buf;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_set_config(in);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_get_config(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_config_t *out = (yghv_protect_config_t *)buf;
    if (out_len < sizeof(*out)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    yghv_protect_get_config(out);
    info = sizeof(*out);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_install_hook(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_install_hook_info_t *in =
        (yghv_protect_install_hook_info_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    uint64_t va;
    BOOLEAN terminated = FALSE;
    ULONG i;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in->hook_id >= YGHV_PROTECT_MAX_HOOKS) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (!yghv_protect_is_target_cr3(caller_cr3)) {
        status = yghv_protect_set_target(
            (uint32_t)(ULONG_PTR)yghv_proc_id(req_proc));
        if (!NT_SUCCESS(status))
    r->info = info;
    return status;
    }
    for (i = 0; i < 64; i++) {
        if (in->name[i] == 0) {
            terminated = TRUE;
            break;
        }
    }
    if (!terminated) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    va = in->func_va;
    if (!va)
        va = yghv_protect_find_func_pattern(in->name, NULL, 0);
    if (!va) {
        status = STATUS_NOT_FOUND;
    r->info = info;
    return status;
    }
    status = yghv_protect_install_hook((uint8_t)in->hook_id, va);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_remove_hook(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_protect_remove_hook_info_t *in =
        (yghv_protect_remove_hook_info_t *)buf;
    PEPROCESS req_proc = IoGetRequestorProcess(irp);
    uint64_t caller_cr3 = req_proc ?
        *(volatile uint64_t *)((uint8_t *)req_proc + 0x028) : 0;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in->hook_id >= YGHV_PROTECT_MAX_HOOKS) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (!yghv_protect_is_target_cr3(caller_cr3)) {
        status = STATUS_ACCESS_DENIED;
    r->info = info;
    return status;
    }
    status = yghv_protect_remove_hook((uint8_t)in->hook_id);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_add_page_for_pid(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 206-C4: cross-process arm — the caller is the external controller;
     * the target slot is resolved by pid, not by the caller's CR3. Both
     * handlers live in protect.c (always compiled) — no 206 gating here,
     * a default-build LNK2019 is the failure mode gating avoids. */
    yghv_ioctl_va_pid_t *in = (yghv_ioctl_va_pid_t *)buf;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_add_page_for_pid(in->pid, in->target_va);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_remove_page_for_pid(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    yghv_ioctl_va_pid_t *in = (yghv_ioctl_va_pid_t *)buf;
    if (in_len < sizeof(*in)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    status = yghv_protect_remove_page_for_pid(in->pid, in->target_va);
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_set_fake_mode(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.275 (C6): shadow fake-write mode for foreign KERNEL writes
     * (cpl=0, non-target CR3). Default OFF. Dual mode: 4-byte input sets
     * the flag; zero-length input reads diagnostics {mode, attempts, ok,
     * last_reject} (9.277). */
    if (in_len == 0 && out_len >= 40) {
        UINT64 *out = (UINT64 *)buf;
        yghv_protect_fake_diag(out);
        info = 40;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(yghv_ioctl_fake_mode_t)) {
        yghv_ioctl_fake_mode_t *in = (yghv_ioctl_fake_mode_t *)buf;
        yghv_protect_fake_mode_set(in->enable ? 1 : 0);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_set_fake_tlb(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.297 (A'): runtime TLB-flush strategy for the fake-write path.
     * Zero-length input = read back {mode, times_consulted}. 4-byte input
     * sets the mode (0..3). See protect.c for the strategy table. */
    if (in_len == 0 && out_len >= 16) {
        UINT64 *out = (UINT64 *)buf;
        out[0] = (UINT64)yghv_protect_fake_tlb_get();
        out[1] = (UINT64)yghv_protect_fake_tlb_seen();
        info = 16;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG)) {
        ULONG *in = (ULONG *)buf;
        yghv_protect_fake_tlb_set((int)in[0]);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_set_sync(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.299 (C line): sync guard — snapshot + poll, no NPT flip.
     * Zero-length input reads {mode, polls, hits, interval_ms, running, pages}.
     * 8-byte input {ULONG enable, ULONG interval_ms} sets them. */
    if (in_len == 0 && out_len >= 64) {
        UINT64 *out = (UINT64 *)buf;
        yghv_protect_sync_diag(out);
        info = 64;
    r->info = info;
    return status;
    }
    if (in_len >= 8) {
        ULONG *in = (ULONG *)buf;
        yghv_protect_sync_set_interval((int)in[1]);
        /* Master switch; per-page snapshots are taken inside the setter. */
        yghv_protect_sync_mode_set(in[0] ? 1 : 0);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_pte_probe(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 1 (2026-10-11): exercise the hand-rolled page-table walk.
     * Read: {ULONG pid, ULONG pad, ULONG_PTR va} -> 16 qwords of result.
     * Write: zero-length input -> reset the walk statistics.
     * Nothing is read from the target process — this only translates.
     *
     * METHOD_BUFFERED shares ONE SystemBuffer between input and output,
     * so the reply overwrites the request as it is written. Everything we
     * still need (pid, va) must be read out BEFORE the first store. */
    if (in_len == 0) {
        yghv_pte_stats_reset();
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.693: the length must be EXACTLY the probe request.
     *
     * A 32-byte request from a client that meant to talk to a different
     * device function used to be accepted here, and this handler would
     * answer its own question with the other request's fields -- pid 5's
     * CR3 and the VA echoed back, read as procs and tables. Refusing the
     * shape turns a wrong question into an error instead of an answer.
     */
    if (in_len != sizeof(yghv_ioctl_pte_probe_t)) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (out_len >= YGHV_PTE_PROBE_OUT_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_pte_probe_t *req = (yghv_ioctl_pte_probe_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        PEPROCESS proc = NULL;
        uint64_t cr3 = 0;
        uint32_t req_pid = req->pid;          /* read BEFORE any store */
        uint64_t req_va  = (uint64_t)req->va; /* ditto */
        yghv_pte_info_t pi;
        yghv_pte_stats_t st;
        NTSTATUS lst;

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        RtlZeroMemory(&pi, sizeof(pi));
        if (NT_SUCCESS(lst) && proc) {
            /* KPROCESS.DirectoryTableBase is at offset 0x028 on 19045 —
             * the same offset the protect path uses (protect.c set_target). */
            cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);
            yghv_pte_walk(cr3, req_va, &pi);
        }

        out[0] = pi.pa ? 1 : 0;
        out[1] = cr3;
        out[2] = req_va;
        out[3] = pi.pa;
        out[4] = pi.page_base;
        out[5] = pi.page_size;
        out[6] = (UINT64)pi.kind;
        out[7] = (UINT64)pi.levels;
        out[8] = ((UINT64)pi.present)
               | ((UINT64)pi.writable  << 1)
               | ((UINT64)pi.user      << 2)
               | ((UINT64)pi.accessed  << 3)
               | ((UINT64)pi.dirty     << 4)
               | ((UINT64)pi.nx        << 5)
               | ((UINT64)pi.global    << 6);
        yghv_pte_stats_get(&st);
        out[9]  = st.walks;       out[10] = st.hit_4k;
        out[11] = st.hit_2m;      out[12] = st.hit_1g;
        out[13] = st.not_present; out[14] = st.bad_cr3;
        out[15] = st.table_reads;

        if (NT_SUCCESS(lst) && proc)
            ObDereferenceObject(proc);
        info = YGHV_PTE_PROBE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_mem_write(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 3 (2026-10-11): typed cross-process access via either engine.
     *
     * METHOD_BUFFERED shares ONE SystemBuffer, so the header is saved to
     * a local BEFORE any store — writing the reply would otherwise
     * clobber the request fields we still need (the bug hit in Phase 1).
     *
     * MEM_READ reply: 8-qword header, then the payload.
     * MEM_WRITE reply: 8-qword header only. */
    if (in_len >= sizeof(yghv_ioctl_mem_req_t) &&
        out_len >= YGHV_MEM_HDR_BYTES) {
        yghv_ioctl_mem_req_t *req = (yghv_ioctl_mem_req_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG  req_pid    = req->pid;
        ULONG  req_type   = req->type;
        ULONG  req_count  = req->count;
        ULONG  req_engine = req->engine;
        ULONG_PTR req_va  = req->va;
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        SIZE_T want, done = 0;
        yghv_engine_t used = YGHV_ENGINE_AUTO;
        BOOLEAN is_read = (code == IOCTL_YGHV_MEM_READ);

        /* Payload size: fixed types derive it; strings/bytes take count. */
        if (req_type == YGHV_T_STR_ASCII || req_type == YGHV_T_STR_UTF8 ||
            req_type == YGHV_T_BYTES) {
            want = req_count;
        } else if (req_type == YGHV_T_STR_UTF16) {
            want = (SIZE_T)req_count * 2;
        } else {
            want = (SIZE_T)yghv_mem_type_size(req_type) * req_count;
        }
        if (want == 0 || want > YGHV_MEM_MAX_PAYLOAD) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || !proc) {
            out[0] = 0; out[1] = 0; out[2] = 0;
            out[3] = req_type; out[4] = req_count; out[5] = YGHV_MEM_HDR_BYTES;
            out[6] = 0; out[7] = 0;
            info = YGHV_MEM_HDR_BYTES;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        /* Engine 0 means "use the current selection" — do NOT overwrite
         * it with AUTO, or a mem-engine <sel> set earlier in the session
         * would be undone by the very next read/write. Only an explicit
         * 1/2/3 in the request overrides for this call. */
        /* 9.326 FIX: the condition used to be `req_engine <= SELFMAP`,
         * which is true for 0 as well — so every read and write carrying
         * the default (0) called set(AUTO) and silently undid an earlier
         * `mem-engine pte`. That is why bp_add saw a non-PTE engine right
         * after the user selected one: a single baseline read reset it.
         * AUTO must mean "keep what is selected", exactly as the comment
         * above says. */
        if (req_engine != YGHV_ENGINE_AUTO &&
            req_engine <= YGHV_ENGINE_PTE_SELFMAP)
            yghv_mem_engine_set((yghv_engine_t)req_engine);

        if (is_read) {
            /* Read the payload into a stack staging area first: the reply
             * header is written into the same buffer. */
            UCHAR stage[YGHV_MEM_MAX_PAYLOAD];
            if (want > sizeof(stage)) {
                ObDereferenceObject(proc);
                status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
            }
            lst = yghv_mem_read(proc, (uint64_t)req_va, stage, want, &done, &used);
            out[0] = NT_SUCCESS(lst) ? 1 : 0;
            out[1] = (UINT64)used;
            out[2] = (UINT64)done;
            out[3] = req_type;
            out[4] = req_count;
            out[5] = YGHV_MEM_HDR_BYTES;
            out[6] = NT_SUCCESS(lst) ? 0 : (UINT64)lst;
            out[7] = 0;
            if (NT_SUCCESS(lst) && done) {
                if (out_len >= YGHV_MEM_HDR_BYTES + done)
                    RtlCopyMemory((UCHAR *)buf + YGHV_MEM_HDR_BYTES, stage, done);
                else
                    done = 0;
            }
            info = (ULONG)(YGHV_MEM_HDR_BYTES + done);
        } else {
            UCHAR stage[YGHV_MEM_MAX_PAYLOAD];
            if (want > sizeof(stage) || in_len < YGHV_MEM_HDR_BYTES + want) {
                ObDereferenceObject(proc);
                status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
            }
            RtlCopyMemory(stage, (UCHAR *)buf + YGHV_MEM_HDR_BYTES, want);
            lst = yghv_mem_write(proc, (uint64_t)req_va, stage, want, &done, &used);
            out[0] = NT_SUCCESS(lst) ? 1 : 0;
            out[1] = (UINT64)used;
            out[2] = (UINT64)done;
            out[3] = req_type;
            out[4] = req_count;
            out[5] = YGHV_MEM_HDR_BYTES;
            out[6] = NT_SUCCESS(lst) ? 0 : (UINT64)lst;
            out[7] = 0;
            info = YGHV_MEM_HDR_BYTES;
        }

        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_mem_engine(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 3: engine selection + diagnostics.
     * Zero-length input = reset stats; 4-byte input = set selection. */
    if (in_len == 0 && out_len >= YGHV_MEM_ENGINE_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_mem_stats_t ms;
        yghv_pa_stats_t ps;

        yghv_mem_stats_get(&ms);
        yghv_pa_stats_get(&ps);
        out[0]  = (UINT64)yghv_mem_engine_get();
        out[1]  = ms.api_reads;       out[2]  = ms.api_writes;
        out[3]  = ms.api_fail;
        out[4]  = ms.pte_reads;       out[5]  = ms.pte_writes;
        out[6]  = ms.pte_fail;
        out[7]  = ms.fallbacks;
        out[8]  = ms.auto_choices_api; out[9] = ms.auto_choices_pte;
        out[10] = ps.reads;           out[11] = ps.reads_failed;
        out[12] = ps.writes;          out[13] = ps.writes_failed;
        out[14] = ps.bytes_read;      out[15] = ps.map_failures;
        /* Engine B write-failure breakdown (added after a wrong mapping
         * API made every B write fall back silently). */
        out[16] = ms.pte_wfail_irql;
        out[17] = ms.pte_wfail_walk;
        out[18] = ms.pte_wfail_pa;
        info = YGHV_MEM_ENGINE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG) && in_len < sizeof(yghv_ioctl_mem_req_t)) {
        ULONG sel = *(ULONG *)buf;
        if (sel > YGHV_ENGINE_PTE_SELFMAP)
            sel = YGHV_ENGINE_AUTO;
        yghv_mem_engine_set((yghv_engine_t)sel);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len == 0) {
        yghv_mem_stats_reset();
        yghv_pa_stats_reset();
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_mem_bench(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.449 (Tier 1.5): Engine A vs Engine B on the same range.
     *
     * PASSIVE_LEVEL only: yghv_mem_bench allocates a page buffer and calls
     * MmCopyVirtualMemory, neither of which is legal at DISPATCH.
     */
    if (in_len >= sizeof(yghv_ioctl_bench_req_t) &&
        out_len >= YGHV_BENCH_OUT_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_bench_req_t *req = (yghv_ioctl_bench_req_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG req_pid = req->pid;
        ULONG req_pat = req->pat_len;
        ULONG req_budget = req->page_budget;
        ULONG_PTR req_start = req->range_start;
        ULONG_PTR req_end = req->range_end;
        UCHAR pat[64], msk[64];
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        yghv_bench_result_t bres;

        /* Copy the pattern out of the shared buffer BEFORE writing any
         * reply: METHOD_BUFFERED gives input and output the same memory, so
         * a reply store would overwrite the request (the note at the top of
         * this file's MEM_READ handler exists because this was learned once
         * already). */
        RtlCopyMemory(pat, req->pattern, 64);
        RtlCopyMemory(msk, req->mask, 64);

        if (req_pat == 0 || req_pat > 64) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }
        if (req_start >= req_end) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || proc == NULL) {
            status = STATUS_INVALID_CID;
    r->info = info;
    return status;
        }

        if (!yghv_mem_bench(proc, (uint64_t)req_start, (uint64_t)req_end,
                            pat, msk, req_pat, (uint64_t)req_budget, &bres)) {
            ObDereferenceObject(proc);
            status = STATUS_UNSUCCESSFUL;
    r->info = info;
    return status;
        }

        ObDereferenceObject(proc);

        out[0] = bres.a_cycles;
        out[1] = bres.a_reads;
        out[2] = bres.a_bytes;
        out[3] = bres.a_hits;
        out[4] = bres.b_cycles;
        out[5] = bres.b_reads;
        out[6] = bres.b_bytes;
        out[7] = bres.b_hits;
        out[8] = bres.pages_visited;
        out[9] = bres.speedup_x100;
        /*
         * 9.449: the CR3 the walk actually used.
         *
         * The first two runs reported `pages visited = 0` alongside a 26,594x
         * "speedup" - an artefact, because B had done no work and the timing
         * could not tell the difference between "fast" and "idle". Exposing the
         * CR3 lets a caller see WHY the walk found nothing: 0 means we could not
         * read the target's DTB at all.
         */
        out[10] = bres.walk_cr3;
        info = YGHV_BENCH_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_mem_scan(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 4 (2026-10-11): page-table driven signature scan. */
    if (in_len >= sizeof(yghv_ioctl_scan_req_t) &&
        out_len >= YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_scan_req_t *req = (yghv_ioctl_scan_req_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG req_pid = req->pid;
        ULONG req_pat = req->pat_len;
        ULONG req_max = req->max_results;
        ULONG req_flags = req->flags;
        ULONG_PTR req_start = req->range_start;
        ULONG_PTR req_end   = req->range_end;
        ULONG64 req_align   = req->align;
        UCHAR pat[64], msk[64];
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        uint32_t max_va, found;
        uint64_t *hits = NULL;
        uint64_t pr = 0, psk = 0, bs = 0;

        if (req_pat == 0 || req_pat > 64) {
            status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
        }
        RtlCopyMemory(pat, req->pattern, 64);
        RtlCopyMemory(msk, req->mask, 64);

        /* How many VAs fit after the header? */
        max_va = (ULONG)((out_len - YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64)) /
                         sizeof(UINT64));
        if (req_max && req_max < max_va)
            max_va = req_max;
        if (max_va == 0) {
            status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
        }

        if (!req_start)
            req_start = (ULONG_PTR)YGHV_USER_VA_MIN;
        if (!req_end)
            req_end = (ULONG_PTR)YGHV_USER_VA_MAX;

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || !proc) {
            out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 0; out[4] = 0;
            info = YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        hits = (uint64_t *)ExAllocatePoolWithTag(
            NonPagedPoolNx, (SIZE_T)max_va * sizeof(uint64_t), 'TSHS');
        if (hits) {
            found = yghv_mem_scan(proc, (uint64_t)req_start, (uint64_t)req_end,
                                  pat, msk, req_pat, (uint64_t)req_align,
                                  req_flags, hits, max_va, &pr, &psk, &bs);
            out[0] = 1;
            out[1] = (UINT64)found;
            out[2] = pr;
            out[3] = psk;
            out[4] = bs;
            if (found) {
                RtlCopyMemory(out + YGHV_SCAN_OUT_HDR_QWORDS, hits,
                              (SIZE_T)found * sizeof(uint64_t));
            }
            info = (ULONG)(YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64) +
                           (SIZE_T)found * sizeof(uint64_t));
            ExFreePoolWithTag(hits, 'TSHS');
        } else {
            out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 0; out[4] = 0;
            info = YGHV_SCAN_OUT_HDR_QWORDS * sizeof(UINT64);
        }
        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_selfmap(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 2b (2026-10-11): self-built physical mapping window.
     *   in_len == 0            -> read diagnostics (11 qwords)
     *   in_len >= 4 {ULONG op} -> 0 stop, 1 init, 2 reset stats
     *
     * init/stop are PASSIVE_LEVEL operations (reserve VA, lock MDL,
     * map) so they belong here rather than in the island. */
    if (in_len == 0 && out_len >= YGHV_SELFMAP_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_selfmap_stats_t ss;
        yghv_selfmap_stats_get(&ss);
        out[0]  = (UINT64)(yghv_selfmap_ready() ? 1 : 0);
        out[1]  = yghv_selfmap_window_va();
        out[2]  = ss.inits;
        out[3]  = ss.retargets;
        out[4]  = ss.reads;
        out[5]  = ss.writes;
        out[6]  = ss.failures;
        out[7]  = ss.tlb_flushes;
        out[8]  = (UINT64)yghv_mem_engine_get();
        out[9]  = 0;
        out[10] = 0;
        info = YGHV_SELFMAP_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG)) {
        ULONG op = *(ULONG *)buf;
        if (op == 1) {
            status = yghv_selfmap_init() ? STATUS_SUCCESS
                                         : STATUS_UNSUCCESSFUL;
    r->info = info;
    return status;
        }
        if (op == 0) {
            yghv_selfmap_stop();
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        if (op == 2) {
            yghv_selfmap_stats_reset();
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_cache(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 4.7: cache behaviour control.
     * Zero-length input = diagnostics.
     * 32-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     *   op 0 = set(gpa, mode)    op 1 = set_alt(gpa, mode)
     *   op 2 = reset(gpa) */
    if (in_len == 0 && out_len >= 6 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_cache_stats_t cs;
        yghv_cache_stats_get(&cs);
        out[0] = 1;
        out[1] = 0;
        out[2] = cs.tracked;
        out[3] = cs.sets;
        out[4] = cs.resets;
        out[5] = cs.failures;
        info = 6 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        int ok = 0;

        switch (op) {
        case 0: ok = yghv_cache_set((uint64_t)a, (uint32_t)b); break;
        case 1: ok = yghv_cache_set_alt((uint64_t)a, (uint32_t)b); break;
        case 2: ok = yghv_cache_reset((uint64_t)a); break;
        case 3: {
            /* 9.329: read the NPT entry back and report the real bits.
             * "The call returned success" is not evidence that PWT/PCD
             * landed in the table — that was the only proof Tier 4.7 had. */
            int pwt = 0, pcd = 0;
            uint64_t raw = 0;
            ok = yghv_cache_verify((uint64_t)a, &pwt, &pcd, &raw);
            out[0] = (UINT64)(ok ? 1 : 0);
            out[1] = (UINT64)pwt;
            out[2] = (UINT64)pcd;
            out[3] = raw;
            info = 32;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        default: ok = 0; break;
        }
        if (op != 3) {
            out[0] = (UINT64)(ok ? 1 : 0);
            info = 8;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_win(yghv_ctl_req_t *r) {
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

static NTSTATUS yghv_ctl_op_sentry(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 7.4/7.5/7.6: what is being attempted against us, how slow our
     * exits are, and what we currently expose. */
    UINT64 *out = (UINT64 *)buf;
    ULONG op = 0;
    if (in_len >= 32)
        op = (ULONG)((UINT64 *)buf)[0];

    if (op == 1) {
        yghv_sentry_surface_entry_t se[YGHV_SENTRY_MAX_SURFACE];
        uint32_t n, i;
        n = yghv_sentry_surface_list(se, YGHV_SENTRY_MAX_SURFACE);
        out[0] = n;
        for (i = 0; i < n && (1 + (i + 1) * 3) <= (out_len / sizeof(UINT64)); i++) {
            UINT64 *e = &out[1 + i * 3];
            RtlCopyMemory(&e[0], se[i].name, 16);
            e[2] = (se[i].is_ioctl ? 1ULL : 0ULL) | ((UINT64)se[i].count << 8);
        }
        info = (ULONG)(8 + (SIZE_T)n * 3 * sizeof(UINT64));
        if (info > out_len)
            info = out_len;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 2) {
        yghv_sentry_reset();
        out[0] = 1;
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.368 (A4, Tier 5.4): the CPUID view lives here because it is the same
     * subject 7.6 already owns — "what does the guest get to observe". It is
     * a policy over the attack surface, not a new mechanism.
     *
     *   op 3  read  -> out[0]=level out[1]=how many times it was set
     *                        out[2]=how many CPUID answers it actually ALTERED
     *   op 4  write <- in[1]=level (0 honest / 1 no-vendor-bit / 2 off)
     *
     * `altered` is the one field that cannot be faked by returning a constant:
     * a policy that never fires leaves it at 0 while the level reads back as
     * whatever was set.
     */
    if (op == 3 && out_len >= 3 * sizeof(UINT64)) {
        UINT64 st[3];
        yghv_hv_cpuid_view_stats(st);
        out[0] = st[0];
        out[1] = st[1];
        out[2] = st[2];
        info = 3 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 4 && in_len >= 32) {
        UINT64 lvl = ((UINT64 *)buf)[1];
        out[0] = (UINT64)(INT64)yghv_hv_cpuid_view_set((UINT32)lvl);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.368 (B1/B2, Tier 5.1): the guest's clock.
     *
     *   op 5  read -> out[0]=offset out[1]=mode(0 normal / 1 frozen)
     *                 out[2]=frozen_at out[3]=rdtsc exits handled
     *                 out[4]=answers changed out[5]=intercept bit armed
     *                 out[6]=real rdtsc now
     *   op 6  set offset <- in[1]
     *   op 7  freeze    <- in[1] (1 freeze / 0 thaw)
     *
     * `intercept bit armed` is the field that separates the two mechanisms:
     * an OFFSET needs no intercept (hardware applies it), a FREEZE cannot work
     * without one. So (mode=1, armed=0) is a policy that will not take effect,
     * and this readout says so instead of leaving it to be discovered.
     */
    if (op == 5 && out_len >= 17 * sizeof(UINT64)) {
        UINT64 st[17];
        yghv_hv_tsc_stats(st);
        out[0]  = st[0];  out[1]  = st[1];  out[2]  = st[2];
        out[3]  = st[3];  out[4]  = st[4];  out[5]  = st[5];
        out[6]  = st[6];  out[7]  = st[7];  out[8]  = st[8];
        out[9]  = st[9];  out[10] = st[10]; out[11] = st[11];
        out[12] = st[12]; out[13] = st[13]; out[14] = st[14];
        out[15] = st[15]; out[16] = st[16];
        info = 17 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 6 && in_len >= 32) {
        UINT64 v = ((UINT64 *)buf)[1];
        out[0] = (UINT64)(INT64)yghv_hv_tsc_offset_set(v);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /* 9.372 (C1): the #BP intercept flag, in the same IOCTL as the rest of
     * what the guest can observe.
     *   op 9  read  -> out[0]=intercept on/off
     *   op 10 write <- in[1]=1 on / 0 off
     */
    if (op == 9 && out_len >= sizeof(UINT64)) {
        out[0] = (UINT64)yghv_hv_bp_int3_intercept_get();
        info = 8;
        /*
         * 9.683: the read used to answer with the flag alone, so the only
         * way to learn what the cores had DONE was to write the flag again.
         * The probe that judges the INT3 path therefore read a verdict it
         * could never satisfy (it waited for `applied:` from a read, which
         * only the write path printed) and reported FAIL on a run where the
         * breakpoint had fired 14 times and the shadow leaf had flipped.
         * A read now answers with the same two counters when the caller
         * offers room for them.
         */
        if (out_len >= 4 * sizeof(UINT64)) {
            extern int yghv_hv_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask);
            UINT64 aligns = 0, mask = 0;
            (void)yghv_hv_bp_int3_align_stats(&aligns, &mask);
            out[2] = aligns;
            out[3] = mask;
            info = 32;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 10 && in_len >= 32) {
        UINT64 onv = ((UINT64 *)buf)[1];
        int ok = yghv_hv_bp_int3_intercept((UINT32)(onv ? 1 : 0));
        /*
         * 9.670: THE FLAG IS THE WHOLE OPERATION NOW.
         *
         * This used to also call yghv_hv_bp_int3_apply_all() and report
         * success only if that walk worked. The walk has been disabled since
         * 9.374 (two 0x139s), so this path reported 0 for a request that had
         * in fact been recorded -- and the INT3 breakpoint could never fire
         * because no core ever set the bit. Each core now applies the flag on
         * its own VMCB before its next VMRUN, so setting it is complete:
         * out[1] reports the flag rather than a walk that does not happen.
         */
        (void)yghv_hv_bp_int3_apply_all();
        out[0] = (UINT64)(ok ? 1 : 0);
        out[1] = (UINT64)yghv_hv_bp_int3_intercept_get();
        /*
         * 9.671: the flag says what was ASKED; these say what the cores DID.
         * out[2] counts (core, flip) pairs, out[3] is the bitmap of cores that
         * have flipped their own bit. Both are written on the VMRUN path, so a
         * zero mask with traffic present means the policy never reached a core
         * -- the exact failure that hid for four revisions behind a green flag.
         */
        {
            extern int yghv_hv_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask);
            UINT64 aligns = 0, mask = 0;
            (void)yghv_hv_bp_int3_align_stats(&aligns, &mask);
            out[2] = aligns;
            out[3] = mask;
        }
        info = 32;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 8 && out_len >= 3 * sizeof(UINT64)) {
        /* 9.370c: walk every core and VALIDATE the VPD pointer, arming nothing.
         * The previous attempt at this walk faulted at +0x36 because the
         * handshake returned a physical address that the caller dereferenced. */
        UINT64 pr[3];
        yghv_hv_tsc_probe(pr);
        out[0] = pr[0]; out[1] = pr[1]; out[2] = pr[2];
        info = 3 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (op == 7 && in_len >= 32) {
        /* 9.369: freeze now takes a SCOPE and a DEADLINE.
         *   in[1] = on (1/0)  in[2] = cr3 to freeze (0 = refused)
         *   in[3] = max_ms     (clamped to [1,10000])
         * A global freeze is refused: it stopped the OS and hung the machine
         * with no dump, and refusing the shape costs less than remembering. */
        UINT64 on    = ((UINT64 *)buf)[1];
        UINT64 cr3   = ((UINT64 *)buf)[2];
        UINT64 maxms = ((UINT64 *)buf)[3];
        out[0] = (UINT64)(INT64)yghv_hv_tsc_freeze((UINT32)(on ? 1 : 0),
                                                     cr3, (UINT32)maxms);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (out_len >= YGHV_SENTRY_OUT_QWORDS * sizeof(UINT64)) {
        yghv_sentry_escape_stats_t es;
        yghv_sentry_timing_t tt;
        int i;
        yghv_sentry_escape_stats_get(&es);
        yghv_sentry_timing_get(&tt);
        for (i = 0; i < 6; i++)
            out[i] = es.escapes[i];
        out[6] = es.escapes_total;
        out[7] = es.last_kind;
        out[8] = es.last_detail;
        out[9] = es.last_a;
        out[10] = es.last_b;
        out[11] = tt.exits;
        out[12] = tt.worst_cycles;
        out[13] = tt.total_cycles;
        info = YGHV_SENTRY_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_pa(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* 9.338: physical frame read/write. PASSIVE (pa_write uses an MDL). */
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        uint64_t pa = (uint64_t)in[1];

        /*
         * 9.384, op 5: THE NPT PAGE RANGE.
         *
         * Fifteen restarts, three of them landing on two ADJACENT pages that
         * looked like NPT tables. "Looks like" is not a measurement, so this
         * reports the physical addresses the driver actually allocated for NPT
         * - recorded at the single allocation site - and lets a faulting address
         * be checked by arithmetic instead of guessed from a symbol table.
         *
         * out[0] = count, out[1] = lowest PA, out[2] = highest PA
         */
        if (op == 5) {
            uint64_t lo = 0, hi = 0;
            yghv_npt_pa_range(&lo, &hi);
            out[0] = yghv_npt_alloc_count();
            out[1] = lo;
            out[2] = hi;
            info = 24;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        /*
         * 9.390, op 7: the unload-progress page address and its last stamp.
         *
         * out[0] = page PA, out[1] = last step, out[2] = step's value.
         *
         * This exists so the record can be confirmed working on a LIVE machine:
         * if this reads 0 here, no dump will show anything either, and finding
         * that out by crashing would be a wasted restart.
         */
        if (op == 7) {
            out[0] = yghv_ut_page_pa();
            out[1] = (UINT64)yghv_ut_last_step();
            out[2] = yghv_ut_last_value();
            info = 24;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        /* op 6: is this address one of ours? in[1] = the faulting address. */
        if (op == 6) {
            out[0] = (UINT64)(yghv_npt_is_our_page(pa) ? 1 : 0);
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        if (op == 0) {
            uint32_t len = (uint32_t)in[2];
            uint32_t off = (uint32_t)in[3];
            uint32_t want;
            if (len == 0 || len > 256)
                len = 256;
            want = len;
            /*
             * 9.783: REFUSE INSTEAD OF SUBTRACTING. `out_len` is a ULONG and
             * nothing above rejects a value below 8, so `out_len - 8`
             * UNDERFLOWED to ~0xFFFFFFF8 and the cast kept it: `want` became a
             * ~4 GiB length handed to yghv_pa_read with dst at out+1 inside a
             * 32-byte system buffer. Measured trigger: cbOutBuffer 0..7 on
             * IOCTL_YGHV_PA with in_len>=32 and in[0]==0.
             *
             * The header is 8 bytes, so a request that cannot hold it has no
             * valid answer to give: say so rather than compute a wrapped length.
             */
            if (out_len <= 8) {
                out[0] = 0;
                info = 8;
                status = STATUS_BUFFER_TOO_SMALL;
                r->info = info;
                return status;
            }
            if ((SIZE_T)(8 + want) > out_len)
                want = (uint32_t)(out_len - 8);
            if (yghv_pa_read(pa + off, (void *)(out + 1), want)) {
                out[0] = (UINT64)want;
                info = (ULONG)(8 + want);
                status = STATUS_SUCCESS;
            } else {
                out[0] = 0;
                info = 8;
                status = STATUS_UNSUCCESSFUL;
            }
    r->info = info;
    return status;
        }
        if (op == 1) {
            uint64_t v = (uint64_t)in[2];
            out[0] = (UINT64)(yghv_pa_write(pa, &v, sizeof(v)) ? 1 : 0);
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        if (op == 2) {
            uint32_t len = (uint32_t)in[2];
            if (len > 0 && len <= 4096 && in_len >= (ULONG)(24 + len)) {
                out[0] = (UINT64)(yghv_pa_write(pa, (uint8_t *)&in[3], len) ? 1 : 0);
            } else {
                out[0] = 0;
            }
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        out[0] = 0;
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_guest_start(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.546: where the guest really started. Read-only record, first core wins.
     */
    extern void yghv_hv_guest_start_record(UINT64 *ripSet, UINT64 *rspSet,
                                              UINT64 *firstExitRip, UINT64 *realMode,
                                              UINT64 *writers, UINT64 *exitTaken);
    extern void yghv_hv_guest_start_reset(VOID);

    if (out_len < YGHV_GUEST_START_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 op = 0;
        UINT64 ripSet = 0, rspSet = 0, firstExit = 0, realMode = 0;
        UINT64 writers = 0, exitTaken = 0;

        if (in_len >= sizeof(UINT64)) op = *(UINT64 *)buf;

        yghv_hv_guest_start_record(&ripSet, &rspSet, &firstExit, &realMode,
                                     &writers, &exitTaken);

        out[0] = ripSet;    out[1] = rspSet;   out[2] = firstExit;
        out[3] = realMode;  out[4] = writers;  out[5] = exitTaken;

        if (op == 1) yghv_hv_guest_start_reset();

        info = YGHV_GUEST_START_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_virt_counts(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.543: reachability of the early-return path.
     *
     * SvVirtualizeProcessor already contains the reference implementation's
     * RtlCaptureContext + early-return shape. Whether it is REACHED is what
     * decides if iretq can be safe here, so it is counted rather than assumed.
     */
    extern void yghv_hv_virtualize_counts(UINT64 *entries, UINT64 *early,
                                          UINT64 *secondPass, UINT64 *disagrees);

    if (out_len < YGHV_VIRT_COUNTS_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 entries = 0, early = 0, secondPass = 0, disagrees = 0;
        yghv_hv_virtualize_counts(&entries, &early, &secondPass, &disagrees);
        out[2] = secondPass;
        out[3] = disagrees;
        out[0] = entries;
        out[1] = early;
        info = YGHV_VIRT_COUNTS_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_handler_cost(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.521: how many TSC ticks one #VMEXIT costs inside the handler.
     *
     * Read and (optionally) reset in the same call: the reply carries the
     * values from BEFORE the reset, so a caller can report a window and
     * start the next one without a gap where samples are lost.
     */
    extern void yghv_hv_handler_tsc_read(UINT64 *total, UINT64 *count);
    extern void yghv_hv_handler_tsc_reset(VOID);

    if (out_len < YGHV_HANDLER_COST_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 total = 0, count = 0;
        UINT64 op = 0;

        if (in_len >= sizeof(UINT64)) {
            op = *(UINT64 *)buf;
        }

        yghv_hv_handler_tsc_read(&total, &count);
        out[0] = total;
        out[1] = count;
        out[2] = __rdtsc();

        if (op == 1) {
            yghv_hv_handler_tsc_reset();
        }
        info = YGHV_HANDLER_COST_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_exit_codes(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.515: per-exit-code counters - the instrument that was missing.
     *
     * 9.513 measured 22,816 exits/s of which vmmcall was 539/s and called the
     * rest "CPUID" BY INFERENCE (a comment says those are the two armed
     * codes, therefore everything else must be the other one). That
     * inference became load-bearing in 9.514, when a pure `hlt` stub was
     * expected to park and instead raised the exit rate 45x with C1 still at
     * zero. The question "which codes are actually firing" is answerable -
     * the counters have been in the kernel since 9.448 and simply had no
     * command. Read-only: nothing here changes a mask or a VMCB.
     */
    extern LONG64 yghv_hv_exit_count_of(UINT64 code);

    if (out_len < YGHV_EXIT_CODES_HDR_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 base = YGHV_EXIT_CODES_LO;
        UINT64 span = (YGHV_EXIT_CODES_HI - YGHV_EXIT_CODES_LO) + 1;
        UINT64 cap = (out_len / sizeof(UINT64)) - YGHV_EXIT_CODES_HDR_QWORDS;
        UINT64 n = 0, i;

        for (i = 0; i < span && n < cap; i++) {
            out[YGHV_EXIT_CODES_HDR_QWORDS + n] =
                (UINT64)yghv_hv_exit_count_of(base + i);
            n++;
        }

        out[0] = base;
        out[1] = n;
        info = (ULONG)((YGHV_EXIT_CODES_HDR_QWORDS + n) * sizeof(UINT64));
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_exitmask(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.448: exit-coverage control and measurement.
     *
     * The 206 handler now covers 35 exit codes. Which of them are ARMED
     * decides which can ever fire, and until this IOCTL there was no way to
     * change that set or to read back what fired. See the definition in
     * control_ioctl.h for the wire layout.
     */
    extern void  yghv_hv_set_extra_intercepts(UINT32 m1, UINT32 m2);
    extern void  yghv_hv_get_extra_intercepts(UINT32 *m1, UINT32 *m2);
    extern LONG  yghv_hv_apply_extra_intercepts(void);
    extern LONG  yghv_hv_exit_codes_observed(void);
    extern LONG64 yghv_hv_exits_count(void);
    extern UINT32 yghv_hv_preset_quiet_m1(void);
    extern UINT32 yghv_hv_preset_quiet_m2(void);
    extern UINT32 yghv_hv_preset_full_m1(void);
    extern UINT32 yghv_hv_preset_full_m2(void);
    extern UINT32 yghv_hv_preset_events_m1(void);
    extern UINT32 yghv_hv_preset_events_m2(void);
    extern UINT32 yghv_hv_preset_host_m1(void);
    extern UINT32 yghv_hv_preset_host_m2(void);

    ULONG op = 0;
    ULONG m1 = 0, m2 = 0;
    LONG applied = -1;   /* -1 = no set/clear happened this call */

    if (in_len >= 16) {
        UINT64 *in = (UINT64 *)buf;
        op = (ULONG)in[0];
        m1 = (ULONG)in[1];
        m2 = (ULONG)in[2];
    }

    switch (op) {
    case 1:   /* set explicit mask */
        yghv_hv_set_extra_intercepts(m1, m2);
    r->info = info;
    return status;
    case 2:   /* clear back to the default set */
        yghv_hv_set_extra_intercepts(0, 0);
    r->info = info;
    return status;
    case 3:   /* quiet preset: HLT + PAUSE */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_quiet_m1(),
                                       yghv_hv_preset_quiet_m2());
    r->info = info;
    return status;
    case 4:   /* full preset: every bit a GUEST can execute */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_full_m1(),
                                       yghv_hv_preset_full_m2());
    r->info = info;
    return status;
    case 5:   /* events preset: hardware event re-delivery. EXPERIMENTAL. */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_events_m1(),
                                       yghv_hv_preset_events_m2());
    r->info = info;
    return status;
    case 6:   /* host-insn preset: traps our own VMSAVE/STGI. Self-inflicted. */
        yghv_hv_set_extra_intercepts(yghv_hv_preset_host_m1(),
                                       yghv_hv_preset_host_m2());
    r->info = info;
    return status;
    case 0:
    default:
        break;   /* read back only */
    }

    if (op >= 1 && op <= 6) {
        applied = yghv_hv_apply_extra_intercepts();
    }

    if (out_len >= YGHV_EXITMASK_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        UINT32 rm1 = 0, rm2 = 0;
        yghv_hv_get_extra_intercepts(&rm1, &rm2);
        out[0] = (UINT64)rm1;
        out[1] = (UINT64)rm2;
        out[2] = (UINT64)(INT64)yghv_hv_exit_codes_observed();
        out[3] = (UINT64)yghv_hv_exits_count();
        /*
         * 9.448b: HOW MANY LIVE VMCBs THE CHANGE REACHED.
         *
         * -1 means this call was a read-back and changed nothing. 0 means a
         * change was requested but no core is virtualized, so it is only in
         * the statics for the next prepare. A positive number is the count of
         * VMCB control areas rewritten. Reporting it is the difference between
         * "the mask took effect" and "the mask was accepted" - the first
         * version of this command reported the latter and called it the former.
         */
        out[4] = (UINT64)(INT64)applied;

        /*
         * 9.464: THE VMMCALL COUNT, BECAUSE IT IS THE ONLY DIRECT PROOF THAT
         * THE GUEST STUB IS RUNNING AT ALL.
         *
         * Chasing the hlt change I had no way to tell "the stub is parked and
         * the exits come from somewhere else" apart from "the stub is still
         * spinning". Both produce a large `total exits` and neither shows up
         * in `distinct exit codes observed`, which reported 2 either way
         * (CPUID and VMMCALL are both armed by default, so the count of
         * DISTINCT codes is 2 no matter which of them dominates).
         *
         * vmmcalls counts only the stub's own instruction. If this number does
         * not grow, the stub is not executing and every hypothesis about hlt
         * or pause inside it is irrelevant.
         */
        {
            extern LONG64 yghv_hv_vmmcalls_count(VOID);
            out[5] = (UINT64)yghv_hv_vmmcalls_count();
        }

        /*
         * 9.464: the live guest state of one core, because "hlt does nothing"
         * has three causes and they need different fixes. See
         * yghv_hv_guest_state in yghv_hv.cpp for what each field
         * rules out.
         */
        {
            extern LONG yghv_hv_guest_state(UINT64 *out);
            UINT64 gs[5] = { 0, 0, 0, 0, 0 };

            if (yghv_hv_guest_state(gs) && out_len >= 11 * sizeof(UINT64)) {
                out[6] = gs[0];   /* Rflags */
                out[7] = gs[1];   /* VIntr */
                out[8] = gs[2];   /* InterruptShadow */
                out[9] = gs[3];   /* EventInj */
                out[10] = gs[4];  /* core index */
                info = 11 * sizeof(UINT64);
            } else {
                info = 6 * sizeof(UINT64);
            }
        }
        status = STATUS_SUCCESS;
    } else {
        /* The set/clear half-succeeded; the read-back did not fit. Reporting
         * STATUS_BUFFER_TOO_SMALL keeps a caller from believing it read a
         * mask it never received. */
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_guard(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 7.1/7.3: which pages are hidden from the guest, and whether
     * any of them changed since they were armed. */
    if (in_len == 0 && out_len >= 8 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_guard_stats_t gs;
        yghv_guard_stats_get(&gs);
        out[0] = gs.guarded;
        out[1] = gs.hidden;
        out[2] = gs.verified;
        out[3] = gs.changed;
        out[4] = gs.probes;
        out[5] = gs.hide_fail;
        out[6] = gs.hash_fail;
        /* 9.343: the reserved slot carries the SHA-256 self-test outcome.
         * A hash that is silently wrong makes every "unchanged" answer a
         * lie, so a reader can check it here instead of assuming it. */
        out[7] = (UINT64)yghv_crypto_selftest_cached();
        /*
         * 9.748: the guard-state registry, appended as three more qwords.
         *
         * Gated on out_len: a client that asks for the old 64 bytes gets exactly
         * that, and the new readings are simply absent rather than zero. See the
         * note on yghv_guard_stats_t for why attempts/stored/refused are three
         * numbers and not one.
         */
        if (out_len >= 11 * sizeof(UINT64)) {
            out[8]  = gs.state_attempts;
            out[9]  = gs.state_stored;
            out[10] = gs.state_refused;
            info = 11 * sizeof(UINT64);
        } else {
            info = 8 * sizeof(UINT64);
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        ULONG_PTR c = (ULONG_PTR)in[3];

        switch (op) {
        case 0: {
            char tag[YGHV_GUARD_TAG_LEN];
            int i;
            for (i = 0; i < YGHV_GUARD_TAG_LEN - 1; i++) {
                char ch = (char)((in_len >= 64 && (ULONG)(4 + i/8) < (in_len/8))
                                 ? ((char *)&in[4 + i/8])[i % 8] : 0);
                tag[i] = ch;
                if (!ch) break;
            }
            tag[YGHV_GUARD_TAG_LEN - 1] = 0;
            out[0] = (UINT64)(INT64)yghv_guard_add((uint64_t)a, tag,
                                                   (int)b, (int)c);
            info = 8;
    r->info = info;
    return status;
        }
        case 1:
            out[0] = (UINT64)(yghv_guard_remove((uint64_t)a) ? 1 : 0);
            info = 8;
    r->info = info;
    return status;
        case 2:
            out[0] = (UINT64)yghv_guard_verify_all();
            info = 8;
    r->info = info;
    return status;
        case 3: {
            yghv_guard_info_t gi[8];
            uint32_t n, i;
            n = yghv_guard_list(gi, 8);
            out[0] = (UINT64)n;
            /* 9.342: 10 qwords per entry — gpa, checks, changes, hidden,
             * armed, hash_off|hash_len, digest[4], tag[2]. */
            for (i = 0; i < n && (1 + (i + 1) * 10) <= (out_len / sizeof(UINT64)); i++) {
                UINT64 *e = &out[1 + i * 10];
                e[0] = gi[i].gpa;
                e[1] = gi[i].checks;
                e[2] = gi[i].changes;
                e[3] = gi[i].hidden;
                e[4] = ((UINT64)gi[i].hash_off << 32) | (UINT64)gi[i].hash_len;
                RtlCopyMemory(&e[5], gi[i].digest, 32);
                RtlCopyMemory(&e[9], gi[i].tag, 8);
            }
            info = (ULONG)(8 + (SIZE_T)n * 10 * sizeof(UINT64));
    r->info = info;
    return status;
        }
        case 4:
            out[0] = (UINT64)yghv_guard_arm_core();
            info = 8;
    r->info = info;
    return status;
        case 5: {
            /* 9.343 #3: pages in [a, a+b) with NO guard entry. A change to
             * one of those is invisible, so "we watch everything we care
             * about" becomes a measured statement. */
            uint32_t n;
            n = yghv_guard_uncovered((uint64_t)a, (uint32_t)b,
                                     (uint64_t *)&out[1],
                                     (out_len > 8)
                                         ? (uint32_t)((out_len - 8) / sizeof(UINT64))
                                         : 0);
            out[0] = (UINT64)n;
            info = (ULONG)(8 + (SIZE_T)((n + 1) > ((out_len - 8) / sizeof(UINT64))
                                        ? ((out_len - 8) / sizeof(UINT64))
                                        : (n + 1)) * sizeof(UINT64));
            if (info > out_len)
                info = out_len;
    r->info = info;
    return status;
        }
        case 6: {
            /* 9.343 #1: hide the Tier-4 tables for real, now that our own
             * access is served by the RIP-whitelist ALLOW loop. */
            uint32_t hid = 0;
            hid = yghv_guard_hide_core();
            out[0] = (UINT64)hid;
            info = 8;
    r->info = info;
    return status;
        }
        case 7: {
            /*
             * 9.366: ASK THE REFUSAL WHY, FOR ONE PAGE.
             *
             * `hide_fail=3` + `hash_fail=1` says "a page was skipped as guard
             * state, and the SPAN test matched" — but not WHICH page, and not
             * whether the answer is even right. Measured cost of not saying:
             * the frame table's page was refused while the other two tables
             * hid, and the state counters alone could not distinguish "the
             * span genuinely covers it" from "the span comparison is wrong".
             *
             * This reports the three predicates a hide decision is built from,
             * for any page, without performing a hide. Read-only; PASSIVE.
             *   out[0] = state_why bitmask (0 = not guard state)
             *   out[1] = target_page (1 = it is one of the three tables)
             *   out[2] = guard slot for this page (-1 = none)
             *   out[3] = hidden flag for that slot
             *   out[4] = hide_mode for that slot
             */
            extern uint32_t yghv_guard_state_why(uint64_t gpa);
            extern int yghv_guard_target_page_probe(uint64_t gpa);
            extern int yghv_guard_find_probe(uint64_t gpa);
            extern int yghv_guard_hidden_probe(uint64_t gpa);
            extern int yghv_guard_hide_mode(uint64_t gpa);
            out[0] = (UINT64)yghv_guard_state_why((uint64_t)a);
            out[1] = (UINT64)yghv_guard_target_page_probe((uint64_t)a);
            out[2] = (UINT64)(INT64)yghv_guard_find_probe((uint64_t)a);
            out[3] = (UINT64)(INT64)yghv_guard_hidden_probe((uint64_t)a);
            out[4] = (UINT64)(INT64)yghv_guard_hide_mode((uint64_t)a);
            info = 5 * sizeof(UINT64);
    r->info = info;
    return status;
        }
        case 8: {
            /*
             * 9.581 (ISSUES P2-3b): report where the guard's `hidden` flag
             * disagrees with the NPT entry.
             *
             * A SEPARATE OP RATHER THAN A CHANGE TO op=2 (verify_all): op=2's
             * reply is one qword and callers compare it against 0 to mean
             * "nothing changed". Adding a second meaning to that number would
             * silently redefine a value that existing scripts already branch on.
             *
             *   out[0] = pages whose `hidden` flag contradicts the entry
             *   out[1] = pages examined (so "0 mismatches" is distinguishable
             *            from "nothing was examined")
             */
            extern uint32_t yghv_guard_hidden_mismatch(void);
            extern uint32_t yghv_guard_armed_count(void);
            out[0] = (UINT64)yghv_guard_hidden_mismatch();
            out[1] = (UINT64)yghv_guard_armed_count();
            info = 2 * sizeof(UINT64);
    r->info = info;
    return status;
        }
        default:
            out[0] = 0;
            info = 8;
    r->info = info;
    return status;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_fail(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 7.2/7.7: how many abnormal conditions we survived vs. died on. */
    if (out_len >= 8 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_fail_stats_t fs;
        yghv_fail_stats_get(&fs);
        out[0] = fs.total;
        out[1] = fs.degraded;
        out[2] = fs.fatal;
        out[3] = fs.last_reason;
        out[4] = fs.last_a;
        out[5] = fs.last_b;
        out[6] = fs.last_c;
        out[7] = 0;
        info = 8 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_frame(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 4.5: frame ownership takeover (retained copy survives release). */
    if (in_len == 0 && out_len >= 8 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_frame_stats_t fs;
        yghv_frame_stats_get(&fs);
        out[0] = 1;
        out[1] = 0;
        out[2] = fs.active;
        out[3] = fs.reserved;
        out[4] = fs.released;
        out[5] = fs.bytes;
        out[6] = fs.failures;
        out[7] = 0;
        info = 8 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        int rc = 0;

        switch (op) {
        case 0:
            rc = yghv_frame_reserve((uint64_t)a, (uint32_t)b);
            out[0] = (UINT64)(INT64)rc;   /* slot, or -1 */
            info = 8;
    r->info = info;
    return status;
        case 1:
            rc = yghv_frame_release((int)a);
            out[0] = (UINT64)(rc ? 1 : 0);
            info = 8;
    r->info = info;
    return status;
        case 2: {
            /* read(slot, off) — the payload goes into out[1..], with the
             * byte count in out[0]. Works after the owner is gone. */
            /*
             * 9.783: `out_len - 8` UNDERFLOWED HERE TOO.
             *
             * out_len is a ULONG and this branch is reached on in_len>=32
             * alone, so cbOutBuffer 0..7 produced want = 0xFFFFFFF8, and the
             * only clamp was the UPPER bound below -- which cannot catch it.
             * yghv_frame_read then wrote up to 4 KiB at offset 8 of a 32-byte
             * system buffer, and the successful `info` made the I/O manager
             * copy further still.
             *
             * A reply needs at least the 8-byte header plus one byte of
             * payload to be worth attempting; below that, say so explicitly.
             */
            uint32_t want;
            uint32_t got;
            if (out_len <= 8) {
                out[0] = 0;
                info = 8;
                status = STATUS_BUFFER_TOO_SMALL;
                r->info = info;
                return status;
            }
            want = (uint32_t)(out_len - 8);
            if (want > 4096)
                want = 4096;
            got = yghv_frame_read((int)a, (void *)(out + 1), want,
                                  (uint32_t)b);
            out[0] = (UINT64)got;
            info = (ULONG)(8 + got);
    r->info = info;
    return status;
        }
        case 3: {
            yghv_frame_info_t fi[8];
            uint32_t n, i;
            n = yghv_frame_list(fi, 8);
            out[0] = (UINT64)n;
            for (i = 0; i < n && (i + 1) * 4 + 1 <= (out_len / sizeof(UINT64)); i++) {
                out[1 + i*4 + 0] = fi[i].gpa;
                out[1 + i*4 + 1] = fi[i].seq;
                out[1 + i*4 + 2] = fi[i].len;
                out[1 + i*4 + 3] = fi[i].captured;
            }
            info = (ULONG)(8 + (SIZE_T)n * 4 * sizeof(UINT64));
    r->info = info;
    return status;
        }
        default:
            out[0] = 0;
            info = 8;
    r->info = info;
    return status;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_bp(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;

    /* Tier 4.4: instruction-level access control.
     * Zero-length input = diagnostics.
     * 32-byte input {ULONG op, pad, ULONG_PTR a(gpa), b(rip), c(kinds)}:
     *   op 0 = add   op 1 = remove   op 2 = drain(a = max qwords) */
    if (in_len == 0 && out_len >= 16 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_bp_stats_t bs;
        yghv_bp_stats_get(&bs);
        out[0] = 1;
        out[1] = 0;
        out[2] = bs.count;
        out[3] = bs.hits;
        out[4] = bs.recorded;
        out[5] = bs.refusals;
        out[6] = bs.npf;      /* 9.327: mode breakdown */
        out[7] = bs.int3;
        out[8] = bs.dr;
        out[9] = bs.missed;
        /* 9.327: what the driver last received in bp_add_ex — compared
         * against the PowerShell-side print to catch offset mistakes. */
        out[10] = g_dbg_args[0];
        out[11] = g_dbg_args[1];
        out[12] = g_dbg_args[2];
        out[13] = g_dbg_args[3];
        /* 9.373: leaf flips to/from the shadow frame. This is the observable
         * that replaces "the byte changed" for INT3 mode: with a shadow the
         * guest page keeps 0xCC for the breakpoint's whole life. */
        out[14] = bs.shadow_switches;
        out[15] = bs.fail_shadow;
        /*
         * 9.608: the DR7-programming outcome, per core.
         *
         * "mem-bp dr" answering OK only means the request was accepted --
         * it says nothing about whether any core's VMCB actually received
         * the new Dr7. Measured with a live target writing the watched page
         * ~200 times: count=1 dr=1 hits=0, and the three counters that
         * would separate "never programmed" from "programmed but #DB never
         * credited" had no reader at all.
         *
         *   [16] cores programmed,  [17] cores that could not resolve VPD,
         *   [18] walks that failed outright
         */
        /*
         * 9.783: THE WRITES BELOW ARE CLIPPED TO THE CALLER'S BUFFER.
         *
         * This block and the translate block after it write out[16..24], i.e.
         * offsets 128..199, while the enclosing test only requires
         * out_len >= 16*sizeof(UINT64) = 128 bytes. A 128-byte request therefore
         * wrote 72 bytes past the system buffer, at PASSIVE, from an ordinary
         * stats query -- and the `info` clamp at the end only limited how much
         * was copied BACK to user mode, not how much was stored.
         *
         * The clip keeps the reply shape for a caller that asks for all 25
         * qwords (the shipped client asks for 200 bytes) and simply omits the
         * fields a smaller buffer cannot hold, instead of writing past it.
         */
        {
            /* 9.680: the #BP exit's translation separates "the breakpoint
             * fired" from "the breakpoint fired somewhere we could not name".
             * [22] exits whose live walk returned 0, [23] the arm-time gpa,
             * [24] exits serviced from it. A walk failure served from the
             * arm-time gpa is the fallback this version added, not an error;
             * the pair only becomes a problem when [22] grows and the hits
             * still do not. */
            uint32_t qwords = (uint32_t)(out_len / sizeof(UINT64));
            UINT64 drs[6];
            UINT64 miss = 0, used = 0, lastGpa = 0;
            extern VOID yghv_hv_dr7_apply_stats(UINT64 *out);
            extern int yghv_bp_translate_stats(uint64_t *miss, uint64_t *used,
                                                uint64_t *last_gpa);

            yghv_hv_dr7_apply_stats(drs);
            (void)yghv_bp_translate_stats(&miss, &used, &lastGpa);

            /* Each group is written only if the caller's buffer can hold it. */
            if (qwords > 21) {
                out[16] = drs[0];   /* cores programmed         */
                out[17] = drs[1];   /* cores that said no       */
                out[18] = drs[2];   /* walk failed outright     */
                out[19] = drs[3];   /* processors the walk saw  */
                out[20] = drs[4];   /* walk aborted at index    */
                out[21] = drs[5];   /* which index              */
            }
            if (qwords > 24) {
                out[22] = miss;
                out[23] = lastGpa;
                out[24] = used;
            }
        }
        /* Clamp: the caller's buffer decides how much of this reply reaches
         * user mode. A fixed "25 qwords" with a 160-byte request made the
         * IO manager read past the end of the buffer (9.680). */
        info = 25 * sizeof(UINT64);
        if (info > out_len)
            info = out_len;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        ULONG_PTR c = (ULONG_PTR)in[3];
        int ok = 0;

        switch (op) {
        case 0:
            /* 9.327: pass the stage code through (a negative value names
             * the guard that refused). PowerShell prints it.
             * `mode` 0 means NPF, the previously-implied default; a
             * 48-byte request additionally carries (va, mode). */
            {
                uint32_t mode = (in_len >= 48) ? (uint32_t)in[5] : 0;
                if (mode == 0)
                    mode = YGHV_BP_MODE_NPF;
                ok = yghv_bp_add_ex((uint64_t)a,
                                    (in_len >= 48) ? (uint64_t)in[4] : 0,
                                    (uint64_t)b, (uint32_t)c, mode);
            }
            out[0] = (UINT64)(INT64)ok;
            info = 8;
    r->info = info;
    return status;
        case 1:
            ok = yghv_bp_remove((uint64_t)a, (uint64_t)b);
            out[0] = (UINT64)(ok ? 1 : 0);
            info = 8;
    r->info = info;
    return status;
        case 3:
            /* 9.327: clear every breakpoint of one mode (a = mode, 0 = all).
             * Returns how many were removed. */
            {
                int ncleared = yghv_bp_clear_mode((uint32_t)a);
                out[0] = (UINT64)(ncleared > 0 ? (UINT64)ncleared : 0);
            }
            info = 8;
    r->info = info;
    return status;
        case 2: {
            uint32_t maxq, got;
            uint64_t *tmp;
            if (out_len < 8) {
                ok = 0;
    r->info = info;
    return status;
            }
            maxq = (uint32_t)((out_len - 8) / sizeof(UINT64));
            if (a && a < maxq)
                maxq = (uint32_t)a;
            if (maxq == 0)
                maxq = 1;
            tmp = (uint64_t *)ExAllocatePoolWithTag(
                NonPagedPoolNx, (SIZE_T)maxq * sizeof(uint64_t), 'BPDR');
            if (tmp) {
                got = yghv_bp_drain(tmp, maxq);
                out[0] = (UINT64)got;
                if (got)
                    RtlCopyMemory(out + 1, tmp, (SIZE_T)got * sizeof(UINT64));
                info = (ULONG)(8 + (SIZE_T)got * sizeof(UINT64));
                ExFreePoolWithTag(tmp, 'BPDR');
            } else {
                out[0] = 0;
                info = 8;
            }
            ok = 1;
    r->info = info;
    return status;
        }
        default:
            out[0] = 0;
            info = 8;
    r->info = info;
    return status;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_watch(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;

    /* Tier 4.6: NPF watchpoints. op 2 drains the event ring into the
     * output buffer (header: [0]=count, [1]=dropped). */
    if (in_len == 0 && out_len >= 6 * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_watch_stats_t ws;
        yghv_watch_stats_get(&ws);
        out[0] = ws.pages;
        out[1] = ws.total_hits;
        out[2] = ws.recorded;
        out[3] = ws.dropped;
        out[4] = ws.seq;
        out[5] = 0;
        info = 6 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        int ok = 0;

        switch (op) {
        case 0: ok = yghv_watch_add((uint64_t)a, (uint32_t)b); break;
        case 1: ok = yghv_watch_remove((uint64_t)a); break;
        case 2: {
            uint32_t maxev, got;
            yghv_watch_event_t *ev;
            if (out_len <= YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64)) {
                ok = 0;
    r->info = info;
    return status;
            }
            maxev = (uint32_t)((out_len - YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64)) /
                               (4 * sizeof(UINT64)));
            if (a && a < maxev)
                maxev = (uint32_t)a;
            ev = (yghv_watch_event_t *)ExAllocatePoolWithTag(
                NonPagedPoolNx, (SIZE_T)maxev * sizeof(*ev), 'WCHG');
            if (ev) {
                got = yghv_watch_drain(ev, maxev);
                out[0] = (UINT64)got;
                out[1] = 0;
                if (got) {
                    UINT64 *dst = out + YGHV_WATCH_OUT_HDR_QWORDS;
                    uint32_t i;
                    for (i = 0; i < got; i++) {
                        dst[i*4+0] = ev[i].cr3;
                        dst[i*4+1] = ev[i].rip;
                        dst[i*4+2] = ev[i].gpa;
                        dst[i*4+3] = (UINT64)ev[i].kind |
                                     ((UINT64)ev[i].cpl << 8);
                    }
                    info = (ULONG)(YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64) +
                                   (SIZE_T)got * 4 * sizeof(UINT64));
                } else {
                    info = YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64);
                }
                ExFreePoolWithTag(ev, 'WCHG');
                status = STATUS_SUCCESS;
    r->info = info;
    return status;
            }
            ok = 0;
    r->info = info;
    return status;
        }
        case 3: yghv_watch_stats_reset(); ok = 1; break;
        case 4: {
            /*
             * 9.368 (A3, Tier 5.6): op 4 = NON-DESTRUCTIVE trace snapshot.
             *
             * op 2 drains: it advances the ring tail, so the events are gone
             * afterwards. That is a queue read. A trace needs to be re-read:
             * look at a different slice of the same window, save it twice,
             * size a buffer from the real depth first.
             *
             * Same output layout as op 2 (so a client can parse either with
             * one function), different semantics:
             *   op 2  consumes; yghv_watch_dropped stops climbing while you drain
             *   op 4  copies;   yghv_watch_dropped keeps climbing if you only
             *                   ever snapshot, because the ring fills up
             *
             * out[0] = events copied, out[1] = depth BEFORE the copy (so a
             * truncation is visible: copied < depth means the output buffer
             * was too small, not that the ring was nearly empty).
             */
            uint32_t maxev, got, depth;
            yghv_watch_event_t *ev;

            if (out_len <= YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64)) {
                ok = 0;
    r->info = info;
    return status;
            }
            maxev = (uint32_t)((out_len - YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64)) /
                               (4 * sizeof(UINT64)));
            if (a && a < maxev)
                maxev = (uint32_t)a;
            depth = yghv_watch_depth();
            ev = (yghv_watch_event_t *)ExAllocatePoolWithTag(
                NonPagedPoolNx, (SIZE_T)maxev * sizeof(*ev), 'WCHG');
            if (!ev) {
                ok = 0;
    r->info = info;
    return status;
            }
            got = yghv_watch_snapshot(ev, maxev);
            out[0] = (UINT64)got;
            out[1] = (UINT64)depth;
            if (got) {
                UINT64 *dst = out + YGHV_WATCH_OUT_HDR_QWORDS;
                uint32_t i;
                for (i = 0; i < got; i++) {
                    dst[i*4+0] = ev[i].cr3;
                    dst[i*4+1] = ev[i].rip;
                    dst[i*4+2] = ev[i].gpa;
                    dst[i*4+3] = (UINT64)ev[i].kind |
                                 ((UINT64)ev[i].cpl << 8);
                }
                info = (ULONG)(YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64) +
                               (SIZE_T)got * 4 * sizeof(UINT64));
            } else {
                info = YGHV_WATCH_OUT_HDR_QWORDS * sizeof(UINT64);
            }
            ExFreePoolWithTag(ev, 'WCHG');
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        default: ok = 0; break;
        }
        if (op != 2 && op != 4) {
            out[0] = (UINT64)(ok ? 1 : 0);
            info = 8;
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_time(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 4.2: O(1) snapshot / rollback.
     * Zero-length input = diagnostics (same convention as the others). */
    if (in_len == 0 && out_len >= YGHV_TIME_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_time_stats_t ts;
        yghv_time_stats_get(&ts);
        out[0] = 1;
        out[1] = 0;
        out[2] = ts.pages;
        out[3] = ts.snapshots;
        out[4] = ts.switches;
        out[5] = ts.failures;
        info = YGHV_TIME_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = (ULONG)in[0];
        ULONG_PTR a = (ULONG_PTR)in[1];
        ULONG_PTR b = (ULONG_PTR)in[2];
        int ok = 0;
        int cur = -1;

        switch (op) {
        case 0: ok = yghv_time_track((uint64_t)a); break;
        case 1: ok = yghv_time_untrack((uint64_t)a); break;
        case 2: cur = yghv_time_snapshot((uint64_t)a); ok = (cur >= 0); break;
        case 3: ok = yghv_time_goto((uint64_t)a, (uint32_t)b); break;
        case 4: cur = yghv_time_current((uint64_t)a); ok = (cur >= 0); break;
        default: ok = 0; break;
        }
        {
            yghv_time_stats_t ts;
            yghv_time_stats_get(&ts);
            out[0] = (UINT64)(ok ? 1 : 0);
            out[1] = (UINT64)cur;
            out[2] = ts.pages;
            out[3] = ts.snapshots;
            out[4] = ts.switches;
            out[5] = ts.failures;
        }
        info = YGHV_TIME_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_view(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;

    /* Tier 4.1/4.3: split-view + cross-process aliasing.
     * Every op is PASSIVE (they call npt remap, which needs it). */
    if (in_len == 0 && out_len >= YGHV_VIEW_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_view_stats_t vs;
        yghv_view_stats_get(&vs);
        out[0] = (UINT64)(yghv_view_ready() ? 1 : 0);
        out[1] = yghv_view_main_pa();
        out[2] = yghv_view_alt_pa();
        out[3] = vs.pages;
        out[4] = vs.observers;
        out[5] = vs.switches_to_alt;
        out[6] = vs.switches_to_main;
        out[7] = vs.failures;
        /*
         * 9.683: THE TWO NUMBERS THAT WOULD HAVE ENDED THE LAST HUNT.
         *
         * out[0] said ready=0 while out[7] said failures=0, and the split
         * that failed left no trace at all. A refusal now always moves a
         * counter, and these two say which kind: not_ready (the view was
         * down) versus 0 (something else refused). lazy_init>0 means a split
         * brought the view up by itself, which is legal but worth seeing.
         *
         * Kept as an EXTENSION of the eight qwords, never a renumbering:
         * a client that asks for 64 bytes still gets the old layout.
         */
        if (out_len >= (YGHV_VIEW_OUT_QWORDS + 2) * sizeof(UINT64)) {
            out[8] = vs.not_ready;
            out[9] = vs.lazy_init;
            info = (YGHV_VIEW_OUT_QWORDS + 2) * sizeof(UINT64);
        } else {
            info = YGHV_VIEW_OUT_QWORDS * sizeof(UINT64);
        }
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    /*
     * 9.783: THIS BLOCK NEEDS AN OUTPUT-LENGTH TEST, AND DID NOT HAVE ONE.
     *
     * Entry here is gated on the INPUT length only. The handlers below write
     * through `out` with no further check: op 12 calls
     * yghv_hv_storm_stats(out) which stores out[0..7] (64 bytes), op 14
     * stores out[0..7], op 15 hands `out` to yghv_channel_selftest, op 16 to
     * yghv_integrity_op -- each of them writing at least eight qwords.
     *
     * With METHOD_BUFFERED the system buffer is max(in_len, out_len), so a
     * request of in_len=32, cbOutBuffer=0 hands them a 32-byte buffer and they
     * store 32 bytes past its end. That is kernel pool corruption reachable
     * from an ordinary IOCTL with a legal (if pointless) zero-length reply.
     *
     * Eight qwords is the largest fixed write any arm performs, so it is the
     * honest floor for the whole block: refuse below it rather than let each
     * arm write into whatever follows the buffer.
     */
    if (in_len >= sizeof(yghv_ioctl_view_t) &&
        out_len >= 8 * sizeof(UINT64)) {
        yghv_ioctl_view_t *req = (yghv_ioctl_view_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG op = req->op;
        ULONG_PTR a = req->a, b = req->b, c = req->c;
        int ok = 0;

        switch (op) {
        case 0: ok = yghv_view_init(); break;
        case 1: yghv_view_stop(); ok = 1; break;
        /*
         * 9.683 op 2: ok, and WHY.
         *
         *   out[0] installed   out[1] reason code (see mem_view.h)
         *   out[2] view ready  out[3] alt NPT base
         *
         * The old call returned a bare 0 and, for the case that actually
         * happened on a fresh boot, did not even move a counter. out[2]/out[3]
         * are here because "refused" and "there is no alt table to split into"
         * send a reader in opposite directions.
         */
        case 2: {
            uint64_t why = 0;
            ok = yghv_view_add_ex((uint64_t)a, (uint64_t)b, (uint64_t)c, &why);
            out[0] = (UINT64)(ok ? 1 : 0);
            out[1] = why;
            out[2] = (UINT64)(yghv_view_ready() ? 1 : 0);
            out[3] = yghv_view_alt_pa();
            /*
             * 9.727: THE REPLY LENGTH WAS NEVER SET ON THIS PATH.
             *
             * This case (and case 7 below) returned with info still 0, and this
             * IOCTL uses that number, under METHOD_BUFFERED, to decide how many
             * bytes of the system buffer go back to the caller. Zero means the
             * caller's buffer is never written, so tools/yghv_hide_check.ps1 read
             * out[1]/out[2]/out[3] as reason=0 / view_ready=0 / alt=0 -- which
             * makes a refusal indistinguishable from "the view is not up and
             * there is no alt table", two opposite diagnoses. Measured: stage 1
             * of the hide check printed "split REFUSED reason=0 view_ready=0
             * alt=0x0" on a driver where yghv_view_add_ex had necessarily set a
             * reason, because every one of its refusals assigns one before
             * jumping to its single exit.
             *
             * The size is the same constant the zero-length-input branch above
             * uses, and it is announced unconditionally: this reply is always
             * four qwords, and a caller that allocated less already fails the
             * shared length check before reaching here.
             */
            info = YGHV_VIEW_OUT_QWORDS * sizeof(UINT64);
            r->info = info;
            return status;
        }
        case 3: ok = yghv_view_remove((uint64_t)a); break;
        case 4: ok = yghv_view_add_observer((uint64_t)a); break;
        case 5: ok = yghv_view_remove_observer((uint64_t)a); break;
        case 6: out[0] = yghv_view_pick_ncr3((uint64_t)a); ok = 1; break;
        /*
         * 9.633 op 7: DIFF ONE GPA BETWEEN THE TWO TABLES.
         *
         * Every question about the split view -- is a page really split, do
         * the two tables disagree, does the observer therefore see the decoy
         * -- was previously answerable only by reading two structures by hand
         * and reasoning about what a VMRUN would have chosen. This returns the
         * disagreement itself:
         *
         *   out[0] ok    out[1] gpa    out[2] main frame
         *   out[3] alt frame    out[4] main present  out[5] alt present
         *   out[6] 1 when the two frames differ    out[7] owning slot or -1
         *
         * A frame of 0 with present 0 means "this table does not map it at
         * all", which is a different answer from "maps it elsewhere" and must
         * not be conflated with one.
         */
        case 7: {
            extern int yghv_view_diff(uint64_t gpa, uint64_t *out8);
            ok = yghv_view_diff((uint64_t)a, out);
            /* 9.727: the same defect as case 2 -- eight qwords were written into
             * the system buffer while the caller was told the reply was empty. */
            info = YGHV_VIEW_OUT_QWORDS * sizeof(UINT64);
            r->info = info;
            return status;
        }
        /*
         * 9.634 op 8: THE CID TABLE, AS AN INDEPENDENT ENUMERATION.
         *
         * Riding on the existing VIEW function number instead of taking a new
         * one, because ioctl_parity requires C, PowerShell and Java to agree on
         * the function-number set -- a new number means editing three files for
         * a probe that has exactly one caller.
         *
         * What it answers: "does the handle table still contain this process",
         * which is the question 271 has to be judged against. A process hidden
         * from NtQuerySystemInformation but still resolvable by pid is hidden
         * only from programs that do not know how to look.
         *
         * a = caller buffer (unused here), b = max ids. Returns the count in
         * out[0] and the stats in out[1..6].
         */
        case 8: {
            /*
             * 9.634: THE CID QUESTION, ANSWERED BY THE EXPORTED LOOKUP.
             *
             * a = a single pid to test (0 = sweep instead), b = sweep ceiling.
             *
             *   out[0] resolved / single-pid verdict
             *   out[1] probed          out[2] denied
             *   out[3] missing         out[4] max pid
             *   out[5] raw NTSTATUS for the single-pid case
             *
             * A pid that does not resolve has two causes that mean opposite
             * things -- genuinely absent (what a hide looks like) versus refused
             * by a protection rule (the process is present and the caller learned
             * nothing). out[2] and out[5] keep them apart.
             */
            if ((ULONG_PTR)a == 0) {
                yghv_cid_stats_t st;
                uint32_t n = yghv_cid_sweep((uint32_t)b, &st);
                out[0] = (UINT64)n;
                out[1] = (UINT64)st.probed;
                out[2] = (UINT64)st.denied;
                out[3] = (UINT64)st.missing;
                out[4] = (UINT64)st.max_pid;
                out[5] = 0;
            } else {
                long vst = 0;
                int ok = yghv_cid_pid_resolvable((uint32_t)a, &vst);
                out[0] = (UINT64)(ok ? 1 : 0);
                out[1] = 1;
                out[2] = 0;
                out[3] = (UINT64)(ok ? 0 : 1);
                out[4] = (UINT64)a;
                out[5] = (UINT64)(uint32_t)vst;
            }
            info = 8 * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        /*
         * 9.636 op 9: THE VIEW-SELECTION PROBE.
         *
         * Answers, in one IOCTL, whether a per-CR3 NPT choice actually
         * changes what a KERNEL-MODE read sees -- the premise every 271-274
         * claim rests on. a = action (see common/yghv_vprobe.h), b/c spare.
         * The probe fills all eight qwords itself, so 9 joins the exemption
         * list below for the same reason 6, 7 and 8 are on it.
         */
        case 9: {
            extern int yghv_vprobe_op(uint32_t action, uint64_t a,
                                      uint64_t b, uint64_t *out);
            ok = yghv_vprobe_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);
    r->info = info;
    return status;
        }
        /*
         * 9.637 op 10: FRAME OWNERSHIP, FROM THE OUTSIDE.
         *
         *   a = 0: own   the frame in b (register it as ours)
         *   a = 1: disown the frame in b
         *   a = 2: foreign decoys allowed when b != 0
         *
         * Why this is an op at all: the view layer now refuses a decoy frame
         * it did not allocate, and the manual "split this page onto that
         * frame" path is a documented capability. The exception has to be
         * something a caller SAYS, not something the driver assumes -- and it
         * has to be countable, which is why the refusal counter exists.
         *
         * out[0] ok, out[1] owned frames now, out[2] foreign allowed,
         * out[3] refusals so far. 10 is on the exemption list because it
         * reports out[1..3] itself.
         */
        case 10: {
            uint32_t sub = (uint32_t)a;
            /* YGHV-UNLOAD-FREE-OK: the CALLER's page, not one we allocated -
             * sub==1 (op 10 b=1) is the caller handing it back, so the unload
             * has nothing of its own to release. */
            if (sub == 0)
                ok = yghv_view_own_frame((uint64_t)b, 'USRM');
            else if (sub == 1)
                ok = yghv_view_disown_frame((uint64_t)b);
            else if (sub == 2) {
                yghv_view_allow_foreign((uint64_t)b ? 1 : 0);
                ok = 1;
            } else
                ok = 0;
            out[0] = (UINT64)(ok ? 1 : 0);
            out[1] = yghv_view_owned_count();
            out[2] = (UINT64)yghv_view_foreign_allowed();
            out[3] = yghv_view_refusals();
    r->info = info;
    return status;
        }
        /*
         * 9.637 op 11: WHO IS AN OBSERVER, AND IS IT ALIVE.
         *
         * a = slot index (0..7). out[0] cr3, out[1] owning pid, out[2] dead
         * flag, out[3] owned-frame count. A slot whose process exited must
         * read dead=1 (or cr3=0) -- that is the P0-b verdict, readable
         * without a probe run.
         */
        case 11: {
            uint64_t cr3 = 0, pid = 0, dead = 0;
            ok = yghv_view_observer_at((int)(int32_t)a, &cr3, &pid, &dead);
            out[0] = cr3;
            out[1] = pid;
            out[2] = dead;
            out[3] = yghv_view_owned_count();
    r->info = info;
    return status;
        }
        /*
         * 9.637 op 12: THE EXIT-STORM WATCHDOG, AS NUMBERS.
         *
         * The watchdog lives in the #VMEXIT path (yghv_hv.cpp) and
         * cannot log from there: yghv_trace performs blocking I/O and is
         * PASSIVE-only. So it records, and this op reads the record.
         *
         *   out[0] firings   out[1] disarmed cores
         *   out[2] last exit code   out[3] last RIP   out[4] streak
         *   out[5] core      out[6] same-RIP best streak
         */
        case 12: {
            extern void yghv_hv_storm_stats(UINT64 *out16);
            yghv_hv_storm_stats(out);
            ok = 1;
    r->info = info;
    return status;
        }
        /*
         * 9.638 op 13: ARM / DISARM THE STORM WATCHDOG, AND READ WHETHER IT
         * IS ON. 9.637 armed it at every exit by construction and the boot
         * path paid for it; the watchdog is now inert until this op turns it
         * on, which is the whole point of the split.
         *
         *   a = 1 arm, a = 2 disarm, anything else just report
         *   out[0] armed   out[1] essential storms seen   out[2] firings
         */
        case 13: {
            extern int yghv_hv_storm_state(UINT64 *armed, UINT64 *essential, UINT64 *fires);
            extern int yghv_hv_storm_arm(UINT64 on);
            if (a == 1)
                (void)yghv_hv_storm_arm(1);
            else if (a == 2)
                (void)yghv_hv_storm_arm(0);
            ok = yghv_hv_storm_state(&out[0], &out[1], &out[2]);
    r->info = info;
    return status;
        }
        /*
         * 9.651 op 14: THE CHANNEL'S WRITE QUEUE, AS NUMBERS.
         *
         * 9.650 moved the doorbell's physical writes out of the CPUID exit
         * and into a PASSIVE drain thread, and recorded the effect in five
         * counters. Nothing could read them: yghv_channel_stats_get() had no
         * caller anywhere in the tree, and the channel's own STATS op only
         * answers "calls". An operator told to watch queued / drained /
         * queue_wrap after a load was being sent to look at a number with no
         * window -- the same failure as a gate that goes green about
         * something nobody can observe.
         *
         *   out[0] queued      out[1] drained     out[2] drain_fail
         *   out[3] queue_wrap  out[4] no_thread   out[5] calls
         *   out[6] fault       out[7] last_seq
         *
         * a = 1 drains first (the same PASSIVE work the thread does), so a
         * caller can empty the queue and read the result in one round trip.
         */
        case 14: {
            yghv_channel_stats_t cs;
            if (a == 1)
                (void)yghv_channel_drain();
            RtlZeroMemory(&cs, sizeof(cs));
            yghv_channel_stats_get(&cs);
            out[0] = cs.queued;
            out[1] = cs.drained;
            out[2] = cs.drain_fail;
            out[3] = cs.queue_wrap;
            out[4] = cs.no_thread;
            out[5] = cs.calls;
            out[6] = cs.fault;
            out[7] = cs.last_seq;
            ok = 1;
    r->info = info;
    return status;
        }
        /*
         * 9.652 op 15: RUN THE WRITE QUEUE FOR REAL, ON A DRIVER FRAME.
         *
         * 9.650 queues the doorbell's writes and 9.651 gave the counters a
         * window, but nothing in this repository can raise the CPUID
         * doorbell (that needs a native user-mode helper). So the claim
         * "the queue publishes and PASSIVE puts the value in the frame" had
         * no exerciser at all. This runs the same two functions on a frame
         * the driver allocates and reports what the FRAME reads back.
         *
         *   out[0] 1 = the frame holds the queued value, 2 = queued but
         *          never drained (the page is leaked on purpose)
         *   out[1] sequence   out[2] frame PA   out[3] frame readback
         *   out[4] drained    out[5] thread up  out[6] queued delta
         *   out[7] drain_fail delta
         */
        case 15: {
            extern int yghv_channel_selftest(UINT64 *out);
            ok = yghv_channel_selftest(out);
    r->info = info;
    return status;
        }
        /*
         * 9.653 op 16: THE TABLES THE KERNEL DISPATCHES THROUGH.
         *
         * Everything else in this tree protects what we own. This asks the
         * other direction: is the IDT / a driver's dispatch table / our own
         * .text still pointing at code that belongs to a loaded image?
         *
         *   a = action: 0 status, 1 idt, 2 major, 3 selft, 4 baseline
         *   b = first MajorFunction slot for action 2
         *
         * Every action fills out[0] itself (this op is exempt from the
         * ok-overwrite below, same reason as op 6..15).
         */
        case 16: {
            ok = yghv_integrity_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);
    r->info = info;
    return status;
        }
        default: ok = 0; break;
        }
        /*
         * 9.634: op 8 belongs in this list for the same reason as 6 and 7 --
         * it fills out[0] itself.
         *
         * Measured: the first run of the pid probe answered "pid=4
         * resolvable=0 status=0x00000000". The status was SUCCESS and the
         * verdict was 0, which cannot both be true. The cause was this line
         * overwriting the answer with the dispatch's own ok flag (0 for every
         * op that does not set it), so a successful lookup was reported as a
         * refusal -- and a refusal is exactly what a successful hide looks
         * like. A probe that always says "absent" would have been read as
         * "hiding works".
         */
        if (op != 6 && op != 7 && op != 8 && op != 9 &&
            op != 10 && op != 11 && op != 12 && op != 13 && op != 14 &&
            op != 15 && op != 16)
            out[0] = (UINT64)(ok ? 1 : 0);
        info = 8 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_link_hide(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.452 (Tier 7.1): take the \\.\ name off the enumeration surface.
     *
     * WHAT THIS DOES NOT DO: it does not hide the DEVICE. The device object
     * stays in the driver's device list under \Device\YuanGuardHV, and
     * IoCreateDevice already linked it there at load. Removing the symbolic
     * link only removes the name a `\\.\`-style enumeration resolves through.
     * Saying otherwise would be the exact overclaim Tier 7.1 keeps warning
     * about.
     *
     * The link state is READ BACK from the objects, not remembered in a
     * variable: a cached flag would say "hidden" while the link was still
     * resolvable (a failure path that returns success), which is the class of
     * bug 9.364 went after.
     */
    extern PDEVICE_OBJECT g_yghv_device;
    extern LONG64 yghv_link_hide_changes(void);
    extern LONG yghv_link_hide_op(ULONG op);
    ULONG op = 0;
    LONG rc = 0;

    if (in_len >= sizeof(ULONG)) {
        op = *(ULONG *)buf;
    }

    if (op >= 1) {
        rc = yghv_link_hide_op(op);
    }

    if (out_len >= YGHV_LINKHIDE_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;

        /*
         * Link presence is read from the OBJECT NAMESPACE, not from a cached
         * flag: ObReferenceObjectByName succeeds on the \??\: name only while
         * the link exists. A flag would report what we ASKED for; this reports
         * what IS, which is the difference between a state and a wish.
         */
        out[0] = (UINT64)(yghv_link_present() ? 1 : 0);
        out[1] = (UINT64)(g_yghv_device ? 1 : 0);
        out[2] = (UINT64)(INT64)rc;
        out[3] = (UINT64)yghv_link_hide_changes();
        info = YGHV_LINKHIDE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_share(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.451 (Tier 2.4): the zero-copy shared window.
     *
     * See mem_share.c. Two things a reader should know before using it:
     *  - the page is DELIBERATELY guest-visible (that is its purpose, and it
     *    is the one stated conflict with Tier 7.1);
     *  - the exchange is a seqlock, so a read that raced a write is reported
     *    as 0 and should be retried, not treated as "no message".
     */
    ULONG op = 0;
    ULONG a = 0, b = 0;

    if (in_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        op = (ULONG)in[0];
        a = (ULONG)in[1];
        b = (ULONG)in[2];
    }

    switch (op) {
    case 0:   /* init */
        yghv_share_init();
    r->info = info;
    return status;
    case 2: { /* host publishes one message */
        UINT64 args[4];
        uint8_t seq = 0;

        args[0] = (UINT64)a;
        args[1] = (UINT64)b;
        args[2] = 0;
        args[3] = 0;
        yghv_share_host_write(a, args, 3, NULL, 0, &seq);
    r->info = info;
    return status;
    }
    case 1:   /* consume one guest message */
    case 3:   /* reset */
    default:
    r->info = info;
    return status;
    }

    if (out_len >= YGHV_SHARE_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_share_stats_t ss;

        if (op == 3) {
            yghv_share_stats_reset();
        }

        yghv_share_stats_get(&ss);

        if (op == 1 && ss.up) {
            /*
             * The read result goes in [0], OVERWRITING the "up" field: the
             * caller asked for a consume, so "did I get one" is the answer it
             * needs first. `ss.up` is still visible in the stats path.
             */
            uint8_t exp = (uint8_t)ss.last_seq;
            uint32_t kind = 0;
            UINT64 rargs[4] = { 0, 0, 0, 0 };
            uint32_t plen = 0;
            int got = yghv_share_host_read(&exp, &kind, rargs, 4, NULL, 0, &plen);

            out[0] = (UINT64)(got ? 1 : 0);
            out[1] = (UINT64)kind;
            out[2] = rargs[0];
            out[3] = rargs[1];
            out[4] = (UINT64)exp;
            out[5] = (UINT64)plen;
            out[6] = ss.pa;
            out[7] = ss.page_size;
            out[8] = ss.payload_max;
        } else {
            out[0] = ss.up;
            out[1] = ss.pa;
            out[2] = ss.host_writes;
            out[3] = ss.host_reads;
            out[4] = ss.seq_mismatch;
            out[5] = ss.guest_writes_seen;
            out[6] = ss.last_seq;
            out[7] = ss.page_size;
            out[8] = ss.payload_max;
        }
        info = YGHV_SHARE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    } else {
        status = STATUS_BUFFER_TOO_SMALL;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_section_hide(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.456 (Tier 7.1): hide ONE named data section of our own image.
     *
     * The refusal for executable sections is not a limitation, it is the
     * point: a present=0 code page stops our own instruction fetch and this
     * tree has no ALLOW loop to serve it (9.450b). Refusing by NAME keeps that
     * from becoming "the index was off by one and we hid .text".
     */
    extern PVOID yghv_pa_driver_start(void);
    extern uint32_t yghv_pa_driver_size(void);
    extern int yghv_guard_add_va(const void *va, uint32_t len, const char *tag, int hide);

    ULONG idx = 0;
    UINT64 *out = (UINT64 *)buf;

    /*
     * 9.488: CHECK out_len BEFORE THE FIRST STORE - THIS HANDLER DID NOT.
     *
     * `out[3] = idx` below ran unconditionally. Under METHOD_BUFFERED the
     * system buffer is max(in_len, out_len) bytes, so a caller sending 16
     * bytes of INPUT and asking for 0 bytes of OUTPUT would have had four
     * qwords written past the end of the allocation - a kernel-heap overwrite
     * driven entirely by the caller. The client happens to send 32 bytes,
     * which is exactly why this never fired; "the current client is polite"
     * is not a property of the interface.
     *
     * YGHV_SECTION_HIDE_OUT_QWORDS is 4 (32 bytes) and every early return
     * below writes all four qwords, so one check here covers them all.
     */
    if (out_len < YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    if (in_len >= 16) {
        UINT64 *in = (UINT64 *)buf;
        idx = (ULONG)in[0];
    }

    out[3] = (UINT64)idx;

    {
        yghv_section_info_t si[YGHV_SECTIONS_MAX];
        uint32_t nsec = 0, pflags = 0, i;
        uint8_t *base = (uint8_t *)yghv_pa_driver_start();
        uint32_t size = yghv_pa_driver_size();
        int parsed = 0, hidden = 0, lastRc = 0;
        uint32_t iat_unplaced = 0;

        /*
         * 9.456: FILL FIRST, ZERO ONLY ON FAILURE.
         *
         * The first version called RtlZeroMemory(&si) AFTER a successful
         * report, wiping the very data it had just filled; the size loop then
         * saw zeroed sections and hid 0 pages while returning success.
         */
        if (base && size) {
            if (!yghv_sections_report(base, size, si, YGHV_SECTIONS_MAX,
                                      &nsec, &pflags, &iat_unplaced)) {
                RtlZeroMemory(&si, sizeof(si));
                nsec = 0;
            } else {
                parsed = 1;
            }
        }

        if (!parsed) {
            out[0] = 0; out[1] = 0; out[2] = 0x21;
            info = YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        /*
         * 9.474: AN IAT WE CANNOT LOCATE MEANS REFUSE EVERYTHING.
         *
         * If the report found the IAT directory but no section contains it,
         * `has_iat` is all zeros - and the per-section refusal below would
         * then allow hiding the page that holds it. That is exactly how 9.458
         * crashed (0x3B C0000005, rip = 0). "I do not know where my import
         * table is" must stop the hide, not pass through it.
         *
         * 9.477: 0x29, NOT 0x28. Both refusals reported 0x28, so a caller
         * could not tell "this section holds the IAT, pick another" from
         * "the IAT cannot be found at all, nothing is hideable". Those need
         * different reactions: the first is a normal retry with a different
         * index, the second means the whole feature is unavailable on this
         * image and no index will work.
         */
        if (iat_unplaced) {
            out[0] = 0; out[1] = 0; out[2] = 0x29;
            info = YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        if (idx >= nsec) {
            out[0] = 0; out[1] = 0; out[2] = 0x22;
            info = YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        if (si[idx].executable) {
            out[0] = 0; out[1] = 0; out[2] = 0x23;
            info = YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        /*
         * 9.458: REFUSE THE SECTION THAT HOLDS OUR OWN IMPORT ADDRESS TABLE.
         *
         * This refusal is the fix for a bugcheck that came from a CORRECT
         * instruction: hiding .rdata hid the IAT (it sits at RVA 0x28000, the
         * first page of .rdata), so the very next `call [IAT slot]` read 0 and
         * jumped to address 0 - 0x3B C0000005 with rip = 0 at
         * `call IoAcquireRemoveLockEx`.
         *
         * A page we CALL THROUGH cannot be hidden for the same reason a code
         * page cannot: once it is gone, the instruction following it has no
         * way to reach anything. The distinction the section report now draws
         * (executable vs has_iat) is exactly "cannot execute it" vs "cannot
         * call through it", and both are refusals.
         */
        if (si[idx].has_iat) {
            out[0] = 0; out[1] = 0; out[2] = 0x28;
            info = YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        /*
         * Page by page, inside the section's OWN size - not the page-rounded
         * one. Hiding a page past VirtualSize would take a frame that belongs
         * to whatever the loader put after this section.
         *
         * 9.475: THE STEP IS PAGE-ALIGNED, NOT `i += 0x1000`.
         *
         * The obvious loop walks the section with a fixed 0x1000 stride. It
         * is correct only while `si[idx].va` is itself 4K-aligned - every
         * section in THIS image happens to be (measured: all six), but that
         * is a property of the current linker, not of the format. If a
         * section ever started mid-page, `base + va + i` would advance in
         * 4K steps from an unaligned origin, so two iterations would land in
         * the same page (the second add_va finds the slot and silently
         * returns) and one page at the end would never be visited.
         *
         * This version starts each iteration at the page CONTAINING
         * (va + i) and advances to the next page boundary, so an unaligned
         * section step can neither skip a page nor visit one twice.
         */
        {
            uint32_t off = 0;

            while (off < si[idx].size) {
                uint32_t abs   = si[idx].va + off;      /* RVA of this page */
                uint32_t page  = abs & ~0xFFFu;         /* page-aligned RVA */
                uint32_t start = (abs > page) ? abs : page;  /* first byte we want */
                uint32_t left  = si[idx].size - off;
                uint32_t chunk = (left < (page + 0x1000 - start))
                                 ? left : (page + 0x1000 - start);

                /*
                 * yghv_guard_add_va records the object bytes AND arms the hide
                 * in one step, which is what makes this measurable afterwards:
                 * the guard list shows tag = the section name and hidden = 1,
                 * and `npt-view` can confirm guest=0 / host=1 on the same PA.
                 */
                lastRc = yghv_guard_add_va(base + start, chunk,
                                           si[idx].name, 1);
                if (lastRc < 0) {
                    break;
                }
                hidden += 1;

                /* Advance to the byte after this page's worth. */
                off += chunk;
            }
        }

        /*
         * 9.456: report WHY the count is what it is.
         *
         * "hid 0 page(s)" with ok=1 was reachable from three causes and the
         * first version reported them identically: the section size was zero,
         * the base pointer was null, or guard_add_va refused. A count without
         * its reason costs another rebuild+load cycle to interpret.
         */
        out[0] = 1;
        out[1] = (UINT64)hidden;
        out[2] = (UINT64)(lastRc < 0 ? (UINT64)(-lastRc == 1 ? 0x26 : 0x27)
                                   : (si[idx].size ? 0 : 0x25));
        info = YGHV_SECTION_HIDE_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_sections(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.455 (Tier 7.1): the driver's own PE sections, read-only.
     *
     * Answers only "what sections do I have and which are executable". No NPT
     * writes, no allocation, no locks - so calling it cannot damage the state
     * it describes. The hide that consumes this answer comes later; this is
     * the observation that has to be right first (9.450's discipline).
     */
    extern PVOID yghv_pa_driver_start(void);
    extern uint32_t yghv_pa_driver_size(void);

    uint8_t *base = (uint8_t *)yghv_pa_driver_start();
    uint32_t size = yghv_pa_driver_size();
    yghv_section_info_t si[YGHV_SECTIONS_MAX];
    uint32_t nsec = 0, pflags = 0, i;
    uint32_t iat_unplaced = 0;
    int parsed = 0;

    if (base && size) {
        parsed = yghv_sections_report(base, size, si, YGHV_SECTIONS_MAX,
                                      &nsec, &pflags, &iat_unplaced);
    }

    /*
     * Header goes out even when nothing parsed or the buffer is too small for
     * every entry: the caller learns `parsed` and `count` and can size its
     * next request. A truncated reply that says it is truncated beats silence.
     */
    if (out_len < YGHV_SECTIONS_HDR_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;

        out[0] = (UINT64)(parsed ? 1 : 0);
        out[1] = (UINT64)pflags;
        out[2] = (UINT64)nsec;
        out[3] = (UINT64)size;
        /*
         * 9.474: out[4] used to be a hardcoded zero, so the caller had no way
         * to learn that the IAT could not be placed in any section - and that
         * is precisely the state in which `section-hide` refuses everything
         * (0x28). Reporting it here means the refusal has a visible cause
         * instead of looking like a switch that never fires.
         */
        out[4] = (UINT64)iat_unplaced;

        if (parsed) {
            for (i = 0; i < nsec; i++) {
                UINT64 *e = &out[YGHV_SECTIONS_HDR_QWORDS +
                                 i * YGHV_SECTIONS_PER_ENTRY];
                const char *nm = si[i].name;

                if (YGHV_SECTIONS_HDR_QWORDS + (i + 1) * YGHV_SECTIONS_PER_ENTRY >
                    out_len / sizeof(UINT64)) {
                    break;
                }

                e[0] = ((UINT64)(uint8_t)nm[0]) |
                       ((UINT64)(uint8_t)nm[1] << 8) |
                       ((UINT64)(uint8_t)nm[2] << 16) |
                       ((UINT64)(uint8_t)nm[3] << 24) |
                       ((UINT64)(uint8_t)nm[4] << 32) |
                       ((UINT64)(uint8_t)nm[5] << 40) |
                       ((UINT64)(uint8_t)nm[6] << 48) |
                       ((UINT64)(uint8_t)nm[7] << 56);
                e[1] = ((UINT64)(uint8_t)nm[8]) |
                       ((UINT64)(uint8_t)nm[9] << 8) |
                       ((UINT64)(uint8_t)nm[10] << 16) |
                       ((UINT64)(uint8_t)nm[11] << 24);
                e[2] = (UINT64)si[i].va;
                e[3] = (UINT64)si[i].size;
                e[4] = (UINT64)si[i].executable;
                e[5] = (UINT64)si[i].writable;
                e[6] = (UINT64)si[i].has_iat;
            }
        }

        info = (ULONG)(YGHV_SECTIONS_HDR_QWORDS * sizeof(UINT64) +
                       (SIZE_T)nsec * YGHV_SECTIONS_PER_ENTRY * sizeof(UINT64));
        if (info > out_len) {
            info = out_len;
        }
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_pa_to_section(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.508 (Tier 7.1): the join between "which section" and "which page".
     *
     * WHY THIS EXISTS AT ALL: 9.455 built the section report so the .data hide
     * could tell data from code. That report speaks RVA. The NPT speaks PA. The
     * translation needs the image's load address, which only the kernel has - so
     * the hide would have been guessing, and guessing which page is data is the
     * exact way 9.458 crashed (hid its own IAT, rip=0 from `call [IAT slot]`).
     *
     * READ ONLY. No NPT write, no allocation, no lock - so it may be called on a
     * page that is mid-hide without changing the answer it is asked for.
     */
    extern PVOID yghv_pa_driver_start(void);
    extern uint32_t yghv_pa_driver_size(void);
    extern PHYSICAL_ADDRESS MmGetPhysicalAddress(void *BaseAddress);

    uint8_t *base = (uint8_t *)yghv_pa_driver_start();
    uint32_t size = yghv_pa_driver_size();
    yghv_section_info_t si[YGHV_SECTIONS_MAX];
    uint32_t nsec = 0, pflags = 0, iat_unplaced = 0, i;
    int parsed = 0;
    uint64_t base_pa = 0, want_pa = 0;
    uint32_t found = (uint32_t)YGHV_PA2SEC_NONE;

    if (out_len < YGHV_PA2SEC_HDR_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in_len < sizeof(ULONG_PTR)) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }

    want_pa = (uint64_t)(*(ULONG_PTR *)buf) & ~(uint64_t)0xFFFULL;

    if (base && size) {
        parsed = yghv_sections_report(base, size, si, YGHV_SECTIONS_MAX,
                                      &nsec, &pflags, &iat_unplaced);
        if (parsed) {
            base_pa = (uint64_t)MmGetPhysicalAddress((void *)base).QuadPart;
            /*
             * The match is done on the arithmetic span, and the FIRST matching
             * section wins. Sections do not overlap in RVA space, so "first" is
             * "the only" for a well-formed image; a corrupt one gets an answer
             * rather than a walk past the table.
             */
            for (i = 0; i < nsec; i++) {
                uint64_t lo = base_pa + (uint64_t)si[i].va;
                uint64_t hi = lo + (uint64_t)si[i].size;
                if (si[i].size && want_pa >= lo && want_pa < hi) {
                    found = i;
                    break;
                }
            }
        }
    }

    {
        UINT64 *out = (UINT64 *)buf;
        out[0] = (UINT64)(parsed ? 1 : 0);
        out[1] = (UINT64)pflags;
        out[2] = (UINT64)nsec;
        out[3] = (UINT64)base_pa;
        out[4] = (UINT64)(parsed ? (base_pa + (uint64_t)size) : 0);
        out[5] = (UINT64)found;

        if (parsed) {
            for (i = 0; i < nsec; i++) {
                UINT64 *e = &out[YGHV_PA2SEC_HDR_QWORDS +
                                 i * YGHV_PA2SEC_PER_ENTRY];
                uint64_t lo;
                uint64_t flags;

                if (YGHV_PA2SEC_HDR_QWORDS + (i + 1) * YGHV_PA2SEC_PER_ENTRY >
                    out_len / sizeof(UINT64)) {
                    break;
                }

                lo = base_pa + (uint64_t)si[i].va;
                flags = ((uint64_t)si[i].executable << 0) |
                        ((uint64_t)si[i].writable   << 1) |
                        ((uint64_t)si[i].has_iat    << 2);

                e[0] = (UINT64)lo;
                e[1] = (UINT64)(lo + (uint64_t)si[i].size);
                e[2] = (UINT64)si[i].va;
                e[3] = (UINT64)si[i].size;
                e[4] = flags;
            }
        }

        info = (ULONG)(YGHV_PA2SEC_HDR_QWORDS * sizeof(UINT64) +
                       (SIZE_T)nsec * YGHV_PA2SEC_PER_ENTRY * sizeof(UINT64));
        if (info > out_len) {
            info = out_len;
        }
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_npt_raw_scan(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.511 (Tier 7.1): the 9.510 observer, batched over a page range.
     *
     * 54 x snapshot + 1 x flush + 54 x read was ~1.5 hours of round trips.
     * A measurement that costs 109 round trips does not get run - so it is
     * one call now.
     *
     * op 0 reads; op 1 clears A|D and reports the entry as it was BEFORE the
     * clear (that is the value that answers "was it read"). Nothing else is
     * writable: a batch that could clear PRESENT would hide 512 pages in one
     * call with no per-page confirmation, which is what 9.456 refused.
     *
     * The clamp is REPORTED (out[0] vs out[1]). A reply that silently covered
     * 40 of 54 pages would be read as "the other 14 were unreachable".
     */
    extern npt_mgr_t g_npt;
    extern int npt_get_entry(npt_mgr_t *m, uint64_t g, uint64_t *out);
    extern int npt_write_entry(npt_mgr_t *m, uint64_t g, uint64_t v);

    if (in_len < 2 * sizeof(ULONG_PTR) + sizeof(UINT64)) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    if (out_len < YGHV_NPT_SCAN_HDR_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    {
        UINT64 *in = (UINT64 *)buf;
        UINT64 start = in[0] & ~(UINT64)0xFFFULL;
        UINT64 want = in[1];
        UINT64 op = in[2];
        UINT64 cap = (out_len / sizeof(UINT64)) - YGHV_NPT_SCAN_HDR_QWORDS;
        UINT64 n = 0, i;
        UINT64 *out = (UINT64 *)buf;

        if (op != 0 && op != 1) {
            out[0] = 0;
            out[1] = want;
            info = YGHV_NPT_SCAN_HDR_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        for (i = 0; i < want && n < cap; i++) {
            UINT64 pa = start + (i << 12);
            UINT64 entry = 0;

            if (!NT_SUCCESS(npt_get_entry(&g_npt, pa, &entry))) {
                /*
                 * Not reachable: record 0 for this page and MOVE ON. Skipping
                 * and shortening the reply would shift every later page's index,
                 * so the caller could not tell which page a value belonged to.
                 */
                out[YGHV_NPT_SCAN_HDR_QWORDS + n] = 0;
            } else if (op == 1) {
                out[YGHV_NPT_SCAN_HDR_QWORDS + n] = entry;   /* BEFORE the clear */
                (void)npt_write_entry(&g_npt, pa,
                                      entry & ~(UINT64)YGHV_NPT_AD_MASK);
            } else {
                out[YGHV_NPT_SCAN_HDR_QWORDS + n] = entry;
            }
            n++;
        }

        out[0] = n;
        out[1] = want;
        info = (ULONG)((YGHV_NPT_SCAN_HDR_QWORDS + n) * sizeof(UINT64));
        status = STATUS_SUCCESS;
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_npt_raw(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.510 (Tier 7.1): the raw entry, and optionally clearing A/D.
     *
     * WHY: a DECOY-hidden page stays PRESENT, so a guest read does not raise
     * #NPF and every counter in this tree stays at zero whether it was read
     * or not. 9.509 was left able to judge a 54-page hide only by "it ran
     * a day without a BSOD", which is luck. The hardware already records
     * exactly the missing fact: the NPT entry's A bit (bit 5) is set BY THE
     * CPU when it walks that entry (npt.h carries accessed/dirty as
     * bitfields). So the observation existed all along; what was missing
     * was a way to READ it - and to CLEAR it, so that "accessed since T"
     * is answerable rather than "accessed ever".
     *
     * THE CLEAR IS DELIBERATELY NARROW. Only A and D may be cleared; anything
     * else is refused and echoed back. Those two bits are history; present /
     * writable / NX are availability, and a command that could touch the
     * second by accident is how a diagnostic becomes an outage.
     *
     * npt_write_entry() writes the raw leaf and REFUSES large pages, so A/D
     * on an unsplit 2MB entry is not silently applied to one 4K page - it
     * reports "not reachable" instead.
     */
    extern npt_mgr_t g_npt;
    extern int npt_get_entry(npt_mgr_t *m, uint64_t g, uint64_t *out);
    extern int npt_write_entry(npt_mgr_t *m, uint64_t g, uint64_t v);

    if (out_len < YGHV_NPT_RAW_OUT_QWORDS * sizeof(UINT64)) {
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }
    if (in_len < sizeof(ULONG_PTR)) {
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }

    {
        UINT64 *out = (UINT64 *)buf;
        UINT64 pa = (UINT64)(*(ULONG_PTR *)buf) & ~(UINT64)0xFFFULL;
        UINT64 clr = 0;
        UINT64 before = 0, after = 0;
        int st;

        if (in_len >= sizeof(ULONG_PTR) + sizeof(UINT64)) {
            clr = *(UINT64 *)((UCHAR *)buf + sizeof(ULONG_PTR));
        }

        out[0] = 0; out[1] = 0; out[2] = 0; out[3] = 0;

        /*
         * 9.580: the flush flag is stripped BEFORE the A/D validation, so it
         * can never be mistaken for a bit being cleared on the entry. It is a
         * separate action that happens after the read/clear below, which keeps
         * the "read A, clear A, flush, then look again" sequence in one call.
         */
        {
            UINT64 wantFlush = clr & (UINT64)YGHV_NPT_FLUSH_TLB;
            clr &= ~(UINT64)YGHV_NPT_FLUSH_TLB;

        if (clr & ~(UINT64)YGHV_NPT_AD_MASK) {
            out[1] = clr;      /* echo the refused mask */
            info = YGHV_NPT_RAW_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        st = npt_get_entry(&g_npt, pa, &before);
        if (st != STATUS_SUCCESS) {
            info = YGHV_NPT_RAW_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        after = before;
        if (clr) {
            UINT64 want = before & ~(clr & (UINT64)YGHV_NPT_AD_MASK);
            if (NT_SUCCESS(npt_write_entry(&g_npt, pa, want))) {
                (void)npt_get_entry(&g_npt, pa, &after);
                out[3] |= (clr & (UINT64)YGHV_NPT_AD_MASK);
            } else {
                after = before;   /* write refused (large page / no leaf) */
            }
        }

        out[0] = 1;
        out[1] = before;
        out[2] = after;
        info = YGHV_NPT_RAW_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;

        /*
         * The flush runs LAST, after `after` has been read, so the value
         * reported as `after` is the entry as it stood before the flush - not
         * after. Reporting it the other way round would make the caller unable
         * to tell "the clear did not stick" from "the flush re-set A".
         */
        /*
         * 9.580: THE FLUSH RESULT GOES IN BITS 32..47, NOT IN out[3] ITSELF.
         *
         * First version wrote `out[3] = flushed`, which OVERWROTE the A/D mask
         * set three lines above - so a combined "af" call reported
         * `cleared mask = 0` and the client printed "clear NOT applied" while
         * the entry had in fact been cleared. Two different results in one
         * word, each clobbering the other.
         *
         * The packing is now explicit and documented on both sides:
         *   out[3] bits  0..7  = which A/D bits were cleared
         *   out[3] bit  63     = a flush was requested and performed
         *   out[3] bits 32..47 = how many cores were flushed
         */
        if (wantFlush) {
            extern LONG yghv_hv_flush_npt_tlb(VOID);
            LONG flushed = yghv_hv_flush_npt_tlb();
            out[3] |= (UINT64)YGHV_NPT_FLUSH_TLB;
            out[3] |= ((UINT64)(ULONG)flushed & 0xFFFFULL) << 32;
        }
        }
    }
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_npt_view(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.450 (Tier 7.1): what would a GUEST see at this physical page.
     *
     * The NPT is an identity map, so PA == GPA and one lookup answers it. Read
     * only: this never writes an entry, which is why it is safe to call on a
     * page that is mid-hide.
     */
    if (in_len >= sizeof(ULONG_PTR) &&
        out_len >= YGHV_NPT_VIEW_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        UINT64 pa = (UINT64)(*(ULONG_PTR *)buf);
        UINT64 entry = 0;
        int st;

        extern npt_mgr_t g_npt;
        extern int npt_get_entry(npt_mgr_t *m, uint64_t g, uint64_t *out);

        st = npt_get_entry(&g_npt, pa, &entry);

        if (st != STATUS_SUCCESS) {
            out[0] = 0;
            out[1] = 0;
            out[2] = 0;
            out[3] = 0;
            out[4] = 0;
            out[5] = 0x11;   /* not identity mapped (no entry reachable) */
            info = YGHV_NPT_VIEW_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        /*
         * NPT entry bit layout (AMD NPT, same low 12 bits as a long-mode
         * PTE): bit0 present, bit1 write, bit2 user, bit63 NX. The NPT uses
         * "read" as the present bit itself - an entry with present=0 is
         * simply not readable, which is how exclusion works here
         * (npt_set_page_perm(g, 0) is what npt_exclude_pa calls).
         */
        {
            UINT64 present = entry & 1ULL;
            UINT64 writable = (entry >> 1) & 1ULL;
            UINT64 nx = (entry >> 63) & 1ULL;
            UINT64 frame = entry & 0x000FFFFFFFFFF000ULL;
            UINT64 ps = (entry >> 7) & 1ULL;    /* large page */

            out[0] = present;
            out[1] = (present ? 1ULL : 0ULL) | (writable ? 2ULL : 0ULL) |
                     ((present && !nx) ? 4ULL : 0ULL);
            out[2] = frame;
            out[3] = ps;

            /*
             * 9.459: A PAGE CAN BE HIDDEN WITH present STILL SET, AND MY
             * VERDICT MISSED IT.
             *
             * Measured on the first successful section hide: `.pdata` was
             * hidden (sys-guard why reported hidden=1 hide_mode=1), yet
             * npt-view called it "VISIBLE to the guest" because it only
             * recognised present=0 as hiding. hide_mode 1 is YGHV_HIDE_DECOY,
             * which keeps the entry PRESENT and points it at a zeroed frame -
             * so the guest's map stays continuous and every read returns zeros
             * instead of our data.
             *
             * The second measurement is what named it: for an identity-mapped
             * page, out[2] (frame) must equal the pa that was asked for. It did
             * not (0x421036000 resolved to 0x42A3C0000), and that mismatch IS
             * the decoy. So the honest guest test is not "is it present" but
             * "does it still resolve to the frame it is supposed to":
             *
             *   present=0                      -> hidden by UNMAP
             *   present=1 and frame != pa      -> hidden by DECOY
             *   present=1 and frame == the 2MB base of pa -> large page, not yet split
             *   present=1 and frame == pa      -> genuinely visible
             */
            out[6] = ((present && !ps && frame != (pa & ~(UINT64)0xFFF)) ? 1ULL : 0ULL);

            /*
             * 9.450: HOST VISIBILITY IS NOT THE NPT ENTRY - and getting this
             * wrong produced a false "LOCKED OUT" on the first run.
             *
             * The NPT is the GUEST's translation. Our own accesses go
             * through the HOST page tables (our CR3), which the NPT never
             * touches. So a hidden page is guest-present=0 while remaining
             * perfectly readable BY US through the RIP-whitelist ALLOW loop
             * - and the first version reported host=0 for those pages,
             * i.e. it declared a healthy hide to be the 9.343 lockout.
             *
             * The honest test is whether the frame can still be read from
             * here: try it and say what happened. Reads at DISPATCH are
             * fine through yghv_pa_read (MmCopyMemory).
             */
            {
                uint8_t probe = 0;
                extern int yghv_pa_read(uint64_t pa, void *dst, SIZE_T len);

                out[4] = (UINT64)yghv_pa_read(frame ? frame : pa, &probe, 1);
            }
            out[5] = 0;
        }
        info = YGHV_NPT_VIEW_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_npt_remap(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Tier 4 prerequisite: rewrite one NPT entry to a different frame.
     *
     * Safe by construction: an NPT entry is hardware metadata owned by
     * this driver (the tables come from npt_alloc_table), not a guest
     * PTE — so this does NOT touch the PFN reference counts that 9.307
     * corrupted. The open question is only whether the CPU observes the
     * change, which is the TLB problem 9.297/9.298 measured for
     * permission flips. */
    if (in_len >= sizeof(yghv_ioctl_npt_remap_t) &&
        out_len >= 3 * sizeof(UINT64)) {
        yghv_ioctl_npt_remap_t *req = (yghv_ioctl_npt_remap_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG_PTR gpa = req->gpa;
        ULONG_PTR spa = req->spa;
        ULONG mode = req->mode;
        uint64_t prev = 0;
        int ok;

        ok = yghv_protect_npt_remap((uint64_t)gpa, (uint64_t)spa,
                                    (mode == 1) ? 1 : 0, &prev);
        out[0] = (UINT64)(ok ? 1 : 0);
        out[1] = prev;
        out[2] = (UINT64)spa;
        info = 3 * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_island(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 6 (2026-10-11): island-context access via the direct map.
     *   in_len == 0                        -> 8 qwords of diagnostics
     *   in_len >= 32 {va_a,pa_a,va_b,pa_b} -> discover + validate base
     *   in_len >= 16 {pa,len}              -> island read probe */
    if (in_len == 0 && out_len >= YGHV_ISLAND_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_island_stats_t is;
        yghv_island_stats_get(&is);
        out[0] = (UINT64)(yghv_island_ready() ? 1 : 0);
        out[1] = is.base;
        out[2] = is.reads;
        out[3] = is.writes;
        out[4] = is.refusals;
        out[5] = is.probes;
        out[6] = 0;
        out[7] = 0;
        info = YGHV_ISLAND_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= 4 * sizeof(UINT64)) {
        UINT64 *in = (UINT64 *)buf;
        int ok = yghv_island_init(in[0], in[1], in[2], in[3]);
        info = 0;
        status = ok ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
    r->info = info;
    return status;
    }
    if (in_len >= 2 * sizeof(UINT64) && out_len >= 32) {
        UINT64 *in = (UINT64 *)buf;
        UINT64 pa = in[0];
        UINT64 len = in[1];
        UINT64 *out = (UINT64 *)buf;
        UCHAR tmp[32];
        SIZE_T n = (SIZE_T)(len > sizeof(tmp) ? sizeof(tmp) : len);
        int ok;
        if (n == 0)
            n = 8;
        /*
         * 9.783: THE PAYLOAD IS CAPPED BY THE CALLER'S BUFFER, NOT BY tmp.
         *
         * The enclosing test requires out_len >= 32, but the copy below lands
         * at buf+16 and can carry up to sizeof(tmp) = 32 bytes, i.e. it reaches
         * offset 47 -- 16 bytes past a 32-byte buffer. With METHOD_BUFFERED the
         * system buffer is max(in_len, out_len) = 32 for an in_len=16 request
         * whose in[1] asks for 32 bytes.
         *
         * Clamping to out_len - 16 keeps the wire format (ok at 0, count at 8,
         * payload at 16) and simply returns fewer bytes when the buffer is
         * small. `info` is computed from the same n, so user mode is told the
         * truth about how much arrived.
         */
        if (out_len > 16 && n > (SIZE_T)(out_len - 16))
            n = (SIZE_T)(out_len - 16);
        else if (out_len <= 16)
            n = 0;
        ok = (n != 0) && yghv_island_read(pa, tmp, n);
        out[0] = (UINT64)(ok ? 1 : 0);
        out[1] = (UINT64)n;
        if (ok)
            RtlCopyMemory((UCHAR *)buf + 16, tmp, n);
        info = (ULONG)(16 + (ok ? n : 0));
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_mem_scan_rev(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 4b (2026-10-11): reverse scan — every VA mapping a frame. */
    if (in_len >= sizeof(yghv_ioctl_scan_rev_t) &&
        out_len >= YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64)) {
        yghv_ioctl_scan_rev_t *req = (yghv_ioctl_scan_rev_t *)buf;
        UINT64 *out = (UINT64 *)buf;
        ULONG  req_pid = req->pid;
        ULONG  req_max = req->max_results;
        ULONG_PTR req_pa = req->target_pa;
        ULONG_PTR req_s = req->range_start;
        ULONG_PTR req_e = req->range_end;
        PEPROCESS proc = NULL;
        NTSTATUS lst;
        uint32_t max_va, found;
        uint64_t *hits;
        uint64_t visited = 0;

        max_va = (ULONG)((out_len - YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64)) /
                         sizeof(UINT64));
        if (req_max && req_max < max_va)
            max_va = req_max;
        if (max_va == 0) {
            status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
        }

        lst = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)req_pid, &proc);
        if (!NT_SUCCESS(lst) || !proc) {
            out[0] = 0; out[1] = 0; out[2] = 0;
            info = YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }

        hits = (uint64_t *)ExAllocatePoolWithTag(
            NonPagedPoolNx, (SIZE_T)max_va * sizeof(uint64_t), 'TSRV');
        if (hits) {
            found = yghv_mem_scan_reverse(proc, (uint64_t)req_pa,
                                          (uint64_t)req_s, (uint64_t)req_e,
                                          hits, max_va, &visited);
            out[0] = 1;
            out[1] = (UINT64)found;
            out[2] = visited;
            if (found)
                RtlCopyMemory(out + YGHV_SCAN_REV_OUT_HDR_QWORDS, hits,
                              (SIZE_T)found * sizeof(uint64_t));
            info = (ULONG)(YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64) +
                           (SIZE_T)found * sizeof(uint64_t));
            ExFreePoolWithTag(hits, 'TSRV');
        } else {
            out[0] = 0; out[1] = 0; out[2] = 0;
            info = YGHV_SCAN_REV_OUT_HDR_QWORDS * sizeof(UINT64);
        }
        ObDereferenceObject(proc);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_mem_coop(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /* Phase 7 (2026-10-11): guard cooperation diagnostics.
     *   in_len == 0            -> read 5 qwords
     *   in_len >= 4 {ULONG op} -> 2 = reset stats */
    if (in_len == 0 && out_len >= YGHV_COOP_OUT_QWORDS * sizeof(UINT64)) {
        UINT64 *out = (UINT64 *)buf;
        yghv_coop_stats_t cs;
        yghv_coop_stats_get(&cs);
        out[0] = cs.notifies;
        out[1] = cs.guarded_hits;
        out[2] = cs.unguarded;
        out[3] = cs.rollbacks_avoided;
        out[4] = 0;
        info = YGHV_COOP_OUT_QWORDS * sizeof(UINT64);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }
    if (in_len >= sizeof(ULONG)) {
        ULONG op = *(ULONG *)buf;
        if (op == 2) {
            yghv_coop_stats_reset();
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
    }
    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_auth(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    ULONG in_len = r->in_len, out_len = r->out_len;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;
    PIRP irp = r->irp;
    ULONG code = r->code;   /* pairs like mem read/write decide on it */
    (void)buf; (void)in_len; (void)out_len; (void)irp;
    /*
     * 9.371 (Tier 9.2): the control channel's own front door.
     *
     * NOTE ON ORDERING, because it is a security decision and not a
     * convenience: this handler is reached only after
     * yghv_control_ioctl_authorized() has already checked owner process,
     * owner CR3 and SeDebugPrivilege. So authentication is a SECOND gate, not
     * a replacement - an ACL and a key fail differently (a handle can be
     * duplicated; a key cannot be guessed), and the feature is worth having
     * only because both are in the path.
     */
    UINT64 *out = (UINT64 *)buf;
    ULONG op = 0;

    if (in_len >= 32)
        op = (ULONG)((UINT64 *)buf)[0];

    if (op == 0) {
        if (out_len >= YGHV_AUTH_OUT_QWORDS * sizeof(UINT64)) {
            yghv_auth_stats_t as;
            yghv_auth_stats_get(&as);
            out[0] = as.mode;
            out[1] = as.key_len;
            out[2] = as.accepted;
            out[3] = as.rejected;
            out[4] = as.would_reject;
            out[5] = as.bad_seq;
            out[6] = as.no_tag;
            out[7] = as.last_seq;
            out[8] = as.selftest;
            out[9] = 0;
            info = YGHV_AUTH_OUT_QWORDS * sizeof(UINT64);
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        status = STATUS_BUFFER_TOO_SMALL;
    r->info = info;
    return status;
    }

    if (op == 1 && in_len >= 32) {
        UINT64 klen = ((UINT64 *)buf)[1];
        const uint8_t *kbytes = (const uint8_t *)&((UINT64 *)buf)[4];
        int ok = 0;
        if (klen <= YGHV_AUTH_KEY_MAX && in_len >= 32 + (ULONG)klen)
            ok = yghv_auth_set_key(klen ? kbytes : NULL, (uint32_t)klen);
        out[0] = (UINT64)(ok ? 1 : 0);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }

    if (op == 2 && in_len >= 32) {
        UINT64 m = ((UINT64 *)buf)[1];
        out[0] = (UINT64)(yghv_auth_set_mode((uint32_t)m) ? 1 : 0);
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }

    if (op == 3) {
        yghv_auth_reset_stats();
        out[0] = 1;
        info = 8;
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }

    if (op == 4 && in_len >= 32) {
        /*
         * Sign a command on the caller's behalf.
         *
         * WHY THE DRIVER SIGNS AT ALL: the signed layout is (seq, code, len,
         * args) in a fixed byte order. If the client re-derived that layout,
         * a mismatch would surface as "bad tag" - the same error a wrong key
         * produces - and the real cause would be invisible. Signing here
         * means there is one layout, in one file, and the client cannot drift
         * from it.
         *
         * `code` comes from the request, not from the IOCTL being executed:
         * the client is asking "what tag WOULD authenticate command N", which
         * is normally a different command than this one.
         */
        UINT64 seq = ((UINT64 *)buf)[1];
        UINT64 alen_raw = ((UINT64 *)buf)[2];
        UINT64 code_arg = ((UINT64 *)buf)[3];
        const uint8_t *args = (const uint8_t *)&((UINT64 *)buf)[4];
        uint8_t tag[YGHV_AUTH_TAG];
        uint32_t alen;
        (void)tag;
        /*
         * 9.783: THE REPLY IS 8 + 32 BYTES, AND NOTHING CHECKED FOR AS MUCH.
         *
         * op 4 signs a command and copies the tag into out[1..4] (YGHV_AUTH_TAG
         * = 32, so offsets 8..39). This branch was reached on in_len>=32 alone;
         * with METHOD_BUFFERED the system buffer is max(in_len, out_len), so
         * in_len=32 with cbOutBuffer=0 gave it 32 bytes and the copy wrote 8
         * bytes past the end -- the classic off-by-header pool overflow.
         */
        if (out_len < 8 + YGHV_AUTH_TAG) {
            out[0] = 0;
            info = 8;
            status = STATUS_BUFFER_TOO_SMALL;
            r->info = info;
            return status;
        }
        if (alen_raw > 0xFFFF) {
            out[0] = 0;
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        alen = (uint32_t)alen_raw;
        if (alen && in_len < 32 + alen) {
            out[0] = 0;
            info = 8;
            status = STATUS_SUCCESS;
    r->info = info;
    return status;
        }
        yghv_auth_sign(seq, (uint32_t)code_arg, alen ? args : NULL, alen, tag);
        out[0] = 1;
        RtlCopyMemory(&out[1], tag, YGHV_AUTH_TAG);
        info = (ULONG)(8 + YGHV_AUTH_TAG);
        status = STATUS_SUCCESS;
    r->info = info;
    return status;
    }

    status = STATUS_INVALID_PARAMETER;
    r->info = info;
    return status;
}

static NTSTATUS yghv_ctl_op_proc(yghv_ctl_req_t *r) {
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

static NTSTATUS yghv_ctl_op_inject(yghv_ctl_req_t *r) {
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


/*
 * 9.765: ETW suppression, page hiding, and thread-targeted execution.
 *
 * All three follow the same shape the rest of this file uses: one copy of the
 * request out of the shared buffer, one call into the feature, and an explicit
 * reply length. The length matters -- 9.608 recorded what happens when a
 * handler fills a buffer and then reports the header size: the client gets the
 * header and nothing else.
 */

/* ---- ETW ---------------------------------------------------------- */
static NTSTATUS yghv_ctl_op_etw(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    yghv_ioctl_3req_t in;
    UINT64 *o = (UINT64 *)buf;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;
    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&in, buf, sizeof(in));

    switch (in.op) {
    case YGHV_ETW_OP_QUERY: {
        uint64_t flags = 0;
        int reason = yghv_etw_query(&flags);
        extern uint64_t yghv_etw_last_status(void);
        o[0] = flags;
        o[1] = (UINT64)reason;
        /* 9.765: the raw NTSTATUS, so a refusal names itself instead of costing a
         * structural review of the buffer. See the note in yghv_etw.h. */
        o[2] = yghv_etw_last_status();
        info = 3 * sizeof(UINT64);
        break;
    }
    case YGHV_ETW_OP_CLEAR:
    case YGHV_ETW_OP_RESTORE: {
        yghv_etw_state_t st;
        int reason = yghv_etw_apply(in.op == YGHV_ETW_OP_CLEAR ? 0 : 1, &st);
        o[0] = st.flags_before;
        o[1] = st.flags_after;
        o[2] = st.changed;
        o[3] = (UINT64)reason;
        o[4] = st.queries;
        o[5] = st.updates;
        o[6] = st.restores;
        o[7] = st.entry_va;
        info = 8 * sizeof(UINT64);
        /*
         * 9.765: A FEATURE-LEVEL REFUSAL IS NOT AN IOCTL FAILURE.
         *
         * The first version set STATUS_UNSUCCESSFUL here whenever the feature
         * refused, and the client never saw the numbers: core.ps1 throws on a
         * failed DeviceIoControl, so the reason code this op exists to report
         * was replaced by "DeviceIoControl failed, Win32 error 0x1F" before any
         * of it was printed.
         *
         * The two facts are different and must stay different:
         *   - the CALL worked (we reached the driver, it answered)
         *   - the OPERATION was refused (and out[3] says why)
         * out[3] carries the reason; the status says the transport worked.
         */
        break;
    }
    case YGHV_ETW_OP_STATS: {
        uint64_t u = 0, q = 0, rs = 0, last = 0;
        yghv_etw_stats(&u, &q, &rs, &last);
        o[0] = u; o[1] = q; o[2] = rs; o[3] = last;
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

/* ---- HIDEPAGE ----------------------------------------------------- */
static NTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    yghv_ioctl_hidereq_t in;
    UINT64 *o = (UINT64 *)buf;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;
    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&in, buf, sizeof(in));

    switch (in.op) {
    case YGHV_HIDE_OP_HIDE: {
        uint64_t why = 0;
        int ok = yghv_hide_page((uint64_t)in.gpa, (uint64_t)in.va,
                                (uint64_t)in.pid, (uint64_t)in.decoy, &why);
        o[0] = (UINT64)ok;
        o[1] = why;
        o[2] = yghv_hide_count();
        o[3] = yghv_hide_zero_page();
        /* 9.765: the GRADE, so "refused for exec risk" says which signal fired. */
        o[4] = yghv_hide_last_risk();
        {
            extern uint64_t yghv_xpage_last_stage(void);
            o[5] = yghv_xpage_last_stage();
        }
        info = 6 * sizeof(UINT64);
        /* 9.765: o[0] is the verdict, o[1] the reason -- see the ETW arm above
         * for why the transport status must not carry the feature's answer. */
        break;
    }
    case YGHV_HIDE_OP_UNHIDE: {
        uint64_t why = 0;
        int ok = yghv_unhide_page((uint64_t)in.gpa, &why);
        o[0] = (UINT64)ok;
        o[1] = why;
        o[2] = yghv_hide_count();
        info = 3 * sizeof(UINT64);
        break;
    }
    case YGHV_HIDE_OP_STATS: {
        uint64_t ins = 0, res = 0, fail = 0, live = 0;
        yghv_hide_stats(&ins, &res, &fail, &live);
        o[0] = ins; o[1] = res; o[2] = fail; o[3] = live;
        info = 4 * sizeof(UINT64);
        break;
    }
    case YGHV_HIDE_OP_COUNT:
        o[0] = yghv_hide_count();
        info = sizeof(UINT64);
        break;
    default:
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    r->info = info;
    return status;
}

/* ---- APC ---------------------------------------------------------- */
static NTSTATUS yghv_ctl_op_apc(yghv_ctl_req_t *r) {
    void *buf = r->buf;
    yghv_ioctl_3req_t in;
    UINT64 *o = (UINT64 *)buf;
    ULONG info = 0;
    NTSTATUS status = STATUS_SUCCESS;

    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;
    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;

    RtlCopyMemory(&in, buf, sizeof(in));

    switch (in.op) {
    case YGHV_APC_OP_RUN: {
        yghv_apc_state_t st;
        int reason = yghv_apc_run((uint64_t)in.a, (uint64_t)in.b, &st);
        o[0] = (UINT64)reason;
        o[1] = st.tid_chosen;
        o[2] = st.rip_after;
        o[3] = st.threads_seen;
        o[4] = st.gui_threads;
        o[5] = st.frozen_skipped;
        o[6] = 0;
        o[7] = 0;
        info = 8 * sizeof(UINT64);
        /* 9.765: o[0] is the verdict and the reason codes are the point of this
         * op -- refusing the transport would hide them. */
        break;
    }
    case YGHV_APC_OP_STATS: {
        uint64_t att = 0, ok = 0, nog = 0, ff = 0;
        yghv_apc_stats(&att, &ok, &nog, &ff);
        o[0] = att; o[1] = ok; o[2] = nog; o[3] = ff;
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

static NTSTATUS yghv_ctl_op_pt(yghv_ctl_req_t *r) {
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


static NTSTATUS yghv_control_dispatch_ioctl(PDEVICE_OBJECT dev, PIRP irp) {
    IO_STACK_LOCATION *stack;
    ULONG code, in_len, out_len;
    PVOID buf;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG info = 0;
    yghv_ctl_req_t req;   /* 9.700: what the handlers below receive */

    /*
     * 9.457: take a reference BEFORE touching anything, and refuse once removal
     * has begun. Between those two, the device object cannot be deleted while
     * this routine is inside it.
     */
    if (!yghv_ctl_acquire(dev)) {
        return yghv_control_complete(irp, STATUS_DELETE_PENDING, 0);
    }

    stack = IoGetCurrentIrpStackLocation(irp);
    if (!yghv_control_ioctl_authorized(irp)) {
        LOG_ERROR("control device: unauthorized caller rejected");
        yghv_ctl_release(dev);
        return yghv_control_complete(irp, STATUS_ACCESS_DENIED, 0);
    }
    /*
     * 9.678: THE ONE PLACE THE POOL CAN BE REFILLED.
     *
     * An IOCTL arrives at PASSIVE_LEVEL, which is the only context in this
     * driver where MmAllocateContiguousMemory may block. Every other caller of
     * the NPT splitter is either load time or the VMEXIT island, so this entry
     * is the whole refill surface. It returns immediately above the low-water
     * mark, so the cost on an ordinary request is one interlocked read.
     */
    npt_reserve_topup();

    code = stack->Parameters.DeviceIoControl.IoControlCode;
    in_len = stack->Parameters.DeviceIoControl.InputBufferLength;
    out_len = stack->Parameters.DeviceIoControl.OutputBufferLength;
    buf = irp->AssociatedIrp.SystemBuffer;
    req.buf = buf;
    req.in_len = in_len;
    req.out_len = out_len;
    req.info = 0;
    req.irp = irp;
    req.code = code;
    yghv_trace_u64("ioctl code", code);
    /* REV-018: drop the per-request "in" log line and log only on error —
       bounds the forensic artifact and the per-IOCTL synchronous disk I/O
       while keeping error diagnostics. */

    switch (code) {
    case IOCTL_YGHV_SET_TARGET: {
        status = yghv_ctl_op_set_target(&req);
        break;
    }
    case IOCTL_YGHV_ADD_PAGE: {
        status = yghv_ctl_op_add_page(&req);
        break;
    }
    case IOCTL_YGHV_REMOVE_PAGE: {
        status = yghv_ctl_op_remove_page(&req);
        break;
    }
    case IOCTL_YGHV_START_PROTECT: {
        status = yghv_ctl_op_start_protect(&req);
        break;
    }
    case IOCTL_YGHV_STOP_PROTECT: {
        status = yghv_ctl_op_stop_protect(&req);
        break;
    }
    case IOCTL_YGHV_GET_STATE: {
        status = yghv_ctl_op_get_state(&req);
        break;
    }
    case IOCTL_YGHV_GET_TARGET: {
        status = yghv_ctl_op_get_target(&req);
        break;
    }
    case IOCTL_YGHV_GET_PAGES: {
        status = yghv_ctl_op_get_pages(&req);
        break;
    }
    case IOCTL_YGHV_GET_HOOKS: {
        status = yghv_ctl_op_get_hooks(&req);
        break;
    }
    case IOCTL_YGHV_GET_TARGETS: {
        status = yghv_ctl_op_get_targets(&req);
        break;
    }
#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
    case IOCTL_YGHV_GET_LASTHIT: {
        status = yghv_ctl_op_get_lasthit(&req);
        break;
    }
#endif
    case IOCTL_YGHV_CLEAR: {
        status = yghv_ctl_op_clear(&req);
        break;
    }
    case IOCTL_YGHV_SET_CONFIG: {
        status = yghv_ctl_op_set_config(&req);
        break;
    }
    case IOCTL_YGHV_GET_CONFIG: {
        status = yghv_ctl_op_get_config(&req);
        break;
    }
    case IOCTL_YGHV_INSTALL_HOOK: {
        status = yghv_ctl_op_install_hook(&req);
        break;
    }
    case IOCTL_YGHV_REMOVE_HOOK: {
        status = yghv_ctl_op_remove_hook(&req);
        break;
    }
    case IOCTL_YGHV_ADD_PAGE_FOR_PID: {
        status = yghv_ctl_op_add_page_for_pid(&req);
        break;
    }
    case IOCTL_YGHV_REMOVE_PAGE_FOR_PID: {
        status = yghv_ctl_op_remove_page_for_pid(&req);
        break;
    }
    case IOCTL_YGHV_SET_FAKE_MODE: {
        status = yghv_ctl_op_set_fake_mode(&req);
        break;
    }
    case IOCTL_YGHV_SET_FAKE_TLB: {
        status = yghv_ctl_op_set_fake_tlb(&req);
        break;
    }
    case IOCTL_YGHV_SET_SYNC: {
        status = yghv_ctl_op_set_sync(&req);
        break;
    }
    case IOCTL_YGHV_PTE_PROBE: {
        status = yghv_ctl_op_pte_probe(&req);
        break;
    }
    case IOCTL_YGHV_MEM_READ:
    case IOCTL_YGHV_MEM_WRITE: {
        status = yghv_ctl_op_mem_write(&req);
        break;
    }
    case IOCTL_YGHV_MEM_ENGINE: {
        status = yghv_ctl_op_mem_engine(&req);
        break;
    }
    case IOCTL_YGHV_MEM_BENCH: {
        status = yghv_ctl_op_mem_bench(&req);
        break;
    }
    case IOCTL_YGHV_MEM_SCAN: {
        status = yghv_ctl_op_mem_scan(&req);
        break;
    }
    case IOCTL_YGHV_SELFMAP: {
        status = yghv_ctl_op_selfmap(&req);
        break;
    }
    case IOCTL_YGHV_CACHE: {
        status = yghv_ctl_op_cache(&req);
        break;
    }
    /*
     * 9.608 -- THIS CASE WAS UNREACHABLE.
     *
     * It was written OUTSIDE its own switch and lands INSIDE the
     * IOCTL_YGHV_CACHE handler, whose inner switch dispatches on the op field
     * (0..3), not on an IOCTL code. So "case IOCTL_YGHV_WIN:" was compared
     * against 0x594721EC and could never match: every window request fell to
     * "default: ok = 0" and came back as Win32 error 1 (INVALID_FUNCTION).
     * Measured: all four window ops (SET/GET/STATS/POST) returned 0x1.
     *
     * A case label inside the wrong switch is legal C -- it does not compile-fail
     * and it does not warn -- which is why it survived from 9.594 to here.
     */
    case IOCTL_YGHV_WIN: {
        status = yghv_ctl_op_win(&req);
        break;
    }

    case IOCTL_YGHV_SENTRY: {
        status = yghv_ctl_op_sentry(&req);
        break;
    }
    case IOCTL_YGHV_PA: {
        status = yghv_ctl_op_pa(&req);
        break;
    }
    case IOCTL_YGHV_GUEST_START: {
        status = yghv_ctl_op_guest_start(&req);
        break;
    }
    case IOCTL_YGHV_VIRT_COUNTS: {
        status = yghv_ctl_op_virt_counts(&req);
        break;
    }
    case IOCTL_YGHV_HANDLER_COST: {
        status = yghv_ctl_op_handler_cost(&req);
        break;
    }
    case IOCTL_YGHV_EXIT_CODES: {
        status = yghv_ctl_op_exit_codes(&req);
        break;
    }
    case IOCTL_YGHV_EXITMASK: {
        status = yghv_ctl_op_exitmask(&req);
        break;
    }
    case IOCTL_YGHV_GUARD: {
        status = yghv_ctl_op_guard(&req);
        break;
    }
    case IOCTL_YGHV_FAIL: {
        status = yghv_ctl_op_fail(&req);
        break;
    }
    case IOCTL_YGHV_FRAME: {
        status = yghv_ctl_op_frame(&req);
        break;
    }
    case IOCTL_YGHV_BP: {
        status = yghv_ctl_op_bp(&req);
        break;
    }
    case IOCTL_YGHV_WATCH: {
        status = yghv_ctl_op_watch(&req);
        break;
    }
    case IOCTL_YGHV_TIME: {
        status = yghv_ctl_op_time(&req);
        break;
    }
    case IOCTL_YGHV_VIEW: {
        status = yghv_ctl_op_view(&req);
        break;
    }
    case IOCTL_YGHV_LINK_HIDE: {
        status = yghv_ctl_op_link_hide(&req);
        break;
    }
    case IOCTL_YGHV_SHARE: {
        status = yghv_ctl_op_share(&req);
        break;
    }
    case IOCTL_YGHV_SECTION_HIDE: {
        status = yghv_ctl_op_section_hide(&req);
        break;
    }
    case IOCTL_YGHV_SECTIONS: {
        status = yghv_ctl_op_sections(&req);
        break;
    }
    case IOCTL_YGHV_PA_TO_SECTION: {
        status = yghv_ctl_op_pa_to_section(&req);
        break;
    }
    case IOCTL_YGHV_NPT_RAW_SCAN: {
        status = yghv_ctl_op_npt_raw_scan(&req);
        break;
    }
    case IOCTL_YGHV_NPT_RAW: {
        status = yghv_ctl_op_npt_raw(&req);
        break;
    }
    case IOCTL_YGHV_NPT_VIEW: {
        status = yghv_ctl_op_npt_view(&req);
        break;
    }
    case IOCTL_YGHV_NPT_REMAP: {
        status = yghv_ctl_op_npt_remap(&req);
        break;
    }
    case IOCTL_YGHV_ISLAND: {
        status = yghv_ctl_op_island(&req);
        break;
    }
    case IOCTL_YGHV_MEM_SCAN_REV: {
        status = yghv_ctl_op_mem_scan_rev(&req);
        break;
    }
    case IOCTL_YGHV_MEM_COOP: {
        status = yghv_ctl_op_mem_coop(&req);
        break;
    }
    case IOCTL_YGHV_AUTH: {
        status = yghv_ctl_op_auth(&req);
        break;
    }
    /*
     * 9.591: process / thread control.
     *
     * Everything in here is one switch arm and one call: the policy -- what may
     * be done to which process -- lives in yghv_proc.c so the rules can be read
     * in one place. This arm only checks the buffer is big enough and turns the
     * returned NTSTATUS into an IRP status.
     *
     * The output length reported to the client is whatever yghv_proc_dispatch
     * decided it wrote: several ops answer with four qwords regardless of how
     * much room they were given, and the snapshot ops answer with as many
     * entries as fit. Reporting a fixed size would let a client read past the
     * entries with stale METHOD_BUFFERED bytes.
     */
    case IOCTL_YGHV_PROC: {
        status = yghv_ctl_op_proc(&req);
        break;
    }
    case IOCTL_YGHV_INJECT: {
        status = yghv_ctl_op_inject(&req);
        break;
    }
    case IOCTL_YGHV_PT: {
        status = yghv_ctl_op_pt(&req);
        break;
    }
    /* 9.765: the three capabilities added this round. */
    case IOCTL_YGHV_ETW: {
        status = yghv_ctl_op_etw(&req);
        break;
    }
    case IOCTL_YGHV_HIDEPAGE: {
        status = yghv_ctl_op_hidepage(&req);
        break;
    }
    case IOCTL_YGHV_APC: {
        status = yghv_ctl_op_apc(&req);
        break;
    }
    default:
        status = STATUS_INVALID_DEVICE_REQUEST;
        break;
    }

    /*
     * 9.366 (Tier 7.6, wiring): the IOCTL half of the attack-surface inventory.
     *
     * Recorded HERE rather than from a list, because a list drifts: the switch
     * above is the only thing that decides which codes this device serves, so a
     * name added to an inventory by hand would eventually describe a device that
     * no longer exists. A code that reaches the end of the switch with success
     * has just PROVED it is accepted, and that proof is the entry.
     *
     * Function number, not the raw CTL code: `0x5947`-elsewhere bits are the
     * device type and access, identical for all of them, so carrying them would
     * make every name unreadably long for no information. (code >> 2) & 0xFFF is
     * CTL_CODE's Function field — 0x800..0x828 in this driver.
     *
     * Cost: one interlocked increment on a name lookup, on an IOCTL the caller
     * already waited a synchronous trip for. The `hits` column it produces is
     * what makes the list describe use as well as reach.
     */
    /* 9.700: handlers report their reply length through the context */
    if (req.info) info = req.info;

    if (NT_SUCCESS(status))
        (void)yghv_sentry_surface_add_ioctl((code >> 2) & 0xFFFu);

    if (!NT_SUCCESS(status)) {
        info = 0;
        yghv_ioctl_log("out", code);   /* only errors are logged (REV-018) */
    }
    /*
     * 9.457: release BEFORE completing the IRP.
     *
     * Order matters and only one way is correct: if the reference were dropped
     * after IoCompleteRequest, the unload path could clear the remove lock and
     * delete the device while this routine still had code to run - which is the
     * exact shape of the crash this fixes.
     */
    yghv_ctl_release(dev);
    return yghv_control_complete(irp, status, info);
}

NTSTATUS yghv_control_device_init(PDRIVER_OBJECT driver) {
    UNICODE_STRING dev_name, link_name;
    PDEVICE_OBJECT dev = NULL;
    NTSTATUS status;
    ULONG i;

#ifdef YGHV_NO_DEVICE
    /*
     * 9.375 (Tier 9.1): BUILD WITHOUT THE DEVICE, ON PURPOSE.
     *
     * Tier 9.1 claims the hypervisor can be commanded with no object at all - no
     * \.\YuanGuardHV, no symbol link, no IOCTL. That claim cannot be tested on a
     * build that still creates the device: every doorbell answer could have come
     * from the IOCTL path, and the test would pass while testing nothing.
     *
     * So the device is compiled OUT under YGHV_NO_DEVICE. In that configuration
     * the ONLY way to reach the driver is:
     *   - the CPUID channel (Tier 9.1), and
     *   - the loader, which installs it.
     *
     * The default build keeps the device: this tree has 42 IOCTL codes and a
     * 13/13 regression suite that all go through it, so removing it by default
     * would trade a working control plane for a claim. The point of the switch is
     * that the claim becomes MEASURABLE, not that it becomes the default.
     */
    UNREFERENCED_PARAMETER(dev_name);
    UNREFERENCED_PARAMETER(link_name);
    UNREFERENCED_PARAMETER(dev);
    UNREFERENCED_PARAMETER(i);
    LOG_INFO("control device: NOT CREATED (YGHV_NO_DEVICE build) - channel only");
    return STATUS_SUCCESS;
#else
    /*
     * 9.457: initialise the remove lock ONCE, before any handler can be reached.
     * The dispatch routines are assigned a few lines below, so this cannot race
     * a first request.
     */
    IoInitializeRemoveLock(&g_yghv_remove_lock, YGHV_TAG, 0, 0);

    yghv_init_device_names();
    RtlInitUnicodeString(&dev_name, yghv_get_device_name());
    RtlInitUnicodeString(&link_name, yghv_get_link_name());

    status = IoCreateDevice(driver, 0, &dev_name, FILE_DEVICE_UNKNOWN, 0,
                            FALSE, &dev);
    if (!NT_SUCCESS(status)) {
        LOG_ERROR("control device: [api] failed 0x%x", status);
        return status;
    }
    status = IoCreateSymbolicLink(&link_name, &dev_name);
    if (!NT_SUCCESS(status)) {
        LOG_ERROR("control device: [api] failed 0x%x", status);
        IoDeleteDevice(dev);
        return status;
    }

    /*
     * 9.608: PUT THE NAME IN THE TRACE, not only in DbgPrint.
     *
     * 9.600 gave the device a random suffix, and yghv_init_device_names()
     * announced it with LOG_INFO -- which compiles to NOTHING unless
     * YGHV_DEBUG_LOG is set, so the name never reached yghv_progress.log. The
     * net effect: the device exists, the client asks for a name that no longer
     * exists, and every command fails with Win32 error 2, which reads as "the
     * driver is not loaded". That is the "configured but not observable" shape
     * this tree keeps paying for.
     *
     * yghv_trace writes to progress.log unconditionally, so the name is now
     * recoverable from the one artifact that always exists after a load.
     */
    {
        /* ASCII-only: yghv_trace takes a char*, and a device name is ASCII. */
        char nm[64];
        int k = 0;
        const WCHAR *p = yghv_get_link_name();
        /* Skip the "\DosDevices\" prefix -- the client wants what follows. */
        while (p && *p && (unsigned short)*p != (unsigned short)'Y' && k < 60) p++;
        while (p && *p && k < 60) { nm[k++] = (char)(*p++); }
        nm[k] = 0;
        yghv_trace("dev: link name (user-visible part) =");
        yghv_trace(nm);
    }

    /*
     * 9.452 (Tier 7.1): OPTIONAL SYMBOL-LINK REMOVAL.
     *
     * Tier 7.1 lists "\\.\YuanGuardHV is a plain-text symbolic link" as an
     * unhidden exposure, and 9.450 measured it: opening `\\.\YuanGuardHV` from
     * user mode succeeds while the driver is loaded.
     *
     * THE LINK IS CREATED FIRST AND REMOVED AFTER, DELIBERATELY. Creating the
     * link and immediately deleting it achieves exactly what creating nothing
     * achieves - except that this way the DoS-name path has existed, so the code
     * that would fail if it could not create it is exercised, and a failure to
     * delete is a visible log line rather than a silent "we never created it".
     * A feature that only ever runs its happy path is a feature whose failure
     * behaviour is unknown.
     *
     * WHAT REMAINS REACHABLE, SAID PLAINLY: the DEVICE still exists at
     * `\Device\YuanGuardHV`, and IoCreateDevice has already put it in the
     * driver's device list - nothing here hides that. What the removal buys is
     * narrower and honest: a `\\.\`-style enumeration (which is how both user
     * mode and most scanners look) no longer finds the name.
     *
     * Gated, because the 67-command client and the regression suite go through
     * the DoS name - removing it by default would trade a working control plane
     * for a claim. The same sentence the YGHV_NO_DEVICE block already uses.
     */
#if defined(YGHV_HIDE_LINK)
    {
        NTSTATUS del = IoDeleteSymbolicLink(&link_name);

        if (NT_SUCCESS(del)) {
            LOG_INFO("control device: symbol link REMOVED (YGHV_HIDE_LINK) - "
                     "device still at \\Device\\YuanGuardHV");
        } else {
            LOG_ERROR("control device: [api] failed 0x%x - link REMAINS",
                      del);
        }
    }
#endif

    for (i = 0; i <= IRP_MJ_MAXIMUM_FUNCTION; i++)
        driver->MajorFunction[i] = yghv_control_dispatch_default;
    driver->MajorFunction[IRP_MJ_CREATE] = yghv_control_dispatch_create;
    driver->MajorFunction[IRP_MJ_CLOSE] = yghv_control_dispatch_open;
    driver->MajorFunction[IRP_MJ_CLEANUP] = yghv_control_dispatch_cleanup;
    driver->MajorFunction[IRP_MJ_DEVICE_CONTROL] = yghv_control_dispatch_ioctl;

    dev->Flags |= DO_BUFFERED_IO;
    dev->Flags &= ~DO_DEVICE_INITIALIZING;
    g_yghv_device = dev;

    LOG_INFO("control device created");
    return STATUS_SUCCESS;
#endif /* YGHV_NO_DEVICE */
}

/*
 * 9.653: the integrity module reads the MajorFunction table of the driver object
 * that owns this device. Exposed as an accessor rather than as a second extern
 * of the static below, so the pointer cannot be cached by a caller across
 * device creation.
 */
PDEVICE_OBJECT yghv_control_device_object(void) {
    return g_yghv_device;
}

void yghv_control_device_cleanup(PDRIVER_OBJECT driver) {
    UNICODE_STRING link_name;
    (void)driver;

    /*
     * 9.453b: CANCEL THE WINDOW TIMER BEFORE THE DEVICE GOES AWAY.
     *
     * The restore work item takes a device object, and a queued item holding a
     * pointer to a device that is about to be deleted is a use-after-free that
     * shows up as a bugcheck in an unrelated driver. Cancel first, then free the
     * item, then delete the device - in that order.
     */
    if (InterlockedExchange(&g_link_timer_armed, 0) != 0) {
        KeCancelTimer(&g_link_timer);
    }
    /*
     * 9.744 -- DRAIN BEFORE FREEING. The comment above says "cancel first, then
     * free the item, then delete the device - in that order", and the code did
     * exactly those three things. What was missing is the step between the first
     * two, and yghv_core.c:270-272 already spells out why it is needed:
     *
     *   "KeCancelTimer is not enough on its own: a DPC may already be queued when
     *    the timer is cancelled, and it will still run."
     *
     * The avic timer path in svm_core_cleanup answers that with KeFlushQueuedDpcs
     * (yghv_core.c:702). This path did not, so a g_link_dpc that was already
     * dequeued could still be running -- and it queues yghv_link_work_routine onto
     * g_link_work, the very item freed on the next line. The routine's own comment
     * (9.453b, line 240) calls IoFreeWorkItem on a queued-or-running item
     * "undefined behaviour".
     *
     * Draining here also covers the timer-not-armed case: the DPC may have already
     * cleared g_link_timer_armed itself (line 260) while still being in flight, so
     * the branch above can legitimately be skipped and a DPC still be pending.
     * That is why the flush sits OUTSIDE the if.
     */
    KeFlushQueuedDpcs();
    /*
     * 9.783f: A QUEUED WORK ITEM IS NOT A FLUSHED ONE.
     *
     * KeFlushQueuedDpcs waits for DPC callbacks, not for the work item they
     * queued. If that item is still pending or running, IoFreeWorkItem on it is
     * the same undefined behaviour the routine warns about. Wait (bounded) for
     * g_link_queued to clear; if it never does, do NOT free -- one small
     * nonpaged block leaked on an unload that already went wrong is the smaller
     * fault than freeing memory a worker may still be running on.
     */
    {
        ULONG spins = 0;
        while (InterlockedCompareExchange(&g_link_queued, 0, 0) != 0 &&
               spins < 20000)
        {
            volatile ULONG spin;
            for (spin = 0; spin < 1000; spin++)
                YieldProcessor();
            spins++;
        }
    }
    if (InterlockedCompareExchange(&g_link_queued, 0, 0) != 0) {
        /* 9.783f: DO NOT `return` HERE. The remove lock and the device object are
         * released further down, and skipping them is the 0x3B this function
         * exists to prevent (a queued cleanup running against an unmapped
         * image). Skip only the free. */
        LOG_ERROR("link restore: work item still queued at unload - not freeing");
    } else if (g_link_work) {
        IoFreeWorkItem(g_link_work);
        g_link_work = NULL;
    }

    /*
     * 9.457: WAIT FOR EVERY IN-FLIGHT REQUEST BEFORE DELETING THE DEVICE.
     *
     * IoReleaseRemoveLockAndWait sets the "removal" state and waits until every
     * acquired reference has been released. After it returns, no dispatch routine
     * is running and none can start, so the deletion below cannot strand one.
     *
     * This is the ordering that was missing. IoDeleteDevice alone takes the
     * device away while IRP_MJ_CLEANUP is still queued behind a user handle; the
     * driver finishes unloading, the IAT is cleared, and the queued cleanup runs
     * against an unmapped image - which is the 0x3B C0000005 with rip = 0 that
     * this round exists to fix.
     *
     * It is called exactly once per driver lifetime and must not be called twice:
     * the second call would wait on a lock nothing can ever release.
     */
    IoReleaseRemoveLockAndWait(&g_yghv_remove_lock, NULL);

    RtlInitUnicodeString(&link_name, yghv_get_link_name());
    IoDeleteSymbolicLink(&link_name);
    if (g_yghv_device) {
        IoDeleteDevice(g_yghv_device);
        g_yghv_device = NULL;
    }
    LOG_INFO("control device removed");
}
