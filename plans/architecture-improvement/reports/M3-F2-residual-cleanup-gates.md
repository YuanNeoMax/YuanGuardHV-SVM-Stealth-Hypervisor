# M3 F2 独立门禁复核报告（t60 / gate-runner，attempt 2）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t60（attempt 2，attempt_id `f166b566-f48f-4729-a0c1-3e5c8664d40b`）
- 对象：M3 F2（Variant A rollback-only 残余释放修复，t58 实现）当前工作树；`yghv_hv.cpp` 9593 行、`main.c` 6352 行；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（19 个既有已修改跟踪文件，无新提交）
- 结论：**清空 `YGHV*` 干净重建成功且与 t58 构建逐字节一致（镜像 `058F0A7F…`/338,304 字节）；全部 12 项门禁退出码 0；10 个离线模型/审计全部 EXIT=0（`f2_residual_model.py --source` 为 `F2_RESIDUAL_MODEL pass=43 fail=0`，基础 36/0；`telemetry_model.py --source` 30/0）。**

## 1. 开工只读基线（16:03:14）

- `YGHV*` 环境变量 0 个；无并发构建/门禁进程。
- 开工时 `bin/yuanguard_hv.sys`（t58 最终构建）：`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` / 338,304 字节，mtime 16:00:32；`bin/yuanguard_hv.map` `DEF1C30159A620109965889B913A9A6C60D1DDA9AB8F15297C9DDFF17A2ADD0D` / 256,789 字节；manifest `generated_at=2026-12-20 16:00:38`、`tracked_dirty_count=19`、deployed `78A080BF…`。
- `C:/yghv_pa.sys`：`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744 字节（上一轮已部署的 ARCH-02c；本轮未部署）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；boot=`2026-12-20 11:06:30`。
- 源码/文档哈希（构建/门禁前后复核未变）：`yghv_hv.cpp` `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA` / 9593 行；`main.c` `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574` / 6352 行；`yghv_cr_decode.h` `121C6DFE…`/129 行；`svm_defs.h` `A1A18194…`/293 行；`build.bat` 317 行 `26AB2B70…29B7FA25`；`tests/island_entry_check.ps1` `0F93197B…FFFB26412`；`docs/HANDOFF.md` 8147 行 `459E887B…BE2E5D88`；`docs/PLAN.md` 588 行 `E25A2EE0…F6FFA8C44`；`work/m3f2/f2_residual_model.py` `8CF27669…C3953E`。
- `island_entry_check.ps1:30`：`$maxEntryEdges = 60`（ARCH-02a captain 批准注释未变）；`:31` baseline 42 未变。

## 2. 干净环境重建（`logs/run_build729.ps1`）

- 后台作业 `pwsh-525cd63616044ca5`：移除全部 `YGHV*`（输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（内部 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。作业 **completed，exit code 0**。
- 构建日志 `logs/build_729.log`（478 行；归档副本 `logs/m3f2/logs/build_729.log` 与当前同 SHA-256 `1CB01B17DB7A8F36D1EFA2F9099AA5073C99740BCB8EFA76D63EE4F13B07ABE5`；另存 raw/err）关键行实读：
  - `1: # BUILD_ID=20261220_160324  started=16:03:24  step=206`
  - `22: [PASS] IRQL contract ...`；`29: [PASS] passive api ... 140 function(s) in the island set, 778 from the PASSIVE roots`；`36: [PASS] island write ... 195 ... 140`；`46: [PASS] island alloc ... 0 of 88 ... 140`；`50: [PASS] VMEXIT RIP contract ...`
  - `223: [PASS] docs ...`；`294: [PASS] island entry ...`；`298: check stats: scripts=47 passes=171 selftests=120`；`302: ALL SOURCE CHECKS PASS`；`448: ALL MAP CHECKS PASS`；`451: Successfully signed`；`457: [PASS] docs ...`；`459: artifact manifest written`
  - `460: image sha256=058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D size=338304 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `461: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`462: BUILD_EXIT=0`；检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新产物：`bin/yuanguard_hv.sys` **`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`** / **338,304 字节**，mtime 16:07:23 —— 与 t58 `BUILD_ID=20261220_155617` 镜像**逐字节一致（可复现）**；`bin/yuanguard_hv.map` `DEF1C30159A620109965889B913A9A6C60D1DDA9AB8F15297C9DDFF17A2ADD0D` / 256,789 字节；`artifact_manifest.json`（verify 16:08:54 重写）`generated_at=2026-12-20 16:08:54 +08:00`、`source_commit=6c022807…`、`tracked_dirty_count=19`、`build_config=206+coexist+gnpt`、image 同哈希/338,304/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `DEF1C301…`/256,789、deployed `78A080BF…`。

## 3. 归档（`logs/m3f2/`）

- `logs/build_729.{log,raw.log,err.log}`（副本同哈希 `1CB01B17…13B07ABE5`）；`bin/` 71 文件全量；`check_stats.txt`（`C89FE37E…04A095A`，`scripts=47 passes=171 selftests=120`）；`gates-t60-summary.json`（构建后摘要，manifest 已同步至 verify 后）；`gates-t60-final-state.json`（16:09:06 最终快照）；全部门禁/模型日志（12 门禁 + f2 基础/source + telemetry + 7 回归）。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `B1FB1E5487F0FAB2385D8B9402E2C6CB3C6D520D5A50A84CABA9096C92E0D5E1`。
- 日志 SHA-256：`gate-validate-plan.log` `AFFEF671…D68CD5F1`；`gate-docs-check.log` `D1F228B1…F440894A`；`gate-source-citation-check.log` `C76DFFB7353A005303DA70B17AB7BB23B82E74EC8C1C26465391FAFB75B7FBD3`；`gate-map-checks.log` `73BC3DA31679C8BE42847529207BD950C3FDEADC03D531A70FA8767BE3328B2C`；`gate-island-alloc.log` `B6BAE4A9…D81C3A0`；`gate-island-write.log` `D8B8A36F…CE9FCB`；`gate-irql-contract.log` `EFEA8140…7AAE00`；`gate-passive-api.log` `CD8EE29B…3276C`；`gate-island-entry.log` `8C009C76…E6764289`；`gate-eol-check.log` `99772464…E6CB03E2`；`gate-exit-rip-contract.log` `4485872B…E0E7950A`；`gate-verify-artifact.log` `16220C64D1F51C1027B85572F09D47079DE5E562AD329885CC3DBD17D9B027E8`。
- 模型日志：`gate-f2-residual-model-base.log` `A12960C50C981537EAF5DB72889BAD65BF11ADFC4AF374C7F39E608E65A0CF4A`（`F2_RESIDUAL_MODEL pass=36 fail=0`）；`gate-f2-residual-model-source.log` `78B37A3375FCCD0A46857EEEF43F52850DB558350A0BD1132BEAC9B84D73BED2`（`pass=43 fail=0`，含 T1–T11 源码审计）；`gate-telemetry-model.log` `EEDBF040…2B7E4037`（`ARCH02C_TELEMETRY pass=30 fail=0`）；`gate-cr-decode-v2-model.log` `827C5BCA…B41321CF`；`gate-cr-decode-model.log` `8814E5EA…B4C6F4`；`gate-island-range-model.log` `CF611F33…678C1C95`；`gate-context-model.log` `51814270…25BEA275`；`gate-retire-model.log` `EF36172B13D19138F56288671C886036E4B174C4518BE8B70DEA3D7C1FA645C5`；`gate-registry-model.log` `ED6ECE94EA7C6DB61CF7C240E57980317236E1843025F1F2D500795EDC853F5B`；`gate-reserve-model.log` `98889AA4F51663CF2E94450FDBF78137C0C649213E11372B5CC59AD88187333E`；`gates-t60-final-state.json` `E471ABA79E659F78BEA7EEFCD7F3E416CA8F4E69895E74EF98A68BDE2BD38990`；`gates-t60-summary.json` `FA22B4FAF1B84BDC84CC439820A92F011ED9466C388445177D37523D088448AE`。

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（`image-hash` 行 `78a080bf…` 命中已部署 `C:/yghv_pa.sys`） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `133 citation(s) in 5 document(s); 132 resolved to a real, non-blank line; 1 line(s) marked [HIST], 32 inside fenced blocks`；`[PASS] citations`；6 项自检全 PASS；仅 1 条 `[INFO]`（`HANDOFF.md:802` cites `README.md` 6 处）；**无漂移 FAIL** | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check` PASS（parsed 2573 symbols；guard state/island region 校验）；`string_encryption_check` PASS（220-line；6 direct imports；13 absent；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`island alloc: ... 0 of 88 allocation call site(s) are inside the island; 140 function(s) in the island set` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (140 function(s) in the island set; ... reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1035`；`island set: 143 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none`；PASS | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`passive api: 11 ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (140 function(s) in the island set, 778 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 140 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)`；PASS —— **57 doors/budget 60，无新 door、无新批准**（预算 60 为 ARCH-02a 原 captain 批准注释，脚本 `0F93197B…FFFB26412` 未变）；相对 t52 的 57 持平 | `gate-island-entry.log` |
| 10 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `215 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`；PASS + self-test PASS | `gate-eol-check.log` |
| 11 | `YuanGuardHV/tests/exit_rip_contract.ps1` | 0 | `38 case(s) in 13 fallthrough group(s)`；`4 classified inject, 31 classified advance`；PASS；self-test planted VMEXIT_VMMCALL defect caught | `gate-exit-rip-contract.log` |
| 12 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=058F0A7F… size=338304 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `78A080BF…`（未部署预期，不跑 `-DeployCheck`） | `gate-verify-artifact.log` |

补充：`build.bat` 已自动执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS` 行 302；行 22/29/36/46/50 静态门禁 PASS；行 294 island entry PASS；行 298 stats 47/171/120；行 223/301/457 docs PASS）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）与签名后的 `verify_artifact.ps1`。`irql_contract` 口径 143 与 alloc/write/passive 140 的差异属各工具自身可达集口径，均 PASS。

## 5. 离线模型回归（全部 EXIT=0）

| 模型 | 退出码 | 输出/关键结果 | 日志 |
|---|---|---|---|
| `work/m3f2/f2_residual_model.py`（基础） | 0 | 12 行，末行 **`F2_RESIDUAL_MODEL pass=36 fail=0`**；T1–T11：失败 Exit 记录 shared/成功不设；live!=0 拒绝/defer；live==0 全释放；顺序 VPD→MSRPM→shared；幂等；FI-1 created==0 no-op 无 double free；FI-2/3 true branch+devirt 所有权清除；FI-4 false branch→rollback reap→helper；gate 判 live 句柄非 stopped 计数；partial ownership 边界 | `gate-f2-residual-model-base.log` |
| `work/m3f2/f2_residual_model.py --source D:/yuanguard/YuanGuardHV/hv/arch/yghv_hv.cpp` | 0 | 12 行，末行 **`F2_RESIDUAL_MODEL pass=43 fail=0`**（36 + T11 源码审计 7 项）；T11 审计：`g_yghv_hvFailedSharedVp` static nullptr 定义唯一；helper 的 live gate 在 free 前；helper 先取所有权再 free；MSRPM 先于 shared 释放；`g_yghv_hvCoreThreads[i] != nullptr` 扫描；devirt 指针相等时清空；success 路径不写 static | `gate-f2-residual-model-source.log` |
| `m4/telemetry_model.py --source D:/yuanguard/YuanGuardHV/hv/arch/yghv_hv.cpp` | 0 | 1 行，**`ARCH02C_TELEMETRY pass=30 fail=0`** | `gate-telemetry-model.log` |
| `m4/cr_decode_model_v2.py` | 0 | 15 行，`ARCH02B_CR_DECODE_V2 pass=208 fail=0` | `gate-cr-decode-v2-model.log` |
| `m2/cr_decode_model.py` | 0 | 11 行，`CR_DECODE_CORPUS pass=10 fail=0` | `gate-cr-decode-model.log` |
| `m2/island_range_model.py` | 0 | 12 行，`ISLAND_RANGE_CORPUS pass=11 fail=0` | `gate-island-range-model.log` |
| `m4/context_cache_model.py` | 0 | 64 行，`RESULT: ALL CHECKS PASSED`（CTX 19/19、GUEST 7/7、旧反例 3/3、fuzz 5000 violations 0 mm_calls 0） | `gate-context-model.log` |
| `m4/retire_model.py` | 0 | 335 行，`RESULT: ALL CHECKS PASSED`（旧残留 10/10/1；新 4 穷举全 0；stress 1500/2980/0） | `gate-retire-model.log` |
| `m4/registry_model.py` | 0 | 120 行，`RESULT: ALL CHECKS PASSED`（旧 4 反例 36/60/8260/2400；新 7 组全 0；stress 1500/2987/0） | `gate-registry-model.log` |
| `m4/reserve_model.py` | 0 | 173 行，`RESULT: ALL CHECKS PASSED`（旧 2 各 1；新 8 组全 0；stress 2500/4747/0） | `gate-reserve-model.log` |

说明：`--source` 参数按任务写作 `hv/arch/yghv_hv.cpp`；本任务工作目录为 `D:/yuanguard`，该相对路径在首次运行时触发 `FileNotFoundError`（非模型失败）；改为绝对路径 `D:/yuanguard/YuanGuardHV/hv/arch/yghv_hv.cpp` 重跑后获得上述 43/0 与 30/0 结果。首轮缺失输出的失败日志已被成功重跑覆盖。

## 6. 最终只读复核（16:09:06，`gates-t60-final-state.json`）

- `bin/yuanguard_hv.sys`：`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` / 338,304 字节，mtime 16:07:23；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 16:08:54 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744 字节（未部署预期；本轮未 `sc start`/`sc stop`/部署）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 78a080bf4606f2d95a3fd1553060d117ff51f36857bda27c4d097886f7e9fcf7`（指向已部署件，`docs_check` 一致；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；boot=`2026-12-20 11:06:30` 未变；`bin` 无 `*.tmp`，共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部同提交（无新提交）；`git status --short`：19 个既有已修改跟踪文件 + 既有未跟踪条目（未因本任务修改源码/检查器/文档/`.gitignore`）。
- 源码/文档哈希与 §1 一致：`yghv_hv.cpp` `4675CFF8…3ED86FA`/9593 行、`main.c` `8896A8CF…D18E574`/6352 行、`npt_core.c` `6C06215C…63E32B`、`build.bat` `26AB2B70…29B7FA25`、`island_entry_check.ps1` `0F93197B…FFFB26412`、`HANDOFF.md` `459E887B…BE2E5D88`、`PLAN.md` `E25A2EE0…FFA8C44`、`f2_residual_model.py` `8CF27669…C3953E`。
- 同名备份干扰：`work/` 下无 `.c/.h/.cpp/.asm` 文件；唯一非 `.bak` 的 `.md` 为 `work/f3/F3-report.md`（此前分析报告，非源码同名备份）；`work/m3f2/backup/` 的 `yghv_hv.cpp.t58pre.bak`、`main.c.t58pre.bak` 等均为 `.bak`。`source_citation_check` 133 条 PASS、无漂移 FAIL。

## 7. 结论与边界

- 全部验收项通过：干净默认重建（`BUILD_ID=20261220_160324`，`BUILD_EXIT=0`、`Build Success`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `058F0A7F…`/338,304 字节，与 t58 逐字节一致可复现）；全部 12 项门禁退出码 0（`island_entry` 57/60 无新 door）；10 个模型/审计 EXIT=0（f2 36/0 与 43/0、telemetry 30/0）；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `78A080BF…`）、未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、文档、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁与 Python 离线模型/源码文本审计结果；不是实机证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；M3 F2 的 rollback-only 残余释放在实机失败路径（FI-1..4）上的行为仍需 captain/后续按需另行确认上机，不应据此升级 `device-current`。
