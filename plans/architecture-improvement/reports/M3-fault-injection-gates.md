# M3 受控失败注入门禁与 NO_DEVICE 重建报告（t4 / gate-runner）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/产物门禁与记录；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t4（attempt 1，attempt_id `53c74a94-235e-4114-8f45-21887489ffd9`）
- 环境：Windows / PowerShell；仓库 `D:/yuanguard`；构建入口 `logs/run_build729.ps1`（内部以 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1` 调用 `YuanGuardHV/build.bat`）
- 结论：**NO_DEVICE 重建成功并已归档，默认构建已恢复且哈希回到基线，全部要求的门禁退出码 0**；无阻断性门禁失败。有 1 项非阻断的记录澄清（任务措辞中的运行期标签不在构建日志中，而在 NO_DEVICE 镜像内）与 1 项非阻断文档漂移（t3 F1 复现，未改文档）。

## 1. 前置基线（开工只读核对）

- 真实构建产物 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`，320,384 字节，mtime 2026-12-20 02:49:27。
- 部署件 `C:/yghv_pa.sys`：同一 SHA-256 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`，320,384 字节，mtime 01:49:14。
- `sc.exe query yghvpa`（只读查询）：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。
- 源文件哈希（构建全程前后不变）：
  - `YuanGuardHV/build.bat` `8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`
  - `YuanGuardHV/hv/main.c` `9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4`
  - `YuanGuardHV/hv/arch/yghv_hv.cpp` `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`
- 环境变量：开工时无任何 `YGHV*` 变量；无并发构建/门禁进程。
- 改动前基线先归档到 `logs/m3-gates-t4/pre-default/`（`bin` 全量 + `build_729.{log,raw.log,err.log}`；74 文件，1,586,017 字节）。

## 2. NO_DEVICE 重建（`YGHV_NO_DEVICE=1`）

- 后台作业：`pwsh-853004a3cb3e42ca`；命令逻辑：清除全部 `YGHV*` 环境变量 → `$env:YGHV_NO_DEVICE='1'` → `& 'D:\yuanguard\logs\run_build729.ps1'`（未设置任何 `YGHV_FAULT_INJECT*`）。
- 作业结束：**completed，exit code 0**；控制台尾输出 `BUILD_EXIT=0` 及 git CRLF warning。
- 构建日志归档：`logs/m3-gates-t4/no-device/logs/build_729.log`（最终版 466 行；另有 raw/err 副本）。关键行：
  - `# BUILD_ID=20261220_032335  started=03:23:35  step=206`
  - `ALL SOURCE CHECKS PASS`（行 304）；`ALL MAP CHECKS PASS`（行 442）
  - `Successfully signed: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`（行 445）
  - `image sha256=9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F size=295296 sig=UnknownError signer=CN=YuanGuardHV Test`（行 454）
  - `[YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`（行 455）
  - `BUILD_EXIT=0`（行 456）
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**；检索 `FAIL|ERROR` 仅命中既有 PASS 文本/测试文件名，无 `[FAIL]`/`[ERROR]` 门禁行。
- 产物（归档 `logs/m3-gates-t4/no-device/bin/`，全量 75 文件 / 1,490,106 字节）：
  - `yuanguard_hv.sys` SHA-256 **`9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F`**，**295,296 字节**（与 t2 记录一致，可复现）。
  - `artifact_manifest.json`：`build_config=206+coexist+gnpt`、image 同上、`map` 237,364 字节 SHA-256 `CF54D903355E711559DA996F6D2A0C8BA9E8B6CBF0FC6AA8486D8B8113F1AD67`、`deployed` 仍 `D49DA108…`、`tracked_dirty_count=10`、`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`。
  - 摘要：`logs/m3-gates-t4/no-device/gates-t4-nodevice-summary.json`。
- 标签静态核对（ASCII 与 UTF-16LE 扫描归档镜像）：
  - `control device: NOT CREATED (YGHV_NO_DEVICE build)`：ASCII **1** 处，UTF-16 **0** 处。
  - `YGHV_NO_DEVICE`、`fi: entry mid fail injected`、`fi: core fail injected`、`fi: barrier stall`、`fi: barrier timeout released`、`fi: stop ack shortfall`：均 **0** 处。
  - **重要澄清（与任务措辞差异）**：该字符串是 `YuanGuardHV/hv/control/control_device.c:5778` 的**运行期** `LOG_INFO("control device: NOT CREATED (YGHV_NO_DEVICE build) - channel only")`，不会在编译/链接阶段输出。归档 NO_DEVICE 构建日志中检索该串为 **0 行**（raw/err/build 日志均为 0）；它被编译为 NO_DEVICE 镜像内的一条 ASCII 字面量（上述 1 处），而恢复后的默认镜像中为 0 处。因此「日志含该行」不适用于构建日志；本次以**镜像静态标签**证明 `YGHV_NO_DEVICE=1` 实际进入编译产物。
- 构建期间 `C:/yghv_pa.sys` 保持 `D49DA108…`（未部署/未覆盖）；服务保持 STOPPED（仅只读查询）。NO_DEVICE 构建曾临时把真实 `bin/yuanguard_hv.sys` 写为 `9D5D2A36…`，随后由 §3 默认构建恢复。

## 3. 恢复默认构建产物

- 后台作业：`pwsh-ea5a7357c97c4d27`；清除全部 `YGHV*` 后显式设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`，调用 `& 'D:\yuanguard\logs\run_build729.ps1'`。
- 作业结束：**completed，exit code 0**；当前 `logs/build_729.log`（456 行）即本次默认构建：
  - `# BUILD_ID=20261220_032751  started=03:27:51  step=206`
  - `ALL SOURCE CHECKS PASS`（行 304）；`ALL MAP CHECKS PASS`（行 442）
  - `image sha256=D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84 size=320384 sig=UnknownError signer=CN=YuanGuardHV Test`（行 454）
  - `[YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`（行 455）；`BUILD_EXIT=0`（行 456）；`[FAIL]` **0 行**。
- 最终 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：**`D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`**，320,384 字节（与开工基线逐字节相同）；`C:/yghv_pa.sys` 同哈希（verify 见 §4）。
- 默认镜像标签扫描：`control device: NOT CREATED (YGHV_NO_DEVICE build)`、`YGHV_NO_DEVICE` 及全部 FI 标签均 ASCII 0、UTF-16LE 0。
- 默认态日志/bin 归档：`logs/m3-gates-t4/default-restored/`（75 文件，1,588,283 字节）；摘要 `logs/m3-gates-t4/default-restored/gates-t4-default-restored-summary.json`。
- 最终 `bin/artifact_manifest.json`（`verify_artifact.ps1 -DeployCheck` 于 03:36:52 重写）：image `D49DA108…`/320,384、map 249,682 字节 SHA-256 `456A810AC492CAF146045AADDE186E89C4545D2350BF4DDBA29F764088820315`、deployed `D49DA108…`，signature `UnknownError` / signer `CN=YuanGuardHV Test`（测试证书链状态按脚本设计只记录不失败）。
- 最终状态：`sc.exe query yghvpa` → `STATE : 1 STOPPED`；`bin` 无 `*.tmp`（71 个文件）；源码三文件哈希与 §1 相同；`git status --short` 与开工一致（未 commit/push，未改 `.gitignore`）。

## 4. 门禁执行记录（均在默认构建恢复后执行）

| # | 命令（workdir `D:/yuanguard`） | 退出码 | 输出摘要 | 完整日志 |
|---|---|---|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22`（使用默认 `schema/records.txt`，含 DEF-05/ARCH-03） | `logs/m3-gates-t4/gate-validate-plan.log` |
| 2 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；另有 1 条 `[SKIP] docs: no tests/check_stats.txt yet ... checker counts unverified`（因统计文件尚未生成） | `logs/m3-gates-t4/gate-docs-check.log` |
| 3 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath D:/yuanguard/logs/m3-gates-t4/check_stats.txt` | 0 | `ALL SOURCE CHECKS PASS`；`check stats: scripts=47 passes=171 selftests=120`；日志 303 行；含结果行 377 `[SKIP] docs: image hash deferred to the post-build pass`（runner 内部置 `YGHV_BUILD_IN_PROGRESS=1`，套件正常行为，故见 #4 独立补验） | `logs/m3-gates-t4/gate-source-checks.log`；统计 `logs/m3-gates-t4/check_stats.txt` |
| 4 | 独立 `docs_check.ps1`（不设 `YGHV_BUILD_IN_PROGRESS`；`YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt`） | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**：镜像哈希声明与 checker 计数均实际比对通过 | `logs/m3-gates-t4/gate-docs-check-with-stats.log` |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check.ps1` PASS（2499 symbols；Page layout ... PASS）；`string_encryption_check.ps1` PASS（220-line table matches generator；6 direct imports；13 export names absent both encodings；2 self-tests caught）；`ALL MAP CHECKS PASS` | `logs/m3-gates-t4/gate-map-checks.log` |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/verify_artifact.ps1 -DeployCheck` | 0 | `artifact manifest written`；`image sha256=D49DA108… size=320384 sig=UnknownError signer=CN=YuanGuardHV Test`；`PASS deploy check: bin == deployed == D49DA108…CE84` | `logs/m3-gates-t4/gate-verify-artifact.log` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `116 citation(s) in 5 document(s); 115 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[INFO] HANDOFF.md line 802 cites README.md, which exists 6 times ...`（同名歧义提示）；`[PASS] citations: every source citation points at a real, non-blank line`；自检 1 实引用静默 + 越界/空行/`[HIST]`/围栏/空树全部按预期 | `logs/m3-gates-t4/gate-source-citation.log` |

说明：
- `run_source_checks.ps1` 为直接调用套件，未覆盖 `YGHV_CHECK_STATS`；统计显式写入 `logs/m3-gates-t4/check_stats.txt`（构建输出/日志目录，不写源码树）。#4 用该统计文件独立复验 docs，补上套件内因 `YGHV_BUILD_IN_PROGRESS` 跳过的镜像哈希比对。
- `verify_artifact.ps1 -DeployCheck` 会重写 `YuanGuardHV/bin/artifact_manifest.json`（构建产物，允许），不复制/部署任何文件。`sig=UnknownError` 为测试证书 `CN=YuanGuardHV Test` 的既有状态，脚本按设计不据此失败；本报告不将其解释为可加载/设备验证。
- 证据范围：以上均为**构建、静态与产物哈希门禁**。没有执行任何 `sc start`/`sc stop`/服务控制/驱动加载卸载/故障注入/部署。

## 5. docs 中 file:line 引用漂移核对（独立审计）

- 方法：扫描 `docs/*.md`（flat）与 `README.md` 中所有 `main.c:NNN`、`yghv_hv.cpp:NNN`、`build.bat:NNN`（共 47 处匹配），与当前源文件对应行逐一比对；再与改动前备份 `D:/yghv_fi_backup_t2/yghv_hv.cpp` 对照。明细证据：`logs/m3-gates-t4/citation-drift-audit.txt`。
- 结果：**只发现 `docs/HANDOFF.md` 的 4 处 `yghv_hv.cpp` 引用漂移**（均非空白行，所以 `source_citation_check` 仍 PASS 但语义目标已错位）。根因：`yghv_hv.cpp` 在 `:8416` 后净新增 46 行（FI 编译期校验/hook），插入点之后的旧行号应整体 +46。其余匹配：`main.c` 引用全部 ≤5926（早于 FI-1 插入点 `:5977`），无 `build.bat:NNN` 引用，均未漂移。

| docs/HANDOFF.md 引用行 | 记录中的引用 | 当前该旧行号实际内容 | 改动前备份同行的内容 | 当前等价行（+46） |
|---|---|---|---|---|
| 7568 | `arch/yghv_hv.cpp:8831`（force_devirtualize 校验） | `* The context has to outlive the thread's use of it, and the thread`（注释） | `8831: InterlockedIncrement(&g_yghv_hvCoresStarted);` | `:8877` 同一语句 |
| 7569 | `arch/yghv_hv.cpp:8569`（部分失败路径 stop/kick/wait） | `*`（注释星号） | `8569: typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);` | `:8615` 同一 typedef |
| 7601 | `arch/yghv_hv.cpp:8666`（部分失败路径不 stop/join） | `PVOID tObj = nullptr;` | `8666: * data structures it can still reach must be retained, not freed. */` | `:8712` 同一注释 |
| 7662 | `yghv_hv.cpp:8878`（`#if !(...)` 写反） | `}` | `8878: {` | `:8924` 同一 `{` |

- 结论：t3 复审的 F1（Low，文档性）独立复现；4 处引用均为历史记录中的旧行号，现落在无关注释/类型定义/函数体，不再指向所描述的旧对象。`source_citation_check.ps1` 仅能证明存在且非空白，无法检测此类语义漂移。
- 处理：按 t4 范围本轮只核对并记录，**未修改** `docs/HANDOFF.md`（不在 t4 写出范围；需后续记录维护任务同步这 4 处或标注历史快照）。不构成代码/构建门禁失败。

## 6. 结论、限制与未做事项

- 通过项：
  - `YGHV_NO_DEVICE=1` 经 `logs/run_build729.ps1` 重建成功（`BUILD_ID=20261220_032335`，`BUILD_EXIT=0`，`Build SUCCESS`，无 `[FAIL]`），产物 `9D5D2A36…`/295,296 字节，已归档到独立目录 `logs/m3-gates-t4/no-device/`；NO_DEVICE 字面量仅存在于该镜像（ASCII 1 处）且无 FI 标签。
  - 默认重建恢复成功（`BUILD_ID=20261220_032751`，`BUILD_EXIT=0`，无 `[FAIL]`），真实 `bin/yuanguard_hv.sys` 回到基线 **`D49DA108…`/320,384 字节**，默认镜像无 NO_DEVICE/FI 标签。
  - `validate-plan`、`docs_check`（含独立二次核对）、`run_source_checks`、`run_map_checks`、`verify_artifact -DeployCheck`、`source_citation_check` 全部退出码 0。
  - 最终 `bin == C:/yghv_pa.sys == D49DA108…`；`yghvpa` 服务 STOPPED（只读查询）。
- 非阻断发现/说明：
  1. 任务第 1 步写「日志含 `control device: NOT CREATED (YGHV_NO_DEVICE build)`」；实际该串是 `control_device.c:5778` 的运行期 `LOG_INFO`，不会出现在构建日志（归档构建日志 0 处）。本次以 NO_DEVICE 镜像内 ASCII 标签 1 处（默认镜像 0 处）作为 `YGHV_NO_DEVICE=1` 生效证据；未伪造任何构建日志内容。若需看到该运行期日志，必须在另行获得用户确认后上机加载 NO_DEVICE 候选镜像。
  2. docs/HANDOFF.md 4 处 `yghv_hv.cpp` 行号引用因 +46 行发生漂移（§5，t3 F1 复现，Low，未改文档）。
  3. t3 复审的非阻断项 F2（FI-2/FI-3 失败 Exit 同样不释放残留 VPD/shared，不只是 FI-4）与 F3（build.bat 未校验 FI-1 依赖/取值）仍按原报告保留，本轮未修改源码、未重新做代码复审。
- 未做 / 禁止事项：未执行 `sc start` / `sc stop` / 部署 / 驱动加载卸载 / 故障注入 / 重启；未拷贝或覆盖 `C:/yghv_pa.sys`；未改动任何源码/测试/文档（仅新增本报告，另在允许的 `logs/` 与 `YuanGuardHV/bin/` 写入构建/门禁产物）；未 commit / push；未改 `.gitignore`。
- 因最终镜像哈希与部署件均保持 `D49DA108…`（未变化），`docs/HANDOFF.md` 的 `image-hash` 行（当前为小写 `d49da108…`，与两者一致）无需同步，也未重跑 `emit_current.ps1` / 修改 `docs/CURRENT.md`。
- **证据边界**：本报告全部结论属于构建/静态/产物层面；没有任何实机运行证据，不得据此将 `DEF-05`、`ARCH-03` 升级为 `device-current`，也不得将 `NO_DEVICE` 候选镜像视为已上机验证。任何上机加载/卸载/故障注入须由用户另行明确确认。
