#!/usr/bin/env python3
"""ARCH-01a reserve protocol offline model (M4).

Two halves:
  1. legacy regression: imports the M2 v3 model unchanged and re-runs its
     topup-vs-take and give-vs-topup counterexamples (old checker still catches).
  2. candidate model: generation-tagged lock-free free stack with single-word
     CAS on head, per-slot {page,state,gen,next}, RETIRED pending set, PASSIVE
     reclaim and gauge-only free_count.

The candidate is modelled at atomic-step level using Python generators: every
`yield` is a scheduling point. Invariants are checked at quiescent points
(after all operations of a wave/script have returned), where slot.state and the
reachable stack are expected to agree exactly. Transient in-flight pushes may
briefly have a prepared slot FREE before it is published; safety invariants
(a page never belongs to two owners, no double free, no stale handle accepted)
are never violated at any model step.
"""
from __future__ import annotations
import json
import random
import sys
import time
from dataclasses import dataclass
from pathlib import Path

# Candidate constants modelled: real driver uses 512 slots, 10-bit index,
# NIL=0x3FF, 54-bit head tag, CAP=512. Model uses small CAP but the same
# encoding shape; tag_max is configurable so wrap can be tested.
DEFAULT_TAG_MAX = (1 << 60) - 1   # model uses 4-bit idx + 60-bit tag; real driver 10-bit idx + 54-bit tag


@dataclass(frozen=True)
class Handle:
    page: str
    idx: int
    gen: int


class Pool:
    """Generation-tagged lock-free free stack model."""

    def __init__(self, cap: int, tag_max: int = DEFAULT_TAG_MAX, idx_bits: int = 4,
                 claim_mode: str = "gen_cas"):
        self.cap = cap
        self.tag_max = tag_max
        self.idx_bits = idx_bits
        # Fixed ARCH-01a (t14): give_back claims by atomic CAS on gen (g->g+1).
        # 'legacy_state_only' is ONLY for run_f1_regression to reproduce pre-t14 F1.
        assert claim_mode in ("gen_cas", "legacy_state_only")
        self.claim_mode = claim_mode
        self.idx_mask = (1 << idx_bits) - 1
        self.tag_bits = 64 - idx_bits
        self.tag_mask = (1 << self.tag_bits) - 1
        self.nil = self.idx_mask          # 15 for cap<=14; distinct from 0..cap-1
        assert cap < self.nil, "model cap must leave NIL index unused"
        self.slots = [
            {"page": None, "state": "EMPTY", "gen": 0, "next": self.nil}
            for _ in range(cap)
        ]
        self.head = self.make_head(self.nil, 1)
        self.gauge = 0
        self.created = set()
        self.freed = set()
        self.pending = set()              # retired pending-set (bounded by CAP)
        self.page_seq = 0
        self.c = {
            "take_ok": 0, "take_empty": 0, "take_cas_retry": 0,
            "topup_ok": 0, "topup_skipped": 0, "topup_cas_retry": 0,
            "give_ok": 0, "give_rejected": 0, "give_reject_state": 0,
            "give_cas_retry": 0, "give_claims": 0,
            "retired": 0, "reclaimed": 0, "reclaim_stale_bits": 0,
            "tag_wrap_refusals": 0, "tag_wrap_topup_abort": 0,
            "tag_wrap_give_retire": 0,
            "give_claim_mismatch": 0,
            "aba_rejections": 0, "head_cas_ok": 0, "anomalies": 0,
            "release_left_taken": 0, "release_freed_free": 0,
            "release_freed_retired": 0,
        }
        self.aba_events = []

    # ---- head encoding: low idx_bits = slot index, high bits = monotone tag
    def make_head(self, idx: int, tag: int) -> int:
        return ((tag & self.tag_mask) << self.idx_bits) | (idx & self.idx_mask)

    def split_head(self, h: int):
        return h & self.idx_mask, (h >> self.idx_bits) & self.tag_mask

    def cas_head(self, expected: int, desired: int) -> bool:
        cur = self.head
        if cur != expected:
            ei, et = self.split_head(expected)
            ci, ct = self.split_head(cur)
            if ei == ci and et != ct:
                # same slot index returned to top with a newer tag: classic ABA
                self.c["aba_rejections"] += 1
                self.aba_events.append((expected, cur, desired))
            return False
        self.head = desired
        self.c["head_cas_ok"] += 1
        return True

    def new_page(self) -> str:
        self.page_seq += 1
        p = f"N{self.page_seq}"
        while p in self.created:
            self.page_seq += 1
            p = f"N{self.page_seq}"
        self.created.add(p)
        return p

    def _free_page(self, page: str):
        assert page is not None and page in self.created and page not in self.freed, \
            f"double/invalid free of {page}"
        self.freed.add(page)

    # ---- npt_reserve_take: lock-free CAS pop; returns Handle or None
    def take(self, pause_before_cas: bool = False):
        result = yield "take_start"
        while True:
            old = self.head
            idx, tag = self.split_head(old)
            if idx == self.nil:
                self.c["take_empty"] += 1
                return None
            if idx >= self.cap:
                self.c["anomalies"] += 1
                return None
            if tag >= self.tag_max:
                self.c["tag_wrap_refusals"] += 1
                return None
            s = self.slots[idx]
            if s["state"] != "FREE":
                self.c["anomalies"] += 1
                return None
            nxt = s["next"]
            if nxt != self.nil and nxt >= self.cap:
                self.c["anomalies"] += 1
                return None
            new = self.make_head(nxt, tag + 1)
            yield "take_before_cas"
            if not self.cas_head(old, new):
                self.c["take_cas_retry"] += 1
                continue
            yield "take_after_cas"
            # pop winner exclusively owns slot now; state/gen become visible
            s["gen"] += 1
            g = s["gen"]
            s["state"] = "TAKEN"
            self.gauge -= 1
            self.c["take_ok"] += 1
            return Handle(s["page"], idx, g)

    # ---- npt_reserve_give_back: validate + exclusive claim + push
    def give_back(self, h, force_anomaly: bool = False):
        yield "gb_start"
        if h is None or h.idx < 0 or h.idx >= self.cap or h.page is None:
            self.c["give_rejected"] += 1
            return "REJECTED"
        s = self.slots[h.idx]
        # Non-atomic pre-validation, matching C: read state, page pointer, gen.
        # It can be true only for an instant; the claim must carry the ownership
        # condition itself (F1). Pause point 'gb_validated' is immediately after
        # this snapshot and 'gb_claim' immediately before the atomic claim write.
        yield "gb_validated"
        if s["state"] != "TAKEN":
            self.c["give_rejected"] += 1
            self.c["give_reject_state"] += 1
            return "REJECTED"
        if s["gen"] != h.gen or s["page"] != h.page or h.gen >= (1 << 64) - 1:
            self.c["give_rejected"] += 1
            return "REJECTED"
        # CPU may be preempted here after validation passed (G2 in F1 regression).
        yield "gb_claim"
        if self.claim_mode == "gen_cas":
            # Fixed t14 C: atomic claim is CAS on the 8-byte-aligned gen word
            # g -> g+1, owned only by a caller whose handle still names g.
            # No gen/page/state recheck is folded into this step: a G2 that
            # validated gen g before G1 returned the slot and T re-took it sees
            # gen g+2 here and fails the CAS without any write.
            if s["gen"] != h.gen:
                self.c["give_rejected"] += 1
                self.c["give_claim_mismatch"] += 1
                return "REJECTED"
            s["gen"] = h.gen + 1
            self.c["give_claims"] += 1
            # C then CASes state TAKEN->RETURNING. Only the gen winner reaches
            # here; a non-TAKEN state now is an owner-only metadata anomaly.
            if s["state"] != "TAKEN":
                s["state"] = "RETIRED"
                self.pending.add(h.idx)
                self.c["retired"] += 1
                return "RETIRED"
            s["state"] = "RETURNING"
            expected_gen = h.gen + 1
        else:
            # PRE-t14 VULNERABLE SHAPE, preserved only for the F1 regression:
            # claim checks/cas-es state only (no gen condition); the post-claim
            # mismatch path then wrongly retires another owner's TAKEN slot.
            if s["state"] != "TAKEN":
                self.c["give_rejected"] += 1
                self.c["give_reject_state"] += 1
                return "REJECTED"
            s["state"] = "RETURNING"
            self.c["give_claims"] += 1
            expected_gen = h.gen
        yield "gb_after_claim"
        # Owner metadata recheck. With gen_cas, only the exclusive winner can
        # reach here; mismatch is genuine owner-only corruption -> RETIRED.
        # (legacy_state_only reproduces F1 here: the new owner's slot is retired.)
        if s["gen"] != expected_gen or s["page"] != h.page or s["state"] != "RETURNING":
            s["state"] = "RETIRED"
            self.pending.add(h.idx)
            self.c["retired"] += 1
            return "RETIRED"
        if force_anomaly:
            # valid owner, anomaly detected while exclusive: quarantine page
            s["state"] = "RETIRED"
            self.pending.add(h.idx)
            self.c["retired"] += 1
            return "RETIRED"
        if self.claim_mode == "legacy_state_only":
            s["gen"] += 1  # pre-t14 advanced gen only after recheck
        # Fixed gen_cas already advanced gen at the claim; push writes are
        # exclusive because state is RETURNING/not published on head.
        s["state"] = "FREE"
        self.c["give_freed_state"] = 0
        while True:
            old = self.head
            _idx, tag = self.split_head(old)
            if tag >= self.tag_max:
                # cannot publish without tag wrap: retire for PASSIVE reclaim
                s["state"] = "RETIRED"
                self.pending.add(h.idx)
                self.c["retired"] += 1
                self.c["tag_wrap_give_retire"] += 1
                return "RETIRED"
            # exclusive write before CAS: next points at old top; slot not yet
            # reachable until CAS head succeeds. state FREE is already visible to
            # slot state readers but no stack walker can see this slot yet.
            s["next"] = self.split_head(old)[0]
            new = self.make_head(h.idx, tag + 1)
            yield "gb_before_cas"
            if self.cas_head(old, new):
                self.gauge += 1
                self.c["give_ok"] += 1
                return "OK"
            self.c["give_cas_retry"] += 1

    # ---- topup one EMPTY slot: PASSIVE allocation + publish as FREE
    def topup_push(self, idx: int):
        yield "tp_start"
        if idx < 0 or idx >= self.cap:
            self.c["anomalies"] += 1
            return "SKIP"
        s = self.slots[idx]
        if s["state"] != "EMPTY":
            self.c["topup_skipped"] += 1
            return "SKIP"
        # PASSIVE allocation; only this topup op touches this EMPTY slot
        p = self.new_page()
        s["page"] = p
        s["gen"] += 1
        yield "tp_after_alloc"
        while True:
            old = self.head
            _i, tag = self.split_head(old)
            if tag >= self.tag_max:
                s["page"] = None
                s["state"] = "EMPTY"
                self._free_page(p)
                self.c["tag_wrap_topup_abort"] += 1
                return "ABORT"
            # exclusive slot writes before publish
            s["state"] = "FREE"
            s["next"] = self.split_head(old)[0]
            new = self.make_head(idx, tag + 1)
            yield "tp_before_cas"
            if self.cas_head(old, new):
                self.gauge += 1
                self.c["topup_ok"] += 1
                return "OK"
            self.c["topup_cas_retry"] += 1

    # ---- PASSIVE reclaim: pending-set scan, frees RETIRED pages only
    def reclaim(self):
        yield "rc_start"
        snapshot = tuple(sorted(self.pending))
        for idx in snapshot:
            yield "rc_step"
            if idx not in self.pending:
                continue
            if idx < 0 or idx >= self.cap:
                self.c["anomalies"] += 1
                self.pending.discard(idx)
                continue
            s = self.slots[idx]
            if s["state"] != "RETIRED":
                self.pending.discard(idx)
                self.c["reclaim_stale_bits"] += 1
                continue
            p = s["page"]
            self._free_page(p)
            yield "rc_freed"
            s["page"] = None
            s["gen"] += 1
            s["state"] = "EMPTY"
            self.pending.discard(idx)
            self.c["reclaimed"] += 1

    # ---- PASSIVE release: FREE + RETIRED freed, TAKEN left to npt_cleanup
    def release(self) -> dict:
        out = {"freed": [], "left_taken": []}
        for s in self.slots:
            st = s["state"]
            if st in ("FREE", "RETIRED"):
                p = s["page"]
                if p is not None:
                    self._free_page(p)
                    out["freed"].append(p)
                    if st == "FREE":
                        self.c["release_freed_free"] += 1
                    else:
                        self.c["release_freed_retired"] += 1
                s["page"] = None
                s["gen"] += 1
                s["next"] = self.nil
                s["state"] = "EMPTY"
            elif st == "TAKEN":
                self.c["release_left_taken"] += 1
                out["left_taken"].append(s["page"])
            elif st == "RETURNING":
                self.c["anomalies"] += 1
            elif st == "EMPTY":
                if s["page"] is not None:
                    self.c["anomalies"] += 1
        self.head = self.make_head(self.nil, 1)
        self.gauge = 0
        self.pending.clear()
        return out


def build_prefilled(cap: int, tag: int = 1, tag_max: int = DEFAULT_TAG_MAX) -> Pool:
    p = Pool(cap, tag_max=tag_max)
    for i in range(cap):
        page = f"P{i}"
        p.slots[i] = {"page": page, "state": "FREE", "gen": 1,
                      "next": (i - 1 if i > 0 else p.nil)}
        p.created.add(page)
    p.head = p.make_head(cap - 1, tag) if cap > 0 else p.make_head(p.nil, tag)
    p.gauge = cap
    return p


def build_custom(cap: int, specs: dict, top, tag: int = 1,
                 tag_max: int = DEFAULT_TAG_MAX, claim_mode: str = "gen_cas") -> Pool:
    """specs: idx -> (page_or_None, state, gen, next_idx_or_None)."""
    p = Pool(cap, tag_max=tag_max, claim_mode=claim_mode)
    for idx, (page, state, gen, nxt) in specs.items():
        p.slots[idx] = {"page": page, "state": state, "gen": gen,
                        "next": p.nil if nxt is None else nxt}
        if page is not None:
            p.created.add(page)
        if state == "RETIRED":
            p.pending.add(idx)
    p.head = p.make_head(p.nil if top is None else top, tag)
    p.gauge = sum(1 for s in p.slots if s["state"] == "FREE")
    return p


def check_invariants(pool: Pool, held) -> list:
    errs = []
    cap = pool.cap
    # 1) reachable stack: valid indices, no cycle, all FREE, all pages live
    seen = []
    cur_idx, cur_tag = pool.split_head(pool.head)
    if cur_tag < 1 or cur_tag > pool.tag_max:
        errs.append(f"head tag out of range: {cur_tag}")
    guard = 0
    while cur_idx != pool.nil:
        if cur_idx < 0 or cur_idx >= cap:
            errs.append(f"head points out of range idx={cur_idx}")
            break
        if cur_idx in seen:
            errs.append(f"cycle in free stack at idx={cur_idx}")
            break
        seen.append(cur_idx)
        s = pool.slots[cur_idx]
        if s["state"] != "FREE":
            errs.append(f"stack idx={cur_idx} state={s['state']} not FREE")
        if s["page"] is None:
            errs.append(f"stack idx={cur_idx} has no page")
        cur_idx = s["next"]
        guard += 1
        if guard > cap:
            errs.append("stack walk exceeded CAP")
            break
    free_slots = {i for i, s in enumerate(pool.slots) if s["state"] == "FREE"}
    if set(seen) != free_slots:
        errs.append(f"reachable FREE stack {sorted(seen)} != FREE slots {sorted(free_slots)}")
    if pool.gauge != len(free_slots):
        errs.append(f"gauge {pool.gauge} != FREE slots {len(free_slots)}")
    # 2) page ownership: every active page exactly one slot; no freed page owned
    owners = {}
    for i, s in enumerate(pool.slots):
        st, pg = s["state"], s["page"]
        if st == "EMPTY":
            if pg is not None:
                errs.append(f"EMPTY slot {i} still owns page {pg}")
        elif st in ("FREE", "TAKEN", "RETIRED"):
            if pg is None:
                errs.append(f"{st} slot {i} has no page")
            elif pg in owners:
                errs.append(f"page {pg} owned by slots {owners[pg]} and {i}")
            else:
                owners[pg] = i
            if pg in pool.freed:
                errs.append(f"freed page {pg} still referenced by slot {i}")
        elif st == "RETURNING":
            errs.append(f"quiescent slot {i} stuck RETURNING")
        else:
            errs.append(f"unknown slot state {st} at {i}")
        if s["next"] != pool.nil and (s["next"] < 0 or s["next"] >= cap):
            errs.append(f"slot {i} next out of range: {s['next']}")
    active = pool.created - pool.freed
    if set(owners) != active:
        errs.append(f"active pages {sorted(active)} != owned pages {sorted(owners)}")
    if pool.freed & pool.created != pool.freed:
        errs.append("freed set not subset of created")
    # 3) held handles 1:1 with TAKEN slots, page+gen match
    held_by_idx = {}
    for h in held:
        if h is None:
            continue
        if h.idx < 0 or h.idx >= cap:
            errs.append(f"held handle out of range: {h}")
            continue
        if h.idx in held_by_idx:
            errs.append(f"duplicate held handle for idx {h.idx}")
        held_by_idx[h.idx] = h
        s = pool.slots[h.idx]
        if s["state"] != "TAKEN":
            errs.append(f"held handle {h} but slot state {s['state']}")
        if s["page"] != h.page or s["gen"] != h.gen:
            errs.append(f"held handle {h} mismatch slot page={s['page']} gen={s['gen']}")
    taken = {i for i, s in enumerate(pool.slots) if s["state"] == "TAKEN"}
    if set(held_by_idx) != taken:
        errs.append(f"held idx {sorted(held_by_idx)} != TAKEN slots {sorted(taken)}")
    # 4) retired pending set == RETIRED slots; bounded by CAP
    retired = {i for i, s in enumerate(pool.slots) if s["state"] == "RETIRED"}
    if pool.pending != retired:
        errs.append(f"pending retired {sorted(pool.pending)} != RETIRED slots {sorted(retired)}")
    if len(pool.pending) > cap:
        errs.append("retired pending set exceeds CAP")
    return errs

def drain(gen):
    """Run a generator to completion and return its final value."""
    while True:
        try:
            next(gen)
        except StopIteration as e:
            return e.value


def run_legacy_regression():
    """Re-run M2 v3 old-protocol checker; two counterexamples must stay caught."""
    m2dir = str(Path(__file__).resolve().parent.parent / "m2")
    if m2dir not in sys.path:
        sys.path.insert(0, m2dir)
    import npt_model as m2
    cases = [
        ("topup vs take", [{"fn": "topup", "ph": "cas", "uniq": 10}, {"fn": "take", "ph": "start"}]),
        ("give vs topup", [{"fn": "give", "ph": "start", "p": "X"}, {"fn": "topup", "ph": "cas", "uniq": 20}]),
        ("take vs take", [{"fn": "take", "ph": "start"}, {"fn": "take", "ph": "start"}]),
        ("topup vs topup", [{"fn": "topup", "ph": "cas", "uniq": 30}, {"fn": "topup", "ph": "cas", "uniq": 40}]),
        ("give vs take", [{"fn": "give", "ph": "start", "p": "X"}, {"fn": "take", "ph": "start"}]),
    ]
    targets = {"topup vs take", "give vs topup"}
    out = []
    print("== legacy old-protocol counterexample regression (m2/npt_model.py unchanged checker) ==")
    for name, threads in cases:
        viol, total, states = m2.run(threads)
        print(f"[old] {name}: terminal outcomes={total} states={states} violations={len(viol)}")
        if name in targets:
            assert viol, f"old checker failed to catch expected counterexample: {name}"
            bad, slots, free, trace = viol[0]
            print("   COUNTEREXAMPLE:", bad, "final slots=", slots, "free=", free)
            for w, fn, label in trace:
                print(f"      T{w}({fn}): {label}")
        else:
            assert not viol, f"unexpected old-model violation in {name}"
        out.append({"case": name, "terminal_outcomes": total, "states": states, "violations": len(viol)})
    return out


def explore(name, pool_factory, ops_factory, validate, max_depth=28, max_nodes=500000):
    """Exhaustively enumerate scheduler choices between atomic generator steps."""
    nodes = 0
    terminals = 0
    incomplete = 0
    violations = []
    result_set = set()
    capped = False

    def replay(prefix):
        pool = pool_factory()
        gens = ops_factory(pool)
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
        return pool, gens, done, results

    def dfs(prefix):
        nonlocal nodes, terminals, incomplete, capped
        if nodes >= max_nodes:
            capped = True
            return
        nodes += 1
        st = replay(prefix)
        if st is None:
            return
        pool, gens, done, results = st
        active = [i for i, d in enumerate(done) if not d]
        if not active:
            terminals += 1
            errs = validate(pool, results)
            result_set.add(tuple((i, repr(r)) for i, r in enumerate(results)))
            if errs:
                violations.append((list(prefix), errs))
            return
        if len(prefix) >= max_depth:
            incomplete += 1
            return
        for i in active:
            dfs(prefix + [i])

    dfs([])
    ok = (not violations) and (not capped) and terminals > 0
    print(f"[exhaustive] {name}: terminals={terminals} distinct_results={len(result_set)} "
          f"nodes={nodes} incomplete_depth={incomplete} capped={capped} violations={len(violations)}")
    if violations:
        for prefix, errs in violations[:3]:
            print("   VIOLATION schedule=", prefix, "errors=", errs)
    assert ok, f"exhaustive scenario {name} failed"
    return {"name": name, "terminals": terminals, "nodes": nodes,
            "incomplete": incomplete, "violations": len(violations)}


def basic_held(results, take_indices):
    return [results[i] for i in take_indices if results[i] is not None]


def run_exhaustive():
    out = []
    print("== exhaustive small-CAP concurrent interleavings (candidate protocol) ==")

    # 1) two takers on CAP=1: exactly one wins, the other sees empty
    def val_take1(pool, res):
        errs = check_invariants(pool, [r for r in res if r is not None])
        if len([r for r in res if r is not None]) != 1:
            errs.append(f"expected exactly one take success, got {res}")
        if len([r for r in res if r is None]) != 1:
            errs.append(f"expected exactly one empty result, got {res}")
        return errs
    out.append(explore("take_vs_take(CAP=1)", lambda: build_prefilled(1),
                       lambda p: [p.take(), p.take()], val_take1))

    # 2) two takers on CAP=2: both succeed on distinct pages; one owner each
    def val_take2(pool, res):
        hs = [r for r in res if r is not None]
        errs = check_invariants(pool, hs)
        if len(hs) != 2 or len({h.page for h in hs}) != 2:
            errs.append(f"expected two distinct handles, got {hs}")
        return errs
    out.append(explore("take_vs_take(CAP=2)", lambda: build_prefilled(2),
                       lambda p: [p.take(), p.take()], val_take2))

    # 3) three takers on CAP=2: two pages, one None
    def val_take3(pool, res):
        hs = [r for r in res if r is not None]
        errs = check_invariants(pool, hs)
        if len(hs) != 2 or sum(1 for r in res if r is None) != 1:
            errs.append(f"expected 2 handles + 1 None, got {res}")
        return errs
    out.append(explore("take_x3_empty(CAP=2)", lambda: build_prefilled(2),
                       lambda p: [p.take(), p.take(), p.take()], val_take3))

    # 4) pop vs topup push(CAP=2: one FREE, one EMPTY)
    def mk_pop_topup():
        return build_custom(2, {0: ("P0", "FREE", 1, None), 1: (None, "EMPTY", 0, None)}, top=0)
    def val_pop_topup(pool, res):
        errs = []
        if res[0] is None:
            errs.append("take failed: expected a page (stack had one free or topup added one)")
        if res[1] != "OK":
            errs.append(f"topup expected OK, got {res[1]}")
        errs += check_invariants(pool, [res[0]] if res[0] is not None else [])
        return errs
    out.append(explore("pop_vs_topup(CAP=2)", mk_pop_topup,
                       lambda p: [p.take(), p.topup_push(1)], val_pop_topup))

    # 5) give_back push vs topup push(CAP=2: slot0 TAKEN, slot1 EMPTY)
    h0 = Handle("P0", 0, 2)
    def mk_give_topup():
        return build_custom(2, {0: ("P0", "TAKEN", 2, None), 1: (None, "EMPTY", 0, None)}, top=None)
    def val_give_topup(pool, res):
        errs = []
        if res[0] != "OK":
            errs.append(f"give_back expected OK, got {res[0]}")
        if res[1] != "OK":
            errs.append(f"topup expected OK, got {res[1]}")
        errs += check_invariants(pool, [])
        if pool.gauge != 2:
            errs.append(f"expected 2 FREE after both pushes, gauge={pool.gauge}")
        return errs
    out.append(explore("give_vs_topup(CAP=2)", mk_give_topup,
                       lambda p: [p.give_back(h0), p.topup_push(1)], val_give_topup))

    # 6) give_back push vs take pop(CAP=2: slot0 TAKEN P0, slot1 FREE P1)
    def mk_give_take():
        return build_custom(2, {0: ("P0", "TAKEN", 2, None), 1: ("P1", "FREE", 1, None)}, top=1)
    def val_give_take(pool, res):
        errs = []
        if res[0] != "OK":
            errs.append(f"give_back expected OK, got {res[0]}")
        if res[1] is None:
            errs.append("take unexpectedly got None")
        errs += check_invariants(pool, [res[1]] if res[1] is not None else [])
        return errs
    out.append(explore("give_vs_take(CAP=2)", mk_give_take,
                       lambda p: [p.give_back(h0), p.take()], val_give_take))

    # 7) concurrent double give_back with the same valid handle: one OK, one rejected
    def val_double(pool, res):
        errs = []
        if sorted(res) != ["OK", "REJECTED"]:
            errs.append(f"double give expected [OK, REJECTED], got {res}")
        errs += check_invariants(pool, [])
        return errs
    out.append(explore("double_give_same_handle(CAP=2)", mk_give_topup,
                       lambda p: [p.give_back(h0), p.give_back(h0)], val_double))

    # 8) give_back anomaly -> RETIRED + concurrent reclaim (may catch it or not)
    def val_retire(pool, res):
        errs = []
        if res[0] != "RETIRED":
            errs.append(f"anomalous give_back expected RETIRED, got {res[0]}")
        errs += check_invariants(pool, [])
        if pool.slots[0]["state"] not in ("RETIRED", "EMPTY"):
            errs.append(f"slot0 state after retire/reclaim = {pool.slots[0]['state']}")
        return errs
    out.append(explore("retire_vs_reclaim(CAP=2)", mk_give_topup,
                       lambda p: [p.give_back(h0, force_anomaly=True), p.reclaim()], val_retire))
    return out


def run_contracts():
    print("== sequential API contracts, empty pool, retired-full and release ==")
    # empty pool / distinct ownership / double + stale give rejection
    p = build_prefilled(2)
    h1 = drain(p.take())
    h2 = drain(p.take())
    h3 = drain(p.take())
    assert h1 is not None and h2 is not None and h3 is None
    assert h1.page != h2.page and {h1.page, h2.page} == {"P0", "P1"}
    assert check_invariants(p, [h1, h2]) == []
    assert drain(p.give_back(h1)) == "OK"
    assert drain(p.give_back(h1)) == "REJECTED"  # double return
    assert p.slots[h1.idx]["state"] == "FREE"
    assert check_invariants(p, [h2]) == []
    # stale gen after slot re-taken
    h1b = drain(p.take())
    assert h1b is not None and h1b.page == h1.page and h1b.gen > h1.gen
    assert drain(p.give_back(h1)) == "REJECTED"  # expired generation
    assert p.slots[h1b.idx]["state"] == "TAKEN"
    assert check_invariants(p, [h1b, h2]) == []
    # wrong page / wrong index / None handles must reject and not touch slots
    bad = [None, Handle("P1", h2.idx, h2.gen), Handle("NOPE", h2.idx, h2.gen),
           Handle(h2.page, 9, h2.gen)]
    for bh in bad:
        assert drain(p.give_back(bh)) == "REJECTED"
    assert check_invariants(p, [h1b, h2]) == []
    print("[contract] empty->None, unique pages, double/stale/bad handle rejected: PASS")
    print(f"           counters: {json.dumps({k:p.c[k] for k in ('take_ok','take_empty','give_ok','give_rejected')}, sort_keys=True)}")

    # topup only accepts EMPTY; skip FREE/TAKEN/RETIRED
    pt = build_custom(4, {
        0: ("P0", "FREE", 1, None),
        1: ("P1", "TAKEN", 2, None),
        2: ("P2", "RETIRED", 3, None),
        3: (None, "EMPTY", 0, None),
    }, top=0)
    ht = Handle("P1", 1, 2)
    assert check_invariants(pt, [ht]) == []
    assert drain(pt.topup_push(0)) == "SKIP"
    assert drain(pt.topup_push(1)) == "SKIP"
    assert drain(pt.topup_push(2)) == "SKIP"
    assert drain(pt.topup_push(3)) == "OK"
    assert check_invariants(pt, [ht]) == []
    assert pt.gauge == 2 and pt.c["topup_skipped"] == 3 and pt.c["topup_ok"] == 1
    print("[contract] topup only EMPTY; skips FREE/TAKEN/RETIRED: PASS")

    # retired pending set capacity CAP: retire all slots, no EMPTY for topup, then reclaim
    pr = build_custom(3, {
        0: ("P0", "TAKEN", 2, None),
        1: ("P1", "TAKEN", 2, None),
        2: ("P2", "TAKEN", 2, None),
    }, top=None)
    hs = [Handle(f"P{i}", i, 2) for i in range(3)]
    for h in hs:
        assert drain(pr.give_back(h, force_anomaly=True)) == "RETIRED"
    assert len(pr.pending) == pr.cap == 3 and check_invariants(pr, []) == []
    assert drain(pr.take()) is None
    for i in range(3):
        assert drain(pr.topup_push(i)) == "SKIP"  # all RETIRED, no EMPTY
    drain(pr.reclaim())
    assert len(pr.pending) == 0 and set(pr.freed) == {"P0", "P1", "P2"}
    assert check_invariants(pr, []) == []
    print("[contract] retired pending set full(CAP=3) then reclaim all: PASS")

    # PASSIVE release: frees FREE+RETIRED, leaves TAKEN to npt_cleanup; idempotent
    pd = build_custom(3, {
        0: ("P0", "FREE", 1, None),
        1: ("P1", "TAKEN", 2, None),
        2: ("P2", "RETIRED", 3, None),
    }, top=0)
    hrel = Handle("P1", 1, 2)
    out1 = pd.release()
    assert sorted(out1["freed"]) == ["P0", "P2"] and out1["left_taken"] == ["P1"]
    assert pd.freed == {"P0", "P2"} and "P1" not in pd.freed
    assert pd.slots[0]["state"] == "EMPTY" and pd.slots[2]["state"] == "EMPTY"
    assert pd.slots[1]["state"] == "TAKEN" and pd.slots[1]["page"] == "P1"
    assert pd.head == pd.make_head(pd.nil, 1) and pd.gauge == 0 and not pd.pending
    out2 = pd.release()
    assert out2["freed"] == [] and out2["left_taken"] == ["P1"]
    assert pd.freed == {"P0", "P2"}
    print("[contract] release frees FREE+RETIRED, leaves TAKEN for cleanup, idempotent: PASS")
    return {"release_freed": sorted(out1["freed"]), "release_left_taken": out1["left_taken"]}


def run_directed_aba_and_wrap():
    print("== directed head-tag ABA and tag-wrap fail-closed tests ==")
    # T1 snapshots head=(slot1,tag1), pauses before CAS. T2 pops slot1, then
    # pushes same slot1 back: head is again slot1 but tag=3. T1 old CAS must fail.
    pool = build_prefilled(2)
    t1 = pool.take()
    while True:
        action = next(t1)
        if action == "take_before_cas":
            break
    snap = pool.split_head(pool.head)
    h2 = drain(pool.take())
    assert h2 is not None and h2.page == "P1" and h2.idx == 1
    assert drain(pool.give_back(h2)) == "OK"
    now = pool.split_head(pool.head)
    assert snap[0] == now[0] == 1 and snap[1] != now[1], (snap, now)
    h1 = drain(t1)
    assert h1 is not None and h1.page == "P1" and h1.idx == 1
    assert h1.gen > h2.gen
    assert pool.c["aba_rejections"] >= 1
    assert drain(pool.give_back(h2)) == "REJECTED"  # stale handle after ABA
    assert check_invariants(pool, [h1]) == []
    print(f"[ABA] old-head idx={snap[0]} tag={snap[1]} vs current idx={now[0]} tag={now[1]}; "
          f"CAS rejected={pool.c['aba_rejections']}, stale handle rejected, final gen={h1.gen}: PASS")

    # Tag-wrap fail-closed: at tag_max, take refuses, valid give_back retires (no
    # CAS publishing tag 0), topup aborts and PASSIVE frees its fresh page.
    pw = build_custom(2, {0: ("P0", "TAKEN", 2, None), 1: ("P1", "FREE", 1, None)},
                      top=1, tag=3, tag_max=3)
    hw = Handle("P0", 0, 2)
    assert drain(pw.take()) is None  # tag max -> refuse, no CAS wrap to 0
    assert drain(pw.give_back(hw)) == "RETIRED"
    assert pw.head == pw.make_head(1, 3) and pw.gauge == 1
    assert check_invariants(pw, []) == []
    drain(pw.reclaim())
    assert pw.slots[0]["state"] == "EMPTY" and "P0" in pw.freed
    assert check_invariants(pw, []) == []
    pt = build_custom(2, {0: (None, "EMPTY", 0, None), 1: ("P1", "FREE", 1, None)},
                      top=1, tag=3, tag_max=3)
    assert drain(pt.topup_push(0)) == "ABORT"
    assert pt.slots[0]["state"] == "EMPTY" and pt.head == pt.make_head(1, 3)
    assert check_invariants(pt, []) == []
    assert pw.head != 0 and pt.head != 0 and pw.c["tag_wrap_refusals"] >= 1
    print("[wrap] tag_max reached: take refused, give_back RETIRED, topup abort+freed, "
          "no head tag wrapped to 0: PASS")
    return {"aba_rejections": pool.c["aba_rejections"], "tag_wrap_refusals": pw.c["tag_wrap_refusals"]}


def run_f1_regression():
    """F1/F2 directed regression: G2 validates old H and pauses before claim;
    G1 fully returns H; T takes the slot with a new handle; G2 resumes its claim.

    legacy_state_only reproduces the pre-t14 C/model bug (claim checks state only;
    post-claim gen mismatch retires the new owner T's slot -> PASSIVE reclaim
    frees T's still-owned page). gen_cas is the fixed t14 protocol and must
    reject G2 with zero slot/pending changes, leaving T's handle valid."""
    print("== F1/F2 regression: stale giver validated, then return + re-take before its claim ==")
    h_old = Handle("P0", 0, 2)
    # --- pre-fix vulnerable shape: must reproduce the violation ---
    pv = build_custom(1, {0: ("P0", "TAKEN", 2, None)}, top=None, claim_mode="legacy_state_only")
    g2 = pv.give_back(h_old)
    assert next(g2) == "gb_start"
    assert next(g2) == "gb_validated"   # G2 snapshot: TAKEN, gen=2, page=P0 passed
    assert next(g2) == "gb_claim"       # G2 paused immediately before its claim write
    assert pv.slots[0] == {"page": "P0", "state": "TAKEN", "gen": 2, "next": pv.nil}
    assert drain(pv.give_back(h_old)) == "OK"   # G1 returns the same H completely
    ht = drain(pv.take())                        # T takes the slot: new handle, gen=4
    assert ht is not None and ht.idx == 0 and ht.page == "P0" and ht.gen == 4, ht
    r2_legacy = drain(g2)                         # G2 resumes its state-only claim
    assert r2_legacy == "RETIRED", r2_legacy
    errs_before = check_invariants(pv, [ht])
    assert errs_before, "legacy F1 regression did not reproduce a violation"
    # PASSIVE reclaim then frees P0 while T still holds ht -> UAF / stale ownership.
    drain(pv.reclaim())
    assert pv.slots[0]["state"] == "EMPTY" and "P0" in pv.freed
    errs_after = check_invariants(pv, [ht])
    assert errs_after and len(errs_after) >= len(errs_before)
    print(f"[F1-pre-fix legacy_state_only] G2(stale)={r2_legacy}, T={ht}, slot0={pv.slots[0]};")
    print(f"    violations_before_reclaim={len(errs_before)}: {errs_before[0]}")
    print(f"    after reclaim: P0_freed={'P0' in pv.freed} while T still holds {ht}; violations={len(errs_after)} -> UAF reproduced")
    # --- fixed t14 protocol: identical schedule, zero violations ---
    pf = build_custom(1, {0: ("P0", "TAKEN", 2, None)}, top=None, claim_mode="gen_cas")
    g2 = pf.give_back(h_old)
    assert next(g2) == "gb_start"
    assert next(g2) == "gb_validated"
    assert next(g2) == "gb_claim"
    assert pf.slots[0] == {"page": "P0", "state": "TAKEN", "gen": 2, "next": pf.nil}
    assert drain(pf.give_back(h_old)) == "OK"   # G1 completes
    ht = drain(pf.take())                        # T gets new handle gen=4
    assert ht is not None and ht.idx == 0 and ht.page == "P0" and ht.gen == 4, ht
    r2_fixed = drain(g2)                         # G2 resumes: gen CAS g->g+1 must fail
    assert r2_fixed == "REJECTED", r2_fixed
    assert pf.slots[0]["state"] == "TAKEN" and pf.slots[0]["gen"] == 4 and pf.slots[0]["page"] == "P0"
    assert not pf.pending and pf.c["retired"] == 0 and pf.c["give_claim_mismatch"] >= 1
    assert check_invariants(pf, [ht]) == []
    assert drain(pf.give_back(ht)) == "OK"       # T's own handle still works
    assert check_invariants(pf, []) == []
    print(f"[F1-fixed gen_cas] same schedule: G2(stale)={r2_fixed}, slot0 stays TAKEN(P0,gen=4) for T, pending=0, retired=0, T.give_back=OK, violations=0: PASS")
    return {
        "legacy_reproduced": {
            "g2_result": r2_legacy,
            "violations_before_reclaim": len(errs_before),
            "uaf_page_freed_after_reclaim": True,
            "violations_after_reclaim": len(errs_after),
        },
        "fixed": {
            "g2_result": r2_fixed,
            "retired": 0,
            "give_claim_mismatch": pf.c["give_claim_mismatch"],
            "violations": 0,
        },
    }


def run_stress(rounds=2500, cap=3, seed=20261220):
    print(f"== random interleaving stress (CAP={cap}, rounds={rounds}, seed={seed}) ==")
    rnd = random.Random(seed)
    pool = build_prefilled(cap)
    held = []
    errors = []
    overlap = {"take_topup": 0, "give_topup": 0, "give_take": 0, "double_give": 0, "retire": 0, "reclaim": 0}
    total_ops = 0
    for rnd_i in range(rounds):
        ops = []  # list of (kind, arg)
        used_handles = set()
        empties = [i for i, s in enumerate(pool.slots) if s["state"] == "EMPTY"]
        if empties and rnd.random() < 0.45:
            ops.append(("topup", rnd.choice(empties)))
        if pool.pending and rnd.random() < 0.55:
            ops.append(("reclaim", None))

        def pick_held():
            cand = [h for h in held if h.idx not in used_handles]
            if not cand:
                return None
            return rnd.choice(cand)

        r = rnd.random()
        if held and r < 0.12:
            h = pick_held()
            if h is not None:
                used_handles.add(h.idx)
                held.remove(h)
                ops.append(("give_dbl", h))
                ops.append(("give_dbl", h))
                overlap["double_give"] += 1
        elif held and r < 0.22:
            h = pick_held()
            if h is not None:
                used_handles.add(h.idx)
                held.remove(h)
                ops.append(("give_anom", h))
                overlap["retire"] += 1
        elif held and r < 0.40:
            h = pick_held()
            if h is not None:
                used_handles.add(h.idx)
                held.remove(h)
                ops.append(("give", h))
        elif held and r < 0.52:
            h = pick_held()
            if h is not None:
                ops.append(("give_stale", h))
        ntakes = rnd.choices([0, 1, 2], weights=[0.30, 0.45, 0.25])[0]
        for _ in range(ntakes):
            ops.append(("take", None))
        if not ops:
            ops.append(("take", None))
        if any(k == "take" for k, _ in ops) and any(k == "topup" for k, _ in ops):
            overlap["take_topup"] += 1
        if any(k in ("give", "give_dbl", "give_anom") for k, _ in ops) and any(k == "topup" for k, _ in ops):
            overlap["give_topup"] += 1
        if any(k == "take" for k, _ in ops) and any(k in ("give", "give_dbl", "give_anom") for k, _ in ops):
            overlap["give_take"] += 1
        if any(k == "reclaim" for k, _ in ops):
            overlap["reclaim"] += 1

        gens = []
        for kind, arg in ops:
            if kind == "take":
                gens.append(pool.take())
            elif kind in ("give", "give_dbl"):
                gens.append(pool.give_back(arg))
            elif kind == "give_anom":
                gens.append(pool.give_back(arg, force_anomaly=True))
            elif kind == "give_stale":
                # stale generation (one below the live handle) or wrong page
                if rnd.random() < 0.5:
                    stale = Handle(arg.page, arg.idx, arg.gen - 1)
                else:
                    stale = Handle(arg.page + "_STALE", arg.idx, arg.gen)
                gens.append(pool.give_back(stale))
            elif kind == "topup":
                gens.append(pool.topup_push(arg))
            elif kind == "reclaim":
                gens.append(pool.reclaim())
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
                errors.append(f"round {rnd_i}: livelock during scheduler steps")
                active.clear()
        total_ops += len(ops)
        # process results / update held
        dbl_results = [results[i] for i, (k, _) in enumerate(ops) if k == "give_dbl"]
        if any(k == "give_dbl" for k, _ in ops) and sorted(dbl_results) != ["OK", "REJECTED"]:
            errors.append(f"round {rnd_i}: double give results {dbl_results}")
        for i, (kind, arg) in enumerate(ops):
            rv = results[i]
            if kind == "take":
                if rv is not None:
                    held.append(rv)
            elif kind == "give":
                if rv != "OK":
                    errors.append(f"round {rnd_i}: valid give_back returned {rv} for {arg}")
            elif kind == "give_anom":
                if rv != "RETIRED":
                    errors.append(f"round {rnd_i}: anomalous give_back returned {rv}")
            elif kind == "give_stale":
                if rv != "REJECTED":
                    errors.append(f"round {rnd_i}: stale give_back returned {rv}")
            elif kind == "topup":
                if rv not in ("OK", "SKIP"):
                    errors.append(f"round {rnd_i}: topup returned {rv}")
            elif kind == "reclaim":
                pass
        errs = check_invariants(pool, held)
        if errs:
            errors.append(f"round {rnd_i}: invariants: {errs}")
            break
    print(f"[stress] rounds={rounds} ops={total_ops} errors={len(errors)}")
    print(f"[stress] counters={json.dumps(pool.c, sort_keys=True)}")
    print(f"[stress] overlap_rounds={json.dumps(overlap, sort_keys=True)}")
    if errors:
        for e in errors[:5]:
            print("   ERROR:", e)
    assert not errors, "random stress failed"
    assert pool.c["take_ok"] > 100 and pool.c["give_ok"] > 100 and pool.c["topup_ok"] > 100
    assert pool.c["retired"] > 0 and pool.c["reclaimed"] > 0
    assert overlap["take_topup"] > 10 and overlap["give_topup"] > 10
    return {"rounds": rounds, "ops": total_ops, "errors": len(errors), "counters": pool.c, "overlap": overlap}


def main():
    t0 = time.time()
    legacy = run_legacy_regression()
    ex = run_exhaustive()
    contracts = run_contracts()
    directed = run_directed_aba_and_wrap()
    f1 = run_f1_regression()
    stress = run_stress()
    print("== SUMMARY ==")
    print(json.dumps({
        "legacy_target_counterexamples": [x for x in legacy if x["case"] in ("topup vs take", "give vs topup")],
        "exhaustive": ex,
        "contracts": contracts,
        "directed": directed,
        "f1_regression": f1,
        "stress": {"rounds": stress["rounds"], "ops": stress["ops"], "errors": stress["errors"], "overlap": stress["overlap"]},
        "elapsed_sec": round(time.time() - t0, 3),
    }, indent=2, sort_keys=True))
    print("RESULT: ALL CHECKS PASSED")


if __name__ == "__main__":
    main()
