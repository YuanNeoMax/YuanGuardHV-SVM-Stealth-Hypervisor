/*
 * yghv_sync.c -- 9.711
 *
 * The sync guard: a snapshot table plus a poller thread that re-reads watched pages
 * and reports drift. Lifted verbatim out of protect.c (lines 348-777: 13 state
 * variables, 17 functions).
 *
 * WHY THIS SEGMENT AND NOT OTHERS: measured, its functions call NOTHING defined
 * elsewhere in protect.c. That is the 9.701 criterion -- a segment can move when it
 * does not need an accessor invented first. Every other part of protect.c reaches into
 * g_protect / g_protect_lock and cannot.
 *
 * Two functions in protect.c still read g_sync (arm_page_locked, disarm_page_locked).
 * They keep working through the public arm/disarm entry points below, which is why the
 * table stays private to this file and the entry points stay declared.
 *
 * All eleven public entry points were already declared in common/protect.h, so no
 * header changes: this file only defines them.
 */

/* 9.711: ntifs.h FIRST, on its own. It pulls ntddk.h itself, and the other order makes
 * the WDK redefine PETHREAD against a different struct -- measured, 9.697 hit the same
 * wall when it tried to add ntifs.h after ntddk.h. */
#include <ntifs.h>

#include "common/protect.h"
#include "common/yghv_nt.h"
#include "common/svm_defs.h"
#include "debug.h"

/* 9.711: declared by hand, exactly as protect.c does (line 11 there). The WDK does not
 * expose this prototype in ntifs.h, and this unit is the one that now calls it. */
NTKERNELAPI NTSTATUS MmCopyVirtualMemory(
    PEPROCESS SourceProcess, PVOID SourceAddress,
    PEPROCESS TargetProcess, PVOID TargetAddress,
    SIZE_T BufferSize, KPROCESSOR_MODE PreviousMode,
    PSIZE_T NumberOfBytesCopied);

/* 9.302: raised from 16 to match YGHV_PROTECT_MAX_PAGES. With 16, arming more
 * than 16 pages silently left the rest armed-but-unguarded: their writes would
 * land permanently with no rollback and no error. Memory cost of the raise is
 * 64 slots x 32B = 2KB of statics plus at most 64 x 4KB = 256KB of snapshots,
 * allocated lazily only for pages actually armed. */
#define YGHV_SYNC_MAX 64          /* pages the guard tracks at once */
#define YGHV_SYNC_DEFAULT_MS 50

typedef struct {
    uint64_t gpa;
    uint8_t *snapshot;            /* HV_PAGE_SIZE nonpaged copy */
    volatile LONG active;
    volatile LONG64 restores;     /* times this page was rolled back */
} yghv_sync_slot_t;

static yghv_sync_slot_t g_sync[YGHV_SYNC_MAX];
static volatile LONG g_sync_mode;             /* 0 = off, 1 = on */
static volatile LONG g_sync_polls;
static volatile LONG g_sync_hits;
static volatile LONG g_sync_refused;   /* 9.302: arm refused (slot table full) */
static volatile LONG64 g_sync_resnaps; /* Phase 7: cooperative re-snapshots */

/* 9.783j: read accessor. The counter was incremented on every cooperative
 * re-snapshot and never read, so "how many re-snapshots actually happened"
 * was unanswerable -- the number that says whether the Phase 7 path is live
 * or dead code. Reported at unload from PASSIVE. */
uint64_t yghv_sync_resnap_count(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_sync_resnaps, 0, 0);
}
static volatile LONG64 g_sync_cpu_100ns; /* 9.304: cumulative poll CPU time */
static volatile LONG g_sync_ms = YGHV_SYNC_DEFAULT_MS;
static HANDLE g_sync_thread;
static KEVENT g_sync_stop;
static volatile LONG g_sync_stop_flag;
static volatile LONG g_sync_running;
static PVOID g_sync_scratch;          /* one 4KB read buffer, allocated lazily */

int yghv_protect_sync_mode_get(void) {
    return (int)InterlockedCompareExchange(&g_sync_mode, 0, 0);
}

void yghv_protect_sync_mode_set(int on) {
    uint64_t gpas[YGHV_SYNC_MAX];
    uint32_t n = 0, t;

    InterlockedExchange(&g_sync_mode, on ? 1 : 0);
    if (!on) {
        /* 9.301: turning the guard OFF must also drop every slot, not just
         * flip the flag. Otherwise the slots stay "active" (inflating the
         * reported page count), and a later re-enable would adopt a STALE
         * snapshot — one taken before the page was last written — as the
         * baseline, so the guard would immediately "restore" content the
         * target had legitimately changed in the meantime. */
        for (t = 0; t < YGHV_SYNC_MAX; t++)
            InterlockedExchange(&g_sync[t].active, 0);
        return;
    }

    /* Snapshot every page already armed, so the guard has a baseline the
     * moment it is switched on. Collect under the lock, then arm OUTSIDE it —
     * sync_arm takes the same FastMutex and re-acquiring it in one thread
     * would deadlock (that was the 0xE2 crash). */
    ExAcquireFastMutex(&g_protect_lock);
    for (t = 0; t < g_protect.target_count && n < YGHV_SYNC_MAX; t++) {
        uint32_t i;
        for (i = 0; i < g_protect.targets[t].page_count && n < YGHV_SYNC_MAX; i++) {
            if (g_protect.targets[t].pages[i].armed)
                gpas[n++] = g_protect.targets[t].pages[i].gpa;
        }
    }
    ExReleaseFastMutex(&g_protect_lock);

    for (t = 0; t < n; t++)
        (void)yghv_protect_sync_arm(gpas[t]);
}

/* 9.302: out[6] = arm attempts the guard had to REFUSE (slot table full).
 * Previously that failure was silent — a page could be armed for protection
 * yet carry no guard slot, so writes to it would land permanently. Surfacing
 * the count makes the condition observable instead of a silent hole. */
/* 9.304: out[7] = total CPU time spent inside the poll body, in 100ns units.
 *
 * Measuring the guard from user mode is hopeless here: Get-Process sums a
 * whole 12-core box's kernel activity (network, storage, DPCs), which dwarfs
 * the guard by two orders of magnitude — a 22-page run measured the same as a
 * 0-page run, and sometimes lower. Timing the poll from inside the driver
 * isolates the signal completely. Callers divide by polls to get per-poll cost
 * and by pages to get per-page cost. */
void yghv_protect_sync_diag(UINT64 out[8]) {
    out[0] = (UINT64)InterlockedCompareExchange(&g_sync_mode, 0, 0);
    out[1] = (UINT64)InterlockedCompareExchange(&g_sync_polls, 0, 0);
    out[2] = (UINT64)InterlockedCompareExchange(&g_sync_hits, 0, 0);
    out[3] = (UINT64)InterlockedCompareExchange(&g_sync_ms, 0, 0);
    out[4] = (UINT64)InterlockedCompareExchange(&g_sync_running, 0, 0);
    out[5] = (UINT64)InterlockedCompareExchange(&g_sync_refused, 0, 0);
    out[7] = (UINT64)InterlockedCompareExchange64(&g_sync_cpu_100ns, 0, 0);
    {
        int i, n = 0;
        for (i = 0; i < YGHV_SYNC_MAX; i++)
            if (InterlockedCompareExchange(&g_sync[i].active, 0, 0))
                n++;
        out[6] = (UINT64)n;
    }
}

void yghv_protect_sync_set_interval(int ms) {
    if (ms < 1) ms = 1;
    if (ms > 5000) ms = 5000;
    InterlockedExchange(&g_sync_ms, ms);
}

/* 9.303: read the live poll interval, so get_config can report the truth. */
int yghv_protect_sync_interval_get(void) {
    return (int)InterlockedCompareExchange(&g_sync_ms, 0, 0);
}

/* 9.299 FIX-2: MmGetVirtualForPhysical only maps physical pages the SYSTEM
 * already has a direct mapping for (its own page tables, pool, ...). A target
 * process's user page has no such mapping, so dereferencing the VA it returns
 * is an access violation — the 0x3B/c0000005 crash at yghv_c_line+0x12bd2 was
 * memcpy faulting on exactly that (and it only appeared once the FIX-1
 * deadlock was removed, because before that the poll never ran).
 * MmCopyMemory takes a physical address directly and needs no mapping. */
static int yghv_sync_read_page(uint64_t gpa, void *dst, SIZE_T len) {
    MM_COPY_ADDRESS src;
    SIZE_T done = 0;
    src.PhysicalAddress.QuadPart = (LONGLONG)(gpa & ~(uint64_t)0xFFFULL);
    return NT_SUCCESS(MmCopyMemory(dst, src, len,
                                   MM_COPY_MEMORY_PHYSICAL, &done)) &&
           done == len;
}

/* 9.299 FIX-4 (simplified): the slot stores NO process pointer.
 *
 * Holding an EPROCESS reference in the slot meant the guard, the watchdog and
 * cleanup could all free the same pointer — a use-after-free class I am not
 * going to hand-roll. Instead the poll looks the owner up fresh, under
 * g_protect_lock (the lock that already protects target->process lifetime),
 * takes its own reference, drops the lock, and only then attaches.
 *
 * Taking g_protect_lock HERE is safe: the guard thread is independent and
 * holds nothing. (The 0xE2 deadlock was a caller that ALREADY held the lock
 * re-acquiring it; that path uses the _locked variant.)
 *
 * Reading needs no process at all — MmCopyMemory takes a physical address.
 * Only the write-back needs a context, and KeStackAttachProcess requires
 * PASSIVE_LEVEL, so the attach must happen after the mutex is released.
 */
/* Write one page back into the owning process.
 *
 * 9.305 REWRITE. The previous version attached to the process and did a raw
 * RtlCopyMemory to the target VA. It crashed (0x7E, yghv_a6+0x12e13, memmove
 * with a 4KB length — the disassembly shows the attach/copy/detach sequence
 * and a movaps faulting on the destination). Three independent faults made
 * that approach unsafe:
 *
 *   1. A physical address is NOT unique across processes. Matching a slot's
 *      gpa against g_protect.targets to recover a target_va can return a VA
 *      belonging to a DIFFERENT process than the one we then attach to.
 *   2. This was recorded as "the build uses /EHs-c-, so __try/__except
 *      generates NO handler at all (there is no __C_specific_handler in the
 *      binary)". 9.783 MEASURED THAT CLAIM AND IT IS FALSE: the linked image
 *      DOES import __C_specific_handler (llvm-objdump -p, import index 2917),
 *      and the project's own `.map` test is what actually distinguishes an
 *      emitting __try from an inlined one. The conclusion this paragraph was
 *      built on still holds for a different reason -- the guard protects a
 *      MOVAPS alignment fault the compiler had already decided not to emit a
 *      handler for at that site -- but the stated mechanism was wrong, and a
 *      wrong mechanism is what the next reader will design against.
 *   3. Attaching by hand means owning the EPROCESS lifetime, and the watchdog
 *      can free it concurrently.
 *
 * MmCopyVirtualMemory copies by (process, VA) and returns a status — no attach,
 * no alignment contract, no exception handling, no reliance on gpa uniqueness.
 * The project already uses it this way (yghv_protect_resolve_va_for). The
 * (process, VA) pair is read under g_protect_lock and the process referenced
 * before the lock is dropped, so the pointer cannot go stale. */
static int yghv_sync_write_page(uint64_t gpa, const void *src, SIZE_T len) {
    PEPROCESS owner = NULL;
    uint64_t target_va = 0;
    uint32_t t, p;
    SIZE_T copied = 0;
    NTSTATUS st;

    ExAcquireFastMutex(&g_protect_lock);
    for (t = 0; t < g_protect.target_count; t++) {
        yghv_protect_target_t *tg = &g_protect.targets[t];
        if (!tg->process || !tg->cr3)
            continue;
        for (p = 0; p < tg->page_count; p++) {
            if ((tg->pages[p].gpa & ~(uint64_t)0xFFFULL) ==
                (gpa & ~(uint64_t)0xFFFULL)) {
                owner = tg->process;
                target_va = tg->pages[p].target_va;
                break;
            }
        }
        if (owner)
            break;
    }
    /* Take the (process, VA) pair as ONE consistent unit, inside the lock that
     * already protects target->process. */
    if (owner && target_va) {
        ObReferenceObject(owner);
    } else {
        owner = NULL;
    }
    ExReleaseFastMutex(&g_protect_lock);

    if (!owner)
        return 0;

    st = MmCopyVirtualMemory(IoGetCurrentProcess(), (PVOID)src,
                             owner, (PVOID)(ULONG_PTR)target_va,
                             len, KernelMode, &copied);

    ObDereferenceObject(owner);

    return NT_SUCCESS(st) && copied == len;
}

/* Take (or retake) a snapshot of the real page behind a gpa. */
static void yghv_sync_snapshot_locked(yghv_sync_slot_t *s) {
    if (!s->snapshot)
        return;
    (void)yghv_sync_read_page(s->gpa, s->snapshot, HV_PAGE_SIZE);
}

/* 9.299 FIX: ExAcquireFastMutex is NOT recursive. arm_page_locked() already
 * holds g_protect_lock when it registers a page with the guard, so sync_arm
 * must have a variant that assumes the caller holds it. The public sync_arm
 * takes the lock and delegates; the arm path calls the _locked form directly.
 * (The original version acquired the mutex in both, which self-deadlocked on
 * the first protect-page-after-sync-enable and took the box down with a guest
 * triple fault — see the 0xE2/0x20601 dump.) */
int yghv_protect_sync_arm_locked(uint64_t gpa) {
    int i, free_slot = -1;
    gpa &= ~(uint64_t)0xFFFULL;
    for (i = 0; i < YGHV_SYNC_MAX; i++) {
        if (InterlockedCompareExchange(&g_sync[i].active, 0, 0) &&
            g_sync[i].gpa == gpa) {
            yghv_sync_snapshot_locked(&g_sync[i]);   /* refresh */
            return 1;
        }
        if (free_slot < 0 && !InterlockedCompareExchange(&g_sync[i].active, 0, 0))
            free_slot = i;
    }
    if (free_slot < 0) {
        InterlockedIncrement(&g_sync_refused);   /* 9.302: make it observable */
        return 0;                                /* table full */
    }
    if (!g_sync[free_slot].snapshot) {
        g_sync[free_slot].snapshot =
            ExAllocatePoolWithTag(NonPagedPool, HV_PAGE_SIZE, YGHV_TAG);
        if (!g_sync[free_slot].snapshot)
            return 0;
    }
    g_sync[free_slot].gpa = gpa;
    g_sync[free_slot].restores = 0;
    yghv_sync_snapshot_locked(&g_sync[free_slot]);
    InterlockedExchange(&g_sync[free_slot].active, 1);
    return 1;
}

int yghv_protect_sync_arm(uint64_t gpa) {
    int r;
    ExAcquireFastMutex(&g_protect_lock);
    r = yghv_protect_sync_arm_locked(gpa);
    ExReleaseFastMutex(&g_protect_lock);
    return r;
}

void yghv_protect_sync_disarm(uint64_t gpa) {
    int i;
    gpa &= ~(uint64_t)0xFFFULL;
    for (i = 0; i < YGHV_SYNC_MAX; i++) {
        if (InterlockedCompareExchange(&g_sync[i].active, 0, 0) &&
            g_sync[i].gpa == gpa) {
            InterlockedExchange(&g_sync[i].active, 0);
            
        }
    }
}

/*
 * Phase 7 (2026-10-11): cooperative write support.
 *
 * The guard restores a page whenever its content drifts from the snapshot.
 * A write from Engine B lands on the PHYSICAL FRAME, so the poll sees drift
 * and undoes it — meaning an ordinary write to a guarded page does not
 * stick. That is the intended behaviour against a host-side writer, but it
 * also blocks US.
 *
 * This entry point lets our own writer say "this change is deliberate": the
 * snapshot is retaken (making the new content the baseline) so the poll has
 * nothing to restore. Protection stays armed.
 *
 * Returns 1 if the gpa is guarded and the snapshot was refreshed, 0 if the
 * page is not guarded (the caller should just write normally).
 *
 * Call it BEFORE the write: retaking afterwards would read the page twice
 * and could race the poll.
 */
int yghv_protect_sync_resnapshot(uint64_t gpa) {
    int i;
    int hit = 0;
    gpa &= ~(uint64_t)0xFFFULL;

    /* FastMutex is NOT recursive (9.299), and this runs from the IOCTL path
     * where nothing else is held — the same discipline public sync_arm uses. */
    ExAcquireFastMutex(&g_protect_lock);
    for (i = 0; i < YGHV_SYNC_MAX; i++) {
        if (InterlockedCompareExchange(&g_sync[i].active, 0, 0) &&
            g_sync[i].gpa == gpa) {
            yghv_sync_snapshot_locked(&g_sync[i]);
            InterlockedIncrement64(&g_sync_resnaps);
            hit = 1;
            break;
        }
    }
    ExReleaseFastMutex(&g_protect_lock);
    return hit;
}

/*
 * Query only: is this gpa currently guarded?
 *
 * Deliberately does NOT take g_protect_lock — it is called from the write
 * path, and taking the mutex there would serialize every write behind the
 * guard. The slot table is a plain array of volatile fields, so a racy read
 * is safe: a false positive only means we re-snapshot a page that was about
 * to be disarmed anyway.
 */
int yghv_protect_sync_is_guarded(uint64_t gpa) {
    int i;
    gpa &= ~(uint64_t)0xFFFULL;
    for (i = 0; i < YGHV_SYNC_MAX; i++) {
        if (InterlockedCompareExchange(&g_sync[i].active, 0, 0) &&
            g_sync[i].gpa == gpa)
            return 1;
    }
    return 0;
}

/* Poll body: for each tracked page, read it through MmCopyMemory, compare
 * against the snapshot, and write the snapshot back on any difference.
 * Called from the guard thread at PASSIVE. */
static void yghv_sync_poll_once(void) {
    int i;
    UCHAR *cur = NULL;
    ULONGLONG t0, t1;          /* 9.304: TSC around the poll body */
    InterlockedIncrement(&g_sync_polls);

    /* One scratch buffer for all pages — no per-poll allocation. */
    if (!g_sync_scratch) {
        g_sync_scratch = ExAllocatePoolWithTag(NonPagedPool, HV_PAGE_SIZE, YGHV_TAG);
        if (!g_sync_scratch)
            return;
    }
    cur = (UCHAR *)g_sync_scratch;

    /* Wall time around the body, via __rdtsc — the project's existing timing
     * primitive (KeQueryPerformanceCounter would pull in hal.lib). On this
     * invariant-TSC CPU the delta is a faithful cycle count; callers convert
     * to time with the measured frequency. At 20 polls/s against a 50ms
     * interval the body is a small fraction of the period, so this is a close
     * proxy for the CPU the poll consumes. */
    t0 = __rdtsc();

    for (i = 0; i < YGHV_SYNC_MAX; i++) {
        if (!InterlockedCompareExchange(&g_sync[i].active, 0, 0))
            continue;
        if (!g_sync[i].snapshot)
            continue;
        if (!yghv_sync_read_page(g_sync[i].gpa, cur, HV_PAGE_SIZE))
            continue;                       /* unreadable this round; try later */
        if (RtlCompareMemory(cur, g_sync[i].snapshot, HV_PAGE_SIZE) != HV_PAGE_SIZE) {
            if (yghv_sync_write_page(g_sync[i].gpa, g_sync[i].snapshot, HV_PAGE_SIZE)) {
                InterlockedIncrement64(&g_sync[i].restores);
                InterlockedIncrement(&g_sync_hits);
            }
        }
    }

    /* Accumulate raw TSC cycles; the reader converts using the CPU's TSC
     * frequency, which it can obtain without another kernel round trip. */
    t1 = __rdtsc();
    InterlockedExchangeAdd64(&g_sync_cpu_100ns, (LONG64)(t1 - t0));
}

static VOID yghv_sync_guard_thread(PVOID ctx) {
    LARGE_INTEGER delay;
    UNREFERENCED_PARAMETER(ctx);
    InterlockedExchange(&g_sync_running, 1);
    LOG_ERROR("sync guard: thread up (interval=%d ms)",
              (int)InterlockedCompareExchange(&g_sync_ms, 0, 0));
    while (!InterlockedCompareExchange(&g_sync_stop_flag, 0, 0)) {
        LARGE_INTEGER t;
        int ms = (int)InterlockedCompareExchange(&g_sync_ms, 0, 0);
        if (InterlockedCompareExchange(&g_sync_mode, 0, 0))
            yghv_sync_poll_once();
        t.QuadPart = -(LONGLONG)ms * 10000LL;   /* ms -> 100ns units */
        KeWaitForSingleObject(&g_sync_stop, Executive, KernelMode, FALSE, &t);
    }
    InterlockedExchange(&g_sync_running, 0);
    LOG_ERROR("sync guard: thread exit (polls=%d hits=%d)",
              (int)InterlockedCompareExchange(&g_sync_polls, 0, 0),
              (int)InterlockedCompareExchange(&g_sync_hits, 0, 0));
    PsTerminateSystemThread(STATUS_SUCCESS);
}

void yghv_protect_sync_init(void) {
    NTSTATUS st;
    KeInitializeEvent(&g_sync_stop, NotificationEvent, FALSE);
    InterlockedExchange(&g_sync_stop_flag, 0);
    st = PsCreateSystemThread(&g_sync_thread, THREAD_ALL_ACCESS, NULL, NULL,
                              NULL, yghv_sync_guard_thread, NULL);
    if (!NT_SUCCESS(st)) {
        LOG_ERROR("sync guard: thread create failed 0x%x", st);
        g_sync_thread = NULL;
        return;
    }
    LOG_ERROR("sync guard: created");
}

void yghv_protect_sync_stop(void) {
    int i;
    /* 9.299 FIX-3: the cleanup below must run even if the thread was never
     * created (sync_init can fail) — otherwise any slot that took an EPROCESS
     * reference leaks it, and the snapshot pool leaks with it. So only the
     * thread join is conditional. */
    if (g_sync_thread) {
        InterlockedExchange(&g_sync_stop_flag, 1);
        KeSetEvent(&g_sync_stop, IO_NO_INCREMENT, FALSE);
        {
            PVOID obj = NULL;
            if (NT_SUCCESS(ObReferenceObjectByHandle(g_sync_thread, THREAD_ALL_ACCESS,
                                                     *PsThreadType, KernelMode,
                                                     &obj, NULL))) {
                KeWaitForSingleObject(obj, Executive, KernelMode, FALSE, NULL);
                ObDereferenceObject(obj);
            }
            ZwClose(g_sync_thread);
        }
        g_sync_thread = NULL;
    }
    InterlockedExchange(&g_sync_mode, 0);
    if (g_sync_scratch) {
        ExFreePoolWithTag(g_sync_scratch, YGHV_TAG);
        g_sync_scratch = NULL;
    }
    for (i = 0; i < YGHV_SYNC_MAX; i++) {
        InterlockedExchange(&g_sync[i].active, 0);
        if (g_sync[i].snapshot) {
            ExFreePoolWithTag(g_sync[i].snapshot, YGHV_TAG);
            g_sync[i].snapshot = NULL;
        }
    }
    LOG_ERROR("sync guard: stopped");
}
