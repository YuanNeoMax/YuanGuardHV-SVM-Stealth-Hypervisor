#!/usr/bin/env python3
"""ARCH-02b v2 model: pure CR-write decode core + adapter state machine.

Canonical core matches hv/common/yghv_cr_decode.h:
  * bytes form A: 0F 22 /r (n>=3)
  * bytes form B: 40..4F 0F 22 /r (n>=4; REX.B extends rm; REX.R must be 0)
  * ModRM.reg must equal CR index from ExitCode; mod ignored; RSP legal.
  * canonical hardware fallback only if DecodeAssist supported (CPUID
    0x8000000A.EDX[7]), ExitInfo1 bit63=1, bits[62:4]=0; gpr = bits[3:0].
  * Old bits[7:6]/bits[9:8] fallback is intentionally NOT accepted.

The adapter model covers: DecodeAssist count handling (0 => self-fetch,
1..15 => copy min(n,8), >15 => no bytes and no self-fetch), page-local
self-fetch with range_ok, GPR selection (RAX/RSP from StateSaveArea, other
14 from GUEST_REGISTERS[15-gpr]), failure with no guest state write, and
the CR3/CR4/TlbControl/Rip ordering.
"""
import sys

U64 = (1 << 64) - 1
RSP_PLACEHOLDER = U64
REG = ['RAX','RCX','RDX','RBX','RSP','RBP','RSI','RDI'] + [f'R{i}' for i in range(8,16)]
OK_BYTES, OK_HW, BAD_BYTES, BAD_HW = 0, 1, 2, 3

def cr_index_from_exit_code(code):
    if 0x10 <= code <= 0x1F:
        return (True, code & 0xF)
    return (False, 0)

def decode_cr_write_gpr(bytes_, n, exit_code, exit_info1, da_supported):
    ci_ok, ci_idx = cr_index_from_exit_code(exit_code)
    r = {'ok': False, 'gpr': 0, 'via_bytes': False, 'status': BAD_BYTES}
    modrm = None
    rex = 0
    if ci_ok and bytes_ is not None and 3 <= n <= 8:
        if len(bytes_) < n:
            bytes_ = None
        if bytes_ is not None:
            if bytes_[0] == 0x0F and bytes_[1] == 0x22:
                modrm = bytes_[2]
            elif n >= 4 and (bytes_[0] & 0xF0) == 0x40 and bytes_[1] == 0x0F and bytes_[2] == 0x22:
                rex = bytes_[0]
                modrm = bytes_[3]
    if modrm is not None and (rex & 0x04) == 0 and ((modrm >> 3) & 7) == ci_idx:
        r.update(ok=True, gpr=(modrm & 7) | ((rex & 1) << 3), via_bytes=True, status=OK_BYTES)
        return r
    if ci_ok and da_supported and (exit_info1 & (1 << 63)) != 0 and (exit_info1 & 0x7FFFFFFFFFFFFFF0) == 0:
        r.update(ok=True, gpr=exit_info1 & 0xF, via_bytes=False, status=OK_HW)
        return r
    r['status'] = BAD_HW
    return r

def range_ok(addr, length, win_start, win_size, page_size, allow_cross_page):
    def out(reason): return {'ok': False, 'reason': reason}
    for v in (addr, win_start, win_size):
        if v < 0 or v > U64: return out(8)
    if length <= 0 or length > 8: return out(1)
    if win_size == 0: return out(2)
    if page_size <= 0 or (page_size & (page_size - 1)) != 0: return out(3)
    if addr > U64 - (length - 1): return out(4)
    last = addr + length - 1
    if win_start > U64 - (win_size - 1): return out(5)
    win_last = win_start + win_size - 1
    if addr < win_start or last > win_last: return out(6)
    if not allow_cross_page and ((addr & (page_size - 1)) + length) > page_size: return out(7)
    return {'ok': True, 'reason': 0}

class AdapterState:
    def __init__(self, cr3=0x1111, cr4=0x2222, padding1=0x3333, ncr3=0x4444,
                 tlb=0, rip=0x5555, nrip=0x6666, eventinj=0x7777, cr2=0x8888,
                 guest_regs=None, ssa_rax=None, ssa_rsp=None):
        self.cr3, self.cr4, self.padding1, self.ncr3 = cr3, cr4, padding1, ncr3
        self.tlb, self.rip, self.nrip, self.eventinj, self.cr2 = tlb, rip, nrip, eventinj, cr2
        # guest_regs[15-gpr] convention; slot 11 (RSP) is PUSHAQ -1 placeholder
        self.guest_regs = list(guest_regs) if guest_regs is not None else [0]*16
        if guest_regs is None:
            for gpr in range(16):
                if gpr == 4:
                    self.guest_regs[15-gpr] = RSP_PLACEHOLDER
                elif gpr == 0:
                    self.guest_regs[15-gpr] = 0xDEAD000000000000  # host PUSHAQ garbage
                else:
                    self.guest_regs[15-gpr] = 0xA000000000000000 + gpr
        self.ssa_rax = 0xB000000000000000 if ssa_rax is None else ssa_rax
        self.ssa_rsp = 0xB000000000000004 if ssa_rsp is None else ssa_rsp
        self.writes = []
        self.fatal = 0
        self.abort = None
        self.fake_alt_calls = 0
        self.gpr_reads = 0
        self.selffetch_calls = 0
        self.da_len_used = None
        self.selffetch_len = None

def run_adapter(state, exit_code, exit_info1, da_n=0, da_bytes=None, da_supported=1,
                da_enabled=True, cur_cr3=0x3333, gpa_ok=True, va_present=True,
                va_mem=None, va_off=0, fake_alt_active=False, fake_alt_pa=0, main_pa=0,
                force_range_fail=False):
    def run_walk():
        state.selffetch_calls += 1
        if not gpa_ok or not va_present:
            return None, 0
        mem = bytes(va_mem if va_mem is not None else [0x0F,0x22,0xD8]) + bytes(8)
        off = va_off & 0xFFF
        take = 8 if off <= 0xFF8 else (0x1000 - off)
        va64 = 0xFFFF800000000000 + va_off
        rg = range_ok(va64, take, va64 - off, 0x1000, 4096, 0)
        if force_range_fail or not rg['ok'] or take <= 0 or take > 8:
            return None, 0
        state.selffetch_len = take
        return list(mem[:take]), take

    def acquire():
        n = da_n
        if da_enabled and n > 0:
            if n <= 15:
                take = min(n, 8)
                state.da_len_used = take
                if da_bytes is None:
                    return None, 0
                return list(da_bytes[:take]), take
            # n > 15: corrupted count -> no DA bytes, NO self-fetch
            state.da_len_used = 0
            return None, 0
        if cur_cr3 != 0:
            return run_walk()
        return None, 0

    b, ln = acquire()
    d = decode_cr_write_gpr(b, ln, exit_code, exit_info1, da_supported)
    if not d['ok']:
        state.fatal += 1
        state.abort = 0x20603
        return {'ok': False, 'd': d, 'newCr': None}
    state.gpr_reads += 1
    g = d['gpr']
    if g == 4:
        newCr = state.ssa_rsp
    elif g == 0:
        newCr = state.ssa_rax
    else:
        newCr = state.guest_regs[15-g]
    ci_ok, ci_idx = cr_index_from_exit_code(exit_code)
    if ci_ok and ci_idx == 3:
        state.cr3 = newCr; state.writes.append('cr3')
        state.padding1 = newCr; state.writes.append('padding1')
        if fake_alt_active and state.ncr3 == fake_alt_pa:
            state.fake_alt_calls += 1
            state.ncr3 = main_pa; state.writes.append('ncr3')
            state.tlb = 1; state.writes.append('tlb')
    elif ci_ok and ci_idx == 4:
        state.cr4 = newCr; state.writes.append('cr4')
    else:
        return {'ok': False, 'd': d, 'newCr': newCr, 'unexpected_cr': True}
    state.tlb = 1; state.writes.append('tlb')
    state.rip = state.nrip; state.writes.append('rip')
    return {'ok': True, 'd': d, 'newCr': newCr, 'ci': ci_idx}

# ---------------- tests ----------------
NAP = 0xA000000000000000
def expected_sentinel(st, gpr):
    if gpr == 4: return st.ssa_rsp
    if gpr == 0: return st.ssa_rax
    return st.guest_regs[15-gpr]

def main():
    passed = failed = 0
    fails = []
    def check(name, cond, detail=''):
        nonlocal passed, failed
        if cond:
            passed += 1
        else:
            failed += 1; fails.append(name + ' :: ' + str(detail)); print('[FAIL]', name, detail)
    def T(group): print('[TEST]', group)

    # T1: all 16 GPRs x CR3/CR4, both byte decode and adapter sentinel selection
    T('T1 all 16 GPR x CR3/CR4')
    for cr in (3, 4):
        for gpr in range(16):
            code = 0x10 + cr
            modrm = 0xC0 | (cr << 3) | (gpr & 7)
            b = [0x41, 0x0F, 0x22, modrm] if gpr >= 8 else [0x0F, 0x22, modrm]
            d = decode_cr_write_gpr(b, len(b), code, 0, 1)
            check(f'T1 core cr{cr} gpr{gpr}', d['ok'] and d['via_bytes'] and d['gpr']==gpr and d['status']==OK_BYTES, d)
            st = AdapterState()
            r = run_adapter(st, code, 0, da_n=len(b), da_bytes=b, da_supported=1)
            check(f'T1 adapter cr{cr} gpr{gpr}', r['ok'] and r['newCr']==expected_sentinel(st,gpr), (r, hex(expected_sentinel(st,gpr))))
    # T2: REX.B / REX.W / mismatch boundaries
    T('T2 REX/encoding boundaries')
    cases = [
      ([0x41,0x0F,0x22,0xD8], 0x13, 1, 1, 8, OK_BYTES),
      ([0x41,0x0F,0x22,0xDC], 0x13, 1, 1, 12, OK_BYTES),
      ([0x41,0x0F,0x22,0xE4], 0x14, 1, 1, 12, OK_BYTES),
      ([0x49,0x0F,0x22,0xD8], 0x13, 1, 1, 8, OK_BYTES),
      ([0x0F,0x22,0xDC], 0x13, 1, 1, 4, OK_BYTES),
      ([0x0F,0x22,0xE4], 0x14, 1, 1, 4, OK_BYTES),
      ([0x44,0x0F,0x22,0xD8], 0x13, (1<<63)|12, 1, 0, None),  # REX.R=1 bytes fail; hw legal gives gpr12 OK_HW
      ([0x41,0x0F,0x22,0xF8], 0x13, 0, 0, 0, None), # reg=7 mismatch CR3, hw invalid -> fail
    ]
    for b, code, e1, okexp, gpexp, status in cases:
        d = decode_cr_write_gpr(b, len(b), code, e1, 1)
        if status is None:
            if okexp:
                check(f'T2 mismatch fallback {b}', d['ok'] and d['status']==OK_HW and not d['via_bytes'] and d['gpr']==(e1 & 0xF), d)
            else:
                check(f'T2 mismatch fail {b}', not d['ok'] and d['status']==BAD_HW, d)
        else:
            check(f'T2 {b}', d['ok'] and d['via_bytes'] and d['gpr']==gpexp and d['status']==OK_BYTES, d)
    # T3 RSP source and placeholder isolation
    T('T3 RSP source vs placeholder')
    for code, gpr, cr in ((0x13,4,3),(0x14,4,4)):
        body = [0x0F,0x22, 0xC0 | (cr<<3) | 4]
        st = AdapterState()
        r = run_adapter(st, code, 0, da_n=3, da_bytes=body, da_supported=1)
        check(f'T3 RSP cr{cr}', r['ok'] and r['d']['gpr']==4 and r['d']['via_bytes'] and r['newCr']==st.ssa_rsp and r['newCr']!=RSP_PLACEHOLDER, r)
    d = decode_cr_write_gpr([0x41,0x0F,0x22,0xE4], 4, 0x14, 0, 1)
    check('T3 REX.B rm4 is R12 not RSP', d['ok'] and d['gpr']==12, d)
    # mutation: if RSP special removed adapter would return placeholder
    st = AdapterState()
    plain = st.guest_regs[15-4]
    check('T3 RSP slot is placeholder sentinel', plain == RSP_PLACEHOLDER and st.ssa_rsp != plain)
    # T4 RAX from SSA not host garbage
    T('T4 RAX source')
    d = decode_cr_write_gpr([0x0F,0x22,0xD8], 3, 0x13, 0, 1)
    check('T4 RAX byte decode', d['ok'] and d['gpr']==0, d)
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=3, da_bytes=[0x0F,0x22,0xD8], da_supported=1)
    check('T4 RAX adapter uses SSA', r['ok'] and r['newCr']==st.ssa_rax and r['newCr']!=st.guest_regs[15], r)
    # T5 cr index
    T('T5 cr_index_from_exit_code')
    for n in range(0,16):
        ok, idx = cr_index_from_exit_code(0x10+n)
        check(f'T5 write index {n}', ok and idx==n)
    for code in list(range(0,16)) + [0x20,0x90,0x10013,0x1F0]:
        ok, idx = cr_index_from_exit_code(code)
        check(f'T5 non-write {hex(code)}', not ok, (ok,idx))
    # T6 DecodeAssist priority/count
    T('T6 DecodeAssist count/priority')
    # valid DA beats poison self-fetch
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=3, da_bytes=[0x0F,0x22,0xD8], da_supported=1, gpa_ok=False)
    check('T6 DA valid wins over failed selffetch', r['ok'] and r['d']['via_bytes'] and r['d']['gpr']==0 and st.selffetch_calls==0, (r, st.selffetch_calls))
    # n=0 self-fetch 41 0F 22 D8 -> R8
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=1, va_mem=[0x41,0x0F,0x22,0xD8], va_off=0)
    check('T6 n=0 selffetch R8', r['ok'] and r['d']['gpr']==8 and st.selffetch_calls==1, r)
    # n=1..7 exact n used
    for n in (1,2,3,4,5,6,7):
        st = AdapterState()
        r = run_adapter(st, 0x13, 0, da_n=n, da_bytes=[0x41,0x0F,0x22,0xD8,0,0,0], da_supported=1)
        exp_ok = (n >= 4)
        check(f'T6 n={n} copied exactly', st.da_len_used==n and (bool(r['ok'])==exp_ok), (r, st.da_len_used))
    for n in (8,9,15):
        st = AdapterState()
        r = run_adapter(st, 0x13, 0, da_n=n, da_bytes=[0x41,0x0F,0x22,0xD8]+[0]*20, da_supported=1)
        check(f'T6 n={n} capped to 8', st.da_len_used==8 and r['ok'] and r['d']['gpr']==8, (r, st.da_len_used))
    for n in (16, 255):
        st = AdapterState()
        r = run_adapter(st, 0x13, (1<<63)|6, da_n=n, da_bytes=[0x41,0x0F,0x22,0xD8]+[0]*20, da_supported=1, va_mem=[0x0F,0x22,0xD8])
        check(f'T6 n={n} corrupt: no DA/no selffetch', st.selffetch_calls==0 and r['ok'] and r['d']['status']==OK_HW and r['d']['gpr']==6, (r, st.selffetch_calls, st.da_len_used))
    # DA invalid bytes -> no selffetch; legal HW used; if HW invalid -> fail
    st = AdapterState()
    r = run_adapter(st, 0x13, (1<<63)|7, da_n=3, da_bytes=[0x0F,0x20,0xD8], da_supported=1, va_mem=[0x0F,0x22,0xD8])
    check('T6 DA invalid uses HW not selffetch', r['ok'] and r['d']['status']==OK_HW and r['d']['gpr']==7 and st.selffetch_calls==0, r)
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=3, da_bytes=[0x0F,0x20,0xD8], da_supported=1, va_mem=[0x0F,0x22,0xD8])
    check('T6 DA invalid no HW fails, no selffetch', (not r['ok']) and st.selffetch_calls==0 and st.fatal==1, r)
    # DA supported=0
    d = decode_cr_write_gpr([0x41,0x0F,0x22,0xD8], 4, 0x13, (1<<63)|5, 0)
    check('T6 DA unsupported but bytes ok', d['ok'] and d['via_bytes'] and d['gpr']==8, d)
    d = decode_cr_write_gpr([0x0F,0x20,0xD8], 3, 0x13, (1<<63)|5, 0)
    check('T6 DA unsupported + bad bytes fails', not d['ok'], d)
    # T7 truncation/length/NULL
    T('T7 truncation/NULL/length')
    for b,n in [(None,0),(None,8),([0x0F],1),([0x0F,0x22],2),([0x41,0x0F,0x22],3)]:
        d = decode_cr_write_gpr(b, n, 0x13, 0, 1)
        check(f'T7 {b}/{n} no bytes ok', not d['ok'], d)
        d2 = decode_cr_write_gpr(b, n, 0x13, (1<<63)|6, 1)
        check(f'T7 {b}/{n} hw fallback', d2['ok'] and d2['status']==OK_HW and d2['gpr']==6, d2)
    d = decode_cr_write_gpr([0x0F,0x22,0xD8]+[0]*6, 9, 0x13, 0, 1)
    check('T7 n=9 rejected as bytes', not d['ok'], d)
    d = decode_cr_write_gpr([0x0F,0x22,0xD8], 3, 0x13, 0, 1)
    check('T7 3-byte Form A ok', d['ok'] and d['gpr']==0 and d['status']==OK_BYTES, d)
    d = decode_cr_write_gpr([0x41,0x0F,0x22,0xD8], 4, 0x13, 0, 1)
    check('T7 4-byte Form B ok', d['ok'] and d['gpr']==8 and d['status']==OK_BYTES, d)
    # T8 HW fallback all 16
    T('T8 canonical hardware fallback 0..15')
    for g in range(16):
        d = decode_cr_write_gpr(None, 0, 0x13, (1<<63)|g, 1)
        check(f'T8 HW gpr{g}', d['ok'] and not d['via_bytes'] and d['gpr']==g and d['status']==OK_HW, d)
    d = decode_cr_write_gpr(None, 0, 0x14, (1<<63)|12, 1)
    check('T8 HW CR4 R12', d['ok'] and d['gpr']==12 and d['status']==OK_HW, d)
    d = decode_cr_write_gpr(None, 0, 0x13, (1<<63)|(2<<8), 1)
    check('T8 old bits[9:8] encoding rejected', not d['ok'] and d['status']==BAD_HW, d)
    # T9 invalid HW
    T('T9 invalid hardware/old bits')
    for e1 in [0, (3<<6), (1<<63)|(2<<8), (1<<63)|(9<<8), (1<<63)|16, (1<<63)|(1<<5), (1<<62)|6]:
        d = decode_cr_write_gpr(None, 0, 0x13, e1, 1)
        check(f'T9 invalid e1 {e1:#x}', not d['ok'] and d['status']==BAD_HW, d)
    d = decode_cr_write_gpr(None, 0, 0x13, (1<<63)|6, 0)
    check('T9 DA unsupported rejects legal hw', not d['ok'] and d['status']==BAD_HW, d)
    # non-write exits with bytes/hw
    for code in (0x03, 0x0F, 0x20, 0x90, 0x10013):
        d = decode_cr_write_gpr([0x41,0x0F,0x22,0xD8], 4, code, (1<<63)|8, 1)
        check(f'T9 non-write {hex(code)} rejected', not d['ok'], d)
    ok15, idx15 = cr_index_from_exit_code(0x1F)
    d = decode_cr_write_gpr(None, 0, 0x1F, (1<<63)|15, 1)
    check('T9 0x1F write CR15 index+hardware', ok15 and idx15==15 and d['ok'] and d['gpr']==15 and d['status']==OK_HW, (ok15, idx15, d))
    # T10 bytes priority over hardware
    T('T10 bytes priority over hardware')
    d = decode_cr_write_gpr([0x41,0x0F,0x22,0xD8], 4, 0x13, (1<<63)|12, 1)
    check('T10 bytes R8 beat hw R12', d['ok'] and d['via_bytes'] and d['gpr']==8 and d['status']==OK_BYTES, d)
    # T11 failure no-write / success ordering
    T('T11 failure no-write + order')
    st = AdapterState()
    before = (st.cr3, st.cr4, st.padding1, st.ncr3, st.tlb, st.rip, st.nrip, st.eventinj, st.cr2)
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=0, cur_cr3=0)
    after = (st.cr3, st.cr4, st.padding1, st.ncr3, st.tlb, st.rip, st.nrip, st.eventinj, st.cr2)
    check('T11 failure leaves state untouched', (not r['ok']) and before==after and st.writes==[] and st.fake_alt_calls==0 and st.gpr_reads==0 and st.fatal==1 and st.abort==0x20603, (r, before, after, st.writes, st.fatal, st.abort))
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=3, da_bytes=[0x0F,0x22,0xD8], da_supported=1)
    check('T11 CR3 success order', r['ok'] and st.writes==['cr3','padding1','tlb','rip'] and st.cr3==st.ssa_rax and st.padding1==st.ssa_rax and st.tlb==1 and st.rip==st.nrip and st.eventinj==0x7777 and st.cr2==0x8888, (r, st.writes))
    st = AdapterState()
    r = run_adapter(st, 0x14, 0, da_n=3, da_bytes=[0x0F,0x22,0xE3], da_supported=1)
    check('T11 CR4 success order', r['ok'] and st.writes==['cr4','tlb','rip'] and st.cr4==st.guest_regs[15-3] and st.cr3==0x1111 and st.padding1==0x3333 and st.tlb==1 and st.rip==st.nrip, (r, st.writes))
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=3, da_bytes=[0x0F,0x22,0xD8], da_supported=1, fake_alt_active=True, fake_alt_pa=st.ncr3, main_pa=0x9999)
    check('T11 fake-alt branch order', r['ok'] and st.writes==['cr3','padding1','ncr3','tlb','tlb','rip'] and st.fake_alt_calls==1 and st.ncr3==0x9999, (st.writes, st.fake_alt_calls, hex(st.ncr3)))
    # T12 range_ok
    T('T12 range_ok boundaries')
    P = 4096
    check('T12 len0', range_ok(0x1000,0,0x1000,0x1000,P,0)['reason']==1)
    check('T12 len9', range_ok(0x1000,9,0x1000,0x1000,P,0)['reason']==1)
    check('T12 empty window', range_ok(0x1000,4,0x1000,0,P,0)['reason']==2)
    check('T12 page_size0', range_ok(0x1000,4,0x1000,0x1000,0,0)['reason']==3)
    check('T12 page_size non-pow2', range_ok(0x1000,4,0x1000,0x1000,3000,0)['reason']==3)
    check('T12 addr wrap', range_ok(U64,4,0,0x1000,P,0)['reason']==4)
    check('T12 win wrap', range_ok(0x1000,4,U64-0x10,0x100,P,0)['reason']==5)
    check('T12 before window', range_ok(0xFFF,4,0x1000,0x1000,P,0)['reason']==6)
    check('T12 after window', range_ok(0x2000,4,0x1000,0xFFF,P,0)['reason']==6)
    check('T12 end before boundary', range_ok(0x1FFC,4,0x1000,0x1000,P,0)['ok'])
    check('T12 end at boundary', range_ok(0x1FFD,4,0x1000,0x1000,P,0)['reason']==6)
    check('T12 page boundary off FFC len4 ok', range_ok(0x1FFC,4,0x1000,0x1000,P,0)['ok'])
    check('T12 page boundary off FFD len4 reject', range_ok(0x1FFD,4,0x1000,0x2000,P,0)['reason']==7)
    check('T12 cross allowed', range_ok(0x1FFD,4,0x1000,0x2000,P,1)['ok'])
    check('T12 >64bit rejected', range_ok(1<<64,4,0,0x1000,P,0)['reason']==8)
    # T13 page-tail self-fetch
    T('T13 page-tail self-fetch')
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=1, va_mem=[0x0F,0x22,0xD8], va_off=0xFFD)
    check('T13 3-byte form at FFD read take=3', r['ok'] and r['d']['via_bytes'] and r['d']['gpr']==0 and st.selffetch_len==3, (r, st.selffetch_len))
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=1, va_mem=[0x41,0x0F,0x22,0xD8], va_off=0xFFD)
    check('T13 4-byte form at FFD truncated -> HW/fail', (not r['ok']) and st.selffetch_len==3 and st.fatal==1, (r, st.selffetch_len))
    st = AdapterState()
    r = run_adapter(st, 0x13, (1<<63)|8, da_n=0, da_supported=1, va_mem=[0x41,0x0F,0x22,0xD8], va_off=0xFFD)
    check('T13 truncated form falls back canonical HW', r['ok'] and r['d']['status']==OK_HW and r['d']['gpr']==8 and st.selffetch_len==3, r)
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=1, va_mem=[0x0F,0x22,0xD8], va_off=0xFF8)
    check('T13 off FF8 reads full 8', r['ok'] and st.selffetch_len==8, (r, st.selffetch_len))
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=1, force_range_fail=True)
    check('T13 range_ok fail -> no bytes/no write', (not r['ok']) and st.fatal==1 and st.writes==[], r)
    # T14 status diagnostics and gpr not read on failure
    T('T14 statuses / failure does not read GPR')
    d = decode_cr_write_gpr([0x0F,0x22,0xD8], 3, 0x13, 0, 1)
    check('T14 status OK_BYTES tuple', (d['ok'],d['via_bytes'],d['status'])==(True,True,OK_BYTES))
    d = decode_cr_write_gpr(None, 0, 0x13, (1<<63)|6, 1)
    check('T14 status OK_HW tuple', (d['ok'],d['via_bytes'],d['status'])==(True,False,OK_HW))
    d = decode_cr_write_gpr([0x0F,0x20,0xD8], 3, 0x13, 0, 1)
    check('T14 status BAD_HW tuple', (d['ok'],d['via_bytes'],d['status'])==(False,False,BAD_HW))
    st = AdapterState()
    r = run_adapter(st, 0x13, 0, da_n=0, da_supported=0, cur_cr3=0)
    check('T14 failure never reads GPR', st.gpr_reads==0 and r['newCr'] is None, (st.gpr_reads, r))
    # mutation self-checks: prove RSP special and d.ok guard matter
    st = AdapterState(); plain_rsp = st.guest_regs[15-4]
    check('T14 mutation: removing RSP special would yield placeholder', plain_rsp==RSP_PLACEHOLDER and st.ssa_rsp!=plain_rsp)
    # host-garbage RAX would be wrong if special removed
    st = AdapterState()
    check('T14 mutation: RAX from slot would be host garbage', st.guest_regs[15]!=st.ssa_rax)

    print(f'ARCH02B_CR_DECODE_V2 pass={passed} fail={failed}')
    if fails:
        for f in fails[:20]: print('  FAIL:', f)
        return 1
    return 0

if __name__ == '__main__':
    sys.exit(main())
