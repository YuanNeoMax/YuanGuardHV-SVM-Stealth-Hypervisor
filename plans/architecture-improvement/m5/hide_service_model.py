#!/usr/bin/env python3
"""Offline parity model for the ARCH-04 M5 phase-2 HIDEPAGE typed shared service.

This is a hand-written behavioural mirror of the hide engine (yghv_hide.c), the
typed service (yghv_hide_service.c) and the legacy/typed adapter projections
(features/yghv_hide_adapter.c yghv_ctl_op_hidepage, yghv_regchan.c HIDE_PAGE/UNHIDE).
It is not a compile-time proof: it exercises the same state machine and qword
layouts in pure Python so old and new paths can be compared step by step
without a driver, a build or a test machine.

Fault injection points mirror the engine's real decisions: lock readiness,
KeAreAllApcsDisabled (IRQL) gate, image-owner and section-backed guards, the
executability grade, zero-frame allocation, decoy ownership, record-table
fullness, the 2MB split, both table remaps, read-back verification and the
restore fallback on an alt-table failure.  All state is per-Engine so two
engines driven by identical fake kernel behaviour can be compared after every
step.

NPT_4K_PAGE_FLAGS / YGHV_HIDE_RO_FLAGS below are mock low-12-bit attribute
values; only their identity as flags is modelled, never real hardware bits.
"""
from dataclasses import dataclass
from typing import Dict, List, Optional, Tuple

# ---- NTSTATUS values (32-bit) -------------------------------------------
STATUS_SUCCESS = 0x00000000
STATUS_BUFFER_TOO_SMALL = 0xC0000023
STATUS_INVALID_PARAMETER = 0xC000000D

MASK32 = 0xFFFFFFFF
MASK64 = 0xFFFFFFFFFFFFFFFF

# ---- yghv_hide_reason_t (yghv_hide.h) ------------------------------------
HIDE_OK = 0
HIDE_IRQL = 1
HIDE_BAD_ARG = 2
HIDE_FULL = 3
HIDE_NOT_FOUND = 4
HIDE_SPLIT_FAIL = 5
HIDE_MAIN_FAIL = 6
HIDE_ALT_FAIL = 7
HIDE_VERIFY_FAIL = 8
HIDE_ZERO_FAIL = 9
HIDE_EXEC_RISK = 10
HIDE_NOT_READY = 11
HIDE_OWNER_GONE = 12
HIDE_IMAGE_PAGE = 13
HIDE_SHARED_PAGE = 14

# ---- yghv_xpage_risk_t (yghv_xpage.h) ------------------------------------
XPAGE_SAFE = 0
XPAGE_NEIGHBOUR = 1
XPAGE_EXECUTABLE = 2
XPAGE_UNKNOWN = 3
XPAGE_OWNER_GONE = 4
XPAGE_SHARED = 5

XP_IMG_OUTSIDE = 0
XP_IMG_INSIDE = 1
XP_IMG_UNKNOWN = -1

# ---- yghv_hide_svc_op_t / BAD_REQ (yghv_hide_service.h) ------------------
SVC_OP_HIDE = 0
SVC_OP_UNHIDE = 1
SVC_OP_STATS = 2
SVC_OP_COUNT = 3
SVC_BAD_REQ = -1

# ---- wire constants -------------------------------------------------------
IOCTL_HIDE_OP_HIDE = 0
IOCTL_HIDE_OP_UNHIDE = 1
IOCTL_HIDE_OP_STATS = 2
IOCTL_HIDE_OP_COUNT = 3
IOCTL_HIDE_MIN_IN = 40     # sizeof(yghv_ioctl_hidereq_t)
IOCTL_HIDE_MIN_OUT = 64    # 8 * sizeof(UINT64), for every op incl. COUNT

RC_PING = 0
RC_ETW_QUERY = 1
RC_ETW_APPLY = 2
RC_HIDE_PAGE = 3
RC_UNHIDE = 4
RC_APC_RUN = 5

REGCHAN_MAGIC = 0x59474331
REGCHAN_OK = 0
REGCHAN_BAD_OP = 4
REGCHAN_CALL_FAILED = 6
REGCHAN_REQUESTS_SIZE = 40
REGCHAN_REPLY_SIZE = 56

# ---- mock engine / xpage values ------------------------------------------
YGHV_HIDE_MAX_PAGES = 32
NPT_4K_PAGE_FLAGS = 0x007
YGHV_HIDE_RO_FLAGS = 0x003      # NPT_4K_PAGE_FLAGS & ~NPT_PERM_WRITABLE (mock)
ZERO_SPA = 0x0000000000A00000   # page-aligned mock zero frame
ZERO_VA = 0xFFFF8000000A0000
DECOY_SPA = 0x0000000000D00000
XPAGE_LAST_STAGE = 3            # 0 none, 1 zero page, 2 leaf unreadable, 3 image


def u32(value: int) -> int:
    return value & MASK32


def u64(value: int) -> int:
    return value & MASK64


def to_i32(value: int) -> int:
    """C x64 MSVC/clang-cl (int) conversion: keep low 32 bits, signed."""
    low = value & MASK32
    return low - 0x100000000 if low & 0x80000000 else low


@dataclass
class Rec:
    """Mirror of yghv_hide_rec_t."""
    gpa: int = 0
    had_page: int = 0
    orig_spa: int = 0
    orig_entry: int = 0
    pid: int = 0


@dataclass
class SvcReq:
    """Mirror of yghv_hide_svc_req_t."""
    op: int
    reserved: int = 0
    gpa: int = 0
    va: int = 0
    pid: int = 0
    decoy: int = 0


@dataclass
class SvcRsp:
    """Mirror of yghv_hide_svc_rsp_t."""
    ok: int = 0
    reserved0: int = 0
    why: int = 0
    count: int = 0
    zero_page: int = 0
    last_risk: int = 0
    xpage_last_stage: int = 0
    installs: int = 0
    restores: int = 0
    failures: int = 0
    live: int = 0


class Engine:
    """Mirror of the hide engine state machine in yghv_hide.c."""

    def __init__(self, ready: bool = True, irql: bool = False,
                 alloc_ok: bool = True, alloc_spa: int = ZERO_SPA,
                 view_ok: bool = True, owned_frames=None,
                 max_pages: int = YGHV_HIDE_MAX_PAGES,
                 grade=XPAGE_SAFE, image_owner=XP_IMG_OUTSIDE,
                 section_backed=0, split_ok=True,
                 remap_flags_plan=None, remap_plan=None,
                 page_entries=None, xpage_stage: int = XPAGE_LAST_STAGE):
        self.ready = ready
        self.irql = irql
        self.alloc_ok = alloc_ok
        self.alloc_spa = alloc_spa
        self.view_ok = view_ok
        self.owned_frames = set(owned_frames or [])
        self.grade = grade
        self.image_owner = image_owner
        self.section_backed = section_backed
        self.split_ok = split_ok
        self.remap_flags_plan = list(remap_flags_plan or [])
        self.remap_plan = list(remap_plan or [])
        self.page_entries = dict(page_entries or [])
        self.xpage_stage = xpage_stage

        self.records: List[Rec] = [Rec() for _ in range(max_pages)]
        self.count = 0
        self.zero_spa = 0
        self.zero_va = 0
        self.installs = 0
        self.restores = 0
        self.failures = 0
        self.last_risk = 0xFFFFFFFF
        self.entries: Dict[Tuple[int, int], int] = {}

        # Observable traces: public API calls, in order, as the adapters made them.
        self.calls: List[Tuple] = []
        self.zero_attempts = 0
        self.grade_calls: List[Tuple[int, int, int]] = []
        self.image_owner_calls: List[Tuple[int, int, int]] = []
        self.section_backed_calls: List[Tuple[int, int, int]] = []
        self.split_calls: List[int] = []
        self.remap_flags_calls: List[Tuple[int, int, int, int]] = []
        self.remap_calls: List[Tuple[int, int, int, Optional[int]]] = []
        self.read_calls: List[Tuple[int, int]] = []
        self.owned_checks: List[Tuple[int, int, bool]] = []
        self.lock_acquires = 0
        self.lock_depth = 0
        self.max_lock_depth = 0

    # ---- NPT mock --------------------------------------------------------
    def _orig_entry(self, page: int) -> int:
        return self.page_entries.get(page, (page & ~0xFFF) | NPT_4K_PAGE_FLAGS)

    def _read_entry(self, page: int, table: int) -> int:
        self.read_calls.append((page, table))
        return self.entries.get((page, table), self._orig_entry(page))

    def _next(self, plan: List[str], n: int) -> str:
        return plan[n - 1] if n - 1 < len(plan) else "ok"

    def _remap_flags(self, page: int, spa: int, table: int, flags: int) -> bool:
        self.remap_flags_calls.append((page, spa, table, flags))
        outcome = self._next(self.remap_flags_plan, len(self.remap_flags_calls))
        if outcome == "fail":
            return False
        if outcome == "lie":
            return True
        self.entries[(page, table)] = (spa & ~0xFFF) | (flags & 0xFFF)
        return True

    def _remap(self, page: int, spa: int, table: int,
               flags: Optional[int] = None) -> bool:
        self.remap_calls.append((page, spa, table, flags))
        outcome = self._next(self.remap_plan, len(self.remap_calls))
        if outcome == "fail":
            return False
        if outcome == "lie":
            return True
        fl = NPT_4K_PAGE_FLAGS if flags is None else flags
        self.entries[(page, table)] = (spa & ~0xFFF) | (fl & 0xFFF)
        return True

    # ---- lock mock (ERESOURCE) -------------------------------------------
    def _acquire(self) -> None:
        self.lock_acquires += 1
        self.lock_depth += 1
        if self.lock_depth > self.max_lock_depth:
            self.max_lock_depth = self.lock_depth

    def _release(self) -> None:
        self.lock_depth -= 1

    # ---- static helpers in yghv_hide.c -----------------------------------
    def _find(self, page: int) -> Optional[Rec]:
        for rec in self.records:
            if rec.had_page and rec.gpa == page:
                return rec
        return None

    def _free_slot(self) -> Optional[Rec]:
        for rec in self.records:
            if not rec.had_page:
                return rec
        return None

    # yghv_hide_zero_page_get (called only with the module lock held)
    def _zero_page_get(self) -> bool:
        self.zero_attempts += 1
        if self.zero_spa != 0:
            return True
        if not self.alloc_ok:
            self.failures += 1
            return False
        spa = self.alloc_spa & ~0xFFF
        if spa == 0:
            self.failures += 1
            return False
        if not self.view_ok:
            self.failures += 1
            return False
        self.zero_va = ZERO_VA
        self.zero_spa = spa
        return True

    # yghv_hide_page_locked (body assumes the lock is held)
    def _hide_page_locked(self, gpa: int, va: int, pid: int, decoy_spa_hint: int):
        page = gpa & ~0xFFF

        if page == 0:
            return 0, HIDE_BAD_ARG
        if pid == 0 or pid == 4:
            return 0, HIDE_BAD_ARG
        if self._find(page) is not None:
            return 1, HIDE_OK
        if not self._zero_page_get():
            return 0, HIDE_ZERO_FAIL
        zero_spa = self.zero_spa
        if decoy_spa_hint != 0:
            hint = decoy_spa_hint & ~0xFFF
            owned = hint in self.owned_frames
            self.owned_checks.append((decoy_spa_hint, hint, owned))
            if hint == 0 or not owned:
                return 0, HIDE_ZERO_FAIL
            zero_spa = hint
        rec = self._free_slot()
        if rec is None:
            return 0, HIDE_FULL

        # 0. would a fetch land in this page?  Decided before any write.
        self.grade_calls.append((page, pid, va))
        risk = self.grade(page, pid, va) if callable(self.grade) else self.grade
        self.last_risk = u64(risk)
        if risk != XPAGE_SAFE:
            self.failures += 1
            if risk == XPAGE_SHARED:
                return 0, HIDE_SHARED_PAGE
            if risk == XPAGE_OWNER_GONE:
                return 0, HIDE_OWNER_GONE
            return 0, HIDE_EXEC_RISK

        # 1. split first: a write to a large entry has 2MB granularity.
        self.split_calls.append(page)
        split_ok = self.split_ok(page) if callable(self.split_ok) else self.split_ok
        if not split_ok:
            self.failures += 1
            return 0, HIDE_SPLIT_FAIL

        # 2. record what is there before changing it.
        orig_entry = self._read_entry(page, 0)
        orig_spa = orig_entry & ~0xFFF
        rec.gpa = page
        rec.pid = pid
        rec.orig_spa = orig_spa
        rec.orig_entry = orig_entry

        # 3. main table.
        if not self._remap_flags(page, zero_spa, 0, YGHV_HIDE_RO_FLAGS):
            self.failures += 1
            return 0, HIDE_MAIN_FAIL

        # 4. alt table; on failure put the main table back.
        if not self._remap_flags(page, zero_spa, 1, YGHV_HIDE_RO_FLAGS):
            self._remap(page, orig_spa, 0, None)
            self.failures += 1
            return 0, HIDE_ALT_FAIL

        # 5. read both back: the measurement, not the return code.
        main_now = self._read_entry(page, 0) & ~0xFFF
        alt_now = self._read_entry(page, 1) & ~0xFFF
        if main_now != zero_spa or alt_now != zero_spa:
            self._remap(page, orig_spa, 0, None)
            self._remap(page, orig_spa, 1, None)
            self.failures += 1
            return 0, HIDE_VERIFY_FAIL

        # Publish the slot only once both tables agree.
        rec.had_page = 1
        self.count += 1
        self.installs += 1
        return 1, HIDE_OK

    # yghv_unhide_page_locked (body assumes the lock is held)
    def _unhide_page_locked(self, gpa: int):
        page = gpa & ~0xFFF
        rec = self._find(page)
        if rec is None:
            return 0, HIDE_NOT_FOUND
        orig_flags = rec.orig_entry & 0xFFF
        if orig_flags == 0:
            orig_flags = NPT_4K_PAGE_FLAGS
        if not self._remap_flags(page, rec.orig_spa, 0, orig_flags):
            return 0, HIDE_MAIN_FAIL
        if not self._remap_flags(page, rec.orig_spa, 1, orig_flags):
            return 0, HIDE_ALT_FAIL
        main_now = self._read_entry(page, 0) & ~0xFFF
        alt_now = self._read_entry(page, 1) & ~0xFFF
        if main_now != rec.orig_spa or alt_now != rec.orig_spa:
            return 0, HIDE_VERIFY_FAIL
        rec.had_page = 0
        self.count -= 1
        self.restores += 1
        return 1, HIDE_OK

    # ---- public engine API (yghv_hide.h); traced in call order -----------
    def hide_page(self, gpa: int, va: int, pid: int, decoy: int):
        gpa, va, pid, decoy = u64(gpa), u64(va), u64(pid), u64(decoy)
        self.calls.append(("yghv_hide_page", gpa, va, pid, decoy))
        if not self.ready:
            return 0, HIDE_NOT_READY
        if self.irql:
            return 0, HIDE_IRQL
        if pid != 0 and va != 0:
            own = (self.image_owner(pid, va) if callable(self.image_owner)
                   else self.image_owner)
            self.image_owner_calls.append((pid, va, own))
            if own == XP_IMG_INSIDE:
                self.failures += 1
                return 0, HIDE_IMAGE_PAGE
        if pid != 0 and va != 0:
            backed = (self.section_backed(pid, va) if callable(self.section_backed)
                      else self.section_backed)
            self.section_backed_calls.append((pid, va, backed))
            if backed == 1:
                self.failures += 1
                return 0, HIDE_SHARED_PAGE
        self._acquire()
        ok, why = self._hide_page_locked(gpa, va, pid, decoy)
        self._release()
        return ok, why

    def unhide_page(self, gpa: int):
        gpa = u64(gpa)
        self.calls.append(("yghv_unhide_page", gpa))
        if not self.ready:
            return 0, HIDE_NOT_READY
        if self.irql:
            return 0, HIDE_IRQL
        self._acquire()
        ok, why = self._unhide_page_locked(gpa)
        self._release()
        return ok, why

    def hide_count(self) -> int:
        self.calls.append(("yghv_hide_count",))
        return self.count & MASK64

    def hide_zero_page(self) -> int:
        self.calls.append(("yghv_hide_zero_page",))
        return self.zero_spa & MASK64

    def hide_last_risk(self) -> int:
        self.calls.append(("yghv_hide_last_risk",))
        return self.last_risk & MASK64

    def hide_stats(self):
        self.calls.append(("yghv_hide_stats",))
        return (self.installs & MASK64, self.restores & MASK64,
                self.failures & MASK64, self.count & MASK64)

    def hide_xpage_last_stage(self) -> int:
        self.calls.append(("yghv_xpage_last_stage",))
        return self.xpage_stage & MASK64

    def hide_init(self) -> None:
        if not self.ready:
            self.ready = True

    def hide_release_for_pid(self, pid: int) -> int:
        pid = u64(pid)
        if pid == 0:
            return 0
        if self.irql:
            return 0
        if not self.ready:
            return 0
        restored = 0
        self._acquire()
        for rec in self.records:
            if not rec.had_page or rec.pid != pid:
                continue
            ok, _why = self._unhide_page_locked(rec.gpa)
            if ok:
                restored += 1
        self._release()
        return restored

    def hide_release_all(self) -> None:
        if self.irql:
            return
        if not self.ready:
            return
        still_hidden = 0
        self._acquire()
        for rec in self.records:
            if not rec.had_page:
                continue
            ok, _why = self._unhide_page_locked(rec.gpa)
            if not ok:
                still_hidden += 1
        self._release()
        if still_hidden == 0:
            if self.zero_spa != 0:
                self.zero_va = 0
                self.zero_spa = 0
        else:
            self.failures += still_hidden

    def snapshot(self) -> dict:
        return {
            "ready": self.ready,
            "irql": self.irql,
            "count": self.count,
            "zero_spa": self.zero_spa,
            "zero_va": self.zero_va,
            "installs": self.installs,
            "restores": self.restores,
            "failures": self.failures,
            "last_risk": self.last_risk,
            "records": [(r.gpa, r.had_page, r.orig_spa, r.orig_entry, r.pid)
                        for r in self.records],
            "entries": sorted((p, t, e) for (p, t), e in self.entries.items()),
            "calls": list(self.calls),
            "zero_attempts": self.zero_attempts,
            "grade_calls": list(self.grade_calls),
            "image_owner_calls": list(self.image_owner_calls),
            "section_backed_calls": list(self.section_backed_calls),
            "split_calls": list(self.split_calls),
            "remap_flags_calls": list(self.remap_flags_calls),
            "remap_calls": list(self.remap_calls),
            "read_calls": list(self.read_calls),
            "owned_checks": list(self.owned_checks),
            "lock_acquires": self.lock_acquires,
            "lock_depth": self.lock_depth,
            "max_lock_depth": self.max_lock_depth,
        }


def _zero_rsp(rsp: SvcRsp) -> None:
    for name in SvcRsp.__dataclass_fields__:
        setattr(rsp, name, 0)


# ---- yghv_hide_service.c: yghv_hide_svc_exec ------------------------------
def service_exec(engine: Engine, req: Optional[SvcReq],
                 rsp: Optional[SvcRsp]) -> int:
    if rsp is None:
        return SVC_BAD_REQ
    _zero_rsp(rsp)
    if req is None:
        return SVC_BAD_REQ

    if req.op == SVC_OP_HIDE:
        ok, why = engine.hide_page(req.gpa, req.va, req.pid, req.decoy)
        rsp.ok = to_i32(ok)
        rsp.why = u64(why)
        rsp.count = engine.hide_count()
        rsp.zero_page = engine.hide_zero_page()
        rsp.last_risk = engine.hide_last_risk()
        rsp.xpage_last_stage = engine.hide_xpage_last_stage()
        return ok
    if req.op == SVC_OP_UNHIDE:
        ok, why = engine.unhide_page(req.gpa)
        rsp.ok = to_i32(ok)
        rsp.why = u64(why)
        rsp.count = engine.hide_count()
        return ok
    if req.op == SVC_OP_STATS:
        ins, res, fail, live = engine.hide_stats()
        rsp.ok = 1
        rsp.installs = ins
        rsp.restores = res
        rsp.failures = fail
        rsp.live = live
        return 1
    if req.op == SVC_OP_COUNT:
        rsp.ok = 1
        rsp.count = engine.hide_count()
        return 1
    return SVC_BAD_REQ


@dataclass
class Obs:
    """Comparable observable produced by one adapter call."""
    status: int
    info: Optional[int]
    out: List[int]
    magic: Optional[int] = None
    reason: Optional[int] = None
    rejects: Optional[int] = None


def blank_ioctl_out() -> List[int]:
    return [0x1111111111111111 * (i + 1) & MASK64 for i in range(8)]


# ---- yghv_ctl_op_hidepage: pre-service projection (direct engine calls) ----
def old_ioctl_hidepage(engine: Engine, in_len: int, out_len: int, op: int,
                       gpa: int = 0, va: int = 0, decoy: int = 0, pid: int = 0,
                       out: Optional[List[int]] = None) -> Obs:
    buf = list(blank_ioctl_out() if out is None else out)
    info = 0
    status = STATUS_SUCCESS
    gpa, va, decoy, pid = u64(gpa), u64(va), u64(decoy), u64(pid)

    if in_len < IOCTL_HIDE_MIN_IN:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)
    if out_len < IOCTL_HIDE_MIN_OUT:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)

    if op == IOCTL_HIDE_OP_HIDE:
        ok, why = engine.hide_page(gpa, va, pid, decoy)
        buf[0] = u64(ok)
        buf[1] = u64(why)
        buf[2] = engine.hide_count()
        buf[3] = engine.hide_zero_page()
        buf[4] = engine.hide_last_risk()
        buf[5] = engine.hide_xpage_last_stage()
        info = 6 * 8
    elif op == IOCTL_HIDE_OP_UNHIDE:
        ok, why = engine.unhide_page(gpa)
        buf[0] = u64(ok)
        buf[1] = u64(why)
        buf[2] = engine.hide_count()
        info = 3 * 8
    elif op == IOCTL_HIDE_OP_STATS:
        ins, res, fail, live = engine.hide_stats()
        buf[0], buf[1], buf[2], buf[3] = ins, res, fail, live
        info = 4 * 8
    elif op == IOCTL_HIDE_OP_COUNT:
        buf[0] = engine.hide_count()
        info = 8
    else:
        status = STATUS_INVALID_PARAMETER

    return Obs(status, info, buf)


# ---- yghv_hide_adapter.c: yghv_ctl_op_hidepage (typed service projection) --
def new_ioctl_hidepage(engine: Engine, in_len: int, out_len: int, op: int,
                       gpa: int = 0, va: int = 0, decoy: int = 0, pid: int = 0,
                       out: Optional[List[int]] = None, exec_fn=None) -> Obs:
    buf = list(blank_ioctl_out() if out is None else out)
    info = 0
    status = STATUS_SUCCESS
    gpa, va, decoy, pid = u64(gpa), u64(va), u64(decoy), u64(pid)
    run = service_exec if exec_fn is None else exec_fn

    if in_len < IOCTL_HIDE_MIN_IN:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)
    if out_len < IOCTL_HIDE_MIN_OUT:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)

    if op == IOCTL_HIDE_OP_HIDE:
        sreq = SvcReq(SVC_OP_HIDE, gpa=gpa, va=va, pid=pid, decoy=decoy)
        srsp = SvcRsp()
        rc = run(engine, sreq, srsp)
        if rc == SVC_BAD_REQ or rc < 0:
            status = STATUS_INVALID_PARAMETER
        else:
            buf[0] = u64(srsp.ok & MASK32)
            buf[1] = u64(srsp.why)
            buf[2] = u64(srsp.count)
            buf[3] = u64(srsp.zero_page)
            buf[4] = u64(srsp.last_risk)
            buf[5] = u64(srsp.xpage_last_stage)
            info = 6 * 8
    elif op == IOCTL_HIDE_OP_UNHIDE:
        sreq = SvcReq(SVC_OP_UNHIDE, gpa=gpa)
        srsp = SvcRsp()
        rc = run(engine, sreq, srsp)
        if rc == SVC_BAD_REQ or rc < 0:
            status = STATUS_INVALID_PARAMETER
        else:
            buf[0] = u64(srsp.ok & MASK32)
            buf[1] = u64(srsp.why)
            buf[2] = u64(srsp.count)
            info = 3 * 8
    elif op == IOCTL_HIDE_OP_STATS:
        sreq = SvcReq(SVC_OP_STATS)
        srsp = SvcRsp()
        rc = run(engine, sreq, srsp)
        if rc == SVC_BAD_REQ or rc < 0:
            status = STATUS_INVALID_PARAMETER
        else:
            buf[0] = u64(srsp.installs)
            buf[1] = u64(srsp.restores)
            buf[2] = u64(srsp.failures)
            buf[3] = u64(srsp.live)
            info = 4 * 8
    elif op == IOCTL_HIDE_OP_COUNT:
        sreq = SvcReq(SVC_OP_COUNT)
        srsp = SvcRsp()
        rc = run(engine, sreq, srsp)
        if rc == SVC_BAD_REQ or rc < 0:
            status = STATUS_INVALID_PARAMETER
        else:
            buf[0] = u64(srsp.count)
            info = 8
    else:
        status = STATUS_INVALID_PARAMETER

    return Obs(status, info, buf)


# ---- yghv_regchan.c: legacy HIDE_PAGE / UNHIDE arms (pre-migration) ------
def old_registry_hide(engine: Engine, op: int, arg0: int = 0, arg1: int = 0,
                      arg2: int = 0, arg3: int = 0) -> Obs:
    out = [0] * 6
    magic = REGCHAN_MAGIC
    reason = REGCHAN_OK
    rejects = 0
    status = STATUS_SUCCESS
    arg0, arg1, arg2, arg3 = u64(arg0), u64(arg1), u64(arg2), u64(arg3)

    if op == RC_HIDE_PAGE:
        # arg0=gpa arg1=va arg2=pid arg3=decoy
        ok, why = engine.hide_page(arg0, arg1, arg2, arg3)
        out[0] = u64(ok)
        out[1] = u64(why)
        reason = REGCHAN_OK if ok else REGCHAN_CALL_FAILED
    elif op == RC_UNHIDE:
        ok, why = engine.unhide_page(arg0)
        out[0] = u64(ok)
        out[1] = u64(why)
        reason = REGCHAN_OK if ok else REGCHAN_CALL_FAILED
    else:
        reason = REGCHAN_BAD_OP
        rejects = 1
        status = STATUS_INVALID_PARAMETER
    return Obs(status, None, out, magic, reason, rejects)


# ---- yghv_regchan.c: migrated HIDE_PAGE / UNHIDE arms (typed service) ----
def new_registry_hide(engine: Engine, op: int, arg0: int = 0, arg1: int = 0,
                      arg2: int = 0, arg3: int = 0, exec_fn=None) -> Obs:
    out = [0] * 6
    magic = REGCHAN_MAGIC
    reason = REGCHAN_OK
    rejects = 0
    status = STATUS_SUCCESS
    run = service_exec if exec_fn is None else exec_fn

    if op == RC_HIDE_PAGE:
        sreq = SvcReq(SVC_OP_HIDE, gpa=u64(arg0), va=u64(arg1),
                      pid=u64(arg2), decoy=u64(arg3))
        srsp = SvcRsp()
        rc = run(engine, sreq, srsp)
        out[0] = u64(srsp.ok & MASK32)
        out[1] = u64(srsp.why)
        if rc == SVC_BAD_REQ or rc < 0 or srsp.ok == 0:
            reason = REGCHAN_CALL_FAILED
        else:
            reason = REGCHAN_OK
    elif op == RC_UNHIDE:
        sreq = SvcReq(SVC_OP_UNHIDE, gpa=u64(arg0))
        srsp = SvcRsp()
        rc = run(engine, sreq, srsp)
        out[0] = u64(srsp.ok & MASK32)
        out[1] = u64(srsp.why)
        if rc == SVC_BAD_REQ or rc < 0 or srsp.ok == 0:
            reason = REGCHAN_CALL_FAILED
        else:
            reason = REGCHAN_OK
    else:
        reason = REGCHAN_BAD_OP
        rejects = 1
        status = STATUS_INVALID_PARAMETER
    return Obs(status, None, out, magic, reason, rejects)
