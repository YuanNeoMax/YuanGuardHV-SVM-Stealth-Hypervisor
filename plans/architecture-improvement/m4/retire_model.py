#!/usr/bin/env python3
"""ARCH-01c offline model: reader epoch + merge deferred retire/reclaim + leaf-writer gate.

Shapes:
  OLD (01b): reader obtains PT VA with no epoch protection; merge validates leaves
             then CASes PDE small->large and directly frees the PT (reserve handle
             is leaked). A leaf writer can modify a leaf between validation and CAS
             and the collapse silently drops that change.
  NEW (01c candidate):
    * Reader epoch: global epoch + fixed lock-free reader slots. Reader reads epoch,
      publishes slot=(epoch+1), later exits. Merge after PDE CAS increments epoch and
      retires slot with retire_epoch=old epoch. Reclaim only when no active reader
      epoch <= retire_epoch.
    * Registry slot itself is the retirement record: state READY/LEASED -> RETIRING,
      va/pa/reserve handle retained, slot not reusable until PASSIVE reclaim.
      Reclaim gives back reserve-origin pages via ARCH-01a generation give_back (or
      frees alloc-origin pages) exactly once and resets the slot EMPTY. Rejected
      give_back is quarantined BROKEN fail-closed (never freed/reused).
    * access word: bit63 GATE, low bits active leaf-writer count. Merge CAS 0->GATE
      before validation/CAS; leaf writers CAS count++ only when GATE clear.
      Merge gate fails BUSY if any writer active; writers fail BUSY under gate.
      Merge keeps GATE on RETIRING; reclaim requires access==GATE and clears it.
    * Capacity: registry slots are bounded; RETIRING may fill them (split refuses
      full); reclaim restores capacity. Reader slots bounded; exhaustion fails reader.

Generators yield at scheduling points; invariants checked at quiescent points.
"""
from __future__ import annotations
import json
import random
import time
from dataclasses import dataclass

EMPTY, READY, LEASED, RETIRING, RECLAIMING, BROKEN = 0, 2, 3, 4, 5, 6
GATE = 1 << 63
WRITER_MASK = GATE - 1
MAX_WRITERS = 1 << 20
INF_EPOCH = 1 << 80


@dataclass(frozen=True)
class RHandle:
    page: str
    idx: int
    gen: int
    pa: int


class ResPool:
    def __init__(self, n):
        self.pages = [f'RP{i}' for i in range(n)]
        self.pa = [0x100000 + i * 0x1000 for i in range(n)]
        self.state = ['FREE'] * n
        self.gen = [1] * n
        self.c = {'take_ok': 0, 'take_empty': 0, 'give_ok': 0, 'give_rejected': 0}

    def take(self):
        for i in range(len(self.pages)):
            if self.state[i] == 'FREE':
                self.state[i] = 'TAKEN'
                self.gen[i] += 1
                self.c['take_ok'] += 1
                return RHandle(self.pages[i], i, self.gen[i], self.pa[i])
        self.c['take_empty'] += 1
        return None

    def give_back(self, h):
        if h is None or h.idx < 0 or h.idx >= len(self.pages) or not isinstance(h, RHandle):
            self.c['give_rejected'] += 1
            return 'REJECTED'
        if (self.state[h.idx] != 'TAKEN' or self.gen[h.idx] != h.gen
                or self.pages[h.idx] != h.page or self.pa[h.idx] != h.pa):
            self.c['give_rejected'] += 1
            return 'REJECTED'
        self.state[h.idx] = 'FREE'
        self.gen[h.idx] += 1
        self.c['give_ok'] += 1
        return 'OK'

    def taken(self):
        return [RHandle(self.pages[i], i, self.gen[i], self.pa[i])
                for i in range(len(self.pages)) if self.state[i] == 'TAKEN']


class PT:
    def __init__(self, ptid, pa, va, origin, handle, region):
        self.id = ptid
        self.pa = pa
        self.va = va
        self.origin = origin
        self.handle = handle
        self.region = region
        self.status = 'live'      # live / retired / freed / rolled_back
        self.free_events = 0
        self.remap = False        # True = leaf no longer identities -> merge must refuse
        self.version = 0
        self.slot_idx = None


class Region:
    def __init__(self, rid, base):
        self.id = rid
        self.base = base
        self.pde = ('L', base)


class RetireSystem:
    def __init__(self, reg_cap=3, rd_cap=4, res_n=16, reject_giveback=False):
        self.reg_cap = reg_cap
        self.rd_cap = rd_cap
        self.res = ResPool(res_n)
        self.reject_giveback = reject_giveback
        self.epoch = 0
        self.rd_slots = [0] * rd_cap   # 0=free; else epoch+1
        self.slots = [self._new_slot() for _ in range(reg_cap)]
        self.regions = []
        self.pts = {}
        self.next_pt = 0
        self.alloc_pages = 0
        self.c = {k: 0 for k in (
            'split_ok', 'split_already', 'split_refused_full', 'split_refused_res',
            'split_retry', 'rolled_back', 'merge_ok', 'merge_already', 'merge_busy',
            'merge_invalid', 'merge_stale', 'merge_retry', 'merge_cas_fail',
            'merge_gate_ok', 'epoch_inc', 'reader_va', 'reader_nopt', 'reader_miss',
            'reader_full', 'reader_uaf', 'writer_ok', 'writer_busy', 'writer_stale',
            'writer_full', 'lost_write', 'reclaimed', 'give_ok', 'give_retired',
            'give_rejected', 'quarantine', 'alloc_freed', 'retired_pending',
            'reclaim_blocked_reader', 'reclaim_blocked_access', 'double_free',
            'unsafe_free', 'anomalies', 'cleanup_freed', 'cleanup_giveback',
        )}

    def _new_slot(self):
        return {'state': EMPTY, 'seq': 0, 'pa': None, 'va': None, 'ptid': None,
                'res_valid': 0, 'res': None, 'retire_epoch': 0, 'access': 0}

    def _add_pt(self, rid, origin):
        if origin == 'reserve':
            h = self.res.take()
            if h is None:
                return None
            self.next_pt += 1
            pid = f'T{self.next_pt}'
            pt = PT(pid, h.pa, 'VA_' + h.page, 'reserve', h, rid)
        else:
            self.alloc_pages += 1
            self.next_pt += 1
            pid = f'T{self.next_pt}'
            pa = 0x200000 + self.alloc_pages * 0x1000
            pt = PT(pid, pa, f'VA_AP{self.alloc_pages}', 'alloc', None, rid)
        self.pts[pid] = pt
        return pid

    def add_region(self, prefill_small=False, reserve=True):
        rid = len(self.regions)
        reg = Region(rid, f'B{rid}')
        self.regions.append(reg)
        if prefill_small:
            pid = self._add_pt(rid, 'reserve' if reserve else 'alloc')
            assert pid is not None
            slot_i = self._fixture_slot(pid)
            self.pts[pid].slot_idx = slot_i
            self.pts[pid].status = 'live'
            reg.pde = ('S', pid)
            self.slots[slot_i]['state'] = LEASED
        return rid

    def _fixture_slot(self, pid):
        pt = self.pts[pid]
        for i, s in enumerate(self.slots):
            if s['state'] == EMPTY:
                s['state'] = LEASED
                s['seq'] += 1
                s['pa'], s['va'], s['ptid'] = pt.pa, pt.va, pid
                s['res_valid'] = 1 if pt.origin == 'reserve' else 0
                s['res'] = pt.handle
                s['retire_epoch'] = 0
                s['access'] = 0
                return i
        raise RuntimeError('fixture registry full')

    # ---- lock-free reader epoch slots
    def rd_enter_epoch(self, e):
        for i in range(self.rd_cap):
            if self.rd_slots[i] == 0:
                self.rd_slots[i] = e + 1
                return i
        return None

    def rd_exit(self, i):
        self.rd_slots[i] = 0

    def rd_min_active(self):
        vals = [s - 1 for s in self.rd_slots if s != 0]
        return min(vals) if vals else INF_EPOCH

    # ---- split (reserve or PASSIVE alloc), simplified 01b publication
    def split(self, rid, reserve=True):
        yield 'sp_start'
        reg = self.regions[rid]
        pde0 = reg.pde
        if pde0[0] != 'L':
            self.c['split_already'] += 1
            return ('ALREADY', None)
        yield 'sp_before_claim'
        slot_i = None
        for i, s in enumerate(self.slots):
            if s['state'] == EMPTY:
                slot_i = i
                break
        if slot_i is None:
            self.c['split_refused_full'] += 1
            return ('REFUSED_FULL', None)
        pid = self._add_pt(rid, 'reserve' if reserve else 'alloc')
        if pid is None:
            self.c['split_refused_res'] += 1
            return ('REFUSED_RESERVE', None)
        pt = self.pts[pid]
        s = self.slots[slot_i]
        s['state'] = READY
        s['seq'] += 1
        s['pa'], s['va'], s['ptid'] = pt.pa, pt.va, pid
        s['res_valid'] = 1 if pt.origin == 'reserve' else 0
        s['res'] = pt.handle
        s['retire_epoch'] = 0
        s['access'] = 0
        yield 'sp_before_pde'
        if reg.pde == pde0:
            reg.pde = ('S', pid)
            s['state'] = LEASED
            pt.status = 'live'
            pt.slot_idx = slot_i
            self.c['split_ok'] += 1
            return ('OK', pid)
        # CAS failed: roll back slot/PT
        self._slot_reset(s)
        self._rollback_pt(pt)
        now = reg.pde
        if now[0] == 'S':
            self.c['split_already'] += 1
            return ('ALREADY', None)
        self.c['split_retry'] += 1
        return ('RETRY', None)

    def _slot_reset(self, s):
        s['state'] = EMPTY
        s['seq'] += 1
        s['pa'] = s['va'] = s['ptid'] = None
        s['res_valid'] = 0
        s['res'] = None
        s['retire_epoch'] = 0
        s['access'] = 0

    def _rollback_pt(self, pt):
        if pt.origin == 'reserve':
            r = self.res.give_back(pt.handle)
            if r != 'OK':
                self.c['anomalies'] += 1
        pt.status = 'rolled_back'
        self.c['rolled_back'] += 1

    # ---- pure reader: delayed epoch publish covered by rd_epoch yield
    def reader(self, rid):
        e = self.epoch
        yield 'rd_epoch'                   # read epoch, pause before publishing slot
        ri = self.rd_enter_epoch(e)
        if ri is None:
            self.c['reader_full'] += 1
            return ('READER_FULL', None)
        yield 'rd_enter'                   # published active reader slot
        reg = self.regions[rid]
        if reg.pde[0] != 'S':
            self.rd_exit(ri)
            self.c['reader_nopt'] += 1
            return ('NO_PT', None)
        pid = reg.pde[1]
        pt = self.pts[pid]
        pt_pa = pt.pa
        yield 'rd_lookup'
        if reg.pde[0] != 'S':
            self.rd_exit(ri)
            self.c['reader_nopt'] += 1
            return ('NO_PT', None)
        slot_i = None
        for i, s in enumerate(self.slots):
            if s['state'] in (READY, LEASED) and s['pa'] == pt_pa:
                slot_i = i
                break
        if slot_i is None:
            self.rd_exit(ri)
            self.c['reader_miss'] += 1
            return ('MISS', None)
        pid2 = self.slots[slot_i]['ptid']
        pt = self.pts[pid2]
        yield 'rd_got_va'                  # reader holds VA / PT reference
        if pt.status == 'freed':
            self.c['reader_uaf'] += 1
        else:
            self.c['reader_va'] += 1
        self.rd_exit(ri)
        return ('VA', pid2)

    # ---- leaf writer: shared writer count on slot.access; merge needs exclusive gate
    def leaf_writer(self, rid, remap=True):
        e = self.epoch
        yield 'lw_epoch'
        ri = self.rd_enter_epoch(e)
        if ri is None:
            self.c['reader_full'] += 1
            return ('READER_FULL', None)
        yield 'lw_enter'
        reg = self.regions[rid]
        if reg.pde[0] != 'S':
            self.rd_exit(ri)
            return ('NO_PT', None)
        pde0 = reg.pde
        pid = pde0[1]
        pt = self.pts[pid]
        slot_i = None
        for i, s in enumerate(self.slots):
            if s['state'] in (READY, LEASED) and s['pa'] == pt.pa:
                slot_i = i
                break
        if slot_i is None:
            self.rd_exit(ri)
            self.c['writer_stale'] += 1
            return ('NO_PT', None)
        yield 'lw_access'
        s = self.slots[slot_i]
        a = s['access']
        if (a & GATE) or (a & WRITER_MASK) >= MAX_WRITERS:
            self.c['writer_busy'] += 1
            self.rd_exit(ri)
            return ('BUSY', None)
        s['access'] = a + 1
        yield 'lw_acquired'
        # validate slot/PT/PDE while writer count held
        if (s['state'] not in (READY, LEASED) or s['pa'] != pt.pa
                or s['ptid'] != pid or reg.pde != pde0 or pt.status != 'live'):
            s['access'] -= 1
            self.c['writer_stale'] += 1
            self.rd_exit(ri)
            return ('STALE', None)
        yield 'lw_write'
        # merge gate cannot be set while count>0; no lost update window
        pt.remap = bool(remap)
        pt.version += 1
        self.c['writer_ok'] += 1
        s['access'] -= 1
        self.rd_exit(ri)
        return ('OK', pid)

    # ---- merge: acquire slot GATE, validate leaves, PDE CAS, epoch++/RETIRING
    def merge(self, rid):
        yield 'mg_start'
        reg = self.regions[rid]
        pde0 = reg.pde
        if pde0[0] != 'S':
            self.c['merge_already'] += 1
            return ('ALREADY', None)
        pid = pde0[1]
        pt = self.pts[pid]
        yield 'mg_gate'
        slot_i = None
        for i, s in enumerate(self.slots):
            if s['state'] in (READY, LEASED) and s['pa'] == pt.pa:
                slot_i = i
                break
        if slot_i is None:
            self.c['merge_stale'] += 1
            return ('RETRY', None)
        s = self.slots[slot_i]
        if s['access'] != 0:
            self.c['merge_busy'] += 1
            if reg.pde[0] != 'S':
                return ('ALREADY', None)
            return ('BUSY', None)
        s['access'] = GATE
        self.c['merge_gate_ok'] += 1
        yield 'mg_validated'
        # gate held: validate slot/PDE unchanged and leaves pristine
        if (s['state'] not in (READY, LEASED) or s['pa'] != pt.pa
                or s['ptid'] != pid or reg.pde != pde0 or pt.status != 'live'):
            s['access'] = 0
            self.c['merge_stale'] += 1
            now = reg.pde
            return ('ALREADY', None) if now[0] != 'S' else ('RETRY', None)
        version0 = pt.version
        if pt.remap:
            s['access'] = 0
            self.c['merge_invalid'] += 1
            return ('INVALID', None)
        yield 'mg_pde_cas'
        # Gate excludes leaf writers and other merges; PDE value CAS must still match
        if reg.pde == pde0 and pt.version == version0 and not pt.remap and pt.status == 'live':
            reg.pde = ('L', reg.base)
            retire_epoch = self.epoch
            self.epoch += 1
            self.c['epoch_inc'] += 1
            s['retire_epoch'] = retire_epoch
            s['state'] = RETIRING
            s['seq'] += 1
            pt.status = 'retired'
            self.c['merge_ok'] += 1
            self.c['retired_pending'] += 1
            return ('OK', None)
        # CAS failed / stale
        if pt.version != version0 or pt.remap:
            self.c['lost_write'] += 1
        s['access'] = 0
        self.c['merge_cas_fail'] += 1
        now = reg.pde
        return ('ALREADY', None) if now[0] != 'S' else ('RETRY', None)

    # ---- PASSIVE reclaim: only when no active reader epoch <= retire_epoch
    def reclaim(self):
        yield 'rc_start'
        reclaimed = 0
        for i in range(self.reg_cap):
            s = self.slots[i]
            if s['state'] != RETIRING:
                continue
            yield f'rc_check_{i}'
            if self.slots[i] is not s or s['state'] != RETIRING:
                continue
            if s['access'] != GATE:
                self.c['reclaim_blocked_access'] += 1
                continue
            min_e = self.rd_min_active()
            if min_e <= s['retire_epoch']:
                self.c['reclaim_blocked_reader'] += 1
                continue
            s['state'] = RECLAIMING
            s['seq'] += 1
            pt = self.pts[s['ptid']]
            if pt.status != 'retired':
                self.c['anomalies'] += 1
            if s['res_valid']:
                r = 'REJECTED' if self.reject_giveback else self.res.give_back(s['res'])
                if r == 'OK':
                    if pt.status == 'freed':
                        self.c['double_free'] += 1
                    pt.status = 'freed'
                    pt.free_events += 1
                    self.c['give_ok'] += 1
                elif r == 'RETIRED':
                    pt.status = 'freed'
                    pt.free_events += 1
                    self.c['give_retired'] += 1
                else:
                    # fail-closed quarantine: never free/reuse uncertain page
                    s['state'] = BROKEN
                    s['seq'] += 1
                    self.c['give_rejected'] += 1
                    self.c['quarantine'] += 1
                    continue
            else:
                if pt.status == 'freed':
                    self.c['double_free'] += 1
                pt.status = 'freed'
                pt.free_events += 1
                self.c['alloc_freed'] += 1
            self._slot_reset(s)
            self.c['reclaimed'] += 1
            if self.c['retired_pending'] > 0:
                self.c['retired_pending'] -= 1
            reclaimed += 1
        return ('RECLAIMED', reclaimed)

    # ---- quiescent cleanup (unload/rollback world stopped): drain LEASED + RETIRING
    def cleanup(self):
        assert all(v == 0 for v in self.rd_slots), 'active readers at cleanup'
        for s in self.slots:
            if s['state'] in (LEASED, RETIRING, BROKEN):
                pid = s['ptid']
                pt = self.pts[pid]
                if s['state'] == BROKEN:
                    continue  # fail-closed quarantine left for diagnostics/leak
                if s['res_valid']:
                    r = self.res.give_back(s['res'])
                    self.c['cleanup_giveback'] += 1
                    if r != 'OK':
                        self.c['give_rejected'] += 1
                        s['state'] = BROKEN
                        continue
                    pt.status = 'freed'
                    pt.free_events += 1
                else:
                    pt.status = 'freed'
                    pt.free_events += 1
                    self.c['cleanup_freed'] += 1
                if s['state'] == RETIRING:
                    self.c['retired_pending'] -= 1
                self._slot_reset(s)
        # teardown: all PDEs are gone with the manager
        for reg in self.regions:
            reg.pde = ('L', reg.base)
        return ('CLEANUP', None)

def drain(gen):
    while True:
        try:
            next(gen)
        except StopIteration as e:
            return e.value


def check_new(m: RetireSystem):
    errs = []
    if any(v != 0 for v in m.rd_slots):
        errs.append(f'active reader slots at quiescent: {m.rd_slots}')
    slot_pt = {}
    leased_pids = set()
    seen_pa = {}
    for i, s in enumerate(m.slots):
        st = s['state']
        if st not in (EMPTY, LEASED, RETIRING, BROKEN):
            errs.append(f'slot {i} non-quiescent state={st}')
            continue
        if st == EMPTY:
            if any(s[k] not in (None, 0) for k in ('pa', 'va', 'ptid', 'res', 'retire_epoch')) or s['access'] != 0:
                errs.append(f'EMPTY slot {i} dirty fields {s}')
            continue
        if s['ptid'] is None or s['pa'] is None or s['va'] is None:
            errs.append(f'slot {i} state {st} missing fields {s}')
            continue
        if s['pa'] in seen_pa:
            errs.append(f'duplicate slot PA {s["pa"]:#x} slots {seen_pa[s["pa"]]},{i}')
        seen_pa[s['pa']] = i
        pid = s['ptid']
        pt = m.pts.get(pid)
        if pt is None:
            errs.append(f'slot {i} references unknown PT {pid}')
            continue
        slot_pt[i] = pt
        if pt.slot_idx != i:
            errs.append(f'PT {pid} slot_idx={pt.slot_idx} but slot {i}')
        if st == LEASED:
            if s['access'] != 0:
                errs.append(f'LEASED slot {i} access={s["access"]:#x}')
            if pt.status != 'live':
                errs.append(f'LEASED slot {i} PT {pid} status={pt.status}')
            leased_pids.add(pid)
        elif st == RETIRING:
            if s['access'] != GATE:
                errs.append(f'RETIRING slot {i} access={s["access"]:#x} != GATE')
            if pt.status != 'retired':
                errs.append(f'RETIRING slot {i} PT {pid} status={pt.status}')
        elif st == BROKEN:
            if pt.status != 'retired':
                errs.append(f'BROKEN slot {i} PT {pid} status={pt.status}')
    # PDE <-> LEASED live PT bijection
    pde_live = {}
    for reg in m.regions:
        if reg.pde[0] == 'S':
            pid = reg.pde[1]
            pt = m.pts.get(pid)
            if pt is None or pt.status != 'live':
                errs.append(f'region {reg.id} PDE small PT {pid} status={None if pt is None else pt.status}')
                continue
            if pt.region != reg.id:
                errs.append(f'PT {pid} region {pt.region} != PDE region {reg.id}')
            matches = [i for i, s in enumerate(m.slots)
                       if s['state'] == LEASED and s['ptid'] == pid and s['pa'] == pt.pa and s['va'] == pt.va]
            if len(matches) != 1:
                errs.append(f'region {reg.id} PT {pid} matches {len(matches)} LEASED slots')
            pde_live[pid] = reg.id
        else:
            for pt in m.pts.values():
                if pt.region == reg.id and pt.status == 'live':
                    errs.append(f'region {reg.id} large PDE but live PT {pt.id}')
    for pid in leased_pids:
        if pid not in pde_live:
            errs.append(f'LEASED live PT {pid} not referenced by PDE small')
    # PT ledger: live/retired/freed/rolled_back
    for pid, pt in m.pts.items():
        if pt.status == 'live':
            if pid not in pde_live:
                errs.append(f'live PT {pid} not referenced')
            if pt.free_events != 0:
                errs.append(f'live PT {pid} free_events={pt.free_events}')
        elif pt.status == 'retired':
            refs = [i for i, s in enumerate(m.slots) if s['state'] in (RETIRING, BROKEN) and s['ptid'] == pid]
            if len(refs) != 1:
                errs.append(f'retired PT {pid} refs={refs}')
            if pt.free_events != 0:
                errs.append(f'retired PT {pid} free_events={pt.free_events}')
        elif pt.status == 'freed':
            if pt.free_events != 1:
                errs.append(f'freed PT {pid} free_events={pt.free_events}')
            if any(s['ptid'] == pid for s in m.slots):
                errs.append(f'freed PT {pid} still referenced by slot')
        elif pt.status == 'rolled_back':
            if pt.free_events != 0 or any(s['ptid'] == pid for s in m.slots):
                errs.append(f'rolled_back PT {pid} invalid free/ref')
        else:
            errs.append(f'PT {pid} unknown status {pt.status}')
    # Reserve handles: TAKEN == live LEASED reserve + RETIRING/BROKEN reserve
    taken = {(h.idx, h.gen, h.page, h.pa) for h in m.res.taken()}
    expected = set()
    for i, s in enumerate(m.slots):
        if s['state'] in (LEASED, RETIRING, BROKEN):
            pt = m.pts.get(s['ptid'])
            if pt is None:
                continue
            if pt.origin == 'reserve':
                h = s['res']
                if not s['res_valid'] or not isinstance(h, RHandle):
                    errs.append(f'slot {i} reserve PT {pt.id} invalid handle {h}')
                else:
                    expected.add((h.idx, h.gen, h.page, h.pa))
                    if pt.handle != h:
                        errs.append(f'slot {i} handle {h} != PT {pt.id} handle {pt.handle}')
                    if not (0 <= h.idx < len(m.res.pages) and m.res.state[h.idx] == 'TAKEN'
                            and m.res.gen[h.idx] == h.gen and m.res.pa[h.idx] == h.pa):
                        errs.append(f'slot {i} handle {h} not current TAKEN')
            elif s['res_valid']:
                errs.append(f'slot {i} alloc PT unexpectedly res_valid')
    if taken != expected:
        errs.append(f'reserve TAKEN {sorted(taken)} != expected {sorted(expected)}')
    for k in ('reader_uaf', 'lost_write', 'double_free', 'unsafe_free', 'anomalies', 'reader_miss'):
        if m.c.get(k, 0) != 0:
            errs.append(f'counter {k}={m.c[k]}')
    return errs


def explore(name, setup, op_makers, validator=None, checker=check_new, max_depth=48, max_nodes=600000, expect_violations=False):
    nodes = terminals = incomplete = 0
    violations = []
    outcomes = set()
    capped = False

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
            errs = checker(sys)
            if validator is not None:
                errs = errs + validator(sys, results)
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
    if expect_violations:
        ok = bool(violations) and (not capped) and terminals > 0
    else:
        ok = (not violations) and (not capped) and terminals > 0
    print(f'[exhaustive] {name}: terminals={terminals} outcomes={len(outcomes)} nodes={nodes} '
          f'incomplete_depth={incomplete} capped={capped} violations={len(violations)}')
    for results, errs, sys in violations[:2]:
        print('   VIOLATION results=', results, 'errors=', errs[:3])
    if outcomes:
        sample = sorted(outcomes)[:3]
        print('   outcomes sample=', sample)
    assert ok, f'scenario failed: {name}'
    return {'name': name, 'terminals': terminals, 'nodes': nodes,
            'violations': len(violations), 'outcomes': sorted(outcomes)}


def run_new_exhaustive():
    out = []
    print('== NEW protocol exhaustive interleavings ==')

    def setup_small(reg_cap=3, rd_cap=4, res_n=4, reserve=True):
        m = RetireSystem(reg_cap=reg_cap, rd_cap=rd_cap, res_n=res_n)
        m.add_region(prefill_small=True, reserve=reserve)
        return m

    # A) reader holds VA vs merge retire vs reclaim
    out.append(explore('reader_vs_merge_vs_reclaim', lambda: setup_small(), [
        lambda m: m.reader(0), lambda m: m.merge(0), lambda m: m.reclaim()]))

    # B) leaf writer (remap) vs merge validate/CAS vs reclaim
    def val_leaf_merge(m, res):
        errs = []
        # successful writer (remap=True) and successful merge cannot coexist on same PT
        if m.c['writer_ok'] > 0 and m.c['merge_ok'] > 0:
            errs.append('writer_ok and merge_ok both occurred on same dirty PT')
        return errs
    out.append(explore('leaf_writer_vs_merge_vs_reclaim', lambda: setup_small(), [
        lambda m: m.leaf_writer(0, True), lambda m: m.merge(0), lambda m: m.reclaim()], val_leaf_merge))

    # C) two merges + reclaim
    out.append(explore('merge_vs_merge_vs_reclaim', lambda: setup_small(), [
        lambda m: m.merge(0), lambda m: m.merge(0), lambda m: m.reclaim()]))

    # D) merge retires old PT, split creates new PT, reclaim old
    out.append(explore('merge_vs_split_vs_reclaim', lambda: setup_small(), [
        lambda m: m.merge(0), lambda m: m.split(0, True), lambda m: m.reclaim()]))
    return out


# ================= OLD (01b) residual shapes: direct free, no epoch/gate =================
class OldSys:
    def __init__(self, reserve=True):
        self.res = ResPool(4)
        self.epoch = 0
        self.regions = [Region(0, 'B0')]
        self.pts = {}
        if reserve:
            h = self.res.take()
            self.pts['O1'] = PT('O1', h.pa, 'VA_' + h.page, 'reserve', h, 0)
        else:
            self.pts['O1'] = PT('O1', 0x200000, 'VA_AP1', 'alloc', None, 0)
        self.pt = self.pts['O1']
        self.regions[0].pde = ('S', 'O1')
        self.c = {'reader_uaf': 0, 'reader_ok': 0, 'writer_ok': 0, 'merge_ok': 0,
                  'merge_invalid': 0, 'lost_write': 0}

    def old_reader(self):
        yield 'or_start'
        reg = self.regions[0]
        if reg.pde[0] != 'S':
            return ('NO_PT', None)
        pt = self.pts[reg.pde[1]]
        yield 'or_got_va'
        if pt.status == 'freed':
            self.c['reader_uaf'] += 1
        else:
            self.c['reader_ok'] += 1
        return ('VA', pt.id)

    def old_writer(self):
        yield 'ow_start'
        reg = self.regions[0]
        if reg.pde[0] != 'S':
            return ('NO_PT', None)
        pt = self.pts[reg.pde[1]]
        yield 'ow_before_write'
        if pt.status != 'live':
            return ('STALE', None)
        pt.remap = True
        pt.version += 1
        self.c['writer_ok'] += 1
        return ('OK', pt.id)

    def old_merge(self):
        yield 'om_start'
        reg = self.regions[0]
        if reg.pde[0] != 'S':
            return ('ALREADY', None)
        pt = self.pts[reg.pde[1]]
        yield 'om_validated'
        if pt.status != 'live':
            return ('STALE', None)
        if pt.remap:
            self.c['merge_invalid'] += 1
            return ('INVALID', None)
        version0 = pt.version
        yield 'om_before_cas'
        if reg.pde[0] == 'S':
            reg.pde = ('L', reg.base)
            # OLD 01b behavior: direct free, reserve handle leaked
            pt.status = 'freed'
            pt.free_events += 1
            if pt.version != version0 or pt.remap:
                self.c['lost_write'] += 1
            self.c['merge_ok'] += 1
            return ('OK', None)
        return ('ALREADY', None)


def run_old_counterexamples():
    out = []
    print('== OLD (01b) residual counterexamples (must be caught) ==')

    # O1 reader holds VA -> merge direct frees -> reader use UAF
    def val_uaf(sys, res):
        return [f'reader UAF: reader got VA then used freed PT'] if sys.c['reader_uaf'] else []
    out.append(explore('old_reader_vs_merge_direct_free_uaf',
                       lambda: OldSys(reserve=True),
                       [lambda m: m.old_reader(), lambda m: m.old_merge()],
                       val_uaf, checker=lambda m: [], expect_violations=True))

    # O2 leaf writer modifies after validate before CAS -> write lost
    def val_lost(sys, res):
        errs = []
        if sys.c['merge_ok'] and sys.c['writer_ok'] and sys.pt.status == 'freed' and sys.pt.remap:
            errs.append('leaf write lost: merge validated pristine, writer remapped, collapse freed PT')
        return errs
    out.append(explore('old_leaf_writer_vs_merge_lost_write',
                       lambda: OldSys(reserve=False),
                       [lambda m: m.old_writer(), lambda m: m.old_merge()],
                       val_lost, checker=lambda m: [], expect_violations=True))

    # O3 reserve handle leaked after old merge direct free
    def val_leak(sys, res):
        errs = []
        if sys.c['merge_ok'] and sys.pt.status == 'freed' and len(sys.res.taken()) > 0:
            errs.append(f'reserve handle leaked: PT freed directly but TAKEN={sys.res.taken()}')
        return errs
    out.append(explore('old_merge_leaks_reserve_handle',
                       lambda: OldSys(reserve=True),
                       [lambda m: m.old_merge()],
                       val_leak, checker=lambda m: [], expect_violations=True))
    return out

def run_directed():
    print('== NEW protocol directed capacity/exhaustion/quarantine/cleanup checks ==')
    out = {}

    # 1) retired slot fills registry; split refuses bounded; reclaim restores
    m = RetireSystem(reg_cap=1, rd_cap=2, res_n=2)
    m.add_region(prefill_small=True, reserve=True)
    assert drain(m.merge(0))[0] == 'OK'
    assert m.slots[0]['state'] == RETIRING
    assert drain(m.split(0, True))[0] == 'REFUSED_FULL'
    assert m.c['split_refused_full'] == 1
    assert check_new(m) == [], check_new(m)
    assert drain(m.reclaim()) == ('RECLAIMED', 1)
    assert m.slots[0]['state'] == EMPTY and m.c['give_ok'] == 1
    assert drain(m.split(0, True))[0] == 'OK'
    assert check_new(m) == [], check_new(m)
    print('[directed] queue/capacity full -> bounded split refusal -> reclaim restores EMPTY/PASS')
    out['queue_full'] = {'refused_full': 1, 'reclaimed': 1, 'give_ok': 1}

    # 2) reserve pool capacity restored by deferred give_back (no shrink per merge)
    m = RetireSystem(reg_cap=2, rd_cap=2, res_n=1)
    m.add_region(prefill_small=True, reserve=True)
    h_initial = m.res.taken()[0]
    assert drain(m.merge(0))[0] == 'OK'
    assert drain(m.split(0, True))[0] == 'REFUSED_RESERVE'
    assert len(m.res.taken()) == 1
    assert drain(m.reclaim()) == ('RECLAIMED', 1)
    assert len(m.res.taken()) == 0 and m.res.state[0] == 'FREE'
    r = drain(m.split(0, True))
    assert r[0] == 'OK', r
    h_new = m.res.taken()[0]
    assert h_new.idx == h_initial.idx and h_new.gen == h_initial.gen + 2, (h_initial, h_new)
    assert check_new(m) == [], check_new(m)
    print(f'[directed] reserve capacity restored: handle idx={h_new.idx} gen {h_initial.gen}->{h_new.gen} PASS')
    out['reserve_capacity'] = {'h_initial_gen': h_initial.gen, 'h_new_gen': h_new.gen}

    # 3) rejected give_back -> fail-closed BROKEN quarantine, no free/reuse
    m = RetireSystem(reg_cap=2, rd_cap=2, res_n=1, reject_giveback=True)
    m.add_region(prefill_small=True, reserve=True)
    assert drain(m.merge(0))[0] == 'OK'
    assert drain(m.reclaim()) == ('RECLAIMED', 0)
    assert m.slots[0]['state'] == BROKEN and m.c['quarantine'] == 1
    pt = m.pts[m.slots[0]['ptid']]
    assert pt.status == 'retired' and pt.free_events == 0
    assert len(m.res.taken()) == 1
    assert check_new(m) == [], check_new(m)
    assert drain(m.reclaim()) == ('RECLAIMED', 0)
    assert pt.free_events == 0 and m.c['quarantine'] == 1
    print('[directed] rejected give_back -> BROKEN quarantine, page not freed/reused, no double free/PASS')
    out['quarantine'] = {'quarantine': 1, 'pt_free_events': 0}

    # 4) reader slot exhaustion fails closed; later reader succeeds after exit
    m = RetireSystem(reg_cap=1, rd_cap=1, res_n=1)
    m.add_region(prefill_small=True, reserve=True)
    g1 = m.reader(0)
    acts = []
    while True:
        a = next(g1)
        acts.append(a)
        if a == 'rd_got_va':
            break
    assert drain(m.reader(0))[0] == 'READER_FULL'
    assert m.c['reader_full'] == 1
    r1 = drain(g1)
    assert r1[0] == 'VA', r1
    assert drain(m.reader(0))[0] == 'VA'
    assert check_new(m) == [], check_new(m)
    print('[directed] reader slot full -> READER_FULL fail-closed; after exit next reader VA/PASS')
    out['reader_full'] = {'reader_full': 1, 'r1': r1[0]}

    # 5) quiescent cleanup drains LEASED live + RETIRING retired
    m = RetireSystem(reg_cap=3, rd_cap=2, res_n=2)
    m.add_region(prefill_small=True, reserve=True)   # region 0 reserve
    m.add_region(prefill_small=True, reserve=False)  # region 1 alloc
    m.add_region(prefill_small=False)                # region 2 large
    assert drain(m.merge(0))[0] == 'OK'   # slot0 RETIRING reserve
    assert m.slots[0]['state'] == RETIRING
    assert m.slots[1]['state'] == LEASED  # alloc live
    m.cleanup()
    assert all(s['state'] == EMPTY for s in m.slots)
    assert len(m.res.taken()) == 0
    freed = [p for p in m.pts.values() if p.status == 'freed']
    assert len(freed) == 2 and all(p.free_events == 1 for p in m.pts.values()), [(p.id, p.status, p.free_events) for p in m.pts.values()]
    assert check_new(m) == [], check_new(m)
    print('[directed] cleanup quiescent drains LEASED + RETIRING, reserve give_back + alloc free exactly once/PASS')
    out['cleanup'] = {'freed': len(freed), 'giveback': m.c['cleanup_giveback'], 'alloc_freed': m.c['cleanup_freed']}

    # 6) active reader blocks reclaim until exit; then reclaim gives handle back once
    m = RetireSystem(reg_cap=2, rd_cap=2, res_n=2)
    m.add_region(prefill_small=True, reserve=True)
    gr = m.reader(0)
    while True:
        act = next(gr)
        if act == 'rd_got_va':
            break
    assert drain(m.merge(0))[0] == 'OK'
    r_before = drain(m.reclaim())
    assert r_before == ('RECLAIMED', 0), r_before
    assert m.c['reclaim_blocked_reader'] >= 1
    assert m.slots[0]['state'] == RETIRING and m.pts['T1'].status == 'retired'
    assert drain(gr)[0] == 'VA'
    r_after = drain(m.reclaim())
    assert r_after == ('RECLAIMED', 1), r_after
    assert m.slots[0]['state'] == EMPTY and m.pts['T1'].status == 'freed'
    assert len(m.res.taken()) == 0 and check_new(m) == [], (m.res.taken(), check_new(m))
    print(f'[directed] active reader epoch blocks reclaim ({m.c["reclaim_blocked_reader"]} blocked); after exit reclaimed=1 give_back OK/PASS')
    out['reader_blocked_reclaim'] = {'blocked': m.c['reclaim_blocked_reader'], 'reclaimed_after_exit': 1}
    return out


def run_stress(rounds=1500, seed=20261220):
    rnd = random.Random(seed)
    m = RetireSystem(reg_cap=3, rd_cap=4, res_n=12)
    m.add_region(prefill_small=True, reserve=True)
    errors = []
    total_ops = 0
    overlap = {'reader_merge': 0, 'writer_merge': 0, 'merge_reclaim': 0,
               'reader_leaf_writer': 0, 'split_merge': 0, 'multi_merge': 0}
    for ri in range(rounds):
        n = rnd.choice([1, 2, 2, 3])
        specs = []
        for _ in range(n):
            r = rnd.random()
            if r < 0.24:
                specs.append(('reader', None))
            elif r < 0.45:
                specs.append(('writer', rnd.choice([True, False])))
            elif r < 0.68:
                specs.append(('merge', None))
            elif r < 0.88:
                specs.append(('reclaim', None))
            else:
                specs.append(('split', rnd.choice([True, False])))
        kinds = [x[0] for x in specs]
        if 'reader' in kinds and 'merge' in kinds:
            overlap['reader_merge'] += 1
        if 'writer' in kinds and 'merge' in kinds:
            overlap['writer_merge'] += 1
        if 'merge' in kinds and 'reclaim' in kinds:
            overlap['merge_reclaim'] += 1
        if 'reader' in kinds and 'writer' in kinds:
            overlap['reader_leaf_writer'] += 1
        if 'split' in kinds and 'merge' in kinds:
            overlap['split_merge'] += 1
        if kinds.count('merge') >= 2:
            overlap['multi_merge'] += 1
        gens = []
        for k, arg in specs:
            if k == 'reader':
                gens.append(m.reader(0))
            elif k == 'writer':
                gens.append(m.leaf_writer(0, arg))
            elif k == 'merge':
                gens.append(m.merge(0))
            elif k == 'reclaim':
                gens.append(m.reclaim())
            else:
                gens.append(m.split(0, arg))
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
                errors.append(f'round {ri}: livelock')
                break
        total_ops += len(gens)
        errs = check_new(m)
        if errs:
            errors.append(f'round {ri}: {errs[:4]} results={results}')
            break
    # final quiescent reclaim pass
    drain(m.reclaim())
    errs = check_new(m)
    if errs:
        errors.append(f'final: {errs[:4]}')
    print(f'[stress] rounds={rounds} ops={total_ops} errors={len(errors)}')
    print('[stress] counters=' + json.dumps(m.c, sort_keys=True))
    print('[stress] overlap=' + json.dumps(overlap, sort_keys=True))
    for e in errors[:4]:
        print('   ERROR:', e)
    assert not errors, 'new 01c random stress failed'
    assert m.c['retired_pending'] == 0, m.c['retired_pending']
    assert m.c['quarantine'] == 0
    assert m.c['merge_ok'] > 150 and m.c['reclaimed'] > 150 and m.c['reader_va'] > 100
    assert m.c['writer_ok'] > 100 and m.c['merge_invalid'] > 20 and m.c['merge_busy'] > 10
    assert overlap['reader_merge'] > 10 and overlap['writer_merge'] > 10 and overlap['merge_reclaim'] > 10
    return {'rounds': rounds, 'ops': total_ops, 'errors': len(errors),
            'counters': m.c, 'overlap': overlap}


def main():
    t0 = time.time()
    old = run_old_counterexamples()
    ex = run_new_exhaustive()
    directed = run_directed()
    stress = run_stress()
    print('== SUMMARY ==')
    print(json.dumps({
        'old_counterexamples': old,
        'new_exhaustive': ex,
        'directed': directed,
        'stress': {'rounds': stress['rounds'], 'ops': stress['ops'], 'errors': stress['errors'],
                   'overlap': stress['overlap'], 'counters': stress['counters']},
        'elapsed_sec': round(time.time() - t0, 3),
    }, indent=2, sort_keys=True))
    print('RESULT: ALL CHECKS PASSED')


if __name__ == '__main__':
    main()