/*!
    @file       SimpleSvm.cpp

    @brief      All C code.

    @author     Satoshi Tanda

    @copyright  Copyright (c) 2017-2020, Satoshi Tanda. All rights reserved.
 */
#define POOL_NX_OPTIN   1
#include "common/npt.h"
#include "common/yghv_cr_decode.h"   /* ARCH-02b pure CR-write decode core */
/* 9.375 (Tier 9.1): device-free control channel. Included here rather than via a
 * common header because this file has its own include scheme (see the note in
 * mem_bp.c: pulling <ntddk.h> in the wrong order redefines PEPROCESS). */
#include "common/yghv_channel.h"
#include "yghv_hv.hpp"

#include <intrin.h>
#include <ntifs.h>
#include <stdarg.h>

/* 9.443: the 206 guest stub, defined in yghv_hv_x64.asm.
 *
 * Declared at file scope because extern "C" cannot be spelled inside a block.
 * This is the guest the 206 line runs: a loop whose only intercepted instruction
 * is `vmmcall`, so the handler gets a vote on every iteration and can end the
 * guest at a point we chose. See the long note at the stub itself. */
extern "C" void YghvHvGuestStub(VOID);

/*
 * 9.444: the exit thunk. Defined in yghv_hv_x64.asm; it only does `ret`,
 * and it must be entered with RSP already pointing at the thread's real stack.
 * See the long note at the thunk for why a C function cannot be the exit target.
 */
extern "C" void YghvHvLeaveToHost(VOID);

/*
 * 9.588 (P1-1): write one physical debug-address register.
 *
 *   YghvHvWriteDr(UINT32 slot, UINT64 value)   slot 0..3 -> DR0..DR3
 *
 * Defined in yghv_hv_x64.asm because MSVC has no __writedrN intrinsic
 * and x64 has no inline asm. SVM keeps Dr7/Dr6 in the VMCB but keeps NO Dr0-Dr3
 * there, so the breakpoint ADDRESSES have to live in the real registers; only
 * the enable/kind bits can travel in the VMCB.
 */
extern "C" void YghvHvWriteDr(UINT32 slot, UINT64 value);

/*
 * 9.443: per-core VMRUN threads.
 *
 * Each core gets its own system thread (see YghvHvCoreThread). These hold the thread
 * handles and the started/exited counts, so DriverUnload can report how many were
 * started and wait for how many have genuinely left the guest.
 *
 * SVM206_MAX_THREADS is generous: this machine has 12 cores, and the array costs
 * 64 * 8 = 512 bytes. Sizing it to the hardware would make the driver's behaviour
 * depend on the build machine, which is exactly the kind of assumption this tree
 * has already paid for.
 *
 * Declared HERE, at the top, because the exit path needs the limit and the counter.
 */
#define SVM206_MAX_THREADS 64
/*
 * DEF-06: per-core lifecycle state, shared between the creating thread
 * (SvVirtualizeAllProcessors), the core thread (YghvHvCoreThread) and the
 * core itself (SvVirtualizeProcessor). Indexed by processor index, which is
 * also the bit position used for affinity.
 */
#define YGHV_CORE_ABSENT    0
#define YGHV_CORE_CREATED   1
#define YGHV_CORE_PREPARED  2
#define YGHV_CORE_RUNNING   3
#define YGHV_CORE_EXITED    4
#define YGHV_CORE_FAILED    5
static HANDLE g_yghv_hvCoreThreads[SVM206_MAX_THREADS] = { 0 };
static PVOID g_yghv_hvCoreCtx[SVM206_MAX_THREADS] = { 0 };
/* Current processor -> context of the thread that is running SvVirtualizeProcessor
 * on it, so the state can live in ctx->State and never be indexed by a number
 * that may differ from the loop index. */
static PVOID g_yghv_hvCoreActiveCtx[SVM206_MAX_THREADS] = { 0 };
static volatile LONG g_yghv_hvCoresStarted = 0;
static void yghv_hv_core_state_cur(LONG state);
/*
 * 9.555: the ASM half of the exit path needs to increment this.
 *
 * YghvHvLeaveToHost terminates the thread from Assembly with
 * `call PsTerminateSystemThread`, so control never returns to YghvHvCoreThread
 * line 6737 where this counter is otherwise incremented. The unload waiter in
 * main.c compares it against the core count, so it was never satisfied and
 * every unload burned its whole budget (~4 s, measured).
 *
 * A non-static alias rather than making the static non-static: the ASM gets a
 * name without the two views drifting apart.
 *
 * 9.566: the old static (g_yghv_hvCoresExited) is DELETED, not kept. 9.557 found it
 * had zero writers and zero readers and left it in place with a DEAD label; a
 * variable that no longer exists cannot be read by mistake later, and a stale
 * comment cannot cite it either. Deletion is the fix; labelling was a delay.
 */
extern "C" { volatile LONG g_yghv_hvCoresExitedAsm = 0; }

/*
 * 9.445: WHERE THE EXIT STACK POINTER COMES FROM - AND WHY NOTHING HERE TRACKS IT.
 *
 * Four earlier attempts each maintained some piece of state to reconstruct the
 * thread's real stack on exit: a driver-allocated stack, a compiler intrinsic, a
 * global array indexed by core, a value handed through an entry trampoline. Each was
 * wrong in a different way (0x1E / 0x0E / 0x50 / 0xF7).
 *
 * None of it is needed. YghvHvLaunchVm captures RSP with one instruction before its
 * `mov rsp, rcx` switches stacks, and stores it in GuestVmcb.ControlArea.HostExitRsp.
 * That register value is the thread's own stack at the call - no reconstruction, no
 * index, no ordering question. So there is no bookkeeping to keep in this file.
 */

//
// 9.246 step206-B seams (both gated; with the gates OFF this file is the
// 206-A baseline verbatim). YGHV_206B_GNPT: take the nested page table root
// from YuanGuardHV's own NPT manager (g_npt) instead of building SimpleSvm's
// private 1TB identity map, so protection semantics (NPF perm/split/exclude)
// apply to the guest. YGHV_206B_COEXIST: main.c dispatches us AFTER its full
// init sequence, so yghv's svm_core/npt state exists when we virtualize.
//
#if defined(YGHV_206B_GNPT)
extern "C" {
typedef struct { UINT64 pml4_pa; void *pml4_va; UINT64 total_mapped_pages; UINT64 total_mapped_2mb_pages; } yghv_npt_mgr_t;
extern yghv_npt_mgr_t g_npt;
}
#if !defined(YGHV_206B_COEXIST)
#error "YGHV_206B_GNPT requires YGHV_206B_COEXIST: g_npt is only initialized after yghv's init sequence; the early-dispatch (206-A) path would run with NCr3=0"
#endif
#endif

//
// 9.249 step206-C2: YuanGuardHV protection bridge (lock-free in-island NPF
// verdict + page re-arm), plus a last-hit record for the control plane to
// query. These are YGHV functions (protect.c); the vendored file keeps its
// own include set, so re-declare the two entry points here with C linkage.
// Ordinals match protect.h's yghv_npf_result_t: 0=NONE, 1=ALLOW, 2=DENY.
//
extern "C" {
// ordinals match protect.h's yghv_npf_result_t: 0=NONE, 1=ALLOW, 2=DENY
int yghv_protect_on_npf_write_bare(UINT64 guest_cr3, UINT32 cpl,
                                   UINT64 gpa, UINT64 *rearm_gpa, int *flip);
int yghv_protect_arm_page_bare(UINT64 gpa);
void *yghv_protect_find_page_bare(UINT64 gpa);
int yghv_protect_fake_bare(UINT64 gpa, UINT64 *rearm_out);
void yghv_protect_fake_restore(UINT64 gpa);
void yghv_protect_fake_invpga_armeds(UINT32 asid);
LONG yghv_protect_fake_alt_active(void);   /* 9.289 C6.1 */
void SvInvlpgaByVa(UINT64 gva, UINT32 asid);         // asm helper
UINT64 yghv_protect_fake_alt_pa(void);
/* Tier 4.1: split-view NPT selection (island-safe, no calls). */
extern UINT64 yghv_view_pick_ncr3(UINT64 guest_cr3);
extern UINT64 yghv_view_alt_pa(void);
extern UINT64 yghv_view_main_pa(void);
/* Tier 4.6: NPF watchpoints (island-safe). */
extern int  yghv_watch_match(UINT64 gpa, UINT32 kind);
extern void yghv_watch_record(UINT64 cr3, UINT64 rip, UINT64 gpa, UINT32 kind, UINT32 cpl);
/* Tier 4.4: instruction-level breakpoints (returns 1 = take the ALLOW path). */
extern int yghv_bp_on_npf(UINT64 gpa, UINT64 rip, UINT32 kind, UINT32 cpl, UINT64 cr3);
/* Tier 7.1 (9.336): a page we hid from the guest - never restore it. */
extern int yghv_guard_is_hidden(UINT64 gpa);
/* Tier 7.1 (9.343): hide-our-own-tables support. */
extern int yghv_guard_fault_is_ours(UINT64 rip, UINT32 cpl);
/* Tier 7.4 (9.343): exit-latency self-measurement. */
extern void yghv_sentry_exit_begin(UINT64 tsc);
extern void yghv_sentry_exit_end(UINT64 tsc);
/*
 * 9.366 (Tier 7.5): escape recording — every rejected guest input, with context.
 * Island-safe by construction (counters only; see yghv_sentry.c).
 */
extern void yghv_sentry_escape(UINT32 kind, UINT64 detail, UINT64 a, UINT64 b);
/* Kinds, mirroring common/yghv_sentry.h (the vendored file keeps its own
 * include set, so re-state the ordinals here exactly as the enum declares them). */
#define YGHV_ESC_MSR_INDEX   0
#define YGHV_ESC_IO_PORT     1
#define YGHV_ESC_CR_VALUE    2
#define YGHV_ESC_VMCB_FIELD  3
#define YGHV_ESC_IOCTL_ARG   4
#define YGHV_ESC_GPA_GUARD   5
/*
 * 9.366 (Tier 7.6): the intercept inventory, filled from where it is armed.
 * PASSIVE-only; called from SvPrepareForVirtualization, which is where the mask
 * is actually set.
 *
 * 9.368 (A2): the FUNCTION that filled it (yghv_sentry_surface_arm_intercepts)
 * is gone — it carried a hand-written list of nine names, which is exactly the
 * two-places-must-agree shape this project keeps finding. The inventory is now
 * derived from the mask on the spot (SvArmSurfaceFromMask below), so this file
 * still needs the two sentry entry points but no longer needs the one that
 * guessed.
 */
extern int  yghv_sentry_surface_armed(void);
extern int  yghv_sentry_surface_add(const char *name);
extern void yghv_sentry_surface_mark_armed(void);

extern int  yghv_sentry_surface_armed(void);
extern int yghv_guard_remap_bare(UINT64 gpa);
extern int yghv_guard_reopen_bare(UINT64 gpa);
/* 9.350: re-hide using the entry's recorded mechanism. */
extern int yghv_guard_rehide_bare(UINT64 gpa);
/* 2026-12-26: hide-module write redirect: a guest store to a hidden page is served
 * by a private writable sink for one instruction; #DB zeroes the sink and puts
 * the read-only zero-page leaf back. Island-safe (lock-free, no allocation). */
extern int yghv_hide_write_fault_bare(UINT64 gpa);
extern int yghv_hide_rehide_bare(UINT64 gpa);
extern int yghv_guard_decoy_bare(UINT64 gpa);
extern int yghv_guard_hiding_armed(void);
extern int yghv_guard_decoy_ready(void);
extern UINT64 yghv_guard_decoy_pa(void);
extern int yghv_protect_npt_remap_flags(UINT64 gpa, UINT64 spa, int use_alt, UINT64 flags);
/* Tier 4.4: re-arm an instruction-level breakpoint page (PASSIVE). */
extern int yghv_bp_rearm_bare(UINT64 gpa);
/* 9.672: the re-arm path asks the breakpoint table whether it still owns the
 * page before revoking WRITE on it (see mem_bp.c's yghv_bp_owns_page). */
extern int yghv_bp_owns_page(UINT64 gpa);
/* Tier 4.4: change one page's NPT permission (PASSIVE). */
extern int yghv_protect_npt_set_perm(UINT64 gpa, UINT64 perm);
/* Tier 4.4 (9.327, INT3 mode): #BP handling + the byte we displaced. */
extern int yghv_bp_on_int3(UINT64 va, UINT32 cpl, UINT64 cr3, UINT64 gpa_seen);
extern int yghv_bp_int3_orig(UINT64 va, UINT8 *out);
/* 9.680: the arm-time gpa, used when the live walk in the exit fails. */
extern int yghv_bp_int3_gpa(UINT64 va, UINT64 *out);
extern void yghv_bp_translate_miss(void);
extern void yghv_bp_translate_arm_gpa(UINT64 gpa);
/* 9.373: island-safe shadow switch (leaf write only). */
extern int yghv_bp_shadow_switch(UINT64 gpa, int to_shadow);
/*
 * 9.676: one integer per step, so a crash inside the island still says where.
 * Nothing in here can write a file: the trace log is flushed from PASSIVE and
 * the machine is gone first. Kernel memory is not lost, though - a bugcheck
 * writes all of it to MEMORY.DMP, and mem_bp.c keeps the value at a fixed
 * symbol. After a hang, read it with cdb: image base + (symbol RVA). Stage
 * numbers are spelled out where they are set, below.
 */
extern void yghv_bp_island_stage(int stage);
/* Tier 4.4 (9.327, DR mode): which breakpoint fired, per DR6. */
extern int yghv_bp_on_dr(UINT64 dr6, UINT64 rip, UINT32 cpl, UINT64 cr3);
/* 9.588: the DR7 + addresses mem_bp wants programmed (see mem_bp.c). */
extern int yghv_bp_dr_snapshot(uint64_t *dr7_out, uint64_t *addr_out);
/* 9.588: kinds owning a DR slot, so the #DB handler can tell an execution
 * breakpoint (fault, needs RF) from a data one (trap, consuming is enough). */
extern int yghv_bp_dr_slot_at(int idx);
extern uint32_t yghv_bp_dr_kinds_at(int idx);
/* Physical write, used to restore/patch the instruction byte. */
extern int yghv_pa_write(UINT64 pa, const void *src, size_t len);
/* 9.571: physical reads for the forced-devirtualization walk (mem_pa.h). */
extern int yghv_pa_read_u64(uint64_t pa, uint64_t *out);
extern int yghv_pa_write_u64(uint64_t pa, uint64_t value);
/* 9.571: clear SVME in every live VMCB; declared here because the definition sits
 * far below its only caller (YghvHvCoopUnload). */
extern "C" ULONG yghv_hv_force_devirtualize(VOID);
extern UINT64 yghv_protect_fake_main_pa(void);
extern void yghv_protect_reopen_page_bare(UINT64 gpa);
/* 9.673: heal without asking a subsystem that does not own the page. */
extern void yghv_protect_heal_page_bare(UINT64 gpa);
extern UINT64 yghv_protect_guest_va_to_pa(UINT64 cr3, UINT64 va);
extern UINT64 yghv_protect_control_walk_gpa(void);
/* 9.297 (A'): runtime TLB-flush strategy for the fake path (see protect.c).
 * plan() returns the TlbControl value; *use_invlpga says whether to INVLPGA. */
int yghv_protect_fake_tlb_plan(int *use_invlpga);
int yghv_protect_fake_tlb_get(void);
int yghv_protect_fake_reopen_main(UINT64 gpa);
}
static volatile UINT64 g_yghv_hvLastProtectHit = 0;
/* 9.258 (206-C3): control-plane read of the last protection verdict hit. */
extern "C" UINT64 yghv_hv_last_hit(void) { return g_yghv_hvLastProtectHit; }
// 9.251: DENY telemetry ring (cr3/gpa/cpl triplets, island-memory only).
// Flushed to progress.log by the yghv DriverUnload path AFTER YghvHvCoopUnload
// (bare-metal context, file I/O safe).
extern "C" void yghv_trace(const char *msg);
extern "C" void yghv_trace_u64(const char *label, UINT64 v);
/* 9.578: the two declarations above are what the P0-2 logging call uses.
 * They already existed at file scope - an `extern "C"` inside a function body is
 * a C2598 (linkage specification must be at global scope), which is what the
 * first version of that change hit. */static volatile UINT64 g_yghv_hvDenyLog[192] = { 0 };
static volatile ULONG g_yghv_hvDenyIdx = 0;
/* 9.252: NPF-entry telemetry (write-fault NPFs reaching the handler) */
static volatile UINT64 g_yghv_hvNpfLog[96] = { 0 };
static volatile ULONG g_yghv_hvNpfIdx = 0;
/* 9.255: verdict ring — (gpa, vr|TF<<3) per write-NPF verdict. The deny ring
 * only records DENYs and c11/c12 left the ALLOW aftermath invisible; this
 * records EVERY verdict so the ALLOW/#DB window becomes observable. */
static volatile UINT64 g_yghv_hvVrLog[64] = { 0 };
static volatile ULONG g_yghv_hvVrIdx = 0;
/* 9.255: #DB ring — (rip, rearmSlot, rflags); 9.258: + DR6 (4-tuple, cap 8)
 * to identify WHY the c14 run saw 3 #DBs per round (BS vs breakpoint bits). */
static volatile UINT64 g_yghv_hvDbgLog[128] = { 0 };
static volatile ULONG g_yghv_hvDbgIdx = 0;
extern "C" void yghv_hv_flush_deny_log(void) {
    /* 9.252: NPF-entry records (write faults reaching the handler) — dumps
     * even when DENY was never taken (find_page-miss path). */
    if (g_yghv_hvNpfIdx == 0)
        yghv_trace("hv npf-log empty");
    else {
        yghv_trace_u64("hv npf count", (UINT64)g_yghv_hvNpfIdx);
        for (ULONG q = 0; q < g_yghv_hvNpfIdx && q < 32; q++) {
            yghv_trace_u64("hv npf cr3", g_yghv_hvNpfLog[q * 3]);
            yghv_trace_u64("hv npf gpa", g_yghv_hvNpfLog[q * 3 + 1]);
            yghv_trace_u64("hv npf cpl", g_yghv_hvNpfLog[q * 3 + 2]);
        }
        g_yghv_hvNpfIdx = 0;
    }
    /* 9.255: verdict records */
    if (g_yghv_hvVrIdx == 0)
        yghv_trace("hv vr-log empty");
    else {
        /*
         * 9.448c: THIS LOOP HAD NO ARRAY-BOUND GUARD AT ALL.
         *
         * `q * 2 < g_yghv_hvVrIdx` was the only condition, so a corrupted or
         * over-counted index walked off the end of g_yghv_hvVrLog with no second
         * check. Bounding it by sizeof() - rather than by a number that happens
         * to match today - is what keeps the next resizing from reintroducing the
         * 0x1E this step exists to fix.
         */
        const ULONG entries = InterlockedCompareExchange(
            (volatile LONG *)&g_yghv_hvVrIdx, 0, 0);
        const ULONG slots = (ULONG)(sizeof(g_yghv_hvVrLog) / sizeof(g_yghv_hvVrLog[0]));
        ULONG q, qmax;

        yghv_trace_u64("hv vr count", (UINT64)entries);
        qmax = (entries / 2 < slots / 2) ? entries / 2 : slots / 2;

        for (q = 0; q < qmax; q++) {
            yghv_trace_u64("hv vr gpa", g_yghv_hvVrLog[q * 2]);
            yghv_trace_u64("hv vr verdict", g_yghv_hvVrLog[q * 2 + 1]);
        }
        g_yghv_hvVrIdx = 0;
    }
    /* 9.255: #DB handler hits; 9.258: +DR6 */
    if (g_yghv_hvDbgIdx == 0)
        yghv_trace("hv dbg-log empty");
    else {
        const ULONG entries = InterlockedCompareExchange(
            (volatile LONG *)&g_yghv_hvDbgIdx, 0, 0);
        const ULONG slots = (ULONG)(sizeof(g_yghv_hvDbgLog) / sizeof(g_yghv_hvDbgLog[0]));
        ULONG q, qmax;

        yghv_trace_u64("hv dbg count", (UINT64)entries);
        qmax = (entries / 4 < slots / 4) ? entries / 4 : slots / 4;

        for (q = 0; q < qmax; q++) {
            yghv_trace_u64("hv dbg rip", g_yghv_hvDbgLog[q * 4]);
            yghv_trace_u64("hv dbg rearm", g_yghv_hvDbgLog[q * 4 + 1]);
            yghv_trace_u64("hv dbg rflags", g_yghv_hvDbgLog[q * 4 + 2]);
            yghv_trace_u64("hv dbg dr6", g_yghv_hvDbgLog[q * 4 + 3]);
        }
        g_yghv_hvDbgIdx = 0;
    }
    if (g_yghv_hvDenyIdx == 0) {
        yghv_trace("hv deny-log empty");
        return;
    }
    /*
     * 9.448c: SNAPSHOT THE INDEX ONCE, AND BOUND IT BY THE ARRAY, NOT BY A
     * CONSTANT THAT HAPPENS TO MATCH IT TODAY.
     *
     * Two separate defects lived in the loop that follows:
     *
     *  1. `q * 6 < g_yghv_hvDenyIdx` re-reads a volatile that other cores are
     *     still incrementing, so the bound moves while the loop runs.
     *  2. `q < 32` was the real guard, and 32 is only right because 32*6 = 192
     *     equals the array size. Change the array and the guard is silently
     *     wrong - the kind of coupling a size expression removes.
     *
     * The crash this step fixes was NOT in this loop (the guard held), but this
     * loop is where the corrupt index became a faulting address, so it is the
     * one place a reader will look first. Making it depend on sizeof() means the
     * next person to resize the ring cannot reintroduce the fault here.
     */
    {
        const ULONG entries = InterlockedCompareExchange(
            (volatile LONG *)&g_yghv_hvDenyIdx, 0, 0);
        const ULONG slots = (ULONG)(sizeof(g_yghv_hvDenyLog) / sizeof(g_yghv_hvDenyLog[0]));
        ULONG q, qmax;

        yghv_trace_u64("hv deny count", (UINT64)entries);

        /* A torn/over-counted index must still not walk past the array. */
        qmax = (entries / 6 < slots / 6) ? entries / 6 : slots / 6;

        for (q = 0; q < qmax; q++) {
            yghv_trace_u64("hv deny cr3", g_yghv_hvDenyLog[q * 6]);
            yghv_trace_u64("hv deny gpa", g_yghv_hvDenyLog[q * 6 + 1]);
            yghv_trace_u64("hv deny cpl", g_yghv_hvDenyLog[q * 6 + 2]);
            yghv_trace_u64("hv deny gva", g_yghv_hvDenyLog[q * 6 + 3]);
            yghv_trace_u64("hv deny rip", g_yghv_hvDenyLog[q * 6 + 4]);
            yghv_trace_u64("hv deny aux", g_yghv_hvDenyLog[q * 6 + 5]);
        }
    }
    g_yghv_hvDenyIdx = 0;
}
// 9.250: the re-arm slot moved INTO the per-VCPU VMCB (ControlArea.GuestPaOfGhcb,
// repurposed — SEV-ES only, we are not SEV). The old machine-global
// g_yghv_hvRearmGpa raced when two cores had concurrent protected-write cycles.

// 9.250c: fatal-state record, stored per-VCPU in the VPD's Padding1..Reserved1
// pair is too small; instead we keep a small static record (one crash at a
// time is enough) AND the caller KeBugCheckEx's with the details, so the full
// dump carries everything. Pure memory, island-safe.
static volatile UINT64 g_yghv_hvFatal[4] = { 0 };
/* ARCH-02b: written once in SvVirtualizeAllProcessors (PASSIVE) before any
 * core thread starts; read-only on the VMEXIT path. Default 0 is fail-closed. */
static volatile UINT8 g_yghv_hvDecodeAssistSupported = 0;
static VOID HvRecordFatal(UINT64 exitcode, UINT64 rip, UINT64 extra) {
    g_yghv_hvFatal[0] = 0x3156433252505653ULL; /* 'SVPR2CV1' */
    g_yghv_hvFatal[1] = exitcode;
    g_yghv_hvFatal[2] = rip;
    g_yghv_hvFatal[3] = extra;
}

EXTERN_C DRIVER_INITIALIZE YghvHvEntry;
static DRIVER_UNLOAD SvDriverUnload;
static CALLBACK_FUNCTION SvPowerCallbackRoutine;

EXTERN_C
VOID
_sgdt (
    _Out_ PVOID Descriptor
    );

_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
DECLSPEC_NORETURN
EXTERN_C
VOID
NTAPI
YghvHvLaunchVm (
    _In_ PVOID HostRsp
    );

//
// x86-64 defined structures.
//

//
// See "2-Mbyte PML4E-Long Mode" and "2-Mbyte PDPE-Long Mode".
//
typedef struct _PML4_ENTRY_2MB
{
    union
    {
        UINT64 AsUInt64;
        struct
        {
            UINT64 Valid : 1;               // [0]
            UINT64 Write : 1;               // [1]
            UINT64 User : 1;                // [2]
            UINT64 WriteThrough : 1;        // [3]
            UINT64 CacheDisable : 1;        // [4]
            UINT64 Accessed : 1;            // [5]
            UINT64 Reserved1 : 3;           // [6:8]
            UINT64 Avl : 3;                 // [9:11]
            UINT64 PageFrameNumber : 40;    // [12:51]
            UINT64 Reserved2 : 11;          // [52:62]
            UINT64 NoExecute : 1;           // [63]
        } Fields;
    };
} PML4_ENTRY_2MB, *PPML4_ENTRY_2MB,
  PDPT_ENTRY_2MB, *PPDPT_ENTRY_2MB;
static_assert(sizeof(PML4_ENTRY_2MB) == 8,
              "PML4_ENTRY_1GB Size Mismatch");

//
// See "2-Mbyte PDE-Long Mode".
//
typedef struct _PD_ENTRY_2MB
{
    union
    {
        UINT64 AsUInt64;
        struct
        {
            UINT64 Valid : 1;               // [0]
            UINT64 Write : 1;               // [1]
            UINT64 User : 1;                // [2]
            UINT64 WriteThrough : 1;        // [3]
            UINT64 CacheDisable : 1;        // [4]
            UINT64 Accessed : 1;            // [5]
            UINT64 Dirty : 1;               // [6]
            UINT64 LargePage : 1;           // [7]
            UINT64 Global : 1;              // [8]
            UINT64 Avl : 3;                 // [9:11]
            UINT64 Pat : 1;                 // [12]
            UINT64 Reserved1 : 8;           // [13:20]
            UINT64 PageFrameNumber : 31;    // [21:51]
            UINT64 Reserved2 : 11;          // [52:62]
            UINT64 NoExecute : 1;           // [63]
        } Fields;
    };
} PD_ENTRY_2MB, *PPD_ENTRY_2MB;
static_assert(sizeof(PD_ENTRY_2MB) == 8,
              "PDE_ENTRY_2MB Size Mismatch");

//
// See "GDTR and IDTR Format-Long Mode"
//
#include <pshpack1.h>
typedef struct _DESCRIPTOR_TABLE_REGISTER
{
    UINT16 Limit;
    ULONG_PTR Base;
} DESCRIPTOR_TABLE_REGISTER, *PDESCRIPTOR_TABLE_REGISTER;
static_assert(sizeof(DESCRIPTOR_TABLE_REGISTER) == 10,
              "DESCRIPTOR_TABLE_REGISTER Size Mismatch");
#include <poppack.h>

//
// See "Long-Mode Segment Descriptors" and some of definitions
// (eg, "Code-Segment Descriptor-Long Mode")
//
typedef struct _SEGMENT_DESCRIPTOR
{
    union
    {
        UINT64 AsUInt64;
        struct
        {
            UINT16 LimitLow;        // [0:15]
            UINT16 BaseLow;         // [16:31]
            UINT32 BaseMiddle : 8;  // [32:39]
            UINT32 Type : 4;        // [40:43]
            UINT32 System : 1;      // [44]
            UINT32 Dpl : 2;         // [45:46]
            UINT32 Present : 1;     // [47]
            UINT32 LimitHigh : 4;   // [48:51]
            UINT32 Avl : 1;         // [52]
            UINT32 LongMode : 1;    // [53]
            UINT32 DefaultBit : 1;  // [54]
            UINT32 Granularity : 1; // [55]
            UINT32 BaseHigh : 8;    // [56:63]
        } Fields;
    };
} SEGMENT_DESCRIPTOR, *PSEGMENT_DESCRIPTOR;
static_assert(sizeof(SEGMENT_DESCRIPTOR) == 8,
              "SEGMENT_DESCRIPTOR Size Mismatch");

typedef struct _SEGMENT_ATTRIBUTE
{
    union
    {
        UINT16 AsUInt16;
        struct
        {
            UINT16 Type : 4;        // [0:3]
            UINT16 System : 1;      // [4]
            UINT16 Dpl : 2;         // [5:6]
            UINT16 Present : 1;     // [7]
            UINT16 Avl : 1;         // [8]
            UINT16 LongMode : 1;    // [9]
            UINT16 DefaultBit : 1;  // [10]
            UINT16 Granularity : 1; // [11]
            UINT16 Reserved1 : 4;   // [12:15]
        } Fields;
    };
} SEGMENT_ATTRIBUTE, *PSEGMENT_ATTRIBUTE;
static_assert(sizeof(SEGMENT_ATTRIBUTE) == 2,
              "SEGMENT_ATTRIBUTE Size Mismatch");

//
// SimpleSVM specific structures.
//

typedef struct _PML4E_TREE
{
    DECLSPEC_ALIGN(PAGE_SIZE) PDPT_ENTRY_2MB PdptEntries[512];
    DECLSPEC_ALIGN(PAGE_SIZE) PD_ENTRY_2MB PdEntries[512][512];
} PML4E_TREE, *PPML4E_TREE;

typedef struct _SHARED_VIRTUAL_PROCESSOR_DATA
{
    PVOID MsrPermissionsMap;
    DECLSPEC_ALIGN(PAGE_SIZE) PML4_ENTRY_2MB Pml4Entries[512];
    DECLSPEC_ALIGN(PAGE_SIZE) PML4E_TREE Pml4eTrees[2];    // For 1TB
} SHARED_VIRTUAL_PROCESSOR_DATA, *PSHARED_VIRTUAL_PROCESSOR_DATA;

typedef struct _VIRTUAL_PROCESSOR_DATA
{
    union
    {
        //
        //  Low     HostStackLimit[0]                        StackLimit
        //  ^       ...
        //  ^       HostStackLimit[KERNEL_STACK_SIZE - 2]    StackBase
        //  High    HostStackLimit[KERNEL_STACK_SIZE - 1]    StackBase
        //
        DECLSPEC_ALIGN(PAGE_SIZE) UINT8 HostStackLimit[KERNEL_STACK_SIZE];
        struct
        {
            UINT8 StackContents[KERNEL_STACK_SIZE - (sizeof(PVOID) * 6) - sizeof(KTRAP_FRAME)];
            KTRAP_FRAME TrapFrame;
            UINT64 GuestVmcbPa;     // HostRsp
            UINT64 HostVmcbPa;
            struct _VIRTUAL_PROCESSOR_DATA* Self;
            PSHARED_VIRTUAL_PROCESSOR_DATA SharedVpData;
            UINT64 Padding1;        // To keep HostRsp 16 bytes aligned
            UINT64 Reserved1;
        } HostStackLayout;
    };

    DECLSPEC_ALIGN(PAGE_SIZE) VMCB GuestVmcb;
    DECLSPEC_ALIGN(PAGE_SIZE) VMCB HostVmcb;
    DECLSPEC_ALIGN(PAGE_SIZE) UINT8 HostStateArea[PAGE_SIZE];
} VIRTUAL_PROCESSOR_DATA, *PVIRTUAL_PROCESSOR_DATA;
/*
 * 9.577: THE 9.541/9.542 IRETQ EXPERIMENT IS DELETED, BUT ITS CONSTRAINT IS NOT.
 *
 * What was here: an `YGHV_HV_IRET_SLOT` struct overlaid on the free tail of
 * StackContents, and a helper that computed its address. 9.540/9.541 tried to exit
 * the guest with `iretq` and that path is dead: the real-guest exit now goes
 * through YghvHvLeaveToHost on the thread's own stack (9.445, verified clean in
 * 9.573-9.574), and nothing ever read the slot. Keeping a struct "for the future"
 * while nothing reads it is how a layout claim turns into a comment nobody checked.
 *
 * WHAT MUST SURVIVE, because it cost a bugcheck and the reason is not obvious:
 *
 *   DO NOT ADD A MEMBER TO VIRTUAL_PROCESSOR_DATA OR ITS UNIONS.
 *
 * HostStackLimit carries DECLSPEC_ALIGN(PAGE_SIZE), so ANY growth rounds the union up
 * by a WHOLE PAGE and GuestVmcb / HostVmcb / HostStateArea each move one page later -
 * while yghv_hv_x64.asm addresses them with constants computed from the OLD
 * layout (5FD0h, 6110h, KTRAP_FRAME_SIZE equ 190h). 9.541 did exactly that and died
 * with 0x1E / C000001D; the static_assert below reported it and the assert was
 * edited instead of read.
 *
 * The static_assert is the enforcement. This paragraph is the explanation. Deleting
 * the explanation would leave an assert whose message names a number, with nothing
 * saying why the number is not negotiable.
 */

/*
 * The address is COMPUTED from the array, never hand-written: if StackContents ever
 * changes size, this follows it. A literal offset would silently point into the
 * middle of something else - which is 9.541's failure mode in miniature.
 */
static_assert(sizeof(VIRTUAL_PROCESSOR_DATA) == KERNEL_STACK_SIZE + PAGE_SIZE * 3,
              "VIRTUAL_PROCESSOR_DATA Size Mismatch");

/*
 * 9.783e: THE SIZE ASSERT WAS NOT ENOUGH, AND 9.541 IS THE PROOF.
 *
 * The assert above pins the TOTAL. It cannot see the layout INSIDE, and the
 * assembly addresses three things by literal offset:
 *
 *     arch/yghv_hv_x64.asm:341   cmp rax, 0FD0h        (HostStackLayout page offset)
 *     arch/yghv_hv_x64.asm:132   [rcx - 5FD0h + 6110h] (VPD+0x6110 = HostExitRsp)
 *     arch/yghv_hv_x64.asm:12    KTRAP_FRAME_SIZE equ 190h
 *
 * Every one of those is a copy of a C fact with nothing checking it. 9.541 added
 * a member to this struct, the union rounded up by a whole page because
 * HostStackLimit carries DECLSPEC_ALIGN(PAGE_SIZE), GuestVmcb/HostVmcb/
 * HostStateArea each moved one page later -- and the size assert STILL PASSED,
 * because KERNEL_STACK_SIZE + 3 pages was still the total. The machine died with
 * 0x1E / C000001D and the note at 9.577 records that the assert was 'edited
 * instead of read'.
 *
 * These three pin the offsets themselves, which is what the asm actually needs:
 */
static_assert(offsetof(VIRTUAL_PROCESSOR_DATA, GuestVmcb) == KERNEL_STACK_SIZE,
              "GuestVmcb must start right after the host stack union (asm 0FD0h/5FD0h)");
static_assert(offsetof(VIRTUAL_PROCESSOR_DATA, HostStackLayout.GuestVmcbPa) ==
                  KERNEL_STACK_SIZE - (sizeof(PVOID) * 6),
              "HostStackLayout.GuestVmcbPa must be at VPD+0x5FD0 (asm `[rsp]`)");
static_assert(offsetof(VIRTUAL_PROCESSOR_DATA, GuestVmcb) +
                  offsetof(VMCB, ControlArea) +
                  offsetof(VMCB_CONTROL_AREA, HostExitRsp) == 0x6110,
              "VPD+0x6110 must be GuestVmcb.ControlArea.HostExitRsp (asm 6110h)");
static_assert(sizeof(KTRAP_FRAME) == 0x190,
              "KTRAP_FRAME must be 0x190 bytes (asm KTRAP_FRAME_SIZE equ 190h)");

/*
 * 9.368 (A2): THE INTERCEPT INVENTORY IS DERIVED FROM THE MASK.
 *
 * 9.366 listed nine intercept names by hand, right here, in a comment that said
 * "this is what the mask arms". The two facts were in two statements separated
 * by 70 lines: adding an intercept to the mask left the list unchanged, and the
 * inventory then under-reported what an attacker could reach while still looking
 * complete. An inventory that can silently under-report is worse than none,
 * because it reads as "we checked".
 *
 * So the mask is scanned. Each bit that is SET and that this handler actually
 * HAS A CASE FOR becomes an entry. Two properties fall out of that:
 *
 *   - a bit armed without a case cannot appear (it is not a surface, it is a
 *     bug that would bugcheck on the first exit), and
 *   - a case without its bit cannot appear either (dead code, 9.367.3's shape),
 *
 * because the table below lists BOTH facts side by side and the code asks the
 * mask about one while the reader can see the other.
 *
 * This lives in the file that owns the VMCB, on purpose: yghv_sentry.c stores
 * names and must not learn what a control area is.
 */
typedef struct {
    UINT32 bit;         /* position inside the field below */
    const char *name;   /* what sys-sentry prints */
    UINT8  field;       /* 0=Misc1 1=Misc2 2=Misc3 3=Exception 4=CrWrite */
} YGHV_HV_INTERCEPT_ENTRY;

/*
 * Every intercept this hypervisor can name, with the field and bit that arms it
 * and the exit code its case handles. The two comments on each row are the point:
 * if `bit` is not set, no entry appears; if the case is missing, the row should
 * not be here at all.
 */
static const YGHV_HV_INTERCEPT_ENTRY g_yghv_hvIntercepts[] = {
    { 18, "cpuid",        0 },   /* Misc1 bit18 CPUID        -> case VMEXIT_CPUID    */
    { 28, "msr",          0 },   /* Misc1 bit28 MSR_PROT     -> case VMEXIT_MSR      */
    { 31, "shutdown",     0 },   /* Misc1 bit31 SHUTDOWN     -> case VMEXIT_SHUTDOWN */
    {  0, "vmrun",        1 },   /* Misc2 bit0  VMRUN        -> case VMEXIT_VMRUN    */
    {  1, "exception-db", 3 },   /* Exception bit1 #DB       -> case VMEXIT_EXCEPTION_DB */
    {  3, "exception-bp", 3 },   /* Exception bit3 #BP       -> case VMEXIT_EXCEPTION_BP
                                  *    9.367.3: NOT SET TODAY. This row exists so the
                                  *    gap is visible: the case is present, the bit is
                                  *    not, so no entry is emitted — which is the honest
                                  *    description of an INT3 path with no hot evidence. */
    {  3, "cr3",          4 },   /* CrWrite bit3 CR3         -> case VMEXIT_CR3_WRITE */
    {  4, "cr4",          4 },   /* CrWrite bit4 CR4         -> case VMEXIT_CR4_WRITE */
    {  0, "npf",          5 }    /* NpEnable bit0 NPT        -> case VMEXIT_NPF
                                  *    NPT is not a "bit 0 of Misc1" fact; it is its own
                                  *    field, which is why it gets field 5 rather than a
                                  *    fake bit position. */
};
#define YGHV_HV_INTERCEPT_ROWS \
    ((UINT32)(sizeof(g_yghv_hvIntercepts) / sizeof(g_yghv_hvIntercepts[0])))

_IRQL_requires_same_
static
VOID
SvArmSurfaceFromMask (
    _In_ PVIRTUAL_PROCESSOR_DATA VpData
    )
{
    UINT32 i;
    UINT32 misc1 = VpData->GuestVmcb.ControlArea.InterceptMisc1;
    UINT32 misc2 = VpData->GuestVmcb.ControlArea.InterceptMisc2;
    UINT32 exc   = VpData->GuestVmcb.ControlArea.InterceptException;
    UINT16 crw   = VpData->GuestVmcb.ControlArea.InterceptCrWrite;
    int    np    = (VpData->GuestVmcb.ControlArea.NpEnable & SVM_NP_ENABLE_NP_ENABLE) ? 1 : 0;

    for (i = 0; i < YGHV_HV_INTERCEPT_ROWS; i++) {
        int armed = 0;
        switch (g_yghv_hvIntercepts[i].field) {
        case 0: armed = (misc1 >> g_yghv_hvIntercepts[i].bit) & 1; break;
        case 1: armed = (misc2 >> g_yghv_hvIntercepts[i].bit) & 1; break;
        case 3: armed = (exc   >> g_yghv_hvIntercepts[i].bit) & 1; break;
        case 4: armed = (crw   >> g_yghv_hvIntercepts[i].bit) & 1; break;
        case 5: armed = np; break;
        default: armed = 0; break;
        }
        if (armed)
            (void)yghv_sentry_surface_add(g_yghv_hvIntercepts[i].name);
    }

    /* 9.368 (A2): the FILLER marks it, not the storage module — otherwise a
     * second core would re-register every name and inflate the hit counts. */
    yghv_sentry_surface_mark_armed();
}


typedef struct _GUEST_REGISTERS
{
    UINT64 R15;
    UINT64 R14;
    UINT64 R13;
    UINT64 R12;
    UINT64 R11;
    UINT64 R10;
    UINT64 R9;
    UINT64 R8;
    UINT64 Rdi;
    UINT64 Rsi;
    UINT64 Rbp;
    UINT64 Rsp;
    UINT64 Rbx;
    UINT64 Rdx;
    UINT64 Rcx;
    UINT64 Rax;
} GUEST_REGISTERS, *PGUEST_REGISTERS;

typedef struct _GUEST_CONTEXT
{
    PGUEST_REGISTERS VpRegs;
    BOOLEAN ExitVm;
} GUEST_CONTEXT, *PGUEST_CONTEXT;


//
// x86-64 defined constants.
//
#define IA32_MSR_PAT    0x00000277
#define IA32_MSR_EFER   0xc0000080

/*
 * 9.476: 64-BIT, AND THE WIDTH IS THE POINT - NOT THE VALUE.
 *
 * This was `(1UL << 12)`. On x64 Windows `unsigned long` is 32 bits, so `~EFER_SVME`
 * is `0x00000000FFFFEFFF`, and `__readmsr(x) & ~EFER_SVME` therefore clears every
 * bit ABOVE 32 in the EFER it is writing back.
 *
 * Measured: with a realistic EFER (`0x0D01`) the 32-bit and 64-bit masks give the
 * same answer, which is why this has never shown up as a defect. But `__readmsr`
 * returns a full 64-bit register, and any bit above 32 that AMD defines (or any
 * future one) would be silently discarded by a 32-bit complement. A mask that
 * happens to be harmless today because the top half is zero is still the wrong
 * mask - the failure it causes would be a reserved-bit fault on EFER, i.e. #GP
 * inside our own unload path, and it would look like something else entirely.
 *
 * The tree already had the correct form in common/svm_defs.h (`1ULL << 12`), so
 * this was also a duplicate definition that disagreed in TYPE while agreeing in
 * VALUE. Two spellings of one constant is how a value and a type drift apart.
 */
#define EFER_SVME       (1ULL << 12)

#define RPL_MASK        3
#define DPL_SYSTEM      0

#define CPUID_FN8000_0001_ECX_SVM                   (1UL << 2)
#define CPUID_FN0000_0001_ECX_HYPERVISOR_PRESENT    (1UL << 31)
#define CPUID_FN8000_000A_EDX_NP                    (1UL << 0)

#define CPUID_MAX_STANDARD_FN_NUMBER_AND_VENDOR_STRING          0x00000000
#define CPUID_PROCESSOR_AND_PROCESSOR_FEATURE_IDENTIFIERS       0x00000001
#define CPUID_PROCESSOR_AND_PROCESSOR_FEATURE_IDENTIFIERS_EX    0x80000001
#define CPUID_SVM_FEATURES                                      0x8000000a
//
// The Microsoft Hypervisor interface defined constants.
//
#define CPUID_HV_VENDOR_AND_MAX_FUNCTIONS   0x40000000
#define CPUID_HV_INTERFACE                  0x40000001

//
// SimpleSVM specific constants.
//
#define CPUID_UNLOAD_SIMPLE_SVM     0x41414141
// 9.288 (C6 v5): returns EDX:EAX = the per-core VPD physical address WITHOUT
// de-virtualizing (kernel-mode only; used by the fake-write NCr3 resync).
#define CPUID_FAKE_VPD              0x41414142
#define CPUID_HV_MAX                CPUID_HV_INTERFACE

/*!
    @brief      Tier 5.4 (9.368/A4): what the guest is ALLOWED to see about us.

    @details    Every CPUID answer below is a claim about the hardware the guest
                thinks it is running on. Until this existed the hypervisor bit
                was written unconditionally:

                    registers[2] |= CPUID_FN0000_0001_ECX_HYPERVISOR_PRESENT;

                which is an honest answer ("a hypervisor is present") and the
                single easiest thing for a detector to check. The bit cannot be
                hidden by the guest itself — CPUID leaves 0x40000000+ are how it
                is discovered — so the decision has to live here, on our side.

                5.4 calls this "hardware view faking"; the whole capability is a
                POLICY about what to admit, and the policy has to be reachable
                from the control plane rather than recompiled. Three levels:

                  HONEST (default)  hypervisor bit set, vendor string says
                                    "SimpleSvm". This is what the code always
                                    did, kept as the default so nothing about
                                    existing tests changes silently.
                  NO_VENDOR_BIT     hypervisor bit CLEARED, but leaves
                                    0x40000000+ still answer a vendor string.
                                    A guest reading 0x40000000 sees us anyway —
                                    this level is for measuring which detectors
                                    look at bit 31 versus which probe the leaves.
                  OFF               hypervisor bit cleared AND leaves
                                    0x40000000+ answer zero (leaf 0 as if
                                    unsupported). The guest is told there is no
                                    hypervisor at all.

                HONEST LIMIT, stated where it is load-bearing: OFF is a lie the
                guest can still catch — TSC latency and the leaf-0 max-standard
                answer are not adjusted here (that is Tier 5.1 / 6.5 territory),
                so a timing or a max-leaf comparison still sees something. This
                level changes what CPUID *says*, not what the CPU *does*.

                Island-safe: three volatile LONGs, read once per CPUID exit.
*/
typedef enum {
    YGHV_CPUID_VIEW_HONEST = 0,
    YGHV_CPUID_VIEW_NO_VENDOR_BIT = 1,
    YGHV_CPUID_VIEW_OFF = 2,
    YGHV_CPUID_VIEW_MAX = 3
} YGHV_CPUID_VIEW;

static volatile LONG g_CpuidView = YGHV_CPUID_VIEW_HONEST;
static volatile LONG64 g_CpuidViewSets = 0;      /* how many times it was changed */
static volatile LONG64 g_CpuidViewSuppressed = 0; /* answers actually altered */

/*!
    @brief      Set the view. PASSIVE (control plane only, never the island).
    @result     1 on success, 0 for an out-of-range level (nothing is changed).
*/
extern "C" int yghv_hv_cpuid_view_set(UINT32 level)
{
    if (level >= YGHV_CPUID_VIEW_MAX)
        return 0;
    InterlockedExchange(&g_CpuidView, (LONG)level);
    InterlockedIncrement64(&g_CpuidViewSets);
    return 1;
}

extern "C" UINT32 yghv_hv_cpuid_view_get(VOID)
{
    return (UINT32)InterlockedCompareExchange(&g_CpuidView, 0, 0);
}

/*! Read-only counters, so a test can prove the policy actually fired rather than
    assuming it did. out[0]=level out[1]=sets out[2]=suppressed */
extern "C" void yghv_hv_cpuid_view_stats(UINT64 *out)
{
    if (!out)
        return;
    out[0] = (UINT64)yghv_hv_cpuid_view_get();
    out[1] = (UINT64)InterlockedCompareExchange64(&g_CpuidViewSets, 0, 0);
    out[2] = (UINT64)InterlockedCompareExchange64(&g_CpuidViewSuppressed, 0, 0);
}

/*!
    @brief      Tier 5.1 (9.368/B1): TIME as seen by the guest.

    @details    TSC is the one clock a guest can always read, and the only one
                whose value it cannot verify against anything outside itself. AMD
                gives us two tools, and they are NOT equivalent:

                  TscOffset (VMCB +0x050)   added by hardware to every RDTSC /
                                            RDTSCP the guest executes. Costs
                                            nothing per read — no #VMEXIT at all.
                                            It SHIFTS time; it cannot make it run
                                            faster or slower.
                  RDTSC / RDTSCP intercept  every read becomes a #VMEXIT, so the
                                            handler may return anything, including
                                            a frozen or reversed value. Costs an
                                            exit per read.

                B1 wires the first, B2 the second. Keeping them as separate
                levels is deliberate: a test that only proved "time is wrong" could
                be passed by either mechanism, and the two have completely
                different costs and failure modes.

                WHAT OFFSET CANNOT DO, stated here because it is the thing most
                easily over-claimed: with a constant offset the guest's measured
                INTERVALS stay exactly right. A detector that times an operation
                (rdtsc, work, rdtsc, subtract) sees the true duration plus a
                constant that cancels out. Offsetting hides WHEN, not HOW LONG.

                Island-safe: one volatile LONG64 read per RDTSC exit, and the
                VMRUN path just copies it into the VMCB.
*/
static volatile LONG64 g_TscOffset = 0;              /* what the guest is shifted by */
/*
 * 9.369 (B2 RE-DO): FREEZE IS SCOPED, NOT GLOBAL, AND IT EXPIRES.
 *
 * MEASURED WHY THIS SHAPE AND NOT THE OBVIOUS ONE. The first implementation
 * froze every RDTSC the hypervisor intercepted. But the guest here IS Windows:
 * KeQueryPerformanceCounter, KeQuerySystemTimePrecise, DPC scheduling and timer
 * expiry all read TSC continuously. Stopping time stopped the scheduler, and the
 * machine hung with no bugcheck at all - no dump, no event, just no progress.
 * Recovering it took a manual reboot.
 *
 * So a freeze is now (a) only for reads made by a CR3 we were asked to watch,
 * and (b) armed with a wall-clock deadline in REAL ticks, after which it thaws
 * itself. Both are load-bearing:
 *
 *   (a) the OS's own reads pass through, so the scheduler keeps running;
 *   (b) a forgetful operator cannot leave a machine that needs a power cycle.
 *
 * `g_TscFreezeExpiresAt` is compared against the REAL TSC, not the frozen one -
 * a deadline measured on the clock being frozen never advances.
 */
static volatile LONG64 g_TscMode = 0;                /* 0 = normal, 1 = frozen */
static volatile LONG64 g_TscFrozenAt = 0;            /* the value frozen mode holds */
static volatile LONG64 g_TscFreezeExpiresAt = 0;     /* REAL tsc at which it thaws */
static volatile LONG64 g_TscScopeCr3 = 0;            /* only this CR3 is frozen; 0 = none */
static volatile LONG64 g_TscExpired = 0;             /* how many times the deadline fired */
static volatile LONG64 g_TscScopedOut = 0;           /* reads let through because CR3 != scope */
/*
 * 9.369b: EXIT-BUDGET, because the intercept can starve the core that owns it.
 *
 * 0x101 CLOCK_WATCHDOG_TIMEOUT is the OS noticing a core has not serviced its
 * clock interrupt in time. RDTSC is hot enough that turning it into an exit can
 * do exactly that: measured before the crash, 369526 RDTSC exits accumulated in
 * a couple of seconds on a 12-thread machine.
 *
 * A deadline bounds how LONG a freeze lasts; this bounds how MANY reads it may
 * charge for. When the budget is spent the freeze ends, so a pathological guest
 * (a tight rdtsc loop is a normal thing for a detector to write) cannot keep the
 * core in our handler. The limit is deliberately small: the feature exists to
 * blind a detector that samples time, and a detector sampling millions of times
 * per second has already found us by another route.
 */
#define YGHV_TSC_EXIT_BUDGET 20000
static volatile LONG64 g_TscBudgetLeft = YGHV_TSC_EXIT_BUDGET;
static volatile LONG64 g_TscBudgetHits = 0;          /* freezes cut short by the budget */
static volatile LONG64 g_TscSelfDisarmed = 0;        /* RDTSC handlers that disarmed their own core */
static volatile LONG64 g_TscApplyFailures = 0;       /* per-core walks that did not complete */
/* 9.608: the walk aborted before running any callback -- see the note at the
 * KeGetProcessorNumberFromIndex call. Distinguishes "no core answered" from
 * "the callbacks never ran", which the per-core counters cannot. */
static volatile LONG64 g_WalkIndexFailures = 0;
static volatile LONG64 g_WalkLastIndex = 0;
static volatile LONG64 g_WalkCoreCount = 0;
static volatile LONG64 g_TscCoreHits = 0;            /* cores where a walk reached a VPD */
static volatile LONG64 g_TscCoreMisses = 0;          /* cores where the handshake answered no */
static volatile LONG64 g_TscIntercepts = 0;          /* RDTSC/RDTSCP exits handled */
static volatile LONG64 g_TscSuppressed = 0;          /* answers changed from hardware */
static volatile LONG   g_TscInterceptArmed = 0;      /* is the intercept bit set? */

/*
 * 9.372 (C1): is the #BP exception intercept armed?
 *
 * Default 0. See the note at the arming site: an exception intercept that was
 * never measured is exactly how the 205k #GP block produced a 0xE2, and this
 * switch keeps the default boot path identical to what the 13/13 suite verified.
 */
static volatile LONG   g_BpInt3Intercept = 0;

/* 9.671: WHETHER THE POLICY REACHED THE CORES, COUNTED WHERE IT IS APPLIED.
 *
 * 9.670 moved the #BP policy bit out of the (dead) cross-core walk and into the
 * per-core VMRUN preamble. That fixed the mechanism, but it left the same blind
 * spot that hid the bug for four revisions: the only evidence available was the
 * policy FLAG, which says what was ASKED for, not what any core actually has.
 * The two numbers below are produced by the code that flips the bit, so they can
 * only be non-zero if a core really did align:
 *
 *   aligns    - how many (core, flip) pairs have happened since load
 *   core_mask - bit K set when core K has flipped its own bit at least once
 *
 * Read through yghv_hv_bp_int3_align_stats(). A mask with all live cores set
 * is the shape of "every core picked it up"; a zero mask after the runtime
 * switch was turned on, with traffic present, is the shape of "the policy never
 * reached a VMRUN".
 */
static volatile LONG64 g_BpInt3Aligns = 0;
static volatile LONG64 g_BpInt3CoreMask = 0;

/* 9.588 (P1-1): DR-mode breakpoints.
 *
 * Two populations are counted, because they answer different questions. The
 * apply counters say whether the per-core walk reached every core - a partial
 * walk leaves some cores armed and others not, which is both a correctness
 * problem and a detection signal. The hit counters say whether the mechanism
 * fires once armed, which is exactly the number 9.506 measured as permanently
 * zero for as long as DR mode existed. */
static volatile LONG64 g_DrApplyHits = 0;      /* cores the walk programmed */
static volatile LONG64 g_DrApplyMisses = 0;    /* cores that could not be resolved */
static volatile LONG64 g_DrApplyFailures = 0;  /* walk failed entirely */
/* Kinds, mirroring mem_bp.h's YGHV_BP_* - this is a vendored translation unit
 * that re-declares what it needs rather than including our headers (see the
 * note above the protect.c prototypes), so the one value used here is spelled
 * out. 0x4 is YGHV_BP_EXEC. */
#define YGHV_HV_BP_KIND_EXEC 0x4u

static volatile LONG64 g_DrHits = 0;           /* #DB consumed for a DR breakpoint */
static volatile LONG64 g_DrInjected = 0;       /* #DB reflected to the guest */
static volatile LONG64 g_DrStale = 0;          /* DR6 bit with no entry: cleared + RF */

/*
 * 9.396: A STOP FLAG THE VMRUN LOOP CAN ACTUALLY SEE.
 *
 * THE DEFECT THIS ADDRESSES (9.395, confirmed against tandasat/SimpleSvm)
 *
 * This tree virtualises in TWO places on the same cores:
 *
 *   svm_core_init()   -> resident threads            (wait_all_stopped waits for these)
 *   YghvHvEntry()      -> SvVirtualizeProcessor -> YghvHvLaunchVm  (a VMRUN loop that
 *                        never returns until ExitVm)
 *
 * DriverUnload stops the FIRST set (svm_core_stop_all_residents +
 * svm_core_wait_all_stopped) and then frees npt_cleanup() / svm_core_cleanup()
 * state that the SECOND set is still running on. The crash point
 * YghvHvLaunchVm+0xD is `mov rax,[rsp]` reading VpData->HostStackLayout - the loop
 * is alive and its VpData is gone.
 *
 * WHY THE EXISTING MECHANISMS DO NOT WORK
 *
 *   SvDevirtualizeAllProcessors: its __cpuidex runs in the CONTROL thread. CPUID's
 *     back door only makes the CALLER leave guest mode, and the caller is not in
 *     guest mode - the VMRUN loop is in a different execution context entirely.
 *     That is why writing the 'SSVM' ack (9.378, 9.383) changed nothing.
 *
 *   YGHV_CMD_STOP_INTERNAL: a VMMCALL, and the 206 guest does not issue VMMCALL.
 *
 * So the only lever that reaches the loop is a flag read ON EVERY VMEXIT, inside
 * the exit handler the loop itself calls. That is this flag.
 *
 * The exit handler already decides "return to the host" through guestContext.ExitVm.
 * Setting that from here means the loop takes the SAME path a CPUID_UNLOAD takes:
 * __svm_vmload, __svm_stgi, clear EFER.SVME, return. One exit path, not two.
 */
/*
 * 9.416: NOT static any more - the ASM loop reads it directly.
 *
 * 9.414 called a C helper from SvLV10 and the machine died with 0x139 / 0x7F
 * double fault. 9.415 worked out why: a C function's prolog (stack probe, SEH
 * frame) expects a normal kernel context, and a VM-exit frame has no valid SEH
 * chain. So the check cannot be a call - it has to be inline instructions against
 * memory whose address the assembler knows at link time.
 *
 * That is the only reason these two lost their `static`: an external symbol is
 * addressable from the .asm. Nothing else about them changed, and the semantics
 * (request stays set until a fresh load) are unchanged from 9.412.
 */
/*
 * ARCH-02c: per-VCPU telemetry slots (fixed 64 slots; slot = VpData page hash).
 * The four hot counters (total exits, per-code exits, vmmcalls, handler TSC)
 * live in a slot chosen only from the VpData pointer: no KeGetCurrentProcessorNumber,
 * no allocation, no VPD layout change. Different VpData pointers that hash to
 * the same slot simply share it (counts merge); PASSIVE readers sum all 64
 * slots, so totals/per-code values stay exact and no event is lost or doubled.
 * Slots are 64B aligned and 704B apart to avoid false sharing; the readers use
 * ordinary 64-bit aligned volatile loads (non-atomic across slots, monotonic
 * and slightly lagging while exits are running -- an accepted diagnostic window).
 */
#define YGHV_HV_EXITCODE_LO 0x40
#define YGHV_HV_EXITCODE_HI 0x8d
#define YGHV_HV_TELE_SLOTS   64u
#define YGHV_HV_TELE_MASK    (YGHV_HV_TELE_SLOTS - 1u)
#define YGHV_HV_TELE_CODES   (YGHV_HV_EXITCODE_HI - YGHV_HV_EXITCODE_LO + 1u) /* 78 */
#define YGHV_HV_TELE_PAD     (704u - (sizeof(LONG64) * (4u + YGHV_HV_TELE_CODES))) /* 48 */

typedef struct DECLSPEC_ALIGN(64) _YGHV_HV_TELE_SLOT {
    volatile LONG64 exits;                       /* offset 0 */
    volatile LONG64 byCode[YGHV_HV_TELE_CODES];  /* offset 8..631 */
    volatile LONG64 vmmcalls;                    /* offset 632 */
    volatile LONG64 handlerTscTotal;              /* offset 640 */
    volatile LONG64 handlerTscCount;              /* offset 648 */
    UINT8           pad[YGHV_HV_TELE_PAD];        /* offset 656..703 */
} YGHV_HV_TELE_SLOT;
static_assert(sizeof(YGHV_HV_TELE_SLOT) == 704u, "tele slot stride");
static_assert(sizeof(YGHV_HV_TELE_SLOT) % 64u == 0u, "tele slot 64B aligned");
static_assert(offsetof(YGHV_HV_TELE_SLOT, byCode) % 8u == 0u, "tele byCode 8B aligned");

DECLSPEC_ALIGN(64) static YGHV_HV_TELE_SLOT g_yghv_hvTele[YGHV_HV_TELE_SLOTS];

/* Pure pointer-bit hash for the hot path (no call, no branch, no write).
 * Do not replace with KeGetCurrentProcessorNumber(). */
static __forceinline UINT32 HvTeleSlot(_In_ PVIRTUAL_PROCESSOR_DATA VpData)
{
    return (UINT32)(((UINT64)(UINT_PTR)VpData >> 12) & YGHV_HV_TELE_MASK);
}

/* Per-exit-code slot increment (hot path; same code window as before). */
static __forceinline void HvExitCountSlot(_In_ UINT32 slot, _In_ UINT64 code)
{
    if (code >= YGHV_HV_EXITCODE_LO && code <= YGHV_HV_EXITCODE_HI)
    {
        InterlockedIncrement64(&g_yghv_hvTele[slot].byCode[code - YGHV_HV_EXITCODE_LO]);
    }
}

/* PASSIVE/read-side aggregation helpers: ordinary aligned 64-bit loads only. */
static __forceinline UINT64 HvTeleLoad64(_In_ volatile LONG64 *p)
{
    return (UINT64)(*p);
}
static UINT64 HvTeleSumExits(VOID)
{
    UINT64 s = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) s += HvTeleLoad64(&g_yghv_hvTele[i].exits);
    return s;
}
static UINT64 HvTeleSumCode(UINT32 idx)
{
    UINT64 s = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) s += HvTeleLoad64(&g_yghv_hvTele[i].byCode[idx]);
    return s;
}
static UINT64 HvTeleSumVmmcalls(VOID)
{
    UINT64 s = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) s += HvTeleLoad64(&g_yghv_hvTele[i].vmmcalls);
    return s;
}

extern "C" LONG64 yghv_hv_exit_count_of(UINT64 code)
{
    if (code < YGHV_HV_EXITCODE_LO || code > YGHV_HV_EXITCODE_HI)
        return -1;
    return (LONG64)HvTeleSumCode((UINT32)(code - YGHV_HV_EXITCODE_LO));
}

/*
 * 9.637 (P1) / 9.638: THE EXIT-STORM WATCHDOG -- ARMED, NOT ALWAYS ON.
 *
 * WHY THE POLICY CHANGED
 * ----------------------
 * 9.637 ran this on every exit, unconditionally, and called
 * KeGetCurrentProcessorNumber() to index it. MEASURED on the machine: two
 * consecutive starts of the 9.637 image died inside the first seconds after
 * "hv entry rc=0", with NO bugcheck and NO dump written at all -- the
 * signature of a fault inside the exit handler itself (GIF = 0, IRQL HIGH),
 * not of a guest that stopped making progress. 9.636 ran for hours on the same
 * box with the same VMCB, so the regression was here.
 *
 * Three separate mistakes, each sufficient:
 *   1. it ran on EVERY exit although nothing here needs it while nothing is
 *      armed -- a safety net that changes the boot path is paid for on every
 *      boot and used on none;
 *   2. it CALLED INTO ntoskrnl at IRQL HIGH with GIF cleared, on the one path
 *      where "no calls" is the rule everywhere else in this handler;
 *   3. its disarm table contained CPUID / MSR_PROT / VMCALL / IRET, which the
 *      rest of this file depends on (the CPUID handshake, the MSR permission
 *      map, the guest stub's only way back to the host). A watchdog that
 *      disables the mechanism it is guarding is not a watchdog.
 *
 * So: OFF by default (arm with IOCTL_YGHV_VIEW op 12), no ntoskrnl call (the
 * per-core slot comes from the VpData pointer the exit path already holds), and
 * the disarm set is PERFORMANCE-ONLY -- the bits whose absence means "the CPU
 * does natively what we were emulating". The essential four are still counted
 * and reported, never cleared.
 */
#define YGHV_HV_STORM_LIMIT 200000

/* Same ceiling as SVM206_MAX_VPD; the slot is a hash of the VpData pointer, so
 * the mask is what keeps it inside the array. */
#define YGHV_HV_STORM_CORES 64
#define YGHV_HV_STORM_SLOT_MASK (YGHV_HV_STORM_CORES - 1)

#define YGHV_HV_STORM_M1 1
#define YGHV_HV_STORM_M2 2

typedef struct {
    UINT64 code;
    UINT32 which;       /* YGHV_HV_STORM_M1 / YGHV_HV_STORM_M2 */
    UINT32 bit;
    UINT32 essential;   /* 1 = NEVER cleared by the watchdog */
} yghv_hv_storm_bit_t;

static const yghv_hv_storm_bit_t g_yghv_hvStormBits[] = {
    /* MUST NEVER BE CLEARED: the hypervisor's own contracts. */
    { SVM_EXIT_CPUID,   YGHV_HV_STORM_M1, 18, 1 },   /* CPUID handshake */
    { SVM_EXIT_MSR,     YGHV_HV_STORM_M1, 28, 1 },   /* MSR permission map */
    { SVM_EXIT_VMMCALL, YGHV_HV_STORM_M2,  1, 1 },   /* the stub's way back */
    { SVM_EXIT_IRET,    YGHV_HV_STORM_M1, 20, 1 },   /* interrupt delivery */
    /* Performance-only: clearing these means native execution. */
    { SVM_EXIT_RDTSC,   YGHV_HV_STORM_M1, 14, 0 },
    { SVM_EXIT_RDPMC,   YGHV_HV_STORM_M1, 15, 0 },
    { SVM_EXIT_IOIO,    YGHV_HV_STORM_M1, 27, 0 },
    { SVM_EXIT_HLT,     YGHV_HV_STORM_M1, 24, 0 },
    { SVM_EXIT_PAUSE,   YGHV_HV_STORM_M1, 23, 0 },
    { SVM_EXIT_INVD,    YGHV_HV_STORM_M1, 22, 0 },
    { SVM_EXIT_INVLPG,  YGHV_HV_STORM_M1, 25, 0 },
    { SVM_EXIT_INVLPGA, YGHV_HV_STORM_M1, 26, 0 },
};

/* Per-slot state. The slot holds the VpData pointer it belongs to, so a hash
 * collision costs one reset instead of a false streak. */
static volatile UINT64 g_yghv_hvStormVp[YGHV_HV_STORM_CORES];
static volatile UINT64 g_yghv_hvStormRip[YGHV_HV_STORM_CORES];
static volatile LONG   g_yghv_hvStormCode[YGHV_HV_STORM_CORES];
static volatile LONG   g_yghv_hvStormStreak[YGHV_HV_STORM_CORES];

/* The arm switch. 0 = the watchdog is not even consulted (default), 1 = the
 * streak counter runs. Nothing increments it at load: a boot-time storm is the
 * 0x101 the watchdog was written for, but arming it while the exit path is
 * still being brought up is how 9.637 killed the box in two starts. */
extern "C" { volatile LONG g_yghv_hvStormArmed = 0; }
extern "C" { volatile LONG64 g_yghv_hvStormFires = 0; }
extern "C" { volatile LONG   g_yghv_hvStormDisarms = 0; }
extern "C" { volatile LONG   g_yghv_hvStormEssentialSeen = 0; }
extern "C" { volatile LONG64 g_yghv_hvStormLastCode = 0; }
extern "C" { volatile LONG64 g_yghv_hvStormLastRip = 0; }
extern "C" { volatile LONG64 g_yghv_hvStormLastStreak = 0; }
extern "C" { volatile LONG64 g_yghv_hvStormLastCore = 0; }
extern "C" { volatile LONG64 g_yghv_hvStormLastDisarmed = 0; }

/* Clear the intercept that produced this exit, on this core only.
 * Returns 1 = cleared, 0 = nothing to clear, 2 = essential (NOT cleared). */
static int HvStormDisarmCore(PVIRTUAL_PROCESSOR_DATA VpData, UINT64 code)
{
    UINT32 i;

    if (code >= SVM_EXIT_EXCEPTION_BASE && code <= 0x5F) {
        UINT32 bit = (UINT32)(code - SVM_EXIT_EXCEPTION_BASE);
        if (bit == 1)                       /* #DB: the single-step policy owns it */
            return 0;
        /*
         * 9.640: #BP belongs to the INT3 policy the same way CR3 belongs to the
         * view. mem_bp installs breakpoints by arming this bit, and clearing it
         * here would leave the breakpoint's 0xCC byte in the guest image with
         * nobody intercepting it -- a silent guest crash instead of a stop,
         * which is the exact shape 9.637 died of (a mechanism bit mistaken for
         * a performance bit). Recorded, never cleared.
         */
        if (bit == 3)                       /* #BP: the INT3 policy owns it */
            return 2;
        VpData->GuestVmcb.ControlArea.InterceptException &= ~(1u << bit);
        return 1;
    }
    if (code >= SVM_EXIT_CR0_WRITE && code <= SVM_EXIT_CR15_WRITE) {
        /* 9.638: CR3 belongs to the mechanism, not to performance. Padding1 is
         * only maintained while the CR3 write exits, and the exit is also where
         * the alt view is abandoned; clearing this bit would silently freeze the
         * guest CR3 the view pick reads.
         *
         * 9.660: CR4 is the same story and was left out. Prepare arms 0x0018 --
         * CR3 AND CR4 -- because KiSwapContext does mov cr4 / mov cr3 / mov cr4
         * for PCIDE and that dance "must run entirely in-emulation" (see the
         * case label at VMEXIT_CR4_WRITE). With the CR4 bit cleared, the first
         * and third writes of that dance execute natively while the middle one
         * is still emulated with an INVLPGA and an NCr3 switch -- half a context
         * switch in hardware and half in our code. Same class as 9.637: a
         * mechanism bit mistaken for a performance bit. Recorded, never cleared. */
        if (code == SVM_EXIT_CR3_WRITE || code == SVM_EXIT_CR4_WRITE)
            return 2;
        UINT32 bit = (UINT32)(code - SVM_EXIT_CR0_WRITE);
        VpData->GuestVmcb.ControlArea.InterceptCrWrite &= ~(1u << bit);
        return 1;
    }
    for (i = 0; i < sizeof(g_yghv_hvStormBits) / sizeof(g_yghv_hvStormBits[0]); i++) {
        if (g_yghv_hvStormBits[i].code == code) {
            if (g_yghv_hvStormBits[i].essential)
                return 2;                   /* recorded, never cleared */
            if (g_yghv_hvStormBits[i].which == YGHV_HV_STORM_M1)
                VpData->GuestVmcb.ControlArea.InterceptMisc1 &= ~(1u << g_yghv_hvStormBits[i].bit);
            else
                VpData->GuestVmcb.ControlArea.InterceptMisc2 &= ~(1u << g_yghv_hvStormBits[i].bit);
            return 1;
        }
    }
    return 0;                               /* not ours to disarm: record only */
}

/*
 * NO CALLS, NO LOCKS, ONE BRANCH WHEN DISARMED. The slot comes from the VpData
 * pointer: every core's VpData is its own page-aligned allocation, so the page
 * number is a stable per-core key, and comparing the full pointer in the slot
 * makes a collision reset rather than accumulate.
 */
static __forceinline void HvStormWatch(PVIRTUAL_PROCESSOR_DATA VpData)
{
    UINT64 self, code, rip;
    ULONG  slot;
    LONG   n;

    if (!g_yghv_hvStormArmed)
        return;

    self = (UINT64)(UINT_PTR)VpData;
    slot = (ULONG)((self >> 12) & YGHV_HV_STORM_SLOT_MASK);

    if (g_yghv_hvStormVp[slot] != self) {
        g_yghv_hvStormVp[slot]     = self;
        g_yghv_hvStormCode[slot]   = 0;
        g_yghv_hvStormRip[slot]    = 0;
        g_yghv_hvStormStreak[slot] = 0;
        return;
    }

    code = VpData->GuestVmcb.ControlArea.ExitCode;
    rip  = VpData->GuestVmcb.StateSaveArea.Rip;
    if (code > 0x7FFFFFFF)                      /* not a real exit code */
        return;

    if (g_yghv_hvStormCode[slot] == (LONG)code && g_yghv_hvStormRip[slot] == rip) {
        n = ++g_yghv_hvStormStreak[slot];
        if (n == YGHV_HV_STORM_LIMIT) {
            int disarmed = HvStormDisarmCore(VpData, code);
            InterlockedIncrement64(&g_yghv_hvStormFires);
            if (disarmed == 1)
                InterlockedIncrement(&g_yghv_hvStormDisarms);
            if (disarmed == 2)
                InterlockedIncrement(&g_yghv_hvStormEssentialSeen);
            InterlockedExchange64(&g_yghv_hvStormLastCode, (LONG64)code);
            InterlockedExchange64(&g_yghv_hvStormLastRip, (LONG64)rip);
            InterlockedExchange64(&g_yghv_hvStormLastStreak, (LONG64)n);
            InterlockedExchange64(&g_yghv_hvStormLastCore, (LONG64)slot);
            InterlockedExchange64(&g_yghv_hvStormLastDisarmed, (LONG64)disarmed);
        }
        return;
    }

    g_yghv_hvStormCode[slot]   = (LONG)code;
    g_yghv_hvStormRip[slot]    = rip;
    g_yghv_hvStormStreak[slot] = 0;
}

extern "C" void yghv_hv_storm_stats(UINT64 *out)
{
    if (!out)
        return;
    out[0] = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormFires, 0, 0);
    out[1] = (UINT64)(UINT32)InterlockedCompareExchange(&g_yghv_hvStormDisarms, 0, 0);
    out[2] = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormLastCode, 0, 0);
    out[3] = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormLastRip, 0, 0);
    out[4] = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormLastStreak, 0, 0);
    out[5] = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormLastCore, 0, 0);
    out[6] = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormLastDisarmed, 0, 0);
    out[7] = (UINT64)YGHV_HV_STORM_LIMIT;
}

/* armed state / essential storms / arm switch, for the IOCTL. */
extern "C" int yghv_hv_storm_state(UINT64 *armed, UINT64 *essential, UINT64 *fires)
{
    if (armed)     *armed     = (UINT64)(UINT32)InterlockedCompareExchange(&g_yghv_hvStormArmed, 0, 0);
    if (essential) *essential = (UINT64)(UINT32)InterlockedCompareExchange(&g_yghv_hvStormEssentialSeen, 0, 0);
    if (fires)     *fires     = (UINT64)InterlockedCompareExchange64(&g_yghv_hvStormFires, 0, 0);
    return 1;
}

extern "C" int yghv_hv_storm_arm(UINT64 on)
{
    UINT32 i;
    if (on) {
        for (i = 0; i < YGHV_HV_STORM_CORES; i++) {
            g_yghv_hvStormVp[i]     = 0;
            g_yghv_hvStormCode[i]   = 0;
            g_yghv_hvStormRip[i]    = 0;
            g_yghv_hvStormStreak[i] = 0;
        }
    }
    InterlockedExchange(&g_yghv_hvStormArmed, on ? 1 : 0);
    return (int)InterlockedCompareExchange(&g_yghv_hvStormArmed, 0, 0);
}

/*
 * 9.448: THE CALLER-SELECTED EXTRA INTERCEPT BITS.
 *
 * These are OR'd into every VMCB at prepare time. Empty by default, which is what
 * keeps the build's behaviour identical to the pre-9.448 set - an armed HLT turns
 * every idle transition into an exit, and on a 12-core guest that is a real cost,
 * not a theoretical one.
 *
 * The "quiet" preset arms exactly HLT and PAUSE: the two instructions whose exits
 * prove that idle-time interception works at all. The "full" preset arms everything
 * this tree defines in Misc1/Misc2, which is what makes the 35-code claim
 * measurable in one run instead of by argument.
 */
static volatile LONG g_yghv_hvExtraMisc1 = 0;
static volatile LONG g_yghv_hvExtraMisc2 = 0;

/*
 * The set of bits this IOCTL is allowed to own. It is NOT "all bits": the
 * default-armed bits (CPUID bit18, MSR_PROT bit28, SHUTDOWN bit31, VMRUN Misc2
 * bit0, VMMCALL Misc2 bit1) must stay armed no matter what a caller asks for,
 * because the guest stub needs VMMCALL to ever return and SHUTDOWN is how a
 * triple fault becomes observable.
 *
 * Declared before use by yghv_hv_apply_extra_intercepts below.
 */
#define YGHV_HV_MISC1_EXTRA_MASK \
    (SVM_INTERCEPT_MISC1_INTR | SVM_INTERCEPT_MISC1_NMI | SVM_INTERCEPT_MISC1_SMI | \
     SVM_INTERCEPT_MISC1_INIT | SVM_INTERCEPT_MISC1_VINTR | SVM_INTERCEPT_MISC1_CR0_SEL | \
     SVM_INTERCEPT_MISC1_IDTR_READ | SVM_INTERCEPT_MISC1_GDTR_READ | \
     SVM_INTERCEPT_MISC1_LDTR_READ | SVM_INTERCEPT_MISC1_TR_READ | \
     SVM_INTERCEPT_MISC1_IDTR_WRITE | SVM_INTERCEPT_MISC1_GDTR_WRITE | \
     SVM_INTERCEPT_MISC1_LDTR_WRITE | SVM_INTERCEPT_MISC1_TR_WRITE | \
     SVM_INTERCEPT_MISC1_RDPMC | SVM_INTERCEPT_MISC1_PUSHF | SVM_INTERCEPT_MISC1_POPF | \
     SVM_INTERCEPT_MISC1_RSM | SVM_INTERCEPT_MISC1_IRET | SVM_INTERCEPT_MISC1_SWINT | \
     SVM_INTERCEPT_MISC1_INVD | SVM_INTERCEPT_MISC1_PAUSE | SVM_INTERCEPT_MISC1_HLT | \
     SVM_INTERCEPT_MISC1_INVLPG | SVM_INTERCEPT_MISC1_INVLPGA | SVM_INTERCEPT_MISC1_IOIO | \
     SVM_INTERCEPT_MISC1_TASKSR | SVM_INTERCEPT_MISC1_FERR)
#define YGHV_HV_MISC2_EXTRA_MASK \
    (SVM_INTERCEPT_MISC2_VMLOAD | SVM_INTERCEPT_MISC2_VMSAVE | SVM_INTERCEPT_MISC2_STGI | \
     SVM_INTERCEPT_MISC2_CLGI | SVM_INTERCEPT_MISC2_SKINIT | SVM_INTERCEPT_MISC2_ICEBP | \
     SVM_INTERCEPT_MISC2_WBINVD | SVM_INTERCEPT_MISC2_MONITOR | SVM_INTERCEPT_MISC2_MWAIT | \
     SVM_INTERCEPT_MISC2_MWAIT_COND | SVM_INTERCEPT_MISC2_XSETBV)

/*
 * 9.448b: THE REGISTER OF LIVE VPDs, SO A MASK CHANGE CAN REACH THE RUNNING VMCBs.
 *
 * 9.448 shipped "takes effect on the next load" and MEASURED it: set quiet,
 * reload, read back -> 0x00000000. The mask was a static, the static is reset by
 * the unload, and prepare runs before any of it can be re-armed. So "next load"
 * was not slow, it was unreachable, and the command's own output was the only
 * thing that said otherwise.
 *
 * The fix is not to persist the static - it is to STOP WAITING. Each core's VPD
 * is already registered here by its own thread (it is the only place that knows
 * the mapping, since the thread owns the frame), so a mask change can walk the
 * list and rewrite the live VMCB control area directly.
 *
 * IMPLEMENTATION NOTE: this crosses cores, and VMCB control area is ordinary
 * memory that only the owning core writes during an exit. The intercept word is
 * 4-byte aligned, so a 4-byte store is atomic; the guest cannot be inside an
 * exit that already read the old value at the moment we store the new one, and an
 * exit either sees the old mask or the new one - never a torn mix. That is the
 * whole safety argument, and it is why only the two intercept words are touched
 * here and nothing else in the VMCB.
 */
#define SVM206_MAX_VPD 64
static_assert(YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD, "tele slots must match VPD table ceiling");
static PVIRTUAL_PROCESSOR_DATA g_yghv_hvLiveVpd[SVM206_MAX_VPD] = { 0 };

/*
 * 9.571: per-core guest VMCB physical address, indexed by processor number.
 * Written once per core in SvPrepareForVirtualization, read only by the forced
 * devirtualization path. 0 means "this core never prepared".
 */
static volatile LONG64 g_yghv_hvCoreVmcbPa[SVM206_MAX_VPD] = { 0 };
static volatile LONG   g_yghv_hvCoreVmcbSet = 0;
static volatile LONG   g_yghv_hvForceDevirtRounds = 0;
static volatile LONG   g_yghv_hvForceDevirtTouched = 0;
/* M3 F2: shared block owned by a FAILED SvVirtualizeAllProcessors() call.
 * Set ONLY inside the failure Exit; this is nullptr on every healthy path.
 * Whoever frees the block must clear this first, so a late rollback cannot
 * free it again after SvDevirtualizeAllProcessors already did. */
static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;
/* 9.577: resolved once; 1 means the registry asked for the stub path.
 * -1 = not read yet, so "absent key" is distinguishable from "key said 0". */
static volatile LONG   g_yghv_hvRealGuestDisabled = -1;

extern "C" VOID yghv_hv_register_vpd(PVOID vpData)
{
    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        if (InterlockedCompareExchangePointer(
                (PVOID volatile *)&g_yghv_hvLiveVpd[i], vpData, NULL) == NULL)
        {
            return;
        }
        if (g_yghv_hvLiveVpd[i] == (PVIRTUAL_PROCESSOR_DATA)vpData)
            return;
    }
}

extern "C" VOID yghv_hv_unregister_vpd(PVOID vpData)
{
    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        if (g_yghv_hvLiveVpd[i] == (PVIRTUAL_PROCESSOR_DATA)vpData)
            InterlockedExchangePointer((PVOID volatile *)&g_yghv_hvLiveVpd[i], NULL);
    }
}

/*
 * 9.761: CLEAR THE WHOLE REGISTRY, WITHOUT ASKING ANY CORE.
 *
 * Why this exists, and why 9.760's fix did not work:
 *
 *   9.760 added yghv_hv_unregister_vpd() calls inside SvDevirtualizeProcessor.
 *   Measured after that build: 'hv live vpd at end of unload = 0xc' -- twelve
 *   entries still there, so the calls never ran. That function returns early
 *   when registers[2] != 'SSVM', and it does so on this machine: the CPUID the
 *   walk issues is answered by whatever is running on that core at that moment,
 *   not necessarily by our stub. So the unregister sat AFTER a return that is
 *   taken in practice.
 *
 * The registry must not depend on a core answering anything. It is a table in
 * our own image, indexed by nothing but an integer, and DriverUnload can simply
 * empty it before the image goes away. That is what this does.
 *
 * Called from DriverUnload AFTER all cores have been dealt with and BEFORE
 * trace_close, so the count it leaves behind can be read from the log.
 */
extern "C" VOID yghv_hv_unregister_all_vpd(VOID)
{
    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
        InterlockedExchangePointer((PVOID volatile *)&g_yghv_hvLiveVpd[i], NULL);
}

/*
 * 9.638: READ ONE LIVE VPD'S TWO CANDIDATE CR3 SOURCES.
 *
 * The pick site has to hand yghv_view_pick_ncr3() the CR3 of the process that is
 * actually running, and there are exactly two fields that could hold it:
 * HostStackLayout.Padding1 (maintained by the CR3-write exit) and
 * GuestVmcb.StateSaveArea.Cr3 (written at prepare, never by VMEXIT per the 9.250
 * note at :3975). 9.637 chose Padding1 on that note's authority and then measured
 * 3.13 million picks with zero alt selections while the observer was registered,
 * which means neither the note nor the field is being used the way it reads.
 *
 * This accessor is what settles it: no VMCB is touched, nothing is written, and
 * the caller compares the two fields against its own __readcr3().
 */
extern "C" int yghv_hv_vpd_cr3_sources(UINT32 idx, UINT64 *vpd, UINT64 *padding1,
                                         UINT64 *state_cr3)
{
    PVIRTUAL_PROCESSOR_DATA v;

    if (idx >= SVM206_MAX_VPD)
        return 0;
    v = g_yghv_hvLiveVpd[idx];
    if (!v)
        return 0;
    if (vpd)
        *vpd = (UINT64)(UINT_PTR)v;
    if (padding1)
        *padding1 = v->HostStackLayout.Padding1;
    if (state_cr3)
        *state_cr3 = v->GuestVmcb.StateSaveArea.Cr3;
    return 1;
}

/*
 * Apply the CURRENT extra-mask to every live VMCB right now.
 *
 * Returns how many VMCBs were touched. Zero is a meaningful answer: it means no
 * core is virtualized yet, so the mask is only in the statics and will be folded
 * in by the next prepare - which is the pre-9.448b behaviour, now distinguishable
 * from success.
 */
/*
 * 9.462: WAKE EVERY PARKED CORE, FROM THE HOST SIDE.
 *
 * The stub now parks in `hlt` instead of spinning on `vmmcall`, which removes the
 * ~56 million VMEXITs per second that kept the machine at 100% CPU. The cost of
 * that change is that a parked core performs NO exits, so the old stop checkpoint
 * (`YghvHvVmrunShouldExit` inside `case VMEXIT_VMMCALL`) would never run - the
 * exact failure 9.432 documented when it said removing vmmcall stops everything
 * downstream.
 *
 * So the stop is INITIATED from here instead: write an event into each parked
 * core's VMCB EventInj. A parked core takes it at its next instruction boundary
 * (hlt is not interrupt-shadowable), the resulting VMEXIT runs the SAME handler,
 * and that handler runs the SAME `YghvHvVmrunShouldExit` check. One stop path,
 * one exit protocol - only the initiator moved.
 *
 * WHICH EVENT, AND WHY NMI
 * Vector 2 (NMI). Chosen over a maskable vector because the guest's IF is not
 * something this function can assert about a core it does not own: IF is forced
 * to 1 at prepare (see the Rflags line), but an injected maskable vector would be
 * held pending if that ever became false, and the core would never wake. NMI
 * cannot be masked, so delivery does not depend on a flag we do not control.
 *
 * TYPE 4 = NMI in the VMCB EventInj encoding (bits 7:0 vector, 10:8 type, 11
 * error-code-valid). Vector 2 with type 4 and no error code is 0x402.
 *
 * VmcbClean = 0 after each write: the processor caches the control area, and an
 * injected event written without dirtying the VMCB would simply not be seen -
 * the same lesson 9.448e paid two reboots for.
 *
 * Returns the number of VMCBs written. Zero means no core is virtualized, which
 * is a normal answer for a stop that arrives before any core started.
 */
extern "C" LONG yghv_hv_kick_parked_cores(VOID)
{
    LONG kicked = 0;

    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        PVIRTUAL_PROCESSOR_DATA vp = g_yghv_hvLiveVpd[i];

        if (vp == NULL)
            continue;

        /*
         * 9.462: OVERWRITE, DO NOT ASK "IS THE SLOT FREE".
         *
         * The first version skipped a core whose EventInj was non-zero, reasoning
         * that a pending event would be taken anyway. Measured on the unload path:
         * invmrun stayed at 0xc - all twelve cores still parked - and the machine
         * bugchecked 0xD1 with PAGED_IP once the image was unmapped. A slot holding
         * a stale or already-consumed event is exactly the case where "something
         * is pending" and "the core will wake" are NOT the same statement.
         * Overwriting with our own NMI makes the wake deterministic.
         */
        vp->GuestVmcb.ControlArea.EventInj = 0x402ULL;   /* NMI, vector 2 */
        vp->GuestVmcb.ControlArea.VmcbClean = 0;
        kicked += 1;
    }
    return kicked;
}

extern "C" LONG yghv_hv_apply_extra_intercepts(VOID)
{
    LONG applied = 0;
    UINT32 m1 = (UINT32)InterlockedCompareExchange(&g_yghv_hvExtraMisc1, 0, 0);
    UINT32 m2 = (UINT32)InterlockedCompareExchange(&g_yghv_hvExtraMisc2, 0, 0);

    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        PVIRTUAL_PROCESSOR_DATA vp = g_yghv_hvLiveVpd[i];

        if (vp == NULL)
            continue;
        /*
         * SET, NOT OR. The caller's mask is the whole truth for the extra bits:
         * clear must be able to take a bit back out, and OR-ing only ever adds.
         * The default bits (CPUID, MSR_PROT, SHUTDOWN, VMRUN, VMMCALL) are
         * separate and are not in these two words, so replacing them cannot
         * disarm anything the build needs.
         */
        vp->GuestVmcb.ControlArea.InterceptMisc1 =
            (UINT32)((vp->GuestVmcb.ControlArea.InterceptMisc1 & ~YGHV_HV_MISC1_EXTRA_MASK) | m1);
        vp->GuestVmcb.ControlArea.InterceptMisc2 =
            (UINT32)((vp->GuestVmcb.ControlArea.InterceptMisc2 & ~YGHV_HV_MISC2_EXTRA_MASK) | m2);

        /*
         * 9.448e: AND INVALIDATE THE CACHED VMCB - the step that explains TWO
         * reboots.
         *
         * VmcbClean is how the processor knows whether the control area it holds
         * internally is still valid. Write an intercept word without clearing it
         * and the CPU keeps USING THE OLD MASK: the new bits never take effect
         * until something else happens to dirty the VMCB. The tree already knows
         * this - every other site that rewrites an intercept sets VmcbClean = 0
         * for exactly this reason (9.285, 9.297, 9.369h).
         *
         * Measured shape of getting it wrong: `quiet` (HLT+PAUSE) worked, because
         * those bits are rarely exercised so a stale mask changes nothing visible.
         * `full` rebooted twice within seconds, because it arms bits that fire
         * constantly - and with a half-applied mask the handler ran against a
         * VMCB whose armed set and whose clean flag disagreed.
         *
         * A single byte store, so no cross-core atomicity issue of its own; the
         * pair (intercept words, then this) is ordered by the fact that only the
         * owning core reads them, and it reads them at its next VMRUN.
         */
        vp->GuestVmcb.ControlArea.VmcbClean = 0;

        applied += 1;
    }
    return applied;
}

/*
 * 9.580 (ISSUES P2-3a): FLUSH EVERY CORE'S NPT TLB **WITHOUT TOUCHING ANY MAPPING**.
 *
 * WHY THIS EXISTS - it is a judgement instrument, not a performance knob.
 *
 * 9.510 established that the NPT entry's A bit answers "was this hidden page read?",
 * and that reading it is only meaningful if the TLB is flushed first: with a warm
 * TLB the hardware does not walk the table, so "nobody read it" and "somebody read
 * it but the translation was cached" produce the SAME reading. That is the tree's
 * oldest defect shape - a two-valued answer read as one.
 *
 * 9.579 then found that the only flush available (`npt-remap`) is not a flush at
 * all: it REWRITES the leaf, so it silently replaced the DECOY frame with the real
 * one and destroyed the very state being measured. The measurement corrupted the
 * thing measured. That is why `.data` hiding was left undone rather than declared
 * working.
 *
 * So this function does exactly one thing: set TlbControl=1 (the next VMRUN
 * flushes this core's guest TLB) plus VmcbClean=0 (the processor must re-read the
 * control area). It writes NO entry. A DECOY stays a DECOY; the A bit is then
 * cleared separately by npt-raw and means what it says.
 *
 * NOT the same as a mapping change: no leaf is touched, so this cannot un-hide,
 * re-hide, or alter permissions. If a caller needs a mapping change, that is
 * npt-remap's job and it must re-apply the hide afterwards.
 */
extern "C" LONG yghv_hv_flush_npt_tlb(VOID)
{
    LONG flushed = 0;

    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        PVIRTUAL_PROCESSOR_DATA vp = g_yghv_hvLiveVpd[i];

        if (vp == NULL)
            continue;

        /*
         * ORDER MATTERS, and it is the same order every other site in this file
         * uses: set the control word, THEN dirty the VMCB. Writing TlbControl
         * without clearing VmcbClean is exactly the 9.448e defect (the processor
         * keeps using the control area it cached), so the two are always written
         * together and in this order.
         */
        vp->GuestVmcb.ControlArea.TlbControl = 1;
        vp->GuestVmcb.ControlArea.VmcbClean = 0;
        flushed += 1;
    }

    return flushed;
}

extern "C" VOID yghv_hv_set_extra_intercepts(UINT32 m1, UINT32 m2)
{
    InterlockedExchange(&g_yghv_hvExtraMisc1, (LONG)m1);
    InterlockedExchange(&g_yghv_hvExtraMisc2, (LONG)m2);

    /*
     * 9.448b: APPLY NOW, not "on the next load".
     *
     * Measured: the first version stored only, and the reload that was supposed
     * to pick it up read back 0x00000000 because the unload reset the static.
     * A setting that cannot take effect is worse than no setting, because the
     * command still prints a success-looking mask.
     *
     * Applying returns the count of live VMCBs touched; the IOCTL reports it so
     * "it did not reach anything" is visible instead of implied.
     */
    (void)yghv_hv_apply_extra_intercepts();
}

/*
 * Read back the mask AS IT IS ARMED IN THE LIVE VMCBs, falling back to the
 * statics when no core is virtualized. A caller comparing this against what it
 * set is then comparing against reality, not against its own request echoed
 * back - which is the failure mode this whole step exists to remove.
 */
extern "C" VOID yghv_hv_get_extra_intercepts(UINT32 *m1, UINT32 *m2)
{
    UINT32 rm1 = 0, rm2 = 0;

    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        PVIRTUAL_PROCESSOR_DATA vp = g_yghv_hvLiveVpd[i];

        if (vp == NULL)
            continue;
        rm1 = (UINT32)(vp->GuestVmcb.ControlArea.InterceptMisc1 & YGHV_HV_MISC1_EXTRA_MASK);
        rm2 = (UINT32)(vp->GuestVmcb.ControlArea.InterceptMisc2 & YGHV_HV_MISC2_EXTRA_MASK);
        break;
    }

    if (rm1 == 0 && rm2 == 0)
    {
        rm1 = (UINT32)InterlockedCompareExchange(&g_yghv_hvExtraMisc1, 0, 0);
        rm2 = (UINT32)InterlockedCompareExchange(&g_yghv_hvExtraMisc2, 0, 0);
    }

    if (m1) *m1 = rm1;
    if (m2) *m2 = rm2;
}

/* The two presets, named so the IOCTL does not hand-assemble bits. */
#define YGHV_HV_MISC1_QUIET (SVM_INTERCEPT_MISC1_HLT | SVM_INTERCEPT_MISC1_PAUSE)
#define YGHV_HV_MISC2_QUIET (0u)
/*
 * 9.448d: `full` DELIBERATELY EXCLUDES THE EVENT-DELIVERY BITS.
 *
 * The first version armed all of them and the machine rebooted: the `quiet`
 * preset succeeded at 04:12:32, `full` followed and the system restarted at
 * 04:14:44 with no dump ("此次重启没有生成转储").
 *
 * The cause is not a ring race (that was 9.448c and it is fixed). It is the
 * SIX bits that do not describe an instruction boundary at all:
 *
 *     INTR  0x60   a physical interrupt arrived
 *     NMI   0x61   a non-maskable interrupt arrived
 *     SMI   0x62   the CPU entered system management mode
 *     INIT  0x63   an INIT was signalled
 *     VINTR 0x64   the virtual interrupt fired
 *     RSM   0x73   the CPU resumed from SMM
 *
 * Arming any of these means every hardware event becomes an exit and must be
 * RE-DELIVERED correctly, by vector, by type, with the right error code, at the
 * right RIP, without double-delivery. My handler writes ExitIntInfo into EventInj
 * when the slot is free - which is a plausible-looking pass-through that I
 * cannot prove correct. On a machine where these arrive thousands of times a
 * second, "plausible" is not good enough, and 9.447's own rule is that an
 * unverified mechanism must not ship as if it were verified.
 *
 * So `full` covers the instruction-boundary bits (which have a defined handler)
 * and the event bits move to a SEPARATE preset that has to be asked for by name.
 * A caller that wants them is asking for an experiment, and the command should
 * say so rather than fold them into "full".
 */
/*
 * 9.448f: `full` IS NOW THE SET THAT HAS EARNED ITS PLACE.
 *
 * Three reboots, three different defects, each hidden behind the previous one:
 *
 *   04:14  the ring race                -> fixed (9.448c)
 *   04:25  VmcbClean not cleared        -> fixed (9.448e)
 *   04:32  side-effecting instructions  -> this step
 *
 * The third is the one that matters most, because it was not a bug in my code -
 * it was a bug in my idea of what an intercept means. INVLPG/INVLPGA/INVD/WBINVD
 * are not observations, they are REQUESTS: the guest asks the CPU to invalidate
 * something so its future accesses are correct. Counting the exit and moving on
 * grants the count and denies the request.
 *
 * `full` now contains only bits for which either a correct handler exists or the
 * instruction is harmless to skip:
 *
 *   HLT / PAUSE          true no-ops for a stub guest; proven by `quiet`
 *   INVD / WBINVD        flushed on the guest's behalf (TlbControl, see the case)
 *   INVLPG / INVLPGA     same
 *   RDPMC                a read the guest performs; nothing to undo
 *   MONITOR / MWAIT      hints, not commands; the stub never waits on them
 *   XSETBV / ICEBP       state the host does not depend on
 *
 * WHAT IS STILL NOT IN `full`, AND WHY (all reachable by name):
 *   INTR/NMI/SMI/INIT/VINTR/RSM   event re-delivery, unproven  -> `events`
 *   VMLOAD/VMSAVE/STGI/CLGI/SKINIT the HOST executes these     -> `host-insn`
 *   IDTR/GDTR/LDTR/TR read+write   VMSAVE moves these registers
 *   TASKSR / FERR_FREEZE           same, via the task register
 *   PUSHF/POPF/IRET/SWINT          intervening in control transfer is a real
 *                                  behaviour change, not an observation
 *
 * That last group is the honest boundary of this step: they are HANDLED (the cases
 * exist and are counted) but not ARMED, and "handled but not armed" is the exact
 * distinction 9.447 taught this tree to stop blurring.
 */
#define YGHV_HV_MISC1_FULL \
    (SVM_INTERCEPT_MISC1_PAUSE | SVM_INTERCEPT_MISC1_HLT | \
     SVM_INTERCEPT_MISC1_INVD | \
     SVM_INTERCEPT_MISC1_INVLPG | SVM_INTERCEPT_MISC1_INVLPGA | \
     SVM_INTERCEPT_MISC1_RDPMC)

/* The experimental set: hardware events, re-delivered through EventInj.
 * Ask for this by name. Never reached by `full`. */
#define YGHV_HV_MISC1_EVENTS \
    (SVM_INTERCEPT_MISC1_INTR | SVM_INTERCEPT_MISC1_NMI | SVM_INTERCEPT_MISC1_SMI | \
     SVM_INTERCEPT_MISC1_INIT | SVM_INTERCEPT_MISC1_VINTR | SVM_INTERCEPT_MISC1_RSM)
/*
 * 9.448d: MISC2'S `full` DROPS VMLOAD / VMSAVE / STGI / CLGI / SKINIT.
 *
 * These are not guest instructions here - THEY ARE OURS. SvPrepareForVirtualization
 * calls __svm_vmsave twice per core, and the exit path uses STGI/CLGI. Arming their
 * intercept bits makes the hypervisor trap ITSELF: the host-side VMSAVE inside
 * prepare raises a VMEXIT while the VMCB is being built, the handler runs against
 * a half-initialised VMCB, and the machine dies before any of it can be logged.
 *
 * That is the second cause of the 04:14 reboot (the first was the event bits, see
 * YGHV_HV_MISC1_EVENTS). Both were invisible in source review because the case exists
 * and looks handled; what was wrong is that the instruction belongs to the host,
 * not the guest.
 *
 * The rule this step establishes: an intercept bit may only be armed for an
 * instruction the GUEST executes. VMLOAD/VMSAVE/STGI/CLGI/SKINIT are host
 * operations in this tree, so they stay off, and their cases remain in the handler
 * for the day a real guest runs them - the case is not proof, the counter is.
 */
#define YGHV_HV_MISC2_FULL \
    (SVM_INTERCEPT_MISC2_ICEBP | \
     SVM_INTERCEPT_MISC2_WBINVD | SVM_INTERCEPT_MISC2_MONITOR | SVM_INTERCEPT_MISC2_MWAIT | \
     SVM_INTERCEPT_MISC2_MWAIT_COND | SVM_INTERCEPT_MISC2_XSETBV)

/* Host-owned instructions. Ask by name; never part of `full`. */
#define YGHV_HV_MISC2_HOST_INSN \
    (SVM_INTERCEPT_MISC2_VMLOAD | SVM_INTERCEPT_MISC2_VMSAVE | SVM_INTERCEPT_MISC2_STGI | \
     SVM_INTERCEPT_MISC2_CLGI | SVM_INTERCEPT_MISC2_SKINIT)

extern "C" UINT32 yghv_hv_preset_quiet_m1(VOID) { return YGHV_HV_MISC1_QUIET; }
extern "C" UINT32 yghv_hv_preset_quiet_m2(VOID) { return YGHV_HV_MISC2_QUIET; }
extern "C" UINT32 yghv_hv_preset_full_m1(VOID) { return YGHV_HV_MISC1_FULL; }
extern "C" UINT32 yghv_hv_preset_full_m2(VOID) { return YGHV_HV_MISC2_FULL; }

/*
 * 9.448d: the two sets `full` deliberately excludes now have their own preset.
 *
 * `events` re-delivers hardware interrupts through EventInj - plausible, unproven,
 * and known to reboot the machine on the first attempt, so it must be asked for by
 * name rather than folded into a preset that sounds safe.
 * `host-insn` arms instructions THIS TREE ITSELF executes (VMSAVE inside prepare,
 * STGI/CLGI on the exit path); arming them traps the hypervisor and is a
 * self-inflicted crash, not a feature. Present so the exclusion is testable rather
 * than merely asserted.
 */
extern "C" UINT32 yghv_hv_preset_events_m1(VOID) { return YGHV_HV_MISC1_EVENTS; }
extern "C" UINT32 yghv_hv_preset_events_m2(VOID) { return 0u; }
extern "C" UINT32 yghv_hv_preset_host_m1(VOID) { return 0u; }
extern "C" UINT32 yghv_hv_preset_host_m2(VOID) { return YGHV_HV_MISC2_HOST_INSN; }

/*
 * 9.448: HOW MANY DISTINCT EXIT CODES HAVE ACTUALLY FIRED.
 *
 * This is the number that replaces the documentation claim. 35 codes are
 * HANDLED; how many have been OBSERVED is a different number, and it is the one
 * a reader should trust. Reported alongside the armed mask so "we cover 35"
 * always arrives with "and here is how many we saw".
 */
extern "C" LONG yghv_hv_exit_codes_observed(VOID)
{
    /* ARCH-02c: a code is observed if the sum across all 64 slots is non-zero. */
    LONG n = 0;
    for (UINT32 i = 0; i < YGHV_HV_TELE_CODES; i++)
    {
        if (HvTeleSumCode(i) != 0)
            n += 1;
    }
    return n;
}

/*
 * 9.441: AN UNCONDITIONAL VMEXIT COUNTER - THE ONE INSTRUMENT THIS TREE LACKED.
 *
 * ARCH-02c: this instrument is now per-VCPU telemetry slots:
 * g_yghv_hvTele[HvTeleSlot(VpData)].exits. A slot is chosen by the pure
 * VpData pointer hash and collisions simply share a slot; the 9.440
 * observations below are history of the old single-global implementation.
 * The old g_yghv_hvVrLog / stopped-counter / resident-counter notes are
 * history only; public readers aggregate all 64 slots (HvTeleSum*).
 *
 * So "is there a #VMEXIT at all" - the most basic question about a hypervisor -
 * had no instrument that could answer it. This is that instrument. It is
 * incremented as the FIRST statement of SvHandleVmExit, before any branch, so it
 * counts exits regardless of exit code, arming state, or which path the handler
 * takes afterwards. (Readers stay PASSIVE and sum slots non-atomically.)
 *
 * What each reading will mean:
 *   exits == 0                        -> the guest never traps. Look at the VMCB
 *                                        intercept bits actually reaching hardware,
 *                                        and at what the guest is executing.
 *   exits > 0 and inVmrun == 12       -> exits happen but cores never come back
 *                                        out of the VMRUN loop. That is a different
 *                                        bug, and it lives in the exit path.
 *   exits climbing at MHz rates       -> VMEXIT storm (self-trapping guest).
 */
/* ARCH-02c: the total-exit counter now lives in each telemetry slot
 * (g_yghv_hvTele[slot].exits); readers sum all 64 slots. The old global is
 * deliberately removed so no second source of truth / stale reader can remain. */

/*
 * 9.543: DOES ANYTHING REACH THE EARLY-RETURN PATH?
 *
 * SvVirtualizeProcessor already contains the reference implementation's pattern:
 * RtlCaptureContext, then "if not installed do the VMRUN", then return - so the
 * second pass through the function exits immediately. That second pass is what
 * makes the C frame survive; without it, iretq jumps out of a frame nobody
 * returns through, which is what 0x139 was.
 *
 * The question this counts answers is whether that path is REACHABLE in the mode
 * under test. Stub guests resume into SvVirtualizeProcessor on every VMRUN resume,
 * so g_yghv_hvEarlyReturns climbs. A real Windows guest never comes back through this
 * function at all, so it will stay flat - and that difference is the actual
 * difference between the two modes, not the iretq instruction.
 *
 * Read-only telemetry: two increments, no branch, no structure change.
 */
extern "C" { volatile LONG64 g_yghv_hvVirtualizeEntries = 0; }

/*
 * 9.544 STAGE A: THE EXPLICIT SECOND-PASS FLAG.
 *
 * The reference implementation decides "first pass or second pass" with a flag set
 * by the first pass itself:
 *     if (Vcpu->Virtualized) return;          // Type2-AMD-HV svm.c
 * Ours decides it by probing CPUID 40000000h for the hypervisor vendor string -
 * which answers a DIFFERENT question ("is a hypervisor present?") that happens to
 * agree only while the guest never returns here (stub mode: entries=6, early=0, so
 * the branch was never exercised in the agreeing case either).
 *
 * Stage A adds the flag but does NOT let it decide anything yet: the branch below
 * still requires the probe to say "not installed" AND the flag to say "first pass".
 * If the two ever disagree the OLD answer wins and g_yghv_hvFlagDisagrees records it,
 * so a silent divergence shows up as a counter instead of as a changed boot path.
 *
 * The flag is set at exactly the point the probe would first have returned TRUE -
 * right before VMRUN - which is where the reference implementation sets it too.
 */
/*
 * 9.545: PER-CORE, not global.
 *
 * 9.544 measured disagreements on 4 of 6 cores between this flag and the CPUID
 * probe, because one core setting a global flag made every later core look like a
 * second pass while its own CPUID still said "no hypervisor".
 *
 * The reference implementation keeps this per-VCPU (if (Vcpu->Virtualized) return);
 * this is the same idea without touching VIRTUAL_PROCESSOR_DATA, whose union rounds
 * up by a whole page when it grows (9.541 -> 0x1E), moving every hard-coded asm
 * offset with it.
 *
 * Indexed by KeGetCurrentProcessorNumber(), clamped, so an out-of-range core uses
 * the conservative answer (first pass) rather than indexing past the array.
 */
extern "C" { volatile LONG g_yghv_hvSecondPass[SVM206_MAX_VPD] = { 0 }; }

/*
 * 9.546: WHAT THE GUEST ACTUALLY STARTED AT.
 *
 * RealGuestMode sets the guest Rip from ContextRecord->Rip, which IS the output of
 * RtlCaptureContext inside SvVirtualizeProcessor. So the guest should resume just
 * after that call, fall through the CPUID probe and reach the early return. Measured
 * early-returns is 0, so one of the assumptions is wrong and this records which.
 *
 * First-core-only: six cores writing one record would describe whichever core won
 * the race, not the configuration. g_yghv_hvGuestRipSeen counts writers so the caller
 * knows whether the record is a single core's or a collision.
 */
extern "C" { volatile LONG64 g_yghv_hvGuestRipSet = 0; }
extern "C" { volatile LONG64 g_yghv_hvGuestRspSet = 0; }
extern "C" { volatile LONG64 g_yghv_hvGuestFirstExitRip = 0; }
extern "C" { volatile LONG g_yghv_hvRealModeAtSetup = 0; }   /* 9.546: LONG, used with 32-bit interlocked */
extern "C" { volatile LONG g_yghv_hvGuestRipWriters = 0; }
extern "C" { volatile LONG g_yghv_hvGuestFirstExitTaken = 0; }

extern "C" void yghv_hv_guest_start_record(UINT64 *ripSet, UINT64 *rspSet,
                                             UINT64 *firstExitRip, UINT64 *realMode,
                                             UINT64 *writers, UINT64 *exitTaken)
{
    *ripSet        = (UINT64)InterlockedCompareExchange64(&g_yghv_hvGuestRipSet, 0, 0);
    *rspSet        = (UINT64)InterlockedCompareExchange64(&g_yghv_hvGuestRspSet, 0, 0);
    *firstExitRip  = (UINT64)InterlockedCompareExchange64(&g_yghv_hvGuestFirstExitRip, 0, 0);
    *realMode      = (UINT64)(UINT32)InterlockedCompareExchange(&g_yghv_hvRealModeAtSetup, 0, 0);
    *writers       = (UINT64)(UINT32)InterlockedCompareExchange(&g_yghv_hvGuestRipWriters, 0, 0);
    *exitTaken     = (UINT64)(UINT32)InterlockedCompareExchange(&g_yghv_hvGuestFirstExitTaken, 0, 0);
}

extern "C" void yghv_hv_guest_start_reset(VOID)
{
    InterlockedExchange64(&g_yghv_hvGuestRipSet, 0);
    InterlockedExchange64(&g_yghv_hvGuestRspSet, 0);
    InterlockedExchange64(&g_yghv_hvGuestFirstExitRip, 0);
    InterlockedExchange(&g_yghv_hvGuestRipWriters, 0);
    InterlockedExchange(&g_yghv_hvGuestFirstExitTaken, 0);
}


extern "C" { volatile LONG64 g_yghv_hvSecondPassReads = 0; }

extern "C" { volatile LONG64 g_yghv_hvFlagDisagrees = 0; }


extern "C" { volatile LONG64 g_yghv_hvEarlyReturns = 0; }

extern "C" void yghv_hv_virtualize_counts(UINT64 *entries, UINT64 *early,
                                             UINT64 *secondPass, UINT64 *disagrees)
{
    UINT64 marked = 0;
    UINT32 i;

    *entries    = (UINT64)InterlockedCompareExchange64(&g_yghv_hvVirtualizeEntries, 0, 0);
    *early      = (UINT64)InterlockedCompareExchange64(&g_yghv_hvEarlyReturns, 0, 0);
    *disagrees  = (UINT64)InterlockedCompareExchange64(&g_yghv_hvFlagDisagrees, 0, 0);

    /*
     * 9.545: report HOW MANY CORES are marked, not the value of one global. With a
     * single flag "1" was ambiguous - it could mean one core or all of them. The
     * count is what distinguishes "only core 0 got virtualized" from "all six did".
     */
    for (i = 0; i < SVM206_MAX_VPD; i++)
    {
        if (InterlockedCompareExchange(&g_yghv_hvSecondPass[i], 0, 0) != 0) marked += 1;
    }
    *secondPass = marked;
}

/*
 * 9.525: HOW MANY CORES TO VIRTUALISE, read from the registry at prepare.
 *
 * This exists because the cost curve is superlinear (44.3x for 12 cores, not
 * 11x - 9.524) and a two-point measurement cannot say where the knee is. This
 * machine has 6 physical and 12 logical cores, so the question "what happens
 * at 6" is the one that decides whether the fix is core pairing or contention,
 * and changing a compile-time constant per sample would mean one rebuild per
 * point.
 *
 * Absent, zero, or unreadable -> all cores: the default behaviour is
 * UNCHANGED, which is the only acceptable default for a parameter a boot
 * depends on.
 */
/*
 * 9.526: COUNT PHYSICAL CORES, NOT LOGICAL PROCESSORS.
 *
 * 9.577: NOTHING CALLS THIS ANY MORE, AND IT IS KEPT ON PURPOSE.
 *
 * The default is now all cores, and both fallbacks in yghv_hv_core_limit were
 * changed to return `available`, so this has zero callers. It stays because it is
 * the ONLY topology query in the tree that answers "how many physical cores does
 * this machine have" -- and that is the number any future experiment about the
 * core-count trade-off needs first. Deleting it would leave an operator with a
 * registry switch and no way to ask the machine what a sensible value is.
 *
 * What is WRONG in the measurement below is the conclusion, not the numbers: the
 * 11.6x was taken in STUB MODE, where the cost is the stub's own hlt/vmmcall spin.
 * Real guest on 12 cores is 1.01-1.05x (9.575). Do not restore the old default on
 * the strength of these two lines.
 *
 * Measured (12-thread benchmark, every logical processor loaded):
 *   6 cores -> 1.7x     <- stub mode
 *   12 cores -> 11.6x   <- stub mode
 *
 * RelationProcessorCore returns ONE record per physical core, and each record
 * carries a Mask listing all the SMT siblings that belong to it. Counting the
 * records is therefore the physical core count, with no CPUID decoding and no
 * assumption that SMT is 2-way.
 *
 * Returns 0 on failure, and every caller treats 0 as "use the supplied
 * available count instead" - a topology query that fails must not silently
 * reduce how much of the machine is virtualised.
 */
extern "C" ULONG yghv_hv_physical_cores(VOID)
{
    ULONG  len    = 0;
    ULONG  count  = 0;
    PUCHAR buf    = nullptr;
    NTSTATUS st;

    /* First call learns the required size and is expected to fail. */
    st = KeQueryLogicalProcessorRelationship(nullptr, RelationProcessorCore,
                                             nullptr, &len);
    if (st != STATUS_BUFFER_TOO_SMALL && st != STATUS_INFO_LENGTH_MISMATCH)
    {
        return 0;
    }

    buf = (PUCHAR)ExAllocatePoolWithTag(NonPagedPool, len, 'pCvS');
    if (buf == nullptr) return 0;

    st = KeQueryLogicalProcessorRelationship(nullptr, RelationProcessorCore,
                                             (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf,
                                             &len);
    if (NT_SUCCESS(st))
    {
        /*
         * The array is a sequence of VARIABLE-LENGTH records - the EX type
         * carries a Size field for exactly this reason, so advancing by
         * sizeof() would walk off the last record and count garbage.
         */
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX it =
            (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)buf;
        PUCHAR end = buf + len;
        while ((PUCHAR)it < end && it->Size != 0)
        {
            if (it->Relationship == RelationProcessorCore) count += 1;
            it = (PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX)
                 ((PUCHAR)it + it->Size);
        }
    }

    ExFreePoolWithTag(buf, 'pCvS');
    return count;
}

/*
 * 9.539: OPT-IN "real Windows context as guest" MODE. DEFAULT OFF.
 *
 * The 2026-08 OS-as-guest conclusion ("platform limit, errata 1363") was drawn
 * from experiments that all ran AFTER 9.443 replaced the guest with a perpetual
 * stub. The reference implementations (Type2-AMD-HV, miniSVM) put the RUNNING
 * Windows thread in the guest instead, and report it working. The intercept-bit
 * comparison shows we already match them there - so the untried variable is the
 * guest CONTEXT, not the VMCB configuration.
 *
 * This flag exists so that trying it cannot touch the shipping path: with it
 * off, YghvHvSetupGuest sets RIP to the stub exactly as before. With it on, RIP
 * and RSP come from the captured Windows context.
 *
 * EXPECTED TO FAIL. 9.442 already established that a guest which is a real
 * thread has no safe exit: the stop path would resume it mid-function with
 * RCX/RBX destroyed and SVM already off. That is why this is a flag and not a
 * new default.
 */
extern "C" int yghv_hv_real_guest_mode(VOID)
{
    static volatile LONG cached = -1;
    UNICODE_STRING  path;
    OBJECT_ATTRIBUTES attrs;
    HANDLE          key = nullptr;
    ULONG           value = 0;
    ULONG           size  = sizeof(value);
    NTSTATUS        st;
    LONG            hit;

    /*
     * 9.552: PINNED OFF AT COMPILE TIME.
     *
     * The registry below is still read (the code path and its comments stay honest),
     * but the answer is discarded. Four 0xD1 bugchecks in one session, every one on a
     * driver code page, and the machine then came back with a BIOS "Remove disks or
     * other media" prompt. A mode that a single `reg add` can arm must not stay
     * armable while its stop path is not understood.
     *
     * The experiment and its measured result are kept: with the flag the early-return
     * path fires (entries=6, early-returns=6); the stub path never reaches it (0).
     *
     * 9.569: UNPINNED -- the gate is open again, and that is the whole point of
     * reopening it. The difference from 9.552 is not courage, it is that the thing
     * below now exists:
     *
     *   (a) the stop path has a written, checkable contract (tests/stub_stack_contract.ps1:
     *       YghvHvGuestStub may not move RSP, and must keep its vmmcall);
     *   (b) the final attempt fails visibly in `sc start` instead of silently at boot
     *       -- if the guest wedges, the service never reaches RUNNING and nothing is
     *       left armed on a half-virtualised machine;
     *   (c) the way out no longer depends on the guest cooperating: see
     *       yghv_hv_force_devirtualize() -- a non-virtualising physical core can
     *       reach every VMCB and clear EFER.SVME from INSIDE the guest.
     *
     * (c) is the substantive change. 9.550 concluded "结构上缺一个 host 执行流" and
     * that was true of the DPC fan-out it examined; it is not true of a core that was
     * never virtualised. What was missing was not a host thread, it was an
     * EXECUTION CONTEXT OUTSIDE THE GUEST -- and six of the twelve logical processors
     * already are one, because 206 virtualises physical cores only (9.527).
     *
     * 9.572: PINNED OFF AGAIN, AND HARDER THAN 9.552.
     *
     * 9.569 unpinned it on the argument that the stop path was now checkable
     * (stub_stack_contract) and that a never-virtualised core could force SVME=0
     * through the VMCB by physical address. Both claims are true and neither is
     * sufficient. Measured, in this order:
     *
     *   10:30  stub-mode load/unload with the new forced-devirtualization code in
     *          place: RUNNING, sys-health clean, unload 0.177 s, invmrun=0x0. Pass.
     *   10:31  `reg add RealGuestMode=1`, `sc start`: RUNNING in 0.24 s,
     *          entries=6 / early-returns=6, sys-health clean, stable 10 s. Pass.
     *   10:32  `sc stop` -> 0xD1 P1=0xfffff805644885ee P2=0xe P3=8 P4=same.
     *          FAILURE_BUCKET: AV_CODE_AV_STACKPTR_ERROR_PAGED_IP yghv_pa+0x285ee.
     *          Then two hard freezes on the following boots.
     *
     * So the fifth and sixth failures on this path came AFTER every safeguard I
     * added, and they came at the same place as the first four: the unload, on a
     * driver code page, with the guest having executed a Windows thread's frame.
     *
     * The distinguishing fact is not in the counters - it is in what the counters
     * did NOT show: `invmrun at unload = 0x6` this time, not 0x0. Six cores were
     * still inside VMRUN when DriverUnload went on. yghv_hv_force_devirtualize()
     * cleared SVME in all six VMCBs and the cores still did not come back, because
     * clearing SVME only ejects a core at its NEXT #VMEXIT, and a guest running
     * arbitrary Windows code can go a long time without one - or forever.
     *
     * That is the structural gap, stated precisely for the first time:
     *   SVME=0 is a TRAP CONDITION, not a WAKE. It ejects a core that is already
     *   leaving; it cannot evict a core that is not.
     *
     * Reopening this needs an exit that is guaranteed to be taken, on a core we do
     * not control. Nothing in this tree currently provides one. Do not unpin again
     * on the strength of a better check - the checks were all green both times.
     *
     * ------------------------------------------------------------------------
     * 9.573: THE EXIT IS NO LONGER THE PROBLEM, AND THE 0xD1 HAS A DIAGNOSIS.
     *
     * The sentence above is still correct about SVME: clearing it cannot evict a
     * core that is not leaving. But it named the wrong defect. The cores were not
     * stuck because the stop signal was too weak - they were stuck because the
     * THREAD THAT OWNS THE SUSPENDED VMRUN FRAME HAD ALREADY BEEN TERMINATED, BY
     * THE GUEST, minutes earlier.
     *
     * The chain, in the code that ships today:
     *
     *   SvVirtualizeProcessor: RtlCaptureContext  -> guest RIP = the instruction
     *                                                 after that call
     *   guest resumes there, sees "second pass", returns through the normal
     *   epilogue, unwinds into YghvHvVirtualizeC, returns into YghvHvCoreThread
     *   ...
     *   YghvHvCoreThread: yghv_hv_real_guest_tick();              <- ONE tick
     *                    InterlockedIncrement(&...CoresExitedAsm);
     *                    terminateFn(STATUS_SUCCESS);              <- THREAD ENDS
     *
     * Every one of those instructions executes INSIDE the guest. So the kernel
     * stack that YghvHvLaunchVm is still sitting on gets discarded, and the VMRUN
     * frame that will one day try to return into it points at freed memory. That
     * is the 0xD1 at YghvHvLaunchVm+0x1E: `vmsave` fetching from a dead page.
     *
     * Measured both ways, same build, same machine:
     *   stub mode     : invmrun at unload = 0x0
     *   real guest    : invmrun at unload = 0x6      <- six orphaned frames
     *
     * The 0x6 is the smoking gun. It was never "a counter that did not move"; it
     * was six cores whose stack of record no longer existed.
     *
     * 9.573 changes the one line that caused it: the real-guest tail now LOOPS on
     * the tick and never reaches terminateFn. The thread lives, the stack stays,
     * and the stop handshake has an exit to answer every millisecond.
     *
     * So the gate below is armed again - as a REGISTRY-VISIBLE opt-in, exactly like
     * 9.540 had it, with the pin still available at compile time.
     */
#if defined(YGHV_REAL_GUEST_PINNED) && YGHV_REAL_GUEST_PINNED
    return 0;
#endif

    hit = InterlockedCompareExchange(&cached, -1, -1);
    if (hit != -1) return (int)hit;

    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet"
                                L"\\Services\\yghvpa\\Parameters");
    InitializeObjectAttributes(&attrs, &path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);

    if (NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &attrs)))
    {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, L"RealGuestMode");
        st = ZwQueryValueKey(key, &name, KeyValuePartialInformation, nullptr, 0, &size);
        if (st == STATUS_BUFFER_OVERFLOW || st == STATUS_BUFFER_TOO_SMALL)
        {
            void *buf = ExAllocatePoolWithTag(NonPagedPool, size, 'gEvR');
            if (buf != nullptr)
            {
                st = ZwQueryValueKey(key, &name, KeyValuePartialInformation, buf, size, &size);
                if (NT_SUCCESS(st))
                {
                    KEY_VALUE_PARTIAL_INFORMATION *kv =
                        static_cast<KEY_VALUE_PARTIAL_INFORMATION *>(buf);
                    if (kv->Type == REG_DWORD && kv->DataLength >= sizeof(ULONG))
                    {
                        value = *reinterpret_cast<ULONG *>(kv->Data);
                    }
                }
                ExFreePoolWithTag(buf, 'gEvR');
            }
        }
        ZwClose(key);
    }

    /*
     * 9.577: DEFAULT IS NOW ON. The registry value is therefore a DISABLE switch,
     * not an enable switch -- the meaning is INVERTED relative to 9.569 and earlier.
     *
     * That inversion is the whole point of the change and it must be read together
     * with this code, not the old notes:
     *
     *   9.576 measured this mode as strictly better than the previous default --
     *   12 cores, real guest, 1.01-1.05x throughput and G25 17/17, versus
     *   6 cores, stub mode, 1.13-1.34x and 15/17. No measured configuration makes
     *   the old default preferable, so a fresh load must not get it.
     *
     * Keeping the OLD convention would have made an absent key mean "off", so the
     * value is now read as "disabled when explicitly non-zero". Consequence, stated
     * because it is a behaviour change for anyone who already wrote the key: a
     * machine carrying `RealGuestMode=1` from the old convention is now DISABLED by
     * its own override. That errs toward the proven stub path rather than toward the
     * newer one, which is the direction an accident should fall.
     */
    {
        LONG disable = InterlockedCompareExchange(&g_yghv_hvRealGuestDisabled, -1, -1);
        if (disable == -1)
        {
            disable = (value != 0) ? 1 : 0;
            InterlockedExchange(&g_yghv_hvRealGuestDisabled, disable);

            /*
             * 9.578 (ISSUES P0-2): SAY WHICH WAY THE OVERRIDE WENT.
             *
             * 9.577 inverted this value's meaning, so a machine carrying
             * `RealGuestMode=1` from the OLD convention now runs STUB MODE and
             * reports nothing about it. The observable symptom is
             * `virt-counts: early-returns=0` - which is also the NORMAL reading in
             * stub mode, so it cannot distinguish "you disabled it" from "it is off
             * by default". A user upgrading has no way to tell which happened.
             *
             * So the decision is written to progress.log exactly once per load,
             * together with the raw registry value that caused it. That turns an
             * invisible semantic change into a line someone can read.
             *
             * Three cases, all distinguishable:
             *   key absent  -> no line (default ON, nothing surprising)
             *   key = 0     -> no line (explicitly enabled, same as default)
             *   key != 0    -> one line naming the raw value
             *
             * PASSIVE_LEVEL is satisfied here: the only callers of this function
             * are SvPrepareForVirtualization / YghvHvCoreThread on their own
             * PASSIVE paths, and yghv_trace's contract requires exactly that
             * (see its comment: blocking I/O, no IRQL guard by design).
             */
            if (disable != 0)
            {
                yghv_trace("hv real guest DISABLED by registry "
                           "(RealGuestMode non-zero = stub mode; 9.577 inverted "
                           "this meaning)");
                yghv_trace_u64("hv RealGuestMode raw", (UINT64)value);
            }
        }
        hit = (disable != 0) ? 0 : 1;
    }
    InterlockedExchange(&cached, hit);
    return (int)hit;
}

extern "C" ULONG yghv_hv_core_limit(ULONG available)
{
    UNICODE_STRING  path;
    OBJECT_ATTRIBUTES attrs;
    HANDLE          key = nullptr;
    ULONG           value = 0;
    ULONG           size  = sizeof(value);
    NTSTATUS        st;

    RtlInitUnicodeString(&path, L"\\Registry\\Machine\\System\\CurrentControlSet"
                                L"\\Services\\yghvpa\\Parameters");
    InitializeObjectAttributes(&attrs, &path,
                               OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, nullptr, nullptr);

    st = ZwOpenKey(&key, KEY_QUERY_VALUE, &attrs);
    if (!NT_SUCCESS(st))
    {
        /* 9.577: no Parameters key -> ALL cores.
         *
         * The comment that used to be here said PHYSICAL cores was "the measured
         * optimum" because 12 cores cost 11.6x on a 12-thread load. 9.575 re-measured
         * it and that 11.6x belongs to STUB MODE: the cost was the stub's own
         * hlt/vmmcall spin (1,255,119 exits against real guest's 27,914). With the
         * guest being Windows itself, 12 cores costs 1.01-1.05x -- and 9.576 got
         * G25 17/17 on all twelve where the 6-core default got 15/17.
         *
         * There is no measured configuration in which limiting the core count helps.
         * The override stays (a machine with a different core count, or a specific
         * problem, needs a way out) but the default is every processor the OS offers.
         */
        return available;
    }

    {
        UNICODE_STRING name;
        RtlInitUnicodeString(&name, L"CoreCount");
        st = ZwQueryValueKey(key, &name, KeyValuePartialInformation,
                             nullptr, 0, &size);
        /* The first call is expected to fail: it is how the size is learned. */
        if (st == STATUS_BUFFER_OVERFLOW || st == STATUS_BUFFER_TOO_SMALL)
        {
            void *buf = ExAllocatePoolWithTag(NonPagedPool, size, 'mCvS');
            if (buf != nullptr)
            {
                st = ZwQueryValueKey(key, &name, KeyValuePartialInformation,
                                     buf, size, &size);
                if (NT_SUCCESS(st))
                {
                    KEY_VALUE_PARTIAL_INFORMATION *kv =
                        static_cast<KEY_VALUE_PARTIAL_INFORMATION *>(buf);
                    if (kv->Type == REG_DWORD && kv->DataLength >= sizeof(ULONG))
                    {
                        value = *reinterpret_cast<ULONG *>(kv->Data);
                    }
                }
                ExFreePoolWithTag(buf, 'mCvS');
            }
        }
    }

    ZwClose(key);

    if (value == 0)
    {
        /* 9.577: 0 means "no explicit override" -> ALL cores, same as an absent key.
         * See the note at the top of this function: the 11.6x that justified the old
         * physical-core default was a STUB-MODE measurement. */
        return available;
    }
    if (value > available) value = available;
    return value;
}


/*
 * 9.521: HANDLER-COST INSTRUMENTATION.
 *
 * ARCH-02c: per-VCPU slot counters g_yghv_hvTele[slot].handlerTscTotal /
 * .handlerTscCount, once per sampled exit; PASSIVE readers sum all 64 slots.
 * Historical 9.521 data (~22,700 contended InterlockedAdd64/s; 0.31us/exit
 * = 0.7% machine) measured the OLD two-global version; it moved this tree
 * from "optimise the handler" to "optimise the core count". */
/* ARCH-02c: handler TSC accumulators moved into g_yghv_hvTele[slot]; the old
 * globals are removed (read/reset functions below aggregate per-slot fields). */

extern "C" void yghv_hv_handler_tsc_read(UINT64 *total, UINT64 *count)
{
    /* ARCH-02c: PASSIVE aggregation over per-VCPU slots (non-atomic snapshot;
     * totals are monotonic and may lag by exits concurrent with this loop). */
    UINT64 t = 0, c = 0;
    for (UINT32 i = 0; i < YGHV_HV_TELE_SLOTS; i++) {
        t += HvTeleLoad64(&g_yghv_hvTele[i].handlerTscTotal);
        c += HvTeleLoad64(&g_yghv_hvTele[i].handlerTscCount);
    }
    *total = t;
    *count = c;
}

extern "C" void yghv_hv_handler_tsc_reset(VOID)
{
    /* ARCH-02c: PASSIVE per-slot clear (same not-stop-the-world semantics as
     * the old two exchanges; active exits during the loop may still add). */
    for (UINT32 i = 0; i < YGHV_HV_TELE_SLOTS; i++) {
        InterlockedExchange64(&g_yghv_hvTele[i].handlerTscTotal, 0);
        InterlockedExchange64(&g_yghv_hvTele[i].handlerTscCount, 0);
    }
}


extern "C" LONG yghv_hv_cores_started(VOID)
{
    return InterlockedCompareExchange(&g_yghv_hvCoresStarted, 0, 0);
}

/*
 * 9.556: HOW MANY CORES ACTUALLY HOLD A VPD.
 *
 * The unload waiter in main.c compared the stopped counter against
 * KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS) - 12 here - while 206
 * virtualizes six cores. An unsatisfiable bound is why every unload cost ~2-4 s no
 * matter how correct the counter was (9.555 fixed the counter; the time did not
 * move, which is what exposed the bound).
 *
 * This is the number the waiter should compare against: the cores that exist, not
 * the logical CPUs the machine happens to have.
 */
extern "C" int yghv_hv_vpd_count(VOID)
{
    int n = 0;
    UINT32 i;

    for (i = 0; i < SVM206_MAX_VPD; i++)
    {
        if (g_yghv_hvLiveVpd[i] != NULL) n += 1;
    }
    return n;
}

extern "C" LONG yghv_hv_cores_exited(VOID)
{
    /*
     * 9.555: read the ALIAS, not the static.
     *
     * The exit path increments g_yghv_hvCoresExitedAsm from Assembly (YghvHvLeaveToHost,
     * immediately before terminating the thread). Reading the static here would
     * report 0 forever on that path - an accessor that lies is worse than no
     * accessor, because the next investigation would trust it.
     */
    return InterlockedCompareExchange(&g_yghv_hvCoresExitedAsm, 0, 0);
}

extern "C" { volatile LONG g_VmrunStopRequested = 0; }
/* How many VMRUN loops have taken the exit. The waiter needs a NUMBER, not a
 * flag: "I asked them to stop" and "they stopped" are different facts, and this
 * session lost 15 machines to confusing the two. */
/* 9.416: non-static and extern "C" for the same reason as g_VmrunStopRequested -
 * the ASM loop increments it directly, without a call. */
/*
 * 9.414: called once per VMRUN-loop iteration, from SvLV10 in
 * yghv_hv_x64.asm. Only interlocked reads - no kernel API - so it is
 * callable with GIF clear inside the VM-exit frame. That is the requirement that
 * forced this into the ASM loop: the previous location (SvHandleVmExit) only runs
 * on a #VMEXIT, and the guest restarts from the same RIP, so it never ran.
 *
 * Returns 1 when the loop should leave; the ASM then takes the normal SvLV20
 * exit, the same one the handler uses, so there is still exactly one exit path.
 *
 * The request is NOT cleared here (9.412). Consuming it would mean the first core
 * to arrive stops and the rest keep running - the "stopped=1 / active=12" shape.
 */
extern "C" int YghvHvVmrunShouldExit(VOID)
{
    /*
     * 9.443: THIS NO LONGER INCREMENTS THE COUNTER, AND THAT FIXES A REAL BUG.
     *
     * It used to do `InterlockedIncrement(&g_VmrunStopped)` on every call. Now that
     * the stub ticks on every iteration, that would increment once per tick - so
     * `g_VmrunStopped` would race past the core count in microseconds and the unload
     * waiter would conclude "all cores stopped" while eleven of them were still
     * running. A counter that measures ticks is not a counter of cores.
     *
     * The core count is incremented exactly once per core, in YghvHvCoreThread, which
     * a core reaches only after SvLV20 has taken it out of the guest permanently and
     * control has returned through YghvHvLeaveToHost and the entry trampoline.
     * That is the number DriverUnload actually needs.
     */
    return (InterlockedCompareExchange(&g_VmrunStopRequested, 0, 0) != 0) ? 1 : 0;
}

/*
 * 9.443: THE ABOVE IS NOW THE DESIGN'S CENTREPIECE, NOT DEAD CODE.
 *
 * History, because it matters: 9.419 deleted the ASM loop's check and left this
 * function with no callers, so g_VmrunStopped was identically zero and the unload
 * wait could only time out (9.440). 9.442 then established why the loop cannot
 * simply be asked to stop from inside SvHandleVmExit: SvLV20's `jmp rbx` RESUMES
 * THE GUEST at an arbitrary instruction boundary with SVM already off, which is
 * silent corruption for any thread that was not sitting inside __cpuidex.
 *
 * The way out is the one this function always described: the guest must be code
 * that WE wrote and that WE can stop at a point of our choosing. 9.443 makes that
 * true - the 206 guest becomes a dedicated stub whose loop reads this flag and
 * ends in a vmmcall when it is set. Then:
 *
 *   - the stop point is inside our own stub, where no Windows register is live;
 *   - the exit is a vmmcall, an intercepted instruction, so SvLV20's resume lands
 *     on OUR next instruction rather than someone's mid-function PC;
 *   - each core runs its own thread, so the VMRUN frame that never returns
 *     belongs to that thread and is never unmapped out from under a live core.
 *
 * This predicate is what those loops consult. It is reached through a vmmcall the
 * handler answers, NOT from the ASM frame - which is why the call-site constraint
 * that killed 9.413/9.414/9.416 no longer applies.
 */

/*
 * 9.422: A GLOBAL COUNT OF CORES THAT ARE INSIDE vmrun RIGHT NOW.
 *
 * 9.421 established the real crash instruction: `vmsave rax` at YghvHvLaunchVm+0xD,
 * the first instruction after vmrun returns. It writes the guest state back into
 * the VMCB whose physical address is in rax - and if svm_core_cleanup has already
 * freed that VMCB, the write faults at DISPATCH (0xD1, 8 bytes).
 *
 * The race is therefore not "the loop would not stop". It is:
 *
 *     core A: inside vmrun, guest running
 *     core B: DriverUnload -> svm_core_cleanup frees A's VMCB
 *     core A: vmrun returns, executes vmsave -> writes freed memory
 *
 * No check placed on the loop's back-edge can help, because vmsave runs BEFORE the
 * back-edge. What is needed is the other side of the constraint: the teardown must
 * know whether anyone is still inside vmrun.
 *
 * Not per-core: VIRTUAL_PROCESSOR_DATA has no core index (HostStackLayout carries
 * GuestVmcbPa/HostVmcbPa/Self/Padding1/Reserved1 only), so the ASM cannot index a
 * per-core array. A global count needs no index and answers the only question
 * DriverUnload has: "is anybody inside".
 *
 * The ASM does `lock inc` before vmrun and `lock dec` after it - two stores with
 * no branch, no call, touching neither rsp nor rcx, so they are safe in this frame
 * in a way the 9.416 conditional check was not.
 */
extern "C" { volatile LONG g_inVmrunCount = 0; }

/*
 * 9.752: the host-RSP assertions the ASM feeds.
 *
 * 9.751 established the fact this exists to chase: the 0x1E crash had RSP inside
 * a per-CPU block, nowhere near the thread's stack, and that address held a real
 * stack frame. On #VMEXIT the hardware restores the host RSP from the VM_HSAVE
 * area, so the value is worth checking at the first instant it exists.
 *
 * The ASM stores the raw RSP into g_hostRspLast before any push (see the block
 * after vmsave). The judgement happens here, at the top of SvHandleVmExit, for
 * one reason: by the time C runs, the stack that carried the call is by
 * definition usable, so anything this function records is trustworthy. Reading
 * the layout from ASM would have needed rcx or a push, both of which would have
 * defeated the purpose of checking before the damage.
 *
 * g_hostRspMismatch counts exits whose RSP was outside the host stack page. A
 * non-zero value after an unload is a measurement, not a guess: it means the
 * hardware handed back a stack pointer this driver never gave it.
 */
extern "C" {
    volatile LONG  g_hostRspMismatch = 0;   /* ASM increments this on a bad page */
    volatile LONG64 g_hostRspLast    = 0;   /* ASM stores the offending RSP */
}



/* g_hostRspMismatch is a LONG (the ASM declares it as dword), so it is read with
 * the 32-bit interlocked form -- mixing the two widths on one object is
 * undefined on x64 and would have been a fresh bug in the checker itself. */
extern "C" LONG64 yghv_hv_host_rsp_mismatch(VOID)
{
    return (LONG64)InterlockedCompareExchange(&g_hostRspMismatch, 0, 0);
}

extern "C" LONG64 yghv_hv_host_rsp_last(VOID)
{
    return InterlockedCompareExchange64(&g_hostRspLast, 0, 0);
}

/*
 * 9.462: how many parked cores the last stop request actually woke.
 *
 * This is the replacement for "the stub ticks, so the flag is checked constantly".
 * A zero here after a `sc stop` would mean no core was ever woken, i.e. the unload
 * would hang waiting for threads that are asleep in hlt - a silent, permanent
 * STOP_PENDING. Reporting it turns that into a number a caller can read.
 */
static volatile LONG64 g_yghv_hvKickedCores = 0;

extern "C" LONG64 yghv_hv_kicked_cores(VOID)
{
    return InterlockedCompareExchange64(&g_yghv_hvKickedCores, 0, 0);
}

/*
 * 9.783j: THE THREE #DB COUNTERS HAD NO READER EITHER.
 *
 * Same shape as the force-devirt counters fixed in this round: file-static,
 * incremented in the #DB path, and never read by anything. g_DrHits says how
 * many debug-register faults we consumed, g_DrInjected how many we reflected to
 * the guest, g_DrStale how many DR6 bits had no matching entry (cleared + RF).
 * Those three numbers are exactly how a reader tells "the guest never set a DR
 * breakpoint" apart from "we swallowed it and told nobody".
 *
 * They cannot be printed where they are counted: that is the #DB exit at
 * DISPATCH with GIF=0, and 9.373 measured 0x139 at 20 Hz for exactly that
 * (a trace call from a VMEXIT path). So they are exposed here as accessors and
 * reported once at unload, from PASSIVE, next to the hide-vpd readings.
 */
extern "C" UINT64 yghv_hv_dr_hits(VOID)
{
    return (UINT64)InterlockedCompareExchange64(&g_DrHits, 0, 0);
}

extern "C" UINT64 yghv_hv_dr_injected(VOID)
{
    return (UINT64)InterlockedCompareExchange64(&g_DrInjected, 0, 0);
}

extern "C" UINT64 yghv_hv_dr_stale(VOID)
{
    return (UINT64)InterlockedCompareExchange64(&g_DrStale, 0, 0);
}

extern "C" int yghv_hv_invmrun_count(VOID)
{
    return (int)InterlockedCompareExchange(&g_inVmrunCount, 0, 0);
}

extern "C" void yghv_hv_vmrun_stop_request(VOID)
{
    /*
     * 9.462: SET THE FLAG, THEN WAKE THE PARKED CORES.
     *
     * Order matters: a core that wakes must find the flag already set, or it takes
     * the injected event, runs the handler, sees "not stopping", and parks again -
     * and the wake is wasted. Flag first, kick second.
     *
     * The kick is what replaces the old `vmmcall` tick. Without it a parked core
     * would never take a VMEXIT and YghvHvVmrunShouldExit would never run, which is
     * why 9.432 could not simply delete vmmcall.
     */
    extern LONG yghv_hv_kick_parked_cores(VOID);
    LONG kicked;

    InterlockedExchange(&g_VmrunStopRequested, 1);
    kicked = yghv_hv_kick_parked_cores();
    InterlockedExchange64(&g_yghv_hvKickedCores, (LONG64)kicked);
}

extern "C" int yghv_hv_vmrun_stop_pending(VOID)
{
    return (int)InterlockedCompareExchange(&g_VmrunStopRequested, 0, 0);
}

/*
 * 9.762: THE TWO _clear FUNCTIONS BELOW HAVE NO CALLERS, AND THAT IS CORRECT.
 *
 * Audited because 9.760 found a real defect the same way -- a function with a
 * definition and zero callers (yghv_hv_unregister_vpd). These two look identical
 * from the outside and are not:
 *
 *   g_VmrunStopRequested is a module-scope global initialised to 0 (line 2483).
 *   The image's data section is re-initialised on every load, so a later load
 *   ALWAYS starts with the flag clear. Clearing it at unload would be a no-op
 *   that only makes a reader believe something depended on it.
 *
 *   Within one load the flag staying 1 after a stop request is the intent: every
 *   core that has not left yet must still see "stop" when it takes its next exit.
 *
 * The `yghv_hv_to_stop_clear` declaration that used to sit here had no definition
 * anywhere in the tree. Nothing called it, so it linked; the first caller would
 * have failed the link. Removed rather than left to look like a working API.
 */
extern "C" void yghv_hv_vmrun_stop_clear(VOID)
{
    InterlockedExchange(&g_VmrunStopRequested, 0);
    /*
     * 9.566: the g_VmrunStopped zeroing that used to live here is gone with the
     * variable. It was the ONLY writer of a counter nobody read, so the two
     * statements cancelled out -- and worse, they made the audit's "no writer"
     * finding depend on remembering that a zero store is not a progress signal.
     */
}

/* How many loops have left. Compared against the core count by the waiter. */
/*
 * 9.404: read-only accessors for the pre-teardown snapshot.
 *
 * 9.566: this used to return g_VmrunStopped, which had no incrementer since 9.419
 * deleted the ASM-side check -- so the snapshot recorded a constant zero and the
 * dump read as "nothing was ever stopped", which is not a measurement, it is a
 * decorated zero. It now reads the same object the waiter reads, so the snapshot
 * answers the question it was written to answer.
 *
 * NOTE: FIELD MEANING CHANGED, FUNCTION NAME DID NOT. Cross-session dumps taken
 * before 9.566 hold 0 there and must not be compared against newer dumps.
 */
extern "C" ULONG_PTR yghv_hv_vmrun_stopped_for_trace(VOID)
{
    return (ULONG_PTR)InterlockedCompareExchange(&g_yghv_hvCoresExitedAsm, 0, 0);
}

extern "C" LONG yghv_hv_cpuid_view_for_trace(VOID)
{
    return InterlockedCompareExchange(&g_CpuidView, 0, 0);
}

extern "C" int yghv_hv_vmrun_stopped_count(VOID)
{
    /*
     * 9.443: THIS NOW REPORTS CORES THAT ACTUALLY LEFT, NOT TICKS.
     *
     * It used to read g_VmrunStopped, which YghvHvVmrunShouldExit incremented on
     * every call. With the stub ticking per iteration that would have counted
     * heartbeats, so the unload waiter would see "12 cores stopped" after twelve
     * ticks - microseconds - while every core was still in its VMRUN loop. The
     * waiter would then free the VMCB and NPT out from under twelve live cores.
     *
     * The stopped counter (_Asm) is incremented once per core, in the ASM exit
     * path / YghvHvCoreThread, after
     * SvLV20 has taken that core out of the guest for good and control has unwound
     * back through the entry trampoline. That is the only number that means what the
     * caller thinks it means.
     */
    /* 9.555: ASM increments the alias; read the same object. */
    return (int)InterlockedCompareExchange(&g_yghv_hvCoresExitedAsm, 0, 0);
}

/* 9.441: the exit counter's read-only door, for the pre-teardown snapshot and
 * for any control-plane readout. Returns the raw value. */
extern "C" LONG64 yghv_hv_exits_count(VOID)
{
    return (LONG64)HvTeleSumExits();
}

extern "C" LONG64 yghv_hv_vmmcalls_count(VOID)
{
    return (LONG64)HvTeleSumVmmcalls();
}

extern "C" int yghv_hv_bp_int3_intercept(UINT32 on)
{
    InterlockedExchange(&g_BpInt3Intercept, on ? 1 : 0);
    return 1;
}

/*
 * 9.464: READ ONE LIVE CORE'S GUEST STATE, because "hlt does nothing" is a
 * symptom with three different causes and I could not tell them apart.
 *
 * Measured shape of the problem: the stub runs `hlt / mov rax,1 / vmmcall / jmp`
 * and vmmcall still fires ~12.6 million times per second, i.e. hlt returns
 * immediately every time. Three candidates, and each needs a different fix:
 *
 *   RFLAGS.IF == 0    -> hlt cannot be woken by maskable interrupts, so it would
 *                        WAIT, not return. (Rules this out if IF is 1.)
 *   VIntr pending     -> the virtual interrupt is already asserted, so the core
 *                        services "a pending interrupt" and falls straight through
 *                        hlt. This is the most likely one: nothing in this tree
 *                        ever clears VIntr, and 9.448's `events` experiments wrote
 *                        EventInj freely.
 *   InterruptShadow   -> a stale shadow makes the next sti-window instruction
 *                        behave differently, but by itself does not un-park hlt.
 *
 * Returns 0 if no core is registered. Otherwise fills the caller's 5 qwords:
 *   [0] Rflags   [1] VIntr   [2] InterruptShadow   [3] EventInj   [4] core index
 */
extern "C" LONG yghv_hv_guest_state(UINT64 *out)
{
    if (!out)
        return 0;

    for (UINT32 i = 0; i < SVM206_MAX_VPD; i++)
    {
        PVIRTUAL_PROCESSOR_DATA vp = g_yghv_hvLiveVpd[i];

        if (vp == NULL)
            continue;

        out[0] = vp->GuestVmcb.StateSaveArea.Rflags;
        out[1] = vp->GuestVmcb.ControlArea.VIntr;
        out[2] = vp->GuestVmcb.ControlArea.InterruptShadow;
        out[3] = vp->GuestVmcb.ControlArea.EventInj;
        out[4] = (UINT64)i;
        return 1;
    }
    return 0;
}

extern "C" int yghv_hv_bp_int3_intercept_get(VOID)
{
    return (int)InterlockedCompareExchange(&g_BpInt3Intercept, 0, 0);
}

/*
 * 9.671: what the per-core alignment actually did. [0] flips, [1] core mask.
 * Both are written only on the VMRUN path that owns the bit, so a non-zero mask
 * is proof that at least that many cores run with the policy applied - unlike
 * the policy flag, which is proof of nothing.
 */
extern "C" int yghv_hv_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask)
{
    if (aligns)
        *aligns = (UINT64)InterlockedCompareExchange64(&g_BpInt3Aligns, 0, 0);
    if (mask)
        *mask = (UINT64)InterlockedCompareExchange64(&g_BpInt3CoreMask, 0, 0);
    return 1;
}

/* Real-TSC ticks per millisecond, measured once. Used only for the freeze
   deadline. A loose estimate is fine: the deadline exists to bound a hang, not to
   be exact. */
static LONG64 yghv_hv_tsc_per_ms(void)
{
    static volatile LONG64 cached = 0;
    LONG64 v = InterlockedCompareExchange64(&cached, 0, 0);
    if (v)
        return v;
    {
        UINT64 t0 = __rdtsc();
        LARGE_INTEGER li;
        li.QuadPart = -10000;                    /* 1 ms in 100ns units */
        KeDelayExecutionThread(KernelMode, FALSE, &li);
        v = (LONG64)(__rdtsc() - t0);
        if (v <= 0)
            v = 1000000;                         /* absurd fallback rather than 0 */
        InterlockedExchange64(&cached, v);
    }
    return v;
}

extern "C" int yghv_hv_tsc_apply_all(UINT32 arm);

/*!
    @brief      Set the constant offset. PASSIVE (control plane).
    @result     always 1 — any offset is a legal offset.
*/
extern "C" int yghv_hv_tsc_offset_set(UINT64 offset)
{
    InterlockedExchange64(&g_TscOffset, (LONG64)offset);
    return 1;
}

extern "C" UINT64 yghv_hv_tsc_offset_get(VOID)
{
    return (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
}

/*!
    @brief      Freeze or thaw the clock FOR ONE CR3, with a hard deadline.

    @params     on        1 = freeze, 0 = thaw
    @params     cr3       the address space to freeze (0 refuses: see below)
    @params     max_ms    the deadline in real milliseconds; clamped to [1, 10000]

    @result     1 on success, 0 if refused.

    @details    A freeze with cr3 == 0 is REFUSED. A global freeze is what hung the
                machine on the first attempt (9.369.2), and "refuse the shape that
                already cost a reboot" is cheaper than remembering not to use it.
                Callers that want to think they froze everything can pass a CR3
                that matches everything - but they have to say so explicitly.

                The deadline is not optional and not advisory: the RDTSC handler
                compares it against the REAL TSC on every intercepted read and
                thaws itself the moment it passes. So the worst case for a freeze
                is `max_ms` of a stopped clock in one address space, and never a
                machine that needs a power cycle.

                Thawing is idempotent: Mode=0 is the only state that matters.
*/
extern "C" int yghv_hv_tsc_freeze(UINT32 on, UINT64 cr3, UINT32 max_ms)
{
    if (!on)
    {
        InterlockedExchange64(&g_TscMode, 0);
        InterlockedExchange64(&g_TscScopeCr3, 0);
        InterlockedExchange64(&g_TscFreezeExpiresAt, 0);
        /*
         * 9.370: THE RELEASE IS A PER-CORE WRITE, NOT A HOPE.
         *
         * 9.369b/c/d all assumed each core would clear its own bit the next time
         * it took an exit. Measured on G36: it did not, exits kept climbing, and
         * one run died of 0x101. So the control plane walks every core here and
         * clears the bit itself, with VmcbClean=0 (the same mechanism the
         * fake-write NCr3 switch has used in production).
         *
         * The walk is attempted EVEN IF the policy flags were already zero: an
         * armed bit can survive from an earlier load (VMCB memory outlives the
         * driver), so thaw is also the "make sure nobody is armed" operation.
         */
        {
            int ok = yghv_hv_tsc_apply_all(0);
            InterlockedExchange(&g_TscInterceptArmed, 0);
            if (!ok)
                InterlockedIncrement64(&g_TscApplyFailures);
        }
        return 1;
    }

    /* A global freeze is refused on purpose. See the note on the state above. */
    if (!cr3)
        return 0;

    if (max_ms == 0)
        max_ms = 1;
    if (max_ms > 10000)
        max_ms = 10000;

    {
        UINT64 off = yghv_hv_tsc_offset_get();
        LONG64 per_ms = yghv_hv_tsc_per_ms();
        UINT64 now = __rdtsc();

        /* Set the deadline FIRST: if a core reads between these stores it must
         * see a valid deadline, not the previous one. */
        InterlockedExchange64(&g_TscFreezeExpiresAt,
                              (LONG64)(now + (UINT64)per_ms * (UINT64)max_ms));
        InterlockedExchange64(&g_TscScopeCr3, (LONG64)(cr3 & ~(UINT64)0xFFF));
        InterlockedExchange64(&g_TscFrozenAt, (LONG64)(now + off));
        InterlockedExchange64(&g_TscBudgetLeft, YGHV_TSC_EXIT_BUDGET);
        InterlockedExchange64(&g_TscMode, 1);
        /*
         * 9.370: arm every core from here. If the walk fails, the freeze is
         * ROLLED BACK rather than left half-armed - a half-armed walk means some
         * cores exit on every RDTSC and others do not, which is both a detection
         * signal and a starvation risk.
         */
        {
            int ok = yghv_hv_tsc_apply_all(1);
            if (!ok)
            {
                InterlockedExchange64(&g_TscMode, 0);
                InterlockedExchange64(&g_TscScopeCr3, 0);
                InterlockedExchange64(&g_TscFreezeExpiresAt, 0);
                (void)yghv_hv_tsc_apply_all(0);
                InterlockedExchange(&g_TscInterceptArmed, 0);
                InterlockedIncrement64(&g_TscApplyFailures);
                return 0;                /* refused: could not arm every core */
            }
            InterlockedExchange(&g_TscInterceptArmed, 1);
        }
    }
    return 1;
}

/*! out[0]=offset out[1]=mode out[2]=frozen_at out[3]=intercepts out[4]=suppressed
    out[5]=intercept bit armed (0/1) out[6]=real rdtsc now, for a caller that wants
    to compute the guest-visible value itself. */
extern "C" void yghv_hv_tsc_stats(UINT64 *out)
{
    if (!out)
        return;
    out[0] = (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
    out[1] = (UINT64)InterlockedCompareExchange64(&g_TscMode, 0, 0);
    out[2] = (UINT64)InterlockedCompareExchange64(&g_TscFrozenAt, 0, 0);
    out[3] = (UINT64)InterlockedCompareExchange64(&g_TscIntercepts, 0, 0);
    out[4] = (UINT64)InterlockedCompareExchange64(&g_TscSuppressed, 0, 0);
    out[5] = (UINT64)InterlockedCompareExchange(&g_TscInterceptArmed, 0, 0);
    out[6] = (UINT64)__rdtsc();
    /* 9.369: the scoping fields, so a caller can tell "frozen" from "frozen for
     * the address space I care about" and can see the deadline it was given. */
    out[7] = (UINT64)InterlockedCompareExchange64(&g_TscScopeCr3, 0, 0);
    out[8] = (UINT64)InterlockedCompareExchange64(&g_TscFreezeExpiresAt, 0, 0);
    out[9] = (UINT64)InterlockedCompareExchange64(&g_TscExpired, 0, 0);
    out[10] = (UINT64)InterlockedCompareExchange64(&g_TscScopedOut, 0, 0);
    out[11] = (UINT64)InterlockedCompareExchange64(&g_TscBudgetLeft, 0, 0);
    out[12] = (UINT64)InterlockedCompareExchange64(&g_TscBudgetHits, 0, 0);
    out[13] = (UINT64)InterlockedCompareExchange64(&g_TscSelfDisarmed, 0, 0);
    out[14] = (UINT64)InterlockedCompareExchange64(&g_TscApplyFailures, 0, 0);
    out[15] = (UINT64)InterlockedCompareExchange64(&g_TscCoreHits, 0, 0);
    out[16] = (UINT64)InterlockedCompareExchange64(&g_TscCoreMisses, 0, 0);
}

extern "C" int yghv_hv_tsc_armed(VOID)
{
    return (int)InterlockedCompareExchange(&g_TscInterceptArmed, 0, 0);
}

extern "C" void yghv_hv_tsc_mark_armed(VOID)
{
    InterlockedExchange(&g_TscInterceptArmed, 1);
}

/*!
    @brief      Is an RDTSC intercept worth paying for right now?

    @details    RDTSC is one of the hottest instructions a guest executes — timing
                loops, KASLR-seed checks and every profiler hit it thousands of
                times a second. Arming the intercept turns each of those into a
                #VMEXIT, which is both a large slowdown and a detection signal in
                its own right (9.343's exit-latency counters measure exactly that).

                A CONSTANT OFFSET NEEDS NO INTERCEPT: hardware applies TscOffset
                itself. So the intercept is armed only when the policy asks for
                something the hardware cannot do — i.e. frozen time.

                This predicate is what keeps "Tier 5.1 is available" from becoming
                "Tier 5.1 is always on". A test that wants to observe RDTSC exits
                must first ask for a freeze; one that only sets an offset should
                see no exits at all, and that difference is itself checkable.
*/
extern "C" int yghv_hv_tsc_wanted(VOID)
{
    return (InterlockedCompareExchange64(&g_TscMode, 0, 0) != 0) ? 1 : 0;
}

/*
 * SimpleSVM specific constants.
 */

/*!
    @brief      Breaks into a kernel debugger when it is present.

    @details    This macro is emits software breakpoint that only hits when a
                kernel debugger is present. This macro is useful because it does
                not change the current frame unlike the DbgBreakPoint function,
                and breakpoint by this macro can be overwritten with NOP without
                impacting other breakpoints.
 */
#define SV_DEBUG_BREAK() \
    if (KD_DEBUGGER_NOT_PRESENT) \
    { \
        NOTHING; \
    } \
    else \
    { \
        __debugbreak(); \
    } \
    reinterpret_cast<void*>(0)

//
// A power state callback handle.
//
static PVOID g_PowerCallbackRegistration;

/* 9.404: the registration is static, so the pre-teardown snapshot cannot reach it
 * by link. This is the read-only door. */
extern "C" ULONG_PTR yghv_hv_power_cb_for_trace(VOID)
{
    return (ULONG_PTR)(g_PowerCallbackRegistration ? 1 : 0);
}

/*!
    @brief      Sends a message to the kernel debugger.

    @param[in]  Format - The format string to print.
 */
#pragma prefast(push)
#pragma prefast(disable : 26826, "C-style variable arguments needed for DbgPrint.")
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_same_
static
VOID
SvDebugPrint (
    _In_z_ _Printf_format_string_ PCSTR Format,
    ...
    )
{
    va_list argList;

    va_start(argList, Format);
    vDbgPrintExWithPrefix("[SimpleSvm] ",
                          DPFLTR_IHVDRIVER_ID,
                          DPFLTR_ERROR_LEVEL,
                          Format,
                          argList);
    va_end(argList);
}
#pragma prefast(pop)

/*!
    @brief      Allocates page aligned, zero filled physical memory.

    @details    This function allocates page aligned nonpaged pool. The
                allocated memory is zero filled and must be freed with
                SvFreePageAlingedPhysicalMemory. On Windows 8 and later versions
                of Windows, the allocated memory is non executable.

    @param[in]  NumberOfBytes - A size of memory to allocate in byte. This must
                be equal or greater than PAGE_SIZE.

    @result     A pointer to the allocated memory filled with zero; or NULL when
                there is insufficient memory to allocate requested size.
 */
__drv_allocatesMem(Mem)
_Post_writable_byte_size_(NumberOfBytes)
_Post_maybenull_
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_same_
_Must_inspect_result_
static
PVOID
SvAllocatePageAlingedPhysicalMemory (
    _In_ SIZE_T NumberOfBytes
    )
{
    PVOID memory;

    //
    // The size must be equal or greater than PAGE_SIZE in order to allocate
    // page aligned memory.
    //
    NT_ASSERT(NumberOfBytes >= PAGE_SIZE);

    /*
     * 9.386: THE PAGE ALIGNMENT WAS ONLY ASSERTED, AND THE ASSERTION IS EMPTY.
     *
     * The function is named PageAlinged and the only thing enforcing that was:
     *
     *     NT_ASSERT(PAGE_ALIGN(memory) == memory);
     *
     * NT_ASSERT compiles to nothing in a free build. So in the driver that
     * actually ships, this returned whatever ExAllocatePoolWithTag gave - which is
     * 8- or 16-byte aligned, NOT page aligned.
     *
     * Why that is fatal rather than cosmetic: the VPD's own address is used to
     * compute GuestVmcbPa and HostVmcbPa, and both are treated as PAGE BASES by
     * vmload/vmrun/vmsave. An offset VPD means those instructions read and write
     * the wrong page - and the faulting addresses in the last three bugchecks were
     * two ADJACENT pages (0x194bfd000/0x194bfe000, 0x2187f6000/0x2187f7000,
     * 0x3d0b19000/0x3d0b1a000), which is the shape of a calculation whose base was
     * not page aligned.
     *
     * Loading survived it because a fresh allocation has clean neighbouring pages;
     * unloading did not, because vmload/vmsave write whole-page state back.
     *
     * HOW THE ALIGNMENT IS NOW GUARANTEED
     *
     * Not by MmAllocateContiguousMemory: the VPD is ~32 KB (a 24 KB HostStackLimit
     * plus two 4 KB VMCBs), and asking for that much PHYSICALLY CONTIGUOUS memory
     * on a machine that has been up for a while fails often. A control path that
     * cannot allocate its own state is not more correct than a misaligned one.
     *
     * So: over-allocate by one page and carve an aligned span out of it. The
     * original pointer is kept immediately BELOW the aligned span, so the free
     * path can recover it without a side table (which would itself have to be
     * size-checked against every allocation).
     */
    {
        SIZE_T total = NumberOfBytes + PAGE_SIZE;
        PVOID raw;

        raw = ExAllocatePoolWithTag(NonPagedPool, total, 'MVSS');
        if (raw == nullptr)
            return nullptr;

        memory = (PVOID)PAGE_ALIGN((ULONG_PTR)raw);

        /*
         * Store the raw pointer just below the aligned base - BUT ONLY IF THAT
         * SLOT IS INSIDE OUR OWN ALLOCATION.
         *
         * When `raw` happens to be page aligned already (which is not rare: pool
         * blocks for large allocations are often page aligned), memory == raw and
         * memory[-1] would write 8 bytes BEFORE the block - a heap underrun that
         * corrupts the pool header. That is the same class of bug as the one this
         * function is being fixed for: a guarantee assumed rather than checked.
         *
         * So the aligned span is never the first 8 bytes of the block: if raw is
         * already aligned, the span is moved one page in, which always leaves room.
         */
        if ((ULONG_PTR)memory == (ULONG_PTR)raw)
            memory = (PVOID)((ULONG_PTR)raw + PAGE_SIZE);

        /* Now raw <= memory - PAGE_SIZE, so the slot below the span is inside the
         * allocation and outside the span itself. */
        ((PVOID *)memory)[-1] = raw;

        RtlZeroMemory(memory, NumberOfBytes);
    }
    return memory;
}

/*!
    @brief      Frees memory allocated by SvAllocatePageAlingedPhysicalMemory.

    @param[in]  BaseAddress - The address returned by
                SvAllocatePageAlingedPhysicalMemory.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_same_
static
VOID
SvFreePageAlingedPhysicalMemory (
    _Pre_notnull_ __drv_freesMem(Mem) PVOID BaseAddress
    )
{
    /*
     * 9.386: the allocation over-allocates by a page and stores the raw pointer
     * immediately below the aligned span. Recover it from there - this is what
     * keeps the free path from needing a side table.
     */
    PVOID raw;

    if (BaseAddress == nullptr)
        return;

    raw = ((PVOID *)BaseAddress)[-1];
    if (raw == nullptr)
        return;                 /* not one of ours; refuse rather than corrupt */

    ExFreePoolWithTag(raw, 'MVSS');
}

/*
 * 9.764: THE EARLY RETURN IN SvDevirtualizeProcessor LEAKS EVERY VPD, AND ONLY
 *        A CORE THAT ANSWERS OUR CPUID CAN EVER FREE ONE.
 *
 * What the code does today, and what it therefore cannot do:
 *
 *   SvVirtualizeProcessor allocates one VPD per core (KERNEL_STACK_SIZE plus
 *   three pages, i.e. 0x9000 bytes for KERNEL_STACK_SIZE = 0x6000 on x64 -- the
 *   static_assert in this file pins that sum) and SvPrepareForVirtualization
 *   registers it in g_yghv_hvLiveVpd[]. The ONLY free on the teardown side is
 *   the one in SvDevirtualizeProcessor, and it sits after
 *
 *       __cpuidex(registers, CPUID_UNLOAD_SIMPLE_SVM, ...);
 *       if (registers[2] != 'SSVM') goto Exit;
 *
 *   That CPUID is executed by the UNLOAD THREAD, which is not in guest mode, so
 *   the leaf is answered by hardware unless that core happens to be inside our
 *   stub guest at the instant of the call. Measured on this machine:
 *   'live vpd at end of unload = 0xc' -- twelve entries, i.e. NO core took the
 *   'SSVM' path, so no core freed its VPD. Every start/stop cycle therefore
 *   leaks 12 * 0x9000 = 0x6C000 bytes of nonpaged pool.
 *
 * Why the free cannot simply move in front of that early return: at that moment
 * nothing has established that the core is out of its VMRUN loop. 9.392 / 9.442
 * recorded what freeing a VMCB under a live core costs -- 0xD1 on the two NPT
 * pages -- so "free it anyway" would trade a leak for a bugcheck.
 *
 * The precondition this function needs already exists as a READING, not as a
 * guess: DriverUnload spins on yghv_hv_invmrun_count() until it reaches 0 before
 * it frees the NPT tables and the VMCB (main.c, the 9.426 block). The caller
 * runs this AFTER that wait and only when the count was 0, so no core is inside
 * vmrun and none may touch its VPD again.
 *
 * The VMCB physical addresses are cleared in the same pass, unconditionally:
 * g_yghv_hvCoreVmcbPa[] is read by yghv_hv_force_devirtualize(), which writes
 * THROUGH that physical address. Leaving a slot pointing at a frame we just gave
 * back is the 9.571 trap exactly -- a write into whatever owns that frame now.
 * It must be unconditional because a core that DID take the 'SSVM' path had its
 * VPD freed inside SvDevirtualizeProcessor, so its slot is already dangling.
 *
 * Returns the number of blocks actually freed. *VmcbSlotsCleared receives how
 * many non-zero physical-address slots were emptied, so the caller can print a
 * reading that distinguishes "nothing was leaked" from "nothing was attempted".
 */
extern "C" int yghv_hv_free_residual_vpd(_Out_opt_ UINT64 *VmcbSlotsCleared)
{
    int freed = 0;
    UINT64 slots = 0;
    UINT32 i;

    for (i = 0; i < SVM206_MAX_VPD; i++)
    {
        PVIRTUAL_PROCESSOR_DATA v =
            static_cast<PVIRTUAL_PROCESSOR_DATA>(InterlockedExchangePointer(
                (PVOID volatile *)&g_yghv_hvLiveVpd[i], NULL));
        if (v != nullptr)
        {
            SvFreePageAlingedPhysicalMemory(v);
            freed += 1;
        }
    }

    for (i = 0; i < SVM206_MAX_VPD; i++)
    {
        if (InterlockedExchange64(&g_yghv_hvCoreVmcbPa[i], 0) != 0)
            slots += 1;
    }

    if (VmcbSlotsCleared != nullptr)
        *VmcbSlotsCleared = slots;
    return freed;
}

/*!
    @brief      Allocates page aligned, zero filled contiguous physical memory.

    @details    This function allocates page aligned nonpaged pool where backed
                by contiguous physical pages. The allocated memory is zero
                filled and must be freed with SvFreeContiguousMemory. The
                allocated memory is executable.

    @param[in]  NumberOfBytes - A size of memory to allocate in byte.

    @result     A pointer to the allocated memory filled with zero; or NULL when
                there is insufficient memory to allocate requested size.
 */
_Post_writable_byte_size_(NumberOfBytes)
_Post_maybenull_
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_same_
_Must_inspect_result_
static
PVOID
SvAllocateContiguousMemory (
    _In_ SIZE_T NumberOfBytes
    )
{
    PVOID memory;
    PHYSICAL_ADDRESS boundary, lowest, highest;

    boundary.QuadPart = lowest.QuadPart = 0;
    highest.QuadPart = -1;

    memory = MmAllocateContiguousNodeMemory(NumberOfBytes,
                                            lowest,
                                            highest,
                                            boundary,
                                            PAGE_READWRITE,
                                            MM_ANY_NODE_OK);
    if (memory != nullptr)
    {
        RtlZeroMemory(memory, NumberOfBytes);
    }
    return memory;
}

/*!
    @brief      Frees memory allocated by SvAllocateContiguousMemory.

    @param[in]  BaseAddress - The address returned by SvAllocateContiguousMemory.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_same_
static
VOID
SvFreeContiguousMemory (
    _In_ PVOID BaseAddress
    )
{
    MmFreeContiguousMemory(BaseAddress);
}

/*!
    @brief          Injects #GP with 0 of error code.

    @param[in,out]  VpData - Per processor data.
 */
_IRQL_requires_same_
static
VOID
SvInjectGeneralProtectionException (
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData
    )
{
    EVENTINJ event;

    //
    // Inject #GP(vector = 13, type = 3 = exception) with a valid error code.
    // An error code are always zero. See "#GP-General-Protection Exception
    // (Vector 13)" for details about the error code.
    //
    event.AsUInt64 = 0;
    event.Fields.Vector = 13;
    event.Fields.Type = 3;
    event.Fields.ErrorCodeValid = 1;
    event.Fields.Valid = 1;
    VpData->GuestVmcb.ControlArea.EventInj = event.AsUInt64;
}

/*!
    @brief          Handles #VMEXIT due to execution of the CPUID instructions.

    @details        This function returns unmodified results of the CPUID
                    instruction, except for few cases to indicate presence of
                    the hypervisor, and to process an unload request.

                    CPUID leaf 0x40000000 and 0x40000001 return modified values
                    to conform to the hypervisor interface to some extent. See
                    "Requirements for implementing the Microsoft Hypervisor interface"
                    https://msdn.microsoft.com/en-us/library/windows/hardware/Dn613994(v=vs.85).aspx
                    for details of the interface.

    @param[in,out]  VpData - Per processor data.
    @param[in,out]  GuestContext - Guest's GPRs.
 */
_IRQL_requires_same_
static
VOID
SvHandleCpuid (
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData,
    _Inout_ PGUEST_CONTEXT GuestContext
    )
{
    int registers[4];   // EAX, EBX, ECX, and EDX
    int leaf, subLeaf;
    SEGMENT_ATTRIBUTE attribute;

    //
    // Execute CPUID as requested.
    //
    leaf = static_cast<int>(GuestContext->VpRegs->Rax);
    subLeaf = static_cast<int>(GuestContext->VpRegs->Rcx);
    __cpuidex(registers, leaf, subLeaf);

    /*
     * 9.375 (Tier 9.1): the DEVICE-FREE control channel.
     *
     * Matched by MASK, not by an equality case, because the leaf carries the high
     * 16 bits of the request VA - see YGHV_CH_BASE in yghv_channel.h for why the
     * address has to be split across the only two registers CPUID reads.
     *
     * No object, no symbol link, no IOCTL: a caller with no handle at all puts a
     * request in its own memory and rings this leaf; we resolve the VA it named and
     * read the frame directly. That works only because the hypervisor can already
     * translate any guest VA - the same function the INT3 path uses.
     *
     * Register contract:
     *   in : EAX = YGHV_CH_BASE | va[47:32]   ECX = va[31:0]
     *   out: EAX = status   EBX:EDX = value   ECX = ACK (ALWAYS)
     *
     * The ack is written on every exit path including refusals; omitting it is what
     * made two callers dead code in 9.370.
     */
    if (((UINT32)leaf & YGHV_CH_BASE_MASK) == YGHV_CH_BASE)
    {
        uint64_t reqVa = ((uint64_t)((UINT32)leaf & 0xFFFFu) << 32)
                       | (uint64_t)(UINT32)subLeaf;
        uint32_t s_eax = 0, s_ebx = 0, s_ecx = 0, s_edx = 0;

        yghv_channel_doorbell(VpData->GuestVmcb.StateSaveArea.Cr3, reqVa,
                              0, 0, &s_eax, &s_ebx, &s_ecx, &s_edx);

        registers[0] = (int)s_eax;
        registers[1] = (int)s_ebx;
        registers[2] = (int)s_ecx;
        registers[3] = (int)s_edx;
        /* The GPR write-back below is shared by every answer, so jump to it rather
         * than duplicating it (and rather than a `break`, which has no target
         * outside a switch - the build caught that). */
        goto cpuid_writeback;
    }

    switch (leaf)
    {
    case CPUID_PROCESSOR_AND_PROCESSOR_FEATURE_IDENTIFIERS:
        /*
         * 9.368 (A4, Tier 5.4): THE HYPERVISOR BIT IS A POLICY, NOT A FACT.
         *
         * This used to OR the bit in unconditionally. "Indicate presence of a
         * hypervisor" is the honest answer, and it is also the one line a
         * detector checks first. Whether to admit it is a decision about what
         * the guest is allowed to know, so it belongs to the control plane.
         *
         * The count is incremented only when the answer actually DIFFERS from
         * the hardware's — a test that sets the level and sees `suppressed`
         * stay 0 would otherwise pass on a policy that never ran.
         */
        if (yghv_hv_cpuid_view_get() == YGHV_CPUID_VIEW_HONEST)
        {
            registers[2] |= CPUID_FN0000_0001_ECX_HYPERVISOR_PRESENT;
        }
        else
        {
            registers[2] &= ~((int)CPUID_FN0000_0001_ECX_HYPERVISOR_PRESENT);
            InterlockedIncrement64(&g_CpuidViewSuppressed);
        }
        break;
    case CPUID_HV_VENDOR_AND_MAX_FUNCTIONS:
        /*
         * 9.368/A4: level OFF says there is no hypervisor at all, so leaves
         * 0x40000000+ must answer as unsupported hardware does: all zero.
         *
         * NO_VENDOR_BIT deliberately still ANSWERS here. That is the level's
         * whole point — it clears bit 31 while leaving the vendor string
         * readable, which separates "detectors that check bit 31" from
         * "detectors that probe the leaves".
         */
        if (yghv_hv_cpuid_view_get() == YGHV_CPUID_VIEW_OFF)
        {
            registers[0] = registers[1] = registers[2] = registers[3] = 0;
            InterlockedIncrement64(&g_CpuidViewSuppressed);
            break;
        }
        //
        // Return a maximum supported hypervisor CPUID leaf range and a vendor
        // ID signature as required by the spec.
        //
        registers[0] = CPUID_HV_MAX;
        registers[1] = 'pmiS';  // "SimpleSvm   "
        registers[2] = 'vSel';
        registers[3] = '   m';
        break;
    case CPUID_HV_INTERFACE:
        /*
         * 9.368/A4: same rule as above. If the guest is being told there is no
         * hypervisor, the interface leaf cannot answer "Hv#0" — that alone
         * would confirm one is present.
         */
        if (yghv_hv_cpuid_view_get() == YGHV_CPUID_VIEW_OFF)
        {
            registers[0] = registers[1] = registers[2] = registers[3] = 0;
            InterlockedIncrement64(&g_CpuidViewSuppressed);
            break;
        }
        //
        // Return non Hv#1 value. This indicate that the SimpleSvm does NOT
        // conform to the Microsoft hypervisor interface.
        //
        registers[0] = '0#vH';  // Hv#0
        registers[1] = registers[2] = registers[3] = 0;
        break;
    case CPUID_FAKE_VPD:
        //
        // 9.288 (C6 v5): return EDX:EAX = this core's VPD PA without
        // de-virtualizing. Kernel mode only (the fake-write resync runs at
        // APC_LEVEL from yghv's control plane).
        //
        /*
         * 9.370: THE ACK NOW EXISTS. It did not before, and that is why two
         * callers were dead code.
         *
         * Both callers (SvFakeNcr3Resync and the TSC applier added with it)
         * checked `registers[2] != '1VSS'` to mean "this core answered". But this
         * branch never wrote ECX, so the check compared against whatever the
         * hardware's own CPUID had put in ECX for an unimplemented leaf - which
         * is not '1VSS'. Measured: '1VSS' appears only in those two comparisons
         * and in no assignment anywhere in the tree, so both callers took the
         * goto Exit path EVERY time.
         *
         * That is the project's recurring shape once more: an assertion about a
         * value nobody produces. The cost here was silent - SvFakeNcr3Resync has
         * been a no-op, and its "wire together" comment claimed otherwise.
         *
         * The ack is now written, so the check means what it says:
         *   ECX = 'SSV1' when the pointer is being returned
         *   ECX = 0      when refused (not kernel mode)
         */
        if (subLeaf == CPUID_FAKE_VPD)
        {
            attribute.AsUInt16 = VpData->GuestVmcb.StateSaveArea.SsAttrib;
            if (attribute.Fields.Dpl == DPL_SYSTEM)
            {
                /*
                 * 9.370b: RETURN THE VIRTUAL ADDRESS, NOT THE PHYSICAL ONE.
                 *
                 * This returned MmGetPhysicalAddress(VpData), and BOTH callers
                 * then dereferenced it as if it were a pointer:
                 *
                 *     vpData = (PVIRTUAL_PROCESSOR_DATA)(high << 32 | low);
                 *     vpData->GuestVmcb.ControlArea...
                 *
                 * That is the VA/PA confusion this project has recorded four
                 * times (KERNEL_API_CHECKLIST §21, §27) - and this instance had
                 * never fired because both callers were ALSO dead: they checked
                 * for an ack ('1VSS') that nothing wrote, so they always took the
                 * early exit. Fixing the ack (9.370) exposed the dereference, and
                 * it produced 0x3B at SvTscApplyOnCore+0x36 on the first run:
                 *
                 *     mov ecx, [rbx+600Ch]     ; vpData->...InterceptMisc1
                 *
                 * VpData IS a virtual address already - it is the argument the
                 * hypervisor was handed - so no translation is needed at all. The
                 * physical form bought nothing and cost a bugcheck.
                 *
                 * Honest note on why the physical one was chosen originally: the
                 * unload path (SvDevirtualizeProcessor) DOES need a PA, because it
                 * frees the page by physical address. That is a different caller
                 * reading a different leaf, and the two got conflated.
                 */
                UINT64 vpdVa = reinterpret_cast<UINT64>(VpData);
                registers[3] = static_cast<int>(vpdVa >> 32);
                registers[0] = static_cast<int>(vpdVa & MAXUINT32);
                registers[2] = 'SSV1';           /* ack: the pointer is valid */
                registers[1] = 0;
            }
            else
            {
                registers[0] = registers[1] = registers[2] = registers[3] = 0;
            }
        }
        break;
    case CPUID_UNLOAD_SIMPLE_SVM:
        if (subLeaf == CPUID_UNLOAD_SIMPLE_SVM)
        {
            /*
             * 9.378: THE ACK FOR THIS LEAF WAS NEVER WRITTEN, SO THE UNLOADER
             * HAS NEVER DE-VIRTUALIZED ANYTHING.
             *
             * SvDevirtualizeProcessor does:
             *
             *     __cpuidex(registers, CPUID_UNLOAD_SIMPLE_SVM, ...);
             *     if (registers[2] != 'SSVM')
             *         goto Exit;                  <-- always taken
             *     ... free the VPD ...
             *
             * registers[2] is ECX, which CPUID WRITES ON OUTPUT. This branch
             * never set it, so ECX held whatever the hardware returned for an
             * unimplemented leaf - never 'SSVM'. Every call therefore took the
             * goto, meaning SvDevirtualizeAllProcessors() walked every core and
             * de-virtualized none of them.
             *
             * Consequence, measured: eight machine restarts, one of which was
             * exactly this - 0x1E PRIVILEGED_INSTRUCTION at
             * svm_core_ipi_cleanup+0x5F, a `wrmsr` clearing EFER.SVME on a core
             * that was STILL IN GUEST MODE. The unloader exists precisely to
             * prevent that state, and it had never run.
             *
             * This is the SECOND time this project has been bitten by an ack
             * nobody wrote (the first was CPUID_FAKE_VPD's '1VSS', 9.370). The
             * shape is identical: an assertion about a value that only the
             * assertion mentions.
             */
            attribute.AsUInt16 = VpData->GuestVmcb.StateSaveArea.SsAttrib;
            if (attribute.Fields.Dpl == DPL_SYSTEM)
            {
                UINT64 vpdVa = reinterpret_cast<UINT64>(VpData);
                registers[2] = 'SSVM';          /* ack: the VPD pointer follows */
                registers[3] = static_cast<int>(vpdVa >> 32);
                registers[0] = static_cast<int>(vpdVa & MAXUINT32);
                registers[1] = 0;
                GuestContext->ExitVm = TRUE;
            }
            else
            {
                /* Kernel-mode only, as before: a ring-3 caller learns nothing. */
                registers[0] = registers[1] = registers[2] = registers[3] = 0;
            }
        }
        break;
    default:
        break;
    }

    //
    // Update guest's GPRs with results.
    //
cpuid_writeback:
    GuestContext->VpRegs->Rax = registers[0];
    GuestContext->VpRegs->Rbx = registers[1];
    GuestContext->VpRegs->Rcx = registers[2];
    GuestContext->VpRegs->Rdx = registers[3];

    //
    // Debug prints results. Very important to note that any use of API from
    // the host context is unsafe and absolutely avoided, unless the API is
    // documented to be accessible on IRQL IPI_LEVEL+. This is because
    // interrupts are disabled when host code is running, and IPI is not going
    // to be delivered when it is issued.
    //
    // This code is not exception and violating this rule. The reasons for this
    // code are to demonstrate a bad example, and simply show that the SimpleSvm
    // is functioning for a test purpose.
    //
    if (KeGetCurrentIrql() <= DISPATCH_LEVEL)
    {
        SvDebugPrint("CPUID: %08x-%08x : %08x %08x %08x %08x\n",
                     leaf,
                     subLeaf,
                     registers[0],
                     registers[1],
                     registers[2],
                     registers[3]);
    }

    //
    // Then, advance RIP to "complete" the instruction.
    //
    VpData->GuestVmcb.StateSaveArea.Rip = VpData->GuestVmcb.ControlArea.NRip;
}

/*!
    @brief          Handles #VMEXIT due to execution of the WRMSR and RDMSR
                    instructions.

    @details        This protects EFER.SVME from being cleared by the guest by
                    injecting #GP when it is about to be cleared. For other MSR
                    access, it passes-through.

    @param[in,out]  VpData - Per processor data.
    @param[in,out]  GuestContext - Guest's GPRs.
 */
_IRQL_requires_same_
static
VOID
SvHandleMsrAccess (
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData,
    _Inout_ PGUEST_CONTEXT GuestContext
    )
{
    ULARGE_INTEGER value;
    UINT32 msr;
    BOOLEAN writeAccess;

    msr = GuestContext->VpRegs->Rcx & MAXUINT32;
    writeAccess = (VpData->GuestVmcb.ControlArea.ExitInfo1 != 0);

    //
    // If IA32_MSR_EFER is accessed for write, we must protect the EFER_SVME bit
    // from being cleared.
    //
    if (msr == IA32_MSR_EFER)
    {
        //
        // #VMEXIT on IA32_MSR_EFER access should only occur on write access.
        //
        NT_ASSERT(writeAccess != FALSE);

        value.LowPart = GuestContext->VpRegs->Rax & MAXUINT32;
        value.HighPart = GuestContext->VpRegs->Rdx & MAXUINT32;
        if ((value.QuadPart & EFER_SVME) == 0)
        {
            /*
             * 9.366 (Tier 7.5, wiring): THIS is a rejected guest input — the
             * guest tried to clear EFER_SVME and we are about to inject #GP and
             * discard the write. Before this line the counter existed and was
             * never incremented, so `sys-sentry` reported escapes=0 and that
             * zero was indistinguishable from "nobody tried".
             *
             * detail = the offending value; a = 1 (write) b = CR/EFER marker.
             * Island-safe: counters only.
             */
            yghv_sentry_escape(YGHV_ESC_MSR_INDEX, IA32_MSR_EFER,
                               value.QuadPart, 1);
            //
            // Inject #GP if the guest attempts to clear the SVME bit. Protection of
            // this bit is required because clearing the bit while guest is running
            // leads to undefined behavior.
            //
            SvInjectGeneralProtectionException(VpData);
            return;
        }

        //
        // Otherwise, update the MSR as requested. Important to note that the value
        // should be checked not to allow any illegal values, and inject #GP as
        // needed. Otherwise, the hypervisor attempts to resume the guest with an
        // illegal EFER and immediately receives #VMEXIT due to VMEXIT_INVALID,
        // which in our case, results in a bug check. See "Extended Feature Enable
        // Register (EFER)" for what values are allowed.
        //
        // This code does not implement the check intentionally, for simplicity.
        //
        VpData->GuestVmcb.StateSaveArea.Efer = value.QuadPart;
    }
    else
    {
        //
        // If the MSR being accessed is not IA32_MSR_EFER, assert that #VMEXIT
        // can only occur on access to MSR outside the ranges controlled with
        // the MSR permissions map. This is true because the map is configured
        // not to intercept any MSR access but IA32_MSR_EFER. See
        // "MSR Ranges Covered by MSRPM" in "MSR Intercepts" for the MSR ranges
        // controlled by the map.
        //
        // Note that VMware Workstation has a bug that access to unimplemented
        // MSRs unconditionally causes #VMEXIT ignoring bits in the MSR
        // permissions map. This can be tested by reading MSR zero, for example.
        //
        NT_ASSERT(((msr > 0x00001fff) && (msr < 0xc0000000)) ||
                  ((msr > 0xc0001fff) && (msr < 0xc0010000)) ||
                   (msr > 0xc0011fff));

        //
        // Execute WRMSR or RDMSR on behalf of the guest. Important that this
        // can cause bug check when the guest tries to access unimplemented MSR
        // *even within the SEH block* because the below WRMSR or RDMSR raises
        // #GP and are not protected by the SEH block (or cannot be protected
        // either as this code run outside the thread stack region Windows
        // requires to proceed SEH). Hypervisors typically handle this by noop-ing
        // WRMSR and returning zero for RDMSR with non-architecturally defined
        // MSRs. Alternatively, one can probe which MSRs should cause #GP prior
        // to installation of a hypervisor and the hypervisor can emulate the
        // results.
        //
        if (writeAccess != FALSE)
        {
            value.LowPart = GuestContext->VpRegs->Rax & MAXUINT32;
            value.HighPart = GuestContext->VpRegs->Rdx & MAXUINT32;
            __writemsr(msr, value.QuadPart);
        }
        else
        {
            value.QuadPart = __readmsr(msr);
            GuestContext->VpRegs->Rax = value.LowPart;
            GuestContext->VpRegs->Rdx = value.HighPart;
        }
    }

    //
    // Then, advance RIP to "complete" the instruction.
    //
    VpData->GuestVmcb.StateSaveArea.Rip = VpData->GuestVmcb.ControlArea.NRip;
}

/*!
    @brief          Handles #VMEXIT due to execution of the VMRUN instruction.

    @details        This function always injects #GP to the guest.

    @param[in,out]  VpData - Per processor data.
    @param[in,out]  GuestContext - Guest's GPRs.
 */
_IRQL_requires_same_
static
VOID
SvHandleVmrun (
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData,
    _Inout_ PGUEST_CONTEXT GuestContext
    )
{
    UNREFERENCED_PARAMETER(GuestContext);

    /*
     * 9.366 (Tier 7.5): a nested VMRUN is a refusal, and refusals are recorded.
     * detail = the guest's RIP that tried it (nested-VM attempt, not a fault).
     */
    yghv_sentry_escape(YGHV_ESC_VMCB_FIELD, VpData->GuestVmcb.StateSaveArea.Rip,
                       0, 0);

    SvInjectGeneralProtectionException(VpData);
}

/* 9.263 (206-C5b): reconstruct the faulting guest VA for the DENY #PF so the
 * delivered AV reports the TRUE store address instead of VA 0. Self-fetch the
 * instruction bytes (guest PT walk via curCr3/Padding1 + identity-NPT direct
 * map -- the proven CR-write-path pattern), decode the effective address with
 * a TIGHT store-opcode allowlist, and read the GPRs from the PUSHAQ image
 * (VMEXIT does not save R8-R15 into the SSA; GuestRegisters is the asm-saved
 * set, indexed (&R15)[15 - reg]).
 *
 * Any parse doubt -> return 0 and the caller keeps the 9.261 fallback
 * (CR2=0 + ec P=0), hardware-proven deterministic. A WRONG GVA here would be
 * worse than a fallback: it decides WHICH VA Windows resolves the fault at.
 * Island-safe: pure memory arithmetic + the non-paging PT walk. */
/* single guest page-table slot read via the direct map (same as
 * yghv_protect_guest_va_to_pa's yghv_pt_read; duplicated here so the
 * decoder can instrument each level without touching shared code). */
static UINT64 HvReadGuestPt(UINT64 table_pa, UINT64 index)
{
    UINT64 *va;
    PHYSICAL_ADDRESS pa;
    if (!table_pa)
        return 0;
    pa.QuadPart = (LONGLONG)table_pa;
    va = (UINT64 *)MmGetVirtualForPhysical(pa);
    if (!va)
        return 0;
    return va[index];
}

static UINT32 HvDecodeStoreGva(
    _In_ PVIRTUAL_PROCESSOR_DATA VpData,
    _In_ PGUEST_REGISTERS Regs,
    _Out_ UINT64 *gva,
    _Out_ UINT64 *aux)
{
    /* returns 0 on success, else a reason code (recorded in the deny ring's
     * gva slot as 0xDEAD0000|reason so one run localizes the failure). */
    UINT8 ib[15];
    UINT64 rip = VpData->GuestVmcb.StateSaveArea.Rip;
    UINT64 curCr3 = VpData->HostStackLayout.Padding1;
    UINT64 ea;
    UINT32 pos = 0, rex = 0, i;
    UINT32 segFsGs = 0;   /* 4 = FS base, 5 = GS base, 0 = DS/ES/SS (base 0) */
    UINT8 op, op2 = 0, modrm, mod, rm, sib, scale, idx, base;
    INT64 disp = 0;
    UINT64 baseV = 0, idxV = 0;

    *gva = 0;
    if (curCr3 == 0)
        return 1;                  /* DG_NO_CR3 */
    if ((rip & 0xFFFULL) > 0xFF0ULL)
        return 2;                  /* DG_PAGE_BOUNDARY: would cross page end */

    {
        UINT64 gpa = yghv_protect_guest_va_to_pa(curCr3, rip);
        PHYSICAL_ADDRESS pa;
        PVOID va;
        if (!gpa) {
            /* 9.269: walk failed — classify level (11-14), then run the
             * CONTROL walk: the target's own (cr3, va) pair whose gpa we
             * already know. Control matches the known gpa => the walk
             * machinery and the direct map are fine and curCr3 (Padding1)
             * is the wrong address space (CR3-write emulation drift);
             * control fails => the machinery itself is broken. aux carries
             * the control-walk gpa (0 = control walk failed too). */
            UINT64 *auxOut = aux;
            static const UINT64 PT_ADDR_MASK = 0x000FFFFFFFFFF000ULL;
            UINT64 pml4e, pdpte, pde, pte;
            {
                /* decisive probe: the PML4 page is mapped RAM by definition;
                 * if the PA->VA helper returns NULL for it, MmGetVirtualFor
                 * Physical itself is the broken link (9.250c's unexplained
                 * self-fetch failure, same shape). aux = the PML4 PA. */
                PHYSICAL_ADDRESS pml4pa;
                pml4pa.QuadPart = (LONGLONG)(curCr3 & PT_ADDR_MASK);
                if (!MmGetVirtualForPhysical(pml4pa)) {
                    if (auxOut) *auxOut = curCr3 & PT_ADDR_MASK;
                    return 16;
                }
            }
            pml4e = HvReadGuestPt(curCr3 & PT_ADDR_MASK, (rip >> 39) & 0x1FF);
            if (!(pml4e & 1)) {
                if (auxOut) *auxOut = pml4e;
                return 11;   /* PML4E not present / read as zero */
            }
            pdpte = HvReadGuestPt(pml4e & PT_ADDR_MASK, (rip >> 30) & 0x1FF);
            if (!(pdpte & 1)) {
                if (auxOut) *auxOut = pdpte;
                return 12;   /* PDPTE not present / read as zero */
            }
            if (pdpte & (1ULL << 7)) {
                *gva = 0;
                if (auxOut) *auxOut = 0x1B;   /* 1GB page: fetch below */
                (void)0;
            } else {
                pde = HvReadGuestPt(pdpte & PT_ADDR_MASK, (rip >> 21) & 0x1FF);
                if (!(pde & 1)) {
                    if (auxOut) *auxOut = pde;
                    return 13;   /* PDE not present / read as zero */
                }
                if (pde & (1ULL << 7)) {
                    *gva = 0;
                    if (auxOut) *auxOut = 0x2B;   /* 2MB page: fetch below */
                } else {
                    pte = HvReadGuestPt(pde & PT_ADDR_MASK, (rip >> 12) & 0x1FF);
                    if (!(pte & 1)) {
                        if (auxOut) *auxOut = pte;
                        return 14;   /* PTE not present / read as zero */
                    }
                }
            }
            /* entry says present but the shared helper returned 0 — run the
             * CONTROL walk against the target's known-good (cr3, va) pair;
             * its result decides machinery-vs-state. */
            {
                UINT64 ctrl = yghv_protect_control_walk_gpa();
                if (auxOut) *auxOut = ctrl;   /* == known gpa => curCr3 wrong */
                UINT64 pte2 = yghv_protect_guest_va_to_pa(curCr3, rip);
                if (!pte2)
                    return 3;      /* DG_WALK_FAIL with control evidence */
                pa.QuadPart = (LONGLONG)pte2;
            }
            va = MmGetVirtualForPhysical(pa);
            if (!va)
                return 4;          /* DG_NO_DIRECTMAP */
            for (i = 0; i < 15; i++)
                ib[i] = ((volatile UINT8 *)va)[i];
        } else {
            pa.QuadPart = (LONGLONG)gpa;
            va = MmGetVirtualForPhysical(pa);
            if (!va)
                return 4;          /* DG_NO_DIRECTMAP */
            for (i = 0; i < 15; i++)
                ib[i] = ((volatile UINT8 *)va)[i];
        }
    }

    /* legacy prefixes; FS/GS overrides add the segment base from the SSA */
    for (;;) {
        UINT8 b = ib[pos];
        if (b == 0x66 || b == 0xF0 || b == 0xF2 || b == 0xF3 ||
            b == 0x2E || b == 0x36 || b == 0x3E || b == 0x26) {
            if (++pos >= 15) return 8;   /* DG_TRUNCATED */
            continue;
        }
        if (b == 0x67)
            return 5;              /* DG_ADDR16: not worth decoding */
        if (b == 0x64 || b == 0x65) {
            segFsGs = (b == 0x64) ? 4 : 5;
            if (++pos >= 15) return 8;   /* DG_TRUNCATED */
            continue;
        }
        break;
    }
    if (ib[pos] >= 0x40 && ib[pos] <= 0x4F) {
        rex = ib[pos];
        if (++pos >= 15) return 8; /* DG_TRUNCATED */
    }
    op = ib[pos++];
    if (pos >= 15) return 8;       /* DG_TRUNCATED */

    if (op == 0x0F) {
        op2 = ib[pos++];
        if (pos >= 15) return 8;   /* DG_TRUNCATED */
        /* TIGHT allowlist of store-capable 0F forms; everything else bails.
           (0F 38/3A take a third opcode byte before modrm -- both kept.) */
        if (op2 == 0x38 || op2 == 0x3A)
            pos++;                 /* movdiri etc: modrm follows */
        else if (op2 != 0xB0 && op2 != 0xB1 && op2 != 0xC0 && op2 != 0xC1 &&
                 op2 != 0xAB && op2 != 0xB3 && op2 != 0xBB && op2 != 0xBA &&
                 op2 != 0xA4 && op2 != 0xA5 && op2 != 0xAC && op2 != 0xAD &&
                 op2 != 0x11 && op2 != 0x7F && op2 != 0x2B && op2 != 0xE7)
            return 6;              /* DG_OPCODE */
    } else if (op != 0x88 && op != 0x89 && op != 0x86 && op != 0x87 &&
               op != 0xC6 && op != 0xC7 && op != 0x80 && op != 0x81 &&
               op != 0x83 && op != 0xF6 && op != 0xF7) {
        return 6;                  /* DG_OPCODE */
    }

    modrm = ib[pos++];
    mod = (modrm >> 6) & 3;
    rm = modrm & 7;
    if (mod == 3)
        return 7;                  /* DG_REG_OPERAND: no store to decode */

    if (rm == 4) {
        /* SIB byte */
        if (pos >= 15) return 8;   /* DG_TRUNCATED */
        sib = ib[pos++];
        scale = (UINT8)(1 << ((sib >> 6) & 3));
        idx = (sib >> 3) & 7;
        base = sib & 7;
        if (idx != 4)
            idxV = (&Regs->R15)[15 - (idx | ((rex & 0x2) ? 8 : 0))] * scale;
        if (base == 5 && mod == 0) {
            if (pos + 4 > 15) return 8;   /* DG_TRUNCATED */
            disp = (INT64)(INT32)(ib[pos] | (ib[pos + 1] << 8) |
                                  (ib[pos + 2] << 16) |
                                  ((UINT32)ib[pos + 3] << 24));
            pos += 4;
        } else {
            baseV = (&Regs->R15)[15 - (base | ((rex & 0x1) ? 8 : 0))];
            if (mod == 1) {
                if (pos >= 15) return 8;   /* DG_TRUNCATED */
                disp = (INT64)(INT8)ib[pos++];
            } else if (mod == 2) {
                if (pos + 4 > 15) return 8;   /* DG_TRUNCATED */
                disp = (INT64)(INT32)(ib[pos] | (ib[pos + 1] << 8) |
                                      (ib[pos + 2] << 16) |
                                      ((UINT32)ib[pos + 3] << 24));
                pos += 4;
            }
        }
        ea = baseV + idxV + (UINT64)disp;
    } else if (mod == 0 && rm == 5) {
        /* 64-bit RIP-relative: EA = next-RIP + disp32. next-RIP needs the
           trailing immediate size, so only known forms pass. */
        UINT32 imm;
        if (pos + 4 > 15) return 8;   /* DG_TRUNCATED */
        disp = (INT64)(INT32)(ib[pos] | (ib[pos + 1] << 8) |
                              (ib[pos + 2] << 16) |
                              ((UINT32)ib[pos + 3] << 24));
        pos += 4;
        if (op == 0xC6) imm = 1;
        else if (op == 0xC7) imm = (rex & 0x8) ? 8 : 4;
        else if (op == 0x80) imm = 1;
        else if (op == 0x81) imm = 4;
        else if (op == 0x83) imm = 1;
        else if (op == 0xF6) imm = 1;
        else if (op == 0xF7) imm = (rex & 0x8) ? 4 : 0;
        else if (op == 0x0F && op2 == 0xBA) imm = 1;
        else return 9;             /* DG_RIPREL_IMM: unknown imm shape */
        ea = rip + pos + imm + (UINT64)disp;
    } else {
        UINT64 breg = rm | ((rex & 0x1) ? 8 : 0);
        baseV = (&Regs->R15)[15 - breg];
        if (mod == 1) {
            if (pos >= 15) return 8;   /* DG_TRUNCATED */
            disp = (INT64)(INT8)ib[pos++];
        } else if (mod == 2) {
            if (pos + 4 > 15) return 8;   /* DG_TRUNCATED */
            disp = (INT64)(INT32)(ib[pos] | (ib[pos + 1] << 8) |
                                  (ib[pos + 2] << 16) |
                                  ((UINT32)ib[pos + 3] << 24));
            pos += 4;
        }
        ea = baseV + (UINT64)disp;
    }

    if (segFsGs)
        ea += (segFsGs == 4) ? VpData->GuestVmcb.StateSaveArea.FsBase
                             : VpData->GuestVmcb.StateSaveArea.GsBase;

    /* canonical sanity: bits 63:48 must sign-extend bit 47 */
    {
        UINT64 top = ea >> 48;
        if (top != 0 && top != 0xFFFF)
            return 10;             /* DG_NONCANONICAL */
    }
    *gva = ea;
    return 0;
}

/*!
    @brief          C-level entry point of the host code called from YghvHvLaunchVm.

    @details        This function loads save host state first, and then, handles
                    #VMEXIT which may or may not change guest's state via VpData
                    or GuestRegisters.

                    Interrupts are disabled when this function is called due to
                    the cleared GIF. Not all host state are loaded yet, so do it
                    with the VMLOAD instruction.

                    If the #VMEXIT handler detects a request to unload the
                    hypervisor, this function loads guest state, disables SVM
                    and returns to execution flow where the #VMEXIT triggered.

    @param[in,out]  VpData - Per processor data.
    @param[in,out]  GuestRegisters - Guest's GPRs.

    @result         TRUE when virtualization is terminated; otherwise FALSE.
 */
/*
 * 9.712: two VMEXIT cases lifted out of SvHandleVmExit.
 *
 * WHY THESE TWO: of the cases in the dispatch switch, #BP and #DB borrow NOTHING from
 * the enclosing frame -- measured, they reference VpData (8 and 26 times) and
 * guestContext / GuestRegisters / oldIrql exactly zero times. A case that touches the
 * dispatcher's locals cannot become a function without inventing a parameter for each
 * one, and that is a rewrite wearing a move's clothes. The big ones (NPF 536 lines,
 * RDTSC/RDTSCP 180) read the preamble's off / want_armed, so they stay in the switch
 * until those are passed deliberately rather than incidentally.
 *
 * The bodies are copied VERBATIM -- only the four-space case indentation is removed.
 * A break left inside one belongs to a nested block and stays a break; the case's own
 * break stays in the switch, so dispatch reads the way it always did.
 *
 * THESE SIT AT FILE SCOPE, ABOVE THE DISPATCHER AND ABOVE ITS SAL ANNOTATIONS. Two
 * earlier attempts put them elsewhere and the compiler named each mistake: inside the
 * switch it is C2267 'static function with block scope is illegal'; between NTAPI and
 * the function name it is C2062 'unexpected type void', because the signature was
 * split in half.
 */
static VOID
SvHandleExceptionBp(
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData
    )
{
    //
    // 9.327 (Tier 4.4, INT3 mode): the guest executed a 0xCC we placed.
    //
    // The saved RIP points AT the 0xCC (a fault, not a trap), so the
    // original instruction is the one about to run. The loop mirrors the
    // NPF ALLOW path:
    //   1. record (CR3, RIP, VA, CPL) - island-safe
    //   2. restore the original byte we displaced
    //   3. set TF so #DB fires after the real instruction executes
    //   4. remember the VA in GuestPaOfGhcb with bit1 set, so the #DB
    //      handler re-patches instead of re-arming an NPT page
    // bit0 of that slot already means "fake-write shadow" (9.275), so
    // INT3 uses bit1 and the two cannot collide.
    //
    {
        UINT64 bpVa = VpData->GuestVmcb.StateSaveArea.Rip;
        UINT8 origByte = 0;

        /* 9.676 stage 1: we are in #BP. Everything below is island work and
         * may not allocate. A dump that says 1 never got past the lookup. */
        yghv_bp_island_stage(1);
        /*
         * 9.669: TRANSLATE FIRST, THEN LOOK UP.
         *
         * The handler used to translate AFTER the lookup, so a #BP whose
         * page could not be translated and a #BP that simply matched no
         * slot produced the same two readings: one hit, no leaf flip, no
         * ring record. On a machine where every such run costs a load, that
         * ambiguity is the whole cost of the experiment.
         *
         * Passing the translation in makes the ring say which one happened:
         * a recorded gpa of 0 next to a non-zero cr3 means the exit's CR3
         * could not walk the RIP, and that is a different bug from "the
         * split refused".
         */
        UINT64 bpCr3 = VpData->HostStackLayout.Padding1;
        UINT64 bpGpa = yghv_protect_guest_va_to_pa(bpCr3, bpVa);
        int gpaFromArm = 0;

        /*
         * 9.680: WHEN THE LIVE WALK FAILS, THE SLOT STILL KNOWS.
         *
         * 2026-11-22 11:34, MEMORY.DMP: stage 8, slot0 armed at
         * va/rip 0x1a6ee720000 with gpa 0x3ef971000 recorded at arm time,
         * and the walk in this very exit returned 0. The handler then
         * reflected a #BP for an address whose page still held our 0xCC -
         * an instruction the guest can never get past - and the reflect
         * encoding itself was illegal (see below), so the machine went
         * down instead of the guest reporting anything.
         *
         * The arm-time gpa is not a guess: arm holds that page and its
         * shadow frame for the breakpoint's whole life, so servicing the
         * flip from it cannot touch a frame that is not ours. What it can
         * be is out of date if the page was remapped after arm - the
         * counters yghv_bp_translate_stats() exposes are there so the next
         * dump says whether this ever happened, rather than having to
         * guess from a reboot.
         */
        if (!bpGpa) {
            UINT64 armGpa = 0;
            yghv_bp_translate_miss();
            if (yghv_bp_int3_gpa(bpVa, &armGpa) && armGpa) {
                bpGpa = armGpa;
                gpaFromArm = 1;
                yghv_bp_translate_arm_gpa(armGpa);
            }
        }

        if (yghv_bp_on_int3(bpVa,
                            (UINT32)VpData->GuestVmcb.StateSaveArea.Cpl,
                            bpCr3,
                            bpGpa) &&
            yghv_bp_int3_orig(bpVa, &origByte)) {
            /* 9.676 stage 3: slot matched AND the original byte came back.
             * stage 4: the live walk translated.
             * stage 9: the walk failed and the arm-time gpa is being used.
             * stage 8: neither - there is nothing to flip, reflect. */
            yghv_bp_island_stage(bpGpa ? (gpaFromArm ? 9 : 4) : 8);
            /*
             * 9.373: NO MEMORY WRITE HERE. THE LEAF IS FLIPPED INSTEAD.
             *
             * The old code called yghv_pa_write(bpGpa, &origByte, 1), which
             * builds an MDL and maps it - a call that may block, executed
             * inside a #BP exit at DISPATCH with GIF=0. One firing was
             * survivable; the same 0xCC at 20 Hz produced 0x139
             * MISSING_GSFRAME_STACKPTR and a reboot.
             *
             * Now the page's NPT leaf is pointed at the shadow frame, which
             * already carries the ORIGINAL byte at this offset. The
             * instruction fetches real bytes and executes, so the breakpoint
             * keeps its semantics; #DB points the leaf back. Both are 8-byte
             * table writes.
             *
             * If there is no shadow for this page (arm refused, or the copy
             * failed), the switch fails and the #BP is REFLECTED to the guest
             * rather than silently pretending the instruction ran.
             */
            /* 9.676 stage 5: about to flip the leaf - the exact call that
             * took the machine down on 2026-11-22 10:02 by splitting a 2MB
             * entry in here. Stage 5 with shadow_switches still 0 is that
             * failure and nothing else. */
            if (bpGpa) {
                yghv_bp_island_stage(5);
                if (yghv_bp_shadow_switch(bpGpa, 1)) {
                    yghv_bp_island_stage(6);   /* leaf -> shadow frame */
                    VpData->GuestVmcb.StateSaveArea.Rflags |= 0x100ULL; /* TF */
                    VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = bpVa | 2ULL;
                    VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                    VpData->GuestVmcb.ControlArea.TlbControl = 1;
                    yghv_bp_island_stage(7);   /* TF + marker published */
                    return;
                }
            }
            /* No shadow: fall through to the reflect branch below, so the
             * guest still sees its own #BP semantics instead of a silently
             * skipped instruction. */
        }

        /* No INT3 breakpoint here: this #BP is the guest's own.
         * Reflect it as a real #BP so Windows raises the usual exception.
         *
         * 9.680: AND WITHOUT AN ERROR CODE.
         *
         * The old value was (1<<31)|(3<<8)|(1<<11)|0x03: vector 3, type 3,
         * and bit 11 - "error code valid" - set with code 3. #BP does not
         * push an error code, so the CPU pushed eight bytes too many onto
         * the guest stack; the guest's dispatcher then read its own frame
         * one qword off, RtlDispatchException saw a garbage stack range,
         * and the whole machine died in KiFastFailDispatch with 0x139
         * subcode 4 (MISSING_GSFRAME_STACKPTR). That is the 2026-11-22
         * 10:02 and 11:34 crashes: a reflected breakpoint, not the NPT.
         *
         * The #DB reflect below (:5287) has always been written the legal
         * way - vector 1, type 3, no error code - and #PF (:4479 and
         * friends) keeps its error code because #PF really pushes one.
         */
        yghv_bp_island_stage(8);   /* 9.676: reflecting, no flip happened */
        VpData->GuestVmcb.ControlArea.EventInj =
            (1ULL << 31) | (3ULL << 8) | 0x03ULL;
    }
}

static VOID
SvHandleExceptionDb(
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData
    )
{
    //
    // 9.249: after an ALLOWed protected write, we set TF; the #DB fires on
    // the instruction AFTER the write — re-arm the page (W->NX) here, clear
    // TF, and resume at NRip (the #DB is a trap: it already advanced).
    // Lock-free: same bare discipline as the NPF path.
    //
    {
        /* 9.255: #DB telemetry — (rip, rearmSlot, rflags, DR6) BEFORE
         * anything consumes the slot; proves whether the ALLOW aftermath
         * reached here and with which RIP/TF state. 9.258: DR6 added
         * (BS vs B0-B3 bits identify the #DB source). */
        /* 9.448c: atomic reservation — see the deny ring note. */
        {
            ULONG slot = (ULONG)InterlockedAdd(
                (volatile LONG *)&g_yghv_hvDbgIdx, 4) - 4;

            if (slot + 4 <= 128) {
                g_yghv_hvDbgLog[slot] =
                    VpData->GuestVmcb.StateSaveArea.Rip;
                g_yghv_hvDbgLog[slot + 1] =
                    VpData->GuestVmcb.ControlArea.GuestPaOfGhcb;
                g_yghv_hvDbgLog[slot + 2] =
                    VpData->GuestVmcb.StateSaveArea.Rflags;
                g_yghv_hvDbgLog[slot + 3] =
                    VpData->GuestVmcb.StateSaveArea.Dr6;
            }
        }
        VpData->GuestVmcb.ControlArea.TlbControl = 1;
        /* 9.588: set when this #DB was one WE caused and have now handled.
         * GuestPaOfGhcb is our TF marker, so it also settles "is this #DB
         * ours?" - every site that sets TF sets that field with it
         * (4045, 4103, 4165, 4238, 4324, 4652 before this change). */
        int dbConsumed = 0;
        /* 9.588: TF is cleared only for a #DB OUR OWN TF produced. dbConsumed
         * also covers a DR slot of ours firing, and that one is a different
         * exception: a guest single-stepping itself can trip our data
         * breakpoint on the same instruction, and clearing TF there would
         * silently end its single-step. Kept separate on purpose. */
        int dbTfOurs = 0;
        if (VpData->GuestVmcb.ControlArea.GuestPaOfGhcb != 0) {
            UINT64 slot = VpData->GuestVmcb.ControlArea.GuestPaOfGhcb;
            /* 9.275: bit0 set = fake-write shadow (C6) — restore the
             * saved real NPT entry instead of plain re-arm. */
            if (slot & 1ULL) {
                /* C6 v2: switch NCr3 back to main (different value =
                 * architectural NPT TLB flush) before resuming.
                 * 9.285: VmcbClean=0 (see the FAKE branch). */
                VpData->GuestVmcb.ControlArea.NCr3 =
                    yghv_protect_fake_main_pa();
                VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                VpData->GuestVmcb.ControlArea.TlbControl = 1;
                yghv_protect_fake_restore(slot & ~1ULL);
            } else if (slot & 4ULL) {
                /*
                /*
                 * 9.350 FIX: re-hide with the SAME mechanism that hid it.
                 *
                 * 9.348 used yghv_guard_decoy_bare() unconditionally. But
                 * hidecore hides with UNMAP, so re-hiding with DECOY left
                 * the page present-but-zeroed: every read of g_bp saw an
                 * empty table, mem-bp add() wrote into a discarded decoy and
                 * reported OK, no breakpoint ever matched, and the guest
                 * store spun forever inside this handler. mmf-write never
                 * returned while the driver kept answering — a guest-side
                 * spin, not a deadlock.
                 *
                 * yghv_guard_rehide_bare() reads the entry's recorded
                 * hide_mode and applies the matching mechanism.
                 */
                if (yghv_guard_hiding_armed() &&
                    yghv_guard_rehide_bare(slot & ~7ULL)) {
                    /* guard-hidden page re-hidden with its recorded mode */
                } else {
                    /* 2026-12-26: hidepage-hidden page (NPF write redirect):
                     * the sink was zeroed and the leaf put back by the call. */
                    (void)yghv_hide_rehide_bare(slot & ~7ULL);
                }
            } else if (slot & 2ULL) {
                /*
                 * 9.327 (INT3 mode): the #BP handler restored the real
                 * instruction and set TF; the instruction has now run, so
                 * put the 0xCC back for the next visit. bit1 marks this
                 * slot, so it cannot be confused with an NPT page (whose
                 * slot is a plain GPA with bit0 clear).
                 */
                UINT64 int3Va = slot & ~3ULL;
                /* 9.676 stage 10: our TF #DB arrived for an INT3 slot. */
                yghv_bp_island_stage(10);
                UINT64 int3Gpa = yghv_protect_guest_va_to_pa(
                                     VpData->HostStackLayout.Padding1,
                                     int3Va);
                /*
                 * 9.373: PUT THE LEAF BACK, DO NOT REWRITE THE BYTE.
                 *
                 * This is the second of the two MDL writes on the INT3 hot
                 * path (the first is in the #BP branch). Both had to go: they
                 * map a page to write one byte, and mapping may block, from
                 * inside an exit at DISPATCH with GIF=0.
                 *
                 * Pointing the leaf back at the real frame restores the page
                 * exactly - the 0xCC is still there, because the shadow copy
                 * was the thing that had it removed, not the guest page. So
                 * the breakpoint is armed again for the next visit with no
                 * byte written anywhere.
                 */
                if (int3Gpa) {
                    (void)yghv_bp_shadow_switch(int3Gpa, 0);
                    yghv_bp_island_stage(11);   /* 9.676: leaf back on real */
                }
                VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                VpData->GuestVmcb.ControlArea.TlbControl = 1;
            } else {
                yghv_protect_arm_page_bare(slot);
                /*
                 * Tier 4.4: if the page is not in g_protect it may be an
                 * instruction-level breakpoint - those live in mem_bp's own
                 * table and need their own re-arm, or the page stays
                 * writable after the first hit.
                 */
                /*
                 * 9.672: ASK WHO OWNS THE PAGE BEFORE PROTECTING IT.
                 *
                 * yghv_bp_rearm_bare() has no table of its own: it revokes
                 * WRITE on whatever page it is handed. The marker in
                 * GuestPaOfGhcb is cleared by the #DB that CONSUMES it, not
                 * by the teardown, so a marker can outlive `mem-bp clear`
                 * by one single-step. Re-arming then write-protected a page
                 * nobody owned; the guest faulted on a page it believed
                 * writable, no slot matched, and the generic path served the
                 * fault. Measured 2026-11-22 08:52: 0x139 at
                 * nt!KiFastFailDispatch on the first `mem-bp clear 1`
                 * after 13 recorded NPF hits on that page.
                 *
                 * A page with no live slot is left alone: the stale marker
                 * then costs exactly nothing, which is what a teardown is
                 * supposed to cost.
                 */
                if (yghv_protect_find_page_bare(slot & ~1ULL) == NULL &&
                    yghv_bp_owns_page(slot & ~1ULL))
                    yghv_bp_rearm_bare(slot & ~1ULL);
            }
            VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = 0;
            dbConsumed = 1;
            dbTfOurs = 1;
        }

        /*
         * 9.588 (P1-1): DR-mode breakpoints, and the #DB that is not ours.
         *
         * WHAT WAS WRONG BEFORE. This case consumed EVERY #DB: it cleared TF
         * and resumed. A guest that single-stepped itself, or that used its
         * own DR0-DR3, never saw a debug exception. And DR-mode breakpoints
         * could not work at all, because nothing ever programmed Dr7 - see
         * the long note in mem_bp.c (9.506/9.507, closed here).
         *
         * THE TEST IS DR6, AND THE BITS ARE OURS TO CLEAR. The processor sets
         * bit n of DR6 for a breakpoint that hit in DRn and leaves it set;
         * clearing is the handler's job. We clear it for the slots we own,
         * because the guest never sees this exception - leaving the bit set
         * would make the guest's next real #DB blame the wrong register.
         *
         * EXECUTION BREAKPOINT vs DATA BREAKPOINT. An instruction breakpoint
         * raises #DB as a FAULT: the saved RIP still points AT the
         * instruction, so resuming without RF faults again forever. RF
         * suppresses breakpoint checking for exactly one instruction and the
         * processor clears it itself. A data breakpoint raises #DB as a TRAP:
         * the store already happened, RIP has moved on, and consuming it is
         * the whole job.
         *
         * EVERYTHING ELSE BELONGS TO THE GUEST. If our TF marker is clear and
         * no slot of ours fired, this #DB is the guest's own (its DRs, or its
         * TF) and is reflected in the architectural encoding: vector 1, type
         * 3 = exception, valid, and NO error code because #DB pushes none.
         * The old code never reflected it at all.
         */
        {
            UINT64 dbDr6 = VpData->GuestVmcb.StateSaveArea.Dr6;
            int dbIdx;

            if (!dbConsumed && (dbDr6 & 0xFULL) != 0) {
                dbIdx = yghv_bp_on_dr(dbDr6,
                                      VpData->GuestVmcb.StateSaveArea.Rip,
                                      (UINT32)VpData->GuestVmcb.StateSaveArea.Cpl,
                                      VpData->HostStackLayout.Padding1);
            } else {
                dbIdx = -1;
            }

            if (dbIdx >= 0) {
                int dbSlot = yghv_bp_dr_slot_at(dbIdx);
                UINT32 dbKinds = yghv_bp_dr_kinds_at(dbIdx);

                dbConsumed = 1;
                InterlockedIncrement64(&g_DrHits);

                if (dbSlot >= 0) {
                    /* DR6 puts B0-B3 in bits 0-3, one bit per register - NOT
                     * at 2*n like DR7's enable bits. Clear only OUR bit: the
                     * others may belong to the guest. */
                    VpData->GuestVmcb.StateSaveArea.Dr6 &= ~(1ULL << dbSlot);
                    /* execution breakpoints faulted - one free instruction */
                    if (dbKinds & YGHV_HV_BP_KIND_EXEC)
                        VpData->GuestVmcb.StateSaveArea.Rflags |= 0x10000ULL; /* RF */
                }
                VpData->GuestVmcb.ControlArea.VmcbClean = 0;
            }

            if (!dbConsumed) {
                /*
                 * A B0-B3 bit with no entry behind it is OUR stale enable:
                 * remove/clear reprogram every core, so this is the narrow
                 * race in between. It cannot be the guest's breakpoint - a
                 * guest write to DR7 lands in the physical register and VMRUN
                 * reloads Dr7 from the VMCB on the next entry, so a guest
                 * enable never survives long enough to fire.
                 *
                 * Clear the bits and skip exactly one instruction (RF). Do
                 * NOT inject: there is no breakpoint left to report, and an
                 * injected #DB for an execution breakpoint would return to
                 * the same instruction and fault again - a spin, not a
                 * delivered exception.
                 */
                if ((dbDr6 & 0xFULL) != 0) {
                    VpData->GuestVmcb.StateSaveArea.Dr6 &= ~0xFULL;
                    VpData->GuestVmcb.StateSaveArea.Rflags |= 0x10000ULL; /* RF */
                    VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                    InterlockedIncrement64(&g_DrStale);
                } else {
                    /*
                     * No breakpoint of ours is involved, so this #DB is the
                     * guest's own: its single-step trap (DR6.BS) or a spurious
                     * exception. Reflect it in the architectural encoding -
                     * vector 1, type 3 = exception, valid, and NO error code
                     * because #DB pushes none. The old code swallowed every
                     * one of these.
                     */
                    VpData->GuestVmcb.ControlArea.EventInj =
                        (1ULL << 31) | (3ULL << 8) | 0x01ULL;
                    InterlockedIncrement64(&g_DrInjected);
                }
            }
        }

        /*
         * 9.588: clear TF ONLY when we consumed this #DB ourselves.
         *
         * TF raises #DB as a trap, so if we leave TF set the very next
         * instruction raises it again - which is why this used to be
         * unconditional. But an unconditional clear also eats the guest's own
         * TF: a debugger single-stepping inside the guest would lose the flag
         * on its first step. Every one of our paths sets TF and sets
         * GuestPaOfGhcb with it, so dbTfOurs tracks exactly those.
         *
         * It is NOT the same question as dbConsumed. A guest single-stepping
         * itself can trip one of our DATA breakpoints on the same instruction
         * its TF would have trapped on; consuming our breakpoint must not end
         * its single-step, so the two flags stay separate.
         */
        if (dbTfOurs)
            VpData->GuestVmcb.StateSaveArea.Rflags &= ~0x100ULL; /* clear TF */
        // 9.254: do NOT touch RIP. A TF-induced #DB is a TRAP — the saved
        // RIP already points at the next instruction. APM: NRIP for
        // exception VMEXITs = RIP+1 (ONE BYTE), so the old RIP=NRip
        // resumed mid-instruction -> corrupted guest stream -> the stable
        // AccessViolationException both selftest rounds died on.
    }
}

_IRQL_requires_same_
EXTERN_C
BOOLEAN
NTAPI
SvHandleVmExit (
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData,
    _Inout_ PGUEST_REGISTERS GuestRegisters
    )
{
    GUEST_CONTEXT guestContext;
    KIRQL oldIrql;
    UINT64 s521_tsc0 = 0;   /* 9.521: LOCAL, so concurrent cores cannot collide */
    /* ARCH-02c: telemetry slot is a pure hash of the VpData pointer; it is a
     * function-local, never stored in VPD/VMCB and never derived from a CPU id. */
    UINT32 teleSlot = HvTeleSlot(VpData);

    /*
     * 9.441: THE EXIT COUNTER, FIRST STATEMENT, NO BRANCH BEFORE IT.
     *
     * This is the only place in the tree that observes "a #VMEXIT happened".
     * Everything below it is conditional - exit-code switches, policy checks,
     * the ExitVm path - so a counter placed anywhere later would be measuring
     * one of those instead. ARCH-02c: the counter is per-slot (g_yghv_hvTele[slot].exits); the note above the old global explains the removal.
     */
    InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits);

    /*
     * 9.752: THE HOST-RSP CHECK LIVES IN THE ASM, NOT HERE.
     *
     * Two C-side versions of this check were written and both were wrong in the
     * checker rather than in the machine:
     *
     *   1. expected page taken from HostStackLayout.GuestVmcbPa -- the VALUE of
     *      the field (a guest VMCB physical address) compared against a VIRTUAL
     *      stack address. 0xa451 false mismatches.
     *   2. expected page looked up as g_hostRspExpectedPage[core], with the
     *      observed RSP passing through a single global g_hostRspLast that every
     *      core overwrites. 0x15178 false mismatches: the registration and the
     *      observation were never guaranteed to be the same core.
     *
     * The ASM can do it exactly, with no shared state at all. VMRUN saves and
     * restores only RAX/RSP/RIP; RCX still holds the HostStackLayout address it
     * was given at launch, so the expected page is a register, not a lookup.
     * See the block after vmsave in yghv_hv_x64.asm.
     *
     * What remains here is the reader, so the number is reachable from user mode
     * (main.c traces it at unload). No counting happens in this function.
     */


    /*
     * 9.448: AND THE PER-CODE COUNT, HERE, FOR THE SAME REASON.
     *
     * Counting inside each case would have been 35 separate call sites, each
     * able to be forgotten, and a case that falls through would be counted
     * twice. Counting once at the entry - before any switch - makes the table a
     * census of exits, not a tally of which branches happened to be instrumented.
     *
     * Measured reason this matters: the first version instrumented only the 25
     * NEW cases, so the codes the default build actually produces (CPUID, #DB)
     * would have read zero while the total counter read 800 million.
     */
    HvExitCountSlot(teleSlot, VpData->GuestVmcb.ControlArea.ExitCode);

    /*
     * 9.637 (P1): the storm watchdog, right beside the census that feeds it.
     *
     * Cheap in the common case -- one compare of (code, RIP) per exit and a reset
     * when they differ, which is what every healthy exit does. It only starts
     * counting when the guest re-enters the SAME exit at the SAME RIP, which is
     * the definition of no progress. See the note at HvStormWatch.
     */
    HvStormWatch(VpData);

    /*
     * 9.546: the Rip the guest was FOUND at on its first exit.
     *
     * This is the direct evidence for "where did it actually resume": StateSaveArea
     * .Rip at #VMEXIT is the instruction that caused the exit. If that address is not
     * inside SvVirtualizeProcessor, the guest never resumed there and no amount of
     * early-return wiring could have helped.
     */
    /*
     * 9.548: PER-EXIT PROBE DISABLED - single-variable isolation test.
     *
     * 9.547 (from the dump): RealGuestMode dies at YghvHvLaunchVm+0x1E on `vmsave`,
     * P3=8 instruction-fetch, and vmrun HAD returned. 9.546 had just added an
     * InterlockedIncrement on the FIRST LINE of this handler - every exit, at
     * DISPATCH/HIGH_LEVEL, GIF already clear - and the crash appeared immediately
     * after, in a mode that 9.539 had run for 30 seconds.
     *
     * Disabled rather than deleted so the experiment can be re-run either way. If
     * RealGuestMode starts now, the probe was the cause; if it still dies at
     * vmsave, the probe is exonerated.
     *
     * Cost of disabling: the first-exit Rip is no longer recorded. The setup-side
     * record (cold path, once per core) is untouched, so `guest-start` still shows
     * the Rip the guest was handed.
     */
    if (0 && InterlockedIncrement(&g_yghv_hvGuestFirstExitTaken) == 1)
    {
        InterlockedExchange64(&g_yghv_hvGuestFirstExitRip,
                              (LONG64)VpData->GuestVmcb.StateSaveArea.Rip);
    }

    /*
     * 9.521: HANDLER COST, START.
     *
     * MEASURED RESULT: 0.31us per exit (1,119-1,138 TSC ticks over two windows).
     * With 22,700 exits/s across twelve cores that is 0.7% of the machine - so the
     * cost being chased is NOT in here. The pair stays because that number is the
     * thing that redirects every future optimisation effort.
     *
     * The start value is a LOCAL because two cores can run this function
     * concurrently for different VpData. Only the two accumulators are shared.
     */
    s521_tsc0 = __rdtsc();

    guestContext.VpRegs = GuestRegisters;
    guestContext.ExitVm = FALSE;

    /*
     * 9.396: THE STOP FLAG, CHECKED ON EVERY EXIT.
     *
     * This is the only point that reaches the VMRUN loop: the loop calls this
     * handler for every interception, so a flag read here is a flag the loop
     * cannot miss. The control thread cannot reach it any other way (see the note
     * at g_VmrunStopRequested).
     *
     * ExitVm is set rather than a separate "break" flag so the loop unwinds
     * through the EXISTING exit path - the one that does __svm_vmload, __svm_stgi
     * and clears EFER.SVME. A second exit path would be a second thing to get
     * right, and this tree has already paid for that kind of duplication.
     */
    /*
     * 9.414: THE STOP CHECK MOVED INTO THE ASM LOOP (SvLV10).
     *
     * It used to live here, inside the #VMEXIT handler. Measured on 9.410: after
     * all 14 DriverUnload steps reached DONE, a core was still looping, and
     * g_VmrunStopped was 0 - this code had never run once, because the guest is
     * restarted from the same RIP on every iteration and never reaches a CPUID.
     *
     * The check now happens once per loop iteration, before vmload, where the
     * stack invariants allow a call. See the note at SvLV10 in
     * yghv_hv_x64.asm - including why the r11/call version (9.413) died
     * with 0x139.
     *
     * Nothing is left here on purpose: a second check would double-count
     * g_VmrunStopped and make the readout mean two different things again.
     */
    (void)0;

    /*
     * 9.442: THE STOP FLAG CANNOT BE TAKEN HERE. ExitVm DOES NOT MEAN "RETURN TO
     * THE HOST" - IT MEANS "HAND CONTROL BACK TO THE GUEST AND TURN SVM OFF".
     *
     * This is the fact that condemns the whole stop-flag family, and it took the
     * exit counter to see it. Read SvLV20 for what it is:
     *
     *     mov rsp, rcx        ; RCX = StateSaveArea.Rsp, i.e. the GUEST's stack
     *     mov ecx, 'SSVM'
     *     jmp rbx             ; RBX = ControlArea.NRip, i.e. the GUEST's next insn
     *
     * So the ExitVm path does not unwind to the caller of YghvHvLaunchVm - it
     * RESumes the guest, having cleared EFER.SVME first. YghvHvLaunchVm is marked
     * "should never return to here", and it doesn't.
     *
     * For CPUID_UNLOAD that is exactly right: the guest is sitting inside
     * __cpuidex, NRip is the instruction after it, and jumping there completes the
     * instruction so the caller of __cpuidex continues normally - now on bare
     * metal. The register clobbering (RAX/RBX/RCX/RDX) is legal because CPUID
     * declares those clobbered.
     *
     * For a stop flag it is WRONG, and no amount of care in this handler fixes it:
     * the guest is at an ARBITRARY instruction boundary with live registers, and
     * jmp rbx would resume it mid-function with RCX/RBX destroyed and SVM already
     * off. That is silent corruption of whatever Windows thread was running.
     *
     * Measured state that closes the question (9.441's first run):
     *     exits = 213,601   the loops cycle normally; nothing is stuck
     *     vmmcall = 0       the guest is real kernel code, not a trampoline
     *     invmrun = 12      a live snapshot of a healthy 12-core loop
     *
     * So the loops are healthy and the flag has nowhere safe to act. What must
     * change is not this handler but WHO OWNS THE STACK: the only way to leave the
     * loop safely is for the loop to be abandoned deliberately, on a core that is
     * about to execute nothing but our own code. That is a design change, not a
     * patch, and it is recorded in 9.442 of the handoff doc rather than guessed at
     * here.
     */
    (void)0;

    //
    // Load some host state that are not loaded on #VMEXIT.
    //
    __svm_vmload(VpData->HostStackLayout.HostVmcbPa);

    /*
     * 9.368 (B1/B2, Tier 5.1): APPLY THE CLOCK POLICY ON EVERY EXIT.
     *
     * MEASURED FAILURE OF THE FIRST DESIGN: VpData->GuestVmcb.ControlArea is
     * written only in SvPrepareForVirtualization, which runs ONCE per core at
     * load time. So a policy set from the control plane afterwards was never
     * read: G35 showed mode=FROZEN with intercept bit armed=0 and rdtsc exits=0
     * - the guest kept reading hardware and the freeze did nothing while the
     * readout said it was on.
     *
     * Applying it here is where the core OWNS the VMCB: this handler runs ON that
     * core, between its VMRUNs, so no other code can be reading these fields at
     * the same time. An IOCTL writing them from another core would race a live
     * VMCB; this does not.
     *
     * The intercept bits are only SET here, never cleared, and only when the
     * policy asks for something hardware cannot do (frozen time). Clearing them
     * would cost a #VMEXIT to discover there is nothing to do - precisely the
     * cost this level avoids by staying at the default.
     *
     * At the default (offset 0, mode 0) this is two loads and two stores with no
     * branch taken.
     */
    {
        UINT64 off = (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
        int   want_armed = (InterlockedCompareExchange64(&g_TscMode, 0, 0) != 0) ? 1 : 0;

        /*
         * 9.369c: THE ARMED STATE IS PER-CORE, SO ASK THE PER-CORE FIELD.
         *
         * 9.369b tracked arming in one global LONG and used it for both edges:
         * "if want and not armed -> set; if not want and armed -> clear". The
         * set is idempotent, but the CLEAR never ran on the cores that had not
         * done the setting: the first core flipped the global to 1, every later
         * core saw `is_armed == 1` and therefore took the "already armed" branch
         * WITHOUT having set its own bits — and after the freeze it skipped the
         * clear for the same reason.
         *
         * Measured on G36 with the global version: mode=normal, exit budget spent,
         * and `intercept bit armed=1` with the exit counter still climbing
         * (608480 -> 718518 in 0.9s). That is the 0x101 condition, reproduced by
         * the very fix meant to prevent it.
         *
         * The intercept bits live in VpData->GuestVmcb.ControlArea, which is THIS
         * core's state, so this core's copy is what decides the edge. The global
         * flag is now only a read-only report to the control plane ("any core has
         * it"), set here and cleared when this core clears its own bits.
         */
        {
            int this_core_armed =
                (VpData->GuestVmcb.ControlArea.InterceptMisc1 & SVM_INTERCEPT_MISC1_RDTSC) ? 1 : 0;

            VpData->GuestVmcb.ControlArea.TscOffset = off;

            /*
             * 9.369e: THE FREEZE IS DISABLED AT THE ARMING SITE.
             *
             * What is proven: TscOffset works, costs no exits and does not change
             * measured intervals (G35 B1 / 9.369.3).
             *
             * What is NOT proven: that the RDTSC intercept can be RELEASED. Three
             * attempts to release it failed in the same way - exits kept climbing
             * after the policy said "not wanted" (1758757 -> 1990504, then
             * 289392 -> 536980, then 132478 -> ... with `armed=1` throughout).
             * Two of those runs cost the machine: one hang, one
             * 0x101 CLOCK_WATCHDOG_TIMEOUT.
             *
             * The measurement that settles it: `cores that disarmed themselves=0`
             * while the handler was demonstrably running (exits climbing). So the
             * clear branch never fired even though its condition read true from
             * here - i.e. what this handler writes into
             * VpData->GuestVmcb.ControlArea is not what the processor consults for
             * the next VMRUN. Until that is understood, arming is refused, because
             * an intercept that cannot be provably released starves a core and
             * takes the machine down silently.
             *
             * A freeze request is therefore accepted but inert; yghv_hv_tsc_freeze
             * reports it, and `intercept bit armed` stays 0 to say so.
             */
            if (0 /* arming disabled: see 9.369e and 9.369h */)
            {
                VpData->GuestVmcb.ControlArea.InterceptMisc1 |= SVM_INTERCEPT_MISC1_RDTSC;
                VpData->GuestVmcb.ControlArea.InterceptMisc2 |= SVM_INTERCEPT_MISC2_RDTSCP;
                VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                InterlockedExchange(&g_TscInterceptArmed, 1);
            }
            else if (!want_armed)
            {
                /* 9.369f: clear unconditionally when the policy wants none. The
                 * previous version cleared only if `this_core_armed`, and the
                 * GLOBAL report flag stayed 1 forever once any core had set it -
                 * so the readout claimed "armed" on a machine where nothing was.
                 * A sticky report is worse than no report: it hides the next real
                 * arming behind a stale 1. */
                if (this_core_armed)
                {
                    VpData->GuestVmcb.ControlArea.InterceptMisc1 &= ~((UINT32)SVM_INTERCEPT_MISC1_RDTSC);
                    VpData->GuestVmcb.ControlArea.InterceptMisc2 &= ~((UINT32)SVM_INTERCEPT_MISC2_RDTSCP);
                    VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                }
                InterlockedExchange(&g_TscInterceptArmed, 0);
            }
        }
        goto tsc_policy_done;
    }
tsc_policy_done:;


    NT_ASSERT(VpData->HostStackLayout.Reserved1 == MAXUINT64);

    //
    // Raise the IRQL to the DISPATCH_LEVEL level. This has no actual effect since
    // interrupts are disabled at #VMEXI but warrants bug check when some of
    // kernel API that are not usable on this context is called with Driver
    // Verifier. This protects developers from accidentally writing such #VMEXIT
    // handling code. This should actually raise IRQL to HIGH_LEVEL to represent
    // this running context better, but our Logger code is not designed to run at
    // that level unfortunately. Finally, note that this API is a thin wrapper
    // of mov-to-CR8 on x64 and safe to call on this context.
    //
    oldIrql = KeGetCurrentIrql();
    if (oldIrql < DISPATCH_LEVEL)
    {
        KeRaiseIrqlToDpcLevel();
    }

    //
    // Guest's RAX is overwritten by the host's value on #VMEXIT and saved in
    // the VMCB instead. Reflect the guest RAX to the context.
    //
    GuestRegisters->Rax = VpData->GuestVmcb.StateSaveArea.Rax;

    //
    // Update the _KTRAP_FRAME structure values in hypervisor stack, so that
    // Windbg can reconstruct call stack of the guest during debug session.
    // This is optional but very useful thing to do for debugging.
    //
    VpData->HostStackLayout.TrapFrame.Rsp = VpData->GuestVmcb.StateSaveArea.Rsp;
    VpData->HostStackLayout.TrapFrame.Rip = VpData->GuestVmcb.ControlArea.NRip;

    //
    // Handle #VMEXIT according with its reason.
    //
    /*
     * 7.4 (9.343): measure our own exit latency.
     *
     * rdtsc here is the same instruction a guest uses to time us, so the number
     * these counters keep is exactly what a detection loop would read. Worst
     * case is what matters: a single slow path in the handler is a signal, and
     * sys-sentry reports it before anyone else notices.
     */
    yghv_sentry_exit_begin(__rdtsc());

    switch (VpData->GuestVmcb.ControlArea.ExitCode)
    {
    case VMEXIT_CPUID:
        SvHandleCpuid(VpData, &guestContext);
        break;
    case VMEXIT_MSR:
        SvHandleMsrAccess(VpData, &guestContext);
        break;
    case VMEXIT_VMRUN:
        SvHandleVmrun(VpData, &guestContext);
        break;
    case VMEXIT_NPF:
        //
        // 9.249 step206-C2: nested page fault. With NCr3 = YuanGuardHV's
        // g_npt, a protected page (armed: W cleared) write lands here. The
        // verdict MUST be the lock-free bare path — we are at DISPATCH with
        // GIF=0; ExAcquireFastMutex would bugcheck/deadlock (9.229). Verdicts:
        //   ALLOW (target/ring0 write, auto-disarm) -> reopen page W,
        //     set TF so the #DB after the retried write re-arms (NX-back),
        //     advance RIP to NRip (the write retries with W now open);
        //   DENY  (foreign write) -> inject #PF with the NPT error code;
        //   NONE  (protection off / unknown GPA) -> inject #PF too (the page
        //     really is not writable in the NPT; the guest must see the fault).
        // TLB: after flipping a NPT PTE, set TlbControl=1 so the next VMRUN
        // flushes (the vendored VMCB has no per-ASID INVLPGA path of ours).
        //
        {
            UINT64 gpa = VpData->GuestVmcb.ControlArea.ExitInfo2;
            UINT64 rearmGpa = 0;
            int flip = 0;
            BOOLEAN writeFault =
                (VpData->GuestVmcb.ControlArea.ExitInfo1 & 0x2ULL) != 0;
            // 9.250: current guest CR3 = per-VCPU slot maintained by the
            // CR3-write exit (Padding1). StateSaveArea.Cr3 is the STALE
            // prepare-time value (VMEXIT does not save CR3) — using it made
            // every target match fail -> DENY.
            UINT64 curCr3 = VpData->HostStackLayout.Padding1;

            /* 9.252: NPF-entry telemetry — record EVERY write-fault NPF that
             * reaches this handler (cr3/gpa/cpl), island-memory only. The AV
             * mystery needs this: DENY telemetry was empty, so either the NPF
             * never reached the handler (NPT TLB staleness?) or it exited
             * through the NONE path (find_page miss). Both now leave evidence. */
            /*
             * 9.448c: ATOMIC RESERVATION, same shape as the deny / vr rings.
             * `g_yghv_hvNpfIdx < 32` then write then `++` lets two cores share a
             * slot and advance the index twice; the write is idempotent but the
             * index is not.
             */
            if (writeFault) {
                ULONG slot = (ULONG)InterlockedIncrement(
                    (volatile LONG *)&g_yghv_hvNpfIdx) - 1;

                if (slot < 32) {
                    g_yghv_hvNpfLog[slot * 3] = curCr3;
                    g_yghv_hvNpfLog[slot * 3 + 1] = gpa;
                    g_yghv_hvNpfLog[slot * 3 + 2] =
                        VpData->GuestVmcb.StateSaveArea.Cpl;
                }
            }

            //
            // Tier 4.6 (2026-10-17): watchpoint telemetry.
            //
            // A watched page raises #NPF exactly like an armed one, so the
            // same exit serves both. Record (CR3, RIP, GPA, kind, CPL) into a
            // preallocated ring — island-safe: stores only, no calls, no
            // allocation, no locks. The ring is drained later from PASSIVE by
            // the IOCTL that reads it.
            //
            // This is the debug-register superset: unlimited watchpoints, no
            // code bytes modified (so no int3 to detect), and DR0-DR3 stay
            // untouched (a target reading them sees nothing).
            //
            {
                UINT32 watchKind = writeFault ? 0x2u : 0x1u;
                if (yghv_watch_match(gpa, watchKind)) {
                    yghv_watch_record(curCr3,
                                      VpData->GuestVmcb.StateSaveArea.Rip,
                                      gpa,
                                      watchKind,
                                      (UINT32)VpData->GuestVmcb.StateSaveArea.Cpl);
                }
            }

            /* 9.282 (C6 v3): cpl=0 NPFs on ARMED pages must NEVER inject #PF
             * (kernel-mode injection = 0x50 bugcheck — the 206c6f crash was
             * the WPM readback's NtReadVirtualMemory memcpy hitting the fake
             * NCr3 state and taking the reflect branch: READ faults on armed
             * pages reach here too and the old code reflected them). Route
             * cpl=0 read faults through the fake path: NCr3=alt makes the
             * read return the scratch content (the writer's own bytes — a
             * perfect fake-success illusion for readbacks), TF fires #DB and
             * the handler switches NCr3 back to main. cpl=3 read faults and
             * unknown pages keep the reflect path (guest handles user #PFs). */
            if (!writeFault &&
                VpData->GuestVmcb.StateSaveArea.Cpl == 0 &&
                yghv_protect_find_page_bare(gpa) != NULL &&
                yghv_protect_fake_bare(gpa, &rearmGpa)) {
                UINT64 altPa = yghv_protect_fake_alt_pa();
                /* 9.297 (A'): same runtime selector as the write path. */
                {
                    int use_invlpga = 1;
                    int tlb_ctl = yghv_protect_fake_tlb_plan(&use_invlpga);
                    VpData->GuestVmcb.ControlArea.TlbControl = (UINT8)tlb_ctl;
                }
                if (altPa) {
                    VpData->GuestVmcb.ControlArea.NCr3 = altPa;
                    /* 9.297 (A'): the write path got VmcbClean=0 in 9.285
                     * ("the bare write was cache-swallowed") but the read
                     * path never did. Without it the NCr3 switch can be
                     * swallowed here, so the readback never sees the
                     * scratch copy. Mirrored from the write path. */
                    VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                }
                VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = gpa | 1ULL;
                VpData->GuestVmcb.StateSaveArea.Rflags |= 0x100ULL; /* TF */
                break;
            }

            /*
             * 9.336 (Tier 7.1): a guest access to a page we HID must not be
             * restored.
             *
             * Hiding works by removing the leaf entry from the guest identity
             * map (npt_exclude_pa). The page then raises #NPF on any access —
             * which is exactly the breakpoint shape, so the ALLOW loop below
             * would happily restore it and let the guest read our tables. That
             * was the hole: 7.1's hiding depended on the fault handler agreeing
             * to keep it hidden.
             *
             * So this check runs FIRST and answers with an access violation at
             * the null page (deterministic, unresolvable — the same shape the
             * DENY path uses). The guest sees a hole in physical memory, which
             * from its side is what a reserved range looks like anyway.
             */
            if (yghv_guard_is_hidden(gpa)) {
                /*
                 * 9.366 (Tier 7.5): a GUEST reaching for a page we hid is the
                 * single most interesting escape attempt this hypervisor can
                 * observe — it is either an inventory comparison looking for
                 * holes or a detector that already suspects us.
                 *
                 * It is recorded on the guest branch only (not on our own
                 * served access below): our own reads of a hidden table happen
                 * on every fault the ALLOW loop serves, and counting those as
                 * "someone tried to escape us" would make the number mean
                 * nothing. `detail = GPA, a = guest RIP, b = CPL`.
                 */
                /*
                 * 9.344: OUR OWN access must be served.
                 *
                 * 9.320.1 established that hiding a page the driver reads with
                 * plain C removes it from the driver too — the 13th crash. The
                 * answer is 4.4's ALLOW loop with the match condition changed
                 * from "registered RIP" to "RIP inside our image": restore the
                 * entry, let the instruction run under TF, and let #DB re-hide.
                 *
                 * The first version of this used yghv_protect_npt_remap_flags(),
                 * which starts with `if (KeAreAllApcsDisabled()) return 0;`. An
                 * NPF handler runs at DISPATCH with GIF=0, which IS "APCs
                 * disabled", so every call returned 0: the page was never
                 * restored, the decoy was never installed, and the fall-through
                 * access violation was unresolvable -> 0x3B (the 15th crash).
                 * The *_bare helpers below are the island-safe form, the same
                 * discipline as yghv_protect_arm_page_bare().
                 */
                if (yghv_guard_hiding_armed() &&
                    yghv_guard_fault_is_ours(
                        VpData->GuestVmcb.StateSaveArea.Rip,
                        (UINT32)VpData->GuestVmcb.StateSaveArea.Cpl)) {
                    if (yghv_guard_remap_bare(gpa)) {
                        VpData->GuestVmcb.ControlArea.GuestPaOfGhcb =
                            (gpa & ~(UINT64)0xFFFULL) | 4ULL;  /* bit2 = re-hide */
                        VpData->GuestVmcb.StateSaveArea.Rflags |= 0x100ULL; /* TF */
                        VpData->GuestVmcb.ControlArea.TlbControl = 1;
                        break;
                    }
                }
                /*
                 * 9.366 (Tier 7.5): WE GOT HERE, SO THE ACCESS IS NOT OURS.
                 *
                 * This is the one escape that matters most: a guest reaching for
                 * a page we hid is either an inventory comparison looking for
                 * holes or a detector that already suspects us. Recorded before
                 * the two guest-serving branches so a successful decoy read is
                 * counted as the attempt it is — a decoy that answers cleanly is
                 * exactly what makes the attempt worth knowing about.
                 *
                 * `detail = GPA, a = guest RIP, b = CPL`.
                 */
                yghv_sentry_escape(YGHV_ESC_GPA_GUARD, gpa,
                                   VpData->GuestVmcb.StateSaveArea.Rip,
                                   (UINT64)VpData->GuestVmcb.StateSaveArea.Cpl);
                /*
                 * Not ours: serve the DECOY rather than a hole.
                 *
                 * 9.320.5 noted that clearing the entry makes the address space
                 * discontinuous, which an inventory comparison can see. Pointing
                 * the leaf at a zero frame keeps the physical range present: the
                 * guest reads zeros (what reserved memory looks like) and its
                 * writes land in the decoy and are discarded.
                 */
                if (yghv_guard_hiding_armed() && yghv_guard_decoy_bare(gpa)) {
                    VpData->GuestVmcb.ControlArea.TlbControl = 1;
                    break;
                }
                VpData->GuestVmcb.StateSaveArea.Cr2 = 0;
                VpData->GuestVmcb.ControlArea.EventInj =
                    (1ULL << 31) | (3ULL << 8) | (1ULL << 11) |
                    0x0EULL | (0x6ULL << 32);   /* P=0,W=1,U=1 */
                break;
            }

            /*
             * 9.330: breakpoint/watch check for BOTH fault kinds.
             *
             * This used to live inside `if (writeFault)`. A read-watch removes
             * PRESENT, so writes fault too — and because the check was skipped
             * for non-write faults, those went to the "reflect as #PF" path and
             * the guest retried forever (measured: 30-second hang on the first
             * mmf-write after `mem-watch add ... r`).
             *
             * Handled here for read and write alike: record, restore the page
             * so the access can proceed, single-step via TF, and let the #DB
             * path re-arm.
             */
            {
                UINT32 bpKind = writeFault ? 0x2u : 0x1u;
                UINT64 bpRipAny = VpData->GuestVmcb.StateSaveArea.Rip;

                if (yghv_bp_on_npf(gpa, bpRipAny, bpKind,
                                   (UINT32)VpData->GuestVmcb.StateSaveArea.Cpl,
                                   curCr3)) {
                    if (yghv_guard_reopen_bare(gpa & ~(UINT64)0xFFFULL)) {
                        VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = gpa;
                        VpData->GuestVmcb.StateSaveArea.Rflags |= 0x100ULL; /* TF */
                        VpData->GuestVmcb.ControlArea.TlbControl = 1;
                        break;      /* out of the NPF case */
                    }
                    /* Could not reopen: deliver an access violation rather
                     * than spin. */
                    VpData->GuestVmcb.StateSaveArea.Cr2 = 0;
                    VpData->GuestVmcb.ControlArea.EventInj =
                        (1ULL << 31) | (3ULL << 8) | (1ULL << 11) |
                        0x0EULL | (0x6ULL << 32);
                    break;
                }
            }

            if (writeFault)
            {
                int vr;

                /*
                 * Tier 4.4 (2026-10-17): instruction-level breakpoints.
                 *
                 * A breakpoint page has its write permission revoked, so a
                 * guest write raises #NPF exactly like an armed page. The
                 * breakpoint is distinguished by (gpa, rip) rather than by
                 * membership in g_protect — which is why this check must come
                 * BEFORE yghv_protect_on_npf_write_bare(): that function only
                 * knows armed pages and would return YGHV_NPF_NONE, sending
                 * us down the inject-#PF path that froze the box in 9.313.
                 *
                 * On a match we take the ALLOW path ourselves, complete with
                 * the permission restore and single-step that 4.6 was missing:
                 *
                 *   1. record the hit (island-safe)
                 *   2. RESTORE the write permission, so the retried store lands
                 *   3. set TF, so #DB fires after the store
                 *   4. the #DB path re-arms (revokes again)
                 *
                 * Without step 2 the guest can never write the page and the
                 * machine spins in #NPF. That is the whole lesson of 9.313.
                 */
                /* 9.329: same reason as the watch path — NRIP is RIP+1 for an
                 * exception VMEXIT, so it can never be the instruction address
                 * a breakpoint was armed on. */
                UINT64 bpRip = VpData->GuestVmcb.StateSaveArea.Rip;
                if (yghv_bp_on_npf(gpa, bpRip, 0x2,
                                   (UINT32)VpData->GuestVmcb.StateSaveArea.Cpl,
                                   curCr3)) {
                    if (!yghv_guard_reopen_bare(gpa & ~(UINT64)0xFFFULL)) {
                        /* Could not reopen: refuse rather than spin. */
                                                 /*
                          * Could not reopen the page. Refusing to spin matters
                          * more than the breakpoint: deliver an access
                          * violation at the null page (ec P=0,W=1,U=1), the
                          * same deterministic shape the DENY path uses, so the
                          * guest catches it instead of retrying forever.
                          */
                         VpData->GuestVmcb.StateSaveArea.Cr2 = 0;
                         VpData->GuestVmcb.ControlArea.EventInj =
                             (1ULL << 31) | (3ULL << 8) | (1ULL << 11) |
                             0x0EULL | (0x6ULL << 32);
                        break;
                    }
                    rearmGpa = gpa;
                     /*
                      * 9.317 FIX: the #DB handler reads its re-arm target from
                      * GuestPaOfGhcb, NOT from the local rearmGpa. Without this
                      * the slot is 0 (or stale), the re-arm path is handed a null
                      * gpa, and the box bugchecks 0x3B walking a zero page.
                      * Measured: 0x3B / 0xC0000005 at 21:59:21.
                      */
                     VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = gpa;
                    flip = 1;
                    VpData->GuestVmcb.StateSaveArea.Rflags |=
                        0x100ULL; /* TF — the #DB re-arms */
                    break;
                }

                vr = yghv_protect_on_npf_write_bare(
                    curCr3,
                    VpData->GuestVmcb.StateSaveArea.Cpl,
                    gpa, &rearmGpa, &flip);

                /* 9.255: verdict telemetry — (gpa, vr | TF<<3). Island-safe
                 * memory only; flushed at unload. */
                /*
                 * 9.448c: ATOMIC RESERVATION, same defect as the deny ring.
                 *
                 * Check-then-write-then-increment is not atomic: two cores can
                 * reserve the same slot pair, and both then increment, so the
                 * index advances by 4 for 2 slots written - and g_yghv_hvVrIdx is
                 * exactly the value the crash dump showed being used as an array
                 * index (yghv_pa+0x2501b, reading g_yghv_hvDenyLog).
                 */
                {
                    ULONG slot = (ULONG)InterlockedAdd(
                        (volatile LONG *)&g_yghv_hvVrIdx, 2) - 2;

                    if (slot + 2 <= 64) {
                        g_yghv_hvVrLog[slot] = gpa;
                        g_yghv_hvVrLog[slot + 1] =
                            (UINT64)vr |
                            ((VpData->GuestVmcb.StateSaveArea.Rflags &
                              0x100ULL) << 3);
                    }
                }

                if (vr == 1 /* YGHV_NPF_ALLOW */ ||
                    vr == 3 /* YGHV_NPF_FAKE (C6 v4): the cpp switches this
                    core's NCr3 to the alt NPT below and the WHOLE copy runs
                    shadowed until the next CR3 write (context switch) */)
                {
                    /* 9.297 (A'): pick the TLB strategy at runtime. plan()
                     * returns the TlbControl value and whether to INVLPGA.
                     * Default (mode 0) reproduces the pre-9.297 behaviour
                     * exactly: TlbControl=1 + INVLPGA. */
                    int use_invlpga = 1;
                    int tlb_ctl = yghv_protect_fake_tlb_plan(&use_invlpga);
                    VpData->GuestVmcb.ControlArea.TlbControl = (UINT8)tlb_ctl;
                    /* 9.297 (A'): mode 4 — reopen the armed page in the MAIN
                     * npt and rely purely on TlbControl=2 (FLUSH ALL). If the
                     * store lands, FLUSH_ALL does reach the NPT TLB and the
                     * alt-NPT design is unnecessary; if it still spins, the
                     * NPT TLB ignores FLUSH_ALL and the limit is architectural. */
                    if (yghv_protect_fake_tlb_get() == 4) {
                        yghv_protect_fake_reopen_main(gpa);
                        VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = 0;
                        g_yghv_hvLastProtectHit = gpa;
                        break;
                    }
                    if (vr == 3 /* YGHV_NPF_FAKE */) {
                        /* C6 v4: switch this core's NCr3 to the alt NPT — a
                         * DIFFERENT nCr3 value architecturally flushes the
                         * NPT TLB, so the armed page's scratch mapping is
                         * visible and the copy's stores land in the shadow.
                         * 9.285: VmcbClean=0 forces the CPU to reload the
                         * field (the bare write was cache-swallowed). */
                        /* 9.289 (C6.1): INVLPGA the armed pages' known
                         * GVAs first -- 9.290 concluded Zen3 does not flush
                         * NPT translations on TlbControl or nCr3 change.
                         * 9.297 (A'): that conclusion is under review — INVLPGA
                         * invalidates GVA->GPA (guest page tables), NOT the
                         * nested GPA->HPA layer that caches this page. The
                         * selector lets us test TlbControl=2 (FLUSH ALL) and
                         * the no-INVLPGA variants without a rebuild. */
                        if (use_invlpga)
                            yghv_protect_fake_invpga_armeds(
                                VpData->GuestVmcb.ControlArea.GuestAsid);
                        UINT64 altPa = yghv_protect_fake_alt_pa();
                        if (altPa) {
                            VpData->GuestVmcb.ControlArea.NCr3 = altPa;
                            VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                        }
                        /* 9.285 (C6 v4): NO TF — the window closes at the
                         * next CR3 write (context switch), not per store;
                         * the whole copy runs shadowed on alt. */
                        VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = 0;
                        g_yghv_hvLastProtectHit = gpa;
                        break;
                    }
                    VpData->GuestVmcb.StateSaveArea.Rflags |= 0x100ULL; /* TF */
                    // 9.254: KEEP the saved RIP. For an NPF exit the trapped
                    // write did NOT execute and saved RIP points AT it; the
                    // page is reopened writable so the write re-executes on
                    // resume. The old RIP=NRip SKIPPED the protected write
                    // entirely (silent value loss).
                    // per-VCPU re-arm slot (repurposed GHCB GPA field):
                    VpData->GuestVmcb.ControlArea.GuestPaOfGhcb = rearmGpa;
                    g_yghv_hvLastProtectHit = gpa;
                    break;
                }
                if (vr == 2 /* YGHV_NPF_DENY */)
                {
                    UINT64 ec;
                    // 9.261 (206-C4a run): an NPF is a VMEXIT, not an
                    // exception — the CPU never writes CR2 on the way out, so
                    // the #PF injected below used to carry whatever stale CR2
                    // this core's last REAL #PF left (per-core, drifting).
                    // Windows resolves the fault at the CR2 VA, not at the
                    // store: a resolvable stale VA = soft-fault + IRET =
                    // RETRY of the foreign store (the c12 spurious-retry
                    // mechanism, DENY branch this time). c16 measured it: one
                    // attacker store -> 8+ DENYs (ring saturated) -> the retry
                    // slipped through an ALLOW reopen window and LANDED
                    // instead of taking the AV. c10/c11's clean AVs were luck
                    // (stale CR2 happened to point at an unresolvable VA).
                    // Force a deterministic user AV: CR2 = the never-mapped
                    // null page with a self-consistent ec (P=0, W=1, U=1) —
                    // no resolve path can succeed there, so Windows delivers
                    // STATUS_ACCESS_VIOLATION at the faulting RIP every time.
                    // (Accurate GVA reconstruction via DecodeAssist is a
                    // later refinement; the catch semantics do not need it.)
                    /* 9.263 (206-C5b): decode the true faulting GVA and
                     * deliver the #PF at it (ec P=1, the standard
                     * EPT-protector shape: a user write to a page the guest
                     * PTE believes is writable is an access violation, and
                     * c4a proved only the WRONG-CR2 case retries). Decode
                     * failure keeps the 9.261 hardware-proven fallback
                     * (CR2=0, ec P=0: demand-fault on the never-mapped null
                     * page). The deny ring's 4th slot records the GVA
                     * (0 = decode fell back) so one run validates both the
                     * decoder and the delivery pairing. */
                    UINT64 gva = 0;
                    UINT64 dAux = 0;
                    UINT32 dReason =
                        HvDecodeStoreGva(VpData, GuestRegisters, &gva,
                                           &dAux);
                    BOOLEAN haveGva = (dReason == 0);
                    UINT64 e1 = VpData->GuestVmcb.ControlArea.ExitInfo1;
                    VpData->GuestVmcb.StateSaveArea.Cr2 = haveGva ? gva : 0;
                    ec = 0;
                    if (!haveGva) {
                        ec = 0x2 | 0x4;                    /* P=0, W=1, U=1 */
                    } else {
                        if (e1 & 0x1) ec |= 1;             /* P=1 (present) */
                        if (e1 & 0x2) ec |= 2;             /* W */
                        if (e1 & 0x4) ec |= 4;             /* U */
                    }
                    VpData->GuestVmcb.ControlArea.EventInj =
                        (1ULL << 31) | (3ULL << 8) | (1ULL << 11) |
                        0x0EULL | (ec << 32);
                    g_yghv_hvLastProtectHit = gpa;
                    /* 9.251: verdict-input telemetry (pure memory, island-safe;
                     * yghv DriverUnload flushes it to progress.log after
                     * YghvHvCoopUnload brings the cores back to bare metal).
                     * 9.255: stride fix, no-wrap records. 9.263: 4 slots per
                     * entry, +GVA (0 = decode fell back). */
                    /* 9.267: 6 slots/entry. gva = decoded GVA, or
                     * 0xDEAD0000|reason on fallback (11-14 = walk failed at
                     * PML4E/PDPTE/PDE/PTE); rip = faulting instruction;
                     * aux = raw failing PT entry (or large-page tag). */
                    /*
                     * 9.448c: RESERVE THE SLOT ATOMICALLY, THEN FILL IT.
                     *
                     * The old code checked `g_yghv_hvDenyIdx + 6 <= 192`, wrote six
                     * slots, and only THEN did `g_yghv_hvDenyIdx += 6`. Two cores
                     * taking an NPF at the same time both passed the check with
                     * the same index, both wrote the same six slots (last writer
                     * wins), and both incremented - so the index advanced by 12
                     * for six slots of data, and the ring silently overflowed its
                     * own arithmetic.
                     *
                     * Measured consequence (the crash this fix is for): 0x1E
                     * C0000005 at yghv_pa+0x2501b, reading g_yghv_hvDenyLog with an
                     * index taken from g_yghv_hvVrIdx. Diagnostic habits blamed the
                     * reader; the writer was the one that could corrupt the index
                     * for a store that never happened.
                     *
                     * Now the RESERVATION is the atomic step: one core gets a
                     * private, already-bounded range or none at all. Fill happens
                     * inside that range, so no two cores can share slots.
                     */
                    {
                        ULONG slot = (ULONG)InterlockedAdd(
                            (volatile LONG *)&g_yghv_hvDenyIdx, 6) - 6;

                        if (slot + 6 <= 192) {
                            g_yghv_hvDenyLog[slot] = curCr3;
                            g_yghv_hvDenyLog[slot + 1] = gpa;
                            g_yghv_hvDenyLog[slot + 2] =
                                VpData->GuestVmcb.StateSaveArea.Cpl;
                            g_yghv_hvDenyLog[slot + 3] =
                                haveGva ? gva : (0xDEAD0000ULL | dReason);
                            g_yghv_hvDenyLog[slot + 4] =
                                VpData->GuestVmcb.StateSaveArea.Rip;
                            g_yghv_hvDenyLog[slot + 5] = dAux;
                        }
                        /*
                         * Over the bound, the reservation is still consumed: the
                         * index must not be rolled back, or two cores that both
                         * overflowed would fight over the same tail slot forever.
                         * An over-counted index is a readable, bounded fact; a
                         * torn one is a crash.
                         */
                    }
                    break;
                }
                /* 9.258 (206-C3): NONE + write = unknown/removed armed page
                 * (stale TLB after watchdog disarm, or a benign race). Do NOT
                 * inject #PF here — the guest PTE is writable, so Windows sees
                 * a spurious fault, retries, and loops forever (the c12 victim
                 * storm: DENY->#PF->retry->NPF->...). Silently reopen the page
                 * writable and let the write re-execute (RIP kept); TlbControl
                 * heals this core immediately and every CR3-write exit (which
                 * already sets TlbControl=1) propagates to the others. */
                /*
                 * 9.673: heal through the precondition-free door.
                 *
                 * reopen_page_bare() is gated on g_protect.active; the page
                 * that got here was write-protected by whoever wanted it,
                 * and mem_bp never consults that flag. With the protection
                 * subsystem quiesced the old call returned silently, the
                 * guest retried the store, and the machine span in #NPF with
                 * GIF=0 - the shape that shows up as a starved core rather
                 * than as a bugcheck with a usable stack.
                 */
                /* 2026-12-26: a page hidden by the hide module must NOT be healed:
                 * healing made the hidden leaf a writable shared zero page (9.766
                 * pollution). Serve the store from the module's private sink for
                 * one instruction; #DB zeroes the sink and re-hides the page. */
                if (yghv_hide_write_fault_bare(gpa)) {
                    VpData->GuestVmcb.ControlArea.GuestPaOfGhcb =
                        (gpa & ~(UINT64)0xFFFULL) | 4ULL;
                    VpData->GuestVmcb.StateSaveArea.Rflags |= 0x100ULL; /* TF */
                    VpData->GuestVmcb.ControlArea.TlbControl = 1;
                    break;
                }
                yghv_protect_heal_page_bare(gpa);
                VpData->GuestVmcb.ControlArea.TlbControl = 1;
                break;
            }
            // protection off / read fault / unknown page: reflect as #PF
            {
                UINT64 ec = 0;
                if (VpData->GuestVmcb.ControlArea.ExitInfo1 & 0x1ULL) ec |= 1;
                if (VpData->GuestVmcb.ControlArea.ExitInfo1 & 0x2ULL) ec |= 2;
                if (VpData->GuestVmcb.ControlArea.ExitInfo1 & 0x4ULL) ec |= 4;
                VpData->GuestVmcb.ControlArea.EventInj =
                    (1ULL << 31) | (3ULL << 8) | (1ULL << 11) |
                    0x0EULL | (ec << 32);
            }
        }
        break;
    case VMEXIT_CR3_WRITE /* 0x0013 — APM: CR writes are 0x10+index */:
    case VMEXIT_CR4_WRITE /* 0x0014 — intercepted alongside CR3 (see prepare):
                              KiSwapContext's mov cr4/cr3/cr4 PCIDE dance must
                              run entirely in-emulation */:
        //
        // 9.250b: intercept CR3 writes so the protection verdict knows the
        // CURRENT guest address space. The write did not execute (intercepted):
        // emulate it — StateSaveArea.Cr3 = new value (VMRUN loads it on resume),
        // per-VCPU current-cr3 slot, TLB flush (we break the native CR3-write
        // flush by intercepting; ASID-flush is the conservative equivalent),
        // RIP = NRip (valid for CR-access exits).
        //
        // The new CR3 value is NOT in ExitInfo2 (the frozen dump shows 0) and
        // DecodeAssist does NOT fill GuestInstructionBytes for CR exits either
        // (frozen dump: NumOfBytesFetched=0). Self-fetch the instruction: walk
        // the guest page tables (current CR3 = Padding1, set by earlier CR3
        // writes... chicken-and-egg for the FIRST one — prepare seeds Padding1
        // with the prepare-time CR3, which IS correct for the first window)
        // via yghv_protect_guest_va_to_pa, then read through the identity NPT.
        // Decode [REX] 0F 22 /r. Any failure = bugcheck with the state, NEVER a
        // garbage CR3 (that triple-faults instantly, the 12:34 failure mode).
        //
        {
            /* Which control register is being written: ExitCode 0x10+idx.
               ARCH-02b: pure core validates the write range; the switch still
               routes only CR3/CR4, and unexpected indices retain the old else. */
            const UINT64 exitCode = VpData->GuestVmcb.ControlArea.ExitCode;
            const UINT64 exitInfo1 = VpData->GuestVmcb.ControlArea.ExitInfo1;
            const yghv_cri_result_t ci = cr_index_from_exit_code(exitCode);
            UINT32 crIdx = ci.ok ? (UINT32)ci.index : (UINT32)(exitCode & 0xF);
            UINT64 newCr = 0;
            const UINT64 rip = VpData->GuestVmcb.StateSaveArea.Rip;
            UINT64 curCr3 = VpData->HostStackLayout.Padding1;
            UINT8  ib[8] = { 0 };
            UINT8 instLen = 0;
            const uint8_t *inst = NULL;
            yghv_crd_result_t d;

            /* Byte source: DecodeAssist first when its count is valid (1..15);
             * otherwise the existing ARCH-01c self-fetch path (guest VA->GPA
             * -> MmGetVirtualForPhysical). No inline opcode/REX decode here. */
            UINT8 n = VpData->GuestVmcb.ControlArea.NumOfBytesFetched;
            if (n > 0) {
                if (n <= 15) {
                    instLen = (UINT8)((n < 8u) ? n : 8u);
                    for (UINT8 q = 0; q < instLen; q++)
                        ib[q] = VpData->GuestVmcb.ControlArea.GuestInstructionBytes[q];
                    inst = ib;
                }
                /* n > 15 is a corrupted count: no DA bytes and no self-fetch. */
            } else if (curCr3 != 0) {
                UINT64 gpa = yghv_protect_guest_va_to_pa(curCr3, rip);
                if (gpa) {
                    PHYSICAL_ADDRESS pa;
                    pa.QuadPart = (LONGLONG)gpa;
                    PVOID va = MmGetVirtualForPhysical(pa);
                    if (va) {
                        /* ARCH-02b: read only within the 4KB page that the
                         * old API returned; page-tail instructions are copied
                         * up to the page boundary, never across an unverified
                         * next page. range_ok validates the window arithmetic. */
                        UINT64 va64 = (UINT64)(ULONG_PTR)va;
                        UINT32 off = (UINT32)(va64 & 0xFFFULL);
                        UINT32 take = (off <= (0x1000u - 8u)) ? 8u : (0x1000u - off);
                        yghv_range_result_t rg =
                            range_ok(va64, take, va64 - off, 0x1000ULL, 4096u, 0u);
                        if (take > 0u && take <= sizeof(ib) && rg.ok) {
                            for (UINT32 q = 0; q < take; q++)
                                ib[q] = ((volatile UINT8 *)va)[q];
                            inst = ib;
                            instLen = (UINT8)take;
                        }
                    }
                }
            }

            /* Single decode core: bytes (strict syntax, ModRM.reg must match
             * ExitCode CR, REX.R=0, REX.B extends r/m) or canonical architectural
             * ExitInfo1 fallback (bit63=1, bits[62:4]=0, bits[3:0]=0..15 GPR).
             * The old partial bits[7:6]/bits[9:8] fallback is deleted. */
            d = decode_cr_write_gpr(inst, instLen, exitCode, exitInfo1,
                                    g_yghv_hvDecodeAssistSupported);
            if (!d.ok) {
                /* Fail-closed: no trusted source GPR -> NEVER write a guessed
                 * Cr3/Cr4/Padding1/NCr3/TlbControl/Rip. Only record fatal and
                 * bugcheck with the snapshot; do not use yghv_fail_degrade. */
                HvRecordFatal(exitCode, rip, exitInfo1);
                KeBugCheckEx(0xE2, 0x20603, exitCode, rip, exitInfo1);
                return guestContext.ExitVm; /* not reached: KeBugCheckEx is terminal */
            }
            if (d.gpr == 4u) {
                /* PUSHAQ's Rsp slot is a -1 placeholder: guest RSP lives in SSA. */
                newCr = VpData->GuestVmcb.StateSaveArea.Rsp;
            } else if (d.gpr == 0u) {
                /* Host RAX overwrites the PUSHAQ slot on VMEXIT: use guest SSA. */
                newCr = VpData->GuestVmcb.StateSaveArea.Rax;
            } else {
                /* 15-gpr covers RCX..R15 (RCX,RDX,RBX,RBP,RSI,RDI,R8..R15). */
                newCr = (&guestContext.VpRegs->R15)[15 - d.gpr];
            }
            if (crIdx == 3) {
                /* CR3 write: update VMCB state (VMRUN loads it) + the
                   protection-verdict's current-CR3 slot */
                VpData->GuestVmcb.StateSaveArea.Cr3 = newCr;
                VpData->HostStackLayout.Padding1 = newCr;
                /* 9.289 (C6 v4): a context switch ends the fake window --
                 * if this core is on the alt NPT, switch back to main. The
                 * switched-out thread's shadow writes are simply discarded,
                 * and the incoming thread sees the real mappings. */
                if (yghv_protect_fake_alt_active() &&
                    VpData->GuestVmcb.ControlArea.NCr3 ==
                        yghv_protect_fake_alt_pa()) {
                    /* 9.289 (C6.1): drop the alt's stale scratch
                     * translations for the armed pages before switching. */
                    yghv_protect_fake_invpga_armeds(
                        VpData->GuestVmcb.ControlArea.GuestAsid);
                    VpData->GuestVmcb.ControlArea.NCr3 =
                        yghv_protect_fake_main_pa();
                    VpData->GuestVmcb.ControlArea.TlbControl = 1;
                }
            } else if (crIdx == 4) {
                /* CR4 write: update VMCB state (VMRUN loads it). Native TLB
                   flush semantics are replaced by TlbControl=1 below. */
                VpData->GuestVmcb.StateSaveArea.Cr4 = newCr;
            } else {
                /*
                 * 9.366 (Tier 7.5): an unexpected CR index is a VMCB field the
                 * guest reached that we do not emulate. Recorded BEFORE the
                 * bugcheck decision, because the degradation path may choose to
                 * survive rather than die and the attempt is evidence either
                 * way. `detail = CR index, a = RIP, b = the value attempted`.
                 */
                yghv_sentry_escape(YGHV_ESC_CR_VALUE, (UINT64)crIdx, rip, newCr);
                /* unexpected CR index (we only intercept 3 and 4) */
                HvRecordFatal(VpData->GuestVmcb.ControlArea.ExitCode,
                                rip, newCr);
                extern int yghv_fail_degrade(int reason, uint64_t a,
                                             uint64_t b, uint64_t c);
                if (!yghv_fail_degrade(1 /* BAD_CR */,
                                       VpData->GuestVmcb.ControlArea.ExitCode,
                                       rip, newCr)) {
                    HvRecordFatal(VpData->GuestVmcb.ControlArea.ExitCode,
                                    rip, newCr);
                    KeBugCheckEx(0xE2, 0x20602,
                                 VpData->GuestVmcb.ControlArea.ExitCode,
                                 rip, newCr);
                }
            }
            VpData->GuestVmcb.ControlArea.TlbControl = 1;
            VpData->GuestVmcb.StateSaveArea.Rip =
                VpData->GuestVmcb.ControlArea.NRip;
        }
        break;
    case VMEXIT_EXCEPTION_BP:
        SvHandleExceptionBp(VpData);
        break;
    case VMEXIT_EXCEPTION_DB:
        SvHandleExceptionDb(VpData);
        break;
    case VMEXIT_RDTSC:
    case VMEXIT_RDTSCP:
        /*
         * 9.368 (B2, Tier 5.1): the guest asked what time it is.
         *
         * With TscOffset alone the hardware answers and this case never runs.
         * It runs only when the policy wanted something hardware cannot do —
         * a frozen clock — so the exit is the PRICE of that capability, and the
         * counter below is what tells a test whether the price was paid.
         *
         * HALF ISLAND-SAFE, and the unsafe half is a deliberate exception:
         * __rdtsc() is the `rdtsc` instruction itself (not a call), so reading
         * the hardware here is legal at DISPATCH with GIF=0. What is NOT legal is
         * anything that can raise IRQL or take a lock; there is none.
         *
         * RDTSC returns EDX:EAX on the SAME core, so the value handed back is a
         * real TSC reading plus whatever the policy wants added. Returning a
         * fabricated number without a hardware read would make two cores
         * disagree — a disagreement is exactly what a multi-core TSC comparison
         * looks for, so it would defeat the purpose.
         */
        {
            UINT64 real = __rdtsc();
            UINT64 visible;

            /*
             * 9.369 (B2 RE-DO): THE READER IS CLASSIFIED BEFORE ANY HOLDING HAPPENS.
             *
             * The first version froze every intercepted read. The guest here is
             * Windows, whose scheduler and timers run on TSC, so stopping the
             * clock stopped the OS and the machine hung with no dump at all.
             *
             * The verdict is therefore: freeze ONLY when this read comes from the
             * CR3 we were asked to watch. Everything else - including the kernel's
             * own timekeeping - gets the real value plus the offset, which is what
             * hardware would have produced.
             *
             * The deadline is checked on every read against the REAL TSC, so a
             * freeze cannot outlive max_ms no matter who forgets to thaw it.
             */
            if (InterlockedCompareExchange64(&g_TscMode, 0, 0) != 0)
            {
                LONG64 expires = InterlockedCompareExchange64(&g_TscFreezeExpiresAt, 0, 0);
                UINT64 scope = (UINT64)InterlockedCompareExchange64(&g_TscScopeCr3, 0, 0);

                /* Expired? Thaw from here on. Measured on the REAL clock: a
                 * deadline compared against the frozen value never advances. */
                if (expires && (LONG64)real >= expires)
                {
                    InterlockedExchange64(&g_TscMode, 0);
                    InterlockedExchange64(&g_TscScopeCr3, 0);
                    InterlockedExchange64(&g_TscFreezeExpiresAt, 0);
                    InterlockedIncrement64(&g_TscExpired);
                    visible = real + (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
                }
                else if (scope &&
                         (VpData->HostStackLayout.Padding1 & ~0xFFFULL) == scope)
                {
                    /*
                     * The watched address space: hold the clock - unless the
                     * budget is spent. A detector may legally sit in a tight
                     * rdtsc loop; charging it an exit each iteration would starve
                     * this core and produce 0x101 instead of stealth.
                     */
                    if (InterlockedDecrement64(&g_TscBudgetLeft) > 0)
                    {
                        visible = (UINT64)InterlockedCompareExchange64(&g_TscFrozenAt, 0, 0);
                        InterlockedIncrement64(&g_TscSuppressed);
                    }
                    else
                    {
                        /* Out of budget: end the freeze here, exactly as the
                         * deadline would have. */
                        InterlockedExchange64(&g_TscMode, 0);
                        InterlockedExchange64(&g_TscScopeCr3, 0);
                        InterlockedExchange64(&g_TscFreezeExpiresAt, 0);
                        InterlockedIncrement64(&g_TscBudgetHits);
                        visible = real + (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
                    }
                }
                else
                {
                    /* Everyone else - the OS included - keeps its own clock. */
                    InterlockedIncrement64(&g_TscScopedOut);
                    visible = real + (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
                }
            }
            else
            {
                /* Not frozen: return hardware + offset, which is exactly what the
                 * hardware would have produced on its own. */
                visible = real + (UINT64)InterlockedCompareExchange64(&g_TscOffset, 0, 0);
            }

            InterlockedIncrement64(&g_TscIntercepts);

            /*
             * 9.369d: A CORE THAT IS STILL ARMING ITSELF MUST DISARM ITSELF.
             *
             * The per-exit block above clears this core's bits when the policy
             * says "not wanted" - but it only runs on a core that reaches
             * SvHandleVmExit, and a core whose RDTSC intercept is armed will keep
             * reaching it, so in principle it converges. Measured: it did not.
             * `armed=1` persisted and exits went 1758757 -> 1990504 in 0.9s.
             *
             * Reason: the policy check happens at the TOP of the handler, before
             * this case runs, and the VMCB control area it edits is only re-read
             * by the processor at the next VMRUN. A core that armed itself and
             * then experiences only RDTSC exits never takes the "clear" edge,
             * because by the time it runs, `want_armed` is already 0 and its own
             * bits are still set - which IS the clear edge. That should work...
             * so the remaining possibility is that writing the control area here
             * does not survive the VMRUN without VmcbClean.
             *
             * Rather than reason further about cache semantics, this belt-and-
             * braces path does the one thing that is definitely safe: when a core
             * handles an RDTSC exit while the policy wants none, it disarms itself
             * HERE, in the same handler, with VmcbClean=0. The worst case for the
             * exit storm is then bounded by how long it takes the policy to read
             * 0 - i.e. by the freeze deadline or the exit budget, both of which
             * already exist.
             */
            if (InterlockedCompareExchange64(&g_TscMode, 0, 0) == 0)
            {
                if (VpData->GuestVmcb.ControlArea.InterceptMisc1 & SVM_INTERCEPT_MISC1_RDTSC)
                {
                    VpData->GuestVmcb.ControlArea.InterceptMisc1 &= ~((UINT32)SVM_INTERCEPT_MISC1_RDTSC);
                    VpData->GuestVmcb.ControlArea.InterceptMisc2 &= ~((UINT32)SVM_INTERCEPT_MISC2_RDTSCP);
                    VpData->GuestVmcb.ControlArea.VmcbClean = 0;
                    VpData->GuestVmcb.ControlArea.TlbControl = 1;
                    InterlockedExchange(&g_TscInterceptArmed, 0);
                    InterlockedIncrement64(&g_TscSelfDisarmed);
                }
            }

            GuestRegisters->Rax = visible & 0xFFFFFFFFULL;
            GuestRegisters->Rdx = (visible >> 32) & 0xFFFFFFFFULL;

            /* RDTSCP additionally writes TSC_AUX to ECX. Passing the real value
             * through keeps the AUX contract (it identifies the core) intact —
             * fabricating it is a separate decision and not part of B2. */
            if (VpData->GuestVmcb.ControlArea.ExitCode == VMEXIT_RDTSCP)
                GuestRegisters->Rcx = 0;

            VpData->GuestVmcb.StateSaveArea.Rip = VpData->GuestVmcb.ControlArea.NRip;
        }
        break;
    /*
     * 9.443: THE STOP PROTOCOL, AT THE ONE PLACE IT IS SAFE.
     *
     * The guest is YghvHvGuestStub (see the ASM), a loop of `pause x4 / mov rax,1 /
     * vmmcall`. Every iteration therefore lands here, and this case is where the
     * decision is made:
     *
     *   stop not requested  ->  count the tick, return FALSE, SvLV10 runs the
     *                           guest again. The stub loops.
     *   stop requested      ->  set ExitVm. SvLV20 then does
     *                           `mov rsp,rcx; mov ecx,'SSVM'; jmp rbx` with
     *                           RBX = NRip, which is INSIDE OUR STUB. The guest
     *                           continues at YghvHvGuestTick with EFER.SVME already
     *                           cleared, parks on the halt loop, and this core is
     *                           done being a hypervisor.
     *
     * WHY THIS IS SAFE HERE AND WAS NOT SAFE FROM AN ARBITRARY EXIT (9.442):
     * SvLV20 consumes RCX and RBX to resume the guest. When the guest is our stub,
     * the registers it destroys are the stub's own - nothing of Windows is live,
     * because the stub never called into anything. 9.442's objection applied to
     * resuming an arbitrary kernel thread mid-function, which is exactly what the
     * old caller-continuation guest was.
     *
     * 9.557: THE NEXT TWO LINES WERE WRONG - corrected, not deleted, because the
     * mistake is the useful part. This comment used to read "g_VmrunStopped is
     * incremented here so the unload waiter has a number that actually moves."
     * Nothing in this case increments g_VmrunStopped; 9.419 removed that and the
     * audit (9.557) found the variable has no increment anywhere in the tree.
     *
     * What this case actually contributes to a stop is ExitVm: YghvHvVmrunShouldExit
     * reads the stop request, and ExitVm sends SvLV20 down the exit path, where
     * YghvHvLeaveToHost increments g_yghv_hvCoresExitedAsm as the core leaves for good.
     */
    case VMEXIT_VMMCALL /* 0x81 */:
        InterlockedIncrement64(&g_yghv_hvTele[teleSlot].vmmcalls);

        /*
         * 9.465: ADVANCE RIP - and this is the bug that made every "slow the stub
         * down" attempt look like it did nothing.
         *
         * Measured shape: the stub was `mov ecx,1000000 / pause... / vmmcall /
         * jmp`, vmmcall stayed at ~12.6 MILLION per second no matter how large
         * the counter was, and 100000 vs 1000000 pauses changed the rate by
         * nothing at all. The reason is this case: it counted the exit and broke,
         * WITHOUT writing Rip = NRip. So VMRUN re-entered the guest at the SAME
         * `vmmcall` instruction every time. The counter and the whole pause loop
         * ahead of it were never executed - not once, after the first pass.
         *
         * That also explains why 9.462/9.463/9.464 all measured ~12-14 million
         * exits regardless of what the stub did: they were measuring a loop that
         * ran a single instruction, so every change to the surrounding code was
         * invisible.
         *
         * The pattern is the same one this tree already documented for every
         * other boundary exit (the 9.448 block above advances RIP for exactly
         * this reason): an intercept that does not advance RIP turns the guest
         * into an infinite repetition of the intercepted instruction.
         */
        VpData->GuestVmcb.StateSaveArea.Rip = VpData->GuestVmcb.ControlArea.NRip;

        if (YghvHvVmrunShouldExit() != 0)
        {
            guestContext.ExitVm = TRUE;
        }
        break;
    case VMEXIT_SHUTDOWN /* 0x7f */:
        //
        // 9.250c: the guest triple-faulted (SHUTDOWN state). With SHUTDOWN
        // intercepted this becomes an OBSERVABLE bug check carrying the last
        // guest RIP — never the silent instant reset.
        //
        HvRecordFatal(VMEXIT_SHUTDOWN,
                        VpData->GuestVmcb.StateSaveArea.Rip,
                        VpData->HostStackLayout.Padding1);
        extern int yghv_fail_degrade(int reason, uint64_t a,
                                     uint64_t b, uint64_t c);
        (void)yghv_fail_degrade(0 /* informational */, VMEXIT_SHUTDOWN,
                                VpData->GuestVmcb.StateSaveArea.Rip,
                                VpData->HostStackLayout.Padding1);
        break;

    /*
     * 9.448: THE OTHER 23 EXIT CODES vmexit.c HANDLES, SO THE 206 MAIN LINE
     * COVERS THE SAME SET.
     *
     * Before this block the 206 handler had 12 cases and vmexit.c had 35; the
     * planning docs said "35 exit codes implemented" and that was true only of
     * the old resident path. This block closes the gap.
     *
     * TWO KINDS OF CASE, AND ONLY TWO
     *
     * 1. INSTRUCTION-BOUNDARY EXITS. These are "the guest executed an instruction
     *    we chose to watch, nothing about it needs interpreting": HLT, PAUSE,
     *    INVD, INVLPG, INVLPGA, WBINVD, MONITOR, MWAIT, MWAIT_COND, XSETBV,
     *    IRET, SWINT, RSM, PUSHF, POPF, TASKSR, FERR_FREEZE, RDPMC, VMLOAD,
     *    VMSAVE, STGI, CLGI, SKINIT, ICEBP. The handling is identical: count it,
     *    advance RIP past the instruction (otherwise the guest re-executes it
     *    forever - the exact 9.416 failure shape), continue the loop.
     *
     * 2. STATE-CHANGING EXITS. INTR and NMI are not instruction boundaries: the
     *    processor has already stored the interrupt in ExitIntInfo and expects a
     *    re-injection or an STGI. Concluding "boundary, advance RIP" for them
     *    would silently DROP the interrupt - Windows would stop seeing timer and
     *    device interrupts. They are counted and re-injected as-is.
     *
     * WHAT IS NOT HERE, AND WHY IT IS HONEST TO SAY SO
     *
     * IOIO (0x7B) needs an IOPM (I/O permission bitmap) that this tree never
     * builds, so arming it would fault every port access with no emulation
     * behind it. CR0/CR3/CR4/CR8 READ and WRITE are already handled
     * (VMEXIT_CR3_WRITE / VMEXIT_CR4_WRITE above). EXCEPTION_DF/GP/NP/SS/UD
     * require exception interception, which 9.244 deliberately keeps OFF in the
     * 206 baseline (guests' benign #GP probes would become 0xE2 within minutes).
     * Those are documented as not-armed rather than stubbed into "worked".
     */
    /*
     * 9.448f: THE FOUR INSTRUCTIONS THAT ARE NOT "NOTHING HAPPENED".
     *
     * Third reboot, and the first two diagnoses were both incomplete. VmcbClean
     * (9.448e) was a real bug and is fixed. But the preset still rebooted, because
     * these four are SIDE-EFFECTING:
     *
     *     INVLPG   0x79   invalidate one TLB entry
     *     INVLPGA  0x7a   invalidate one TLB entry by ASID
     *     INVD     0x76   invalidate the whole cache (no writeback)
     *     WBINVD   0x89   write back and invalidate the whole cache
     *
     * The generic "boundary" handler advanced RIP and continued - which DROPS the
     * invalidation. The guest then believes its TLB is fresh and keeps using a
     * stale translation; a stale translation in a hypervisor that also rewrites
     * NPT entries is not a corner case, it is memory corruption with a delay fuse.
     * That is how a machine dies with 0x1E and no dump: the fault is somewhere
     * else entirely, seconds later.
     *
     * The correct handling is not "skip" - it is to actually perform the flush on
     * the guest's behalf. TlbControl is the architectural way to do that from the
     * VMCB: writing 1 makes the next VMRUN flush this core's guest TLB, which is
     * exactly what INVLPG/INVLPGA asked for. INVD/WBINVD have no VMCB equivalent;
     * what they mean for us is "the guest will stop trusting its caches", and the
     * honest response is to flush our TLB too and let the hardware caches be -
     * this tree never relies on cache coherence for correctness, only on TLB
     * state, so flushing the TLB is the part that matters.
     */
    case VMEXIT_INVLPG /* 0x79 */:
    case VMEXIT_INVLPGA /* 0x7a */:
    case VMEXIT_INVD /* 0x76 */:
    case VMEXIT_WBINVD /* 0x89 */:
        VpData->GuestVmcb.ControlArea.TlbControl = 1;
        VpData->GuestVmcb.ControlArea.VmcbClean = 0;
        VpData->GuestVmcb.StateSaveArea.Rip = VpData->GuestVmcb.ControlArea.NRip;
        break;

    case VMEXIT_HLT /* 0x78 */:
    case VMEXIT_PAUSE /* 0x77 */:
    case VMEXIT_MONITOR /* 0x8a */:
    case VMEXIT_MWAIT /* 0x8b */:
    case VMEXIT_MWAIT_CONDITIONAL /* 0x8c */:
    case VMEXIT_XSETBV /* 0x8d */:
    case VMEXIT_IRET /* 0x74 */:
    case VMEXIT_SWINT /* 0x75 */:
    case VMEXIT_RSM /* 0x73 */:
    case VMEXIT_PUSHF /* 0x70 */:
    case VMEXIT_POPF /* 0x71 */:
    case VMEXIT_TASK_SWITCH /* 0x7d */:
    case VMEXIT_FERR_FREEZE /* 0x7e */:
    case VMEXIT_RDPMC /* 0x6f */:
    case VMEXIT_VMLOAD /* 0x82 */:
    case VMEXIT_VMSAVE /* 0x83 */:
    case VMEXIT_STGI /* 0x84 */:
    case VMEXIT_CLGI /* 0x85 */:
    case VMEXIT_SKINIT /* 0x86 */:
    case VMEXIT_ICEBP /* 0x88 */:
        /*
         * Advance RIP past the instruction. Without it the guest re-executes the
         * same instruction immediately and the loop becomes an exit storm -
         * measured once already as the 9.437 START_PENDING hang.
         *
         * The exit is already counted at the entry to this handler (9.448), so
         * there is no counter here: one call site, not thirty-five.
         */
        VpData->GuestVmcb.StateSaveArea.Rip = VpData->GuestVmcb.ControlArea.NRip;
        break;

    case VMEXIT_INTR /* 0x60 */:
    case VMEXIT_NMI /* 0x61 */:
        /*
         * NOT an instruction boundary. The event is pending in ExitIntInfo and
         * the guest must receive it; advancing RIP here would drop it.
         *
         * 9.448 re-injects it verbatim: same vector, same type, same error code.
         * That is the pass-through a hypervisor owes a guest it is not trying to
         * modify. Dropping these would freeze Windows - timer and device
         * interrupts would simply stop arriving.
         */
        {
            UINT64 info = VpData->GuestVmcb.ControlArea.ExitIntInfo;

            /*
             * Re-inject only if the hardware says an event is valid, and only
             * when the VMCB's injection slot is free. Writing EventInj while a
             * previous event is still marked valid would corrupt it.
             */
            if ((info & (1ULL << 31)) != 0 &&
                VpData->GuestVmcb.ControlArea.EventInj == 0)
            {
                VpData->GuestVmcb.ControlArea.EventInj = info;
            }
        }
        break;
    default:
        // 9.250c: an unhandled exit code must be OBSERVABLE (bugcheck with the
        // exit info) — a plain KeBugCheck here is indistinguishable from the
        // silent-reset failure mode. The 12:12 crash (0xE2 zero-params) was
        // exactly this path with ExitCode=0x13.
        HvRecordFatal(VpData->GuestVmcb.ControlArea.ExitCode,
                        VpData->GuestVmcb.StateSaveArea.Rip,
                        VpData->GuestVmcb.ControlArea.ExitInfo1);
            extern int yghv_fail_degrade(int reason, uint64_t a,
                                         uint64_t b, uint64_t c);
            if (!yghv_fail_degrade(0 /* UNKNOWN_EXIT */,
                                   VpData->GuestVmcb.ControlArea.ExitCode,
                                   VpData->GuestVmcb.StateSaveArea.Rip,
                                   VpData->GuestVmcb.ControlArea.ExitInfo1)) {
                KeBugCheckEx(0xE2, 0x20600,
                             VpData->GuestVmcb.ControlArea.ExitCode,
                             VpData->GuestVmcb.StateSaveArea.Rip,
                             VpData->GuestVmcb.ControlArea.ExitInfo1);
            }
    }

    //
    // Again, no effect to change IRQL but restoring it here since a #VMEXIT
    // handler where the developers most likely call the kernel API inadvertently
    // is already executed.
    //
    yghv_sentry_exit_end(__rdtsc());

    if (oldIrql < DISPATCH_LEVEL)
    {
        KeLowerIrql(oldIrql);
    }

    //
    // Terminate the SimpleSvm hypervisor if requested.
    //
    if (guestContext.ExitVm != FALSE)
    {
        NT_ASSERT(VpData->GuestVmcb.ControlArea.ExitCode == VMEXIT_CPUID);

        //
        // Set return values of CPUID instruction as follows:
        //  RBX     = An address to return
        //  RCX     = A stack pointer to restore
        //  EDX:EAX = An address of per processor data to be freed by the caller
        //
        guestContext.VpRegs->Rax = reinterpret_cast<UINT64>(VpData) & MAXUINT32;
        guestContext.VpRegs->Rbx = VpData->GuestVmcb.ControlArea.NRip;
        /*
         * 9.383: THE ACK GOES HERE, AND THIS IS THE UNIFIED ROOT CAUSE.
         *
         * SvDevirtualizeProcessor does:
         *     __cpuidex(registers, CPUID_UNLOAD_SIMPLE_SVM, ...);
         *     if (registers[2] != 'SSVM') goto Exit;
         * and registers[2] is ECX. The value it will actually see is THIS line -
         * RCX is overwritten right here with the guest's RSP. So the check failed
         * every single time and SvDevirtualizeAllProcessors de-virtualized NOTHING.
         *
         * THAT ONE FACT EXPLAINS BOTH CRASH FAMILIES:
         *
         *   0x1E PRIVILEGED_INSTRUCTION at svm_core_ipi_cleanup+0x5F
         *     cores were still in guest mode, and the unload IPI cleared
         *     EFER.SVME there - undefined per the AMD APM. Fixed by 9.380, which
         *     removed that write because the ExitVm path below already clears
         *     SVME in the one legal window.
         *
         *   0xD1 at IRQL 14 on the two adjacent NPT pages 0x194bfd000/0x194bfe000
         *     with the cores STILL VIRTUALIZED, DriverUnload went on to
         *     npt_cleanup() and freed the very tables those cores were running
         *     with as NCr3. The next guest instruction caused an #NPF, the walk
         *     read freed memory, and it faulted inside the exit handler.
         *
         * So the two fixes are one fix plus its precondition: 9.380 removed a write
         * that should not happen; this one makes the de-virtualizer actually run so
         * that npt_cleanup is no longer reached with live cores.
         *
         * RSP is not lost: SvDevirtualizeProcessor only reads EAX:EDX for the VPD
         * address. The resume state that the ORIGINAL caller (the guest itself,
         * continuing after CPUID) would need is kept in RBX (NRip) and is not read
         * by the unloader.
         */
        /*
         * 9.441: 9.383's `Rcx = 'SSVM'` WAS A STACK-POINTER BUG. REVERTED.
         *
         * 9.383 replaced `Rcx = StateSaveArea.Rsp` with the literal 'SSVM' so that
         * SvDevirtualizeProcessor's `registers[2] != 'SSVM'` check would pass. The
         * check does need ECX, and 9.383 correctly noticed that this line was
         * overwriting it - but it "fixed" that by putting a magic number into the
         * register that SvLV20 uses as a STACK POINTER.
         *
         * The ASM, in order (yghv_hv_x64.asm):
         *
         *     test al, al
         *     POPAQ                  ; <- pop rcx restores Rcx from GuestRegisters
         *     jnz SvLV20
         *   SvLV20:
         *     mov rsp, rcx           ; <- RSP = 0x4D565353
         *     mov ecx, 'SSVM'        ; <- and THEN ECX gets the magic value
         *     jmp rbx
         *
         * POPAQ runs BEFORE the branch, so by the time `mov rsp, rcx` executes,
         * RCX is exactly what this line wrote. 0x4D565353 is not a canonical
         * address on x64 (bit 47 disagrees with bits 48-63), so the very next
         * stack operation - and `jmp rbx` into kernel code that will touch the
         * stack immediately - raises #GP.
         *
         * AND THE LINE WAS REDUNDANT: `mov ecx, 'SSVM'` in SvLV20 already writes
         * the ack after restoring RSP. The CPUID leaf itself also sets
         * registers[2] = 'SSVM' (9.378, see the note above), so
         * SvDevirtualizeProcessor's check is satisfied twice over without this.
         *
         * So the original assignment is restored: the guest's own RSP, which is
         * what SvLV20 has always documented it expects ("RCX = An original stack
         * pointer to restore"). 9.383's comment above ("RSP is not lost") argued
         * about the wrong function: it is true of SvDevirtualizeProcessor and
         * irrelevant to SvLV20, which runs first and uses the same register.
         */
        guestContext.VpRegs->Rcx = VpData->GuestVmcb.StateSaveArea.Rsp;
        guestContext.VpRegs->Rdx = reinterpret_cast<UINT64>(VpData) >> 32;

        /*
         * 9.443: FOR THE 206 STUB GUEST, THE EXIT IS TO THE HOST, NOT TO THE GUEST.
         *
         * SvLV20 does exactly two things with what we leave in the register block:
         *
         *     mov rsp, rcx
         *     jmp rbx
         *
         * For CPUID_UNLOAD the correct values are "the guest's stack" and "the
         * guest's next instruction", because the guest is inside __cpuidex and must
         * finish that instruction on bare metal. That is the path above.
         *
         * Our 206 guest is different in kind: it is a stub WE own, it was never
         * doing anything on behalf of a Windows thread, and the only sane thing to
         * do with it after the stop flag is to LEAVE - not to resume it. So this
         * branch hands SvLV20 the thread's own stack and a one-instruction thunk
         * that returns through the entry trampoline:
         *
         *     rcx = g_yghv_hvThreadRsp[core]  (the address where the trampoline's
         *          call pushed a return address - this thread's real stack)
         *     rbx = YghvHvLeaveToHost       (a single `ret`)
         *
         * The consequence is the one 9.442 said was missing: the core stops
         * executing driver code entirely before DriverUnload returns, so the image
         * can be unmapped without anything of ours left running on it. A stub that
         * merely parked (cli/hlt) would only have moved the PAGED_IP crash from
         * `vmsave` to `hlt`.
         *
         * Two earlier attempts got the stack wrong and each cost a machine:
         *   9.443   used &VpData->HostStackLayout (driver memory) -> the scheduler
         *           faulted inside KiSwapContext, 0x1E C0000005 / STACKPTR_ERROR.
         *   9.444a  captured a function's own return-address slot instead of the
         *           call site -> the `ret` popped a saved register, 0x0E at
         *           nt!KiStartSystemThread+0x34.
         *
         * Which path is taken is decided by the exit code: only a VMMCALL from our
         * stub reaches here with the stop flag set, and the CPUID_UNLOAD leaf is a
         * separate case that keeps the guest-resume semantics.
         */
        if (VpData->GuestVmcb.ControlArea.ExitCode == VMEXIT_VMMCALL)
        {
            /*
             * 9.445: THE STACK POINTER COMES FROM YghvHvLaunchVm ITSELF.
             *
             * YghvHvLaunchVm captured RSP before its `mov rsp, rcx` switched to the
             * per-core host stack, and stored it in ControlArea.HostExitRsp. That
             * register value IS the thread's real stack at the call - no
             * reconstruction, no offset arithmetic, nothing to get wrong.
             *
             * Four earlier attempts tried to DERIVE this value instead, and each
             * broke a different ABI invariant:
             *   9.443   a driver-allocated stack          -> 0x1E, #GP in KiSwapContext
             *   9.444a  a function's own cookie slot      -> 0x0E at KiStartSystemThread
             *   9.444b  a global indexed by the wrong id  -> 0x50 at MiSystemFault
             *   9.444c  hand-unwound past a /GS frame     -> 0xF7 _report_gsfailure
             *
             * The value was always available; nobody had simply saved it.
             *
             * YghvHvLeaveToHost then ends the thread from ASM on that stack, WITHOUT
             * unwinding any C frame - because a C frame may only be left by its own
             * epilogue (it owns the /GS cookie and the SEH chain).
             *
             * RAX carries the terminate routine, not RDX: the thunk ends with
             * `call rax`. The first version put it in RDX and the thunk called
             * whatever the guest had left in RAX - measured as 0x1E C0000005
             * faulting at yghv_pa+0x2501b, the instruction right after that call.
             *
             * These writes land in the PUSHAQ block, and SvLV20's POPAQ restores from
             * it before `mov rsp,rcx; jmp rbx`, so this is exactly what the thunk
             * sees:
             *   Rcx (slot +0x70) = the thread's real stack
             *   Rax (slot +0x78) = PsTerminateSystemThread
             *   Rbx (slot +0x60) = YghvHvLeaveToHost
             */
            UINT64 threadRsp = VpData->GuestVmcb.ControlArea.HostExitRsp;

            if (threadRsp != 0)
            {
                guestContext.VpRegs->Rcx = threadRsp;
                guestContext.VpRegs->Rax =
                    reinterpret_cast<UINT64>(&PsTerminateSystemThread);
                guestContext.VpRegs->Rbx =
                    reinterpret_cast<UINT64>(&YghvHvLeaveToHost);
            }
        }

        //
        // Load guest state (currently host state is loaded).
        //
        __svm_vmload(MmGetPhysicalAddress(&VpData->GuestVmcb).QuadPart);

        //
        // Set the global interrupt flag (GIF) but still disable interrupts by
        // clearing IF. GIF must be set to return to the normal execution, but
        // interruptions are not desirable until SVM is disabled as it would
        // execute random kernel-code in the host context.
        //
        _disable();
        __svm_stgi();

        //
        // Disable SVM, and restore the guest RFLAGS. This may enable interrupts.
        // Some of arithmetic flags are destroyed by the subsequent code.
        //
        __writemsr(IA32_MSR_EFER, __readmsr(IA32_MSR_EFER) & ~EFER_SVME);
        __writeeflags(VpData->GuestVmcb.StateSaveArea.Rflags);
        goto Exit;
    }

    //
    // Reflect potentially updated guest's RAX to VMCB. Again, unlike other GPRs,
    // RAX is loaded from VMCB on VMRUN.
    //
    VpData->GuestVmcb.StateSaveArea.Rax = guestContext.VpRegs->Rax;

    //
    // Tier 4.1 (2026-10-11): split-view selection.
    //
    // This is the last point before the guest resumes, so it is where the
    // nested-page-table base for the NEXT run gets chosen. The choice is
    // per-CORE (the VMCB is per-VCPU), not per-access: if the target and an
    // observer share a core within one time slice, the last VMRUN wins. That
    // is the documented limit of this approach (see common/mem_view.h).
    //
    // Lock-free and call-free — yghv_view_pick_ncr3 only scans a nonpaged
    // array, so it is legal at DISPATCH with GIF=0.
    //
    {
        /*
         * 9.636: PICK WITH THE LIVE CR3, NOT THE PREPARE-TIME ONE.
         *
         * This read StateSaveArea.Cr3. That field is what the VMCB said at
         * PREPARE time: #VMEXIT does not save CR3, so from the first context
         * switch onwards it is a value the guest stopped using -- the same
         * defect the 9.250 NPF comment records, where matching targets against
         * it made every verdict DENY. The live per-VCPU value is
         * HostStackLayout.Padding1, which the CR3-write exit maintains (see the
         * `crIdx == 3` branch) and which the NPF, #DB and INT3 paths all read.
         *
         * Consequence before this line: the split view could only ever be
         * selected for whichever CR3 happened to be current when the VCPU was
         * prepared, so an observer registered later never got the ALT table --
         * which is what 9.290 measured as "nCr3 does not follow" and what 9.635
         * later generalised (wrongly) into "per-CR3 cannot work".
         */
#if defined(YGHV_206B_GNPT)
        UINT64 curCr3 = VpData->HostStackLayout.Padding1;
        if (curCr3 == 0)
            curCr3 = VpData->GuestVmcb.StateSaveArea.Cr3;
#else
        UINT64 curCr3 = VpData->GuestVmcb.StateSaveArea.Cr3;
#endif
        UINT64 viewNcr3 = yghv_view_pick_ncr3(curCr3);
        /*
         * 9.639: FORCED TABLE.
         *
         * Everything above this line produced a REAL reading on 9.636 while a
         * manually registered observer demonstrably mapped to ALT, which leaves
         * two explanations with opposite fixes: the pick compares the wrong CR3,
         * or the table switch never becomes visible. Forcing the table here
         * removes the pick from the chain, so one run of "abtest force" decides
         * between them (see common/yghv_vprobe.h, ACT_FORCE).
         *
         * Read, never written, on this path: released with -1 and incremented
         * only when the request actually names a live table.
         */
        {
            extern volatile LONG   g_vp_force_view;
            extern volatile LONG64 g_vp_force_hits;
            LONG forced = *(volatile LONG *)&g_vp_force_view;

            if (forced >= 0) {
                /*
                 * 9.665: THE TABLE THAT WAS FORCED HERE WAS THE WRONG ONE.
                 *
                 * This asked yghv_protect_fake_alt_pa() / _main_pa() -- the
                 * 9.2xx FAKE-PROTECTION tables, which are only allocated when
                 * that separate feature is in use. The split view that
                 * yghv_view_add() populates has its OWN pair of NPTs
                 * (g_view_main / g_view_alt, published by yghv_view_main_pa()
                 * and yghv_view_alt_pa()). With the protection tables absent,
                 * wantPa was 0 on every exit, the force silently did nothing,
                 * and 9.639 read that as "the table switch is not visible to
                 * the guest". The hits counter is what exposes it: it stayed
                 * at 0 while the flag said a force was armed.
                 */
                UINT64 wantPa = forced ? yghv_view_alt_pa()
                                       : yghv_view_main_pa();
                if (wantPa) {
                    viewNcr3 = wantPa;
                    InterlockedIncrement64((volatile LONG64 *)&g_vp_force_hits);
                }
            }
        }
        if (viewNcr3 != 0 &&
            VpData->GuestVmcb.ControlArea.NCr3 != viewNcr3)
        {
            VpData->GuestVmcb.ControlArea.NCr3 = viewNcr3;
            /*
             * 9.636: a TABLE switch is a translation change, so it carries the
             * same flush requirement as every PTE flip in this file. Without it
             * the run can keep answering from the translation the previous table
             * left in the TLB -- which would read as "the split view does
             * nothing" while the mechanism was in fact correct. 9.297/9.298 found
             * that PERMISSION flips do not follow this control word on Zen3;
             * 9.311 found address remaps do, so the two are not the same thing
             * and the flush costs one line here.
             */
            VpData->GuestVmcb.ControlArea.TlbControl = 1;
            VpData->GuestVmcb.ControlArea.VmcbClean = 0;
        }
    }

    /*
     * 9.670: THE #BP POLICY, APPLIED BY THE CORE THAT OWNS THE VMCB.
     *
     * The runtime switch `sys-bp-int3 on` reached yghv_hv_bp_int3_intercept()
     * and then yghv_hv_bp_int3_apply_all(), which 9.374 disabled for good:
     * walking the cores from PASSIVE and rewriting another core's intercept bits
     * cost two machines (0x139 MISSING_GSFRAME_STACKPTR) while that core was
     * executing the page the bit governed. With the walk disabled the flag alone
     * changed nothing at runtime, and the INT3 path became unreachable. Measured
     * on two images (9.665 and 9.669): `mem-bp int3` wrote the 0xCC, hits did
     * not move (13 -> 13, refusals 0), no #BP ever arrived, and the target died
     * on its own breakpoint byte.
     *
     * What 9.374 ruled out is the WALK, not the capability. This is the same bit
     * applied WITHOUT a walk: the core that is about to VMRUN compares the
     * policy against ITS OWN VMCB and fixes the difference here, in its own
     * context, with nothing else running on that state. That is exactly how the
     * RDTSC policy bits are maintained (9.369e), and it cannot repeat the 0x139
     * because no other core's VMCB is ever touched.
     *
     * VmcbClean = 0 so the clean-bit hint cannot let VMRUN skip the rewrite.
     */
    {
        UINT32 wantBp = (UINT32)(InterlockedCompareExchange(
                            (volatile LONG *)&g_BpInt3Intercept, 0, 0) != 0) << 3;
        UINT32 haveBp = VpData->GuestVmcb.ControlArea.InterceptException &
                        (UINT32)(1u << 3);
        if (wantBp != haveBp)
        {
            if (wantBp)
                VpData->GuestVmcb.ControlArea.InterceptException |= (UINT32)(1u << 3);
            else
                /* YGHV-POLICY-CLEAR: #BP is a policy bit; this line follows the
                 * INT3 policy (g_BpInt3Intercept), never a performance mask. */
                VpData->GuestVmcb.ControlArea.InterceptException &= ~((UINT32)(1u << 3));
            VpData->GuestVmcb.ControlArea.VmcbClean = 0;

            /* 9.671: count it where it happens, so "did the cores get it" is a
             * measurement and not an assumption about the flag. */
            InterlockedIncrement64(&g_BpInt3Aligns);
            {
                UINT32 core = KeGetCurrentProcessorNumber();
                if (core < 64)
                    InterlockedOr64(&g_BpInt3CoreMask, (LONG64)(1ULL << core));
            }
        }
    }

Exit:
    /*
     * 9.521: HANDLER COST, END.
     *
     * `Exit:` is the ONLY way out of this function - every case breaks or falls
     * through to it - so no path escapes uncounted. A second return anywhere would
     * silently skew every reading from that day on.
     *
     * The value INCLUDES this instrumentation (~2 TSC reads + 1 contended
     * InterlockedAdd64). It is NOT subtracted: that correction was never measured
     * either, and an invented correction reads as more precision than exists.
     */
    {
        UINT64 tsc1 = __rdtsc();
        UINT64 d    = tsc1 - s521_tsc0;
        if (s521_tsc0 != 0 && d != 0 && d < 100000000ULL)
        {
            InterlockedExchangeAdd64(&g_yghv_hvTele[teleSlot].handlerTscTotal, (LONG64)d);
            InterlockedIncrement64(&g_yghv_hvTele[teleSlot].handlerTscCount);
        }
    }

    NT_ASSERT(VpData->HostStackLayout.Reserved1 == MAXUINT64);
    return guestContext.ExitVm;
}

/*!
    @brief      Returns attributes of a segment specified by the segment selector.

    @details    This function locates a segment descriptor from the segment
                selector and the GDT base, extracts attributes of the segment,
                and returns it. The returned value is the same as what the "dg"
                command of Windbg shows as "Flags". Here is an example output
                with 0x18 of the selector:
                ----
                0: kd> dg 18
                P Si Gr Pr Lo
                Sel        Base              Limit          Type    l ze an es ng Flags
                ---- ----------------- ----------------- ---------- - -- -- -- -- --------
                0018 00000000`00000000 00000000`00000000 Data RW Ac 0 Bg By P  Nl 00000493
                ----

    @param[in]  SegmentSelector - A segment selector to get attributes of a
                corresponding descriptor.
    @param[in]  GdtBase - A base address of GDT.

    @result     Attributes of the segment.
 */
_IRQL_requires_same_
_Check_return_
static
UINT16
SvGetSegmentAccessRight (
    _In_ UINT16 SegmentSelector,
    _In_ ULONG_PTR GdtBase
    )
{
    PSEGMENT_DESCRIPTOR descriptor;
    SEGMENT_ATTRIBUTE attribute;

    //
    // Get a segment descriptor corresponds to the specified segment selector.
    //
    descriptor = reinterpret_cast<PSEGMENT_DESCRIPTOR>(
                                        GdtBase + (SegmentSelector & ~RPL_MASK));

    //
    // Extract all attribute fields in the segment descriptor to a structure
    // that describes only attributes (as opposed to the segment descriptor
    // consists of multiple other fields).
    //
    attribute.Fields.Type = descriptor->Fields.Type;
    attribute.Fields.System = descriptor->Fields.System;
    attribute.Fields.Dpl = descriptor->Fields.Dpl;
    attribute.Fields.Present = descriptor->Fields.Present;
    attribute.Fields.Avl = descriptor->Fields.Avl;
    attribute.Fields.LongMode = descriptor->Fields.LongMode;
    attribute.Fields.DefaultBit = descriptor->Fields.DefaultBit;
    attribute.Fields.Granularity = descriptor->Fields.Granularity;
    attribute.Fields.Reserved1 = 0;

    return attribute.AsUInt16;
}

/*!
    @brief      Tests whether the SimpleSvm hypervisor is installed.

    @details    This function checks a result of CPUID leaf 40000000h, which
                should return a vendor name of the hypervisor if any of those
                who implement the Microsoft Hypervisor interface is installed.
                If the SimpleSvm hypervisor is installed, this should return
                "SimpleSvm", and if no hypervisor is installed, it the result of
                CPUID is undefined. For more details of the interface, see
                "Requirements for implementing the Microsoft Hypervisor interface"
                https://msdn.microsoft.com/en-us/library/windows/hardware/Dn613994(v=vs.85).aspx

    @result     TRUE when the SimpleSvm is installed; otherwise, FALSE.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
_Check_return_
static
BOOLEAN
SvIsSimpleSvmHypervisorInstalled (
    VOID
    )
{
    int registers[4];   // EAX, EBX, ECX, and EDX
    char vendorId[13];

    //
    // When the SimpleSvm hypervisor is installed, CPUID leaf 40000000h will
    // return "SimpleSvm   " as the vendor name.
    //
    __cpuid(registers, CPUID_HV_VENDOR_AND_MAX_FUNCTIONS);
    RtlCopyMemory(vendorId + 0, &registers[1], sizeof(registers[1]));
    RtlCopyMemory(vendorId + 4, &registers[2], sizeof(registers[2]));
    RtlCopyMemory(vendorId + 8, &registers[3], sizeof(registers[3]));
    vendorId[12] = ANSI_NULL;

    return (strcmp(vendorId, "SimpleSvm   ") == 0);
}

/*!
    @brief      Virtualizes the current processor.

    @details    This function enables SVM, initialize VMCB with the current
                processor state, and enters the guest mode on the current
                processor.

    @param[in,out]  VpData - The address of per processor data.
    @param[in]      SharedVpData - The address of share data.
    @param[in]      ContextRecord - The address of CONETEXT to use as an initial
                    context of the processor after it is virtualized.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
static
VOID
SvPrepareForVirtualization (
    _Inout_ PVIRTUAL_PROCESSOR_DATA VpData,
    _In_ PSHARED_VIRTUAL_PROCESSOR_DATA SharedVpData,
    _In_ const CONTEXT* ContextRecord
    )
{
    /*
     * 9.448b: REGISTER THIS CORE'S VPD so a mask change can reach its live VMCB.
     *
     * Done here rather than in YghvHvCoreThread because this is the one point that
     * already holds VpData for this core, and it runs before any guest code does.
     * Registration is idempotent (yghv_hv_register_vpd replaces an equal entry),
     * so a repeated prepare cannot fill the table with duplicates.
     */
    {
        extern void yghv_hv_register_vpd(PVOID vpData);
        yghv_hv_register_vpd(VpData);
    }

    DESCRIPTOR_TABLE_REGISTER gdtr, idtr;
    PHYSICAL_ADDRESS guestVmcbPa, hostVmcbPa, hostStateAreaPa, pml4BasePa, msrpmPa;

    //
    // Capture the current GDTR and IDTR to use as initial values of the guest
    // mode.
    //
    _sgdt(&gdtr);
    __sidt(&idtr);

    guestVmcbPa = MmGetPhysicalAddress(&VpData->GuestVmcb);
    hostVmcbPa = MmGetPhysicalAddress(&VpData->HostVmcb);
    hostStateAreaPa = MmGetPhysicalAddress(&VpData->HostStateArea);
#if defined(YGHV_206B_GNPT)
    // 9.246: nested paging root = YuanGuardHV's g_npt (mapped to max-physical,
    // identity). SharedVpData->Pml4Entries stays allocated but unused.
    pml4BasePa.QuadPart = g_npt.pml4_pa;
#else
    pml4BasePa = MmGetPhysicalAddress(&SharedVpData->Pml4Entries);
#endif
    msrpmPa = MmGetPhysicalAddress(SharedVpData->MsrPermissionsMap);

    //
    // Configure to trigger #VMEXIT with CPUID and VMRUN instructions. CPUID is
    // intercepted to present existence of the SimpleSvm hypervisor and provide
    // an interface to ask it to unload itself.
    //
    // VMRUN is intercepted because it is required by the processor to enter the
    // guest mode; otherwise, #VMEXIT occurs due to VMEXIT_INVALID when a
    // processor attempts to enter the guest mode. See "Canonicalization and
    // Consistency Checks" on "VMRUN Instruction".
    //
    /*
     * 9.369h: FORCE THE RDTSC BITS CLEAR AT PREPARE, don't merely not set them.
     *
     * Measured after disabling BOTH arming sites (9.369e, 9.369g): exits still
     * climbed 495084 -> 653673 and `intercept bit armed` still read 1. Refraining
     * from writing a bit cannot clear a bit that is already there, and the VMCB
     * control area is memory that outlives a driver reload - an armed bit from an
     * earlier load survives into the next one.
     *
     * Tier 5.1's frozen-time half is disabled (9.369e says why: the release could
     * not be proven, and an unproven release produced a hang and a 0x101). What
     * remains is TscOffset, which needs no intercept at all. So the correct state
     * for these two bits at load time is CLEAR, asserted rather than assumed.
     *
     * This is the only place that must know: every other site's arming is
     * disabled, so prepare owns the bits.
     */
    VpData->GuestVmcb.ControlArea.InterceptMisc1 &= ~((UINT32)SVM_INTERCEPT_MISC1_RDTSC);
    VpData->GuestVmcb.ControlArea.InterceptMisc2 &= ~((UINT32)SVM_INTERCEPT_MISC2_RDTSCP);
    VpData->GuestVmcb.ControlArea.VmcbClean = 0;
    InterlockedExchange(&g_TscInterceptArmed, 0);

    VpData->GuestVmcb.ControlArea.InterceptMisc1 |= SVM_INTERCEPT_MISC1_CPUID;
#if defined(YGHV_206B_GNPT)
    // 9.250: intercept CR3 writes (UINT16 bit 3 of the write half at +0x002).
    // Two reasons: (a) the protection verdict needs the CURRENT guest CR3 —
    // VMEXIT does not save CR3 into the VMCB state area (it is stale from
    // prepare), and the HSAVE area holds the host CR3, so interception is the
    // only clean source; (b) the emulated write (RIP=NRip, StateSaveArea.Cr3
    // = new value) must be paired with TlbControl=1 since intercepting
    // removes the native CR3-write TLB flush. Cost: one VMEXIT per context
    // switch. Only in the g_npt mode; 206-A baseline stays verbatim.
    // 9.250: intercept CR3 AND CR4 writes (UINT16 write half at +0x002:
    // bit3 = CR3, bit4 = CR4). 9.250e (13:43 SHUTDOWN bugcheck): Windows'
    // KiSwapContext does  mov cr4,~PGE; mov cr3,new; mov cr4,old  — an
    // atomicity trick around PCIDE. Intercepting ONLY the CR3 write and
    // emulating it with TlbControl=1 left the surrounding native CR4 writes
    // running with a TLB state the native sequence doesn't expect -> the
    // final mov cr4,rcx faulted -> triple fault -> SHUTDOWN (our 0xE2/0x20601).
    // Intercepting BOTH CR3 and CR4 writes moves the whole sequence into the
    // island: each write is emulated + TlbControl=1, which is the exact
    // semantics a native write would have (full flush), and no intermediate
    // native CR4 write executes with a half-updated PCID/TLB state.
    // ExitInfo1 encoding is the same for all CR writes (bits[7:6] source GPR,
    // bit63 extended GPR), so one emulator serves both. Cost: +2 VMEXITs per
    // KiSwapContext. 206-A baseline stays verbatim.
    VpData->GuestVmcb.ControlArea.InterceptCrWrite |= 0x0018;
    // 9.256: intercept #DB (InterceptException UINT16 bit 1). The VMCB's
    // InterceptException is never initialized elsewhere (9.244 reverted the
    // 205k block), so it stayed 0 — the ALLOW->TF->#DB->re-arm cycle was DEAD
    // CODE: TF was set in the guest but the single-step #DB went NATIVE to
    // KiTrap01 -> STATUS_SINGLE_STEP to the user thread -> unhandled -> WER
    // crash (the c12/c13 fast dialog deaths; dbg ring empty proved zero #DB
    // VMEXITs). Only bit 1 is set: Windows' benign #GP/#PF probes stay native
    // (the 9.244 concern targets #GP, vector 13 — untouched).
    /*
     * 9.373: FORCE bit 3 (#BP) CLEAR AT PREPARE.
     *
     * Measured across two runs: the SAME 0x139 MISSING_GSFRAME_STACKPTR appeared
     * even when the policy flag was 0 and no breakpoint had been armed in that
     * boot at all. The cause is the one 9.369h already recorded for the RDTSC
     * bits: a VMCB intercept bit lives in memory that OUTLIVES a driver reload,
     * so a bit set by an earlier load stays armed for the next one. Refraining
     * from setting it cannot clear it.
     *
     * So prepare owns bit 3 the same way it owns the TSC bits: cleared here, and
     * re-armed only by yghv_hv_bp_int3_apply_all() when the policy asks.
     */
    /* YGHV-POLICY-CLEAR: #BP is a policy bit, not a performance bit -- the INT3
     * policy (g_BpInt3Intercept) owns this line and re-arms it on request. */
    VpData->GuestVmcb.ControlArea.InterceptException &= ~((UINT32)(1u << 3));

    VpData->GuestVmcb.ControlArea.InterceptException |= (1u << 1);
    /*
     * 9.372 (C1): INTERCEPT #BP -- OPT-IN, AND ONLY BECAUSE IT WAS NEVER ON.
     *
     * MEASURED FACT (9.367.3): this build only ever set bit 1 (#DB). #BP is
     * vector 3, i.e. bit 3, and it was NEVER set. So `case VMEXIT_EXCEPTION_BP`
     * -- the whole chain "record -> restore the byte we displaced -> set TF ->
     * #DB re-patches" -- could only be reached when the guest executed an INT3
     * on its own, and in that situation yghv_bp_on_int3() finds no slot and the
     * handler takes the reflect branch.
     *
     * The INT3-mode test that has been passing since Tier 4.4 (g18 B1-B3) checks
     * that 0xCC gets WRITTEN and RESTORED. Its target page is a data page whose
     * own comment says "never executed". So the hot path has zero evidence: the
     * 0xCC was never fetched, never faulted, and never handled.
     *
     * WHY OPT-IN RATHER THAN ALWAYS ON. Turning on an exception intercept has
     * already cost this project a bugcheck once: the 205k block enabled #GP and
     * Windows' benign PatchGuard/SEH probes became an observable 0xE2 within
     * minutes (9.244). #BP is much narrower than #GP - it fires only on a 0xCC
     * the guest executes - but "much narrower" is an argument, not a measurement,
     * and this is a machine that has already been taken down three times in this
     * session by argued-not-measured changes.
     *
     * So the mask is armed only when a policy flag says so. A test asks for it,
     * measures the chain, and the default boot path stays exactly as it was.
     * `g_BpInt3Intercept` is checked here and nowhere else; the reflect branch in
     * the handler is what makes it safe to leave on - a #BP that is NOT ours is
     * re-injected to the guest, which is the guest's own semantics.
     */
    if (InterlockedCompareExchange(&g_BpInt3Intercept, 0, 0))
        VpData->GuestVmcb.ControlArea.InterceptException |= (1u << 3);
    // 9.250c: intercept SHUTDOWN (bit 31) — a guest triple fault then becomes
    // an observable VMEXIT (handler bugchecks with the state) instead of the
    // CPU dying silently = the instant-reset failure mode.
    VpData->GuestVmcb.ControlArea.InterceptMisc1 |= (1u << 31);
#endif
    /*
     * 9.432: ARM VMMCALL, WHICH THE TEST GUEST NEEDS TO EVER RETURN.
     *
     * 9.430/9.431 traced the whole session's failures to one missing bit:
     * yghv_trampoline.asm is `mov rax,1 / vmmcall / jmp` - vmmcall is the ONLY
     * instruction that produces a #VMEXIT for that guest. Without its intercept
     * the call is not trapped, no exit happens, vmrun never returns, and every
     * downstream mechanism that assumes "there will be exits" quietly stops
     * working:
     *
     *   SvHandleVmExit        never runs  (g_yghv_hvVrLog stayed empty all session)
     *   the stop-flag check   never runs  (it sits on the loop's back-edge)
     *   lock dec after vmsave never runs  (g_inVmrunCount = 12, forever)
     *
     * VMRUN and VMMCALL are adjacent bits of the same field, which is how a tree
     * ends up with one and not the other: upstream intercepts both, because its
     * design is "the guest hands control back with vmmcall".
     */
    VpData->GuestVmcb.ControlArea.InterceptMisc2 |= SVM_INTERCEPT_MISC2_VMRUN;
    VpData->GuestVmcb.ControlArea.InterceptMisc2 |= SVM_INTERCEPT_MISC2_VMMCALL;

    //
    // NOTE (9.244): the "205k discriminator" exception-interception block that
    // briefly lived in the vendored copy was REVERTED for the 206-A baseline.
    // 205k already served its purpose (proved the control area innocent by
    // entering Windows with our deltas). Keeping InterceptException!=0 in the
    // survival vehicle would turn Windows' benign #GP probes (PatchGuard
    // canaries / SEH probes) into an observable 0xE2 within minutes — the guest
    // IDT must swallow them, exactly as C0 (upstream unmodified) does.
    //

    //
    // Also, configure to trigger #VMEXIT on MSR access as configured by the
    // MSRPM. In our case, write to IA32_MSR_EFER is intercepted.
    //
    VpData->GuestVmcb.ControlArea.InterceptMisc1 |= SVM_INTERCEPT_MISC1_MSR_PROT;
    VpData->GuestVmcb.ControlArea.MsrpmBasePa = msrpmPa.QuadPart;

    /*
     * 9.448: fold in the caller-selected extra intercept bits.
     *
     * The 25 cases added in this step cover exit codes whose bits are NOT in the
     * default set (HLT, PAUSE, MONITOR/MWAIT, WBINVD, VMLOAD/VMSAVE, STGI/CLGI,
     * INTR/NMI...). A case with no armed bit can never fire, so this is where
     * "we implement 35 exit codes" becomes testable: arm a bit, run traffic, and
     * read yghv_hv_exit_count_of() to see whether it fired.
     *
     * 9.448b: CLEAR-THEN-SET, not OR. The VMCB control area outlives a driver
     * reload (9.369h), so a bit armed by an earlier load survives into this one.
     * OR-ing a new mask can therefore only ever add - `exit-mask clear` would
     * silently do nothing. The extra-bit range is owned exclusively by this
     * setting, so replacing it outright cannot disarm a default bit.
     */
    VpData->GuestVmcb.ControlArea.InterceptMisc1 =
        (UINT32)((VpData->GuestVmcb.ControlArea.InterceptMisc1 & ~YGHV_HV_MISC1_EXTRA_MASK) |
                 (UINT32)g_yghv_hvExtraMisc1);
    VpData->GuestVmcb.ControlArea.InterceptMisc2 =
        (UINT32)((VpData->GuestVmcb.ControlArea.InterceptMisc2 & ~YGHV_HV_MISC2_EXTRA_MASK) |
                 (UINT32)g_yghv_hvExtraMisc2);

    /*
     * 9.366 (Tier 7.6): fill the attack-surface inventory HERE, where the mask
     * above is actually set.
     *
     * This is the whole point of 7.6: "what can be attacked" has to be read off
     * the thing that arms it, not asserted in a comment. Before this call
     * nothing ever populated the list, so `sys-sentry surface` said
     * "0 entry(s)" — a true statement that read as "we checked and found
     * nothing", when in fact nobody had looked.
     *
     * PASSIVE at prepare time, so the plain (non-interlocked-only) surface
     * helpers are legal here; on the island the counters are what must stay
     * island-safe, and they are.
     *
     * 9.368 (A2): AND IT IS DERIVED FROM THE MASK, NOT FROM A HAND-WRITTEN LIST.
     *
     * 9.366 added nine names in yghv_sentry.c and asserted they matched what the
     * mask arms. They did — that day. But the list and the mask were two
     * statements in two files, so adding an intercept meant remembering to add a
     * name, and forgetting produced an inventory that silently under-reported
     * the surface. That is the same "two places must agree" shape as 9.366.5.
     *
     * The mask is the truth, so the mask is what gets read. This file is the one
     * that owns the VMCB, so this file knows the bit layout; yghv_sentry.c keeps
     * only storage and no longer has any opinion about what a VMCB is.
     */

    //
    // Specify guest's address space ID (ASID). TLB is maintained by the ID for
    // guests. Use the same value for all processors since all of them run a
    // single guest in our case. Use 1 as the most likely supported ASID by the
    // processor. The actual the supported number of ASID can be obtained with
    // CPUID. See "CPUID Fn8000_000A_EBX SVM Revision and Feature
    // Identification". Zero of ASID is reserved and illegal.
    //
    VpData->GuestVmcb.ControlArea.GuestAsid = 1;

    //
    // Enable Nested Page Tables. By enabling this, the processor performs the
    // nested page walk, that involves with an additional page walk to translate
    // a guest physical address to a system physical address. An address of
    // nested page tables is specified by the NCr3 field of VMCB.
    //
    // We have already build the nested page tables with SvBuildNestedPageTables.
    //
    // Note that our hypervisor does not trigger any additional #VMEXIT due to
    // the use of Nested Page Tables since all physical addresses from 0-512 GB
    // are configured to be accessible from the guest.
    //
    VpData->GuestVmcb.ControlArea.NpEnable |= SVM_NP_ENABLE_NP_ENABLE;
    VpData->GuestVmcb.ControlArea.NCr3 = pml4BasePa.QuadPart;

    /*
     * 9.368 (A2): THE INVENTORY IS FILLED **AFTER** THE LAST MASK WRITE.
     *
     * Measured on the first derived run: the list came back with 7 entries and
     * no "npf" — because the scan ran before NpEnable was set, so NPT looked
     * unarmed. The hand-written list it replaced had "npf" in it, which is
     * exactly the difference between a list that is true because someone typed
     * it and one that is true because it was read.
     *
     * Keeping the call here, after the last field that can arm an intercept, is
     * therefore not cosmetic: moving it up silently drops entries again.
     */
    /*
     * 9.368 (B1, Tier 5.1): TSC OFFSET, WRITTEN WHERE THE GUEST STATE IS BUILT.
     *
     * VMCB +0x050 is added by hardware to every RDTSC/RDTSCP the guest runs, so
     * a shift costs nothing per read — no exit, no handler, no timing tell of its
     * own. This is the cheap half of Tier 5.1 and the half that works with no
     * intercept at all.
     *
     * It is written once here per core, so a change made from the control plane
     * takes effect on the NEXT VMRUN of that core (a CPUID handshake re-enters
     * this function). That is deliberate: rewriting the field on a live VMCB from
     * an IOCTL would race the core running out of it, and the value is per-core
     * state.
     */
    VpData->GuestVmcb.ControlArea.TscOffset = (UINT64)yghv_hv_tsc_offset_get();

    /*
     * 9.368 (B2, Tier 5.1): RDTSC / RDTSCP INTERCEPT.
     *
     * MEASURED FACT that contradicts the plan: before this line, neither bit was
     * ever set for this build. MEM_ENGINE_PLAN_TIER5.md asserted that
     * "INTERCEPT_RDTSC 已在 206 主线启用" and listed RDTSC among the 35
     * "already implemented" exits — the same catalogue-versus-implementation error
     * 9.367.1 recorded.
     *
     * Arming them is what makes a NON-CONSTANT view possible: an offset shifts the
     * clock, only an intercept can freeze it. The cost is one exit per read, which
     * is why the policy is checked before arming rather than always on — at the
     * default (no freeze, zero offset) there is nothing to do and no reason to pay
     * a VMEXIT on the hottest instruction a guest can execute.
     */
    /*
     * 9.369g: DISABLED HERE TOO - and this line was the actual culprit.
     *
     * 9.369e disabled the arming in the per-exit path but this second arming site
     * in prepare was left in place. That is where the exits came from: measured
     * on 206zL, a run with arming "disabled", the counter still climbed
     * 47569 -> 76549 and exits began at 47569 rather than 0.
     *
     * A VMCB intercept bit is written once here and the processor honours it for
     * every VMRUN until something clears it. Disabling one of two write sites
     * therefore disabled nothing: an armed bit from this branch survives every
     * policy check downstream.
     *
     * Both sites are off now. TscOffset (B1) does not need either of them - the
     * hardware applies an offset itself - so the working half of Tier 5.1 is
     * unaffected by this.
     */
    if (0 /* disabled, see 9.369e / 9.369g */ && yghv_hv_tsc_wanted())
    {
        VpData->GuestVmcb.ControlArea.InterceptMisc1 |= SVM_INTERCEPT_MISC1_RDTSC;
        VpData->GuestVmcb.ControlArea.InterceptMisc2 |= SVM_INTERCEPT_MISC2_RDTSCP;
        yghv_hv_tsc_mark_armed();
    }

    if (!yghv_sentry_surface_armed()) {
        SvArmSurfaceFromMask(VpData);
    }

    //
    // Set up the initial guest state based on the current system state. Those
    // values are loaded into the processor as guest state when the VMRUN
    // instruction is executed.
    //
    VpData->GuestVmcb.StateSaveArea.GdtrBase = gdtr.Base;
    VpData->GuestVmcb.StateSaveArea.GdtrLimit = gdtr.Limit;
    VpData->GuestVmcb.StateSaveArea.IdtrBase = idtr.Base;
    VpData->GuestVmcb.StateSaveArea.IdtrLimit = idtr.Limit;

    VpData->GuestVmcb.StateSaveArea.CsLimit = GetSegmentLimit(ContextRecord->SegCs);
    VpData->GuestVmcb.StateSaveArea.DsLimit = GetSegmentLimit(ContextRecord->SegDs);
    VpData->GuestVmcb.StateSaveArea.EsLimit = GetSegmentLimit(ContextRecord->SegEs);
    VpData->GuestVmcb.StateSaveArea.SsLimit = GetSegmentLimit(ContextRecord->SegSs);
    VpData->GuestVmcb.StateSaveArea.CsSelector = ContextRecord->SegCs;
    VpData->GuestVmcb.StateSaveArea.DsSelector = ContextRecord->SegDs;
    VpData->GuestVmcb.StateSaveArea.EsSelector = ContextRecord->SegEs;
    VpData->GuestVmcb.StateSaveArea.SsSelector = ContextRecord->SegSs;
    VpData->GuestVmcb.StateSaveArea.CsAttrib = SvGetSegmentAccessRight(ContextRecord->SegCs, gdtr.Base);
    VpData->GuestVmcb.StateSaveArea.DsAttrib = SvGetSegmentAccessRight(ContextRecord->SegDs, gdtr.Base);
    VpData->GuestVmcb.StateSaveArea.EsAttrib = SvGetSegmentAccessRight(ContextRecord->SegEs, gdtr.Base);
    VpData->GuestVmcb.StateSaveArea.SsAttrib = SvGetSegmentAccessRight(ContextRecord->SegSs, gdtr.Base);

    VpData->GuestVmcb.StateSaveArea.Efer = __readmsr(IA32_MSR_EFER);
    VpData->GuestVmcb.StateSaveArea.Cr0 = __readcr0();
    VpData->GuestVmcb.StateSaveArea.Cr2 = __readcr2();
    VpData->GuestVmcb.StateSaveArea.Cr3 = __readcr3();
    VpData->GuestVmcb.StateSaveArea.Cr4 = __readcr4();
    /*
     * 9.463: RFLAGS IS INHERITED AGAIN, WITHOUT THE IF FORCING.
     *
     * 9.462 forced IF=1 because the stub parked in hlt, and hlt with IF=0 cannot
     * be woken by maskable interrupts. hlt is gone (see the stub) so the forcing
     * protects nothing - and every bit written into the guest's saved state is
     * one more thing that can disagree with the thread it belongs to. The guest
     * here is a bounded spin, which has no interest in IF either way.
     */
    VpData->GuestVmcb.StateSaveArea.Rflags = ContextRecord->EFlags | 0x200ULL; /* 9.516: IF=1, hlt must be wakeable */
    VpData->GuestVmcb.StateSaveArea.Rsp = ContextRecord->Rsp;
    /*
     * 9.443: THE GUEST IS OUR OWN STUB - NOT THE CALLER'S CONTINUATION.
     *
     * 9.434 correctly identified this line as the crux: it used to be
     * `ContextRecord->Rip`, which is SvVirtualizeProcessor's own continuation.
     * 9.436 then tried to fix that by pointing it at the old test trampoline, and
     * the machine stopped booting (9.437: START_PENDING forever) because that
     * trampoline was a pure `mov rax,1 / vmmcall / jmp` heartbeat and 9.435's
     * handler answered it with `break` - an infinite VMEXIT storm inside a
     * synchronous SvVirtualizeAllProcessors.
     *
     * 9.439 reverted to the caller's continuation, which made loading work again
     * (58 ms, measured) but left the real defect in place, and 9.442 finally named
     * it: a caller-continuation guest EXECUTES THE FUNCTION'S `return`. Control
     * flows back to SvExecuteOnEachProcessor, the thread moves to the next core,
     * and another vmrun starts - leaving the previous frame suspended forever with
     * its `lock dec` unexecuted. Twelve cores, twelve suspended frames, and after
     * DriverUnload unmaps the image their `vmsave` runs on dead code: the 0xD1 /
     * PAGED_IP at YghvHvLaunchVm+0x14.
     *
     * The guest is therefore a stub we own (YghvHvGuestStub). Its loop is
     * `pause x4 / mov rax,1 / vmmcall`, so:
     *   - every iteration is an intercepted instruction, giving the handler a vote;
     *   - the handler ends the guest by setting ExitVm, and SvLV20 resumes us at
     *     OUR next instruction - not at some Windows thread's mid-function PC;
     *   - the stub never touches the stack, so RSP below is never dereferenced and
     *     a host stack pointer is safe to hand it.
     *
     * This is what makes "stop on purpose" possible at all, and it is why the
     * stop flag no longer has to be set from an arbitrary exit (which 9.442 showed
     * was corruption, not a fix).
     */
    /*
     * 9.539: OPT-IN REAL-CONTEXT GUEST. Default OFF, and with it off this line
     * is the same assignment as before - that is deliberate, because a mode that
     * may crash must not be reachable by accident.
     *
     * Turned on, the guest is the captured Windows thread context instead of the
     * stub. That is the configuration Type2-AMD-HV / miniSVM use and the one the
     * 2026-08 experiments never tested (they all ran with the stub as guest).
     *
     * RSP comes along with it: a real thread dereferences its own stack, so the
     * stub-era reasoning ("the stub never touches the stack, so handing it a host
     * pointer is safe") does not hold here - the real RSP must be the real RSP.
     */
    if (yghv_hv_real_guest_mode())
    {
        VpData->GuestVmcb.StateSaveArea.Rip = ContextRecord->Rip;
        VpData->GuestVmcb.StateSaveArea.Rsp = ContextRecord->Rsp;
    }
    else
    {
        VpData->GuestVmcb.StateSaveArea.Rip =
            reinterpret_cast<UINT64>(&YghvHvGuestStub);
    }

    /*
     * 9.546: record what the guest was actually handed (first writer wins).
     *
     * Without this, "the guest resumed at ContextRecord->Rip" is an assumption, and
     * the whole early-return model rests on it. Recording the value makes it a
     * reading - and if the real value is not what the code says it should be, that
     * is the answer to why early-returns never climbs.
     */
    {
        if (InterlockedIncrement(&g_yghv_hvGuestRipWriters) == 1)
        {
            InterlockedExchange64(&g_yghv_hvGuestRipSet,
                                  (LONG64)VpData->GuestVmcb.StateSaveArea.Rip);
            InterlockedExchange64(&g_yghv_hvGuestRspSet,
                                  (LONG64)VpData->GuestVmcb.StateSaveArea.Rsp);
            InterlockedExchange(&g_yghv_hvRealModeAtSetup,
                                yghv_hv_real_guest_mode() ? 1 : 0);
        }
    }
    VpData->GuestVmcb.StateSaveArea.GPat = __readmsr(IA32_MSR_PAT);

    /*
     * 9.445: HostExitRsp IS WRITTEN BY YghvHvLaunchVm, NOT HERE.
     *
     * It used to be adopted here from a value the entry trampoline had left in a
     * global. That whole chain is gone: YghvHvLaunchVm captures the thread's RSP with
     * one instruction immediately before its `mov rsp, rcx`, and stores it into this
     * same field. Nothing between the two needs to carry it.
     *
     * Clear it here so a stale value from a previous load cannot be mistaken for a
     * valid exit stack: the field lives in memory the VMCB occupies, and that memory
     * outlives a driver reload (the same trap 9.369h recorded for intercept bits).
     */
    VpData->GuestVmcb.ControlArea.HostExitRsp = 0;

    //
    // Save some of the current state on VMCB. Some of those states are:
    // - FS, GS, TR, LDTR (including all hidden state)
    // - KernelGsBase
    // - STAR, LSTAR, CSTAR, SFMASK
    // - SYSENTER_CS, SYSENTER_ESP, SYSENTER_EIP
    // See "VMSAVE and VMLOAD Instructions" for mode details.
    //
    // Those are restored to the processor right before #VMEXIT with the VMLOAD
    // instruction so that the guest can start its execution with saved state,
    // and also, re-saved to the VMCS with right after #VMEXIT with the VMSAVE
    // instruction so that the host (hypervisor) do not destroy guest's state.
    //
    __svm_vmsave(guestVmcbPa.QuadPart);

    //
    // Store data to stack so that the host (hypervisor) can use those values.
    //
    VpData->HostStackLayout.Reserved1 = MAXUINT64;
    VpData->HostStackLayout.SharedVpData = SharedVpData;
    VpData->HostStackLayout.Self = VpData;
    VpData->HostStackLayout.HostVmcbPa = hostVmcbPa.QuadPart;
    /*
     * 9.756: VALIDATE THE PHYSICAL ADDRESS BEFORE vmload CONSUMES IT.
     *
     * Measured (9.755): the 0x1E at 12/06 14:58 crashed at
     * `vmload rax` with rax = HostStackLayout.GuestVmcbPa =
     * 0x0001000000000000 -- 2^48, not a physical address. The other five
     * fields of the same layout were correct (HostVmcbPa, Self, SharedVpData,
     * CR3, and the Reserved1 sentinel), so the struct was live and the write
     * below had run.
     *
     * The failure shape: vmload takes that value and hands it to the CPU as a
     * physical address. When it is not one, the CPU raises #GP and the machine
     * blue-screens with no useful record of WHAT the value was -- 9.751 spent a
     * whole round unable to say which address was used.
     *
     * So check it here, where the value and the intent are both in hand, and
     * refuse to launch rather than let the CPU fault on it. A refused load is a
     * readable failure (an error code in the log); a vmload on a bad PA is a
     * bugcheck whose analysis costs hours.
     *
     * The bound: x86-64 physical addresses are at most 52 bits, and this machine
     * has nowhere near that much RAM. Anything >= 2^48 cannot be a real frame
     * number here, and 2^48 is exactly the observed bad value.
     */
    /* 9.756: record when the physical address looks unusable. NO control flow:
         * this function is void and has no exit label, and skipping the stores below
     * would hand the launch an unprepared layout. The refusal lives at the launch
     * site instead (see SvVirtualizeProcessor). */
    if (guestVmcbPa.QuadPart == 0 ||
        (guestVmcbPa.QuadPart & 0xFFF) != 0 ||
        guestVmcbPa.QuadPart >= (1ULL << 48))
    {
        SvDebugPrint("hv prepare: guest VMCB PA looks unusable");
        yghv_trace_u64("hv prepare: bad guest vmcb pa", (UINT64)guestVmcbPa.QuadPart);
    }
    VpData->HostStackLayout.GuestVmcbPa = guestVmcbPa.QuadPart;
    /*
     * 9.571: RECORD THE VMCB PHYSICAL ADDRESS PER CORE, SO A NON-VIRTUALIZED CORE
     * CAN REACH IT.
     *
     * Why a PHYSICAL address and not the pointer: the reader below is a physical
     * processor that was never put into guest mode (206 virtualizes physical cores
     * only, 9.527). It cannot safely dereference our kernel virtual addresses,
     * because while the core is in guest mode - and during the teardown this runs
     * in - the page tables it resolves through are not the ones we built them in.
     * The VMCB pages are contiguous physical memory the driver owns, and
     * yghv_pa_write() already exists for exactly that kind of access (mem_pa.c,
     * MDL path, validated end to end since Phase 2).
     *
     * Indexed by PROCESSOR NUMBER, and the entry is cleared before we start, because
     * a stale address from a previous load is a write into whatever owns that frame
     * now. This is the same trap 9.369h recorded for intercept bits.
     */
    {
        ULONG coreIdx = KeGetCurrentProcessorNumber();
        if (coreIdx < SVM206_MAX_VPD)
        {
            InterlockedExchange64(&g_yghv_hvCoreVmcbPa[coreIdx],
                                  (LONG64)guestVmcbPa.QuadPart);
            InterlockedIncrement(&g_yghv_hvCoreVmcbSet);
        }
    }
#if defined(YGHV_206B_GNPT)
    // 9.250c: seed the per-VCPU current-guest-CR3 slot with the CR3 at
    // prepare time (correct for the first CR3 self-fetch; the CR3-write
    // exit keeps it current from then on). Padding1 is an otherwise-unused
    // alignment field in the HostStackLayout we own.
    VpData->HostStackLayout.Padding1 = __readcr3();
#endif

    //
    // Set an address of the host state area to VM_HSAVE_PA MSR. The processor
    // saves some of the current state on VMRUN and loads them on #VMEXIT. See
    // "VM_HSAVE_PA MSR (C001_0117h)".
    //
    __writemsr(SVM_MSR_VM_HSAVE_PA, hostStateAreaPa.QuadPart);

    //
    // Also, save some of the current state to VMCB for the host. This is loaded
    // after #VMEXIT to reproduce the current state for the host (hypervisor).
    //
    __svm_vmsave(hostVmcbPa.QuadPart);
}

/*!
    @brief      Virtualize the current processor.

    @details    This function enables SVM, initialize VMCB with the current
                processor state, and enters the guest mode on the current
                processor.

    @param[in]  Context - A pointer of share data.

    @result     STATUS_SUCCESS on success; otherwise, an appropriate error code.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
_Check_return_
static
NTSTATUS
SvVirtualizeProcessor (
    _In_opt_ PVOID Context
    )
{
    NTSTATUS status;
    PSHARED_VIRTUAL_PROCESSOR_DATA sharedVpData;
    PVIRTUAL_PROCESSOR_DATA vpData;
    PCONTEXT contextRecord;

    SV_DEBUG_BREAK();

    vpData = nullptr;

    NT_ASSERT(ARGUMENT_PRESENT(Context));
    _Analysis_assume_(ARGUMENT_PRESENT(Context));

    /* 9.543: how many times this function is entered at all. */
    InterlockedIncrement64(&g_yghv_hvVirtualizeEntries);

    // YGHV C0 local patch (2026-09-18): Win10 19045 has no ExAllocatePool2
    // (Win11+); zeroing reproduces Pool2's guaranteed-zero return.
    contextRecord = static_cast<PCONTEXT>(ExAllocatePoolWithTag(
                                                        NonPagedPool,
                                                        sizeof(*contextRecord),
                                                        'MVSS'));
    if (contextRecord == nullptr)
    {
        SvDebugPrint("Insufficient memory.\n");
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }
    RtlZeroMemory(contextRecord, sizeof(*contextRecord));

    //
    // Allocate per processor data.
    //
#pragma prefast(suppress : __WARNING_MEMORY_LEAK, "Ownership is taken on success.")
    vpData = static_cast<PVIRTUAL_PROCESSOR_DATA>(
            SvAllocatePageAlingedPhysicalMemory(sizeof(VIRTUAL_PROCESSOR_DATA)));
    if (vpData == nullptr)
    {
        SvDebugPrint("Insufficient memory.\n");
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    //
    // Capture the current RIP, RSP, RFLAGS, and segment selectors. This
    // captured state is used as an initial state of the guest mode; therefore
    // when virtualization starts by the later call of YghvHvLaunchVm, a processor
    // resume its execution at this location and state.
    //
    RtlCaptureContext(contextRecord);

    //
    // First time of this execution, the SimpleSvm hypervisor is not installed
    // yet. Therefore, the branch is taken, and virtualization is attempted.
    //
    // At the second execution of here, after YghvHvLaunchVm virtualized the
    // processor, SvIsSimpleSvmHypervisorInstalled returns TRUE, and this
    // function exits with STATUS_SUCCESS.
    //
    /*
     * 9.543: THE EARLY RETURN IS ALREADY HERE - counting it, not adding it.
     *
     * This is the reference implementation's exact shape: SvIsSimpleSvmHypervisor
     * Installed() reads CPUID 40000000h, which our handler answers with the
     * "SimpleSvm   " vendor string, so the second pass falls straight through to
     * `return STATUS_SUCCESS` at the bottom. When that happens the C frame is
     * resumed INTO and unwound normally - which is why iretq does not fault there
     * and does fault in a mode where this never fires.
     */
    /*
     * 9.544 STAGE A: consult the explicit flag AS WELL AS the probe, and let the
     * PROBE decide. Behaviour is therefore identical to before this change; the
     * flag is only being brought up and watched.
     *
     * Why both: if CPUID and the flag ever disagree, taking the flag would change
     * the boot path in a way nothing had measured. Taking the probe keeps the
     * shipped behaviour and turns the disagreement into g_yghv_hvFlagDisagrees, which
     * virt-counts exposes. A divergence that is visible is a fact; one that silently
     * changes behaviour is a crash waiting to be blamed on something else.
     */
    {
        BOOLEAN installed = SvIsSimpleSvmHypervisorInstalled();
        /*
         * 9.545: read THIS core's flag. Out-of-range clamps to the conservative
         * answer ("first pass") - an unmapped core must not be treated as already
         * virtualized, or it would be skipped without ever running setup.
         */
        ULONG   thisCore = KeGetCurrentProcessorNumber();
        LONG    secondPass;
        if (thisCore >= SVM206_MAX_VPD) thisCore = SVM206_MAX_VPD - 1;
        secondPass = InterlockedCompareExchange(&g_yghv_hvSecondPass[thisCore], 0, 0);
        InterlockedIncrement64(&g_yghv_hvSecondPassReads);

        /* They should agree: installed <=> second pass. Record it when they do not. */
        if ((installed != FALSE) != (secondPass != 0))
        {
            InterlockedIncrement64(&g_yghv_hvFlagDisagrees);
        }
        else if (secondPass != 0)
        {
            /* Agreed, and it IS the second pass: this is the reference shape. */
            InterlockedIncrement64(&g_yghv_hvEarlyReturns);
            /*
             * 9.783d: DO NOT FREE ANYTHING ON THIS PATH. THE 9.783c 'LEAK FIX'
             * HERE WAS A BUG AND IT HUNG THE MACHINE.
             *
             * This branch is a guest->host RESUME, not a fresh call: the comment
             * above 9.544 says so -- "if the guest ever resumes into this
             * function, it now sees second pass and returns through the normal
             * epilogue". The thread executing these lines IS the thread whose
             * VMCB is live, and `vpData` is the VPD this core is running on.
             *
             * 9.783c treated the un-freed blocks as a leak (a reviewer's reading)
             * and called SvFreePageAlingedPhysicalMemory(vpData) here. Measured
             * consequence on the next load: the driver entered, logged
             * `hv entry rc=0x0`, and the machine froze and was reset by the
             * watchdog within a minute -- three times, with no bugcheck and no
             * dump, because a core that is inside VMRUN cannot take a page fault
             * to report anything. The VPD it was standing on had been returned to
             * the pool.
             *
             * So the blocks stay allocated. They are not leaked in the sense the
             * report assumed: this path is taken by a core that is joining an
             * already-virtualized state, and the lifetime belongs to that core.
             */
            status = STATUS_SUCCESS;
            goto Exit;
        }
    }

    if (SvIsSimpleSvmHypervisorInstalled() == FALSE)
    {
        SvDebugPrint("Attempting to virtualize the processor.\n");
        sharedVpData = static_cast<PSHARED_VIRTUAL_PROCESSOR_DATA>(Context);

        //
        // Enable SVM by setting EFER.SVME. It has already been verified that this
        // bit was writable with SvIsSvmSupported.
        //
        __writemsr(IA32_MSR_EFER, __readmsr(IA32_MSR_EFER) | EFER_SVME);

        //
        // Set up VMCB, the structure describes the guest state and what events
        // within the guest should be intercepted, ie, triggers #VMEXIT.
        //
        SvPrepareForVirtualization(vpData, sharedVpData, contextRecord);
        yghv_hv_core_state_cur(YGHV_CORE_PREPARED);

        /*
         * 9.544: SET THE FLAG BEFORE VMRUN - the same place the reference
         * implementation sets Virtualized.
         *
         * If the guest ever resumes into this function, it now sees "second pass" and
         * returns through the normal epilogue instead of running setup again. In stub
         * mode that resume never happens, so setting it changes nothing - which is
         * exactly what the stage-A measurement is meant to confirm.
         */
        /*
         * 9.545: set THIS core's flag only. A global write here is what made the
         * other five cores look like second passes before they had run setup.
         */
        {
            ULONG coreForFlag = KeGetCurrentProcessorNumber();
            if (coreForFlag >= SVM206_MAX_VPD) coreForFlag = SVM206_MAX_VPD - 1;
            InterlockedExchange(&g_yghv_hvSecondPass[coreForFlag], 1);
        }


        // 9.756: REFUSE TO LAUNCH ON A PHYSICAL ADDRESS THAT CANNOT BE ONE.
        //
        // Measured (9.755): the 0x1E at 12/06 14:58 died inside YghvHvLaunchVm
        // at `vmload rax`, with rax = HostStackLayout.GuestVmcbPa =
        // 0x0001000000000000 (2^48). vmload hands that operand to the CPU as a
        // physical address; when it is not one, the CPU raises #GP and the
        // machine bugchecks with no record of the value.
        //
        // This is the right place to refuse, and not SvPrepareForVirtualization:
        //   - that function is `void` and has no exit label, so it cannot report
        //     a refusal without either lying or skipping the stores that build
        //     the layout (measured: my first attempt produced a `goto Exit` that
        //     jumped across a function boundary, and a `return STATUS_...` that
        //     could not compile);
        //   - here, `status` and `Exit` both exist and Exit already knows how to
        //     free vpData on a failed status.
        //
        // Checked value: the field the ASM will read, not the local copy -- if
        // something corrupted the layout after it was written, this sees it.
        //
        if (vpData->HostStackLayout.GuestVmcbPa == 0 ||
            (vpData->HostStackLayout.GuestVmcbPa & 0xFFF) != 0 ||
            vpData->HostStackLayout.GuestVmcbPa >= (1ULL << 48))
        {
            SvDebugPrint("hv launch: guest VMCB PA unusable, refusing to launch");
            yghv_trace_u64("hv launch: bad guest vmcb pa",
                           (UINT64)vpData->HostStackLayout.GuestVmcbPa);
            yghv_trace_u64("hv launch: vpData was", (UINT64)(ULONG_PTR)vpData);
            status = STATUS_INVALID_ADDRESS;
            goto Exit;
        }

        //
        // Switch to the host RSP to run as the host (hypervisor), and then
        // enters loop that executes code as a guest until #VMEXIT happens and
        // handles #VMEXIT as the host.
        //
        // This function should never return to here.
        //
        yghv_hv_core_state_cur(YGHV_CORE_RUNNING);
        YghvHvLaunchVm(&vpData->HostStackLayout.GuestVmcbPa);
        SV_DEBUG_BREAK();
#pragma prefast(suppress : __WARNING_USE_OTHER_FUNCTION, "Unrecoverble path.")
        KeBugCheck(MANUALLY_INITIATED_CRASH);
    }

    SvDebugPrint("The processor has been virtualized.\n");
    status = STATUS_SUCCESS;

Exit:
    if (!NT_SUCCESS(status))
    {
        yghv_hv_core_state_cur(YGHV_CORE_FAILED);
    }
    if (contextRecord != nullptr)
    {
        ExFreePoolWithTag(contextRecord, 'MVSS');
    }
    if ((!NT_SUCCESS(status)) && (vpData != nullptr))
    {
        //
        // Frees per processor data if allocated and this function is
        // unsuccessful.
        //
        /* 9.760: UNREGISTER BEFORE FREEING.
         *
         * Measured: yghv_hv_unregister_vpd() had a definition and NO CALLERS, while
         * g_yghv_hvLiveVpd[] is read from five places that run later (the CR3
         * accessors, the VPD census, and the forced-devirtualization walk). So the
         * registry kept a bare pointer to this block after it was freed, and any of
         * those readers would dereference freed pool.
         *
         * Why that matches the crashes: all three memory_corruption bugchecks
         * (0x1A, 0xA, 0x3B) happened MINUTES AFTER an unload, not during it. A
         * dangling entry produces exactly that -- damage done at free time, crash
         * when something later walks the registry and finds a recycled block.
         *
         * Unregistering an entry that was never registered is a no-op (the loop
         * only clears a matching slot), so this is safe on the early-failure path
         * too. */
        yghv_hv_unregister_vpd(vpData);
        SvFreePageAlingedPhysicalMemory(vpData);
        /*
         * 9.783: THE CORE's VMCB SLOT MUST DIE WITH THE VPD.
         *
         * g_yghv_hvCoreVmcbPa[coreIdx] is written at the TOP of this function,
         * before the 9.756 launch guard decides whether the PA is usable. When
         * that guard refuses (a PA >= 2^48, the exact case 9.755 measured) the
         * VPD is freed here but the slot kept pointing at the rejected value.
         *
         * The consumer is yghv_hv_force_devirtualize(): it skips only a ZERO
         * slot and then does yghv_pa_write_u64((UINT64)vmcbPa + off, ...). So a
         * rejected 2^48 became a physical write to PFN 2^36 -- the guard that
         * exists to turn a bugcheck into one log line relocated the same fault
         * into the unload path, and it lands on whatever frame the CPU accepts.
         *
         * Clearing here is the root fix; the consumer also re-checks the value
         * now, because a slot can be inherited from a different failure path.
         */
        {
            ULONG c = KeGetCurrentProcessorNumber();
            if (c < SVM206_MAX_VPD)
            {
                if (InterlockedExchange64(&g_yghv_hvCoreVmcbPa[c], 0) != 0)
                    InterlockedDecrement(&g_yghv_hvCoreVmcbSet);
            }
        }
    }
    /*
     * 9.544: the unconditional increment is GONE. 9.543 put it here and it counted
     * every successful return - including the first-pass setup path - which would
     * have made "early returns" look healthy in exactly the mode where none happen.
     * The count now increments only on the branch that actually is the second pass.
     */
    return status;
}

/*!
    @brief      Execute a callback on all processors one-by-one.

    @details    This function execute Callback with Context as a parameter for
                each processor on the current IRQL. If the callback returned
                non-STATUS_SUCCESS value or any error occurred, this function
                stops execution of the callback and returns the error code.

                When NumOfProcessorCompleted is not NULL, this function always
                set a number of processors that successfully executed the
                callback.

    @param[in]  Callback - A function to execute on all processors.
    @param[in]  Context - A parameter to pass to the callback.
    @param[out] NumOfProcessorCompleted - A pointer to receive a number of
                processors executed the callback successfully.

    @result     STATUS_SUCCESS when Callback executed and returned STATUS_SUCCESS
                on all processors; otherwise, an appropriate error code.
 */
_IRQL_requires_max_(APC_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
_Check_return_
static
NTSTATUS
SvExecuteOnEachProcessor (
    _In_ NTSTATUS (*Callback)(PVOID),
    _In_opt_ PVOID Context,
    _Out_opt_ PULONG NumOfProcessorCompleted
    )
{
    NTSTATUS status;
    ULONG i, numOfProcessors;
    PROCESSOR_NUMBER processorNumber;
    GROUP_AFFINITY affinity, oldAffinity;

    status = STATUS_SUCCESS;

    //
    // Get a number of processors on this system.
    //
    numOfProcessors = yghv_hv_core_limit(
        KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS));   /* 9.525 */
    InterlockedExchange64(&g_WalkCoreCount, (LONG64)numOfProcessors);

    for (i = 0; i < numOfProcessors; i++)
    {
        //
        // Convert from an index to a processor number.
        //
        status = KeGetProcessorNumberFromIndex(i, &processorNumber);
        if (!NT_SUCCESS(status))
        {
            /*
             * 9.608: THIS EXIT IS SILENT AND IT SWALLOWS THE WHOLE WALK.
             *
             * If this fails on i == 0 the loop body never runs, so no callback
             * executes, so the per-core counters stay at 0/0 -- which reads
             * exactly like "every core answered no". Measured that way this
             * round: dr7 apply cores=0 unresolved=12, and the VPD probe returned
             * hits=0 misses=0 for all twelve cores, a combination that is
             * impossible if the callbacks had run at all (12 cores must land in
             * one counter or the other).
             *
             * Record it so the two cases can be told apart.
             */
            InterlockedIncrement64(&g_WalkIndexFailures);
            goto Exit;
        }

        //
        // Switch execution of this code to a processor #i.
        //
        affinity.Group = processorNumber.Group;
        affinity.Mask = 1ULL << processorNumber.Number;
        affinity.Reserved[0] = affinity.Reserved[1] = affinity.Reserved[2] = 0;
        KeSetSystemGroupAffinityThread(&affinity, &oldAffinity);

        //
        // Execute the callback.
        //
        status = Callback(Context);

        //
        // Revert the previously executed processor.
        //
        KeRevertToUserGroupAffinityThread(&oldAffinity);

        //
        // Exit if the callback returned error.
        //
        if (!NT_SUCCESS(status))
        {
            goto Exit;
        }
    }

Exit:
    //
    // i must be the same as the number of processors on the system when this
    // function returns STATUS_SUCCESS;
    //
    NT_ASSERT(!NT_SUCCESS(status) || (i == numOfProcessors));

    //
    // Set a number of processors that successfully executed callback if the
    // out parameter is present.
    //
    if (ARGUMENT_PRESENT(NumOfProcessorCompleted))
    {
        *NumOfProcessorCompleted = i;
    }
    return status;
}

/*!
    @brief      De-virtualize the current processor if virtualized.

    @details    This function asks SimpleSVM hypervisor to deactivate itself
                through CPUID with a back-door function id and frees per
                processor data if it is returned. If the SimpleSvm is not
                installed, this function does nothing.

    @param[in]  Context - An out pointer to receive an address of shared data.

    @result     Always STATUS_SUCCESS.
 */
_IRQL_requires_max_(DISPATCH_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
_Check_return_
/* 9.288 (C6 v5): per-core NCr3 residue clear — runs on each core via
 * SvExecuteOnEachProcessor at the config-fake disable time. The core's VPD
 * is obtained via the CPUID_FAKE_VPD leaf (no de-virtualization). */
static
NTSTATUS
SvFakeNcr3Resync (
    _In_opt_ PVOID Context
    )
{
    int registers[4];   // EAX, EBX, ECX, and EDX
    UINT64 high, low;
    PVIRTUAL_PROCESSOR_DATA vpData;

    UNREFERENCED_PARAMETER(Context);

    __cpuidex(registers, CPUID_FAKE_VPD, CPUID_FAKE_VPD);
    if (registers[2] != 'SSV1')
    {
        goto Exit;
    }
    high = registers[3];
    low = registers[0] & MAXUINT32;
    vpData = reinterpret_cast<PVIRTUAL_PROCESSOR_DATA>(high << 32 | low);
    if (vpData->GuestVmcb.ControlArea.NCr3 ==
        yghv_protect_fake_alt_pa())
    {
        vpData->GuestVmcb.ControlArea.NCr3 =
            yghv_protect_fake_main_pa();
        vpData->GuestVmcb.ControlArea.VmcbClean = 0;
    }
Exit:
    return STATUS_SUCCESS;
}

extern "C"
VOID
yghv_protect_fake_ncr3_resync (
    VOID
    )
{
    NT_VERIFY(NT_SUCCESS(SvExecuteOnEachProcessor(SvFakeNcr3Resync,
                                                  nullptr,
                                                  nullptr)));
}

/*
 * 9.370 (B2 re-do): APPLY THE CLOCK POLICY ON EVERY CORE, FROM THE CONTROL PLANE.
 *
 * THE TWO QUESTIONS THAT BLOCKED B2, ANSWERED WITHOUT GUESSING
 *
 *   1 "how do we reach another core's VMCB?"
 *     We do not need to. SvExecuteOnEachProcessor already exists and is used by
 *     SvFakeNcr3Resync below it - it pins this thread to each core in turn and
 *     runs a callback THERE. SvFakeNcr3Resync then obtains that core's VPD with
 *     the CPUID_FAKE_VPD leaf, because the VPD address lives in the guest's
 *     registers on that core. Same trick, no stored handles, no per-core table.
 *
 *   2 "when does a VMCB write become visible to the processor?"
 *     VmcbClean = 0 before the next VMRUN. That is exactly what
 *     SvFakeNcr3Resync does with NCr3, and what the fake-write path does with
 *     its NCr3 switch - both are in production and were verified on hardware.
 *
 * So the arming and the release both become a per-core write from PASSIVE,
 * instead of a hope that each core converges by itself. That is the difference
 * between the version that produced 0x101 and this one: the exit storm existed
 * because the release depended on the core happening to re-enter the handler
 * with the right policy; here the control plane walks every core and writes the
 * bit itself, with VmcbClean=0, while that core is pinned.
 *
 * The per-exit and per-prepare sites stay disabled (9.369e/9.369g): a third
 * writer would reintroduce the "which write won" ambiguity that cost two
 * machines.
 */
static
NTSTATUS
SvTscApplyOnCore (
    _In_opt_ PVOID Context
    )
{
    int registers[4];
    UINT64 high, low;
    PVIRTUAL_PROCESSOR_DATA vpData;
    UINT32 want = (UINT32)(ULONG_PTR)Context;

    __cpuidex(registers, CPUID_FAKE_VPD, CPUID_FAKE_VPD);
    if (registers[2] != 'SSV1')
    {
        InterlockedIncrement64(&g_TscCoreMisses);
        goto Exit;                       /* this core is not virtualized */
    }

    high = registers[3];
    low = registers[0] & MAXUINT32;
    vpData = reinterpret_cast<PVIRTUAL_PROCESSOR_DATA>(high << 32 | low);
    if (!vpData)
    {
        InterlockedIncrement64(&g_TscCoreMisses);
        goto Exit;
    }
    InterlockedIncrement64(&g_TscCoreHits);

    /* 0xFFFFFFFF means "probe": touch nothing after validating the pointer. */
    if (want == 0xFFFFFFFFu)
        goto Exit;

    /* 0xFFFFFFFE means "apply the #BP exception bit only" (9.372/C1). Kept in the
     * same walk as the TSC policy because the same two facts apply: a VMCB bit is
     * per-core state, and only a walk from PASSIVE can write it on every core. */
    if (want == 0xFFFFFFFEu)
    {
        if (InterlockedCompareExchange(&g_BpInt3Intercept, 0, 0))
            vpData->GuestVmcb.ControlArea.InterceptException |= (1u << 3);
        else
            /* YGHV-POLICY-CLEAR: the policy walk turning #BP off on request -- the
             * bit belongs to g_BpInt3Intercept, never to the RDTSC-style masks. */
            vpData->GuestVmcb.ControlArea.InterceptException &= ~((UINT32)(1u << 3));
        vpData->GuestVmcb.ControlArea.VmcbClean = 0;
        goto Exit;
    }

    vpData->GuestVmcb.ControlArea.TscOffset = yghv_hv_tsc_offset_get();

    if (want)
    {
        vpData->GuestVmcb.ControlArea.InterceptMisc1 |= SVM_INTERCEPT_MISC1_RDTSC;
        vpData->GuestVmcb.ControlArea.InterceptMisc2 |= SVM_INTERCEPT_MISC2_RDTSCP;
    }
    else
    {
        vpData->GuestVmcb.ControlArea.InterceptMisc1 &= ~((UINT32)SVM_INTERCEPT_MISC1_RDTSC);
        vpData->GuestVmcb.ControlArea.InterceptMisc2 &= ~((UINT32)SVM_INTERCEPT_MISC2_RDTSCP);
    }
    vpData->GuestVmcb.ControlArea.VmcbClean = 0;

Exit:
    return STATUS_SUCCESS;
}

/*
 * Walk every core and write the clock policy. PASSIVE (the control plane calls
 * this; SvExecuteOnEachProcessor pins and migrates, which needs PASSIVE).
 *
 * Returns 1 when the walk completed, 0 when it did not. A failed walk leaves
 * SOME cores armed - which is precisely the condition that produced 0x101 - so
 * the caller must treat 0 as "the machine may be about to starve", not as a
 * cosmetic error.
 */
/*
 * 9.370c: A PROBE THAT WALKS BUT DOES NOT ARM.
 *
 * 0x3B at SvTscApplyOnCore+0x36 proved the walk reached a bogus pointer. The fix
 * (returning the VA) is a two-line change whose failure mode is another bugcheck,
 * so it gets verified WITHOUT arming the intercept: this walks every core, reads
 * the VPD pointer, and touches nothing else. If the pointer is wrong it still
 * faults - but the machine has no exit storm to compound it.
 *
 * out: [0]=cores reached  [1]=cores missed  [2]=walk status
 */
extern "C" void yghv_hv_tsc_probe(UINT64 *out)
{
    int ok;
    if (!out)
        return;
    InterlockedExchange64(&g_TscCoreHits, 0);
    InterlockedExchange64(&g_TscCoreMisses, 0);
    ok = yghv_hv_tsc_apply_all(0xFFFFFFFFu);   /* 0xFFFFFFFF = probe only */
    out[0] = (UINT64)InterlockedCompareExchange64(&g_TscCoreHits, 0, 0);
    out[1] = (UINT64)InterlockedCompareExchange64(&g_TscCoreMisses, 0, 0);
    out[2] = (UINT64)(ok ? 1 : 0);
}

extern "C" int yghv_hv_tsc_apply_all(UINT32 arm)
{
    NTSTATUS st = SvExecuteOnEachProcessor(SvTscApplyOnCore,
                                           (PVOID)(ULONG_PTR)(arm ? 1 : 0),
                                           nullptr);
    return NT_SUCCESS(st) ? 1 : 0;
}

/*
 * 9.372 (C1): apply the #BP intercept bit on EVERY core.
 *
 * The prepare-time arming at SvPrepareForVirtualization runs once per core at
 * load, so setting the flag afterwards changed nothing - the same failure B2
 * measured and the same fix: walk the cores from PASSIVE and write the VMCB
 * while pinned to each one.
 *
 * Returns 1 when the walk completed. A partial walk means some cores intercept
 * #BP and others do not, which is both a detection signal and a correctness
 * problem, so the caller must report it rather than assume.
 */
extern "C" int yghv_hv_bp_int3_apply_all(VOID)
{
    /*
     * 9.374: DISABLED. Two restarts (0x139 both times) traced to this walk.
     *
     * 9.370 proved that walking the cores from PASSIVE is the only way to write a
     * per-core VMCB bit, and that it works for the TSC intercept. The difference
     * here is the #BP window: while this walk runs, another process is executing
     * the very page the bit is about to govern. Measured on G42: the holder was
     * spinning on its stub page and `sys-bp-int3 on` was the last line before the
     * machine died - the same 0x139 MISSING_GSFRAME_STACKPTR as the run where the
     * bit had merely survived from an earlier boot.
     *
     * So "walk the cores" is not a general-purpose primitive. It is safe when
     * nothing is executing the state being changed and unsafe otherwise, and
     * nothing in this tree can guarantee the first condition for an arbitrary
     * guest page.
     *
     * The bit therefore stays exactly where the 13/13 suite verified it: set at
     * prepare, from the policy flag, once per core at load. That is enough for the
     * OPT-IN contract - a caller who wants #BP intercepted sets the flag before
     * loading. It is not enough to toggle at runtime, and pretending otherwise
     * has now cost two machines.
     */
    return 0;
}

/*
 * 9.588 (P1-1): program the DR registers of every core.
 *
 * WHAT THE HARDWARE ACTUALLY NEEDS, and why it is split in two
 *
 *   SVM keeps Dr7 and Dr6 in the VMCB StateSaveArea, but keeps NO Dr0-Dr3
 *   there - the state save area has exactly one 64-bit Dr7 and one Dr6. So VMRUN
 *   reloads the CONTROL half of the debug registers from the VMCB and leaves the
 *   ADDRESS half exactly as the host had it. Both halves therefore have to be
 *   written, in two different places, from the same walk:
 *
 *     address  -> physical DR0-DR3 (yghv_hv_x64.asm, no intrinsic)
 *     Ln/RW/LEN-> this core's VMCB StateSaveArea.Dr7, which VMRUN reloads
 *
 *   Writing DR7 physically would be pointless: VMRUN overwrites it from the VMCB
 *   on the way in, and the host's own DR7 is restored from HSAVE on the way out.
 *   That asymmetry is also why our breakpoints cannot leak into the host: host
 *   DR7 keeps its L bits clear, so the addresses we planted are inert there.
 *
 * WHY THE WALK IS SAFE HERE (and why the #BP walk was not)
 *
 *   9.374 disabled yghv_hv_bp_int3_apply_all after two 0x139s, and the lesson
 *   recorded there is precise: walking cores from PASSIVE is fine, what is not
 *   fine is changing the state of a PAGE another process is executing at that
 *   moment. A DR breakpoint touches no page and no instruction byte - it only
 *   writes registers that belong to each core's own VM context. So the condition
 *   that made the #BP walk unsafe does not arise.
 *
 *   The walk is still the reason this is done from PASSIVE: KeSetSystemGroup-
 *   AffinityThread is a PASSIVE-only call, and each core must be programmed from
 *   its own context for the writes to land in the right registers.
 */
typedef struct _YGHV_HV_DR_APPLY_CONTEXT {
    UINT64 Dr7;
    UINT64 Addr[4];     /* YGHV_BP_DR_SLOTS; 0 = untouched slot */
} YGHV_HV_DR_APPLY_CONTEXT, *PYGHV_HV_DR_APPLY_CONTEXT;

static
NTSTATUS
SvDrApplyOnCore (
    _In_opt_ PVOID Context
    )
{
    int registers[4];   // EAX, EBX, ECX, and EDX
    UINT64 high, low;
    PVIRTUAL_PROCESSOR_DATA vpData;
    PYGHV_HV_DR_APPLY_CONTEXT ctx = (PYGHV_HV_DR_APPLY_CONTEXT)Context;
    int s;

    if (!ARGUMENT_PRESENT(Context)) {
        InterlockedIncrement64(&g_DrApplyMisses);
        return STATUS_SUCCESS;
    }

    __cpuidex(registers, CPUID_FAKE_VPD, CPUID_FAKE_VPD);
    if (registers[2] != 'SSV1') {
        InterlockedIncrement64(&g_DrApplyMisses);
        return STATUS_SUCCESS;
    }

    high = registers[3];
    low = registers[0] & MAXUINT32;
    vpData = reinterpret_cast<PVIRTUAL_PROCESSOR_DATA>(high << 32 | low);
    if (!vpData) {
        InterlockedIncrement64(&g_DrApplyMisses);
        return STATUS_SUCCESS;
    }

    /*
     * Addresses first, then the bits that enable them. The order matters if this
     * core ever ran the guest in between, which it cannot - we are pinned and in
     * host context - but enabling before the address is planted would arm a slot
     * pointing at whatever the host left there.
     */
    for (s = 0; s < 4; s++) {
        YghvHvWriteDr((UINT32)s, ctx->Addr[s]);
    }

    vpData->GuestVmcb.StateSaveArea.Dr7 = ctx->Dr7;
    vpData->GuestVmcb.ControlArea.VmcbClean = 0;

    InterlockedIncrement64(&g_DrApplyHits);
    return STATUS_SUCCESS;
}

/*
 * 9.588 (P1-1): recompute the DR state from mem_bp's table and push it to every
 * core. Called from mem_bp.c on arm, on remove and on clear, so it is a
 * re-program rather than an "arm" - with no breakpoints left it writes the
 * baseline Dr7 and four zero addresses, which is exactly the disarm.
 *
 * Returns 1 when the walk completed on every core, 0 otherwise. A partial walk
 * must be reported as a failure rather than assumed: half the cores armed is
 * both wrong and visible to the guest.
 */
/*
 * 9.608 -- THE DR7 APPLY COUNTERS WERE static AND HAD NO READER.
 *
 * Three counters record what actually happened when a DR breakpoint is armed:
 *   g_DrApplyHits      cores that got the new Dr7
 *   g_DrApplyMisses    cores that could not resolve their VPD (CPUID failed)
 *   g_DrApplyFailures  the per-processor walk failed entirely
 *
 * All three were file-static and nothing outside this file could read them, so
 * "mem-bp dr says OK" was the ONLY observable -- and it is exactly the claim in
 * question. Measured with a live target writing the watched page ~200 times:
 * count=1, dr=1, hits=0. Either the VMCB never got Dr7 (misses > 0) or it did
 * and the #DB never credited the hit. Without these numbers those two are
 * indistinguishable, which is the same defect shape as every other finding in
 * this session: the observation existed and went nowhere.
 */
extern "C" VOID yghv_hv_dr7_apply_stats(UINT64 *out)
{
    if (!out) return;
    out[0] = (UINT64)InterlockedCompareExchange64(&g_DrApplyHits, 0, 0);
    out[1] = (UINT64)InterlockedCompareExchange64(&g_DrApplyMisses, 0, 0);
    out[2] = (UINT64)InterlockedCompareExchange64(&g_DrApplyFailures, 0, 0);
    /* 9.608: what the WALK saw, so "no core answered" and "no callback ran" are
     * distinguishable. A walk that reports 0 completed with 0 hits AND 0 misses
     * never executed a callback at all. */
    out[3] = (UINT64)InterlockedCompareExchange64(&g_WalkCoreCount, 0, 0);
    out[4] = (UINT64)InterlockedCompareExchange64(&g_WalkIndexFailures, 0, 0);
    out[5] = (UINT64)InterlockedCompareExchange64(&g_WalkLastIndex, 0, 0);
}

extern "C" int yghv_hv_dr7_apply_all(VOID)
{
    YGHV_HV_DR_APPLY_CONTEXT ctx;
    UINT64 dr7 = 0;
    NTSTATUS st;

    RtlZeroMemory(&ctx, sizeof(ctx));
    (void)yghv_bp_dr_snapshot(&dr7, ctx.Addr);
    ctx.Dr7 = dr7;

    st = SvExecuteOnEachProcessor(SvDrApplyOnCore, &ctx, nullptr);
    if (!NT_SUCCESS(st)) {
        InterlockedIncrement64(&g_DrApplyFailures);
        return 0;
    }
    return 1;
}

static
NTSTATUS
SvDevirtualizeProcessor (
    _In_opt_ PVOID Context
    )
{
    int registers[4];   // EAX, EBX, ECX, and EDX
    UINT64 high, low;
    PVIRTUAL_PROCESSOR_DATA vpData;
    PSHARED_VIRTUAL_PROCESSOR_DATA* sharedVpDataPtr;

    if (!ARGUMENT_PRESENT(Context))
    {
        goto Exit;
    }

    //
    // Ask SimpleSVM hypervisor to deactivate itself. If the hypervisor is
    // installed, this ECX is set to 'SSVM', and EDX:EAX indicates an address
    // of per processor data to be freed.
    //
    __cpuidex(registers, CPUID_UNLOAD_SIMPLE_SVM, CPUID_UNLOAD_SIMPLE_SVM);
    /*
     * 9.378: this check now means what it says. It compared against 'SSVM', which
     * the leaf never produced, so this function always returned without doing
     * anything - and SvDevirtualizeAllProcessors, whose whole job is to bring the
     * cores back to bare metal before teardown, was a no-op. See the note at the
     * leaf for the crash that proved it (0x1E at svm_core_ipi_cleanup+0x5F).
     */
    if (registers[2] != 'SSVM')
    {
        SvDebugPrint("SvDevirtualizeProcessor: not virtualized, nothing to do\n");
        goto Exit;
    }

    SvDebugPrint("The processor has been de-virtualized.\n");

    //
    // Get an address of per processor data indicated by EDX:EAX.
    //
    high = registers[3];
    low = registers[0] & MAXUINT32;
    vpData = reinterpret_cast<PVIRTUAL_PROCESSOR_DATA>(high << 32 | low);
    NT_ASSERT(vpData->HostStackLayout.Reserved1 == MAXUINT64);

    //
    // Save an address of shared data, then free per processor data.
    //
    sharedVpDataPtr = static_cast<PSHARED_VIRTUAL_PROCESSOR_DATA*>(Context);
    *sharedVpDataPtr = vpData->HostStackLayout.SharedVpData;
    /* 9.760: the same dangling-entry fix as the failure path -- see the note there.
     * This is the NORMAL unload path, i.e. the one every sc stop takes, so this is
     * the site that mattered for the three post-unload memory_corruption crashes. */
    yghv_hv_unregister_vpd(vpData);
    SvFreePageAlingedPhysicalMemory(vpData);

Exit:
    return STATUS_SUCCESS;
}

/*!
    @brief      De-virtualize all virtualized processors.

    @details    This function execute a callback to de-virtualize a processor on
                all processors, and frees shared data when the callback returned
                its pointer from a hypervisor.
 */
_IRQL_requires_max_(APC_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
static
VOID
SvDevirtualizeAllProcessors (
    VOID
    )
{
    PSHARED_VIRTUAL_PROCESSOR_DATA sharedVpData;

    sharedVpData = nullptr;

    //
    // De-virtualize all processors and free shared data when returned.
    //
    NT_VERIFY(NT_SUCCESS(SvExecuteOnEachProcessor(SvDevirtualizeProcessor,
                                                  &sharedVpData,
                                                  nullptr)));
    if (sharedVpData != nullptr)
    {
        /*
         * 9.783c: DO NOT FREE THE MSRPM WHILE A CORE CAN STILL WALK IT.
         *
         * sharedVpData is returned by whichever core answered 'SSVM', and the
         * code below freed MsrPermissionsMap immediately. But every VMCB still
         * carries that page's physical address:
         *
         *     VpData->GuestVmcb.ControlArea.MsrpmBasePa = msrpmPa.QuadPart;
         *
         * (line 6658) and MSR_PROT stays enabled -- SvDevirtualizeProcessor
         * sets ExitVm and resumes the guest to bare metal, it does not rewrite
         * the control area. A core that is still inside VMRUN and takes an
         * intercepted MSR access therefore has the CPU read MSR permission bits
         * out of freed nonpaged pool.
         *
         * Measured today: no core answers in the shipped stub configuration
         * (live vpd = 0xc, invmrun = 0), so this is latent rather than live --
         * which is exactly why it must be closed by a test and not by luck. If
         * a core is still in VMRUN the page is deliberately NOT freed: a leak
         * on an unload that already went wrong is the smaller fault than a
         * VMCB pointing at reused pool.
         */
        if (yghv_hv_invmrun_count() != 0)
        {
            yghv_trace_u64("devirt: shared vpd kept, cores in vmrun",
                           (UINT64)yghv_hv_invmrun_count());
        }
        else
        {
            SvFreeContiguousMemory(sharedVpData->MsrPermissionsMap);
            SvFreePageAlingedPhysicalMemory(sharedVpData);
            /* M3 F2: if this was the failed load's block, it is now freed;
             * a later rollback must not free it a second time. On the normal
             * path g_yghv_hvFailedSharedVp is always nullptr: no effect. */
            if (g_yghv_hvFailedSharedVp == sharedVpData)
                g_yghv_hvFailedSharedVp = nullptr;
        }
    }
}

/*!
    @brief          Build the MSR permissions map (MSRPM).

    @details        This function sets up MSRPM to intercept to IA32_MSR_EFER,
                    as suggested in "Extended Feature Enable Register (EFER)"
                    ----
                    Secure Virtual Machine Enable (SVME) Bit
                    Bit 12, read/write. Enables the SVM extensions. (...) The
                    effect of turning off EFER.SVME while a guest is running is
                    undefined; therefore, the VMM should always prevent guests
                    from writing EFER.
                    ----

                    Each MSR is controlled by two bits in the MSRPM. The LSB of
                    the two bits controls read access to the MSR and the MSB
                    controls write access. A value of 1 indicates that the
                    operation is intercepted. This function locates an offset for
                    IA32_MSR_EFER and sets the MSB bit. For details of logic, see
                    "MSR Intercepts".

    @param[in,out]  MsrPermissionsMap - The MSRPM to set up.
 */
_IRQL_requires_same_
static
VOID
SvBuildMsrPermissionsMap (
    _Inout_ PVOID MsrPermissionsMap
    )
{
    constexpr UINT32 BITS_PER_MSR = 2;
    constexpr UINT32 SECOND_MSR_RANGE_BASE = 0xc0000000;
    constexpr UINT32 SECOND_MSRPM_OFFSET = 0x800 * CHAR_BIT;
    RTL_BITMAP bitmapHeader;
    ULONG offsetFrom2ndBase, offset;

    //
    // Setup and clear all bits, indicating no MSR access should be intercepted.
    //
    RtlInitializeBitMap(&bitmapHeader,
                        static_cast<PULONG>(MsrPermissionsMap),
                        SVM_MSR_PERMISSIONS_MAP_SIZE * CHAR_BIT
                        );
    RtlClearAllBits(&bitmapHeader);

    //
    // Compute an offset from the second MSR permissions map offset (0x800) for
    // IA32_MSR_EFER in bits. Then, add an offset until the second MSR
    // permissions map.
    //
    offsetFrom2ndBase = (IA32_MSR_EFER - SECOND_MSR_RANGE_BASE) * BITS_PER_MSR;
    offset = SECOND_MSRPM_OFFSET + offsetFrom2ndBase;

    //
    // Set the MSB bit indicating write accesses to the MSR should be intercepted.
    //
    RtlSetBits(&bitmapHeader, offset + 1, 1);
}

/*!
    @brief      Build pass-through style page tables used in nested paging.

    @details    This function build page tables used in Nested Page Tables. The
                page tables are used to translate from a guest physical address
                to a system physical address and pointed by the NCr3 field of
                VMCB, like the traditional page tables are pointed by CR3.

                The nested page tables built in this function are set to
                translate a guest physical address to the same system physical
                address. For example, guest physical address 0x1000 is
                translated into system physical address 0x1000.

                In order to save memory to build nested page tables, 2MB large
                pages are used (as opposed to the standard pages that describe
                translation only for 4K granularity. Also, only up to 1 TB of
                translation is built. 1GB huge pages are not used due to VMware
                not supporting this feature.

    @param[out] SharedVpData - Out buffer to build nested page tables.
 */
_IRQL_requires_same_
static
VOID
SvBuildNestedPageTables (
    _Out_ PSHARED_VIRTUAL_PROCESSOR_DATA SharedVpData
    )
{
    ULONG64 pdptBasePa, pdBasePa, translationPa;

    //
    // Build only two PML4 entries. Those entries have subtables that control up to
    // 1 TB physical memory. PFN points to a base physical address of the page
    // directory pointer table.
    //
    for (ULONG64 pml4Index = 0; pml4Index < 2; pml4Index++) {
        PPML4_ENTRY_2MB pml4e = &SharedVpData->Pml4Entries[pml4Index];
        PPML4E_TREE pml4eTree = &SharedVpData->Pml4eTrees[pml4Index];

        //
        // Set the US (User) bit of all nested page table entries to be translated
        // without #VMEXIT, as all guest accesses are treated as user accesses at
        // the nested level. Also, the RW (Write) bit of nested page table entries
        // that corresponds to guest page tables must be 1 since all guest page
        // table accesses are threated as write access. See "Nested versus Guest
        // Page Faults, Fault Ordering" for more details.
        //
        // Those settings do not lower security since permission checks are done
        // twice independently: based on guest page tables, and nested page tables.
        // See "Nested versus Guest Page Faults, Fault Ordering" for more details.
        //
        pdptBasePa = MmGetPhysicalAddress(&pml4eTree->PdptEntries).QuadPart;
        pml4e->Fields.PageFrameNumber = pdptBasePa >> PAGE_SHIFT;
        pml4e->Fields.Valid = 1;
        pml4e->Fields.Write = 1;
        pml4e->Fields.User = 1;

        //
        // One PML4 entry controls 512 page directory pointer entires.
        //
        for (ULONG64 pdptIndex = 0; pdptIndex < 512; pdptIndex++)
        {
            //
            // PFN points to a base physical address of the page directory table.
            //
            pdBasePa = MmGetPhysicalAddress(&pml4eTree->PdEntries[pdptIndex][0]).QuadPart;
            pml4eTree->PdptEntries[pdptIndex].Fields.PageFrameNumber = pdBasePa >> PAGE_SHIFT;
            pml4eTree->PdptEntries[pdptIndex].Fields.Valid = 1;
            pml4eTree->PdptEntries[pdptIndex].Fields.Write = 1;
            pml4eTree->PdptEntries[pdptIndex].Fields.User = 1;

            //
            // One page directory entry controls 512 page directory entries.
            //
            // We do not explicitly configure PAT in the NPT entry. The consequences
            // of this are: 1) pages whose PAT (Page Attribute Table) type is the
            // Write-Combining (WC) memory type could be treated as the
            // Write-Combining Plus (WC+) while it should be WC when the MTRR type is
            // either Write Protect (WP), Writethrough (WT) or Writeback (WB), and
            // 2) pages whose PAT type is Uncacheable Minus (UC-) could be treated
            // as Cache Disabled (CD) while it should be WC, when MTRR type is WC.
            //
            // While those are not desirable, this is acceptable given that 1) only
            // introduces additional cache snooping and associated performance
            // penalty, which would not be significant since WC+ still lets
            // processors combine multiple writes into one and avoid large
            // performance penalty due to frequent writes to memory without caching.
            // 2) might be worse but I have not seen MTRR ranges configured as WC
            // on testing, hence the unintentional UC- will just results in the same
            // effective memory type as what would be with UC.
            //
            // See "Memory Types" (7.4), for details of memory types,
            // "PAT-Register PA-Field Indexing", "Combining Guest and Host PAT Types",
            // and "Combining PAT and MTRR Types" for how the effective memory type
            // is determined based on Guest PAT type, Host PAT type, and the MTRR
            // type.
            //
            // The correct approach may be to look up the guest PTE and copy the
            // caching related bits (PAT, PCD, and PWT) when constructing NTP
            // entries for non RAM regions, so the combined PAT will always be the
            // same as the guest PAT type. This may be done when any issue manifests
            // with the current implementation.
            //
            for (ULONG64 pdIndex = 0; pdIndex < 512; pdIndex++)
            {
                //
                // PFN points to a base physical address of system physical address
                // to be translated from a guest physical address. Set the PS
                // (LargePage) bit to indicate that this is a large page and no
                // subtable exists.
                //
                translationPa = (pml4Index * 512 * 512) + (pdptIndex * 512) + pdIndex;
                pml4eTree->PdEntries[pdptIndex][pdIndex].Fields.PageFrameNumber = translationPa;
                pml4eTree->PdEntries[pdptIndex][pdIndex].Fields.Valid = 1;
                pml4eTree->PdEntries[pdptIndex][pdIndex].Fields.Write = 1;
                pml4eTree->PdEntries[pdptIndex][pdIndex].Fields.User = 1;
                pml4eTree->PdEntries[pdptIndex][pdIndex].Fields.LargePage = 1;
            }
        }
    }
}

/*!
    @brief      Test whether the current processor support the SVM feature.

    @details    This function tests whether the current processor has enough
                features to run SimpleSvm, especially about SVM features.

    @result     TRUE if the processor supports the SVM feature; otherwise, FALSE.
 */
_IRQL_requires_same_
_Check_return_
static
BOOLEAN
SvIsSvmSupported (
    VOID
    )
{
    BOOLEAN svmSupported;
    int registers[4];   // EAX, EBX, ECX, and EDX
    ULONG64 vmcr;

    svmSupported = FALSE;

    //
    // Test if the current processor is AMD one. An AMD processor should return
    // "AuthenticAMD" from CPUID function 0. See "Function 0h-Maximum Standard
    // Function Number and Vendor String".
    //
    __cpuid(registers, CPUID_MAX_STANDARD_FN_NUMBER_AND_VENDOR_STRING);
    if ((registers[1] != 'htuA') ||
        (registers[3] != 'itne') ||
        (registers[2] != 'DMAc'))
    {
        goto Exit;
    }

    //
    // Test if the SVM feature is supported by the current processor. See
    // "Enabling SVM" and "CPUID Fn8000_0001_ECX Feature Identifiers".
    //
    __cpuid(registers, CPUID_PROCESSOR_AND_PROCESSOR_FEATURE_IDENTIFIERS_EX);
    if ((registers[2] & CPUID_FN8000_0001_ECX_SVM) == 0)
    {
        goto Exit;
    }

    //
    // Test if the Nested Page Tables feature is supported by the current
    // processor. See "Enabling Nested Paging" and "CPUID Fn8000_000A_EDX SVM
    // Feature Identification".
    //
    __cpuid(registers, CPUID_SVM_FEATURES);
    if ((registers[3] & CPUID_FN8000_000A_EDX_NP) == 0)
    {
        goto Exit;
    }

    //
    // Test if the SVM feature can be enabled. When VM_CR.SVMDIS is set,
    // EFER.SVME cannot be 1; therefore, SVM cannot be enabled. When
    // VM_CR.SVMDIS is clear, EFER.SVME can be written normally and SVM can be
    // enabled. See "Enabling SVM".
    //
    vmcr = __readmsr(SVM_MSR_VM_CR);
    if ((vmcr & SVM_VM_CR_SVMDIS) != 0)
    {
        goto Exit;
    }

    svmSupported = TRUE;

Exit:
    return svmSupported;
}

/* ==========================================================================
 * 9.443: ONE SYSTEM THREAD PER CORE, BECAUSE THE VMRUN FRAME MUST OWN ITS STACK.
 * ==========================================================================
 *
 * WHY THE OLD MODEL CANNOT WORK ANY MORE
 *
 * 9.442 established that a guest which is the caller's continuation EXECUTES THE
 * FUNCTION'S `return`, so control flows back out of SvVirtualizeProcessor and
 * SvExecuteOnEachProcessor advances to the next core - while the vmrun frame stays
 * suspended forever. With the guest replaced by our own stub (9.443) that failure
 * mode is gone, but a second one appears immediately: YghvHvLaunchVm no longer
 * returns AT ALL. So SvExecuteOnEachProcessor, a plain for-loop on ONE thread,
 * would block on the first core and never virtualise the other eleven.
 *
 * The fix is the model the rest of this tree already uses for residents
 * (yghv_os_guest_thread in main.c): one system thread per core, each pinned with
 * KeSetSystemAffinityThread, each calling SvVirtualizeProcessor on its own. Then:
 *
 *   - every core's VMRUN frame is suspended on ITS OWN thread stack;
 *   - no thread is shared between cores, so advancing to "the next core" cannot
 *     strand a frame belonging to a thread that has moved on;
 *   - when the stop flag is seen, that core's SvHandleVmExit sets ExitVm, SvLV20
 *     resumes the stub, the stub parks, and the thread is free to terminate;
 *   - YghvHvEntry returns as soon as all threads have been CREATED, which is what
 *     "the hypervisor is up" means for this design.
 *
 * DriverUnload sets the stop flag and waits for the stopped counter to reach the core
 * count - a number that now actually moves (see the VMMCALL case). If the wait
 * times out the VMCB/NPT guard still refuses to free, so a stuck core leaks rather
 * than being handed freed pages.
 */
typedef struct _SV206_CORE_THREAD_CONTEXT
{
    PSHARED_VIRTUAL_PROCESSOR_DATA SharedVpData;
    ULONG CoreIndex;
    volatile LONG Status;
    volatile LONG State;      /* DEF-06: ABSENT/CREATED/PREPARED/RUNNING/EXITED/FAILED */
} SV206_CORE_THREAD_CONTEXT, *PSV206_CORE_THREAD_CONTEXT;

/* DEF-06: record the current processor's core lifecycle state on the context of
 * the thread that registered itself for this processor (YghvHvCoreThread, at
 * entry, after setting affinity). Called only from SvVirtualizeProcessor /
 * YghvHvCoreThread on the core itself. */
static void yghv_hv_core_state_cur(LONG state)
{
    ULONG pcpu = KeGetCurrentProcessorNumber();
    PSV206_CORE_THREAD_CONTEXT ctx;
    if (pcpu >= SVM206_MAX_THREADS)
        return;
    ctx = static_cast<PSV206_CORE_THREAD_CONTEXT>(g_yghv_hvCoreActiveCtx[pcpu]);
    if (ctx != nullptr)
        InterlockedExchange(&ctx->State, state);
}

/*
 * 9.445: A NOINLINE WRAPPER, SO THE CALL INTO THE LOOP IS A REAL CALL.
 *
 * SvVirtualizeProcessor is a large static function and the optimiser would otherwise
 * be free to inline it into YghvHvCoreThread. It does not matter for the exit path any
 * more (YghvHvLaunchVm records the stack itself), but keeping this as a distinct frame
 * makes the call chain in a crash dump readable: YghvHvCoreThread -> YghvHvVirtualizeC
 * -> SvVirtualizeProcessor -> YghvHvLaunchVm.
 */
__declspec(noinline)
static LONG YghvHvVirtualizeC(PSHARED_VIRTUAL_PROCESSOR_DATA SharedVpData)
{
    return (LONG)SvVirtualizeProcessor(SharedVpData);
}

/*
 * 9.551: one intercepted instruction, called from the real-guest path only.
 *
 * YghvHvTickVmmcall is a leaf in yghv_hv_x64.asm that executes a single
 * `vmmcall` and returns. It exists because the only other `vmmcall` in this tree is
 * inside YghvHvGuestStub - instructions the GUEST runs, which C cannot call.
 *
 * Why the real-guest path needs it: that path returns out of SvVirtualizeProcessor
 * inside the guest, so VMRUN never unwinds and the stopped counter (the _Asm alias)
 * never rises from the host side. main.c waits on exactly that counter before
 * DriverUnload returns; when it times out the image is unmapped under a live core
 * and the next instruction
 * after `vmrun` - `vmsave` - faults: 0xD1 at YghvHvLaunchVm+0x1E, measured twice.
 *
 * A single tick gives the handler an exit to answer, which is the same protocol stub
 * mode has used since 9.443.
 */
extern "C" void YghvHvTickVmmcall(VOID);

static VOID yghv_hv_real_guest_tick(VOID)
{
    YghvHvTickVmmcall();
}

static VOID YghvHvCoreThread(PVOID Context)
{
    PSV206_CORE_THREAD_CONTEXT ctx =
        static_cast<PSV206_CORE_THREAD_CONTEXT>(Context);

    KeSetSystemAffinityThread((KAFFINITY)(1ULL << ctx->CoreIndex));
    {
        ULONG pcpu = KeGetCurrentProcessorNumber();
        if (pcpu < SVM206_MAX_THREADS)
            g_yghv_hvCoreActiveCtx[pcpu] = ctx;
    }

    /*
     * 9.445: ENTER THE LOOP DIRECTLY. NO TRAMPOLINE, NO CAPTURED STACK.
     *
     * YghvHvLaunchVm now records this thread's real RSP itself, before it switches to
     * the per-core host stack - that is the one place where both facts are in hand at
     * once. Nothing here has to compute or pass a stack pointer, which is what four
     * earlier attempts got wrong in four different ways (0x1E / 0x0E / 0x50 / 0xF7).
     *
     * This call does not return on the normal path: YghvHvLaunchVm is "should never
     * return to here". After a stop, YghvHvLeaveToHost ends the thread from ASM, on
     * this thread's own stack, without unwinding this frame.
     *
     * It DOES return on the early-out path (hypervisor already installed) and on
     * allocation failure, so the status is recorded and the thread ends normally.
     */
/* M3 fault injection: validate the opt-in scenario macros right where the
 * hook is compiled. Unset (the default) removes this block and the hook below
 * completely, leaving the shipping path unchanged. */
#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT != 0)
#  if (YGHV_FAULT_INJECT < 1) || (YGHV_FAULT_INJECT > 4)
#    error "YGHV_FAULT_INJECT must be 1..4 (or undefined)"
#  endif
#  if (YGHV_FAULT_INJECT >= 2)
#    if !defined(YGHV_FAULT_INJECT_CORE)
#      error "YGHV_FAULT_INJECT_CORE required for scenarios 2..4"
#    endif
#    if (YGHV_FAULT_INJECT_CORE < 1) || (YGHV_FAULT_INJECT_CORE >= SVM206_MAX_THREADS)
#      error "YGHV_FAULT_INJECT_CORE out of range"
#    endif
#  endif
#endif
#if defined(YGHV_FAULT_INJECT) && ((YGHV_FAULT_INJECT == 2) || (YGHV_FAULT_INJECT == 3) || (YGHV_FAULT_INJECT == 4))
    if (ctx->CoreIndex == YGHV_FAULT_INJECT_CORE)
    {
#if YGHV_FAULT_INJECT == 2
        ctx->Status = STATUS_UNSUCCESSFUL;
        InterlockedExchange(&ctx->State, YGHV_CORE_FAILED);
        yghv_trace_u64("fi: core fail injected idx", (UINT64)ctx->CoreIndex);
#elif YGHV_FAULT_INJECT == 3
        {
            LARGE_INTEGER fiDelay;

            yghv_trace_u64("fi: barrier stall core idx", (UINT64)ctx->CoreIndex);
            fiDelay.QuadPart = -10000;             /* 1 ms relative */
            while (yghv_hv_vmrun_stop_pending() == 0)
                KeDelayExecutionThread(KernelMode, FALSE, &fiDelay);
            yghv_trace_u64("fi: barrier timeout released idx", (UINT64)ctx->CoreIndex);
            ctx->Status = STATUS_UNSUCCESSFUL;
            InterlockedExchange(&ctx->State, YGHV_CORE_FAILED);
        }
#elif YGHV_FAULT_INJECT == 4
        ctx->Status = STATUS_UNSUCCESSFUL;
        InterlockedExchange(&ctx->State, YGHV_CORE_FAILED);
        yghv_trace_u64("fi: stop ack shortfall core idx", (UINT64)ctx->CoreIndex);
#endif
    }
    else
#endif
    ctx->Status = YghvHvVirtualizeC(ctx->SharedVpData);
    yghv_trace_u64("hv core thread returned: idx", (UINT64)ctx->CoreIndex);
    yghv_trace_u64("hv core thread returned: status", (UINT64)(ULONG)ctx->Status);
    if (NT_SUCCESS((NTSTATUS)ctx->Status))
    {
        /* In real-guest mode (the default) a successful return means the core
         * has finished virtualizing and the guest is now executing the resumed
         * context: the core is RUNNING, not exited. Only the stub path returns
         * here after a stop, which is a genuine exit. */
        if (yghv_hv_real_guest_mode())
            yghv_hv_core_state_cur(YGHV_CORE_RUNNING);
        else
            yghv_hv_core_state_cur(YGHV_CORE_EXITED);
    }
    else
        yghv_hv_core_state_cur(YGHV_CORE_FAILED);

    /*
     * 9.551: ON THE REAL-GUEST PATH, GIVE THE STOP HANDSHAKE SOMETHING TO ANSWER.
     *
     * Reaching this line means YghvHvVirtualizeC returned. In stub mode that only
     * happens after VMRUN unwound (the stub took its `vmmcall`, the handler set
     * ExitVm, SvLV20 resumed past the loop), so the counter below is an honest "this
     * core is out". In RealGuestMode it happens because the GUEST executed the
     * function's own `return` - VMRUN never unwound, and the core is still inside
     * the VMRUN loop with the image about to be unmapped under it.
     *
     * The difference matters because main.c waits for this counter to reach the core
     * count before DriverUnload returns. Stub mode reaches it; real-guest mode
     * incremented it from inside the guest and then terminated the thread there, so
     * VMRUN stayed suspended - measured as 0xD1 at YghvHvLaunchVm+0x1E (`vmsave`, the
     * first instruction after `vmrun`).
     *
     * So on this path, tick once before terminating. That `vmmcall` is intercepted
     * (it is in the prepared set), the handler runs YghvHvVmrunShouldExit, and the
     * EXISTING exit protocol takes the core out properly: ExitVm -> SvLV20 -> NRip,
     * which is the stub's own loop head, and from there YghvHvLeaveToHost ends the
     * thread from the host side exactly as 9.445 designed.
     *
     * Opt-in on the same flag that created the need: with RealGuestMode off, the
     * code below is the proven path byte-for-byte.
     *
     * M3 review fix: ONLY a successful virtualization may enter the tick loop.
     * A core whose YghvHvVirtualizeC failed (status != success) never entered a
     * guest, so ticking a vmmcall forever on it would leave the thread resident in
     * the image and the stopped counter short of the created count, and the
     * teardown would then run under a live core. A failed core falls through to
     * the exited-counter increment and terminates like the stub path does.
     */
    if (NT_SUCCESS((NTSTATUS)ctx->Status) && yghv_hv_real_guest_mode())
    {
        /*
         * 9.573: STAY ALIVE. THIS IS THE FIX FOR THE 0xD1, AND 9.551 WAS THE BUG.
         *
         * 9.551 put a SINGLE tick here and then fell through to the terminate below.
         * Its reasoning was "a single tick is enough because the stop request is
         * already set by the time DriverUnload reaches the waiter" - and that is
         * exactly backwards. This line is reached when the GUEST finishes
         * SvVirtualizeProcessor and returns, i.e. SECONDS OR MINUTES BEFORE anyone
         * asks us to stop. Ticking once, and then terminating, means:
         *
         *   1. the thread that OWNS THE SUSPENDED VMRUN FRAME ends itself;
         *   2. its kernel stack - the one YghvHvLaunchVm is still running on - is
         *      discarded by the scheduler;
         *   3. the core keeps executing the guest (which is fine and is the whole
         *      point of RealGuestMode) while the frame it will eventually return
         *      into no longer exists;
         *   4. at unload, `sc stop` waits for a counter that can now never move,
         *      times out, DriverUnload returns, the image is unmapped, and the
         *      first instruction after `vmrun` faults on a dead code page.
         *
         * Measured at that point: invmrun at unload = 0x6 (stub mode: 0x0).
         * That 0x6 was NOT "the stop signal was too weak". It was six cores whose
         * thread-of-record had already been destroyed by the guest itself.
         *
         * 9.569's force-devirtualize could not help either: clearing SVME ejects a
         * core only at its NEXT #VMEXIT, and it cannot reanimate a dead stack.
         *
         * So: the thread must never end while VMRUN is suspended on its stack. Loop
         * on the tick instead. Two behaviours fall out of this, both required:
         *
         *   stop not requested -> the tick returns, we loop; the thread lives, the
         *                         stack stays valid, and every iteration gives the
         *                         stop handshake an exit to answer.
         *   stop requested     -> the VMMCALL case sets ExitVm, SvLV20 takes the
         *                         YghvHvLeaveToHost path with HostExitRsp, and the
         *                         thread is terminated FROM THE HOST SIDE, on its own
         *                         stack, with EFER.SVME already clear. This call does
         *                         not return in that case - which is why there is no
         *                         exit condition here.
         *
         * The one thing this loop must NOT do is return: returning would fall into
         * the terminate below and destroy the stack again.
         */
        /*
         * 9.574: THE TICK LOOP MUST YIELD THE PROCESSOR, NOT OCCUPY IT.
         *
         * 9.573 got the lifetime right (the thread must not end) and the scheduling
         * wrong. Measured difference between the two configurations, same build:
         *
         *   6 cores  (CoreCount unset): entries=6/6, stable 23 s, unload 0.04-0.05 s,
         *                               invmrun=0x0. Two clean rounds.
         *   12 cores (CoreCount=12):    entries=12/12, RUNNING, then within ~20 s
         *                               0x101 CLOCK_WATCHDOG_TIMEOUT.
         *
         * The dump says exactly which shape of starvation it was:
         *   FAULTING_PROCESSOR: 4
         *   FAILURE_BUCKET: CLOCK_WATCHDOG_TIMEOUT_INTERRUPTS_DISABLED_nt!KiSystemCall64
         * i.e. a processor sat in a kernel path with interrupts disabled and never
         * came back to take its clock interrupt.
         *
         * That is not a hypervisor defect, it is an accounting one. 9.573's loop was
         * `for (;;) { spin 200000; vmmcall; }` - a BUSY thread that never yields.
         * Each virtualised core therefore had one kernel thread burning it at 100%
         * forever. With 6 of 12 virtualised there were still 6 logical CPUs for
         * Windows to schedule its clock handling on, and the machine survived. With
         * 12 of 12 there were NONE, and the watchdog fired.
         *
         * The fix is not "spin less". A spin that yields is a contradiction: either
         * the thread gives the CPU back or it does not. So this loop BLOCKS between
         * ticks - KeDelayExecutionThread(KernelMode, FALSE, -10000) = 1 ms - which
         * is the same primitive the fallback loop below already uses (and the reason
         * that loop was written that way). While the thread sleeps, Windows runs; the
         * VMRUN frame's stack stays valid because the thread was never terminated.
         *
         * 1 ms between ticks is ~1000 stop-handshake opportunities per second per
         * core. That is three orders of magnitude more than the unload waiter needs,
         * and it costs no measurable CPU. The number is deliberately left at the
         * timer granularity instead of being tuned: this platform's real timer floor
         * is ~16 ms for user-requested resolution (measured in the handoff doc), so
         * asking for 1 ms is already an underestimate, never an overrun.
         */
        for (;;)
        {
            LARGE_INTEGER tickDelay;

            yghv_hv_real_guest_tick();

            tickDelay.QuadPart = -10000;          /* 1 ms, relative */
            KeDelayExecutionThread(KernelMode, FALSE, &tickDelay);
        }
    }

#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT == 4)
    if (ctx->CoreIndex != YGHV_FAULT_INJECT_CORE)
#endif
    InterlockedIncrement(&g_yghv_hvCoresExitedAsm);   /* 9.555: same object as the ASM inc */

    /*
     * Reached only on the early-out / error paths above. Terminate through a volatile
     * pointer so the compiler keeps this frame: written directly, the optimiser emits
     * a tail call (`add rsp,20h ; pop rbx ; jmp PsTerminateSystemThread`), and if the
     * callee ever returns there is no frame left and the thread dies inside
     * KiStartSystemThread.
     */
    {
        typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);
        static PFN_TERMINATE_THREAD volatile terminateFn = &PsTerminateSystemThread;

        terminateFn(STATUS_SUCCESS);
    }

    /* Only reached if the call above returned, which it should not. */
    for (;;)
    {
        LARGE_INTEGER delay;

        delay.QuadPart = -10000;    /* 1 ms, relative */
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
}

/*!
    @brief      Virtualizes all processors on the system.

    @details    This function attempts to virtualize all processors on the
                system, and returns STATUS_SUCCESS if all processors are
                successfully virtualized. If any processor is not virtualized,
                this function de-virtualizes all processors and returns an error
                code.

    @result     STATUS_SUCCESS on success; otherwise, an appropriate error code.
 */
/*
 * DEF-06: the single reclaimer for per-core thread handles and context blocks.
 * Called only after the cores have been asked to stop and the stopped count was
 * waited on (entry-failure path inside SvVirtualizeAllProcessors, or DriverUnload).
 * Waits boundedly on each thread object; frees the ctx only after the wait
 * returned STATUS_SUCCESS (a timeout is NOT success: STATUS_TIMEOUT is
 * non-negative, so NT_SUCCESS must not be used here), otherwise leaves both in
 * place (a leak is safer than a freed ctx read by a running thread). Returns the
 * number of thread objects that were actually confirmed terminated and reaped;
 * callers must not tear down below a still-live core. Idempotent: null slots
 * are skipped.
 */
extern "C" ULONG yghv_hv_reap_core_threads(VOID)
{
    ULONG i;
    ULONG reaped = 0;
    ULONG unreaped = 0;

    for (i = 0; i < SVM206_MAX_THREADS; i++)
    {
        HANDLE h = g_yghv_hvCoreThreads[i];
        PVOID ctx = g_yghv_hvCoreCtx[i];
        if (h != nullptr)
        {
            PVOID tObj = nullptr;
            LARGE_INTEGER tmo;
            tmo.QuadPart = -10000000;   /* 1 s, relative */
            if (NT_SUCCESS(ObReferenceObjectByHandle(h, THREAD_ALL_ACCESS,
                                                      *PsThreadType, KernelMode,
                                                      &tObj, NULL)))
            {
                NTSTATUS ws = KeWaitForSingleObject(tObj, Executive, KernelMode,
                                                    FALSE, &tmo);
                ObDereferenceObject(tObj);
                if (ws == STATUS_SUCCESS)
                {
                    ZwClose(h);
                    g_yghv_hvCoreThreads[i] = nullptr;
                    if (ctx != nullptr)
                    {
                        ULONG a;
                        for (a = 0; a < SVM206_MAX_THREADS; a++)
                        {
                            if (g_yghv_hvCoreActiveCtx[a] == ctx)
                                g_yghv_hvCoreActiveCtx[a] = nullptr;
                        }
                        ExFreePoolWithTag(ctx, '2CvS');
                        g_yghv_hvCoreCtx[i] = nullptr;
                    }
                    reaped += 1;
                }
                else
                {
                    unreaped += 1;   /* thread still alive: keep ctx and handle */
                }
            }
            else
            {
                unreaped += 1;
            }
        }
    }
    yghv_trace_u64("hv core reap: threads reaped", reaped);
    yghv_trace_u64("hv core reap: threads unreaped", unreaped);
    return reaped;
}

/* DEF-06: number of core thread handles still owned (not yet confirmed
 * terminated and reaped). Callers use this as a teardown gate: a non-zero
 * answer means at least one created core thread is still alive, so shared
 * data structures it can still reach must be retained, not freed. */
extern "C" ULONG yghv_hv_live_core_threads(VOID)
{
    ULONG i;
    ULONG live = 0;

    for (i = 0; i < SVM206_MAX_THREADS; i++)
    {
        if (g_yghv_hvCoreThreads[i] != nullptr)
            live += 1;
    }
    return live;
}

/* M3 F2: release what a FAILED SvVirtualizeAllProcessors() load left behind.
 * Caller: yghv_entry_rollback() (main.c), ONLY after the reaper has confirmed
 * every created core thread terminated (live == 0). Safe to call twice and on
 * paths that already released everything (returns 0, prints 0 freed).
 *
 * Gate is deliberately NOT yghv_hv_vmrun_stopped_count(): FI-4's target core
 * skips its stopped increment, so that count stays created-1 forever even
 * after every thread is dead. The reaper's per-thread wait result is the only
 * fact that proves no core thread can still reach VPD/shared/MSRPM.
 * Must run at PASSIVE (ExFreePoolWithTag / MmFreeContiguousMemory). */
extern "C" ULONG yghv_hv_release_failed_load_residuals(_Out_opt_ UINT64 *VmcbSlotsCleared)
{
    UINT64 slots = 0;
    int before;
    ULONG i, live = 0, freed, msrpmFreed = 0, sharedFreed = 0;
    PSHARED_VIRTUAL_PROCESSOR_DATA s;

    if (VmcbSlotsCleared != nullptr)
        *VmcbSlotsCleared = 0;

    /* Defense in depth: the caller already checked liveNow == 0 after the
     * reaper. Re-check here directly on the handle table (static array in this
     * TU, no call) so a future caller cannot bypass the rule. */
    for (i = 0; i < SVM206_MAX_THREADS; i++)
    {
        if (g_yghv_hvCoreThreads[i] != nullptr)
            live += 1;
    }
    if (live != 0)
    {
        yghv_trace_u64("pfail residual: refused, live core threads", (UINT64)live);
        return 0;                       /* conservative retention; never free */
    }

    before = yghv_hv_vpd_count();
    freed  = (ULONG)yghv_hv_free_residual_vpd(&slots);   /* gate 1: VPDs + VMCB PA slots */

    /* gate 2: shared block LAST, after every VPD referencing it is gone.
     * Take ownership and clear the static BEFORE freeing (idempotent on repeat). */
    s = g_yghv_hvFailedSharedVp;
    g_yghv_hvFailedSharedVp = nullptr;
    if (s != nullptr)
    {
        if (s->MsrPermissionsMap != nullptr)
        {
            SvFreeContiguousMemory(s->MsrPermissionsMap);   /* MSRPM first */
            s->MsrPermissionsMap = nullptr;
            msrpmFreed = 1;
        }
        SvFreePageAlingedPhysicalMemory(s);                 /* then shared block */
        sharedFreed = 1;
    }

    yghv_trace_u64("pfail residual: vpd before", (UINT64)before);
    yghv_trace_u64("pfail residual: vpd freed", (UINT64)freed);
    yghv_trace_u64("pfail residual: vmcb slots cleared", slots);
    yghv_trace_u64("pfail residual: msrpm freed", (UINT64)msrpmFreed);
    yghv_trace_u64("pfail residual: shared freed", (UINT64)sharedFreed);
    yghv_trace_u64("pfail residual: live core threads", (UINT64)live);

    if (VmcbSlotsCleared != nullptr)
        *VmcbSlotsCleared = slots;
    return freed;
}

_IRQL_requires_max_(APC_LEVEL)
_IRQL_requires_min_(PASSIVE_LEVEL)
_IRQL_requires_same_
_Check_return_
static
NTSTATUS
SvVirtualizeAllProcessors (
    VOID
    )
{
    NTSTATUS status;
    PSHARED_VIRTUAL_PROCESSOR_DATA sharedVpData;
    ULONG numOfProcessorsCompleted;

    sharedVpData = nullptr;
    numOfProcessorsCompleted = 0;

    //
    // Test whether the current processor supports all required SVM features. If
    // not, exit as error.
    //
    if (SvIsSvmSupported() == FALSE)
    {
        SvDebugPrint("SVM is not fully supported on this processor.\n");
        status = STATUS_HV_FEATURE_UNAVAILABLE;
        goto Exit;
    }

    /* ARCH-02b: cache CPUID 0x8000000A.EDX[7] DecodeAssist capability once,
     * before any core thread exists. The hot CR path only reads the scalar. */
    {
        int cpuinfo[4];
        __cpuid(cpuinfo, CPUID_SVM_FEATURES);
        g_yghv_hvDecodeAssistSupported =
            (UINT8)((cpuinfo[3] & CPUID_NPT_FEATURE_DECODEASSIST) ? 1u : 0u);
    }

    //
    // Allocate a data structure shared across all processors. This data is
    // page tables used for Nested Page Tables.
    //
#pragma prefast(suppress : __WARNING_MEMORY_LEAK, "Ownership is taken on success.")
    sharedVpData = static_cast<PSHARED_VIRTUAL_PROCESSOR_DATA>(
        SvAllocatePageAlingedPhysicalMemory(sizeof(SHARED_VIRTUAL_PROCESSOR_DATA)));
    if (sharedVpData == nullptr)
    {
        SvDebugPrint("Insufficient memory.\n");
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    //
    // Allocate MSR permissions map (MSRPM) onto contiguous physical memory.
    //
    sharedVpData->MsrPermissionsMap = SvAllocateContiguousMemory(
                                                    SVM_MSR_PERMISSIONS_MAP_SIZE);
    if (sharedVpData->MsrPermissionsMap == nullptr)
    {
        SvDebugPrint("Insufficient memory.\n");
        status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    //
    // Build nested page table and MSRPM.
    //
#if !defined(YGHV_206B_GNPT)
    SvBuildNestedPageTables(sharedVpData);
#endif
    SvBuildMsrPermissionsMap(sharedVpData->MsrPermissionsMap);

    //
    // 9.443: ONE THREAD PER CORE. See the note at YghvHvCoreThread for why the old
    // SvExecuteOnEachProcessor(SvVirtualizeProcessor, ...) cannot work once the
    // guest is a stub: that guest never returns, so a single-threaded for-loop
    // would stop at core 0 and leave the rest unvirtualised.
    //
    // Threads are CREATED here and not joined: each one lives inside its own VMRUN
    // loop for as long as the hypervisor is up. DriverUnload stops them by setting
    // g_VmrunStopRequested and waiting on the stopped counter.
    //
    {
        ULONG numOfProcessors = yghv_hv_core_limit(
            KeQueryActiveProcessorCountEx(ALL_PROCESSOR_GROUPS));   /* 9.525 */
        ULONG created = 0;

        if (numOfProcessors > SVM206_MAX_THREADS)
        {
            numOfProcessors = SVM206_MAX_THREADS;
        }

        /* DEF-06: fresh lifecycle records for this virtualization pass. */
        for (ULONG k = 0; k < SVM206_MAX_THREADS; k++)
        {
            g_yghv_hvCoreThreads[k] = nullptr;
            g_yghv_hvCoreCtx[k] = nullptr;
            g_yghv_hvCoreActiveCtx[k] = nullptr;
        }

        for (ULONG i = 0; i < numOfProcessors; i++)
        {
            PROCESSOR_NUMBER processorNumber;
            HANDLE threadHandle = nullptr;
            NTSTATUS st;

            st = KeGetProcessorNumberFromIndex(i, &processorNumber);
            if (!NT_SUCCESS(st))
            {
                numOfProcessorsCompleted = created;
                status = st;
                goto Exit;
            }

            /*
             * The context has to outlive the thread's use of it, and the thread
             * never returns in the normal case - so it is allocated, not stacked.
             * One small nonpaged block per core, leaked only if the thread never
             * exits, which is the same lifetime as the VMRUN loop itself.
             */
            PSV206_CORE_THREAD_CONTEXT ctx =
                static_cast<PSV206_CORE_THREAD_CONTEXT>(
                    ExAllocatePoolWithTag(NonPagedPool,
                                          sizeof(SV206_CORE_THREAD_CONTEXT),
                                          '2CvS'));
            if (ctx == nullptr)
            {
                numOfProcessorsCompleted = created;
                status = STATUS_INSUFFICIENT_RESOURCES;
                goto Exit;
            }
            RtlZeroMemory(ctx, sizeof(*ctx));
            ctx->SharedVpData = sharedVpData;
            ctx->CoreIndex = i;
            ctx->Status = (LONG)STATUS_PENDING;
            ctx->State = YGHV_CORE_CREATED;
            g_yghv_hvCoreCtx[i] = ctx;

            st = PsCreateSystemThread(&threadHandle,
                                      THREAD_ALL_ACCESS,
                                      nullptr,
                                      nullptr,
                                      nullptr,
                                      YghvHvCoreThread,
                                      ctx);
            if (!NT_SUCCESS(st))
            {
                ExFreePoolWithTag(ctx, '2CvS');
                g_yghv_hvCoreCtx[i] = nullptr;
                numOfProcessorsCompleted = created;
                status = st;
                goto Exit;
            }

            /*
             * The handle is kept so DriverUnload can wait on the thread object if
             * it ever needs to; the stopped counter is the primary signal.
             */
            g_yghv_hvCoreThreads[i] = threadHandle;

            created += 1;
            InterlockedIncrement(&g_yghv_hvCoresStarted);
        }

        numOfProcessorsCompleted = created;
        if (created == 0)
        {
            status = STATUS_UNSUCCESSFUL;
            goto Exit;
        }

        /*
         * DEF-06: STARTUP BARRIER. Thread creation is not virtualization.
         * Wait until every created core has reached RUNNING (launch guard passed,
         * about to enter VMRUN) or until one reports FAILED/EXITED or the bound
         * expires. We are at PASSIVE here; KeDelayExecutionThread yields the
         * current core so the thread pinned to it can run.
         */
        {
            LARGE_INTEGER waitTick;
            ULONG waits = 0;
            ULONG ready = 0;
            ULONG failed = 0;

            waitTick.QuadPart = -10000;   /* 1 ms */
            for (;;)
            {
                ULONG k;
                ready = 0;
                failed = 0;
                for (k = 0; k < created; k++)
                {
                    PSV206_CORE_THREAD_CONTEXT kctx =
                        static_cast<PSV206_CORE_THREAD_CONTEXT>(g_yghv_hvCoreCtx[k]);
                    LONG s = (kctx != nullptr) ? InterlockedCompareExchange(&kctx->State, 0, 0) : YGHV_CORE_FAILED;
                    if (s == YGHV_CORE_RUNNING)
                        ready += 1;
                    else if (s == YGHV_CORE_FAILED || s == YGHV_CORE_EXITED)
                        failed += 1;
                }
                if (ready == created)
                {
                    status = STATUS_SUCCESS;
                    break;
                }
                if (failed != 0)
                {
                    for (k = 0; k < created; k++)
                    {
                        PSV206_CORE_THREAD_CONTEXT dctx =
                            static_cast<PSV206_CORE_THREAD_CONTEXT>(g_yghv_hvCoreCtx[k]);
                        yghv_trace_u64("hv core barrier: state k", (UINT64)k);
                        yghv_trace_u64("hv core barrier: state value", (UINT64)((dctx != nullptr) ? InterlockedCompareExchange(&dctx->State, 0, 0) : 0xFFFFFFFF));
                    }
                    status = STATUS_UNSUCCESSFUL;
                    break;
                }
                if (waits >= 10000)
                {
                    status = STATUS_IO_TIMEOUT;
                    break;
                }
                waits += 1;
                KeDelayExecutionThread(KernelMode, FALSE, &waitTick);
            }
            yghv_trace_u64("hv core barrier: created", created);
            yghv_trace_u64("hv core barrier: ready", ready);
            yghv_trace_u64("hv core barrier: failed", failed);
            yghv_trace_u64("hv core barrier: waits", waits);
            if (!NT_SUCCESS(status))
                goto Exit;
        }
    }

Exit:
    if (!NT_SUCCESS(status))
    {
        /* M3 F2: record the shared block owned by this FAILED load. The
         * success path never sets this. Cleared by whoever frees it. */
        g_yghv_hvFailedSharedVp = sharedVpData;
        //
        // On failure, after successful allocation of shared data.
        //
        if (numOfProcessorsCompleted != 0)
        {
            //
            // If one or more processors have already been virtualized,
            // de-virtualize any of those processors, and free shared data.
            //
            NT_ASSERT(sharedVpData != nullptr);
            /*
             * 9.783: ASK THE CORES TO LEAVE, AND WAIT, BEFORE FREEING ANYTHING.
             *
             * This branch used to call SvDevirtualizeAllProcessors() and
             * return. That is not enough, and the gap is the whole failure:
             * SvCreateThreads above started N threads that are already inside
             * YghvHvCoreThread, i.e. inside VMRUN, running THIS IMAGE's stub.
             * SvDevirtualizeAllProcessors sets each VMCB's exit reason, but a
             * core parked in the guest does not look at its VMCB until it
             * takes an exit -- and nothing here kicks it or waits for it.
             *
             * The caller then frees sharedVpData (this function's caller runs
             * npt_cleanup(&g_npt)) and DriverEntry returns failure, so the
             * image is unmapped while those cores still execute it and still
             * translate through the NPT that was just torn down. That is the
             * 0xD1-at-YghvHvLaunchVm+0x1e sequence already recorded for a live
             * core over dead code pages.
             *
             * DriverUnload solves this the same way and for the same reason:
             * request first (the flag is cheap and harmless), then kick the
             * parked cores, then wait on the counter that means 'this core has
             * left the guest for good' -- yghv_hv_vmrun_stopped_count(), which
             * 9.443 established is incremented once per core AFTER SvLV20 unwound
             * it, not per heartbeat.
             *
             * The wait is bounded and the bound asks a question with an answer:
             * wait for the cores THIS function created, not for every logical
             * CPU (9.556's lesson -- the unsatisfiable bound that made every
             * unload cost 2-4 s). If a core never checks in, the loop ends and
             * the failure is reported rather than hidden; freeing shared data
             * under a live core would be the worse outcome either way.
             */
            {
                extern int yghv_hv_vmrun_stopped_count(VOID);
                extern void yghv_hv_vmrun_stop_request(VOID);
                extern LONG yghv_hv_kick_parked_cores(VOID);

                ULONG waitFor = numOfProcessorsCompleted;
                ULONG waited = 0;

                yghv_hv_vmrun_stop_request();

                while ((ULONG)yghv_hv_vmrun_stopped_count() < waitFor &&
                       waited < 20000)
                {
                    volatile ULONG spin;

                    /* 9.462: kick on every pass -- a core parked in hlt does
                     * not wake itself, and Windows does not know it is there. */
                    (void)yghv_hv_kick_parked_cores();
                    for (spin = 0; spin < 2000; spin++)
                    {
                        YieldProcessor();
                    }
                    waited++;
                }
                yghv_trace_u64("pfail: cores asked to leave", (UINT64)waitFor);
                {
                    ULONG stoppedNow = (ULONG)yghv_hv_vmrun_stopped_count();
                    yghv_trace_u64("pfail: cores reported stopped", (UINT64)stoppedNow);
                    yghv_trace_u64("pfail: wait passes used", (UINT64)waited);
                    if (stoppedNow >= waitFor)
                    {
                        SvDevirtualizeAllProcessors();
                        yghv_hv_reap_core_threads();
                    }
                    else
                    {
                        /* M3 review fix: never devirtualize, reap or free the
                         * shared data while a created core has not reported
                         * stopped. Retain VPDs, contexts and shared data; the
                         * caller's rollback consults yghv_hv_live_core_threads()
                         * and defers the rest of the teardown for the same reason.
                         * A conservative retention on an already-failed load is the
                         * smaller fault than freeing under a live core. */
                        yghv_trace_u64("pfail: not all stopped, teardown deferred",
                                       (UINT64)(waitFor - stoppedNow));
                        yghv_trace_u64("pfail: live core threads",
                                       (UINT64)yghv_hv_live_core_threads());
                    }
                }
            }
        }
        else
        {
            //
            // If none of processors has not been virtualized, simply free
            // shared data.
            //
            if (sharedVpData != nullptr)
            {
                if (sharedVpData->MsrPermissionsMap != nullptr)
                {
                    SvFreeContiguousMemory(sharedVpData->MsrPermissionsMap);
                }
                SvFreePageAlingedPhysicalMemory(sharedVpData);
                g_yghv_hvFailedSharedVp = nullptr;   /* freed here; rollback must not */
            }
        }
    }
    return status;
}

/*!
    @brief      An entry point of this driver.

    @param[in]  DriverObject - A driver object.
    @param[in]  RegistryPath - Unused.

    @result     STATUS_SUCCESS on success; otherwise, an appropriate error code.
 */
_Use_decl_annotations_
EXTERN_C
NTSTATUS
YghvHvEntry (
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
    )
{
    NTSTATUS status;
    UNICODE_STRING objectName;
    OBJECT_ATTRIBUTES objectAttributes;
    PCALLBACK_OBJECT callbackObject;
    PVOID callbackRegistration;

    UNREFERENCED_PARAMETER(RegistryPath);

    SV_DEBUG_BREAK();

    callbackRegistration = nullptr;
    DriverObject->DriverUnload = SvDriverUnload;

    //
    // Opts-in no-execute (NX) nonpaged pool when available for security. By
    // defining POOL_NX_OPTIN as 1 and calling this function, nonpaged pool
    // allocation by the ExAllocatePool family with the NonPagedPool flag
    // automatically allocates NX nonpaged pool on Windows 8 and later versions
    // of Windows, while on Windows 7 where NX nonpaged pool is unsupported,
    // executable nonpaged pool is returned as usual.
    //
    ExInitializeDriverRuntime(DrvRtPoolNxOptIn);

    //
    // Registers a power state callback (SvPowerCallbackRoutine) to handle
    // system sleep and resume to manage virtualization state.
    //
    // First, opens the \Callback\PowerState callback object provides
    // notification regarding power state changes. This is a system defined
    // callback object that was already created by Windows. To open a system
    // defined callback object, the Create parameter of ExCreateCallback must be
    // FALSE (and AllowMultipleCallbacks is ignore when the Create parameter is
    // FALSE).
    //
    objectName = RTL_CONSTANT_STRING(L"\\Callback\\PowerState");
    objectAttributes = RTL_CONSTANT_OBJECT_ATTRIBUTES(&objectName,
                                                      OBJ_CASE_INSENSITIVE);
    status = ExCreateCallback(&callbackObject, &objectAttributes, FALSE, TRUE);
    if (!NT_SUCCESS(status))
    {
        SvDebugPrint("Failed to open the power state callback object.\n");
        goto Exit;
    }

    //
    // Then, registers our callback. The open callback object must be
    // dereferenced.
    //
    callbackRegistration = ExRegisterCallback(callbackObject,
                                              SvPowerCallbackRoutine,
                                              nullptr);
    ObDereferenceObject(callbackObject);
    if (callbackRegistration == nullptr)
    {
        SvDebugPrint("Failed to register a power state callback.\n");
        status = STATUS_UNSUCCESSFUL;
        goto Exit;
    }

    //
    // Virtualize all processors on the system.
    //
    status = SvVirtualizeAllProcessors();

Exit:
    if (NT_SUCCESS(status))
    {
        //
        // On success, save the registration handle for un-registration.
        //
        NT_ASSERT(callbackRegistration);
        g_PowerCallbackRegistration = callbackRegistration;
    }
    else
    {
        //
        // On any failure, clean up stuff as needed.
        //
        if (callbackRegistration != nullptr)
        {
            ExUnregisterCallback(callbackRegistration);
        }
    }
    return status;
}

/*!
    @brief      Driver unload callback.

    @details    This function de-virtualize all processors on the system.

    @param[in]  DriverObject - Unused.
 */
_Use_decl_annotations_
static
VOID
SvDriverUnload (
    PDRIVER_OBJECT DriverObject
    )
{
    UNREFERENCED_PARAMETER(DriverObject);

    SV_DEBUG_BREAK();

    //
    // Unregister the power state callback.
    //
    NT_ASSERT(g_PowerCallbackRegistration);
    ExUnregisterCallback(g_PowerCallbackRegistration);

    //
    // De-virtualize all processors on the system.
    //
    SvDevirtualizeAllProcessors();
}

/*!
    @brief      9.246 step206-B coexist unload hook.

    @details    Called from YuanGuardHV's own DriverUnload when
                YGHV_206B_COEXIST is built (main.c re-registers ITS DriverUnload
                after YghvHvEntry, so SvDriverUnload above is never reached by
                the SCM). Performs upstream's unload sequence — unregister the
                power callback, then devirtualize every processor via the
                ring-0 CPUID backdoor — after which yghv's DriverUnload
                continues with its own teardown (control device, NPT, SVM).
 */
/*
 * 9.399: release the power callback WITHOUT walking the cores.
 *
 * DriverUnload needs this half even when the stop flag already stopped every
 * VMRUN loop, because ExUnregisterCallback has nothing to do with the cores. The
 * walk is the other half, and it is only safe when a core failed to stop.
 */
extern "C" int yghv_hv_power_callback_release(VOID)
{
    if (g_PowerCallbackRegistration != nullptr) {
        ExUnregisterCallback(g_PowerCallbackRegistration);
        g_PowerCallbackRegistration = nullptr;
    }
    return 1;
}

extern "C"
VOID
YghvHvCoopUnload (
    VOID
    )
{
    if (g_PowerCallbackRegistration != nullptr) {
        ExUnregisterCallback(g_PowerCallbackRegistration);
        g_PowerCallbackRegistration = nullptr;
    }
    /*
     * 9.571: FORCE THE STUCK CORES OFF FIRST, THEN ASK NICELY.
     *
     * SvDevirtualizeAllProcessors below is the polite path: it runs a CPUID on
     * every processor and lets each one leave the guest on its own way out. That
     * works when the core is executing our stub loop, and it does nothing at all
     * when the core is somewhere we cannot steer - which is exactly the
     * RealGuestMode failure: the guest ran a Windows thread's `return`, and VMRUN
     * never came back.
     *
     * So before the polite path, walk every VMCB we recorded and clear SVME in its
     * LIVE guest EFER state. A core that is still inside VMRUN then finds SVME=0
     * on its next #VMEXIT and is ejected with VMEXIT_INVALID instead of having a
     * host-held #VMEXIT forced into a Windows thread's instruction stream.
     *
     * THE HONEST LIMIT, WRITTEN DOWN BECAUSE IT DECIDES WHETHER THIS HELPS:
     *
     *   This requires the core to take SOME exit. A core that is executing guest
     *   code which only touches instructions we intercept will take one within
     *   microseconds. A core sitting in a Windows idle loop may take much longer,
     *   and a core that never exits again will never see the cleared value.
     *   The wait after this is therefore bounded and reports what it saw - it does
     *   not pretend to guarantee anything.
     */
    /*
     * 9.572: the forced walk is COMPILED OUT by default.
     *
     * It is not wrong - in stub mode it ran and the unload was clean - but it only
     * exists to rescue a mode that is now pinned off, and a rescue path that never
     * runs is dead code that still costs a physical read/write per core on every
     * unload. Kept behind the same switch as the mode it serves, so the two can
     * never drift apart: arm one, arm both.
     */
    /*
     * 9.783c: THE CONDITION WAS NEGATED, SO 'COMPILED OUT' MEANT 'COMPILED IN'.
     *
     * It read `#if !(defined(YGHV_REAL_GUEST_PINNED) && YGHV_REAL_GUEST_PINNED)`,
     * i.e. the walk was INCLUDED whenever the macro was absent -- the exact
     * opposite of this comment and of the mode's own gate at the top of
     * yghv_hv_real_guest_mode():
     *
     *     #if defined(YGHV_REAL_GUEST_PINNED) && YGHV_REAL_GUEST_PINNED
     *     return 0;              // real-guest mode is OFF
     *
     * and build.bat never defines the macro, so every unload performed one
     * MDL-based physical read (plus a write when SVME was set) per recorded
     * core on a path the source calls dead. It is also what made the
     * rejected-PA write in yghv_hv_force_devirtualize reachable in a default
     * build at all -- that consumer is hardened now, and this makes the two
     * switches agree so the path cannot come back unnoticed.
     */
#if defined(YGHV_REAL_GUEST_PINNED) && YGHV_REAL_GUEST_PINNED
    /*
     * 9.573: armed together with the mode, on the SAME switch, so the two can never
     * drift apart. With 9.573's keep-alive fix this should now find nothing to do
     * (invmrun should be 0 by its own path); it stays as the belt to that braces,
     * and `force-devirt` counters in the dump tell us which of the two actually
     * closed the gap. If rounds > 0 and touched > 0 on a clean unload, the keep-alive
     * was not enough and the report will say so.
     */
    yghv_hv_force_devirtualize();
#endif
    SvDevirtualizeAllProcessors();
}

/*
 * 9.571: CLEAR SVME IN EVERY LIVE VMCB, FROM A CORE THAT IS NOT IN A GUEST.
 *
 * Called from YghvHvCoopUnload, i.e. from the thread running DriverUnload. Whether
 * that thread is virtualized is not something this code may assume - so every
 * entry is reached through yghv_pa_write() by PHYSICAL address, which is a kernel
 * API that does not care which core is executing it and does not depend on the
 * guest's page tables.
 *
 * Why not just flip the bit in the VMCB in memory we can see: see the note at the
 * recording site (9.571). Physical is the only addressing that is correct from
 * both sides of the guest/host boundary during teardown.
 */
extern "C" ULONG yghv_hv_force_devirtualize(VOID)
{
    ULONG touched = 0;
    ULONG i;

    for (i = 0; i < SVM206_MAX_VPD; i++)
    {
        LONG64 vmcbPa = InterlockedCompareExchange64(&g_yghv_hvCoreVmcbPa[i], 0, 0);
        UINT64 efer;
        UINT64 off;

        /*
         * 9.783: VALIDATE THE ADDRESS BEFORE TRUSTING IT AS PHYSICAL.
         *
         * A non-zero slot was treated as a live VMCB frame. It is a recording
         * of what SvPrepareForVirtualization was ASKED to use, written before
         * that function's own launch guard ran -- so it can hold a value the
         * guard rejected. A 2^48 PA reaches yghv_pa_write_u64() as PFN 2^36,
         * and this walk then writes 8 bytes into an arbitrary frame.
         *
         * Same three tests the launch guard applies at the recording site:
         * non-zero, page-aligned, below the architectural physical limit. A
         * value that fails them is not a frame this driver ever owned.
         */
        if (vmcbPa == 0 ||
            ((UINT64)vmcbPa & 0xFFF) != 0 ||
            (UINT64)vmcbPa >= (1ULL << 48))
            continue;

        /*
         * The guest EFER lives in the VMCB Save State Area. Compute the offset from
         * the driver's own structure rather than a literal: the ASM indexes the
         * same layout, and a hand-written constant here would be a second copy of
         * it that nothing checks.
         */
        {
            PVIRTUAL_PROCESSOR_DATA probe = (PVIRTUAL_PROCESSOR_DATA)0;
            off = (UINT64)((ULONG_PTR)&probe->GuestVmcb.StateSaveArea.Efer);
        }

        if (!yghv_pa_read_u64((UINT64)vmcbPa + off, &efer))
            continue;

        if ((efer & EFER_SVME) == 0)
            continue;

        efer &= ~(UINT64)EFER_SVME;
        if (yghv_pa_write_u64((UINT64)vmcbPa + off, efer))
            touched += 1;
    }

    InterlockedExchange(&g_yghv_hvForceDevirtRounds,
                        InterlockedIncrement(&g_yghv_hvForceDevirtRounds));
    InterlockedExchangeAdd(&g_yghv_hvForceDevirtTouched, (LONG)touched);
    /*
     * 9.783i: THE COUNTERS ARE NOW REPORTED, NOT JUST INCREMENTED.
     *
     * The note at the call site promises that these numbers tell a dump reader
     * which of the two mechanisms closed the gap -- the keep-alive wait or this
     * forced walk. Nothing ever read them: both are file-static and were only
     * incremented, so the promise could not be kept by looking at anything.
     * Emitting them here costs one trace line per call, and this function runs
     * once per unload at most.
     */
    yghv_trace_u64("force-devirt: rounds",
                   (UINT64)InterlockedCompareExchange(&g_yghv_hvForceDevirtRounds, 0, 0));
    yghv_trace_u64("force-devirt: touched", (UINT64)touched);
    return touched;
}

/*!
    @brief      PowerState callback routine.

    @details    This function de-virtualize all processors when the system is
                exiting system power state S0 (ie, the system is about to sleep
                etc), and virtualize all processors when the system has just
                reentered S0 (ie, the system has resume from sleep etc).

                Those operations are required because virtualization is cleared
                during sleep.

                For the meanings of parameters, see ExRegisterCallback in MSDN.

    @param[in]  CallbackContext - Unused.
    @param[in]  Argument1 - A PO_CB_XXX constant value.
    @param[in]  Argument2 - A value of TRUE or FALSE.
 */
_Use_decl_annotations_
static
VOID
SvPowerCallbackRoutine (
    PVOID CallbackContext,
    PVOID Argument1,
    PVOID Argument2
    )
{
    UNREFERENCED_PARAMETER(CallbackContext);

    //
    // PO_CB_SYSTEM_STATE_LOCK of Argument1 indicates that a system power state
    // change is imminent.
    //
    if (Argument1 != reinterpret_cast<PVOID>(PO_CB_SYSTEM_STATE_LOCK))
    {
        goto Exit;
    }

    if (Argument2 != FALSE)
    {
        //
        // The system has just reentered S0. Re-virtualize all processors.
        //
        NT_VERIFY(NT_SUCCESS(SvVirtualizeAllProcessors()));
    }
    else
    {
        //
        // The system is about to exit system power state S0. De-virtualize all
        // processors.
        //
        SvDevirtualizeAllProcessors();
    }

Exit:
    return;
}
