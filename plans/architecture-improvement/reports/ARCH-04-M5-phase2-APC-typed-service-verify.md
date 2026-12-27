# ARCH-04 M5 phase-2 — APC typed shared service 独立门禁与文档验证报告

- 任务：t3 / verification（attempt `e3b4ecb7-1463-49ed-9511-24a29f15aaaa`，成员 `verifier`）
- 日期：2026-12-26（Asia/Hong_Kong）
- 结论：**验收通过（PASS）**。全部关键门禁独立复跑 exit 0；`run_source_checks.ps1` 在干净 Windows PowerShell 5.1 环境（PSModulePath 不含 PowerShell 7 模块路径）下 exit 0，实测 `scripts=52 passes=236 selftests=175`，与文档一致；首次在继承 PowerShell 7 `PSModulePath` 的会话中运行的 `script_call_check.ps1` 为**环境性 FAIL**（exit 1，`passes=235`），已按根因取证并用干净环境原命令重跑通过，详见 §3。
- 边界：**未修改 `YuanGuardHV/**`、`plans/**` 既有文件**；未构建、未编译/链接/签名、未部署、未加载/卸载驱动、未操作设备或注册表、未 commit/push；未重算镜像 hash（`emit_current.ps1` 只读 `Get-FileHash` 采集现有 `bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys`，仅用于与基线对照）。本轮新增仅为 `work/m5arch04/phase2-apc/verify/**` 与本报告。
- 证据目录：`work/m5arch04/phase2-apc/verify/`（下文简称 `verify/`）。每个门禁的完整 stdout/stderr 在 `verify/*.log`，退出码在 `verify/*.exit.txt`（后者为 UTF-8 无 BOM、内容为十进制数字加一个 LF）。

## 1. 环境与输入快照

- 工作目录：`D:\yuanguard`；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（分支 `main`，工作区原有 22 项 tracked dirty + 若干 untracked，均非本轮产生；见 `verify/pre_state.txt` / `verify/post_state.txt`）。
- 调用宿主：`pwsh` 7.4.6（调用 `tools.pwsh`），其进程 `PSModulePath` 为 `C:\Users\Administrator\Documents\PowerShell\Modules;C:\Program Files\PowerShell\Modules;c:\program files\powershell\7\Modules;C:\Program Files\WindowsPowerShell\Modules;C:\Windows\system32\WindowsPowerShell\v1.0\Modules`。
- 门禁由 `cmd /c` 启动 `powershell.exe`（Windows PowerShell 5.1.19041.7291）执行；Python 3.12.10。
- 运行前实测关键源文件 SHA-256（与 t2 实现报告逐一相符，见 `verify/pre_state.txt`、`verify/post_state.txt`）：
  - `yghv_apc.h` `632A963DCD223CA8705AA0B2982E8D30E9617D66A9289D4AC8118594CD8F1495`（88 行）
  - `yghv_apc.c` `13D3FDA020D07D41366BE9163D3C8F17DFED92DCFA380343F14359F35A696253`（415 行）
  - `yghv_apc_service.h` `0E73F9E7FD9B2456CAE2CB8A7E715EA63765611F65BC3925F39956C9EB3F1F2A`（59 行）
  - `yghv_apc_service.c` `A4CF7E46F8858026CE2AACA1761FA33B44B9F8B0182C3789B74E26C339185B8C`（63 行）
  - `control_device.c` `08BF5FA7A6137D73871AE240E25EF966C30E770D93D44541EB2DF77CFE429F10`（6078 行）
  - `yghv_regchan.c` `C6A3577D4F67F05D5AE1787F89E7456B42F3DBA766E0FF41369A119038C381AE`（432 行）
  - `apc_service_model.py` `6B3DC3CE029597E8AAE4B74942751751AD7BF4A2B97B6CF714B5EF99F10257F1`（487 行）
  - `test_apc_service_model.py` `E7DDCD3E1A2F91FA1EC733D6D058F3B406F59A0D900A64F1CD0858A454F95614`（2222 行）
  - `apc_service_source_check.ps1` `BC35A782576E1C9914501423549CF020EDA81B4CCB7D089E511A1CA39CD835B2`（56 行）
  - `run_source_checks.ps1` `8EAA10E069EFD7864F4E8E9F98117A0DA9DA9F33062E248BA5560FE320707CD3`（579 行）
  - `control_ioctl.h` `D95A52D7B57FD5231DE34B474A167220E2D1166AD8BB9222C3761E93D279C511`（1560 行）；`yghv_regchan.h` `CE9B71C613269DD6F2319152620DCF0F5DC7DCE8602706E2D82D3E3BFCE7B987`（148 行）
  - `build.bat` `8B91451BA0D97277EC8C2CD91EDE3A2CBADE33FAF64B5F60C721824CD0A7250E`（317 行）；`command_metadata.json` `7A0F395688780959694FD7369A64C324646064DA076AD4B86BCB313286A10FF3`（3718 行）；`command_metadata_model.py` `CE1E17A419D06D2B4E4E1FF2414B3318E8006737FE2C0F1B65B192543416104D`（1299 行）；`validate-plan.ps1` `6F0BBF3AE4B50863F54F5AF53B518BBD3CCD8E993052080E78D009FB23012EF9`（75 行）；`records.txt` `1299832B3A240A6A5EA1B2B399288EDAB77EBACFEF361B7B781A936BE491DE93`（148 行）；`docs_check.ps1` `5737F1498B635529666B4B84E713839354CB4AD6BB2F74FE0178102ADDEA7B99`（699 行）；`source_citation_check.ps1` `7EFFAB9D32314F1766C0DADB012EBAC723AA36FD0B2F518AE25432330CAA93FF`（383 行）；`emit_current.ps1` `709F9C3660DB7CD2299ACE7408E4CEF1BBEB79AC98C39EC894C90ED69C3B8EB7`（55 行）。
- 镜像只读元数据（未计算二进制 hash）：`YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 均 338304 字节、mtime 2026-12-25 19:41:09（运行前后一致）。

## 2. 独立复跑结果（全部 exit 0，除明确标注的首次环境性运行）

| # | 命令（工作目录 `D:\yuanguard`） | 退出码 | 实测输出摘要 | 证据（`verify/` 下） |
|---|---|---:|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\apc_service_source_check.ps1` | 0 | `[PASS] APC service source gate: real C projections/info/reason/mapping/fail-closed/pid-truncation/engine-unchanged and negative self-test mutations hold`（57.4 s） | `apc_service_source_check.log`、`apc_service_source_check.exit.txt` |
| 2 | `python -B -X utf8 plans\architecture-improvement\m5\test_apc_service_model.py --check-source` | 0 | `[PASS] APC typed service source gate: real C service/adapters projection, info, reason, mapping, fail-closed, engine unchanged and 134 mutations all hold`（57.7 s） | `check_source_direct.log`、`check_source_direct.exit.txt` |
| 3 | `python -B -X utf8 -m unittest discover -s plans\architecture-improvement\m5 -p test_apc_service_model.py -v` | 0 | `Ran 42 tests in 58.770s` / `OK`（逐条 ok，日志 6022 B；39 parity + 3 SourceGateTests） | `unittest_apc.log`（6022 B）、`unittest_apc.exit.txt` |
| 4 | `python -B -X utf8 -m unittest discover -s plans\architecture-improvement\m5 -p "test_*.py"` | 0 | `Ran 149 tests in 69.031s` / `OK`（全套 m5：APC 42 + HIDEPAGE 45 + ETW 26 + metadata 36） | `unittest_m5_full.log`、`unittest_m5_full.exit.txt` |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\run_source_checks.ps1 -StatsPath work/m5arch04/phase2-apc/verify/check_stats.txt`（**首次，继承 pwsh 7 PSModulePath**） | **1** | `check stats: scripts=52 passes=235 selftests=175`；随后 `[FAIL] script_call_check.ps1 exited 1` / `1 source check(s) failed`（环境性，见 §3） | `run_source_checks.log`、`run_source_checks.exit.txt`、`check_stats.first_run_envpolluted.txt` |
| 6 | 同上命令，**干净环境重跑**（启动 5.1 前将进程 `PSModulePath` 设为 5.1 系统模块路径） | **0** | `check stats: scripts=52 passes=236 selftests=175  (written to work/m5arch04/phase2-apc/verify/check_stats.txt)`；`docs_check.ps1` 二遍 PASS；`ALL SOURCE CHECKS PASS`；`[PASS]` 256 行 / `[FAIL]` 0 行 / `[SKIP]` 3 行（2 个 docs 门不计入条数）/ `[RUN]` 53 行（52 脚本 + docs 二遍），日志 491 行（352.6 s） | `run_source_checks.cleanenv.log`、`run_source_checks.cleanenv.exit.txt`、`check_stats.txt` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans\architecture-improvement\schema\validate-plan.ps1` | 0 | `PASS records=22` | `validate_plan.log`、`validate_plan.exit.txt` |
| 8 | `$env:YGHV_CHECK_STATS='D:\yuanguard\work\m5arch04\phase2-apc\verify\check_stats.txt'`；`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\docs_check.ps1`（最新 stats = 本轮 cleanenv 重跑写出的 `verify/check_stats.txt`） | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `docs_check.log`、`docs_check.exit.txt` |
| 9 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\source_citation_check.ps1` | 0 | `124 citation(s) in 5 document(s); 123 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自测 4 条 PASS（`source_citation self-test: 2 planted citation defects caught, 4 controls silent`）；其余为 `[INFO]` 同名歧义提示 | `source_citation_check.log`、`source_citation_check.exit.txt` |
| 10 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tools\emit_current.ps1 -Out work\m5arch04\phase2-apc\verify\CURRENT.md` | 0 | `wrote work\m5arch04\phase2-apc\verify\CURRENT.md`；快照见 §5 | `emit_current.log`、`emit_current.exit.txt`、`CURRENT.md`（81907 B，SHA-256 `60350B2279A706DC9685E2AEF28C3EB101C0664423AB45A000F6E61F73EDFA47`） |

说明：第 7–10 项与首次/cleanenv runner 均在干净 `PSModulePath` 的子进程中执行（此四项本身在污染环境也未必失败，但为环境一致统一用干净环境）；第 1–4 项由 `python`/包装脚本执行，未受该问题影响（包装脚本调用 python，不由 5.1 解析 cmdlet）。

## 3. 首次 runner 环境性 FAIL 与 cleanenv 对照（如实记录）

### 3.1 首次失败现象

首次执行第 5 行命令（未清理 `PSModulePath`）退出码 **1**，写入的 stats 为 `scripts=52 passes=235 selftests=175`（`verify/check_stats.first_run_envpolluted.txt`，SHA-256 `27A877B7FCECAC10DF647D0B476063FC5E02DBBF0FB5AE0B4C1BB6729FB6C726`）。实际 506 行日志中：`[RUN]` 52、`[PASS]` 254、`[SKIP]` 2、`[FAIL]` 13；52 个脚本中 51 个 PASS，唯一失败脚本为 `script_call_check.ps1`（日志第 422–435、499 行）：

```
[RUN] script_call_check.ps1
[FAIL] script calls: verify_artifact.ps1:20 Get-FileHash
[FAIL] script calls: verify_artifact.ps1:29 Get-AuthenticodeSignature
[FAIL] script calls: docs_check_selftest.ps1:354 Get-FileHash
[FAIL] script calls: emit_current.ps1:8 Get-FileHash
[FAIL] script calls: yghv_ctl.ps1:312 Get-FileHash
[FAIL] script calls: yghv_ctl.ps1:329 Get-AuthenticodeSignature
[FAIL] script calls: yghv_ctl.ps1:366 Get-FileHash
[FAIL] script calls: yghv_ctl.ps1:375 Get-AuthenticodeSignature
[FAIL] script calls: yghv_evidence.ps1:83 Get-FileHash
[FAIL] script calls: yghv_probe9640.ps1:54 Get-FileHash
[FAIL] script calls: docs_check.ps1:421 Get-FileHash
[FAIL] script calls: 11 call(s) to commands nothing defines
...
[FAIL] script_call_check.ps1 exited 1
1 source check(s) failed
```

失败发生在 runner 的较早阶段，因此首次运行没有走到 `docs_check.ps1` 二遍与最终 `ALL SOURCE CHECKS PASS`；该次日志/stats 原样保留，没有覆盖或删改。

### 3.2 根因取证

`script_call_check.ps1`（9.719 设计，见其 60–84 行）对每个调用名单独 `Get-Command -Name $name` 解析，不依赖预枚举；其结果是确定性的，但取决于宿主模块加载。`verify/diag_script_call_env.txt` 实测：

- 调用方（pwsh 7.4.6）`PSModulePath` 含 `c:\program files\powershell\7\Modules`，排在 Windows PowerShell 系统模块目录之前；
- 由它经 `cmd /c` 启动的 Windows PowerShell 5.1 子进程继承同一 `PSModulePath`；`powershell -NoProfile -Command "Get-Command Get-FileHash ..."` 与 `Get-AuthenticodeSignature` 在 5.1 中**解析为空**；`Get-Module` 显示 5.1 进程实际加载的是 `Microsoft.PowerShell.Utility 7.0.0.0` / `Microsoft.PowerShell.Security 7.0.0.0`（来自 `c:\program files\powershell\7\Modules`），而 5.1 的 `C:\Windows\system32\WindowsPowerShell\v1.0\Modules` 下 `Microsoft.PowerShell.Utility 3.1.0.0` / `Microsoft.PowerShell.Security 3.0.0.0` 虽可见但未胜出。
- 因此 5.1 下 `Get-FileHash`、`Get-AuthenticodeSignature` 不可用 → 11 个调用点被 `script_call_check.ps1` 报为未定义；这是**调用方环境（PowerShell 7 PSModulePath 污染 5.1 子进程）**造成，不是 `YuanGuardHV/**` 源码或 t2 改动导致，也与 APC typed service 无关（报错文件均为既有脚本）。

### 3.3 cleanenv 对照

干净环境定义：在执行 `cmd /c powershell ...` 前，在 `pwsh` 中把进程级 `PSModulePath` 设为 `C:\Windows\system32\WindowsPowerShell\v1.0\Modules;C:\Program Files\WindowsPowerShell\Modules`；命令结束后恢复原值；命令本身与首次完全相同（含 `-StatsPath work/m5arch04/phase2-apc/verify/check_stats.txt`）。

| 对照运行 | 命令 | 退出码 | 实测输出 | 证据 |
|---|---|---:|---|---|
| C1 单脚本 | `script_call_check.ps1`（cleanenv） | 0 | `[script-call] 70 file(s), 150 function definition(s) collected` / `[PASS] script calls: every command called in tests/ and tools/ is defined or built in` | `control_script_call_check_cleanenv.log`、`control_script_call_check_cleanenv.exit.txt` |
| C2 整 runner（先） | `run_source_checks.ps1 -StatsPath work/m5arch04/phase2-apc/verify/check_stats_cleanenv.txt`（cleanenv） | 0 | `check stats: scripts=52 passes=236 selftests=175`；`ALL SOURCE CHECKS PASS`；`[PASS]` 256 / `[FAIL]` 0 / `[SKIP]` 3 / `[RUN]` 53，491 行（312.1 s） | `control_run_source_checks_cleanenv.log`、`control_run_source_checks_cleanenv.exit.txt`、`check_stats_cleanenv.txt` |
| C3 整 runner（正式） | `run_source_checks.ps1 -StatsPath work/m5arch04/phase2-apc/verify/check_stats.txt`（cleanenv；首次 envpolluted stats 已另存为 `check_stats.first_run_envpolluted.txt`） | 0 | 同 C2：`scripts=52 passes=236 selftests=175`；`ALL SOURCE CHECKS PASS`，491 行（352.6 s） | `run_source_checks.cleanenv.log`、`run_source_checks.cleanenv.exit.txt`、`check_stats.txt` |

C2 与 C3 是两次独立完整运行，输出计数一致（C3 的 `[RUN]` 53 = 52 个脚本 + 1 个 docs 二遍；`[passes]` 256 中含 2 个不计入条数的 docs `[PASS]` 行，故 stats `passes=236`；`selftests=175` 含 APC 门禁那条文本含 `self-test` 的 `[PASS]` 行，与 t2 报告口径一致）。C2 的 `check_stats_cleanenv.txt` 与 C3 的 `check_stats.txt` 内容、字节数、SHA-256 完全相同：`scripts=52 passes=236 selftests=175`（无尾换行，35 B，SHA-256 `772987EEABBAF5133282BF1E895CF4C7E754B10A69115BD5311F066A0EDC1809`）。

**结论**：首次 FAIL 为可复现、可解释的环境性失败（宿主 `PSModulePath`），同命令在干净 5.1 环境两次独立重跑均 exit 0 且计数与 t2 文档一致；不构成 APC typed service 试点或其门禁的缺陷。附带观察（非本任务范围）：`script_call_check.ps1` 9.719 注释称不依赖枚举、不依赖宿主，但在 5.1 被 pwsh 7 的 `PSModulePath` 污染时 `Get-Command -Name` 解析会失败；可考虑在 runner 或该脚本启动 5.1 时固定 `PSModulePath`，本轮未改任何脚本。

## 4. stats 与文档一致性

- 本轮正式 runner 产物 `verify/check_stats.txt`：`scripts=52 passes=236 selftests=175`（35 B，SHA-256 `772987EEABBAF5133282BF1E895CF4C7E754B10A69115BD5311F066A0EDC1809`）。
- 文档实测声明（只读 grep）：`README.md:48`（52 个脚本 / 236 条 PASS / 175 条自检）、`README.md:301`（52 个脚本 / 236 条 PASS，含 175 条自检）、`README.md:572`、`YuanGuardHV/tests/README.md:258`（`run_source_checks.ps1` 当前清单 52/236/175，并注明 APC 试点新增 `apc_service_source_check.ps1`）——全部与实测一致。
- `docs_check.ps1` 以 `YGHV_CHECK_STATS=verify/check_stats.txt` 读取本轮最新 stats：exit 0，`[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；cleanenv runner 内的二遍 docs_check 同样 PASS。
- `YuanGuardHV/tests/check_stats.txt` 是 git ignored 文件（`git status --ignored` 显示 `!! YuanGuardHV/tests/check_stats.txt`），本轮未写它；其现值仍为 `scripts=52 passes=236 selftests=175`、SHA-256 同 `772987EE…`，与 `verify/check_stats.txt` 一致（mtime 2026-12-26 01:10:02，早于本轮开始）。

## 5. `emit_current.ps1` 快照与基线对照（不重算镜像 hash）

`emit_current.ps1 -Out work/m5arch04/phase2-apc/verify/CURRENT.md` 只读采集（未覆盖 `docs/CURRENT.md`）：

- `collected_at_local: 2026-12-26 01:39:19 +08:00`；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（main）；tracked_dirty 22 项（与 `pre_state.txt` 逐行一致，untracked 列表见 `CURRENT.md`）。
- `bin_image: size=338304 bytes, mtime=2026-12-25 19:41:09, sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`
- `deployed_copy: C:\yghv_pa.sys sha256=5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 (match with bin)`
- `service yghvpa: STOPPED (read-only query; not started/stopped/loaded)`
- `historical_gate_stats (from pre-existing ignored tests/check_stats.txt, NOT this run): scripts=52 passes=236 selftests=175 ; mtime=2026-12-26 01:10:02`
- `plan_schema_validation: PASS records=22 (exit 0)`

与基线 `5FD21463…` / 338,304 字节对照：**bin 与部署副本 sha256 均为 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`（与基线一致）、size 均为 338,304（一致）、两者 match、mtime 同为 2026-12-25 19:41:09（未变）**。除 `collected_at_local`、`tracked_dirty`/`untracked` 列表行外，`verify/CURRENT.md` 的其余行与 t2 留存的 `work/m5arch04/phase2-apc/CURRENT.md` 逐行相同（`Compare-Object` 无差异）。本报告中的镜像哈希仅来自 `emit_current.ps1` 的只读 `Get-FileHash`，没有构建、没有重算/改写镜像或映射 hash。

## 6. 不可变性与副作用核查

- `verify/pre_state.txt`（2026-12-26 01:16:14 采集）与 `verify/post_state.txt` 对 21 个关键源/门禁/模型/文档输入文件的 SHA-256 与行数逐行比对：`SOURCE_HASH_LINES_IDENTICAL (21 files)`。
- `git status --porcelain=v1 -uno` 运行前后均为相同的 22 项 tracked dirty（`Compare-Object` 无差异）；`git diff --stat` 只反映工作区既有改动（22 files, 3833 insertions(+), 1121 deletions(-)），与本轮无关。
- 镜像文件大小/mtime 运行前后一致（`pre_state.txt` / `post_state.txt`）；服务只读查询为 STOPPED；未加载/卸载驱动、未操作设备或注册表。
- 本轮所有写入仅位于 `work/m5arch04/phase2-apc/verify/**` 与本报告；runner 按 `-StatsPath` 约定只写 `verify/check_stats.txt`（及 C1–C3 对照产物）；`script_call_check.ps1` 自测与 citation 自测的临时文件位于系统 TEMP；未改 `YuanGuardHV/**`。

## 7. 局限与未做

- 未构建/编译/链接/签名、未部署、未实机验证；本轮只确认真实源码门禁、离线 parity unittest、文档/引用/计划 schema 与只读状态快照，不新增编译或运行时证明。
- 门禁为去注释文本/结构解析与手写 Python 行为模型，不是语义证明；`/Werror`、真实 IRQL/并发/池、registry ACL 与实机行为仍需另授权验证。
- `source_citation_check.ps1` 对同名文件给出多条 `[INFO]` 歧义提示（如 `work/m5arch04/phase2-etw/negative-runner/` 镜像下的同名文件），不影响 PASS；`docs_check.ps1` 的 image hash 检查被 runner 上下文跳过（post-build pass 口径），本轮不重算镜像 hash。
- `script_call_check.ps1` 在 pwsh 7 污染 `PSModulePath` 的 5.1 子进程中会报 11 个 cmdlet 未定义（§3）；已在干净环境复跑通过，根因未改脚本。
- 未执行 `git commit`/`push`；未修改 `plans/architecture-improvement/README.md`、`docs/CURRENT.md` 或其他既有计划/报告。

## 8. 验收对照

| 验收项 | 结果 | 证据 |
|---|---|---|
| `apc_service_source_check.ps1` exit 0；apc unittest 与 m5 全量 unittest 通过；`--check-source` exit 0 | 通过 | 第 2 节 #1（exit 0）、#2（exit 0）、#3（42 tests OK, exit 0）、#4（149 tests OK, exit 0） |
| `run_source_checks.ps1 -StatsPath work/m5arch04/phase2-apc/verify/check_stats.txt` exit 0 且 stats 与文档一致 | 通过（干净 5.1 环境；首次环境污染 FAIL 已取证） | 第 2 节 #6 / §3.3 C3：exit 0，`scripts=52 passes=236 selftests=175`，`ALL SOURCE CHECKS PASS`；文档声明一致（§4） |
| `validate-plan.ps1` PASS records=22；`docs_check.ps1`（最新 stats）exit 0；`source_citation_check.ps1` exit 0；`emit_current` 输出到 `verify/CURRENT.md` 与基线 `5FD21463…`/338,304 对照（不重算 hash） | 通过 | 第 2 节 #7–#10；§5：hash `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`、size=338304、match、STOPPED |
| 结论写入 `plans/architecture-improvement/reports/ARCH-04-M5-phase2-APC-typed-service-verify.md` | 通过 | 本报告 |

报告结束。
