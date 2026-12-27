#!/usr/bin/env python3
"""Offline unit tests for the ARCH-04 command metadata model."""
import copy
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(HERE))
import command_metadata_model as M


class MetadataModelTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.meta = M.load_metadata(HERE / "command_metadata.json")
        cls.sources = M.load_sources(ROOT)
        # 2026-12-27 M6/O3：M6 拆分后 handler 定义分散在 control/*.c 与
        # features/*_adapter.c，dispatcher 路由仍在 control_device.c。单测必须与
        # arch04 门禁同口径注入多文件 handler 源，否则 validate_metadata 找不到
        # handler 定义（handler not found），负自检变异全部被噪声淹没。
        cls.handlers = M.load_handler_sources(ROOT)
        assert cls.handlers, "handler sources missing: M6 control/*.c + features/*_adapter.c"

    def validate(self, meta, sources):
        return M.validate_metadata(meta, sources, handler_sources=self.handlers)

    def errors_after(self, fn, sources=None):
        m = copy.deepcopy(self.meta)
        fn(m)
        return self.validate(m, sources or self.sources)

    def assert_error(self, fn, needle, sources=None):
        errs = self.errors_after(fn, sources)
        self.assertTrue(any(needle in e for e in errs), f"expected {needle!r}; got {errs[:5]!r}")

    def fam(self, m, name):
        return next(f for f in m["ioctl_families"] if f["family"] == name)

    def test_baseline_valid_and_coverage(self):
        errs = self.validate(self.meta, self.sources)
        self.assertEqual([], errs)
        s = M.summary(self.meta)
        self.assertEqual(63, s["families"])
        self.assertEqual(221, s["ops"])
        self.assertEqual(6, s["registry"])
        self.assertEqual(63, len({f["macro"] for f in self.meta["ioctl_families"]}))
        self.assertEqual(63, len({f["code"] for f in self.meta["ioctl_families"]}))

    def test_duplicate_family_caught(self):
        self.assert_error(lambda m: m["ioctl_families"].append(copy.deepcopy(m["ioctl_families"][0])), "duplicate family")

    def test_missing_family_caught(self):
        def drop(m):
            victim = self.fam(m, "VIEW")
            m["ioctl_families"].remove(victim)
        self.assert_error(drop, "missing family from metadata: IOCTL_YGHV_VIEW")

    def test_extra_family_caught(self):
        def add(m):
            extra = copy.deepcopy(self.fam(m, "CACHE"))
            extra["family"] = "NOT_A_REAL_FAMILY"
            extra["macro"] = "IOCTL_YGHV_NOT_A_REAL_FAMILY"
            extra["code"] = 0x8FF
            m["ioctl_families"].append(extra)
        self.assert_error(add, "extra family in metadata: NOT_A_REAL_FAMILY")

    def test_code_and_ctl_drift_caught(self):
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("code", 0x899), "code drift in CACHE")
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("ctl_code", "0x59472000"), "ctl code drift in CACHE")

    def test_duplicate_switch_op_caught(self):
        def dup(m):
            ops = self.fam(m, "CACHE")["ops"]
            ops.append(copy.deepcopy(next(o for o in ops if o.get("op") == 2)))
        self.assert_error(dup, "duplicate op value")

    def test_missing_switch_op_caught(self):
        def drop(m):
            ops = self.fam(m, "CACHE")["ops"]
            ops.remove(next(o for o in ops if o.get("op") == 3))
        self.assert_error(drop, "missing op in metadata: CACHE op 3")

    def test_extra_switch_op_caught(self):
        def add(m):
            ops = self.fam(m, "CACHE")["ops"]
            extra = copy.deepcopy(next(o for o in ops if o.get("op") == 3))
            extra["op"] = 99; extra["key"] = "op:99"; extra["selector_line"] = 1837
            ops.append(extra)
        self.assert_error(add, "unknown op in metadata: CACHE op 99")

    def test_if_branch_omission_caught(self):
        def drop(m):
            ops = self.fam(m, "SET_FAKE_MODE")["ops"]
            ops.pop(0)
        self.assert_error(drop, "missing if_len branch in metadata: SET_FAKE_MODE")

    def test_op_condition_omission_caught(self):
        def drop(m):
            ops = self.fam(m, "PA")["ops"]
            ops.remove(next(o for o in ops if o.get("op") == 6))
        self.assert_error(drop, "missing op in metadata: PA op 6")

    def test_external_op_omission_caught(self):
        def drop(m):
            ops = self.fam(m, "PROC")["ops"]
            ops.remove(next(o for o in ops if o.get("op") == 16))
        self.assert_error(drop, "missing external op in metadata: PROC op 16")

    def test_external_op_value_drift_caught(self):
        def drift(m):
            o = next(o for o in self.fam(m, "PT")["ops"] if o.get("op") == 13)
            o["op"] = 14; o["key"] = "op:14"; o.pop("enum", None)
        self.assert_error(drift, "missing external op in metadata: PT op 13")

    def test_handler_missing_caught(self):
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("handler", "yghv_ctl_op_missing"), "handler not found")
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("handler_line", 1), "handler line drift")

    def test_handler_mapping_and_line_drift_caught(self):
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("handler", "yghv_ctl_op_time"), "handler mismatch in CACHE")
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("handler_line", 1), "handler line drift in CACHE")
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("dispatch_line", 1), "dispatch line drift in CACHE")

    def test_duplicate_op_key_caught(self):
        def dupkey(m):
            ops = self.fam(m, "CACHE")["ops"]
            extra = copy.deepcopy(ops[0]); extra["op"] = None; extra["key"] = ops[0]["key"]
            ops.append(extra)
        self.assert_error(dupkey, "duplicate op key")

    def test_auth_classification_conflicts_caught(self):
        self.assert_error(lambda m: self.fam(m, "CACHE").__setitem__("auth", M.REG_AUTH), "auth classification conflict")
        def reg(m):
            m["registry"]["commands"][0]["auth"] = M.IOCTL_AUTH
        self.assert_error(reg, "auth classification conflict")
        def cb(m):
            m["registry"]["callback"]["auth"] = M.IOCTL_AUTH
        self.assert_error(cb, "auth classification conflict")

    def test_context_classification_conflicts_caught(self):
        self.assert_error(lambda m: self.fam(m, "VIEW").__setitem__("context", M.REG_CONTEXT), "context classification conflict")
        def reg(m):
            m["registry"]["commands"][1]["context"] = M.IOCTL_CONTEXT
        self.assert_error(reg, "context classification conflict")

    def test_channel_conflict_caught(self):
        self.assert_error(lambda m: self.fam(m, "VIEW").__setitem__("channel", "registry"), "channel classification conflict")

    def test_registry_missing_extra_duplicate_value_and_line(self):
        def drop(m): m["registry"]["commands"].pop()
        self.assert_error(drop, "missing registry command")
        def dup(m): m["registry"]["commands"].append(copy.deepcopy(m["registry"]["commands"][0]))
        self.assert_error(dup, "duplicate registry command enum")
        def drift(m): m["registry"]["commands"][2]["value"] = 99
        self.assert_error(drift, "registry value drift")
        def line(m): m["registry"]["commands"][0]["dispatch_line"] = 1
        self.assert_error(line, "registry dispatch line drift")
        def extra(m):
            c = copy.deepcopy(m["registry"]["commands"][0]); c["enum"] = "YGHV_RC_FAKE"; c["cmd"] = "FAKE"; c["value"] = 99
            m["registry"]["commands"].append(c)
        self.assert_error(extra, "unknown registry command enum")

    def test_registry_magic_and_request_shape_present(self):
        reg = self.meta["registry"]
        self.assertEqual("0x59474331", reg["magic"])
        self.assertEqual(40, reg["request_size"])
        self.assertEqual(56, reg["reply_size"])
        self.assertEqual("cmd", reg["value_name"])
        self.assertEqual("rsp", reg["reply_value_name"])

    def test_comment_and_string_decoys_are_ignored(self):
        raw = self.sources.control_raw + (
            "\n/* case IOCTL_YGHV_FAKE_DECOY: yghv_ctl_op_fake(); */\n"
            "/* static NTSTATUS yghv_ctl_op_ghost(yghv_ctl_req_t *r) { return 0; } */\n"
            "static const char *decoy = \"case IOCTL_YGHV_STR_DECOY: yghv_ctl_op_str();\";\n"
        )
        decoy_src = M.Sources.from_texts(self.sources.header_raw, raw, self.sources.regc_raw, self.sources.regh_raw)
        self.assertEqual([], self.validate(self.meta, decoy_src))

    def test_commented_or_string_embedded_real_case_does_not_satisfy_gate(self):
        hidden = self.sources.control_raw.replace("    case IOCTL_YGHV_VIEW:", "    // case IOCTL_YGHV_VIEW:")
        src = M.Sources.from_texts(self.sources.header_raw, hidden, self.sources.regc_raw, self.sources.regh_raw)
        errs = self.validate(self.meta, src)
        self.assertTrue(any("missing dispatch case for IOCTL_YGHV_VIEW" in e for e in errs), errs[:5])
        hidden2 = self.sources.control_raw.replace("    case IOCTL_YGHV_VIEW:", "    const char *fake = \"case IOCTL_YGHV_VIEW:\";")
        src2 = M.Sources.from_texts(self.sources.header_raw, hidden2, self.sources.regc_raw, self.sources.regh_raw)
        errs2 = self.validate(self.meta, src2)
        self.assertTrue(any("missing dispatch case for IOCTL_YGHV_VIEW" in e for e in errs2), errs2[:5])

    def test_duplicate_real_dispatch_case_caught(self):
        raw = self.sources.control_raw.replace("    case IOCTL_YGHV_CACHE:", "    case IOCTL_YGHV_CACHE:\n        status = STATUS_INVALID_DEVICE_REQUEST;\n    case IOCTL_YGHV_CACHE:", 1)
        src = M.Sources.from_texts(self.sources.header_raw, raw, self.sources.regc_raw, self.sources.regh_raw)
        errs = self.validate(self.meta, src)
        self.assertTrue(any("duplicate dispatch case: IOCTL_YGHV_CACHE" in e for e in errs), errs[:5])

    def test_removed_dispatch_auth_call_caught(self):
        raw = self.sources.control_raw.replace("if (!yghv_control_ioctl_authorized(irp)) {", "if (0) {", 1)
        src = M.Sources.from_texts(self.sources.header_raw, raw, self.sources.regc_raw, self.sources.regh_raw)
        errs = self.validate(self.meta, src)
        self.assertTrue(any("auth classification conflict" in e and "authorized" in e for e in errs), errs[:5])

    def test_removed_handler_definition_caught(self):
        # 2026-12-27 M6/O3：handler 定义随 M6 拆分迁到 control_mem.c，control_device.c
        # 只剩声明与 dispatcher 调用。变异必须打在真正持有定义的那个 handler 源文件上。
        needle = "NTSTATUS yghv_ctl_op_cache(yghv_ctl_req_t *r) {"
        owners = sorted(n for n, t in self.handlers.items() if needle in t)
        self.assertEqual(["control_mem.c"], owners, f"handler definition owner changed: {owners}")
        mutated = dict(self.handlers)
        mutated[owners[0]] = mutated[owners[0]].replace(needle, "NTSTATUS yghv_ctl_op_cache_renamed(yghv_ctl_req_t *r) {", 1)
        errs = M.validate_metadata(self.meta, self.sources, handler_sources=mutated)
        self.assertTrue(any("handler not found: 'yghv_ctl_op_cache'" in e for e in errs), errs[:5])

    def test_switch_guard_and_nested_comment_case_not_counted(self):
        raw = self.sources.control_raw + "\n/* switch (op) { case 9: fake_case(); default: fake(); } */\nstatic const char *decoy_switch = \"switch (op) { case 8: fake_case(); }\";\n"
        src = M.Sources.from_texts(self.sources.header_raw, raw, self.sources.regc_raw, self.sources.regh_raw)
        self.assertEqual([], self.validate(self.meta, src))

    def test_registry_enum_and_dispatch_consistency(self):
        errs = self.errors_after(lambda m: m["registry"]["commands"].reverse())
        self.assertEqual([], errs)
        errs2 = self.errors_after(lambda m: m["registry"]["commands"][0].__setitem__("cmd", "PING_RENAMED"))
        self.assertEqual([], errs2)

    # ---- t6/F1: switch_op if_len source-side checks ----
    def test_switch_if_len_omission_and_drift_caught(self):
        def drop_view(m):
            ops = self.fam(m, "VIEW")["ops"]
            ops.remove(next(o for o in ops if o.get("kind") == "if_len"))
        errs = self.errors_after(drop_view)
        self.assertTrue(any("missing if_len branch in metadata: VIEW at line 1543" in e for e in errs), errs[:5])
        def drift_bp(m):
            o = next(o for o in self.fam(m, "BP")["ops"] if o.get("kind") == "if_len")
            o["branch_line"] += 1
        errs = self.errors_after(drift_bp)
        self.assertTrue(any("missing if_len branch in metadata: BP at line 1130" in e for e in errs), errs[:5])
        self.assertTrue(any("unknown if_len branch in metadata: BP line 1131" in e for e in errs), errs[:5])
        def drop_bp(m):
            ops = self.fam(m, "BP")["ops"]
            ops.remove(next(o for o in ops if o.get("kind") == "if_len"))
        errs = self.errors_after(drop_bp)
        self.assertTrue(any("missing if_len branch in metadata: BP at line 1130" in e for e in errs), errs[:5])
        def drift_view(m):
            o = next(o for o in self.fam(m, "VIEW")["ops"] if o.get("kind") == "if_len")
            o["branch_line"] += 1
        errs = self.errors_after(drift_view)
        self.assertTrue(any("unknown if_len branch in metadata: VIEW line 1544" in e for e in errs), errs[:5])

    # ---- t6/F2: source-side anchors for non-numeric / fallback records ----
    def test_fallback_records_omission_and_drift_caught(self):
        for fam, missing, line in (
            ("PA", "missing fallback record in metadata: PA at line 927", 927),
            ("MEM_COOP", "missing fallback record in metadata: MEM_COOP at line 2977", 2977),
            ("SELFMAP", "missing fallback record in metadata: SELFMAP at line 496", 496),
            ("NPT_RAW_SCAN", "missing fallback record in metadata: NPT_RAW_SCAN at line 2491", 2491),
            ("SENTRY", "missing fallback record in metadata: SENTRY op 0 at line 779", 779),
        ):
            def drop(m, fam=fam):
                ops = self.fam(m, fam)["ops"]
                ops.remove(next(o for o in ops if o.get("kind") == "fallback"))
            errs = self.errors_after(drop)
            self.assertTrue(any(missing in e for e in errs), (fam, errs[:4]))
            def drift(m, fam=fam):
                o = next(o for o in self.fam(m, fam)["ops"] if o.get("kind") == "fallback")
                o["branch_line"] += 1
            errs = self.errors_after(drift)
            self.assertTrue(any("fallback line drift" in e for e in errs), (fam, errs[:4]))

    def test_implicit_default_records_omission_and_drift_caught(self):
        for fam, line in (("LINK_HIDE", 1996), ("HANDLER_COST", 1051), ("GUEST_START", 966)):
            def drop(m, fam=fam):
                ops = self.fam(m, fam)["ops"]
                ops.remove(next(o for o in ops if o.get("kind") == "implicit_default"))
            errs = self.errors_after(drop)
            self.assertTrue(any(f"missing implicit_default record in metadata: {fam} at line {line}" in e for e in errs), (fam, errs[:4]))
            def drift(m, fam=fam):
                o = next(o for o in self.fam(m, fam)["ops"] if o.get("kind") == "implicit_default")
                o["branch_line"] += 1
            errs = self.errors_after(drift)
            self.assertTrue(any(f"implicit_default line drift in {fam} op 0" in e for e in errs), (fam, errs[:4]))

    def test_else_branch_record_omission_and_drift_caught(self):
        def drop(m):
            ops = self.fam(m, "NPT_RAW_SCAN")["ops"]
            ops.remove(next(o for o in ops if o.get("kind") == "else_branch"))
        errs = self.errors_after(drop)
        self.assertTrue(any("missing else_branch record in metadata: NPT_RAW_SCAN at line 2515" in e for e in errs), errs[:4])
        def drift(m):
            next(o for o in self.fam(m, "NPT_RAW_SCAN")["ops"] if o.get("kind") == "else_branch")["branch_line"] += 1
        errs = self.errors_after(drift)
        self.assertTrue(any("else_branch line drift in NPT_RAW_SCAN op 0" in e for e in errs), errs[:4])

    def test_op_range_and_forwarded_other_records_checked(self):
        def drop_op2(m):
            ops = self.fam(m, "LINK_HIDE")["ops"]
            ops.remove(next(o for o in ops if o.get("kind") == "op_range" and o.get("op") == 2))
        errs = self.errors_after(drop_op2)
        self.assertTrue(any("missing op_range record in metadata: LINK_HIDE op 2 at line 2000" in e for e in errs), errs[:4])
        def drift_range(m):
            next(o for o in self.fam(m, "LINK_HIDE")["ops"] if o.get("kind") == "op_range" and o.get("op") == 1)["branch_line"] += 1
        errs = self.errors_after(drift_range)
        self.assertTrue(any("op_range line drift in LINK_HIDE op 1" in e for e in errs), errs[:4])
        def drop_fwd(m):
            ops = self.fam(m, "LINK_HIDE")["ops"]
            ops.remove(next(o for o in ops if o.get("kind") == "forwarded_other"))
        errs = self.errors_after(drop_fwd)
        self.assertTrue(any("missing forwarded_other record in metadata: LINK_HIDE at line 2000" in e for e in errs), errs[:4])
        def drift_fwd(m):
            next(o for o in self.fam(m, "LINK_HIDE")["ops"] if o.get("kind") == "forwarded_other")["branch_line"] += 1
        errs = self.errors_after(drift_fwd)
        self.assertTrue(any("forwarded_other line drift in LINK_HIDE" in e for e in errs), errs[:4])

    def test_bit_branch_records_omission_and_drift_caught(self):
        for kind, line in (("bitmask_read", 2606), ("bitmask_clear", 2594), ("bitmask_reject", 2598), ("bitmask_flush", 2651)):
            def drop(m, kind=kind):
                ops = self.fam(m, "NPT_RAW")["ops"]
                ops.remove(next(o for o in ops if o.get("kind") == kind))
            errs = self.errors_after(drop)
            self.assertTrue(any(f"missing bit branch in metadata: NPT_RAW {kind} at line {line}" in e for e in errs), (kind, errs[:4]))
            def drift(m, kind=kind):
                next(o for o in self.fam(m, "NPT_RAW")["ops"] if o.get("kind") == kind)["branch_line"] += 1
            errs = self.errors_after(drift)
            self.assertTrue(any(f"bit branch line drift in NPT_RAW {kind}" in e for e in errs), (kind, errs[:4]))

    def test_external_enum_and_dispatcher_fields_checked(self):
        def del_enum(m):
            del next(o for o in self.fam(m, "PROC")["ops"] if o.get("op") == 0)["enum"]
        errs = self.errors_after(del_enum)
        self.assertTrue(any("missing enum in metadata: PROC op 0" in e for e in errs), errs[:4])
        def wrong_enum(m):
            next(o for o in self.fam(m, "PROC")["ops"] if o.get("op") == 0)["enum"] = "YGHV_PROC_OP_WRONG"
        errs = self.errors_after(wrong_enum)
        self.assertTrue(any("external enum drift: PROC op 0" in e for e in errs), errs[:4])
        def wrong_disp(m):
            self.fam(m, "PROC")["external_dispatcher"] = "yghv_inject_dispatch"
        errs = self.errors_after(wrong_disp)
        self.assertTrue(any("external dispatcher drift: PROC" in e for e in errs), errs[:4])

    # ---- t6/F3: preprocessing branches ----
    def test_if0_blocks_are_masked_and_fake_cases_not_counted(self):
        text = "switch (op) {\n#if 0\ncase 77: fake();\n#else\ncase 0: real();\n#endif\n}\n"
        masked = M.mask_c_like(text)
        self.assertNotIn("77", masked)
        self.assertNotIn("fake", masked)
        self.assertIn("case 0: real();", masked)
        self.assertEqual(len(text), len(masked))
        self.assertEqual(text.count("\n"), masked.count("\n"))
        fake_block = "#if 0\ncase IOCTL_YGHV_FAKE_0:\ncase 99: yghv_ctl_op_fake_0(&req);\n#endif\n"
        raw = self.sources.control_raw + "\n" + fake_block
        src = M.Sources.from_texts(self.sources.header_raw, raw, self.sources.regc_raw, self.sources.regh_raw)
        self.assertEqual([], self.validate(self.meta, src))
        self.assertNotIn("IOCTL_YGHV_FAKE_0", src.control_masked)

    def test_if0_disabled_real_case_reports_missing_dispatch_case(self):
        raw = self.sources.control_raw.replace("    case IOCTL_YGHV_VIEW:", "#if 0\n    case IOCTL_YGHV_VIEW:\n#endif\n", 1)
        src = M.Sources.from_texts(self.sources.header_raw, raw, self.sources.regc_raw, self.sources.regh_raw)
        errs = self.validate(self.meta, src)
        self.assertTrue(any("missing dispatch case for IOCTL_YGHV_VIEW" in e for e in errs), errs[:5])
        raw2 = self.sources.control_raw.replace("    case IOCTL_YGHV_VIEW:", "#if 1\n    case IOCTL_YGHV_VIEW:\n#else\n    case IOCTL_YGHV_FAKE_LIVE:\n#endif\n", 1)
        src2 = M.Sources.from_texts(self.sources.header_raw, raw2, self.sources.regc_raw, self.sources.regh_raw)
        errs2 = self.validate(self.meta, src2)
        self.assertFalse(any("missing dispatch case for IOCTL_YGHV_VIEW" in e for e in errs2), errs2[:5])
        self.assertFalse(any("IOCTL_YGHV_FAKE_LIVE" in e for e in errs2), errs2[:5])

if __name__ == "__main__":
    unittest.main(verbosity=2)
