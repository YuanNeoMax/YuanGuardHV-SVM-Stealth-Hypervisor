#!/usr/bin/env python3
"""Offline parity/unittest suite for the HIDEPAGE typed shared service (ARCH-04 M5)."""
import re
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import hide_service_model as M  # noqa: E402

BASE_HIDE = dict(gpa=0x1000, va=0x7000, pid=0x44, decoy=0)


def hide_args(**kw):
    d = dict(BASE_HIDE)
    d.update(kw)
    return d


def prehidden(plan=None, page=0x2000, va=0x8000, pid=0x44):
    """Fresh engine with one page already hidden through the real entry point."""
    eng = M.Engine(remap_flags_plan=plan)
    ok, why = eng.hide_page(page, va, pid, 0)
    assert (ok, why) == (1, M.HIDE_OK), (ok, why)
    eng.calls.clear()
    return eng


def prefull():
    """Engine whose record table (1 slot) is already occupied."""
    eng = M.Engine(max_pages=1)
    ok, why = eng.hide_page(0x2000, 0x8000, 0x44, 0)
    assert (ok, why) == (1, M.HIDE_OK)
    eng.calls.clear()
    return eng


def hide_refusal_cases():
    """(name, build, hide kwargs, expected why) for yghv_hide_page refusals."""
    return [
        ("not_ready", lambda: M.Engine(ready=False), BASE_HIDE, M.HIDE_NOT_READY),
        ("irql", lambda: M.Engine(irql=True), BASE_HIDE, M.HIDE_IRQL),
        ("gpa_zero", lambda: M.Engine(), hide_args(gpa=0), M.HIDE_BAD_ARG),
        ("gpa_in_first_page", lambda: M.Engine(), hide_args(gpa=0xFFF), M.HIDE_BAD_ARG),
        ("pid_zero", lambda: M.Engine(), hide_args(pid=0), M.HIDE_BAD_ARG),
        ("pid_four", lambda: M.Engine(), hide_args(pid=4), M.HIDE_BAD_ARG),
        ("image_inside", lambda: M.Engine(image_owner=M.XP_IMG_INSIDE), BASE_HIDE,
         M.HIDE_IMAGE_PAGE),
        ("section_backed", lambda: M.Engine(section_backed=1), BASE_HIDE,
         M.HIDE_SHARED_PAGE),
        ("grade_neighbour", lambda: M.Engine(grade=M.XPAGE_NEIGHBOUR), BASE_HIDE,
         M.HIDE_EXEC_RISK),
        ("grade_executable", lambda: M.Engine(grade=M.XPAGE_EXECUTABLE), BASE_HIDE,
         M.HIDE_EXEC_RISK),
        ("grade_unknown", lambda: M.Engine(grade=M.XPAGE_UNKNOWN), BASE_HIDE,
         M.HIDE_EXEC_RISK),
        ("grade_shared", lambda: M.Engine(grade=M.XPAGE_SHARED), BASE_HIDE,
         M.HIDE_SHARED_PAGE),
        ("grade_owner_gone", lambda: M.Engine(grade=M.XPAGE_OWNER_GONE), BASE_HIDE,
         M.HIDE_OWNER_GONE),
        ("zero_alloc_fail", lambda: M.Engine(alloc_ok=False), BASE_HIDE,
         M.HIDE_ZERO_FAIL),
        ("zero_spa_zero", lambda: M.Engine(alloc_spa=0), BASE_HIDE, M.HIDE_ZERO_FAIL),
        ("view_fail", lambda: M.Engine(view_ok=False), BASE_HIDE, M.HIDE_ZERO_FAIL),
        ("decoy_unowned", lambda: M.Engine(), hide_args(decoy=M.DECOY_SPA),
         M.HIDE_ZERO_FAIL),
        ("decoy_hint_aligns_to_zero", lambda: M.Engine(), hide_args(decoy=0x123),
         M.HIDE_ZERO_FAIL),
        ("record_table_full", prefull, hide_args(gpa=0x1000), M.HIDE_FULL),
        ("split_fail", lambda: M.Engine(split_ok=False), BASE_HIDE, M.HIDE_SPLIT_FAIL),
        ("main_fail", lambda: M.Engine(remap_flags_plan=["fail"]), BASE_HIDE,
         M.HIDE_MAIN_FAIL),
        ("alt_fail", lambda: M.Engine(remap_flags_plan=["ok", "fail"]), BASE_HIDE,
         M.HIDE_ALT_FAIL),
        ("verify_fail", lambda: M.Engine(remap_flags_plan=["ok", "lie"]), BASE_HIDE,
         M.HIDE_VERIFY_FAIL),
    ]


def unhide_refusal_cases():
    """(name, build, gpa, expected why) for yghv_unhide_page refusals."""
    return [
        ("not_found_fresh", lambda: M.Engine(), 0x2000, M.HIDE_NOT_FOUND),
        ("not_found_gpa_zero", lambda: M.Engine(), 0x0, M.HIDE_NOT_FOUND),
        ("not_ready", lambda: M.Engine(ready=False), 0x2000, M.HIDE_NOT_READY),
        ("irql", lambda: M.Engine(irql=True), 0x2000, M.HIDE_IRQL),
        ("main_fail", lambda: prehidden(["ok", "ok", "fail"]), 0x2000, M.HIDE_MAIN_FAIL),
        ("alt_fail", lambda: prehidden(["ok", "ok", "ok", "fail"]), 0x2000,
         M.HIDE_ALT_FAIL),
        ("verify_fail", lambda: prehidden(["ok", "ok", "lie"]), 0x2000,
         M.HIDE_VERIFY_FAIL),
    ]


HIDE_CALL_TRACE = ("yghv_hide_page", "yghv_hide_count", "yghv_hide_zero_page",
                   "yghv_hide_last_risk", "yghv_xpage_last_stage")


class ServiceContractTests(unittest.TestCase):
    def test_bad_request_is_internal_and_zeroes_response(self):
        self.assertEqual(-1, M.SVC_BAD_REQ)
        self.assertNotIn(M.SVC_BAD_REQ, range(0, 15))
        engine = M.Engine()
        snap = engine.snapshot()
        filled = dict(ok=1, reserved0=9, why=2, count=3, zero_page=4, last_risk=5,
                      xpage_last_stage=6, installs=7, restores=8, failures=9, live=10)

        rsp = M.SvcRsp(**filled)
        self.assertEqual(M.SVC_BAD_REQ, M.service_exec(engine, None, rsp))
        self.assertEqual(M.SvcRsp(), rsp)
        self.assertEqual(snap, engine.snapshot())

        for op in (4, 5, 0xFFFFFFFF, 100):
            rsp = M.SvcRsp(**filled)
            self.assertEqual(M.SVC_BAD_REQ,
                             M.service_exec(engine, M.SvcReq(op, 7, 1, 2, 3, 4), rsp))
            self.assertEqual(M.SvcRsp(), rsp)
            self.assertEqual(snap, engine.snapshot())

        # NULL rsp is rejected without anywhere to write.
        self.assertEqual(M.SVC_BAD_REQ, M.service_exec(engine, M.SvcReq(0), None))
        self.assertEqual(snap, engine.snapshot())

    def test_hide_success_fields_and_call_order(self):
        engine = M.Engine()
        rsp = M.SvcRsp(ok=7, reserved0=7, why=7, count=7, zero_page=7, last_risk=7,
                       xpage_last_stage=7, installs=7, restores=7, failures=7, live=7)
        rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp)
        self.assertEqual(1, rc)
        self.assertEqual(M.SvcRsp(ok=1, why=0, count=1, zero_page=M.ZERO_SPA,
                                  last_risk=0, xpage_last_stage=M.XPAGE_LAST_STAGE),
                         rsp)
        self.assertEqual([c[0] for c in engine.calls], list(HIDE_CALL_TRACE))
        self.assertEqual(("yghv_hide_page", 0x1000, 0x7000, 0x44, 0), engine.calls[0])
        self.assertEqual(1, engine.count)
        self.assertEqual(1, engine.installs)
        self.assertEqual(0, engine.failures)
        self.assertEqual(1, engine.lock_acquires)
        self.assertEqual(0, engine.lock_depth)
        self.assertEqual(1, engine.max_lock_depth)

    def test_hide_idempotent_second_call(self):
        engine = M.Engine(grade=M.XPAGE_UNKNOWN)
        rsp = M.SvcRsp()
        # First call is refused by the grade (risk 3) -> not hidden.
        self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual(0, rsp.ok)
        self.assertEqual(M.HIDE_EXEC_RISK, rsp.why)
        self.assertEqual(M.XPAGE_UNKNOWN, rsp.last_risk)
        self.assertEqual(1, len(engine.grade_calls))

        # A safe engine hides once; hiding the same page again is an idempotent
        # success that does NOT re-grade or re-install.
        engine = M.Engine()
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        engine.calls.clear()
        rsp2 = M.SvcRsp(why=55, installs=88)
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0,
                                                            **hide_args(gpa=0x1ABC)), rsp2))
        self.assertEqual(M.SvcRsp(ok=1, why=0, count=1, zero_page=M.ZERO_SPA,
                                  last_risk=0, xpage_last_stage=M.XPAGE_LAST_STAGE), rsp2)
        self.assertEqual(1, engine.installs)
        self.assertEqual(1, engine.count)
        self.assertEqual(1, len(engine.grade_calls))
        self.assertEqual([c[0] for c in engine.calls], list(HIDE_CALL_TRACE))

    def test_hide_refusal_matrix(self):
        for name, build, kwargs, why in hide_refusal_cases():
            with self.subTest(case=name):
                engine = build()
                rsp = M.SvcRsp(count=99, zero_page=99, last_risk=99, xpage_last_stage=99)
                rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **kwargs), rsp)
                self.assertEqual(0, rc)
                self.assertEqual(M.HIDE_OK if why == 0 else why, rsp.why)
                self.assertEqual(0, rsp.ok)
                self.assertEqual(engine.count, rsp.count)
                self.assertEqual(engine.zero_spa, rsp.zero_page)
                self.assertEqual(engine.last_risk, rsp.last_risk)
                self.assertEqual(engine.xpage_stage, rsp.xpage_last_stage)
                self.assertEqual(0, rsp.installs)
                self.assertEqual(0, rsp.restores)
                self.assertEqual(0, rsp.live)
                self.assertEqual([c[0] for c in engine.calls], list(HIDE_CALL_TRACE))
                self.assertEqual(0, engine.lock_depth)

    def test_hide_grade_left_visible_in_last_risk(self):
        expect = {
            M.XPAGE_NEIGHBOUR: 1, M.XPAGE_EXECUTABLE: 2, M.XPAGE_UNKNOWN: 3,
            M.XPAGE_OWNER_GONE: 4, M.XPAGE_SHARED: 5,
        }
        for grade, last in expect.items():
            with self.subTest(grade=grade):
                engine = M.Engine(grade=grade)
                rsp = M.SvcRsp()
                self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0,
                                                                     **BASE_HIDE), rsp))
                self.assertEqual(0, rsp.ok)
                self.assertEqual(last, rsp.last_risk)
                self.assertEqual(last, engine.last_risk)
                self.assertEqual(0, rsp.count)

    def test_hide_zero_frame_failure_leaves_last_risk_default(self):
        engine = M.Engine(alloc_ok=False)
        rsp = M.SvcRsp()
        self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual(M.HIDE_ZERO_FAIL, rsp.why)
        self.assertEqual(0xFFFFFFFF, rsp.last_risk)
        self.assertEqual(0, rsp.zero_page)
        self.assertEqual(1, engine.failures)

    def test_hide_with_owned_decoy_uses_decoy_but_projects_zero_page(self):
        engine = M.Engine(owned_frames={M.DECOY_SPA})
        rsp = M.SvcRsp()
        rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0,
                                              **hide_args(decoy=M.DECOY_SPA | 0x7)), rsp)
        self.assertEqual(1, rc)
        self.assertEqual(1, rsp.ok)
        self.assertEqual(M.ZERO_SPA, rsp.zero_page)     # own zero frame, still reported
        self.assertEqual(M.ZERO_SPA, engine.zero_spa)
        self.assertEqual([(0x1000, M.DECOY_SPA, 0, M.YGHV_HIDE_RO_FLAGS),
                          (0x1000, M.DECOY_SPA, 1, M.YGHV_HIDE_RO_FLAGS)],
                         engine.remap_flags_calls)
        self.assertEqual([(M.DECOY_SPA | 0x7, M.DECOY_SPA, True)], engine.owned_checks)

    def test_hide_alt_fail_restores_main_before_reporting(self):
        engine = M.Engine(remap_flags_plan=["ok", "fail"])
        rsp = M.SvcRsp()
        self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual(M.HIDE_ALT_FAIL, rsp.why)
        self.assertEqual(1, engine.failures)
        self.assertEqual(0, engine.count)
        self.assertEqual([(0x1000, 0x1000, 0, None)], engine.remap_calls)
        # The slot was not published.
        self.assertEqual(0, engine.records[0].had_page)

    def test_hide_verify_fail_restores_both_tables(self):
        engine = M.Engine(remap_flags_plan=["ok", "lie"])
        rsp = M.SvcRsp()
        self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual(M.HIDE_VERIFY_FAIL, rsp.why)
        self.assertEqual(1, engine.failures)
        self.assertEqual(0, engine.count)
        self.assertEqual([(0x1000, 0x1000, 0, None), (0x1000, 0x1000, 1, None)],
                         engine.remap_calls)
        self.assertEqual(1, engine.lock_acquires)

    def test_unhide_success_and_field_projection(self):
        engine = prehidden()
        rsp = M.SvcRsp(ok=9, why=9, count=9, zero_page=9, last_risk=9,
                       xpage_last_stage=9, installs=9, restores=9, failures=9, live=9)
        rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_UNHIDE, 0, gpa=0x2000), rsp)
        self.assertEqual(1, rc)
        self.assertEqual(M.SvcRsp(ok=1, why=0, count=0), rsp)
        self.assertEqual([("yghv_unhide_page", 0x2000), ("yghv_hide_count",)],
                         engine.calls)
        self.assertEqual(1, engine.restores)
        self.assertEqual(0, engine.count)
        self.assertEqual(1, engine.installs)
        self.assertEqual(0, engine.lock_depth)

    def test_unhide_aligns_gpa_and_uses_engine_only(self):
        engine = prehidden()
        rsp = M.SvcRsp()
        rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_UNHIDE, 0, gpa=0x2ABC), rsp)
        self.assertEqual(1, rc)
        self.assertEqual(1, rsp.ok)
        self.assertEqual(0, rsp.count)
        self.assertEqual([("yghv_unhide_page", 0x2ABC), ("yghv_hide_count",)],
                         engine.calls)

    def test_unhide_refusal_matrix(self):
        for name, build, gpa, why in unhide_refusal_cases():
            with self.subTest(case=name):
                engine = build()
                rsp = M.SvcRsp(ok=5, why=5, count=5, zero_page=5, last_risk=5,
                               xpage_last_stage=5, installs=5, restores=5, failures=5, live=5)
                rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_UNHIDE, 0, gpa=gpa), rsp)
                self.assertEqual(0, rc)
                self.assertEqual(0, rsp.ok)
                self.assertEqual(why, rsp.why)
                self.assertEqual(engine.count, rsp.count)
                self.assertEqual(0, rsp.zero_page)
                self.assertEqual(0, rsp.last_risk)
                self.assertEqual(0, rsp.installs)
                self.assertEqual(0, rsp.restores)
                self.assertEqual(0, rsp.live)
                self.assertEqual([c[0] for c in engine.calls],
                                 ["yghv_unhide_page", "yghv_hide_count"])
                self.assertEqual(0, engine.lock_depth)

    def test_unhide_preserves_original_entry(self):
        page = 0x1000
        orig_entry = 0x300005          # orig_spa 0x300000, original flags 0x005
        engine = M.Engine(page_entries={page: orig_entry})
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual([(page, M.ZERO_SPA, 0, M.YGHV_HIDE_RO_FLAGS),
                          (page, M.ZERO_SPA, 1, M.YGHV_HIDE_RO_FLAGS)],
                         engine.remap_flags_calls)
        engine.calls.clear()
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_UNHIDE, 0, gpa=page), rsp))
        self.assertEqual(1, rsp.ok)
        self.assertEqual(0, rsp.count)
        # Unhide restores orig_spa with the recorded original flags, not RO flags.
        self.assertEqual((page, 0x300000, 0, 0x005), engine.remap_flags_calls[2])
        self.assertEqual((page, 0x300000, 1, 0x005), engine.remap_flags_calls[3])
        self.assertEqual(orig_entry, engine.entries[(page, 0)])

    def test_stats_and_count(self):
        engine = M.Engine()
        rsp = M.SvcRsp(ok=9, reserved0=9, why=9, count=9, zero_page=9, last_risk=9,
                       xpage_last_stage=9, installs=9, restores=9, failures=9, live=9)
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS), rsp))
        self.assertEqual(M.SvcRsp(ok=1), rsp)
        self.assertEqual(["yghv_hide_stats"], [c[0] for c in engine.calls])

        # Build a history: one refused hide, one installed hide, one restore.
        engine = M.Engine()
        self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0,
                                                             **hide_args(pid=0)), M.SvcRsp()))
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), M.SvcRsp()))
        engine.calls.clear()
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS), rsp))
        self.assertEqual(M.SvcRsp(ok=1, installs=1, restores=0, failures=0, live=1), rsp)
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_COUNT), rsp))
        self.assertEqual(M.SvcRsp(ok=1, count=1), rsp)
        self.assertEqual([("yghv_hide_stats",), ("yghv_hide_count",)], engine.calls)

        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_UNHIDE, 0, gpa=0x1000), M.SvcRsp()))
        engine.calls.clear()
        rsp = M.SvcRsp(count=77, installs=77)
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS), rsp))
        self.assertEqual(M.SvcRsp(ok=1, installs=1, restores=1, failures=0, live=0), rsp)

    def test_stats_counts_failures_from_engine(self):
        engine = M.Engine(alloc_ok=False)
        self.assertEqual(0, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), M.SvcRsp()))
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS), rsp))
        self.assertEqual(M.SvcRsp(ok=1, installs=0, restores=0, failures=1, live=0), rsp)

    def test_stateless_projection_clears_stale_fields(self):
        engine = M.Engine()
        rsp = M.SvcRsp(ok=5, reserved0=5, why=5, count=5, zero_page=5, last_risk=5,
                       xpage_last_stage=5, installs=5, restores=5, failures=5, live=5)
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual(M.SvcRsp(ok=1, why=0, count=1, zero_page=M.ZERO_SPA,
                                  last_risk=0, xpage_last_stage=M.XPAGE_LAST_STAGE), rsp)
        engine.calls.clear()
        # Reusing the same response struct for COUNT leaves only ok/count.
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_COUNT), rsp))
        self.assertEqual(M.SvcRsp(ok=1, count=1), rsp)
        self.assertEqual([("yghv_hide_count",)], engine.calls)
        # Reusing it for STATS leaves only the counters.
        engine.calls.clear()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_STATS), rsp))
        self.assertEqual(M.SvcRsp(ok=1, installs=1, restores=0, failures=0, live=1), rsp)
        self.assertEqual([("yghv_hide_stats",)], engine.calls)

    def test_reserved_request_word_is_ignored(self):
        engine = M.Engine()
        rsp = M.SvcRsp()
        rc = M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0xDEADBEEF, **BASE_HIDE), rsp)
        self.assertEqual(1, rc)
        self.assertEqual(0, rsp.reserved0)
        self.assertEqual(1, rsp.ok)

    def test_lifecycle_stays_in_engine(self):
        # release_for_pid / release_all are engine-owned; the service does not
        # wrap them, and the shared counters still move the way the engine says.
        engine = M.Engine()
        self.assertEqual(1, engine.hide_page(0x1000, 0x7000, 0x44, 0)[0])
        self.assertEqual(1, engine.hide_page(0x2000, 0x8000, 0x55, 0)[0])
        self.assertEqual(1, engine.hide_release_for_pid(0x44))
        engine.calls.clear()
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_COUNT), rsp))
        self.assertEqual(1, rsp.count)
        engine.hide_release_all()
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_COUNT), rsp))
        self.assertEqual(0, rsp.count)
        # release_all returned the zero frame only because nothing stayed hidden.
        rsp = M.SvcRsp()
        self.assertEqual(1, M.service_exec(engine, M.SvcReq(M.SVC_OP_HIDE, 0, **BASE_HIDE), rsp))
        self.assertEqual(M.ZERO_SPA, rsp.zero_page)


# ---------------------------------------------------------------------------
# Adapter parity: legacy adapters versus the typed-service adapters.
# ---------------------------------------------------------------------------

_READ_ONLY_API = {"yghv_hide_count", "yghv_hide_zero_page", "yghv_hide_last_risk",
                  "yghv_xpage_last_stage", "yghv_hide_stats"}


def state_snapshot(engine):
    """Engine state + mutating calls, dropping pure read accessors.

    The typed service fills the whole HIDE response (ok/why/count/zero_page/
    last_risk/xpage_last_stage) for both channels. The IOCTL arm projected all
    of them before; the registry arm projected only ok/why and now also reads
    the four side-effect-free accessors through the shared service. Those reads
    change no state, so registry/cross-channel parity compares every state
    field and every mutating call (yghv_hide_page / yghv_unhide_page).
    """
    snap = engine.snapshot()
    snap["calls"] = [c for c in snap["calls"] if c[0] not in _READ_ONLY_API]
    return snap


class IoctlParityTests(unittest.TestCase):
    def assert_pair(self, old_obs, new_obs, old_eng, new_eng):
        self.assertEqual(old_obs, new_obs)
        self.assertEqual(old_eng.snapshot(), new_eng.snapshot())

    def test_hide_success_output_and_info(self):
        oe, ne = M.Engine(), M.Engine()
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
        self.assert_pair(oo, on, oe, ne)
        base = M.blank_ioctl_out()
        self.assertEqual(M.STATUS_SUCCESS, on.status)
        self.assertEqual(48, on.info)
        self.assertEqual([1, 0, 1, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE] + base[6:], on.out)
        self.assertEqual(list(HIDE_CALL_TRACE), [c[0] for c in ne.calls])
        self.assertEqual(("yghv_hide_page", 0x1000, 0x7000, 0x44, 0), ne.calls[0])

    def test_unhide_stats_count_outputs_and_info(self):
        oe, ne = M.Engine(), M.Engine()
        base = M.blank_ioctl_out()

        def step(op, **kw):
            oo = M.old_ioctl_hidepage(oe, 40, 64, op, **kw)
            on = M.new_ioctl_hidepage(ne, 40, 64, op, **kw)
            self.assert_pair(oo, on, oe, ne)
            self.assertEqual(M.STATUS_SUCCESS, on.status)
            return on

        on = step(M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
        self.assertEqual(48, on.info)
        on = step(M.IOCTL_HIDE_OP_UNHIDE, gpa=0x1000)
        self.assertEqual(24, on.info)
        self.assertEqual([1, 0, 0] + base[3:], on.out)
        on = step(M.IOCTL_HIDE_OP_UNHIDE, gpa=0x1000)
        self.assertEqual(24, on.info)
        self.assertEqual([0, M.HIDE_NOT_FOUND, 0] + base[3:], on.out)
        on = step(M.IOCTL_HIDE_OP_STATS)
        self.assertEqual(32, on.info)
        self.assertEqual([1, 1, 0, 0] + base[4:], on.out)
        on = step(M.IOCTL_HIDE_OP_COUNT)
        self.assertEqual(8, on.info)
        self.assertEqual([0] + base[1:], on.out)

    def test_ioctl_wire_order_differs_from_struct_order(self):
        # IOCTL wire is gpa, va, decoy, pid; the typed request is gpa, va, pid,
        # decoy. A positional copy would pass decoy (0xD00000) as pid and the
        # real pid (0x44) as the decoy hint, which the engine refuses.
        oe = M.Engine(owned_frames={M.DECOY_SPA})
        ne = M.Engine(owned_frames={M.DECOY_SPA})
        kw = dict(gpa=0x1000, va=0x7000, decoy=M.DECOY_SPA, pid=0x44)
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE, **kw)
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE, **kw)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([1, 0, 1, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE],
                         on.out[:6])
        self.assertEqual(("yghv_hide_page", 0x1000, 0x7000, 0x44, M.DECOY_SPA),
                         ne.calls[0])

    def test_hide_failure_matrix_parity(self):
        for name, build, kwargs, why in hide_refusal_cases():
            with self.subTest(case=name):
                oe, ne = build(), build()
                oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE, **kwargs)
                on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE, **kwargs)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, on.status)
                self.assertEqual(48, on.info)
                self.assertEqual(0, on.out[0])
                self.assertEqual(why, on.out[1])
                self.assertEqual(ne.count, on.out[2])
                self.assertEqual(ne.zero_spa, on.out[3])
                self.assertEqual(ne.last_risk, on.out[4])
                self.assertEqual(ne.xpage_stage, on.out[5])
                self.assertEqual(list(HIDE_CALL_TRACE), [c[0] for c in ne.calls])

    def test_grader_refusal_reports_grade_and_stage_parity(self):
        for stage in (0, 1, 2, M.XPAGE_LAST_STAGE):
            with self.subTest(stage=stage):
                oe = M.Engine(grade=M.XPAGE_UNKNOWN, xpage_stage=stage)
                ne = M.Engine(grade=M.XPAGE_UNKNOWN, xpage_stage=stage)
                oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
                on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, on.status)
                self.assertEqual(48, on.info)
                self.assertEqual([0, M.HIDE_EXEC_RISK, 0, M.ZERO_SPA,
                                  M.XPAGE_UNKNOWN, stage], on.out[:6])

    def test_unhide_failure_matrix_parity(self):
        for name, build, gpa, why in unhide_refusal_cases():
            with self.subTest(case=name):
                oe, ne = build(), build()
                oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_UNHIDE, gpa=gpa)
                on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_UNHIDE, gpa=gpa)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, on.status)
                self.assertEqual(24, on.info)
                self.assertEqual([0, why, ne.count], on.out[:3])
                self.assertEqual([c[0] for c in ne.calls],
                                 ["yghv_unhide_page", "yghv_hide_count"])

    def test_unhide_preserves_original_entry_parity(self):
        page = 0x1000
        orig_entry = 0x300005
        oe = M.Engine(page_entries={page: orig_entry})
        ne = M.Engine(page_entries={page: orig_entry})
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE, **BASE_HIDE)
        self.assert_pair(oo, on, oe, ne)
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_UNHIDE, gpa=page)
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_UNHIDE, gpa=page)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([1, 0, 0], on.out[:3])
        self.assertEqual(orig_entry, ne.entries[(page, 0)])
        self.assertEqual(orig_entry, ne.entries[(page, 1)])
        self.assertEqual((page, 0x300000, 0, 0x005), ne.remap_flags_calls[2])
        self.assertEqual((page, 0x300000, 1, 0x005), ne.remap_flags_calls[3])

    def test_mixed_sequence_parity(self):
        oe, ne = M.Engine(), M.Engine()
        bo, bn = M.blank_ioctl_out(), M.blank_ioctl_out()

        def step(op, **kw):
            nonlocal bo, bn
            oo = M.old_ioctl_hidepage(oe, 40, 64, op, out=bo, **kw)
            on = M.new_ioctl_hidepage(ne, 40, 64, op, out=bn, **kw)
            self.assert_pair(oo, on, oe, ne)
            bo, bn = oo.out, on.out
            return on

        p1 = hide_args(gpa=0x1000, va=0x7000, pid=0x44)
        p2 = hide_args(gpa=0x2000, va=0x8000, pid=0x55)
        on = step(M.IOCTL_HIDE_OP_HIDE, **p1)
        self.assertEqual(48, on.info)
        self.assertEqual([1, 0, 1, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE], on.out[:6])
        on = step(M.IOCTL_HIDE_OP_HIDE, **p1)               # idempotent
        self.assertEqual([1, 0, 1, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE], on.out[:6])
        on = step(M.IOCTL_HIDE_OP_HIDE, **p2)
        self.assertEqual([1, 0, 2, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE], on.out[:6])
        on = step(M.IOCTL_HIDE_OP_COUNT)
        self.assertEqual(8, on.info)
        self.assertEqual(2, on.out[0])
        on = step(M.IOCTL_HIDE_OP_STATS)
        self.assertEqual(32, on.info)
        self.assertEqual([2, 0, 0, 2], on.out[:4])
        on = step(M.IOCTL_HIDE_OP_UNHIDE, gpa=0x1000)
        self.assertEqual(24, on.info)
        self.assertEqual([1, 0, 1], on.out[:3])
        on = step(M.IOCTL_HIDE_OP_UNHIDE, gpa=0x1000)
        self.assertEqual([0, M.HIDE_NOT_FOUND, 1], on.out[:3])
        on = step(M.IOCTL_HIDE_OP_UNHIDE, gpa=0x2000)
        self.assertEqual([1, 0, 0], on.out[:3])
        on = step(M.IOCTL_HIDE_OP_STATS)
        self.assertEqual([2, 2, 0, 0], on.out[:4])
        on = step(M.IOCTL_HIDE_OP_COUNT)
        self.assertEqual(0, on.out[0])
        on = step(M.IOCTL_HIDE_OP_HIDE, gpa=0, va=0, pid=0x44, decoy=0)
        self.assertEqual([0, M.HIDE_BAD_ARG, 0, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE],
                         on.out[:6])
        on = step(M.IOCTL_HIDE_OP_STATS)
        self.assertEqual([2, 2, 0, 0], on.out[:4])
        self.assertEqual(2, ne.installs)
        self.assertEqual(2, ne.restores)
        self.assertEqual(0, ne.failures)
        self.assertEqual(0, ne.count)
        self.assertEqual(0, ne.lock_depth)
        self.assertGreater(ne.lock_acquires, 0)

    def test_buffer_boundary_gate_parity(self):
        for in_len in (0, 39, 40, 41, 64):
            for out_len in (0, 63, 64, 65):
                for op in (0, 1, 2, 3):
                    with self.subTest(in_len=in_len, out_len=out_len, op=op):
                        oe, ne = M.Engine(), M.Engine()
                        oo = M.old_ioctl_hidepage(oe, in_len, out_len, op)
                        on = M.new_ioctl_hidepage(ne, in_len, out_len, op)
                        self.assert_pair(oo, on, oe, ne)
                        if in_len < 40 or out_len < 64:
                            self.assertEqual(M.STATUS_BUFFER_TOO_SMALL, on.status)
                            self.assertEqual(0, on.info)
                            self.assertEqual(M.blank_ioctl_out(), on.out)
                            self.assertEqual([], ne.calls)
                        else:
                            self.assertEqual(M.STATUS_SUCCESS, on.status)
                            self.assertEqual((48, 24, 32, 8)[op], on.info)
                            self.assertEqual(op == 0, len(ne.calls) == 5)

    def test_unknown_ioctl_ops_are_unchanged(self):
        for op in (4, 0xFFFFFFFF, 0x80000000, 100):
            with self.subTest(op=op):
                oe, ne = M.Engine(), M.Engine()
                oo = M.old_ioctl_hidepage(oe, 40, 64, op)
                on = M.new_ioctl_hidepage(ne, 40, 64, op)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, on.status)
                self.assertEqual(0, on.info)
                self.assertEqual(M.blank_ioctl_out(), on.out)
                self.assertEqual([], ne.calls)

    def test_bad_req_and_negative_rc_fail_closed_in_ioctl(self):
        for op in (0, 1, 2, 3):
            for rc_value in (M.SVC_BAD_REQ, -2):
                with self.subTest(op=op, rc=rc_value):
                    engine = M.Engine()
                    snap = engine.snapshot()
                    out = M.blank_ioctl_out()

                    def bad_exec(_e, _q, _r, rc=rc_value):
                        return rc

                    obs = M.new_ioctl_hidepage(engine, 40, 64, op, **BASE_HIDE,
                                               out=out, exec_fn=bad_exec)
                    self.assertEqual(M.STATUS_INVALID_PARAMETER, obs.status)
                    self.assertEqual(0, obs.info)
                    self.assertEqual(M.blank_ioctl_out(), obs.out)
                    self.assertEqual(snap, engine.snapshot())

    def test_bad_req_with_partial_rsp_still_fails_closed(self):
        engine = M.Engine()
        snap = engine.snapshot()
        for op in (0, 1, 2, 3):
            def poisoned(_e, _q, r):
                r.ok = 1
                r.why = M.HIDE_OK
                r.count = 7
                return M.SVC_BAD_REQ
            obs = M.new_ioctl_hidepage(engine, 40, 64, op, **BASE_HIDE,
                                       exec_fn=poisoned)
            self.assertEqual(M.STATUS_INVALID_PARAMETER, obs.status)
            self.assertEqual(0, obs.info)
            self.assertEqual(M.blank_ioctl_out(), obs.out)
            self.assertEqual(snap, engine.snapshot())


class RegistryParityTests(unittest.TestCase):
    def assert_pair(self, old_obs, new_obs, old_eng, new_eng):
        self.assertEqual(old_obs, new_obs)
        self.assertEqual(state_snapshot(old_eng), state_snapshot(new_eng))

    def test_hide_page_success_and_reason_mapping(self):
        oe, ne = M.Engine(), M.Engine()
        oo = M.old_registry_hide(oe, M.RC_HIDE_PAGE, 0x1000, 0x7000, 0x44, 0)
        on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, 0x1000, 0x7000, 0x44, 0)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(M.STATUS_SUCCESS, on.status)
        self.assertEqual(M.REGCHAN_MAGIC, on.magic)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        self.assertEqual(0, on.rejects)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        # The HIDE response is filled in full by the shared service; the
        # registry arm projects only ok/why onto the wire.
        self.assertEqual(list(HIDE_CALL_TRACE), [c[0] for c in ne.calls])
        self.assertEqual(("yghv_hide_page", 0x1000, 0x7000, 0x44, 0), ne.calls[0])

    def test_hide_page_idempotent_and_arg_names(self):
        oe = M.Engine(owned_frames={M.DECOY_SPA})
        ne = M.Engine(owned_frames={M.DECOY_SPA})
        args = (0x1000, 0x7000, 0x44, M.DECOY_SPA)
        oo = M.old_registry_hide(oe, M.RC_HIDE_PAGE, *args)
        on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, *args)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        # arg0=gpa arg1=va arg2=pid arg3=decoy, passed by name.
        self.assertEqual(("yghv_hide_page", 0x1000, 0x7000, 0x44, M.DECOY_SPA),
                         ne.calls[0])
        oo = M.old_registry_hide(oe, M.RC_HIDE_PAGE, *args)
        on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, *args)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        self.assertEqual(1, ne.installs)
        self.assertEqual(1, ne.count)
        self.assertEqual(2 * len(HIDE_CALL_TRACE), len(ne.calls))
        self.assertEqual(1, len(ne.grade_calls))

    def test_unhide_success_uses_arg0_only(self):
        oe, ne = prehidden(), prehidden()
        oo = M.old_registry_hide(oe, M.RC_UNHIDE, 0x2000, 0xDEAD, 0xBEEF, 0xF00D)
        on = M.new_registry_hide(ne, M.RC_UNHIDE, 0x2000, 0xDEAD, 0xBEEF, 0xF00D)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(M.STATUS_SUCCESS, on.status)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual([("yghv_unhide_page", 0x2000), ("yghv_hide_count",)],
                         ne.calls)
        self.assertEqual(0, ne.count)
        self.assertEqual(1, ne.restores)

        oo = M.old_registry_hide(oe, M.RC_UNHIDE, 0x2000, 0, 0, 0)
        on = M.new_registry_hide(ne, M.RC_UNHIDE, 0x2000, 0, 0, 0)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(M.STATUS_SUCCESS, on.status)
        self.assertEqual(M.REGCHAN_CALL_FAILED, on.reason)
        self.assertEqual([0, M.HIDE_NOT_FOUND, 0, 0, 0, 0], on.out)

    def test_hide_failure_matrix_parity(self):
        for name, build, kwargs, why in hide_refusal_cases():
            with self.subTest(case=name):
                oe, ne = build(), build()
                args = (kwargs["gpa"], kwargs["va"], kwargs["pid"], kwargs["decoy"])
                oo = M.old_registry_hide(oe, M.RC_HIDE_PAGE, *args)
                on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, *args)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, on.status)
                self.assertEqual(M.REGCHAN_MAGIC, on.magic)
                self.assertEqual(M.REGCHAN_CALL_FAILED, on.reason)
                self.assertEqual(0, on.rejects)
                self.assertEqual([0, why, 0, 0, 0, 0], on.out)

    def test_unhide_failure_matrix_parity(self):
        for name, build, gpa, why in unhide_refusal_cases():
            with self.subTest(case=name):
                oe, ne = build(), build()
                oo = M.old_registry_hide(oe, M.RC_UNHIDE, gpa)
                on = M.new_registry_hide(ne, M.RC_UNHIDE, gpa)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, on.status)
                self.assertEqual(M.REGCHAN_MAGIC, on.magic)
                self.assertEqual(M.REGCHAN_CALL_FAILED, on.reason)
                self.assertEqual(0, on.rejects)
                self.assertEqual([0, why, 0, 0, 0, 0], on.out)

    def test_reply_shape_and_wire_constants(self):
        self.assertEqual(0x59474331, M.REGCHAN_MAGIC)
        self.assertEqual(40, M.REGCHAN_REQUESTS_SIZE)
        self.assertEqual(56, M.REGCHAN_REPLY_SIZE)
        self.assertEqual((0, 1, 2, 3, 4, 5),
                         (M.RC_PING, M.RC_ETW_QUERY, M.RC_ETW_APPLY,
                          M.RC_HIDE_PAGE, M.RC_UNHIDE, M.RC_APC_RUN))
        self.assertEqual((0, 4, 6), (M.REGCHAN_OK, M.REGCHAN_BAD_OP,
                                     M.REGCHAN_CALL_FAILED))
        ne = M.Engine()
        on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, 0x1000, 0x7000, 0x44, 0)
        self.assertEqual(6, len(on.out))
        self.assertEqual(0, on.reason)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)

    def test_unknown_cmd_unchanged(self):
        for op in (6, 99, 0xFFFFFFFF):
            with self.subTest(op=op):
                oe, ne = M.Engine(), M.Engine()
                oo = M.old_registry_hide(oe, op, 0x1000, 0x7000, 0x44, 0)
                on = M.new_registry_hide(ne, op, 0x1000, 0x7000, 0x44, 0)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_INVALID_PARAMETER, on.status)
                self.assertEqual(M.REGCHAN_BAD_OP, on.reason)
                self.assertEqual(1, on.rejects)
                self.assertEqual(M.REGCHAN_MAGIC, on.magic)
                self.assertEqual([0] * 6, on.out)
                self.assertEqual([], ne.calls)

    def test_bad_req_and_negative_rc_fail_closed_in_registry(self):
        for op in (M.RC_HIDE_PAGE, M.RC_UNHIDE):
            with self.subTest(op=op):
                engine = M.Engine()
                snap = engine.snapshot()

                def bad_exec(_e, _q, _r):
                    return M.SVC_BAD_REQ

                obs = M.new_registry_hide(engine, op, 0x1000, 0x7000, 0x44, 0,
                                          exec_fn=bad_exec)
                self.assertEqual(M.STATUS_SUCCESS, obs.status)
                self.assertEqual(M.REGCHAN_CALL_FAILED, obs.reason)
                self.assertEqual(0, obs.rejects)
                self.assertEqual([0] * 6, obs.out)
                self.assertEqual(snap, engine.snapshot())

                # A malformed internal result (negative rc, or ok==0) must never
                # be reported as OK, even if the response claims ok==1.
                for rc_value, ok_value, why_value, expect_reason in (
                        (M.SVC_BAD_REQ, 1, 7, M.REGCHAN_CALL_FAILED),
                        (-2, 1, 7, M.REGCHAN_CALL_FAILED),
                        (-2, 0, 0, M.REGCHAN_CALL_FAILED),
                        (0, 0, 3, M.REGCHAN_CALL_FAILED),
                        (1, 0, 0, M.REGCHAN_CALL_FAILED),
                        (1, 1, 0, M.REGCHAN_OK)):
                    def odd_exec(_e, _q, r, rc=rc_value, okv=ok_value, whyv=why_value):
                        r.ok = okv
                        r.why = whyv
                        r.count = 9
                        return rc

                    obs = M.new_registry_hide(engine, op, 0x1000, 0x7000, 0x44, 0,
                                              exec_fn=odd_exec)
                    self.assertEqual(M.STATUS_SUCCESS, obs.status)
                    self.assertEqual(expect_reason, obs.reason)
                    self.assertEqual(0, obs.rejects)
                    self.assertEqual(ok_value, obs.out[0])
                    self.assertEqual(why_value, obs.out[1])
                    self.assertEqual([0, 0, 0, 0], obs.out[2:])
                    self.assertEqual(snap, engine.snapshot())

    def test_mixed_registry_sequence_parity(self):
        oe, ne = M.Engine(), M.Engine()
        seq = [
            ("hide1", M.RC_HIDE_PAGE, (0x1000, 0x7000, 0x44, 0),
             [1, 0, 0, 0, 0, 0], M.REGCHAN_OK),
            ("hide1_again", M.RC_HIDE_PAGE, (0x1000, 0x7000, 0x44, 0),
             [1, 0, 0, 0, 0, 0], M.REGCHAN_OK),
            ("hide2", M.RC_HIDE_PAGE, (0x2000, 0x8000, 0x55, 0),
             [1, 0, 0, 0, 0, 0], M.REGCHAN_OK),
            ("unhide1", M.RC_UNHIDE, (0x1000, 0, 0, 0),
             [1, 0, 0, 0, 0, 0], M.REGCHAN_OK),
            ("unhide1_again", M.RC_UNHIDE, (0x1000, 0, 0, 0),
             [0, M.HIDE_NOT_FOUND, 0, 0, 0, 0], M.REGCHAN_CALL_FAILED),
            ("hide_pid_zero", M.RC_HIDE_PAGE, (0x1000, 0x7000, 0, 0),
             [0, M.HIDE_BAD_ARG, 0, 0, 0, 0], M.REGCHAN_CALL_FAILED),
            ("hide_decoy_unowned", M.RC_HIDE_PAGE,
             (0x3000, 0x9000, 0x66, M.DECOY_SPA),
             [0, M.HIDE_ZERO_FAIL, 0, 0, 0, 0], M.REGCHAN_CALL_FAILED),
        ]
        for name, op, args, want_out, want_reason in seq:
            with self.subTest(step=name):
                oo = M.old_registry_hide(oe, op, *args)
                on = M.new_registry_hide(ne, op, *args)
                self.assert_pair(oo, on, oe, ne)
                self.assertEqual(M.STATUS_SUCCESS, on.status)
                self.assertEqual(M.REGCHAN_MAGIC, on.magic)
                self.assertEqual(want_reason, on.reason)
                self.assertEqual(0, on.rejects)
                self.assertEqual(want_out, on.out)
        self.assertEqual(2, ne.installs)
        self.assertEqual(1, ne.restores)
        self.assertEqual(0, ne.failures)
        self.assertEqual(1, ne.count)


class CrossChannelParityTests(unittest.TestCase):
    def assert_pair(self, old_obs, new_obs, old_eng, new_eng):
        self.assertEqual(old_obs, new_obs)
        self.assertEqual(state_snapshot(old_eng), state_snapshot(new_eng))

    def test_shared_state_across_ioctl_and_registry(self):
        oe, ne = M.Engine(), M.Engine()

        def reg(op, *args):
            oo = M.old_registry_hide(oe, op, *args)
            on = M.new_registry_hide(ne, op, *args)
            self.assert_pair(oo, on, oe, ne)
            return on

        def ioctl(op, **kw):
            oo = M.old_ioctl_hidepage(oe, 40, 64, op, **kw)
            on = M.new_ioctl_hidepage(ne, 40, 64, op, **kw)
            self.assert_pair(oo, on, oe, ne)
            return on

        on = reg(M.RC_HIDE_PAGE, 0x1000, 0x7000, 0x44, 0)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        on = ioctl(M.IOCTL_HIDE_OP_HIDE, **hide_args(gpa=0x2000, va=0x8000, pid=0x55))
        self.assertEqual([1, 0, 2, M.ZERO_SPA, 0, M.XPAGE_LAST_STAGE], on.out[:6])
        on = ioctl(M.IOCTL_HIDE_OP_STATS)
        self.assertEqual([2, 0, 0, 2], on.out[:4])
        on = reg(M.RC_UNHIDE, 0x1000, 0, 0, 0)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        on = reg(M.RC_UNHIDE, 0x1000, 0, 0, 0)
        self.assertEqual([0, M.HIDE_NOT_FOUND, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_CALL_FAILED, on.reason)
        on = ioctl(M.IOCTL_HIDE_OP_COUNT)
        self.assertEqual(1, on.out[0])
        on = ioctl(M.IOCTL_HIDE_OP_UNHIDE, gpa=0x2000)
        self.assertEqual([1, 0, 0], on.out[:3])
        on = reg(M.RC_HIDE_PAGE, 0x3000, 0x9000, 4, 0)
        self.assertEqual([0, M.HIDE_BAD_ARG, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_CALL_FAILED, on.reason)
        on = ioctl(M.IOCTL_HIDE_OP_STATS)
        self.assertEqual([2, 2, 0, 0], on.out[:4])
        self.assertEqual(0, ne.count)
        self.assertEqual(0, ne.lock_depth)

    def test_same_page_across_channels(self):
        oe, ne = M.Engine(), M.Engine()
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE,
                                  **hide_args(gpa=0x4000, va=0xA000, pid=0x77))
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE,
                                  **hide_args(gpa=0x4000, va=0xA000, pid=0x77))
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(1, on.out[0])
        on = M.new_registry_hide(ne, M.RC_UNHIDE, 0x4000, 0, 0, 0)
        oo = M.old_registry_hide(oe, M.RC_UNHIDE, 0x4000, 0, 0, 0)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_OK, on.reason)
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_COUNT)
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_COUNT)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(0, on.out[0])
        on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, 0x4000, 0xA000, 0x77, 0)
        oo = M.old_registry_hide(oe, M.RC_HIDE_PAGE, 0x4000, 0xA000, 0x77, 0)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([1, 0, 0, 0, 0, 0], on.out)
        self.assertEqual(1, ne.count)
        self.assertEqual(2, ne.installs)

    def test_release_for_pid_visible_across_channels(self):
        oe, ne = M.Engine(), M.Engine()
        on = M.new_registry_hide(ne, M.RC_HIDE_PAGE, 0x1000, 0x7000, 0x44, 0)
        oo = M.old_registry_hide(oe, M.RC_HIDE_PAGE, 0x1000, 0x7000, 0x44, 0)
        self.assert_pair(oo, on, oe, ne)
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_HIDE,
                                  **hide_args(gpa=0x2000, va=0x8000, pid=0x55))
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_HIDE,
                                  **hide_args(gpa=0x2000, va=0x8000, pid=0x55))
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(1, ne.hide_release_for_pid(0x44))
        self.assertEqual(1, oe.hide_release_for_pid(0x44))
        self.assertEqual(state_snapshot(oe), state_snapshot(ne))
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_COUNT)
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_COUNT)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual(1, on.out[0])
        on = M.new_registry_hide(ne, M.RC_UNHIDE, 0x1000, 0, 0, 0)
        oo = M.old_registry_hide(oe, M.RC_UNHIDE, 0x1000, 0, 0, 0)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([0, M.HIDE_NOT_FOUND, 0, 0, 0, 0], on.out)
        self.assertEqual(M.REGCHAN_CALL_FAILED, on.reason)
        ne.hide_release_all()
        oe.hide_release_all()
        self.assertEqual(state_snapshot(oe), state_snapshot(ne))
        on = M.new_ioctl_hidepage(ne, 40, 64, M.IOCTL_HIDE_OP_STATS)
        oo = M.old_ioctl_hidepage(oe, 40, 64, M.IOCTL_HIDE_OP_STATS)
        self.assert_pair(oo, on, oe, ne)
        self.assertEqual([2, 2, 0, 0], on.out[:4])


# ---------------------------------------------------------------------------
# Source-level gate for the HIDEPAGE typed shared service (ARCH-04 M5 phase-2).
#
# Unlike the offline mirror above, this reads the REAL C sources and asserts
# the service/adapter contract by content anchors (function bodies and branch
# slices, never line numbers).  It fails closed on malformed/unparseable input
# and runs mutation self-tests against the real source text in memory, so a
# projection/info/mapping/BAD_REQ regression in the C files makes this script
# exit non-zero.  Pure source check: builds nothing, loads nothing, writes
# nothing.
# ---------------------------------------------------------------------------

SOURCE_ROOT = HERE.parents[2]
SOURCE_FILES = {
    "service_h": "YuanGuardHV/hv/common/yghv_hide_service.h",
    "service_c": "YuanGuardHV/hv/features/yghv_hide_service.c",
    "control_c": "YuanGuardHV/hv/control/control_device.c",
    "hide_adapter_c": "YuanGuardHV/hv/features/yghv_hide_adapter.c",
    "regchan_c": "YuanGuardHV/hv/features/yghv_regchan.c",
    "hide_h": "YuanGuardHV/hv/common/yghv_hide.h",
    "hide_c": "YuanGuardHV/hv/features/yghv_hide.c",
    "xpage_h": "YuanGuardHV/hv/common/yghv_xpage.h",
    "ioctl_h": "YuanGuardHV/hv/common/control_ioctl.h",
    "regchan_h": "YuanGuardHV/hv/common/yghv_regchan.h",
    "build_bat": "YuanGuardHV/build.bat",
}

EXPECTED_REQ_FIELDS = ["op", "reserved", "gpa", "va", "pid", "decoy"]
EXPECTED_RSP_FIELDS = [
    "ok", "reserved0", "why", "count", "zero_page", "last_risk",
    "xpage_last_stage", "installs", "restores", "failures", "live",
]
# OBS-A (type-width assertion): (type, name) pairs as they must appear in
# yghv_hide_service.h. Catches a field narrowed/expanded (e.g. gpa
# uint64_t->uint32_t) that the name-only check cannot see.
EXPECTED_REQ_TYPES = [
    ("uint32_t", "op"), ("uint32_t", "reserved"),
    ("uint64_t", "gpa"), ("uint64_t", "va"),
    ("uint64_t", "pid"), ("uint64_t", "decoy"),
]
EXPECTED_RSP_TYPES = [
    ("int32_t", "ok"), ("int32_t", "reserved0"),
    ("uint64_t", "why"), ("uint64_t", "count"),
    ("uint64_t", "zero_page"), ("uint64_t", "last_risk"),
    ("uint64_t", "xpage_last_stage"), ("uint64_t", "installs"),
    ("uint64_t", "restores"), ("uint64_t", "failures"),
    ("uint64_t", "live"),
]
EXPECTED_SVC_OPS = {
    "YGHV_HIDE_SVC_OP_HIDE": 0,
    "YGHV_HIDE_SVC_OP_UNHIDE": 1,
    "YGHV_HIDE_SVC_OP_STATS": 2,
    "YGHV_HIDE_SVC_OP_COUNT": 3,
}
EXPECTED_HIDE_REASONS = {
    "YGHV_HIDE_OK": 0, "YGHV_HIDE_IRQL": 1, "YGHV_HIDE_BAD_ARG": 2,
    "YGHV_HIDE_FULL": 3, "YGHV_HIDE_NOT_FOUND": 4, "YGHV_HIDE_SPLIT_FAIL": 5,
    "YGHV_HIDE_MAIN_FAIL": 6, "YGHV_HIDE_ALT_FAIL": 7,
    "YGHV_HIDE_VERIFY_FAIL": 8, "YGHV_HIDE_ZERO_FAIL": 9,
    "YGHV_HIDE_EXEC_RISK": 10, "YGHV_HIDE_NOT_READY": 11,
    "YGHV_HIDE_OWNER_GONE": 12, "YGHV_HIDE_IMAGE_PAGE": 13,
    "YGHV_HIDE_SHARED_PAGE": 14,
}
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
EXPECTED_HIDE_PROTOS = [
    "int yghv_hide_page(uint64_t gpa, uint64_t va, uint64_t pid, uint64_t decoy_spa_hint, uint64_t *why);",
    "int yghv_unhide_page(uint64_t gpa, uint64_t *why);",
    "uint64_t yghv_hide_count(void);",
    "uint64_t yghv_hide_zero_page(void);",
    "void yghv_hide_stats(uint64_t *installs, uint64_t *restores, uint64_t *failures, uint64_t *live);",
    "uint64_t yghv_hide_last_risk(void);",
]
EXPECTED_IOCTL_INFO = [
    "0", "6 * sizeof(UINT64)", "3 * sizeof(UINT64)",
    "4 * sizeof(UINT64)", "sizeof(UINT64)",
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


def _struct_fields(masked_text, struct_tag, types):
    m = re.search(r"typedef\s+struct\s+_" + re.escape(struct_tag) +
                  r"\s*\{(.*?)\}", masked_text, re.S)
    if not m:
        return None
    return re.findall(r"\b(?:" + types + r")\s+(\w+)\s*;", m.group(1))


def _struct_fields_with_types(masked_text, struct_tag, types):
    """OBS-A: return [(type, name), ...] so field TYPE widths can be asserted,
    not just field names. A `uint64_t` narrowed to `uint32_t` used to escape the
    name-only check (TEMP probe: yghv_hide_service.h gpa uint64_t->uint32_t)."""
    m = re.search(r"typedef\s+struct\s+_" + re.escape(struct_tag) +
                  r"\s*\{(.*?)\}", masked_text, re.S)
    if not m:
        return None
    return re.findall(r"\b(" + types + r")\s+(\w+)\s*;", m.group(1))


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
    assignment after a canonical one (TEMP probe: sreq.pid=in.decoy appended
    after the canonical sreq.pid=in.pid escaped). This variant requires each
    ASSIGNMENT-LIKE anchor (contains '=' or '->') to occur EXACTLY once, so an
    appended overwrite is a finding. Generic closing anchors such as 'break;'
    or '}' are legitimately repeated inside one case body and are only checked
    for order (they carry no field mapping, so they cannot smuggle a rebind)."""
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
        is_mapping = ('=' in needle) or ('->' in needle) or ('\u002e' in needle and '\u002e' in needle)
        if is_mapping and norm.find(nn, idx + len(nn)) >= 0:
            errors.append("%s: mapping anchor appears more than once: %s" % (label, needle))
            ok = False
        pos = idx + len(nn)
    return ok


# ---- headers: typed service + unchanged wire/engine contracts -------------
def _check_service_header(errors, masked_h):
    if _struct_fields(masked_h, "YGHV_HIDE_SVC_REQ",
                      "uint32_t|int32_t|uint64_t") != EXPECTED_REQ_FIELDS:
        errors.append("service.h: YGHV_HIDE_SVC_REQ field order must be %r" %
                      (EXPECTED_REQ_FIELDS,))
    if _struct_fields(masked_h, "YGHV_HIDE_SVC_RSP",
                      "uint32_t|int32_t|uint64_t") != EXPECTED_RSP_FIELDS:
        errors.append("service.h: YGHV_HIDE_SVC_RSP field order must be %r" %
                      (EXPECTED_RSP_FIELDS,))
    # OBS-A: also assert the TYPE WIDTH of each field, not just its name.
    req_typed = _struct_fields_with_types(masked_h, "YGHV_HIDE_SVC_REQ",
                                          "uint32_t|int32_t|uint64_t")
    if req_typed != EXPECTED_REQ_TYPES:
        errors.append("service.h: YGHV_HIDE_SVC_REQ field TYPE widths drifted: %r" %
                      (req_typed,))
    rsp_typed = _struct_fields_with_types(masked_h, "YGHV_HIDE_SVC_RSP",
                                          "uint32_t|int32_t|uint64_t")
    if rsp_typed != EXPECTED_RSP_TYPES:
        errors.append("service.h: YGHV_HIDE_SVC_RSP field TYPE widths drifted: %r" %
                      (rsp_typed,))
    ops = _enum_map(masked_h, "YGHV_HIDE_SVC_OP")
    if ops != EXPECTED_SVC_OPS:
        errors.append("service.h: SVC_OP enum drifted: %r" % (ops,))
    if not re.search(r"#define\s+YGHV_HIDE_SVC_BAD_REQ\s+\(\(int\)-1\)",
                     masked_h):
        errors.append("service.h: YGHV_HIDE_SVC_BAD_REQ must remain ((int)-1)")
    if not re.search(r"\bint\s+yghv_hide_svc_exec\s*\(\s*const\s+yghv_hide_svc_req_t\s*\*\s*req\s*,\s*yghv_hide_svc_rsp_t\s*\*\s*rsp\s*\)\s*;",
                     masked_h):
        errors.append("service.h: yghv_hide_svc_exec prototype drifted or missing")
    # The adapters include this header; it must not pull in engine declarations.
    if re.search(r'#include\s+"(?:common/)?(?:yghv_hide|yghv_xpage)\.h"', masked_h):
        errors.append("service.h: must not include the hide/xpage engine headers")


def _check_wire_contract(errors, sources):
    masked_ioctl = _mask_c(sources["ioctl_h"])
    masked_hide_h = _mask_c(sources["hide_h"])
    masked_xpage_h = _mask_c(sources["xpage_h"])
    masked_rc_h = _mask_c(sources["regchan_h"])

    for name, val in (("HIDE", 0), ("UNHIDE", 1), ("STATS", 2), ("COUNT", 3)):
        if not re.search(r"#define\s+YGHV_HIDE_OP_%s\s+%d\b" % (name, val),
                         masked_ioctl):
            errors.append("control_ioctl.h: YGHV_HIDE_OP_%s must remain %d" %
                          (name, val))
    if "YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83D, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)" \
            not in _ws(masked_ioctl):
        errors.append("control_ioctl.h: IOCTL_YGHV_HIDEPAGE code drifted")
    if _struct_fields(masked_ioctl, "YGHV_IOCTL_HIDEREQ", "ULONG_PTR|ULONG") != \
            ["op", "_pad", "gpa", "va", "decoy", "pid"]:
        errors.append("control_ioctl.h: yghv_ioctl_hidereq_t wire field order drifted")

    if _enum_map(masked_hide_h, "YGHV_HIDE_REASON") != EXPECTED_HIDE_REASONS:
        errors.append("yghv_hide.h: YGHV_HIDE_REASON enum values drifted")
    nh = _ws(masked_hide_h)
    for proto in EXPECTED_HIDE_PROTOS:
        if _ws(proto) not in nh:
            errors.append("yghv_hide.h: engine prototype drifted: " + proto)
    if "uint64_t yghv_xpage_last_stage(void);" not in _ws(masked_xpage_h):
        errors.append("yghv_xpage.h: yghv_xpage_last_stage prototype drifted")

    if _enum_map(masked_rc_h, "YGHV_REGCHAN_CMD") != EXPECTED_RC_CMDS:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_CMD enum values drifted")
    if _enum_map(masked_rc_h, "YGHV_REGCHAN_REASON") != EXPECTED_RC_REASONS:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_REASON enum values drifted")
    rq = _struct_fields(masked_rc_h, "YGHV_REGCHAN_REQ", "uint32_t|uint64_t")
    if rq != ["magic", "op", "arg0", "arg1", "arg2", "arg3"]:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_REQ layout drifted: %r" % (rq,))
    m = re.search(r"typedef\s+struct\s+_YGHV_REGCHAN_RSP\s*\{(.*?)\}\s*YGHV_REGCHAN_RSP\s*;",
                  masked_rc_h, re.S)
    rs = None if not m else re.findall(
        r"\b(?:uint32_t|uint64_t)\s+(\w+)(\[\d+\])?\s*;", m.group(1))
    rs = None if rs is None else [a + (b or "") for a, b in rs]
    if rs != ["magic", "reason", "out[6]"]:
        errors.append("yghv_regchan.h: YGHV_REGCHAN_RSP layout drifted: %r" % (rs,))
    if not re.search(r"#define\s+YGHV_REGCHAN_MAGIC\s+0x59474331u", masked_rc_h):
        errors.append("yghv_regchan.h: YGHV_REGCHAN_MAGIC drifted")


# ---- yghv_hide_service.c ---------------------------------------------------
def _check_service_impl(errors, masked_c):
    if re.search(r"\bstatic\b", masked_c):
        errors.append("service.c: service must stay stateless (static found)")
    for token in ("KeAreAllApcsDisabled", "ExAllocatePool", "ExAllocatePool2",
                  "ExAllocatePoolWithTag", "ExFreePool",
                  "ExAcquireResourceExclusiveLite", "ExAcquireResourceSharedLite",
                  "ExReleaseResourceLite", "MmAllocateContiguousMemory",
                  "MmFreeContiguousMemory", "Interlocked", "KeEnterCriticalRegion",
                  "KeLeaveCriticalRegion", "yghv_control_ioctl_authorized",
                  "SeSinglePrivilegeCheck", "SePrivilegeCheck", "switch"):
        if re.search(r"\b" + re.escape(token) + r"\b", masked_c):
            errors.append("service.c: forbidden token in thin facade: " + token)
    for inc in ('#include "common/yghv_hide_service.h"',
                '#include "common/yghv_hide.h"',
                '#include "common/yghv_xpage.h"'):
        if inc not in masked_c:
            errors.append("service.c: missing include: " + inc)

    body = _find_function(masked_c, "yghv_hide_svc_exec")
    if body is None:
        errors.append("service.c: yghv_hide_svc_exec definition not found")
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
        "if (rsp == NULL) return YGHV_HIDE_SVC_BAD_REQ;",
        "RtlZeroMemory(rsp, sizeof(*rsp));",
        "if (req == NULL) return YGHV_HIDE_SVC_BAD_REQ;",
    ])

    i_h = n.find("if (req->op == YGHV_HIDE_SVC_OP_HIDE) {")
    i_u = n.find("else if (req->op == YGHV_HIDE_SVC_OP_UNHIDE) {")
    i_s = n.find("else if (req->op == YGHV_HIDE_SVC_OP_STATS) {")
    i_c = n.find("else if (req->op == YGHV_HIDE_SVC_OP_COUNT) {")
    if not (0 <= i_h < i_u < i_s < i_c):
        errors.append("service.c: service op if/else chain missing or reordered")
        return
    h = n[i_h:i_u]
    u = n[i_u:i_s]
    s = n[i_s:i_c]
    c = n[i_c:]

    _check_seq(errors, "service.c HIDE", h, [
        "if (req->op == YGHV_HIDE_SVC_OP_HIDE) {",
        "uint64_t why = 0;",
        "int ok = yghv_hide_page(req->gpa, req->va, req->pid, req->decoy, &why);",
        "rsp->ok = (int32_t)ok;",
        "rsp->why = why;",
        "rsp->count = yghv_hide_count();",
        "rsp->zero_page = yghv_hide_zero_page();",
        "rsp->last_risk = yghv_hide_last_risk();",
        "rsp->xpage_last_stage = yghv_xpage_last_stage();",
        "return ok;",
    ])
    h_fields = set(re.findall(r"rsp->(\w+)\s*=", h))
    if h_fields != {"ok", "why", "count", "zero_page", "last_risk",
                    "xpage_last_stage"}:
        errors.append("service.c: HIDE response fields drifted: %r" % (h_fields,))
    for call in ("yghv_hide_page(", "yghv_hide_count(", "yghv_hide_zero_page(",
                 "yghv_hide_last_risk(", "yghv_xpage_last_stage("):
        if h.count(call) != 1:
            errors.append("service.c: HIDE must call %s exactly once" % call)

    _check_seq(errors, "service.c UNHIDE", u, [
        "else if (req->op == YGHV_HIDE_SVC_OP_UNHIDE) {",
        "uint64_t why = 0;",
        "int ok = yghv_unhide_page(req->gpa, &why);",
        "rsp->ok = (int32_t)ok;",
        "rsp->why = why;",
        "rsp->count = yghv_hide_count();",
        "return ok;",
    ])
    u_fields = set(re.findall(r"rsp->(\w+)\s*=", u))
    if u_fields != {"ok", "why", "count"}:
        errors.append("service.c: UNHIDE response fields drifted: %r" % (u_fields,))
    if u.count("yghv_hide_count(") != 1 or "yghv_hide_zero_page(" in u or \
            "yghv_hide_last_risk(" in u or "yghv_hide_stats(" in u:
        errors.append("service.c: UNHIDE must call only yghv_unhide_page and yghv_hide_count")

    _check_seq(errors, "service.c STATS", s, [
        "else if (req->op == YGHV_HIDE_SVC_OP_STATS) {",
        "uint64_t ins = 0, res = 0, fail = 0, live = 0;",
        "yghv_hide_stats(&ins, &res, &fail, &live);",
        "rsp->ok = 1;",
        "rsp->installs = ins;",
        "rsp->restores = res;",
        "rsp->failures = fail;",
        "rsp->live = live;",
        "return 1;",
    ])
    s_fields = set(re.findall(r"rsp->(\w+)\s*=", s))
    if s_fields != {"ok", "installs", "restores", "failures", "live"}:
        errors.append("service.c: STATS response fields drifted: %r" % (s_fields,))

    count_block = c[:c.find("return YGHV_HIDE_SVC_BAD_REQ;")] \
        if "return YGHV_HIDE_SVC_BAD_REQ;" in c else c
    _check_seq(errors, "service.c COUNT", count_block, [
        "else if (req->op == YGHV_HIDE_SVC_OP_COUNT) {",
        "rsp->ok = 1;",
        "rsp->count = yghv_hide_count();",
        "return 1;",
    ])
    c_fields = set(re.findall(r"rsp->(\w+)\s*=", count_block))
    if c_fields != {"ok", "count"}:
        errors.append("service.c: COUNT response fields drifted: %r" % (c_fields,))
    returns = re.findall(r"return [^;]+;", c)
    if not returns or returns[-1] != "return YGHV_HIDE_SVC_BAD_REQ;":
        errors.append("service.c: missing BAD_REQ fallthrough after COUNT")
    if c.count("yghv_hide_count(") != 1:
        errors.append("service.c: COUNT must call yghv_hide_count exactly once")


# ---- yghv_hide_adapter.c: yghv_ctl_op_hidepage (M6 slice B) ----------------
#
# The handler body was moved out of control/control_device.c.  control_device.c
# keeps only the include contract and the authorization gate; the body
# (projection, reply lengths, error codes) is checked in the adapter file,
# which must define it with non-static linkage and must never reach the hide
# engine directly: no engine call, no engine-owned state.
_HIDE_ENGINE_CALL_RE = re.compile(
    r"\byghv_hide_(?:page|unhide_page|count|zero_page|stats|last_risk|init|"
    r"release_all|teardown|release_for_pid)\s*\(")
_XPAGE_STAGE_CALL_RE = re.compile(r"\byghv_xpage_last_stage\s*\(")
# Engine-owned state: the record type, the capacity macro and the file-static
# globals of yghv_hide.c.  An adapter naming any of these bypassed the service.
_HIDE_ENGINE_STATE_RE = re.compile(
    r"\byghv_hide_rec_t\b|\bYGHV_HIDE_MAX_PAGES\b|"
    r"\bg_hide_(?:rec|count|zero_spa|zero_va|sink_spa|sink_va|lock|lock_ready|"
    r"installs|restores|failures|last_risk)\b")
_HIDE_ADAPTER_SIG_RE = re.compile(
    r"^[ \t]*NTSTATUS[ \t]+yghv_ctl_op_hidepage[ \t]*\([ \t]*yghv_ctl_req_t"
    r"[ \t]*\*[ \t]*r[ \t]*\)[ \t]*\{", re.M)


def _check_ioctl_adapter(errors, masked_ctrl, masked_adapter=None):
    # control_device.c: include contract + auth gate only.
    if re.search(r'#include\s+"(?:common/)?yghv_hide\.h"', masked_ctrl):
        errors.append("control_device.c: still includes yghv_hide.h directly")
    if not re.search(r'#include\s+"common/yghv_hide_service\.h"', masked_ctrl):
        errors.append("control_device.c: missing common/yghv_hide_service.h include")
    if _HIDE_ENGINE_CALL_RE.search(masked_ctrl):
        errors.append("control_device.c: direct hide engine call found")
    if _XPAGE_STAGE_CALL_RE.search(masked_ctrl):
        errors.append("control_device.c: direct yghv_xpage_last_stage call found")
    if _HIDE_ENGINE_STATE_RE.search(masked_ctrl):
        errors.append("control_device.c: direct engine state found")
    if "yghv_control_ioctl_authorized" not in masked_ctrl:
        errors.append("control_device.c: IOCTL auth gate missing")

    if masked_adapter is None:
        errors.append("yghv_hide_adapter.c: source missing from source set")
        body_src = masked_ctrl
        body_label = "control_device.c"
    else:
        for inc in ("#include <ntddk.h>", '#include "control_ioctl.h"',
                    '#include "common/yghv_hide_service.h"'):
            if inc not in masked_adapter:
                errors.append("yghv_hide_adapter.c: missing include " + inc)
        if re.search(r'#include\s+"(?:common/)?(?:yghv_hide|yghv_xpage)\.h"',
                     masked_adapter):
            errors.append("yghv_hide_adapter.c: includes an engine header directly")
        if _HIDE_ENGINE_CALL_RE.search(masked_adapter):
            errors.append("yghv_hide_adapter.c: direct hide engine call found")
        if _XPAGE_STAGE_CALL_RE.search(masked_adapter):
            errors.append("yghv_hide_adapter.c: direct yghv_xpage_last_stage call found")
        if _HIDE_ENGINE_STATE_RE.search(masked_adapter):
            errors.append("yghv_hide_adapter.c: direct engine state found")
        if not _HIDE_ADAPTER_SIG_RE.search(masked_adapter):
            errors.append("yghv_hide_adapter.c: yghv_ctl_op_hidepage must be "
                          "defined as non-static NTSTATUS yghv_ctl_op_hidepage("
                          "yghv_ctl_req_t *r)")
        body_src = masked_adapter
        body_label = "yghv_hide_adapter.c"

    body = _find_function(body_src, "yghv_ctl_op_hidepage")
    if body is None:
        errors.append(body_label + ": yghv_ctl_op_hidepage definition not found")
        return
    n = _ws(body)
    _check_seq(errors, "IOCTL top-level order", n, [
        "NTSTATUS status = STATUS_SUCCESS;",
        "if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;",
        "if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;",
        "RtlCopyMemory(&in, buf, sizeof(in));",
        "switch (in.op) {",
        "case YGHV_HIDE_OP_HIDE: {",
        "case YGHV_HIDE_OP_UNHIDE: {",
        "case YGHV_HIDE_OP_STATS: {",
        "case YGHV_HIDE_OP_COUNT: {",
        "default:",
        "r->info = info;",
        "return status;",
    ])
    status_assigns = re.findall(r"\bstatus\s*=\s*([A-Za-z0-9_]+)\s*;", n)
    if (status_assigns.count("STATUS_SUCCESS") != 1 or
            status_assigns.count("STATUS_INVALID_PARAMETER") != 5 or
            len(status_assigns) != 6):
        errors.append("IOCTL: status assignment shape drifted: %r" %
                      (status_assigns,))
    info_vals = [_ws(x) for x in
                 re.findall(r"(?<![->A-Za-z0-9_])info\s*=\s*([^;]+);", n)]
    if info_vals != EXPECTED_IOCTL_INFO:
        errors.append("IOCTL: info length constants drifted: %r" % (info_vals,))

    h = _slice_between(n, "case YGHV_HIDE_OP_HIDE: {", "case YGHV_HIDE_OP_UNHIDE: {")
    u = _slice_between(n, "case YGHV_HIDE_OP_UNHIDE: {", "case YGHV_HIDE_OP_STATS: {")
    s = _slice_between(n, "case YGHV_HIDE_OP_STATS: {", "case YGHV_HIDE_OP_COUNT: {")
    c = _slice_between(n, "case YGHV_HIDE_OP_COUNT: {", "default:")
    d = n[n.find("default:"):n.find("r->info = info;")] if "default:" in n else None
    for label, part in (("HIDE", h), ("UNHIDE", u), ("STATS", s),
                        ("COUNT", c), ("default", d)):
        if not part:
            errors.append("IOCTL: missing %s branch" % label)

    setup = [
        "yghv_hide_svc_req_t sreq;",
        "yghv_hide_svc_rsp_t srsp;",
        "int rc;",
        "RtlZeroMemory(&sreq, sizeof(sreq));",
    ]
    fail_closed = [
        "if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {",
        "status = STATUS_INVALID_PARAMETER;",
        "break;",
        "}",
    ]
    if h:
        _check_seq_unique(errors, "IOCTL HIDE projection", h, [
            "case YGHV_HIDE_OP_HIDE: {"] + setup + [
            "sreq.op = YGHV_HIDE_SVC_OP_HIDE;",
            "sreq.gpa = (uint64_t)in.gpa;",
            "sreq.va = (uint64_t)in.va;",
            "sreq.pid = (uint64_t)in.pid;",
            "sreq.decoy = (uint64_t)in.decoy;",
            "rc = yghv_hide_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = (UINT64)(uint32_t)srsp.ok;",
            "o[1] = srsp.why;",
            "o[2] = srsp.count;",
            "o[3] = srsp.zero_page;",
            "o[4] = srsp.last_risk;",
            "o[5] = srsp.xpage_last_stage;",
            "info = 6 * sizeof(UINT64);",
            "break;",
        ])
        slots = re.findall(r"\bo\[(\d+)\]\s*=", h)
        if slots != ["0", "1", "2", "3", "4", "5"]:
            errors.append("IOCTL HIDE: qword slots drifted: %r" % (slots,))
    if u:
        _check_seq_unique(errors, "IOCTL UNHIDE projection", u, [
            "case YGHV_HIDE_OP_UNHIDE: {"] + setup + [
            "sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;",
            "sreq.gpa = (uint64_t)in.gpa;",
            "rc = yghv_hide_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = (UINT64)(uint32_t)srsp.ok;",
            "o[1] = srsp.why;",
            "o[2] = srsp.count;",
            "info = 3 * sizeof(UINT64);",
            "break;",
        ])
        slots = re.findall(r"\bo\[(\d+)\]\s*=", u)
        if slots != ["0", "1", "2"]:
            errors.append("IOCTL UNHIDE: qword slots drifted: %r" % (slots,))
        for forbidden in ("srsp.zero_page", "srsp.last_risk", "srsp.xpage_last_stage",
                          "srsp.installs", "srsp.restores", "srsp.failures",
                          "srsp.live", "sreq.va", "sreq.pid", "sreq.decoy",
                          "YGHV_HIDE_SVC_OP_HIDE"):
            if forbidden in u:
                errors.append("IOCTL UNHIDE: exposes forbidden field/op " + forbidden)
    if s:
        _check_seq(errors, "IOCTL STATS projection", s, [
            "case YGHV_HIDE_OP_STATS: {"] + setup + [
            "sreq.op = YGHV_HIDE_SVC_OP_STATS;",
            "rc = yghv_hide_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = srsp.installs; o[1] = srsp.restores; o[2] = srsp.failures; o[3] = srsp.live;",
            "info = 4 * sizeof(UINT64);",
            "break;",
        ])
        slots = re.findall(r"\bo\[(\d+)\]\s*=", s)
        if slots != ["0", "1", "2", "3"]:
            errors.append("IOCTL STATS: qword slots drifted: %r" % (slots,))
        for forbidden in ("srsp.ok", "srsp.why", "srsp.count", "srsp.zero_page",
                          "srsp.last_risk", "srsp.xpage_last_stage",
                          "sreq.gpa", "sreq.va", "sreq.pid", "sreq.decoy"):
            if forbidden in s:
                errors.append("IOCTL STATS: exposes forbidden field " + forbidden)
    if c:
        _check_seq(errors, "IOCTL COUNT projection", c, [
            "case YGHV_HIDE_OP_COUNT: {"] + setup + [
            "sreq.op = YGHV_HIDE_SVC_OP_COUNT;",
            "rc = yghv_hide_svc_exec(&sreq, &srsp);",
        ] + fail_closed + [
            "o[0] = srsp.count;",
            "info = sizeof(UINT64);",
            "break;",
        ])
        slots = re.findall(r"\bo\[(\d+)\]\s*=", c)
        if slots != ["0"]:
            errors.append("IOCTL COUNT: qword slots drifted: %r" % (slots,))
        for forbidden in ("srsp.ok", "srsp.why", "srsp.zero_page", "srsp.last_risk",
                          "srsp.xpage_last_stage", "srsp.installs", "srsp.restores",
                          "srsp.failures", "srsp.live"):
            if forbidden in c:
                errors.append("IOCTL COUNT: exposes forbidden field " + forbidden)
    if d:
        _check_seq(errors, "IOCTL default", d, [
            "default:",
            "status = STATUS_INVALID_PARAMETER;",
            "break;",
        ])
        if "yghv_hide_svc_exec" in d or re.search(r"\bo\[\d+\]\s*=", d) or \
                re.search(r"(?<![->A-Za-z0-9_])info\s*=", d):
            errors.append("IOCTL default: must not call service or write outputs")


# ---- yghv_regchan.c: HIDE_PAGE / UNHIDE arms ------------------------------
def _check_registry_adapter(errors, masked_reg):
    if re.search(r'#include\s+"(?:common/)?yghv_hide\.h"', masked_reg):
        errors.append("yghv_regchan.c: still includes yghv_hide.h directly")
    if not re.search(r'#include\s+"common/yghv_hide_service\.h"', masked_reg):
        errors.append("yghv_regchan.c: missing common/yghv_hide_service.h include")
    if re.search(r"\byghv_hide_(?:page|unhide_page|count|zero_page|stats|last_risk|init|release_all|teardown|release_for_pid)\s*\(",
                 masked_reg):
        errors.append("yghv_regchan.c: direct hide engine call found")
    if re.search(r"\byghv_xpage_last_stage\s*\(", masked_reg):
        errors.append("yghv_regchan.c: direct yghv_xpage_last_stage call found")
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
    _check_seq(errors, "registry dispatch preamble", n, [
        "rsp->magic = YGHV_REGCHAN_MAGIC;",
        "rsp->reason = YGHV_REGCHAN_OK;",
        "switch (req->op) {",
        "case YGHV_RC_PING:",
        "case YGHV_RC_ETW_QUERY: {",
        "case YGHV_RC_ETW_APPLY: {",
        "case YGHV_RC_HIDE_PAGE: {",
        "case YGHV_RC_UNHIDE: {",
        "case YGHV_RC_APC_RUN: {",
        "default:",
    ])
    h = _slice_between(n, "case YGHV_RC_HIDE_PAGE: {", "case YGHV_RC_UNHIDE: {")
    u = _slice_between(n, "case YGHV_RC_UNHIDE: {", "case YGHV_RC_APC_RUN: {")
    d = n[n.find("default:"):] if "default:" in n else None
    if not h:
        errors.append("registry: HIDE_PAGE arm not found")
    if not u:
        errors.append("registry: UNHIDE arm not found")
    if not d:
        errors.append("registry: default arm not found")

    reg_setup = [
        "yghv_hide_svc_req_t sreq;",
        "yghv_hide_svc_rsp_t srsp;",
        "int rc;",
        "RtlZeroMemory(&sreq, sizeof(sreq));",
    ]
    reg_mapping = [
        "rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)",
        "? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;",
        "return STATUS_SUCCESS;",
    ]
    hide_forbidden = ("srsp.count", "srsp.zero_page", "srsp.last_risk",
                      "srsp.xpage_last_stage", "srsp.installs", "srsp.restores",
                      "srsp.failures", "srsp.live", "YGHV_REGCHAN_BAD_OP",
                      "g_rc_rejects")
    if h:
        _check_seq_unique(errors, "registry HIDE_PAGE", h, [
            "case YGHV_RC_HIDE_PAGE: {"] + reg_setup + [
            "sreq.op = YGHV_HIDE_SVC_OP_HIDE;",
            "sreq.gpa = req->arg0;",
            "sreq.va = req->arg1;",
            "sreq.pid = req->arg2;",
            "sreq.decoy = req->arg3;",
            "rc = yghv_hide_svc_exec(&sreq, &srsp);",
            "rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;",
            "rsp->out[1] = srsp.why;",
        ] + reg_mapping)
        slots = re.findall(r"rsp->out\[(\d+)\]\s*=", h)
        if slots != ["0", "1"]:
            errors.append("registry HIDE_PAGE: output slots drifted: %r" % (slots,))
        for forbidden in hide_forbidden:
            if forbidden in h:
                errors.append("registry HIDE_PAGE: forbidden field/mapping " + forbidden)
    if u:
        _check_seq_unique(errors, "registry UNHIDE", u, [
            "case YGHV_RC_UNHIDE: {"] + reg_setup + [
            "sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;",
            "sreq.gpa = req->arg0;",
            "rc = yghv_hide_svc_exec(&sreq, &srsp);",
            "rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;",
            "rsp->out[1] = srsp.why;",
        ] + reg_mapping)
        slots = re.findall(r"rsp->out\[(\d+)\]\s*=", u)
        if slots != ["0", "1"]:
            errors.append("registry UNHIDE: output slots drifted: %r" % (slots,))
        for forbidden in hide_forbidden + ("req->arg1", "req->arg2", "req->arg3",
                                            "sreq.va", "sreq.pid", "sreq.decoy"):
            if forbidden in u:
                errors.append("registry UNHIDE: forbidden field/mapping " + forbidden)
    if d:
        _check_seq(errors, "registry default", d, [
            "default:",
            "rsp->reason = YGHV_REGCHAN_BAD_OP;",
            "InterlockedIncrement64((volatile LONG64 *)&g_rc_rejects);",
            "return STATUS_INVALID_PARAMETER;",
        ])


# ---- yghv_hide.c: engine-owned lock / IRQL lifecycle must stay put --------
def _check_engine_gates(errors, masked_hide_c):
    hp = _find_function(masked_hide_c, "yghv_hide_page")
    up = _find_function(masked_hide_c, "yghv_unhide_page")
    if hp is None or up is None:
        errors.append("yghv_hide.c: yghv_hide_page / yghv_unhide_page not found")
        return
    nh = _ws(hp)
    nu = _ws(up)
    _check_seq(errors, "yghv_hide.c hide_page gates", nh, [
        "if (!g_hide_lock_ready) { if (why) *why = YGHV_HIDE_NOT_READY; return 0; }",
        "if (KeAreAllApcsDisabled()) { if (why) *why = YGHV_HIDE_IRQL; return 0; }",
        "ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);",
        "ok = yghv_hide_page_locked(gpa, va, pid, decoy_spa_hint, why);",
        "ExReleaseResourceLite(&g_hide_lock);",
        "return ok;",
    ])
    _check_seq(errors, "yghv_hide.c unhide_page gates", nu, [
        "if (!g_hide_lock_ready) { if (why) *why = YGHV_HIDE_NOT_READY; return 0; }",
        "if (KeAreAllApcsDisabled()) { if (why) *why = YGHV_HIDE_IRQL; return 0; }",
        "ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);",
        "ok = yghv_unhide_page_locked(gpa, why);",
        "ExReleaseResourceLite(&g_hide_lock);",
        "return ok;",
    ])
    for label, text in (("hide_page", nh), ("unhide_page", nu)):
        if text.count("ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);") != 1:
            errors.append("yghv_hide.c %s: must acquire the ERESOURCE exactly once" %
                          label)
        if text.count("ExReleaseResourceLite(&g_hide_lock);") != 1:
            errors.append("yghv_hide.c %s: must release the ERESOURCE exactly once" %
                          label)
        if text.count("if (KeAreAllApcsDisabled()) {") != 1:
            errors.append("yghv_hide.c %s: IRQL gate count drifted" % label)
        if text.count("if (!g_hide_lock_ready) {") != 1:
            errors.append("yghv_hide.c %s: lock-ready gate count drifted" % label)

    init_b = _find_function(masked_hide_c, "yghv_hide_init")
    tear_b = _find_function(masked_hide_c, "yghv_hide_teardown")
    if init_b is None or "ExInitializeResourceLite(&g_hide_lock);" not in _ws(init_b):
        errors.append("yghv_hide.c: yghv_hide_init no longer initialises the ERESOURCE")
    if tear_b is None:
        errors.append("yghv_hide.c: yghv_hide_teardown not found")
    else:
        _check_seq(errors, "yghv_hide.c teardown", _ws(tear_b), [
            "g_hide_lock_ready = 0;",
            "ExDeleteResourceLite(&g_hide_lock);",
        ])


def _check_build_list(errors, build_text):
    m = re.search(r'set\s+"HV_MODULES=([^"\r\n]+)"', build_text)
    if not m:
        errors.append("build.bat: HV_MODULES list not found")
        return
    tokens = m.group(1).split()
    for need in ("features/yghv_hide", "features/yghv_hide_service",
                 "features/yghv_etw", "features/yghv_etw_service"):
        if need not in tokens:
            errors.append("build.bat: HV_MODULES missing " + need)
    if "features/yghv_hide" in tokens and "features/yghv_hide_service" in tokens:
        if tokens.index("features/yghv_hide") > tokens.index("features/yghv_hide_service"):
            errors.append("build.bat: HV_MODULES order drifted (service after engine)")


def check_hide_sources(sources):
    """Return a list of findings for the supplied source texts."""
    errors = []
    masked_service_h = _mask_c(sources["service_h"])
    masked_service_c = _mask_c(sources["service_c"])
    masked_ctrl = _mask_c(sources["control_c"])
    masked_adapter = _mask_c(sources["hide_adapter_c"]) \
        if "hide_adapter_c" in sources else None
    masked_reg = _mask_c(sources["regchan_c"])
    masked_hide_c = _mask_c(sources["hide_c"])
    _check_service_header(errors, masked_service_h)
    _check_wire_contract(errors, sources)
    _check_service_impl(errors, masked_service_c)
    _check_ioctl_adapter(errors, masked_ctrl, masked_adapter)
    _check_registry_adapter(errors, masked_reg)
    _check_engine_gates(errors, masked_hide_c)
    _check_build_list(errors, sources["build_bat"])
    return errors


# Each mutation is applied to a copy of the REAL source text in memory; the gate
# must catch every one.  If an anchor disappears, that is itself a finding.
SOURCE_MUTATIONS = [
    # ---- service: projection order / request mapping / fail-closed ----------
    ("service HIDE count/zero_page projection swapped", "service_c",
     "        rsp->count = yghv_hide_count();\n        rsp->zero_page = yghv_hide_zero_page();\n",
     "        rsp->zero_page = yghv_hide_zero_page();\n        rsp->count = yghv_hide_count();\n"),
    ("service HIDE last_risk/xpage_last_stage projection swapped", "service_c",
     "        rsp->last_risk = yghv_hide_last_risk();\n        rsp->xpage_last_stage = yghv_xpage_last_stage();\n",
     "        rsp->xpage_last_stage = yghv_xpage_last_stage();\n        rsp->last_risk = yghv_hide_last_risk();\n"),
    ("service HIDE engine argument order va/pid swapped", "service_c",
     "int ok = yghv_hide_page(req->gpa, req->va, req->pid, req->decoy, &why);",
     "int ok = yghv_hide_page(req->gpa, req->pid, req->va, req->decoy, &why);"),
    ("service HIDE ok no longer the engine verdict", "service_c",
     "        int ok = yghv_hide_page(req->gpa, req->va, req->pid, req->decoy, &why);\n        rsp->ok = (int32_t)ok;\n        rsp->why = why;\n",
     "        int ok = yghv_hide_page(req->gpa, req->va, req->pid, req->decoy, &why);\n        rsp->ok = 1;\n        rsp->why = why;\n"),
    ("service HIDE why projected as constant zero", "service_c",
     "        rsp->ok = (int32_t)ok;\n        rsp->why = why;\n        rsp->count = yghv_hide_count();\n        rsp->zero_page = yghv_hide_zero_page();\n",
     "        rsp->ok = (int32_t)ok;\n        rsp->why = 0;\n        rsp->count = yghv_hide_count();\n        rsp->zero_page = yghv_hide_zero_page();\n"),
    ("service UNHIDE count projection dropped", "service_c",
     "        int ok = yghv_unhide_page(req->gpa, &why);\n        rsp->ok = (int32_t)ok;\n        rsp->why = why;\n        rsp->count = yghv_hide_count();\n        return ok;",
     "        int ok = yghv_unhide_page(req->gpa, &why);\n        rsp->ok = (int32_t)ok;\n        rsp->why = why;\n        return ok;"),
    ("service STATS installs/restores projection swapped", "service_c",
     "        rsp->installs = ins;\n        rsp->restores = res;",
     "        rsp->installs = res;\n        rsp->restores = ins;"),
    ("service STATS restores/failures projection swapped", "service_c",
     "        rsp->restores = res;\n        rsp->failures = fail;",
     "        rsp->restores = fail;\n        rsp->failures = res;"),
    ("service COUNT success changed to failure", "service_c",
     "        rsp->ok = 1;\n        rsp->count = yghv_hide_count();\n        return 1;\n    }\n    return YGHV_HIDE_SVC_BAD_REQ;",
     "        rsp->ok = 1;\n        rsp->count = yghv_hide_count();\n        return 0;\n    }\n    return YGHV_HIDE_SVC_BAD_REQ;"),
    ("service rsp zeroing removed", "service_c",
     "    RtlZeroMemory(rsp, sizeof(*rsp));\n",
     "    /* rsp zeroing removed */\n"),
    ("service BAD_REQ fallthrough returns success", "service_c",
     "    }\n    return YGHV_HIDE_SVC_BAD_REQ;\n}",
     "    }\n    return 1;\n}"),
    ("service NULL rsp no longer BAD_REQ", "service_c",
     "    if (rsp == NULL)\n        return YGHV_HIDE_SVC_BAD_REQ;\n",
     "    if (rsp == NULL)\n        return 0;\n"),
    ("service gains static state", "service_c",
     "int yghv_hide_svc_exec(const yghv_hide_svc_req_t *req, yghv_hide_svc_rsp_t *rsp) {",
     "static int g_hide_svc_cache = 0;\nint yghv_hide_svc_exec(const yghv_hide_svc_req_t *req, yghv_hide_svc_rsp_t *rsp) {"),

    # ---- IOCTL adapter: o slots / info / mapping / gates -------------------
    ("IOCTL HIDE o[2]/o[3] swapped", "hide_adapter_c",
     "        o[2] = srsp.count;\n        o[3] = srsp.zero_page;\n",
     "        o[2] = srsp.zero_page;\n        o[3] = srsp.count;\n"),
    ("IOCTL HIDE o[4]/o[5] swapped", "hide_adapter_c",
     "        o[4] = srsp.last_risk;\n        o[5] = srsp.xpage_last_stage;\n",
     "        o[4] = srsp.xpage_last_stage;\n        o[5] = srsp.last_risk;\n"),
    ("IOCTL HIDE o[0]/o[1] swapped", "hide_adapter_c",
     "        o[0] = (UINT64)(uint32_t)srsp.ok;\n        o[1] = srsp.why;\n        o[2] = srsp.count;\n        o[3] = srsp.zero_page;",
     "        o[0] = srsp.why;\n        o[1] = (UINT64)(uint32_t)srsp.ok;\n        o[2] = srsp.count;\n        o[3] = srsp.zero_page;"),
    ("IOCTL HIDE info constant drifted", "hide_adapter_c",
     "        o[5] = srsp.xpage_last_stage;\n        info = 6 * sizeof(UINT64);",
     "        o[5] = srsp.xpage_last_stage;\n        info = 5 * sizeof(UINT64);"),
    ("IOCTL UNHIDE info constant drifted", "hide_adapter_c",
     "        o[2] = srsp.count;\n        info = 3 * sizeof(UINT64);",
     "        o[2] = srsp.count;\n        info = 4 * sizeof(UINT64);"),
    ("IOCTL STATS info constant drifted", "hide_adapter_c",
     "        o[0] = srsp.installs; o[1] = srsp.restores; o[2] = srsp.failures; o[3] = srsp.live;\n        info = 4 * sizeof(UINT64);",
     "        o[0] = srsp.installs; o[1] = srsp.restores; o[2] = srsp.failures; o[3] = srsp.live;\n        info = 3 * sizeof(UINT64);"),
    ("IOCTL COUNT info constant drifted", "hide_adapter_c",
     "        o[0] = srsp.count;\n        info = sizeof(UINT64);",
     "        o[0] = srsp.count;\n        info = 2 * sizeof(UINT64);"),
    ("IOCTL HIDE decoy/pid positional copy", "hide_adapter_c",
     "        sreq.pid = (uint64_t)in.pid;\n        sreq.decoy = (uint64_t)in.decoy;\n",
     "        sreq.pid = (uint64_t)in.decoy;\n        sreq.decoy = (uint64_t)in.pid;\n"),
    ("IOCTL HIDE op mapped to UNHIDE", "hide_adapter_c",
     "        sreq.op = YGHV_HIDE_SVC_OP_HIDE;\n",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n"),
    ("IOCTL STATS restores/failures projection swapped", "hide_adapter_c",
     "        o[0] = srsp.installs; o[1] = srsp.restores; o[2] = srsp.failures; o[3] = srsp.live;",
     "        o[0] = srsp.installs; o[1] = srsp.failures; o[2] = srsp.restores; o[3] = srsp.live;"),
    ("IOCTL HIDE BAD_REQ fail-closed status weakened", "hide_adapter_c",
     "        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.ok;\n        o[1] = srsp.why;\n        o[2] = srsp.count;\n        o[3] = srsp.zero_page;",
     "        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_SUCCESS;\n            break;\n        }\n        o[0] = (UINT64)(uint32_t)srsp.ok;\n        o[1] = srsp.why;\n        o[2] = srsp.count;\n        o[3] = srsp.zero_page;"),
    ("IOCTL UNHIDE BAD_REQ guard dropped", "hide_adapter_c",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = (uint64_t)in.gpa;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {\n            status = STATUS_INVALID_PARAMETER;\n            break;\n        }\n",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = (uint64_t)in.gpa;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n"),
    ("IOCTL HIDE direct engine call reintroduced", "hide_adapter_c",
     "        rc = yghv_hide_svc_exec(&sreq, &srsp);\n        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {",
     "        rc = yghv_hide_page((uint64_t)in.gpa, (uint64_t)in.va, (uint64_t)in.pid, (uint64_t)in.decoy, 0);\n        if (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0) {"),
    ("IOCTL default mapped to success", "hide_adapter_c",
     "        o[0] = srsp.count;\n        info = sizeof(UINT64);\n        break;\n    }\n    default:\n        status = STATUS_INVALID_PARAMETER;\n        break;\n    }",
     "        o[0] = srsp.count;\n        info = sizeof(UINT64);\n        break;\n    }\n    default:\n        status = STATUS_SUCCESS;\n        break;\n    }"),
    ("IOCTL in_len/out_len gates weakened", "hide_adapter_c",
     "    if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;\n    if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;\n\n    RtlCopyMemory(&in, buf, sizeof(in));\n\n    /* ARCH-04 M5 phase-2: typed service; this handler only translates and projects. */",
     "    if (r->in_len < 4) return STATUS_BUFFER_TOO_SMALL;\n    if (r->out_len < 1 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;\n\n    RtlCopyMemory(&in, buf, sizeof(in));\n\n    /* ARCH-04 M5 phase-2: typed service; this handler only translates and projects. */"),
    # ---- M6 slice B: the handler now lives in features/yghv_hide_adapter.c --
    ("IOCTL adapter drops the typed-service include", "hide_adapter_c",
     '#include "common/yghv_hide_service.h"',
     '#include "common/yghv_hide.h"'),
    ("IOCTL adapter also includes the engine header", "hide_adapter_c",
     '#include "common/yghv_hide_service.h"\n',
     '#include "common/yghv_hide_service.h"\n#include "common/yghv_hide.h"\n'),
    ("IOCTL adapter linkage reverted to static", "hide_adapter_c",
     "\nNTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {",
     "\nstatic NTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {"),
    ("IOCTL adapter reaches engine record state", "hide_adapter_c",
     "    void *buf = r->buf;\n    yghv_ioctl_hidereq_t in;",
     "    yghv_hide_rec_t *engine_rec = 0;\n    void *buf = r->buf;\n    yghv_ioctl_hidereq_t in;"),
    ("IOCTL adapter reaches engine counter state", "hide_adapter_c",
     "    void *buf = r->buf;\n    yghv_ioctl_hidereq_t in;",
     "    extern volatile LONG g_hide_count;\n    void *buf = r->buf;\n    yghv_ioctl_hidereq_t in;"),
    ("IOCTL adapter reaches xpage stage directly", "hide_adapter_c",
     "        o[5] = srsp.xpage_last_stage;",
     "        o[5] = yghv_xpage_last_stage();"),

    # ---- registry adapter: out slots / arg mapping / reason mapping --------
    ("registry HIDE_PAGE out[0]/out[1] swapped", "regchan_c",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
     "        rsp->out[0] = srsp.why;\n        rsp->out[1] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
    ("registry HIDE_PAGE arg1/arg2 mapped to wrong fields", "regchan_c",
     "        sreq.gpa = req->arg0;\n        sreq.va = req->arg1;\n        sreq.pid = req->arg2;\n        sreq.decoy = req->arg3;\n",
     "        sreq.gpa = req->arg0;\n        sreq.va = req->arg2;\n        sreq.pid = req->arg1;\n        sreq.decoy = req->arg3;\n"),
    ("registry HIDE_PAGE OK/CALL_FAILED mapping inverted", "regchan_c",
     "                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
     "                          ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
    ("registry HIDE_PAGE failure mapped to BAD_OP", "regchan_c",
     "                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
     "                          ? YGHV_REGCHAN_BAD_OP : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
    ("registry HIDE_PAGE BAD_REQ guard dropped", "regchan_c",
     "        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
     "        rsp->reason = (srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
    ("registry HIDE_PAGE exposes count as out[2]", "regchan_c",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n        rsp->out[2] = srsp.count;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
    ("registry HIDE_PAGE out[1] exposes zero_page", "regchan_c",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
     "        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.zero_page;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
    ("registry HIDE_PAGE sreq not zeroed", "regchan_c",
     "        int rc;\n        RtlZeroMemory(&sreq, sizeof(sreq));\n        sreq.op = YGHV_HIDE_SVC_OP_HIDE;",
     "        int rc;\n        sreq.op = YGHV_HIDE_SVC_OP_HIDE;"),
    ("registry HIDE_PAGE direct engine call reintroduced", "regchan_c",
     "        sreq.decoy = req->arg3;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n",
     "        sreq.decoy = req->arg3;\n        rc = yghv_hide_page(req->arg0, req->arg1, req->arg2, req->arg3, 0);\n"),
    ("registry UNHIDE uses arg1 instead of arg0", "regchan_c",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = req->arg0;\n",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = req->arg1;\n"),
    ("registry UNHIDE out[1] mapped to count", "regchan_c",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = req->arg0;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = req->arg0;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.count;\n"),
    ("registry UNHIDE OK/CALL_FAILED mapping inverted", "regchan_c",
     "                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_APC_RUN: {",
     "                          ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_APC_RUN: {"),
    ("registry UNHIDE BAD_REQ guard dropped", "regchan_c",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = req->arg0;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n        rsp->reason = (rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0 || srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n",
     "        sreq.op = YGHV_HIDE_SVC_OP_UNHIDE;\n        sreq.gpa = req->arg0;\n        rc = yghv_hide_svc_exec(&sreq, &srsp);\n        rsp->out[0] = (uint64_t)(uint32_t)srsp.ok;\n        rsp->out[1] = srsp.why;\n        rsp->reason = (srsp.ok == 0)\n                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n"),
    ("registry default mapped to CALL_FAILED", "regchan_c",
     "    default:\n        rsp->reason = YGHV_REGCHAN_BAD_OP;",
     "    default:\n        rsp->reason = YGHV_REGCHAN_CALL_FAILED;"),

    # ---- engine gates (must stay in yghv_hide.c) ---------------------------
    ("yghv_hide.c hide_page IRQL gate removed", "hide_c",
     "    if (KeAreAllApcsDisabled()) {\n        if (why) *why = YGHV_HIDE_IRQL;\n        return 0;\n    }",
     "    if (0) {\n        if (why) *why = YGHV_HIDE_IRQL;\n        return 0;\n    }"),
    ("yghv_hide.c hide_page ERESOURCE acquire removed", "hide_c",
     "    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);\n    ok = yghv_hide_page_locked(gpa, va, pid, decoy_spa_hint, why);",
     "    ok = yghv_hide_page_locked(gpa, va, pid, decoy_spa_hint, why);"),
    ("yghv_hide.c unhide_page IRQL gate removed", "hide_c",
     "    if (KeAreAllApcsDisabled()) {\n        if (why) *why = YGHV_HIDE_IRQL;\n        return 0;\n    }\n    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);\n    ok = yghv_unhide_page_locked(gpa, why);",
     "    if (0) {\n        if (why) *why = YGHV_HIDE_IRQL;\n        return 0;\n    }\n    ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);\n    ok = yghv_unhide_page_locked(gpa, why);"),
    ("yghv_hide.c teardown no longer deletes the ERESOURCE", "hide_c",
     "    g_hide_lock_ready = 0;\n    ExDeleteResourceLite(&g_hide_lock);",
     "    g_hide_lock_ready = 0;"),

    # ---- headers / build list: ABI and module inclusion --------------------
    ("control_ioctl.h HIDE_OP_STATS value drifted", "ioctl_h",
     "#define YGHV_HIDE_OP_STATS  2",
     "#define YGHV_HIDE_OP_STATS  4"),
    ("yghv_regchan.h HIDE_PAGE cmd value drifted", "regchan_h",
     "YGHV_RC_HIDE_PAGE  = 3,",
     "YGHV_RC_HIDE_PAGE  = 7,"),
    ("yghv_hide.h HIDE_EXEC_RISK reason value drifted", "hide_h",
     "    YGHV_HIDE_EXEC_RISK     = 10,",
     "    YGHV_HIDE_EXEC_RISK     = 11,"),
    ("YGHV_HIDE_SVC_BAD_REQ no longer -1", "service_h",
     "#define YGHV_HIDE_SVC_BAD_REQ ((int)-1)",
     "#define YGHV_HIDE_SVC_BAD_REQ ((int)0)"),
    ("build.bat HV_MODULES drops hide service", "build_bat",
     "features/yghv_hide features/yghv_hide_service features/yghv_regchan",
     "features/yghv_hide features/yghv_regchan"),
]


def load_hide_sources(root=None):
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
        if not check_hide_sources(mutated):
            errors.append("negative self-test NOT caught: " + name)
    return errors


def run_source_gate(root=None):
    try:
        sources = load_hide_sources(root)
    except Exception as exc:  # missing/unreadable source must fail closed
        return ["cannot read real C sources: %r" % (exc,)]
    errors = check_hide_sources(sources)
    errors.extend(check_source_mutations(sources))
    return errors


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if "--check-source" in args:
        errors = run_source_gate()
        if errors:
            for e in errors:
                print("[FAIL] " + e)
            print("[FAIL] HIDE typed service source gate: %d finding(s)" %
                  len(errors))
            return 1
        print("[PASS] HIDE typed service source gate: real C service/adapters "
              "projection, info, reason, mapping, fail-closed, engine lock/IRQL "
              "and %d mutations all hold" % len(SOURCE_MUTATIONS))
        return 0
    unittest.main(argv=[sys.argv[0]] + args)
    return 0


class SourceGateTests(unittest.TestCase):
    def test_real_c_sources_pass_gate(self):
        sources = load_hide_sources()
        self.assertEqual([], check_hide_sources(sources))

    def test_negative_selftests_catch_c_source_mutations(self):
        sources = load_hide_sources()
        self.assertEqual([], check_source_mutations(sources))

    def test_real_c_drift_mutations_produce_findings(self):
        # The three required negative controls, applied to in-memory copies of
        # the real C: swap two o slots, drift an info constant, break a mapping.
        sources = load_hide_sources()
        controls = [
            ("hide_adapter_c",
             "        o[4] = srsp.last_risk;\n        o[5] = srsp.xpage_last_stage;\n",
             "        o[4] = srsp.xpage_last_stage;\n        o[5] = srsp.last_risk;\n"),
            ("hide_adapter_c",
             "        o[5] = srsp.xpage_last_stage;\n        info = 6 * sizeof(UINT64);",
             "        o[5] = srsp.xpage_last_stage;\n        info = 5 * sizeof(UINT64);"),
            ("regchan_c",
             "                          ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {",
             "                          ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;\n        return STATUS_SUCCESS;\n    }\n\n    case YGHV_RC_UNHIDE: {"),
        ]
        for key, old, new in controls:
            mutated = dict(sources)
            self.assertIn(old, sources[key])
            mutated[key] = sources[key].replace(old, new, 1)
            self.assertNotEqual([], check_hide_sources(mutated))

    def test_ioctl_body_is_checked_in_the_adapter_file(self):
        # M6 slice B: the handler body is verified in features/yghv_hide_adapter.c
        # and nowhere else; control_device.c is only checked for include/auth.
        sources = load_hide_sources()
        adapter = sources["hide_adapter_c"]
        self.assertIn("NTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {",
                      adapter)
        self.assertNotIn("static NTSTATUS yghv_ctl_op_hidepage(", adapter)
        # The body source selection is the adapter: breaking a projection there
        # is a finding even when control_device.c is untouched.
        mutated = dict(sources)
        mutated["hide_adapter_c"] = adapter.replace(
            "        o[2] = srsp.count;\n        o[3] = srsp.zero_page;\n",
            "        o[2] = srsp.zero_page;\n        o[3] = srsp.count;\n", 1)
        self.assertNotEqual(adapter, mutated["hide_adapter_c"])
        self.assertNotEqual([], check_hide_sources(mutated))

    def test_missing_adapter_source_fails_the_gate(self):
        sources = load_hide_sources()
        mutated = dict(sources)
        del mutated["hide_adapter_c"]
        findings = check_hide_sources(mutated)
        self.assertIn("yghv_hide_adapter.c: source missing from source set",
                      findings)

    def test_adapter_static_or_engine_state_is_rejected(self):
        sources = load_hide_sources()
        adapter = sources["hide_adapter_c"]
        cases = [
            ("\nNTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {",
             "\nstatic NTSTATUS yghv_ctl_op_hidepage(yghv_ctl_req_t *r) {",
             "yghv_hide_adapter.c: yghv_ctl_op_hidepage must be defined as non-static"),
            ("    void *buf = r->buf;",
             "    yghv_hide_rec_t *engine_rec = 0;\n    void *buf = r->buf;",
             "yghv_hide_adapter.c: direct engine state found"),
            ("        rc = yghv_hide_svc_exec(&sreq, &srsp);",
             "        rc = yghv_hide_page(0, 0, 0, 0, 0);",
             "yghv_hide_adapter.c: direct hide engine call found"),
        ]
        for old, new, expected in cases:
            with self.subTest(expected=expected):
                self.assertIn(old, adapter)
                mutated = dict(sources)
                mutated["hide_adapter_c"] = adapter.replace(old, new, 1)
                findings = check_hide_sources(mutated)
                self.assertIn(expected, " | ".join(findings))


if __name__ == "__main__":
    sys.exit(main())
