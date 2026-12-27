#!/usr/bin/env python3
"""ARCH-02 static inventory helper: list Sv* function ranges and forbidden-API calls inside each.

Reads hv/arch/yghv_hv.cpp only (read-only) and prints a compact inventory.
"""
import re, sys, pathlib

ROOT = pathlib.Path(r'D:\yuanguard')
SRC = ROOT / 'YuanGuardHV' / 'hv' / 'arch' / 'yghv_hv.cpp'
lines = SRC.read_text(encoding='utf-8', errors='replace').splitlines()

name_re = re.compile(r'\b(Sv[A-Z][A-Za-z0-9_]*)\s*\(')
def_re = re.compile(r'^\s*(?:static\s+|EXTERN_C\s+|_IRQL_requires_same_\s+|NTAPI\s+|BOOLEAN\s+|void\s+|VOID\s+|int\s+|UINT64\s+|UINT32\s+|ULONG\s+|NTSTATUS\s+|PVOID\s+|UINT8\s+)*([A-Za-z_][A-Za-z0-9_]*)\s*\($')
# simpler: find function definitions by lines whose stripped content starts with a type-ish word and ends with '(' then next lines contain name

defs = {}
i = 0
while i < len(lines):
    s = lines[i].strip()
    # definition shape: name line followed by params, or type + name on same/next line
    m = re.match(r'^(?:\w+\s+)*?(?:NTAPI\s+)?(Sv[A-Z][A-Za-z0-9_]*)\s*\($', s)
    if m:
        defs.setdefault(m.group(1), i + 1)
        i += 1
        continue
    # lines like 'void SvInvlpgaByVa(...);' are prototypes; skip
    i += 1

# Determine ranges by brace matching from the def line
def find_body_end(start_idx):
    depth = 0; seen = False
    for k in range(start_idx, len(lines)):
        for ch in lines[k]:
            if ch == '{': depth += 1; seen = True
            elif ch == '}': depth -= 1
        if seen and depth == 0:
            return k
    return len(lines) - 1

FORBIDDEN = ['MmGetVirtualForPhysical', 'MmGetPhysicalAddress', 'MmAllocate', 'MmFree', 'ExAllocate', 'ExFree',
             'KeAcquire', 'KeRelease', 'ExAcquire', 'ExRelease', 'KeWait', 'KeDelay', 'IoAllocate',
             'KeBugCheckEx', 'Zw', 'Nt', 'PsLookup', 'ObReference', 'ObDereference', 'Rtl', 'ProbeFor']
# only report ones of interest, not every RtlZeroMemory/RtlCopyMemory (pure). Filter out safe Rtl memory ops.
SAFE = {'RtlZeroMemory', 'RtlCopyMemory', 'RtlMoveMemory', 'RtlFillMemory', 'RtlCompareMemory', 'RtlSetAllBits'}

print('Sv* definitions found:', len(defs))
rows = []
for name, ln in sorted(defs.items(), key=lambda kv: kv[1]):
    start = ln - 1
    end = find_body_end(start)
    body = '\n'.join(lines[start:end + 1])
    hits = []
    for f in FORBIDDEN:
        if f == 'Zw' or f == 'Nt':
            continue
        for mm in re.finditer(r'\b' + f + r'[A-Za-z0-9_]*\s*\(', body):
            call = mm.group(0).rstrip('(').strip()
            if call in SAFE: continue
            hits.append(call)
    hits = sorted(set(hits))
    calls_sv = sorted(set(re.findall(r'\b(Sv[A-Z][A-Za-z0-9_]*)\s*\(', body)))
    calls_sv = [c for c in calls_sv if c != name]
    rows.append((name, ln, end + 1, hits, calls_sv))
    print(f'{name:38s} lines {ln:5d}-{end+1:5d}  forbidden={hits}  calls_sv={calls_sv[:8]}')

# Direct reachability closure from SvHandleVmExit (static call graph among Sv* only)
byname = {r[0]: r for r in rows}
def closure(root):
    seen = set(); stack = [root]
    while stack:
        n = stack.pop()
        if n in seen or n not in byname: continue
        seen.add(n)
        for c in byname[n][4]: stack.append(c)
    return seen
cl = closure('SvHandleVmExit')
print('\nSvHandleVmExit Sv*-closure:', sorted(cl))
print('Forbidden APIs inside closure:')
for n in sorted(cl):
    if byname[n][3]:
        print('  ', n, byname[n][0] if False else '', byname[n][3])
print('Sv* NOT in closure (root-set false positives if treating all Sv* as roots):', sorted(set(byname) - cl))
