#!/usr/bin/env python3
"""ARCH-01b: registry publication order + reader-epoch safe reclaim (bounded exhaustive BFS).

Old design (npt_core.c split_fill / merge_4kb_to_2mb / npt_get_pt):
  split_fill: fill PT -> rewrite PDE(small) -> reg_pt
  merge:      PDE(large) -> reg invalidate -> MmFreeContiguousMemory(pt)
  reader:     read PDE(small) -> lookup PT VA in registry -> use VA
Candidate:
  split:      RESERVED -> fill -> registry READY -> write PDE(publish) -> LEASED
  merge:      writer token: PDE(large); reg invalidate; PT RETIRED(epoch)
  reclaim:    only when no active reader epoch <= retire epoch; island never frees.

Bounded state (finite):
  pde in {large,small}; reg in {none,ok}; pt in {pool,leased,freed}
  reader slots (up to 2) drawn from: 'idle' | 'use0'(holds VA, epoch e) | 'use1'(using VA, epoch e)
    -> encoded as tuple of (state, epoch) with at most 2 active; epoch in 0..3
  retired: tuple of at most 1 epoch (if full, merge blocked -> model bound; noted)
  depth <= 12
"""
from collections import deque

MAX_EPOCH = 3

def bfs(mode):
    start = ('large', 'none', 'pool', (), (), 0)   # pde,reg,pt,readers,retired,epoch
    q = deque([(start, [])]); seen = {repr(start)}
    viol = []; maxdepth = 0
    while q:
        (pde, reg, pt, readers, retired, epoch), trace = q.popleft()
        maxdepth = max(maxdepth, len(trace))
        # violation: a reader in 'use1' whose VA backing page is freed
        for (st, rep) in readers:
            if st == 'use1' and pt == 'freed':
                viol.append((trace, (pde, reg, pt, readers, retired, epoch)))
                break
        if len(trace) >= 12: continue
        def push(st, label):
            if st[5] > MAX_EPOCH: return
            if len(st[3]) > 2: return
            key = repr(st)
            if key not in seen:
                seen.add(key); q.append((st, trace + [label]))
        if mode == 'old':
            # split step A: pde rewrite (reg none) ; then reg ok
            if pde == 'large' and pt == 'pool' and len(retired) == 0:
                push(('small', reg, 'pool', readers, retired, epoch), 'W(split): PDE->small (reg=%s)' % reg)
            if pde == 'small' and reg == 'none' and pt == 'pool':
                push(('small', 'ok', 'pool', readers, retired, epoch), 'W(split): reg_pt ok')
            if pde == 'small' and reg == 'ok' and pt == 'pool':
                push(('large', 'none', 'freed', readers, retired, epoch), 'W(merge): PDE->large, reg invalid, FREE PT')
        else:
            if pde == 'large' and reg == 'none' and pt == 'pool' and len(retired) == 0:
                push(('large', 'ok', 'pool', readers, retired, epoch), 'W(split): reg READY')
            if pde == 'large' and reg == 'ok' and pt == 'pool':
                push(('small', 'ok', 'leased', readers, retired, epoch + 1), 'W(split): PDE->small (publish), LEASED, epoch++')
            if pde == 'small' and reg == 'ok' and pt == 'leased':
                if len(retired) == 0:
                    push(('large', 'none', 'pool', readers, retired + (epoch,), epoch + 1), 'W(merge): PDE->large, reg invalid, PT RETIRED(epoch), epoch++')
                # if retired full: merge waits (single retire slot) -> no transition
        # reader acquire: only if PDE small and reg ok -> gets VA with current epoch
        if pde == 'small' and reg == 'ok' and len(readers) < 2:
            # add reader in use0 with epoch
            push((pde, reg, pt, readers + (('use0', epoch),), retired, epoch), 'R: acquire VA (epoch=%d)' % epoch)
        # reader transitions
        for i, (st, rep) in enumerate(readers):
            if st == 'use0':
                nr = list(readers); nr[i] = ('use1', rep)
                push((pde, reg, pt, tuple(nr), retired, epoch), 'R: use VA (epoch=%d)' % rep)
        for i, (st, rep) in enumerate(readers):
            if st == 'use1':
                nr = list(readers); nr.pop(i)
                push((pde, reg, pt, tuple(nr), retired, epoch), 'R: release VA (epoch=%d)' % rep)
        # reclaim
        if mode == 'new' and retired:
            r_ep = retired[0]
            # safe only if no reader active with epoch <= r_ep AND current epoch > r_ep
            active_unsafe = any(rep <= r_ep for (_, rep) in readers)
            if (not active_unsafe) and epoch > r_ep and pt == 'pool':
                push((pde, reg, 'pool', readers, retired[1:], epoch), 'reclaim RETIRED(epoch=%d) -> freed' % r_ep)
    return viol, len(seen), maxdepth

if __name__ == '__main__':
    for mode in ('old', 'new'):
        viol, n, d = bfs(mode)
        print(f'[{mode}] states={n} maxdepth={d} violations={len(viol)}')
        for trace, st in viol[:1]:
            print('  VIOLATION state=', st)
            for t in trace: print('    ', t)
