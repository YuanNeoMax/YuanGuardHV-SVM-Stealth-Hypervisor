#!/usr/bin/env python3
"""ARCH-02: verify the actual VMEXIT entry list against the real sources (static)."""
import re, pathlib, json
ROOT = pathlib.Path(r'D:\yuanguard\YuanGuardHV\hv')
asm = (ROOT / 'arch' / 'yghv_hv_x64.asm').read_text(encoding='utf-8', errors='replace').splitlines()
tramp = (ROOT / 'yghv_trampoline.S').read_text(encoding='utf-8', errors='replace').splitlines()
entries = []
for i, l in enumerate(asm):
    if re.search(r'^\s*call\s+SvHandleVmExit\b', l):
        entries.append({'name': '206-mainline', 'file': 'hv/arch/yghv_hv_x64.asm', 'call_line': i + 1, 'callee': 'SvHandleVmExit', 'gif': 'cleared on VMRUN exit (CLGI before VMRUN in trampoline; 206 launch path)'})
for i, l in enumerate(tramp):
    if 'VMEXIT return point' in l:
        # find nearest clgi before VMRUN and stgi after
        entries.append({'name': 'legacy-trampoline', 'file': 'hv/yghv_trampoline.S', 'return_marker_line': i + 1, 'vmrun_line': next((k+1 for k in range(i, -1, -1) if 'VMRUN' in tramp[k]), None), 'clgi_line': next((k+1 for k in range(i, -1, -1) if re.search(r'\bclgi\b', tramp[k])), None), 'stgi_line': next((k+1 for k in range(i, len(tramp)) if re.search(r'\bstgi\b', tramp[k])), None), 'gif': 'clgi before VMRUN; stgi after guest GPR save at line 233 (then per-path GIF rules)'})
print(json.dumps({'entries': entries}, indent=2))
assert any(e['name'] == '206-mainline' for e in entries), '206 call site missing'
assert any(e['name'] == 'legacy-trampoline' for e in entries), 'legacy trampoline marker missing'
print('ENTRY_LIST_OK entries=%d' % len(entries))
