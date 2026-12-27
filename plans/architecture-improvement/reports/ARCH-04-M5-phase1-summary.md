# ARCH-04 M5 第一阶段汇总归档（t5）

- 任务：t5 integration / 汇总归档（attempt `e1bc4109-f2d2-401f-bef2-eaeb4ebe26d1`）
- 时间：2026-12-25（本地，Asia/Hong_Kong）
- 阶段：ARCH-04 M5 第一阶段——命令元数据单一来源 + 静态门禁 + 离线模型
- 结论：**第一阶段离线交付与复审通过并归档；不改运行时行为，未构建/签名/部署，ARCH-04 保持 `absent | unrun`，计划计数不变 `ok=9 partial=11 rejected=0 todo=2`。**

## 1. 所用基线（来自计划记录最新报告，不重算 hash）

| 项 | 值 | 来源 |
|---|---|---|
| 部署镜像（t70） | SHA-256 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` / **338,304 字节** | `plans/architecture-improvement/README.md`「M4 ARCH-02a 复审 N1 收口（t70）」；t70 `BUILD_ID=20261225_193714` |
| 计划记录的部署状态 | `bin == C:\yghv_pa.sys == 5FD21463…B462`/338,304；`yghvpa` STOPPED；boot `2026-12-25 18:48:25` | 同上 t70 记录（计划记录值，本轮未重新取证服务/启动时间） |
| 基线 HEAD | `6c02280`（`6c022807e06370382afa469e0258fab1cf0e67f6`），branch `main` | 本轮只读 `git log`/`git branch` |
| 构建配置 | `206+coexist+gnpt` | `records.txt` ENG/ARCH 记录字段 |
| 计划状态基线 | `TOTAL ids=22 ok=9 partial=11 rejected=0 todo=2` | `plans/architecture-improvement/schema/records.txt`（t70/t71 后） |
| 源级检查基线（本轮加入前） | `scripts=48 passes=178 selftests=122`（含 t2 前；见 t3/t6 报告与 `work/m5arch04/baseline_stats.txt`） | `plans/architecture-improvement/reports/ARCH-04-M5-verify.md`、`ARCH-04-M5-metadata-impl.md` |

说明：本轮未重算或改写镜像 hash、未重建 artifact manifest；下表/§4 中的镜像摘要仅为 `emit_current.ps1` 只读比对结果，与上述计划记录一致。

## 2. 本轮完成步骤（任务链与复审闭合）

| 任务 | 角色 | 结果 | 产物 |
|---|---|---|---|
| t1 | 规格 | 63 个 IOCTL（函数号 0x800..0x83E）、13 处 switch/分支证据、registry 6 个 cmd 与 13 项缺口、机器可读 Schema 约定；0 UNPARSED / 0 MISSING case；未改源码 | `reports/ARCH-04-M5-command-metadata-spec.md` |
| t2 | 实现 | `command_metadata.json` 单一来源（63 family / 221 op record / 6 registry cmd）+ 离线模型 + PowerShell 静态门禁并入 `run_source_checks.ps1`；新增 unittest 27 条；当时 stats 48/178/122、gate 18 PASS | `m5/{command_metadata.json,command_metadata_model.py,test_command_metadata_model.py,README.md}`、`tests/{arch04_metadata_check.ps1,run_source_checks.ps1}` |
| t3 | 首轮门禁/文档验证 | 27 unittest / gate 18 PASS / runner 48/178/122 / validate-plan PASS 22 / docs_check、source_citation_check、emit_current exit 0；为 t2 时点证据，后被 t6 计数口径取代 | `reports/ARCH-04-M5-verify.md`、`work/m5arch04/verify/**` |
| t4 | 首轮复审 | `needs_revision`：F1 switch_op `if_len` 未双向校验；F2 fallback/implicit_default/else_branch/op_range/forwarded_other/bit_branch 等非数值记录缺逐行源码校验与外部 enum/dispatcher 校验；F3 未掩码 `#if 0`/恒假预处理；F4 docs_check 被加计数例外、runner 计数不实 | — |
| t6 | 修复轮 2 | F1 `top_level_ifs(in_len==0)` 与 `if_len` 双向严格行号匹配；F2 各分支逐条源码行号/enum/dispatcher 校验，self-test 13→50、unittest 27→36；F3 `mask_c_like` 新增恒假预处理掩码（保留真实 `#else/#elif` 活跃分支）；F4 `docs_check.ps1` 恢复 t2 前原件（哈希 `5737F149…`），runner 只把 arch04 正常并入 `$scripts`（无 uncountedScripts/无排除），README/QUICKSTART/tests README 同步 51 检查器/49 计入/2 docs 与 49/233/172 | `m5/{command_metadata_model.py,test_command_metadata_model.py,README.md}`、`reports/ARCH-04-M5-metadata-impl.md`、`tests/{run_source_checks.ps1,docs_check.ps1(原样)}`、`README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md`、`work/m5arch04/**` |
| t7 | 复审轮 2 | **PASS**：F1–F4 全部独立复验闭合；元数据未改（SHA256 `243FF9EC…`）；`$TEMP` 副本变异：F1/F2 全被捕获，F3 的 `#if0/#if!1` 伪 case 掩码、`#else` 活跃 case 77/97 被捕获、`#if0` 真实 VIEW case 精确报 missing dispatch case | 复审记录（依赖结果） |
| t5 | 本归档 | 汇总基线/改动/验证/待办；仅追加 ARCH-04 `evidence_ref`/`limitations`/`next_action` 等不改计数；刷新 `docs/CURRENT.md` 只读快照 | 本报告、`records.txt`、`docs/CURRENT.md` |

## 3. 本轮改动清单（相对 ARCH-04 M5 之前状态）

**新增/实现（离线与测试侧）**

- `plans/architecture-improvement/m5/command_metadata.json`（t2 新增，t6 未改，SHA256 前缀 `243FF9EC49CFACEE`）：schema `yghv.arch04.command-metadata.v1`，63 IOCTL families、221 op records、6 registry cmds；单 IOCTL `ctl_code=(0x5947<<16)|(Function<<2)`。selector 分布：`single` 31、`switch_op` 12、`if_len` 6、`if_len_op` 2、`if_op` 7、`bit_branch` 1、`external_op` 4。
- `plans/architecture-improvement/m5/command_metadata_model.py`（1299 行，SHA256 前缀 `CE1E17A419D06D2B`）：离线解析/双向校验器，掩码注释/字符串与恒假预处理分支，`--check --self-test`。
- `plans/architecture-improvement/m5/test_command_metadata_model.py`（353 行，SHA256 前缀 `C72FEF7D48C97F90`）：36 条离线 unittest。
- `plans/architecture-improvement/m5/README.md`（40 行）：字段约定、运行方式、计数说明。
- `YuanGuardHV/tests/arch04_metadata_check.ps1`（65 行，SHA256 前缀 `875F9BDB4EB1E667`）：只读静态门禁，调用离线模型做 4 结构检查 + 50 内存变异自检。
- 报告：`reports/ARCH-04-M5-command-metadata-spec.md`（t1）、`reports/ARCH-04-M5-metadata-impl.md`（t6 重写）、`reports/ARCH-04-M5-verify.md`（t3）、本报告。
- 离线证据：`work/m5arch04/**`（`backup/` 原件与修复前备份、`r2_*` 日志、`check_stats.txt`、`r2_CURRENT.md`、本轮 `t5_*` 日志与 `t5_check_stats.txt`）。

**既有文件的最小同步（文档/工程脚本侧）**

- `YuanGuardHV/tests/run_source_checks.ps1`：在 t2 前原件备份基础上仅将 `arch04_metadata_check.ps1` 加入正常 `$scripts` 与计数（无 `uncountedScripts`、无排除分支）。
- `YuanGuardHV/tests/docs_check.ps1`：**最终恢复为 t2 前原件**（SHA256 `5737F1498B635529…`，与 `work/m5arch04/backup/docs_check.ps1` 一致）；`git status` 显示其 M 为工作树在 t2 前已有的 ENG-04 改动，非本轮修改。
- `README.md`：同步 tests 检查器 50→51、静态检查 stats 为 49 脚本 / 233 PASS / 172 自检、2 个 docs 检查器只判门。
- `docs/archive/v0.4.3/QUICKSTART.md`：同步 49 源级脚本 / 233 PASS / 172 自检。
- `YuanGuardHV/tests/README.md`：新增 `arch04_metadata_check.ps1` 说明行；计数以真实运行 stats 为准。
- `plans/architecture-improvement/schema/records.txt`：仅 ARCH-04 的 `evidence_ref`（指向本报告与各验收证据）、`limitations`（补充 M5 第一阶段仅离线、无运行时/构建、ARCH-04 仍 absent/unrun、外部子 op 只到枚举层）、`next_action`（改为 M5 phase-2 未开始）、`rollback_ref`（追加 `work/m5arch04/backup/`）；`absent | unrun`、`artifact_id=`、`replacement_id=` 与 TOTAL/GROUP 计数**均未变**。
- `docs/CURRENT.md`：由只读采集器 `emit_current.ps1 -Out docs/CURRENT.md` 重新生成（旧快照 untracked 469 → 本轮生成见 §4.3）。

**未改/未做（边界）**

- 未改 `YuanGuardHV/hv/**` 任何运行时 C/C++/头文件/ABI/IOCTL 数值；未改 `YuanGuardHV/build.bat`、未构建、未签名、未部署、未启停服务、未操作设备、未重算镜像 hash、未改 artifact manifest。
- 未 `git commit`/`git push`；未改 `.gitignore`；未改 `plans/architecture-improvement/README.md`、`QUICKSTART` 以外的其它文档状态头。
- `git status` 中的 21 项跟踪 M（`README.md`、`YuanGuardHV/build.bat`、`hv/**` 多文件、`tests/docs_check.ps1`、`tests/island_entry_check.ps1`、`tools/**` 等）以及大量 untracked（`plans/`、`work/`、`.agent-teams/` 等）是**本轮之前既有工作树状态**，本轮只产生上列 M5 相关文件/字段与工作日志；不把它们记作本轮改动。

## 4. 验证命令与输出摘要

### 4.1 t5 本轮实测（2026-12-25，cwd `D:\yuanguard`，Windows PowerShell + Python 3.12）

| # | 命令 | 退出码 | 输出摘要 | 证据 |
|---|---|---:|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1` | 0 | **55 PASS / 0 FAIL**，其中 **50 条自检**；首行 `metadata schema … 63 IOCTL families, 221 op records, 6 registry commands`；末行 `gate complete (model exit 0)` | `work/m5arch04/t5_arch04_gate.log` |
| 2 | `python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py` | 0 | `Ran 36 tests in 5.819s` / `OK` | `work/m5arch04/t5_unittest.log` |
| 3 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/t5_check_stats.txt` | 0 | 日志 364 行：**253 PASS / 0 FAIL / 3 SKIP**（3 SKIP 为 runner 内 docs 的构建期延后项，非失败）；arch04 段 57 行 = 55 PASS（含 50 self-test）；`check stats: scripts=49 passes=233 selftests=172`；`[RUN] docs_check.ps1 (second pass: against the counts just measured)` → `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**ALL SOURCE CHECKS PASS** | `work/m5arch04/t5_run_source_checks.log`、`t5_check_stats.txt`、`t5_run_source_checks_exit.txt` |
| 4 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22`（对照基线备份：records.txt 148 行不变，仅第 141/142 行字段变化；TOTAL `ok=9 partial=11 rejected=0 todo=2`、GROUP ENG/DEF/ARCH 原样） | 本轮控制台输出；与备份 `work/m5arch04/backup/records.txt.t5pre.bak` 行级 diff |
| 5 | `$env:YGHV_CHECK_STATS='D:\yuanguard\work\m5arch04\t5_check_stats.txt'; $env:YGHV_DEFER_DOC_COUNTS=$null; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（读取本轮 49/233/172 的最新 stats，无计数 SKIP） | `work/m5arch04/t5_docs_check.log`、`t5_docs_check_exit.txt` |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | 124 citations / 5 documents；123 resolved + 1 `[HIST]` + 27 fenced；`[PASS] citations: every source citation points at a real, non-blank line`；7 条自检/控制 PASS | `work/m5arch04/t5_source_citation.log`、`t5_source_citation_exit.txt` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out docs/CURRENT.md` | 0 | `wrote docs/CURRENT.md`；只读采集（见 §4.3） | `docs/CURRENT.md`、`work/m5arch04/t5_emit_current.log`、`t5_emit_current_exit.txt` |

### 4.2 归档时复核记录（t5 写入本报告与 records 之后）

- `validate-plan.ps1`：exit 0，`PASS records=22`；records.txt 与备份逐行 diff 仅第 141/142 行；TOTAL/GROUP 未改（`ok=9 partial=11 rejected=0 todo=2`）。
- `docs_check.ps1`（`YGHV_CHECK_STATS` 指向 `work/m5arch04/t5_check_stats.txt` 最新 stats，清空 `YGHV_DEFER_DOC_COUNTS`/`YGHV_BUILD_IN_PROGRESS`）：exit 0，`[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`。
- `source_citation_check.ps1`：exit 0，124 citation(s) / 5 documents / 123 resolved / 1 `[HIST]` / 27 fenced；自检 2 planted defects caught + 4 controls silent。
- `emit_current.ps1 -Out docs/CURRENT.md`：exit 0，`wrote docs/CURRENT.md`。

### 4.3 `docs/CURRENT.md` 快照

最终生成：`2026-12-25 21:23:19 +08:00`（`work/m5arch04/t5_emit_current_final.log`，exit 0）。关键行：

```text
- HEAD: 6c022807e06370382afa469e0258fab1cf0e67f6
- branch: main
- tracked_dirty (21): 21 项既有工作树 M（本轮未新增 tracked 修改）
- untracked (522): 整个工作树未跟踪条目（既有 plans/、work/、.agent-teams/ 等 + 本轮报告与工作日志）
- bin_image: size=338304 bytes, mtime=2026-12-25 19:41:09, sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462
- deployed_copy: C:\yghv_pa.sys sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 (match with bin)
- service yghvpa: STOPPED (read-only query; not started/stopped/loaded)
- plan_schema_validation: PASS records=22 (exit 0)
```

旧 `docs/CURRENT.md` 为 `19:47:38` 的 t70 后旧快照（untracked 469）；本次由 captain 补充要求在 inScope 内重跑 `emit_current.ps1 -Out docs/CURRENT.md` 刷新。过程值：`21:20:49` 首次刷新 untracked=517，`21:22:04` 为 521，收尾最终 `21:23:19` 为 **522**；该数是只读全树快照，随本轮工作日志与团队 mailbox 条目增加而变化，以 `docs/CURRENT.md` 文件本身为准。高于 captain 预估约 498 的原因是包含本阶段多轮工作日志、`work/m5arch04` 新增文件与 `.agent-teams/`（只读诊断，未手动修改），属正常全树快照。只读摘要 `bin_image` 与 `C:\yghv_pa.sys` 一致为 `5FD21463…B462` / 338,304 字节，与 §1 计划记录一致；未重建、未重算构建产物 hash。

### 4.4 复审证据摘要（t7 与历史对比）

- t2 首轮：gate 18 PASS、unittest 27、runner stats 48/178/122 —— 已被后续修复取代，仅作历史。
- t6 修复后 / t7 独立复验：gate exit 0 **55 PASS / 0 FAIL（50 self-test）**；unittest **36 OK**；runner exit 0 **253 PASS / 0 FAIL**、stats **49/233/172**、arch04 正常计入无排除；`docs_check.ps1` 已恢复 t2 前原件（`5737F149…`）；`$TEMP%` 副本变异证明 F1/F2/F3 关键缺陷（含 `#if 0`/`#if !1` 伪 case 掩码、`#else` 活跃 case 77/97、`#if0` 真实 VIEW case 漏检）全部可被捕获。

## 5. 归档收尾复核

- 报告写入后再跑：`validate-plan.ps1` exit 0 `PASS records=22`；`docs_check.ps1`（本轮 stats）exit 0 `[PASS] docs…`；`source_citation_check.ps1` exit 0；`emit_current.ps1 -Out docs/CURRENT.md` exit 0。
- 本轮未执行：构建、签名、部署、驱动加载/卸载、服务启停、性能测量、镜像/清单重算；未 commit/push；未改 `.gitignore`。

## 6. 基线对照结论

- **本轮只改文档、测试/门禁脚本、离线模型与元数据、离线工作日志**；没有修改任何运行时 C/C++、头文件 ABI、IOCTL 函数号、注册表回调或构建配置。
- 因此驱动镜像与字节数**预期不变**：基线（计划记录 t70 最新部署）`5FD21463…B462` / 338,304 字节，仍为 `C:\yghv_pa.sys` 与 `YuanGuardHV/bin/yuanguard_hv.sys`；本轮未构建/未签名/未部署，未重算或改写镜像 hash；只读采集结果与基线一致（§4.3）。
- 计划计数不变：`records=22`，`ok=9 partial=11 rejected=0 todo=2`；`ARCH-04` 仍 `absent | unrun`（第一阶段元数据/门禁不是运行时实现，不能据此升为 partial/present 或 device-current）。
- 门禁统计相对加入前基线 `48/178/122` → `49/233/172`：+1 个正常计入的脚本（arch04），+55 条 PASS（50 条为内存变异自检），172 自检含新增的 50 条；全通过。

## 7. 剩余待办（未在本轮实施）

1. **M5 phase-2 未开始**：ARCH-04 运行时侧——共享服务（shared services）与每通道鉴权/生命周期（per-channel auth/lifecycle）；需另立任务、改运行时源码并取得独立复审与实机验收；在此之前 ARCH-04 保持 `absent | unrun`。
2. **外部子 op 仅到头文件枚举层**：`PROC`(17)/`INJECT`(9)/`PT`(14)/`WIN`(4) 的 metadata 保留 `verified=false`，未校验子 dispatcher 行为；如后续需要更深覆盖，须补子 op 对应源码/分派证据。
3. **非数值分支的锚点口径**：`bitmask_clear` 的 `branch_line=4517` 为源码清除块起始 `{` 行（真实 A/D 清位在 4538–4542 `if (clr)` 块内），模型以“来源推导锚点行等值”校验；未改 metadata，后续若想改为清位语句行需单独立项并同步源/门禁。
4. **门禁性质**：模型为手写 Python 文本/结构解析镜像（掩码注释、字符串与可求值恒假预处理），不是编译执行/语义证明；依赖当前源码命名与格式。`#if defined(...)` 等未知宏按活跃处理；非常量条件表达式不掩码。
5. **未做**：本轮未重新构建镜像、未做签名/部署/实机测试/性能测量；无运行时行为变动需要实机复验；`t3` 旧 `ARCH-04-M5-verify.md` 中的 27/18/48/178/122 为历史时点数字，保留作过程证据，引用请以 t6/t7 及本报告为准。
6. **版本库**：按任务要求未 commit/push、未改 `.gitignore`；`plans/`、`work/`、`docs/CURRENT.md`、`records.txt` 等仍以未提交/未跟踪状态留在工作树，是否纳入版本库由 captain/用户另行决定。

## 8. 可供 captain 直用的结论（简短中文）

> ARCH-04 M5 第一阶段（命令元数据单一来源 + 静态门禁 + 离线模型）已实现、修复并经 round-2 复审 PASS 后归档。交付 `m5/command_metadata.json`（63 IOCTL families / 221 op records / 6 registry cmd）、离线模型与 36 条 unittest、`tests/arch04_metadata_check.ps1`（55 PASS / 0 FAIL，含 50 条内存变异自检）并正常并入 `run_source_checks.ps1`（exit 0，253 PASS / 0 FAIL，stats 49/233/172，ALL SOURCE CHECKS PASS）。本轮仅文档/测试/离线产物变化，未改运行时 C/ABI/IOCTL，未构建、未签名、未部署、未重算镜像 hash，也未 commit/push 或改 `.gitignore`；因此镜像与字节数预期不变：基线仍为计划记录 t70 部署镜像 `5FD21463…` / 338,304 字节。`records.txt` 仅追加 ARCH-04 的 `evidence_ref`/`limitations`/`next_action`/`rollback_ref`，`validate-plan` PASS `records=22`，计数不变 `ok=9 partial=11 todo=2`，ARCH-04 仍 `absent | unrun`。剩余：M5 phase-2（共享服务 + 每通道鉴权/生命周期）尚未开始，外部 PROC/INJECT/PT/WIN 子 op 仅校验到头文件枚举层（`verified=false`），后续运行时实现需另立任务并走独立复审/实机验收。

（报告结束）
