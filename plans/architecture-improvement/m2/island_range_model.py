#!/usr/bin/env python3
"""ARCH-02: mem_island bounded-read range check (offline differential model).

Candidate pure rule for reading an instruction from the direct-map / VMCB buffer:
  - len must be 1..8 (instruction bytes cap)
  - [va, va+len) must not wrap around 64-bit
  - the whole range must lie within one mapped window (start, size) and one page
    (page-aligned direct-map reads: off + len <= 4096), or be explicitly split
    per page by the caller (not implemented -> reject cross-page).
Returns (ok, reason) and is fail-closed: any doubt => reject.
"""
MASK = (1 << 64) - 1

def range_ok(va, length, win_start, win_size, page_size=4096, allow_cross_page=False):
    if length <= 0 or length > 8:
        return False, 'bad-length'
    va &= MASK
    end = va + length            # arbitrary precision: detect 64-bit wrap
    if end > MASK + 1 or end < va:
        return False, 'wrap'
    if va < win_start or end > win_start + win_size:
        return False, 'outside-window'
    off = va & (page_size - 1)
    if not allow_cross_page and off + length > page_size:
        return False, 'cross-page'
    return True, 'ok'

CASES = [
  # va, len, win_start, win_size, allow_cross, expected ok, expected reason
  (0x1000, 4, 0x1000, 0x1000, False, True, 'ok'),
  (0x1FFC, 4, 0x1000, 0x1000, False, True, 'ok'),
  (0x1FFE, 4, 0x1000, 0x2000, False, False, 'cross-page'),
  (0x1FFE, 4, 0x1000, 0x2000, True, True, 'ok'),
  (0x1000, 0, 0x1000, 0x1000, False, False, 'bad-length'),
  (0x1000, 9, 0x1000, 0x1000, False, False, 'bad-length'),
  (MASK - 1, 4, MASK - 0x100F, 0x2000, True, False, 'wrap'),
  (0xFFFFFFFFFFFFFFFC, 8, 0x1000, 0x1000, True, False, 'wrap'),
  (0x0FFE, 4, 0x1000, 0x1000, True, False, 'outside-window'),
  (0x2000, 1, 0x1000, 0x1000, False, False, 'outside-window'),
  (0x1000, 8, 0x1000, 0x1000, False, True, 'ok'),
]
fail = 0
for va, ln, ws, wsz, ac, eok, er in CASES:
    ok, why = range_ok(va, ln, ws, wsz, allow_cross_page=ac)
    good = (ok == eok and why == er)
    if not good: fail += 1
    print(('[PASS]' if good else '[FAIL]'), f'va={va:#x} len={ln} win=({ws:#x},{wsz}) cross={ac} -> {ok},{why}', '' if good else f'expected {eok},{er}')
print(f'ISLAND_RANGE_CORPUS pass={len(CASES)-fail} fail={fail}')
raise SystemExit(1 if fail else 0)
