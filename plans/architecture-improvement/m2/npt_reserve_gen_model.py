#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""U02-a: ARCH-01a generation-tagged reserve free stack + ARCH-01c reader-epoch
retire reclaimer -- executable OFFLINE model with 4 properties (P1..P4) and one
deliberately wrong implementation per property that the model MUST catch.

Read-only: this file never writes any .c/.h. It does re-read the driver source to
prove the anchors it mirrors are still present, so the model cannot keep proving a
protocol the driver no longer implements.

Source of truth (read-only):
  YuanGuardHV/hv/arch/npt_core.c
      npt_reserve_take / npt_reserve_give_back / npt_reserve_reclaim_retired /
      npt_reserve_topup / npt_rd_enter_impl / npt_rd_exit_impl /
      npt_reader_epoch_advance / npt_retire_reclaim / npt_split_4k_safe
  YuanGuardHV/hv/common/npt.h
      YGHV_NPT_RES_HANDLE / YGHV_NPT_READER_SLOTS / retire_epoch

Scaling note: the driver uses YGHV_NPT_RESERVE_PAGES=512, YGHV_NPT_RES_LOW=64 and
YGHV_NPT_READER_SLOTS=256. The model keeps the exact state machine, the exact
64-bit stack-head encoding (10-bit index | 54-bit tag, NIL=0x3FF) and the exact
transition order, but runs a scaled-down slot array (4 reserve slots / 3 reader
slots) so thread interleavings can be enumerated EXHAUSTIVELY. The real constants
are asserted against the source text, so a drift fails the self-test instead of
silently invalidating the proof.

Method: every thread is a step list; a BFS scheduler enumerates all interleavings
(with state de-duplication) and re-checks the safety invariants at every reachable
configuration. Atomicity of one interlocked 64-bit operation is the hardware
premise; every place where the driver yields between two such operations is its own
step, so the ABA / retire / topup windows are explored, not assumed.

Usage: python -X utf8 npt_reserve_gen_model.py --self-test
"""
import argparse
import copy
import sys
from collections import deque
from pathlib import Path

STATUS_SUCCESS = 0x00000000
STATUS_INSUFFICIENT_RESOURCES = 0xC000009A

MASK64 = (1 << 64) - 1
IDX_BITS = 10
IDX_MASK = (1 << IDX_BITS) - 1
NIL = 0x3FF
TAG_BITS = 64 - IDX_BITS
TAG_MAX = (1 << TAG_BITS) - 1
INIT_HEAD = (1 << IDX_BITS) | NIL

SLOT_EMPTY, SLOT_FREE, SLOT_TAKEN, SLOT_RETIRED, SLOT_RETURNING = 0, 1, 2, 3, 4
GB_OK, GB_REJECTED, GB_RETIRED = 0, 1, 2

EPOCH_MAX = 1 << 63
ACCESS_GATE = 1 << 63


def head_enc(idx, tag):
    return ((tag & TAG_MAX) << IDX_BITS) | (idx & IDX_MASK)


def head_idx(h):
    return h & IDX_MASK


def head_tag(h):
    return (h >> IDX_BITS) & TAG_MAX


class Slot(object):
    __slots__ = ('page', 'pa', 'state', 'gen', 'next')

    def __init__(self, page, pa, state, gen, nxt):
        self.page = page
        self.pa = pa
        self.state = state
        self.gen = gen
        self.next = nxt

    def snap(self):
        return (self.page, self.pa, self.state, self.gen, self.next)


def run_prog(m, prog, L=None):
    L = {} if L is None else L
    pc = 0
    guard = 0
    while pc < len(prog):
        guard += 1
        if guard > 10000:
            raise RuntimeError('step loop did not settle: ' + prog[pc][0])
        label, fn = prog[pc][0], prog[pc][1]
        fn(m, L)
        jump = L.pop('again', None)
        if L.get('stop'):
            break
        pc = jump if jump is not None else pc + 1
    return L

# =============================================================== ARCH-01a ====
class Reserve(object):
    """npt_reserve_* : generation-tagged lock-free free stack (ARCH-01a)."""

    def __init__(self, n=4, low_water=3):
        self.n = n
        self.low_water = low_water
        self.cap = n
        self.slots = []
        prev = NIL
        for i in range(n):
            self.slots.append(Slot(page=1000 + i, pa=0x100000 + i * 0x1000,
                                   state=SLOT_FREE, gen=1, nxt=prev))
            prev = i
        self.head = head_enc(n - 1, 1) if n else INIT_HEAD
        self.gauge = n
        self.topup_busy = 0
        self.reclaim_busy = 0
        self.refills = 0
        self.refill_fail = 0
        self.busy_skips = 0
        self.retired_pending = [0] * ((n + 63) // 64)
        self.retired_count = 0
        self.reclaimed_count = 0
        self.give_rejected = 0
        self.retired_full = 0
        self.tag_wrap_stops = 0
        self.bad_head = 0
        self.split_refusals = 0
        self.take_ok = [0] * n
        self.give_ok = [0] * n
        self.gen_wm = [s.gen for s in self.slots]
        self.next_pid = 1000 + n
        self.alloc_calls = 0
        self.alloc_fail_after = None
        self.crit = 0
        self.max_crit = 0
        self.half_state_events = 0
        self.reg_slots_used = 0
        self.reg_cap = 2
        self.poison = None

    # -- helpers ---------------------------------------------------------
    def key(self):
        return (self.head, self.gauge, self.topup_busy, self.crit,
                tuple(s.snap() for s in self.slots),
                tuple(self.retired_pending), self.retired_count,
                self.reg_slots_used)

    def snap(self):
        return (self.head, self.gauge,
                tuple(s.snap() for s in self.slots),
                tuple(self.retired_pending), self.retired_count,
                self.reg_slots_used)

    def alloc(self):
        self.alloc_calls += 1
        if self.alloc_fail_after is not None and self.alloc_calls > self.alloc_fail_after:
            return None
        pid = self.next_pid
        self.next_pid += 1
        return pid

    def cas_gen(self, s, expect, new):
        # The ownership check. This single compare-exchange IS the ABA defence.
        if s.gen != expect:
            return False
        s.gen = new & MASK64
        return True

    def topup_acquire(self):
        if self.topup_busy != 1:
            self.topup_busy = 1
            return True
        return False

    def reg_has_room(self):
        return self.reg_slots_used < self.reg_cap

    def take(self):
        return run_prog(self, self.take_prog()).get('result')

    def give_back(self, h):
        L = {}
        run_prog(self, self.give_back_prog(h), L)
        return L.get('result')

    def topup(self):
        return run_prog(self, topup_prog())

    def take_prog(self):
        return take_prog()

    def give_back_prog(self, h):
        return give_back_prog(h)


def take_prog():
    # npt_reserve_take split at its real yield points:
    #   0 read head + validate the top slot (fail closed on a bad head)
    #   1 CAS the head (the linearization point)
    #   2 commit: gen++, TAKEN, gauge--, fill the handle
    def s_read(m, L):
        old = m.head
        L['old'] = old
        idx = head_idx(old)
        tag = head_tag(old)
        L['idx'] = idx
        L['tag'] = tag
        L['result'] = None
        if idx == NIL:
            L['empty'] = True
            L['stop'] = True
            return
        if idx >= m.n:
            m.bad_head += 1
            L['bad'] = True
            L['stop'] = True
            return
        if tag == 0:
            m.bad_head += 1
            L['bad'] = True
            L['stop'] = True
            return
        if tag >= TAG_MAX:
            m.tag_wrap_stops += 1
            L['bad'] = True
            L['stop'] = True
            return
        s = m.slots[idx]
        L['nxt'] = s.next
        if s.state != SLOT_FREE or s.gen == MASK64 or (s.next != NIL and s.next >= m.n):
            m.bad_head += 1
            L['bad'] = True
            L['stop'] = True

    def s_cas(m, L):
        newh = head_enc(L['nxt'], (L['tag'] + 1) & TAG_MAX)
        if m.head != L['old']:
            L['again'] = 0
            return
        m.head = newh

    def s_commit(m, L):
        s = m.slots[L['idx']]
        s.gen = (s.gen + 1) & MASK64
        s.state = SLOT_TAKEN
        m.gauge -= 1
        m.take_ok[L['idx']] += 1
        h = {'page': s.page, 'idx': L['idx'], 'gen': s.gen, 'pa': s.pa}
        L['result'] = h
        L['outstanding'] = list(L.get('outstanding') or []) + [h]
        L['stop'] = True

    return [('take.read_head', s_read), ('take.cas_head', s_cas), ('take.commit', s_commit)]


def give_back_prog(h):
    # npt_reserve_give_back split at its real yield points:
    #   0 validate state/page/gen      -> REJECTED, no write
    #   1 CAS gen h.gen -> h.gen+1     -> REJECTED, no write     <- the ABA defence
    #   2 TAKEN->RETURNING + recheck   -> retire on mismatch
    #   3 state = FREE
    #   4 push (head CAS loop)         -> retire on bad head / tag wrap
    #   5 RETIRED + pending bit (no free here)
    def s_validate(m, L):
        L['result'] = GB_REJECTED
        if h is None or h['idx'] >= m.n or not h['page']:
            m.give_rejected += 1
            L['stop'] = True
            return
        s = m.slots[h['idx']]
        if (s.state != SLOT_TAKEN or s.page != h['page'] or
                h['gen'] == MASK64 or s.gen != h['gen']):
            m.give_rejected += 1
            L['stop'] = True

    def s_cas_gen(m, L):
        s = m.slots[h['idx']]
        if not m.cas_gen(s, h['gen'], h['gen'] + 1):
            m.give_rejected += 1
            L['stop'] = True

    def s_returning(m, L):
        s = m.slots[h['idx']]
        if (s.state != SLOT_TAKEN or s.page != h['page'] or
                s.gen != ((h['gen'] + 1) & MASK64)):
            L['again'] = 5
            return
        s.state = SLOT_RETURNING

    def s_free(m, L):
        m.slots[h['idx']].state = SLOT_FREE

    def s_push(m, L):
        s = m.slots[h['idx']]
        for _ in range(8):
            old = m.head
            tag = head_tag(old)
            old_idx = head_idx(old)
            if tag == 0 or (old_idx != NIL and old_idx >= m.n):
                m.bad_head += 1
                L['again'] = 5
                return
            if tag >= TAG_MAX:
                m.tag_wrap_stops += 1
                L['again'] = 5
                return
            s.next = old_idx
            newh = head_enc(h['idx'], (tag + 1) & TAG_MAX)
            if m.head == old:
                m.head = newh
                break
        else:
            L['again'] = 5
            return
        m.gauge += 1
        m.give_ok[h['idx']] += 1
        L['result'] = GB_OK
        L['stop'] = True

    def s_retire(m, L):
        s = m.slots[h['idx']]
        s.state = SLOT_RETIRED
        w, b = h['idx'] >> 6, h['idx'] & 63
        m.retired_pending[w] |= (1 << b)
        m.retired_count += 1
        L['result'] = GB_RETIRED
        L['stop'] = True

    return [('gb.validate', s_validate), ('gb.cas_gen', s_cas_gen),
            ('gb.mark_returning', s_returning), ('gb.mark_free', s_free),
            ('gb.push_head', s_push), ('gb.retire', s_retire)]

def reclaim_retired_prog():
    # npt_reserve_reclaim_retired: PASSIVE-only free of RETIRED slots.
    def s_scan(m, L):
        if m.reclaim_busy == 1:
            L['stop'] = True
            return
        m.reclaim_busy = 1
        L['w'] = 0
        L['bits'] = list(m.retired_pending)

    def s_word(m, L):
        bits = L['bits'][L['w']]
        if bits == 0:
            L['w'] += 1
            if L['w'] >= len(L['bits']):
                m.reclaim_busy = 0
                L['stop'] = True
            return
        b = 0
        t = bits
        while (t & 1) == 0:
            t >>= 1
            b += 1
        L['idx'] = L['w'] * 64 + b
        L['bits'][L['w']] = bits & ~(1 << b)

    def s_free(m, L):
        idx = L['idx']
        s = m.slots[idx]
        if s.state == SLOT_RETIRED:
            p = s.page
            s.page = None
            s.pa = 0
            s.next = NIL
            if p is None:
                m.bad_head += 1
            s.gen = (s.gen + 1) & MASK64
            s.state = SLOT_EMPTY
            m.reclaimed_count += 1
        m.retired_pending[L['w']] &= ~(1 << (idx & 63))
        L['again'] = 1

    return [('recl.enter', s_scan), ('recl.word', s_word), ('recl.free', s_free)]


def topup_prog():
    # npt_reserve_topup:
    #   0 topup_busy CAS  -> a loser leaves at once and counts a busy skip
    #   1 reclaim RETIRED (PASSIVE)
    #   2 low-water gauge -> at/above low water: quiet return
    #   3 next EMPTY slot
    #   4 allocate        -> failure: refill_fail++, break; slot stays EMPTY
    #   5 publish: gen++, state=FREE, head CAS, gauge++
    #   6 refills++ and release topup_busy
    def s_acquire(m, L):
        if not m.topup_acquire():
            m.busy_skips += 1
            L['stop'] = True
            return
        m.crit += 1
        if m.crit > m.max_crit:
            m.max_crit = m.crit

    def s_reclaim(m, L):
        run_prog(m, reclaim_retired_prog())

    def s_gauge(m, L):
        have = m.gauge
        if have < 0:
            have = 0
        if have >= m.cap or have >= m.low_water:
            L['again'] = 6
            return
        L['i'] = -1

    def s_scan(m, L):
        i = L['i'] + 1
        while i < m.n and m.slots[i].state != SLOT_EMPTY:
            i += 1
        if i >= m.n:
            L['again'] = 6
            return
        L['i'] = i

    def s_alloc(m, L):
        p = m.alloc()
        L['p'] = p
        if p is None:
            m.refill_fail += 1
            L['again'] = 6

    def s_publish(m, L):
        i = L['i']
        s = m.slots[i]
        s.page = L['p']
        s.pa = 0x200000 + L['p']
        s.next = NIL
        s.gen = (s.gen + 1) & MASK64
        for _ in range(8):
            old = m.head
            tag = head_tag(old)
            old_idx = head_idx(old)
            if tag == 0 or (old_idx != NIL and old_idx >= m.n) or tag >= TAG_MAX:
                if tag >= TAG_MAX:
                    m.tag_wrap_stops += 1
                else:
                    m.bad_head += 1
                s.page = None
                s.pa = 0
                s.next = NIL
                s.state = SLOT_EMPTY
                L['again'] = 6
                return
            s.state = SLOT_FREE
            s.next = old_idx
            newh = head_enc(i, (tag + 1) & TAG_MAX)
            if m.head == old:
                m.head = newh
                break
        m.gauge += 1
        L['again'] = 3

    def s_finish(m, L):
        m.refills += 1
        m.topup_busy = 0
        m.crit -= 1
        L['stop'] = True

    return [('topup.acquire', s_acquire), ('topup.reclaim', s_reclaim),
            ('topup.gauge', s_gauge), ('topup.scan', s_scan),
            ('topup.alloc', s_alloc), ('topup.publish', s_publish),
            ('topup.finish', s_finish)]


def split_4k_safe_prog():
    # npt_split_4k_safe: capacity first (a refusal costs no pool page), then take.
    #   0 registry capacity -> STATUS_INSUFFICIENT_RESOURCES, pool untouched
    #   1 take              -> STATUS_INSUFFICIENT_RESOURCES, pool untouched
    #   2 publish           -> STATUS_SUCCESS
    def s_cap(m, L):
        if not m.reg_has_room():
            m.split_refusals += 1
            L['status'] = STATUS_INSUFFICIENT_RESOURCES
            L['again'] = 3

    def s_take(m, L):
        h = m.take()
        L['h'] = h
        if h is None:
            m.split_refusals += 1
            L['status'] = STATUS_INSUFFICIENT_RESOURCES
            L['again'] = 3

    def s_publish(m, L):
        m.reg_slots_used += 1
        L['status'] = STATUS_SUCCESS

    def s_done(m, L):
        L['status'] = L.get('status', STATUS_SUCCESS)
        L['stop'] = True

    return [('split.cap', s_cap), ('split.take', s_take),
            ('split.publish', s_publish), ('split.done', s_done)]

# =============================================================== ARCH-01c ====
class EpochModel(object):
    """reader_epoch + fixed reader slots + one registry slot retirement."""

    def __init__(self, nreaders=3, pt_page=7777, resample=False):
        self.nreaders = nreaders
        # resample=True  -> reference design: the reclaimer re-validates
        #                   quiescence AFTER claiming the slot.
        # resample=False -> the SHIPPED implementation: one min_active sample
        #                   taken before the registry sweep authorises the free
        #                   (npt_core.c:1471-1477).
        self.resample = resample
        self.reader_epoch = 0
        self.rslots = [0] * nreaders
        self.reg_state = 'READY'
        self.reg_seq = 1
        self.retire_epoch = 0
        self.access = 0
        self.va = pt_page
        self.pt_page = pt_page
        self.pde = 'small'
        self.page_released = False
        self.release_epoch = None
        self.release_min_active = None
        self.legal_violation = None
        self.uaf = None
        self.deferred = 0
        self.rolled_back = 0
        self.busy = 0
        self.reclaimed = 0
        self.reader_full = 0
        self.epoch_bad = 0
        self.retire_pending = 0

    def key(self):
        return (self.reader_epoch, tuple(self.rslots), self.reg_state,
                self.retire_epoch, self.access, self.pde, self.page_released,
                self.release_epoch, self.release_min_active, self.deferred,
                self.rolled_back, self.busy, self.reclaimed, self.va,
                self.legal_violation)

    def rd_enter(self):
        e = self.reader_epoch
        if e >= EPOCH_MAX:
            self.epoch_bad += 1
            return None
        for i in range(self.nreaders):
            if self.rslots[i] != 0:
                continue
            self.rslots[i] = e + 1
            return {'slot': i, 'epoch': e}
        self.reader_full += 1
        return None

    def rd_exit(self, ck):
        if ck is None or ck['slot'] >= self.nreaders:
            return
        if self.rslots[ck['slot']] != 0:
            self.rslots[ck['slot']] = 0

    def epoch_advance(self):
        e = self.reader_epoch
        if e >= EPOCH_MAX:
            self.epoch_bad += 1
            return EPOCH_MAX - 1
        self.reader_epoch = e + 1
        return e

    def min_active(self):
        mn = MASK64
        for v in self.rslots:
            if v != 0 and (v - 1) < mn:
                mn = v - 1
        return mn

    def quiescent(self, min_active, retire_epoch):
        return is_quiescent(min_active, retire_epoch)


def is_quiescent(min_active, retire_epoch):
    # npt_core.c:1491 -- reclaim only when min_active > retire_epoch.
    return min_active > retire_epoch


class EpochModelReference(EpochModel):
    """The reference protocol: unchanged retire_epoch rule + claim-time revalidation."""

    def __init__(self, nreaders=3, **kw):
        EpochModel.__init__(self, nreaders=nreaders, resample=True, **kw)


class EpochModelShipped(EpochModel):
    """The protocol as implemented: one pre-sweep min_active sample, no revalidation."""

    def __init__(self, nreaders=3, **kw):
        EpochModel.__init__(self, nreaders=nreaders, resample=False, **kw)


class EpochModelIgnoreRetireEpoch(EpochModel):
    # WRONG: reclaim ignores retire_epoch / the quiescence criterion entirely.
    def __init__(self, nreaders=3, **kw):
        EpochModel.__init__(self, nreaders=nreaders, resample=True, **kw)

    def quiescent(self, min_active, retire_epoch):
        return True


def reader_prog():
    def r_enter(m, L):
        ck = m.rd_enter()
        L['ck'] = ck
        if ck is None:
            L['stop'] = True
            return
        L['epoch'] = ck['epoch']

    def r_lookup(m, L):
        if m.pde != 'small' or m.reg_state not in ('READY', 'LEASED'):
            L['pt'] = None
            L['again'] = 3
            return
        L['pt'] = m.va

    def r_use(m, L):
        L['using'] = True

    def r_exit(m, L):
        L['using'] = False
        m.rd_exit(L.get('ck'))
        L['stop'] = True

    return [('reader.enter', r_enter), ('reader.lookup_pt', r_lookup),
            ('reader.use_pt', r_use), ('reader.exit', r_exit)]


def merger_prog():
    # npt_merge_4kb_to_2mb tail: GATE, PDE small->large, epoch++, RETIRING.
    # On the success path the merge does NOT clear ACCESS_GATE: the reclaimer
    # consumes it, which is what `access == GATE` means in npt_retire_reclaim.
    def m_gate(m, L):
        if m.access != 0:
            L['stop'] = True
            return
        m.access = ACCESS_GATE

    def m_pde(m, L):
        if m.pde != 'small':
            m.access = 0
            L['stop'] = True
            return
        m.pde = 'large'

    def m_epoch(m, L):
        m.retire_epoch = m.epoch_advance()

    def m_publish(m, L):
        if m.reg_state not in ('READY', 'LEASED'):
            m.access = 0
            L['stop'] = True
            return
        m.reg_state = 'RETIRING'
        m.reg_seq += 1
        m.retire_pending += 1
        L['stop'] = True

    return [('merge.acquire_gate', m_gate), ('merge.pde_to_large', m_pde),
            ('merge.epoch_advance', m_epoch), ('merge.publish_retiring', m_publish)]


def reclaim_prog():
    # npt_retire_reclaim PASSIVE scan for one registry slot.
    def c_min(m, L):
        L['min_active'] = m.min_active()

    def c_state(m, L):
        if m.reg_state != 'RETIRING':
            L['stop'] = True

    def c_gate(m, L):
        if m.access != ACCESS_GATE:
            m.busy += 1
            L['stop'] = True

    def c_quiesce(m, L):
        if not m.quiescent(L['min_active'], m.retire_epoch):
            m.deferred += 1
            L['stop'] = True
            return
        # Sample that AUTHORISES the free. In driver mode it is the single
        # pre-sweep sample (npt_core.c:1471-1477); in fresh mode it is replaced
        # by the re-sample in c_validate.
        if not m.resample:
            L['auth_sample'] = L['min_active']

    def c_claim(m, L):
        m.reg_state = 'RECLAIMING'
        m.reg_seq += 1

    def c_validate(m, L):
        # Claim-time re-validation. Absent in the shipped reclaimer, present in
        # the reference design: a reader that entered between the sweep and the
        # claim must be seen before the page is released.
        if not m.resample:
            L['again'] = 6
            return
        s2 = m.min_active()
        if not m.quiescent(s2, m.retire_epoch):
            # U-02 F-1 rollback: ctl goes back to the captured value atomically,
            # so the slot returns to RETIRING (never stuck in RECLAIMING) and the
            # page is not touched. Nothing was freed, nothing was given back.
            m.reg_state = 'RETIRING'
            m.reg_seq += 1
            m.deferred += 1
            m.rolled_back += 1
            L['rollback'] = True
            L['stop'] = True
            return
        L['auth_sample'] = s2

    def c_release(m, L):
        auth = L.get('auth_sample', MASK64)
        # Judged by the CANONICAL rule, never by the implementation's own idea of
        # legality: a wrong implementation must not be able to define itself legal.
        if not is_quiescent(auth, m.retire_epoch):
            m.legal_violation = (
                'reclaim released a PT at retire_epoch=%d although an active reader '
                'had epoch=%d' % (m.retire_epoch, auth))
        m.page_released = True
        m.release_epoch = m.retire_epoch
        m.release_min_active = auth

    def c_clear(m, L):
        m.va = None
        m.retire_epoch = 0
        m.access = 0
        m.reg_state = 'EMPTY'
        m.reclaimed += 1
        L['stop'] = True

    return [('reclaim.min_active', c_min), ('reclaim.state_retiring', c_state),
            ('reclaim.gate', c_gate), ('reclaim.quiescent', c_quiesce),
            ('reclaim.claim', c_claim), ('reclaim.revalidate', c_validate),
            ('reclaim.release_page', c_release), ('reclaim.clear_slot', c_clear)]

# ============================================================ scheduler ======
def explore(make_model, progs, check, max_configs=300000):
    """Enumerate every interleaving of the step lists; re-check invariants everywhere."""
    start = make_model()
    nthreads = len(progs)
    pcs0 = tuple(0 for _ in range(nthreads))
    locs0 = tuple({} for _ in range(nthreads))

    def keyof(m, pcs, locs):
        return (m.key(), pcs,
                tuple(tuple(sorted((k, repr(v)) for k, v in L.items())) for L in locs))

    seen = set()
    seen.add(keyof(start, pcs0, locs0))
    q = deque([(start, pcs0, locs0, [])])
    violations = []
    terminals = []
    cfg = 0
    while q:
        m, pcs, locs, trace = q.popleft()
        cfg += 1
        if cfg > max_configs:
            return violations, terminals, cfg, len(seen), 'ENUM_LIMIT'
        is_term = all(pcs[i] >= len(progs[i]) or locs[i].get('stop')
                      for i in range(nthreads))
        bad = check(m, pcs, locs, is_term)
        if bad:
            violations.append((bad, trace))
            continue
        if is_term:
            terminals.append((m, trace))
            continue
        for i in range(nthreads):
            if pcs[i] >= len(progs[i]) or locs[i].get('stop'):
                continue
            m2 = copy.deepcopy(m)
            locs2 = [dict(L) for L in locs]
            label, fn = progs[i][pcs[i]][0], progs[i][pcs[i]][1]
            fn(m2, locs2[i])
            jump = locs2[i].pop('again', None)
            npcs = list(pcs)
            npcs[i] = jump if jump is not None else pcs[i] + 1
            nk = keyof(m2, tuple(npcs), tuple(locs2))
            if nk in seen:
                continue
            seen.add(nk)
            q.append((m2, tuple(npcs), tuple(locs2), trace + ['T%d:%s' % (i, label)]))
    return violations, terminals, cfg, len(seen), None


def chain_of(m):
    out = []
    idx = head_idx(m.head)
    guard = 0
    while idx != NIL:
        if idx >= m.n:
            return out, 'head/next index %d out of range' % idx
        if idx in out:
            return out, 'cycle at slot %d' % idx
        out.append(idx)
        idx = m.slots[idx].next
        guard += 1
        if guard > m.n + 2:
            return out, 'chain longer than the slot array'
    return out, None


def check_gen_monotone(m):
    for i, s in enumerate(m.slots):
        if s.gen < m.gen_wm[i]:
            return 'slot %d generation went backwards: %d -> %d' % (i, m.gen_wm[i], s.gen)
        m.gen_wm[i] = s.gen
    return None


def check_chain(m, strict=False):
    # In-flight invariant (strict=False): whatever IS on the stack must be a real,
    # unique, FREE slot carrying a page. The converse -- every FREE slot is already
    # on the stack -- is only true at a quiescent point: give_back marks the slot
    # FREE and pushes it in two separate steps, exactly like the driver (line 390
    # vs line 404), so a FREE-but-not-yet-pushed slot is a legitimate transient.
    chain, err = chain_of(m)
    if err:
        return 'free-stack chain broken: ' + err
    if len(chain) != len(set(chain)):
        return 'slot appears twice in the free-stack chain: %r' % (chain,)
    for i in chain:
        if m.slots[i].state != SLOT_FREE:
            return 'slot %d is on the free stack but its state is %d' % (i, m.slots[i].state)
        if m.slots[i].page is None:
            return 'slot %d is on the free stack with a NULL page (poisoned stack)' % i
    if strict:
        for i in range(m.n):
            if i not in chain and m.slots[i].state == SLOT_FREE:
                return 'quiescent: slot %d is FREE but unreachable from the free stack' % i
    return None


def take_then_give_prog():
    def t_take(m, L):
        h = m.take()
        L['h'] = h
        if h is None:
            L['stop'] = True

    def t_pause(m, L):
        pass

    def t_give(m, L):
        L['gb'] = m.give_back(dict(L['h']))
        L['stop'] = True

    return [('take', t_take), ('pause', t_pause), ('give_back', t_give)]


# ============================================================== P1 (ABA) ====
class ReserveNoGenCheck(Reserve):
    # WRONG: give_back advances the generation without comparing it (no CAS).
    def cas_gen(self, s, expect, new):
        s.gen = new & MASK64
        return True


def p1_check(m, pcs, locs, is_term=False):
    bad = check_gen_monotone(m)
    if bad:
        return bad
    bad = check_chain(m, strict=is_term)
    if bad:
        return bad
    for i in range(m.n):
        if m.give_ok[i] > m.take_ok[i]:
            return 'slot %d accepted more give_backs (%d) than takes (%d)' % (
                i, m.give_ok[i], m.take_ok[i])
    for li, L in enumerate(locs):
        for h in (L.get('outstanding') or []):
            s = m.slots[h['idx']]
            if s.state != SLOT_TAKEN or s.gen != h['gen'] or s.page != h['page']:
                return ('thread %d holds a live handle (idx %d gen %d) but the slot is '
                        'state=%d gen=%d page=%r (ownership lost)' % (
                            li, h['idx'], h['gen'], s.state, s.gen, s.page))
    return None


def p1_run(cls):
    m0 = cls(n=4)
    h = m0.take()
    progs = [give_back_prog(dict(h)), give_back_prog(dict(h)),
             take_then_give_prog(), take_then_give_prog()]
    return explore((lambda mm: (lambda: copy.deepcopy(mm)))(m0), progs, p1_check), h


def p1_aba():
    (v, term, cfg, states, lim), h = p1_run(Reserve)
    if v:
        return False, 'P1 正确模型出现违例: %s @ %s' % (v[0][0], v[0][1]), v[0][0]
    if lim:
        return False, 'P1 正确模型枚举被上限截断（不构成证明）', None
    bad_term = None
    for m, _t in term:
        chain, err = chain_of(m)
        if err:
            bad_term = err
            break
        if m.gauge != len(chain):
            bad_term = 'quiescent gauge %d != reachable depth %d' % (m.gauge, len(chain))
            break
    if bad_term:
        return False, 'P1 正确模型终态不自洽: ' + bad_term, None
    (vw, termw, cfgw, statesw, limw), _h = p1_run(ReserveNoGenCheck)
    if not vw:
        return False, 'P1 反例未被抓到（去 gen 校验后仍无违例）', None
    ok, drows = p1_directed()
    if not ok:
        return False, 'P1 定向用例失败: %r' % (drows,), None
    detail = ('交错=%d 终态=%d 违例=0（handle gen=%d）；定向：重复/陈旧/外来 handle 全被拒且槽不变'
              % (cfg, len(term), h['gen']))
    return True, detail, vw[0][0]


def p1_directed():
    rows = []
    m = Reserve(n=4)
    h = m.take()
    before = m.snap()
    stale = dict(h)
    stale['gen'] = h['gen'] - 1
    r = m.give_back(stale)
    rows.append(('stale gen=%d -> %s, slot unchanged=%s' % (stale['gen'], r, m.snap() == before),
                 r == GB_REJECTED and m.snap() == before))
    foreign = dict(h)
    foreign['page'] = 4242
    r = m.give_back(foreign)
    rows.append(('foreign page -> %s, slot unchanged=%s' % (r, m.snap() == before),
                 r == GB_REJECTED and m.snap() == before))
    bogus = dict(h)
    bogus['idx'] = 99
    r = m.give_back(bogus)
    rows.append(('out-of-range idx -> %s' % r, r == GB_REJECTED))
    r1 = m.give_back(dict(h))
    after_first = m.snap()
    r2 = m.give_back(dict(h))
    rows.append(('duplicate: first=%s second=%s, second wrote nothing=%s'
                 % (r1, r2, m.snap() == after_first),
                 r1 == GB_OK and r2 == GB_REJECTED and m.snap() == after_first))
    rows.append(('duplicate did not free/retire the slot: state=%d retired_count=%d'
                 % (m.slots[h['idx']].state, m.retired_count),
                 m.slots[h['idx']].state == SLOT_FREE and m.retired_count == 0))
    return all(x[1] for x in rows), rows

# ======================================================= P2 (RETIRING) =====
def p2_check_release(m, pcs, locs, is_term=False):
    # Latched by the reader at the moment it uses the PT VA; a release can only
    # have happened after that sample (the reclaimer re-reads min_active), so
    # "used a released page at an epoch <= release_epoch" is a real UAF.
    if m.page_released:
        for li, L in enumerate(locs):
            if L.get('using') and L.get('pt') is not None:
                if L['epoch'] <= m.release_epoch:
                    return ('use-after-free: PT page freed at retire_epoch=%d while thread %d '
                            '(reader epoch=%d) is still using it' % (
                                m.release_epoch, li, L['epoch']))
    return None


def p2_check_reclaim_legality(m, pcs, locs, is_term=False):
    # The criterion ITSELF: at the instant the reclaimer samples min_active, no
    # ACTIVE reader may be at or before the slot's retire_epoch. m.legal_violation
    # is latched by reclaim_prog at exactly that step.
    #
    # Note the shape of the real rule (npt_core.c: if (min_active <= s->retire_epoch)):
    # a reader that enters AFTER the epoch was advanced gets a NEWER epoch, so a
    # fresh reader born after the retirement is a legal situation, not a violation.
    # Only an active reader whose epoch <= retire_epoch blocks the reclaim.
    if m.legal_violation is not None:
        return m.legal_violation
    return None


def p2_check_no_stuck_claim(m, pcs, locs, is_term=False):
    # A slot parked in RECLAIMING is a permanent leak: npt_cleanup quarantines it
    # and nothing else may write it. At any quiescent point it must be gone.
    if is_term and m.reg_state == 'RECLAIMING':
        return 'slot left in RECLAIMING (claimed but neither released nor rolled back)'
    return None


def p2_combined_check(m, pcs, locs, is_term=False):
    return (p2_check_release(m, pcs, locs, is_term)
            or p2_check_reclaim_legality(m, pcs, locs, is_term)
            or p2_check_no_stuck_claim(m, pcs, locs, is_term))


def p2_progs():
    # Two reclaimer passes: with one, a pass that defers ends the thread, so
    # "deferred while a reader was live" and "reclaimed after it exited" could
    # never both appear in one run.
    return [reader_prog(), merger_prog(), reclaim_prog(), reclaim_prog()]


def p2_run(cls):
    return explore(lambda: cls(nreaders=3), p2_progs(), p2_combined_check)


def p2_retire_quiescence():
    # Leg 1: the HARDENED protocol now in the driver (U-02 F-1) -- retire_epoch
    # rule PLUS a fresh minimum taken after the claim and an atomic rollback when
    # it no longer holds. This is what "the property" is stated over.
    v, term, cfg, states, lim = p2_run(EpochModelReference)
    if v:
        return False, 'P2 基准协议出现违例: %s @ %s' % (v[0][0], v[0][1]), None
    if lim:
        return False, 'P2 基准协议枚举被上限截断（不构成证明）', None
    witness = None
    reclaimed = 0
    for m, trace in term:
        if m.reclaimed >= 1:
            reclaimed += 1
            if m.deferred >= 1 and witness is None:
                witness = trace
    if reclaimed == 0:
        return False, 'P2 从未发生回收，判据不可证伪（vacuous）', None
    if witness is None:
        return False, 'P2 判据见证缺失: 没有「读者仍活->回收被延迟->读者退出后才回收」的轨迹', None

    # Leg 2: the PRE-FIX shape (one min_active sample before the registry sweep,
    # no post-claim recheck -- EpochModelShipped). Enumerating it must still
    # expose the protocol window: that is what made F-1 a real defect and what
    # the recheck closes. It is kept as a permanent counter-control.
    vs, terms, cfgs, statess, lims = p2_run(EpochModelShipped)
    if not vs:
        return False, 'P2 未能复现修复前形态的协议窗口（模型对窗口不敏感）', None

    # Leg 3: both branches of the reclaimer must actually be exercised.
    #   rollback branch: a claim was rolled back because a reader turned up
    #   release  branch: a claim survived the recheck and the page was released
    rolled_back = [t for t in term if t[0].rolled_back >= 1 and t[0].reclaimed == 0]
    released = [t for t in term if t[0].reclaimed >= 1]
    if not rolled_back:
        return False, 'P2 未覆盖「复检不再静默 -> 回滚 claim」分支', None
    if not released:
        return False, 'P2 未覆盖「复检仍静默 -> 释放页面」分支', None

    # Leg 4: the wrong implementation (no retire_epoch rule at all) must also die.
    vw, termw, cfgw, statesw, limw = p2_run(EpochModelIgnoreRetireEpoch)
    if not vw:
        return False, 'P2 反例未被抓到（忽略 retire_epoch 后仍无违例）', None
    detail = ('硬化协议 interleavings=%d 回收终态=%d 回滚终态=%d 延迟见证=yes 违例=0 | '
              '修复前形态窗口=REPRODUCED | 两分支 covered'
              % (cfg, len(released), len(rolled_back))) 
    return True, detail, vw[0][0], vs[0]


# ==================================================== P3 (topup single-flight) =====
class ReserveConcurrentTopup(Reserve):
    # WRONG: topup_busy is not honoured, so two topups refill concurrently.
    def topup_acquire(self):
        return True


def p3_seeded(cls):
    m = cls(n=4, low_water=3)
    for i in (2, 3):
        s = m.slots[i]
        s.page = None
        s.pa = 0
        s.state = SLOT_EMPTY
        s.next = NIL
    m.slots[0].next = NIL
    m.slots[1].next = 0
    m.head = head_enc(1, 1)
    m.gauge = 2
    m.gen_wm = [s.gen for s in m.slots]
    return m


def p3_check(m, pcs, locs, is_term=False):
    if m.max_crit > 1:
        return '%d topup critical sections overlap at once' % m.max_crit
    bad = check_chain(m, strict=is_term)
    if bad:
        return bad
    pages = [s.page for s in m.slots if s.page is not None]
    if len(pages) != len(set(pages)):
        return 'the same page is published into two slots: %r' % (pages,)
    return None


def p3_topup_single_flight():
    v, term, cfg, states, lim = explore(lambda: p3_seeded(Reserve),
                                        [topup_prog(), topup_prog()], p3_check)
    if v:
        return False, 'P3 正确模型出现违例: %s @ %s' % (v[0][0], v[0][1]), None
    if lim:
        return False, 'P3 正确模型枚举被上限截断（不构成证明）', None
    skip_term = [t for t in term if t[0].busy_skips >= 1 and t[0].max_crit == 1]
    if not skip_term:
        return False, 'P3 没有观察到单飞终态', None
    for m, _t in term:
        chain, err = chain_of(m)
        if err:
            return False, 'P3 终态空闲栈损坏: ' + err, None
        if m.gauge != len(chain):
            return False, 'P3 终态 gauge %d != 可达栈深 %d' % (m.gauge, len(chain)), None
    rows = []
    mf = p3_seeded(Reserve)
    mf.alloc_fail_after = 1
    mf.topup()
    rows.append(('alloc fail: refill_fail=%d refills=%d' % (mf.refill_fail, mf.refills),
                 mf.refill_fail == 1 and mf.refills == 1 and mf.topup_busy == 0))
    empt = [i for i in range(mf.n) if mf.slots[i].state == SLOT_EMPTY]
    rows.append(('empty slots keep page/pa null: %r' % (empt,),
                 all(mf.slots[i].page is None and mf.slots[i].pa == 0 for i in empt)))
    chain, err = chain_of(mf)
    rows.append(('stack intact after failure: chain=%r gauge=%d' % (chain, mf.gauge),
                 err is None and mf.gauge == len(chain)))
    rows.append(('no empty page was published',
                 all(mf.slots[i].page is not None for i in range(mf.n)
                     if mf.slots[i].state == SLOT_FREE)))
    if not all(x[1] for x in rows):
        return False, 'P3 refill 失败未 fail-closed: %r' % (rows,), None
    mf2 = p3_seeded(Reserve)
    mf2.alloc_fail_after = 0
    mf2.topup()
    chain2, err2 = chain_of(mf2)
    if not (mf2.refill_fail == 1 and err2 is None and mf2.gauge == len(chain2) == 2):
        return False, 'P3 首次分配失败未 fail-closed', None
    vw, termw, cfgw, statesw, limw = explore(
        lambda: p3_seeded(ReserveConcurrentTopup),
        [topup_prog(), topup_prog()], p3_check)
    if not vw:
        return False, 'P3 反例未被抓到（允许并发 topup 后仍无违例）', None
    detail = 'interleavings=%d single_flight_terminals=%d refill_fail=1 stack_intact=yes' % (cfg, len(skip_term))
    return True, detail, vw[0][0]

# ================================================== P4 (empty pool) ======
class ReserveDirtyEmptyTake(Reserve):
    # WRONG: an empty stack still mutates a slot (best-effort claim) before refusing.
    def take(self):
        h = Reserve.take(self)
        if h is None:
            s = self.slots[0]
            s.gen = (s.gen + 1) & MASK64
            self.half_state_events += 1
        return h


def p4_empty_take():
    m = Reserve(n=2)
    hs = [m.take() for _ in range(2)]
    if any(x is None for x in hs):
        return False, 'P4 前置条件构造失败', None
    rows = []
    ok = True
    for trial in range(3):
        before = m.snap()
        L = run_prog(m, split_4k_safe_prog())
        after = m.snap()
        st = L.get('status', -1)
        good = (st == STATUS_INSUFFICIENT_RESOURCES) and (before == after)
        rows.append(('pool-empty split #%d: status=0x%08X pool_unchanged=%s'
                     % (trial + 1, st & 0xFFFFFFFF, before == after), good))
        ok = ok and good
    good = m.split_refusals == 3
    rows.append(('refusal counter split_refusals=%d' % m.split_refusals, good))
    ok = ok and good
    last = None
    for h in hs:
        last = m.give_back(dict(h))
    chain, err = chain_of(m)
    good = (last == GB_OK and err is None and m.gauge == len(chain) == 2)
    rows.append(('the two pages are still owned by the takers and can be returned: last=%s gauge=%d depth=%d'
                 % (last, m.gauge, len(chain)), good))
    ok = ok and good
    if not ok:
        return False, 'P4 池空拒绝路径留下半状态: %r' % (rows,), None

    mw = ReserveDirtyEmptyTake(n=2)
    mw.take()
    mw.take()
    before = mw.snap()
    L = run_prog(mw, split_4k_safe_prog())
    after = mw.snap()
    caught = (L.get('status') == STATUS_INSUFFICIENT_RESOURCES and before != after
              and mw.half_state_events == 1)
    if not caught:
        return False, 'P4 反例未被抓到（池空 take 仍改槽却无可观测差异）', None
    ce = ('pool-empty take mutated slot0 gen 1 -> %d although it refused with 0x%08X'
          % (mw.slots[0].gen, STATUS_INSUFFICIENT_RESOURCES))
    detail = 'refusals=3 pool_state_bytes_unchanged=yes pages_recoverable=yes'
    return True, detail, ce


# ===================================================== source anchors =====
SOURCE_FILES = {
    'core': 'YuanGuardHV/hv/arch/npt_core.c',
    'hdr': 'YuanGuardHV/hv/common/npt.h',
}

SOURCE_ANCHORS = [
    ('core', 'YGHV_NPT_RESERVE_PAGES 512u', 'the modelled pool size constant'),
    ('core', 'YGHV_NPT_RES_NIL 0x3FFu', 'the modelled NIL sentinel'),
    ('core', 'YGHV_NPT_RES_LOW 64u', 'the modelled low-water constant'),
    ('core', '(LONG64)(h->gen + 1), (LONG64)h->gen) != h->gen',
     'P1: the generation CAS that is the ABA defence'),
    ('core', 'if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_TAKEN ||',
     'P1: the state/page/gen validation before that CAS'),
    ('core', 'InterlockedExchange(&s->state, YGHV_NPT_SLOT_RETIRED);',
     'P1: the owner-only retire path (no free on the island)'),
    ('core', 'if (InterlockedCompareExchange(&g_npt_res.topup_busy, 1, 0) != 0) {',
     'P3: the topup single-flight'),
    ('core', 'InterlockedIncrement64(&g_npt_res.refill_fail);',
     'P3: the fail-closed refill counter'),
    ('core', 'if (min_active <= s->retire_epoch) {',
     'P2: the quiescence criterion'),
    ('core', '!= (LONG64)YGHV_NPT_ACCESS_GATE) {',
     'P2: the merge-GATE precondition of the reclaimer'),
    ('core', 'uint64_t retire_epoch = npt_reader_epoch_advance(m);',
     'P2: retire_epoch is the OLD epoch, published before RETIRING'),
    ('core', 'if (e >= YGHV_NPT_EPOCH_MAX) {',
     'P2: reader enter fails closed at the epoch ceiling'),
    ('core', 'pt=npt_reserve_take(&h);',
     'P4: the split takes a pool page only after capacity is secured'),
    ('hdr', 'YGHV_NPT_READER_SLOTS 256u', 'the modelled reader-slot count'),
    ('hdr', 'volatile unsigned long long retire_epoch;',
     'retire_epoch lives in the registry slot'),
    ('hdr', 'uint64_t gen;', 'the handle carries the generation it owns'),
]

SOURCE_MUTATIONS = [
    ('P2 anchor removed: reclaim stops comparing retire_epoch',
     'core', 'if (min_active <= s->retire_epoch) {', 'if (0) {'),
    ('P1 anchor removed: give_back stops CASing the generation',
     'core', '(LONG64)(h->gen + 1), (LONG64)h->gen) != h->gen',
     '(LONG64)(h->gen + 1), 0) != 0'),
    ('P3 anchor removed: topup stops being single-flight',
     'core', 'if (InterlockedCompareExchange(&g_npt_res.topup_busy, 1, 0) != 0) {',
     'if (0) {'),
    ('P4 anchor removed: the split no longer takes from the pool',
     'core', 'pt=npt_reserve_take(&h);', 'pt=npt_reserve_alloc(&h);'),
]


def reclaim_body(root):
    try:
        text = (Path(root) / SOURCE_FILES['core']).read_text(encoding='utf-8',
                                                             errors='replace')
    except Exception as exc:
        return None, '无法读取源码: %r' % (exc,)
    start = text.find('int npt_retire_reclaim(npt_mgr_t *m) {')
    if start < 0:
        return None, '找不到 npt_retire_reclaim 定义'
    end = text.find('\n}\n', start)
    return text[start:end if end > 0 else len(text)], None


def check_reclaim_shape(root):
    """Source-grounded statement of the reclaimer's sampling shape -- HARDENED.

    U-02 F-1 made the reclaimer re-test quiescence after the RETIRING->RECLAIMING
    claim and roll the claim back atomically when it no longer holds. The model
    must therefore see, at minimum:
      * at least two reader-slot scans (pre-sweep sample + post-claim recheck),
      * one of them AFTER the RECLAIMING claim,
      * the rollback is an atomic exchange of ctl back to the captured value,
      * the rollback happens BEFORE any release (give_back / MmFreeContiguousMemory).

    This is the same insurance as before: if the driver's sampling shape changes
    again, the self-test goes red instead of the proof silently ageing.
    """
    body, err = reclaim_body(root)
    if body is None:
        return False, [(err, False)]
    rows = []
    scans = body.count('reader_slots[')
    claim_at = body.find('YGHV_NPT_REG_RECLAIMING')
    first_scan = body.find('reader_slots[')
    last_scan = body.rfind('reader_slots[')
    release_at = body.find('npt_reserve_give_back(&h)')
    free_at = body.find('MmFreeContiguousMemory(va)')
    rollback_at = body.find('InterlockedExchange64(&s->ctl, c)')
    rows.append(('reclaimer reader-slot scans = %d (need >= 2: pre-sweep sample + post-claim recheck)'
                 % scans, scans >= 2))
    rows.append(('a pre-sweep sample still exists (scan@%d < claim@%d)'
                 % (first_scan, claim_at), 0 <= first_scan < claim_at))
    rows.append(('a post-claim recheck exists (claim@%d < last scan@%d)'
                 % (claim_at, last_scan), claim_at > 0 and last_scan > claim_at))
    rows.append(('the claim is rolled back atomically with InterlockedExchange64(&s->ctl, c)'
                 , rollback_at > claim_at))
    rows.append(('the rollback precedes every release (rollback@%d < give_back@%d, free@%d)'
                 % (rollback_at, release_at, free_at),
                 release_at > rollback_at and free_at > rollback_at))
    return all(x[1] for x in rows), rows


def check_reclaim_shape_control(root):
    """Negative control: deleting the post-claim recheck must turn the shape red.

    A gate that only ever says PASS is a gate that measures nothing. This removes
    the recheck from an IN-MEMORY copy of the real source and requires
    check_reclaim_shape() to reject it -- i.e. reverting U-02 F-1 is detected.
    """
    text = None
    try:
        text = (Path(root) / SOURCE_FILES['core']).read_text(encoding='utf-8',
                                                             errors='replace')
    except Exception as exc:
        return False, [('无法读取源码: %r' % (exc,), False)]
    start = text.find('int npt_retire_reclaim(npt_mgr_t *m) {')
    end = text.find('\n}\n', start) if start >= 0 else -1
    if start < 0 or end < 0:
        return False, [('找不到 npt_retire_reclaim 函数体', False)]
    body = text[start:end]
    i = body.find('if (recheck <= s->retire_epoch) {')
    j = body.find('va = s->va;', i)
    if i < 0 or j < 0:
        return False, [('找不到复检块，无法做反向对照', False)]
    mutated_body = body[:i] + body[j:]
    mutated = text[:start] + mutated_body + text[end:]
    rows = []
    ok = True
    # Re-run the same predicate against the mutated text by shadowing the reader.
    orig = reclaim_body
    try:
        globals()['reclaim_body'] = lambda root_: (mutated_body, None)
        ok_shape, _r = check_reclaim_shape(root)
    finally:
        globals()['reclaim_body'] = orig
    rows.append(('删掉 claim 后复检 -> 形状闸门报告漂移', not ok_shape))
    ok = ok and (not ok_shape)
    # And the untouched source must still pass.
    ok_shape2, _r2 = check_reclaim_shape(root)
    rows.append(('未改动源码仍然通过形状闸门', ok_shape2))
    ok = ok and ok_shape2
    return ok, rows


def default_root():
    return Path(__file__).resolve().parents[3]


def load_source_texts(root):
    texts = {}
    errs = []
    for key, rel in SOURCE_FILES.items():
        try:
            texts[key] = (Path(root) / rel).read_text(encoding='utf-8', errors='replace')
        except Exception as exc:
            errs.append('%s: %r' % (rel, exc))
    return texts, errs


def check_sources(root, texts=None, verbose=False):
    rows = []
    ok = True
    if texts is None:
        texts, errs = load_source_texts(root)
        for e in errs:
            rows.append(('无法读取源码 ' + e, False))
            ok = False
    for key, anchor, why in SOURCE_ANCHORS:
        if key not in texts:
            continue
        hit = anchor in texts[key]
        if verbose or not hit:
            rows.append(('%s %-6s %-52s (%s)' % ('OK  ' if hit else 'DRIFT', key,
                                                anchor[:52], why), hit))
        ok = ok and hit
    return ok, rows


def mutation_selftest(root):
    texts, errs = load_source_texts(root)
    rows = []
    ok = not errs
    for e in errs:
        rows.append(('无法读取源码 ' + e, False))
    for name, key, old, new in SOURCE_MUTATIONS:
        if old not in texts.get(key, ''):
            rows.append((name + ' -> 锚点缺失，无法做变异', False))
            ok = False
            continue
        mutated = dict(texts)
        mutated[key] = texts[key].replace(old, new, 1)
        okm, _r = check_sources(root, mutated)
        rows.append((name + ' -> 源码闸门报告漂移', not okm))
        ok = ok and (not okm)
    return ok, rows

# ================================================================= main =====
def main(argv=None):
    ap = argparse.ArgumentParser(description='U02-a NPT generation-reclaim offline model')
    ap.add_argument('--self-test', action='store_true')
    ap.add_argument('--root', default=str(default_root()))
    ap.add_argument('--skip-source', action='store_true')
    ap.add_argument('--verbose', action='store_true')
    args = ap.parse_args(argv)

    rc = 0
    line = '=' * 78
    print(line)
    print('U02-a  ARCH-01a generation-tagged reserve free stack + ARCH-01c reader-epoch')
    print('       retire reclaimer -- offline executable model, 4 properties + 4 counterexamples')
    print(line)
    print('model  : %s' % Path(__file__).name)
    print('root   : %s   (read-only: no .c/.h is written)' % args.root)
    print('scaling: reserve slots 4 (src 512), low-water 3 (src 64), reader slots 3 (src 256)')
    print('encoding: head = 54-bit tag << 10 | 10-bit idx, NIL = 0x3FF, tag/idx mask exact')
    print('')

    if not args.skip_source:
        ok_src, rows = check_sources(args.root, verbose=args.verbose)
        for text, good in rows:
            if args.verbose or not good:
                print('  ' + text)
        print('%s source anchors: %d checked, all present=%s'
              % ('[PASS]' if ok_src else '[FAIL]', len(SOURCE_ANCHORS), ok_src))
        if not ok_src:
            print('[FAIL] 源码锚点漂移：模型证明的协议与驱动源码不一致')
            return 1
        ok_mut, mrows = mutation_selftest(args.root)
        for text, good in mrows:
            print('  %s %s' % ('ok  ' if good else 'FAIL', text))
        print('%s source drift mutations: %d/%d detected'
              % ('[PASS]' if ok_mut else '[FAIL]', len(SOURCE_MUTATIONS), len(SOURCE_MUTATIONS)))
        if not ok_mut:
            print('[FAIL] 源码闸门对协议漂移不敏感')
            return 1
        ok_shape, srows = check_reclaim_shape(args.root)
        for text, good in srows:
            print('  %s %s' % ('ok  ' if good else 'FAIL', text))
        ok_pre, prows = check_reclaim_shape_control(args.root)
        for text, good in prows:
            print('  %s %s' % ('ok  ' if good else 'FAIL', text))
        ok_shape = ok_shape and ok_pre
        print('%s reclaimer sampling shape (hardened): pre-sweep sample + post-claim '
              'recheck + atomic rollback before any release'
              % ('[PASS]' if ok_shape else '[FAIL]'))
        if not ok_shape:
            print('[FAIL] npt_retire_reclaim 的采样形状变了，P2 的「已发布实现」分支必须重做')
            return 1
        print('')

    props = [
        ('P1', 'ABA 安全：只有持 slot 当前 gen 的 handle 能推进 gen，重复/陈旧/外来 handle 被拒且不改槽',
         p1_aba, '去掉 give_back 的 gen 比较（任一 giver 都能把 gen 推到 g+1）'),
        ('P2', 'RETIRING→读安全：PT 仅当 retire_epoch 早于所有活跃 reader_epoch 时被回收',
         p2_retire_quiescence, '回收忽略 retire_epoch（读者还活着就把 PT 页释放）'),
        ('P3', 'topup 单飞 + refill 失败 fail-closed（不起第二个 refill，不投毒空闲栈）',
         p3_topup_single_flight, '不认 topup_busy，两个 topup 并发 refill'),
        ('P4', '池空 take 返回 STATUS_INSUFFICIENT_RESOURCES 且不留半状态',
         p4_empty_take, '池空时仍改槽（best-effort 抢槽后再报错）'),
    ]
    caught = 0
    passed = 0
    findings = []
    for tag, desc, fn, wrong in props:
        res = fn()
        ok, detail, ce = res[0], res[1], res[2]
        if len(res) > 3 and res[3]:
            findings.append((tag, res[3]))
        if ok:
            passed += 1
            print('[PASS] %s %s' % (tag, desc))
            print('       evidence: %s' % detail)
        else:
            print('[FAIL] %s %s' % (tag, desc))
            print('       reason  : %s' % detail)
            rc = 1
        if ce:
            caught += 1
            print('[PASS] 反例被抓 %s %s -> %s' % (tag, wrong, ce))
        else:
            print('[FAIL] 反例未被抓到 %s %s' % (tag, wrong))
            rc = 1
        print('')

    if findings:
        print(line)
        print('COUNTER-CONTROL（修复前形态的协议窗口，永久保留作反向对照；当前源码已硬化）')
        for tag, v in findings:
            print('  [%s] %s' % (tag, v[0]))
            for step in v[1]:
                print('        %s' % step)
        print('')
    print(line)
    verdict = 'PASS' if (rc == 0 and passed == len(props) and caught == len(props)) else 'FAIL'
    print('SUMMARY: properties %d/%d PASS | counterexamples caught %d/%d | RESULT=%s'
          % (passed, len(props), caught, len(props), verdict))
    print(line)
    return 0 if verdict == 'PASS' else 1


if __name__ == '__main__':
    sys.exit(main())
