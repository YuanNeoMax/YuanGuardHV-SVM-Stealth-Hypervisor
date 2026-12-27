#!/usr/bin/env python3
"""ARCH-04 M5 phase-2 APC typed shared service: offline parity unittests and
real-C source gate.

Pure Python: builds nothing, loads nothing, never writes a file.  The source
gate reads the real C files, masks comments and asserts the typed service and
both adapters hold the contract; negative self-tests mutate the REAL source
text in memory and must each be caught.
"""
import hashlib
import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import apc_service_model as M

RIP = 0x00007FF700001000
PID = 0x44
TID = 0x100
POISON_BUF = tuple(0xA5A5A5A500000000 + i for i in range(8))


def full_reason_cases():
    """(name, engine kwargs, pid, rip, expected reason, expected state subset)."""
    busy = [dict(tid=0x31, gui=True, frozen=True), dict(tid=0x32, gui=True, frozen=True)]
    return [
        ("ok", {}, PID, RIP, M.APC_OK,
         dict(tid_chosen=TID, rip_after=RIP, threads_seen=1, gui_threads=1, frozen_skipped=0)),
        ("irql", dict(irql=True), PID, RIP, M.APC_IRQL, {}),
        ("pid0", {}, 0, RIP, M.APC_BAD_ARG, {}),
        ("pid4", {}, 4, RIP, M.APC_BAD_ARG, {}),
        ("rip0", {}, PID, 0, M.APC_BAD_ARG, {}),
        ("rip_kernel", {}, PID, 0x0000800000000000, M.APC_BAD_ARG, {}),
        ("rip_all_ones", {}, PID, 0xFFFFFFFFFFFFFFFF, M.APC_BAD_ARG, {}),
        ("no_tlist", dict(tlist_ok=False), PID, RIP, M.APC_NO_W32_OFFSET, {}),
        ("self", dict(current_pid=PID), PID, RIP, M.APC_GUARD_REFUSED, {}),
        ("self_low32_with_high_bit", dict(current_pid=PID), (1 << 32) | PID, RIP,
         M.APC_GUARD_REFUSED, {}),
        ("proc_gone", dict(proc_exists=False), PID, RIP, M.APC_PROC_GONE, {}),
        ("collect_exc", dict(collect_exc=True), PID, RIP, M.APC_PROC_GONE, {}),
        ("no_threads", dict(threads=[]), PID, RIP, M.APC_PROC_GONE, {}),
        ("all_refs_fail", dict(threads=[dict(tid=0x11, gui=True, ref_ok=False)]),
         PID, RIP, M.APC_PROC_GONE, {}),
        ("no_gui", dict(threads=[dict(tid=0x21, gui=False), dict(tid=0x22, gui=False)]),
         PID, RIP, M.APC_NO_GUI_THREAD, dict(threads_seen=2, gui_threads=0)),
        ("all_busy", dict(threads=busy), PID, RIP, M.APC_ALL_BUSY,
         dict(threads_seen=2, gui_threads=2, frozen_skipped=2)),
        ("frame_invalid", dict(frame_ok=False), PID, RIP, M.APC_FRAME_FAIL,
         dict(tid_chosen=TID, threads_seen=1, gui_threads=1)),
        ("owner_recheck", dict(owner_recheck=False), PID, RIP, M.APC_FRAME_FAIL,
         dict(tid_chosen=TID)),
        ("write_readback_zero", dict(readback="exc"), PID, RIP, M.APC_WRITE_FAIL,
         dict(tid_chosen=TID, rip_after=0)),
        ("write_readback_other", dict(readback=RIP ^ 4), PID, RIP, M.APC_WRITE_FAIL,
         dict(tid_chosen=TID, rip_after=RIP ^ 4)),
        ("suspend_fail", dict(suspend_ok=False), PID, RIP, M.APC_SUSPEND_FAIL,
         dict(tid_chosen=TID)),
    ]


def expected_state(reason, fields):
    d = dict(threads_seen=0, gui_threads=0, frozen_skipped=0, tid_chosen=0,
             rip_after=0, reason=reason)
    if reason in (M.APC_FRAME_FAIL, M.APC_WRITE_FAIL, M.APC_SUSPEND_FAIL):
        # these are only reached after a GUI thread was collected and chosen
        d.update(threads_seen=1, gui_threads=1)
    d.update(fields)
    return d


def simple_reason_cases():
    """(name, engine kwargs, pid32, rip, expected ok, expected why, expected tid)."""
    return [
        ("ok", {}, 0x44, RIP, 1, 0, TID),
        ("irql", dict(irql=True), 0x44, RIP, 0, M.APC_IRQL, 0),
        ("pid0", {}, 0, RIP, 0, M.APC_BAD_ARG, 0),
        ("pid4", {}, 4, RIP, 0, M.APC_BAD_ARG, 0),
        ("rip0", {}, 0x44, 0, 0, M.APC_BAD_ARG, 0),
        ("rip_above_user", {}, 0x44, 0x0000800000000000, 0, M.APC_BAD_ARG, 0),
        ("self", dict(current_pid=0x44), 0x44, RIP, 0, M.APC_GUARD_REFUSED, 0),
        ("no_tlist", dict(tlist_ok=False), 0x44, RIP, 0, M.APC_NO_W32_OFFSET, 0),
        ("proc_gone", dict(proc_exists=False), 0x44, RIP, 0, M.APC_PROC_GONE, 0),
        ("collect_exc", dict(collect_exc=True), 0x44, RIP, 0, M.APC_PROC_GONE, 0),
        ("no_threads", dict(threads=[]), 0x44, RIP, 0, M.APC_PROC_GONE, 0),
        ("no_gui", dict(threads=[dict(tid=0x21, gui=False)]), 0x44, RIP, 0,
         M.APC_NO_GUI_THREAD, 0),
        ("all_busy", dict(threads=[dict(tid=0x31, gui=True, frozen=True)]), 0x44, RIP, 0,
         M.APC_ALL_BUSY, 0),
        ("frame_fail", dict(frame_ok=False), 0x44, RIP, 0, M.APC_FRAME_FAIL, TID),
        ("owner_recheck", dict(owner_recheck=False), 0x44, RIP, 0, M.APC_FRAME_FAIL, TID),
        ("write_zero", dict(readback="exc"), 0x44, RIP, 0, M.APC_WRITE_FAIL, TID),
        ("write_other", dict(readback=0xDEAD), 0x44, RIP, 0, M.APC_WRITE_FAIL, TID),
        ("suspend_fail", dict(suspend_ok=False), 0x44, RIP, 0, M.APC_SUSPEND_FAIL, TID),
    ]


def fake_svc(rc, values=None):
    """Return (fake, calls). The fake fills rsp with values (poison) and returns rc."""
    calls = []

    def fake(engine, req, rsp):
        calls.append((req.op, req.pid32, req.pid, req.rip))
        for k, v in (values or {}).items():
            setattr(rsp, k, v)
        return rc, rsp

    return fake, calls


POISON_SRSP = dict(reason=7, reserved0=-1, why=9, tid_chosen=0xBAD, rip_after=0xBAD2,
                   threads_seen=99, gui_threads=88, frozen_skipped=77, attempts=66,
                   ok=55, no_gui=44, frame_fail=33)


class ServiceContractTests(unittest.TestCase):
    def test_bad_req_null_rsp(self):
        eng = M.Engine()
        ret, rsp = M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_RUN_FULL, pid=PID, rip=RIP), None)
        self.assertEqual(M.SVC_BAD_REQ, ret)
        self.assertIsNone(rsp)
        self.assertEqual([], eng.calls)
        self.assertEqual((0, 0, 0, 0), eng.yghv_apc_stats()[0:4])
        eng.calls.clear()
        self.assertEqual((0, 0, 0, 0), eng.yghv_apc_stats())

    def test_bad_req_null_req_zeroes_rsp(self):
        for op in (M.SVC_OP_RUN_FULL, M.SVC_OP_STATS):
            eng = M.Engine()
            rsp = M.poison_rsp()
            ret, rsp = M.svc_exec(eng, None, rsp)
            self.assertEqual(M.SVC_BAD_REQ, ret)
            self.assertEqual(M.SvcRsp(), rsp)
            self.assertEqual([], eng.calls)

    def test_unknown_op_zeroes_rsp_and_never_calls_engine(self):
        for op in (3, 4, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 100, 0x100):
            with self.subTest(op=op):
                eng = M.Engine()
                rsp = M.poison_rsp()
                ret, rsp = M.svc_exec(eng, M.SvcReq(op=op, pid=PID, rip=RIP, pid32=0x44), rsp)
                self.assertEqual(M.SVC_BAD_REQ, ret)
                self.assertEqual(M.SvcRsp(), rsp)
                self.assertEqual([], eng.calls)
                self.assertEqual((0, 0, 0, 0), (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail))
                self.assertEqual(0, rsp.reason)

    def test_reused_rsp_cleared_before_valid_call(self):
        eng = M.Engine()
        rsp = M.poison_rsp()
        ret, rsp = M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_RUN_FULL, pid=PID, rip=RIP), rsp)
        self.assertEqual(0, ret)
        self.assertEqual(RIP, rsp.rip_after)
        self.assertEqual(0, rsp.why)
        self.assertEqual(0, rsp.attempts)
        self.assertEqual(0, rsp.ok)
        self.assertEqual(0, rsp.no_gui)
        self.assertEqual(0, rsp.frame_fail)
        self.assertEqual(0, rsp.reserved0)

    def test_full_reason_matrix_projection_and_return(self):
        for name, kw, pid, rip, reason, fields in full_reason_cases():
            with self.subTest(name=name):
                eng = M.Engine(**kw)
                req = M.SvcReq(op=M.SVC_OP_RUN_FULL, reserved=0xFEED, reserved1=0x77,
                               pid32=0xCAFE, pid=pid, rip=rip)
                rsp = M.poison_rsp()
                ret, rsp = M.svc_exec(eng, req, rsp)
                exp = expected_state(reason, fields)
                self.assertEqual(reason, ret)
                self.assertEqual(reason, rsp.reason)
                self.assertEqual(exp["tid_chosen"], rsp.tid_chosen)
                self.assertEqual(exp["rip_after"], rsp.rip_after)
                self.assertEqual(exp["threads_seen"], rsp.threads_seen)
                self.assertEqual(exp["gui_threads"], rsp.gui_threads)
                self.assertEqual(exp["frozen_skipped"], rsp.frozen_skipped)
                self.assertEqual(0, rsp.why)
                self.assertEqual(0, rsp.attempts)
                self.assertEqual(0, rsp.ok)
                self.assertEqual(0, rsp.no_gui)
                self.assertEqual(0, rsp.frame_fail)
                self.assertEqual(0, rsp.reserved0)
                self.assertEqual([("run", M.u64(pid), M.u64(rip))], eng.calls)
                self.assertEqual(1, eng.attempts)
                self.assertEqual(1 if reason == M.APC_OK else 0, eng.ok)
                self.assertEqual(1 if reason == M.APC_NO_GUI_THREAD else 0, eng.no_gui)
                self.assertEqual(1 if reason == M.APC_FRAME_FAIL else 0, eng.frame_fail)

    def test_full_frozen_skip_counts_only_before_chosen(self):
        threads = [dict(tid=0x11, gui=True, frozen=True),
                   dict(tid=0x12, gui=False, frozen=True),
                   dict(tid=0x13, gui=True, frozen=False),
                   dict(tid=0x14, gui=True, frozen=True)]
        eng = M.Engine(threads=threads)
        rsp = M.SvcRsp()
        ret, rsp = M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_RUN_FULL, pid=PID, rip=RIP), rsp)
        self.assertEqual(0, ret)
        self.assertEqual(0x13, rsp.tid_chosen)
        self.assertEqual(4, rsp.threads_seen)
        self.assertEqual(3, rsp.gui_threads)
        self.assertEqual(1, rsp.frozen_skipped)
        self.assertEqual(RIP, rsp.rip_after)

    def test_simple_reason_matrix_projection_and_return(self):
        for name, kw, pid32, rip, eok, ewhy, etid in simple_reason_cases():
            with self.subTest(name=name):
                eng = M.Engine(**kw)
                # pid (the full-width field) is deliberately unrelated: SIMPLE ignores it.
                req = M.SvcReq(op=M.SVC_OP_RUN_SIMPLE, reserved=0xBEEF, reserved1=0x55,
                               pid32=pid32, pid=0xDEADBEEF, rip=rip)
                rsp = M.poison_rsp()
                ret, rsp = M.svc_exec(eng, req, rsp)
                self.assertEqual(eok, ret)
                self.assertEqual(eok, rsp.reason)
                self.assertEqual(ewhy, rsp.why)
                self.assertEqual(etid, rsp.tid_chosen)
                self.assertEqual(0, rsp.rip_after)
                self.assertEqual(0, rsp.threads_seen)
                self.assertEqual(0, rsp.gui_threads)
                self.assertEqual(0, rsp.frozen_skipped)
                self.assertEqual(0, rsp.attempts)
                self.assertEqual(0, rsp.ok)
                self.assertEqual(0, rsp.no_gui)
                self.assertEqual(0, rsp.frame_fail)
                self.assertEqual(0, rsp.reserved0)
                self.assertEqual([("run_simple", M.u32(pid32), M.u64(rip))], eng.calls)
                self.assertEqual(1, eng.attempts)

    def test_simple_ignores_full_pid_and_full_ignores_pid32(self):
        eng = M.Engine()
        ret, rsp = M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_RUN_SIMPLE, pid32=0,
                                            pid=PID, rip=RIP), M.SvcRsp())
        self.assertEqual(0, ret)
        self.assertEqual(M.APC_BAD_ARG, rsp.why)
        self.assertEqual([("run_simple", 0, RIP)], eng.calls)
        eng2 = M.Engine()
        ret2, rsp2 = M.svc_exec(eng2, M.SvcReq(op=M.SVC_OP_RUN_FULL, pid=0,
                                               pid32=0x44, rip=RIP), M.SvcRsp())
        self.assertEqual(M.APC_BAD_ARG, ret2)
        self.assertEqual(0, rsp2.tid_chosen)
        self.assertEqual([("run", 0, RIP)], eng2.calls)

    def test_simple_passes_pid32_as_ulong_width(self):
        for pid32 in (0xFFFFABCD, 0x80000000, 0xFFFFFFFF, 1):
            eng = M.Engine()
            ret, _ = M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_RUN_SIMPLE, pid32=pid32, rip=RIP),
                                M.SvcRsp())
            self.assertEqual(1, ret)
            self.assertEqual([("run_simple", pid32, RIP)], eng.calls)

    def test_stats_projection_is_read_only(self):
        eng = M.Engine()
        # Build counters: 3 successes, 1 no-gui, 1 frame fail.
        eng.yghv_apc_run(PID, RIP, M.State())
        eng.yghv_apc_run(PID, RIP, M.State())
        eng.yghv_apc_run(PID, RIP, M.State())
        before = (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)
        self.assertEqual((3, 3, 0, 0), before)
        saved_threads, saved_frame = eng.threads, eng.frame_ok
        eng.threads = [dict(tid=1, gui=False)]
        eng.yghv_apc_run(PID, RIP, M.State())
        eng.threads = saved_threads
        eng.frame_ok = False
        eng.yghv_apc_run(PID, RIP, M.State())
        eng.frame_ok = saved_frame
        eng.calls.clear()
        want = (5, 3, 1, 1)
        self.assertEqual(want, (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail))
        req = M.SvcReq(op=M.SVC_OP_STATS, reserved=0xAA, reserved1=0xBB, pid32=0xCC,
                       pid=0xDD, rip=0xEE)
        rsp = M.poison_rsp()
        ret, rsp = M.svc_exec(eng, req, rsp)
        self.assertEqual(0, ret)
        self.assertEqual(0, rsp.reason)
        self.assertEqual(want[0], rsp.attempts)
        self.assertEqual(want[1], rsp.ok)
        self.assertEqual(want[2], rsp.no_gui)
        self.assertEqual(want[3], rsp.frame_fail)
        self.assertEqual(0, rsp.why)
        self.assertEqual(0, rsp.tid_chosen)
        self.assertEqual(0, rsp.rip_after)
        self.assertEqual(0, rsp.threads_seen)
        self.assertEqual(0, rsp.gui_threads)
        self.assertEqual(0, rsp.frozen_skipped)
        self.assertEqual([("stats",)], eng.calls)
        # STATS did not move any counter.
        self.assertEqual(want, (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail))

    def test_stats_zero_counters_is_ok_not_bad_req(self):
        eng = M.Engine()
        rsp = M.poison_rsp()
        ret, rsp = M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_STATS), rsp)
        self.assertEqual(0, ret)
        self.assertNotEqual(M.SVC_BAD_REQ, ret)
        self.assertEqual(0, rsp.reason)
        self.assertEqual((0, 0, 0, 0), (rsp.attempts, rsp.ok, rsp.no_gui, rsp.frame_fail))
        self.assertEqual([("stats",)], eng.calls)

    def test_stats_twice_returns_same_counters(self):
        eng = M.Engine()
        eng.yghv_apc_run(PID, RIP, M.State())
        r1 = M.SvcRsp()
        r2 = M.poison_rsp()
        M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_STATS), r1)
        M.svc_exec(eng, M.SvcReq(op=M.SVC_OP_STATS), r2)
        self.assertEqual((r1.attempts, r1.ok, r1.no_gui, r1.frame_fail),
                         (r2.attempts, r2.ok, r2.no_gui, r2.frame_fail))
        self.assertEqual((1, 1, 0, 0), (r2.attempts, r2.ok, r2.no_gui, r2.frame_fail))
        self.assertEqual([("run", PID, RIP), ("stats",), ("stats",)], eng.calls)

    def test_service_constants_and_layout_mirror(self):
        self.assertEqual((0, 1, 2), (M.SVC_OP_RUN_FULL, M.SVC_OP_RUN_SIMPLE, M.SVC_OP_STATS))
        self.assertEqual(-1, M.SVC_BAD_REQ)
        self.assertEqual(32, M.SVC_REQ_SIZE)
        self.assertEqual(88, M.SVC_RSP_SIZE)
        self.assertEqual(list(M.SvcReq.__dataclass_fields__), list(M.SVC_REQ_LAYOUT))
        self.assertEqual(list(M.SvcRsp.__dataclass_fields__), list(M.SVC_RSP_LAYOUT))
        off = 0
        for name, (o, size) in M.SVC_REQ_LAYOUT.items():
            self.assertEqual(off, o, name)
            off += size
        self.assertEqual(M.SVC_REQ_SIZE, off)
        off = 0
        for name, (o, size) in M.SVC_RSP_LAYOUT.items():
            self.assertEqual(off, o, name)
            off += size
        self.assertEqual(M.SVC_RSP_SIZE, off)
        self.assertEqual(list(range(11)), sorted(M.APC_REASONS))


class IoctlParityTests(unittest.TestCase):
    def test_old_new_run_parity_reason_matrix(self):
        for name, kw, pid, rip, reason, fields in full_reason_cases():
            with self.subTest(name=name):
                eo, en = M.Engine(**kw), M.Engine(**kw)
                ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_RUN, pid, rip)
                rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_RUN, pid, rip)
                self.assertEqual((ro.status, ro.info, ro.out), (rn.status, rn.info, rn.out))
                self.assertEqual(M.STATUS_SUCCESS, rn.status)
                self.assertEqual(64, rn.info)
                exp = expected_state(reason, fields)
                self.assertEqual(8, len(rn.out))
                self.assertEqual(reason, rn.out[0])
                self.assertEqual(exp["tid_chosen"], rn.out[1])
                self.assertEqual(exp["rip_after"], rn.out[2])
                self.assertEqual(exp["threads_seen"], rn.out[3])
                self.assertEqual(exp["gui_threads"], rn.out[4])
                self.assertEqual(exp["frozen_skipped"], rn.out[5])
                self.assertEqual(0, rn.out[6])
                self.assertEqual(0, rn.out[7])
                self.assertEqual(1, rn.service_calls)
                self.assertEqual(0, ro.service_calls)
                self.assertEqual(eo.calls, en.calls)
                self.assertEqual([("run", M.u64(pid), M.u64(rip))], en.calls)
                self.assertEqual((eo.attempts, eo.ok, eo.no_gui, eo.frame_fail),
                                 (en.attempts, en.ok, en.no_gui, en.frame_fail))

    def test_run_reason_codes_not_booleanized(self):
        for reason in range(1, 11):
            with self.subTest(reason=reason):
                kw = {}
                pid, rip = PID, RIP
                if reason == 1:
                    kw = dict(irql=True)
                elif reason == 2:
                    pid = 4
                elif reason == 3:
                    kw = dict(tlist_ok=False)
                elif reason == 4:
                    kw = dict(threads=[dict(tid=1, gui=False)])
                elif reason == 5:
                    kw = dict(threads=[dict(tid=1, gui=True, frozen=True)])
                elif reason == 6:
                    kw = dict(frame_ok=False)
                elif reason == 7:
                    kw = dict(readback="exc")
                elif reason == 8:
                    kw = dict(current_pid=PID)
                elif reason == 9:
                    kw = dict(proc_exists=False)
                elif reason == 10:
                    kw = dict(suspend_ok=False)
                eo, en = M.Engine(**kw), M.Engine(**kw)
                ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_RUN, pid, rip)
                rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_RUN, pid, rip)
                self.assertEqual(M.STATUS_SUCCESS, rn.status)
                self.assertEqual(64, rn.info)
                self.assertEqual(reason, rn.out[0])
                self.assertEqual(ro.out, rn.out)
                self.assertEqual(1, rn.service_calls)

    def test_run_passes_full_64bit_pid_without_truncation(self):
        # Low 32 bits equal current_pid: only a full-width pid reaches the engine
        # self check and answers GUARD_REFUSED; a truncated-to-zero pid would be BAD_ARG.
        pid = (1 << 32) | PID
        for path in ("old", "new"):
            eng = M.Engine(current_pid=PID)
            res = (M.ioctl_apc_old(eng, M.IOCTL_APC_OP_RUN, pid, RIP) if path == "old"
                   else M.ioctl_apc_new(eng, M.IOCTL_APC_OP_RUN, pid, RIP))
            self.assertEqual(M.APC_GUARD_REFUSED, res.out[0])
            self.assertEqual([("run", pid, RIP)], eng.calls)
        # High word only: truncation to 0 would answer BAD_ARG; full width succeeds.
        pid2 = 1 << 32
        eo, en = M.Engine(), M.Engine()
        ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_RUN, pid2, RIP)
        rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_RUN, pid2, RIP)
        self.assertEqual(0, rn.out[0])
        self.assertEqual(0, ro.out[0])
        self.assertEqual(ro.out, rn.out)
        self.assertEqual([("run", pid2, RIP)], en.calls)

    def test_run_passes_full_64bit_rip_and_range_is_engine_decided(self):
        for rip in (1, 0x00007FFFFFFFFFFF, 0x00007FFFFFFFFFFE, 0x00007FF700001234):
            eo, en = M.Engine(), M.Engine()
            ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_RUN, PID, rip)
            rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_RUN, PID, rip)
            self.assertEqual(0, rn.out[0])
            self.assertEqual(rip, rn.out[2])
            self.assertEqual(ro.out, rn.out)
            self.assertEqual([("run", PID, rip)], en.calls)
        for rip in (0, 0x0000800000000000, 0x0000800000000001, 0xFFFFFFFFFFFFFFFF):
            eo, en = M.Engine(), M.Engine()
            ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_RUN, PID, rip)
            rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_RUN, PID, rip)
            self.assertEqual(M.APC_BAD_ARG, rn.out[0])
            self.assertEqual(ro.out, rn.out)
            self.assertEqual([("run", PID, rip)], en.calls)
            self.assertEqual(M.STATUS_SUCCESS, rn.status)
            self.assertEqual(64, rn.info)

    def test_pad_is_ignored(self):
        for pad in (0, 1, 0xFFFFFFFF, 0x12345678):
            eo, en = M.Engine(), M.Engine()
            ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_RUN, PID, RIP, pad=pad)
            rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_RUN, PID, RIP, pad=pad)
            self.assertEqual((ro.status, ro.info, ro.out), (rn.status, rn.info, rn.out))

    def test_stats_parity_info_and_untouched_tail(self):
        eo, en = M.Engine(), M.Engine()
        # Same mixed history on both engines: success, BAD_ARG, no-gui, frame fail.
        for eng, path in ((eo, "old"), (en, "new")):
            fn = M.ioctl_apc_old if path == "old" else M.ioctl_apc_new
            fn(eng, M.IOCTL_APC_OP_RUN, PID, RIP)
            fn(eng, M.IOCTL_APC_OP_RUN, 0, RIP)
            eng.threads = [dict(tid=1, gui=False)]
            fn(eng, M.IOCTL_APC_OP_RUN, PID, RIP)
            eng.threads = M.default_threads()
            eng.frame_ok = False
            fn(eng, M.IOCTL_APC_OP_RUN, PID, RIP)
            eng.frame_ok = True
        want = (4, 1, 1, 1)
        ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_STATS, 0xDEAD, 0xBEEF)
        rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_STATS, 0xDEAD, 0xBEEF)
        self.assertEqual(want, ro.out[0:4])
        self.assertEqual(ro.out, rn.out)
        self.assertEqual((M.STATUS_SUCCESS, 32), (rn.status, rn.info))
        self.assertEqual(want, rn.out[0:4])
        self.assertEqual(POISON_BUF[4:], rn.out[4:])
        self.assertEqual(1, rn.service_calls)
        self.assertEqual(0, ro.service_calls)
        self.assertEqual(eo.calls, en.calls)
        # STATS did not move counters.
        self.assertEqual(want, (en.attempts, en.ok, en.no_gui, en.frame_fail))

    def test_stats_fresh_engine_parity(self):
        eo, en = M.Engine(), M.Engine()
        ro = M.ioctl_apc_old(eo, M.IOCTL_APC_OP_STATS, 0, 0)
        rn = M.ioctl_apc_new(en, M.IOCTL_APC_OP_STATS, 0, 0)
        self.assertEqual((ro.status, ro.info, ro.out), (rn.status, rn.info, rn.out))
        self.assertEqual((M.STATUS_SUCCESS, 32), (rn.status, rn.info))
        self.assertEqual((0, 0, 0, 0), rn.out[0:4])
        self.assertEqual([("stats",)], en.calls)

    def test_buffer_gates_and_unknown_ops_matrix(self):
        for in_len in (0, 1, 23, 24, 25, 64):
            for out_len in (0, 1, 63, 64, 65):
                for op in (M.IOCTL_APC_OP_RUN, M.IOCTL_APC_OP_STATS, 2, 3,
                           0xFFFFFFFF, 0x80000000):
                    with self.subTest(in_len=in_len, out_len=out_len, op=op):
                        eo, en = M.Engine(), M.Engine()
                        ro = M.ioctl_apc_old(eo, op, PID, RIP, 0xDEAD, in_len, out_len)
                        rn = M.ioctl_apc_new(en, op, PID, RIP, 0xDEAD, in_len, out_len)
                        self.assertEqual((ro.status, ro.info, ro.out),
                                         (rn.status, rn.info, rn.out))
                        if in_len < 24 or out_len < 64:
                            self.assertEqual(POISON_BUF, rn.out)
                            self.assertEqual([], eo.calls)
                            self.assertEqual([], en.calls)
                            self.assertEqual(0, rn.service_calls)
                            self.assertEqual(M.STATUS_BUFFER_TOO_SMALL, rn.status)
                            self.assertEqual(0, rn.info)
                        elif op == M.IOCTL_APC_OP_RUN:
                            self.assertEqual(M.STATUS_SUCCESS, rn.status)
                            self.assertEqual(64, rn.info)
                            self.assertEqual(1, rn.service_calls)
                            self.assertEqual([("run", PID, RIP)], en.calls)
                        elif op == M.IOCTL_APC_OP_STATS:
                            self.assertEqual(M.STATUS_SUCCESS, rn.status)
                            self.assertEqual(32, rn.info)
                            self.assertEqual(1, rn.service_calls)
                            self.assertEqual([("stats",)], en.calls)
                        else:
                            self.assertEqual(POISON_BUF, rn.out)
                            self.assertEqual([], eo.calls)
                            self.assertEqual([], en.calls)
                            self.assertEqual(0, rn.service_calls)
                            self.assertEqual(M.STATUS_INVALID_PARAMETER, rn.status)
                            self.assertEqual(0, rn.info)

    def test_unknown_wire_ops_invalid_parameter(self):
        for op in (2, 3, 4, 100, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF):
            eo, en = M.Engine(), M.Engine()
            ro = M.ioctl_apc_old(eo, op, PID, RIP)
            rn = M.ioctl_apc_new(en, op, PID, RIP)
            self.assertEqual(M.STATUS_INVALID_PARAMETER, rn.status)
            self.assertEqual(0, rn.info)
            self.assertEqual(POISON_BUF, rn.out)
            self.assertEqual(0, rn.service_calls)
            self.assertEqual([], en.calls)
            self.assertEqual((ro.status, ro.info, ro.out), (rn.status, rn.info, rn.out))

    def test_run_fail_closed_on_bad_req_and_negative_rc(self):
        for rc in (-1, -2, -5, -0x80000000, M.SVC_BAD_REQ):
            with self.subTest(rc=rc):
                eng = M.Engine()
                fake, calls = fake_svc(rc, POISON_SRSP)
                res = M.ioctl_apc_new(eng, M.IOCTL_APC_OP_RUN, PID, RIP, svc=fake)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, res.status)
                self.assertEqual(0, res.info)
                self.assertEqual(POISON_BUF, res.out)
                self.assertEqual(1, res.service_calls)
                self.assertEqual(1, len(calls))
                self.assertEqual([], eng.calls)
                self.assertEqual((0, 0, 0, 0), (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail))

    def test_stats_fail_closed_on_bad_req_and_negative_rc(self):
        for rc in (-1, -2, -99):
            with self.subTest(rc=rc):
                eng = M.Engine()
                fake, calls = fake_svc(rc, POISON_SRSP)
                res = M.ioctl_apc_new(eng, M.IOCTL_APC_OP_STATS, 0, 0, svc=fake)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, res.status)
                self.assertEqual(0, res.info)
                self.assertEqual(POISON_BUF, res.out)
                self.assertEqual(1, res.service_calls)
                self.assertEqual(1, len(calls))
                self.assertEqual([], eng.calls)

    def test_valid_zero_and_positive_service_results_still_succeed(self):
        eng = M.Engine()
        fake, calls = fake_svc(0, dict(reason=0, tid_chosen=TID, rip_after=RIP,
                                       threads_seen=5, gui_threads=3, frozen_skipped=2))
        res = M.ioctl_apc_new(eng, M.IOCTL_APC_OP_RUN, PID, RIP, svc=fake)
        self.assertEqual(M.STATUS_SUCCESS, res.status)
        self.assertEqual(64, res.info)
        self.assertEqual((0, TID, RIP, 5, 3, 2, 0, 0), res.out)
        self.assertEqual([], eng.calls)
        fake6, _ = fake_svc(6, dict(reason=6, tid_chosen=TID, rip_after=0,
                                    threads_seen=1, gui_threads=1, frozen_skipped=0))
        res6 = M.ioctl_apc_new(M.Engine(), M.IOCTL_APC_OP_RUN, PID, RIP, svc=fake6)
        self.assertEqual(M.STATUS_SUCCESS, res6.status)
        self.assertEqual(64, res6.info)
        self.assertEqual((6, TID, 0, 1, 1, 0, 0, 0), res6.out)
        fake_s, _ = fake_svc(0, dict(reason=0, attempts=11, ok=7, no_gui=2, frame_fail=1))
        ress = M.ioctl_apc_new(M.Engine(), M.IOCTL_APC_OP_STATS, 0, 0, svc=fake_s)
        self.assertEqual(M.STATUS_SUCCESS, ress.status)
        self.assertEqual(32, ress.info)
        self.assertEqual((11, 7, 2, 1), ress.out[0:4])


class RegistryParityTests(unittest.TestCase):
    def test_old_new_parity_full_reason_matrix(self):
        for name, kw, pid, rip, reason, fields in full_reason_cases():
            if not (0 <= pid <= 0xFFFFFFFF):
                continue
            with self.subTest(name=name):
                eo, en = M.Engine(**kw), M.Engine(**kw)
                ro = M.registry_apc_old(eo, pid, rip, 0x1111, 0x2222)
                rn = M.registry_apc_new(en, pid, rip, 0x1111, 0x2222)
                self.assertEqual((ro.magic, ro.reason, ro.out, ro.status, ro.rejects),
                                 (rn.magic, rn.reason, rn.out, rn.status, rn.rejects))
                self.assertEqual(M.REGCHAN_MAGIC, rn.magic)
                self.assertEqual(M.STATUS_SUCCESS, rn.status)
                self.assertEqual(0, rn.rejects)
                self.assertEqual(6, len(rn.out))
                exp = expected_state(reason, fields)
                eok = 1 if reason == M.APC_OK else 0
                self.assertEqual(eok, rn.out[0])
                self.assertEqual(exp["tid_chosen"], rn.out[1])
                self.assertEqual(reason, rn.out[2])
                self.assertEqual((0, 0, 0), rn.out[3:6])
                self.assertEqual(M.REGCHAN_OK if eok else M.REGCHAN_CALL_FAILED, rn.reason)
                self.assertEqual(1, rn.service_calls)
                self.assertEqual(0, ro.service_calls)
                self.assertEqual(eo.calls, en.calls)
                self.assertEqual([("run_simple", M.u32(pid), M.u64(rip))], en.calls)
                self.assertEqual((eo.attempts, eo.ok, eo.no_gui, eo.frame_fail),
                                 (en.attempts, en.ok, en.no_gui, en.frame_fail))

    def test_reason_codes_never_land_in_out0_and_boolean_never_in_out2(self):
        for reason in range(0, 11):
            with self.subTest(reason=reason):
                kw = {}
                pid = PID
                if reason == 1:
                    kw = dict(irql=True)
                elif reason == 2:
                    pid = 0
                elif reason == 3:
                    kw = dict(tlist_ok=False)
                elif reason == 4:
                    kw = dict(threads=[dict(tid=1, gui=False)])
                elif reason == 5:
                    kw = dict(threads=[dict(tid=1, gui=True, frozen=True)])
                elif reason == 6:
                    kw = dict(frame_ok=False)
                elif reason == 7:
                    kw = dict(readback="exc")
                elif reason == 8:
                    kw = dict(current_pid=PID)
                elif reason == 9:
                    kw = dict(proc_exists=False)
                elif reason == 10:
                    kw = dict(suspend_ok=False)
                en = M.Engine(**kw)
                rn = M.registry_apc_new(en, pid, RIP)
                self.assertEqual(1 if reason == 0 else 0, rn.out[0])
                self.assertEqual(reason, rn.out[2])
                self.assertEqual(M.REGCHAN_OK if reason == 0 else M.REGCHAN_CALL_FAILED, rn.reason)
                self.assertEqual(M.STATUS_SUCCESS, rn.status)

    def test_pid_is_low32_truncation_without_precheck(self):
        cases = [
            # arg0, expected pid the engine sees, expected why with default engine
            (0x0000000100000000, 0x00000000, M.APC_BAD_ARG),
            (0xFFFFFFFF00000004, 0x00000004, M.APC_BAD_ARG),
            (0x000000010000ABCD, 0x0000ABCD, M.APC_OK),
            (0xFFFFFFFF00000011, 0x00000011, M.APC_OK),
            (0x0000000000000044, 0x00000044, M.APC_OK),
            (0xFFFFFFFE00000044, 0x00000044, M.APC_OK),
        ]
        for arg0, seen_pid, why in cases:
            with self.subTest(arg0=hex(arg0)):
                eo, en = M.Engine(), M.Engine()
                ro = M.registry_apc_old(eo, arg0, RIP)
                rn = M.registry_apc_new(en, arg0, RIP)
                self.assertEqual((ro.magic, ro.reason, ro.out, ro.status, ro.rejects),
                                 (rn.magic, rn.reason, rn.out, rn.status, rn.rejects))
                self.assertEqual(why, rn.out[2])
                self.assertEqual(1 if why == 0 else 0, rn.out[0])
                self.assertEqual([("run_simple", seen_pid, RIP)], en.calls)
                self.assertEqual(1, rn.service_calls)

    def test_high_word_with_current_pid_reaches_engine_self_check(self):
        # If the adapter pre-rejected high bits (or truncated to 0), this would
        # never reach the engine's self check and would answer BAD_ARG instead.
        arg0 = (1 << 32) | PID
        eo, en = M.Engine(current_pid=PID), M.Engine(current_pid=PID)
        ro = M.registry_apc_old(eo, arg0, RIP)
        rn = M.registry_apc_new(en, arg0, RIP)
        self.assertEqual(M.APC_GUARD_REFUSED, rn.out[2])
        self.assertEqual((0, 0, M.APC_GUARD_REFUSED, 0, 0, 0), rn.out)
        self.assertEqual(M.REGCHAN_CALL_FAILED, rn.reason)
        self.assertEqual(ro.out, rn.out)
        self.assertEqual([("run_simple", PID, RIP)], en.calls)

    def test_rip_full_width_and_arg2_arg3_ignored(self):
        for rip in (1, 0x0000000010000000, 0x00007FFFFFFFFFFF, 0x00007FF700001234):
            with self.subTest(rip=hex(rip)):
                eo, en = M.Engine(), M.Engine()
                ro = M.registry_apc_old(eo, PID, rip)
                rn = M.registry_apc_new(en, PID, rip)
                self.assertEqual(0, rn.out[2])
                self.assertEqual(1, rn.out[0])
                self.assertEqual(M.REGCHAN_OK, rn.reason)
                self.assertEqual(ro.out, rn.out)
                self.assertEqual([("run_simple", PID, rip)], en.calls)
                self.assertEqual(TID, rn.out[1])   # out[1] is the chosen tid, never the rip
        for rip in (0, 0x0000800000000000, 0xFFFFFFFFFFFFFFFF):
            with self.subTest(rip=hex(rip)):
                eo, en = M.Engine(), M.Engine()
                ro = M.registry_apc_old(eo, PID, rip)
                rn = M.registry_apc_new(en, PID, rip)
                self.assertEqual(M.APC_BAD_ARG, rn.out[2])
                self.assertEqual((0, 0, M.APC_BAD_ARG, 0, 0, 0), rn.out)
                self.assertEqual(M.REGCHAN_CALL_FAILED, rn.reason)
                self.assertEqual(ro.out, rn.out)
                self.assertEqual([("run_simple", PID, rip)], en.calls)
        base_old, base_new = M.Engine(), M.Engine()
        r0o = M.registry_apc_old(base_old, PID, RIP)
        r0n = M.registry_apc_new(base_new, PID, RIP)
        for arg2, arg3 in ((0xFFFFFFFFFFFFFFFF, 0), (0, 0xFFFFFFFFFFFFFFFF),
                           (0xDEAD, 0xBEEF), (RIP, PID)):
            eo, en = M.Engine(), M.Engine()
            ro = M.registry_apc_old(eo, PID, RIP, arg2, arg3)
            rn = M.registry_apc_new(en, PID, RIP, arg2, arg3)
            self.assertEqual((r0o.magic, r0o.reason, r0o.out, r0o.status, r0o.rejects),
                             (ro.magic, ro.reason, ro.out, ro.status, ro.rejects))
            self.assertEqual((r0n.magic, r0n.reason, r0n.out, r0n.status, r0n.rejects),
                             (rn.magic, rn.reason, rn.out, rn.status, rn.rejects))
            self.assertEqual(eo.calls, en.calls)

    def test_projection_shape_tid_is_tid_not_rip(self):
        en = M.Engine(threads=[dict(tid=0x7777, gui=True)])
        rn = M.registry_apc_new(en, PID, RIP)
        self.assertEqual((1, 0x7777, 0, 0, 0, 0), rn.out)
        self.assertEqual(M.REGCHAN_MAGIC, rn.magic)
        self.assertEqual(M.REGCHAN_OK, rn.reason)
        self.assertEqual(M.REGCHAN_BAD_OP != rn.reason, True)

    def test_fail_closed_on_bad_req_and_negative_rc(self):
        for rc in (-1, -2, -5, -0x80000000, M.SVC_BAD_REQ):
            with self.subTest(rc=rc):
                eng = M.Engine()
                # Poisoned rsp even claims success (reason=1): rc must win.
                fake, calls = fake_svc(rc, POISON_SRSP)
                res = M.registry_apc_new(eng, PID, RIP, svc=fake)
                self.assertEqual((0, 0, 0, 0, 0, 0), res.out)
                self.assertEqual(M.REGCHAN_CALL_FAILED, res.reason)
                self.assertEqual(M.STATUS_SUCCESS, res.status)
                self.assertEqual(0, res.rejects)
                self.assertEqual(M.REGCHAN_MAGIC, res.magic)
                self.assertEqual(1, res.service_calls)
                self.assertEqual(1, len(calls))
                self.assertEqual([], eng.calls)

    def test_valid_zero_service_result_is_rejection_not_bad_req(self):
        # rc=0 with srsp.reason=0 is the ordinary SIMPLE rejection: it MUST
        # project out[0..2] and map to CALL_FAILED, not fail closed like rc=-1.
        eng = M.Engine()
        fake, calls = fake_svc(0, dict(reason=0, why=6, tid_chosen=0x4242))
        res = M.registry_apc_new(eng, PID, RIP, svc=fake)
        self.assertEqual((0, 0x4242, 6, 0, 0, 0), res.out)
        self.assertEqual(M.REGCHAN_CALL_FAILED, res.reason)
        self.assertEqual(M.STATUS_SUCCESS, res.status)
        self.assertEqual(0, res.rejects)
        self.assertEqual(1, res.service_calls)
        self.assertEqual([], eng.calls)

    def test_valid_positive_service_result_maps_ok(self):
        eng = M.Engine()
        fake, calls = fake_svc(1, dict(reason=1, why=0, tid_chosen=0x4242))
        res = M.registry_apc_new(eng, PID, RIP, svc=fake)
        self.assertEqual((1, 0x4242, 0, 0, 0, 0), res.out)
        self.assertEqual(M.REGCHAN_OK, res.reason)
        self.assertEqual(M.STATUS_SUCCESS, res.status)
        self.assertEqual(0, res.rejects)
        self.assertEqual([], eng.calls)

    def test_poisoned_service_success_does_not_bypass_mapping(self):
        # The mapping reads srsp.reason only; leftover fields are never projected.
        eng = M.Engine()
        fake, _ = fake_svc(1, dict(reason=1, why=0, tid_chosen=0x55, rip_after=0x99,
                                   threads_seen=9, gui_threads=8, frozen_skipped=7,
                                   attempts=6, ok=5, no_gui=4, frame_fail=3))
        res = M.registry_apc_new(eng, PID, RIP, svc=fake)
        self.assertEqual((1, 0x55, 0, 0, 0, 0), res.out)
        self.assertEqual(M.REGCHAN_OK, res.reason)


class CrossChannelParityTests(unittest.TestCase):
    def _run_sequence(self, path):
        eng = M.Engine()
        ioctl = M.ioctl_apc_old if path == "old" else M.ioctl_apc_new
        reg = M.registry_apc_old if path == "old" else M.registry_apc_new
        trace = []
        r = reg(eng, PID, RIP)
        trace.append((r.magic, r.reason, r.out, r.status, r.rejects,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = ioctl(eng, M.IOCTL_APC_OP_RUN, PID, RIP + 0x10)
        trace.append((r.status, r.info, r.out,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = ioctl(eng, M.IOCTL_APC_OP_STATS, 0, 0)
        trace.append((r.status, r.info, r.out,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = reg(eng, 0, RIP)                       # pid 0 -> BAD_ARG
        trace.append((r.magic, r.reason, r.out, r.status, r.rejects,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = ioctl(eng, M.IOCTL_APC_OP_STATS, 0, 0)
        trace.append((r.status, r.info, r.out,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = ioctl(eng, M.IOCTL_APC_OP_RUN, PID, 0)   # rip 0 -> BAD_ARG
        trace.append((r.status, r.info, r.out,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = reg(eng, 0xFFFFFFFF00000004, RIP)       # low32 = 4 -> BAD_ARG
        trace.append((r.magic, r.reason, r.out, r.status, r.rejects,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        r = ioctl(eng, M.IOCTL_APC_OP_STATS, 0, 0)
        trace.append((r.status, r.info, r.out,
                      (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail)))
        return trace, eng

    def test_cross_channel_shared_counters_old_vs_new(self):
        to, eo = self._run_sequence("old")
        tn, en = self._run_sequence("new")
        self.assertEqual(to, tn)
        self.assertEqual(eo.calls, en.calls)
        # 5 runs total: 2 successes (registry + ioctl), 3 BAD_ARG rejections; 3 STATS.
        self.assertEqual((5, 2, 0, 0), (en.attempts, en.ok, en.no_gui, en.frame_fail))
        self.assertEqual([("run_simple", PID, RIP), ("run", PID, RIP + 0x10), ("stats",),
                          ("run_simple", 0, RIP), ("stats",), ("run", PID, 0),
                          ("run_simple", 4, RIP), ("stats",)], en.calls)
        # Final STATS output reflects the cross-channel counts.
        self.assertEqual((5, 2, 0, 0), tn[-1][2][0:4])
        self.assertEqual(32, tn[-1][1])

    def test_no_gui_and_frame_fail_counters_shared_across_channels(self):
        def drive(path):
            eng = M.Engine(threads=[dict(tid=1, gui=False)])
            ioctl = M.ioctl_apc_old if path == "old" else M.ioctl_apc_new
            reg = M.registry_apc_old if path == "old" else M.registry_apc_new
            out = []
            r = reg(eng, PID, RIP)
            out.append((r.reason, r.out))
            s = ioctl(eng, M.IOCTL_APC_OP_STATS, 0, 0)
            out.append((s.status, s.info, s.out[0:4]))
            eng.threads = M.default_threads()
            eng.frame_ok = False
            r = reg(eng, PID, RIP)
            out.append((r.reason, r.out))
            f = ioctl(eng, M.IOCTL_APC_OP_RUN, PID, RIP)
            out.append((f.status, f.info, f.out[0:6]))
            s = ioctl(eng, M.IOCTL_APC_OP_STATS, 0, 0)
            out.append((s.status, s.info, s.out[0:4]))
            return out, eng

        oo, eo = drive("old")
        on, en = drive("new")
        self.assertEqual(oo, on)
        self.assertEqual(eo.calls, en.calls)
        self.assertEqual((M.REGCHAN_CALL_FAILED, (0, 0, M.APC_NO_GUI_THREAD, 0, 0, 0)), on[0])
        self.assertEqual((M.STATUS_SUCCESS, 32, (1, 0, 1, 0)), on[1])
        self.assertEqual((M.REGCHAN_CALL_FAILED, (0, TID, M.APC_FRAME_FAIL, 0, 0, 0)), on[2])
        self.assertEqual((M.STATUS_SUCCESS, 64, (6, TID, 0, 1, 1, 0)), on[3])
        self.assertEqual((M.STATUS_SUCCESS, 32, (3, 0, 1, 2)), on[4])
        self.assertEqual((3, 0, 1, 2), (en.attempts, en.ok, en.no_gui, en.frame_fail))

    def test_irql_state_flips_both_channels_identically(self):
        for path in ("old", "new"):
            eng = M.Engine(irql=True)
            ioctl = M.ioctl_apc_old if path == "old" else M.ioctl_apc_new
            reg = M.registry_apc_old if path == "old" else M.registry_apc_new
            r = reg(eng, PID, RIP)
            self.assertEqual((0, 0, M.APC_IRQL, 0, 0, 0), r.out)
            self.assertEqual(M.REGCHAN_CALL_FAILED, r.reason)
            f = ioctl(eng, M.IOCTL_APC_OP_RUN, PID, RIP)
            self.assertEqual(M.STATUS_SUCCESS, f.status)
            self.assertEqual(64, f.info)
            self.assertEqual(M.APC_IRQL, f.out[0])
            s = ioctl(eng, M.IOCTL_APC_OP_STATS, 0, 0)
            self.assertEqual((2, 0, 0, 0), s.out[0:4])
            self.assertEqual(32, s.info)

    def test_stats_never_increments_attempts(self):
        eng = M.Engine()
        for _ in range(5):
            M.ioctl_apc_new(eng, M.IOCTL_APC_OP_STATS, 0, 0)
        self.assertEqual((0, 0, 0, 0), (eng.attempts, eng.ok, eng.no_gui, eng.frame_fail))
        self.assertEqual(5, len(eng.calls))
        self.assertTrue(all(c == ("stats",) for c in eng.calls))


# =====================================================================
# Real-C source gate (--check-source)
# =====================================================================
SOURCE_ROOT = HERE.parents[2]
SOURCE_FILES = {
    "service_h": "YuanGuardHV/hv/common/yghv_apc_service.h",
    "service_c": "YuanGuardHV/hv/features/yghv_apc_service.c",
    "apc_h": "YuanGuardHV/hv/common/yghv_apc.h",
    "apc_c": "YuanGuardHV/hv/features/yghv_apc.c",
    "control_c": "YuanGuardHV/hv/control/control_device.c",
    "apc_adapter_c": "YuanGuardHV/hv/features/yghv_apc_adapter.c",
    "control_protect_c": "YuanGuardHV/hv/control/control_protect.c",
    "control_mem_c": "YuanGuardHV/hv/control/control_mem.c",
    "regchan_c": "YuanGuardHV/hv/features/yghv_regchan.c",
    "ioctl_h": "YuanGuardHV/hv/common/control_ioctl.h",
    "regchan_h": "YuanGuardHV/hv/common/yghv_regchan.h",
    "build_bat": "YuanGuardHV/build.bat",
}
# 2026-12-26 M6 拆分：control/ 域迁移后 control_device.c 只保留 dispatcher 路由，
# handler 定义分散在 control_protect.c / control_mem.c。CONTROL_C_KEYS 列出
# 承载 handler 定义的文件，control_c 索引按此拼接检索（dispatcher 路由仍在
# control_device.c，拼接顺序先 dispatcher 后 handler 文件）。
CONTROL_C_KEYS = ("control_c", "control_protect_c", "control_mem_c")

# The APC engine is the single owner and is NOT modified by this pilot.
EXPECTED_ENGINE_SHA256 = {
    "apc_h": "632a963dcd223ca8705aa0b2982e8d30e9617d66a9289d4ac8118594cd8f1495",
    "apc_c": "13d3fda020d07d41366be9163d3c8f17dfed92dcfa380343f14359f35a696253",
}

EXPECTED_SVC_REQ = [
    ("uint32_t", "op"), ("uint32_t", "reserved"), ("uint32_t", "pid32"),
    ("uint32_t", "reserved1"), ("uint64_t", "pid"), ("uint64_t", "rip"),
]
EXPECTED_SVC_RSP = [
    ("int32_t", "reason"), ("int32_t", "reserved0"), ("uint64_t", "why"),
    ("uint64_t", "tid_chosen"), ("uint64_t", "rip_after"),
    ("uint64_t", "threads_seen"), ("uint64_t", "gui_threads"),
    ("uint64_t", "frozen_skipped"), ("uint64_t", "attempts"), ("uint64_t", "ok"),
    ("uint64_t", "no_gui"), ("uint64_t", "frame_fail"),
]
EXPECTED_SVC_OPS = {
    "YGHV_APC_SVC_OP_RUN_FULL": 0,
    "YGHV_APC_SVC_OP_RUN_SIMPLE": 1,
    "YGHV_APC_SVC_OP_STATS": 2,
}
EXPECTED_APC_REASONS = {
    "YGHV_APC_OK": 0, "YGHV_APC_IRQL": 1, "YGHV_APC_BAD_ARG": 2,
    "YGHV_APC_NO_W32_OFFSET": 3, "YGHV_APC_NO_GUI_THREAD": 4,
    "YGHV_APC_ALL_BUSY": 5, "YGHV_APC_FRAME_FAIL": 6,
    "YGHV_APC_WRITE_FAIL": 7, "YGHV_APC_GUARD_REFUSED": 8,
    "YGHV_APC_PROC_GONE": 9, "YGHV_APC_SUSPEND_FAIL": 10,
}
EXPECTED_APC_STATE = [
    ("uint64_t", "threads_seen"), ("uint64_t", "gui_threads"),
    ("uint64_t", "frozen_skipped"), ("uint64_t", "tid_chosen"),
    ("uint64_t", "rip_after"), ("uint64_t", "reason"),
]
EXPECTED_RC_CMDS = {
    "YGHV_RC_PING": 0, "YGHV_RC_ETW_QUERY": 1, "YGHV_RC_ETW_APPLY": 2,
    "YGHV_RC_HIDE_PAGE": 3, "YGHV_RC_UNHIDE": 4, "YGHV_RC_APC_RUN": 5,
}
EXPECTED_RC_REASONS = {
    "YGHV_REGCHAN_OK": 0, "YGHV_REGCHAN_NOT_STARTED": 1,
    "YGHV_REGCHAN_BAD_MAGIC": 2, "YGHV_REGCHAN_BAD_SIZE": 3,
    "YGHV_REGCHAN_BAD_OP": 4, "YGHV_REGCHAN_IRQL": 5,
    "YGHV_REGCHAN_CALL_FAILED": 6, "YGHV_REGCHAN_NO_REPLY": 7,
    "YGHV_REGCHAN_REENTRANT": 8,
}
EXPECTED_IOCTL_INFO = ["0", "8 * sizeof(UINT64)", "4 * sizeof(UINT64)"]
EXPECTED_FULL_FIELDS = {"reason", "tid_chosen", "rip_after", "threads_seen",
                        "gui_threads", "frozen_skipped"}
EXPECTED_SIMPLE_FIELDS = {"reason", "tid_chosen", "why"}
EXPECTED_STATS_FIELDS = {"reason", "attempts", "ok", "no_gui", "frame_fail"}
EXPECTED_RUN_O = [
    (0, "(UINT64)(uint32_t)srsp.reason"),
    (1, "srsp.tid_chosen"),
    (2, "srsp.rip_after"),
    (3, "srsp.threads_seen"),
    (4, "srsp.gui_threads"),
    (5, "srsp.frozen_skipped"),
    (6, "0"),
    (7, "0"),
]
EXPECTED_STATS_O = [
    (0, "srsp.attempts"),
    (1, "srsp.ok"),
    (2, "srsp.no_gui"),
    (3, "srsp.frame_fail"),
]
EXPECTED_REG_OUT = [
    (0, "(uint64_t)(uint32_t)srsp.reason"),
    (1, "srsp.tid_chosen"),
    (2, "srsp.why"),
]


def _mask_c(text):
    """Replace C comments with spaces; keep string/char literals intact."""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c in ('"', "'"):
            q = c
            out.append(c)
            i += 1
            while i < n:
                out.append(text[i])
                if text[i] == "\\" and i + 1 < n:
                    out.append(text[i + 1])
                    i += 2
                    continue
                if text[i] == q:
                    i += 1
                    break
                i += 1
            continue
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            i = n if j < 0 else j + 2
            out.append(" ")
            continue
        if text.startswith("//", i):
            j = text.find("\n", i + 2)
            i = n if j < 0 else j
            out.append(" ")
            continue
        out.append(c)
        i += 1
    return "".join(out)


def _ws(text):
    return re.sub(r"\s+", " ", text).strip()


def _find_function(masked_text, name):
    """Return the body (between braces) of a C function definition."""
    m = re.search(r"\b" + re.escape(name) + r"\s*\([^;{}]*\)\s*\{", masked_text)
    if not m:
        return None
    start = m.end() - 1
    depth = 0
    for j in range(start, len(masked_text)):
        ch = masked_text[j]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return masked_text[start + 1:j]
    return None


def _typed_fields(masked_text, struct_tag, types):
    m = re.search(r"typedef\s+struct\s+_" + re.escape(struct_tag) +
                  r"\s*\{(.*?)\}", masked_text, re.S)
    if not m:
        return None
    return [(t, n) for t, n in
            re.findall(r"\b(" + types + r")\s+(\w+)\s*;", m.group(1))]


def _enum_map(masked_text, enum_tag):
    m = re.search(r"typedef\s+enum\s+_" + re.escape(enum_tag) +
                  r"\s*\{(.*?)\}", masked_text, re.S)
    if not m:
        return None
    return {k: int(v) for k, v in
            re.findall(r"([A-Za-z_]\w*)\s*=\s*(\d+)", m.group(1))}


def _slice_between(norm_text, start, end):
    s = _ws(start)
    e = _ws(end)
    i = norm_text.find(s)
    if i < 0:
        return None
    j = norm_text.find(e, i + len(s))
    if j < 0:
        return None
    return norm_text[i:j]


def _check_seq(errors, label, text, needles):
    norm = _ws(text)
    pos = 0
    ok = True
    for needle in needles:
        nn = _ws(needle)
        idx = norm.find(nn, pos)
        if idx < 0:
            errors.append("%s: missing or out of order: %s" % (label, needle))
            ok = False
            continue
        pos = idx + len(nn)
    return ok


def _check_seq_unique(errors, label, text, needles):
    """OBS-B: _check_seq walked ordered anchors but allowed an EXTRA repeated
    assignment after a canonical one. This variant requires each
    ASSIGNMENT-LIKE anchor (contains '=' or '->') to occur EXACTLY once.
    Generic closing anchors such as 'break;' or '}' are only checked for order."""
    norm = _ws(text)
    pos = 0
    ok = True
    for needle in needles:
        nn = _ws(needle)
        idx = norm.find(nn, pos)
        if idx < 0:
            errors.append("%s: missing or out of order: %s" % (label, needle))
            ok = False
            continue
        is_mapping = ('=' in needle) or ('->' in needle)
        if is_mapping and norm.find(nn, idx + len(nn)) >= 0:
            errors.append("%s: mapping anchor appears more than once: %s" % (label, needle))
            ok = False
        pos = idx + len(nn)
    return ok


# ---- typed service header --------------------------------------------------
def _check_service_header(errors, masked_h):
    if _typed_fields(masked_h, "YGHV_APC_SVC_REQ",
                     "uint32_t|int32_t|uint64_t") != EXPECTED_SVC_REQ:
        errors.append("service.h: YGHV_APC_SVC_REQ fields/order/types drifted")
    if _typed_fields(masked_h, "YGHV_APC_SVC_RSP",
                     "uint32_t|int32_t|uint64_t") != EXPECTED_SVC_RSP:
        errors.append("service.h: YGHV_APC_SVC_RSP fields/order/types drifted")
    if _enum_map(masked_h, "YGHV_APC_SVC_OP") != EXPECTED_SVC_OPS:
        errors.append("service.h: YGHV_APC_SVC_OP enum drifted")
    if not re.search(r"#define\s+YGHV_APC_SVC_BAD_REQ\s+\(\(int\)-1\)", masked_h):
        errors.append("service.h: YGHV_APC_SVC_BAD_REQ must remain ((int)-1)")
    if not re.search(r"\bint\s+yghv_apc_svc_exec\s*\(\s*const\s+yghv_apc_svc_req_t\s*\*\s*req\s*,\s*yghv_apc_svc_rsp_t\s*\*\s*rsp\s*\)\s*;", masked_h):
        errors.append("service.h: yghv_apc_svc_exec prototype drifted or missing")
    includes = re.findall(r'#include\s*([<"][^>"]+[>"])', masked_h)
    if includes != ["<stdint.h>"]:
        errors.append("service.h: must include only <stdint.h>, found %r" % (includes,))
    for bad in ("YGHV_APC_OP_", "YGHV_RC_APC_RUN", "YGHV_REGCHAN", "yghv_ioctl"):
        if bad in masked_h:
            errors.append("service.h: wire/channel token leaked into typed contract: " + bad)


# ---- unchanged wire / engine headers --------------------------------------
def _check_wire_and_engine_headers(errors, sources):
    masked_ioctl = _mask_c(sources["ioctl_h"])
    masked_rc_h = _mask_c(sources["regchan_h"])
    masked_apc_h = _mask_c(sources["apc_h"])

    for name, val in (("RUN", 0), ("STATS", 1)):
        if not re.search(r"#define\s+YGHV_APC_OP_%s\s+%d\b" % (name, val), masked_ioctl):
            errors.append("control_ioctl.h: YGHV_APC_OP_%s must remain %d" % (name, val))
    if "YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83E, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)" not in _ws(masked_ioctl):
        errors.append("control_ioctl.h: IOCTL_YGHV_APC code drifted")
    if _typed_fields(masked_ioctl, "YGHV_IOCTL_3REQ", "ULONG_PTR|ULONG") != [
            ("ULONG", "op"), ("ULONG", "_pad"), ("ULONG_PTR", "a"), ("ULONG_PTR", "b")]:
        errors.append("control_ioctl.h: yghv_ioctl_3req_t layout drifted")

    if _enum_map(masked_rc_h, "YGHV_REGCHAN_CMD") != EXPECTED_RC_CMDS:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_CMD enum values drifted")
    if _enum_map(masked_rc_h, "YGHV_REGCHAN_REASON") != EXPECTED_RC_REASONS:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_REASON enum values drifted")
    if _typed_fields(masked_rc_h, "YGHV_REGCHAN_REQ", "uint32_t|uint64_t") != [
            ("uint32_t", "magic"), ("uint32_t", "op"), ("uint64_t", "arg0"),
            ("uint64_t", "arg1"), ("uint64_t", "arg2"), ("uint64_t", "arg3")]:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_REQ layout drifted")
    m = re.search(r"typedef\s+struct\s+_YGHV_REGCHAN_RSP\s*\{(.*?)\}\s*YGHV_REGCHAN_RSP\s*;",
                  masked_rc_h, re.S)
    rs = None if not m else re.findall(
        r"\b(?:uint32_t|uint64_t)\s+(\w+)(\[\d+\])?\s*;", m.group(1))
    rs = None if rs is None else [a + (b or "") for a, b in rs]
    if rs != ["magic", "reason", "out[6]"]:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_RSP layout drifted: %r" % (rs,))
    if not re.search(r"#define\s+YGHV_REGCHAN_MAGIC\s+0x59474331u", masked_rc_h):
        errors.append("yghv_regchan.h: YGHV_REGCHAN_MAGIC drifted")

    if _enum_map(masked_apc_h, "YGHV_APC_REASON") != EXPECTED_APC_REASONS:
        errors.append("yghv_apc.h: YGHV_APC_REASON enum values drifted")
    if _typed_fields(masked_apc_h, "YGHV_APC_STATE", "uint64_t") != EXPECTED_APC_STATE:
        errors.append("yghv_apc.h: yghv_apc_state_t fields/order drifted")
    nh = _ws(masked_apc_h)
    for proto in (
            "int yghv_apc_run(uint64_t pid, uint64_t rip, yghv_apc_state_t *state);",
            "int yghv_apc_run_simple(ULONG pid, uint64_t rip, uint64_t *tid, uint64_t *why);",
            "void yghv_apc_stats(uint64_t *attempts, uint64_t *ok, uint64_t *no_gui, uint64_t *frame_fail);"):
        if proto not in nh:
            errors.append("yghv_apc.h: engine prototype drifted: " + proto)


# ---- yghv_apc_service.c ----------------------------------------------------
_FORBIDDEN_SVC_REGEX = [
    r"\bstatic\b", r"\bswitch\b", r"\bcase\b", r"\bgoto\b", r"\bwhile\b",
    r"\bfor\b", r"__try", r"__except",
    r"\bExAllocate\w*", r"\bExFree\w*", r"\bRtlAllocate\w*", r"\bRtlFree\w*",
    r"\bMmAllocate\w*", r"\bMmFree\w*",
    r"\bKeAcquire\w*", r"\bKeRelease\w*", r"\bKeEnter\w*", r"\bKeLeave\w*",
    r"\bExAcquire\w*", r"\bExRelease\w*", r"\bInterlocked\w*",
    r"\bKeAreAllApcsDisabled\b", r"\bKeGetCurrentIrql\b", r"\bKeRaiseIrql\b",
    r"\bKeLowerIrql\b", r"\bSeSinglePrivilegeCheck\b", r"\bSePrivilegeCheck\b",
    r"\byghv_control_ioctl_authorized\b", r"\bDbgPrint\w*", r"\bLOG_\w*",
    r"\bWPP\w*", r"\bZw\w+", r"\bIo\w+", r"\bIRP\b",
    r"\bYGHV_REGCHAN\w*", r"\bYGHV_APC_OP_\w*", r"\bIOCTL_\w*",
    r"\byghv_ioctl\w*", r"\bregchan\w*", r"\bcontrol_ioctl\w*",
]


def _check_service_impl(errors, masked_c):
    for pat in _FORBIDDEN_SVC_REGEX:
        m = re.search(pat, masked_c)
        if m:
            errors.append("service.c: forbidden token in thin facade: %s" % m.group(0))
    includes = re.findall(r'#include\s*([<"][^>"]+[>"])', masked_c)
    want_inc = ['<ntifs.h>', '<stdint.h>', '"common/yghv_apc_service.h"', '"common/yghv_apc.h"']
    if includes != want_inc:
        errors.append("service.c: include set drifted: %r" % (includes,))
    if "static" in masked_c:
        errors.append("service.c: service must stay stateless (static found)")

    body = _find_function(masked_c, "yghv_apc_svc_exec")
    if body is None:
        errors.append("service.c: yghv_apc_svc_exec definition not found")
        return
    n = _ws(body)
    zero = n.find("RtlZeroMemory(rsp, sizeof(*rsp));")
    if zero < 0:
        errors.append("service.c: rsp is not zeroed")
    else:
        first_rsp = n.find("rsp->")
        if 0 <= first_rsp < zero:
            errors.append("service.c: rsp field used before zeroing")
    _check_seq(errors, "service.c entry order", n, [
        "if (rsp == NULL) return YGHV_APC_SVC_BAD_REQ;",
        "RtlZeroMemory(rsp, sizeof(*rsp));",
        "if (req == NULL) return YGHV_APC_SVC_BAD_REQ;",
    ])
    if re.search(r"->\s*reserved1?\b", n):
        errors.append("service.c: reserved fields must not be validated or read")

    op_checks = re.findall(r"req->op == (\w+)", n)
    if op_checks != ["YGHV_APC_SVC_OP_RUN_FULL", "YGHV_APC_SVC_OP_RUN_SIMPLE",
                     "YGHV_APC_SVC_OP_STATS"]:
        errors.append("service.c: service op if/else chain missing, reordered or extended: %r" % (op_checks,))
    i_f = n.find("if (req->op == YGHV_APC_SVC_OP_RUN_FULL) {")
    i_s = n.find("else if (req->op == YGHV_APC_SVC_OP_RUN_SIMPLE) {")
    i_t = n.find("else if (req->op == YGHV_APC_SVC_OP_STATS) {")
    if not (0 <= i_f < i_s < i_t):
        errors.append("service.c: cannot locate the three op branches in order")
        return
    full = n[i_f:i_s]
    simple = n[i_s:i_t]
    stats = n[i_t:]

    _check_seq(errors, "service.c RUN_FULL", full, [
        "if (req->op == YGHV_APC_SVC_OP_RUN_FULL) {",
        "yghv_apc_state_t st;",
        "int rc;",
        "RtlZeroMemory(&st, sizeof(st));",
        "rc = yghv_apc_run(req->pid, req->rip, &st);",
        "rsp->reason = (int32_t)rc;",
        "rsp->tid_chosen = st.tid_chosen;",
        "rsp->rip_after = st.rip_after;",
        "rsp->threads_seen = st.threads_seen;",
        "rsp->gui_threads = st.gui_threads;",
        "rsp->frozen_skipped = st.frozen_skipped;",
        "return rc;",
    ])
    full_fields = set(re.findall(r"rsp->(\w+)\s*=", full))
    if full_fields != EXPECTED_FULL_FIELDS:
        errors.append("service.c: RUN_FULL response fields drifted: %r" % (sorted(full_fields),))
    if full.count("yghv_apc_run(") != 1:
        errors.append("service.c: RUN_FULL must call yghv_apc_run exactly once")
    for bad in ("yghv_apc_run_simple(", "yghv_apc_stats(", "pid32", "yghv_apc_run_simple"):
        if bad in full:
            errors.append("service.c: RUN_FULL must not reference " + bad)

    _check_seq(errors, "service.c RUN_SIMPLE", simple, [
        "else if (req->op == YGHV_APC_SVC_OP_RUN_SIMPLE) {",
        "uint64_t tid = 0;",
        "uint64_t why = 0;",
        "int ok = yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why);",
        "rsp->reason = (int32_t)ok;",
        "rsp->tid_chosen = tid;",
        "rsp->why = why;",
        "return ok;",
    ])
    simple_fields = set(re.findall(r"rsp->(\w+)\s*=", simple))
    if simple_fields != EXPECTED_SIMPLE_FIELDS:
        errors.append("service.c: RUN_SIMPLE response fields drifted: %r" % (sorted(simple_fields),))
    if simple.count("yghv_apc_run_simple(") != 1:
        errors.append("service.c: RUN_SIMPLE must call yghv_apc_run_simple exactly once")
    for bad in ("yghv_apc_run(", "yghv_apc_stats("):
        if bad in simple:
            errors.append("service.c: RUN_SIMPLE must not call " + bad)
    if re.search(r"req->pid(?![A-Za-z0-9_])", simple):
        errors.append("service.c: RUN_SIMPLE must read pid32, never the full-width pid")

    stats_head = stats[:stats.find("return YGHV_APC_SVC_BAD_REQ;")] if "return YGHV_APC_SVC_BAD_REQ;" in stats else stats
    _check_seq(errors, "service.c STATS", stats_head, [
        "else if (req->op == YGHV_APC_SVC_OP_STATS) {",
        "uint64_t att = 0, okn = 0, nog = 0, ff = 0;",
        "yghv_apc_stats(&att, &okn, &nog, &ff);",
        "rsp->reason = YGHV_APC_OK;",
        "rsp->attempts = att;",
        "rsp->ok = okn;",
        "rsp->no_gui = nog;",
        "rsp->frame_fail = ff;",
        "return YGHV_APC_OK;",
    ])
    stats_fields = set(re.findall(r"rsp->(\w+)\s*=", stats_head))
    if stats_fields != EXPECTED_STATS_FIELDS:
        errors.append("service.c: STATS response fields drifted: %r" % (sorted(stats_fields),))
    if stats_head.count("yghv_apc_stats(") != 1:
        errors.append("service.c: STATS must call yghv_apc_stats exactly once")
    for bad in ("yghv_apc_run(", "yghv_apc_run_simple(", "pid32", "req->rip", "req->pid"):
        if bad in stats_head:
            errors.append("service.c: STATS must not reference " + bad)

    returns = re.findall(r"return [^;]+;", n)
    if len(returns) < 4 or returns[-4:] != ["return rc;", "return ok;", "return YGHV_APC_OK;",
                                             "return YGHV_APC_SVC_BAD_REQ;"]:
        errors.append("service.c: return shape drifted: %r" % (returns,))
    if n.count("yghv_apc_run(") != 1 or n.count("yghv_apc_run_simple(") != 1 or \
            n.count("yghv_apc_stats(") != 1:
        errors.append("service.c: each engine API must be invoked exactly once in total")


# ---- yghv_apc_adapter.c: yghv_ctl_op_apc (was control_device.c; M6 slice C) -
#
# The handler body has been moved out of control/control_device.c into
# features/yghv_apc_adapter.c with external linkage. control_device.c keeps only
# its include/auth contract; the adapter must carry <ntddk.h>, control_ioctl.h
# and the typed service header, must define the handler non-static, and must
# never reach the APC engine or its state directly.
def _check_ioctl_adapter(errors, masked_ctrl, masked_adapter=None):
    if re.search(r'#include\s+"(?:common/)?yghv_apc\.h"', masked_ctrl):
        errors.append("control_device.c: still includes yghv_apc.h directly")
    if not re.search(r'#include\s+"common/yghv_apc_service\.h"', masked_ctrl):
        errors.append("control_device.c: missing common/yghv_apc_service.h include")
    calls = re.findall(r"\b(yghv_apc_\w+)\s*\(", masked_ctrl)
    bad_calls = sorted(set(c for c in calls if c != "yghv_apc_svc_exec"))
    if bad_calls:
        errors.append("control_device.c: direct APC engine call(s) found: %r" % (bad_calls,))
    if "yghv_apc_state_t" in masked_ctrl:
        errors.append("control_device.c: adapter must not use yghv_apc_state_t")
    if "yghv_control_ioctl_authorized" not in masked_ctrl:
        errors.append("control_device.c: IOCTL auth gate missing")

    if masked_adapter is None:
        errors.append("yghv_apc_adapter.c: source missing from source set")
        body_src = masked_ctrl
        body_label = "control_device.c"
    else:
        for inc in ("#include <ntddk.h>", '#include "control_ioctl.h"',
                    '#include "common/yghv_apc_service.h"'):
            if inc not in masked_adapter:
                errors.append("yghv_apc_adapter.c: missing include " + inc)
        if re.search(r'#include\s+"(?:common/)?yghv_apc\.h"', masked_adapter):
            errors.append("yghv_apc_adapter.c: includes yghv_apc.h directly")
        acalls = re.findall(r"\b(yghv_apc_\w+)\s*\(", masked_adapter)
        abad = sorted(set(c for c in acalls if c != "yghv_apc_svc_exec"))
        if abad:
            errors.append("yghv_apc_adapter.c: direct APC engine call(s) found: %r" % (abad,))
        if "yghv_apc_state_t" in masked_adapter:
            errors.append("yghv_apc_adapter.c: adapter must not use yghv_apc_state_t")
        if re.search(r"\bstatic\b", masked_adapter):
            errors.append("yghv_apc_adapter.c: static linkage found (handler must be extern)")
        if not re.search(r"^[ \t]*NTSTATUS[ \t]+yghv_ctl_op_apc[ \t]*\([ \t]*yghv_ctl_req_t[ \t]*\*[ \t]*r[ \t]*\)[ \t]*\{", masked_adapter, re.M):
            errors.append("yghv_apc_adapter.c: yghv_ctl_op_apc must be defined as non-static NTSTATUS yghv_ctl_op_apc(yghv_ctl_req_t *r)")
        body_src = masked_adapter
        body_label = "yghv_apc_adapter.c"

    body = _find_function(body_src, "yghv_ctl_op_apc")
    if body is None:
        errors.append(body_label + ": yghv_ctl_op_apc definition not found")
        return
    n = _ws(body)
    _check_seq(errors, "IOCTL top-level order", n, [
        "ULONG info = 0;",
        "NTSTATUS status = STATUS_SUCCESS;",
        "if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;",
        "if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;",
        "RtlCopyMemory(&in, buf, sizeof(in));",
        "switch (in.op) {",
        "case YGHV_APC_OP_RUN: {",
        "case YGHV_APC_OP_STATS: {",
        "default:",
        "r->info = info;",
        "return status;",
    ])
    status_assigns = re.findall(r"\bstatus\s*=\s*([A-Za-z0-9_]+)\s*;", n)
    if (status_assigns.count("STATUS_SUCCESS") != 1 or
            status_assigns.count("STATUS_INVALID_PARAMETER") != 3 or
            len(status_assigns) != 4):
        errors.append("IOCTL: status assignment shape drifted: %r" % (status_assigns,))
    info_vals = [_ws(x) for x in re.findall(r"(?<![->A-Za-z0-9_])info\s*=\s*([^;]+);", n)]
    if info_vals != EXPECTED_IOCTL_INFO:
        errors.append("IOCTL: info length constants drifted: %r" % (info_vals,))

    run = _slice_between(n, "case YGHV_APC_OP_RUN: {", "case YGHV_APC_OP_STATS: {")
    stats = _slice_between(n, "case YGHV_APC_OP_STATS: {", "default:")
    dflt = n[n.find("default:"):n.find("r->info = info;")] if "default:" in n else None
    for label, part in (("RUN", run), ("STATS", stats), ("default", dflt)):
        if not part:
            errors.append("IOCTL: missing %s branch" % label)
    if not run or not stats or not dflt:
        return

    setup = [
        "yghv_apc_svc_req_t sreq;",
        "yghv_apc_svc_rsp_t srsp;",
        "int rc;",
        "RtlZeroMemory(&sreq, sizeof(sreq));",
    ]
    guard = [
        "if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {",
        "status = STATUS_INVALID_PARAMETER;",
        "break;",
        "}",
    ]
    _check_seq_unique(errors, "IOCTL RUN projection", run, [
        "case YGHV_APC_OP_RUN: {"] + setup + [
        "sreq.op = YGHV_APC_SVC_OP_RUN_FULL;",
        "sreq.pid = (uint64_t)in.a;",
        "sreq.rip = (uint64_t)in.b;",
        "rc = yghv_apc_svc_exec(&sreq, &srsp);",
    ] + guard + [
        "o[0] = (UINT64)(uint32_t)srsp.reason;",
        "o[1] = srsp.tid_chosen;",
        "o[2] = srsp.rip_after;",
        "o[3] = srsp.threads_seen;",
        "o[4] = srsp.gui_threads;",
        "o[5] = srsp.frozen_skipped;",
        "o[6] = 0;",
        "o[7] = 0;",
        "info = 8 * sizeof(UINT64);",
        "break;",
        "}",
    ])
    run_o = [(int(i), _ws(expr)) for i, expr in
             re.findall(r"o\[(\d+)\]\s*=\s*([^;]+);", run)]
    if run_o != EXPECTED_RUN_O:
        errors.append("IOCTL RUN: o[] projection drifted: %r" % (run_o,))
    run_sreq = re.findall(r"sreq\.(\w+)\s*=\s*([^;]+);", run)
    if run_sreq != [("op", "YGHV_APC_SVC_OP_RUN_FULL"),
                    ("pid", "(uint64_t)in.a"), ("rip", "(uint64_t)in.b")]:
        errors.append("IOCTL RUN: typed request fields drifted: %r" % (run_sreq,))
    if run.count("yghv_apc_svc_exec(") != 1:
        errors.append("IOCTL RUN: must call yghv_apc_svc_exec exactly once")
    if run.count("if (") != 1:
        errors.append("IOCTL RUN: unexpected conditional (status must not depend on reason)")
    guard_pos = run.find("if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {")
    first_o = run.find("o[")
    if guard_pos < 0 or (0 <= first_o < guard_pos):
        errors.append("IOCTL RUN: BAD_REQ guard must precede every o[] write")
    for bad in ("pid32", "RUN_SIMPLE", "srsp.why", "srsp.attempts", "srsp.ok",
                "srsp.no_gui", "srsp.frame_fail"):
        if bad in run:
            errors.append("IOCTL RUN: must not reference " + bad)

    _check_seq_unique(errors, "IOCTL STATS projection", stats, [
        "case YGHV_APC_OP_STATS: {"] + setup + [
        "sreq.op = YGHV_APC_SVC_OP_STATS;",
        "rc = yghv_apc_svc_exec(&sreq, &srsp);",
    ] + guard + [
        "o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;",
        "info = 4 * sizeof(UINT64);",
        "break;",
        "}",
    ])
    stats_o = [(int(i), _ws(expr)) for i, expr in
               re.findall(r"o\[(\d+)\]\s*=\s*([^;]+);", stats)]
    if stats_o != EXPECTED_STATS_O:
        errors.append("IOCTL STATS: o[] projection drifted: %r" % (stats_o,))
    stats_sreq = re.findall(r"sreq\.(\w+)\s*=\s*([^;]+);", stats)
    if stats_sreq != [("op", "YGHV_APC_SVC_OP_STATS")]:
        errors.append("IOCTL STATS: typed request fields drifted: %r" % (stats_sreq,))
    if stats.count("yghv_apc_svc_exec(") != 1:
        errors.append("IOCTL STATS: must call yghv_apc_svc_exec exactly once")
    if stats.count("if (") != 1:
        errors.append("IOCTL STATS: unexpected conditional")
    guard_pos = stats.find("if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {")
    first_o = stats.find("o[")
    if guard_pos < 0 or (0 <= first_o < guard_pos):
        errors.append("IOCTL STATS: BAD_REQ guard must precede every o[] write")
    for bad in ("sreq.pid", "sreq.rip", "srsp.reason", "srsp.tid_chosen", "srsp.rip_after",
                "srsp.why", "RUN_FULL", "RUN_SIMPLE", "threads_seen", "gui_threads",
                "frozen_skipped"):
        if bad in stats:
            errors.append("IOCTL STATS: must not reference " + bad)

    if n.count("yghv_apc_svc_exec(") != 2:
        errors.append("IOCTL handler: expected exactly two service calls, found %d" %
                      n.count("yghv_apc_svc_exec("))
    if "yghv_apc_svc_exec" in dflt or "o[" in dflt or "info =" in dflt:
        errors.append("IOCTL default: must not call the service or write output")
    _check_seq(errors, "IOCTL default", dflt, [
        "default:",
        "status = STATUS_INVALID_PARAMETER;",
        "break;",
    ])


# ---- yghv_regchan.c: YGHV_RC_APC_RUN ---------------------------------------
def _check_registry_adapter(errors, masked_reg):
    if re.search(r'#include\s+"(?:common/)?yghv_apc\.h"', masked_reg):
        errors.append("yghv_regchan.c: still includes yghv_apc.h directly")
    if not re.search(r'#include\s+"common/yghv_apc_service\.h"', masked_reg):
        errors.append("yghv_regchan.c: missing common/yghv_apc_service.h include")
    calls = re.findall(r"\b(yghv_apc_\w+)\s*\(", masked_reg)
    bad_calls = sorted(set(c for c in calls if c != "yghv_apc_svc_exec"))
    if bad_calls:
        errors.append("yghv_regchan.c: direct APC engine call(s) found: %r" % (bad_calls,))
    if "yghv_apc_state_t" in masked_reg:
        errors.append("yghv_regchan.c: adapter must not use yghv_apc_state_t")
    if masked_reg.count("yghv_apc_svc_exec(") != 1:
        errors.append("yghv_regchan.c: expected exactly one yghv_apc_svc_exec call")

    body = _find_function(masked_reg, "yghv_rc_dispatch")
    if body is None:
        errors.append("yghv_regchan.c: yghv_rc_dispatch definition not found")
        return
    n = _ws(body)
    cases = re.findall(r"case\s+(YGHV_RC_\w+)\s*:", n)
    if cases != ["YGHV_RC_PING", "YGHV_RC_ETW_QUERY", "YGHV_RC_ETW_APPLY",
                 "YGHV_RC_HIDE_PAGE", "YGHV_RC_UNHIDE", "YGHV_RC_APC_RUN"]:
        errors.append("registry: dispatcher case list drifted (no new cmd may be added): %r" % (cases,))
    _check_seq(errors, "registry preamble", n, [
        "rsp->magic = YGHV_REGCHAN_MAGIC;",
        "rsp->reason = YGHV_REGCHAN_OK;",
        "switch (req->op) {",
        "case YGHV_RC_PING:",
        "case YGHV_RC_ETW_QUERY:",
        "case YGHV_RC_ETW_APPLY:",
        "case YGHV_RC_HIDE_PAGE:",
        "case YGHV_RC_UNHIDE:",
        "case YGHV_RC_APC_RUN: {",
        "default:",
        "rsp->reason = YGHV_REGCHAN_BAD_OP;",
        "InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);",
        "return STATUS_INVALID_PARAMETER;",
    ])
    arm = _slice_between(n, "case YGHV_RC_APC_RUN: {", "default:")
    dflt = n[n.find("default:"):]
    if not arm:
        errors.append("registry: YGHV_RC_APC_RUN arm not found")
        return

    _check_seq_unique(errors, "registry APC_RUN arm", arm, [
        "case YGHV_RC_APC_RUN: {",
        "yghv_apc_svc_req_t sreq;",
        "yghv_apc_svc_rsp_t srsp;",
        "int rc;",
        "RtlZeroMemory(&sreq, sizeof(sreq));",
        "sreq.op = YGHV_APC_SVC_OP_RUN_SIMPLE;",
        "sreq.pid32 = (uint32_t)req->arg0;",
        "sreq.rip = req->arg1;",
        "rc = yghv_apc_svc_exec(&sreq, &srsp);",
        "if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {",
        "rsp->reason = YGHV_REGCHAN_CALL_FAILED;",
        "return STATUS_SUCCESS;",
        "}",
        "rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;",
        "rsp->out[1] = srsp.tid_chosen;",
        "rsp->out[2] = srsp.why;",
        "rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;",
        "return STATUS_SUCCESS;",
        "}",
    ])
    sreq = re.findall(r"sreq\.(\w+)\s*=\s*([^;]+);", arm)
    if sreq != [("op", "YGHV_APC_SVC_OP_RUN_SIMPLE"),
                ("pid32", "(uint32_t)req->arg0"), ("rip", "req->arg1")]:
        errors.append("registry APC_RUN: typed request fields drifted: %r" % (sreq,))
    out_writes = [(int(i), _ws(expr)) for i, expr in
                  re.findall(r"rsp->out\[(\d+)\]\s*=\s*([^;]+);", arm)]
    if out_writes != EXPECTED_REG_OUT:
        errors.append("registry APC_RUN: out[] projection drifted: %r" % (out_writes,))
    rsp_reason_writes = [_ws(x) for x in
                         re.findall(r"rsp->reason\s*=\s*([^;]+);", arm)]
    if rsp_reason_writes != [
            "YGHV_REGCHAN_CALL_FAILED",
            "(srsp.reason != 0) ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED"]:
        errors.append("registry APC_RUN: rsp->reason writes drifted: %r" % (rsp_reason_writes,))
    if arm.count("if (") != 1:
        errors.append("registry APC_RUN: unexpected conditional (no high-bit precheck allowed)")
    if arm.count("req->arg0") != 1 or arm.count("req->arg1") != 1:
        errors.append("registry APC_RUN: arg0/arg1 must each be read exactly once")
    if arm.count("yghv_apc_svc_exec(") != 1:
        errors.append("registry APC_RUN: must call yghv_apc_svc_exec exactly once")
    if arm.count("return STATUS_SUCCESS;") != 2:
        errors.append("registry APC_RUN: both exits must return STATUS_SUCCESS")
    guard_pos = arm.find("if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {")
    first_out = arm.find("rsp->out[")
    first_map = arm.find("rsp->reason = (srsp.reason != 0)")
    if guard_pos < 0 or (0 <= first_out < guard_pos) or (0 <= first_map < guard_pos):
        errors.append("registry APC_RUN: BAD_REQ guard must precede every out[] write and the mapping")
    for bad in ("BAD_OP", "g_rc_rejects", "STATUS_INVALID_PARAMETER", "Interlocked",
                "RUN_FULL", "SVC_OP_STATS", "rip_after", "threads_seen", "gui_threads",
                "frozen_skipped", "attempts", "no_gui", "frame_fail", "srsp.ok",
                "arg2", "arg3", "YGHV_APC_OK", "yghv_apc_state_t"):
        if bad in arm:
            errors.append("registry APC_RUN: forbidden token in arm: " + bad)
    if re.search(r"\byghv_apc_run\s*\(", arm) or re.search(r"\byghv_apc_run_simple\s*\(", arm) or \
            re.search(r"\byghv_apc_stats\s*\(", arm):
        errors.append("registry APC_RUN: direct APC engine call reintroduced")
    if re.search(r"SeSinglePrivilegeCheck|SePrivilegeCheck|yghv_control_ioctl_authorized|PsGetCurrentProcessId", arm):
        errors.append("registry APC_RUN: unexpected auth/owner check added in arm")
    _check_seq(errors, "registry default", dflt, [
        "default:",
        "rsp->reason = YGHV_REGCHAN_BAD_OP;",
        "InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);",
        "return STATUS_INVALID_PARAMETER;",
    ])


# ---- unchanged APC engine (yghv_apc.c) -------------------------------------
def _check_engine(errors, sources, masked_apc_c):
    for key, want in EXPECTED_ENGINE_SHA256.items():
        got = hashlib.sha256(sources[key].encode("utf-8")).hexdigest()
        if got != want:
            errors.append("%s: engine source changed (sha256 %s != %s)" %
                          (SOURCE_FILES[key], got, want))

    collect_b = _find_function(masked_apc_c, "yghv_apc_collect")
    if collect_b is None:
        errors.append("yghv_apc.c: yghv_apc_collect not found")
    else:
        _check_seq(errors, "yghv_apc.c collect", _ws(collect_b), [
            "if (NT_SUCCESS(ObReferenceObjectByPointer(t, 0, *PsThreadType, KernelMode))) {",
            "c->gui = (w32 != NULL);",
            "if (c->gui) st->gui_threads++;",
        ])
    frame_b = _find_function(masked_apc_c, "yghv_apc_frame")
    if frame_b is None:
        errors.append("yghv_apc.c: yghv_apc_frame not found")
    else:
        _check_seq(errors, "yghv_apc.c frame", _ws(frame_b), [
            "if (addr < 0xFFFF800000000000ULL) return NULL;",
            "if (!MmIsAddressValid((PVOID)addr)) {",
            "if (f->Rip > YGHV_APC_USER_VA_MAX) {",
        ])

    run_b = _find_function(masked_apc_c, "yghv_apc_run")
    if run_b is None:
        errors.append("yghv_apc.c: yghv_apc_run not found")
    else:
        r = _ws(run_b)
        _check_seq(errors, "yghv_apc.c run", r, [
            "if (state == NULL) return YGHV_APC_BAD_ARG;",
            "RtlZeroMemory(state, sizeof(*state));",
            "InterlockedIncrement64((volatile LONG64 *)&g_apc_attempts);",
            "if (KeAreAllApcsDisabled()) {",
            "reason = YGHV_APC_IRQL;",
            "goto out;",
            "}",
            "if (pid == 0 || pid == 4 || rip == 0 || rip > YGHV_APC_USER_VA_MAX) {",
            "reason = YGHV_APC_BAD_ARG;",
            "goto out;",
            "}",
            "if (yghv_apc_is_self((ULONG)pid)) {",
            "reason = YGHV_APC_GUARD_REFUSED;",
            "goto out;",
            "}",
            "if (!YGHV_OFF_OK(YGHV_OFF_TLIST) || g_yghv_off.thread_list_head == 0 || g_yghv_off.thread_list_entry == 0) {",
            "reason = YGHV_APC_NO_W32_OFFSET;",
            "goto out;",
            "}",
            "st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);",
            "if (!NT_SUCCESS(st)) {",
            "reason = YGHV_APC_PROC_GONE;",
            "goto out;",
            "}",
            "n = yghv_apc_collect(proc, cand, YGHV_APC_MAX_THREADS, state);",
            "n = 0;",
            "reason = YGHV_APC_PROC_GONE;",
            "if (n == 0) {",
            "reason = YGHV_APC_PROC_GONE;",
            "goto deref;",
            "}",
            "if (state->gui_threads == 0) {",
            "reason = YGHV_APC_NO_GUI_THREAD;",
            "InterlockedIncrement64((volatile LONG64 *)&g_apc_no_gui);",
            "goto deref;",
            "}",
            "if (cand[i].frozen) {",
            "state->frozen_skipped++;",
            "continue;",
            "}",
            "if (chosen < 0) {",
            "reason = YGHV_APC_ALL_BUSY;",
            "goto deref;",
            "}",
            "state->tid_chosen = (uint64_t)cand[chosen].tid;",
            "if (PsGetThreadProcess(cand[chosen].thread) != proc) {",
            "InterlockedIncrement64((volatile LONG64 *)&g_apc_frame_fail);",
            "reason = YGHV_APC_FRAME_FAIL;",
            "goto deref;",
            "}",
            "f = yghv_apc_frame(cand[chosen].thread, &why);",
            "if (f == NULL) {",
            "InterlockedIncrement64((volatile LONG64 *)&g_apc_frame_fail);",
            "reason = YGHV_APC_FRAME_FAIL;",
            "goto deref;",
            "}",
            "st = PsSuspendProcess(proc);",
            "if (!NT_SUCCESS(st)) {",
            "reason = YGHV_APC_SUSPEND_FAIL;",
            "goto deref;",
            "}",
            "f->Rip = rip;",
            "state->rip_after = (uint64_t)f->Rip;",
            "state->rip_after = 0;",
            "(void)PsResumeProcess(proc);",
            "if (state->rip_after != rip) {",
            "reason = YGHV_APC_WRITE_FAIL;",
            "goto deref;",
            "}",
            "InterlockedIncrement64((volatile LONG64 *)&g_apc_ok);",
            "reason = YGHV_APC_OK;",
            "for (i = 0; i < n; i++) {",
            "if (cand[i].thread != NULL) ObDereferenceObject(cand[i].thread);",
            "}",
            "ObDereferenceObject(proc);",
            "out: state->reason = (uint64_t)reason;",
            "return reason;",
        ])
        if r.count("&g_apc_attempts)") != 1 or r.count("&g_apc_ok)") != 1 or \
                r.count("&g_apc_no_gui)") != 1 or r.count("&g_apc_frame_fail)") != 2:
            errors.append("yghv_apc.c: counter increment points drifted")

    simple_b = _find_function(masked_apc_c, "yghv_apc_run_simple")
    if simple_b is None:
        errors.append("yghv_apc.c: yghv_apc_run_simple not found")
    else:
        _check_seq(errors, "yghv_apc.c run_simple", _ws(simple_b), [
            "yghv_apc_state_t st;",
            "int rc = yghv_apc_run(pid, rip, &st);",
            "if (tid) *tid = st.tid_chosen;",
            "if (why) *why = (uint64_t)rc;",
            "return rc == YGHV_APC_OK ? 1 : 0;",
        ])
    stats_b = _find_function(masked_apc_c, "yghv_apc_stats")
    if stats_b is None:
        errors.append("yghv_apc.c: yghv_apc_stats not found")
    else:
        _check_seq(errors, "yghv_apc.c stats", _ws(stats_b), [
            "if (attempts) *attempts = g_apc_attempts;",
            "if (ok) *ok = g_apc_ok;",
            "if (no_gui) *no_gui = g_apc_no_gui;",
            "if (frame_fail) *frame_fail = g_apc_frame_fail;",
        ])


# ---- build.bat HV_MODULES --------------------------------------------------
def _check_build_list(errors, build_text):
    m = re.search(r'set\s+"HV_MODULES=([^"\r\n]+)"', build_text)
    if not m:
        errors.append("build.bat: HV_MODULES list not found")
        return
    tokens = m.group(1).split()
    for need in ("features/yghv_apc", "features/yghv_apc_service",
                 "features/yghv_etw", "features/yghv_etw_service",
                 "features/yghv_hide", "features/yghv_hide_service", "features/yghv_regchan"):
        if need not in tokens:
            errors.append("build.bat: HV_MODULES missing " + need)
    n = tokens.count("features/yghv_apc_service")
    if n != 1:
        errors.append("build.bat: HV_MODULES must list features/yghv_apc_service exactly once (found %d)" % n)
    if "features/yghv_apc" in tokens and "features/yghv_apc_service" in tokens:
        if tokens.index("features/yghv_apc") > tokens.index("features/yghv_apc_service"):
            errors.append("build.bat: HV_MODULES order drifted (service must follow engine)")


# ---- other hv/*.c files must not call the APC engine directly --------------
def _check_other_callers(errors, root=None):
    base = Path(root) if root is not None else SOURCE_ROOT
    hv = base / "YuanGuardHV" / "hv"
    if not hv.is_dir():
        return
    allowed = {"features/yghv_apc.c", "features/yghv_apc_service.c"}
    for path in sorted(hv.rglob("*.c")):
        rel = path.relative_to(hv).as_posix()
        if rel in allowed:
            continue
        masked = _mask_c(path.read_bytes().decode("utf-8", errors="replace"))
        if re.search(r"\byghv_apc_(?:run|run_simple|stats)\s*\(", masked):
            errors.append("YuanGuardHV/hv/%s: direct APC engine call outside the service" % rel)


def check_apc_sources(sources, root=None):
    """Return a list of findings for the supplied source texts."""
    errors = []
    masked_service_h = _mask_c(sources["service_h"])
    masked_service_c = _mask_c(sources["service_c"])
    # 2026-12-26 M6 拆分：control_c 已按 CONTROL_C_KEYS 拼接（dispatcher + handler 文件），
    # _check_ioctl_adapter / _check_negative 检索范围覆盖 handler 定义。
    masked_ctrl = _mask_c(sources["control_c"])
    masked_adapter = _mask_c(sources["apc_adapter_c"]) if "apc_adapter_c" in sources else None
    masked_reg = _mask_c(sources["regchan_c"])
    masked_apc_c = _mask_c(sources["apc_c"])
    _check_service_header(errors, masked_service_h)
    _check_wire_and_engine_headers(errors, sources)
    _check_service_impl(errors, masked_service_c)
    _check_ioctl_adapter(errors, masked_ctrl, masked_adapter)
    _check_registry_adapter(errors, masked_reg)
    _check_engine(errors, sources, masked_apc_c)
    _check_build_list(errors, sources["build_bat"])
    _check_other_callers(errors, root)
    return errors


def load_apc_sources(root=None):
    base = Path(root) if root is not None else SOURCE_ROOT
    out = {key: (base / rel).read_bytes().decode("utf-8")
           for key, rel in SOURCE_FILES.items()}
    # 2026-12-26 M6 拆分：control_c 索引按 CONTROL_C_KEYS 拼接检索，
    # 使 handler 定义（control_protect.c / control_mem.c）与 dispatcher 路由
    # （control_device.c）在同一文本内可查。行号证据仍以各文件自身为准。
    out["control_c"] = "\n".join(out[k] for k in CONTROL_C_KEYS)
    return out


# Each mutation is applied to a copy of the REAL source text in memory; the gate
# must catch every one.  If an anchor disappears, that is itself a finding.
SOURCE_MUTATIONS = [
    # ---- service: projection order / request mapping / fail-closed ----------
    ("service FULL tid_chosen/rip_after swapped", "service_c",
     "        rsp->tid_chosen = st.tid_chosen;\n        rsp->rip_after = st.rip_after;\n",
     "        rsp->tid_chosen = st.rip_after;\n        rsp->rip_after = st.tid_chosen;\n"),
    ("service FULL threads_seen/gui_threads swapped", "service_c",
     "        rsp->threads_seen = st.threads_seen;\n        rsp->gui_threads = st.gui_threads;\n",
     "        rsp->threads_seen = st.gui_threads;\n        rsp->gui_threads = st.threads_seen;\n"),
    ("service FULL frozen_skipped dropped", "service_c",
     "        rsp->frozen_skipped = st.frozen_skipped;\n",
     ""),
    ("service FULL reason booleanized", "service_c",
     "        rsp->reason = (int32_t)rc;\n",
     "        rsp->reason = (rc == YGHV_APC_OK) ? 1 : 0;\n"),
    ("service FULL returns simple boolean", "service_c",
     "        return rc;\n    } else if (req->op == YGHV_APC_SVC_OP_RUN_SIMPLE) {",
     "        return rc == YGHV_APC_OK ? 1 : 0;\n    } else if (req->op == YGHV_APC_SVC_OP_RUN_SIMPLE) {"),
    ("service FULL uses pid32 instead of pid", "service_c",
     "        rc = yghv_apc_run(req->pid, req->rip, &st);\n",
     "        rc = yghv_apc_run((uint64_t)req->pid32, req->rip, &st);\n"),
    ("service FULL ignores rip", "service_c",
     "        rc = yghv_apc_run(req->pid, req->rip, &st);\n",
     "        rc = yghv_apc_run(req->pid, req->pid, &st);\n"),
    ("service FULL calls run_simple instead", "service_c",
     "        rc = yghv_apc_run(req->pid, req->rip, &st);\n",
     "        rc = yghv_apc_run_simple((ULONG)req->pid, req->rip, 0, 0);\n"),
    ("service FULL also fills why", "service_c",
     "        rsp->reason = (int32_t)rc;\n        rsp->tid_chosen = st.tid_chosen;\n",
     "        rsp->reason = (int32_t)rc;\n        rsp->why = (uint64_t)rc;\n        rsp->tid_chosen = st.tid_chosen;\n"),
    ("service SIMPLE calls yghv_apc_run", "service_c",
     "        int ok = yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why);\n",
     "        int ok = yghv_apc_run(req->pid, req->rip, 0);\n"),
    ("service SIMPLE uses full pid", "service_c",
     "        int ok = yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why);\n",
     "        int ok = yghv_apc_run_simple((ULONG)req->pid, req->rip, &tid, &why);\n"),
    ("service SIMPLE drops ULONG cast", "service_c",
     "        int ok = yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why);\n",
     "        int ok = yghv_apc_run_simple(req->pid32, req->rip, &tid, &why);\n"),
    ("service SIMPLE reason takes raw why", "service_c",
     "        rsp->reason = (int32_t)ok;\n        rsp->tid_chosen = tid;\n        rsp->why = why;\n",
     "        rsp->reason = (int32_t)why;\n        rsp->tid_chosen = tid;\n        rsp->why = why;\n"),
    ("service SIMPLE why gets boolean ok", "service_c",
     "        rsp->why = why;\n",
     "        rsp->why = (uint64_t)ok;\n"),
    ("service SIMPLE why dropped", "service_c",
     "        rsp->tid_chosen = tid;\n        rsp->why = why;\n",
     "        rsp->tid_chosen = tid;\n"),
    ("service SIMPLE tid gets why", "service_c",
     "        rsp->tid_chosen = tid;\n        rsp->why = why;\n",
     "        rsp->tid_chosen = why;\n        rsp->why = why;\n"),
    ("service SIMPLE returns why", "service_c",
     "        return ok;\n    } else if (req->op == YGHV_APC_SVC_OP_STATS) {",
     "        return (int)why;\n    } else if (req->op == YGHV_APC_SVC_OP_STATS) {"),
    ("service STATS attempts/ok swapped", "service_c",
     "        rsp->attempts = att;\n        rsp->ok = okn;\n",
     "        rsp->attempts = okn;\n        rsp->ok = att;\n"),
    ("service STATS no_gui/frame_fail swapped", "service_c",
     "        rsp->no_gui = nog;\n        rsp->frame_fail = ff;\n",
     "        rsp->no_gui = ff;\n        rsp->frame_fail = nog;\n"),
    ("service STATS reason no longer OK", "service_c",
     "        rsp->reason = YGHV_APC_OK;\n",
     "        rsp->reason = 1;\n"),
    ("service STATS returns 1", "service_c",
     "        return YGHV_APC_OK;\n    }\n    return YGHV_APC_SVC_BAD_REQ;",
     "        return 1;\n    }\n    return YGHV_APC_SVC_BAD_REQ;"),
    ("service STATS calls run", "service_c",
     "        yghv_apc_stats(&att, &okn, &nog, &ff);\n",
     "        yghv_apc_run(0, 0, 0);\n"),
    ("service STATS argument order drifted", "service_c",
     "        yghv_apc_stats(&att, &okn, &nog, &ff);\n",
     "        yghv_apc_stats(&att, &okn, &ff, &nog);\n"),
    ("service unknown op returns success", "service_c",
     "    return YGHV_APC_SVC_BAD_REQ;\n}",
     "    return 0;\n}"),
    ("service rsp zeroing removed", "service_c",
     "    RtlZeroMemory(rsp, sizeof(*rsp));\n",
     "    /* rsp zeroing removed */\n"),
    ("service NULL rsp no longer BAD_REQ", "service_c",
     "    if (rsp == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n",
     "    if (rsp == NULL)\n        return 0;\n"),
    ("service NULL req no longer BAD_REQ", "service_c",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n",
     "    if (req == NULL)\n        return 0;\n"),
    ("service gains static state", "service_c",
     "int yghv_apc_svc_exec(const yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp) {",
     "static int g_apc_svc_cache = 0;\nint yghv_apc_svc_exec(const yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp) {"),
    ("service replaced by switch/case", "service_c",
     "    if (req->op == YGHV_APC_SVC_OP_RUN_FULL) {\n",
     "    switch (req->op) { case YGHV_APC_SVC_OP_RUN_FULL: {\n"),
    ("service allocates", "service_c",
     "        yghv_apc_state_t st;\n        int rc;\n",
     "        yghv_apc_state_t st;\n        int rc;\n        void *p = ExAllocatePool(NonPagedPool, 16);\n"),
    ("service takes a spinlock", "service_c",
     "        yghv_apc_state_t st;\n        int rc;\n",
     "        yghv_apc_state_t st;\n        int rc;\n        KeAcquireSpinLockAtDpcLevel(0);\n"),
    ("service adds an IRQL gate", "service_c",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n    if (KeAreAllApcsDisabled())\n        return YGHV_APC_SVC_BAD_REQ;\n"),
    ("service adds Interlocked counter", "service_c",
     "        rsp->reason = (int32_t)rc;\n",
     "        InterlockedIncrement64((volatile LONG64 *)&g_x);\n        rsp->reason = (int32_t)rc;\n"),
    ("service adds privilege check", "service_c",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n    if (!SeSinglePrivilegeCheck(SeExports->SeDebugPrivilege, UserMode))\n        return YGHV_APC_SVC_BAD_REQ;\n"),
    ("service adds DbgPrint", "service_c",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n    DbgPrint(\"apc\");\n"),
    ("service validates reserved field", "service_c",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n",
     "    if (req == NULL)\n        return YGHV_APC_SVC_BAD_REQ;\n    if (req->reserved != 0)\n        return YGHV_APC_SVC_BAD_REQ;\n"),

    # ---- IOCTL adapter (features/yghv_apc_adapter.c): o slots / info / mapping / gates ----
    ("IOCTL RUN o[1]/o[2] swapped", "apc_adapter_c",
     "        o[1] = srsp.tid_chosen;\n        o[2] = srsp.rip_after;\n",
     "        o[1] = srsp.rip_after;\n        o[2] = srsp.tid_chosen;\n"),
    ("IOCTL RUN o[3]/o[4] swapped", "apc_adapter_c",
     "        o[3] = srsp.threads_seen;\n        o[4] = srsp.gui_threads;\n",
     "        o[3] = srsp.gui_threads;\n        o[4] = srsp.threads_seen;\n"),
    ("IOCTL RUN o[4]/o[5] swapped", "apc_adapter_c",
     "        o[4] = srsp.gui_threads;\n        o[5] = srsp.frozen_skipped;\n",
     "        o[4] = srsp.frozen_skipped;\n        o[5] = srsp.gui_threads;\n"),
    ("IOCTL RUN o[0] booleanized", "apc_adapter_c",
     "        o[0] = (UINT64)(uint32_t)srsp.reason;  /* raw engine reason 0..10, not a boolean */\n",
     "        o[0] = (UINT64)(srsp.reason ? 1 : 0);  /* raw engine reason 0..10, not a boolean */\n"),
    ("IOCTL RUN o[5] dropped", "apc_adapter_c",
     "        o[5] = srsp.frozen_skipped;\n",
     ""),
    ("IOCTL RUN o[6]/o[7] reordered", "apc_adapter_c",
     "        o[6] = 0;\n        o[7] = 0;\n",
     "        o[7] = 0;\n        o[6] = 0;\n"),
    ("IOCTL RUN o[3] exposes gui_threads", "apc_adapter_c",
     "        o[3] = srsp.threads_seen;\n",
     "        o[3] = srsp.gui_threads;\n"),
    ("IOCTL RUN info constant 8 to 7", "apc_adapter_c",
     "        o[7] = 0;\n        info = 8 * sizeof(UINT64);",
     "        o[7] = 0;\n        info = 7 * sizeof(UINT64);"),
    ("IOCTL RUN info constant 8 to 6", "apc_adapter_c",
     "        o[7] = 0;\n        info = 8 * sizeof(UINT64);",
     "        o[7] = 0;\n        info = 6 * sizeof(UINT64);"),
    ("IOCTL STATS info constant 4 to 3", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;\n        info = 4 * sizeof(UINT64);",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;\n        info = 3 * sizeof(UINT64);"),
    ("IOCTL STATS info constant 4 to 8", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;\n        info = 4 * sizeof(UINT64);",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;\n        info = 8 * sizeof(UINT64);"),
    ("IOCTL STATS attempts/ok swapped", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;",
     "        o[0] = srsp.ok; o[1] = srsp.attempts; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;"),
    ("IOCTL STATS ok/no_gui swapped", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;",
     "        o[0] = srsp.attempts; o[1] = srsp.no_gui; o[2] = srsp.ok; o[3] = srsp.frame_fail;"),
    ("IOCTL STATS no_gui/frame_fail swapped", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.frame_fail; o[3] = srsp.no_gui;"),
    ("IOCTL STATS o[0] exposes reason", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;",
     "        o[0] = (UINT64)(uint32_t)srsp.reason; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;"),
    ("IOCTL RUN op mapped to RUN_SIMPLE", "apc_adapter_c",
     "        sreq.op = YGHV_APC_SVC_OP_RUN_FULL;\n",
     "        sreq.op = YGHV_APC_SVC_OP_RUN_SIMPLE;\n"),
    ("IOCTL STATS op mapped to RUN_FULL", "apc_adapter_c",
     "        sreq.op = YGHV_APC_SVC_OP_STATS;\n",
     "        sreq.op = YGHV_APC_SVC_OP_RUN_FULL;\n"),
    ("IOCTL RUN pid written to pid32", "apc_adapter_c",
     "        sreq.pid = (uint64_t)in.a;   /* full wire pid, never truncated */\n",
     "        sreq.pid32 = (uint32_t)in.a;   /* full wire pid, never truncated */\n"),
    ("IOCTL RUN rip taken from in.a", "apc_adapter_c",
     "        sreq.rip = (uint64_t)in.b;   /* full user RIP */\n",
     "        sreq.rip = (uint64_t)in.a;   /* full user RIP */\n"),
    ("IOCTL RUN pid/rip positional swap", "apc_adapter_c",
     "        sreq.pid = (uint64_t)in.a;   /* full wire pid, never truncated */\n        sreq.rip = (uint64_t)in.b;   /* full user RIP */\n",
     "        sreq.pid = (uint64_t)in.b;   /* full wire pid, never truncated */\n        sreq.rip = (uint64_t)in.a;   /* full user RIP */\n"),
    ("IOCTL RUN BAD_REQ status weakened to SUCCESS", "apc_adapter_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_SUCCESS;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;"),
    ("IOCTL RUN drops negative rc check", "apc_adapter_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;",
     "        if (rc == YGHV_APC_SVC_BAD_REQ) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;"),
    ("IOCTL RUN BAD_REQ guard removed", "apc_adapter_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;",
     "        o[0] = (UINT64)(uint32_t)srsp.reason;"),
    ("IOCTL RUN guard moved after projection", "apc_adapter_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;  /* raw engine reason 0..10, not a boolean */\n",
     "        o[0] = (UINT64)(uint32_t)srsp.reason;  /* raw engine reason 0..10, not a boolean */\n        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n"),
    ("IOCTL RUN direct engine call reintroduced", "apc_adapter_c",
     "        rc = yghv_apc_svc_exec(&sreq, &srsp);\n        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;",
     "        rc = yghv_apc_run((uint64_t)in.a, (uint64_t)in.b, 0);\n        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;"),
    ("IOCTL STATS direct engine call reintroduced", "apc_adapter_c",
     "        sreq.op = YGHV_APC_SVC_OP_STATS;\n        rc = yghv_apc_svc_exec(&sreq, &srsp);\n",
     "        sreq.op = YGHV_APC_SVC_OP_STATS;\n        rc = yghv_apc_stats(0, 0, 0, 0);\n"),
    ("IOCTL STATS drops negative rc check", "apc_adapter_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = srsp.attempts;",
     "        if (rc == YGHV_APC_SVC_BAD_REQ) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = srsp.attempts;"),
    ("IOCTL STATS BAD_REQ guard removed", "apc_adapter_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = srsp.attempts;",
     "        o[0] = srsp.attempts;"),
    ("IOCTL default mapped to success", "apc_adapter_c",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;\n        info = 4 * sizeof(UINT64);\n        break;\n    }\n    default:\n        status = STATUS_INVALID_PARAMETER;\n        break;\n    }\n\n    r->info = info;",
     "        o[0] = srsp.attempts; o[1] = srsp.ok; o[2] = srsp.no_gui; o[3] = srsp.frame_fail;\n        info = 4 * sizeof(UINT64);\n        break;\n    }\n    default:\n        status = STATUS_SUCCESS;\n        break;\n    }\n\n    r->info = info;"),
    ("IOCTL in_len gate weakened", "apc_adapter_c",
     "NTSTATUS yghv_ctl_op_apc(yghv_ctl_req_t *r) {\n    void *buf = r->buf;\n    yghv_ioctl_3req_t in;\n    UINT64 *o = (UINT64 *)buf;\n    ULONG info = 0;\n    NTSTATUS status = STATUS_SUCCESS;\n\n    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;\n    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;\n",
     "NTSTATUS yghv_ctl_op_apc(yghv_ctl_req_t *r) {\n    void *buf = r->buf;\n    yghv_ioctl_3req_t in;\n    UINT64 *o = (UINT64 *)buf;\n    ULONG info = 0;\n    NTSTATUS status = STATUS_SUCCESS;\n\n    if (r->in_len < 16) return STATUS_BUFFER_TOO_SMALL;\n    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;\n"),
    ("IOCTL out_len gate weakened", "apc_adapter_c",
     "    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;\n    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;\n\n    RtlCopyMemory(&in, buf, sizeof(in));\n\n    switch (in.op) {\n    case YGHV_APC_OP_RUN: {",
     "    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;\n    if (r->out_len < 4 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;\n\n    RtlCopyMemory(&in, buf, sizeof(in));\n\n    switch (in.op) {\n    case YGHV_APC_OP_RUN: {"),
    ("IOCTL RUN sreq not zeroed", "apc_adapter_c",
     "        int rc;\n        RtlZeroMemory(&sreq, sizeof(sreq));\n        sreq.op = YGHV_APC_SVC_OP_RUN_FULL;",
     "        int rc;\n        sreq.op = YGHV_APC_SVC_OP_RUN_FULL;"),
    ("IOCTL include reverted to engine header", "apc_adapter_c",
     '#include "common/yghv_apc_service.h"',
     '#include "yghv_apc.h"'),

    # ---- registry adapter: out slots / arg mapping / reason mapping --------
    ("registry out[0]/out[2] swapped", "regchan_c",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;  /* simple 1/0, not the raw reason */\n        rsp->out[1] = srsp.tid_chosen;                  /* which thread was chosen */\n        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.why;     /* raw engine reason 0..10 */\n        rsp->out[1] = srsp.tid_chosen;                  /* which thread was chosen */\n        rsp->out[2] = (uint64_t)(uint32_t)srsp.reason;  /* simple 1/0 */\n"),
    ("registry out[0] takes raw why", "regchan_c",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;  /* simple 1/0, not the raw reason */\n",
     "        rsp->out[0] = srsp.why;                         /* simple 1/0, not the raw reason */\n"),
    ("registry out[1] takes why", "regchan_c",
     "        rsp->out[1] = srsp.tid_chosen;                  /* which thread was chosen */\n",
     "        rsp->out[1] = srsp.why;                         /* which thread was chosen */\n"),
    ("registry out[2] takes reason boolean", "regchan_c",
     "        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n",
     "        rsp->out[2] = (uint64_t)(uint32_t)srsp.reason;  /* raw engine reason 0..10 */\n"),
    ("registry out[2] takes tid", "regchan_c",
     "        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n",
     "        rsp->out[2] = srsp.tid_chosen;                  /* raw engine reason 0..10 */\n"),
    ("registry out[3] exposes attempts", "regchan_c",
     "        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n        rsp->reason =",
     "        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n        rsp->out[3] = srsp.attempts;\n        rsp->reason ="),
    ("registry out[4] exposes rip_after", "regchan_c",
     "        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n        rsp->reason =",
     "        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n        rsp->out[4] = srsp.rip_after;\n        rsp->reason ="),
    ("registry mapping inverted", "regchan_c",
     "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK\n                                         : YGHV_REGCHAN_CALL_FAILED;\n",
     "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_CALL_FAILED\n                                         : YGHV_REGCHAN_OK;\n"),
    ("registry mapping condition inverted", "regchan_c",
     "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK\n",
     "        rsp->reason = (srsp.reason == 0) ? YGHV_REGCHAN_OK\n"),
    ("registry mapping reads why instead of simple boolean", "regchan_c",
     "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK\n",
     "        rsp->reason = (srsp.why != 0) ? YGHV_REGCHAN_OK\n"),
    ("registry failure mapped to BAD_OP", "regchan_c",
     "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK\n                                         : YGHV_REGCHAN_CALL_FAILED;\n",
     "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK\n                                         : YGHV_REGCHAN_BAD_OP;\n"),
    ("registry BAD_REQ guard dropped", "regchan_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            /* Internal fault only; unreachable from a well-formed wire request.\n             * Fail closed without touching out[] or g_rc_rejects. */\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n",
     ""),
    ("registry guard drops negative rc check", "regchan_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n",
     "        if (rc == YGHV_APC_SVC_BAD_REQ) {\n"),
    ("registry guard replaces rc<0 with rc==-1", "regchan_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc == -1) {\n"),
    ("registry guard maps to OK", "regchan_c",
     "            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n        rsp->out[0]",
     "            rsp->reason = YGHV_REGCHAN_OK;\n            return STATUS_SUCCESS;\n        }\n        rsp->out[0]"),
    ("registry guard maps to BAD_OP", "regchan_c",
     "            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n        rsp->out[0]",
     "            rsp->reason = YGHV_REGCHAN_BAD_OP;\n            return STATUS_SUCCESS;\n        }\n        rsp->out[0]"),
    ("registry guard returns INVALID_PARAMETER", "regchan_c",
     "            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n        rsp->out[0]",
     "            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_INVALID_PARAMETER;\n        }\n        rsp->out[0]"),
    ("registry guard increments rejects", "regchan_c",
     "             * Fail closed without touching out[] or g_rc_rejects. */\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n",
     "             * Fail closed without touching out[] or g_rc_rejects. */\n            InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n"),
    ("registry guard moved after out projection", "regchan_c",
     "        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            /* Internal fault only; unreachable from a well-formed wire request.\n             * Fail closed without touching out[] or g_rc_rejects. */\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n        rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;  /* simple 1/0, not the raw reason */\n        rsp->out[1] = srsp.tid_chosen;                  /* which thread was chosen */\n        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;  /* simple 1/0, not the raw reason */\n        rsp->out[1] = srsp.tid_chosen;                  /* which thread was chosen */\n        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n"),
    ("registry direct engine call reintroduced", "regchan_c",
     "        rc = yghv_apc_svc_exec(&sreq, &srsp);\n",
     "        rc = yghv_apc_run_simple((ULONG)req->arg0, req->arg1, 0, 0);\n"),
    ("registry include reverted to engine header", "regchan_c",
     '#include "common/yghv_apc_service.h"',
     '#include "common/yghv_apc.h"'),
    ("registry pid uses full-width field", "regchan_c",
     "        sreq.pid32 = (uint32_t)req->arg0;   /* ULONG truncation of arg0, no precheck */\n",
     "        sreq.pid = req->arg0;               /* ULONG truncation of arg0, no precheck */\n"),
    ("registry pid truncation cast removed", "regchan_c",
     "        sreq.pid32 = (uint32_t)req->arg0;   /* ULONG truncation of arg0, no precheck */\n",
     "        sreq.pid32 = req->arg0;             /* ULONG truncation of arg0, no precheck */\n"),
    ("registry high-bit precheck added", "regchan_c",
     "        sreq.op = YGHV_APC_SVC_OP_RUN_SIMPLE;\n        sreq.pid32 = (uint32_t)req->arg0;   /* ULONG truncation of arg0, no precheck */\n",
     "        if ((req->arg0 >> 32) != 0) {\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;\n            return STATUS_SUCCESS;\n        }\n        sreq.op = YGHV_APC_SVC_OP_RUN_SIMPLE;\n        sreq.pid32 = (uint32_t)req->arg0;   /* ULONG truncation of arg0, no precheck */\n"),
    ("registry pid/rip positional copy", "regchan_c",
     "        sreq.pid32 = (uint32_t)req->arg0;   /* ULONG truncation of arg0, no precheck */\n        sreq.rip = req->arg1;               /* full 64-bit RIP */\n",
     "        sreq.pid32 = (uint32_t)req->arg1;   /* ULONG truncation of arg0, no precheck */\n        sreq.rip = req->arg0;               /* full 64-bit RIP */\n"),
    ("registry rip uses arg2", "regchan_c",
     "        sreq.rip = req->arg1;               /* full 64-bit RIP */\n",
     "        sreq.rip = req->arg2;               /* full 64-bit RIP */\n"),
    ("registry reads arg3 into reserved1", "regchan_c",
     "        sreq.rip = req->arg1;               /* full 64-bit RIP */\n",
     "        sreq.rip = req->arg1;               /* full 64-bit RIP */\n        sreq.reserved1 = (uint32_t)req->arg3;\n"),
    ("registry arm sreq not zeroed", "regchan_c",
     "        int rc;\n        RtlZeroMemory(&sreq, sizeof(sreq));\n        sreq.op = YGHV_APC_SVC_OP_RUN_SIMPLE;",
     "        int rc;\n        sreq.op = YGHV_APC_SVC_OP_RUN_SIMPLE;"),
    ("registry arm returns INVALID_PARAMETER", "regchan_c",
     "        return STATUS_SUCCESS;\n    }\n\n    default:",
     "        return STATUS_INVALID_PARAMETER;\n    }\n\n    default:"),
    ("registry adds a new APC_STATS case", "regchan_c",
     "    case YGHV_RC_APC_RUN: {\n",
     "    case YGHV_RC_APC_STATS: {\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_APC_RUN: {\n"),
    ("registry default mapped to CALL_FAILED", "regchan_c",
     "    default:\n        rsp->reason = YGHV_REGCHAN_BAD_OP;",
     "    default:\n        rsp->reason = YGHV_REGCHAN_CALL_FAILED;"),
    ("registry default returns SUCCESS", "regchan_c",
     "        InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);\n        return STATUS_INVALID_PARAMETER;",
     "        InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);\n        return STATUS_SUCCESS;"),

    # ---- engine must stay unmodified: anchors + hash -----------------------
    ("yghv_apc.h FRAME_FAIL value drifted", "apc_h",
     "    YGHV_APC_FRAME_FAIL     = 6,",
     "    YGHV_APC_FRAME_FAIL     = 16,"),
    ("yghv_apc.h state tid_chosen/rip_after reordered", "apc_h",
     "    uint64_t tid_chosen;       /* the thread the work was aimed at */\n    uint64_t rip_after;        /* the Rip read BACK out of the frame */\n",
     "    uint64_t rip_after;        /* the Rip read BACK out of the frame */\n    uint64_t tid_chosen;       /* the thread the work was aimed at */\n"),
    ("yghv_apc.h run prototype drifted", "apc_h",
     "int yghv_apc_run(uint64_t pid, uint64_t rip, yghv_apc_state_t *state);",
     "int yghv_apc_run(uint32_t pid, uint64_t rip, yghv_apc_state_t *state);"),
    ("yghv_apc.c IRQL gate removed", "apc_c",
     "    if (KeAreAllApcsDisabled()) {\n        reason = YGHV_APC_IRQL;\n        goto out;\n    }",
     "    if (0) {\n        reason = YGHV_APC_IRQL;\n        goto out;\n    }"),
    ("yghv_apc.c pid 0/4 check removed", "apc_c",
     "    if (pid == 0 || pid == 4 || rip == 0 || rip > YGHV_APC_USER_VA_MAX) {",
     "    if (rip == 0 || rip > YGHV_APC_USER_VA_MAX) {"),
    ("yghv_apc.c self check removed", "apc_c",
     "    if (yghv_apc_is_self((ULONG)pid)) {",
     "    if (0) {"),
    ("yghv_apc.c deref loop removed", "apc_c",
     "    for (i = 0; i < n; i++) {\n        if (cand[i].thread != NULL)\n            ObDereferenceObject(cand[i].thread);\n    }\n    ObDereferenceObject(proc);",
     "    ObDereferenceObject(proc);"),
    ("yghv_apc.c thread reference dropped", "apc_c",
     "            if (NT_SUCCESS(ObReferenceObjectByPointer(t, 0, *PsThreadType,\n                                                    KernelMode))) {",
     "            if (1) {"),
    ("yghv_apc.c suspend removed", "apc_c",
     "        st = PsSuspendProcess(proc);\n        if (!NT_SUCCESS(st)) {\n            reason = YGHV_APC_SUSPEND_FAIL;\n            goto deref;\n        }",
     "        st = STATUS_SUCCESS;\n        if (!NT_SUCCESS(st)) {\n            reason = YGHV_APC_SUSPEND_FAIL;\n            goto deref;\n        }"),
    ("yghv_apc.c readback comparison removed", "apc_c",
     "        if (state->rip_after != rip) {\n            reason = YGHV_APC_WRITE_FAIL;\n            goto deref;\n        }",
     "        if (0) {\n            reason = YGHV_APC_WRITE_FAIL;\n            goto deref;\n        }"),
    ("yghv_apc.c resume removed", "apc_c",
     "        (void)PsResumeProcess(proc);\n",
     ""),
    ("yghv_apc.c attempts increment removed", "apc_c",
     "    InterlockedIncrement64((volatile LONG64 *)&g_apc_attempts);\n",
     ""),
    ("yghv_apc.c ok increment removed", "apc_c",
     "    InterlockedIncrement64((volatile LONG64 *)&g_apc_ok);\n",
     ""),
    ("yghv_apc.c no_gui increment removed", "apc_c",
     "        InterlockedIncrement64((volatile LONG64 *)&g_apc_no_gui);\n",
     ""),
    ("yghv_apc.c frame_fail owner increment removed", "apc_c",
     "        if (PsGetThreadProcess(cand[chosen].thread) != proc) {\n            InterlockedIncrement64((volatile LONG64 *)&g_apc_frame_fail);\n            reason = YGHV_APC_FRAME_FAIL;\n            goto deref;\n        }",
     "        if (PsGetThreadProcess(cand[chosen].thread) != proc) {\n            reason = YGHV_APC_FRAME_FAIL;\n            goto deref;\n        }"),
    ("yghv_apc.c frame write target changed", "apc_c",
     "            f->Rip = rip;\n",
     "            f->Rip = 0;\n"),

    # ---- wire/header/build drift --------------------------------------------
    ("control_ioctl.h APC_OP_RUN value drifted", "ioctl_h",
     "#define YGHV_APC_OP_RUN     0",
     "#define YGHV_APC_OP_RUN     2"),
    ("control_ioctl.h APC_OP_STATS value drifted", "ioctl_h",
     "#define YGHV_APC_OP_STATS   1",
     "#define YGHV_APC_OP_STATS   3"),
    ("control_ioctl.h IOCTL code drifted", "ioctl_h",
     "YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83E, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)",
     "YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83F, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)"),
    ("control_ioctl.h 3req a/b reordered", "ioctl_h",
     "typedef struct _YGHV_IOCTL_3REQ {\r\n    ULONG     op;\r\n    ULONG     _pad;\r\n    ULONG_PTR a;\r\n    ULONG_PTR b;\r\n}",
     "typedef struct _YGHV_IOCTL_3REQ {\r\n    ULONG     op;\r\n    ULONG     _pad;\r\n    ULONG_PTR b;\r\n    ULONG_PTR a;\r\n}"),
    ("yghv_regchan.h APC_RUN cmd value drifted", "regchan_h",
     "    YGHV_RC_APC_RUN    = 5   /* arg0 = pid, arg1 = RIP to run; see yghv_apc.h */",
     "    YGHV_RC_APC_RUN    = 6   /* arg0 = pid, arg1 = RIP to run; see yghv_apc.h */"),
    ("yghv_regchan.h CALL_FAILED value drifted", "regchan_h",
     "    YGHV_REGCHAN_CALL_FAILED = 6,",
     "    YGHV_REGCHAN_CALL_FAILED = 7,"),
    ("yghv_regchan.h magic drifted", "regchan_h",
     "#define YGHV_REGCHAN_MAGIC    0x59474331u",
     "#define YGHV_REGCHAN_MAGIC    0x59474332u"),
    ("service.h SVC_OP_STATS value drifted", "service_h",
     "    YGHV_APC_SVC_OP_STATS      = 2  /* yghv_apc_stats: attempts, ok, no_gui, frame_fail */",
     "    YGHV_APC_SVC_OP_STATS      = 3  /* yghv_apc_stats: attempts, ok, no_gui, frame_fail */"),
    ("service.h REQ pid/rip reordered", "service_h",
     "    uint64_t pid;       /* RUN_FULL only: the full 64-bit pid */\n    uint64_t rip;       /* RUN_FULL / RUN_SIMPLE: the full 64-bit user RIP */\n",
     "    uint64_t rip;       /* RUN_FULL / RUN_SIMPLE: the full 64-bit user RIP */\n    uint64_t pid;       /* RUN_FULL only: the full 64-bit pid */\n"),
    ("service.h RSP rip_after/threads_seen reordered", "service_h",
     "    uint64_t rip_after;      /* RUN_FULL only */\n    uint64_t threads_seen;   /* RUN_FULL only */\n",
     "    uint64_t threads_seen;   /* RUN_FULL only */\n    uint64_t rip_after;      /* RUN_FULL only */\n"),
    ("service.h RSP reason type widened", "service_h",
     "    int32_t  reason;         /* valid result: FULL=raw engine reason; SIMPLE=1/0; STATS=YGHV_APC_OK */",
     "    uint32_t reason;         /* valid result: FULL=raw engine reason; SIMPLE=1/0; STATS=YGHV_APC_OK */"),
    ("service.h BAD_REQ no longer -1", "service_h",
     "#define YGHV_APC_SVC_BAD_REQ ((int)-1)",
     "#define YGHV_APC_SVC_BAD_REQ ((int)0)"),
    ("service.h includes the engine header", "service_h",
     "#include <stdint.h>\n",
     "#include <stdint.h>\n#include \"common/yghv_apc.h\"\n"),
    ("service.h prototype lost const", "service_h",
     "int yghv_apc_svc_exec(const yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp);",
     "int yghv_apc_svc_exec(yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp);"),
    ("build.bat HV_MODULES drops apc service", "build_bat",
     "features/yghv_apc features/yghv_apc_service features/yghv_xpage",
     "features/yghv_apc features/yghv_xpage"),
    ("build.bat HV_MODULES duplicates apc service", "build_bat",
     "features/yghv_apc features/yghv_apc_service features/yghv_xpage",
     "features/yghv_apc features/yghv_apc_service features/yghv_apc_service features/yghv_xpage"),
    ("build.bat HV_MODULES puts service before engine", "build_bat",
     "features/yghv_apc features/yghv_apc_service features/yghv_xpage",
     "features/yghv_apc_service features/yghv_apc features/yghv_xpage"),
]


def check_source_mutations(sources, root=None):
    errors = []
    for name, key, old, new in SOURCE_MUTATIONS:
        if old not in sources[key]:
            errors.append("negative self-test anchor missing (%s) in %s" %
                          (name, key))
            continue
        mutated = dict(sources)
        mutated[key] = sources[key].replace(old, new, 1)
        if not check_apc_sources(mutated, root):
            errors.append("negative self-test NOT caught: " + name)
    return errors


def run_source_gate(root=None):
    try:
        sources = load_apc_sources(root)
    except Exception as exc:  # missing/unreadable source must fail closed
        return ["cannot read real C sources: %r" % (exc,)]
    errors = check_apc_sources(sources, root)
    errors.extend(check_source_mutations(sources, root))
    return errors


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if "--check-source" in args:
        errors = run_source_gate()
        if errors:
            for e in errors:
                print("[FAIL] " + e)
            print("[FAIL] APC typed service source gate: %d finding(s)" % len(errors))
            return 1
        print("[PASS] APC typed service source gate: real C service/adapters "
              "projection, info, reason, mapping, fail-closed, engine unchanged "
              "and %d mutations all hold" % len(SOURCE_MUTATIONS))
        return 0
    unittest.main(argv=[sys.argv[0]] + args)
    return 0


class SourceGateTests(unittest.TestCase):
    def test_real_c_sources_pass_gate(self):
        sources = load_apc_sources()
        self.assertEqual([], check_apc_sources(sources))

    def test_negative_selftests_catch_c_source_mutations(self):
        sources = load_apc_sources()
        self.assertEqual([], check_source_mutations(sources))

    def test_real_c_drift_mutations_produce_findings(self):
        # Required negative controls on in-memory copies of the real C: swap an o
        # slot, swap a registry out slot, drift info, invert the mapping, call the
        # engine directly, copy an argument positionally.
        sources = load_apc_sources()
        controls = [
            ("apc_adapter_c",
             "        o[3] = srsp.threads_seen;\n        o[4] = srsp.gui_threads;\n",
             "        o[3] = srsp.gui_threads;\n        o[4] = srsp.threads_seen;\n"),
            ("regchan_c",
             "        rsp->out[1] = srsp.tid_chosen;                  /* which thread was chosen */\n        rsp->out[2] = srsp.why;                         /* raw engine reason 0..10 */\n",
             "        rsp->out[1] = srsp.why;                         /* which thread was chosen */\n        rsp->out[2] = srsp.tid_chosen;                  /* raw engine reason 0..10 */\n"),
            ("apc_adapter_c",
             "        o[7] = 0;\n        info = 8 * sizeof(UINT64);",
             "        o[7] = 0;\n        info = 7 * sizeof(UINT64);"),
            ("regchan_c",
             "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK\n                                         : YGHV_REGCHAN_CALL_FAILED;\n",
             "        rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_CALL_FAILED\n                                         : YGHV_REGCHAN_OK;\n"),
            ("apc_adapter_c",
             "        rc = yghv_apc_svc_exec(&sreq, &srsp);\n        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;",
             "        rc = yghv_apc_run((uint64_t)in.a, (uint64_t)in.b, 0);\n        if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;   /* fail closed: no o[], info stays 0 */\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.reason;"),
            ("regchan_c",
             "        sreq.pid32 = (uint32_t)req->arg0;   /* ULONG truncation of arg0, no precheck */\n        sreq.rip = req->arg1;               /* full 64-bit RIP */\n",
             "        sreq.pid32 = (uint32_t)req->arg1;   /* ULONG truncation of arg0, no precheck */\n        sreq.rip = req->arg0;               /* full 64-bit RIP */\n"),
        ]
        for key, old, new in controls:
            mutated = dict(sources)
            self.assertIn(old, sources[key])
            mutated[key] = sources[key].replace(old, new, 1)
            self.assertNotEqual([], check_apc_sources(mutated))


if __name__ == "__main__":
    sys.exit(main())
