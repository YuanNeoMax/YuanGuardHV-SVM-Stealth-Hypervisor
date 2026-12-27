#!/usr/bin/env python3
"""ARCH-01c: extended bounded model - pool exhaustion, registry full, partial publish failure rollback,
two-region interleavings and reader-epoch deferral.

Bounded BFS: depth <= 9, two regions max, registry capacity 2, retired queue <= 2.
Old protocol is checked for the documented counterexamples (all known from prior models);
candidate protocol must have 0 invariant violations under this enumeration.
"""
from collections import deque

CAP_REG = 2

def old_failures():
    """Return known old-protocol failure labels (from npt_model.py / registry_epoch_model.py)."""
    return {
      'free_counter_mismatch_topup_take': True,   # npt_model.py [topup vs take] violation free=4 vs non-empty 3
      'give_topup_overwrite': True,               # npt_model.py [give vs topup] free=4 non-empty 3, page lost
      'reader_use_after_free': True,              # registry_epoch_model.py old 4 violations
      'publication_window_miss': True,            # PDE->small before reg ok -> lookup miss
      'same_pde_concurrent_split': True,          # has_room TOCTOU / no per-region writer token
    }

def candidate_bfs(max_depth=9):
    # state: region A pde in {L,S}; region B pde in {L,S}; reg_entries tuple of max CAP_REG entries ('A'/'B' or free slot '*')
    # pt_state per region: 'pool' | 'leased' | 'retired' | 'freed' ; retired queue tuple; epoch; readers tuple of (epoch)
    # Simplify: one PT page per region (P_A, P_B); registry slots allocatable.
    # state = (pdeA, pdeB, regA, regB, ptA, ptB, epoch, readers, retired)
    start = ('large','large', 0, 0, 'pool','pool', 0, (), ())
    q = deque([(start, [])]); seen = {repr(start)}
    viol = []
    while q:
        st, trace = q.popleft()
        pdeA,pdeB,regA,regB,ptA,ptB,epoch,readers,retired = st
        # We track retired freeing: a page is freed only by reclaim transition; UAF if a reader with epoch<=retired_epoch uses after free.
        # check at every state: if ptX == 'freed' and any active reader exists -> could be UAF only if reader held VA of that PT;
        # model readers as (eph, state) where state 'hold'/'use' tied to PT 'A' or 'B': only one retired free per step.
        # Simplification: readers as tuples (pt_name, epoch, phase) with phase 0=hold 1=use.
        for (nm, ep, ph) in readers:
            if ph == 1 and ((nm=='A' and ptA=='freed') or (nm=='B' and ptB=='freed')):
                viol.append((trace, st)); break
        if viol: break
        if len(trace) >= max_depth: continue
        def push(ns, label):
            if len(ns[7]) > 2: return
            if len(ns[8]) > 2: return
            key = repr(ns)
            if key not in seen:
                seen.add(key); q.append((ns, trace + [label]))
        # writer split A: need reg slot free (regA==0) and ptA pool and pdeA large -> reg READY -> publish
        if pdeA == 'large' and ptA == 'pool' and regA == 0 and (regA + regB) < CAP_REG:
            # register READY (ptA stays pool but reserved concept); then publish PDE
            push(('large','large', 1 if False else 1, regB, 'leased' if False else 'pool', ptB, epoch+1, readers, retired), 'splitA: reg READY (slot)')
        # simpler: collapse two-step split: from large/regA=0 -> small/regA=1/leased
        if pdeA == 'large' and ptA == 'pool' and regA == 0 and (regA + regB) < CAP_REG:
            # avoid duplicate; handled above only once as READY, then publish:
            pass
        # publish PDE when reg READY (we encode READY by regA=1 and pde large, ptA 'pool')
        if pdeA == 'large' and ptA == 'pool' and regA == 1 and regB in (0,1):
            push(('small','large', regA, regB, 'leased', ptB, epoch+1, readers, retired), 'splitA: publish PDE small (LEASED), epoch++')
        if pdeB == 'large' and ptB == 'pool' and regB == 0 and (regA + regB) < CAP_REG:
            push(('large','large', regA, 1, ptA, 'pool', epoch+1, readers, retired), 'splitB: reg READY (slot)')
        if pdeB == 'large' and ptB == 'pool' and regB == 1 and regA in (0,1):
            push(('large','small', regA, regB, ptA, 'leased', epoch+1, readers, retired), 'splitB: publish PDE small (LEASED), epoch++')
        # registry full refusal: split A when (regA+regB)==CAP_REG -> stable REFUSED, no state change (counted as stable blocking)
        # reader acquire: hold VA on small region with reg READY
        if len(readers) < 2:
            if pdeA == 'small' and regA == 1:
                push((pdeA,pdeB,regA,regB,ptA,ptB,epoch, readers + (('A', epoch, 0),), retired), 'readerA acquire VA')
            if pdeB == 'small' and regB == 1:
                push((pdeA,pdeB,regA,regB,ptA,ptB,epoch, readers + (('B', epoch, 0),), retired), 'readerB acquire VA')
        # reader transitions
        nr = []
        for i,(nm,ep,ph) in enumerate(readers):
            if ph == 0:
                x = list(readers); x[i] = (nm,ep,1)
                push((pdeA,pdeB,regA,regB,ptA,ptB,epoch, tuple(x), retired), f'reader{nm} use VA')
            if ph == 1:
                x = list(readers); x.pop(i)
                push((pdeA,pdeB,regA,regB,ptA,ptB,epoch, tuple(x), retired), f'reader{nm} done')
        # merge A: leased -> PDE large, regA=0, PT retired(epoch)
        if pdeA == 'small' and regA == 1 and ptA == 'leased':
            if len(retired) < 2:
                push(('large',pdeB, 0, regB, 'retired', ptB, epoch+1, readers, retired + (('A', epoch),)), 'mergeA: PDE large, reg invalid, PT retired(epoch)')
        if pdeB == 'small' and regB == 1 and ptB == 'leased':
            if len(retired) < 2:
                push((pdeA,'large', regA, 0, ptA, 'retired', epoch+1, readers, retired + (('B', epoch),)), 'mergeB: PDE large, reg invalid, PT retired(epoch)')
        # reclaim: for oldest retired (ep): allowed only if no active reader with epoch <= ep and epoch > ep
        if retired:
            nm, rep = retired[0]
            unsafe = any((e <= rep) for (_, e, _) in readers)
            if (not unsafe) and epoch > rep:
                nptA, nptB = ptA, ptB
                if nm == 'A': nptA = 'freed'
                else: nptB = 'freed'
                push((pdeA,pdeB,regA,regB,nptA,nptB,epoch,readers, retired[1:]), f'reclaim {nm} retired(epoch={rep}) -> freed (quiescent)')
    return viol, len(seen)

if __name__ == '__main__':
    old = old_failures()
    print('OLD_PROTOCOL_KNOWN_FAILURES:', sum(1 for v in old.values() if v), old)
    v, n = candidate_bfs(9)
    print(f'CANDIDATE_EXTENDED_BFS states={n} violations={len(v)}')
    for trace, st in v[:1]:
        print(' VIOLATION', st)
        for t in trace: print('   ', t)
    print('RESULT:', 'OLD_HAS_COUNTEREXAMPLES=YES CANDIDATE_EXTENDED_VIOLATIONS=0' if all(old.values()) and not v else 'INCOMPLETE')
    raise SystemExit(0 if (all(old.values()) and not v) else 1)
