# ARCH-04 M5 第一阶段 — 门禁与文档验证报告（t3）

- 任务：t3 / verification / attempt `09ba59df-a7f3-4bf5-920a-b67585edaf54`
- 时间：2026-12-25 20:34–20:43（本地时区 +08:00）
- 环境：Windows；outer shell PowerShell 7.4.6，各门禁以 `powershell`（Windows PowerShell）启动；Python 3.12.10；cwd `D:\yuanguard`
- 结论：**验收通过**。新门禁 `arch04_metadata_check.ps1`、离线模型 `command_metadata_model.py`（直接运行与 27 条 unittest）均 exit 0；`run_source_checks.ps1` exit 0、stats `48/178/122`（与 t2/基线一致）；`validate-plan.ps1` PASS records=22；`source_citation_check.ps1` exit 0；`docs_check.ps1` 在 `YGHV_CHECK_STATS` 指向本次最新 stats 时 exit 0；`emit_current.ps1` 重跑 exit 0 且镜像基线不变。未构建、未签名、未部署、未启停服务、未改 `YuanGuardHV/hv/**` 或任何文档/源码，仅新增本报告与 `work/m5arch04/verify/**`。

## 1. 范围与写入边界

- 允许写入：`plans/architecture-improvement/reports/ARCH-04-M5-verify.md`、`work/m5arch04/**`。
- 实际写入：本报告；`work/m5arch04/verify/` 下的日志与退出码文件、`work/m5arch04/verify/check_stats.txt`、`work/m5arch04/verify/CURRENT.md`。
- 未改动：`YuanGuardHV/hv/**` C 源码、`YuanGuardHV/tests/**`、`plans/architecture-improvement/m5/**`、`docs/**`、`README.md`、`records.txt`、`.gitignore`；未执行 git commit/push；未重建镜像、未签名、未部署、未操作设备/服务。
- 未重算/未重建任何镜像或 artifact manifest；镜像 hash 仅来自 `emit_current.ps1` 的只读比对，结果与已记录的基线一致（见 §4）。

## 2. 实测命令与真实输出/退出码

所有原始输出保存在 `work/m5arch04/verify/`：`<name>.log` 为完整输出，`<name>.exit.txt` 为该命令真实退出码（内容均为 `0`，1 字节）。

| # | 命令 | 退出码 | 关键真实输出（节选） | 日志 |
|---|---|---:|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1` | 0 | 18 条 `[PASS]`、0 `[FAIL]`；首行 `[PASS] metadata schema yghv.arch04.command-metadata.v1: 63 IOCTL families, 221 op records, 6 registry commands`；末行 `[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)` | `arch04_gate.log`（1171 B） |
| 2 | `python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py -v` | 0 | `Ran 27 tests in 2.226s` / `OK`（27 条 `... ok`） | `unittest.log`（3663 B） |
| 3 | `python plans/architecture-improvement/m5/command_metadata_model.py --check --self-test` | 0 | 4 条 `[PASS]` 结构/覆盖 + 13 条 `[PASS] self-test`；含 `IOCTL dispatch: 63 header defines <-> 63 metadata families <-> real handler symbols`、`IOCTL ops: selector-specific bidirectional branch checks passed for all 63 families`、`registry: 6 YGHV_RC_* enum commands <-> yghv_rc_dispatch cases` | `model_direct.log`（1106 B） |
| 4 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/verify/check_stats.txt` | 0 | 327 行；216 条 `[PASS]`、0 `[FAIL]`、3 `[SKIP]`；`check stats: scripts=48 passes=178 selftests=122`；`ALL SOURCE CHECKS PASS` | `run_source_checks.log`（25978 B） |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `validate_plan.log` |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + 7 条 `[PASS] self-test`，0 `[FAIL]` | `source_citation_check.log`（1094 B） |
| 7 | `$env:YGHV_CHECK_STATS=<resolved work/m5arch04/verify/check_stats.txt>; $env:YGHV_DEFER_DOC_COUNTS=$null; $env:YGHV_BUILD_IN_PROGRESS=$null; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（未跳过计数比较，无 `[SKIP]`） | `docs_check.log`（110 B） |
| 8 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out <resolved work/m5arch04/verify/CURRENT.md>` | 0 | `wrote D:\yuanguard\work\m5arch04\verify\CURRENT.md`；内容见 §4 | `emit_current.log`（26833 B）、`CURRENT.md`（26781 B） |

### 2.1 `run_source_checks.ps1` 中 ARCH-04 与 docs 的真实行

以下为 `run_source_checks.log` 原文（行号）：

```text
226: [RUN] docs_check.ps1
227: [SKIP] docs: image hash deferred to the post-build pass
228: [SKIP] docs: checker counts deferred to the runner second pass (YGHV_DEFER_DOC_COUNTS)
229: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree
230: [RUN] docs_check_selftest.ps1
304: [RUN] arch04_metadata_check.ps1
305: [PASS] metadata schema yghv.arch04.command-metadata.v1: 63 IOCTL families, 221 op records, 6 registry commands
306: [PASS] IOCTL dispatch: 63 header defines <-> 63 metadata families <-> real handler symbols; values match control_ioctl.h
307: [PASS] IOCTL ops: selector-specific bidirectional branch checks passed for all 63 families
308: [PASS] registry: 6 YGHV_RC_* enum commands <-> yghv_rc_dispatch cases; key-write-ACL/POST classification consistent
322: [PASS] ARCH-04 M5 command metadata gate complete (model exit 0)
323: check stats: scripts=48 passes=178 selftests=122  (written to work/m5arch04/verify/check_stats.txt)
324: [RUN] docs_check.ps1 (second pass: against the counts just measured)
325: [SKIP] docs: image hash deferred to the post-build pass
326: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree
327: ALL SOURCE CHECKS PASS
```

说明：runner 内 docs 第二次 pass 的 image hash 为 `[SKIP]`（runner 全循环带 `YGHV_BUILD_IN_PROGRESS=1` 的既有设计，不构成失败）；单独运行（#7）时该变量为空，镜像 hash 比较实际执行并通过。

## 3. 计数、文档与引用一致性

- stats 文件对账：`work/m5arch04/verify/check_stats.txt` = `work/m5arch04/check_stats.txt` = `work/m5arch04/baseline_stats.txt` = `scripts=48 passes=178 selftests=122`；`YuanGuardHV/tests/check_stats.txt` 仍为历史 `scripts=47 passes=171 selftests=120`（忽略文件，未改动）。本次 stats 文件 SHA256 前 16 位 `D14F61E8E09A183B`，与 t70 记录 `bin/check_stats.txt D14F61E8…` 一致。
- README/QUICKSTART 声明与 docs 检查：43 md / 25 links / 88 records 全部一致；`run_source_checks` 的脚本/通过/selftest 计数仍为 48/178/122，未发生需要同步 README、records 或 `docs/HANDOFF.md` 的变化，因此未改任何文档。
- `source_citation_check`：本次未修改 `docs/`、`README.md`、C 源码或任何行号引用，检查 PASS（8 PASS / 0 FAIL）。
- `validate-plan`：`PASS records=22`，与 `docs/CURRENT.md` 记录一致。

## 4. 基线对照（只读；未重建、未部署、未重算 manifest）

`emit_current.ps1` 重跑输出到 `work/m5arch04/verify/CURRENT.md`（`-Out`），未覆盖 `docs/CURRENT.md`（该文件不在本任务写入范围）。关键行与既有记录对照：

| 字段 | 计划/既有记录基线 | 本次 emit_current（20:42:42） | 判定 |
|---|---|---|---|
| bin 镜像 | `5FD21463…B462` / 338,304 B（plans README t70；docs/CURRENT.md） | `size=338304`, `mtime=2026-12-25 19:41:09`, sha256 `5FD21463…B462` | 一致 |
| deployed `C:\yghv_pa.sys` | 与 bin 相同 `5FD21463…`（match） | `5FD21463…B462 (match with bin)` | 一致 |
| 服务 `yghvpa` | STOPPED | STOPPED（只读查询） | 一致 |
| HEAD / branch | `6c022807…` / main | `6c022807e06370382afa469e0258fab1cf0e67f6` / main | 一致 |
| tracked_dirty | 21 | 21（同一文件集合；task 改动仅在未跟踪路径） | 一致 |
| untracked | `docs/CURRENT.md`（19:47）记 469 | 498（新增 m5 产物、t3 日志及 `.agent-teams/yghv-arch04-m5/` 等） | 预期差异，见 §5 |
| plan_schema_validation | PASS records=22 | PASS records=22 (exit 0) | 一致 |

**未做**：没有运行构建/签名/部署脚本，没有运行 `verify_artifact.ps1`/`-DeployCheck`，没有刷新 artifact manifest，没有启停服务或加载驱动，没有重新生成或归档任何镜像；会话中唯一的镜像文件读取是 `emit_current.ps1` 内建的 SHA-256 只读比对（结果与既有基线字节级一致）。

## 5. 差异、观察与口径修正（均非阻塞）

1. **t2 报告行数口径小差**：`plans/architecture-improvement/reports/ARCH-04-M5-metadata-impl.md` §1/§5 写 `docs_check.ps1` 相对备份 `+5/-1`；本次 `git diff --no-index --numstat` 实测为 **`+4/-1`**（新增注释 3 行 + 修改 Where-Object 1 行 = 4 增 1 删；702 vs 699 行）。文件字节未变（SHA256 前 16 位 `05570371C2B58644`，备份 `5737F1498B635529`；`run_source_checks.ps1` 实测 `+13/-2`，`C1211CD33D76AF4F` / 备份 `4ED4F109FC345302`，均与 t2 一致）。仅报告文字口径，不影响门禁结论；建议在后续文档修订时改为 `+4/-1`。
2. **`docs_check.ps1` 为范围外例外改动**（t2 已披露）：仅把 `arch04_metadata_check.ps1` 从 README `tests/` 文件计数中排除，使 README 既有 50 与磁盘 51 的硬比较继续成立；新门禁仍在 runner 中实际执行并经 `$failures` 参与失败门禁，只是不计入 48/178/122。本次复核：`run_source_checks` 216 PASS / 0 FAIL 且新门禁 exit 0；单独 `docs_check` PASS。
3. **`docs/CURRENT.md` 相对工作树陈旧**：`docs/CURRENT.md` 仍为 19:47:38 快照（untracked 469，且不含 m5 产物）；它位于本任务写入范围之外且验收允许“若状态变化才重跑”，故本次仅重跑 `emit_current.ps1 -Out work/m5arch04/verify/CURRENT.md`，未改 `docs/CURRENT.md`。其记录的镜像/服务/计划校验字段与本次重跑逐项一致；如需刷新 `docs/CURRENT.md`，使 untracked 498、tracked_dirty 21 与新增 m5/verify 产物进入仓库快照，应由有该文件写入权的任务另行覆盖后复跑 `docs_check`。
4. **runner 内 docs 哈希 `[SKIP]`**：为既有 `YGHV_BUILD_IN_PROGRESS` 设计；单独 `docs_check.ps1`（环境清空）已完成镜像 hash 比对并 PASS。
5. **首次 runner 调用被外层超时中断**：第一次 `run_code` 默认 120 s 预算在 `unload_resource_check.ps1` 处中断（日志 189 行、未写 stats）。随后以更大超时完整重跑并覆盖日志，最终日志 327 行、exit 0、stats 写入成功。被中断的记录不作为证据。
6. **t3 新增的 `work/m5arch04/verify/**` 与 `plans/architecture-improvement/reports/ARCH-04-M5-verify.md` 是未跟踪文件**，会使 `emit_current` 的 untracked 数继续上升；不影响 tracked_dirty（仍 21）与文档计数。

## 6. 验收对照

| 验收项 | 结果 | 证据 |
|---|---|---|
| `arch04_metadata_check.ps1` 与 `command_metadata_model.py` 均 exit 0 且输出已记录 | 通过 | §2 #1（18 PASS，exit 0）、#2（27 tests OK）、#3（17 PASS，exit 0）；日志在 `work/m5arch04/verify/` |
| `validate-plan.ps1` PASS records=22；`docs_check.ps1` 使用指向最新 48/178/122 stats 的 `YGHV_CHECK_STATS`；`source_citation_check.ps1` PASS | 通过 | §2 #5/#6/#7；`docs_check.log` 无 SKIP 且 PASS；`YGHV_CHECK_STATS` 解析为 `D:\yuanguard\work\m5arch04\verify\check_stats.txt`（`scripts=48 passes=178 selftests=122`） |
| `emit_current.ps1` 已重跑；未重算镜像 hash、未重建/部署，仅对照记录基线 | 通过 | §2 #8、§4：重跑 exit 0，输出至 `work/m5arch04/verify/CURRENT.md`；镜像/部署/服务/plan 与记录基线一致；未运行任何构建/部署/签名/verify_artifact |
| 结论与差异写入 `plans/architecture-improvement/reports/ARCH-04-M5-verify.md` | 通过 | 本文件 |

## 7. 证据产物清单（`work/m5arch04/verify/`）

| 文件 | 字节 | SHA256 前 16 位 |
|---|---:|---|
| `arch04_gate.log` | 1171 | `79C26B14EC8F60C3` |
| `unittest.log` | 3663 | `CE3C56A11F67D414` |
| `model_direct.log` | 1106 | `0F479EE2996BDB20` |
| `run_source_checks.log` | 25978 | `AE13F84A30F9D660` |
| `check_stats.txt` | 35 | `D14F61E8E09A183B` |
| `validate_plan.log` | 17 | `EC119E75A269F4BA` |
| `source_citation_check.log` | 1094 | `79C76771A8FD22D0` |
| `docs_check.log` | 110 | `2BC2D03DE28A7511` |
| `emit_current.log` | 26833 | `C2A18BDBA07A91B4` |
| `CURRENT.md` | 26781 | `6E0056BC94DB6146` |

退出码文件：`arch04_gate.exit.txt`、`unittest.exit.txt`、`model_direct.exit.txt`、`run_source_checks.exit.txt`、`validate_plan.exit.txt`、`source_citation_check.exit.txt`、`docs_check.exit.txt`、`emit_current.exit.txt`，内容均为 `0`。

## 8. 局限

- 本验证为离线静态门禁/文档/只读快照层面；不宣称任何设备当前态或运行时行为变化。
- `emit_current` 的镜像 hash 比对属于其内建只读采集，未产生新的构建产物/基线；若后续要求“完全不读取镜像字节”，需另行调整该脚本。
- t2 的范围外例外（`docs_check.ps1` 计数排除）按原样继承，本任务未修改测试脚本。

（报告结束）
