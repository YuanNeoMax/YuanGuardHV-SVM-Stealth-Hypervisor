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
#include "common/yghv_etw_service.h" /* ARCH-04 M5: ETW typed shared service */
#include "common/yghv_hide_service.h" /* ARCH-04 M5 phase-2: HIDEPAGE typed shared service */
#include "common/yghv_apc_service.h" /* ARCH-04 M5 phase-2: APC typed shared service */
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

/* DEF-04: set once the remove lock/device/link were really created. Cleanup is a
 * no-op when this is FALSE, so YGHV_NO_DEVICE (early return before lock init)
 * and a repeated cleanup never touch an uninitialised remove lock. */
static BOOLEAN g_yghv_dev_inited = FALSE;

/* DEF-01: single publish/discovery source for the dynamic device name. The
 * driver writes the user-visible name (without the \DosDevices\ prefix) as
 * REG_SZ under this key; the PS and JNI clients read the same key/value. */
#define YGHV_DISCOVERY_KEY_PATH L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\YghvDevice"
#define YGHV_DISCOVERY_VAL_NAME L"DeviceName"
static BOOLEAN g_yghv_dev_registered = FALSE;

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

/* DEF-01: publish the user-visible name (part after \DosDevices\) so clients can
 * discover the random suffix without reading the driver log. Called from init at
 * PASSIVE after the device and symbolic link exist; best-effort failure is
 * handled by the caller as an init failure (device without discovery is not
 * usable). */
static NTSTATUS yghv_publish_device_name(void)
{
    UNICODE_STRING key_path, val_name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    NTSTATUS st;
    ULONG disp = 0;
    const WCHAR *name = yghv_get_link_name();
    const WCHAR *vis;
    size_t len;

    if (!name)
        return STATUS_UNSUCCESSFUL;
    vis = name;
    if (wcsncmp(vis, L"\\DosDevices\\", 12) == 0)
        vis += 12;
    else if (vis[0] == L'\\' && vis[1] == L'\\' && vis[2] == L'?' && vis[3] == L'\\' && vis[4] == L'\\')
        vis += 8;
    len = wcslen(vis);
    if (len == 0 || len > 60)
        return STATUS_UNSUCCESSFUL;

    RtlInitUnicodeString(&key_path, YGHV_DISCOVERY_KEY_PATH);
    InitializeObjectAttributes(&oa, &key_path,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateKey(&key, KEY_SET_VALUE, &oa, 0, NULL,
                     REG_OPTION_NON_VOLATILE, &disp);
    if (!NT_SUCCESS(st))
        return st;
    RtlInitUnicodeString(&val_name, YGHV_DISCOVERY_VAL_NAME);
    st = ZwSetValueKey(key, &val_name, 0, REG_SZ,
                       (PVOID)vis, (ULONG)((len + 1) * sizeof(WCHAR)));
    ZwClose(key);
    if (NT_SUCCESS(st))
        g_yghv_dev_registered = TRUE;
    return st;
}

/* DEF-01: remove the published value at cleanup so a stale name cannot point at
 * a device that no longer exists. */
static void yghv_unpublish_device_name(void)
{
    UNICODE_STRING key_path, val_name;
    OBJECT_ATTRIBUTES oa;
    HANDLE key = NULL;
    if (!g_yghv_dev_registered)
        return;
    RtlInitUnicodeString(&key_path, YGHV_DISCOVERY_KEY_PATH);
    InitializeObjectAttributes(&oa, &key_path,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_SET_VALUE, &oa))) {
        RtlInitUnicodeString(&val_name, YGHV_DISCOVERY_VAL_NAME);
        (void)ZwDeleteValueKey(key, &val_name);
        ZwClose(key);
    }
    g_yghv_dev_registered = FALSE;
}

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
/* 2026-12-26 M6 拆分: yghv_ctl_req_t typedef 已移至 common/control_ioctl.h，
 * 字段列表与 buf 复用语义保持不变。 */

/* 2026-12-26 M6 拆分：protect 域 IOCTL 处理器（set_target/get_target/add_page/remove_page/start_protect/stop_protect/get_state/get_pages/get_hooks/get_targets/get_lasthit/clear/set_config/get_config/install_hook/remove_hook/add_page_for_pid/remove_page_for_pid/set_fake_mode/set_fake_tlb/set_sync/pte_probe）已整体移至 control_protect.c（函数签名不变）。 */

/* 2026-12-26 M6 拆分：mem 域 IOCTL 处理器（mem_write/mem_engine/mem_bench/mem_scan/selfmap/cache/win/sentry/pa/guest_start/virt_counts/handler_cost/exit_codes/exitmask）已整体移至 control_mem.c（函数签名不变）。 */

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
            /* DEF-02: op 9 writes 8 qwords; hand off the real reply length. */
            info = 8 * sizeof(UINT64);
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
            /* DEF-02: op 10 writes 4 qwords. */
            info = 4 * sizeof(UINT64);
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
            /* DEF-02: op 11 writes 4 qwords. */
            info = 4 * sizeof(UINT64);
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
            /* DEF-02: op 12 writes 8 qwords. */
            info = 8 * sizeof(UINT64);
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
            /* DEF-02: op 13 writes 3 qwords. */
            info = 3 * sizeof(UINT64);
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
            /* DEF-02: op 14 writes 8 qwords. */
            info = 8 * sizeof(UINT64);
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
            /* DEF-02: op 15 writes 8 qwords. */
            info = 8 * sizeof(UINT64);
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
            /* DEF-02: op 16 writes 8 qwords. */
            info = 8 * sizeof(UINT64);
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

/* 2026-12-26 M6 拆分：mem 域 IOCTL 处理器（pa_to_section）已整体移至 control_mem.c（函数签名不变）。 */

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

/* 2026-12-26 M6 拆分：mem 域 IOCTL 处理器（mem_scan_rev）已整体移至 control_mem.c（函数签名不变）。 */

/* 2026-12-26 M6 拆分：extern 声明，签名不变。 */
NTSTATUS yghv_ctl_op_set_target(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_target(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_add_page(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_remove_page(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_start_protect(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_stop_protect(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_state(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_pages(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_hooks(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_targets(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_lasthit(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_clear(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_set_config(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_get_config(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_install_hook(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_remove_hook(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_add_page_for_pid(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_remove_page_for_pid(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_set_fake_mode(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_set_fake_tlb(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_set_sync(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_pte_probe(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_mem_write(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_mem_engine(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_mem_bench(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_mem_scan(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_selfmap(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_cache(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_win(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_sentry(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_pa(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_guest_start(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_virt_counts(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_handler_cost(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_exit_codes(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_exitmask(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_pa_to_section(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_mem_scan_rev(yghv_ctl_req_t *r);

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

NTSTATUS yghv_ctl_op_proc(yghv_ctl_req_t *r);

NTSTATUS yghv_ctl_op_inject(yghv_ctl_req_t *r);


/*
 * 9.765: ETW suppression, page hiding, and thread-targeted execution.
 *
 * All three follow the same shape the rest of this file uses: one copy of the
 * request out of the shared buffer, one call into the feature, and an explicit
 * reply length. The length matters -- 9.608 recorded what happens when a
 * handler fills a buffer and then reports the header size: the client gets the
 * header and nothing else.
 */


NTSTATUS yghv_ctl_op_etw(yghv_ctl_req_t *r);
NTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r);

NTSTATUS yghv_ctl_op_apc(yghv_ctl_req_t *r);

NTSTATUS yghv_ctl_op_pt(yghv_ctl_req_t *r);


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
    /* ARCH-01c: PASSIVE retirement reclaimer for the main and alt NPT managers.
     * The alt manager is static in protect.c; its wrapper checks g_npt_alt_ready.
     * Both calls only scan fixed 256-slot tables; no-op when nothing is RETIRING. */
    {
        extern npt_mgr_t g_npt;
        extern void yghv_protect_retire_reclaim(void);
        (void)npt_retire_reclaim(&g_npt);
        yghv_protect_retire_reclaim();
    }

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

    /* DEF-01: publish the user-visible name for clients. A device that cannot be
     * discovered is not usable, so a publish failure rolls back like a failed
     * symbolic-link creation instead of leaving a hidden random device. */
    status = yghv_publish_device_name();
    if (!NT_SUCCESS(status)) {
        LOG_ERROR("control device: [api] publish name failed 0x%x", status);
        (void)IoDeleteSymbolicLink(&link_name);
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
    g_yghv_dev_inited = TRUE;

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

    /* DEF-04: nothing was created (YGHV_NO_DEVICE early return) or this is a
     * repeated cleanup: do not touch the uninitialised/!released remove lock. */
    if (!g_yghv_dev_inited)
        return;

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
    /* DEF-01: remove the published name once the device is gone. */
    yghv_unpublish_device_name();
    g_yghv_dev_inited = FALSE;
    LOG_INFO("control device removed");
}
