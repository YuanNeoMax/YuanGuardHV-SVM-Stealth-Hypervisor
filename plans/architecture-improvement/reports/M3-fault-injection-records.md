# M3 补证记录整合报告（t5 / records-integrator）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：records-integrator（记录维护；**没有** 执行构建、部署、`sc start`/`sc stop`、加载/卸载、故障注入、重启、复制/覆盖 `C:\yghv_pa.sys`、commit/push、改 `.gitignore`）
- 任务：t5（attempt 1，attempt_id `ce583dcf-2dbc-45ab-b55e-fe5688ba7c5e`）
- 结论：依据 t1–t4 实际证据更新 DEF-05/ARCH-03 记录与文档；两者**均未升级**——`DEF-05 present/built-current`、`ARCH-03 partial/static`；`validate-plan.ps1` → `PASS records=22`，`docs_check.ps1` → PASS，`source_citation_check.ps1` → PASS。

## 1. 写入范围与实际改动

| 文件 | 改动 |
|---|---|
| `plans/architecture-improvement/schema/records.txt` | 头部计数同步注释；DEF-05 五行（`implementation/verification` 保持 `present/built-current`，更新 `build_config`、`source_refs`、`evidence_ref`、`artifact_id`、`limitations`、`next_action`）；ARCH-03 五行（保持 `partial/static`，更新 `build_config`、`source_refs`、`evidence_ref`、`artifact_id`、`limitations`、`next_action`）。TOTAL/GROUP 计数未变（ok=6 partial=14 rejected=0 todo=2）。 |
| `plans/architecture-improvement/README.md` | 顶部计划状态/最近同步；M3 检查项 DEF-05、ARCH-03、NO_DEVICE 三条状态说明；「M3 执行记录」之后新增「M3 补证记录（t1–t5）」（候选镜像表、静态复审、门禁、NO_DEVICE 澄清、F2/读数陷阱/不可上机分支/FI-3 墙钟/F3/O1 局限）；§7 后续入口更新。 |
| `plans/architecture-improvement/reports/M3-fault-injection-impl.md` | 落实 t3 F2：§5 第 75 行“继续全拆”加限定（不代表失败 Exit 已释放全部资源），并在第 76 行新增「复审 F2 补充」条目：释放残留 VPD 的 `yghv_hv_free_residual_vpd` 只在正常卸载 `main.c:5245` 调用、`yghv_hv_unregister_all_vpd` 只在正常卸载 `main.c:5294` 调用；FI-2/FI-3/FI-4 失败 Exit 均未调用这两个函数，残留 VPD/sharedVpData/MSRPM，只有线程句柄/ctx 被回收，不得称“全部资源释放”。 |
| `docs/HANDOFF.md` | 仅 4 处 `yghv_hv.cpp` 行号引用（见 §3 F1），其余内容未动。 |
| `docs/HANDOFF_NEXT_SESSION.md` | 重写为 03:55 同步版：当前状态入口、阶段报告清单、已完成表新增「M3 补证（t1–t5）」行；踩坑项 2 补行号漂移说明、新增 11–14（FI 隔离/默认守卫、F2 与读数语义、NO_DEVICE 运行期标签澄清、FI-3 墙钟）；待办表更新 DEF-05/H2/H3/NO_DEVICE/ARCH-03/F3/residual 清理；硬约束、工具速查与新窗口开工提示词同步。 |
| `plans/architecture-improvement/reports/M3-device-confirmation-checklist.md`（新增） | 给用户的实机上机确认清单：候选镜像路径/哈希/大小/BUILD_ID、回退点（D49DA108 与 `D:\yuanguard_baseline_20261219\` 的 9296DB9D…）、逐项确认框、共同前置/取证步骤、FI-1..FI-4 与 NO_DEVICE 的预期日志与通过/失败判据、停止条件、恢复步骤、上机后补记录要求。**待用户确认，未执行。** |
| `plans/architecture-improvement/reports/M3-fault-injection-records.md`（新增，本文件） | t5 汇总与验证记录。 |

未触碰：任何源码（`YuanGuardHV/hv/**`、`build.bat`）、测试/门禁脚本、`YuanGuardHV/bin/**`、`C:\yghv_pa.sys`、`logs/**` 下的构建与门禁归档、`docs/CURRENT.md`、`docs/PLAN.md`、`.gitignore`、`.agent-teams/`。未 commit、未 push。

## 2. t5 只读核对的证据（写记录前实际读取）

- 真实镜像：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` = `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`，320,384 字节（mtime 2026-12-20 03:31:40）；`C:/yghv_pa.sys` 同哈希、320,384 字节（mtime 01:49:14）。`bin/artifact_manifest.json`：`generated_at=2026-12-20 03:36:52 +08:00`、`source_commit=6c022807…`、`build_config=206+coexist+gnpt`、image D49DA108…/320,384、deployed D49DA108…、signer `CN=YuanGuardHV Test`、`tracked_dirty_count=10`。
- `sc.exe query yghvpa`（只读查询）：`STATE : 1 STOPPED`，`WIN32_EXIT_CODE : 0`。
- 默认构建日志 `logs/build_729.log`：`# BUILD_ID=20261220_032751 started=03:27:51 step=206`；行 304 `ALL SOURCE CHECKS PASS`；行 442 `ALL MAP CHECKS PASS`；行 445 signed；行 454 image D49DA108…/320384；行 455 `Build SUCCESS`；行 456 `BUILD_EXIT=0`。
- t4 归档门禁日志 `logs/m3-gates-t4/`：`gate-validate-plan.log` = GATE_EXIT=0 / `PASS records=22`；`gate-docs-check-with-stats.log` = GATE_EXIT=0 / `[PASS] docs: 43 md files, 25 links, 88 records...`；`gate-verify-artifact.log` = GATE_EXIT=0 / `PASS deploy check: bin == deployed == D49DA108…CE84`；`gate-source-citation.log` = GATE_EXIT=0（改动前 116 引用）。
- 影子候选（t5 只读实读每个 `summary.json` 与归档镜像哈希）：

| 变体 | BUILD_ID | SHA-256 | 大小 | `build_exit` / `build_success_line` / `fail_lines` | `real_artifacts_unchanged` |
|---|---|---|---|---|---|
| FI-1 | `20261220_025249_fi1` | `426683AC35E6C1740FB96A6998AECE62D3FE5735EB7071B8328045A06A99C2CD` | 320,384 | 0 / true / [] | true（真实 bin 与部署前后均 D49DA108…，服务 STOPPED） |
| FI-2 | `20261220_025705_fi2` | `91CEC674E1FF1D2151D1EC2AE058E69F8943EC80F8B7493A396CEA45295B3E6B` | 320,384 | 0 / true / [] | true |
| FI-3 | `20261220_025809_fi3` | `323F7DB734A98779847268EB017BD7CBDA1A2CD7C1EC50DE46C61C2B20EC8569` | 320,896 | 0 / true / [] | true |
| FI-4 | `20261220_025809_fi4` | `E670BD2DA61265A6A812C14286B7898974DBD962928817FDCB21739E7C7905AD` | 320,384 | 0 / true / [] | true |
| NO_DEVICE（影子） | `20261220_025809_nodevice` | `9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F` | 295,296 | 0 / true / [] | true |

- t4 归档 NO_DEVICE 镜像 `logs/m3-gates-t4/no-device/bin/yuanguard_hv.sys` 实读哈希同为 `9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F`/295,296。
- 源文件哈希（t5 前后未变，与 t4 报告一致）：`build.bat` `8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`；`main.c` `9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4`；`yghv_hv.cpp` `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`。`logs/run_fi_shadow_build.ps1` 哈希 `4978EE3CEDF0ED9095481930A3E3F05C75273B6689F0F72135CC2B0B0ACCCD2F`。
- `git status --short`（开工只读）：仍是 10 个已修改跟踪文件 + 未跟踪项（`.agent-teams/`、`.release/notes-*`、`tools/emit_current.ps1`、`tools/verify_artifact.ps1`、`plans/`），与既有状态一致；`plans/` 整体未跟踪。
- 归档基线回退件：`D:/yuanguard_baseline_20261219/artifacts/yghv_pa.deployed.sys` 实读 `9296DB9D9C9817503D65B8053AA3364951A944F4F9E16BFB63BAEFD3536F2D6E`/314,752 字节；`SHA256SUMS.txt` 中 `artifacts\yghv_pa.deployed.sys` 与 `artifacts\yuanguard_hv.bin.sys` 均为该哈希。

## 3. t3 复审发现的落实

### F1（Low，文档行号漂移）——已落实

按任务指示用 `edit` 精确替换 `docs/HANDOFF.md` 仅 4 处（其余内容未动）；替换前已实际核对旧行号落在非目标行、新行号落在/紧邻原语义目标（+46 行）：

| HANDOFF.md 行 | 旧引用 → 新引用 | 旧行号当前内容（t4 审计） | 新行号实际内容（t5 复核） |
|---|---|---|---|
| 7568 | `arch/yghv_hv.cpp:8831` → `:8877` | 注释 `* The context has to outlive...` | `InterlockedIncrement(&g_yghv_hvCoresStarted);`（`SvVirtualizeAllProcessors` 启动段；t4 复核与备份旧 8831 为同一语句） |
| 7569 | `arch/yghv_hv.cpp:8569` → `:8615` | 注释星号 `*` | `typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);`（备份旧 8569 同一 typedef） |
| 7601 | `arch/yghv_hv.cpp:8666` → `:8712` | `PVOID tObj = nullptr;` | `* data structures it can still reach must be retained, not freed. */`（`yghv_hv_live_core_threads` 契约注释，备份旧 8666 同一行） |
| 7662 | `yghv_hv.cpp:8878` → `:8924` | `}` | `{`（`if (failed != 0)` 块开括号，备份旧 8878 同一 `{`） |

- 说明：这 4 处是历史记录（9.783b/9.783d 等）的旧诊断引用；本次仅按 +46 行换算值同步数字，不改写历史叙述。`docs/HANDOFF.md:7768` 的 `[HIST]` 行原样保留。
- 源码引用扫描（t5）：`docs/HANDOFF.md` 中其余 `yghv_hv.cpp:NNNN` 引用全部位于 FI 插入点 `:8416` 之前（≤ 7988），`main.c` 引用（13 处）无 >5977 的值，未受影响；`docs/HANDOFF_NEXT_SESSION.md` 不新增会漂移的源码 `file:line` 引用（仅符号名与 `build.bat:148` 等已逐一实读核对）。

### F2（Low，记录准确性）——已落实（仅改报告，不改源码）

- `reports/M3-fault-injection-impl.md` §5 已按上文补入 F2 条目。t5 实读源码确认：`free_residual_vpd` 全仓仅 `main.c:5245` 调用（正常卸载路径），`unregister_all_vpd` 全仓仅 `main.c:5294` 调用；FI-2/3/4 失败 Exit 路径不经过这两处。
- `README.md`、`records.txt`（DEF-05/ARCH-03 limitations）、`HANDOFF_NEXT_SESSION.md` 与实机确认清单均同步：**FI-2/FI-3/FI-4 都只回收线程句柄/ctx，残留 VPD/sharedVpData/MSRPM，不得称全部资源释放**；原报告只写 FI-4 的表述已更正。

### F3（Low，构建加固建议）——仅记录为待办，未改 `build.bat`

- `records.txt` DEF-05/ARCH-03 的 `next_action` 与 `limitations`、`README.md` 补证记录/O1 局限、`HANDOFF_NEXT_SESSION.md` 待办表与踩坑、确认清单 §7 均记录：`build.bat:148-158` 未校验 FI-1 依赖的 206/coexist，`YGHV_FAULT_INJECT=0` 会静默无注入；现有影子 runner 固定 206/coexist/gnpt，不阻断本次四个变体。建议后续在 FI 门校验 `YGHV_FAULT_INJECT` 取值 1..4 与 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`，否则 `[ERROR]` + `exit /b 1`。

### O1（Info）——记录为卫生项

- 影子构建日志 `# STDERR` 尾部有 git 非仓库用法噪声，但 exit 0 / Build SUCCESS / 标签与哈希正常，不影响结论；写入 README 补证记录局限与 NEXT 待办说明。

## 4. 记录的字段更新摘要

### DEF-05（保持 `present | built-current`）

- `build_config`：206+coexist+gnpt；测试证书 `CN=YuanGuardHV Test`；默认干净环境构建；FI 变体影子构建宏。
- `source_refs`：`main.c#L5395-L5525`（回滚）、`main.c#L5977-L5985`（FI-1）、`yghv_hv.cpp#L8432-L8458`（FI-2/3/4 hook）、`build.bat#L141-L158`（FI 门）、设计报告。
- `evidence_ref`：新增 design/impl/review/gates/checklist 五份报告，保留 `M3-lifecycle-ledger.md`、`M3-device-20261220.md`（后者仅为正常路径的历史实机证据）。
- `artifact_id`：`build_20261220_032751+D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84+bin/artifact_manifest.json`（t4 默认重建，逐字节等于基线）。
- `limitations`：保留既有描述；新增补证事实、F2 残留、FI-4 读数语义、真 `liveNow!=0` 分支不可上机、FI-3 墙钟、F3 待办、00:33 首测为修复前镜像。
- `next_action`：受控失败上机测试**待用户明确确认**（指向确认清单与 FI-1..4 候选）；F3 加固；失败 Exit residual VPD/shared 清理另开后续项。

### ARCH-03（保持 `partial | static`）

- `build_config` / `source_refs`：补充 NO_DEVICE 候选构建方式、README M3 条目行号、回滚函数引用。
- `evidence_ref`：新增 impl/review/gates/checklist；保留 lifecycle-ledger、M3-device、README#L45。
- `artifact_id`：`build_20261220_032335+9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F+logs/m3-gates-t4/no-device/bin/artifact_manifest.json`（**仅构建产物**，未部署未加载；limitations 中明确说明）。
- `limitations`：布尔槽位台账缺正式 owner/phase 元数据；NO_DEVICE=1 已重构建成功并归档（9D5D2A36…/295,296），运行期标签在镜像内而非构建日志，**未上机**（M1 旧 NO_DEVICE 17BA8916… 的历史实机结论不适用于新候选）；FI 门禁仅静态/构建；F2/F3。
- `next_action`：正式 owner/phase 台账（未完成）；NO_DEVICE 候选上机待用户确认（清单）；F3 加固；residual 清理另开后续项。

### 计数

- 未变更任何既有条目的 `implementation/verification` 枚举值（原有 `device-current` 与 `built-current` 项均未动）；DEF-05 仍为 `present` → 派生 `PART`，ARCH-03 仍为 `partial` → `PART`。`TOTAL ids=22 ok=6 partial=14 rejected=0 todo=2`。

## 5. t5 门禁复跑（实际执行，均在全部文档改动之后）

| 命令（workdir `D:/yuanguard`） | 退出码 | 实际输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1`（环境 `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt`） | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `121 citation(s) in 5 document(s); 120 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检全部 PASS；两条 `[INFO]` 为同名文件歧义提示（`README.md` 6 处、`build.bat` 2 处），非失败 |

- 引用数由 116 增至 121 的原因：重写的 `HANDOFF_NEXT_SESSION.md` 新增了 5 处源码行号引用（`yghv_hv.cpp:8416`、`main.c:5245`、`main.c:5294`、`control_device.c:5778`、`build.bat:148`），均已逐行实读确认语义落点。
- 说明：`validate-plan.ps1` 为静态结构校验；`docs_check`/`source_citation_check` 只证明格式/引用存在且非空，不验证语义——F1 的四条新目标已由 t4 备份 diff 与 t5 实读源码逐条核对。
- t5 没有重跑构建/签名/源检查/map 检查/verify_artifact（未改源码或二进制，t4 门禁结果见 `M3-fault-injection-gates.md`）。

## 6. 证据层级与限制

- **DEF-05：static + built-current**（默认重建逐字节等于基线；4 个 FI 变体隔离构建/签名/标签核对；t3 静态复审 PASS；t4 门禁通过）。**没有 device-current 证据**：失败回滚与 H2/H3 闸门在修复后从未在实机上受控触发。
- **ARCH-03：static（partial）**。NO_DEVICE=1 只有真实树重建 + 归档 + 镜像标签 + 产物门禁；没有本轮加载/卸载读数；且 ARCH-03 的正式台账元数据缺失不是上机能补齐的。
- 记录中所有预期运行期读数（FI-1..4、NO_DEVICE）均标为来自设计/静态推导/历史正常路径读数，不是本轮实测。
- 实机上机确认清单只是待确认文档；团队不执行 `sc start`/`sc stop`/部署/加载/卸载/故障注入。任何实机行为须用户另行明确确认。
