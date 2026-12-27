# M3 实机补证记录整合报告（t7 / records-integrator）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：records-integrator（记录维护；**没有** 执行 `sc start`/`sc stop`、部署、加载/卸载、故障注入、重启、复制/覆盖 `C:\yghv_pa.sys`、构建、commit/push、改 `.gitignore`）
- 任务：t7（attempt 1，attempt_id `787d32b7-b2de-44e5-bfc8-1f3aba4cc2d7`）
- 结论：依据 captain 2026-12-20 03:58–04:10 实机报告与 t6 独立复审（两轮后 PASS，C1/C2/C3 已关闭）更新记录：**DEF-05 `present/device-current`；ARCH-03 `partial/device-current`（显示 🟡 PART，不计入 ok，不写成 present）；`TOTAL ids=22 ok=7 partial=13 rejected=0 todo=2`**；`validate-plan.ps1` → `PASS records=22`；`docs_check`、`source_citation_check` PASS；`emit_current.ps1` 已重跑。另：t5 清单预期但归档日志未出现的 NO_DEVICE 运行期 LOG_INFO 标签已按实况注明（见 §2）。

## 1. 写入范围与实际改动

| 文件 | 改动 |
|---|---|
| `plans/architecture-improvement/schema/records.txt` | 顶部 CURRENT values 注释与 `TOTAL`/`GROUP DEF` 行重算；DEF-05 五行更新（`present | device-current`）；ARCH-03 五行更新（`partial | device-current`）；ENG/ARCH 组行不变。 |
| `plans/architecture-improvement/README.md` | 顶部计划状态/最近同步；M3 检查项 DEF-05、ARCH-03、NO_DEVICE 三条；「M3 执行记录」规范记录行改为最终口径、原“未做/待做”标注为 01:55 时点；「M3 补证记录（t1–t5）」加时点说明横幅（原文保留）；新增「M3 补证实机记录（2026-12-20 03:58–04:10；t6 复审 PASS；t7 记录维护）」；§7 后续入口更新为 M3 完成、下一步 M4 ARCH-01a reserve。 |
| `plans/architecture-improvement/reports/M3-fault-injection-impl.md` | 追加「§6 实机补证回填（t7 引用 device 报告）」：FI-2/3/4 `wait passes used` 实测 `0x4e20`（非 `<0x4e20`）、while 预算退出后采样 `stoppedNow=0xc==waitFor` 真分支正确执行；FI-4 实测 `stopped=0xa`/`deferred=0x2`、迟到 normal returned、ASM +1 归因为推断；F2 残留实测确认；NO_DEVICE 及证据范围。 |
| `plans/architecture-improvement/reports/M3-device-confirmation-checklist.md` | 顶部标题改为「已执行；原判据保留作历史」，新增「执行状态（t7 标注）」结果表与偏差/证据范围指引；原状态行与 §2 标题标注为已被取代/执行前模板；§1–§8 原判据保留。 |
| `docs/HANDOFF_NEXT_SESSION.md` | 重写为 04:27 同步版：实机结果、DEF-05 device-current、ARCH-03 当前态与显示规则、偏差/限制/证据范围踩坑、M4 下一步（ARCH-01a reserve；先读 `m2/ARCH-01-npt-ownership.md` 与 `m2/npt_model.py`）、F3/residual/owner-phase 待办、工具速查、新窗口开工提示词。 |
| `docs/CURRENT.md` | 由 `tools/emit_current.ps1` 重新生成（唯一手工不编辑的状态文件）：`collected_at_local=2026-12-20 04:30:25 +08:00`（最终稿后重跑；此前一次为 04:28:10），bin/deployed D49DA108…/320,384 match，服务 STOPPED，`plan_schema_validation: PASS records=22`。 |
| `plans/architecture-improvement/reports/M3-fault-injection-records-t7.md`（新增，本文件） | t7 汇总与验证记录。 |

未触碰：`docs/HANDOFF.md`（image-hash 仍 D49DA108… 未变，无需改；本轮无行号引用变化）、`docs/PLAN.md`、任何源码（`YuanGuardHV/hv/**`、`build.bat`）、测试/门禁脚本、`YuanGuardHV/bin/**`、`C:\yghv_pa.sys`、`work/**`、`logs/**`、`plans/architecture-improvement/reports/evidence-M3-20261220/**`、`.gitignore`、`.agent-teams/`。未 commit、未 push。

## 2. t7 只读核对的实机证据

- **read-first 文档**：`M3-fault-injection-device-20261220.md`（106 行，含 §4.1 证据范围与 C1-C3 修订后版本）、`M3-fault-injection-device-review.md`（222 行，§8 第二轮：C1/C2/C3 全部关闭，最终 PASS）、`M3-device-confirmation-checklist.md`、`M3-fault-injection-impl.md`、`schema/records.txt`、`README.md`、`docs/HANDOFF_NEXT_SESSION.md`。
- **6 份归档 progress.log 实读哈希与关键行**（与 t6 复审 §5.1 完全一致）：

| 文件 | 行数 | SHA-256 | 关键直接观测（raw 行号） |
|---|---|---|---|
| `fi1.progress.log` | 46 | `5C57461B9FBE8A6C96744E5F26C50900FD84E044BE35F795683599BA945E1FE8` | 32 `hv ncr3=…c7b3c000`；33-34 dev link/`YuanGuardHV_9e1d9821`；37 `fi: entry mid fail injected`；38-39 reaper 0/0；40-41 rollback reaped 0/live 0；42-46 NPT/reserve 清理 |
| `fi2.progress.log` | 104 | `6499B20DE7BFE5595FE2CF6DE16EA1B9971282CDF43911A999A8855A877410E4` | 37 marker idx=1；44-45 target idx=1/status `0x00000000c0000001`；86-89 barrier `created=0xc ready=0x6 failed=0x1 waits=0x0`；90-92 asked/stopped=0xc、`wait passes used=0x4e20`；93-94 reap 0xc/0；95 `hv entry rc=0xffffffffc0000001`；96-97 rollback reap 0/0；98-99 rollback reaped 0/live 0；100-104 NPT/reserve 清理 |
| `fi3.progress.log` | 81 | `AF2C33EA0EBC3BDC2F5E7C60BF500D3BD963261A5C9FED40FF27BBEFF4343B1A` | 37 stall idx=1；60-63 barrier `created=0xc ready=0xb failed=0x0 waits=0x2710`；64 `released idx=0x1`；65-66 target idx=1/status `0xc0000001`；67-69 asked/stopped=0xc、`wait passes used=0x4e20`；70-71 reap 0xc/0；72 `hv entry rc=0xffffffffc00000b5`；73-76 rollback reap 0/0、reaped 0/live 0；77-81 清理 |
| `fi4.progress.log` | 104 | `A1E6458692369CEEE4F1D6EAE063175E3B43639A68231B05BE9F3E3CC32D1F4B` | 37 marker idx=1；44-45 target idx=1/status `0xc0000001`；85-88 barrier `created=0xc ready=0x6 failed=0x1 waits=0x0`；89 asked=0xc；90 **stopped=0xa**；91 `wait passes used=0x4e20`；92 **deferred=0x2**；93 live core threads=0xc；94 `hv entry rc=0xffffffffc0000001`；95 迟到 `hv core thread returned: status=0x0000000000000000`；96-97 reap 0xc/0；98 rollback reaped=0xc；99 live=0；100-104 清理 |
| `nodevice.progress.log` | 63 | `982D11E7DF7793E0F28C4829D921F7E438AD846E32F24CFDD30415B81A65741B` | 28 `npt set ok`；31 regchan started=1；33 `hv coexist dispatch`；34 notify rc=0；59-62 barrier `created=0xc ready=0xc failed=0x0 waits=0x1`；63 `hv entry rc=0x0`；全文无 `dev: link name`/`YuanGuardHV_` |
| `nodevice-stop.progress.log` | 111 | `FA05C754328CAA03763D380E17D0B8567E1BDC136CE02DF174978D4568D087E2` | 69-70 reap 0xc/0；88-93 vpd residual `before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；97 hide live=0；98 live vpd after clear=0；111 live vpd at end of unload=0 |

- **t7 只读实测**：`evidence-M3-20261220/` 6 份日志与 `work/device-fi/` 同名原始副本 SHA-256 全部相等；`work/device-fi/yghv_pa.D49DA108.backup.sys`、`YuanGuardHV/bin/yuanguard_hv.sys`、`C:\yghv_pa.sys` 三者均 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`/320,384 字节；`bin/artifact_manifest.json` `generated_at=2026-12-20 04:04:25 +08:00`、image/deployed 均 D49DA108…/320384；`sc.exe query yghvpa` → `STATE : 1 STOPPED`；`C:\Windows\yghv_progress.log` SHA-256 `FA05C754328CAA03763D380E17D0B8567E1BDC136CE02DF174978D4568D087E2`（= nodevice-stop 归档）；`LastBootUpTime=2026-12-20 00:33:37`；最新 Minidump `122026-17734-01.dmp` mtime `2026-12-20 00:33:55`；System 日志近 2 小时无 1001/6008；`git log -1` HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（2026-12-13），无新提交。
- **源码/构建未变**：`build.bat` `8FC1B2B3…01B194C2`、`main.c` `9937C29D…51A9BFDF4`、`yghv_hv.cpp` `2C069A6E…03C68F22`、`control_device.c` `9FBE4685…85EB4F`，与 t5/t4 时相同（t7 未改）。
- **发现的记录口径差异（已在本次更新中纠正）**：t5 清单 §4.5 曾预期 `nodevice.progress.log` 出现运行期 `control device: NOT CREATED (YGHV_NO_DEVICE build)` 行；t7 对 6 份归档日志与 `C:\Windows\yghv_progress.log` 检索该串为 **0 处**，t6 复审的 NO_DEVICE 判定也不依赖该行。本次在清单顶部执行状态、README、records.txt（ARCH-03 limitations）与 NEXT 踩坑 17 中如实注明：运行期生效以无 `dev: link name`/无 `DeviceName`/PS `state` error 0x2/健康屏障/干净卸载读数为准；t4 的镜像 ASCII 字面量静态证据（NO_DEVICE 归档镜像 1 处）不变。未修改 `M3-fault-injection-device-20261220.md`/`device-review.md` 等被审文档。

## 3. 规范记录更新摘要（`schema/records.txt`）

### 3.1 计数重算（按 `validate-plan.ps1` 的 Show-State）

| 记录 | implementation | verification | 显示 |
|---|---|---|---|
| ENG-06 | present | device-current | OK |
| DEF-01..04, DEF-06（不变） | present | device-current | OK |
| **DEF-05（升级）** | present | **device-current** | **OK** |
| ENG-04/05（不变） | present | built-current | PART |
| DEF-07/08/10（不变） | present | built-current | PART |
| ENG-01..03/07、DEF-09、ARCH-01/02（不变） | present/partial | static | PART |
| **ARCH-03（验证层升级）** | **partial** | **device-current** | **PART**（不计入 ok） |
| ARCH-04/05（不变） | absent | unrun | TODO |

- 结果：ENG `total=7 ok=1 partial=6 rejected=0 todo=0`（不变）；DEF `total=10 ok=6 partial=4 rejected=0 todo=0`（原 ok=5 partial=5）；ARCH `total=5 ok=0 partial=3 rejected=0 todo=2`（不变）；`TOTAL ids=22 ok=7 partial=13 rejected=0 todo=2`。

### 3.2 DEF-05（`present | device-current`）

- `evidence_ref`：新增 `reports/M3-fault-injection-device-20261220.md`、`reports/M3-fault-injection-device-review.md`、`reports/evidence-M3-20261220/`（6 progress.log + backup sys）；保留 design/impl/review/gates/checklist/review-record 与既有 M3-lifecycle-ledger/M3-device。
- `artifact_id`：`build_20261220_032751+D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84+bin/artifact_manifest.json`（恢复后的默认件，bin==deployed）；并列出四个实机候选哈希：FI-1 `426683AC…99C2CD`/320,384、FI-2 `91CEC674…5B3E6B`/320,384、FI-3 `323F7DB7…EC8569`/320,896、FI-4 `E670BD2D…905AD`/320,384。
- `limitations`：写入 FI-1..FI-4 实测通过与偏差（FI-2/3 `wait passes used=0x4e20` 达上限、while 预算退出后采样 `stoppedNow=0xc==waitFor`、真分支正确；FI-4 `stopped=0xa`/`deferred=0x2` vs 设计 `0xb`/`0x1`、迟到 normal returned、ASM +1 归因为推断、不得把期望写成实测）；F2 残留（VPD/sharedVpData/MSRPM 不释放，仅线程句柄/ctx 回收）；真 `liveNow!=0` 驻留分支无上机宏、仍静态/离线；仅单目标核 `CORE=1`（12 核主机 `created=0xc`）；F3 待办；证据范围（归档 6 份 progress.log + backup；`sc` 退出码/157s/逐场景注册表与设备检查/10s 进程活动为现场观察未归档；只读环境佐证最终状态）；00:33 0xCE 为修复前旧镜像。
- `next_action`：DEF-05 设备失败注入门禁已满足（FI-1..FI-4 PASS，带已记录偏差），无进一步 DEF-05 设备门禁待办；可选未来仅测试未覆盖范围（其它目标核/核数），须另行确认；F3 加固；失败 Exit residual 清理另开 M3/ARCH-03 小项。

### 3.3 ARCH-03（`partial | device-current`）

- `build_config`/`source_refs`：补充 NO_DEVICE 候选（`BUILD_ID=20261220_032335`、`9D5D2A36`、295,296 字节）、FI-1..4 同配置与实机部署/恢复说明、device 报告引用。
- `evidence_ref`：新增 device 报告、device-review、evidence 目录。
- `artifact_id`：`build_20261220_032335+9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F+logs/m3-gates-t4/no-device/bin/artifact_manifest.json`（实机验证的 NO_DEVICE 候选）与 `build_20261220_032751+D49DA108…+bin/artifact_manifest.json`（恢复后默认件）。
- `limitations`：明确 `implementation=partial`（显示 PART，非 present/ok）：布尔槽位台账已实机验证，但正式 owner/phase/init/quiesce/fini/幂等性元数据仍缺；写明 NO_DEVICE 实机读数（RUNNING→STOPPED、屏障 12/12/0/1、`hv entry rc=0`、无 dev link/name、DeviceName absent、PS state error 0x2、卸载 `freed=0xc`/`slots cleared=0xc`/`reason=0`/`hide live=0`/`live vpd at end=0`，无新 1001/6008、boot 未变）；写明运行期 NO_DEVICE 标签 0 处及判定依据；FI 回滚/闸门证据摘要与偏差；F2 残留、真驻留未上机、仅单 CORE=1、F3 待办、证据范围。
- `next_action`：正式 owner/phase 台账仍 open；NO_DEVICE 候选与回滚闸门已实机测试（无进一步 M3 设备门禁）；F3 加固；失败 Exit residual 清理另开后续项；可选其它核心/多核测试须另行明确确认。

## 4. 实机结论要点（供复核，不改写 device 报告）

| 场景 | 判定 | 关键偏差/限制 |
|---|---|---|
| FI-1 | PASS | `hv ncr3=…` 为正常 trace（C1 已勘误）；回滚 reaper 0/0、live 0；无 0xCE |
| FI-2 | PASS（带时序偏差） | `wait passes used=0x4e20` 达 20000 上限（设计 `<0x4e20` 未满足）；预算退出后采样 `stoppedNow=0xc==waitFor`，真分支 devirt+reap 12/0；`hv entry rc=0xffffffffc0000001`；回滚 0/0、live 0 |
| FI-3 | PASS（带时序偏差） | `waits=0x2710`、`released` 早于 pfail；`wait passes used=0x4e20` 达上限；`hv entry rc=0xffffffffc00000b5`；回滚 0/0、live 0；`sc start` 约 157 s 后 exit 121（现场观察） |
| FI-4 | PASS（保守假分支；带计数偏差） | 实测 `stopped=0xa`/`deferred=0x2`（非 0xb/1）；`wait passes used=0x4e20`；`live core threads=0xc` 为句柄槽计数；entry rc 前无 reap、之后迟到 normal returned；回滚 reap 12/0、reaped=0xc、live=0、无 rollback deferred；F2 残留 |
| NO_DEVICE=1 | PASS | 屏障 12/12/0/1、`hv entry rc=0`、无设备发布/DeviceName、PS error 0x2（现场观察）、卸载 freed=0xc/live=0、无新崩溃；运行期 NO_DEVICE 标签行未出现在 progress.log |

- 复审：t6 两轮后 PASS；C1（FI-1 `hv ncr3` must-not 错误）、C2（证据范围限定）、C3（预算退出措辞/FI-4 推断归因）均关闭；残留非阻断观察为设计/清单保留上机前原始阈值，阅读时对照 device 报告偏差（本次已在清单顶部加执行状态与偏差表，原文判据保留作历史）。

## 5. t7 门禁复跑（实际执行，均在文档改动之后）

| 命令（workdir `D:/yuanguard`） | 退出码 | 实际输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `121 citation(s) in 5 document(s); 120 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations`；自检全 PASS；两条 `[INFO]` 同名歧义提示（README.md 6 处、build.bat 2 处）非失败 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；collected_at_local `2026-12-20 04:30:25 +08:00`（文档定稿后最终一次；此前 04:28:10）；bin/deployed D49DA108… match；service STOPPED；`plan_schema_validation: PASS records=22 (exit 0)`；untracked 44 项含本报告 |

- 引用数 121 与 t5 相同（未新增/删除 docs 下的源码行号引用；NEXT 新写入的 `main.c:5245`/`main.c:5294` 等已被 source_citation_check 接受）。
- `CURRENT.md` 已由最终一次 `emit_current.ps1` 生成，其 untracked 列表包含本报告（44 项）；`CURRENT.md` 末尾 "No device-current claim" 是采集器固定措辞（只读采集/静态断言层），不代表 records 的 device-current 无据。

## 6. 证据层级与仍存限制

- DEF-05：`present/device-current`（实机 FI-1..FI-4 PASS，带已记录偏差；F2 残留、真驻留未上机、单核 CORE=1、F3 仍为限制）。
- DEF-06：`present/device-current`（正常路径 D49DA108 既有实机 + 本轮 NO_DEVICE 正常路径）。
- ARCH-03：`partial/device-current`（布尔台账、回滚、停止闸门、NO_DEVICE 运行期已实测；正式 owner/phase 元数据缺失 → implementation 仍 partial，显示 PART，不计入 ok）。
- t7 未执行任何设备操作；所有实机结论均引用 captain 的 device 报告、t6 复审与归档 progress.log；t7 仅做只读复核。
