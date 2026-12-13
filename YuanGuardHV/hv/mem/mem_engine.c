/*
 * mem_engine.c — Phase 3: two-engine abstraction.
 *
 * Engine A (MmCopyVirtualMemory): the project's established path
 *   (protect.c:yghv_sync_write_page). Process semantics, CR3 switch
 *   internally, handles page faults and COW. Observable.
 *
 * Engine B (page-table walk + physical frame): no NT memory API on the
 *   path, no CR3 switch. Large-page aware. Cannot handle a page that is
 *   swapped out or not-present (the walk stops at the absent entry), so
 *   those requests fall back to A.
 *
 * Auto rules (see the plan): B for an ordinary user page when the walk
 * resolves; A for system space, cross-page reads, absent pages, and when
 * B is unavailable.
 */

#include "mem_engine.h"
#include "mem_pa.h"
#include "mem_bp.h"
#include "mem_selfmap.h"
#include "mem_coop.h"
#include "protect.h"   /* 9.719: yghv_protect_pa_is_armed */

NTKERNELAPI NTSTATUS MmCopyVirtualMemory(
    PEPROCESS SourceProcess, PVOID SourceAddress,
    PEPROCESS TargetProcess, PVOID TargetAddress,
    SIZE_T BufferSize, KPROCESSOR_MODE PreviousMode,
    PSIZE_T NumberOfBytesCopied);

static volatile LONG g_engine_sel;      /* 0 auto, 1 api, 2 pte */

static volatile LONG64 g_api_reads, g_api_writes, g_api_fail;
static volatile LONG64 g_pte_reads, g_pte_writes, g_pte_fail;
static volatile LONG64 g_fallbacks, g_auto_api, g_auto_pte;
static volatile LONG64 g_pte_wfail_irql;
static volatile LONG64 g_pte_wfail_bp;   /* Tier 4.4: refused, page is bp-armed */

/*
 * 9.783j: READ ACCESSORS. All four of these counters were incremented and never
 * read by anything.
 *
 * They are not decoration: g_pte_wfail_bp exists because a write to a
 * breakpoint-armed page took this machine down, and the counter is the only
 * record that the refusal fired. g_pte_fail is the same for every other
 * refusal in the engine. "The guest write was declined" and "the guest write
 * never happened" look identical without them.
 *
 * Reported at unload from PASSIVE -- yghv_pa_write is reachable from VMEXIT
 * paths, and 9.373 measured 0x139 for a trace call from one.
 */
uint64_t yghv_mem_engine_pte_reads(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_pte_reads, 0, 0);
}
uint64_t yghv_mem_engine_pte_writes(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_pte_writes, 0, 0);
}
uint64_t yghv_mem_engine_pte_fail(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_pte_fail, 0, 0);
}
uint64_t yghv_mem_engine_pte_wfail_bp(void) {
    return (uint64_t)InterlockedCompareExchange64(&g_pte_wfail_bp, 0, 0);
}
static volatile LONG64 g_pte_wfail_walk;
static volatile LONG64 g_pte_wfail_pa;

/* ===================== Engine A: NT API ================================ */

/*
 * 9.734 -- MEASURED BUGCHECK 0x50 TWICE, AND THIS IS WHERE IT BELONGS.
 *
 * mem-read(pid 4, 0xFFFFF80000000000) died with PAGE_FAULT_IN_NONPAGED_AREA and
 * the faulting address equal to the VA we passed. The path was:
 *
 *   yghv_mem_auto_pick sees va >= 0xFFFF800000000000 -> "kernel VA, Engine B has
 *   no benefit there" -> returns ENGINE_API -> api_read -> MmCopyVirtualMemory.
 *
 * The auto-pick rule is about PERFORMANCE and is correct as far as it goes, but
 * it silently turned a kernel VA into an MmCopyVirtualMemory call, and that
 * routine does not promise to validate a kernel source address the way it
 * probes a user one: for source == the system process and a kernel VA the copy
 * can proceed as a plain dereference in the caller's context, so an unmapped
 * kernel address faults in kernel mode with nothing to catch it.
 *
 * NOTHING HERE READS KERNEL VIRTUAL ADDRESSES FOR A PROCESS-READ REQUEST.
 * "Read another process's address space" has no meaning for the shared kernel
 * half -- the bytes are identical in every process, so there is no cross-process
 * semantic to preserve, and the only outcomes of trying are a fault or a
 * pointless copy. Refusing is the honest answer, and it is the answer that
 * cannot bugcheck.
 *
 * The refusal is a status, not a bugcheck, and it names which case it was.
 */
static NTSTATUS api_read(PEPROCESS proc, uint64_t va, void *buf, SIZE_T len,
                         SIZE_T *done) {
    SIZE_T copied = 0;
    NTSTATUS st;

    if (done)
        *done = 0;
    if (!buf || !len)
        return STATUS_INVALID_PARAMETER;
    /* The kernel half is shared, not per-process. See the note above: this is
     * the 0x50 that this function used to manufacture. */
    if (va >= 0xFFFF800000000000ULL) {
        InterlockedIncrement64(&g_api_fail);
        return STATUS_INVALID_PARAMETER;
    }
    st = MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)va,
                                      IoGetCurrentProcess(), buf, len,
                                      KernelMode, &copied);
    if (done)
        *done = copied;
    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_api_fail);
        return st;
    }
    InterlockedIncrement64(&g_api_reads);
    return STATUS_SUCCESS;
}

static NTSTATUS api_write(PEPROCESS proc, uint64_t va, const void *buf, SIZE_T len,
                          SIZE_T *done) {
    SIZE_T copied = 0;
    NTSTATUS st;

    if (done)
        *done = 0;
    if (!buf || !len)
        return STATUS_INVALID_PARAMETER;
    /* 9.734: same refusal as api_read, and it matters MORE here. Writing into
     * the shared kernel half on behalf of a per-process request would let a
     * caller scribble on every process's view of the kernel through a path whose
     * only stated purpose is modifying one process. The read side of this bug
     * produced two bugchecks; the write side would have produced corrupted
     * kernel state instead of a dump, which is worse. */
    if (va >= 0xFFFF800000000000ULL) {
        InterlockedIncrement64(&g_api_fail);
        return STATUS_INVALID_PARAMETER;
    }
    st = MmCopyVirtualMemory(IoGetCurrentProcess(), (PVOID)buf,
                                      proc, (PVOID)(ULONG_PTR)va, len,
                                      KernelMode, &copied);
    if (done)
        *done = copied;
    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_api_fail);
        return st;
    }
    InterlockedIncrement64(&g_api_writes);
    return STATUS_SUCCESS;
}

/*
 * 9.365: NAMED INITIALIZERS, so the member mapping cannot drift.
 *
 * The positional form — { "api", api_read, api_write } — ties the meaning of each
 * function to its POSITION in the struct declaration. Reorder the struct and the
 * table silently swaps read and write; nothing in the language catches it, and the
 * static check that resolves pointer-table targets had to re-derive the order from
 * the declaration to compensate (and fell back to "check every member" when it
 * could not).
 *
 * Naming each member removes the coupling at the source: the initialiser states
 * which function is which, a reorder changes nothing, and the checker can read the
 * mapping directly instead of inferring it. Belt and braces is not the point —
 * the point is that the wrong answer is no longer expressible.
 */
const yghv_mem_engine_ops_t g_yghv_engine_api = {
    .name  = "api",
    .read  = api_read,
    .write = api_write
};

/* ===================== Engine B: page-table + physical ================= */

/*
 * Resolve and read/write one page at a time.
 *
 * A request may span pages, so loop; within a page the offset is carried
 * into the physical address. Each iteration re-walks, which is correct even
 * if the mapping changes between pages.
 *
 * Reads use MmCopyMemory (DISPATCH-safe). Writes go through MmMapIoSpace,
 * which needs PASSIVE_LEVEL — so an Engine B write from the island is not
 * allowed and returns STATUS_INVALID_DEVICE_STATE.
 */
static NTSTATUS pte_read(PEPROCESS proc, uint64_t va, void *buf, SIZE_T len,
                         SIZE_T *done) {
    uint64_t cr3;
    SIZE_T off = 0;
    uint8_t *dst = (uint8_t *)buf;

    if (done)
        *done = 0;
    if (!proc || !buf || !len)
        return STATUS_INVALID_PARAMETER;

    cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);   /* KPROCESS.DTB */
    if (!cr3)
        return STATUS_INVALID_PARAMETER;

    while (off < len) {
        uint64_t cur = va + off;
        uint64_t page_left = 0x1000 - (cur & 0xFFF);
        SIZE_T chunk = (SIZE_T)((len - off) < page_left ? (len - off) : page_left);
        yghv_pte_info_t pi;

        RtlZeroMemory(&pi, sizeof(pi));
        if (!yghv_pte_walk(cr3, cur, &pi) || !pi.pa) {
            InterlockedIncrement64(&g_pte_fail);
            if (done)
                *done = off;
            return STATUS_NOT_FOUND;      /* not present -> caller may fall back */
        }

        /* Phase 2b: when the self-map window is up we can read the frame with
         * a plain load instead of an MmCopyMemory call. Falls through to the
         * API path when the window is unavailable, so behaviour is identical
         * from the caller's point of view. */
        if (yghv_selfmap_ready() && yghv_selfmap_read(pi.pa, dst + off, chunk)) {
            off += chunk;
            continue;
        }
        if (!yghv_pa_read(pi.pa, dst + off, chunk)) {
            InterlockedIncrement64(&g_pte_fail);
            if (done)
                *done = off;
            return STATUS_UNSUCCESSFUL;
        }
        off += chunk;
    }

    InterlockedIncrement64(&g_pte_reads);
    if (done)
        *done = off;
    return STATUS_SUCCESS;
}

static NTSTATUS pte_write(PEPROCESS proc, uint64_t va, const void *buf, SIZE_T len,
                          SIZE_T *done) {
    uint64_t cr3;
    SIZE_T off = 0;
    const uint8_t *src = (const uint8_t *)buf;

    if (done)
        *done = 0;
    if (!proc || !buf || !len)
        return STATUS_INVALID_PARAMETER;

    /* MmMapLockedPagesSpecifyCache needs PASSIVE_LEVEL, NOT enabled APCs.
     *
     * The first version tested KeAreApcsDisabled() and rejected every write:
     * an IOCTL dispatch runs with APCs disabled (normal for a dispatch
     * routine), so that predicate is TRUE there even though the IRQL is
     * PASSIVE and mapping is perfectly legal — measured as B-wfail irql=1
     * with pte writes stuck at 0 and every write silently falling back to A.
     * KeGetCurrentIrql() is not usable either (this toolchain lowers it to
     * __readcr8, which the WDK km libs do not export for this target).
     *
     * KeAreAllApcsDisabled() is TRUE only when the IRQL is actually at or
     * above APC_LEVEL (raised), not merely when the thread has APCs disabled,
     * so it is the correct probe here. */
    if (KeAreAllApcsDisabled()) {
        InterlockedIncrement64(&g_pte_wfail_irql);
        return STATUS_INVALID_DEVICE_STATE;
    }

    cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);
    if (!cr3) {
        InterlockedIncrement64(&g_pte_wfail_walk);   /* no CR3 -> cannot walk */
        return STATUS_INVALID_PARAMETER;
    }

    while (off < len) {
        uint64_t cur = va + off;
        uint64_t page_left = 0x1000 - (cur & 0xFFF);
        SIZE_T chunk = (SIZE_T)((len - off) < page_left ? (len - off) : page_left);
        yghv_pte_info_t pi;

        RtlZeroMemory(&pi, sizeof(pi));
        if (!yghv_pte_walk(cr3, cur, &pi) || !pi.pa) {
            InterlockedIncrement64(&g_pte_wfail_walk);
            InterlockedIncrement64(&g_pte_fail);
            if (done)
                *done = off;
            return STATUS_NOT_FOUND;
        }

        /*
         * Tier 4.4 (2026-10-17): refuse to write a breakpoint-guarded frame.
         *
         * A breakpoint revokes the page's NPT write permission. Measurement
         * (five crashes: 0x3B x4, 0x50 x1) showed that OUR OWN engine writing
         * that frame then fails hard, on both storage strategies we have —
         * MDL mapping and the kernel direct map. The faulting store is inside
         * yghv_pa_write, with the destination being the mapping itself.
         *
         * Declining is correct here. A breakpoint exists to OBSERVE the guest;
         * writing through it was never part of the feature — it was a mistake
         * in the first test script, and it is what took the machine down.
         *
         * Returning STATUS_ACCESS_DENIED gives the caller a clear answer
         * instead of a bugcheck.
         */
        if (yghv_bp_is_armed(pi.pa)) {
            InterlockedIncrement64(&g_pte_wfail_bp);
            InterlockedIncrement64(&g_pte_fail);
            if (done)
                *done = off;
            return STATUS_ACCESS_DENIED;
        }

        /*
         * 9.719: same refusal for a page the protect subsystem has armed.
         *
         * FOUR ATTEMPTS TO GET THIS RIGHT, and the three that failed all failed the
         * same way: they asked g_protect. Locked lookup, lock-free lookup, owner-span
         * helper -- each one hung the machine on a write, and each hang cost a reboot
         * because the ioctl never completed and DriverUnload then waited forever.
         *
         * yghv_protect_pa_is_armed() reads a standalone array that no other path
         * takes a lock for and that no NPT mapping covers. That is the whole trick:
         * the check must not live inside the thing it checks.
         */
        if (yghv_protect_pa_is_armed(pi.pa)) {
            InterlockedIncrement64(&g_pte_wfail_bp);
            InterlockedIncrement64(&g_pte_fail);
            if (done)
                *done = off;
            return STATUS_ACCESS_DENIED;
        }

        /* Phase 2b: same for writes — the window makes it a plain store. */
        if (yghv_selfmap_ready() && yghv_selfmap_write(pi.pa, src + off, chunk)) {
            off += chunk;
            continue;
        }
        /* Phase 7 (2.3): go through the cooperative path. If this frame is
         * under the sync guard, the guard is told the change is deliberate
         * and refreshes its baseline — otherwise its next poll would see
         * drift and roll our write back. For an unguarded frame this is just
         * a plain physical write. */
        if (!yghv_coop_write(pi.pa, src + off, chunk)) {
            InterlockedIncrement64(&g_pte_wfail_pa);
            InterlockedIncrement64(&g_pte_fail);
            if (done)
                *done = off;
            return STATUS_UNSUCCESSFUL;
        }
        off += chunk;
    }

    InterlockedIncrement64(&g_pte_writes);
    if (done)
        *done = off;
    return STATUS_SUCCESS;
}

/* 9.365: named for the same reason as g_yghv_engine_api above. */
const yghv_mem_engine_ops_t g_yghv_engine_pte = {
    .name  = "pte",
    .read  = pte_read,
    .write = pte_write
};

/* ===================== selection ====================================== */

void yghv_mem_engine_set(yghv_engine_t e) {
    if (e > YGHV_ENGINE_PTE)
        e = YGHV_ENGINE_AUTO;
    InterlockedExchange(&g_engine_sel, (LONG)e);
}

yghv_engine_t yghv_mem_engine_get(void) {
    return (yghv_engine_t)InterlockedCompareExchange(&g_engine_sel, 0, 0);
}

/*
 * Auto rules:
 *   - explicit selection wins
 *   - system-space VA (top half) -> A (B has no advantage there)
 *   - a request crossing a page boundary -> A (one call vs several walks)
 *   - a page the walk cannot resolve -> A (it can fault the page in)
 *   - otherwise -> B
 */
yghv_engine_t yghv_mem_auto_pick(PEPROCESS proc, uint64_t va, SIZE_T len) {
    yghv_engine_t sel = yghv_mem_engine_get();
    uint64_t cr3;
    yghv_pte_info_t pi;

    if (sel == YGHV_ENGINE_API || sel == YGHV_ENGINE_PTE)
        return sel;
    /* Selfmap is Engine B with a different transfer primitive. If the window
     * is not up, fall back to plain B so the request still succeeds and the
     * caller's chosen semantic (walk + physical frame) is preserved. */
    if (sel == YGHV_ENGINE_PTE_SELFMAP)
        return yghv_selfmap_ready() ? YGHV_ENGINE_PTE_SELFMAP : YGHV_ENGINE_PTE;

    if (!proc)
        return YGHV_ENGINE_API;

    /* Kernel VA: Engine B would have to walk the kernel CR3; no benefit. */
    if (va >= 0xFFFF800000000000ULL) {
        InterlockedIncrement64(&g_auto_api);
        return YGHV_ENGINE_API;
    }

    /* Crossing a page boundary: A does it in one call. */
    if (((va & 0xFFF) + len) > 0x1000) {
        InterlockedIncrement64(&g_auto_api);
        return YGHV_ENGINE_API;
    }

    cr3 = *(volatile uint64_t *)((uint8_t *)proc + 0x028);
    RtlZeroMemory(&pi, sizeof(pi));
    if (!cr3 || !yghv_pte_walk(cr3, va, &pi) || !pi.pa) {
        /* Not present (swapped out / demand-zero): only A can fault it in. */
        InterlockedIncrement64(&g_auto_api);
        return YGHV_ENGINE_API;
    }

    InterlockedIncrement64(&g_auto_pte);
    return YGHV_ENGINE_PTE;
}

/* ===================== unified entry ================================== */

NTSTATUS yghv_mem_read(PEPROCESS proc, uint64_t va, void *buf, SIZE_T len,
                       SIZE_T *done, yghv_engine_t *used) {
    yghv_engine_t e = yghv_mem_auto_pick(proc, va, len);
    NTSTATUS st;

    if (e == YGHV_ENGINE_PTE || e == YGHV_ENGINE_PTE_SELFMAP) {
        st = g_yghv_engine_pte.read(proc, va, buf, len, done);
        if (NT_SUCCESS(st)) {
            if (used) *used = e;
            return st;
        }
        /* B could not do it — A handles faults and COW. */
        InterlockedIncrement64(&g_fallbacks);
    }

    st = g_yghv_engine_api.read(proc, va, buf, len, done);
    if (used) *used = YGHV_ENGINE_API;
    return st;
}

NTSTATUS yghv_mem_write(PEPROCESS proc, uint64_t va, const void *buf, SIZE_T len,
                        SIZE_T *done, yghv_engine_t *used) {
    yghv_engine_t e = yghv_mem_auto_pick(proc, va, len);
    NTSTATUS st;

    if (e == YGHV_ENGINE_PTE || e == YGHV_ENGINE_PTE_SELFMAP) {
        st = g_yghv_engine_pte.write(proc, va, buf, len, done);
        if (NT_SUCCESS(st)) {
            if (used) *used = e;
            return st;
        }
        InterlockedIncrement64(&g_fallbacks);
    }

    st = g_yghv_engine_api.write(proc, va, buf, len, done);
    if (used) *used = YGHV_ENGINE_API;
    return st;
}

/* ===================== typed sizes ==================================== */

uint32_t yghv_mem_type_size(uint32_t type) {
    switch (type) {
    case YGHV_T_U8:  case YGHV_T_I8:  return 1;
    case YGHV_T_U16: case YGHV_T_I16: return 2;
    case YGHV_T_U32: case YGHV_T_I32: case YGHV_T_F32: return 4;
    case YGHV_T_U64: case YGHV_T_I64: case YGHV_T_F64: return 8;
    case YGHV_T_VEC3: return 12;
    case YGHV_T_MAT4: return 64;
    default: return 0;   /* strings and bytes are caller-sized */
    }
}

void yghv_mem_stats_get(yghv_mem_stats_t *out) {
    if (!out)
        return;
    out->api_reads   = (uint64_t)InterlockedCompareExchange64(&g_api_reads, 0, 0);
    out->api_writes  = (uint64_t)InterlockedCompareExchange64(&g_api_writes, 0, 0);
    out->api_fail    = (uint64_t)InterlockedCompareExchange64(&g_api_fail, 0, 0);
    out->pte_reads   = (uint64_t)InterlockedCompareExchange64(&g_pte_reads, 0, 0);
    out->pte_writes  = (uint64_t)InterlockedCompareExchange64(&g_pte_writes, 0, 0);
    out->pte_fail    = (uint64_t)InterlockedCompareExchange64(&g_pte_fail, 0, 0);
    out->fallbacks   = (uint64_t)InterlockedCompareExchange64(&g_fallbacks, 0, 0);
    out->auto_choices_api = (uint64_t)InterlockedCompareExchange64(&g_auto_api, 0, 0);
    out->auto_choices_pte = (uint64_t)InterlockedCompareExchange64(&g_auto_pte, 0, 0);
    out->pte_wfail_irql = (uint64_t)InterlockedCompareExchange64(&g_pte_wfail_irql, 0, 0);
    out->pte_wfail_walk = (uint64_t)InterlockedCompareExchange64(&g_pte_wfail_walk, 0, 0);
    out->pte_wfail_pa   = (uint64_t)InterlockedCompareExchange64(&g_pte_wfail_pa, 0, 0);
}

void yghv_mem_stats_reset(void) {
    InterlockedExchange64(&g_api_reads, 0);
    InterlockedExchange64(&g_api_writes, 0);
    InterlockedExchange64(&g_api_fail, 0);
    InterlockedExchange64(&g_pte_reads, 0);
    InterlockedExchange64(&g_pte_writes, 0);
    InterlockedExchange64(&g_pte_fail, 0);
    InterlockedExchange64(&g_fallbacks, 0);
    InterlockedExchange64(&g_auto_api, 0);
    InterlockedExchange64(&g_auto_pte, 0);
    InterlockedExchange64(&g_pte_wfail_irql, 0);
    InterlockedExchange64(&g_pte_wfail_walk, 0);
    InterlockedExchange64(&g_pte_wfail_pa, 0);
}
