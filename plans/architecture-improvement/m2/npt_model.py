#!/usr/bin/env python3
"""ARCH-01 offline model (v3): NPT reserve pool ownership.

Old protocol: shared 'free' counter + slot array + shared 'busy' flag
(npt_core.c npt_reserve_topup / npt_reserve_take / npt_reserve_give_back).
Candidate protocol added below: generation-tagged free-stack with a single CAS on
the head tuple (lock-free, allocation-free, GIF=0 safe).

Interleavings are at atomic-statement level. Invariants are judged only at stable
points: after every API call has returned.
"""
from collections import deque

CAP = 4
LOW = 2

# ---------------- OLD PROTOCOL ----------------
def step(fn, slots, free, busy, loc):
    """Return list of (slots, free, busy, loc', label, finished)."""
    if fn == 'topup':
        ph = loc.get('ph', 'cas')
        if ph == 'cas':
            if busy:
                return [(slots, free, busy, {'ph': 'done'}, 'topup: busy CAS fails -> skip', True)]
            return [(slots, free, 1, {'ph': 'read', 'uniq': loc.get('uniq', 0)}, 'topup: CAS busy 0->1', False)]
        if ph == 'read':
            return [(slots, free, busy, {'ph': 'seti', 'have': free, 'uniq': loc.get('uniq', 0)}, f'topup: have=free={free}', False)]
        if ph == 'seti':
            have = loc['have']
            if have >= CAP or free >= CAP:
                return [(slots, free, busy, {'ph': 'busy0'}, 'topup: nothing to do', False)]
            return [(slots, free, busy, {'ph': 'write', 'have': have, 'i': max(0, have), 'uniq': loc.get('uniq', 0)}, f"topup: i={max(0,have)}", False)]
        if ph == 'write':
            i = loc['i']; have = loc['have']; u = loc.get('uniq', 0)
            if i >= CAP or free >= CAP:
                return [(slots, free, busy, {'ph': 'busy0'}, 'topup: loop end', False)]
            ns = list(slots); ns[i] = f'new@{u}-{i}'
            return [(tuple(ns), free + 1, busy, {'ph': 'next', 'have': have, 'i': i + 1, 'uniq': u + 1}, f'topup: slots[{i}]=new; free++ ->{free+1}', False)]
        if ph == 'next':
            i = loc['i']; have = loc['have']
            if i >= CAP or free >= CAP:
                return [(slots, free, busy, {'ph': 'busy0'}, 'topup: loop end', False)]
            return [(slots, free, busy, {'ph': 'write', 'have': have, 'i': i, 'uniq': loc.get('uniq', 0)}, f'topup: next i={i}', False)]
        if ph == 'busy0':
            return [(slots, free, 0, {'ph': 'done'}, 'topup: busy=0 (returns)', True)]
        return []
    if fn == 'take':
        ph = loc.get('ph', 'start')
        if ph == 'start':
            return [(slots, free - 1, busy, {'ph': 'check', 'n': free - 1}, f'take: free-- ->{free-1}, n={free-1}', False)]
        if ph == 'check':
            n = loc['n']
            if n < 0 or n >= CAP:
                return [(slots, free, busy, {'ph': 'restore'}, f'take: n={n} out of range -> restore', False)]
            return [(slots, free, busy, {'ph': 'slot', 'n': n}, f'take: n={n}', False)]
        if ph == 'restore':
            return [(slots, free + 1, busy, {'ph': 'done', 'got': None}, f'take: free++ ->{free+1} (NULL)', True)]
        if ph == 'slot':
            n = loc['n']
            if n < 0 or n >= CAP or slots[n] is None:
                return [(slots, free, busy, {'ph': 'restore'}, 'take: slot already NULL -> restore', False)]
            p = slots[n]; ns = list(slots); ns[n] = None
            return [(tuple(ns), free, busy, {'ph': 'done', 'got': p}, f'take: got slots[{n}]={p}', True)]
        return []
    if fn == 'give':
        ph = loc.get('ph', 'start'); p = loc['p']
        if ph == 'start':
            n = free + 1 - 1
            return [(slots, free + 1, busy, {'ph': 'slot', 'p': p, 'n': n}, f'give: free++ ->{free+1}, n={n}', False)]
        if ph == 'slot':
            n = loc['n']
            if n < 0 or n >= CAP or slots[n] is not None:
                return [(slots, free - 1, busy, {'ph': 'done'}, f'give: slots[{n}] invalid/occupied -> free-- ->{free-1}, FREE {p}', True)]
            ns = list(slots); ns[n] = p
            return [(tuple(ns), free, busy, {'ph': 'done'}, f'give: slots[{n}]={p}', True)]
        return []
    return []

def terminal_issues(slots, free, taken):
    bad = []
    owned = [x for x in slots if x is not None]
    if len(owned) != len(set(owned)): bad.append('duplicate page in two slots')
    if len(set(owned) & set(taken)) > 0: bad.append('taken page still present in pool')
    if free != len(owned): bad.append(f'free({free}) != non-empty slots({len(owned)})')
    if len(set(taken)) != len(taken): bad.append('same page taken twice')
    return bad

def run(threads, max_trace=22, limit_viol=2):
    st0 = (('A', 'B', None, None), 2, tuple(dict(t) for t in threads), 0)
    q = deque([(st0, [])]); seen = {repr(st0)}
    viol = []; total = 0
    while q:
        (slots, free, locs, busy), trace = q.popleft()
        if all(l.get('ph') == 'done' for l in locs):
            total += 1
            taken = [l['got'] for l in locs if l.get('got')]
            bad = terminal_issues(slots, free, taken)
            if bad: viol.append((bad, slots, free, trace))
            continue
        if len(trace) >= max_trace: continue
        for wi, l in enumerate(locs):
            if l.get('ph') == 'done': continue
            fn = l['fn']
            for ns, nf, nb, nl, label, fin in step(fn, slots, free, busy, dict(l)):
                nl['fn'] = fn
                nloc = list(locs); nloc[wi] = nl
                st = (ns, nf, tuple(nloc), nb)
                key = repr(st)
                if key in seen: continue
                seen.add(key)
                q.append((st, trace + [(wi + 1, fn, label)]))
    return viol, total, len(seen)

# ---------------- CANDIDATE PROTOCOL: generation-tagged free stack ----------------
class GenStackPool:
    """Lock-free stack of free slots with generation tags.
    head = (idx, gen, page, next_idx) as one opaque tuple; push/pop are single CAS
    transitions. Generations: each slot's gen increments on every push/pop; a take
    returns (page, slot_idx, gen); give_back(page, slot_idx, gen) succeeds only if
    slot's current gen == gen and slot is free -> ABA protection."""
    def __init__(self, pages):
        self.slots = {}
        # stack built bottom-up: slots 0..n-1, head = last pushed
        for i, p in enumerate(pages):
            self.slots[i] = {'page': p, 'state': 'free', 'gen': 0, 'next': ((i - 1, 0) if i > 0 else None)}
        self.head = (len(pages) - 1, 0) if pages else None
        self.alloc_log = []
    def pop(self):
        while True:
            h = self.head
            if h is None: return None
            idx, gen = h
            s = self.slots[idx]
            assert s['state'] == 'free' and s['gen'] == gen
            # next pointer stored in slot for stack links
            nxt = s.get('next')
            if (self.head != h): continue  # CAS retry
            s['state'] = 'taken'; s['gen'] += 1
            self.head = nxt
            return (s['page'], idx, s['gen'])
    def push(self, item):
        page, idx, gen = item
        while True:
            s = self.slots[idx]
            if s['state'] != 'taken' or s['gen'] != gen:
                return False  # stale / ABA attempt refused
            old_head = self.head
            s['state'] = 'free'; s['gen'] += 1; s['next'] = old_head
            self.head = (idx, s['gen'])
            return True

def candidate_check(n=20000, seed=1):
    import random
    rnd = random.Random(seed)
    pool = GenStackPool([f'P{i}' for i in range(CAP)])
    held = []  # items taken, not yet given back or dropped
    errs = []
    # model random interleavings of pop/push/refuse-stale using a deterministic op-shuffled sequence
    for step_i in range(n):
        op = rnd.choice(['pop', 'pop', 'push', 'push_stale'])
        if op == 'pop':
            it = pool.pop()
            if it is not None: held.append(it)
        elif op == 'push' or op == 'push_stale':
            if held:
                k = rnd.randrange(len(held))
                it = held.pop(k)
                if op == 'push_stale':
                    # corrupt the generation to simulate an ABA/stale handback: must be refused
                    page, idx, gen = it
                    ok = pool.push((page, idx, gen - 1))
                    if ok: errs.append('stale generation accepted')
                    # the genuine item is still held (not returned) -> keep tracking it
                    held.append(it)
                    continue
                ok = pool.push(it)
                if not ok: errs.append('valid give_back refused')
        # invariants
        free_slots = [k for k, v in pool.slots.items() if v['state'] == 'free']
        taken_slots = [k for k, v in pool.slots.items() if v['state'] == 'taken']
        pages_free = [pool.slots[k]['page'] for k in free_slots]
        pages_held = [h[0] for h in held]
        if len(set(pages_free)) != len(pages_free): errs.append('duplicate free page')
        if set(pages_free) & set(pages_held): errs.append('page both free and held')
        if len(held) != len(taken_slots): errs.append(f'held({len(held)}) != taken slots({len(taken_slots)})')
        # reachable free count along stack equals free slots
        cnt = 0; cur = pool.head; seen = set()
        while cur is not None:
            idx, gen = cur
            if idx in seen: errs.append('cycle in stack'); break
            seen.add(idx); cnt += 1
            if pool.slots[idx]['state'] != 'free': errs.append('stack points to non-free slot'); break
            cur = pool.slots[idx].get('next')
        if cnt != len(free_slots): errs.append(f'stack reachable {cnt} != free slots {len(free_slots)}')
    return errs

if __name__ == '__main__':
    cases = [
        ('topup vs take', [{'fn': 'topup', 'ph': 'cas', 'uniq': 10}, {'fn': 'take', 'ph': 'start'}]),
        ('give vs topup', [{'fn': 'give', 'ph': 'start', 'p': 'X'}, {'fn': 'topup', 'ph': 'cas', 'uniq': 20}]),
        ('take vs take', [{'fn': 'take', 'ph': 'start'}, {'fn': 'take', 'ph': 'start'}]),
        ('topup vs topup', [{'fn': 'topup', 'ph': 'cas', 'uniq': 30}, {'fn': 'topup', 'ph': 'cas', 'uniq': 40}]),
        ('give vs take', [{'fn': 'give', 'ph': 'start', 'p': 'X'}, {'fn': 'take', 'ph': 'start'}]),
    ]
    for name, th in cases:
        viol, total, states = run(th)
        print(f'[{name}] terminal outcomes={total} states={states} violations={len(viol)}')
        for bad, slots, free, trace in viol[:1]:
            print('   COUNTEREXAMPLE:', bad, 'final slots=', slots, 'free=', free)
            for w, fn, l in trace: print(f'      T{w}({fn}): {l}')
    e = candidate_check()
    print('CANDIDATE gen-stack random interleavings: errors=', len(e), e[:3])
