#ifndef YGHV_CONTROL_IOCTL_H
#define YGHV_CONTROL_IOCTL_H

/*
 * 2026-12-26 M6 拆分: yghv_ctl_req_t 请求上下文，原本只定义在 control_device.c，
 * 迁移后 control_protect.c / control_mem.c 也需要该类型定义。
 * 字段列表、buf 复用（METHOD_BUFFERED 输入输出共享同一缓冲区）语义保持不变。
 */
typedef struct {
    void  *buf;
    ULONG  in_len;
    ULONG  out_len;
    ULONG  info;      /* reply length; handlers write it, the tail reads it */
    PIRP   irp;       /* only for IoGetRequestorProcess */
    ULONG  code;      /* the CTL code, for handlers that accept a pair (mem read/write) */
} yghv_ctl_req_t;

#include <ntddk.h>

#define YGHV_IOCTL_DEVICE_TYPE 0x5947
#define YGHV_METHOD_BUFFERED   0
#define YGHV_FILE_ANY_ACCESS   0

#define YGHV_CTL_CODE(DeviceType, Function, Method, Access) \
    (((DeviceType) << 16) | ((Access) << 14) | ((Function) << 2) | (Method))

#define IOCTL_YGHV_SET_TARGET \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x800, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_ADD_PAGE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x801, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_REMOVE_PAGE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x802, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_START_PROTECT \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x803, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_STOP_PROTECT \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x804, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_STATE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x805, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_TARGET \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x806, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_PAGES \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x807, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_HOOKS \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x808, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_CLEAR \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x809, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_SET_CONFIG \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x80A, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_CONFIG \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x80B, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_INSTALL_HOOK \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x80C, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_REMOVE_HOOK \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x80D, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_TARGETS \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x80E, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GET_LASTHIT \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x80F, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_ADD_PAGE_FOR_PID \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x810, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_REMOVE_PAGE_FOR_PID \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x811, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_SET_FAKE_MODE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x812, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/* 9.297 (A'): runtime TLB-flush strategy selector for the fake-write path.
   Values (as protect.c:354-364 ACTUALLY implements them):
           0 = legacy        TlbControl=1 + INVLPGA   (default; g_fake_tlb_mode
                                                       is zero-initialised)
           1 = FLUSH_ALL     TlbControl=2 + INVLPGA
           2 = FLUSH_ALL, no INVLPGA                  <- the arm that isolates
                                                         INVLPGA's contribution
           3 = legacy + INVLPGA                       <- IDENTICAL to mode 0
           4 = FLUSH_ALL, no INVLPGA, and the write path reopens the page in the
               main NPT instead of switching to alt (yghv_hv.cpp:5070-5075)
   Zero-length input reads the current value back (ULONG).

   9.739 -- THIS LIST WAS WRONG IN TWO WAYS, both of which would mislead anyone
   trying to reason about TLB behaviour:

     * mode 3 was documented as "TlbControl=1 + no INVLPGA (isolates INVLPGA's
       effect)". protect.c:360 sets *use_invlpga = 1, so mode 3 is INDISTINGUISHABLE
       from mode 0 in code. The arm that actually isolates INVLPGA is mode 2.
       (protect.c:332 makes the same claim about VmcbClean, but yghv_hv.cpp:5097
       writes VmcbClean = 0 unconditionally, so that difference does not exist
       either.)
     * mode 4 existed in the switch and was not listed here at all.

   Also worth knowing before reading any TLB experiment: BOTH surviving INVLPGA
   call sites are gated off by default (yghv_hv.cpp:5092 needs g_fake_mode==1,
   which is zero-initialised; yghv_hv.cpp:5361 needs g_fake_alt_active, which has
   no writer anywhere in the tree). 'A' mode selector only matters once fake mode
   is switched on. */
#define IOCTL_YGHV_SET_FAKE_TLB \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x813, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/* 9.299 (C line): SYNC GUARD — snapshot + poll, no NPT permission flip.
   Zero-length input reads back {mode, polls, hits, interval_ms, running, pages}.
   8-byte input: {ULONG enable, ULONG interval_ms}. */
#define IOCTL_YGHV_SET_SYNC \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x814, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/* Phase 1 (2026-10-11): page-table walk probe — Engine B foundation.
   Read: 16-byte input {ULONG pid, ULONG pad, ULONG_PTR va} -> 16 qwords out.
   Write: zero-length input -> reset walk stats. */
#define IOCTL_YGHV_PTE_PROBE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x815, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/* Phase 3 (2026-10-11): typed cross-process read/write (dual engine). */
#define IOCTL_YGHV_MEM_READ \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x816, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_MEM_WRITE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x817, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
/* Engine selection + diagnostics. */
#define IOCTL_YGHV_MEM_ENGINE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x818, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
/* Phase 4 (2026-10-11): page-table driven signature scan. */
#define IOCTL_YGHV_MEM_SCAN \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x819, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
/* Phase 2b (2026-10-11): self-built physical mapping window.
   Zero-length input = read diagnostics (11 qwords).
   4-byte input {ULONG op}: 1 = init, 0 = stop, 2 = reset stats. */
#define IOCTL_YGHV_SELFMAP \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x81A, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_SELFMAP_OUT_QWORDS 11
/* Phase 7 (2026-10-11): guard cooperation diagnostics.
   Zero-length input = read 5 qwords; 4-byte input {ULONG op}: 2 = reset. */
#define IOCTL_YGHV_MEM_COOP \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x81B, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_COOP_OUT_QWORDS 5
/* Phase 4b (2026-10-11): reverse scan — find VAs that map a physical frame.
   Input:  {ULONG pid, ULONG max_results, ULONG_PTR target_pa,
            ULONG_PTR range_start, ULONG_PTR range_end}
   Output: [0] status, [1] count, [2] pages_visited, [3..] VAs */
#define IOCTL_YGHV_MEM_SCAN_REV \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x81C, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
typedef struct {
    ULONG     pid;
    ULONG     max_results;
    ULONG_PTR target_pa;
    ULONG_PTR range_start;
    ULONG_PTR range_end;
} yghv_ioctl_scan_rev_t;
#define YGHV_SCAN_REV_OUT_HDR_QWORDS 3
/* Phase 6 (2026-10-11): island (direct-map) access.
   Zero-length input = read 8 qwords of diagnostics.
   32-byte input {ULONG64 va_a, pa_a, va_b, pa_b} = init with two probes.
   16-byte input {ULONG64 pa, ULONG64 len} = island read probe. */
#define IOCTL_YGHV_ISLAND \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x81D, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_ISLAND_OUT_QWORDS 8
/* Tier 4.1/4.3 (2026-10-11): split-view + cross-process aliasing.
   Zero-length input = 8 qwords of diagnostics.
   40-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     op 0 init / 1 stop / 2 split(gpa,real,decoy) / 3 unsplit(gpa)
     op 4 add-observer(cr3) / 5 remove-observer(cr3) / 6 pick(cr3) */
#define IOCTL_YGHV_VIEW \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x81F, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_VIEW_OUT_QWORDS 8
typedef struct {
    ULONG     op;
    ULONG     _pad;
    ULONG_PTR a;
    ULONG_PTR b;
    ULONG_PTR c;
} yghv_ioctl_view_t;
/* Tier 4.6 (2026-10-17): NPF watchpoints (debug-register superset).
   Zero-length input = 6 qwords diagnostics.
   32-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     op 0 add(gpa,kinds) / 1 remove(gpa) / 2 drain(a=max) / 3 reset */
/* Tier 4.6 (2026-10-17): NPF-based watchpoints.
   32-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     op 0 add(a=gpa, b=kinds) / 1 remove(a=gpa)
     op 2 drain  -> out[0]=count, out[1]=0,        then 4 qwords per event
     op 3 reset stats
     op 4 snapshot (9.368/A3, Tier 5.6) -> SAME LAYOUT as op 2, but:
           out[0]=copied, out[1]=depth-before-copy, then 4 qwords per event.
           NON-DESTRUCTIVE: does not advance the ring tail, so the same window
           can be read again. Truncation is visible as copied < depth. A caller
           that only ever snapshots and never drains will see `dropped` climb —
           draining is what frees slots. */
#define IOCTL_YGHV_WATCH \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x820, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_WATCH_OUT_HDR_QWORDS 2
/* Tier 4.2 (2026-10-17): time-dimension control (O(1) snapshot/rollback).
   32-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     op 0 track(gpa) / 1 untrack(gpa) / 2 snapshot(gpa)
     op 3 goto(gpa, version) / 4 current(gpa) */
#define IOCTL_YGHV_TIME \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x821, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_TIME_OUT_QWORDS 6
/* Tier 4.7 (2026-10-17): cache behaviour control (NPT PWT/PCD).
   Zero-length input = 6 qwords diagnostics.
   32-byte input {ULONG op, pad, ULONG_PTR a, b, c}: op 0 set(gpa,mode),
   1 set_alt(gpa,mode), 2 reset(gpa). */
#define IOCTL_YGHV_CACHE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x822, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
/* Tier 4.4 (2026-10-17): instruction-level access control.
   Zero-length input = 6 qwords diagnostics.
   32-byte input {ULONG op, pad, ULONG_PTR gpa, rip, kinds}: op 0 add,
   1 remove, 2 drain(a = max qwords). */
/* Tier 4.5 (2026-10-17): frame ownership takeover.
   Zero-length input = 8 qwords diagnostics.
   32-byte input {ULONG op, pad, ULONG_PTR a, b, c}:
     op 0 reserve(gpa, len)   op 1 release(slot)
     op 2 read(slot, off)     -> out[0..] = bytes
     op 3 list                -> out[0] = count, then per item 5 qwords */
/* Tier 7.2/7.7 (2026-10-18): failure isolation / graceful degradation.
   Zero-length input = 8 qwords:
     total, degraded, fatal, last_reason, last_a, last_b, last_c, reserved
   A rising `fatal` means the machine needed a bugcheck; `total - fatal` is how
   many abnormal conditions the guest survived. */
/* Tier 7.1/7.3 (2026-10-18): self-hiding + integrity self-check.
   Zero-length input = 8 qwords: guarded, hidden, verified, changed, probes,
                                hide_fail, hash_fail, reserved
   32-byte input {ULONG op, pad, a, b, c}:
     op 0 add(a=gpa, b=hide, c=hash, tag in in[4..7])
     op 1 remove(a=gpa)
     op 2 verify all      -> out[0] = changed count
     op 3 list            -> out[0] = count, then 6 qwords per entry
     op 4 arm core        -> out[0] = pages guarded */
/* 9.338 (2026-10-18): direct physical-frame access.
   Tier 1/2 have always had this internally (yghv_pa_read / yghv_pa_write) but
   it was never exposed, so a test wanting to touch a frame had to misuse
   mem-write by handing it a PHYSICAL address as if it were a VA. That mistake
   is what crashed the machine twice:
     0x3B  Engine A faults because the "VA" is not mapped (13th)
     0x1A  the memory manager tries to make that bogus VA resident (14th)
   A dedicated entry point removes the need to abuse another one.

   32-byte input {ULONG op, pad, ULONG_PTR a(pa), b(value|len), c(off)}:
     op 0 = read  (a=pa, b=len, c=off)  -> out[0]=got, then the bytes
     op 1 = write (a=pa, b=u64 value)   -> out[0]=ok
     op 2 = write bytes from in[4..]   -> in[1]=pa, in[2]=len */
/* Tier 7.4/7.5/7.6 (2026-10-18): exit-latency self-measurement, escape attempts,
   and the current attack surface. 32-byte input {ULONG op, pad, a, b}:
     op 0 stats   -> 14 qwords: escapes[6], total, last_kind, last_detail,
                                 last_a, last_b, exits, worst_cycles, total_cycles
     op 1 surface -> out[0]=count, then 3 qwords per entry (name[2], is_ioctl)
     op 2 reset   */
#define IOCTL_YGHV_SENTRY \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x828, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_SENTRY_OUT_QWORDS 14
/* 9.371 (Tier 9.2): authenticated control commands.
   32-byte input {ULONG op, pad, ULONG_PTR a, b} plus optional bytes after it:
     op 0 stats  -> 10 qwords: mode, key_len, accepted, rejected, would_reject,
                                bad_seq, no_tag, last_seq, selftest, reserved
     op 1 set key <- in[1]=key_len, key bytes at in[4..]
     op 2 set mode <- in[1]=0 off / 1 monitor / 2 enforce
     op 3 reset stats
     op 4 sign   <- in[1]=seq, in[2]=args_len, args at in[4..]
                 -> out[0]=1, tag (32 bytes) at out[1..4]
        The DRIVER signs on request so a client never re-derives the signed
        layout. A client that signs a different layout than the driver verifies is
        indistinguishable from a wrong key - the worst possible error message - so
        the layout lives in exactly one place. */
#define IOCTL_YGHV_AUTH \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x829, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_AUTH_OUT_QWORDS 10
#define IOCTL_YGHV_PA \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x827, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_GUARD \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x826, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_GUARD_OUT_QWORDS 8
#define IOCTL_YGHV_FAIL \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x825, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_FAIL_OUT_QWORDS 8
#define IOCTL_YGHV_FRAME \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x824, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_FRAME_OUT_QWORDS 8
#define IOCTL_YGHV_BP \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x823, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
/* Tier 4 prerequisite (2026-10-11): NPT remap experiment.
   Rewrites one GPA's NPT entry to point at a different SPA, then reports
   whether the guest actually observes the change.
   Input:  {ULONG gpa, ULONG spa, ULONG mode}   (mode 0 = main NPT, 1 = alt)
   Output: [0] status 1=ok, [1] previous spa, [2] new spa */
#define IOCTL_YGHV_NPT_REMAP \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x81E, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/*
 * 9.448: exit-coverage control and measurement.
 *
 * The 206 handler covers 35 exit codes; which of them are ARMED decides which can
 * ever fire. This IOCTL is the only way to change that set, and the only way to
 * read back which fired.
 *
 * Zero-length input -> read 4 qwords:
 *     [0] armed Misc1 mask
 *     [1] armed Misc2 mask
 *     [2] distinct exit codes observed so far (of 0x40..0x8D)
 *     [3] total exits counted (aggregated per-VCPU telemetry slots; yghv_hv_exits_count)
 *
 * 16-byte input {ULONG op, pad, ULONG m1, ULONG m2}:
 *     op 0 = read back (same as zero-length)
 *     op 1 = set the extra Misc1/Misc2 intercept bits (OR'd into every VMCB)
 *     op 2 = clear the extra bits (back to the pre-9.448 set)
 *     op 3 = arm "quiet"  (HLT + PAUSE only: the two that prove idle exits work)
 *     op 4 = arm "full"   (every Misc1/Misc2 bit this tree defines)
 *
 * WHY NOT ARMED BY DEFAULT: HLT fires on every idle transition and PAUSE on every
 * spinlock contention path, so arming them turns idle time into exits. This tree
 * is already ~12x slower than the pre-9.445 build (12 cores sit in guest VMRUN
 * loops), so the default build keeps exactly the set it had.
 */
#define IOCTL_YGHV_EXITMASK \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x82A, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_EXITMASK_OUT_QWORDS 11

/*
 * 9.449 (Tier 1.5): Engine A vs Engine B, head to head, on the same range.
 *
 * The plan claimed B is faster on large ranges and on large pages. This is the
 * command that TIMES it instead of asserting it. See mem_bench.c for how the
 * comparison is kept fair: same bytes, same pattern, same budget, and A runs
 * second so B gets the colder cache.
 *
 * Input is the same shape as MEM_SCAN so a caller can reuse its request, plus a
 * per-engine page budget:
 *   {ULONG pid, ULONG pat_len, ULONG page_budget, ULONG flags,
 *    ULONG_PTR range_start, ULONG_PTR range_end, UCHAR pattern[64], UCHAR mask[64]}
 *
 * Output (10 QWORDs), field for field yghv_bench_result_t:
 *   [0] a_cycles  [1] a_reads  [2] a_bytes  [3] a_hits
 *   [4] b_cycles  [5] b_reads  [6] b_bytes  [7] b_hits
 *   [8] pages_visited  [9] speedup_x100  [10] walk_cr3
 *
 * a_hits and b_hits are SEPARATE on purpose. A functional disagreement between
 * the engines is a finding worth more than the timing, so it must be visible
 * rather than averaged into the performance number.
 *
 * speedup_x100 = a_cycles * 100 / b_cycles, integer hundredths so no float
 * crosses the IOCTL boundary. Above 100 means B was faster WITH the warmer cache
 * going to A.
 */
#define IOCTL_YGHV_MEM_BENCH \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x82B, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_BENCH_OUT_QWORDS 11

/*
 * 9.450 (Tier 7.1): ASK THE NPT WHAT A GUEST WOULD SEE AT ONE PHYSICAL PAGE.
 *
 * Tier 7.1's claim is "no guest scan can find our physical pages". Until this
 * command there was no way to READ that claim: npt_exclude_self existed, but
 * nothing could answer "is page X actually excluded right now". Re-hiding without
 * being able to check is how a page ends up in the guard table's DECOY mode while
 * the NPT entry still says present - a state that looks hidden from every
 * counter and is visible to the guest.
 *
 * Input:  {ULONG_PTR pa}   (the NPT is an identity map, so PA == GPA)
 * Output (6 QWORDs):
 *   [0] entry present    1 = the guest can reach this frame
 *   [1] permission       bit0 read, bit1 write, bit2 execute (0 = excluded)
 *   [2] frame mapped     should equal pa under identity mapping
 *   [3] large-page       1 = still a 2MB entry, so no split happened
 *   [4] host-visible     1 = WE can still reach it (our mapping intact)
 *   [5] state code       0 ok / 0x11 not identity mapped / 0x12 unknown
 *
 * The PAIR [0] and [4] is the point: guest-invisible AND host-visible is hidden
 * correctly. Guest-invisible and host-invisible means we locked ourselves out
 * (the 9.343 failure). Guest-VISIBLE means not hidden at all.
 */
#define IOCTL_YGHV_NPT_VIEW \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x82C, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_NPT_VIEW_OUT_QWORDS 7

/*
 * 9.451 (Tier 2.4): the zero-copy shared window.
 *
 * The NPT is an identity map, so a frame this driver allocates is the SAME frame
 * a guest reaches by touching its physical address. Nothing needs copying or
 * mapping - what was missing is a handshake and a way to prove the exchange
 * happened. This is that.
 *
 * Zero-length input -> 9 qwords of statistics:
 *   [0] up (1 = window live)   [1] PA the GUEST must use   [2] host writes
 *   [3] host reads             [4] seq mismatches          [5] guest writes seen
 *   [6] last seq               [7] page size               [8] max payload
 *
 * 32-byte input {ULONG op, pad, a, b}:
 *   op 0 = init      bring the window up (PASSIVE, idempotent)
 *   op 1 = read      consume one guest message; fills out[0]=1 on success,
 *                    out[1]=kind, out[2..5]=args, out[6]=seq
 *   op 2 = write     publish a host message with kind a and one arg b
 *   op 3 = reset
 *
 * A note the client can act on: the window is DELIBERATELY guest-visible. Tier
 * 7.1 hides pages from the guest; this page exists so the guest can touch it. The
 * PA is reported in [1] precisely so it can be audited against the 7.1 exclusion
 * list instead of quietly contradicting it.
 */
#define IOCTL_YGHV_SHARE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x82D, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_SHARE_OUT_QWORDS 9

/*
 * 9.452 (Tier 7.1)：转身把控制面的"名字"从枚举面上摘下来。
 *
 * 9.450 的实测结论：驱动加载时 `\\.\YuanGuardHV` 明文可打开。
 * 这个命令让那件事变成可切换、可测的状态：
 *
 *   op 0 = 读回   -> 4 qwords {link_present, device_present, last_error, changes}
 *   op 1 = 摘链   -> IoDeleteSymbolicLink（设备本体仍在 \Device\YuanGuardHV）
 *   op 2 = 恢复   -> IoCreateSymbolicLink
 *
 * 必须说清这一条能买到什么、买不到什么：摘掉之后 `\\.\` 枚举找不到这个名字，
 * 这是用户态和大多数扫描器看的地方；但**设备对象本身仍然在**驱动设备列表里，
 * 这个命令不隐藏它。把"少一个名字"说成"不可见"就是这一节要避免的事。
 *
 * 默认不摘，因为 67 条客户端命令和回归套件都经 `\\.\` 走。
 * 默认摘等于拿一个能用的控制面换一句话。
 */
#define IOCTL_YGHV_LINK_HIDE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x82E, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_LINKHIDE_OUT_QWORDS 4

/*
 * 9.455 (Tier 7.1): the driver's own PE sections, read-only.
 *
 * The last 7.1 item is "exclude the driver's data pages from the guest NPT".
 * That cannot be done for CODE pages (present=0 stops our own fetch and there is
 * no ALLOW loop - see 9.450b), so the hide must know which sections are
 * executable. This command answers that and nothing else: no NPT writes, no
 * allocation, no locks.
 *
 * Zero-length input -> 5 header qwords, then 6 qwords per section:
 *   [0] parsed (1)    [1] PE flag (1=PE32, 2=PE32+)   [2] section count
 *   [3] image size    [4] reserved
 *   per section: [0..1] name (16 bytes, NUL padded)
 *                [2] va   [3] size   [4] executable   [5] writable
 *
 * A caller must treat "parsed == 0" as "everything is unhideable", NOT as
 * "nothing to hide": guessing which pages are data is how a code page ends up
 * excluded and the machine dies in a fetch fault.
 */
#define IOCTL_YGHV_SECTIONS \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x82F, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_SECTIONS_HDR_QWORDS 5
#define YGHV_SECTIONS_PER_ENTRY  7
#define YGHV_SECTIONS_MAX        32

/*
 * 9.508 (Tier 7.1): which of OUR OWN sections holds this physical page.
 *
 * The .data hide needs this before it may try anything. `sections` reports
 * RVAs; the NPT works in PAs; only the kernel knows where the image was loaded,
 * so only the kernel can join the two. This joins them and nothing else.
 *
 * Input:  one ULONG_PTR - the physical page to ask about. The low 12 bits are
 *         ignored (asked per PAGE, like npt-view).
 * Output: 6 header qwords, then 5 qwords per section the image parsed:
 *   [0] parsed (1)         [1] PE flag (1=PE32, 2=PE32+)
 *   [2] section count      [3] image base PA
 *   [4] image PA span end  [5] index of the section containing the queried
 *         page, or 0xFFFFFFFF when the page is outside the image (or nothing
 *         parsed)
 *   per section: [0] pa_lo  [1] pa_hi  [2] rva  [3] size  [4] flags
 *                flags bit0 = executable (must NOT be hidden)
 *                      bit1 = writable
 *                      bit2 = contains the IAT (must NOT be hidden either)
 *
 * Read only: no NPT writes, no allocation, no locks. Safe at PASSIVE, and safe
 * to call on a page that is mid-hide.
 *
 * THE SPAN IS ARITHMETIC. pa_lo = MmGetPhysicalAddress(base_va) + RVA, and
 * pa_hi = pa_lo + size. A page inside that range is a CANDIDATE, not a verdict:
 * confirm with npt-view before hiding anything. Saying so here rather than
 * letting the caller assume the range is exact is the whole point of building
 * an observation before an action.
 */
#define IOCTL_YGHV_PA_TO_SECTION \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x831, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_PA2SEC_HDR_QWORDS   6
#define YGHV_PA2SEC_PER_ENTRY    5
#define YGHV_PA2SEC_NONE         0xFFFFFFFFULL

/*
 * 9.510 (Tier 7.1): the RAW NPT entry for one page - the evidence a npt-view
 * verdict should be argued from.
 *
 * WHY IT EXISTS: a DECOY-hidden page stays present, so a guest read raises NO
 * #NPF and no counter moves. 9.509 could only judge a 54-page hide by "ran
 * without a BSOD". The hardware already recorded the missing fact - AMD's NPT
 * entry has an A (accessed) bit at position 5 and a D (dirty) bit at position 6,
 * set BY THE CPU when it walks that entry. So "was this hidden page ever read"
 * was always answerable; it needed a way to read the raw entry, and to clear
 * A/D so that "read since T" is answerable rather than "read ever".
 *
 * Input:
 *   {ULONG_PTR pa}                 read only (low 12 bits ignored)
 *   {ULONG_PTR pa, UINT64 clr}     clear those low bits on that leaf
 *                                  (ONLY bit5 A and bit6 D accepted)
 * Output (4 qwords):
 *   [0] status: 1 ok, 0 = entry not reachable (or the clear mask was refused)
 *   [1] entry BEFORE the optional clear (raw 64-bit)
 *   [2] entry AFTER  (equals [1] when nothing was cleared)
 *   [3] mask actually cleared (0 on a read-only call)
 *
 * A mask outside (A|D) is REFUSED, and the refused mask is echoed in [1] so the
 * caller sees what it asked for. Those two bits are history; present / writable /
 * NX are availability, and a command that can touch the second by accident is
 * how a diagnostic becomes an outage.
 *
 * The clear writes the raw leaf through npt_write_entry(), which refuses large
 * pages - so A/D on an unsplit 2MB entry is not silently applied to one 4K page.
 *
 * Read only when `clr` is 0. PASSIVE only (npt_get_entry walks tables).
 */
#define IOCTL_YGHV_NPT_RAW \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x832, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_NPT_RAW_OUT_QWORDS  4
#define YGHV_NPT_BIT_ACCESSED    (1ULL << 5)
#define YGHV_NPT_BIT_DIRTY       (1ULL << 6)
#define YGHV_NPT_AD_MASK         (YGHV_NPT_BIT_ACCESSED | YGHV_NPT_BIT_DIRTY)
/*
 * 9.580 (ISSUES P2-3a): ask for a TLB flush in the same call, WITHOUT touching
 * the mapping. Set as bit 63 of the `clr` argument so it cannot collide with A/D.
 *
 * WHY A FLAG RATHER THAN A NEW IOCTL: the A bit only means something after a
 * flush, and "clear A then flush" has to happen in one round trip or a reader can
 * land between them. A separate command would make that race the caller's problem.
 *
 * WHY IT MUST NOT REMAP: 9.579 used npt-remap as a flush and it replaced the DECOY
 * frame with the real one - the measurement destroyed what it measured. This flag
 * writes no entry; it only sets TlbControl=1 and dirties the VMCB.
 */
#define YGHV_NPT_FLUSH_TLB       (1ULL << 63)

/*
 * 9.511 (Tier 7.1): the same raw-entry read, batched over a page range.
 *
 * WHY IT EXISTS: 9.510's observer was one page per call, so measuring the 54
 * .data pages cost 109 round trips (~1.5 hours). A measurement that expensive
 * does not get run, and a judgement nobody runs is not a judgement.
 *
 * Input:  {ULONG_PTR start, UINT64 count, UINT64 op}
 *   op 0 = read only
 *   op 1 = clear A|D on each page, then report the entry as it was BEFORE the
 *          clear (so the caller learns what the hardware had recorded)
 *
 * Output: 2 header qwords, then ONE qword per page visited:
 *   [0] pages actually visited   [1] pages requested
 *   per page: the raw 64-bit entry
 *
 * THE CLAMP IS REPORTED, not hidden: out[0] < out[1] means the reply ran out of
 * room. A scan that silently covered 40 of 54 pages would be read as "the other
 * 14 were unreachable", which is a different and wrong claim.
 *
 * op is limited to read / clear-A|D on purpose. A batch that could clear
 * PRESENT would hide 512 pages in one call with no per-page confirmation - the
 * exact shape 9.456 refused for section-hide.
 *
 * PASSIVE only; walks tables. Read-only when op == 0.
 */
#define IOCTL_YGHV_NPT_RAW_SCAN \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x833, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_NPT_SCAN_HDR_QWORDS 2

/*
 * 9.515 (performance instrumentation): the per-exit-code counters.
 *
 * WHY: 9.513 found 22,816 exits/s of which vmmcall was 539/s. The remaining
 * 22,277 were attributed to CPUID BY INFERENCE - a comment says CPUID and
 * VMMCALL are the two armed codes, so "everything else must be CPUID". That is
 * not a measurement, and it became load-bearing the moment 9.514 changed the
 * stub and the exit rate rose 45x.
 *
 * The counters now live in per-VCPU telemetry slots (0x40..0x8D, aggregated over
 * 64 slots via yghv_hv_exit_count_of). They had no command. This is that command.
 *
 * Output: 2 header qwords, then ONE qword per code in [0x40, 0x8D]:
 *   [0] base code (0x40)   [1] number of entries that followed
 *   entry i = counter for code (base + i)
 *
 * Read-only: no mask change, no VMCB write, no allocation. PASSIVE only.
 */
#define IOCTL_YGHV_EXIT_CODES \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x834, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_EXIT_CODES_HDR_QWORDS 2
#define YGHV_EXIT_CODES_LO 0x40
#define YGHV_EXIT_CODES_HI 0x8D

/*
 * 9.521 (performance): the cost of ONE #VMEXIT inside the handler, in TSC ticks.
 *
 * WHY: 9.520 measured 22,700 exits/s across twelve cores and throughput 6.3x
 * slower than unloaded. What was never measured is how long a single exit takes
 * inside SvHandleVmExit - and every optimisation idea ("fewer exits", "cheaper
 * exits", "merge interrupts") depends on that number. It had only been inferred
 * from CPU utilisation, which cannot see inside a function.
 *
 * The pair is taken at the handler entry and at its single `Exit:` label, so no
 * path escapes. The total INCLUDES the instrumentation itself (~2 TSC reads and
 * one InterlockedAdd64 per exit); it is not corrected, because that correction
 * was never measured either.
 *
 * Output (3 qwords):
 *   [0] total TSC ticks accumulated
 *   [1] sample count actually accumulated (NOT the exit count - the sanity gate
 *       can skip a sample, so dividing by your own exit count would mix two
 *       different denominators)
 *   [2] current TSC, so the caller can compute a frequency instead of assuming
 *       one: TSC ticks at a FIXED rate regardless of core P-state, so "cycles"
 *       and "cycles at 3.6GHz" are only the same thing while the clock is pinned.
 *
 * in: {UINT64 op} - 0 = read, 1 = reset (read returns the values from BEFORE the
 * reset, so one call can both report a window and start the next one).
 *
 * PASSIVE only.
 */
#define IOCTL_YGHV_HANDLER_COST \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x835, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_HANDLER_COST_OUT_QWORDS 3

/*
 * 9.543 (refactor step 3 diagnostic): is the RtlCaptureContext early-return path
 * REACHABLE in the mode under test?
 *
 * SvVirtualizeProcessor already has the reference implementation's shape -
 * RtlCaptureContext, "if not installed then VMRUN", then return - so a second pass
 * through the function exits immediately and the C frame is properly unwound. That
 * second pass is what makes iretq safe there and unsafe in a mode where it never
 * happens.
 *
 * Output (2 qwords):
 *   [0] times SvVirtualizeProcessor was entered
 *   [1] times it returned via the early-return tail
 *
 * Stub mode: both climb, with [1] close to [0] (every VMRUN resume re-enters).
 * Real-guest mode: [1] stays flat, because a Windows thread never comes back
 * through this function - which is the actual difference between the modes.
 *
 * Read-only. PASSIVE only.
 */
#define IOCTL_YGHV_VIRT_COUNTS \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x836, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_VIRT_COUNTS_OUT_QWORDS 4  /* 9.544: +secondPass +disagrees */

/*
 * 9.546 (refactor stage C diagnostic): what the guest actually started at.
 *
 * RealGuestMode hands the guest ContextRecord->Rip - the output of RtlCaptureContext
 * inside SvVirtualizeProcessor - so the guest ought to resume just past that call,
 * fall through the CPUID probe and reach the early return. Measured: early-returns
 * stays 0. Recording the values decides between "it never started there", "it started
 * there but never came back", and "it came back but the probe said not-installed".
 *
 * Output (6 qwords):
 *   [0] Rip written into the VMCB       (first core only)
 *   [1] Rsp written into the VMCB       (first core only)
 *   [2] Rip seen on the FIRST #VMEXIT   (where the guest actually was)
 *   [3] RealGuestMode at setup (0/1)
 *   [4] number of cores that wrote [0]/[1] (1 = clean record, >1 = race)
 *   [5] number of exits observed (1 = the first-exit record is valid)
 *
 * Read-only. PASSIVE only.
 */
#define IOCTL_YGHV_GUEST_START \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x837, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_GUEST_START_OUT_QWORDS 6

/*
 * 9.456 (Tier 7.1): hide ONE named data section, by walking the PE report.
 *
 * WHY NAMED, AND WHY ONE AT A TIME
 *
 * The sections report proves 62 of our 101 pages are data and 39 are code. Hiding
 * all 62 in one call would be a single experiment with 62 chances to lock ourselves
 * out, and a failure would arrive as a bugcheck in whatever code touched the page
 * first - not as "section X is unsafe to hide".
 *
 * So the unit is one section, chosen by name. `.reloc` is the natural first one:
 * the loader consumed it at load time and nothing reads it afterwards, so hiding
 * it is the cheapest possible proof that the mechanism works on our own image at
 * all. If `.reloc` survives a hide and a busy period, `.rdata`/`.pdata` are next,
 * and `.data` last - `.data` holds live state and is the one that can actually
 * hurt.
 *
 * Input:  {ULONG_PTR va_offset, ULONG len}  -- actually {ULONG_PTR delta, ULONG pad}
 *         where `delta` selects the section by its index in the sections report,
 *         NOT by address: the client should pass what `sections` printed so it
 *         cannot aim at a page the report never described.
 *
 * Output (4 QWORDs):
 *   [0] ok (1)          [1] pages hidden this call
 *   [2] refusal code    [3] section index echoed
 *
 * refusal codes: 0x21 not parsed / 0x22 index out of range / 0x23 section is
 * executable (refused on purpose) / 0x24 guard table full.
 */
#define IOCTL_YGHV_SECTION_HIDE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x830, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define YGHV_SECTION_HIDE_OUT_QWORDS 4
typedef struct {
    ULONG     pid;
    ULONG     pat_len;
    ULONG     page_budget;
    ULONG     flags;
    ULONG_PTR range_start;
    ULONG_PTR range_end;
    UCHAR     pattern[64];
    UCHAR     mask[64];
} yghv_ioctl_bench_req_t;
typedef struct {
    ULONG_PTR gpa;
    ULONG_PTR spa;
    ULONG     mode;
    ULONG     _pad;
} yghv_ioctl_npt_remap_t;

/*
 * 9.600: dynamic device name.  The static names below remain as the FALLBACK
 * (used when YGHV_DYNNAME is 0 or when the random generation fails).
 * When dynamic naming is active, the real name is written to the registry
 * key  \Registry\Machine\System\CurrentControlSet\Services\YghvDevice
 * value  DeviceName  (REG_SZ)  so the client can discover it.
 */
#define YGHV_DYNNAME_LEN 32

#define YGHV_DEVICE_NAME_STRING     L"\\Device\\YuanGuardHV"
#define YGHV_DOS_DEVICE_NAME_STRING L"\\DosDevices\\YuanGuardHV"

typedef struct {
    ULONG pid;
} yghv_ioctl_set_target_t;

typedef struct {
    ULONG_PTR target_va;
} yghv_ioctl_va_t;

/* 206-C4: cross-process add/remove page — resolve the target slot by pid
   (the caller is the external controller, not the target process). */
typedef struct {
    ULONG pid;
    ULONG_PTR target_va;
} yghv_ioctl_va_pid_t;

/* 9.275 C6: fake-write shadow mode (0 = off, 1 = on). */
typedef struct {
    ULONG enable;
} yghv_ioctl_fake_mode_t;

typedef struct {
    ULONG active;
    ULONG pid;
    ULONG page_count;
} yghv_ioctl_state_t;

/*
 * Phase 1 (2026-10-11): page-table walk probe.
 *
 * Read:  {ULONG pid, ULONG_PTR va} -> resolves VA through the target's CR3
 *        by hand (CR3 -> PML4 -> PDPT -> PD -> PT) and reports what the walk
 *        found. No memory is read from the target — this only exercises the
 *        translation, which is the foundation of Engine B.
 *
 * Output layout (all UINT64 so it aligns):
 *   [0] status      1 = resolved, 0 = not present / bad cr3
 *   [1] cr3         the target's CR3 as used
 *   [2] va          echoed
 *   [3] pa          physical address (with page offset) or 0
 *   [4] page_base   page-aligned physical base
 *   [5] page_size   0x1000 / 0x200000 / 0x40000000
 *   [6] kind        1 = 4K, 2 = 2M, 3 = 1G
 *   [7] levels      2..4 (how deep the walk went)
 *   [8] attrs       bit0 present, 1 writable, 2 user, 3 accessed,
 *                   4 dirty, 5 nx, 6 global
 *   [9] stats.walks
 *  [10] stats.hit_4k
 *  [11] stats.hit_2m
 *  [12] stats.hit_1g
 *  [13] stats.not_present
 *  [14] stats.bad_cr3
 *  [15] stats.table_reads
 *
 * Write: {} (zero-length input) -> resets the walk statistics.
 */
typedef struct {
    ULONG     pid;
    ULONG     _pad;
    ULONG_PTR va;
} yghv_ioctl_pte_probe_t;

#define YGHV_PTE_PROBE_OUT_QWORDS 16

/*
 * Phase 3 (2026-10-11): typed cross-process read/write + engine selection.
 *
 * MEM_READ / MEM_WRITE share this request header. `count` is the number of
 * elements for fixed-size types; for STR_* and BYTES it is the byte count.
 * `engine` is 0 auto / 1 api / 2 pte.
 *
 * METHOD_BUFFERED shares one SystemBuffer between input and output, so the
 * reply overwrites the request as it is written — the driver must copy
 * everything it still needs out of the buffer before the first store.
 *
 * Read reply layout (QWORDs):
 *   [0] status      1 = ok
 *   [1] engine used 1 = api, 2 = pte
 *   [2] bytes transferred
 *   [3] type echoed
 *   [4] count echoed
 *   [5] data offset (bytes, from start of the buffer)
 *   ... payload bytes follow at that offset
 *
 * Write reply: same header, no payload.
 */
typedef struct {
    ULONG     pid;
    ULONG     type;
    ULONG_PTR va;
    ULONG     count;
    ULONG     engine;
    ULONG     flags;
    ULONG     _pad[2];
} yghv_ioctl_mem_req_t;

#define YGHV_MEM_HDR_QWORDS   8
#define YGHV_MEM_HDR_BYTES    (YGHV_MEM_HDR_QWORDS * 8)
#define YGHV_MEM_MAX_PAYLOAD  4096

/*
 * Engine control / diagnostics.
 *   Read: 16 qwords out.
 *     [0] current selection (0 auto, 1 api, 2 pte)
 *     [1] api_reads     [2] api_writes   [3] api_fail
 *     [4] pte_reads     [5] pte_writes   [6] pte_fail
 *     [7] fallbacks
 *     [8] auto_choices_api  [9] auto_choices_pte
 *     [10] pa reads     [11] pa reads_failed
 *     [12] pa writes    [13] pa writes_failed
 *     [14] pa bytes_read [15] pa map_failures
 *   Write: 4 bytes {ULONG sel} -> set engine; zero-length -> reset stats.
 */
/* 16 base + 3 Engine B write-failure counters (see control_device.c) */
#define YGHV_MEM_ENGINE_OUT_QWORDS 19

/*
 * Phase 4: signature scan.
 *
 * Input:
 *   {ULONG pid, ULONG pat_len, ULONG max_results, ULONG flags,
 *    ULONG_PTR range_start, ULONG_PTR range_end, ULONG64 align,
 *    UCHAR pattern[64], UCHAR mask[64]}
 *   flags: bit0 = writable only, bit1 = executable only
 *
 * Output (QWORDs):
 *   [0] status 1 = ok
 *   [1] hit count
 *   [2] pages read
 *   [3] pages skipped
 *   [4] bytes scanned
 *   [5..] hit VAs
 */
typedef struct {
    ULONG     pid;
    ULONG     pat_len;
    ULONG     max_results;
    ULONG     flags;
    ULONG_PTR range_start;
    ULONG_PTR range_end;
    ULONG64   align;
    UCHAR     pattern[64];
    UCHAR     mask[64];
} yghv_ioctl_scan_req_t;

#define YGHV_SCAN_OUT_HDR_QWORDS 5


/*
 * 9.591: process / thread control.
 *
 * WHY THIS IS ONE FUNCTION NUMBER AND NOT TWELVE
 *   Every operation here is the same shape: "one target process, one verb,
 *   one small answer". Twelve IOCTL codes would put twelve switch arms in the
 *   dispatcher and twelve numbers in three clients; one code with an op field
 *   keeps the parity table one line long. The op is validated in
 *   yghv_proc.c, not here, so the policy stays in the module that owns it.
 *
 * WHAT ARG0/ARG1 MEAN PER OP (see yghv_proc.c for the authoritative table)
 *   0 SNAPSHOT   pid ignored        arg0 = max entries     -> entry list
 *   1 QUERY      pid = target       --                    -> one entry + name
 *   2 PROT       pid = target       arg0 = new level byte -> old byte, new byte
 *   3 SUSPEND    pid = target       arg0 = 1 suspend / 0 resume
 *   4 TERM       pid = target       arg1 = exit status    flags bit0 = clear
 *                                                        protection first
 *                                                        bit1 = force (retry)
 *   5 OFFSETS    --                 --                    -> 4 qwords
 *   6 SIG        --                 --                    -> 7 qwords
 *   7 THREADS    pid = target       arg0 = max entries    -> thread list
 *   8 TOKEN      pid = source       arg1 = destination    -> token address
 *   9 HIDE       pid = target       arg0 = 1 hide / 0 unhide  (REFUSED, see .c)
 *  15 NOTIFY     pid ignored        arg0 = max entries    -> create/exit ring
 *
 * The TERM row above used to say "arg0 = exit status". The implementation has
 * always taken the exit status from arg1 and never read arg0; the comment was
 * wrong and is corrected here rather than in the code (9.620).
 *
 * ENTRY LAYOUT (4 qwords each, at out[YGHV_PROC_HDR_QWORDS])
 *   [0] pid | (ppid << 32)
 *   [1] prot | (signer << 8) | (type << 16) | (audit << 24) | (exit << 32)
 *   [2] image base
 *   [3] flags: bit0 hidden bit1 suspended bit2 offsets-derived bit3 has-name
 *
 * THREAD ENTRY (2 qwords each)
 *   [0] tid | (pid << 32)          [1] freeze count | (state << 32)
 */
#define IOCTL_YGHV_PROC \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x838, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/* 4096-byte buffer: 4 qwords of header, the rest is entries. */
#define YGHV_PROC_HDR_QWORDS   4
#define YGHV_PROC_OUT_QWORDS   512
#define YGHV_PROC_ENTRY_QWORDS 4
#define YGHV_PROC_TENTRY_QWORDS 2
#define YGHV_PROC_MAX_ENTRIES  120
#define YGHV_PROC_MAX_THREADS  240

#define YGHV_PROC_OP_SNAPSHOT 0
#define YGHV_PROC_OP_QUERY    1
#define YGHV_PROC_OP_PROT     2
#define YGHV_PROC_OP_SUSPEND  3
#define YGHV_PROC_OP_TERM     4
#define YGHV_PROC_OP_OFFSETS  5
#define YGHV_PROC_OP_SIG      6
#define YGHV_PROC_OP_THREADS  7
#define YGHV_PROC_OP_TOKEN    8
#define YGHV_PROC_OP_HIDE     9
#define YGHV_PROC_OP_GUARD       10
#define YGHV_PROC_OP_GUARD_STATS 11
#define YGHV_PROC_OP_DISGUISE  12
#define YGHV_PROC_OP_ESCALATE  13
#define YGHV_PROC_OP_HIDE_THREAD 14
#define YGHV_PROC_OP_NOTIFY      15
/*
 * 9.733 -- op 16 TOKFIELDS: locate IntegrityLevel / SessionId / TokenType.
 *
 * No export returns these, so they cannot be derived the way yghv_offsets.c
 * derives EPROCESS fields, and reading the wrong offset silently produces
 * plausible numbers. Measured history of this op, kept because both failures
 * looked like successes:
 *
 *   1st shape: accept three ADJACENT 4-byte fields whose values are in tiny
 *              ranges. Reported base=+0xC0, IntegrityLevel=Low(1),
 *              SessionId=8192 -- while GetTokenInformation on the same process
 *              said RID=12288 (High), session 1. Three small integers in a row
 *              are not rare inside a structure; the invariant was satisfied by
 *              coincidence.
 *   2nd shape: require all three to EQUAL an oracle supplied by the caller
 *              (GetTokenInformation). Refused -- the triple does not occur at
 *              any 4-aligned base in the scanned window, which proves the three
 *              fields are NOT three adjacent 4-byte integers in _TOKEN.
 *
 * So this op REFUSES by default and only reports when the oracle agrees, which
 * makes a wrong answer impossible and "no answer" explicit. The offsets are not
 * claimed to be known: what is known is that a triple agreement cannot be a
 * coincidence, and the refusal names itself.
 *
 *   arg0  low 32 = expected integrity INDEX, high 32 = expected SessionId
 *   arg1         = expected TokenType (1 primary / 2 impersonation)
 *
 * Reply 8 qwords: ok | base offset | integrity | session | type | reason...
 *   ok=0 with o[2]=1 -> no offset matched the oracle
 *   ok=0 with o[2]=2 -> no oracle supplied (arg1 not 1 or 2)
 */
#define YGHV_PROC_OP_TOKFIELDS   16
/* 9.733 -- the range gate must move with the table; see yghv_proc.c. */
#define YGHV_PROC_OP_MAX YGHV_PROC_OP_TOKFIELDS
/*
 * 9.733 -- op 16 TOKFIELDS: read IntegrityLevel / SessionId / TokenType out of a
 * token, by INVARIANT SCAN rather than by a tabulated offset.
 *
 * WHY NOT A TABLE
 *   There is no export that returns any of these three, so they cannot be
 *   derived the way yghv_offsets.c derives EPROCESS fields. A tabulated offset
 *   would be the same "correct on the build it was written for" guess that
 *   9.725 caught in ESCALATE -- except that this one only READS, which is the
 *   cheaper failure, so a scan plus an invariant is enough here.
 *
 *   The invariant that makes the scan safe to trust:
 *     IntegrityLevel  is an INDEX (SECURITY_MANDATORY_*) in 0..6.
 *     SessionId       is a small non-negative integer (sessions are numbered).
 *     TokenType       is exactly 1 or 2.
 *   Three fields that each have a tiny legal range, adjacent in one structure,
 *   is a signature that a wrong base offset essentially cannot satisfy by
 *   accident -- and every answer is reported (with its offset) so the reader can
 *   judge, instead of being handed a bare number.
 *
 * WRITE IS SEPARATE AND NOT IN THIS OP. 293 (set IntegrityLevel) touches the
 * token's SID, which is a different shape: read-back verification and a refusal
 * reason are mandatory. This op only answers questions.
 *
 * 9.733 MEASURED CORRECTION -- THE RANGE INVARIANT ALONE FOUND A WRONG OFFSET.
 *
 * The first version accepted a base where (integrity<=6, session<=0x10000,
 * type in {1,2}) held at three adjacent fields, and reported base=+0xC0 with
 * IntegrityLevel=Low(1)/SessionId=8192 while GetTokenInformation on the same
 * process said RID=12288 (High)/session=1/primary. Three small numbers in a row
 * are NOT rare inside a structure: the invariant was satisfied by a coincidence,
 * which is exactly the failure a range test cannot rule out.
 *
 * So the caller now supplies the ORACLE and the scan only accepts an offset where
 * all three decoded values equal it. What used to be a guess becomes a
 * calibration: if the offset is found, it is right by construction (three
 * independent values matching at one base is not a coincidence), and if none is
 * found the driver refuses by name instead of reporting plausible rubbish.
 *
 *   arg0  low 32  = expected integrity INDEX (0..6)
 *         high 32 = expected SessionId
 *   arg1          = expected TokenType (1 primary / 2 impersonation)
 *
 * Reply: 8 qwords -- ok | base offset | integrity | session | type | reason
 */
/* flags for op 4 */
#define YGHV_PROC_TERM_CLEAR_PROT 0x1u
/*
 * 9.620: give the terminate one second chance.
 *
 * MEASURED: clearing EPROCESS.Protection is what makes a protected process
 * openable at all, and a caller that forgot "clearp" got 0xC0000022 with no
 * hint that the flag existed. With FORCE the handler clears the byte on its own
 * after the first attempt fails and retries exactly once, then reports both
 * outcomes instead of one.
 */
#define YGHV_PROC_TERM_FORCE      0x2u
/*
 * 9.631: a controllable "first attempt genuinely failed" target.
 *
 * The FORCE retry could never be proven: a normal process dies on attempt 1,
 * and writing a fake protection byte onto one does nothing (the byte is not the
 * gate -- the signer is, which is why 9.629's 0x62 write left OpenProcess
 * succeeding). So "retry won" had no reachable input.
 *
 * This hook fails attempt 1 on purpose and touches nothing, then lets the real
 * retry run -- so any safe process becomes the target that proves the retry can
 * win. It is refused outright for pid 0/4 (the retry really terminates, and that
 * is the one process this machine cannot lose), and it is ignored without FORCE
 * because there is no retry to feed. Bit 3 of the q2 field reports that the
 * failure was simulated, so it is never mistaken for a real race.
 */
#define YGHV_PROC_TERM_FORCE_FIRST_FAIL 0x200u

/*
 * 9.620: process create/exit ring for op 15.
 *
 * The kernel hands these events to a notify routine and never lets a driver ask
 * for "the last N"; without a ring the only way to see a start is to poll the
 * process list faster than processes start. 32 records of 4 qwords is 1 KiB of
 * out buffer -- well inside the 4096 the client already asks for.
 */
#define YGHV_PROC_NOTIFY_QWORDS 4
/*
 * 9.629: flags field for ANY op -- and that is why it cannot be 0x1.
 *
 * The low bits of this field already belong to individual ops:
 * YGHV_PROC_TERM_CLEAR_PROT is 0x1 and YGHV_PROC_TERM_FORCE is 0x2, and op 4
 * reads them straight out of the same word. A global flag sharing bit 0 would
 * mean that "I mean the System process" silently also means "clear this
 * process's protection byte" -- the kind of alias that is invisible until it
 * clears something.
 *
 * So the global bit sits above every op-specific bit.
 */
#define YGHV_PROC_F_ALLOW_SYSTEM  0x100u  /* pid 4 / pid 0 refused without it */

typedef struct {
    ULONG     op;
    ULONG     pid;
    ULONG_PTR arg0;
    ULONG     arg1;
    ULONG     flags;
    UCHAR     name[32];
} yghv_ioctl_proc_req_t;

/*
 * 9.592: injection primitives. A SEPARATE function number from PROC because the
 * request carries a payload that follows the header, and folding that into the
 * 56-byte PROC struct would mean either a 32-byte payload ceiling or a variable
 * struct that the PROC ops would then have to bounds-check against.
 *
 *   op 0 ALLOC   pid, va (in: preferred / out: granted), arg0 = size, flags = protect
 *   op 1 WRITE   pid, va, arg0 = length; payload follows this header
 *   op 2 FREE    pid, va, arg0 = size
 *   op 3 THREAD  pid, arg0 = start VA, arg1 = argument, flags bit0 = suspended
 *   op 4 APC     pid, arg0 = routine VA, arg1 = argument, flags = thread id
 *   op 5 STATS   --                          -> 8 qwords
 *
 * Every op replies with the same 8-qword header:
 *   [0] ok (1/0)  [1] status or count  [2] va / tid  [3] bytes  [4..7] reserved
 */
#define IOCTL_YGHV_INJECT     YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x839, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

#define YGHV_INJECT_HDR_QWORDS 8
#define YGHV_INJECT_OUT_QWORDS 512
#define YGHV_INJECT_MAX_PAYLOAD 4000

#define YGHV_INJECT_OP_ALLOC  0
#define YGHV_INJECT_OP_WRITE  1
#define YGHV_INJECT_OP_FREE   2
#define YGHV_INJECT_OP_THREAD 3
#define YGHV_INJECT_OP_APC    4
#define YGHV_INJECT_OP_STATS  5

#define YGHV_INJECT_F_SUSPEND 0x1u

typedef struct {
    ULONG     op;
    ULONG     pid;
    ULONG_PTR va;
    ULONG_PTR arg0;
    ULONG_PTR arg1;
    ULONG     flags;
    ULONG     _pad;
} yghv_ioctl_inject_req_t;

/*
 * 9.645: ops 12..14 (ctx / hijack / early) need a thread id AND three 64-bit
 * values AND a flag word. The header above has op, pid, va, arg0, arg1, flags
 * -- six fields for four needs, and `flags` alone cannot carry a tid and two
 * option bits at once. Rather than widen the request (which every existing
 * client already sends at 40 bytes), the same 40 bytes are read through a
 * second, narrower view:
 *
 *   off  0  op      12 ctx / 13 hijack / 14 early
 *   off  4  pid
 *   off  8  tid      (32-bit: a thread id is a ULONG)
 *   off 12  flags    YGHV_INJ_XT_*
 *   off 16  rip      new RIP / APC routine
 *   off 24  arg      new RCX / APC argument
 *   off 32  rsp      new RSP, 0 = leave the stack alone
 *
 * The overlay is asserted to be exactly sizeof(yghv_ioctl_inject_req_t) in
 * yghv_inject.c, so a future field added to one without the other breaks the
 * build instead of silently reading the wrong dword.
 */
#define YGHV_INJECT_OP_CTX     12
#define YGHV_INJECT_OP_HIJACK  13
#define YGHV_INJECT_OP_EARLY   14

/* Do not suspend the target process around the context swap. The caller then
 * owns the race: the thread must already be in a wait, or the readback check
 * will (correctly) report that the write did not stick. */
#define YGHV_INJ_XT_NO_FREEZE 0x1u
/* early: resume the suspended process after the APC is queued. Without it the
 * APC sits queued and the process stays frozen -- useful for a two-step plan
 * (queue now, release later) and the honest default for a probe. */
#define YGHV_INJ_XT_RESUME    0x2u
/*
 * 9.687: force the PsGet/PsSetContextThread path even when the KTHREAD trap
 * frame is readable. The frame path is the default because the API refused 19
 * of 19 threads on this machine; this bit exists so the two can be compared on
 * the same thread in the same second, which is the only way the comparison
 * means anything.
 */
#define YGHV_INJ_XT_VIA_API   0x4u

typedef struct {
    ULONG  op;
    ULONG  pid;
    ULONG  tid;
    ULONG  flags;
    UINT64 rip;
    UINT64 arg;
    UINT64 rsp;
} yghv_ioctl_inj_xthread_req_t;

/*
 * 9.593: page-table analysis (CR3 decode + per-level tree + range shape).
 *
 * A SEPARATE function number from PTE_PROBE because that one answers "what PA
 * does this VA have" and nothing else, and it was written as a probe inside
 * the dispatcher rather than as a reusable module. This one answers questions
 * about a whole address space, and it is where the store-array of mapped
 * pages lives.
 *
 *   op 0 CR3    pid                        -> raw, dtb, pcid, noflush
 *   op 1 TREE   pid, va                    -> all four entries + their table PAs
 *   op 2 MAP    pid, va (start), end       -> counts, page sizes, first gap
 *   op 3 PAGES  pid, va (start), end, max  -> mapped page rows
 *   op 4 STATS  --                         -> 8 counters
 *   op 5 REV     va = target PA, max, flags -> who maps this frame (9.692)
 *
 * Reply header is 4 qwords, rows follow at YGHV_PT_HDR_QWORDS.
 * PAGES rows are 4 qwords each: va | pa | size | flags<<32|pad.
 * REV   rows are 4 qwords each: pid | va | pa | level|writable.
 *
 * 9.692 -- op 5 REV does not take a pid: it walks EVERY address space and
 * reports which leaf entries point at the frame. The target physical page goes
 * in `va` (there is no spare field, and adding one would move every existing
 * offsets), `max` caps the rows, and flags bit0 asks for the kernel half to be
 * rescanned per process instead of once.
 */
#define IOCTL_YGHV_PT \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83A, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

#define YGHV_PT_HDR_QWORDS 4
#define YGHV_PT_OUT_QWORDS 512
#define YGHV_PT_ROW_QWORDS 4

#define YGHV_PT_OP_CR3   0
#define YGHV_PT_OP_TREE  1
#define YGHV_PT_OP_MAP   2
#define YGHV_PT_OP_PAGES 3
#define YGHV_PT_OP_STATS 4
/*
 * 9.745 -- op 4 STATS gains the NPT PT registry's own readings.
 *
 * WHY IT GOES ON op 4 AND NOT ON A NEW OP
 *   The registry's state had no way out of the kernel at all: g_npt_pt_miss was
 *   write-only since 9.381b, and 9.739's silent drop had no counter. A new op
 *   would mean a new define plus a new case, and op table rules that cannot
 *   police what nobody calls. op 4 already exists for exactly this question.
 *
 * APPENDED, NEVER RENUMBERED
 *   Same shape as 9.683's VIEW extension (control_device.c:3166-3175): a client
 *   that asks for the old size still gets the old layout, and the driver decides
 *   the reply length from out_len. No request struct changes, so
 *   struct_layout_check and ioctl_parity stay untouched.
 *
 * THE DEFECT THIS ALSO FIXES
 *   The STATS branch was the only one of thirteen that returned without setting
 *   *info, so it inherited yghv_pt_dispatch's default of
 *   YGHV_PT_HDR_QWORDS*8 = 32 bytes while yghv_pt_stats wrote 64. Method-buffered
 *   copies back only IoStatus.Information, so offsets 32/40/48 -- failures,
 *   cr3_lookups, truncated -- reached user mode as zero. Measured shape of the
 *   tree's favourite failure: the reading looked like "no errors", and no gate
 *   could see it, because ioctl_output_bounds.ps1 only scans control_device.c.
 *
 * Reply 11 qwords (88 bytes) when the caller has room, 8 qwords otherwise:
 *   [0..7] as before
 *   [8]  pt_reg slot count (high-water index; holes below it are free)
 *   [9]  NPT_PT_REG_CAP
 *   [10] registrations refused because the registry was full (cumulative)
 * A non-zero [10] means the driver refused a split rather than half-finishing
 * one: the refusal is the fix, not a symptom.
 */
#define YGHV_PT_STATS_BASE_QWORDS 8
#define YGHV_PT_STATS_EXT_QWORDS  3
#define YGHV_PT_STATS_OUT_QWORDS  (YGHV_PT_STATS_BASE_QWORDS + YGHV_PT_STATS_EXT_QWORDS)
#define YGHV_PT_OP_REV   5
/*
 * 9.732 -- op 6 BITS: decode EVERY flag of one leaf entry, and hand back the
 * RAW 64-bit value alongside the decoded booleans.
 *
 * WHY THE RAW VALUE IS THE POINT
 *   mem-pte already prints attrs as "PWUADNX", computed here, by us. A second
 *   decoder written the same way would agree with the first one even if both
 *   were wrong -- the same shape as the two page-table paths in this file that
 *   once shared one bug. So this reply carries the entry itself: an independent
 *   implementation (the client's, or a human with the AMD APM) can recompute
 *   every bit from that number and disagree if we are wrong.
 *
 *   Two bits that mem-pte does NOT decode are included because they are the two
 *   that matter for the memory engine's own correctness:
 *     COW (bit 9)  -- on Windows this is the software bit a write-protect
 *                     fault tests before copying; if we ever arm a page whose
 *                     COW is set we get a copy on the first write instead of a
 *                     fault, and the protection silently does nothing.
 *     PK  (59..62) -- protection keys. Any of the four set means the page's
 *                     access is mediated by PKRU, which no NPT remap accounts
 *                     for.
 *
 * Reply: 12 qwords (see yghv_pt_bits_t).
 */
#define YGHV_PT_OP_BITS   6
/* 9.732 -- op 7 SELFMAP: does this CR3 have a self-referencing PML4 entry. */
#define YGHV_PT_OP_SELFMAP 7
/*
 * 9.734 -- op 8 TLBF: what our own TLB invalidations did.
 *
 * INVLPG/INVLPGA are NOT intercepted (svm_defs.h defines the intercept bits,
 * yghv_core.c never sets them), so vmexit.c's SVM_EXIT_INVLPG/INVLPGA cases are
 * dead code. Intercepting them would VMEXIT on every guest invalidation, which
 * Windows does thousands of times a second -- too expensive to answer a question
 * a counter answers for free.
 *
 * Reply: 8 qwords, see yghv_tlb_stats.
 */
#define YGHV_PT_OP_TLBF   8
/*
 * 9.736 -- op 9 SHADOWDIFF: is the INT3 shadow frame a byte-identical copy apart
 * from the breakpoint itself.
 *
 * WHAT THE INT3 MECHANISM PROMISES
 *   The guest page keeps 0xCC where the breakpoint is; a shadow frame holds the
 *   page with the ORIGINAL byte, and the NPT leaf is pointed at the shadow. So
 *   shadow == original except at ONE offset, and that offset must differ by
 *   exactly (0xCC vs orig_byte).
 *
 * WHY A DIFF AND NOT A COUNT
 *   A single wrong byte in the copy means the guest executes on a page that is
 *   not its own, and every observer above this layer sees that as "the target
 *   behaved unexpectedly" -- the hardest possible symptom to trace back. The
 *   only way to see it is to compare the two frames byte for byte.
 *
 *   Reporting the FIRST few differing offsets (with both values) is deliberate:
 *   "4096 bytes differ" and "1 byte differs" are different stories, and the
 *   offsets tell which one you are looking at.
 *
 *   r.va   = the armed GVA
 *   r.max  = how many differing offsets to report (0 = summary only, cap 32)
 *
 * Reply 8 + 2*max qwords:
 *   [0] ok            [1] gpa of the guest page   [2] shadow frame PA
 *   [3] orig byte     [4] diff count (up to 4096) [5] reported (<= max)
 *   [6] reserved      [7] reserved
 *   [8..] pairs: (offset | value_guest<<32) , (value_shadow<<32) ...
 *         packed as offset in the low 32 bits, guest byte in bits 32-39,
 *         shadow byte in bits 40-47.
 */
#define YGHV_PT_OP_SHADOWDIFF 9
/*
 * 9.740 -- op 10 SPLIT: expose the 2MB->4KB split that already exists.
 *
 * WHY THIS OP EXISTS AT ALL
 *   npt_split_2mb_to_4kb has been in the tree since 9.593 and runs on every load
 *   (main.c:5585, main.c:581 via npt_core.c:537, and the hook path at
 *   protect.c:2253). But nothing could ASK for it: control_device.c never
 *   mentions split and the pt family had no verb. Splitting was only ever a side
 *   effect of arming a breakpoint, hiding a page, or installing a hook.
 *
 *   Measured consequence of that gap: to observe granularity you had to arm an
 *   INT3 breakpoint first, which also writes 0xCC into the target's page and
 *   allocates a shadow frame. Turning a read-only question ("is this page 2MB or
 *   4KB") into a mutation is the wrong shape.
 *
 * WHAT IT DOES NOT DO
 *   No TLB flush. npt_split_2mb_to_4kb writes the page tables and nothing else;
 *   this op reports the TABLES. Do not read "now_large=0" as "the guest already
 *   sees 4KB leaves" -- that needs a flush the caller owns.
 *
 *   No allocation of its own. The split allocates one PT page, which is why this
 *   is PASSIVE-only (KeAreAllApcsDisabled is refused, same gate as
 *   protect.c:2524) -- a 0x139 from an island-context allocation is exactly what
 *   9.676/9.677 record.
 *
 * THREE REFUSAL REASONS, because npt_page_is_large cannot tell them apart:
 * it returns 0 for "already 4KB", "no page table at all" and "bad manager"
 * (npt_core.c:447-455). A caller that treated those as one answer would read
 * "nothing to split" for a page that does not exist.
 *
 *   r.va = the GPA to split (identity NPT, so GPA is what callers have)
 *
 * Reply 8 qwords:
 *   [0] ok (1 = the entry was examined; 0 = refused, see [2])
 *   [1] gpa echoed
 *   [2] reason: 0 = split performed
 *               1 = no present page at this GPA
 *               2 = already 4KB (idempotent no-op, NOT an error)
 *               3 = PASSIVE-only gate refused (ISLAND/DISPATCH context)
 *               4 = split failed (allocation) -- see [5]
 *   [3] was_large (1 = it was a 2MB entry before)
 *   [4] now_large (should be 0 after a successful split)
 *   [5] NTSTATUS from npt_split_2mb_to_4kb when reason==4
 *   [6] PT pages allocated by this call (alloc-count delta; 0 or 1)
 *   [7] reserved
 */
#define YGHV_PT_OP_SPLIT   10
/*
 * 9.741 -- op 11 CANMERGE: can this 2MB region be collapsed back into one entry.
 *
 * WHY A READ-ONLY QUESTION BEFORE A WRITE
 *   Collapsing 512 leaves back into a single 2MB entry is not "write the PS bit".
 *   It only works if every leaf agrees on the things the 2MB entry can express:
 *
 *     - all 512 present (a hole means the region is not uniformly mapped)
 *     - each leaf's frame == base + i*0x1000  (identity contiguous; a remapped
 *       or redirected leaf would be silently discarded by a collapse)
 *     - flags identical once A/D are cleared (a single 2MB entry carries ONE flag
 *       set, so any per-page difference -- write protection, NX, cache bits --
 *       would be applied to all 512 pages by the merge)
 *     - nothing references the individual pages (an armed breakpoint, a hidden
 *       page, a view registration all depend on 4KB granularity; collapsing
 *       under them turns a per-page decision into a per-2MB one)
 *
 *   PLAN 49's real difficulty is those four conditions, not the bit flip. This
 *   op answers them and NOTHING ELSE -- it never writes. Whatever merges later
 *   must still use the same conditions, and having them written down once, in a
 *   place a test can call, is the point.
 *
 *   r.va = any GPA inside the 2MB region
 *
 * Reply 8 qwords:
 *   [0] examined (1) -- always 1 unless the manager is unusable
 *   [1] gpa echoed        [2] 2MB base      [3] can_merge (1/0)
 *   [4] reason (0 when can_merge=1):
 *         1 = region is still a single 2MB entry (nothing to merge)
 *         2 = a leaf is not present
 *         3 = a leaf's frame is not base + i*0x1000
 *         4 = leaf flags differ once A/D are cleared
 *         5 = a page is referenced (armed/hidden/owned) -- see [7]
 *         6 = the page table could not be read
 *   [5] first failing index (or 0)
 *   [6] detail: for reason 3 the offending frame, for reason 4 the flag xor
 *   [7] reference bitmap: bit0 NPF-armed, bit1 INT3-owned, bit2 hidden, bit3 view-owned
 */
#define YGHV_PT_OP_CANMERGE 11
/*
 * 9.742 -- op 12 MERGE: collapse 512 leaves back into one 2MB entry.
 *
 * This is the write half of op 11. It re-checks all four conditions itself
 * (npt_merge_4kb_to_2mb does not trust that a caller asked first), so a merge
 * that succeeds here would have passed canmerge a moment earlier.
 *
 *   r.va = any GPA inside the 2MB region
 *
 * Reply 8 qwords:
 *   [0] ok (1 = merged or already merged)
 *   [1] gpa echoed       [2] 2MB base
 *   [3] already_merged (1 = it was one entry when we arrived; nothing done)
 *   [4] reason (0 = merged, else why it refused -- same codes as op 11):
 *         2 = a leaf is not present
 *         3 = a leaf is not the identity frame
 *         4 = leaf flags differ once A/D and the address field are cleared
 *         6 = the page table or its registry slot could not be found
 *   [5] first failing leaf index
 *   [6] detail (offending frame, or the flag xor)
 *   [7] PT pages freed by this call (0 or 1)
 *
 * NO TLB FLUSH, same as the split: this reports the TABLES.
 */
#define YGHV_PT_OP_MERGE    12

/*
 * 9.779 -- op 13 XGRADE: grade one guest page WITHOUT hiding anything.
 *
 * WHY A NEW OP, AND WHY IT IS READ-ONLY
 *   The 9.777 image guard could only be exercised through the hide command, and
 *   a hide that decides WRONG blanks a page. That is the one measurement in this
 *   tree that can damage the machine it is measuring -- 9.777 paid exactly that
 *   price. This op asks the same questions the hide path asks (executability
 *   grade, and 'is this VA inside any loaded module') and writes nothing: no
 *   split, no remap, no record, no NPT change.
 *
 *   It is also what makes the DLL half measurable: kernel32's .text is BELOW
 *   the main image's base, so the 9.777 range test cannot see it, and until
 *   this op existed there was no way to observe that without blanking a shared
 *   code page to find out.
 *
 * REQUEST
 *   op  = 13
 *   pid = target process
 *   va  = the VA whose verdict we want
 *   end = the GPA to grade, or 0 to translate va through the target's CR3
 *   max = reserved (0)
 *
 * REPLY (10 qwords; *info = 80)
 *   [0] status     1 = the query ran, 0 = it refused before grading
 *   [1] grade      0 SAFE / 1 NEIGHBOUR / 2 EXECUTABLE / 3 UNKNOWN /
 *                  4 OWNER GONE / 5 SHARED   (yghv_xpage_risk_t)
 *   [2] stage      yghv_xpage_last_stage() for that grade
 *   [3] image      1 inside a loaded module / 0 outside / -1 could not tell
 *   [4] image_base DllBase of the covering module
 *   [5] image_size its SizeOfImage
 *   [6] module name, first 8 ASCII bytes
 *   [7] module name, next 8 ASCII bytes (16 total, NUL padded)
 *   [8] gpa actually graded -- appended so a zero translation is visible
 *   [9] pa translated for va (0 when the translation failed)
 *
 * NOTE [3] vs [1]: they answer different questions and the reply carries both
 * on purpose. [1] is what the hide path would decide today; [3] is what the
 * same page looks like to a module-range test. When [3] is 1 and [1] is 0, the
 * page is image-backed and the current grader calls it safe -- that is the
 * defect this op exists to measure, and it prints it as two numbers instead of
 * as an argument.
 */
#define YGHV_PT_OP_XGRADE   13

#define YGHV_PT_XGRADE_OUT_QWORDS 10

typedef struct {
    ULONG     op;
    ULONG     pid;
    ULONG_PTR va;
    ULONG_PTR end;
    ULONG     max;
    ULONG     flags;
} yghv_ioctl_pt_req_t;

/* ------------------------------------------------------------------ 9.594 */
/*
 * IOCTL_YGHV_WIN -- window capture suppression.
 *
 * The reason this is a separate function number rather than an op on PROC: it
 * needs the CALLING THREAD to own GUI state (see yghv_win.h), and a client that
 * batches process operations must not have its whole batch fail because one of
 * them happened to run on a non-UI thread.
 */
#define IOCTL_YGHV_WIN \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83B, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

#define YGHV_WIN_HDR_QWORDS 8

#define YGHV_WIN_OP_SET   0
#define YGHV_WIN_OP_GET   1
#define YGHV_WIN_OP_STATS 2
#define YGHV_WIN_OP_POST  3   /* post a message to a window */

typedef struct _YGHV_IOCTL_WIN_REQ {
    ULONG     op;
    ULONG     affinity;
    ULONG_PTR hwnd;
    ULONG     flags;
    ULONG     _pad;
    ULONG_PTR arg0;
    ULONG_PTR arg1;
} yghv_ioctl_win_req_t;

/*
 * 9.765: three new capabilities, each on its own function number.
 *
 * WHY NEW NUMBERS AND NOT NEW OPS ON AN EXISTING FAMILY
 *   PROC's MAX constant is a gate-checked frontier (9.733: adding an op without
 *   moving it made every call answer INVALID_PARAMETER without entering the
 *   switch). These three share nothing with the process family -- one edits a
 *   tracing session, one reprograms both NPT tables, one aims execution at a
 *   thread -- so putting them under PROC would mean widening that frontier for
 *   three unrelated things.
 */
#define IOCTL_YGHV_ETW \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83C, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_HIDEPAGE \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83D, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)
#define IOCTL_YGHV_APC \
    YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83E, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)

/* --- ETW --- */
#define YGHV_ETW_OP_QUERY   0   /* read the session's flags                 */
#define YGHV_ETW_OP_CLEAR   1   /* baseline + clear the system-call flag    */
#define YGHV_ETW_OP_RESTORE 2   /* put the saved baseline back              */
#define YGHV_ETW_OP_STATS   3   /* counters only                            */

/* --- HIDEPAGE --- */
#define YGHV_HIDE_OP_HIDE   0   /* a = gpa, b = optional decoy spa hint     */
#define YGHV_HIDE_OP_UNHIDE 1   /* a = gpa                                  */
#define YGHV_HIDE_OP_STATS  2   /* counters only                            */
#define YGHV_HIDE_OP_COUNT  3   /* how many pages are hidden right now      */

/* --- APC --- */
#define YGHV_APC_OP_RUN     0   /* a = pid, b = user RIP                    */
#define YGHV_APC_OP_STATS   1   /* counters only                            */

typedef struct _YGHV_IOCTL_3REQ {
    ULONG     op;
    ULONG     _pad;
    ULONG_PTR a;
    ULONG_PTR b;
} yghv_ioctl_3req_t;   /* 24 bytes; out is a qword array */

/*
 * 9.765: the HIDEPAGE request needs four inputs, and the reason is not cosmetic.
 *
 * The verdict "may a core execute this page" cannot be answered from the NPT
 * entry in this tree (every entry is non-NX by construction -- see yghv_xpage.h),
 * so the caller must name WHICH page it means in VA terms, and in whose address
 * space. A GPA alone cannot be translated back to a VA.
 *
 *   gpa   = guest physical page   (what gets blanked)
 *   va    = the matching VA       (how the image is consulted; 0 = not supplied)
 *   decoy = optional replacement frame (0 = the module own zero page)
 *   pid   = owning process        (0 = not supplied)
 *
 * With va or pid absent the grader answers UNKNOWN and the hide is refused: an
 * answer that was never measured is exactly what this project keeps paying for.
 */
typedef struct _YGHV_IOCTL_HIDEREQ {
    ULONG     op;
    ULONG     _pad;
    ULONG_PTR gpa;
    ULONG_PTR va;
    ULONG_PTR decoy;
    ULONG_PTR pid;
} yghv_ioctl_hidereq_t;   /* 40 bytes */
#endif
