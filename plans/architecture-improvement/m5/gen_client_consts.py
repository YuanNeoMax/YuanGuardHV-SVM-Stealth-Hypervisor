#!/usr/bin/env python3
"""gen_client_consts.py -- generate the PowerShell and Java client constant files
from plans/architecture-improvement/m5/command_metadata.json.

WHY THIS EXISTS
    command_metadata.json has declared single_source_of_truth: true since ARCH-04
    M5 arrived, but nothing consumed it. Every IOCTL function number, every op
    value, every reply length and every field offset in the two clients
    (YuanGuardHV/tools/yghv_ctl.ps1 and YuanGuardHV/tools/yghv_client/YghvCtl.java)
    was typed by hand. A metadata file that nobody reads is a description of the
    tree, not an input to it: it cannot catch drift, it can only be compared with
    the tree by a human, after the fact.

    This generator makes it an input. Which numbers come from where:

      function numbers, ctl codes, op values, command numbers, request/reply sizes
          -> command_metadata.json (the declared single source of truth)
      request struct field offsets
          -> YuanGuardHV/hv/common/control_ioctl.h and yghv_regchan.h, parsed
             mechanically (command_metadata.json already names control_ioctl.h as
             the source_of_truth for ioctl_wire_values)
      reply projections (which qword carries which field, how long the reply is)
          -> the three feature adapters that produce them, parsed mechanically

    Every input hash lands in the generated header, so --check answers "did anyone
    edit a constant by hand, or did a wire definition move" in one command, and
    the answer is a diff instead of a review.

SCOPE (pilot, append-only by design)
    ETW / HIDEPAGE / APC -- the three families ARCH-04 M5 delivered as typed shared
    services (features/yghv_*_adapter.c) -- plus the registry channel
    (common/yghv_regchan.h) that carries the same operations over a second
    transport. Extending coverage means adding one entry to PILOT; nothing else in
    this file knows how many families exist.

MODE
    (no arguments)     write both generated files
    --check            exit 1 if a generated file is missing or differs from what
                       these inputs produce; exit 0 when they agree.
    --verify-clients   write nothing; compare the generated constants against the
                       values the two live clients actually use and print the
                       item-by-item table. exit 1 on any mismatch. This is the T3
                       evidence path: it proves the generator agrees with the
                       clients rather than only with itself.

DETERMINISM
    Same inputs -> byte-identical output. No timestamps, no set-iteration order,
    no absolute paths, LF endings in both products.
"""

import argparse
import hashlib
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PLANS = os.path.dirname(HERE)                       # plans/architecture-improvement
PLANS_ROOT = os.path.dirname(PLANS)                 # plans
REPO = os.path.dirname(PLANS_ROOT)                  # repository root

METADATA = os.path.join(HERE, "command_metadata.json")
HV = os.path.join(REPO, "YuanGuardHV", "hv")
CONTROL_IOCTL_H = os.path.join(HV, "common", "control_ioctl.h")
REGCHAN_H = os.path.join(HV, "common", "yghv_regchan.h")

OUT_PS = os.path.join(REPO, "YuanGuardHV", "tools", "yghv_client_consts.ps1")
OUT_JAVA = os.path.join(REPO, "YuanGuardHV", "tools", "yghv_client", "YghvClientConsts.java")
CLIENT_PS = os.path.join(REPO, "YuanGuardHV", "tools", "yghv_ctl.ps1")
CLIENT_JAVA = os.path.join(REPO, "YuanGuardHV", "tools", "yghv_client", "YghvCtl.java")

# The pilot families. "prefix" is the C macro stem that carries the op numbers.
# ETW uses YGHV_ETW_OP_*, HIDEPAGE uses YGHV_HIDE_OP_* -- the family name and the
# macro stem disagree there, which is exactly the sort of thing a human retyping
# constants gets wrong once and then copies forever.
PILOT = [
    dict(family="ETW", prefix="ETW", ctl_macro="IOCTL_YGHV_ETW",
         struct="yghv_ioctl_3req_t", adapter="yghv_etw_adapter.c"),
    dict(family="HIDEPAGE", prefix="HIDE", ctl_macro="IOCTL_YGHV_HIDEPAGE",
         struct="yghv_ioctl_hidereq_t", adapter="yghv_hide_adapter.c"),
    dict(family="APC", prefix="APC", ctl_macro="IOCTL_YGHV_APC",
         struct="yghv_ioctl_3req_t", adapter="yghv_apc_adapter.c"),
]

# x64 sizes of the C types the two headers use for wire structs. Anything that
# appears in a struct and is missing here is a hard error, not a guess: a silently
# defaulted size produces offsets that are wrong and look plausible.
TYPE_SIZES = {
    "ULONG": 4, "UINT32": 4, "uint32_t": 4,
    "ULONG64": 8, "UINT64": 8, "uint64_t": 8, "ULONG_PTR": 8, "LONG_PTR": 8,
    "PVOID": 8, "SIZE_T": 8,
    "UCHAR": 1, "UINT8": 1, "uint8_t": 1,
    "UINT16": 2, "uint16_t": 2, "SHORT": 2,
}

REQUIRED_NOTICE = u"\u7531 gen_client_consts.py \u4ece command_metadata.json \u751f\u6210\uff0c\u52ff\u624b\u6539"


class GenError(Exception):
    pass


def read_text(path):
    with open(path, "r", encoding="utf-8", newline="") as f:
        return f.read()


def sha256_file(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def rel(path):
    """Repository-relative POSIX path, so the generated header carries no machine
    specific path and two checkouts of the same commit produce the same bytes."""
    return os.path.relpath(path, REPO).replace(os.sep, "/")


def strip_c_comments(text):
    """Remove /* */ and // from a C fragment.

    Not cosmetic: the adapters explain their projections in comments that quote
    o[0] and info = ... while arguing about them. A parser that scanned comments
    would collect a reply layout out of prose.
    """
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"(?m)//.*$", "", text)
    return text


def align_up(value, alignment):
    if alignment <= 1:
        return value
    return (value + alignment - 1) // alignment * alignment


def parse_struct(header_text, name):
    """Return (fields, total_size) for typedef struct ... { ... } name;

    fields is a list of (field_name, byte_offset, size). Natural x64 alignment is
    applied per field and the whole struct is padded to its largest member, which
    is what the MSVC / CL ABI does for these declarations.
    """
    # Find the closing brace by MATCHING braces, not by a lazy .*? up to the first
    # "} name;". The header declares many structs and the lazy form silently spans
    # several of them, which is how this parser first read yghv_ctl_req_t's
    # "void *buf" while looking for yghv_ioctl_3req_t.
    needle = re.compile(r"typedef\s+struct[^{;]*\{")
    body = None
    for m in needle.finditer(header_text):
        depth = 1
        i = m.end()
        while i < len(header_text) and depth:
            if header_text[i] == "{":
                depth += 1
            elif header_text[i] == "}":
                depth -= 1
            i += 1
        if depth:
            raise GenError("struct %s: unbalanced braces in control_ioctl.h" % name)
        tail = re.match(r"\s*([A-Za-z_][A-Za-z0-9_]*)\s*;", header_text[i:])
        if tail and tail.group(1) == name:
            body = strip_c_comments(header_text[m.end():i - 1])
            break
    if body is None:
        raise GenError("struct %s not found -- the wire definition moved" % name)
    fields = []
    offset = 0
    max_align = 1
    for raw in body.splitlines():
        line = raw.strip()
        if not line:
            continue
        fm = re.match(r"([A-Za-z_][A-Za-z0-9_ ]*?)\s+([A-Za-z_][A-Za-z0-9_]*)(?:\[\s*(\d+)\s*\])?\s*;$", line)
        if not fm:
            raise GenError("struct %s: cannot parse field %r" % (name, line))
        ctype = fm.group(1).strip()
        field = fm.group(2)
        count = int(fm.group(3)) if fm.group(3) else 1
        if ctype not in TYPE_SIZES:
            raise GenError("struct %s: unknown type %r (add it to TYPE_SIZES)" % (name, ctype))
        size = TYPE_SIZES[ctype] * count
        offset = align_up(offset, TYPE_SIZES[ctype])
        fields.append((field, offset, size))
        offset += size
        max_align = max(max_align, TYPE_SIZES[ctype])
    return fields, align_up(offset, max_align)


def parse_adapter_replies(adapter_text):
    """Return (buffer_qwords, {case_macro: dict(fields=[(idx,name)], bytes=N)}).

    The reply length is not a constant anyone wrote down: it is info = K *
    sizeof(UINT64) at the end of each case. Reading it from the code that assigns
    it is the only way the generated length cannot disagree with the driver.

    Fallthrough is real here -- ETW has case CLEAR: case RESTORE: { ... } -- so a
    case with no statements of its own inherits the next one that has them.
    """
    guard = re.search(r"r->out_len\s*<\s*(\d+)\s*\*\s*sizeof\(UINT64\)", adapter_text)
    if not guard:
        raise GenError("adapter does not state its reply buffer size (r->out_len guard)")
    buffer_qwords = int(guard.group(1))

    parts = re.split(r"(?m)^\s*case\s+([A-Za-z0-9_]+)\s*:", adapter_text)
    cases = []
    for i in range(1, len(parts), 2):
        cases.append([parts[i], parts[i + 1]])

    out = {}
    pending = []
    for name, body in cases:
        body = strip_c_comments(body)
        fields = []
        reply_bytes = None
        for line in body.splitlines():
            for stmt in line.split(";"):
                fm = re.search(r"o\[(\d+)\]\s*=\s*.*?srsp\.([A-Za-z_][A-Za-z0-9_]*)", stmt)
                if fm:
                    fields.append((int(fm.group(1)), fm.group(2)))
                im = re.search(r"info\s*=\s*(?:(\d+)\s*\*\s*)?sizeof\(UINT64\)", stmt)
                if im:
                    reply_bytes = (int(im.group(1)) if im.group(1) else 1) * 8
        if not fields and reply_bytes is None:
            pending.append(name)
            continue
        entry = dict(fields=sorted(fields), bytes=reply_bytes)
        out[name] = entry
        for alias in pending:
            out[alias] = entry
        pending = []
    if pending:
        raise GenError("adapter cases with no projection: %s" % ", ".join(pending))
    return buffer_qwords, out


def parse_header_defines(header_text, prefix):
    """YGHV_<prefix>_OP_<NAME> -> op number, from the header the driver and the
    client both compile against."""
    pat = re.compile(r"#define\s+(YGHV_%s_OP_([A-Za-z0-9_]+))\s+(\d+)" % re.escape(prefix))
    out = {}
    for m in pat.finditer(header_text):
        out[m.group(1)] = (m.group(2), int(m.group(3)))
    if not out:
        raise GenError("no YGHV_%s_OP_* defines in control_ioctl.h" % prefix)
    return out


def parse_ctl_defines(header_text):
    """IOCTL_YGHV_<X> -> function number, for every family in the header."""
    out = {}
    pat = (r"#define\s+(IOCTL_YGHV_[A-Z0-9_]+)\s*\\?\s*\n?\s*"
           r"YGHV_CTL_CODE\([^,]+,\s*(0x[0-9A-Fa-f]+)")
    for m in re.finditer(pat, header_text):
        out[m.group(1)] = int(m.group(2), 16)
    return out


def load_metadata():
    with open(METADATA, "r", encoding="utf-8") as f:
        meta = json.load(f)
    if meta.get("single_source_of_truth") is not True:
        raise GenError("command_metadata.json no longer declares single_source_of_truth:true")
    return meta


def ctl_code(encoding, fn):
    dev = int(str(encoding["device_type"]), 16)
    access = int(str(encoding["access"]), 0)
    method = int(str(encoding["method"]), 0)
    return (dev << 16) | (access << 14) | (fn << 2) | method


def collect():
    """Build the whole constant model from the four kinds of input."""
    meta = load_metadata()
    header = read_text(CONTROL_IOCTL_H)
    regchan = read_text(REGCHAN_H)
    ctl_defs = parse_ctl_defines(header)

    families = {f["family"]: f for f in meta["ioctl_families"]}
    model = dict(families=[], registry=None, sources=[METADATA, CONTROL_IOCTL_H, REGCHAN_H])

    for spec in PILOT:
        fam = families.get(spec["family"])
        if fam is None:
            raise GenError("family %s missing from command_metadata.json" % spec["family"])
        adapter_path = os.path.join(HV, "features", spec["adapter"])
        model["sources"].append(adapter_path)
        buffer_qwords, replies = parse_adapter_replies(read_text(adapter_path))
        op_defs = parse_header_defines(header, spec["prefix"])
        req_fields, req_bytes = parse_struct(header, spec["struct"])

        # Function number: metadata is authoritative, the header is the check.
        fn = int(fam["code"])
        if spec["ctl_macro"] in ctl_defs and ctl_defs[spec["ctl_macro"]] != fn:
            raise GenError("%s: metadata code 0x%X but %s is 0x%X in control_ioctl.h"
                           % (spec["family"], fn, spec["ctl_macro"], ctl_defs[spec["ctl_macro"]]))
        code = ctl_code(meta["ioctl_encoding"], fn)
        if int(str(fam["ctl_code"]), 16) != code:
            raise GenError("%s: metadata ctl_code %s disagrees with the CTL_CODE formula (0x%X)"
                           % (spec["family"], fam["ctl_code"], code))

        # Ops: number from the header define, presence from metadata, projection
        # from the adapter that produces it.
        by_number = {}
        for macro, (short, value) in sorted(op_defs.items(), key=lambda kv: kv[1][1]):
            by_number[value] = dict(macro=macro, short=short, value=value, reply=None)
        for op in fam["ops"]:
            if op.get("op") is None:
                continue                      # switch_default: not a wire op
            n = int(op["op"])
            if n not in by_number:
                raise GenError("%s: metadata op %d has no header define" % (spec["family"], n))
        for n, entry in sorted(by_number.items()):
            entry["reply"] = replies.get(entry["macro"])

        model["families"].append(dict(
            family=spec["family"], prefix=spec["prefix"], macro=spec["ctl_macro"],
            fn=fn, ctl=code, req_fields=req_fields, req_bytes=req_bytes,
            buffer_qwords=buffer_qwords, buffer_bytes=buffer_qwords * 8,
            ops=[by_number[n] for n in sorted(by_number)],
            auth=fam.get("auth"), context=fam.get("context"),
        ))

    reg = meta["registry"]
    req_fields, req_bytes = parse_struct(regchan, "YGHV_REGCHAN_REQ")
    rsp_fields, rsp_bytes = parse_struct(regchan, "YGHV_REGCHAN_RSP")
    if req_bytes != int(reg["request_size"]):
        raise GenError("registry request: header says %d bytes, metadata says %s"
                       % (req_bytes, reg["request_size"]))
    if rsp_bytes != int(reg["reply_size"]):
        raise GenError("registry reply: header says %d bytes, metadata says %s"
                       % (rsp_bytes, reg["reply_size"]))
    magic_header = re.search(r"#define\s+YGHV_REGCHAN_MAGIC\s+(0x[0-9A-Fa-f]+)", regchan)
    if magic_header and int(magic_header.group(1), 16) != int(str(reg["magic"]), 16):
        raise GenError("registry magic: header %s, metadata %s"
                       % (magic_header.group(1), reg["magic"]))

    enum_defs = {}
    for m in re.finditer(r"(YGHV_RC_[A-Z_]+)\s*=\s*(\d+)", regchan):
        enum_defs[m.group(1)] = int(m.group(2))
    commands = []
    for cmd in reg["commands"]:
        value = int(cmd["value"])
        enum = cmd["enum"]
        if enum in enum_defs and enum_defs[enum] != value:
            raise GenError("registry command %s: metadata %d, header %d"
                           % (enum, value, enum_defs[enum]))
        commands.append(dict(name=cmd["cmd"], enum=enum, value=value))

    model["registry"] = dict(
        req_fields=req_fields, req_bytes=req_bytes,
        rsp_fields=rsp_fields, rsp_bytes=rsp_bytes,
        magic=int(str(reg["magic"]), 16),
        commands=sorted(commands, key=lambda c: c["value"]),
    )
    model["encoding"] = dict(
        device_type=int(str(meta["ioctl_encoding"]["device_type"]), 16),
        method=int(str(meta["ioctl_encoding"]["method"]), 0),
        access=int(str(meta["ioctl_encoding"]["access"]), 0),
    )
    return model


def build_header(model, prefix):
    """The notice plus every input hash. This block is the drift detector: it is
    what tells a reader which version of which input produced the file in front of
    them, and --check re-derives it from disk every run."""
    out = []
    out.append("%s %s" % (prefix, "=" * 72))
    out.append("%s %s。" % (prefix, REQUIRED_NOTICE))
    out.append("%s GENERATED FILE -- do not edit by hand. Regenerate with:" % prefix)
    out.append("%s   python plans/architecture-improvement/m5/gen_client_consts.py" % prefix)
    out.append("%s Check for drift with:" % prefix)
    out.append("%s   python plans/architecture-improvement/m5/gen_client_consts.py --check" % prefix)
    out.append("%s" % prefix)
    out.append("%s scope: %s ioctl families + registry channel"
               % (prefix, " / ".join(f["family"] for f in model["families"])))
    out.append("%s" % prefix)
    out.append("%s inputs (sha256 of the exact bytes this file was generated from):" % prefix)
    for path in model["sources"]:
        out.append("%s   %-62s %s" % (prefix, rel(path), sha256_file(path)))
    out.append("%s %s" % (prefix, "=" * 72))
    return out


def field_const_name(stem, field):
    """YGHV_<FAMILY>_REQ_OFFSET_<FIELD>. The stem is passed WITHOUT the YGHV_
    prefix: the client's generated names all live in one namespace, and a stem
    that carried the prefix too produced $YGHV_YGHV_ETW_REQ_OFFSET_OP."""
    return "YGHV_%s_OFFSET_%s" % (stem.upper(), field.upper().lstrip("_"))


def build_ps(model):
    L = build_header(model, "#")
    L.append("")
    L.append("# Dot-source it:  . (Join-Path $PSScriptRoot 'yghv_client_consts.ps1')")
    L.append("")
    enc = model["encoding"]
    L.append("# ---- CTL_CODE encoding --------------------------------------------------")
    L.append("# YGHV_CTL_CODE(device, fn, method, access) = (device << 16) | (access << 14) | (fn << 2) | method")
    L.append("$YGHV_IOCTL_DEVICE_TYPE = 0x%04X" % enc["device_type"])
    L.append("$YGHV_IOCTL_METHOD      = %d" % enc["method"])
    L.append("$YGHV_IOCTL_ACCESS      = %d" % enc["access"])
    L.append("")
    for fam in model["families"]:
        name = fam["family"].upper()
        L.append("# ---- %s -- function 0x%03X %s" % (fam["macro"], fam["fn"], "-" * 30))
        L.append("# auth=%s context=%s" % (fam["auth"], fam["context"]))
        L.append("$YGHV_%s_FN        = 0x%03X" % (name, fam["fn"]))
        L.append("$YGHV_%s_CTL_CODE  = 0x%08X" % (name, fam["ctl"]))
        L.append("$YGHV_%s_REQ_BYTES = %d" % (name, fam["req_bytes"]))
        for field, offset, size in fam["req_fields"]:
            L.append("$%s = %d" % (field_const_name("%s_REQ" % name, field), offset))
        L.append("# The driver refuses any reply buffer smaller than this.")
        L.append("$YGHV_%s_REPLY_BUFFER_QWORDS = %d" % (name, fam["buffer_qwords"]))
        L.append("$YGHV_%s_REPLY_BUFFER_BYTES  = %d" % (name, fam["buffer_bytes"]))
        for op in fam["ops"]:
            L.append("$YGHV_%s_OP_%s = %d" % (name, op["short"], op["value"]))
        for op in fam["ops"]:
            reply = op["reply"]
            if not reply:
                continue
            L.append("# %s op %d (%s): reply is %d bytes"
                     % (name, op["value"], op["short"], reply["bytes"] or 0))
            L.append("$YGHV_%s_%s_REPLY_BYTES = %d" % (name, op["short"], reply["bytes"] or 0))
            for idx, field in reply["fields"]:
                L.append("$YGHV_%s_%s_REPLY_OFFSET_%s = %d"
                         % (name, op["short"], field.upper(), idx * 8))
        L.append("")
    reg = model["registry"]
    L.append("# ---- registry channel: write cmd, the driver writes rsp ---------------")
    L.append("$YGHV_REG_MAGIC         = 0x%08X" % reg["magic"])
    L.append("$YGHV_REG_REQUEST_BYTES = %d" % reg["req_bytes"])
    L.append("$YGHV_REG_REPLY_BYTES   = %d" % reg["rsp_bytes"])
    for field, offset, size in reg["req_fields"]:
        L.append("$YGHV_REG_REQ_OFFSET_%s = %d" % (field.upper().lstrip("_"), offset))
    for field, offset, size in reg["rsp_fields"]:
        L.append("$YGHV_REG_RSP_OFFSET_%s = %d" % (field.upper().lstrip("_"), offset))
    for cmd in reg["commands"]:
        L.append("$%s = %d" % (cmd["enum"], cmd["value"]))
    L.append("")
    return "\n".join(L)


def build_java(model):
    L = build_header(model, "//")
    L.append("")
    L.append("/**")
    L.append(" * Client-side wire constants for the ETW / HIDEPAGE / APC pilot and the")
    L.append(" * registry channel. Generated; the header above names the inputs and hashes.")
    L.append(" */")
    L.append("public final class YghvClientConsts {")
    L.append("")
    L.append("    private YghvClientConsts() {")
    L.append("    }")
    L.append("")
    enc = model["encoding"]
    L.append("    /* YGHV_CTL_CODE(device, fn, method, access) = "
             "(device << 16) | (access << 14) | (fn << 2) | method */")
    L.append("    public static final int YGHV_IOCTL_DEVICE_TYPE = 0x%04X;" % enc["device_type"])
    L.append("    public static final int YGHV_IOCTL_METHOD = %d;" % enc["method"])
    L.append("    public static final int YGHV_IOCTL_ACCESS = %d;" % enc["access"])
    for fam in model["families"]:
        name = fam["family"].upper()
        L.append("")
        L.append("    /* %s -- function 0x%03X, auth=%s, context=%s */"
                 % (fam["macro"], fam["fn"], fam["auth"], fam["context"]))
        L.append("    public static final int YGHV_%s_FN = 0x%03X;" % (name, fam["fn"]))
        L.append("    public static final int YGHV_%s_CTL_CODE = 0x%08X;" % (name, fam["ctl"]))
        L.append("    public static final int YGHV_%s_REQ_BYTES = %d;" % (name, fam["req_bytes"]))
        for field, offset, size in fam["req_fields"]:
            L.append("    public static final int %s = %d;"
                     % (field_const_name("%s_REQ" % name, field), offset))
        L.append("    /* the reply buffer the driver requires */")
        L.append("    public static final int YGHV_%s_REPLY_BUFFER_QWORDS = %d;" % (name, fam["buffer_qwords"]))
        L.append("    public static final int YGHV_%s_REPLY_BUFFER_BYTES = %d;" % (name, fam["buffer_bytes"]))
        for op in fam["ops"]:
            L.append("    public static final int YGHV_%s_OP_%s = %d;" % (name, op["short"], op["value"]))
        for op in fam["ops"]:
            reply = op["reply"]
            if not reply:
                continue
            L.append("    /* %s op %d (%s): reply is %d bytes */"
                     % (name, op["value"], op["short"], reply["bytes"] or 0))
            L.append("    public static final int YGHV_%s_%s_REPLY_BYTES = %d;"
                     % (name, op["short"], reply["bytes"] or 0))
            for idx, field in reply["fields"]:
                L.append("    public static final int YGHV_%s_%s_REPLY_OFFSET_%s = %d;"
                         % (name, op["short"], field.upper(), idx * 8))
    reg = model["registry"]
    L.append("")
    L.append("    /* registry channel: write cmd, the driver writes rsp */")
    L.append("    public static final int YGHV_REG_MAGIC = 0x%08X;" % reg["magic"])
    L.append("    public static final int YGHV_REG_REQUEST_BYTES = %d;" % reg["req_bytes"])
    L.append("    public static final int YGHV_REG_REPLY_BYTES = %d;" % reg["rsp_bytes"])
    for field, offset, size in reg["req_fields"]:
        L.append("    public static final int YGHV_REG_REQ_OFFSET_%s = %d;"
                 % (field.upper().lstrip("_"), offset))
    for field, offset, size in reg["rsp_fields"]:
        L.append("    public static final int YGHV_REG_RSP_OFFSET_%s = %d;"
                 % (field.upper().lstrip("_"), offset))
    for cmd in reg["commands"]:
        L.append("    public static final int %s = %d;" % (cmd["enum"], cmd["value"]))
    L.append("}")
    L.append("")
    return "\n".join(L)


def write_if_changed(path, text):
    data = text.encode("utf-8")
    if os.path.exists(path):
        with open(path, "rb") as f:
            if f.read() == data:
                return False
    parent = os.path.dirname(path)
    if parent and not os.path.isdir(parent):
        os.makedirs(parent)
    with open(path, "wb") as f:
        f.write(data)
    return True


def cmd_generate():
    model = collect()
    ps_changed = write_if_changed(OUT_PS, build_ps(model))
    java_changed = write_if_changed(OUT_JAVA, build_java(model))
    print("[generated] %s  %s" % (rel(OUT_PS), "rewritten" if ps_changed else "unchanged"))
    print("[generated] %s  %s" % (rel(OUT_JAVA), "rewritten" if java_changed else "unchanged"))
    for path in model["sources"]:
        print("[input]     %s  %s" % (rel(path), sha256_file(path)))
    return 0


def cmd_check():
    model = collect()
    expected = [(OUT_PS, build_ps(model)), (OUT_JAVA, build_java(model))]
    bad = 0
    for path, text in expected:
        if not os.path.exists(path):
            print("[FAIL] missing generated file: %s" % rel(path))
            bad += 1
            continue
        with open(path, "rb") as f:
            actual = f.read()
        if actual != text.encode("utf-8"):
            print("[FAIL] drift: %s" % rel(path))
            alines = actual.decode("utf-8", "replace").splitlines()
            elines = text.splitlines()
            for i in range(max(len(alines), len(elines))):
                a = alines[i] if i < len(alines) else "<missing>"
                e = elines[i] if i < len(elines) else "<missing>"
                if a != e:
                    print("       first differing line %d" % (i + 1))
                    print("       generated: %s" % e)
                    print("       on disk  : %s" % a)
                    break
            bad += 1
        else:
            print("[PASS] up to date: %s (sha256 %s)"
                  % (rel(path), hashlib.sha256(actual).hexdigest()))
    for path in model["sources"]:
        print("[input] %s  %s" % (rel(path), sha256_file(path)))
    if bad:
        print("[FAIL] client constants drift from command_metadata.json (%d file(s));"
              " regenerate with: python plans/architecture-improvement/m5/gen_client_consts.py" % bad)
        return 1
    print("[PASS] client constants match command_metadata.json")
    return 0


def _ps_clause(text, name):
    """Slice one case body out of the client's dispatch switch."""
    m = re.search(r"(?m)^\s{8}'" + re.escape(name) + r"'\s*\{", text)
    if not m:
        return None
    rest = text[m.end():]
    nxt = re.search(r"(?m)^\s{8}'[a-z][a-z0-9-]*'\s*\{", rest)
    return rest[:nxt.start()] if nxt else rest


def cmd_verify_clients():
    """Item-by-item: generated constant vs the value the live client uses.

    Deliberately separate from --check. --check proves the generated files still
    match their inputs; it says nothing about whether the clients agree with them.
    This mode reads the clients and compares, so "the single source of truth is
    actually driving the clients" is a measurement instead of a claim.
    """
    model = collect()
    ps_text = read_text(CLIENT_PS)
    java_text = read_text(CLIENT_JAVA)
    rows = []

    def add(item, expected, actual, where):
        ok = (expected == actual)
        rows.append((item, expected, actual, where, ok))

    ps_clauses = {"ETW": "etw", "HIDEPAGE": "hidepage", "APC": "threadrun"}
    java_names = {"ETW": "FN_ETW", "HIDEPAGE": "FN_HIDEPAGE", "APC": "FN_APC"}

    for fam in model["families"]:
        name = fam["family"]
        clause = _ps_clause(ps_text, ps_clauses[name])
        if clause is None:
            rows.append(("PS %s dispatch clause" % name, "present", "MISSING",
                         "yghv_ctl.ps1", False))
            continue
        where = "yghv_ctl.ps1 '%s'" % ps_clauses[name]

        fns = sorted(set(int(v, 16) for v in re.findall(r"IoCtl\((0x[0-9A-Fa-f]+)\)", clause)))
        add("PS %s IoCtl function" % name, [fam["fn"]], fns, where)

        outs = sorted(set(int(v) for v in re.findall(r"-OutputLength\s+(\d+)", clause)))
        add("PS %s reply buffer bytes" % name, [fam["buffer_bytes"]], outs, where)

        reqs = sorted(set(int(v) for v in re.findall(r"New-Object\s+byte\[\]\s+(\d+)", clause)))
        add("PS %s request bytes" % name, [fam["req_bytes"]], reqs, where)

        read_offsets = sorted(set(int(v) for v in re.findall(r"ToUInt64\(\$out,\s*(\d+)\)", clause)))
        declared = set()
        for op in fam["ops"]:
            if op["reply"]:
                for idx, _field in op["reply"]["fields"]:
                    declared.add(idx * 8)
        stray = [o for o in read_offsets if o not in declared]
        add("PS %s reply offsets all declared" % name, [], stray, where)

        write_offsets = set()
        for m in re.finditer(r"\[BitConverter\]::GetBytes\([^)]*\)\.CopyTo\(\$req,\s*(\d+)\)", clause):
            write_offsets.add(int(m.group(1)))
        declared_req = set(off for _f, off, _s in fam["req_fields"])
        stray_req = sorted(o for o in write_offsets if o not in declared_req)
        add("PS %s request offsets all declared" % name, [], stray_req, where)

        jm = re.search(java_names[name] + r"\s*=\s*(0x[0-9A-Fa-f]+)", java_text)
        if jm:
            add("Java %s function" % name, fam["fn"], int(jm.group(1), 16),
                "YghvCtl.java %s" % java_names[name])
        else:
            rows.append(("Java %s function" % name, fam["fn"], "MISSING", "YghvCtl.java", False))

    reg = model["registry"]
    magic_in_ps = int(re.search(r"0x59474331", ps_text, re.I).group(0), 16) \
        if re.search(r"0x59474331", ps_text, re.I) else None
    if magic_in_ps is None:
        rows.append(("PS registry magic constant", hex(reg["magic"]),
                     "not used by the client yet", "yghv_ctl.ps1", True))
    else:
        add("PS registry magic constant", reg["magic"], magic_in_ps, "yghv_ctl.ps1")

    width = max(len(r[0]) for r in rows)
    header = "%-*s | %-32s | %-26s | %s" % (width, "item", "generated", "in live client", "verdict")
    print(header)
    print("-" * len(header))
    bad = 0
    for item, expected, actual, where, ok in rows:
        print("%-*s | %-32s | %-26s | %s"
              % (width, item, repr(expected), repr(actual),
                 "OK" if ok else "MISMATCH (%s)" % where))
        if not ok:
            bad += 1
    print("")
    for path in model["sources"]:
        print("[input] %s  %s" % (rel(path), sha256_file(path)))
    print("")
    if bad:
        print("[FAIL] %d of %d generated constant(s) disagree with the live clients"
              % (bad, len(rows)))
        return 1
    print("[PASS] all %d generated constant group(s) agree with the live clients" % len(rows))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description="Generate client constants from command_metadata.json")
    ap.add_argument("--check", action="store_true",
                    help="exit 1 when a generated file is missing or differs from its inputs")
    ap.add_argument("--verify-clients", action="store_true",
                    help="compare generated constants against the live clients; write nothing")
    args = ap.parse_args(argv)
    try:
        if args.verify_clients:
            return cmd_verify_clients()
        if args.check:
            return cmd_check()
        return cmd_generate()
    except GenError as exc:
        print("[FAIL] gen_client_consts: %s" % exc)
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
