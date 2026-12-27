#!/usr/bin/env python3
"""ARCH-02 full-source call graph scan from SvHandleVmExit (static, approximate).

Parses hv/**.c, .cpp (comments stripped), extracts function definitions via a
regex over '{' bodies, builds a name->callees map, and computes reachability
from the real VMEXIT entry SvHandleVmExit. Reports forbidden/hazard API calls
(MmGetPhysicalAddress, MmGetVirtualForPhysical, allocations, locks, waits, frees)
inside the reachable set. Approximate: no macro/preprocessor/typedef resolution.
"""
import re, pathlib, json, collections

ROOT = pathlib.Path(r'D:\yuanguard\YuanGuardHV\hv')
SRC_EXTS = ('.c', '.cpp')

def strip_comments(s):
    s = re.sub(r'/\*.*?\*/', ' ', s, flags=re.S)
    s = re.sub(r'//[^\n]*', ' ', s)
    return s

defs = {}   # func name -> set(callees)
where = {}
pat_def = re.compile(r'(?m)^[\w\*\s]*?\b([A-Za-z_]\w*)\s*\([^;{}]*?\)\s*\{')
pat_call = re.compile(r'\b([A-Za-z_]\w*)\s*\(')

for p in sorted(ROOT.rglob('*')):
    if p.suffix.lower() not in SRC_EXTS: continue
    txt = p.read_text(encoding='utf-8', errors='replace')
    code = strip_comments(txt)
    for m in pat_def.finditer(code):
        name = m.group(1)
        if name in ('if','for','while','switch','return','catch','sizeof'): continue
        start = m.end() - 1
        depth = 0; end = None
        for k in range(start, len(code)):
            if code[k] == '{': depth += 1
            elif code[k] == '}':
                depth -= 1
                if depth == 0: end = k; break
        if end is None: continue
        body = code[start:end+1]
        calls = set(pat_call.findall(body)) - {name}
        if name in defs:
            defs[name] |= calls
        else:
            defs[name] = calls
            where[name] = f'{p.relative_to(ROOT.parent.parent) if False else p.name}'

entry = 'SvHandleVmExit'
seen = set(); q = collections.deque([entry])
while q:
    n = q.popleft()
    if n in seen: continue
    seen.add(n)
    for c in defs.get(n, ()):
        if c in defs and c not in seen: q.append(c)

HAZ = ['MmGetPhysicalAddress','MmGetVirtualForPhysical','MmAllocate','MmFree','ExAllocate','ExFree',
       'KeAcquire','KeRelease','ExAcquire','ExRelease','KeWait','KeDelay','KeBugCheckEx','KeRaiseIrql',
       'KfRaiseIrql','KeLowerIrql','__svm_stgi','__svm_clgi','MmIsAddressValid']
SAFE_HINT = {'RtlZeroMemory','RtlCopyMemory'}

hits = {}
for n in sorted(seen):
    hs = []
    for c in defs.get(n, ()):
        if any(c.startswith(h) for h in HAZ):
            hs.append(c)
    if hs: hits[n] = sorted(set(hs))

print('total functions parsed:', len(defs))
print('reachable from SvHandleVmExit:', len(seen))
print('hazard API hits in reachable set:')
for n, hs in hits.items():
    print('  ', n, '->', hs)
print('Sv* reachable:', sorted(x for x in seen if x.startswith('Sv')))
# also list reachable functions that are NOT Sv* but call MmGet* directly
print('non-Sv* reachable callers of MmGetPhysicalAddress/MmGetVirtualForPhysical:')
for n in sorted(seen):
    if n.startswith('Sv'): continue
    cs = defs.get(n, set())
    mm = [c for c in cs if c in ('MmGetPhysicalAddress', 'MmGetVirtualForPhysical')]
    if mm: print('  ', n, '->', mm)
