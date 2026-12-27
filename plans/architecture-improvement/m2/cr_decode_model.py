#!/usr/bin/env python3
"""ARCH-02 offline differential fixture: CR-write decode model.

Mirrors the current SvHandleVmExit CR-write path (yghv_hv.cpp ~5524-5586) as a
pure function so candidate decode rules can be diffed against expected GPR sources.

Inputs are only the exit snapshot: instruction bytes, NumOfBytesFetched, ExitCode,
ExitInfo1. No global state. The model intentionally reproduces today's rules:

  bytes form A: 0F 22 /r            -> rm = inst[2] & 7
  bytes form B: 4x 0F 22 /r         -> rm = (inst[3] & 7) | ((inst[0]&1)<<3)
  rm == 4 is illegal (RSP never sources a CR write)
  if bytes are unusable (no bytes / truncated / wrong opcode) -> hardware fallback:
     gpr = (e1 >> 6) & 3 ; if e1 bit63: gpr = 8 + ((e1 >> 8) & 3)
  gpr register names: 0=RAX 1=RCX 2=RDX 3=RBX 4=RSP 5=RBP 6=RSI 7=RDI 8..15=R8..R15
"""
import json

REG = ['RAX','RCX','RDX','RBX','RSP','RBP','RSI','RDI'] + [f'R{i}' for i in range(8,16)]

def decode_from_bytes(b, n):
    """returns (gpr_index or None, rule)"""
    if n <= 0 or n > 8: return None, 'no-bytes'
    if n >= 3 and b[0] == 0x0F and b[1] == 0x22:
        rm = b[2] & 7
        return (None, 'rsp-source') if rm == 4 else (rm, 'formA-0F22')
    if n >= 4 and (b[0] & 0xF0) == 0x40 and b[1] == 0x0F and b[2] == 0x22:
        rex = b[0] & 0xF
        rm = (b[3] & 7) | ((rex & 1) << 3)
        return (None, 'rsp-source') if rm == 4 else (rm, 'formB-REX-0F22')
    return None, 'bad-bytes'

def decode_cr_write(bytes_list, n, exit_code, exit_info1):
    """returns dict: {'gpr': name or None, 'via': rule, 'ok': bool}"""
    gpr, why = decode_from_bytes(bytes_list, n)
    if gpr is not None:
        return {'gpr': REG[gpr], 'via': why, 'ok': True}
    if why == 'rsp-source':
        # current code: ok=0 then falls to ExitInfo1 primary path
        pass
    # hardware fallback path (current code's PRIMARY path when decode failed)
    g = (exit_info1 >> 6) & 3
    if exit_info1 & (1 << 63):
        g = 8 + ((exit_info1 >> 8) & 3)
    return {'gpr': REG[g], 'via': 'exit-info1-fallback', 'ok': True}

def cr_index(exit_code):
    return exit_code & 0xF

CORPUS = [
  # name, bytes, n, exit_code, exit_info1, expected via/ok
  ('mov cr3, rax (0F 22 /r)', [0x0F,0x22,0xD8], 3, 0x13, 0, ('RAX','formA-0F22')),
  ('mov cr3, r8 (REX.B set -> r8)', [0x41,0x0F,0x22,0xC8], 4, 0x13, 0, ('R8','formB-REX-0F22')),
  ('mov cr4, rbx (REX.B=0)', [0x0F,0x22,0xE3], 3, 0x14, 0, ('RBX','formA-0F22')),
  ('rsp source -> fallback hardware', [0x0F,0x22,0xE4], 3, 0x14, (3<<6), ('RBX','exit-info1-fallback')),
  ('extended reg bytes overrides hardware', [0x41,0x0F,0x22,0xF8], 4, 0x13, (1<<63)|(2<<8), ('R8','formB-REX-0F22')),
  ('decodassist absent n=0 -> hardware fallback', [0]*8, 0, 0x13, (1<<6), ('RCX','exit-info1-fallback')),
  ('truncated bytes (2) -> fallback', [0x0F,0x22], 2, 0x13, (2<<6), ('RDX','exit-info1-fallback')),
  ('wrong opcode (0x0F 0x20) -> fallback', [0x0F,0x20,0xD8], 3, 0x13, (0<<6), ('RAX','exit-info1-fallback')),
  ('REX.B=1 formB rm=4 (r12 legal) -> R12', [0x41,0x0F,0x22,0xE4], 4, 0x13, 0, ('R12','formB-REX-0F22')),
  ('cross-page instruction: only 2 bytes available -> hardware fallback R10', [0x0F,0x22], 2, 0x13, (1<<63)|(2<<8), ('R10','exit-info1-fallback')),
]

if __name__ == '__main__':
    passed = 0; failed = 0
    for name, b, n, code, e1, (exp_gpr, exp_via) in CORPUS:
        got = decode_cr_write(b, n, code, e1)
        ok = (got['gpr'] == exp_gpr and got['via'] == exp_via)
        passed += ok; failed += (not ok)
        print(('[PASS]' if ok else '[FAIL]'), name, '->', got, '' if ok else f'expected {exp_gpr}/{exp_via}')
    print(f'CR_DECODE_CORPUS pass={passed} fail={failed}')
    raise SystemExit(1 if failed else 0)
