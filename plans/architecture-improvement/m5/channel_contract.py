#!/usr/bin/env python3
"""ARCH-04 M5 phase-2 channel contract gate (offline, read-only).

Proves from the REAL C sources the three contracts M5 still lacked:
  1. per-channel auth: IOCTL requires owner process + SeDebug + owner CR3,
     while the registry channel must carry no such check (key-write ACL only).
  2. channel lifecycle: the registry callback is registered only after the
     volatile control key exists, unregistered before module state is released,
     and every volatile key handle is closed.
  3. protocol version / capability bits: the registry protocol version and the
     ops-known count resolve from real constants, and command numbers are
     append-only (an existing value is never renumbered).

Nothing is written, built, loaded or deployed.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from command_metadata_model import _find_funcs, mask_c_like, parse_registry_enum

PROTOCOL_VERSION = 1
CANON_CMDS = [
    "YGHV_RC_PING",
    "YGHV_RC_ETW_QUERY",
    "YGHV_RC_ETW_APPLY",
    "YGHV_RC_HIDE_PAGE",
    "YGHV_RC_UNHIDE",
    "YGHV_RC_APC_RUN",
]
IOCTL_AUTH_TOKENS = [
    "owner_process",
    "owner_cr3",
    "SeSinglePrivilegeCheck",
    "SE_DEBUG_PRIVILEGE",
    "IoGetRequestorProcess",
]
REG_AUTH_FORBIDDEN = [
    "SeSinglePrivilegeCheck",
    "SePrivilegeCheck",
    "SE_DEBUG_PRIVILEGE",
    "owner_process",
    "owner_cr3",
    "PsGetCurrentProcessId",
    "IoGetRequestorProcess",
]
REQUIRED_REJECTS = 3

def _has(text, tok):
    # Word boundary, not substring: 'owner_cr3' must not be satisfied by
    # 'owner_cr3_shadow'. The text handed in is already comment-masked, so a
    # token that only survives inside a comment can never satisfy a check.
    return re.search(r"\b" + re.escape(tok) + r"\b", text) is not None


REL = {
    "control": "control/control_device.c",
    "regc": "features/yghv_regchan.c",
    "regh": "common/yghv_regchan.h",
    "header": "common/control_ioctl.h",
}


def raw_sources(root):
    hv = Path(root) / "YuanGuardHV" / "hv"
    out = {}
    for key, rel in REL.items():
        p = hv.joinpath(*rel.split("/"))
        out[key] = p.read_text(encoding="utf-8", errors="replace") if p.is_file() else ""
    return out


def masked_sources(root):
    return {key: mask_c_like(text) for key, text in raw_sources(root).items()}


def load(root, overrides=None):
    """Masked sources. overrides replace masked text, so a mutation can only
    hit real code: a token that survives solely inside a comment is blanked
    before the self-tests ever touch it."""
    src = masked_sources(root)
    if overrides:
        for key, text in overrides.items():
            if key in src:
                src[key] = text
    return src


def func(src, name):
    if not src:
        return None
    pat = r"(?m)^[ \t]*(?:static[ \t]+)?[A-Za-z_][\w \t\*]*?[ \t\*](" + name + r")[ \t]*\([^;{}]*\)[ \t\r\n]*\{"
    found = _find_funcs(src, pat)
    return found[0] if found else None


def check_ioctl_auth(src, errors):
    fn = func(src, "yghv_control_ioctl_authorized")
    if fn is None:
        errors.append("ioctl auth matrix broken: yghv_control_ioctl_authorized not found")
        return {"line": None, "gate": None}
    # Scope the tokens to the authorization function itself: checking the whole
    # file would accept any other function that happens to mention them, and a
    # field declaration would satisfy a check about the comparison.
    for tok in IOCTL_AUTH_TOKENS:
        if not _has(fn.body, tok):
            errors.append("ioctl auth matrix broken: missing " + tok)
    if not re.search(r"\bcr3\s*==\s*ctx->owner_cr3\b", fn.body):
        errors.append("ioctl auth matrix broken: owner CR3 comparison missing")
    disp = func(src, "yghv_control_dispatch_ioctl")
    if disp is None:
        errors.append("ioctl auth matrix broken: yghv_control_dispatch_ioctl not found")
        return {"line": fn.line, "gate": None}
    gate = disp.body.find("yghv_control_ioctl_authorized")
    sw = re.search(r"\bswitch\s*\(\s*code\s*\)", disp.body)
    if gate < 0:
        errors.append("ioctl auth matrix broken: dispatch does not call yghv_control_ioctl_authorized")
    elif sw is None:
        errors.append("ioctl auth matrix broken: dispatch has no switch (code)")
    elif gate > sw.start():
        errors.append("ioctl auth matrix broken: authorization runs after the command switch")
    if "STATUS_ACCESS_DENIED" not in disp.body:
        errors.append("ioctl auth matrix broken: denial is not STATUS_ACCESS_DENIED")
    return {"line": fn.line, "gate": gate, "dispatch": disp.line}


def check_registry_auth(src, errors):
    for tok in REG_AUTH_FORBIDDEN:
        if _has(src, tok):
            errors.append("registry auth conflict: registry source contains " + tok + " (key-write ACL only)")


def check_registry_lifecycle(src, errors):
    cb = func(src, "yghv_rc_callback")
    start = func(src, "yghv_regchan_start")
    stop = func(src, "yghv_regchan_stop")
    resp = func(src, "yghv_rc_write_response")
    if cb is None:
        errors.append("registry lifecycle broken: yghv_rc_callback not found")
    if start is None:
        errors.append("registry lifecycle broken: yghv_regchan_start not found")
    if stop is None:
        errors.append("registry lifecycle broken: yghv_regchan_stop not found")
    if resp is None:
        errors.append("registry lifecycle broken: yghv_rc_write_response not found")
    if cb is not None:
        for tok in ("RegNtPostSetValueKey", "yghv_rc_dispatch", "yghv_rc_write_response"):
            if tok not in cb.body:
                errors.append("registry lifecycle broken: callback does not use " + tok)
    if start is not None:
        for tok in ("CmRegisterCallbackEx", "REG_OPTION_VOLATILE", "ZwCreateKey", "ZwClose", "g_rc_started"):
            if tok not in start.body:
                errors.append("registry lifecycle broken: start does not use " + tok)
    if stop is not None:
        if "CmUnRegisterCallback" not in stop.body:
            errors.append("registry lifecycle broken: stop does not call CmUnRegisterCallback")
        if "g_rc_cookie" not in stop.body:
            errors.append("registry lifecycle broken: stop does not clear the registration cookie")
    creates = src.count("ZwCreateKey(")
    closes = src.count("ZwClose(")
    volatile = src.count("REG_OPTION_VOLATILE")
    if creates < 2:
        errors.append("registry lifecycle broken: fewer than two volatile key creations")
    if closes < creates:
        errors.append("registry lifecycle broken: " + str(creates) + " ZwCreateKey vs " + str(closes) + " ZwClose")
    if volatile < creates:
        errors.append("registry lifecycle broken: a control key is not REG_OPTION_VOLATILE")
    rejects = src.count("(volatile LONG64 *)&g_rc_rejects)")
    if rejects < REQUIRED_REJECTS:
        errors.append("registry lifecycle broken: reject counter sites " + str(rejects) + " < " + str(REQUIRED_REJECTS))
    return {"register": start.line if start else None, "unregister": stop.line if stop else None, "creates": creates, "closes": closes, "rejects": rejects}


def check_protocol(regh, regc, errors):
    enum = parse_registry_enum(regh)
    if not enum:
        errors.append("registry protocol drift: YGHV_RC_* enum not parsed from yghv_regchan.h")
        return {"protocol": None, "ops": None, "commands": 0}
    for name in CANON_CMDS:
        if name not in enum:
            errors.append("registry protocol drift: missing command " + name)
    for name, val in sorted(enum.items(), key=lambda kv: kv[1]):
        if name in CANON_CMDS:
            want = CANON_CMDS.index(name)
            if val != want:
                errors.append("registry capability renumbering: " + name + " is " + str(val) + ", canonical " + str(want))
        elif val < len(CANON_CMDS):
            errors.append("registry capability renumbering: new command " + name + " reuses value " + str(val))
    fn = func(regc, "yghv_rc_dispatch")
    proto = None
    ops = None
    if fn is None:
        errors.append("registry protocol drift: yghv_rc_dispatch not found")
    else:
        arm_match = re.search(r"case\s+YGHV_RC_PING\s*:(.*?)(?=\bcase\s|\bdefault\s*:)", fn.body, re.S)
        if arm_match is None:
            errors.append("registry protocol drift: no YGHV_RC_PING arm in yghv_rc_dispatch")
        else:
            arm = arm_match.group(1)
            mv = re.search(r"out\[0\]\s*=\s*(\d+)", arm)
            if mv is None:
                errors.append("registry protocol drift: PING does not report a literal protocol version")
            else:
                proto = int(mv.group(1))
                if proto != PROTOCOL_VERSION:
                    errors.append("registry protocol version drift: PING reports " + str(proto) + ", expected " + str(PROTOCOL_VERSION))
            mo = re.search(r"out\[1\]\s*=\s*\(uint64_t\)\s*(YGHV_RC_[A-Z0-9_]+)\s*\+\s*(\d+)", arm)
            if mo is None:
                errors.append("registry protocol drift: PING does not derive ops-known from a real enum")
            else:
                base = mo.group(1)
                delta = int(mo.group(2))
                if base != CANON_CMDS[-1]:
                    errors.append("registry ops-known drift: base " + base + " is not the last command " + CANON_CMDS[-1])
                ops = enum.get(base, -1) + delta
                if ops != len(enum):
                    errors.append("registry ops-known drift: PING reports " + str(ops) + " ops, enum has " + str(len(enum)))
    cb = func(regc, "yghv_rc_callback")
    if cb is not None:
        magic_at = cb.body.find("req.magic != YGHV_REGCHAN_MAGIC")
        dispatch_at = cb.body.find("yghv_rc_dispatch")
        if magic_at < 0:
            errors.append("registry protocol drift: callback no longer validates the request magic")
        elif dispatch_at >= 0 and magic_at > dispatch_at:
            errors.append("registry protocol drift: request magic is checked after dispatch")
    return {"protocol": proto, "ops": ops, "commands": len(enum)}


def validate(meta, root, overrides=None):
    src = load(root, overrides)
    errors = []
    check_ioctl_auth(src["control"], errors)
    check_registry_auth(src["regc"], errors)
    check_registry_lifecycle(src["regc"], errors)
    check_protocol(src["regh"], src["regc"], errors)
    enum = parse_registry_enum(src["regh"])
    reg = (meta or {}).get("registry") or {}
    cmds = reg.get("commands") or []
    seen = set()
    for c in cmds:
        if not isinstance(c, dict):
            continue
        name = c.get("enum")
        seen.add(name)
        if name not in enum:
            errors.append("registry protocol drift: metadata command " + str(name) + " absent from yghv_regchan.h")
        elif c.get("value") != enum.get(name):
            errors.append("registry capability renumbering: metadata " + str(name) + " value " + str(c.get("value")) + " != header " + str(enum.get(name)))
    for name in enum:
        if name not in seen:
            errors.append("registry protocol drift: command " + name + " missing from metadata")
    return errors


def summary_lines(root):
    src = load(root)
    enum = parse_registry_enum(src["regh"])
    auth = func(src["control"], "yghv_control_ioctl_authorized")
    disp = func(src["control"], "yghv_control_dispatch_ioctl")
    start = func(src["regc"], "yghv_regchan_start")
    stop = func(src["regc"], "yghv_regchan_stop")
    return [
        "[INFO] channel contract: ioctl auth = owner_process + SeDebug + owner_cr3 (authorized@%s, dispatch gate@%s)" % (auth.line if auth else "?", disp.line if disp else "?"),
        "[INFO] channel contract: registry auth = key-write ACL only (no Se/owner/CR3); register@%s unregister@%s; volatile create=%d close=%d rejects=%d" % (start.line if start else "?", stop.line if stop else "?", src["regc"].count("ZwCreateKey("), src["regc"].count("ZwClose("), src["regc"].count("(volatile LONG64 *)&g_rc_rejects)")),
        "[INFO] channel contract: registry protocol v%d, %d commands 0..%d append-only" % (PROTOCOL_VERSION, len(enum), len(enum) - 1),
    ]


def run_self_tests(meta, root):
    base = masked_sources(root)
    res = []

    def over(mutate):
        src = dict(base)
        mutate(src)
        return src

    def expect(label, mutate, needle):
        errs = validate(meta, root, over(mutate))
        if needle == "__clean__":
            ok = not errs
        else:
            ok = any(needle in e for e in errs)
        res.append((label, ok, " | ".join(errs[:2]) if errs else "no errors"))

    def swap(key, old, new):
        def mutate(src):
            # ALL occurrences: a single-site replacement of a token that also
            # appears in a declaration leaves the real check in place, and the
            # mutation then looks like it was asleep.
            src[key] = src[key].replace(old, new)
        return mutate

    expect("ioctl SeDebug check removed rejected", swap("control", "SeSinglePrivilegeCheck", "yghv_no_priv_check"), "ioctl auth matrix broken: missing SeSinglePrivilegeCheck")
    expect("ioctl SeDebug privilege id removed rejected", swap("control", "SE_DEBUG_PRIVILEGE", "SE_OTHER_PRIVILEGE"), "ioctl auth matrix broken: missing SE_DEBUG_PRIVILEGE")
    expect("ioctl owner CR3 check removed rejected", swap("control", "owner_cr3", "owner_cr3_shadow"), "ioctl auth matrix broken: missing owner_cr3")
    expect("ioctl authorization call removed rejected", swap("control", "if (!yghv_control_ioctl_authorized(irp))", "if (0)"), "ioctl auth matrix broken: dispatch does not call")
    expect("registry fake SeDebug check rejected", swap("regc", "if (cls != RegNtPostSetValueKey)", "if (SeSinglePrivilegeCheck(NULL, KernelMode) && cls != RegNtPostSetValueKey)"), "registry auth conflict: registry source contains SeSinglePrivilegeCheck")
    expect("registry unregister removed rejected", swap("regc", "CmUnRegisterCallback(g_rc_cookie);", "yghv_no_unregister(g_rc_cookie);"), "registry lifecycle broken: stop does not call CmUnRegisterCallback")
    expect("registry non-volatile key rejected", swap("regc", "REG_OPTION_VOLATILE", "0"), "registry lifecycle broken: a control key is not REG_OPTION_VOLATILE")
    expect("registry leaked key handle rejected", swap("regc", "ZwClose(key);", ";"), "registry lifecycle broken: 2 ZwCreateKey vs ")
    expect("registry protocol version drift rejected", swap("regc", "rsp->out[0] = 1;", "rsp->out[0] = 2;"), "registry protocol version drift")
    expect("registry ops-known base drift rejected", swap("regc", "YGHV_RC_APC_RUN + 1", "YGHV_RC_UNHIDE + 1"), "registry ops-known drift: base YGHV_RC_UNHIDE")
    expect("registry command renumbering rejected", swap("regh", "YGHV_RC_APC_RUN", "YGHV_RC_APC_RUN9"), "registry protocol drift: missing command YGHV_RC_APC_RUN")
    expect("registry reject counter removed rejected", swap("regc", "(volatile LONG64 *)&g_rc_rejects);", "(volatile LONG64 *)&g_rc_other);"), "registry lifecycle broken: reject counter sites 0 < 3")
    expect("registry response write removed rejected", swap("regc", "if (yghv_rc_write_response(&rsp))", "if (1)"), "registry lifecycle broken: callback does not use yghv_rc_write_response")
    expect("registry magic gate removed rejected", swap("regc", "req.magic != YGHV_REGCHAN_MAGIC", "req.magic == 0"), "registry protocol drift: callback no longer validates the request magic")
    expect("channel contract baseline validates", lambda src: None, "__clean__")
    return res


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[3]))
    ap.add_argument("--metadata", default=str(Path(__file__).resolve().parent / "command_metadata.json"))
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args(argv)
    root = Path(args.root).resolve()
    meta = json.loads(Path(args.metadata).read_text(encoding="utf-8"))
    if args.self_test:
        rc = 0
        for name, ok, detail in run_self_tests(meta, root):
            if ok:
                print("[PASS] self-test: " + name)
            else:
                rc = 1
                print("[FAIL] self-test: " + name + " -- " + detail)
        return rc
    errs = validate(meta, root)
    if errs:
        for e in errs:
            print("[FAIL] " + e)
        return 1
    for line in summary_lines(root):
        print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main())
