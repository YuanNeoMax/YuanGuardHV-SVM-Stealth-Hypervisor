# ARCH-03 构建前置：docs 检查器计数与 main.c 行号漂移同步（t65 / records-integrator）

- 日期：2026-12-20 17:09–17:17（本地，Asia/Shanghai）
- 角色：records-integrator（仅文档/记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t65（attempt 1，attempt_id `b509245f-9de4-40f5-8e87-8710ad8e9f77`）；fi-impl 的 t64（ARCH-03 正式 owner/phase 资源元数据台账）新增 `YuanGuardHV/tests/resource_ledger_check.ps1` 并加入 `tests/run_source_checks.ps1`，同时改 `hv/main.c`（6352→6490 行）。
- 实读依据：`work/m3arch03/backup/main.c.t65pre.bak`（`8896A8CF…`/6352 行）→ 当前 `main.c`（`CF12A485…`/6490 行，mtime 17:02:34）；`work/m3arch03/check_stats_probe.txt` = `scripts=48 passes=178 selftests=122`（17:08:35）；`work/m3arch03/run_source_checks_probe.log`；`work/m3arch03/drift.txt`；tests 目录实盘：非 `run_*` 的 `.ps1` **50** 个 + `run_*.ps1` **2** 个（`Get-ChildItem -File -Filter *.ps1 | Where-Object Name -notmatch '^run_'`）。
- **结果**：README/QUICKSTART 计数与 tests 目录数已同步；`PLAN.md`/`HANDOFF.md` 中因 `main.c` +138 漂移的 live 引用已同步（fenced/`[HIST]` 历史转录保留）。**`docs_check.ps1` 使用当前最新计数 `work/m3arch03/check_stats_probe.txt`（48/178/122）PASS（exit 0，无 SKIP）**；`validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS（133 citations / 132 resolved / 1 `[HIST]` / 31 fenced）。

## 1. 计数同步（48 脚本 / 178 PASS / 122 自检；tests 检查器 50）

| 文件:行 | 旧 | 新 |
|---|---|---|
| `README.md:48` | `47 个脚本 / 171 条 PASS / 120 条自检` | `48 个脚本 / 178 条 PASS / 122 条自检`（门禁 191 PASS / FAIL 0 不变） |
| `README.md:173` | `tests/  检查器（49 个脚本 + 2 个运行器）` | `tests/  检查器（50 个脚本 + 2 个运行器）` |
| `README.md:301` | `**47 个脚本 / 171 条 PASS**，含 120 条自检` | `**48 个脚本 / 178 条 PASS**，含 122 条自检` |
| `README.md:403` | `### 构建期检查器（tests\，47 个脚本 + 2 个运行器）` | `### 构建期检查器（tests\，48 个脚本 + 2 个运行器）` |
| `README.md:471` | `49 个静态检查器…（其中 47 个计入 PASS 条数，2 个 docs 检查器只判门）` | `50 个静态检查器…（其中 48 个计入 PASS 条数，2 个 docs 检查器只判门）` |
| `README.md:572` | `# 47 个脚本 / 171 条 PASS / 120 条自检` | `# 48 个脚本 / 178 条 PASS / 122 条自检` |
| `docs/archive/v0.4.3/QUICKSTART.md:63` | `**47 个源级脚本 / 171 条 PASS**（含 **120** 条自检…` | `**48 个源级脚本 / 178 条 PASS**（含 **122** 条自检…`（+2 map 脚本、客户端 86/18、IOCTL 60 等其余原文未动） |

- `YuanGuardHV/tests/README.md`（251→252 行，`D62F9850…`）：在源级检查表 `stub_stack_contract.ps1` 行后新增 **`resource_ledger_check.ps1`** 行：**ARCH-03 owner/phase 元数据台账**——只读 `hv/main.c`，验证 13 个资源的正式元数据表 `g_res_desc`（owner/class/顺序/回滚顺序：5 个 ENTRANCE 在 8 个 DATA 之前）、获取与回滚站点的运行时 phase 调用（ACQUIRED / QUIESCING / RELEASED）、编译期 `_Static_assert`；自检在内存中植入两个缺陷（缺 RELEASED；ENTRANCE 顺序排在 DATA 之后）并要求各自 FAIL，不改源码。该文件原本无脚本总数/PASS 计数声明（仅 L33 历史文字“十一个检查器…”谈 docs_check 为何存在，不改写历史）。
- 其它候选未动：`docs/HANDOFF.md:562/1700/1779/2162/8138`、`docs/archive/v0.4.3/YUANMOD_HANDOFF_CURRENT.md`、`docs/YUANMOD_HANDOFF_CURRENT.md` 等旧计数均为历史记录/代码块示例（如 L8138 位于 fenced 输出块），docs_check 只对根 `README.md` 与 `docs/archive/v0.4.3/QUICKSTART.md` 做计数门；`README.md:35` 的 `47⬜`、`:175` 的“模型 checker”、registry/reserve 模型 120 行等与检查器计数无关，未动。

## 2. `main.c` 行号漂移（6352 → 6490，+138；非均匀）

- 备份 `work/m3arch03/backup/main.c.t65pre.bak` = `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574`/6352 行（= t58pre 后的 t63/t57 基线）；当前 `main.c` `CF12A485FF52479C6B36C4E05BCFC6BCD460B3B6AAA08DBC2E061102F99D4654`/6490 行/282,082 字节（17:02:34）。
- 独立 SequenceMatcher：两版本 6352/6490 行，多处 insert hunk 分布在旧 5396 之后（第一处插在旧 5395 后 → 新 5396–5471 等），故**只能逐引用映射**：`old 679/734/4891/5039` 等位于首次改动之前保持 SAME；`5451→5538`、`5476→5568`、`5577→5693`、`5578→5694`、`5589→5710`、`5688→5814`、`5940→6073`、`5990→6124`。
- 全量扫描 `docs/PLAN.md`、`docs/HANDOFF.md`、`docs/HANDOFF_NEXT_SESSION.md`（以及 docs 其它 md，历史归档为旧版本快照不在门禁范围）：受影响 live 引用 11 行，已逐一 old/new 行文本 SAME 核对：

| 文件:行 | 旧 → 新 | 新行实读 |
|---|---|---|
| `PLAN.md:242` | `main.c:5940` → **`main.c:6073`** | `goto entry_failed;` |
| `PLAN.md:244` | `main.c:5476` → **`main.c:5568`** | `{` |
| `PLAN.md:244` | `main.c:5990` → **`main.c:6124`** | `LOG_ERROR("hv: control device init failed 0x%x", sv);` |
| `HANDOFF.md:2846` | `main.c:5940` → **`main.c:6073`** | `goto entry_failed;` |
| `HANDOFF.md:5515` | `main.c:5451` → **`main.c:5538`** | `* still owned (not confirmed terminated), do NOT free protect/NPT/VPD/` |
| `HANDOFF.md:6715` | `main.c:5476` → **`main.c:5568`** | `{` |
| `HANDOFF.md:6716` | `main.c:5990` → **`main.c:6124`** | `LOG_ERROR("hv: control device init failed 0x%x", sv);` |

- **未改（fenced 代码块内历史转录，drift.txt 列为 2828/2829/2830 等）**：`HANDOFF.md:2828`（```c 块内 `main.c:5578`）、`:2829`（`main.c:5589`）、`:2830`（`main.c:5688`）——这些是历史文章引用旧行号的代码示例，保留原文（t65 曾误改 2828–2830，随后按 fenced 规则还原，最终哈希确认这些行仍为 5578/5589/5688）；`:3784`（```c 块内 `// main.c:5578`）；`:6710`（``` 块内 `[FAIL] … main.c:5577 …` 历史门禁输出）。`HANDOFF.md:1399`（734）、`:2825`（679）、`:2846`（584）、`:3227`（4891）、`:7669`（5039）为 SAME 未动；`HANDOFF_NEXT_SESSION.md` 无 `main.c:NNNN` 引用（t63 版里 `:5508-5519`、`:5940`、`:5990` 等是旧树简写锚点，t64/后续记录任务再按实读刷新；本任务未改 NEXT，因为 t64 仍在进行中，避免与后续记录收口重复）。`source_citation_check` 显示 fenced 31 条（含这些示例）。

## 3. 最终门禁（改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/work/m3arch03/check_stats_probe.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（**无 SKIP**；用最新计数 48/178/122，tests 目录 50 ↔ README 50） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `133 citation(s) in 5 document(s); 132 resolved to a real, non-blank line; 1 line(s) marked [HIST], 31 inside fenced blocks`；`[PASS] citations`；自检 6 项全 PASS |

- **注意（t4 统计文件过期）**：任务提示的 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt` 仍是 **03:36:14 的旧值 `scripts=47 passes=171 selftests=120`**（t4 归档文件；`YuanGuardHV/tests/check_stats.txt` 亦为 13:17:42 的 47/171/120 旧文件）。用它单独跑 docs_check 会报 5 处 “README/QUICKSTART claims 48 scripts, check_stats.txt says 47”——这是**统计文件陈旧**而非文档错误；用 t64 实测的 `work/m3arch03/check_stats_probe.txt`（17:08:35，`scripts=48 passes=178 selftests=122`）即 **PASS**。t65 未改写任何 stats 文件（非本任务写权；`logs/m3-gates-t4/` 为 t4 归档，不应覆盖）。待 t64 干净默认构建时 `run_source_checks.ps1` 会正常产出新的 `tests/check_stats.txt`（48/178/122，在 runner 末尾写入）与 docs_check 第二轮；建议 captain/gate-runner 在干净重建后用新 stats 复跑 docs_check，或后续记录任务刷新 `logs/m3-gates-t4/check_stats.txt` 的归档说明（该目录应视为历史快照）。
- 改后文件哈希：`README.md`（根）584 行 `10E459A0A3D4B8426D355136D0F1D22210F928D02075668AECB1398BB76EE87B`，35,485 字节，17:13:24（LF）；`docs/archive/v0.4.3/QUICKSTART.md` 182 行 `3FAA6CBCA5785D70C61B1DB4F0AC788C6863090C48887166DB1525AD4C6C6883`，12,770 字节（LF）；`YuanGuardHV/tests/README.md` 252 行 `D62F9850BFAC491B21CC608F62BF7AB94AC57EEB732351EB81457665D9859E65`，14,813 字节（LF）；`docs/PLAN.md` 588 行 `0E105419DA50F8E187E2D886405F836C1F770BF5850582779EBD917F83002A0E`，83,167 字节（LF）；`docs/HANDOFF.md` 8150 元素 `49730A1DE4CFBD7A9BE4CAFA45DD5DA456C84A634DE1FFA700184C6E64277A21`，497,759 字节，17:13:58（LF 无 BOM）；image-hash L8071 未改 `058f0a7f…`。
- 只读复核（t65 未改源码/检查器/bin/部署）：`main.c` `CF12A485…`/6490（17:02:34，fi-impl t64 改；备份 `work/m3arch03/backup/main.c.t65pre.bak` = `8896A8CF…`/6352）；`tests/resource_ledger_check.ps1` `B85DA5D6…`/243 行/15,486 字节（17:04:15）；`tests/run_source_checks.ps1` `5F4600ED…`/559 行/35,403 字节（17:04:26；新脚本加在 `unload_resource_check.ps1` 之后、`docs_check.ps1` 之前，L247/L253/L254）；`yghv_hv.cpp` 仍 t58 版（9593 行 `4675CFF8…`）；`bin/yuanguard_hv.sys` == `C:/yghv_pa.sys` == `058F0A7F…`/338,304（16:07:23，未变）；`yghvpa` STOPPED；未 commit/push。

## 4. 说明

- 本次仅记录/文档同步；`tests/README.md` 的计数方面原本没有显式 “N 脚本 / M PASS” 声明，故只补新脚本行；若后续有空可再补一句总览（非必需）。
- t64 的 ARCH-03 记录收口（records.txt/README §1.2 ARCH-03 行/NEXT/部署口径/模型与门禁报告引用）待 t64 干净重建、复审与实机等后续任务处理，本任务未改 records.txt/NEXT（NEXT 中 t63 写的 `main.c` 简写锚点与 `source_refs` 在 t64 收口时再刷新）。
