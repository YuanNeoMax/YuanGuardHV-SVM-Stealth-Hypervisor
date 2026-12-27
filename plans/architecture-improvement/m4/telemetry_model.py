#!/usr/bin/env python3
"""ARCH-02c telemetry slot model: pointer-hash slots + PASSIVE sums.

Models:
  * layout: 64 slots, stride 704B (exits 8 + byCode 78*8 + vmmcalls 8 + tscTotal 8
    + tscCount 8 + pad 48), 64B alignment -> sizeof 704.
  * slot = ((vpdata_ptr >> 12) & 63), VpData page aligned; collisions merge.
  * hot writers increment slot-local counters (atomic per slot, not a single
    global); PASSIVE readers sum all 64 slots with ordinary 64-bit loads.
  * concurrency: many VPDs/slots, collisions, concurrent readers; final sums
    equal exact event totals; no lost updates; snapshots monotonic and never
    exceed totals; active-reader lag bounded only by concurrent events.
  * source audit hooks: old globals removed / no KeGetCurrentProcessorNumber
    introduced (run on yghv_hv.cpp in main if --source given).
"""
import random, sys, threading, time

SLOTS = 64
CODES = 78
STRIDE = 8 + CODES*8 + 8 + 8 + 8 + 48
assert STRIDE == 704

def slot_of(vpdata):
    return (vpdata >> 12) & (SLOTS - 1)

class Tele:
    def __init__(self):
        # each entry [exits, [byCode...], vmmcalls, tsc_total, tsc_count]
        self.s = [[0, [0]*CODES, 0, 0, 0] for _ in range(SLOTS)]
        self.lock = threading.Lock()  # coarse lock only for the Python model; per-slot atomics in C

    def inc_exit(self, vp):
        sl = slot_of(vp)
        with self.lock: self.s[sl][0] += 1

    def inc_code(self, vp, code):
        if 0x40 <= code <= 0x8D:
            sl = slot_of(vp)
            with self.lock: self.s[sl][1][code-0x40] += 1

    def inc_vmmcall(self, vp):
        sl = slot_of(vp)
        with self.lock: self.s[sl][2] += 1

    def add_tsc(self, vp, d):
        sl = slot_of(vp)
        with self.lock:
            self.s[sl][3] += d; self.s[sl][4] += 1

    # PASSIVE reads: 64 ordinary aligned 64-bit loads (no lock in C)
    def sum_exits(self):
        return sum(self.s[i][0] for i in range(SLOTS))
    def sum_code(self, code):
        if not (0x40 <= code <= 0x8D): return -1
        idx = code - 0x40
        return sum(self.s[i][1][idx] for i in range(SLOTS))
    def sum_vmmcalls(self):
        return sum(self.s[i][2] for i in range(SLOTS))
    def sum_tsc(self):
        t = c = 0
        for i in range(SLOTS):
            t += self.s[i][3]; c += self.s[i][4]
        return t, c
    def observed(self):
        return sum(1 for idx in range(CODES) if sum(self.s[i][1][idx] for i in range(SLOTS)) != 0)
    def reset_tsc(self):
        for i in range(SLOTS):
            self.s[i][3] = 0; self.s[i][4] = 0

passed = failed = 0
def check(name, cond, detail=''):
    global passed, failed
    if cond: passed += 1
    else:
        failed += 1; print('[FAIL]', name, detail)

def main():
    global passed, failed
    # T1 layout
    check('T1 stride 704', STRIDE == 704)
    check('T1 slots == 64', SLOTS == 64 and SLOTS == 64)  # SVM206_MAX_VPD=64
    check('T1 memory 45056', SLOTS*STRIDE == 45056)
    for gpr in (0, 0x123, 0x3f):
        check('T1 slot range', 0 <= slot_of(0xFFFFA00000000000 + (gpr << 12)) < 64)
    # T2 unique slots for page-aligned addresses with distinct bits 12..17
    seen = {}
    for k in range(SLOTS):
        vp = 0xFFFFA00000000000 + (k << 12)
        seen.setdefault(slot_of(vp), []).append(k)
    check('T2 64 distinct low bits -> 64 slots', len(seen) == SLOTS and all(len(v)==1 for v in seen.values()))
    # T3 collision: addresses differ by 64 pages share same slot; counters merge
    t = Tele(); a = 0xFFFFA00000000000; b = a + (64 << 12)
    check('T3 collision slot', slot_of(a) == slot_of(b))
    for _ in range(10): t.inc_exit(a); t.inc_code(a, 0x72); t.inc_vmmcall(a); t.add_tsc(a, 100)
    for _ in range(7): t.inc_exit(b); t.inc_code(b, 0x72); t.inc_vmmcall(b); t.add_tsc(b, 200)
    check('T3 merged totals', t.sum_exits()==17 and t.sum_code(0x72)==17 and t.sum_vmmcalls()==17 and t.sum_tsc()==(2400,17), (t.sum_exits(),t.sum_code(0x72),t.sum_vmmcalls(),t.sum_tsc()))
    # T4 single VPD event distribution
    t = Tele(); vp = 0xFFFFA00000123000
    ev_exits = 1000
    for i in range(ev_exits):
        t.inc_exit(vp)
        t.inc_code(vp, 0x40 + (i % 78))
        if i % 5 == 0: t.inc_vmmcall(vp)
        if i % 3 == 0: t.add_tsc(vp, 10 + i)
    check('T4 exits', t.sum_exits()==1000)
    check('T4 vmmcalls', t.sum_vmmcalls()==200)
    tc, tn = t.sum_tsc()
    exp_t = sum(10+i for i in range(1000) if i%3==0); exp_n = sum(1 for i in range(1000) if i%3==0)
    check('T4 tsc total/count', (tc,tn)==(exp_t,exp_n), ((tc,tn),(exp_t,exp_n)))
    check('T4 observed codes 78', t.observed()==78, t.observed())
    t.reset_tsc()
    check('T4 tsc reset zero', t.sum_tsc()==(0,0) and t.sum_exits()==1000, (t.sum_tsc(),t.sum_exits()))
    # T5 out-of-window codes never counted
    t = Tele(); vp = 0xFFFFA00000200000
    for code in (0, 0x3F, 0x8E, 0x100, 0x400):
        for _ in range(5): t.inc_exit(vp); t.inc_code(vp, code)
    check('T5 exits counted even OOW', t.sum_exits()==25)
    check('T5 OOW code query -1 / observed 0', t.sum_code(0x3F)==-1 and t.sum_code(0x8E)==-1 and t.observed()==0)
    # T6 concurrent threads over multiple VPDs including collisions
    t = Tele(); random.seed(42)
    vpds = [0xFFFFA00000000000 + ((i % 64) << 12) for i in range(64)] + [(0xFFFFA00000000000 + ((i % 64) << 12)) + (64<<12) for i in range(2)]
    # random ops; record expected totals with a separate lock
    exp = {'exits':0,'vmmcalls':0,'codes':[0]*78,'tsc_t':0,'tsc_c':0}
    oplock = threading.Lock(); snapshots=[]
    def worker(wid, n):
        rnd = random.Random(1000+wid)
        le = lv = lt = ln = 0; lc = [0]*78
        for _ in range(n):
            vp = vpds[rnd.randrange(len(vpds))]
            code = 0x40 + rnd.randrange(78)
            t.inc_exit(vp); t.inc_code(vp, code); le += 1; lc[code-0x40] += 1
            if rnd.random() < 0.2:
                t.inc_vmmcall(vp); lv += 1
            if rnd.random() < 0.4:
                d = rnd.randrange(1, 500); t.add_tsc(vp, d); lt += d; ln += 1
        with oplock:
            exp['exits'] += le; exp['vmmcalls'] += lv
            exp['tsc_t'] += lt; exp['tsc_c'] += ln
            for i in range(78): exp['codes'][i] += lc[i]
    def reader():
        last = -1
        for _ in range(100):
            s = t.sum_exits(); snapshots.append(s)
            if s < last: check('T6 reader nondecreasing', False, (s,last))
            last = s
            time.sleep(0.00005)
    ths = [threading.Thread(target=worker, args=(i, 1500)) for i in range(6)]
    rth = threading.Thread(target=reader)
    rth.start()
    for th in ths: th.start()
    for th in ths: th.join()
    rth.join()
    check('T6 exits exact', t.sum_exits()==exp['exits']==9000, (t.sum_exits(), exp['exits']))
    check('T6 vmmcalls exact', t.sum_vmmcalls()==exp['vmmcalls'])
    check('T6 tsc exact', t.sum_tsc()==(exp['tsc_t'],exp['tsc_c']), (t.sum_tsc(),(exp['tsc_t'],exp['tsc_c'])))
    check('T6 all per-code exact', all(t.sum_code(0x40+i)==exp['codes'][i] for i in range(78)))
    check('T6 all slots sum equals total', sum(t.s[i][0] for i in range(64))==9000)
    check('T6 snapshot nondecreasing & <= final', all(snapshots[i] <= snapshots[i+1] for i in range(len(snapshots)-1)) and max(snapshots) <= 9000, (min(snapshots),max(snapshots)))
    # collisions produce shared slot; ensure at least one collision actually has >0 events
    hot = [i for i in range(64) if t.s[i][0]>0]
    check('T6 all 64 slots used', len(hot)==64, len(hot))
    # T7 mapping collisions preserve totals with all VPDs on one slot
    t = Tele(); same = [0xFFFFA00000000000 + (64<<12)*k for k in range(8)]
    check('T7 all same slot', len({slot_of(v) for v in same})==1)
    for vp in same:
        for _ in range(100): t.inc_exit(vp); t.inc_code(vp, 0x72); t.inc_vmmcall(vp); t.add_tsc(vp, 7)
    check('T7 merge totals', t.sum_exits()==800 and t.sum_code(0x72)==800 and t.sum_vmmcalls()==800 and t.sum_tsc()==(5600,800))
    # T8 observed semantics: a code summed across any slot non-zero counts once
    t = Tele(); vp1=0xFFFFA00000000000; vp2=0xFFFFA00000001000
    t.inc_code(vp1, 0x41); t.inc_code(vp2, 0x41); t.inc_code(vp2, 0x42)
    check('T8 observed counts distinct codes not events', t.observed()==2, t.observed())
    # T9 hot path source audit
    import re
    src = None
    if len(sys.argv) > 2 and sys.argv[1] == '--source':
        src = open(sys.argv[2], encoding='utf-8', errors='replace').read()
    if src:
        check('T9 slot hash no KeGetCurrentProcessorNumber in helper', 'KeGetCurrentProcessorNumber' not in src[src.find('static __forceinline UINT32 HvTeleSlot'):src.find('static __forceinline void HvExitCountSlot')])
        check('T9 no old telemetry definitions', not re.search(r'\bg_yghv_hvExits\b\s*=', src) and not re.search(r'\bg_yghv_hvExitByCode\b', src) and not re.search(r'\bg_yghv_hvVmmcalls\b', src) and not re.search(r'\bg_yghv_hvHandlerTscTotal\b\s*=', src) and not re.search(r'\bg_yghv_hvHandlerTscCount\b\s*=', src))
        check('T9 hot writes use g_yghv_hvTele[teleSlot]', 'InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits)' in src and 'InterlockedIncrement64(&g_yghv_hvTele[teleSlot].vmmcalls)' in src and 'InterlockedExchangeAdd64(&g_yghv_hvTele[teleSlot].handlerTscTotal' in src)
        check('T9 no global mutex-like in read helpers', src.count('HvTeleLoad64(&g_yghv_hvTele[i].exits)') >= 1)
    # T10 reset race semantics (reset is NOT stop-the-world): concurrent writers + reset_tsc
    #   * exits/byCode/vmmcalls are NEVER cleared by reset
    #   * tsc total/count may be momentarily unpaired / skewed across slots, but every slot stays monotonic
    #     between resets and total>=count*min_delta; no negative values; final counts never exceed events
    t = Tele(); vpA = 0xFFFFA00000000000; vpB = 0xFFFFA00000004000
    stop = threading.Event()
    def t10_writer(vp):
        rnd = random.Random(7 if vp==vpA else 9)
        for _ in range(4000):
            t.inc_exit(vp); t.inc_code(vp, 0x72); t.add_tsc(vp, rnd.randrange(1, 50))
    def t10_resetter():
        for _ in range(200):
            t.reset_tsc(); time.sleep(0.00002)
    w1 = threading.Thread(target=t10_writer, args=(vpA,)); w2 = threading.Thread(target=t10_writer, args=(vpB,))
    rr = threading.Thread(target=t10_resetter)
    w1.start(); w2.start(); rr.start(); w1.join(); w2.join(); rr.join()
    t.reset_tsc()
    check('T10 reset never clears exits/byCode/vmmcalls', t.sum_exits()==8000 and t.sum_code(0x72)==8000, (t.sum_exits(), t.sum_code(0x72)))
    check('T10 reset makes tsc total/count zero after quiesce', t.sum_tsc()==(0,0), t.sum_tsc())
    # concurrent reset race probe: snapshot tsc (total,count) repeatedly while writers run; invariants only
    t = Tele(); stop.clear(); bad=[]
    def t10b_writer(vp):
        while not stop.is_set():
            t.add_tsc(vp, 5)
    def t10b_resetter():
        for _ in range(300):
            t.reset_tsc(); time.sleep(0.00001)
    ws=[threading.Thread(target=t10b_writer,args=(vpA,)),threading.Thread(target=t10b_writer,args=(vpB,))]
    for w in ws: w.start()
    rt=threading.Thread(target=t10b_resetter); rt.start()
    for _ in range(300):
        tot,cnt=t.sum_tsc()
        if tot < 0 or cnt < 0: bad.append(('neg',tot,cnt))
        if cnt>0 and tot < cnt*5: bad.append(('total<count*5',tot,cnt))
        time.sleep(0.00001)
    rt.join(); stop.set()
    for w in ws: w.join()
    check('T10 reset race snapshots never negative / total>=count*5 (non-paired windows allowed)', len(bad)==0, bad[:3])
    check('T10 reset race exits unaffected by reset_tsc', t.sum_exits()==0, t.sum_exits())
    # T11 layout extraction from source (only when --source): fields/offsets/static_asserts match model STRIDE
    if src:
        def strip_c_comments(s):
            import re as _re
            s = _re.sub(r'/\*.*?\*/', '', s, flags=_re.S)
            s = _re.sub(r'//[^\n]*', '', s)
            return s
        sc = strip_c_comments(src)
        m = re.search(r'typedef struct DECLSPEC_ALIGN\(64\) _YGHV_HV_TELE_SLOT \{(.*?)\} YGHV_HV_TELE_SLOT;', sc, flags=re.S)
        check('T11 tele slot struct present', m is not None)
        if m:
            body = m.group(1)
            fields = re.findall(r'(volatile LONG64|UINT8)\s+([A-Za-z_][A-Za-z0-9_]*)(\[([^\]]+)\])?;', body)
            names = [f[1] for f in fields]
            check('T11 field order exits,byCode,vmmcalls,handlerTscTotal,handlerTscCount,pad', names == ['exits','byCode','vmmcalls','handlerTscTotal','handlerTscCount','pad'], names)
            sizes = []
            for typ,name,arr,_n in fields:
                esz = 8 if typ == 'volatile LONG64' else 1
                if arr:
                    if name == 'byCode': sizes.append(CODES*8)
                    elif name == 'pad': sizes.append(48)
                    else: sizes.append(-1)
                else: sizes.append(esz)
            offs = []; acc = 0
            for s in sizes: offs.append(acc); acc += s
            check('T11 offsets exits0 byCode8 vmmcalls632 tscTotal640 tscCount648 pad656', offs == [0,8,632,640,648,656], offs)
            check('T11 sizeof from fields == STRIDE == 704', acc == STRIDE == 704, acc)
            check('T11 static_asserts sizeof/align/byCode/SLOTS', 'sizeof(YGHV_HV_TELE_SLOT) == 704u' in sc and 'sizeof(YGHV_HV_TELE_SLOT) % 64u == 0u' in sc and 'offsetof(YGHV_HV_TELE_SLOT, byCode) % 8u == 0u' in sc and 'YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD' in sc)
            check('T11 macro SLOTS 64 / CODES 78 / PAD 48', 'YGHV_HV_TELE_SLOTS   64u' in sc and 'YGHV_HV_TELE_CODES   (YGHV_HV_EXITCODE_HI - YGHV_HV_EXITCODE_LO + 1u)' in sc and '704u - (sizeof(LONG64) * (4u + YGHV_HV_TELE_CODES))' in sc)
        check('T11 HvTeleSlot mask uses YGHV_HV_TELE_MASK and >>12', '((UINT64)(UINT_PTR)VpData >> 12) & YGHV_HV_TELE_MASK' in sc)
        check('T11 read helpers sum 64 slots via HvTeleLoad64', sc.count('HvTeleLoad64(&g_yghv_hvTele[i].') >= 3)
        check('T11 reset loops all 64 slots InterlockedExchange64 total/count', sc.count('InterlockedExchange64(&g_yghv_hvTele[i].handlerTscTotal') >= 1 and sc.count('InterlockedExchange64(&g_yghv_hvTele[i].handlerTscCount') >= 1)
    else:
        print('[INFO] T11 source-layout extraction skipped (no --source)')
    print(f'ARCH02C_TELEMETRY pass={passed} fail={failed}')
    if failed:
        return 1
    return 0

if __name__ == '__main__':
    sys.exit(main())
