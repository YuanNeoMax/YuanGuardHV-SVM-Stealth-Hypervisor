#!/usr/bin/env python3
"""Offline parity model for the ARCH-04 M5 phase-2 APC typed shared service.

This is a hand-written behavioural mirror of the APC engine (yghv_apc.c), the
typed service (yghv_apc_service.c) and the legacy/typed adapter projections
(control_device.c yghv_ctl_op_apc -- moved verbatim to
features/yghv_apc_adapter.c by the M6 C-slice migration -- and
yghv_regchan.c YGHV_RC_APC_RUN).  It is not
a compile-time proof: it exercises the same state machine, reason matrix,
qword layouts and reason mappings in pure Python so old and new paths can be
compared step by step without a driver, a build or a test machine.

Fault injection points mirror the engine's real decisions in source order:
APCs-disabled (IRQL) gate, pid 0/4 and RIP range, self-process check, thread
list offsets, process lookup, candidate collection (references and GUI
count), frozen-GUI selection, owner re-check, trap-frame validation, suspend,
frame write/read-back and resume.  All state is per-Engine so two engines
driven by identical fake kernel behaviour can be compared after every step.
"""
from dataclasses import dataclass
from typing import List, Optional, Tuple

# ---- NTSTATUS values (32-bit) -------------------------------------------
STATUS_SUCCESS = 0x00000000
STATUS_BUFFER_TOO_SMALL = 0xC0000023
STATUS_INVALID_PARAMETER = 0xC000000D

MASK32 = 0xFFFFFFFF
MASK64 = 0xFFFFFFFFFFFFFFFF

# ---- yghv_apc_reason_t (yghv_apc.h) --------------------------------------
APC_OK = 0
APC_IRQL = 1
APC_BAD_ARG = 2
APC_NO_W32_OFFSET = 3
APC_NO_GUI_THREAD = 4
APC_ALL_BUSY = 5
APC_FRAME_FAIL = 6
APC_WRITE_FAIL = 7
APC_GUARD_REFUSED = 8
APC_PROC_GONE = 9
APC_SUSPEND_FAIL = 10

APC_REASONS = {
    0: "YGHV_APC_OK", 1: "YGHV_APC_IRQL", 2: "YGHV_APC_BAD_ARG",
    3: "YGHV_APC_NO_W32_OFFSET", 4: "YGHV_APC_NO_GUI_THREAD",
    5: "YGHV_APC_ALL_BUSY", 6: "YGHV_APC_FRAME_FAIL",
    7: "YGHV_APC_WRITE_FAIL", 8: "YGHV_APC_GUARD_REFUSED",
    9: "YGHV_APC_PROC_GONE", 10: "YGHV_APC_SUSPEND_FAIL",
}

APC_USER_VA_MAX = 0x00007FFFFFFFFFFF
APC_MAX_THREADS = 64

# ---- yghv_apc_svc_op_t / BAD_REQ (yghv_apc_service.h) --------------------
SVC_OP_RUN_FULL = 0
SVC_OP_RUN_SIMPLE = 1
SVC_OP_STATS = 2
SVC_BAD_REQ = -1

# Layout of the internal typed structs (offsets in bytes, x64 C ABI).
SVC_REQ_LAYOUT = {
    "op": (0, 4), "reserved": (4, 4), "pid32": (8, 4), "reserved1": (12, 4),
    "pid": (16, 8), "rip": (24, 8),
}
SVC_REQ_SIZE = 32
SVC_RSP_LAYOUT = {
    "reason": (0, 4), "reserved0": (4, 4), "why": (8, 8),
    "tid_chosen": (16, 8), "rip_after": (24, 8), "threads_seen": (32, 8),
    "gui_threads": (40, 8), "frozen_skipped": (48, 8), "attempts": (56, 8),
    "ok": (64, 8), "no_gui": (72, 8), "frame_fail": (80, 8),
}
SVC_RSP_SIZE = 88

# ---- wire constants ------------------------------------------------------
IOCTL_APC_OP_RUN = 0
IOCTL_APC_OP_STATS = 1
IOCTL_APC_IN_SIZE = 24        # sizeof(yghv_ioctl_3req_t)
IOCTL_APC_MIN_OUT = 64        # 8 * sizeof(UINT64), for every op incl. STATS

RC_APC_RUN = 5

REGCHAN_MAGIC = 0x59474331
REGCHAN_OK = 0
REGCHAN_BAD_OP = 4
REGCHAN_CALL_FAILED = 6
REGCHAN_REQ_SIZE = 40
REGCHAN_RSP_SIZE = 56
REGCHAN_OUT_SLOTS = 6


def u32(value: int) -> int:
    return value & MASK32


def u64(value: int) -> int:
    return value & MASK64


@dataclass
class State:
    """Mirror of yghv_apc_state_t (zeroed in place by every run)."""
    threads_seen: int = 0
    gui_threads: int = 0
    frozen_skipped: int = 0
    tid_chosen: int = 0
    rip_after: int = 0
    reason: int = 0


@dataclass
class SvcReq:
    """Mirror of yghv_apc_svc_req_t."""
    op: int = 0
    reserved: int = 0
    pid32: int = 0
    reserved1: int = 0
    pid: int = 0
    rip: int = 0


@dataclass
class SvcRsp:
    """Mirror of yghv_apc_svc_rsp_t."""
    reason: int = 0
    reserved0: int = 0
    why: int = 0
    tid_chosen: int = 0
    rip_after: int = 0
    threads_seen: int = 0
    gui_threads: int = 0
    frozen_skipped: int = 0
    attempts: int = 0
    ok: int = 0
    no_gui: int = 0
    frame_fail: int = 0


def default_threads() -> List[dict]:
    """One live, referenced, unfrozen GUI thread."""
    return [dict(tid=0x100, gui=True, frozen=False, ref_ok=True)]


class Engine:
    """Mirror of the APC engine state machine in yghv_apc.c.

    Configurable fake-kernel facts:
      irql            KeAreAllApcsDisabled() is true
      current_pid     PsGetCurrentProcessId() value
      tlist_ok        thread-list offset pair is usable
      proc_exists     PsLookupProcessByProcessId succeeds
      threads         list of dicts(tid, gui, frozen, ref_ok) in list order
      collect_exc     yghv_apc_collect raises during the walk
      owner_recheck   PsGetThreadProcess(chosen) still equals proc
      frame_ok        yghv_apc_frame returns a valid frame
      suspend_ok      PsSuspendProcess succeeds
      readback        "ok" (reads back rip), "exc" (rip_after = 0) or an int
    """

    def __init__(self, irql: bool = False, current_pid: int = 0x1234,
                 tlist_ok: bool = True, proc_exists: bool = True,
                 threads: Optional[List[dict]] = None,
                 collect_exc: bool = False, owner_recheck: bool = True,
                 frame_ok: bool = True, suspend_ok: bool = True,
                 readback="ok"):
        self.irql = irql
        self.current_pid = current_pid
        self.tlist_ok = tlist_ok
        self.proc_exists = proc_exists
        self.collect_exc = collect_exc
        self.owner_recheck = owner_recheck
        self.frame_ok = frame_ok
        self.suspend_ok = suspend_ok
        self.readback = readback
        self.threads = [dict(t) for t in
                        (default_threads() if threads is None else threads)]

        self.attempts = 0
        self.ok = 0
        self.no_gui = 0
        self.frame_fail = 0

        # Observable engine API calls, in order, as the adapters made them.
        self.calls: List[Tuple] = []

    # ---- public engine API (yghv_apc.h) ----------------------------------
    def yghv_apc_run(self, pid: int, rip: int, state: Optional[State]) -> int:
        self.calls.append(("run", u64(pid), u64(rip)))
        return self._run(u64(pid), u64(rip), state)

    def yghv_apc_run_simple(self, pid: int, rip: int) -> Tuple[int, int, int]:
        """Returns (ok, tid, why) -- the two out pointers plus the verdict."""
        p = u32(pid)
        r = u64(rip)
        self.calls.append(("run_simple", p, r))
        st = State()
        rc = self._run(p, r, st)
        return (1 if rc == APC_OK else 0), st.tid_chosen, rc

    def yghv_apc_stats(self) -> Tuple[int, int, int, int]:
        self.calls.append(("stats",))
        return self.attempts, self.ok, self.no_gui, self.frame_fail

    def _out(self, state: State, reason: int) -> int:
        state.reason = reason & MASK64
        return reason

    def _run(self, pid: int, rip: int, state: Optional[State]) -> int:
        if state is None:
            return APC_BAD_ARG          # not zeroed, attempts not counted
        state.threads_seen = 0
        state.gui_threads = 0
        state.frozen_skipped = 0
        state.tid_chosen = 0
        state.rip_after = 0
        state.reason = 0
        self.attempts += 1

        if self.irql:
            return self._out(state, APC_IRQL)
        if pid == 0 or pid == 4 or rip == 0 or rip > APC_USER_VA_MAX:
            return self._out(state, APC_BAD_ARG)
        if u32(pid) == u32(self.current_pid):
            return self._out(state, APC_GUARD_REFUSED)
        if not self.tlist_ok:
            return self._out(state, APC_NO_W32_OFFSET)
        if not self.proc_exists:
            return self._out(state, APC_PROC_GONE)

        if self.collect_exc:
            return self._out(state, APC_PROC_GONE)

        cand: List[dict] = []
        for t in self.threads:
            if len(cand) >= APC_MAX_THREADS:
                break
            state.threads_seen += 1
            if not t.get("ref_ok", True):
                state.threads_seen -= 1
                continue
            if t.get("gui", False):
                state.gui_threads += 1
            cand.append(dict(t))
        n = len(cand)

        if n == 0:
            return self._out(state, APC_PROC_GONE)
        if state.gui_threads == 0:
            self.no_gui += 1
            return self._out(state, APC_NO_GUI_THREAD)

        chosen = -1
        for i in range(n):
            if not cand[i].get("gui", False):
                continue
            if cand[i].get("frozen", False):
                state.frozen_skipped += 1
                continue
            chosen = i
            break
        if chosen < 0:
            return self._out(state, APC_ALL_BUSY)

        state.tid_chosen = u64(cand[chosen].get("tid", 0))

        if not self.owner_recheck or not self.frame_ok:
            self.frame_fail += 1
            return self._out(state, APC_FRAME_FAIL)

        if not self.suspend_ok:
            return self._out(state, APC_SUSPEND_FAIL)

        if self.readback == "ok":
            state.rip_after = rip
        elif self.readback == "exc":
            state.rip_after = 0
        else:
            state.rip_after = u64(int(self.readback))

        if state.rip_after != rip:
            return self._out(state, APC_WRITE_FAIL)

        self.ok += 1
        return self._out(state, APC_OK)


def svc_exec(engine: Engine, req: Optional[SvcReq],
             rsp: Optional[SvcRsp]) -> Tuple[int, Optional[SvcRsp]]:
    """Mirror of yghv_apc_svc_exec.

    rsp is the caller's storage: None models a NULL pointer, otherwise the
    object is zeroed in place first.  Returns (return value, rsp).
    """
    if rsp is None:
        return SVC_BAD_REQ, None
    for name in SvcRsp.__dataclass_fields__:
        setattr(rsp, name, 0)

    if req is None:
        return SVC_BAD_REQ, rsp

    if req.op == SVC_OP_RUN_FULL:
        st = State()
        rc = engine.yghv_apc_run(req.pid, req.rip, st)
        rsp.reason = rc
        rsp.tid_chosen = st.tid_chosen
        rsp.rip_after = st.rip_after
        rsp.threads_seen = st.threads_seen
        rsp.gui_threads = st.gui_threads
        rsp.frozen_skipped = st.frozen_skipped
        return rc, rsp
    if req.op == SVC_OP_RUN_SIMPLE:
        ok, tid, why = engine.yghv_apc_run_simple(req.pid32, req.rip)
        rsp.reason = ok
        rsp.tid_chosen = tid
        rsp.why = why
        return ok, rsp
    if req.op == SVC_OP_STATS:
        att, okn, nog, ff = engine.yghv_apc_stats()
        rsp.reason = APC_OK
        rsp.attempts = att
        rsp.ok = okn
        rsp.no_gui = nog
        rsp.frame_fail = ff
        return APC_OK, rsp
    return SVC_BAD_REQ, rsp


@dataclass
class IoctlResult:
    status: int
    info: int
    out: Tuple[int, ...]
    service_calls: int = 0


@dataclass
class RegistryResult:
    magic: int
    reason: int
    out: Tuple[int, ...]
    status: int
    rejects: int = 0
    service_calls: int = 0


def _poison_buf(buf=None) -> List[int]:
    if buf is None:
        return [0xA5A5A5A500000000 + i for i in range(8)]
    if len(buf) != 8:
        raise ValueError("ioctl output buffer must hold 8 qwords")
    return list(buf)


def _ioctl_apc(engine: Engine, op: int, a: int, b: int, pad: int = 0,
               in_len: int = IOCTL_APC_IN_SIZE, out_len: int = IOCTL_APC_MIN_OUT,
               buf=None, path: str = "new", svc=None) -> IoctlResult:
    o = _poison_buf(buf)
    op = u32(op)
    a = u64(a)
    b = u64(b)

    # Wire gates, in source order; nothing is copied or called when they fail.
    if in_len < IOCTL_APC_IN_SIZE:
        return IoctlResult(STATUS_BUFFER_TOO_SMALL, 0, tuple(o))
    if out_len < IOCTL_APC_MIN_OUT:
        return IoctlResult(STATUS_BUFFER_TOO_SMALL, 0, tuple(o))

    info = 0
    status = STATUS_SUCCESS

    if op == IOCTL_APC_OP_RUN:
        if path == "old":
            st = State()
            reason = engine.yghv_apc_run(a, b, st)
            o[0] = u64(reason)
            o[1] = st.tid_chosen
            o[2] = st.rip_after
            o[3] = st.threads_seen
            o[4] = st.gui_threads
            o[5] = st.frozen_skipped
            o[6] = 0
            o[7] = 0
            info = 64
            return IoctlResult(status, info, tuple(o), 0)
        sreq = SvcReq(op=SVC_OP_RUN_FULL, pid=a, rip=b)
        srsp: Optional[SvcRsp] = SvcRsp()
        fn = svc or svc_exec
        rc, srsp = fn(engine, sreq, srsp)
        if rc == SVC_BAD_REQ or rc < 0:
            return IoctlResult(STATUS_INVALID_PARAMETER, 0, tuple(o), 1)
        o[0] = u64(u32(srsp.reason))
        o[1] = u64(srsp.tid_chosen)
        o[2] = u64(srsp.rip_after)
        o[3] = u64(srsp.threads_seen)
        o[4] = u64(srsp.gui_threads)
        o[5] = u64(srsp.frozen_skipped)
        o[6] = 0
        o[7] = 0
        info = 64
        return IoctlResult(status, info, tuple(o), 1)

    if op == IOCTL_APC_OP_STATS:
        if path == "old":
            att, okn, nog, ff = engine.yghv_apc_stats()
            o[0] = att
            o[1] = okn
            o[2] = nog
            o[3] = ff
            info = 32
            return IoctlResult(status, info, tuple(o), 0)
        sreq = SvcReq(op=SVC_OP_STATS)
        srsp = SvcRsp()
        fn = svc or svc_exec
        rc, srsp = fn(engine, sreq, srsp)
        if rc == SVC_BAD_REQ or rc < 0:
            return IoctlResult(STATUS_INVALID_PARAMETER, 0, tuple(o), 1)
        o[0] = u64(srsp.attempts)
        o[1] = u64(srsp.ok)
        o[2] = u64(srsp.no_gui)
        o[3] = u64(srsp.frame_fail)
        info = 32
        return IoctlResult(status, info, tuple(o), 1)

    return IoctlResult(STATUS_INVALID_PARAMETER, 0, tuple(o), 0)


def ioctl_apc_old(engine: Engine, op: int, a: int, b: int, pad: int = 0,
                  in_len: int = IOCTL_APC_IN_SIZE, out_len: int = IOCTL_APC_MIN_OUT,
                  buf=None) -> IoctlResult:
    """Legacy yghv_ctl_op_apc: direct engine calls."""
    return _ioctl_apc(engine, op, a, b, pad, in_len, out_len, buf, path="old")


def ioctl_apc_new(engine: Engine, op: int, a: int, b: int, pad: int = 0,
                  in_len: int = IOCTL_APC_IN_SIZE, out_len: int = IOCTL_APC_MIN_OUT,
                  buf=None, svc=None) -> IoctlResult:
    """Migrated yghv_ctl_op_apc (features/yghv_apc_adapter.c): translates to the typed service only."""
    return _ioctl_apc(engine, op, a, b, pad, in_len, out_len, buf, path="new", svc=svc)


def _registry_apc(engine: Engine, arg0: int, arg1: int, arg2: int = 0,
                  arg3: int = 0, path: str = "new", svc=None) -> RegistryResult:
    arg0, arg1, arg2, arg3 = u64(arg0), u64(arg1), u64(arg2), u64(arg3)
    magic = REGCHAN_MAGIC
    rsp_reason = REGCHAN_OK
    out = [0] * REGCHAN_OUT_SLOTS
    rejects = 0

    if path == "old":
        ok, tid, why = engine.yghv_apc_run_simple(arg0, arg1)
        out[0] = u64(ok)
        out[1] = u64(tid)
        out[2] = u64(why)
        rsp_reason = REGCHAN_OK if ok else REGCHAN_CALL_FAILED
        return RegistryResult(magic, rsp_reason, tuple(out), STATUS_SUCCESS, 0, 0)

    sreq = SvcReq(op=SVC_OP_RUN_SIMPLE, pid32=u32(arg0), rip=arg1)
    srsp: Optional[SvcRsp] = SvcRsp()
    fn = svc or svc_exec
    rc, srsp = fn(engine, sreq, srsp)
    if rc == SVC_BAD_REQ or rc < 0:
        # Internal fault only: fail closed, no out[] write, rejects untouched.
        return RegistryResult(magic, REGCHAN_CALL_FAILED, tuple(out), STATUS_SUCCESS, rejects, 1)
    out[0] = u64(u32(srsp.reason))
    out[1] = u64(srsp.tid_chosen)
    out[2] = u64(srsp.why)
    rsp_reason = REGCHAN_OK if srsp.reason != 0 else REGCHAN_CALL_FAILED
    return RegistryResult(magic, rsp_reason, tuple(out), STATUS_SUCCESS, rejects, 1)


def registry_apc_old(engine: Engine, arg0: int, arg1: int, arg2: int = 0,
                     arg3: int = 0) -> RegistryResult:
    """Legacy YGHV_RC_APC_RUN arm: direct yghv_apc_run_simple call."""
    return _registry_apc(engine, arg0, arg1, arg2, arg3, path="old")


def registry_apc_new(engine: Engine, arg0: int, arg1: int, arg2: int = 0,
                     arg3: int = 0, svc=None) -> RegistryResult:
    """Migrated YGHV_RC_APC_RUN arm: typed RUN_SIMPLE service only."""
    return _registry_apc(engine, arg0, arg1, arg2, arg3, path="new", svc=svc)


def poison_rsp() -> SvcRsp:
    """A response object full of non-zero values, to prove zeroing / guards."""
    return SvcRsp(reason=7, reserved0=-1, why=9, tid_chosen=0xBAD,
                  rip_after=0xBAD2, threads_seen=99, gui_threads=88,
                  frozen_skipped=77, attempts=66, ok=55, no_gui=44,
                  frame_fail=33)
