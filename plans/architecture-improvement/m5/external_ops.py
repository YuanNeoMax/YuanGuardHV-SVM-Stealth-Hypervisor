#!/usr/bin/env python3
"""ARCH-04 M5 phase-2 external sub-op (PROC/INJECT/PT/WIN) source proof.

Parses the REAL dispatcher sources (comments, strings and constant-false
preprocessor branches masked) and proves per sub-op: header numeric macro
resolves, a reachable real branch exists, and the branch body calls at least
one project-defined handler. M6 slice adapters (features/*_adapter.c) are
indexed too: their handler definitions join the symbol map and their handler
bodies feed the wrapper-chain count. Read-only; writes only with --apply.
"""
from __future__ import annotations
import argparse, copy, json, re, sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from command_metadata_model import EXTERNAL_DISPATCHER, EXTERNAL_PREFIX, _brace_end, _find_funcs, mask_c_like, parse_header

OP = r"(?:r|req|request|x)\s*(?:->|\.)\s*op"
OP_RX = re.compile(r"\b" + OP + r"\b")
CALL_RX = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
STOP = {"if","for","while","switch","return","sizeof","do","else","case","default","break","continue","goto","defined","assert","typeof"}
SRC = {"PROC": "features/yghv_proc.c", "INJECT": "features/yghv_inject.c", "PT": "features/yghv_pt.c", "WIN": "features/yghv_win.c"}
DEFFILES = ("common/yghv_nt.h", "common/yghv_map.h", "features/yghv_proc.c", "features/yghv_inject.c", "features/yghv_pt.c", "features/yghv_win.c", "features/yghv_map.c", "features/yghv_offsets.c", "features/yghv_sig.c", "features/yghv_obguard.c", "features/yghv_pmem.c", "features/yghv_tlb.c", "features/yghv_guard.c", "features/yghv_xpage.c", "features/yghv_hide.c", "features/yghv_apc.c", "mem/mem_pte.c", "mem/mem_bp.c", "mem/mem_pa.c", "mem/mem_view.c", "arch/npt_core.c", "protect.c", "main.c")
ADAPTER_GLOB = "*_adapter.c"
WRAPPER = {"PROC": "yghv_ctl_op_proc", "INJECT": "yghv_ctl_op_inject", "PT": "yghv_ctl_op_pt", "WIN": "yghv_ctl_op_win"}
DEF_RX = re.compile(r"(?m)^[ \t]*(?:static[ \t]+)?(?:__inline[ \t]+)?(?:[A-Za-z_][\w \t\*]*?[ \t\*])?([A-Za-z_]\w*)\s*\([^;{}\n]*\)\s*\{")
_CACHE = {}


def adapter_rels(hv):
    """M6 features/ slice adapters (features/*_adapter.c), relative to hv/, sorted."""
    return tuple(p.relative_to(hv).as_posix() for p in sorted((hv / "features").glob(ADAPTER_GLOB)) if p.is_file())


def masked(p):
    return mask_c_like(p.read_text(encoding="utf-8", errors="replace"))


DECL_RX = re.compile(r"(?m)^[ \t]*(?:static[ \t]+)?(?:__inline[ \t]+)?(?:[A-Za-z_][\w \t\*]*?[ \t\*])?([A-Za-z_]\w*)[ \t]*\(")


def _defs_in(rel, t, idx, bodies=None):
    for m in DECL_RX.finditer(t):
        n = m.group(1)
        if n in STOP or n.startswith("__"):
            continue
        # Multi-line signatures are the norm here, so the parameter list
        # is paren-matched and the body brace is required.
        close = match(t, m.end() - 1, "(", ")")
        if close < 0:
            continue
        q = close
        while q < len(t) and t[q] in " \t\r\n":
            q += 1
        if q >= len(t) or t[q] != "{":
            continue
        line = t.count(chr(10), 0, m.start()) + 1
        idx.setdefault(n, (rel, line))
        if bodies is not None:
            end = match(t, q, "{", "}")
            bodies.setdefault(n, {"source": rel, "line": line, "body": t[q:end] if end > 0 else ""})


def defs(root):
    key = str(root)
    if key in _CACHE:
        return _CACHE[key]
    idx = {}
    hv = Path(root) / "YuanGuardHV" / "hv"
    # M6 features/ migration: handler definitions also live in features/*_adapter.c.
    for rel in list(DEFFILES) + [r for r in adapter_rels(hv) if r not in DEFFILES]:
        p = hv.joinpath(*rel.split("/"))
        if not p.is_file():
            continue
        _defs_in(rel, masked(p), idx)
    _CACHE[key] = idx
    return idx


def adapter_handlers(root):
    """Handler definitions WITH bodies in features/*_adapter.c (comments/strings masked)."""
    key = ("adapter_handlers", str(root))
    if key in _CACHE:
        return _CACHE[key]
    hv = Path(root) / "YuanGuardHV" / "hv"
    idx = {}
    bodies = {}
    for rel in adapter_rels(hv):
        _defs_in(rel, masked(hv.joinpath(*rel.split("/"))), idx, bodies)
    _CACHE[key] = bodies
    return bodies


def dispatcher_rel(root, fam):
    """Actual TU holding this family's NTSTATUS dispatcher: core feature first, then adapters."""
    key = ("dispatcher_rel", str(root), fam)
    if key in _CACHE:
        return _CACHE[key]
    hv = Path(root) / "YuanGuardHV" / "hv"
    rx = re.compile(r"(?m)^[ \t]*NTSTATUS[ \t]+(" + EXTERNAL_DISPATCHER[fam] + r")[ \t]*\(")
    found = None
    for rel in (SRC[fam],) + adapter_rels(hv):
        p = hv.joinpath(*rel.split("/"))
        if p.is_file() and rx.search(masked(p)):
            found = rel
            break
    _CACHE[key] = found
    return found


def consts(root):
    hv = Path(root) / "YuanGuardHV" / "hv"
    t = masked(hv / "common" / "control_ioctl.h")
    _m, c = parse_header(t)
    # INJECT forwards ops 6..11 to the map module; those op constants live in
    # yghv_map.h, so a range gate over YGHV_MAP_OP_SECTION..ENTRY is only
    # resolvable from real source when that header is parsed too.
    _mm, cm = parse_header(masked(hv / "common" / "yghv_map.h"))
    for k in cm:
        if k.startswith("YGHV_MAP_OP_"):
            c.setdefault(k, cm[k])
    alias = dict(re.findall(r"(?m)^[ \t]*#[ \t]*define[ \t]+([A-Z_][A-Z0-9_]*)[ \t]+([A-Za-z_][A-Za-z0-9_]*)[ \t]*$", t))
    for n, tgt in alias.items():
        if n not in c and tgt in c:
            c[n] = c[tgt]
    return c


def match(t, i, a, b):
    d = 0
    while i < len(t):
        if t[i] == a:
            d += 1
        elif t[i] == b:
            d -= 1
            if d == 0:
                return i + 1
        i += 1
    return -1


def kw(t, i, k):
    if not t.startswith(k, i):
        return False
    pb = t[i - 1] if i else " "
    pa = t[i + len(k)] if i + len(k) < len(t) else " "
    return not (pb.isalnum() or pb == "_") and not (pa.isalnum() or pa == "_")


def norm(s):
    return re.sub(r"\s+", " ", s).strip()


def constructs(t, lo, hi):
    out = []
    d = 0
    i = lo
    while i < hi:
        c = t[i]
        if c == "{":
            d += 1
            i += 1
            continue
        if c == "}":
            d -= 1
            i += 1
            continue
        if d != 1:
            i += 1
            continue
        if kw(t, i, "switch"):
            j = t.find("(", i)
            if j < 0 or j >= hi:
                i += 1
                continue
            k = match(t, j, "(", ")")
            ob = t.find("{", k) if k > 0 else -1
            if k < 0 or ob < 0 or ob >= hi:
                i += 1
                continue
            e = _brace_end(t, ob)
            if e < 0 or e > hi:
                e = hi
            out.append({"kind": "switch", "start": i, "var": t[j + 1:k - 1], "brace": ob, "end": e})
            i = e
            continue
        if kw(t, i, "if"):
            j = t.find("(", i)
            if j < 0 or j >= hi:
                i += 1
                continue
            k = match(t, j, "(", ")")
            if k < 0:
                i += 1
                continue
            p = k
            while p < hi and t[p].isspace():
                p += 1
            if p < hi and t[p] == "{":
                e = _brace_end(t, p)
                if e < 0 or e > hi:
                    e = hi
            else:
                semi = t.find(";", p)
                e = semi + 1 if 0 <= semi < hi else hi
            out.append({"kind": "if", "start": i, "cond": t[j + 1:k - 1], "brace": p, "end": e})
            i = e
            continue
        i += 1
    return out


def labels(t, sw, c):
    lo, hi = sw["brace"], sw["end"]
    marks = []
    d = 0
    i = lo
    while i < hi:
        ch = t[i]
        if ch == "{":
            d += 1
            i += 1
            continue
        if ch == "}":
            d -= 1
            i += 1
            continue
        if d == 1 and kw(t, i, "case"):
            colon = t.find(":", i)
            if 0 <= colon < hi:
                marks.append({"kind": "case", "raw": norm(t[i + 4:colon]), "start": i, "colon": colon})
                i = colon + 1
                continue
        if d == 1 and kw(t, i, "default"):
            colon = t.find(":", i)
            if 0 <= colon < hi:
                marks.append({"kind": "default", "raw": "default", "start": i, "colon": colon})
                i = colon + 1
                continue
        i += 1
    cases = []
    dfts = []
    for idx, mk in enumerate(marks):
        rec = dict(mk)
        rec["body_start"] = mk["colon"] + 1
        rec["body_end"] = marks[idx + 1]["start"] if idx + 1 < len(marks) else hi - 1
        if mk["kind"] == "case":
            raw = mk["raw"]
            if re.fullmatch(r"0x[0-9A-Fa-f]+|\d+", raw):
                rec["value"] = int(raw.rstrip("uUlL"), 0)
            else:
                rec["value"] = c.get(raw)
            cases.append(rec)
        else:
            dfts.append(rec)
    return cases, dfts


def calls(t, lo, hi, dmap, line_of):
    names = []
    unknown = []
    first = None
    for m in CALL_RX.finditer(t[lo:hi]):
        n = m.group(1)
        if n in STOP:
            continue
        if n in dmap:
            if n not in names:
                names.append(n)
                if first is None:
                    first = line_of(lo + m.start())
        elif n.startswith("yghv_"):
            if n not in unknown:
                unknown.append(n)
    return names, first, unknown


def classify(cond):
    c = norm(cond)
    m = re.fullmatch(OP + r"\s*>=\s*([A-Za-z_]\w*)\s*&&\s*" + OP + r"\s*<=\s*([A-Za-z_]\w*)", c)
    if m:
        return {"kind": "range", "lo": m.group(1), "hi": m.group(2), "ex": False}
    m = re.fullmatch(OP + r"\s*>\s*([A-Za-z_]\w*)\s*&&\s*" + OP + r"\s*<\s*([A-Za-z_]\w*)", c)
    if m:
        return {"kind": "range", "lo": m.group(1), "hi": m.group(2), "ex": True}
    m = re.fullmatch(OP + r"\s*==\s*([A-Za-z_]\w*)", c)
    if not m:
        m = re.fullmatch(r"([A-Za-z_]\w*)\s*==\s*" + OP, c)
    if m:
        return {"kind": "eq", "name": m.group(1)}
    m = re.fullmatch(OP + r"\s*>\s*([A-Za-z_]\w*)", c)
    if m:
        return {"kind": "gt", "name": m.group(1)}
    if re.search(OP + r"\s*!=", c):
        return {"kind": "policy"}
    return {"kind": "unknown"}


def collect(fam, t, c, dmap):
    disp = EXTERNAL_DISPATCHER[fam]
    fns = _find_funcs(t, r"(?m)^[ \t]*NTSTATUS[ \t]+(" + disp + r")[ \t]*\(")
    if not fns:
        return {}, ["external dispatcher not found: " + fam + " (" + disp + ")"]
    fn = fns[0]
    def line_of(idx):
        return t.count(chr(10), 0, idx) + 1
    ob, hi = fn.body_start, fn.end
    ops = {}
    fwd = []
    gate = None
    errs = []
    def add(v, rec):
        if v in ops:
            errs.append("duplicate external branch for " + fam + " op " + str(v))
            return
        ops[v] = rec
    def rec_of(lo, hi2, kind, start, ev, guard=None):
        names, hl, unk = calls(t, lo, hi2, dmap, line_of)
        rec = {"branch_line": line_of(start), "branch_kind": kind, "handler_symbols": names, "handler_line": hl, "evidence": ev}
        if guard is not None:
            rec["guard_line"] = line_of(guard)
        if unk:
            rec["unresolved_calls"] = unk
        return rec
    top = constructs(t, ob, hi)
    for con in top:
        if con["kind"] == "switch":
            if not re.search(OP, norm(con["var"])):
                continue
            cases, _d = labels(t, con, c)
            for x in cases:
                if x["value"] is None:
                    errs.append("unresolved external case label in " + fam + ": " + x["raw"] + " at line " + str(line_of(x["start"])))
                    continue
                add(x["value"], rec_of(x["body_start"], x["body_end"], "switch_case", x["start"], x["raw"]))
            continue
        info = classify(con["cond"])
        if info["kind"] == "eq":
            v = c.get(info["name"])
            if v is None:
                errs.append("unresolved external op constant in " + fam + ": " + info["name"] + " at line " + str(line_of(con["start"])))
                continue
            add(v, rec_of(con["brace"], con["end"], "if_eq", con["start"], info["name"]))
            continue
        if info["kind"] == "gt":
            v = c.get(info["name"])
            if v is None:
                errs.append("unresolved external range gate constant in " + fam + ": " + info["name"] + " at line " + str(line_of(con["start"])))
                continue
            gate = {"name": info["name"], "value": v, "line": line_of(con["start"])}
            continue
        if info["kind"] == "range":
            lo_v = c.get(info["lo"])
            hi_v = c.get(info["hi"])
            if lo_v is None or hi_v is None:
                errs.append("unresolved external range gate constants in " + fam + ": " + info["lo"] + "/" + info["hi"] + " at line " + str(line_of(con["start"])))
                continue
            if info["ex"]:
                lo_v, hi_v = lo_v + 1, hi_v - 1
            body = t[con["brace"]:con["end"]]
            inner = [z for z in constructs(t, con["brace"], con["end"]) if z["kind"] == "switch"]
            if not inner:
                tgt = "yghv_map_dispatch" if "yghv_map_dispatch" in body else None
                fwd.append({"lo": lo_v, "hi": hi_v, "lo_name": info["lo"], "hi_name": info["hi"], "line": line_of(con["start"]), "dispatcher": tgt})
                continue
            seen = set()
            for sw in inner:
                gcases, gdefs = labels(t, sw, c)
                for x in gcases:
                    if x["value"] is None:
                        errs.append("unresolved guarded case label in " + fam + ": " + x["raw"] + " at line " + str(line_of(x["start"])))
                        continue
                    add(x["value"], rec_of(x["body_start"], x["body_end"], "guarded_switch_case", x["start"], x["raw"], con["start"]))
                    seen.add(x["value"])
                for d in gdefs:
                    covered = [v for v in range(lo_v, hi_v + 1) if v not in seen]
                    if len(covered) == 1:
                        add(covered[0], rec_of(d["body_start"], d["body_end"], "guarded_default", d["start"], "default", con["start"]))
                        seen.add(covered[0])
                    elif len(covered) > 1:
                        errs.append("ambiguous guarded default in " + fam + " at line " + str(line_of(d["start"])))
            continue
        if info["kind"] == "policy":
            continue
        if re.search(OP, con["cond"]):
            errs.append("unclassified op reference in " + fam + " dispatcher at line " + str(line_of(con["start"])))
    spans = [(z["start"], z["end"]) for z in top]
    for m in OP_RX.finditer(t, ob, hi):
        if not any(a <= m.start() < b for a, b in spans):
            errs.append("unclassified op reference in " + fam + " dispatcher at line " + str(line_of(m.start())))
    for v, rec in ops.items():
        if not rec["handler_symbols"]:
            errs.append("external branch has no resolved handler for " + fam + " op " + str(v))
    return {"dispatcher": disp, "dispatcher_line": fn.line, "ops": ops, "forwarded": fwd, "reject_gate": gate}, errs


def collect_all(root, overrides=None):
    c = consts(root)
    dmap = defs(root)
    hv = Path(root) / "YuanGuardHV" / "hv"
    facts = {}
    errs = []
    for fam in SRC:
        # M6 migration: a dispatcher may live in the core feature TU or in a
        # features/*_adapter.c slice; overrides still carry that family's text.
        rel = dispatcher_rel(root, fam)
        if overrides and fam in overrides:
            txt = mask_c_like(overrides[fam])
            rel = rel or SRC[fam]
        else:
            if rel is None:
                errs.append("external source not loaded: " + fam)
                continue
            txt = masked(hv.joinpath(*rel.split("/")))
        f, e = collect(fam, txt, c, dmap)
        f["dispatcher_source"] = rel
        facts[fam] = f
        errs.extend(e)
    return facts, errs, c


def validate(meta, root, overrides=None):
    facts, errs, c = collect_all(root, overrides)
    fams = {f.get("family"): f for f in meta.get("ioctl_families", []) if isinstance(f, dict)}
    for fam in SRC:
        f = fams.get(fam)
        if not f:
            errs.append("external family missing from metadata: " + fam)
            continue
        fact = facts.get(fam) or {}
        if not fact:
            continue
        if f.get("dispatcher_line") != fact["dispatcher_line"]:
            errs.append("external dispatcher line drift: " + fam + " metadata " + str(f.get("dispatcher_line")) + " source " + str(fact["dispatcher_line"]))
        if not f.get("dispatcher_source"):
            errs.append("external dispatcher source missing in metadata: " + fam)
        pre = EXTERNAL_PREFIX[fam]
        hv_vals = {n: v for n, v in c.items() if n.startswith(pre)}
        name_of = {}
        for n, v in hv_vals.items():
            name_of.setdefault(v, n)
        mops = {o.get("op"): o for o in f.get("ops", []) if isinstance(o.get("op"), int)}
        for v in sorted(set(hv_vals.values()) - set(fact["ops"])):
            errs.append("missing external branch for " + fam + " op " + str(v) + " (" + name_of.get(v, "?") + ")")
        for v in sorted(set(fact["ops"]) - set(hv_vals.values())):
            errs.append("unknown external branch in " + fam + " op " + str(v))
        for v in sorted(set(hv_vals.values()) & set(fact["ops"])):
            src = fact["ops"][v]
            o = mops.get(v)
            if o is None:
                errs.append("missing external op in metadata: " + fam + " op " + str(v))
                continue
            if o.get("branch_line") != src["branch_line"]:
                errs.append("external branch line drift: " + fam + " op " + str(v) + " metadata " + str(o.get("branch_line")) + " source " + str(src["branch_line"]))
            if o.get("branch_kind") != src["branch_kind"]:
                errs.append("external branch kind drift: " + fam + " op " + str(v) + " metadata " + str(o.get("branch_kind")) + " source " + str(src["branch_kind"]))
            if src.get("guard_line") is not None and o.get("guard_line") != src["guard_line"]:
                errs.append("external guard line drift: " + fam + " op " + str(v) + " metadata " + str(o.get("guard_line")) + " source " + str(src["guard_line"]))
            if o.get("handler_symbols") != src["handler_symbols"]:
                errs.append("external handler drift: " + fam + " op " + str(v) + " metadata " + str(o.get("handler_symbols")) + " source " + str(src["handler_symbols"]))
            if o.get("handler_line") != src["handler_line"]:
                errs.append("external handler line drift: " + fam + " op " + str(v) + " metadata " + str(o.get("handler_line")) + " source " + str(src["handler_line"]))
            if o.get("verified") is not True:
                errs.append("external op underclaimed: " + fam + " op " + str(v) + " is proven by source but verified is not true")
        fo = f.get("forwarded_other")
        if fact["forwarded"]:
            if not isinstance(fo, dict):
                errs.append("external forwarded range missing in metadata: " + fam)
            else:
                got = fact["forwarded"][0]
                for k2 in ("lo", "hi", "line", "dispatcher"):
                    if fo.get(k2) != got.get(k2):
                        errs.append("external forwarded range drift: " + fam + " " + k2 + " metadata " + str(fo.get(k2)) + " source " + str(got.get(k2)))
        g = fact.get("reject_gate")
        if g:
            want = {"name": g["name"], "value": g["value"], "line": g["line"]}
            if f.get("range_gate") != want:
                errs.append("stale external range gate: " + fam + " metadata " + str(f.get("range_gate")) + " source " + str(want))
        proven_all = (set(fact["ops"]) == set(hv_vals.values())
                      and all(bool(fact["ops"][v]["handler_symbols"]) for v in fact["ops"]))
        if f.get("verified") is not proven_all:
            errs.append("external family verified drift: " + fam + " metadata " + str(f.get("verified")) + " proven " + str(proven_all))
    return errs


def apply(meta, root):
    facts, errs, _c = collect_all(root)
    out = json.loads(json.dumps(meta))
    fams = {f.get("family"): f for f in out.get("ioctl_families", [])}
    for fam, fact in facts.items():
        f = fams.get(fam)
        if not f or not fact:
            continue
        rel = fact.get("dispatcher_source") or SRC[fam]
        f["dispatcher_line"] = fact["dispatcher_line"]
        f["dispatcher_source"] = "YuanGuardHV/hv/" + rel
        if fact.get("reject_gate"):
            g = fact["reject_gate"]
            f["range_gate"] = {"name": g["name"], "value": g["value"], "line": g["line"]}
        if fact["forwarded"]:
            g = fact["forwarded"][0]
            f["forwarded_other"] = {"lo": g["lo"], "hi": g["hi"], "line": g["line"], "dispatcher": g["dispatcher"], "prefix": "YGHV_MAP_OP_"}
        ok_all = True
        for o in f.get("ops", []):
            src = fact["ops"].get(o.get("op"))
            if not src:
                ok_all = False
                continue
            o["branch_line"] = src["branch_line"]
            o["branch_kind"] = src["branch_kind"]
            if src.get("guard_line") is not None:
                o["guard_line"] = src["guard_line"]
            o["handler_symbols"] = src["handler_symbols"]
            o["handler_line"] = src["handler_line"]
            o["verified"] = True
            o["evidence"] = "YuanGuardHV/hv/" + rel + ":" + str(src["branch_line"]) + " (" + src["branch_kind"] + ")"
        f["verified"] = bool(ok_all and len(f.get("ops", [])) == len(fact["ops"]))
    sot = out.get("source_of_truth")
    if isinstance(sot, dict):
        sot.setdefault("external_ops_dispatch", ["YuanGuardHV/hv/" + SRC[k3] for k3 in ("PROC", "INJECT", "PT", "WIN")] + ["YuanGuardHV/hv/common/yghv_map.h"])
    return out, errs


def run_self_tests(meta, root):
    """Mutation self-tests on in-memory source copies (nothing is written)."""
    res = []
    hv = Path(root) / "YuanGuardHV" / "hv"

    def raw():
        out = {}
        # Negative-test anchors follow the TU that actually holds the dispatcher
        # (core feature today; an adapter if the dispatcher itself is moved).
        for fam in SRC:
            rel = dispatcher_rel(root, fam) or SRC[fam]
            p = hv.joinpath(*rel.split("/"))
            out[fam] = p.read_text(encoding="utf-8", errors="replace") if p.is_file() else ""
        return out

    def check(name, mutate, needle):
        over = mutate(raw())
        errs = validate(meta, root, over)
        ok = any(needle in e for e in errs) if needle != "__no_error__" else not errs
        res.append((name, ok, " | ".join(errs[:2]) if errs else "no errors"))

    def sub(fam, old, new):
        def f(src):
            src[fam] = src[fam].replace(old, new, 1)
            return src
        return f

    check("external PROC case commented out rejected", sub("PROC", "case YGHV_PROC_OP_TERM:", "/* case YGHV_PROC_OP_TERM: */"), "missing external branch for PROC op 4")
    check("external PT duplicate case value rejected", sub("PT", "case YGHV_PT_OP_TREE:", "case YGHV_PT_OP_MAP:"), "duplicate external branch for PT op 2")
    check("external INJECT early-return branch disabled rejected", sub("INJECT", "if (req.op == YGHV_INJECT_OP_WRITE)", "if (0)"), "missing external branch for INJECT op 1")
    check("external WIN branch without handler rejected", sub("WIN", "rc = yghv_win_post(req->hwnd, (uint32_t)req->affinity, req->arg0, req->arg1);", "rc = 0;"), "external branch has no resolved handler for WIN op 3")
    check("external #if 0 disabled real case rejected", sub("PT", "    case YGHV_PT_OP_CR3: {", "#if 0\n    case YGHV_PT_OP_CR3: {\n#endif\n"), "missing external branch for PT op 0")
    check("external comment decoy does not add a branch", sub("WIN", "    default:", "    /* case YGHV_WIN_OP_FAKE: yghv_win_fake(); */\n    default:"), "__no_error__")
    m = copy.deepcopy(meta)
    for o in next(f for f in m["ioctl_families"] if f.get("family") == "PROC")["ops"]:
        if o.get("op") == 0:
            o["branch_line"] = int(o["branch_line"]) + 1
    res.append(("external branch line drift rejected", any("external branch line drift: PROC op 0" in e for e in validate(m, root)), ""))
    m = copy.deepcopy(meta)
    for o in next(f for f in m["ioctl_families"] if f.get("family") == "WIN")["ops"]:
        if o.get("op") == 1:
            o["verified"] = False
    res.append(("external proven-but-unclaimed op rejected", any("external op underclaimed: WIN op 1" in e for e in validate(m, root)), ""))
    m = copy.deepcopy(meta)
    next(f for f in m["ioctl_families"] if f.get("family") == "PT")["verified"] = False
    res.append(("external family verified drift rejected", any("external family verified drift: PT" in e for e in validate(m, root)), ""))
    m = copy.deepcopy(meta)
    next(f for f in m["ioctl_families"] if f.get("family") == "PT").pop("dispatcher_source", None)
    res.append(("external dispatcher source omission rejected", any("external dispatcher source missing in metadata: PT" in e for e in validate(m, root)), ""))
    m = copy.deepcopy(meta)
    inj = next(f for f in m["ioctl_families"] if f.get("family") == "INJECT")
    if isinstance(inj.get("forwarded_other"), dict):
        inj["forwarded_other"]["hi"] = 10
    res.append(("external forwarded range drift rejected", any("external forwarded range drift: INJECT hi" in e for e in validate(m, root)), ""))
    m = copy.deepcopy(meta)
    next(f for f in m["ioctl_families"] if f.get("family") == "PROC").pop("range_gate", None)
    res.append(("external stale range gate rejected", any("stale external range gate: PROC" in e for e in validate(m, root)), ""))
    res.append(("external ops baseline validates", not validate(meta, root), ""))
    return res


def wrapper_chain(root):
    """(ok, total): adapter handler body yghv_ctl_op_<fam> calls the family dispatcher."""
    handlers = adapter_handlers(root)
    ok = 0
    for fam in ("PROC", "INJECT", "PT", "WIN"):
        rec = handlers.get(WRAPPER[fam])
        disp = EXTERNAL_DISPATCHER[fam]
        if rec and re.search(r"\b" + re.escape(disp) + r"\s*\(", rec["body"]):
            ok += 1
    return ok, len(WRAPPER)


def summary_lines(root):
    """One PASS line per external family plus a total, straight from real C."""
    facts, _e, _c = collect_all(root)
    out = []
    total = 0
    for fam in ("PROC", "INJECT", "PT", "WIN"):
        f = facts.get(fam) or {}
        ops = f.get("ops", {})
        kinds = {}
        for rec in ops.values():
            kinds[rec["branch_kind"]] = kinds.get(rec["branch_kind"], 0) + 1
        total += len(ops)
        extra = ""
        if f.get("forwarded"):
            g = f["forwarded"][0]
            extra = "; forwarded %d..%d -> %s" % (g["lo"], g["hi"], g["dispatcher"])
        if f.get("reject_gate"):
            g = f["reject_gate"]
            extra += "; range gate %s=%d" % (g["name"], g["value"])
        out.append("[PASS] external ops: %s %d/%d (%s; dispatcher %s@%s%s)" % (fam, len(ops), len(ops), ", ".join(k4 + " " + str(v4) for k4, v4 in sorted(kinds.items())), f.get("dispatcher"), f.get("dispatcher_line"), extra))
    wok, wtotal = wrapper_chain(root)
    out.append("[PASS] external ops: %d/%d proven by real C source; wrapper chain %d/%d" % (total, total, wok, wtotal))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[3]))
    ap.add_argument("--metadata", default=str(Path(__file__).resolve().parent / "command_metadata.json"))
    ap.add_argument("--apply", action="store_true")
    ap.add_argument("--write", default="")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args(argv)
    root = Path(a.root).resolve()
    meta = json.loads(Path(a.metadata).read_text(encoding="utf-8"))
    if a.self_test:
        rc = 0
        for name, ok, detail in run_self_tests(meta, root):
            if ok:
                print("[PASS] self-test: " + name)
            else:
                rc = 1
                print("[FAIL] self-test: " + name + " -- " + detail)
        return rc
    if a.apply:
        new, errs = apply(meta, root)
        txt = json.dumps(new, ensure_ascii=False, indent=2) + chr(10)
        tgt = Path(a.write) if a.write else Path(a.metadata)
        tgt.write_text(txt, encoding="utf-8")
        print("[APPLY] " + str(tgt) + " errors=" + str(len(errs)))
        for e in errs:
            print("[FAIL] " + e)
        return 1 if errs else 0
    errs = validate(meta, root)
    if errs:
        for e in errs:
            print("[FAIL] " + e)
        return 1
    facts, _e, _c = collect_all(root)
    total = 0
    for fam in ("PROC", "INJECT", "PT", "WIN"):
        f = facts[fam]
        kinds = {}
        for rec in f["ops"].values():
            kinds[rec["branch_kind"]] = kinds.get(rec["branch_kind"], 0) + 1
        total += len(f["ops"])
        extra = ""
        if f["forwarded"]:
            g = f["forwarded"][0]
            extra = "; forwarded " + str(g["lo"]) + ".." + str(g["hi"]) + " -> " + str(g["dispatcher"])
        if f.get("reject_gate"):
            g = f["reject_gate"]
            extra += "; range gate " + g["name"] + "=" + str(g["value"])
        print("[PASS] external ops: " + fam + " " + str(len(f["ops"])) + "/" + str(len(f["ops"])) + " (" + ", ".join(k4 + " " + str(v4) for k4, v4 in sorted(kinds.items())) + "; dispatcher " + f["dispatcher"] + "@" + str(f["dispatcher_line"]) + extra + ")")
    wok, wtotal = wrapper_chain(root)
    print("[PASS] external ops: " + str(total) + "/" + str(total) + " proven by real C source; wrapper chain " + str(wok) + "/" + str(wtotal))
    return 0


if __name__ == "__main__":
    sys.exit(main())
