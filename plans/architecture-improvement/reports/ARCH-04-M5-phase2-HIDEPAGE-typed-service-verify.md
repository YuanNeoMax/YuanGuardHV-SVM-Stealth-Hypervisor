# ARCH-04 M5 phase-2 — HIDEPAGE typed shared service 独立验证（t3）

- 任务：t3 / verification（attempt `5081feda-5a0e-4129-af18-a070a1ff4c5f`，成员 `verifier`）
- 日期：2026-12-26（Asia/Hong_Kong）
- 结论：**PASS（仅源码级 / 离线静态验证）**。全部验收门禁独立复跑 exit 0，实测统计与文档一致；未构建、未签名、未部署、未加载/卸载驱动、未操作设备、未重算镜像 hash、未 commit/push。
- 证据目录：`work/m5arch04/phase2-hide/verify/`（全部 `.log` / `.exit.txt` / `check_stats.txt` / `CURRENT.md`）。
- 环境：Windows PowerShell 5.1（`powershell -NoProfile -ExecutionPolicy Bypass -File`）；Python 3.12.10（`D:\DevTools\Python312\python.exe`）；工作目录 `D:\yuanguard`；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（main）。

## 1. 验收判据与实测结果

| # | 契约判据 | 实测 | 证据（verify/ 下） |
|---|---|---|---|
| 1 | `hide_service_source_check.ps1` exit 0；m5 unittest（hide + 全量）通过；`python test_hide_service_model.py --check-source` exit 0 | **PASS**：PS 包装 exit 0；直接 `--check-source` exit 0（51 mutations）；hide unittest `Ran 45 tests … OK` exit 0；m5 全量 `Ran 107 tests … OK` exit 0 | `hide_service_source_check.log/.exit.txt`；`hide_check_source.log/.exit.txt`；`unittest_hide.log/.exit.txt`；`unittest_m5_full.log/.exit.txt` |
| 2 | `run_source_checks.ps1 -StatsPath work/.../verify/check_stats.txt` exit 0 且 stats 与文档计数同步一致 | **PASS**：exit 0；`check stats: scripts=51 passes=235 selftests=174`；`ALL SOURCE CHECKS PASS`；日志 489 行、255 行 `[PASS]`、0 行 `[FAIL]`；docs 二次 pass 通过；README/QUICKSTART/tests README/m5 README 计数与 stats 一致 | `run_source_checks.log`、`run_source_checks.exit.txt`、`run_source_checks.elapsed.txt`、`check_stats.txt` |
| 3 | `validate-plan.ps1` PASS records=22；`docs_check.ps1`（`YGHV_CHECK_STATS`=最新 stats）exit 0；`source_citation_check.ps1` exit 0；`emit_current.ps1` 输出到 `verify/CURRENT.md` 与基线 `5FD21463…`/338,304 对照（不重算镜像 hash） | **PASS**：`PASS records=22` exit 0；docs_check exit 0（43 md / 25 links / 88 records / highest 9.783，无 SKIP/DEFER）；citations exit 0（124 citations / 5 docs，123 解析到真实非空行、1 条 [HIST]）；emit_current exit 0，`bin_image`/`deployed_copy` 均为 338,304 bytes、sha256 `5FD21463…3B462`，与基线一致；`service yghvpa: STOPPED` | `validate_plan.log/.exit.txt`；`docs_check.log/.exit.txt`；`source_citation_check.log/.exit.txt`；`emit_current.log/.exit.txt`、`CURRENT.md` |
| 4 | 日志/退出码存 `work/m5arch04/phase2-hide/verify/`，结论写入本报告 | **PASS**：所有日志与退出码均在 `work/m5arch04/phase2-hide/verify/`；本报告即结论 | 同目录文件清单（下节） |

## 2. 实际命令、退出码与关键输出

| # | 命令 | exit | 关键输出（真实） |
|---|---|---:|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\hide_service_source_check.ps1` | 0 | `[PASS] HIDE service source gate: real C projections/info/reason/mapping/fail-closed/lock-IRQL and 51 negative self-test mutations hold` |
| 2 | `python -B -X utf8 plans\architecture-improvement\m5\test_hide_service_model.py --check-source` | 0 | `[PASS] HIDE typed service source gate: real C service/adapters projection, info, reason, mapping, fail-closed, engine lock/IRQL and 51 mutations all hold` |
| 3 | `python -B -X utf8 -m unittest discover -s plans\architecture-improvement\m5 -p test_hide_service_model.py -v` | 0 | `Ran 45 tests in 3.583s` / `OK`（42 parity + 3 SourceGateTests） |
| 4 | `python -B -X utf8 -m unittest discover -s plans\architecture-improvement\m5 -p "test_*model.py" -v` | 0 | `Ran 107 tests in 10.227s` / `OK`（45 hide + 26 ETW + 36 metadata） |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\run_source_checks.ps1 -StatsPath work\m5arch04\phase2-hide\verify\check_stats.txt`（后台作业完整运行后回收） | 0 | 日志 489 行，255 `[PASS]` / 0 `[FAIL]`；含 `[RUN] hide_service_source_check.ps1` → `[PASS] HIDE service source gate: … 51 negative self-test mutations hold`；`check stats: scripts=51 passes=235 selftests=174  (written to D:\yuanguard\work\m5arch04\phase2-hide\verify\check_stats.txt)`；`[RUN] docs_check.ps1 (second pass: against the counts just measured)` → `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；`ALL SOURCE CHECKS PASS`；耗时 239,235 ms |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans\architecture-improvement\schema\validate-plan.ps1` | 0 | `PASS records=22` |
| 7 | `$env:YGHV_CHECK_STATS=<verify>\check_stats.txt; $env:YGHV_DEFER_DOC_COUNTS=$null; $env:YGHV_BUILD_IN_PROGRESS=$null; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（单行 PASS，无 SKIP/DEFER，证明计数比对实际执行） |
| 8 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\source_citation_check.ps1` | 0 | `124 citation(s) in 5 document(s); 123 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 2 planted defects caught / 4 controls silent；仅 `[INFO]` 同名多副本提示 |
| 9 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tools\emit_current.ps1 -Out work\m5arch04\phase2-hide\verify\CURRENT.md` | 0 | `wrote D:\yuanguard\work\m5arch04\phase2-hide\verify\CURRENT.md`；只读采集（`git rev-parse`/`git status`、读取既有 `bin_image` 与 `C:\yghv_pa.sys`、`sc.exe query yghvpa`、只读调用 validate-plan）；未覆盖 `docs/CURRENT.md` |

过程说明（如实记录）：第 5 项首次以前台方式调用时因 run_code 外层 120,000 ms 超时被中断，未产出 stats/退出码；随后写入 `verify/run_source_checks_launcher.ps1` 并以 `tools.pwsh` 后台作业（`pwsh-283370719dc747dc`）从头完整运行同一命令直至结束（`DONE exit=0 elapsed_ms=239235`），`verify/check_stats.txt` 即本次完整运行的产物，非沿用旧值。

## 3. 统计与文档计数同步核对

- 本次 runner 写入 `verify/check_stats.txt` 原文：`scripts=51 passes=235 selftests=174`（无尾换行，与 runner 写法一致）。
- runner 日志内部一致：51 个 `[RUN]` 脚本 + 1 次 docs 二次 pass = 52 条 `[RUN]`；`hide_service_source_check.ps1` 在 `etw_service_source_check.ps1` 之后执行并计入 passes/selftests（不在排除名单）。
- 磁盘对照：`YuanGuardHV/tests/*.ps1` 共 55 个（含 2 个运行器 `run_source_checks.ps1` / `run_map_checks.ps1`）→ 53 个检查器；排除 2 个 docs 检查器后计入 PASS 条数的为 51 个，与 stats 的 51 scripts 一致。
- 文档声明逐处对照（均等于实测 51/235/174 与 tests 53 个检查器）：
  - `README.md:48` `51 个脚本 / 235 条 PASS / 174 条自检`；`README.md:173` `tests/ 检查器（53 个脚本 + 2 个运行器）`；`README.md:301` `51 个脚本 / 235 条 PASS，含 174 条自检`；`README.md:403` 构建期检查器 51 个脚本 + 2 个运行器；`README.md:471` 53 个静态检查器、其中 51 个计入 PASS；`README.md:572` 51 个脚本 / 235 条 PASS / 174 条自检。
  - `docs/archive/v0.4.3/QUICKSTART.md:63` `51 个源级脚本 / 235 条 PASS（含 174 条自检…）`。
  - `YuanGuardHV/tests/README.md:257` `run_source_checks.ps1 当前清单 51 个脚本 / 235 条 PASS / 174 条自检（scripts=51 passes=235 selftests=174…）`；第 33 行新增 `hide_service_source_check.ps1` 表行存在。
  - `plans/architecture-improvement/m5/README.md:49` HIDEPAGE 加入后的实测统计 `scripts=51 passes=235 selftests=174`、tests 53 个检查器；第 47 行的 `50/234/173` 为上一阶段历史陈述，非当前声明。
- `docs_check.ps1`（`YGHV_CHECK_STATS` 指向本次 stats，`YGHV_DEFER_DOC_COUNTS` 未设置）退出 0 且日志无 `[SKIP]`/`[DEFER]`，说明 README/QUICKSTART 的 `N scripts / M PASS` 声明已按本次实测值实际比对通过；`docs_check.ps1:564-627` 的 tests 目录检查器计数（`*.ps1` 排除 `run_*`）亦通过。

## 4. emit_current 与基线对照（只读采集，不重算镜像 hash）

`verify/CURRENT.md` 由 `emit_current.ps1 -Out` 现场采集，只读取既有产物与只读查询，不运行构建器、不重算镜像 hash：

| 字段 | verify/CURRENT.md（本次 2026-12-26 00:15:59 +08:00） | 基线 work/m5arch04/phase2-hide/CURRENT.md（00:07:18） | 对照 |
|---|---|---|---|
| `HEAD` / `branch` | `6c022807…0e67f6` / main | 同 | 一致 |
| `bin_image` | `size=338304 bytes, mtime=2026-12-25 19:41:09, sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` | 同 | **一致（5FD21463… / 338,304）** |
| `deployed_copy` | `C:\yghv_pa.sys sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 (match with bin)` | 同 | 一致 |
| `service yghvpa` | `STOPPED (read-only query; not started/stopped/loaded)` | 同 | 一致 |
| `plan_schema_validation` | `PASS records=22 (exit 0)` | 同 | 一致 |
| `historical_gate_stats` | `scripts=51 passes=235 selftests=174`（既有 ignored `tests/check_stats.txt`，标注非本次运行） | 同 | 一致 |

两份 `CURRENT.md` 的 `tracked_dirty`/`untracked`/`collected_at_local` 等字段不同，仅因采集时刻与目录不同；镜像/部署副本/服务/计划校验四项与基线逐字一致。本次 `verify/CURRENT.md` 未改写 `docs/CURRENT.md`。

## 5. 只读旁证（不替代门禁结论）

- 关键文件行数/哈希与 t2 报告一致：`yghv_hide_service.h` 60 行 `FD588050…0618`；`yghv_hide_service.c` 64 行 `BB7B5C86…A3BC`；`hide_service_model.py` 742 行 `32CCF4E3…F7C2`；`test_hide_service_model.py` 1898 行 `FDFE6537…565F`；`hide_service_source_check.ps1` 57 行 `82EBA215…E1F5`；`control_device.c` 6058 行 `C9126750…2781`；`yghv_regchan.c` 418 行 `B070D3FE…F5E7`；`build.bat` 317 行 `1719B8E2…0379`；`run_source_checks.ps1` 573 行 `D110B74D…8163`；`command_metadata.json` 3718 行 `D8D4A6CD…6141`。
- 引擎未改：`yghv_hide.h`（`67040422…EBBB`）与 `yghv_hide.c`（`7520F508…6F28`）同 `backup/manifest.sha256` 及备份副本逐字节哈希一致；`control_device.c`/`yghv_regchan.c`/`build.bat` 当前哈希与备份不同（即 t2 预期迁移改动），备份文件本身与 manifest 一致。
- runner 运行前后快照（`verify/pre_run_hashes.txt` 与运行后哈希）：`yghv_hide.h`、`yghv_hide.c`、`yghv_hide_service.h`（`FD588050…0618`）、`yghv_hide_service.c`、`YuanGuardHV/tests/check_stats.txt`（`83095399…2430`，未被本次运行改写）、`command_metadata.json` 均未变化。
- 本次未修改 `YuanGuardHV/**`；仅新增 `work/m5arch04/phase2-hide/verify/**` 与本报告。

## 6. 证据目录清单（work/m5arch04/phase2-hide/verify/）

- 日志 + 退出码：`hide_service_source_check.log/.exit.txt`、`hide_check_source.log/.exit.txt`、`unittest_hide.log/.exit.txt`、`unittest_m5_full.log/.exit.txt`、`run_source_checks.log/.exit.txt`、`validate_plan.log/.exit.txt`、`docs_check.log/.exit.txt`、`source_citation_check.log/.exit.txt`、`emit_current.log/.exit.txt`。
- 数据与采集：`check_stats.txt`（`scripts=51 passes=235 selftests=174`）、`CURRENT.md`、`run_source_checks.elapsed.txt`（`239235`）、`run_source_checks_launcher.ps1`、`pre_run_hashes.txt`。

## 7. 边界与未证明事项

- 本轮只做读取、离线模型/unittest、内存变异负自测、源码级门禁与只读采集；**未构建/编译/链接/签名/部署，未加载/卸载驱动，未做设备 IOCTL 或 registry 操作，未重算镜像 hash，未改写 manifest，未 commit/push**。
- `hide_service_model.py` 是手写行为镜像，不能证明编译器生成代码、真实 IRQL/并发或注册表 ACL；真实编译与实机验证需另行授权，不在本轮结论内。
- 文档/引用门禁只证明被扫描范围内的链接、计数、记录与引用有效；不证明源码语义等价（由 `--check-source` 真实 C 源码门禁与离线 parity 模型承担）。
