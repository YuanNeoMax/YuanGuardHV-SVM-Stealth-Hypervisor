#!/usr/bin/env python3
"""Offline parity model for the ARCH-04 M5 phase-2 ETW typed shared service.

This is a hand-written behavioural mirror of the ETW engine (yghv_etw.c), the
typed service (yghv_etw_service.c) and the two legacy/typed adapter projections
(control_device.c yghv_ctl_op_etw, yghv_regchan.c ETW_QUERY/ETW_APPLY).  It is
not a compile-time proof: it exercises the same state machine and qword layouts
in pure Python so old and new paths can be compared step by step without a
driver, a build or a test machine.

Fault injection points mirror the engine's real decisions: resource resolution
(init), IRQL gate, pool allocation failure and the six-argument trace-control
call.  All state is per-Engine so two engines driven by identical fake control
behaviour can be compared after every step.
"""
from dataclasses import dataclass, field
from typing import Callable, List, Optional, Tuple

# ---- NTSTATUS values (32-bit) -------------------------------------------
STATUS_SUCCESS = 0x00000000
STATUS_BUFFER_TOO_SMALL = 0xC0000023
STATUS_INVALID_PARAMETER = 0xC000000D

MASK32 = 0xFFFFFFFF
MASK64 = 0xFFFFFFFFFFFFFFFF

# ---- yghv_etw_reason_t (yghv_etw.h:63-73) --------------------------------
ETW_OK = 0
ETW_IRQL = 1
ETW_NO_ENTRY = 2
ETW_NO_SESSION = 3
ETW_QUERY_FAIL = 4
ETW_UPDATE_FAIL = 5
ETW_VERIFY_FAIL = 6
ETW_NO_BASELINE = 7
ETW_BAD_ARG = 8

# ---- yghv_etw_svc_op_t / BAD_REQ (yghv_etw_service.h) -------------------
SVC_OP_QUERY = 0
SVC_OP_APPLY = 1
SVC_OP_STATS = 2
SVC_BAD_REQ = -1

# ---- wire constants ------------------------------------------------------
IOCTL_ETW_OP_QUERY = 0
IOCTL_ETW_OP_CLEAR = 1
IOCTL_ETW_OP_RESTORE = 2
IOCTL_ETW_OP_STATS = 3
IOCTL_ETW_MIN_IN = 24
IOCTL_ETW_MIN_OUT = 64

RC_ETW_QUERY = 1
RC_ETW_APPLY = 2

REGCHAN_MAGIC = 0x59474331
REGCHAN_OK = 0
REGCHAN_BAD_OP = 4
REGCHAN_CALL_FAILED = 6
REGCHAN_REQUESTS_SIZE = 40
REGCHAN_REPLY_SIZE = 56

ETW_FLAG_SYSTEMCALL = 0x00000010
ETW_ENTRY_VA = 0xFFFFF80000001234
ETW_BUF_SIZE = 4096


def u32(value: int) -> int:
    return value & MASK32


def u64(value: int) -> int:
    return value & MASK64


def to_i32(value: int) -> int:
    """C x64 MSVC/clang-cl (int) conversion: keep low 32 bits, signed."""
    low = value & MASK32
    return low - 0x100000000 if low & 0x80000000 else low


def nt_success(status: int) -> bool:
    return (status & 0x80000000) == 0


@dataclass
class Props:
    """Mutable stand-in for YGHV_ETW_PROPS; only fields used by the engine."""
    enable_flags: int = 0
    buffer_size: int = 4
    number_of_buffers: int = 0


@dataclass
class EtwState:
    flags_before: int = 0
    flags_after: int = 0
    changed: int = 0
    reason: int = 0
    updates: int = 0
    queries: int = 0
    restores: int = 0
    entry_va: int = 0


@dataclass
class SvcReq:
    op: int
    mode: int = 0


@dataclass
class SvcRsp:
    reason: int = 0
    reserved: int = 0
    flags: int = 0
    last_status: int = 0
    flags_before: int = 0
    flags_after: int = 0
    changed: int = 0
    queries: int = 0
    updates: int = 0
    restores: int = 0
    entry_va: int = 0
    last_reason: int = 0


# Type of the fake trace-control routine: (cmd, props) -> NTSTATUS.
# It may mutate props to emulate what the kernel writes back.
ControlFn = Callable[[int, Props], int]


class Engine:
    """Mirror of the ETW engine state machine in yghv_etw.c."""

    def __init__(self, control: Optional[ControlFn] = None,
                 init_ok: bool = True, irql: bool = False,
                 alloc_ok: Optional[Callable[[int], bool]] = None):
        self.control = control
        self.init_ok = init_ok
        self.irql = irql
        self.alloc_ok = alloc_ok or (lambda _n: True)
        self.alloc_attempts = 0
        self.init_attempts = 0
        self.resolved = False
        self.entry_va = 0
        self.baseline = 0
        self.have_baseline = False
        self.updates = 0
        self.queries = 0
        self.restores = 0
        self.last_reason = 0
        self.last_status = 0
        self.changed_total = 0
        self.control_calls: List[Tuple[int, int]] = []

    # yghv_etw_init (lines 256-276)
    def init(self) -> int:
        if self.resolved:
            return 1
        self.init_attempts += 1
        if not self.init_ok:
            self.entry_va = 0
            return 0
        self.resolved = True
        self.entry_va = ETW_ENTRY_VA
        return 1

    def _alloc(self) -> bool:
        self.alloc_attempts += 1
        return bool(self.alloc_ok(self.alloc_attempts))

    def _call_control(self, cmd: int, props: Props) -> int:
        assert self.control is not None
        st = u32(self.control(cmd, props))
        self.control_calls.append((cmd, st))
        return st

    # yghv_etw_query (lines 345-387)
    def query(self, flags_out: Optional[List[int]]) -> int:
        if flags_out is None:
            return ETW_BAD_ARG
        if self.irql:
            return ETW_IRQL
        if not self.init():
            return ETW_NO_ENTRY
        if not self._alloc():
            return ETW_QUERY_FAIL
        props = Props()
        st = self._call_control(3, props)
        self.queries += 1
        self.last_status = u32(st)
        if not nt_success(st):
            return ETW_QUERY_FAIL
        flags_out[0] = props.enable_flags & MASK32
        if (props.enable_flags == 0 and props.buffer_size == 0 and
                props.number_of_buffers == 0):
            return ETW_NO_SESSION
        return ETW_OK

    # yghv_etw_update (static, lines 393-413)
    def update(self, enable_flags: int) -> int:
        if not self._alloc():
            return ETW_UPDATE_FAIL
        props = Props()
        props.enable_flags = enable_flags & MASK32
        st = self._call_control(4, props)
        self.updates += 1
        self.last_status = u32(st)
        return ETW_OK if nt_success(st) else ETW_UPDATE_FAIL

    # yghv_etw_apply (lines 415-501)
    def apply(self, mode: int, state: Optional[EtwState]) -> int:
        if state is None:
            return ETW_BAD_ARG
        for name in EtwState.__dataclass_fields__:
            setattr(state, name, 0)

        def out(reason: int) -> int:
            state.reason = reason & MASK64
            state.updates = self.updates
            state.queries = self.queries
            state.restores = self.restores
            state.entry_va = self.entry_va
            self.last_reason = reason & MASK64
            return reason

        if self.irql:
            return out(ETW_IRQL)
        if not self.init():
            return out(ETW_NO_ENTRY)

        before = [0]
        reason = self.query(before)
        if reason != ETW_OK:
            return out(reason)

        if mode == 0:
            wanted = (before[0] & MASK32) & (~ETW_FLAG_SYSTEMCALL & MASK32)
            if not self.have_baseline:
                self.baseline = before[0]
                self.have_baseline = True
        else:
            if not self.have_baseline:
                return out(ETW_NO_BASELINE)
            wanted = self.baseline & MASK32

        reason = self.update(wanted)
        if reason != ETW_OK:
            return out(reason)

        after = [0]
        reason = self.query(after)
        if reason != ETW_OK:
            return out(reason)

        state.flags_before = before[0]
        state.flags_after = after[0]
        state.changed = before[0] ^ after[0]

        if mode == 0:
            if (after[0] & ETW_FLAG_SYSTEMCALL) != 0:
                return out(ETW_VERIFY_FAIL)
        else:
            self.restores += 1
            if ((after[0] & ETW_FLAG_SYSTEMCALL) !=
                    (self.baseline & ETW_FLAG_SYSTEMCALL)):
                return out(ETW_VERIFY_FAIL)

        self.changed_total = (self.changed_total + state.changed) & MASK64
        return out(ETW_OK)

    # yghv_etw_stats (lines 507-513)
    def stats(self, updates_out, queries_out, restores_out, last_out) -> None:
        if updates_out is not None:
            updates_out[0] = self.updates
        if queries_out is not None:
            queries_out[0] = self.queries
        if restores_out is not None:
            restores_out[0] = self.restores
        if last_out is not None:
            last_out[0] = self.last_reason

    def snapshot(self) -> dict:
        return {
            "alloc_attempts": self.alloc_attempts,
            "init_attempts": self.init_attempts,
            "resolved": self.resolved,
            "entry_va": self.entry_va,
            "baseline": self.baseline,
            "have_baseline": self.have_baseline,
            "updates": self.updates,
            "queries": self.queries,
            "restores": self.restores,
            "last_reason": self.last_reason,
            "last_status": self.last_status,
            "changed_total": self.changed_total,
            "control_calls": list(self.control_calls),
        }


def _zero_rsp(rsp: SvcRsp) -> None:
    for name in SvcRsp.__dataclass_fields__:
        setattr(rsp, name, 0)


# ---- yghv_etw_service.c: yghv_etw_svc_exec --------------------------------
def service_exec(engine: Engine, req: Optional[SvcReq],
                 rsp: Optional[SvcRsp]) -> int:
    if rsp is None:
        return SVC_BAD_REQ
    _zero_rsp(rsp)
    if req is None:
        return SVC_BAD_REQ

    if req.op == SVC_OP_QUERY:
        flags = [0]
        reason = engine.query(flags)
        rsp.reason = to_i32(reason)
        rsp.flags = flags[0]
        rsp.last_status = engine.last_status
        return reason
    if req.op == SVC_OP_APPLY:
        st = EtwState()
        reason = engine.apply(req.mode, st)
        rsp.reason = to_i32(reason)
        rsp.flags_before = st.flags_before
        rsp.flags_after = st.flags_after
        rsp.changed = st.changed
        rsp.queries = st.queries
        rsp.updates = st.updates
        rsp.restores = st.restores
        rsp.entry_va = st.entry_va
        return reason
    if req.op == SVC_OP_STATS:
        updates, queries, restores, last = [0], [0], [0], [0]
        engine.stats(updates, queries, restores, last)
        rsp.reason = ETW_OK
        rsp.updates = updates[0]
        rsp.queries = queries[0]
        rsp.restores = restores[0]
        rsp.last_reason = last[0]
        return ETW_OK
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


# ---- control_device.c: old yghv_ctl_op_etw (pre-migration) ---------------
def old_ioctl_etw(engine: Engine, in_len: int, out_len: int, op: int,
                  out: Optional[List[int]] = None) -> Obs:
    buf = list(blank_ioctl_out() if out is None else out)
    info = 0
    status = STATUS_SUCCESS

    if in_len < IOCTL_ETW_MIN_IN:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)
    if out_len < IOCTL_ETW_MIN_OUT:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)

    if op == IOCTL_ETW_OP_QUERY:
        flags = [0]
        reason = engine.query(flags)
        buf[0] = flags[0]
        buf[1] = u64(reason)
        buf[2] = engine.last_status
        info = 3 * 8
    elif op in (IOCTL_ETW_OP_CLEAR, IOCTL_ETW_OP_RESTORE):
        st = EtwState()
        reason = engine.apply(0 if op == IOCTL_ETW_OP_CLEAR else 1, st)
        buf[0] = st.flags_before
        buf[1] = st.flags_after
        buf[2] = st.changed
        buf[3] = u64(reason)
        buf[4] = st.queries
        buf[5] = st.updates
        buf[6] = st.restores
        buf[7] = st.entry_va
        info = 8 * 8
    elif op == IOCTL_ETW_OP_STATS:
        updates, queries, restores, last = [0], [0], [0], [0]
        engine.stats(updates, queries, restores, last)
        buf[0], buf[1], buf[2], buf[3] = updates[0], queries[0], restores[0], last[0]
        info = 4 * 8
    else:
        status = STATUS_INVALID_PARAMETER

    return Obs(status, info, buf)


# ---- control_device.c: new yghv_ctl_op_etw (post-migration) --------------
def new_ioctl_etw(engine: Engine, in_len: int, out_len: int, op: int,
                  out: Optional[List[int]] = None,
                  exec_fn: Callable[[Engine, Optional[SvcReq], Optional[SvcRsp]], int] = service_exec) -> Obs:
    buf = list(blank_ioctl_out() if out is None else out)
    info = 0
    status = STATUS_SUCCESS

    if in_len < IOCTL_ETW_MIN_IN:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)
    if out_len < IOCTL_ETW_MIN_OUT:
        return Obs(STATUS_BUFFER_TOO_SMALL, 0, buf)

    sreq = SvcReq(0, 0)
    if op == IOCTL_ETW_OP_QUERY:
        sreq = SvcReq(SVC_OP_QUERY, 0)
    elif op == IOCTL_ETW_OP_CLEAR:
        sreq = SvcReq(SVC_OP_APPLY, 0)
    elif op == IOCTL_ETW_OP_RESTORE:
        sreq = SvcReq(SVC_OP_APPLY, 1)
    elif op == IOCTL_ETW_OP_STATS:
        sreq = SvcReq(SVC_OP_STATS, 0)
    else:
        return Obs(STATUS_INVALID_PARAMETER, 0, buf)

    srsp = SvcRsp()
    rc = exec_fn(engine, sreq, srsp)
    if rc == SVC_BAD_REQ or srsp.reason < 0:
        return Obs(STATUS_INVALID_PARAMETER, 0, buf)

    if op == IOCTL_ETW_OP_QUERY:
        buf[0] = srsp.flags
        buf[1] = u64(u32(srsp.reason))
        buf[2] = srsp.last_status
        info = 24
    elif op in (IOCTL_ETW_OP_CLEAR, IOCTL_ETW_OP_RESTORE):
        buf[0] = srsp.flags_before
        buf[1] = srsp.flags_after
        buf[2] = srsp.changed
        buf[3] = u64(u32(srsp.reason))
        buf[4] = srsp.queries
        buf[5] = srsp.updates
        buf[6] = srsp.restores
        buf[7] = srsp.entry_va
        info = 64
    elif op == IOCTL_ETW_OP_STATS:
        buf[0], buf[1], buf[2], buf[3] = (srsp.updates, srsp.queries,
                                          srsp.restores, srsp.last_reason)
        info = 32

    return Obs(status, info, buf)


# ---- yghv_regchan.c: old ETW branches in yghv_rc_dispatch ----------------
def old_registry_cmd(engine: Engine, op: int, arg0: int = 0) -> Obs:
    out = [0] * 6
    rsp_reason = REGCHAN_OK
    status = STATUS_SUCCESS
    rejects = 0

    if op == RC_ETW_QUERY:
        flags = [0]
        reason = engine.query(flags)
        out[0] = flags[0]
        out[1] = u64(reason)
        rsp_reason = REGCHAN_OK if reason == ETW_OK else REGCHAN_CALL_FAILED
    elif op == RC_ETW_APPLY:
        st = EtwState()
        reason = engine.apply(to_i32(arg0), st)
        out[0] = st.flags_before
        out[1] = st.flags_after
        out[2] = st.changed
        out[3] = u64(reason)
        out[4] = st.queries
        out[5] = st.updates
        rsp_reason = REGCHAN_OK if reason == ETW_OK else REGCHAN_CALL_FAILED
    else:
        rsp_reason = REGCHAN_BAD_OP
        rejects = 1
        status = STATUS_INVALID_PARAMETER

    return Obs(status, None, out, REGCHAN_MAGIC, rsp_reason, rejects)


# ---- yghv_regchan.c: new ETW branches in yghv_rc_dispatch ----------------
def new_registry_cmd(engine: Engine, op: int, arg0: int = 0,
                     exec_fn: Callable[[Engine, Optional[SvcReq], Optional[SvcRsp]], int] = service_exec) -> Obs:
    out = [0] * 6
    rsp_reason = REGCHAN_OK
    status = STATUS_SUCCESS
    rejects = 0

    if op == RC_ETW_QUERY:
        sreq = SvcReq(SVC_OP_QUERY, 0)
    elif op == RC_ETW_APPLY:
        sreq = SvcReq(SVC_OP_APPLY, to_i32(arg0))
    else:
        return Obs(STATUS_INVALID_PARAMETER, None, out, REGCHAN_MAGIC,
                   REGCHAN_BAD_OP, 1)

    srsp = SvcRsp()
    rc = exec_fn(engine, sreq, srsp)
    if rc == SVC_BAD_REQ or srsp.reason < 0:
        return Obs(STATUS_INVALID_PARAMETER, None, out, REGCHAN_MAGIC,
                   REGCHAN_BAD_OP, 1)

    if op == RC_ETW_QUERY:
        out[0] = srsp.flags
        out[1] = u64(u32(srsp.reason))
    else:
        out[0] = srsp.flags_before
        out[1] = srsp.flags_after
        out[2] = srsp.changed
        out[3] = u64(u32(srsp.reason))
        out[4] = srsp.queries
        out[5] = srsp.updates
    rsp_reason = REGCHAN_OK if srsp.reason == ETW_OK else REGCHAN_CALL_FAILED
    return Obs(status, None, out, REGCHAN_MAGIC, rsp_reason, rejects)
