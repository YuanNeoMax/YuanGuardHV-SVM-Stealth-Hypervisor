#!/usr/bin/env python3
"""ARCH-01b offline model: NPT registry slot ownership + PDE writer serialization.

Two halves:
  1. OLD protocol counterexamples (current npt_core.c shape): non-atomic registry
     slot claim/append, PDE written before registry, no same-PDE writer serial
     (two splits / two merges). Old checkers must find violations.
  2. NEW protocol (ARCH-01b candidate): per-slot 64-bit ctl=(seq<<3)|state with
     atomic CAS EMPTY->RESERVED, fields written privately, READY publication,
     PDE-value CAS (large->small for split, small->large for merge), READY/LEASED
     accepted by readers, hybrid invalidate/free is OUT of 01b scope (01c).

Generators yield at scheduling points; invariants are checked at quiescent points
(all operations of a script/wave have returned). New protocol scenarios include
exhaustive small-state interleavings and random stress. A separate directed test
shows the remaining reader-holds-VA vs merge-free window (ARCH-01c residual).
"""
from __future__ import annotations
import json
import random
import time
from dataclasses import dataclass

EMPTY, RESERVED, READY, LEASED, RETIRING = 0, 1, 2, 3, 4
STATE_MASK = 7
INVALIDATION = (RETIRING,)
DEFAULT_SEQ_MAX = (1 << 61) - 1


def mk_ctl(seq: int, state: int) -> int:
    return (seq << 3) | state


def ctl_state(c: int) -> int:
    return c & STATE_MASK


def ctl_seq(c: int) -> int:
    return c >> 3


@dataclass(frozen=True)
class RHandle:
    page: str
    idx: int
    gen: int


class ResPool:
    """Small generation-tagged reserve stand-in matching ARCH-01a semantics:
    take increments gen and marks TAKEN; give_back validates TAKEN/page/gen,
    increments gen and marks FREE. Sequence itself is atomic in this model because
    ARCH-01a concurrency is already covered by m4/reserve_model.py."""

    def __init__(self, n: int):
        self.pages = [f"RP{i}" for i in range(n)]
        self.state = ["FREE"] * n
        self.gen = [1] * n
        self.c = {"take_ok": 0, "take_empty": 0, "give_ok": 0, "give_rejected": 0}

    def take(self):
        for i in range(len(self.pages)):
            if self.state[i] == "FREE":
                self.state[i] = "TAKEN"
                self.gen[i] += 1
                self.c["take_ok"] += 1
                return RHandle(self.pages[i], i, self.gen[i])
        self.c["take_empty"] += 1
        return None

    def give_back(self, h):
        if h is None or h.idx < 0 or h.idx >= len(self.pages):
            self.c["give_rejected"] += 1
            return "REJECTED"
        if (self.state[h.idx] != "TAKEN" or self.gen[h.idx] != h.gen
                or self.pages[h.idx] != h.page):
            self.c["give_rejected"] += 1
            return "REJECTED"
        self.state[h.idx] = "FREE"
        self.gen[h.idx] += 1
        self.c["give_ok"] += 1
        return "OK"

    def taken_handles(self):
        return [RHandle(self.pages[i], i, self.gen[i])
                for i in range(len(self.pages)) if self.state[i] == "TAKEN"]


class PT:
    """A 4KB split page-table wrapper. status: prepared -> (published) -> live;
    rolled_back (reserve returned/alloc freed on rollback) or freed (merge)."""

    def __init__(self, ptid, pa, va, origin, handle, region):
        self.id = ptid
        self.pa = pa
        self.va = va
        self.origin = origin      # "reserve" or "alloc"
        self.handle = handle      # RHandle for reserve, None for alloc
        self.region = region
        self.status = "prepared"
        self.slot_idx = None
        self.free_events = 0
        self.leaves = [True] * 8  # abstract 512 identity leaves (all same valid)
        self.held_va_seen_by_reader = 0


class Region:
    def __init__(self, rid, pde, base):
        self.id = rid
        self.base = base
        self.pde = pde            # ("L", base) or ("S", ptid)


class NewSystem:
    """Candidate ARCH-01b protocol with PDE-value CAS writer serialization."""

    def __init__(self, reg_cap=3, res_n=32, write_retries=4, seq_max=DEFAULT_SEQ_MAX):
        self.reg_cap = reg_cap
        self.res = ResPool(res_n)
        self.write_retries = write_retries
        self.seq_max = seq_max
        self.slots = [{"ctl": mk_ctl(0, EMPTY), "pa": None, "va": None,
                       "handle": None, "origin": None} for _ in range(reg_cap)]
        self.regions = []
        self.pts = {}
        self.next_pt = 0
        self.high_water = 0
        self.leaked_taken = []      # reserve handles from 01b merge direct free
        self.c = {k: 0 for k in (
            "reg_full", "reg_claims", "reg_aborts", "leased_commits",
            "leased_commit_lost", "pt_miss", "split_ok", "split_ok_merged",
            "split_already", "split_refused_reg", "split_refused_res",
            "split_refused_retry", "split_retry", "merge_ok", "merge_already",
            "merge_invalid", "merge_not_found", "merge_retry",
            "merge_inv_fail", "double_free", "anomalies",
            "reader_va", "reader_nopt", "reader_miss", "reader_retry",
            "leaked_taken", "pt_freed", "rolled_back",
        )}

    def add_region(self, base, prefill_small=False):
        rid = len(self.regions)
        reg = Region(rid, ("L", base), base)
        self.regions.append(reg)
        if prefill_small:
            pid = self.new_pt_alloc(rid, "reserve")
            h = None
            pt = self.pts[pid]
            if pt.origin == "reserve":
                h = pt.handle
            # claim/register/lease synchronously for fixture
            slot = self._fixture_register(pt)
            pt.slot_idx = slot
            pt.status = "live"
            self.slots[slot]["ctl"] = mk_ctl(ctl_seq(self.slots[slot]["ctl"]) + 1, LEASED)
            reg.pde = ("S", pid)
        return rid

    def _fixture_register(self, pt):
        for i, s in enumerate(self.slots):
            if ctl_state(s["ctl"]) == EMPTY:
                seq = ctl_seq(s["ctl"])
                s["ctl"] = mk_ctl(seq + 1, RESERVED)
                s["pa"], s["va"], s["handle"], s["origin"] = pt.pa, pt.va, pt.handle, pt.origin
                s["ctl"] = mk_ctl(seq + 2, READY)
                self.high_water = max(self.high_water, i + 1)
                return i
        raise RuntimeError("fixture registry full")

    def new_pt_alloc(self, rid, origin):
        self.next_pt += 1
        pid = f"T{self.next_pt}"
        if origin == "reserve":
            h = self.res.take()
            if h is None:
                return None
            pt = PT(pid, h.page, "VA_" + h.page, "reserve", h, rid)
        else:
            page = f"AP{self.next_pt}"
            pt = PT(pid, page, "VA_" + page, "alloc", None, rid)
        self.pts[pid] = pt
        return pid

    # ---- registry atomic operations
    def reg_claim(self, pt):
        """gen: yield before each atomic slot claim attempt."""
        for i in range(self.reg_cap):
            c_before = self.slots[i]["ctl"]
            if ctl_state(c_before) != EMPTY:
                continue
            yield "reg_scan_claim"
            c = self.slots[i]["ctl"]
            if c != c_before or ctl_state(c) != EMPTY:
                continue
            seq = ctl_seq(c)
            if seq >= self.seq_max:
                self.c["anomalies"] += 1
                break
            # CAS EMPTY -> RESERVED (only atomic writer wins)
            s = self.slots[i]
            s["ctl"] = mk_ctl(seq + 1, RESERVED)
            self.c["reg_claims"] += 1
            # private field write + high-water update + READY publish
            s["pa"], s["va"], s["handle"], s["origin"] = pt.pa, pt.va, pt.handle, pt.origin
            self.high_water = max(self.high_water, i + 1)
            s["ctl"] = mk_ctl(seq + 2, READY)
            return (i, mk_ctl(seq + 2, READY))
        self.c["reg_full"] += 1
        return None

    def reg_commit_leased(self, slot_i, ready_ctl):
        """gen: yield before READY->LEASED CAS."""
        yield "reg_before_leased"
        c = self.slots[slot_i]["ctl"]
        if c != ready_ctl or ctl_state(c) != READY:
            self.c["leased_commit_lost"] += 1
            return False
        self.slots[slot_i]["ctl"] = mk_ctl(ctl_seq(c) + 1, LEASED)
        self.c["leased_commits"] += 1
        return True

    def reg_abort_ready(self, slot_i, ready_ctl):
        s = self.slots[slot_i]
        c = s["ctl"]
        if c != ready_ctl or ctl_state(c) != READY:
            self.c["anomalies"] += 1
            return False
        s["ctl"] = mk_ctl(ctl_seq(c) + 1, EMPTY)
        s["pa"] = s["va"] = s["handle"] = s["origin"] = None
        self.c["reg_aborts"] += 1
        return True

    def reg_find(self, pt_pa):
        """Stable registry lookup used by merge: READY or LEASED both accepted."""
        for _attempt in range(2):
            restart = False
            for i in range(self.reg_cap):
                yield "mg_reg_ctl1"
                c1 = self.slots[i]["ctl"]
                if ctl_state(c1) not in (READY, LEASED):
                    continue
                yield "mg_reg_fields"
                s = self.slots[i]
                pa, va = s["pa"], s["va"]
                yield "mg_reg_ctl2"
                c2 = self.slots[i]["ctl"]
                if c1 != c2:
                    restart = True
                    break
                if pa == pt_pa and va is not None:
                    return (i, c1)
            if restart:
                continue
            return None
        return None

    def reg_invalidate(self, slot_i, pt_pa):
        s = self.slots[slot_i]
        c = s["ctl"]
        if ctl_state(c) not in (READY, LEASED) or s["pa"] != pt_pa:
            self.c["merge_inv_fail"] += 1
            return None
        seq = ctl_seq(c)
        # READY/LEASED -> RETIRING -> EMPTY; fields cleared before slot reuse
        s["ctl"] = mk_ctl(seq + 1, RETIRING)
        pa, va, h, origin = s["pa"], s["va"], s["handle"], s["origin"]
        s["pa"] = s["va"] = s["handle"] = s["origin"] = None
        s["ctl"] = mk_ctl(seq + 2, EMPTY)
        return (pa, va, h, origin)

    def free_pt(self, pt, why):
        if pt.status == "freed":
            self.c["double_free"] += 1
            return False
        if pt.status not in ("live", "published"):
            self.c["anomalies"] += 1
            return False
        pt.status = "freed"
        pt.free_events += 1
        self.c["pt_freed"] += 1
        if pt.origin == "reserve" and pt.handle is not None:
            # 01b merge boundary: page is freed directly; reserve slot stays TAKEN.
            self.leaked_taken.append(pt.handle)
            self.c["leaked_taken"] += 1
        return True

    def rollback_pt(self, pt):
        pt.status = "rolled_back"
        if pt.origin == "reserve":
            rv = self.res.give_back(pt.handle)
            if rv != "OK":
                self.c["anomalies"] += 1
        self.c["rolled_back"] += 1

    # ---- split (both reserve-origin 4k_safe and alloc-origin 2mb PASSIVE)
    def split(self, rid, reserve=True):
        """ARCH-01b split: take/alloc -> fill -> registry READY -> PDE CAS -> LEASED."""
        yield "sp_start"
        reg = self.regions[rid]
        pde0 = reg.pde
        if pde0[0] != "L":
            self.c["split_already"] += 1
            return ("ALREADY", None)
        attempts = 0
        while True:
            # capacity hint check (approximate, authoritative refusal is reg_claim)
            if all(ctl_state(s["ctl"]) != EMPTY for s in self.slots):
                self.c["split_refused_reg"] += 1
                return ("REFUSED_FULL", None)
            pid = self.new_pt_alloc(rid, "reserve" if reserve else "alloc")
            if pid is None:
                self.c["split_refused_res"] += 1
                return ("REFUSED_RESERVE", None)
            pt = self.pts[pid]
            # fill PT leaves from saved large entry (private page, not published)
            yield "sp_filled"
            claimed = yield from self.reg_claim(pt)
            if claimed is None:
                self.rollback_pt(pt)
                self.c["split_refused_reg"] += 1
                return ("REFUSED_FULL", None)
            slot_i, ready_ctl = claimed
            yield "sp_before_pde_cas"
            if reg.pde == pde0:
                reg.pde = ("S", pid)             # atomic PDE value CAS wins
                pt.status = "published"          # visible; merge/reader may race now
                committed = yield from self.reg_commit_leased(slot_i, ready_ctl)
                if committed:
                    pt.status = "live"
                    pt.slot_idx = slot_i
                    self.c["split_ok"] += 1
                    return ("OK", pid)
                else:
                    # merge already collapsed/invalidated after our PDE publish;
                    # merge owns the PT/free; do NOT rollback or give_back again.
                    self.c["split_ok_merged"] += 1
                    return ("OK_RACE_MERGED", pid)
            # PDE CAS failed: rollback our registry READY and PT/handle
            now = reg.pde
            self.reg_abort_ready(slot_i, ready_ctl)
            self.rollback_pt(pt)
            if now[0] == "S":
                # another split won; split goal is already achieved
                self.c["split_already"] += 1
                return ("ALREADY", None)
            # large value changed (e.g. split+merge cycle): bounded restart
            attempts += 1
            self.c["split_retry"] += 1
            if attempts >= self.write_retries:
                self.c["split_refused_retry"] += 1
                return ("REFUSED_RETRY", None)
            pde0 = now

    # ---- merge: PDE small->large CAS first, then invalidate registry; 01b frees
    def merge(self, rid):
        """ARCH-01b merge writer; direct free retained for 01b (01c deferred retire)."""
        reg = self.regions[rid]
        attempts = 0
        while True:
            yield "mg_start"
            pde0 = reg.pde
            if pde0[0] != "S":
                self.c["merge_already"] += 1
                return ("ALREADY", None)
            pid = pde0[1]
            pt = self.pts.get(pid)
            if pt is None or pt.status not in ("live", "published"):
                self.c["anomalies"] += 1
                return ("ANOMALY", None)
            yield "mg_validated"
            if not all(pt.leaves):
                self.c["merge_invalid"] += 1
                return ("INVALID", None)
            entry = yield from self.reg_find(pt.pa)
            if entry is None:
                # F-build correction: registry miss alone is not final. If another
                # writer already collapsed/changed the PDE while we scanned, retry
                # or report ALREADY; only a stable unchanged small PDE + miss is
                # a real NOT_FOUND (and increments miss).
                yield "mg_after_miss"
                pde2 = reg.pde
                if pde2 != pde0:
                    if pde2[0] != "S":
                        self.c["merge_already"] += 1
                        return ("ALREADY", None)
                    attempts += 1
                    self.c["merge_retry"] += 1
                    if attempts >= self.write_retries:
                        return ("RETRY", None)
                    continue
                self.c["merge_not_found"] += 1
                self.c["pt_miss"] += 1
                return ("NOT_FOUND", None)
            slot_i, _c_exp = entry
            yield "mg_before_pde_cas"
            if reg.pde == pde0:
                reg.pde = ("L", reg.base)       # atomic PDE value CAS wins
                # Let other operations run after PDE large, before registry invalidation
                yield "mg_after_pde_cas"
                self.reg_invalidate(slot_i, pt.pa)
                self.c["merge_ok"] += 1
                self.free_pt(pt, "merge_01b_direct")
                return ("OK", None)
            now = reg.pde
            if now[0] != "S":
                # another merge already collapsed the region
                self.c["merge_already"] += 1
                return ("ALREADY", None)
            attempts += 1
            self.c["merge_retry"] += 1
            if attempts >= self.write_retries:
                return ("RETRY", None)
            # retry against the new small PT snapshot

    # ---- reader: npt_get_pt style PDEPA->registry stable lookup + PDE recheck
    def reader(self, rid):
        reg = self.regions[rid]
        for _attempt in range(4):
            yield "rd_pde1"
            pde0 = reg.pde
            if pde0[0] != "S":
                self.c["reader_nopt"] += 1
                return ("NO_PT", None, None, None)
            pid = pde0[1]
            pt = self.pts.get(pid)
            pt_pa = pt.pa if pt is not None else None
            found = None
            restart = False
            for i in range(self.reg_cap):
                yield "rd_ctl1"
                c1 = self.slots[i]["ctl"]
                if ctl_state(c1) not in (READY, LEASED):
                    continue
                yield "rd_fields"
                s = self.slots[i]
                pa, va, h = s["pa"], s["va"], s["handle"]
                yield "rd_ctl2"
                c2 = self.slots[i]["ctl"]
                if c1 != c2:
                    restart = True
                    break
                if pa == pt_pa and va is not None:
                    found = (i, va, h, c1)
                    break
            if restart:
                self.c["reader_retry"] += 1
                continue
            yield "rd_pde2"
            pde2 = reg.pde
            if pde2 != pde0:
                self.c["reader_retry"] += 1
                continue
            if found is None:
                self.c["reader_miss"] += 1
                return ("MISS", None, None, None)
            self.c["reader_va"] += 1
            if pt is not None:
                pt.held_va_seen_by_reader += 1
            return ("VA", found[1], pid, found[2])
        self.c["reader_retry"] += 1
        return ("RETRY", None, None, None)

def check_new(m: NewSystem) -> list:
    errs = []
    active = {}
    for i, s in enumerate(m.slots):
        st = ctl_state(s["ctl"])
        if st not in (EMPTY, LEASED):
            errs.append(f"slot {i} non-quiescent state={st} ctl={s['ctl']:#x}")
        if st == EMPTY:
            if any(s[k] is not None for k in ("pa", "va", "handle", "origin")):
                errs.append(f"EMPTY slot {i} has fields {s}")
        elif st == LEASED:
            if s["pa"] is None or s["va"] is None or s["origin"] not in ("reserve", "alloc"):
                errs.append(f"LEASED slot {i} incomplete fields {s}")
            else:
                active[i] = s
    seen_pa = {}
    for i, s in active.items():
        if s["pa"] in seen_pa:
            errs.append(f"duplicate active PA {s['pa']} in slots {seen_pa[s['pa']]} and {i}")
        seen_pa[s["pa"]] = i
    referenced_slots = set()
    referenced_pts = set()
    for rid, reg in enumerate(m.regions):
        pde = reg.pde
        if pde[0] == "S":
            pid = pde[1]
            pt = m.pts.get(pid)
            if pt is None:
                errs.append(f"region {rid} PDE small references unknown PT {pid}")
                continue
            referenced_pts.add(pid)
            if pt.status != "live":
                errs.append(f"region {rid} PDE small references PT {pid} with status {pt.status}")
            if pt.region != rid:
                errs.append(f"PT {pid} belongs region {pt.region}, PDE region {rid}")
            cand = [i for i, s in active.items()
                    if s["pa"] == pt.pa and s["va"] == pt.va and
                    s["origin"] == pt.origin and s["handle"] == pt.handle]
            if len(cand) != 1:
                errs.append(f"region {rid} PT {pid} matches {len(cand)} LEASED slots")
            else:
                i = cand[0]
                referenced_slots.add(i)
                if pt.slot_idx != i:
                    errs.append(f"PT {pid} slot_idx {pt.slot_idx} != {i}")
                if pt.origin == "reserve":
                    h = pt.handle
                    if not isinstance(h, RHandle) or h.idx < 0 or h.idx >= len(m.res.pages):
                        errs.append(f"reserve PT {pid} has invalid handle {h}")
                    elif (m.res.state[h.idx] != "TAKEN" or m.res.gen[h.idx] != h.gen
                          or m.res.pages[h.idx] != h.page):
                        errs.append(f"reserve handle {h} not current TAKEN for PT {pid}")
                elif pt.handle is not None:
                    errs.append(f"alloc PT {pid} unexpectedly has reserve handle {pt.handle}")
        else:
            live = [p.id for p in m.pts.values() if p.region == rid and p.status == "live"]
            if live:
                errs.append(f"region {rid} large PDE but live PT {live}")
    for i in active:
        if i not in referenced_slots:
            errs.append(f"orphan LEASED registry slot {i} pa={active[i]['pa']}")
    for pid, pt in m.pts.items():
        if pt.status == "live":
            if pid not in referenced_pts:
                errs.append(f"live PT {pid} not referenced by any PDE")
            if pt.free_events != 0:
                errs.append(f"live PT {pid} has free_events={pt.free_events}")
        elif pt.status == "freed":
            if pt.free_events != 1:
                errs.append(f"freed PT {pid} free_events={pt.free_events}")
        elif pt.status == "rolled_back":
            if pt.free_events != 0:
                errs.append(f"rolled_back PT {pid} free_events={pt.free_events}")
        else:
            errs.append(f"PT {pid} non-quiescent status={pt.status}")
    # reserve ownership: TAKEN handles == live reserve slots + 01b merge leaks
    taken = {(h.idx, h.gen, h.page) for h in m.res.taken_handles()}
    expected = set()
    for i, s in active.items():
        if s["origin"] == "reserve":
            h = s["handle"]
            if isinstance(h, RHandle):
                expected.add((h.idx, h.gen, h.page))
    leaked = [(h.idx, h.gen, h.page) for h in m.leaked_taken]
    if len(leaked) != len(set(leaked)):
        errs.append(f"duplicate leaked reserve handles {leaked}")
    expected.update(leaked)
    if taken != expected:
        errs.append(f"reserve TAKEN {sorted(taken)} != live+leaked {sorted(expected)}")
    if m.high_water > m.reg_cap:
        errs.append(f"high_water {m.high_water} > cap")
    for k in ("double_free", "reader_miss", "anomalies", "merge_inv_fail"):
        if m.c.get(k, 0) != 0:
            errs.append(f"counter {k}={m.c[k]}")
    return errs


def drain(gen):
    while True:
        try:
            next(gen)
        except StopIteration as e:
            return e.value


def explore(name, setup, op_makers, validator=None, max_depth=36, max_nodes=260000):
    nodes = terminals = incomplete = 0
    violations = []
    capped = False
    outcomes = set()

    def replay(prefix):
        sys = setup()
        gens = [maker(sys) for maker in op_makers]
        done = [False] * len(gens)
        results = [None] * len(gens)
        for ch in prefix:
            if ch < 0 or ch >= len(gens) or done[ch]:
                return None
            try:
                next(gens[ch])
            except StopIteration as e:
                done[ch] = True
                results[ch] = e.value
        return sys, gens, done, results

    def dfs(prefix):
        nonlocal nodes, terminals, incomplete, capped
        if nodes >= max_nodes:
            capped = True
            return
        nodes += 1
        st = replay(prefix)
        if st is None:
            return
        sys, gens, done, results = st
        active = [i for i, d in enumerate(done) if not d]
        if not active:
            terminals += 1
            errs = check_new(sys)
            if validator is not None:
                errs = errs + validator(sys, results)
            outcomes.add(tuple(repr(r) for r in results))
            if errs:
                violations.append((prefix, list(results), errs, sys))
            return
        if len(prefix) >= max_depth:
            incomplete += 1
            return
        for i in active:
            dfs(prefix + [i])

    dfs([])
    ok = (not violations) and (not capped) and terminals > 0
    print(f"[exhaustive] {name}: terminals={terminals} outcomes={len(outcomes)} "
          f"nodes={nodes} incomplete_depth={incomplete} capped={capped} violations={len(violations)}")
    for prefix, results, errs, sys in violations[:2]:
        print("   VIOLATION results=", results, "errors=", errs[:3])
    assert ok, f"new scenario failed: {name}"
    return {"name": name, "terminals": terminals, "nodes": nodes, "violations": len(violations)}


def run_new_exhaustive():
    out = []
    print("== NEW protocol exhaustive small-state interleavings ==")

    # 1) split vs reader on large region: reader must see NO_PT or a resolvable VA
    def setup_e1():
        m = NewSystem(reg_cap=2, res_n=8)
        m.add_region("B0", prefill_small=False)
        return m
    def val_split_reader(m, res):
        errs = []
        if res[0][0] not in ("OK",):
            errs.append(f"split result {res[0]}")
        if res[1][0] not in ("VA", "NO_PT"):
            errs.append(f"reader result {res[1]}")
        return errs
    out.append(explore("split_safe_vs_reader(large)", setup_e1,
                       [lambda m: m.split(0, True), lambda m: m.reader(0)], val_split_reader))

    # 2) two reserve splits on same large PDE: one winner, loser rolls back
    def setup_e2():
        m = NewSystem(reg_cap=3, res_n=8)
        m.add_region("B0", prefill_small=False)
        return m
    def val_two_splits(m, res):
        errs = []
        kinds = sorted(r[0] for r in res)
        if kinds != ["ALREADY", "OK"]:
            errs.append(f"expected one OK + one ALREADY, got {res}")
        if len([s for s in m.slots if ctl_state(s["ctl"]) == LEASED]) != 1:
            errs.append("expected exactly one LEASED slot")
        return errs
    out.append(explore("split_safe_vs_split_safe(large)", setup_e2,
                       [lambda m: m.split(0, True), lambda m: m.split(0, True)], val_two_splits))

    # 3) reserve split vs PASSIVE alloc split on same large PDE
    out.append(explore("split_safe_vs_split_alloc(large)", setup_e2,
                       [lambda m: m.split(0, True), lambda m: m.split(0, False)], val_two_splits))

    # 4) split vs merge starting from small pre-existing region
    def setup_small():
        m = NewSystem(reg_cap=3, res_n=8)
        m.add_region("B0", prefill_small=True)
        return m
    def val_split_merge_small(m, res):
        errs = []
        for r in res:
            if r[0] in ("ANOMALY", "RETRY", "NOT_FOUND", "INVALID"):
                errs.append(f"unexpected result {r}")
        return errs
    out.append(explore("split_safe_vs_merge(from_small)", setup_small,
                       [lambda m: m.split(0, True), lambda m: m.merge(0)], val_split_merge_small))

    # 5) split vs merge starting from large: merge may catch split published/leased
    out.append(explore("split_safe_vs_merge(from_large)", setup_e1,
                       [lambda m: m.split(0, True), lambda m: m.merge(0)], val_split_merge_small))

    # 6) two merges on same small region: only one PDE CAS/free wins
    def val_two_merges(m, res):
        errs = []
        kinds = sorted(r[0] for r in res)
        if kinds != ["ALREADY", "OK"]:
            errs.append(f"expected one OK + one ALREADY, got {res}")
        if m.c["pt_freed"] != 1 or m.c["leaked_taken"] != 1 or m.c["double_free"] != 0:
            errs.append(f"free counters freed={m.c['pt_freed']} leaked={m.c['leaked_taken']}")
        return errs
    out.append(explore("merge_vs_merge(small)", setup_small,
                       [lambda m: m.merge(0), lambda m: m.merge(0)], val_two_merges))

    # 7) merge vs reader: reader never misses while PDE stable small
    def val_merge_reader(m, res):
        errs = []
        if res[0][0] != "OK":
            errs.append(f"merge result {res[0]}")
        if res[1][0] not in ("VA", "NO_PT"):
            errs.append(f"reader result {res[1]}")
        return errs
    out.append(explore("merge_vs_reader(small)", setup_small,
                       [lambda m: m.merge(0), lambda m: m.reader(0)], val_merge_reader))
    return out

def run_new_stress(rounds=1500, seed=20261220):
    """Random waves on one region + small registry; checks quiescent invariants."""
    print(f"== NEW protocol random interleaving stress (rounds={rounds}, seed={seed}) ==")
    rnd = random.Random(seed)
    m = NewSystem(reg_cap=3, res_n=256)
    m.add_region("B0", prefill_small=False)
    errors = []
    total_ops = 0
    overlap = {"split_split": 0, "split_merge": 0, "split_reader": 0,
               "merge_merge": 0, "merge_reader": 0}
    for ri in range(rounds):
        ops = []
        n = rnd.choice([1, 2, 2, 3])
        for _ in range(n):
            r = rnd.random()
            if r < 0.34:
                ops.append(("split_safe",))
            elif r < 0.50:
                ops.append(("split_alloc",))
            elif r < 0.78:
                ops.append(("merge",))
            else:
                ops.append(("reader",))
        specs = [k[0] for k in ops]
        if specs.count("split_safe") + specs.count("split_alloc") >= 2:
            overlap["split_split"] += 1
        if any(k.startswith("split") for k in specs) and "merge" in specs:
            overlap["split_merge"] += 1
        if any(k.startswith("split") for k in specs) and "reader" in specs:
            overlap["split_reader"] += 1
        if specs.count("merge") >= 2:
            overlap["merge_merge"] += 1
        if "merge" in specs and "reader" in specs:
            overlap["merge_reader"] += 1
        gens = []
        for k in specs:
            if k == "split_safe":
                gens.append(m.split(0, True))
            elif k == "split_alloc":
                gens.append(m.split(0, False))
            elif k == "merge":
                gens.append(m.merge(0))
            else:
                gens.append(m.reader(0))
        active = list(range(len(gens)))
        results = [None] * len(gens)
        steps = 0
        while active:
            i = rnd.choice(active)
            try:
                next(gens[i])
            except StopIteration as e:
                results[i] = e.value
                active.remove(i)
            steps += 1
            if steps > 20000:
                errors.append(f"round {ri}: livelock")
                break
        total_ops += len(gens)
        errs = check_new(m)
        if errs:
            errors.append(f"round {ri}: {errs[:4]} results={results}")
            break
    print(f"[stress] rounds={rounds} ops={total_ops} errors={len(errors)}")
    print(f"[stress] counters={json.dumps(m.c, sort_keys=True)}")
    print(f"[stress] overlap={json.dumps(overlap, sort_keys=True)}")
    if errors:
        for e in errors[:4]:
            print("   ERROR:", e)
    assert not errors, "new protocol random stress failed"
    assert m.c["split_ok"] + m.c["split_ok_merged"] > 100 and m.c["merge_ok"] > 100
    assert m.c["reader_miss"] == 0 and m.c["double_free"] == 0
    assert m.c["reader_va"] > 50 and m.c["reader_nopt"] > 50
    assert overlap["split_split"] > 10 and overlap["split_merge"] > 10 and overlap["merge_reader"] > 10
    return {"rounds": rounds, "ops": total_ops, "errors": len(errors),
            "counters": m.c, "overlap": overlap}


def run_01c_residual():
    """Directed residual (expected in 01b scope): reader got VA, then merge
    collapses PDE, invalidates registry and directly frees the page (still 01c)."""
    print("== 01b boundary / 01c residual: reader holds VA while 01b merge frees PT ==")
    m = NewSystem(reg_cap=2, res_n=4)
    m.add_region("B0", prefill_small=True)
    r = drain(m.reader(0))
    assert r[0] == "VA", r
    va, pid = r[1], r[2]
    pt = m.pts[pid]
    assert pt.status == "live" and not pt.free_events
    # reader still holds va; merge now succeeds and directly frees the PT in 01b
    mr = drain(m.merge(0))
    assert mr[0] == "OK", mr
    assert m.regions[0].pde[0] == "L"
    # the pointer the reader already holds now names a freed page
    stale = (pt.status == "freed" and pt.free_events == 1)
    assert stale, "expected residual UAF window in 01b (merge direct free)"
    assert check_new(m) == [], check_new(m)
    m.c["reader_miss"] = m.c["reader_miss"]  # invariants of completed lookups still hold
    print(f"[01c-residual] reader got VA={va} from PT {pid}; merge(OK) then freed PT "
          f"(status={pt.status}, free_events={pt.free_events}); held VA is now dangling -> 01c must defer free")
    print("   (this is the documented 01b boundary, not a new-protocol publication/lookup violation)")
    return {"reader_va": va, "ptid": pid, "freed_after_merge": stale}


# ================= OLD protocol (current npt_core.c shape) =================
class OldSystem:
    """Pre-01b shapes: non-atomic slot scan/append, PDE before registry, no
    same-PDE writer serialization, plain merge write+free."""

    def __init__(self, cap=2, count=0, region_pde=("L", "B0"), base="B0"):
        self.cap = cap
        self.count = count
        self.slots = [{"pa": 0, "va": None} for _ in range(cap)]
        self.region = Region(0, region_pde, base)
        self.pts = {}
        self.next_pt = 0
        self.double_free = 0
        self.reg_full = 0
        self.miss = 0

    def add_pt(self, pa, va):
        self.next_pt += 1
        pid = f"O{self.next_pt}"
        self.pts[pid] = {"id": pid, "pa": pa, "va": va, "freed": False, "free_events": 0}
        return pid

    def old_reg_pt(self, pa, va):
        """Old npt_reg_pt non-atomic scan/write/append."""
        yield "or_scan"
        target = None
        append = False
        for i in range(self.count):
            if self.slots[i]["pa"] == 0 and self.slots[i]["va"] is None:
                target = i
                break
        if target is None:
            if self.count < self.cap:
                target = self.count
                append = True
            else:
                self.reg_full += 1
                return 0
        yield "or_write_pa"
        self.slots[target]["pa"] = pa
        yield "or_write_va"
        self.slots[target]["va"] = va
        if append:
            yield "or_inc_count"
            self.count += 1   # non-atomic read-modify-write
        return 1

    def old_split(self, ptid):
        """Old npt_split_fill: fill PT -> write PDE -> npt_reg_pt; restore on failure."""
        yield "osp_start"
        reg = self.region
        saved = reg.pde
        if saved[0] != "L":
            return ("ALREADY", None)
        pt = self.pts[ptid]
        yield "osp_filled"
        yield "osp_before_pde_write"
        reg.pde = ("S", ptid)          # PDE published BEFORE registry
        yield "osp_after_pde_write"
        ok = yield from self.old_reg_pt(pt["pa"], pt["va"])
        if ok == 0:
            reg.pde = saved            # restore saved PDE on registry failure
            return ("REFUSED_FULL", None)
        return ("OK", ptid)

    def old_reader(self):
        reg = self.region
        yield "ord_pde"
        pde = reg.pde
        if pde[0] != "S":
            return ("NO_PT", None)
        pt = self.pts[pde[1]]
        yield "ord_scan"
        for i in range(self.count):
            if self.slots[i]["pa"] == pt["pa"] and self.slots[i]["va"] is not None:
                return ("VA", self.slots[i]["va"])
        self.miss += 1
        return ("MISS", None)

    def old_merge(self):
        reg = self.region
        yield "om_start"
        pde = reg.pde
        if pde[0] != "S":
            return ("ALREADY", None)
        ptid = pde[1]
        pt = self.pts[ptid]
        yield "om_validated"
        yield "om_lookup"
        slot = None
        for i in range(self.count):
            if self.slots[i]["pa"] == pt["pa"] and self.slots[i]["va"] == pt["va"]:
                slot = i
                break
        if slot is None:
            return ("NOT_FOUND", None)
        yield "om_before_pde_write"
        reg.pde = ("L", reg.base)
        yield "om_after_pde_write"
        self.slots[slot]["pa"] = 0
        self.slots[slot]["va"] = None
        yield "om_before_free"
        if pt["freed"]:
            self.double_free += 1
        pt["freed"] = True
        pt["free_events"] += 1
        return ("OK", None)


def old_explore(name, setup, op_makers, validator, max_depth=36, max_nodes=200000):
    nodes = terminals = incomplete = 0
    violations = []
    capped = False
    outcomes = set()

    def replay(prefix):
        sys = setup()
        gens = [maker(sys) for maker in op_makers]
        done = [False] * len(gens)
        results = [None] * len(gens)
        for ch in prefix:
            if ch < 0 or ch >= len(gens) or done[ch]:
                return None
            try:
                next(gens[ch])
            except StopIteration as e:
                done[ch] = True
                results[ch] = e.value
        return sys, gens, done, results

    def dfs(prefix):
        nonlocal nodes, terminals, incomplete, capped
        if nodes >= max_nodes:
            capped = True
            return
        nodes += 1
        st = replay(prefix)
        if st is None:
            return
        sys, gens, done, results = st
        active = [i for i, d in enumerate(done) if not d]
        if not active:
            terminals += 1
            errs = validator(sys, results)
            outcomes.add(tuple(repr(r) for r in results))
            if errs:
                violations.append((list(results), errs, sys))
            return
        if len(prefix) >= max_depth:
            incomplete += 1
            return
        for i in active:
            dfs(prefix + [i])

    dfs([])
    ok = violations and terminals > 0 and not capped
    print(f"[old] {name}: terminals={terminals} outcomes={len(outcomes)} nodes={nodes} "
          f"incomplete_depth={incomplete} capped={capped} violations={len(violations)}")
    if violations:
        results, errs, sys = violations[0]
        print("   COUNTEREXAMPLE results=", results, " errors=", errs[:3])
        print("      final slots=", sys.slots, "count=", sys.count, "pde=", sys.region.pde)
    assert ok, f"old counterexample NOT caught: {name}"
    return {"name": name, "terminals": terminals, "nodes": nodes, "violations": len(violations)}


def run_old_counterexamples():
    out = []
    print("== OLD protocol counterexamples (must be caught) ==")

    # O1: non-atomic slot scan/claim: two registrations both choose slot0; one lost
    def setup_o1():
        s = OldSystem(cap=2, count=1)  # slot0 EMPTY within high-water count=1
        return s
    def val_o1(sys, res):
        errs = []
        p1, p2 = "OPA1", "OPA2"
        slots = sys.slots
        active_pas = [sl["pa"] for sl in slots if sl["pa"] != 0 and sl["va"] is not None]
        if res[0] == 1 and res[1] == 1:
            if p1 not in active_pas or p2 not in active_pas:
                errs.append(f"both registrations returned success but active={active_pas} (lost/overwrite)")
        return errs
    out.append(old_explore("registry_slot_claim_race", setup_o1,
                           [lambda s: s.old_reg_pt("OPA1", "OVA1"),
                            lambda s: s.old_reg_pt("OPA2", "OVA2")], val_o1))

    # O2: old split writes PDE small BEFORE registration; reader sees MISS
    def setup_o2():
        s = OldSystem(cap=2, count=1)
        s.add_pt("OPT1", "OVA1")
        return s
    def val_o2(sys, res):
        errs = []
        if res[1][0] == "MISS" and sys.region.pde[0] == "S":
            errs.append("reader observed PDE small but registry lookup MISS during split publication")
        return errs
    out.append(old_explore("pde_before_registry_reader_miss", setup_o2,
                           [lambda s: s.old_split("O1"), lambda s: s.old_reader()], val_o2))

    # O3: two splits of the same large PDE with no writer serialization
    def setup_o3():
        s = OldSystem(cap=2, count=1)
        s.add_pt("OPT1", "OVA1")
        s.add_pt("OPT2", "OVA2")
        return s
    def val_o3(sys, res):
        errs = []
        ok = [i for i, r in enumerate(res) if r[0] == "OK"]
        if len(ok) == 2:
            # both split writers returned success; exactly one PT is referenced by PDE
            pa_cur = None
            if sys.region.pde[0] == "S":
                pa_cur = sys.pts[sys.region.pde[1]]["pa"]
            active = [(i, sl["pa"]) for i, sl in enumerate(sys.slots)
                      if sl["pa"] != 0 and sl["va"] is not None]
            others = [pa for _, pa in active if pa != pa_cur]
            if others or any(sl["pa"] == 0 and sl["va"] is not None for sl in sys.slots):
                errs.append(f"both splits OK but orphan/overwritten registry {active}, pde_pa={pa_cur}")
            elif len(active) > 1:
                errs.append(f"both splits OK, active registry {active}, pde_pa={pa_cur}")
        return errs
    out.append(old_explore("same_pde_two_splits_no_serial", setup_o3,
                           [lambda s: s.old_split("O1"), lambda s: s.old_split("O2")], val_o3))

    # O4: two concurrent merges both capture/collapse/free the same PT
    def setup_o4():
        s = OldSystem(cap=2, count=1, region_pde=("S", "O1"))
        s.add_pt("OPT1", "OVA1")
        s.slots[0]["pa"] = "OPT1"
        s.slots[0]["va"] = "OVA1"
        return s
    def val_o4(sys, res):
        errs = []
        if sys.double_free > 0 or sys.pts["O1"]["free_events"] > 1:
            errs.append(f"double free: double_free={sys.double_free}, free_events={sys.pts['O1']['free_events']}")
        return errs
    out.append(old_explore("same_pde_two_merges_double_free", setup_o4,
                           [lambda s: s.old_merge(), lambda s: s.old_merge()], val_o4))
    return out

def main():
    t0 = time.time()
    old = run_old_counterexamples()
    ex = run_new_exhaustive()
    residual = run_01c_residual()
    stress = run_new_stress()
    print("== SUMMARY ==")
    print(json.dumps({
        "old_counterexamples": old,
        "new_exhaustive": ex,
        "residual_01c": residual,
        "stress": {"rounds": stress["rounds"], "ops": stress["ops"],
                   "errors": stress["errors"], "overlap": stress["overlap"]},
        "elapsed_sec": round(time.time() - t0, 3),
    }, indent=2, sort_keys=True))
    print("RESULT: ALL CHECKS PASSED")


if __name__ == "__main__":
    main()