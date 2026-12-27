#!/usr/bin/env python3
"""Offline parity/unittest suite for the ETW typed shared service (ARCH-04 M5)."""
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import etw_service_model as M  # noqa: E402


def make_engine(flags=0x2075, init_ok=True, irql=False, alloc_ok=None, *,
                query_status=0, update_status=0, accept_update=True,
                zero_query_on=None, after_flags=None):
    """Build an Engine plus a mutable fake kernel session.

    query_status/update_status may be an int or callable(n) -> NTSTATUS.
    zero_query_on is a set of query call numbers that emulate a NO_SESSION
    answer (all three fields written as zero).
    """
    session = {
        "flags": flags,
        "query_status": query_status,
        "update_status": update_status,
        "accept_update": accept_update,
        "zero_query_on": set() if zero_query_on is None else zero_query_on,
        "after_flags": after_flags,
        "query_no": 0,
        "update_no": 0,
        "calls": [],
    }

    def status_of(spec, n):
        return spec(n) if callable(spec) else spec

    def control(cmd, props):
        session["calls"].append(cmd)
        if cmd == 3:
            session["query_no"] += 1
            st = M.u32(status_of(session["query_status"], session["query_no"]))
            if not M.nt_success(st):
                return st
            if (session["zero_query_on"] == "all" or
                    session["query_no"] in session["zero_query_on"]):
                props.enable_flags = 0
                props.buffer_size = 0
                props.number_of_buffers = 0
            else:
                props.enable_flags = session["flags"]
                props.buffer_size = 1
                props.number_of_buffers = 0
            return st
        if cmd == 4:
            session["update_no"] += 1
            st = M.u32(status_of(session["update_status"], session["update_no"]))
            if not M.nt_success(st):
                return st
            if session["after_flags"] is not None:
                session["flags"] = session["after_flags"]
            elif session["accept_update"]:
                session["flags"] = props.enable_flags
            return st
        raise AssertionError("unexpected trace-control command %r" % (cmd,))

    engine = M.Engine(control=control, init_ok=init_ok, irql=irql,
                      alloc_ok=alloc_ok)
    return engine, session


class ServiceContractTests(unittest.TestCase):
    def test_bad_request_is_internal_and_zeroes_response(self):
        engine, _ = make_engine()
        self.assertEqual(-1, M.SVC_BAD_REQ)
        self.assertNotIn(M.SVC_BAD_REQ, range(0, 9))
        rsp = M.SvcRsp(reason=7, reserved=9, flags=1, last_status=2,
                       flags_before=3, flags_after=4, changed=5, queries=6,
                       updates=7, restores=8, entry_va=9, last_reason=10)
        self.assertEqual(M.SVC_BAD_REQ, M.service_exec(engine, None, rsp))
        self.assertEqual(M.SvcRsp(), rsp)
        self.assertEqual({}, {k: v for k, v in engine.snapshot().items()
                              if v not in (0, False, [])})

        rsp = M.SvcRsp(reason=5, flags=0x99)
        self.assertEqual(M.SVC_BAD_REQ,
                         M.service_exec(engine, M.SvcReq(99), rsp))
        self.assertEqual(M.SvcRsp(), rsp)
        self.assertEqual(0, engine.queries)
        self.assertEqual(0, engine.alloc_attempts)

        # NULL rsp is rejected without touching anywhere to write.
        self.assertEqual(M.SVC_BAD_REQ,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY), None))
        self.assertEqual(0, engine.queries)

    def test_query_success_fills_only_query_fields(self):
        engine, _ = make_engine()
        rsp = M.SvcRsp(reason=3, reserved=9, flags=1, last_status=2,
                       flags_before=3, flags_after=4, changed=5, queries=6,
                       updates=7, restores=8, entry_va=9, last_reason=10)
        rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY, -123), rsp)
        self.assertEqual(M.ETW_OK, rc)
        self.assertEqual(M.SvcRsp(reason=0, flags=0x2075, last_status=0), rsp)
        self.assertEqual(1, engine.queries)
        self.assertEqual(0, engine.updates)
        self.assertEqual(0, engine.restores)
        self.assertEqual(0, engine.last_status)

    def test_query_failure_matrix(self):
        # Trace-control call reports a failure NTSTATUS.
        engine, _ = make_engine(query_status=0xC000000D)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_QUERY_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY), rsp))
        self.assertEqual(M.SvcRsp(reason=4, flags=0,
                                  last_status=0xC000000D), rsp)
        self.assertEqual(1, engine.queries)

        # Pool allocation failure: no control call, no counter/status change.
        engine, _ = make_engine(alloc_ok=lambda n: False)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_QUERY_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY), rsp))
        self.assertEqual(M.SvcRsp(reason=4, flags=0, last_status=0), rsp)
        self.assertEqual(0, engine.queries)
        self.assertEqual(1, engine.alloc_attempts)
        self.assertEqual([], engine.control_calls)

        # Control success but zero session shape.
        engine, _ = make_engine(flags=0, zero_query_on={1})
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_NO_SESSION,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY), rsp))
        self.assertEqual(M.SvcRsp(reason=3, flags=0, last_status=0), rsp)
        self.assertEqual(1, engine.queries)

        # IRQL and unresolved entry point leave counters/status untouched.
        engine, _ = make_engine(irql=True)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_IRQL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY), rsp))
        self.assertEqual(M.SvcRsp(reason=1, flags=0, last_status=0), rsp)
        self.assertEqual(0, engine.queries)
        self.assertEqual(0, engine.alloc_attempts)
        self.assertEqual(0, engine.init_attempts)

        engine, _ = make_engine(init_ok=False)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_NO_ENTRY,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_QUERY), rsp))
        self.assertEqual(M.SvcRsp(reason=2, flags=0, last_status=0), rsp)
        self.assertEqual(0, engine.queries)
        self.assertEqual(1, engine.init_attempts)

    def test_apply_success_layout_and_baseline_lifecycle(self):
        engine, _ = make_engine()
        rsp = M.SvcRsp(reserved=77, flags=88, last_status=99, last_reason=55)
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=0, flags_before=0x2075,
                                  flags_after=0x2065, changed=0x10,
                                  queries=2, updates=1, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(0x2075, engine.baseline)
        self.assertTrue(engine.have_baseline)
        self.assertEqual(0x10, engine.changed_total)
        self.assertEqual(0, engine.restores)
        self.assertEqual(0, engine.last_reason)

        rsp = M.SvcRsp(flags=1, last_status=2, last_reason=3)
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 1), rsp))
        self.assertEqual(M.SvcRsp(reason=0, flags_before=0x2065,
                                  flags_after=0x2075, changed=0x10,
                                  queries=4, updates=2, restores=1,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(0x2075, engine.baseline)
        self.assertEqual(1, engine.restores)
        self.assertEqual(0x20, engine.changed_total)

        # Repeating restore keeps the baseline and increments restores again.
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 1), rsp))
        self.assertEqual(2, engine.restores)
        self.assertEqual(0, rsp.reason)

    def test_apply_failure_matrix(self):
        # IRQL pre-empts everything; state flags stay zero.
        engine, _ = make_engine(irql=True)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_IRQL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(1, rsp.reason)
        self.assertEqual(1, engine.last_reason)

        engine, _ = make_engine(init_ok=False)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_NO_ENTRY,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=2, queries=0, updates=0, restores=0,
                                  entry_va=0), rsp)
        self.assertEqual(2, engine.last_reason)

        # Restore without baseline: baseline query still ran and was counted.
        engine, _ = make_engine()
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_NO_BASELINE,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 1), rsp))
        self.assertEqual(M.SvcRsp(reason=7, queries=1, updates=0, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(7, engine.last_reason)
        self.assertFalse(engine.have_baseline)

        # Update call refused. Baseline was already saved before the write.
        engine, _ = make_engine(update_status=0xC000000D)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_UPDATE_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=5, queries=1, updates=1, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(0x2075, engine.baseline)
        self.assertTrue(engine.have_baseline)
        self.assertEqual(0, engine.changed_total)
        self.assertEqual(0xC000000D, engine.last_status)

        # Update allocation failure: second allocation fails, update not counted.
        engine, _ = make_engine(alloc_ok=lambda n: n != 2)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_UPDATE_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=5, queries=1, updates=0, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(2, engine.alloc_attempts)
        self.assertEqual(0, engine.last_status)

        # Second query control failure: reason is the query failure, not verify.
        engine, _ = make_engine(query_status=lambda n: 0 if n == 1 else 0xC000000D)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_QUERY_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=4, queries=2, updates=1, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(0xC000000D, engine.last_status)
        self.assertEqual(0, engine.changed_total)

        # Second query returns NO_SESSION.
        engine, _ = make_engine(zero_query_on={2})
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_NO_SESSION,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=3, queries=2, updates=1, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)

        # Clear verify failure: flags were still written to rsp.
        engine, _ = make_engine(accept_update=False)
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_VERIFY_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(M.SvcRsp(reason=6, flags_before=0x2075,
                                  flags_after=0x2075, changed=0,
                                  queries=2, updates=1, restores=0,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(0x2075, engine.baseline)
        self.assertEqual(0, engine.changed_total)

        # Restore verify failure: restores is counted before the check.
        engine, session = make_engine()
        self.assertEqual(M.ETW_OK, engine.apply(0, M.EtwState()))
        self.assertEqual(0x2065, session["flags"])
        session["accept_update"] = False
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_VERIFY_FAIL,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 1), rsp))
        self.assertEqual(M.SvcRsp(reason=6, flags_before=0x2065,
                                  flags_after=0x2065, changed=0,
                                  queries=4, updates=2, restores=1,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(1, engine.restores)
        self.assertEqual(0x10, engine.changed_total)

    def test_verify_checks_only_systemcall_bit(self):
        engine, session = make_engine(flags=0x2075)
        self.assertEqual(M.ETW_OK, engine.apply(0, M.EtwState()))
        # Restore puts back a value whose 0x10 bit matches the baseline but
        # whose other bits differ; verify accepts it and changed is the xor.
        session["after_flags"] = 0x2055
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 1), rsp))
        self.assertEqual(M.SvcRsp(reason=0, flags_before=0x2065,
                                  flags_after=0x2055, changed=0x30,
                                  queries=4, updates=2, restores=1,
                                  entry_va=M.ETW_ENTRY_VA), rsp)
        self.assertEqual(0x40, engine.changed_total)

        # Clear only rejects a set SYSTEMCALL bit; other differences are fine.
        engine2, session2 = make_engine(flags=0x2075)
        session2["after_flags"] = 0x2061  # 0x10 cleared, 0x04 added
        self.assertEqual(M.ETW_OK, engine2.apply(0, M.EtwState()))
        self.assertEqual(0x2075 ^ 0x2061, engine2.changed_total)

    def test_mode_is_passed_through_unvalidated(self):
        for mode in (1, 2, -1, 0x7FFFFFFF, -0x80000000):
            engine, _ = make_engine()
            self.assertEqual(M.ETW_OK, engine.apply(0, M.EtwState()))
            before = engine.restores
            rsp = M.SvcRsp()
            rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, mode), rsp)
            self.assertEqual(M.ETW_OK, rc)
            self.assertEqual(before + 1, engine.restores,
                             "mode %r must take the restore path" % (mode,))
            self.assertEqual(0, rsp.reason)

        engine, _ = make_engine()
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_APPLY, 0), rsp))
        self.assertEqual(0, engine.restores)

        # Direct engine NULL state still returns BAD_ARG without side effects.
        engine, _ = make_engine()
        self.assertEqual(M.ETW_BAD_ARG, engine.apply(0, None))
        self.assertEqual(0, engine.last_reason)
        self.assertEqual(0, engine.queries)

    def test_stats_layout_and_read_only(self):
        engine, _ = make_engine()
        rsp = M.SvcRsp(reserved=1, flags=2, last_status=3, flags_before=4,
                       flags_after=5, changed=6, entry_va=7)
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS), rsp))
        self.assertEqual(M.SvcRsp(reason=0, queries=0, updates=0, restores=0,
                                  last_reason=0), rsp)

        engine, _ = make_engine()
        self.assertEqual(M.ETW_OK, engine.apply(0, M.EtwState()))
        self.assertEqual(M.ETW_OK, engine.apply(1, M.EtwState()))
        snap = engine.snapshot()
        rsp = M.SvcRsp()
        self.assertEqual(M.ETW_OK,
                         M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS, 99), rsp))
        self.assertEqual(M.SvcRsp(reason=0, updates=2, queries=4, restores=1,
                                  last_reason=0), rsp)
        self.assertEqual(snap, engine.snapshot())


class IoctlParityTests(unittest.TestCase):
    def assert_pair(self, old_obs, new_obs, old_eng, new_eng):
        self.assertEqual(old_obs, new_obs)
        self.assertEqual(old_eng.snapshot(), new_eng.snapshot())

    def test_query_success(self):
        old_eng, _ = make_engine()
        new_eng, _ = make_engine()
        old = M.old_ioctl_etw(old_eng, 24, 64, M.IOCTL_ETW_OP_QUERY)
        new = M.new_ioctl_etw(new_eng, 24, 64, M.IOCTL_ETW_OP_QUERY)
        self.assert_pair(old, new, old_eng, new_eng)
        self.assertEqual(M.STATUS_SUCCESS, new.status)
        self.assertEqual(24, new.info)
        base = M.blank_ioctl_out()
        self.assertEqual([0x2075, 0, 0] + base[3:], new.out)

    def test_query_failure_matrix_and_last_status_retention(self):

        def ctrl_fail():
            eng, _ = make_engine(query_status=0xC000000D)
            return eng

        def no_session():
            eng, _ = make_engine(flags=0, zero_query_on={1})
            return eng

        def irql():
            eng, _ = make_engine(irql=True)
            return eng

        def no_entry():
            eng, _ = make_engine(init_ok=False)
            return eng

        for name, build in (("ctrl_fail", ctrl_fail),
                            ("no_session", no_session),
                            ("irql", irql), ("no_entry", no_entry)):
            with self.subTest(case=name):
                oe, ne = build(), build()
                oo = M.old_ioctl_etw(oe, 24, 64, 0)
                no = M.new_ioctl_etw(ne, 24, 64, 0)
                self.assert_pair(oo, no, oe, ne)
                ro = M.old_registry_cmd(oe, M.RC_ETW_QUERY)
                rn = M.new_registry_cmd(ne, M.RC_ETW_QUERY)
                self.assert_pair(ro, rn, oe, ne)

        # Alloc failure on the second call retains the previous shared status.
        old_eng, old_sess = make_engine(alloc_ok=lambda n: n != 2)
        new_eng, new_sess = make_engine(alloc_ok=lambda n: n != 2)
        # Make the first (successful) control answer distinctive (NT_SUCCESS
        # with a non-zero informational status) so retention is visible.
        old_sess["query_status"] = lambda n: 0x5A if n == 1 else 0
        new_sess["query_status"] = lambda n: 0x5A if n == 1 else 0
        o1 = M.old_ioctl_etw(old_eng, 24, 64, 0)
        n1 = M.new_ioctl_etw(new_eng, 24, 64, 0)
        self.assert_pair(o1, n1, old_eng, new_eng)
        self.assertEqual(0x5A, n1.out[2])
        o2 = M.old_ioctl_etw(old_eng, 24, 64, 0)
        n2 = M.new_ioctl_etw(new_eng, 24, 64, 0)
        self.assert_pair(o2, n2, old_eng, new_eng)
        self.assertEqual(4, n2.out[1])
        self.assertEqual(0, n2.out[0])
        self.assertEqual(0x5A, n2.out[2])
        self.assertEqual(1, new_eng.queries)

    def test_clear_restore_stats_sequence_parity(self):
        old_eng, _ = make_engine()
        new_eng, _ = make_engine()
        for op in (M.IOCTL_ETW_OP_CLEAR, M.IOCTL_ETW_OP_STATS,
                   M.IOCTL_ETW_OP_RESTORE, M.IOCTL_ETW_OP_RESTORE,
                   M.IOCTL_ETW_OP_CLEAR, M.IOCTL_ETW_OP_STATS):
            oo = M.old_ioctl_etw(old_eng, 24, 64, op)
            no = M.new_ioctl_etw(new_eng, 24, 64, op)
            self.assert_pair(oo, no, old_eng, new_eng)
            if op == M.IOCTL_ETW_OP_STATS:
                self.assertEqual(32, no.info)
            elif op == M.IOCTL_ETW_OP_CLEAR:
                self.assertEqual(64, no.info)
            elif op == M.IOCTL_ETW_OP_RESTORE:
                self.assertEqual(64, no.info)
        # Four applies: clear + restore + restore + clear = 4 writes and 8 queries.
        self.assertEqual(2, new_eng.restores)
        self.assertEqual(8, new_eng.queries)
        self.assertEqual(4, new_eng.updates)
        self.assertEqual(0x2075, new_eng.baseline)

    def test_apply_failure_scenarios_parity(self):
        builders = {
            "no_baseline_restore": lambda: make_engine(),
            "update_fail": lambda: make_engine(update_status=0xC000000D),
            "update_alloc_fail": lambda: make_engine(alloc_ok=lambda n: n != 2),
            "second_query_fail": lambda: make_engine(query_status=lambda n: 0 if n == 1 else 0xC000000D),
            "second_query_no_session": lambda: make_engine(zero_query_on={2}),
            "verify_fail_clear": lambda: make_engine(accept_update=False),
        }
        op = {"no_baseline_restore": M.IOCTL_ETW_OP_RESTORE}
        for name, build in builders.items():
            with self.subTest(case=name):
                opv = op.get(name, M.IOCTL_ETW_OP_CLEAR)
                oe, _ = build()
                ne, _ = build()
                oo = M.old_ioctl_etw(oe, 24, 64, opv)
                no = M.new_ioctl_etw(ne, 24, 64, opv)
                self.assert_pair(oo, no, oe, ne)
                self.assertEqual(64, no.info)
                self.assertEqual(M.STATUS_SUCCESS, no.status)
                # Registry APPLY on the same scenario compares all six qwords.
                ro = M.old_registry_cmd(oe, M.RC_ETW_APPLY, 0 if opv == 1 else 1)
                rn = M.new_registry_cmd(ne, M.RC_ETW_APPLY, 0 if opv == 1 else 1)
                self.assert_pair(ro, rn, oe, ne)


    def test_restore_verify_fail_parity(self):
        oe, osess = make_engine()
        ne, nsess = make_engine()
        self.assertEqual(0, oe.apply(0, M.EtwState()))
        self.assertEqual(0, ne.apply(0, M.EtwState()))
        osess["accept_update"] = False
        nsess["accept_update"] = False
        oo = M.old_ioctl_etw(oe, 24, 64, M.IOCTL_ETW_OP_RESTORE)
        no = M.new_ioctl_etw(ne, 24, 64, M.IOCTL_ETW_OP_RESTORE)
        self.assert_pair(oo, no, oe, ne)
        self.assertEqual(6, no.out[3])
        self.assertEqual(1, no.out[6])
        self.assertEqual(1, ne.restores)

    def test_buffer_boundary_gate_parity(self):
        for in_len in (0, 23, 24, 25, 64):
            for out_len in (0, 63, 64, 65):
                for op in (0, 1, 2, 3):
                    with self.subTest(in_len=in_len, out_len=out_len, op=op):
                        oe, _ = make_engine()
                        ne, _ = make_engine()
                        oo = M.old_ioctl_etw(oe, in_len, out_len, op)
                        no = M.new_ioctl_etw(ne, in_len, out_len, op)
                        self.assert_pair(oo, no, oe, ne)
                        if in_len < 24 or out_len < 64:
                            self.assertEqual(M.STATUS_BUFFER_TOO_SMALL, no.status)
                            self.assertEqual(0, no.info)
                            self.assertEqual(M.blank_ioctl_out(), no.out)
                        else:
                            self.assertEqual(M.STATUS_SUCCESS, no.status)
                            expected = (24, 64, 64, 32)[op]
                            self.assertEqual(expected, no.info)

    def test_unknown_ioctl_ops_are_unchanged(self):
        for op in (4, 0xFFFFFFFF, 0x80000000, 0x100):
            with self.subTest(op=op):
                oe, _ = make_engine()
                ne, _ = make_engine()
                oo = M.old_ioctl_etw(oe, 24, 64, op)
                no = M.new_ioctl_etw(ne, 24, 64, op)
                self.assert_pair(oo, no, oe, ne)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, no.status)
                self.assertEqual(0, no.info)
                self.assertEqual(M.blank_ioctl_out(), no.out)

    def test_bad_req_fails_closed_in_ioctl(self):
        for op in (0, 1, 2, 3):
            with self.subTest(op=op):
                engine, _ = make_engine()
                snap = engine.snapshot()
                out = M.blank_ioctl_out()
                obs = M.new_ioctl_etw(
                    engine, 24, 64, op, out=out,
                    exec_fn=lambda _e, _q, _r: M.SVC_BAD_REQ)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, obs.status)
                self.assertEqual(0, obs.info)
                self.assertEqual(M.blank_ioctl_out(), obs.out)
                self.assertEqual(snap, engine.snapshot())

                # Negative rsp.reason is caught by the second half of the guard.
                def neg_exec(_e, _q, r):
                    r.reason = -1
                    return 0

                obs2 = M.new_ioctl_etw(engine, 24, 64, op, out=out,
                                       exec_fn=neg_exec)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, obs2.status)
                self.assertEqual(0, obs2.info)
                self.assertEqual(M.blank_ioctl_out(), obs2.out)
                self.assertEqual(snap, engine.snapshot())


class RegistryParityTests(unittest.TestCase):
    def assert_pair(self, old_obs, new_obs, old_eng, new_eng):
        self.assertEqual(old_obs, new_obs)
        self.assertEqual(old_eng.snapshot(), new_eng.snapshot())

    def test_query_apply_success_and_mode_truncation(self):
        old_eng, _ = make_engine()
        new_eng, _ = make_engine()
        for op, arg0 in ((M.RC_ETW_QUERY, 0),
                         (M.RC_ETW_APPLY, 0),
                         (M.RC_ETW_APPLY, 1),
                         (M.RC_ETW_APPLY, 2),
                         (M.RC_ETW_APPLY, 0xFFFFFFFF),
                         (M.RC_ETW_APPLY, 0x100000000),
                         (M.RC_ETW_APPLY, 0x100000001),
                         (M.RC_ETW_QUERY, 0xDEADBEEF)):
            with self.subTest(op=op, arg0=arg0):
                oo = M.old_registry_cmd(old_eng, op, arg0)
                no = M.new_registry_cmd(new_eng, op, arg0)
                self.assert_pair(oo, no, old_eng, new_eng)
                self.assertEqual(M.REGCHAN_MAGIC, no.magic)
                self.assertEqual(M.STATUS_SUCCESS, no.status)
                self.assertEqual(0, no.rejects)
                self.assertEqual(6, len(no.out))

        # Sequence semantics on identical fresh engines: 0 clears,
        # 1/2/0xFFFFFFFF/0x100000001 restore, 0x100000000 (low32==0) clears.
        old_eng, _ = make_engine()
        new_eng, _ = make_engine()
        seq = ((M.RC_ETW_APPLY, 0),
               (M.RC_ETW_QUERY, 0xDEADBEEF),
               (M.RC_ETW_APPLY, 2),
               (M.RC_ETW_APPLY, 0xFFFFFFFF),
               (M.RC_ETW_APPLY, 0x100000000),
               (M.RC_ETW_APPLY, 0x100000001),
               (M.RC_ETW_APPLY, 1))
        for op, arg0 in seq:
            with self.subTest(step_op=op, step_arg0=arg0):
                oo = M.old_registry_cmd(old_eng, op, arg0)
                no = M.new_registry_cmd(new_eng, op, arg0)
                self.assert_pair(oo, no, old_eng, new_eng)
                self.assertEqual(M.STATUS_SUCCESS, no.status)
                self.assertEqual(0, no.rejects)
        self.assertEqual(0x2075, new_eng.baseline)
        self.assertEqual(6, new_eng.updates)   # every APPLY wrote once
        self.assertEqual(4, new_eng.restores)  # modes 2,-1,low32=1,1
        self.assertEqual(13, new_eng.queries)  # 6 APPLYs x2 + one QUERY

    def test_registry_output_exposes_only_seven_six_words(self):
        old_eng, _ = make_engine()
        new_eng, _ = make_engine()
        qo = M.old_registry_cmd(old_eng, M.RC_ETW_QUERY)
        qn = M.new_registry_cmd(new_eng, M.RC_ETW_QUERY)
        self.assertEqual(qo, qn)
        self.assertEqual([0x2075, 0, 0, 0, 0, 0], qn.out)
        self.assertEqual(0, qn.reason)
        self.assertEqual(M.REGCHAN_OK, qn.reason)
        self.assertEqual(40, M.REGCHAN_REQUESTS_SIZE)
        self.assertEqual(56, M.REGCHAN_REPLY_SIZE)

        ao = M.old_registry_cmd(old_eng, M.RC_ETW_APPLY, 0)
        an = M.new_registry_cmd(new_eng, M.RC_ETW_APPLY, 0)
        self.assertEqual(ao, an)
        self.assertEqual(6, len(an.out))
        self.assertEqual(0x2075, an.out[0])
        self.assertEqual(0x2065, an.out[1])
        self.assertEqual(0x10, an.out[2])
        self.assertEqual(0, an.out[3])
        self.assertEqual(3, an.out[4])
        self.assertEqual(1, an.out[5])
        self.assertEqual(0, an.reason)

    def test_registry_failure_paths_parity(self):
        builders = {
            "query_ctrl_fail": (lambda: make_engine(query_status=0xC000000D), M.RC_ETW_QUERY, 0),
            "query_alloc_fail": (lambda: make_engine(alloc_ok=lambda n: False), M.RC_ETW_QUERY, 0),
            "query_no_session": (lambda: make_engine(flags=0, zero_query_on={1}), M.RC_ETW_QUERY, 0),
            "query_irql": (lambda: make_engine(irql=True), M.RC_ETW_QUERY, 0),
            "apply_no_baseline": (lambda: make_engine(), M.RC_ETW_APPLY, 1),
            "apply_update_fail": (lambda: make_engine(update_status=0xC000000D), M.RC_ETW_APPLY, 0),
            "apply_verify_fail": (lambda: make_engine(accept_update=False), M.RC_ETW_APPLY, 0),
            "apply_second_query_fail": (lambda: make_engine(query_status=lambda n: 0 if n == 1 else 0xC000000D), M.RC_ETW_APPLY, 0),
        }
        for name, (build, op, arg0) in builders.items():
            with self.subTest(case=name):
                oe, _ = build()
                ne, _ = build()
                oo = M.old_registry_cmd(oe, op, arg0)
                no = M.new_registry_cmd(ne, op, arg0)
                self.assert_pair(oo, no, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, no.status)
                self.assertEqual(6, no.reason)
                self.assertEqual(M.REGCHAN_MAGIC, no.magic)

        # Query failure still carries raw reason in out[1], all other slots zero.
        oe, _ = make_engine(query_status=0xC000000D)
        ne, _ = make_engine(query_status=0xC000000D)
        qo = M.old_registry_cmd(oe, M.RC_ETW_QUERY)
        qn = M.new_registry_cmd(ne, M.RC_ETW_QUERY)
        self.assertEqual(qo, qn)
        self.assertEqual([0, 4, 0, 0, 0, 0], qn.out)
        self.assertEqual(6, qn.reason)

        # Apply NO_BASELINE: reason in out[3], queries counted, no restore.
        oe, _ = make_engine()
        ne, _ = make_engine()
        ao = M.old_registry_cmd(oe, M.RC_ETW_APPLY, 1)
        an = M.new_registry_cmd(ne, M.RC_ETW_APPLY, 1)
        self.assertEqual(ao, an)
        self.assertEqual([0, 0, 0, 7, 1, 0], an.out)
        self.assertEqual(6, an.reason)
        self.assertNotIn(M.SVC_BAD_REQ, an.out)

    def test_registry_unknown_cmd_parity(self):
        for op in (6, 99, 0xFFFFFFFF):
            with self.subTest(op=op):
                oe, _ = make_engine()
                ne, _ = make_engine()
                oo = M.old_registry_cmd(oe, op, 0)
                no = M.new_registry_cmd(ne, op, 0)
                self.assert_pair(oo, no, oe, ne)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, no.status)
                self.assertEqual(M.REGCHAN_BAD_OP, no.reason)
                self.assertEqual(1, no.rejects)
                self.assertEqual([0] * 6, no.out)
                self.assertEqual(M.REGCHAN_MAGIC, no.magic)

    def test_bad_req_fails_closed_in_registry(self):
        for op, arg0 in ((M.RC_ETW_QUERY, 0), (M.RC_ETW_APPLY, 0),
                         (M.RC_ETW_APPLY, 1)):
            with self.subTest(op=op, arg0=arg0):
                engine, _ = make_engine()
                snap = engine.snapshot()
                obs = M.new_registry_cmd(
                    engine, op, arg0,
                    exec_fn=lambda _e, _q, _r: M.SVC_BAD_REQ)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, obs.status)
                self.assertEqual(M.REGCHAN_BAD_OP, obs.reason)
                self.assertEqual(1, obs.rejects)
                self.assertEqual([0] * 6, obs.out)
                self.assertEqual(M.REGCHAN_MAGIC, obs.magic)
                self.assertNotIn(M.SVC_BAD_REQ, obs.out)
                self.assertEqual(snap, engine.snapshot())

                def neg_exec(_e, _q, r):
                    r.reason = -1
                    return 0

                obs2 = M.new_registry_cmd(engine, op, arg0, exec_fn=neg_exec)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, obs2.status)
                self.assertEqual(M.REGCHAN_BAD_OP, obs2.reason)
                self.assertEqual(1, obs2.rejects)
                self.assertEqual([0] * 6, obs2.out)
                self.assertEqual(snap, engine.snapshot())


class CrossChannelParityTests(unittest.TestCase):
    def assert_pair(self, old_obs, new_obs, old_eng, new_eng):
        self.assertEqual(old_obs, new_obs)
        self.assertEqual(old_eng.snapshot(), new_eng.snapshot())

    def test_shared_last_status_is_visible_from_ioctl(self):
        # A registry ETW_QUERY fails its trace-control call and records the raw
        # status in the shared engine state.
        oe, _ = make_engine(query_status=0xC000000D)
        ne, _ = make_engine(query_status=0xC000000D)
        qo = M.old_registry_cmd(oe, M.RC_ETW_QUERY)
        qn = M.new_registry_cmd(ne, M.RC_ETW_QUERY)
        self.assert_pair(qo, qn, oe, ne)
        self.assertEqual([0, 4, 0, 0, 0, 0], qn.out)
        self.assertEqual(6, qn.reason)
        self.assertEqual(0xC000000D, ne.last_status)

        # IOCTL QUERY at raised IRQL never calls control, yet the third qword
        # reports the last_status the registry query left behind.
        oe.irql = True
        ne.irql = True
        oo = M.old_ioctl_etw(oe, 24, 64, M.IOCTL_ETW_OP_QUERY)
        no = M.new_ioctl_etw(ne, 24, 64, M.IOCTL_ETW_OP_QUERY)
        self.assert_pair(oo, no, oe, ne)
        self.assertEqual(24, no.info)
        self.assertEqual(0, no.out[0])
        self.assertEqual(1, no.out[1])
        self.assertEqual(0xC000000D, no.out[2])
        self.assertEqual(1, ne.queries)
        # The registry query attempted one allocation; IRQL rejected the
        # IOCTL query before it attempted a second one.
        self.assertEqual(1, oe.alloc_attempts)
        self.assertEqual(1, ne.alloc_attempts)

        # Same visibility when the IOCTL query fails at allocation: o[2] keeps
        # the prior shared status and the engine's counters do not move.
        oe.irql = False
        ne.irql = False
        oe.alloc_ok = lambda n: False
        ne.alloc_ok = lambda n: False
        oo = M.old_ioctl_etw(oe, 24, 64, M.IOCTL_ETW_OP_QUERY)
        no = M.new_ioctl_etw(ne, 24, 64, M.IOCTL_ETW_OP_QUERY)
        self.assert_pair(oo, no, oe, ne)
        self.assertEqual(4, no.out[1])
        self.assertEqual(0xC000000D, no.out[2])
        self.assertEqual(1, ne.queries)
        self.assertEqual(2, oe.alloc_attempts)

    def test_shared_baseline_and_counters_across_channels(self):
        oe, _ = make_engine()
        ne, _ = make_engine()
        seq = [
            ("ioctl_query", lambda e: M.old_ioctl_etw(e, 24, 64, 0),
             lambda e: M.new_ioctl_etw(e, 24, 64, 0)),
            ("ioctl_clear", lambda e: M.old_ioctl_etw(e, 24, 64, 1),
             lambda e: M.new_ioctl_etw(e, 24, 64, 1)),
            ("reg_query", lambda e: M.old_registry_cmd(e, M.RC_ETW_QUERY),
             lambda e: M.new_registry_cmd(e, M.RC_ETW_QUERY)),
            ("reg_restore", lambda e: M.old_registry_cmd(e, M.RC_ETW_APPLY, 1),
             lambda e: M.new_registry_cmd(e, M.RC_ETW_APPLY, 1)),
            ("ioctl_stats", lambda e: M.old_ioctl_etw(e, 24, 64, 3),
             lambda e: M.new_ioctl_etw(e, 24, 64, 3)),
            ("reg_clear_hi", lambda e: M.old_registry_cmd(e, M.RC_ETW_APPLY, 0x100000000),
             lambda e: M.new_registry_cmd(e, M.RC_ETW_APPLY, 0x100000000)),
            ("ioctl_restore", lambda e: M.old_ioctl_etw(e, 24, 64, 2),
             lambda e: M.new_ioctl_etw(e, 24, 64, 2)),
            ("ioctl_query2", lambda e: M.old_ioctl_etw(e, 24, 64, 0),
             lambda e: M.new_ioctl_etw(e, 24, 64, 0)),
            ("ioctl_stats2", lambda e: M.old_ioctl_etw(e, 24, 64, 3),
             lambda e: M.new_ioctl_etw(e, 24, 64, 3)),
        ]
        for name, old_fn, new_fn in seq:
            with self.subTest(step=name):
                oo = old_fn(oe)
                nn = new_fn(ne)
                self.assert_pair(oo, nn, oe, ne)
                if name == "ioctl_stats":
                    self.assertEqual(32, nn.info)
                    self.assertEqual([2, 6, 1, 0], nn.out[:4])
                if name == "ioctl_query2":
                    # The registry restore had put the baseline back.
                    self.assertEqual(0x2075, nn.out[0])
                if name == "ioctl_stats2":
                    self.assertEqual(32, nn.info)
                    self.assertEqual([4, 11, 2, 0], nn.out[:4])

        # Shared baseline and counters are visible across both channels.
        self.assertEqual(0x2075, ne.baseline)
        self.assertEqual(4, ne.updates)
        self.assertEqual(11, ne.queries)
        self.assertEqual(2, ne.restores)
        self.assertEqual(oe.snapshot(), ne.snapshot())


# ---------------------------------------------------------------------------
# Source-level gate for the ETW typed shared service (ARCH-04 M5 phase-2).
#
# Unlike the offline mirror above, this reads the real C sources and asserts
# the service/adapter contract by content anchors (function bodies and branch
# slices, never line numbers).  It fails closed on malformed/unparseable input
# and runs mutation self-tests against the real source text in memory, so a
# projection/length/mapping regression in the C files makes this script exit
# non-zero.
# ---------------------------------------------------------------------------
import re  # noqa: E402

SOURCE_ROOT = HERE.parents[2]
SOURCE_FILES = {
    "service_h": "YuanGuardHV/hv/common/yghv_etw_service.h",
    "service_c": "YuanGuardHV/hv/features/yghv_etw_service.c",
    "control_c": "YuanGuardHV/hv/control/control_device.c",
    "etw_adapter_c": "YuanGuardHV/hv/features/yghv_etw_adapter.c",
    "regchan_c": "YuanGuardHV/hv/features/yghv_regchan.c",
}

EXPECTED_REQ_FIELDS = ["op", "mode"]
EXPECTED_RSP_FIELDS = [
    "reason", "reserved", "flags", "last_status",
    "flags_before", "flags_after", "changed",
    "queries", "updates", "restores", "entry_va", "last_reason",
]
# OBS-A (type-width assertion): (type, name) pairs as they must appear in
# yghv_etw_service.h. Catches a field narrowed/expanded that the name-only
# check cannot see.
EXPECTED_REQ_TYPES = [("uint32_t", "op"), ("int32_t", "mode")]
EXPECTED_RSP_TYPES = [
    ("int32_t", "reason"), ("uint32_t", "reserved"),
    ("uint64_t", "flags"), ("uint64_t", "last_status"),
    ("uint64_t", "flags_before"), ("uint64_t", "flags_after"),
    ("uint64_t", "changed"), ("uint64_t", "queries"),
    ("uint64_t", "updates"), ("uint64_t", "restores"),
    ("uint64_t", "entry_va"), ("uint64_t", "last_reason"),
]
EXPECTED_SVC_OPS = {
    "YGHV_ETW_SVC_OP_QUERY": 0,
    "YGHV_ETW_SVC_OP_APPLY": 1,
    "YGHV_ETW_SVC_OP_STATS": 2,
}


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


def _struct_fields(masked_text, struct_tag):
    m = re.search(r"typedef\s+struct\s+_" + re.escape(struct_tag) +
                  r"\s*\{(.*?)\}", masked_text, re.S)
    if not m:
        return None
    return re.findall(r"\b(?:uint32_t|int32_t|uint64_t)\s+(\w+)\s*;",
                      m.group(1))


def _struct_fields_with_types(masked_text, struct_tag):
    """OBS-A: return [(type, name), ...] so field TYPE widths can be asserted,
    not just field names."""
    m = re.search(r"typedef\s+struct\s+_" + re.escape(struct_tag) +
                  r"\s*\{(.*?)\}", masked_text, re.S)
    if not m:
        return None
    return re.findall(r"\b(uint32_t|int32_t|uint64_t)\s+(\w+)\s*;",
                      m.group(1))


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


def _check_service_header(errors, masked_h):
    if _struct_fields(masked_h, "YGHV_ETW_SVC_REQ") != EXPECTED_REQ_FIELDS:
        errors.append("service.h: YGHV_ETW_SVC_REQ field order must be %r" %
                      (EXPECTED_REQ_FIELDS,))
    if _struct_fields(masked_h, "YGHV_ETW_SVC_RSP") != EXPECTED_RSP_FIELDS:
        errors.append("service.h: YGHV_ETW_SVC_RSP field order must be %r" %
                      (EXPECTED_RSP_FIELDS,))
    # OBS-A: also assert the TYPE WIDTH of each field, not just its name.
    req_typed = _struct_fields_with_types(masked_h, "YGHV_ETW_SVC_REQ")
    if req_typed != EXPECTED_REQ_TYPES:
        errors.append("service.h: YGHV_ETW_SVC_REQ field TYPE widths drifted: %r" %
                      (req_typed,))
    rsp_typed = _struct_fields_with_types(masked_h, "YGHV_ETW_SVC_RSP")
    if rsp_typed != EXPECTED_RSP_TYPES:
        errors.append("service.h: YGHV_ETW_SVC_RSP field TYPE widths drifted: %r" %
                      (rsp_typed,))
    em = re.search(r"typedef\s+enum\s+_YGHV_ETW_SVC_OP\s*\{(.*?)\}", masked_h,
                   re.S)
    if not em:
        errors.append("service.h: YGHV_ETW_SVC_OP enum not found")
    else:
        ops = {k: int(v) for k, v in
               re.findall(r"(YGHV_ETW_SVC_OP_\w+)\s*=\s*(\d+)", em.group(1))}
        if ops != EXPECTED_SVC_OPS:
            errors.append("service.h: SVC_OP enum drifted: %r" % (ops,))
    if not re.search(r"#define\s+YGHV_ETW_SVC_BAD_REQ\s+\(\(int\)-1\)",
                     masked_h):
        errors.append("service.h: YGHV_ETW_SVC_BAD_REQ must remain ((int)-1)")
    if not re.search(r"\bint\s+yghv_etw_svc_exec\s*\(", masked_h):
        errors.append("service.h: yghv_etw_svc_exec prototype missing")


def _check_service_impl(errors, masked_c):
    if re.search(r"\bstatic\b", masked_c):
        errors.append("service.c: service must stay stateless (static found)")
    for token in ("KeAreAllApcsDisabled", "ExAllocatePool", "ExFreePool",
                  "MmGetSystemRoutineAddress", "Interlocked",
                  "yghv_control_ioctl_authorized"):
        if re.search(r"\b" + re.escape(token) + r"\b", masked_c):
            errors.append("service.c: forbidden token in thin facade: " + token)
    if re.search(r"\byghv_etw_init\s*\(", masked_c):
        errors.append("service.c: must not call yghv_etw_init directly")

    body = _find_function(masked_c, "yghv_etw_svc_exec")
    if body is None:
        errors.append("service.c: yghv_etw_svc_exec definition not found")
        return
    n = _ws(body)
    zero = n.find("RtlZeroMemory(rsp, sizeof(*rsp));")
    if zero < 0:
        errors.append("service.c: rsp is not zeroed")
    else:
        first_rsp = n.find("rsp->")
        if 0 <= first_rsp < zero:
            errors.append("service.c: rsp field used before zeroing")
    _check_seq(errors, "service.c null rsp", n, [
        "if (rsp == NULL) return YGHV_ETW_SVC_BAD_REQ;",
        "RtlZeroMemory(rsp, sizeof(*rsp));",
        "if (req == NULL) return YGHV_ETW_SVC_BAD_REQ;",
    ])

    i_q = n.find("if (req->op == YGHV_ETW_SVC_OP_QUERY) {")
    i_a = n.find("else if (req->op == YGHV_ETW_SVC_OP_APPLY) {")
    i_s = n.find("else if (req->op == YGHV_ETW_SVC_OP_STATS) {")
    if not (0 <= i_q < i_a < i_s):
        errors.append("service.c: service op if/else chain missing or reordered")
        return
    q = n[i_q:i_a]
    a = n[i_a:i_s]
    s = n[i_s:]

    _check_seq(errors, "service.c QUERY", q, [
        "if (req->op == YGHV_ETW_SVC_OP_QUERY) {",
        "uint64_t flags = 0;",
        "reason = yghv_etw_query(&flags);",
        "rsp->reason = (int32_t)reason;",
        "rsp->flags = flags;",
        "rsp->last_status = yghv_etw_last_status();",
        "return reason;",
    ])
    _check_seq(errors, "service.c APPLY", a, [
        "else if (req->op == YGHV_ETW_SVC_OP_APPLY) {",
        "yghv_etw_state_t st;",
        "RtlZeroMemory(&st, sizeof(st));",
        "reason = yghv_etw_apply((int)req->mode, &st);",
        "rsp->reason = (int32_t)reason;",
        "rsp->flags_before = st.flags_before;",
        "rsp->flags_after = st.flags_after;",
        "rsp->changed = st.changed;",
        "rsp->queries = st.queries;",
        "rsp->updates = st.updates;",
        "rsp->restores = st.restores;",
        "rsp->entry_va = st.entry_va;",
        "return reason;",
    ])
    _check_seq(errors, "service.c STATS", s, [
        "else if (req->op == YGHV_ETW_SVC_OP_STATS) {",
        "uint64_t updates = 0, queries = 0, restores = 0, last = 0;",
        "yghv_etw_stats(&updates, &queries, &restores, &last);",
        "rsp->reason = YGHV_ETW_OK;",
        "rsp->updates = updates;",
        "rsp->queries = queries;",
        "rsp->restores = restores;",
        "rsp->last_reason = last;",
        "return YGHV_ETW_OK;",
    ])
    if "return YGHV_ETW_SVC_BAD_REQ;" not in s:
        errors.append("service.c: missing BAD_REQ fallthrough after STATS")

    q_fields = set(re.findall(r"rsp->(\w+)\s*=", q))
    a_fields = set(re.findall(r"rsp->(\w+)\s*=", a))
    s_fields = set(re.findall(r"rsp->(\w+)\s*=", s))
    if q_fields != {"reason", "flags", "last_status"}:
        errors.append("service.c: QUERY response fields drifted: %r" % (q_fields,))
    if a_fields != {"reason", "flags_before", "flags_after", "changed",
                    "queries", "updates", "restores", "entry_va"}:
        errors.append("service.c: APPLY response fields drifted: %r" % (a_fields,))
    if s_fields != {"reason", "updates", "queries", "restores", "last_reason"}:
        errors.append("service.c: STATS response fields drifted: %r" % (s_fields,))


def _check_ioctl_adapter(errors, masked_ctrl, masked_adapter=None):
    if re.search(r'#include\s+"(?:common/)?yghv_etw\.h"', masked_ctrl):
        errors.append("control_device.c: still includes yghv_etw.h directly")
    if not re.search(r'#include\s+"common/yghv_etw_service\.h"', masked_ctrl):
        errors.append("control_device.c: missing common/yghv_etw_service.h include")
    if re.search(r"\byghv_etw_(?:query|apply|stats|last_status|init)\s*\(",
                 masked_ctrl):
        errors.append("control_device.c: direct ETW engine call found") 
    if re.search(r"\byghv_etw_state_t\b", masked_ctrl):
        errors.append("control_device.c: direct engine state type found")
    if "yghv_control_ioctl_authorized" not in masked_ctrl:
        errors.append("control_device.c: IOCTL auth gate missing")

    if masked_adapter is not None:
        if not re.search(r'#include\s+"common/yghv_etw_service\.h"', masked_adapter):
            errors.append("yghv_etw_adapter.c: missing common/yghv_etw_service.h include")
        if re.search(r"\byghv_etw_(?:query|apply|stats|last_status|init)\s*\(", masked_adapter):
            errors.append("yghv_etw_adapter.c: direct ETW engine call found")
        if re.search(r"\byghv_etw_state_t\b", masked_adapter):
            errors.append("yghv_etw_adapter.c: direct engine state type found")
        body_src = masked_adapter
    else:
        body_src = masked_ctrl
    body = _find_function(body_src, "yghv_ctl_op_etw")
    if body is None:
        errors.append("control_device.c: yghv_ctl_op_etw definition not found")
        return
    n = _ws(body)
    _check_seq(errors, "IOCTL top-level order", n, [
        "NTSTATUS status = STATUS_SUCCESS;",
        "if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;",
        "if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;",
        "RtlCopyMemory(&in, buf, sizeof(in));",
        "switch (in.op) {",
        "case YGHV_ETW_OP_QUERY: {",
        "case YGHV_ETW_OP_CLEAR:",
        "case YGHV_ETW_OP_RESTORE: {",
        "case YGHV_ETW_OP_STATS: {",
        "default:",
        "r->info = info;",
        "return status;",
    ])
    status_assigns = re.findall(r"\bstatus\s*=\s*([A-Za-z0-9_]+)\s*;", n)
    if (status_assigns.count("STATUS_SUCCESS") != 1 or
            status_assigns.count("STATUS_INVALID_PARAMETER") != 4 or
            len(status_assigns) != 5):
        errors.append("IOCTL: status assignment shape drifted: %r" %
                      (status_assigns,))
    info_vals = [_ws(x) for x in
                 re.findall(r"(?<![->A-Za-z0-9_])info\s*=\s*([^;]+);", n)]
    want_info = ["0", "3 * sizeof(UINT64)", "8 * sizeof(UINT64)",
                 "4 * sizeof(UINT64)"]
    if info_vals != want_info:
        errors.append("IOCTL: info length constants drifted: %r" % (info_vals,))

    q = _slice_between(n, "case YGHV_ETW_OP_QUERY: {", "case YGHV_ETW_OP_CLEAR:")
    a = _slice_between(n, "case YGHV_ETW_OP_CLEAR:", "case YGHV_ETW_OP_STATS: {")
    s = _slice_between(n, "case YGHV_ETW_OP_STATS: {", "default:")
    d = n[n.find("default:"):] if "default:" in n else None
    for label, part in (("QUERY", q), ("CLEAR/RESTORE", a), ("STATS", s),
                        ("default", d)):
        if part is None:
            errors.append("IOCTL: missing %s branch" % label)

    fail_closed = [
        "if (reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {",
        "status = STATUS_INVALID_PARAMETER;",
        "break;",
        "}",
    ]
    if q is not None:
        _check_seq_unique(errors, "IOCTL QUERY projection", q, [
            "case YGHV_ETW_OP_QUERY: {",
            "yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_QUERY, 0 };",
            "yghv_etw_svc_rsp_t srsp;",
            "int reason = yghv_etw_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = srsp.flags;",
            "o[1] = (UINT64)(uint32_t)srsp.reason;",
            "o[2] = srsp.last_status;",
            "info = 3 * sizeof(UINT64);",
            "break;",
        ])
        if set(re.findall(r"\bo\[(\d+)\]\s*=", q)) != {"0", "1", "2"}:
            errors.append("IOCTL QUERY: qword slots drifted")
    if a is not None:
        _check_seq_unique(errors, "IOCTL CLEAR/RESTORE projection", a, [
            "case YGHV_ETW_OP_CLEAR: case YGHV_ETW_OP_RESTORE: {",
            "yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_APPLY,",
            "(in.op == YGHV_ETW_OP_CLEAR) ? 0 : 1 };",
            "yghv_etw_svc_rsp_t srsp;",
            "int reason = yghv_etw_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = srsp.flags_before;",
            "o[1] = srsp.flags_after;",
            "o[2] = srsp.changed;",
            "o[3] = (UINT64)(uint32_t)srsp.reason;",
            "o[4] = srsp.queries;",
            "o[5] = srsp.updates;",
            "o[6] = srsp.restores;",
            "o[7] = srsp.entry_va;",
            "info = 8 * sizeof(UINT64);",
            "break;",
        ])
        if set(re.findall(r"\bo\[(\d+)\]\s*=", a)) != set("01234567"):
            errors.append("IOCTL CLEAR/RESTORE: qword slots drifted")
    if s is not None:
        _check_seq_unique(errors, "IOCTL STATS projection", s, [
            "case YGHV_ETW_OP_STATS: {",
            "yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_STATS, 0 };",
            "yghv_etw_svc_rsp_t srsp;",
            "int reason = yghv_etw_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = srsp.updates; o[1] = srsp.queries; o[2] = srsp.restores; o[3] = srsp.last_reason;",
            "info = 4 * sizeof(UINT64);",
            "break;",
        ])
        if set(re.findall(r"\bo\[(\d+)\]\s*=", s)) != {"0", "1", "2", "3"}:
            errors.append("IOCTL STATS: qword slots drifted")
    if d is not None:
        _check_seq(errors, "IOCTL default", d, [
            "default:",
            "status = STATUS_INVALID_PARAMETER;",
            "break;",
        ])
        if "yghv_etw_svc_exec" in d or re.search(r"\bo\[\d+\]\s*=", d):
            errors.append("IOCTL default: must not call service or write qwords")


def _check_registry_adapter(errors, masked_reg):
    if re.search(r'#include\s+"(?:common/)?yghv_etw\.h"', masked_reg):
        errors.append("yghv_regchan.c: still includes yghv_etw.h directly")
    if not re.search(r'#include\s+"common/yghv_etw_service\.h"', masked_reg):
        errors.append("yghv_regchan.c: missing common/yghv_etw_service.h include")
    if re.search(r"\byghv_etw_(?:query|apply|stats|last_status|init)\s*\(",
                 masked_reg):
        errors.append("yghv_regchan.c: direct ETW engine call found")
    if re.search(r"\byghv_etw_state_t\b", masked_reg):
        errors.append("yghv_regchan.c: direct engine state type found")
    for token in ("SeSinglePrivilegeCheck", "SePrivilegeCheck",
                  "yghv_control_ioctl_authorized", "owner_process",
                  "owner_cr3", "PsGetCurrentProcess"):
        if re.search(r"\b" + token + r"\b", masked_reg):
            errors.append("yghv_regchan.c: authorization boundary changed: " + token)

    body = _find_function(masked_reg, "yghv_rc_dispatch")
    if body is None:
        errors.append("yghv_regchan.c: yghv_rc_dispatch not found")
        return
    n = _ws(body)
    q = _slice_between(n, "case YGHV_RC_ETW_QUERY: {", "case YGHV_RC_ETW_APPLY: {")
    a = _slice_between(n, "case YGHV_RC_ETW_APPLY: {", "case YGHV_RC_HIDE_PAGE: {")
    d = n[n.find("default:"):] if "default:" in n else None
    if q is None:
        errors.append("registry: ETW_QUERY arm not found")
    if a is None:
        errors.append("registry: ETW_APPLY arm not found")
    if d is None:
        errors.append("registry: default arm not found")

    reg_fail_closed = [
        "if (rc == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {",
        "rsp->reason = YGHV_REGCHAN_BAD_OP;",
        "InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);",
        "return STATUS_INVALID_PARAMETER;",
        "}",
    ]
    mapping = ("rsp->reason = (srsp.reason == YGHV_ETW_OK) ? "
               "YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;")
    if q is not None:
        _check_seq_unique(errors, "registry ETW_QUERY", q, [
            "case YGHV_RC_ETW_QUERY: {",
            "yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_QUERY, 0 };",
            "yghv_etw_svc_rsp_t srsp;",
            "int rc = yghv_etw_svc_exec(&sreq, &srsp);",
        ] + reg_fail_closed + [
            "rsp->out[0] = srsp.flags;",
            "rsp->out[1] = (uint64_t)(uint32_t)srsp.reason;",
            mapping,
            "return STATUS_SUCCESS;",
        ])
        if set(re.findall(r"rsp->out\[(\d+)\]\s*=", q)) != {"0", "1"}:
            errors.append("registry ETW_QUERY: output slots drifted")
        for forbidden in ("last_status", "restores", "entry_va"):
            if forbidden in q:
                errors.append("registry ETW_QUERY: exposes forbidden field " +
                              forbidden)
    if a is not None:
        _check_seq_unique(errors, "registry ETW_APPLY", a, [
            "case YGHV_RC_ETW_APPLY: {",
            "yghv_etw_svc_req_t sreq = { YGHV_ETW_SVC_OP_APPLY,",
            "(int32_t)(int)req->arg0 };",
            "yghv_etw_svc_rsp_t srsp;",
            "int rc = yghv_etw_svc_exec(&sreq, &srsp);",
        ] + reg_fail_closed + [
            "rsp->out[0] = srsp.flags_before;",
            "rsp->out[1] = srsp.flags_after;",
            "rsp->out[2] = srsp.changed;",
            "rsp->out[3] = (uint64_t)(uint32_t)srsp.reason;",
            "rsp->out[4] = srsp.queries;",
            "rsp->out[5] = srsp.updates;",
            mapping,
            "return STATUS_SUCCESS;",
        ])
        if set(re.findall(r"rsp->out\[(\d+)\]\s*=", a)) != set("012345"):
            errors.append("registry ETW_APPLY: output slots drifted")
        for forbidden in ("restores", "entry_va"):
            if forbidden in a:
                errors.append("registry ETW_APPLY: exposes forbidden field " +
                              forbidden)
    if d is not None:
        _check_seq(errors, "registry default", d, [
            "default:",
            "rsp->reason = YGHV_REGCHAN_BAD_OP;",
            "InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);",
            "return STATUS_INVALID_PARAMETER;",
        ])


def check_etw_sources(sources):
    """Return a list of findings for the supplied C source texts."""
    errors = []
    masked_h = _mask_c(sources["service_h"])
    masked_sc = _mask_c(sources["service_c"])
    masked_ctrl = _mask_c(sources["control_c"])
    masked_adapter = _mask_c(sources["etw_adapter_c"]) if "etw_adapter_c" in sources else None
    masked_reg = _mask_c(sources["regchan_c"])
    _check_service_header(errors, masked_h)
    _check_service_impl(errors, masked_sc)
    _check_ioctl_adapter(errors, masked_ctrl, masked_adapter)
    _check_registry_adapter(errors, masked_reg)
    return errors


# Each mutation is applied to a copy of the REAL source text in memory; the
# gate must catch every one.  If an anchor disappears, that is itself a finding.
SOURCE_MUTATIONS = [
    ("service QUERY flags/last_status projection swapped", "service_c",
     "        rsp->flags = flags;\n        rsp->last_status = yghv_etw_last_status();",
     "        rsp->last_status = yghv_etw_last_status();\n        rsp->flags = flags;"),
    ("service STATS updates/queries projection swapped", "service_c",
     "        rsp->updates = updates;\n        rsp->queries = queries;",
     "        rsp->queries = queries;\n        rsp->updates = updates;"),
    ("service APPLY mode no longer cast as int", "service_c",
     "reason = yghv_etw_apply((int)req->mode, &st);",
     "reason = yghv_etw_apply(req->mode ? 1 : 0, &st);"),
    ("service rsp zeroing removed", "service_c",
     "    RtlZeroMemory(rsp, sizeof(*rsp));",
     "    /* rsp zeroing removed */"),
    ("IOCTL CLEAR/RESTORE o[4]/o[5] swapped", "etw_adapter_c",
     "        o[4] = srsp.queries;\n        o[5] = srsp.updates;",
     "        o[4] = srsp.updates;\n        o[5] = srsp.queries;"),
    ("IOCTL STATS o[1]/o[2] swapped", "etw_adapter_c",
     "        o[0] = srsp.updates; o[1] = srsp.queries; o[2] = srsp.restores; o[3] = srsp.last_reason;",
     "        o[0] = srsp.updates; o[1] = srsp.restores; o[2] = srsp.queries; o[3] = srsp.last_reason;"),
    ("IOCTL QUERY flags/reason qwords swapped", "etw_adapter_c",
     "        o[0] = srsp.flags;\n        o[1] = (UINT64)(uint32_t)srsp.reason;",
     "        o[0] = (UINT64)(uint32_t)srsp.reason;\n        o[1] = srsp.flags;"),
    ("IOCTL QUERY info length drifted", "etw_adapter_c",
     "        o[2] = srsp.last_status;\n        info = 3 * sizeof(UINT64);",
     "        o[2] = srsp.last_status;\n        info = 2 * sizeof(UINT64);"),
    ("IOCTL CLEAR/RESTORE info length drifted", "etw_adapter_c",
     "        o[7] = srsp.entry_va;\n        info = 8 * sizeof(UINT64);",
     "        o[7] = srsp.entry_va;\n        info = 7 * sizeof(UINT64);"),
    ("IOCTL STATS info length drifted", "etw_adapter_c",
     "        o[0] = srsp.updates; o[1] = srsp.queries; o[2] = srsp.restores; o[3] = srsp.last_reason;\n        info = 4 * sizeof(UINT64);",
     "        o[0] = srsp.updates; o[1] = srsp.queries; o[2] = srsp.restores; o[3] = srsp.last_reason;\n        info = 5 * sizeof(UINT64);"),
    ("IOCTL reason projection mapped to changed", "etw_adapter_c",
     "        o[3] = (UINT64)(uint32_t)srsp.reason;",
     "        o[3] = (UINT64)(uint32_t)srsp.changed;"),
    ("IOCTL CLEAR/RESTORE mode inverted", "etw_adapter_c",
     "(in.op == YGHV_ETW_OP_CLEAR) ? 0 : 1",
     "(in.op == YGHV_ETW_OP_CLEAR) ? 1 : 0"),
    ("IOCTL BAD_REQ fail-closed status changed", "etw_adapter_c",
     "        if (reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {\n            status = STATUS_INVALID_PARAMETER;",
     "        if (reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {\n            status = STATUS_SUCCESS;"),
    ("IOCTL direct engine call reintroduced", "etw_adapter_c",
     "        int reason = yghv_etw_svc_exec(&sreq, &srsp);",
     "        int reason = yghv_etw_init();"),
    ("registry APPLY out[4]/out[5] swapped", "regchan_c",
     "        rsp->out[4] = srsp.queries;\n        rsp->out[5] = srsp.updates;",
     "        rsp->out[4] = srsp.updates;\n        rsp->out[5] = srsp.queries;"),
    ("registry QUERY out[0]/out[1] swapped", "regchan_c",
     "        rsp->out[0] = srsp.flags;\n        rsp->out[1] = (uint64_t)(uint32_t)srsp.reason;",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;\n        rsp->out[1] = srsp.flags;"),
    ("registry APPLY reason projection mapped to changed", "regchan_c",
     "        rsp->out[3] = (uint64_t)(uint32_t)srsp.reason;",
     "        rsp->out[3] = (uint64_t)(uint32_t)srsp.changed;"),
    ("registry mode validation introduced instead of raw arg0", "regchan_c",
     "                                    (int32_t)(int)req->arg0 };",
     "                                    (req->arg0 == 0 ? 0 : 1) };"),
    ("registry QUERY reason mapping swapped", "regchan_c",
     "        rsp->reason = (srsp.reason == YGHV_ETW_OK) ? YGHV_REGCHAN_OK\n                                                   : YGHV_REGCHAN_CALL_FAILED;",
     "        rsp->reason = (srsp.reason == YGHV_ETW_OK) ? YGHV_REGCHAN_CALL_FAILED\n                                                   : YGHV_REGCHAN_OK;"),
    ("registry BAD_REQ fail-closed reason changed", "regchan_c",
     "        if (rc == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {\n            rsp->reason = YGHV_REGCHAN_BAD_OP;",
     "        if (rc == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0) {\n            rsp->reason = YGHV_REGCHAN_CALL_FAILED;"),
    ("registry direct engine call reintroduced", "regchan_c",
     "        int rc = yghv_etw_svc_exec(&sreq, &srsp);",
     "        int rc = yghv_etw_init();"),
]


def load_etw_sources(root=None):
    base = Path(root) if root is not None else SOURCE_ROOT
    return {key: (base / rel).read_text(encoding="utf-8")
            for key, rel in SOURCE_FILES.items()}


def check_source_mutations(sources):
    errors = []
    for name, key, old, new in SOURCE_MUTATIONS:
        if old not in sources[key]:
            errors.append("negative self-test anchor missing (%s) in %s" %
                          (name, key))
            continue
        mutated = dict(sources)
        mutated[key] = sources[key].replace(old, new, 1)
        if not check_etw_sources(mutated):
            errors.append("negative self-test NOT caught: " + name)
    return errors


def run_source_gate(root=None):
    try:
        sources = load_etw_sources(root)
    except Exception as exc:  # missing/unreadable source must fail closed
        return ["cannot read real C sources: %r" % (exc,)]
    errors = check_etw_sources(sources)
    errors.extend(check_source_mutations(sources))
    return errors


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if "--check-source" in args:
        errors = run_source_gate()
        if errors:
            for e in errors:
                print("[FAIL] " + e)
            print("[FAIL] ETW typed service source gate: %d finding(s)" %
                  len(errors))
            return 1
        print("[PASS] ETW typed service source gate: real C service/adapters "
              "projection, info, reason, mode, fail-closed and %d mutations "
              "all hold" % len(SOURCE_MUTATIONS))
        return 0
    unittest.main(argv=[sys.argv[0]] + args)
    return 0


class SourceGateTests(unittest.TestCase):
    def test_real_c_sources_pass_gate(self):
        sources = load_etw_sources()
        self.assertEqual([], check_etw_sources(sources))

    def test_negative_selftests_catch_c_source_mutations(self):
        sources = load_etw_sources()
        self.assertEqual([], check_source_mutations(sources))

    def test_real_c_drift_projection_mutation_exits_nonzero(self):
        # Mirrors the reviewer's two concrete C mutations without touching the
        # workspace: swapping IOCTL o[4]/o[5] and registry out[4]/out[5].
        sources = load_etw_sources()
        for key, old, new in (
            ("etw_adapter_c",
             "        o[4] = srsp.queries;\n        o[5] = srsp.updates;",
             "        o[4] = srsp.updates;\n        o[5] = srsp.queries;"),
            ("regchan_c",
             "        rsp->out[4] = srsp.queries;\n        rsp->out[5] = srsp.updates;",
             "        rsp->out[4] = srsp.updates;\n        rsp->out[5] = srsp.queries;"),
        ):
            mutated = dict(sources)
            self.assertIn(old, sources[key])
            mutated[key] = sources[key].replace(old, new, 1)
            self.assertNotEqual([], check_etw_sources(mutated))


if __name__ == "__main__":
    sys.exit(main())
