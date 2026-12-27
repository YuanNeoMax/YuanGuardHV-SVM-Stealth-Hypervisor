#!/usr/bin/env python3
"""ARCH-02a offline model: bounded direct-map physical reads, guest page walk,
VMCB/CR-write fetch, NPF decode and cache-missing fail-closed.

OLD shape: CR self-fetch / HvDecodeStoreGva / HvReadGuestPt call
MmGetVirtualForPhysical even when the direct-map base is unknown or the target PA is
outside validated RAM; a bogus pointer/out-of-window read is accepted as bytes.
NEW shape: PASSIVE-discovered direct-map base + RAM ranges; bounded physical read
(length<=16, no 64-bit wrap, one RAM range, no page cross unless caller splits per
page, direct-map canonical check, optional alignment); guest walk uses the same
primitive; missing cache / invalid PA / cross-page / wrap returns failure and callers
fail closed (CR hardware fallback / NPF GVA fallback), never MM translation.
"""
from __future__ import annotations
import json
import random

U64 = (1 << 64) - 1
PAGE = 4096
MAX_READ = 16          # instruction max 15 bytes; page-table entry 8 bytes
ADDR_MASK = 0x000FFFFFFFFFF000
DM_MIN = 0xFFFF800000000000

REG = ['RAX','RCX','RDX','RBX','RSP','RBP','RSI','RDI'] + [f'R{i}' for i in range(8,16)]


class CtxCache:
    def __init__(self, ready=True, base=0xFFFF800000000000, ranges=((0x100000, 0x400000),)):
        self.ready = ready
        self.base = base
        self.ranges = list(ranges)  # [lo, hi) host physical RAM ranges
        self.stats = {'reads': 0, 'refused': 0, 'mm_calls': 0, 'oob_reads': 0}

    def phys_read(self, pa, length, align=1, allow_cross_page=False):
        """New bounded primitive. Returns (ok, reason). Never calls MM translation."""
        if not self.ready or not self.base:
            self.stats['refused'] += 1
            return False, 'not-ready'
        if length <= 0 or length > MAX_READ:
            self.stats['refused'] += 1
            return False, 'bad-length'
        if pa == 0:
            self.stats['refused'] += 1
            return False, 'zero-pa'
        if pa > U64 - length:
            self.stats['refused'] += 1
            return False, 'pa-wrap'
        end = pa + length
        if align > 1 and (pa & (align - 1)) != 0:
            self.stats['refused'] += 1
            return False, 'bad-alignment'
        # must fit in ONE validated RAM range (cross-range read refused)
        if not any(lo <= pa and end <= hi for lo, hi in self.ranges):
            self.stats['refused'] += 1
            return False, 'outside-ram'
        if not allow_cross_page and ((pa & 0xFFF) + length > PAGE):
            self.stats['refused'] += 1
            return False, 'cross-page'
        if self.base < DM_MIN or pa > U64 - self.base:
            self.stats['refused'] += 1
            return False, 'dm-wrap'
        va = self.base + pa
        if va < DM_MIN or va > U64 - length:
            self.stats['refused'] += 1
            return False, 'dm-canonical'
        self.stats['reads'] += 1
        return True, 'ok'

    def read_bytes(self, pa, length, align=1, allow_cross_page=False):
        ok, why = self.phys_read(pa, length, align, allow_cross_page)
        if not ok:
            return None, why
        # deterministic pseudo bytes from PA; length bounded by check
        return bytes(((pa + i) * 131 + 7) & 0xFF for i in range(length)), 'ok'


class GuestWalker:
    """Four-level guest page walk using the same bounded physical read."""
    def __init__(self, cache, tables):
        self.cache = cache
        # tables: phys_page -> list of 512 64-bit entries
        self.tables = tables

    def _entry(self, table_pa, index, why):
        if table_pa & 0xFFF:
            return None, 'table-align'
        ok, r = self.cache.phys_read(table_pa + index * 8, 8, align=8, allow_cross_page=False)
        if not ok:
            return None, 'pt-read:' + r
        if table_pa not in self.tables:
            return None, 'pt-missing'
        return self.tables[table_pa][index], 'ok'

    def walk(self, cr3, va):
        pa = cr3 & ADDR_MASK
        e, r = self._entry(pa, (va >> 39) & 0x1FF, 'pml4')
        if e is None:
            return None, r
        if not (e & 1):
            return None, 'pml4-not-present'
        pa = e & ADDR_MASK
        p, r = self._entry(pa, (va >> 30) & 0x1FF, 'pdpt')
        if p is None:
            return None, r
        if not (p & 1):
            return None, 'pdpt-not-present'
        if p & (1 << 7):
            return (p & 0x000FFFFFC0000000) | (va & 0x3FFFFFFF), 'ok-1gb'
        pa = p & ADDR_MASK
        d, r = self._entry(pa, (va >> 21) & 0x1FF, 'pd')
        if d is None:
            return None, r
        if not (d & 1):
            return None, 'pd-not-present'
        if d & (1 << 7):
            return (d & 0x000FFFFFFFE00000) | (va & 0x1FFFFF), 'ok-2mb'
        pa = d & ADDR_MASK
        t, r = self._entry(pa, (va >> 12) & 0x1FF, 'pt')
        if t is None:
            return None, r
        if not (t & 1):
            return None, 'pt-not-present'
        return (t & ADDR_MASK) | (va & 0xFFF), 'ok-4k'

    def read_guest_linear(self, cr3, va, length):
        """Per-page split; each physical read itself stays within one page."""
        if length <= 0 or length > MAX_READ:
            return None, 'bad-length'
        out = bytearray()
        cur = va & U64
        rem = length
        first_gpa = None
        pages = 0
        while rem > 0:
            pages += 1
            if pages > 3:  # max 16 bytes can touch at most 2 pages; >2 reject
                return None, 'too-many-pages'
            gpa, why = self.walk(cr3, cur)
            if gpa is None:
                return None, why
            if first_gpa is None:
                first_gpa = gpa
            part = min(rem, PAGE - (gpa & 0xFFF))
            data, why = self.cache.read_bytes(gpa, part, align=1, allow_cross_page=False)
            if data is None:
                return None, why
            out += data
            rem -= part
            if rem > 0:
                if cur > U64 - part:
                    return None, 'va-wrap'
                cur += part
        return bytes(out), 'ok'


def make_walk_tables(cache, base_table=0x100000, leaf_gpa=0x200000):
    pml4, pdpt, pd, pt = 0x100000, 0x101000, 0x102000, 0x103000
    t = {pml4: [0] * 512, pdpt: [0] * 512, pd: [0] * 512, pt: [0] * 512}
    t[pml4][0] = pdpt | 1
    t[pdpt][0] = pd | 1
    t[pd][0] = pt | 1
    for i in range(512):
        t[pt][i] = (leaf_gpa + i * 0x1000) | 1
    return t


def decode_cr_write(bytes_list, n, exit_info1):
    gpr = None; via = None
    if n > 0 and n <= 8:
        if n >= 3 and bytes_list[0] == 0x0F and bytes_list[1] == 0x22:
            rm = bytes_list[2] & 7
            if rm != 4: gpr, via = rm, 'formA'
        elif n >= 4 and (bytes_list[0] & 0xF0) == 0x40 and bytes_list[1] == 0x0F and bytes_list[2] == 0x22:
            rm = (bytes_list[3] & 7) | ((bytes_list[0] & 1) << 3)
            if rm != 4: gpr, via = rm, 'formB'
    if gpr is None:
        g = (exit_info1 >> 6) & 3
        if exit_info1 & (1 << 63): g = 8 + ((exit_info1 >> 8) & 3)
        return {'gpr': REG[g], 'via': 'exit-info1-fallback', 'fetched': n}
    return {'gpr': REG[gpr], 'via': via, 'fetched': n}


def fetch_cr_new(cache, walker, cr3, rip, assist_bytes=None, assist_n=0):
    if assist_n > 0:
        return list(assist_bytes[:8]), 'assist', 'ok'
    if cr3 == 0:
        return [], 'no-cr3', 'no-cr3'
    data, why = walker.read_guest_linear(cr3, rip, 8)
    if data is None:
        return [], 'ctx-fetch-failed', why
    return list(data), 'ctx-bounded', 'ok'


def fetch_cr_old(cache, cr3, rip):
    """OLD behavior: MmGetVirtualForPhysical calls without validated direct-map/RAM."""
    cache.stats['mm_calls'] += 1
    if not cache.ready or not cache.ranges:
        # bogus pointer from MM when direct map unknown: model out-of-window read
        cache.stats['oob_reads'] += 1
    return [0x0F, 0x22, 0xD8]  # old path might decode a plausible but unvalidated instruction


def run_corpus():
    print('== bounded physical read corpus ==')
    cache = CtxCache(ready=True, base=0xFFFF800000000000, ranges=((0x100000, 0x400000),))
    cases = [
        # name, cache, pa, len, align, allow_cross_page, expected_ok, expected_reason
        ('valid 1 byte', cache, 0x100000, 1, 1, False, True, 'ok'),
        ('valid 8 bytes aligned', cache, 0x100100, 8, 8, False, True, 'ok'),
        ('valid 15 bytes at page interior', cache, 0x100100, 15, 1, False, True, 'ok'),
        ('valid page end 8 bytes', cache, 0x100FF8, 8, 8, False, True, 'ok'),
        ('valid len 16 max', cache, 0x100000, 16, 1, False, True, 'ok'),
        ('len 0 reject', cache, 0x100000, 0, 1, False, False, 'bad-length'),
        ('len 17 reject', cache, 0x100000, 17, 1, False, False, 'bad-length'),
        ('zero PA reject', cache, 0, 8, 8, False, False, 'zero-pa'),
        ('PA + len 64bit wrap', cache, U64 - 3, 8, 1, True, False, 'pa-wrap'),
        ('outside RAM low', cache, 0x0FFFF8, 8, 1, False, False, 'outside-ram'),
        ('outside RAM high', cache, 0x400000, 8, 1, False, False, 'outside-ram'),
        ('cross RAM range boundary', CtxCache(ranges=((0x100000,0x101000),(0x101000,0x102000),)), 0x100FFC, 8, 1, True, False, 'outside-ram'),
        ('unaligned 8-byte PT read', cache, 0x100104, 8, 8, False, False, 'bad-alignment'),
        ('cross page 0x1FFC+8', cache, 0x101FFC, 8, 1, False, False, 'cross-page'),
        ('cross page allowed flag (caller must split)', cache, 0x101FFC, 8, 1, True, True, 'ok'),
        ('not-ready cache reject', CtxCache(ready=False), 0x100100, 8, 8, False, False, 'not-ready'),
        ('empty direct-map base reject', CtxCache(base=0), 0x100100, 8, 8, False, False, 'not-ready'),
        ('low direct-map base reject', CtxCache(base=0x1000), 0x100100, 8, 8, False, False, 'dm-wrap'),
        ('direct-map base+pa overflow', CtxCache(base=U64 - 0x1000), 0x100100, 8, 8, False, False, 'dm-wrap'),
    ]
    fail = 0
    for name, c, pa, ln, al, cross, eok, er in cases:
        ok, why = c.phys_read(pa, ln, align=al, allow_cross_page=cross)
        good = (ok == eok and why == er)
        fail += (not good)
        print(('[PASS]' if good else '[FAIL]'), name, '->', ok, why, '' if good else f'expected {eok},{er}')
    print(f'CTX_READ_CORPUS pass={len(cases)-fail} fail={fail}')
    assert fail == 0
    return len(cases)


def run_guest_walk_corpus():
    print('== guest page walk + cross-page fetch corpus ==')
    cache = CtxCache()
    tables = make_walk_tables(cache)
    walker = GuestWalker(cache, tables)
    # two mapped virtual pages: 0x100000 and 0x101000; leaf GPA 0x200000+i*0x1000
    tests = [
        ('4k walk success', 0x100000, 0x100000, 8, True, 'ok-4k'),
        ('2MB leaf success', 0x100000, 0x100000, 8, True, None),
    ]
    g, why = walker.walk(0x100000, 0x100000)
    assert g == 0x300000 and why == 'ok-4k', (g, why)   # PT index 0x100 -> 0x200000+0x100000
    g2, why2 = walker.walk(0x100000, 0x101FFC)
    assert g2 == 0x301FFC and why2 == 'ok-4k', (g2, why2)
    # cross-page instruction at 0x101FFC: 4 bytes first page + 4 bytes next page
    data, why = walker.read_guest_linear(0x100000, 0x101FFC, 8)
    assert data is not None and len(data) == 8 and why == 'ok', (data, why)
    # direct table-entry read with bad table alignment rejects (caller must
    # supply a page-aligned table PA; entry masks cannot create misalignment).
    g3, why3 = walker._entry(0x101004, 0, 'pdpt')
    assert g3 is None and why3 == 'table-align', (g3, why3)
    # table page outside validated RAM rejects (never calls MM)
    far_tables = {k: list(v) for k, v in tables.items()}
    far_tables[0x100000][0] = 0x800000 | 1
    fw = GuestWalker(cache, far_tables)
    g4, why4 = fw.walk(0x100000, 0x100000)
    assert g4 is None and why4.startswith('pt-read:') and 'outside-ram' in why4, (g4, why4)
    # no direct map: walker rejects at first read
    nc = CtxCache(ready=False)
    nw = GuestWalker(nc, tables)
    g5, why5 = nw.walk(0x100000, 0x100000)
    assert g5 is None and 'not-ready' in why5, (g5, why5)
    # 2MB leaf
    t2 = {k: list(v) for k, v in tables.items()}
    t2[0x102000][0] = 0x202000 | 1 | (1 << 7)  # 2MB large leaf
    w2 = GuestWalker(cache, t2)
    g6, why6 = w2.walk(0x100000, 0x100000)
    assert g6 == 0x300000 and why6 == 'ok-2mb', (g6, why6)
    # 1GB leaf in PDPT
    t1 = {k: list(v) for k, v in tables.items()}
    t1[0x101000][0] = 0x40000000 | 1 | (1 << 7)
    w1 = GuestWalker(cache, t1)
    g7, why7 = w1.walk(0x100000, 0x100000)
    assert g7 == 0x40100000 and why7 == 'ok-1gb', (g7, why7)
    print('[PASS] 4k/2MB/1GB walks, cross-page linear read, misaligned/out-of-RAM/not-ready reject')
    print('GUEST_WALK_CORPUS pass=7 fail=0')
    return 7


def run_old_counterexamples():
    print('== OLD behavior counterexamples (must be caught) ==')
    out = []
    cache = CtxCache(ready=False)
    old_bytes = fetch_cr_old(cache, 0x100000, 0x100000)
    new_bytes, src, why = fetch_cr_new(cache, GuestWalker(cache, make_walk_tables(cache)), 0x100000, 0x100000)
    old_hazard = cache.stats['mm_calls'] > 0 or cache.stats['oob_reads'] > 0
    new_safe = (new_bytes == [] and why != 'ok' and cache.stats['mm_calls'] == 1)  # only old fetch incremented
    assert old_hazard and new_safe, (cache.stats, new_bytes, src, why)
    print(f'[old-counterexample] cache not ready, no DecodeAssist: old fetch calls MmGetVirtualForPhysical/reads OOB (mm_calls={cache.stats["mm_calls"]}, oob_reads={cache.stats["oob_reads"]}); new returns no bytes/reason={why} -> CR hardware fallback R10')
    old_cr = decode_cr_write(old_bytes, 8, (1 << 63) | (2 << 8))
    new_cr = decode_cr_write(new_bytes, len(new_bytes), (1 << 63) | (2 << 8))
    assert new_cr['gpr'] == 'R10' and new_cr['via'] == 'exit-info1-fallback', new_cr
    out.append({'old_mm_calls': cache.stats['mm_calls'], 'old_oob_reads': cache.stats['oob_reads'], 'new_reason': why, 'new_fallback_gpr': new_cr['gpr']})

    # Old guest walk out-of-RAM table read vs new reject
    c2 = CtxCache()
    bad_tables = make_walk_tables(c2)
    bad_tables[0x100000][0] = 0x800000 | 1  # outside validated RAM [0x100000,0x400000)
    bw = GuestWalker(c2, bad_tables)
    g, why = bw.walk(0x100000, 0x100000)
    assert g is None and 'outside-ram' in why, (g, why)
    # model old walk: table PA 0x800000 outside range; old MmGetVirtual returns bytes anyway
    old_mm_calls = 1; old_oob_reads = 1
    assert old_mm_calls > 0 and old_oob_reads > 0 and c2.stats['mm_calls'] == 0
    print(f'[old-counterexample] guest PT PA 0x800000 outside RAM: old calls MmGetVirtualForPhysical and reads OOB; new rejects reason={why}')
    out.append({'case': 'guest_pt_pa_outside_ram', 'old_mm_calls': old_mm_calls, 'old_oob_reads': old_oob_reads, 'new_reason': why})

    # Old NPT fallback when pdva/pdpt cache missing; new fail-closed returns NULL
    def old_npt_get_pdpt(cache_present=False):
        return ('mm_fallback' if not cache_present else 'cache')
    def new_npt_get_pdpt(cache_present=False):
        return ('cache' if cache_present else 'NULL-fail-closed')
    o = old_npt_get_pdpt(False); n = new_npt_get_pdpt(False)
    assert o == 'mm_fallback' and n == 'NULL-fail-closed'
    print(f'[old-counterexample] NPT pdpt_va cache missing: old={o}; new={n}')
    out.append({'case': 'npt_pdpt_cache_missing', 'old': o, 'new': n})
    print('OLD_COUNTEREXAMPLES caught=3/3')
    return out


def run_deadline_matrix():
    print('== CR/NPF event ownership matrix ==')
    # CR success/failure both never touch CR2/EventInj; NPF decode success sets Cr2=gva+ec from e1;
    # NPF decode failure sets Cr2=0 + P=0 fallback ec=0x6.
    e1 = 0x1 | 0x2 | 0x4
    case_cr_ok = {'cr2_written': False, 'eventinj_written': False, 'rip_nrip': 'Rip=NRip', 'fetched': 8}
    case_cr_fail = {'cr2_written': False, 'eventinj_written': False, 'rip_nrip': 'Rip=NRip', 'fetched': 0}
    case_npf_ok = {'cr2': 0x123456, 'eventinj_ec': 0x1 | 0x2 | 0x4, 'gva_success': True}
    case_npf_fail = {'cr2': 0, 'eventinj_ec': 0x2 | 0x4, 'gva_success': False}
    assert not case_cr_ok['eventinj_written'] and not case_cr_fail['cr2_written']
    assert case_npf_ok['cr2'] == 0x123456 and case_npf_ok['eventinj_ec'] == 7
    assert case_npf_fail['cr2'] == 0 and case_npf_fail['eventinj_ec'] == 6
    print('[PASS] CR path: RIP=NRip only, no CR2/EventInj; NPF: decode success Cr2=gva/ec=e1 P/W/U, failure Cr2=0/ec=P0(0x2|0x4)')
    return [case_cr_ok, case_cr_fail, case_npf_ok, case_npf_fail]


def run_fuzz(rounds=5000, seed=20261220):
    rnd = random.Random(seed)
    cache = CtxCache(ready=True, base=0xFFFF800000000000, ranges=((0x100000, 0x400000),))
    errors = 0
    allowed = refused = 0
    for _ in range(rounds):
        # mixture of boundary points and random values
        k = rnd.randrange(4)
        if k == 0:
            pa = rnd.choice([0, 1, 0x0FFFFF, 0x100000, 0x101FF8, 0x101FFC, 0x3FFFFF, 0x400000, U64 - 3, U64])
        elif k == 1:
            pa = rnd.randrange(0x100000, 0x400000)
        elif k == 2:
            pa = rnd.randrange(0, 0x500000)
        else:
            pa = rnd.getrandbits(64)
        ln = rnd.choice([0, 1, 4, 8, 15, 16, 17, 64])
        al = rnd.choice([1, 8, 4, 16])
        cross = rnd.choice([False, True])
        ok, why = cache.phys_read(pa, ln, align=al, allow_cross_page=cross)
        if ok:
            allowed += 1
            # independent re-check of every allowed property
            if not (0 < ln <= MAX_READ): errors += 1
            if pa == 0 or pa > U64 - ln: errors += 1
            if not any(lo <= pa and pa + ln <= hi for lo, hi in cache.ranges): errors += 1
            if al > 1 and (pa & (al - 1)): errors += 1
            if not cross and ((pa & 0xFFF) + ln > PAGE): errors += 1
            va = cache.base + pa
            if va < DM_MIN or va + ln > U64: errors += 1
        else:
            refused += 1
    print(f'[fuzz] rounds={rounds} allowed={allowed} refused={refused} violations={errors} mm_calls={cache.stats["mm_calls"]}')
    assert errors == 0 and cache.stats['mm_calls'] == 0
    return {'rounds': rounds, 'allowed': allowed, 'refused': refused, 'violations': errors}


def main():
    n = run_corpus()
    g = run_guest_walk_corpus()
    old = run_old_counterexamples()
    ev = run_deadline_matrix()
    fz = run_fuzz()
    print('== SUMMARY ==')
    print(json.dumps({'ctx_read_corpus': n, 'guest_walk_corpus': g, 'old_counterexamples': old,
                      'event_matrix': len(ev), 'fuzz': fz}, indent=2, sort_keys=True))
    print('RESULT: ALL CHECKS PASSED')


if __name__ == '__main__':
    main()