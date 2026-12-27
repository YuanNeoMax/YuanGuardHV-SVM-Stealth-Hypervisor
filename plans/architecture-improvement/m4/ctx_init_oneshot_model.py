#!/usr/bin/env python3
"""t70 / ARCH-02a review N1: yghv_ctx_dm_init one-shot gate model.

Two layers:
  1. Executable state-machine model of the gate in mem_island.c:
     IDLE -> ARMED (only by the first InterlockedCompareExchange64 winner)
     ARMED -> PUBLISHED (after the cache was published with valid=1)
     ARMED -> FAILED    (after the fail-closed cleanup)
     A non-first caller only increments g_ctx_init_reentries and returns 1
     iff the terminal state is PUBLISHED and the cache is ready; it never
     writes valid/base/max_phys/nranges/ranges. stats_reset clears counters
     but must not reset the state.
  2. --source/--header: static extraction of the shipped source to prove the
     order of the gate, the reset writes, the publish marker and the final
     state stores match the model (a comment cannot satisfy it).
"""
import argparse, re, sys

IDLE, ARMED, PUBLISHED, FAILED = 0, 1, 2, 3

class Cache:
    def __init__(self):
        self.valid = 0; self.base = 0; self.max_phys = 0; self.nranges = 0
        self.generation = 0
        self.writes_during_reentry = []

class Island:
    def __init__(self):
        self.cache = Cache(); self.state = IDLE
        self.failures = 0; self.fail_stage = 0; self.reentries = 0
        self.writer = None   # when set, reentry calls are recorded as cache writes
    def ready(self):
        return self.cache.valid == 1 and self.cache.base != 0
    def reset_counters(self):
        # stats_reset: counters only; state and cache must survive
        self.failures = 0; self.fail_stage = 0; self.reentries = 0
        self.cache.generation = self.cache.generation
    def _touch(self, field):
        if self.writer is not None:
            self.writer.append(field)
    def _reset_cache(self):
        self._touch('valid'); self.cache.valid = 0
        self._touch('base'); self.cache.base = 0
        self._touch('max_phys'); self.cache.max_phys = 0
        self._touch('nranges'); self.cache.nranges = 0
        self._touch('generation'); self.cache.generation += 1
    def _cas_state(self, new, old):
        if self.state == old:
            self.state = new; return old
        return self.state
    def init(self, probes_ok=True, reentry_hook=None):
        prior = self._cas_state(ARMED, IDLE)
        if prior != IDLE:
            self.reentries += 1
            if reentry_hook: reentry_hook()
            if prior == PUBLISHED and self.ready(): return 1
            return 0
        self._reset_cache()
        self.fail_stage = 0
        if reentry_hook: reentry_hook()   # concurrent call while ARMED
        if not probes_ok:
            self._touch('valid'); self.cache.valid = 0
            self._touch('nranges'); self.cache.nranges = 0
            self._touch('base'); self.cache.base = 0
            self._touch('max_phys'); self.cache.max_phys = 0
            self.fail_stage = 2
            self.state = FAILED
            self.failures += 1
            return 0
        self._touch('base'); self.cache.base = 0xFFFF800000000000
        self._touch('max_phys'); self.cache.max_phys = 0x100000000
        self._touch('nranges'); self.cache.nranges = 1
        self._touch('valid'); self.cache.valid = 1
        self.state = PUBLISHED
        if reentry_hook: reentry_hook()   # concurrent call right after publish
        return 1

P = F = 0
def chk(name, cond):
    global P, F
    if cond: P += 1
    else: F += 1; print(f'[FAIL] {name}')

# --- T1: first call fails closed (t39 stage=2 shape) ---
i = Island()
chk('T1 first call fails -> 0', i.init(probes_ok=False) == 0)
chk('T1 state FAILED', i.state == FAILED)
chk('T1 cache not ready', not i.ready() and i.cache.valid == 0 and i.cache.base == 0)
chk('T1 stage recorded', i.fail_stage == 2 and i.failures == 1)
# --- T2: re-entry after FAILED is refused and does not touch the cache ---
i.writer = []
chk('T2 reentry after FAILED -> 0', i.init(probes_ok=True) == 0)
chk('T2 reentry did not touch cache', i.writer == [])
chk('T2 state still FAILED (no retry)', i.state == FAILED)
chk('T2 failures not incremented by reentry', i.failures == 1)
chk('T2 reentries counted', i.reentries == 1)
# --- T3: stats_reset clears counters but keeps terminal state ---
i.reset_counters()
chk('T3 counters reset', i.reentries == 0 and i.failures == 0 and i.fail_stage == 0)
chk('T3 state survives stats_reset', i.state == FAILED)
i.writer = []
chk('T3 reentry after stats_reset still refused', i.init(probes_ok=True) == 0 and i.writer == [])
chk('T3 reentry recounted after reset', i.reentries == 1 and i.state == FAILED)
# --- T4: first call success, re-entry idempotent success without writes ---
i = Island()
chk('T4 first call success -> 1', i.init(probes_ok=True) == 1)
chk('T4 state PUBLISHED, ready', i.state == PUBLISHED and i.ready())
gen, base = i.cache.generation, i.cache.base
i.writer = []
for k in range(1000):
    if i.init(probes_ok=True) != 1: chk('T4 idempotent return 1', False); break
else: chk('T4 1000 reentries all idempotent 1', True)
chk('T4 reentries wrote nothing', i.writer == [])
chk('T4 generation/base unchanged', i.cache.generation == gen and i.cache.base == base)
chk('T4 reentries counted', i.reentries == 1000 and i.failures == 0)
# --- T5: ready()==0 while PUBLISHED -> reentry returns 0 fail-closed ---
i.cache.valid = 0; i.writer = []
chk('T5 PUBLISHED but not ready -> reentry 0', i.init(probes_ok=True) == 0)
chk('T5 still no writes', i.writer == [])
# --- T6: concurrent call during ARMED (mid-init) returns 0 and writes nothing ---
i = Island(); snap = {}
def hook6():
    if i.state != ARMED: return
    i.writer = []
    snap['rc'] = i.init(probes_ok=True)
    snap['writes'] = list(i.writer)
    i.writer = None
rc = i.init(probes_ok=True, reentry_hook=hook6)
chk('T6 mid-ARMED reentry -> 0', snap['rc'] == 0)
chk('T6 first call still succeeds', rc == 1 and i.state == PUBLISHED and i.ready())
chk('T6 mid-ARMED reentry wrote nothing', i.reentries == 1 and snap['writes'] == [])
# --- T7: mid-init reentry on the failing path ---
i = Island(); snap = {}
def hook7():
    if i.state != ARMED: return
    i.writer = []
    snap['rc'] = i.init(probes_ok=True)
    snap['writes'] = list(i.writer)
    i.writer = None
rc = i.init(probes_ok=False, reentry_hook=hook7)
chk('T7 mid-ARMED reentry -> 0', snap['rc'] == 0)
chk('T7 first call fails', rc == 0 and i.state == FAILED and i.failures == 1)
chk('T7 mid-ARMED reentry wrote nothing', snap['writes'] == [] and i.reentries == 1)
# --- T8: concurrent first callers: exactly one CAS winner ---
import threading, random
i = Island(); lock = threading.Lock(); winners = []
def racer():
    r = i.init(probes_ok=True)
    with lock: winners.append(r)
ts = [threading.Thread(target=racer) for _ in range(64)]
[t.start() for t in ts]; [t.join() for t in ts]
chk('T8 64 racers all observe 1 (winner publishes, losers idempotent)', winners == [1]*64)
chk('T8 exactly one build was armed/published', i.cache.generation == 1 and i.state == PUBLISHED)
chk('T8 63 reentries recorded', i.reentries == 63 and i.failures == 0)
# --- T9: fail-path racers: one failure, losers refused ---
i = Island(); winners = []
def racer2():
    r = i.init(probes_ok=False)
    with lock: winners.append(r)
ts = [threading.Thread(target=racer2) for _ in range(64)]
[t.start() for t in ts]; [t.join() for t in ts]
chk('T9 64 failing racers all observe 0', winners == [0]*64)
chk('T9 exactly one failure counted, 63 reentries', i.failures == 1 and i.reentries == 63 and i.state == FAILED)
chk('T9 generation bumped exactly once', i.cache.generation == 1)
# --- T10: randomized operation sequences: terminal state never leaves terminal ---
rnd = random.Random(70)
for trial in range(200):
    i = Island(); ok = rnd.choice([True, False])
    i.init(probes_ok=ok); term = i.state
    for step in range(rnd.randint(1, 20)):
        if rnd.random() < 0.1: i.reset_counters()
        before = (i.state, i.cache.generation, i.cache.base, i.cache.valid)
        i.init(probes_ok=rnd.choice([True, False]))
        if i.state != term or (i.cache.generation, i.cache.base, i.cache.valid) != before[1:]:
            chk('T10 terminal state/cache invariant', False); break
else: chk('T10 200 randomized sequences keep terminal state and cache', True)

print(f'CTX_INIT_ONESHOT_MODEL base pass={P} fail={F}')

# ===================== source extraction =====================
if '--source' in sys.argv:
    ap = argparse.ArgumentParser(); ap.add_argument('--source', required=True); ap.add_argument('--header', required=True)
    a = ap.parse_args()
    src = open(a.source, encoding='utf-8', errors='replace').read()
    hdr = open(a.header, encoding='utf-8', errors='replace').read()
    def strip(t):
        t = re.sub(r'/\*.*?\*/', ' ', t, flags=re.S); t = re.sub(r'//[^\n]*', ' ', t); return t
    sc = strip(src); hc = strip(hdr)
    SP = SF = 0
    def ck(name, cond):
        global SP, SF
        if cond: SP += 1
        else: SF += 1; print(f'[FAIL] {name}')
    m = re.search(r'\bint\s+yghv_ctx_dm_init\s*\([^)]*\)\s*\{', sc)
    ck('S1 yghv_ctx_dm_init definition found', m is not None)
    start = m.start(); depth = 0; end = -1
    for k in range(m.end()-1, len(sc)):
        if sc[k] == '{': depth += 1
        elif sc[k] == '}':
            depth -= 1
            if depth == 0: end = k; break
    body = sc[m.end():end] if end > 0 else ''
    ck('S2 function body extracted', len(body) > 1000 and end > 0)
    # macros
    for nm, val in (('IDLE',0),('ARMED',1),('PUBLISHED',2),('FAILED',3)):
        ck(f'S3 macro {nm}=={val}', re.search(rf'#define\s+YGHV_CTX_INIT_{nm}\s+{val}\b', sc) is not None)
    ck('S4 state static volatile LONG64', re.search(r'static\s+volatile\s+LONG64\s+g_ctx_dm_init_state\s*;', sc) is not None)
    ck('S5 reentry counter static volatile LONG64', re.search(r'static\s+volatile\s+LONG64\s+g_ctx_init_reentries\s*;', sc) is not None)
    # gate positions inside body
    i_cas = body.find('InterlockedCompareExchange64(&g_ctx_dm_init_state')
    i_arm = body.find('YGHV_CTX_INIT_ARMED, YGHV_CTX_INIT_IDLE')
    i_first_reset = body.find('InterlockedExchange64(&g_ctx_dm.valid, 0)')
    ck('S6 CAS at top of init', 0 <= i_cas < i_first_reset and i_arm > i_cas)
    ck('S7 reset of valid only after gate', i_first_reset > i_cas >= 0)
    # reentry branch must precede first reset and contain increment + no cache write
    i_inc = body.find('InterlockedIncrement64(&g_ctx_init_reentries)')
    i_ready = body.find('yghv_ctx_dm_ready()', i_cas)
    ck('S8 reentry increments counter before reset', i_cas < i_inc < i_first_reset)
    ck('S9 reentry returns 1 only if PUBLISHED && ready()', 0 < i_inc < i_ready < i_first_reset
       and re.search(r'prior\s*==\s*YGHV_CTX_INIT_PUBLISHED\s*&&\s*yghv_ctx_dm_ready\(\)\s*\)\s*return\s+1\s*;', body) is not None)
    seg = body[i_cas:i_first_reset]
    ck('S10 reentry branch writes no cache field', all(x not in seg for x in ['g_ctx_dm.valid =', 'g_ctx_dm.base =', 'g_ctx_dm.nranges =', 'g_ctx_dm.max_phys =', 'InterlockedExchange64(&g_ctx_dm', 'InterlockedExchange64((volatile LONG64 *)&g_ctx_dm']))
    ck('S11 ARMED only as CAS desired value (single occurrence)', sc.count('YGHV_CTX_INIT_ARMED') == 2)  # define + use
    # success path: valid=1 before PUBLISHED, then return 1
    i_v1 = body.find('InterlockedExchange64(&g_ctx_dm.valid, 1)')
    i_pub = body.find('InterlockedExchange64(&g_ctx_dm_init_state, YGHV_CTX_INIT_PUBLISHED)')
    i_ret1 = body.find('return 1;', i_pub)
    ck('S12 PUBLISHED set only after valid=1', 0 < i_v1 < i_pub < i_ret1)
    # fail path: cleanup before FAILED state, failure counter after state, return 0
    i_failed = body.find('failed:')
    fb = body[i_failed:]
    i_f0v = fb.find('InterlockedExchange64(&g_ctx_dm.valid, 0)')
    i_f0b = fb.find('InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.base, 0)')
    i_f0m = fb.find('InterlockedExchange64((volatile LONG64 *)&g_ctx_dm.max_phys, 0)')
    i_fst = fb.find('InterlockedExchange64(&g_ctx_dm_init_state, YGHV_CTX_INIT_FAILED)')
    i_ffi = fb.find('InterlockedIncrement64(&g_ctx_init_failures)')
    i_fr0 = fb.find('return 0;')
    ck('S13 FAILED state after valid/base/max_phys cleanup', 0 <= i_f0v < i_f0b < i_f0m < i_fst)
    ck('S14 failure counter after terminal store, then return 0', i_fst < i_ffi < i_fr0)
    # only one writer of the state other than the CAS: PUBLISHED and FAILED
    st_writes = re.findall(r'InterlockedExchange64\(&g_ctx_dm_init_state,\s*(\w+)\)', sc)
    ck('S15 state stores are exactly PUBLISHED then FAILED', st_writes == ['YGHV_CTX_INIT_PUBLISHED', 'YGHV_CTX_INIT_FAILED'])
    ck('S16 PUBLISHED store only in success path (outside failed:)', 0 < i_v1 < i_pub < i_failed and body.find('YGHV_CTX_INIT_PUBLISHED', i_pub+1) == i_pub or body.count('YGHV_CTX_INIT_PUBLISHED') == 2)
    # comments stripped: declaration + CAS + PUBLISHED store + FAILED store = 4 references in the whole file
    ck('S17 state referenced only by decl/CAS/PUBLISHED/FAILED', len(re.findall(r'g_ctx_dm_init_state', sc)) == 4)
    # stats get/reset
    ck('S18 stats_get publishes init_reentries', re.search(r'out->init_reentries\s*=\s*\(uint64_t\)InterlockedCompareExchange64\(&g_ctx_init_reentries, 0, 0\);', sc) is not None)
    rs = re.search(r'void\s+yghv_island_stats_reset\s*\(void\)\s*\{([^}]*)\}', sc)
    ck('S19 stats_reset found and clears init_reentries', rs is not None and 'InterlockedExchange64(&g_ctx_init_reentries, 0)' in rs.group(1))
    ck('S20 stats_reset never touches state machine', rs is not None and 'g_ctx_dm_init_state' not in rs.group(1) and 'g_ctx_dm' not in rs.group(1))
    # header
    ck('S21 header stats has init_reentries field', re.search(r'uint64_t\s+init_reentries\s*;', hc) is not None)
    ck('S22 header marks ONE-SHOT contract', 'ONE-SHOT' in hdr and 'never writes' in hdr)
    ck('S23 legacy entry delegates to yghv_ctx_dm_init only', re.search(r'int\s+yghv_island_init\s*\([^)]*\)\s*\{\s*return\s+yghv_ctx_dm_init\s*\(\s*probe_va_a,\s*probe_pa_a,\s*probe_va_b,\s*probe_pa_b\s*\)\s*;\s*\}', sc) is not None)
    print(f'CTX_INIT_ONESHOT_MODEL source pass={SP} fail={SF}')
    P += SP; F += SF
    # The S17 count is intentionally checked separately to report the real number
    n_state = len(re.findall(r'g_ctx_dm_init_state', sc))
    print(f'CTX_INIT_ONESHOT_MODEL state_refs={n_state}')

print(f'CTX_INIT_ONESHOT_MODEL TOTAL pass={P} fail={F}')
sys.exit(1 if F else 0)
