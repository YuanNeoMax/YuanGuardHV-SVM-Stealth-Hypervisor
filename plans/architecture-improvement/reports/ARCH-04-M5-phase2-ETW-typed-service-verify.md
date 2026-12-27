# ARCH-04 M5 phase-2 — ETW typed shared service 验证报告（独立门禁与文档核对）

- 任务：t3 / verification（attempt `68adc749-ccd7-4f07-92d3-9bebff63f4f6`，成员 `verifier`）
- 日期：2026-12-25（Asia/Hong_Kong）；验证窗口 22:08:40–22:16 左右（开始快照见 `work/m5arch04/phase2-etw/verify/`）
- 结论：**PASS**。离线 parity 模型/unittest、arch04 元数据门禁、源级全量检查、plan schema、引用检查、docs 计数一致性、CURRENT 只读采集全部通过；未构建、未签名、未部署、未加载/卸载、未操作设备、未重算镜像 hash、未 commit/push。
- 对象：t2 实现报告 `plans/architecture-improvement/reports/ARCH-04-M5-phase2-ETW-typed-service-impl.md`、设计 `plans/architecture-improvement/reports/ARCH-04-M5-phase2-ETW-typed-service-design.md`；被验证的改动为新增 `hv/common/yghv_etw_service.h`、`hv/features/yghv_etw_service.c` 与 `plans/architecture-improvement/m5/etw_service_model.py`、`test_etw_service_model.py`，以及 `control_device.c`、`yghv_regchan.c`、`build.bat`、`m5/command_metadata.json`、`m5/README.md` 的适配器/锚点/清单同步。

## 1. 证据目录（`work/m5arch04/phase2-etw/verify/`）

| 文件 | 内容 |
|---|---|
| `unittest_etw.log` / `.exit.txt` | 新增 parity 模型 unittest（23 条）真实输出与退出码 |
| `unittest_all.log` / `.exit.txt` | m5 全量 unittest（59 条 = 36 既有 + 23 新增） |
| `unittest_metadata.log` / `.exit.txt` | 既有 command metadata unittest（36 条）复核 |
| `arch04_metadata_check.log` / `.exit.txt` | `arch04_metadata_check.ps1` 完整输出（55 行）与退出码 |
| `run_source_checks.log` / `.exit.txt` | `run_source_checks.ps1` 全量输出（364 行）与退出码 |
| `check_stats.txt` | 本次 `run_source_checks.ps1 -StatsPath` 实写的最新统计 |
| `validate_plan.log` / `.exit.txt` | `validate-plan.ps1` 输出与退出码 |
| `source_citation_check.log` / `.exit.txt` | 引用检查输出与退出码 |
| `docs_check.log` / `.exit.txt` | 以最新 stats 为 `YGHV_CHECK_STATS` 的 docs 检查 |
| `neg_control_stats.txt` / `docs_check_negative_control.log` / `.exit.txt` | 负面对照：stats 的 passes 改为 232 后 docs_check 应失败（证明确实读取该 stats） |
| `emit_current.log` / `.exit.txt` / `CURRENT.md` | 只读采集输出与快照（30,077 B） |

## 2. 实际执行的命令、真实输出与退出码

所有命令均在仓库根 `D:\yuanguard` 执行；退出码取自进程 `$LASTEXITCODE` 并单独写入 `*.exit.txt`。unittest 使用 `python -B` 且 `PYTHONDONTWRITEBYTECODE=1`，运行后 `plans/architecture-improvement/m5/__pycache__` 不存在（未污染源树）。

| # | 命令 | 退出码 | 真实输出摘要 |
|---|---|---:|---|
| 1 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p test_etw_service_model.py -v` | 0 | `Ran 23 tests in 0.007s` / `OK` |
| 2 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py" -v` | 0 | `Ran 59 tests in 5.634s` / `OK`（23+36） |
| 3 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py` | 0 | `Ran 36 tests in 5.855s` / `OK` |
| 4 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1` | 0 | 55 行；首行 `[PASS] metadata schema yghv.arch04.command-metadata.v1: 63 IOCTL families, 221 op records, 6 registry commands`；末行 `[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)`；耗时约 5.3s |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-etw/verify/check_stats.txt` | 0 | `check stats: scripts=49 passes=233 selftests=172  (written to work/m5arch04/phase2-etw/verify/check_stats.txt)`；`ALL SOURCE CHECKS PASS`；`[RUN]` 50 行（49 个脚本 + docs 第二遍）、`[FAIL]` 0 行；日志尾部含 layer dependency PASS、op table PASS、arch04 gate PASS、docs PASS；耗时 268s（后台运行完成） |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + 6 行 self-test PASS + `2 planted citation defects caught, 4 controls silent` |
| 8 | `$env:YGHV_CHECK_STATS = D:\yuanguard\work\m5arch04\phase2-etw\verify\check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` |
| 9 | （负面对照）`$env:YGHV_CHECK_STATS = ...\verify\neg_control_stats.txt`（`scripts=49 passes=232 selftests=172`）同上脚本 | 1 | `[FAIL] README.md claims 233 PASS for 49 scripts, check_stats.txt says 232`（×3）、`[FAIL] docs/archive/v0.4.3/QUICKSTART.md ...`、`docs_check: 4 documentation inconsistency(ies)` |
| 10 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-etw/verify/CURRENT.md` | 0 | `wrote work/m5arch04/phase2-etw/verify/CURRENT.md`；耗时约 5.1s；`docs/CURRENT.md` 前后 SHA-256 均为 `A272F78D502F8CC6A3FD720BDF7DE6D7F510F124D68AD8944AB66B5E98B95D26`（未被覆盖） |

### 2.1 新增 23 条 parity unittest 清单（`unittest_etw.log`）

- `ServiceContractTests`（8）：`test_query_success_fills_only_query_fields`、`test_query_failure_matrix`、`test_apply_success_layout_and_baseline_lifecycle`、`test_apply_failure_matrix`、`test_stats_layout_and_read_only`、`test_mode_is_passed_through_unvalidated`、`test_verify_checks_only_systemcall_bit`、`test_bad_request_is_internal_and_zeroes_response`
- `IoctlParityTests`（8）：`test_query_success`、`test_query_failure_matrix_and_last_status_retention`、`test_clear_restore_stats_sequence_parity`、`test_apply_failure_scenarios_parity`、`test_restore_verify_fail_parity`、`test_buffer_boundary_gate_parity`、`test_unknown_ioctl_ops_are_unchanged`、`test_bad_req_fails_closed_in_ioctl`
- `RegistryParityTests`（5）：`test_query_apply_success_and_mode_truncation`、`test_registry_failure_paths_parity`、`test_registry_output_exposes_only_seven_six_words`、`test_registry_unknown_cmd_parity`、`test_bad_req_fails_closed_in_registry`
- `CrossChannelParityTests`（2）：`test_shared_last_status_is_visible_from_ioctl`、`test_shared_baseline_and_counters_across_channels`

模型为手写 Python 行为镜像（`plans/architecture-improvement/m5/etw_service_model.py`），上述通过仅为离线模型/unittest 结果，不等于编译产物或真实驱动 IRQL/并发的执行证明（与 t2 报告 §3 限制一致）。

## 3. stats 与文档一致性

- 本次 stats：`scripts=49 passes=233 selftests=172`，与 m5 README 的计数说明一致；与 t2 报告记录相同，**计数未变化**，故无需同步 README/QUICKSTART/tests README 的计数，本次也未修改任何文档计数。
- `docs_check.ps1` 无显式参数，按脚本逻辑依次取 `YGHV_DOCS_ROOT` 派生路径 → `$env:YGHV_CHECK_STATS` → 临时默认；本次以 PowerShell 环境变量 `YGHV_CHECK_STATS=<verify/check_stats.txt 绝对路径>` 传入，并在命令中打印 `YGHV_CHECK_STATS_target=D:\yuanguard\work\m5arch04\phase2-etw\verify\check_stats.txt`。
- 负面对照（仅把副本 `neg_control_stats.txt` 的 `passes` 改为 232）使 docs_check 退出 1 并报 4 处文档不一致，证明 docs_check 使用的是传入的本次 stats 而非旧缓存；随后 `docs_check.exit.txt` 仍为 0（真实 stats 的结果）。
- `emit_current.ps1` 第 28-29 行读的是仓库内 ignored 的 `YuanGuardHV/tests/check_stats.txt`（历史统计 `scripts=47 passes=171 selftests=120 ; mtime=2026-12-13 13:17:42`），并以 `historical_gate_stats` 标注“NOT this run”；新快照与基线该行一致，非本次门禁统计。

## 4. CURRENT 快照与基线核对（只读采集，未重算镜像 hash）

命令：`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-etw/verify/CURRENT.md`（脚本仅调用 `Get-FileHash` 读取既有 `YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys`，不改写、不构建、不签名）。

新快照（`work/m5arch04/phase2-etw/verify/CURRENT.md`，30,077 B，collected_at_local `2026-12-25 22:15:05 +08:00`）与基线 `docs/CURRENT.md`（collected_at_local `2026-12-25 21:23:19 +08:00`，SHA-256 `A272F78D…95D26`）逐字段对照：

| 字段 | 新快照 | 基线 `docs/CURRENT.md` | 结论 |
|---|---|---|---|
| `HEAD` | `6c022807e06370382afa469e0258fab1cf0e67f6` | 同 | 一致 |
| `branch` | `main` | 同 | 一致 |
| `build_config_source` | `logs/run_build729.ps1 (206 + coexist + gnpt)` | 同 | 一致 |
| `bin_image` | `size=338304 bytes, mtime=2026-12-25 19:41:09, sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` | 同 | **一致**（338,304 字节；`5FD21463…93B462`） |
| `deployed_copy` | `C:\yghv_pa.sys sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 (match with bin)` | 同 | **一致** |
| `service yghvpa` | `STOPPED (read-only query; not started/stopped/loaded)` | 同 | 一致（仅 `sc.exe query` 只读） |
| `historical_gate_stats` | `scripts=47 passes=171 selftests=120 ; mtime=2026-12-13 13:17:42` | 同 | 一致（历史文件，非本次统计） |
| `plan_schema_validation` | `PASS records=22 (exit 0)` | 同 | 一致（emit_current 内部再次调用 validate-plan.ps1） |
| `collected_at_local` | `2026-12-25 22:15:05 +08:00` | `2026-12-25 21:23:19 +08:00` | 预期差异（采集时刻） |

全文件 17 行中仅 3 行不同：`collected_at_local` 行；`tracked_dirty (22)` 对基线 `(21)`；`untracked (557)` 对基线 `(522)`。

- `tracked_dirty` 唯一新增项为 ` M YuanGuardHV/hv/features/yghv_regchan.c`。原因是基线 `docs/CURRENT.md` 采集于 21:23:19，早于 t2 写入该文件（文件 mtime 2026-12-25 21:40:51；`control_device.c` mtime 21:40:34；t2 新增文件/模型 mtime 21:51:57–21:53:22）；t2 改前的备份 `work/m5arch04/phase2-etw/backup/YuanGuardHV__hv__features__yghv_regchan.c` SHA-256 为 `E52A13F3…`，当前为 `12C782C0…`（与 t2 报告一致）。即该差异属于 t2 在旧快照之后的正常改动，不是本次验证造成的源码变化。
- `untracked` 增加的是 t1/t2 新增的 service 头/源文件、模型与测试、t1/t2 报告、t2 各阶段 work 产物（`work/m5arch04/phase2-etw/**`）、团队归档/收件箱文件，以及本次 `verify/` 下的日志/退出码/stats/CURRENT 等；无既有 tracked 文件被本次验证改动。
- 验证窗口内未执行任何构建/签名/部署脚本；`YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys` 的 mtime 均仍为 2026-12-25 19:41:09、大小 338,304 字节、SHA-256 `5FD21463…93B462`；仓库内无 22:08:40 之后修改的 `*.sys/*.pdb/*.cat`。

## 5. 验证前后哈希留痕（只读 Get-FileHash，未写入镜像或 manifest）

| 文件 | SHA-256（验证前后一致） |
|---|---|
| `YuanGuardHV/bin/yuanguard_hv.sys` | `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`（338,304 B，mtime 19:41:09） |
| `C:\yghv_pa.sys` | `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`（与 bin 一致） |
| `YuanGuardHV/hv/common/yghv_etw_service.h` | `A8BBB3F1541EA1D7D5534376D0B4515971627682A761A121B0D6C4B746146A05` |
| `YuanGuardHV/hv/features/yghv_etw_service.c` | `2F24D6E2D6A8BDA622B573B4AF787E2B6D456F6965BDC51FF54CE1CF44F1F9F3` |
| `YuanGuardHV/hv/control/control_device.c` | `C18BE213C01812396E2677547F63FD2AA75A09761EDE75DC89198B4D84894279` |
| `YuanGuardHV/hv/features/yghv_regchan.c` | `12C782C0EAF793768401B737B22A3762099186AD9F418AD2FCFE17F7AD1C3884` |
| `YuanGuardHV/hv/features/yghv_etw.c` | `0864F3B767FFB2F53826BE6A3F81FA67A6ABE6C9D353FAD4D165ED9DDD78F870` |
| `YuanGuardHV/hv/common/yghv_etw.h` | `3F624F44C06EB18839F78BD5094EA8CFF89700EE2C782994CF89EC37C1C2CD08` |
| `YuanGuardHV/hv/common/control_ioctl.h` | `D95A52D7B57FD5231DE34B474A167220E2D1166AD8BB9222C3761E93D279C511` |
| `plans/architecture-improvement/m5/etw_service_model.py` | `BDD9605D56214E1A0C3685CA69456FAB72BBD2A831EA7AEC7B3441F82119136B` |
| `plans/architecture-improvement/m5/test_etw_service_model.py` | `8501A8C49DD21F3325612E5AAA93DB62BB3545E2D923D5E83401A59772F13F48` |

上述 `yghv_etw_service.h/.c`、`etw_service_model.py`、`test_etw_service_model.py`、`control_device.c`、`yghv_regchan.c` 的哈希与 t2 实现报告 §1 所列一致；`yghv_etw.c`、`yghv_etw.h`、`control_ioctl.h` 未被本次 pilot 改动（引擎/线协议头保持不变）。

## 6. 未做 / 不做声明

- 未运行 `build.bat`、未编译/链接、未生成或修改 `*.sys/*.map/*.pdb`、未签名、未部署到 `C:\yghv_pa.sys`、未 `sc start/stop` 或加载/卸载驱动、未使用客户端/IOCTL/registry 实机读写。
- 未运行 `verify_artifact.ps1`、未刷新 `artifact_manifest.json`、未重算镜像/映射 hash；仅只读 `Get-FileHash` 与 `emit_current.ps1` 采集。
- 未修改 `YuanGuardHV/hv/**`、`YuanGuardHV/tests/**`、plans/m5 源码或任何文档计数；未 commit/push。本任务仅新增/写入 `work/m5arch04/phase2-etw/verify/**` 与本报告。
- 局限：门禁为静态/文本与离线模型；不证明真实编译产物、链接告警、真实 IRQL/池分配或并发锁安全，亦不代表 regchan ACL/实机行为通过。

## 7. 验收结论对照

1. 新 parity 模型/unittest、`arch04_metadata_check.ps1`、`run_source_checks.ps1` 均退出 0，真实输出与退出码已存 `work/m5arch04/phase2-etw/verify/`（§2 第 1–4 行）。
2. `validate-plan.ps1` 输出 `PASS records=22`；`docs_check.ps1` 以最新 stats 的 `YGHV_CHECK_STATS` 运行并通过（负面对照退出 1 证明读取）；`source_citation_check.ps1` PASS；`emit_current.ps1` 输出至 `work/m5arch04/phase2-etw/verify/CURRENT.md`，`bin_image` 与基线 `5FD21463…`/338,304 一致，差异仅为采集时刻与 t2 产出导致的 untracked/tracked_dirty 列表变化（§3–§4）。
3. 未构建/签名/部署/设备操作/重算镜像 hash；结论与证据见本报告与 `verify/`。

最终判定：**PASS（verification，无阻断发现）**。

## 8. 报告落盘后的复核（仅只读复跑）

写入本报告后，以同一份最新 stats 再次只读运行三项，确认新增报告未破坏门禁：

| 命令 | 退出码 | 输出摘要 | 日志 |
|---|---:|---|---|
| `YGHV_CHECK_STATS=work/m5arch04/phase2-etw/verify/check_stats.txt` → `docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `work/m5arch04/phase2-etw/verify/docs_check_postreport.log` / `.exit.txt` |
| `source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + self-test 全部通过 | `work/m5arch04/phase2-etw/verify/source_citation_check_postreport.log` / `.exit.txt` |
| `validate-plan.ps1` | 0 | `PASS records=22` | `work/m5arch04/phase2-etw/verify/validate_plan_postreport.log` / `.exit.txt` |

最终状态复核（`work/m5arch04/phase2-etw/verify/commands.txt` 定稿后再次只读运行）：`docs_check.ps1`（`YGHV_CHECK_STATS=work/m5arch04/phase2-etw/verify/check_stats.txt`）exit **0**（`[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`）；`source_citation_check.ps1` exit **0**（`[PASS] citations: every source citation points at a real, non-blank line`）；`validate-plan.ps1` exit **0**（`PASS records=22`）。日志：`docs_check_final.log`、`source_citation_check_final.log`、`validate_plan_final.log`（均含对应 `.exit.txt`），位于 `work/m5arch04/phase2-etw/verify/`。

## 9. 独立复审 — t2 F1/F2 收尾后的复核（attempt `21ffc6fd-642c-4543-8e17-f8576744796a`）

- 轮次：t2 验证（成员 `verifier`），2026-12-25 23:02–23:08（Asia/Hong_Kong），工作区 `D:\yuanguard`，HEAD `6c022807…`。以实读工作树为准；未改任何运行时 C、门禁逻辑或既有前几轮证据，未重算镜像 hash。
- 新增日志目录：`work/m5arch04/phase2-etw/verify/r2/`（含 `commands.md` 命令—退出码—日志对照表）；旧 `verify/CURRENT.md` 先归档为 `r2/prev_verify_CURRENT.md` 再按验收指定路径重新输出。`verify/check_stats.txt` 已由本轮 runner 重写为 `scripts=50 passes=234 selftests=173`。
- 输入核对：本次独立复跑前实测 `etw_service_source_check.ps1` 54 行、`run_source_checks.ps1` 567 行、`test_etw_service_model.py` 1389 行、impl 报告 166 行；`README.md` 584 行、`docs/archive/v0.4.3/QUICKSTART.md` 182 行、`YuanGuardHV/tests/README.md` 256 行、`plans/architecture-improvement/m5/README.md` 43 行，与 t1 交接一致（`docs/QUICKSTART.md` 在工作区不存在）。

| # | 命令（`D:\yuanguard` 下） | 退出码 | 实测输出摘要 | 日志（`verify/r2/`） |
|---|---|---:|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/etw_service_source_check.ps1` | 0 | `[PASS] ETW service source gate: real C projections/info/reason/mode/fail-closed and 21 negative self-test mutations hold` | `etw_gate_ps.log` / `.exit.txt` |
| 2 | `python -B plans/architecture-improvement/m5/test_etw_service_model.py --check-source` | 0 | `[PASS] ETW typed service source gate: real C service/adapters projection, info, reason, mode, fail-closed and 21 mutations all hold` | `check_source_direct.log` / `.exit.txt` |
| 3 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p test_etw_service_model.py -v` | 0 | `Ran 26 tests in 1.337s` / `OK`（23 parity + 3 SourceGateTests） | `unittest_etw.log` / `.exit.txt` |
| 4 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py" -v` | 0 | `Ran 62 tests in 6.794s` / `OK`（26 ETW + 36 metadata） | `unittest_all.log` / `.exit.txt` |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-etw/verify/check_stats.txt` | 0 | `[RUN] etw_service_source_check.ps1` → `[PASS] ETW service source gate: ... 21 negative self-test mutations hold`；`check stats: scripts=50 passes=234 selftests=173  (written to work/m5arch04/phase2-etw/verify/check_stats.txt)`；docs 二次 PASS；`ALL SOURCE CHECKS PASS`；日志无 `[FAIL]` 行 | `run_source_checks.log` / `.exit.txt`（`check_stats.txt` 在 `verify/`） |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `validate_plan.log` / `.exit.txt` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + 6 行 self-test PASS + `2 planted citation defects caught, 4 controls silent` | `source_citation_check.log` / `.exit.txt` |
| 8 | `$env:YGHV_CHECK_STATS=<verify/check_stats.txt 绝对路径>; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `docs_check.log` / `.exit.txt` |
| 9 | 负面对照：`YGHV_CHECK_STATS=<verify/r2/neg_control_stats.txt，仅 passes=233>；` 同上脚本 | 1 | `[FAIL] README.md claims 234 PASS for 50 scripts, check_stats.txt says 233`（×3）、`[FAIL] docs/archive/v0.4.3/QUICKSTART.md claims 234 PASS for 50 scripts, check_stats.txt says 233`、`docs_check: 4 documentation inconsistency(ies)` | `docs_check_neg_control.log` / `.exit.txt`、`neg_control_stats.txt` |
| 10 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-etw/verify/CURRENT.md` | 0 | `wrote work/m5arch04/phase2-etw/verify/CURRENT.md`（72,830 B，`collected_at_local 2026-12-25 23:08:08 +08:00`） | `emit_current.log` / `.exit.txt`、`verify/CURRENT.md` |

### 9.1 stats 与文档一致性

- 本轮 runner 实写 `scripts=50 passes=234 selftests=173`；与 `README.md`（静态检查行 `50 个脚本 / 234 条 PASS / 173 条自检`，`tests/` 目录 `52 个检查器`，其中 50 个计入 PASS、2 个 docs 只判门）、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md` 第 256 行、`plans/architecture-improvement/m5/README.md` 第 43 行及 impl 报告 §6 一致，未发现不一致。负面对照 exit 1（§9 第 9 行）证明 docs_check 确实读取本轮 `YGHV_CHECK_STATS` 而非旧缓存；随后主 docs_check exit 0。
- 计数自 t1 交接后未变化，本轮未改任何文档计数或源码；测试计数为 26 条 ETW（23 parity + 3 SourceGateTests）、全量 62 条，与 `m5/README.md` 第 13 行和 impl 报告一致。

### 9.2 CURRENT 快照与只读哈希（未重算镜像 hash）

- `emit_current.ps1` 前后读取：`YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys` 均 `SHA-256 5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`、338,304 B、mtime `2026-12-25 19:41:09`；`docs/CURRENT.md` SHA-256 前后均为 `A272F78D502F8CC6A3FD720BDF7DE6D7F510F124D68AD8944AB66B5E98B95D26`（未被覆盖）。仅只读 `Get-FileHash` 与 `emit_current.ps1` 采集。
- 新快照 `verify/CURRENT.md` 对基线 `docs/CURRENT.md` 逐行对照（17 行仅 3 行不同）：`collected_at_local` 由 `2026-12-25 21:23:19 +08:00` 变为 `2026-12-25 23:08:08 +08:00`；`tracked_dirty (22)` 对基线 `(21)`，唯一新增项为 ` M YuanGuardHV/hv/features/yghv_regchan.c`（t2 改动，mtime 21:40:51，早于本轮窗口）；`untracked (1040)` 对基线 `(522)`，新增全部位于 `work/**`（含 `work/m5arch04/phase2-etw/verify/**`、`r2/**`）、`plans/**` 与 `.agent-teams/archive/**` 等既有未跟踪产物，无 tracked 文件因此改动。
- 一致字段：HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`、branch `main`、`build_config_source`、`bin_image`（`size=338304 bytes, mtime=2026-12-25 19:41:09, sha256=5FD21463…93B462`）、`deployed_copy`（同哈希，match with bin）、`service yghvpa STOPPED`（只读 `sc.exe query`）、`historical_gate_stats`（`scripts=47 passes=171 selftests=120`，历史文件，非本轮统计）、`plan_schema_validation PASS records=22 (exit 0)`。
- 窗口后检查：23:00 以后 `YuanGuardHV/`、`plans/`、`docs/` 下无既有源码/文档被本轮验证改写（仅新增本报告编辑与 `verify/r2/**`）；`plans/architecture-improvement/m5` 下无 `__pycache__`；关键 C 源 mtime 仍为 `yghv_etw_service.c` 21:51:57、`yghv_etw_service.h` 21:53:22、`control_device.c` 21:40:34、`yghv_regchan.c` 21:40:51。

### 9.3 边界与结论

- 未运行 `build.bat` 或任何编译/链接/签名/部署/加载/卸载驱动命令，未做设备 IOCTL/registry 实机读写，未运行 `verify_artifact.ps1` 或重算镜像/映射 hash，未修改 `YuanGuardHV/**`、`plans/architecture-improvement/m5/**`、`docs/**` 或记录文件，未 commit/push；仅写入本报告与 `work/m5arch04/phase2-etw/verify/**`。
- 局限同前：证据为静态/文本门禁与离线 Python 模型/unittest，不代表真实编译产物、链接告警、真实 IRQL/池分配或并发锁安全，也不代表 regchan ACL/实机行为通过。

最终判定（独立复审轮次）：**PASS（verification，无阻断发现）**。
