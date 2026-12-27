# M4 ARCH-02c 独立门禁复核报告（t52 / gate-runner，attempt 2）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t52（attempt 2，attempt_id `2ec5d5e7-3e91-4836-9af7-3dcd23382496`）
- 对象：ARCH-02c telemetry 槽化（t50 实现）当前工作树；仅 `yghv_hv.cpp` 改动（9514 行）；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（18 个既有已修改跟踪文件 + 既有未跟踪条目，无新提交）。
- 结论：**清空 `YGHV*` 干净重建成功且与 t50 构建逐字节一致（镜像 `78A080BF…`/335,744 字节）；全部 12 项门禁退出码 0；8 个离线模型全部 EXIT=0（`telemetry_model.py --source` 输出 `ARCH02C_TELEMETRY pass=30 fail=0`，旧全局 5 个在 `yghv_hv.cpp` 均为 0 次）。**

## 1. 开工只读基线（13:56:41）

- `YGHV*` 环境变量 0 个；无并发构建/门禁进程。
- 开工时 `bin/yuanguard_hv.sys`（t50 最终构建）：`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744 字节，mtime 13:53:39；`bin/yuanguard_hv.map` `0D676FA1997FF8068F40D03E7356761758BCD8DF1982456A06F2FEAD06C28EE1` / 254,981 字节；manifest `generated_at=2026-12-20 13:53:45`、`tracked_dirty_count=18`。
- `C:/yghv_pa.sys`：`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 字节，mtime 12:51:39（此前部署的 ARCH-02b 镜像；本轮未部署）。
- `sc.exe query yghvpa`（只读）：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。
- 源码/文档哈希（构建/门禁前后不变）：`yghv_hv.cpp` 9514 行 `9ED09BA4E966FBD0487DB87445B9FC1ACCF70CEEA175A11B9D038DB9B0EC10F0`；`yghv_cr_decode.h` 129 行 `121C6DFE…357575E1`；`svm_defs.h` 293 行 `A1A18194…84841324DA`；`mem_island.c` `891C0C96…121E60B58`；`main.c` `A607EA3B…AC3477`；`npt_core.c` `6C06215C…63E32B`；`build.bat` 317 行 `26AB2B70…29B7FA25`；`island_entry_check.ps1` `0F93197B…FFFB26412`；`docs/HANDOFF.md` 8143 行 `8C31B003…9953C445`；`docs/PLAN.md` 588 行 `4687986A…5BEE1307`；`telemetry_model.py` `50C6B270…74F11A18`。
- `island_entry_check.ps1:30`：`$maxEntryEdges = 60`（ARCH-02a captain 批准注释未变）；`:31` baseline 42 未变。

## 2. 干净环境重建（`logs/run_build729.ps1`）

- 后台作业 `pwsh-1e34f4c05fcd4b63`：移除全部 `YGHV*`（输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（内部设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。作业 **completed，exit code 0**。
- 构建日志 `logs/build_729.log`（482 行；归档副本 `logs/m4-arch02c/logs/build_729.log` 与当前同 SHA-256 `EBE1834C31D49CD8BE0EA8B853958BC05609FC1729423595F83A0FB17B411437`；另存 raw/err）关键行实读：
  - `1: # BUILD_ID=20261220_135647  started=13:56:47  step=206`
  - `22: [PASS] IRQL contract ...`；`29: [PASS] passive api ... 140 function(s) in the island set, 778 from the PASSIVE roots`；`36: [PASS] island write ... 195 ... 140`；`46: [PASS] island alloc ... 0 of 88 ... 140`；`50: [PASS] VMEXIT RIP contract ...`
  - `223: [PASS] docs ...`；`298: [PASS] island entry ...`；`302: check stats: scripts=47 passes=171 selftests=120`；`306: ALL SOURCE CHECKS PASS`；`452: ALL MAP CHECKS PASS`；`455: Successfully signed`；`461: [PASS] docs ...`；`463: artifact manifest written`
  - `464: image sha256=78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7 size=335744 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `465: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`466: BUILD_EXIT=0`；检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新产物：`bin/yuanguard_hv.sys` **`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`** / **335,744 字节**，mtime 14:00:52 —— 与 t50 `BUILD_ID=20261220_134931` 镜像**逐字节一致（可复现）**；map `0D676FA1997FF8068F40D03E7356761758BCD8DF1982456A06F2FEAD06C28EE1` / 254,981；manifest（verify 14:02:23 重写）`generated_at=2026-12-20 14:02:23 +08:00`、`source_commit=6c022807…`、`tracked_dirty_count=18`、`build_config=206+coexist+gnpt`、image 同哈希/335,744/sig `UnknownError`/signer `CN=YuanGuardHV Test`、deployed `34038BB4…`。

## 3. 归档（`logs/m4-arch02c/`）

- `logs/build_729.{log,raw.log,err.log}`（副本同哈希 `EBE1834C…7B411437`）；`bin/` 71 文件全量；`check_stats.txt`（`C89FE37E…04A095A`，`scripts=47 passes=171 selftests=120`）；`gates-t52-summary.json`（构建后摘要，manifest 已同步至 verify 后）；`gates-t52-final-state.json`（14:02:36 最终快照）；`telemetry-source-audit.txt`（旧全局/新表达式计数）；各门禁/模型日志。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `751D2D3E90FA65A46CE3572AEE3D83558F5CBFDBC20E679C34ED87B334FFBA80`。
- 日志 SHA-256：`gate-validate-plan.log` `AFFEF671…D68CD5F1`；`gate-docs-check.log` `D1F228B1…F440894A`；`gate-source-citation-check.log` `F3B471BF…611895F9`；`gate-map-checks.log` `3A7F8FD815B1E8EB79B16DE8E13712B2C58B17F2437EF4E0551CA5A04FA0DB55`；`gate-island-alloc.log` `B6BAE4A997CB66AD98000AAEC55EE889CA79986195FD67C684B429595D81C3A0`；`gate-island-write.log` `D8B8A36FF5AAC58D587016CEC069D801EAB2F20FFB0E3E0C5970119FD7CE9FCB`；`gate-irql-contract.log` `EFEA8140427B4F0B939EA751B43E6678EAB680C56382772970844E16787AAE00`；`gate-passive-api.log` `CD8EE29BB9D46F4C82781F4BD2E971029AC91DC73319DA3C86A3A3032B63276C`；`gate-island-entry.log` `8C009C76189981CC6B4CBCAE87DF773EA763D0384ABEF122D11E46CCE6764289`；`gate-eol-check.log` `99772464…E6CB03E2`；`gate-exit-rip-contract.log` `4485872B…E0E7950A`；`gate-verify-artifact.log` `2334C6B73EEBD57DE8F442CEC2BB3D7A7D7FBD6181DE7C874823ED0DC7277068`。
- 模型日志：`gate-telemetry-model.log` `EEDBF040F4C4402EF5C049279175BEE53E81F8A0B65B36347A010F012B7E4037`；`gate-cr-decode-v2-model.log` `827C5BCA…B41321CF`；`gate-cr-decode-model.log` `8814E5EA…B4C6F4`；`gate-island-range-model.log` `CF611F33…678C1C95`；`gate-context-model.log` `51814270…25BEA275`；`gate-retire-model.log` `EB50C158…84745A54`；`gate-registry-model.log` `97071B85…F7D6503F`；`gate-reserve-model.log` `62640FC5…8B2F951F`；`telemetry-source-audit.txt` `994EA5E644E322F0E62B955BA7F0DF278A60D8E4E996FE254CE7AA44E03A5252`；`gates-t52-final-state.json` `AA0F498624CAD89CBA2BE4D7EF024371E291193BF634553AB7F770A76F75430D`；`gates-t52-summary.json` `95A3E89E6BDDCD932FC7D60E97764B5A2C371FB24D049E353F9D8A11F926CD39`。

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（统计与镜像哈希声明均实际比对；`image-hash` 行 `34038bb4…` 命中已部署 `C:/yghv_pa.sys`） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `122 citation(s) in 5 document(s); 121 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations`；6 项自检全 PASS；`[INFO]` 同名歧义（HANDOFF.md:802→README.md 6 处；HANDOFF_NEXT_SESSION.md:26/:48/:60→build.bat 2 处，:48 重复）；**无漂移 FAIL** | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check` PASS（parsed 2556 symbols；guard state/island region 校验通过）；`string_encryption_check` PASS（220-line/6 direct imports/13 export names absent/2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 140 function(s) in the island set)` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (140 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1035`；`island set: 143 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none`；PASS | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`passive api: 11 ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (140 function(s) in the island set, 778 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 140 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)`；PASS —— **57 doors / budget 60，无新 door**（与 ARCH-02b 的 57 相同；预算 60 为 ARCH-02a 原批准注释，脚本哈希 `0F93197B…FFFB26412` 未变；无宏隐藏） | `gate-island-entry.log` |
| 10 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `215 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`；PASS + self-test PASS | `gate-eol-check.log` |
| 11 | `YuanGuardHV/tests/exit_rip_contract.ps1` | 0 | `38 case(s) in 13 fallthrough group(s)`；`4 classified inject, 31 classified advance`；PASS；self-test planted defect in VMEXIT_VMMCALL caught | `gate-exit-rip-contract.log` |
| 12 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=78A080BF… size=335744 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `34038BB4…`（未部署预期；不跑 `-DeployCheck`） | `gate-verify-artifact.log` |

补充：`build.bat` 已自动执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`，行 306；行 50 exit_rip PASS；行 298 island entry PASS；行 302 stats 47/171/120；行 22/29/36/46/223/305/461 各静态/docs PASS）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）与签名后的 `verify_artifact.ps1`。`irql_contract` 口径 143 与 alloc/write/passive 140 的差异属各工具自身可达集口径，均 PASS。

## 5. 离线模型与源码审计（全部 EXIT=0）

| 模型 | 退出码 | 输出/关键结果 | 日志 |
|---|---|---|---|
| `m4/telemetry_model.py --source YuanGuardHV/hv/arch/yghv_hv.cpp` | 0 | 输出 1 行：**`ARCH02C_TELEMETRY pass=30 fail=0`**（T1–T9：槽布局 stride 704B/64B 对齐、hash 槽映射、碰撞合并、并发读者单调、T4 tsc/reset、T5 窗口外 code 不计、T6 6 线程×9000 事件精确/64 槽、T7 同槽合并、T8 observed 去重、T9 源码审计） | `gate-telemetry-model.log` |
| `m4/cr_decode_model_v2.py` | 0 | 15 行，`ARCH02B_CR_DECODE_V2 pass=208 fail=0`（T1–T14） | `gate-cr-decode-v2-model.log` |
| `m2/cr_decode_model.py` | 0 | 11 行，`CR_DECODE_CORPUS pass=10 fail=0` | `gate-cr-decode-model.log` |
| `m2/island_range_model.py` | 0 | 12 行，`ISLAND_RANGE_CORPUS pass=11 fail=0` | `gate-island-range-model.log` |
| `m4/context_cache_model.py` | 0 | 64 行，`RESULT: ALL CHECKS PASSED`（CTX 19/19、GUEST 7/7、旧反例 3/3、fuzz 5000 violations 0 mm_calls 0） | `gate-context-model.log` |
| `m4/retire_model.py` | 0 | 335 行，`RESULT: ALL CHECKS PASSED`（旧残留 10/10/1；新 4 穷举全 0；stress 1500/2980/0） | `gate-retire-model.log` |
| `m4/registry_model.py` | 0 | 120 行，`RESULT: ALL CHECKS PASSED`（旧 4 36/60/8260/2400；新 7 组全 0；stress 1500/2987/0） | `gate-registry-model.log` |
| `m4/reserve_model.py` | 0 | 173 行，`RESULT: ALL CHECKS PASSED`（旧 2 各 1；新 8 组全 0；stress 2500/4747/0） | `gate-reserve-model.log` |

### 5.1 源码审计（`telemetry-source-audit.txt`，13:57:04 实读 `yghv_hv.cpp` 9514 行）

- 旧全局出现次数：`g_yghv_hvExits` **0**、`g_yghv_hvExitByCode` **0**、`g_yghv_hvVmmcalls` **0**、`g_yghv_hvHandlerTscTotal` **0**、`g_yghv_hvHandlerTscCount` **0**（已从热路径/全文件消失）。
- 新槽数组 `g_yghv_hvTele` 出现 **16** 次；热写存在：`InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits)` =1、`InterlockedIncrement64(&g_yghv_hvTele[teleSlot].vmmcalls)` =1、`InterlockedExchangeAdd64(&g_yghv_hvTele[teleSlot].handlerTscTotal` =1；PASSIVE 读存在 `HvTeleLoad64(&g_yghv_hvTele[i].exits)` =1。
- `KeGetCurrentProcessorNumber` 全文 11 次：4 处既有注释（行 1110/1140/1192/2038）+ 7 处既有代码调用（行 6462/7159/7296/7371/7477/8409/8464，core/percpu 用途）；均不在 telemetry slot helper 内，T9 的「helper 中无 KeGetCurrentProcessorNumber」检查通过。
- 上述审计同时由 `telemetry_model.py --source` 的 T9 检查复核（旧全局定义/变量正则均不匹配、热写/读表达式存在）。

## 6. 最终只读复核（14:02:36，`gates-t52-final-state.json`）

- `bin/yuanguard_hv.sys`：`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744 字节，mtime 14:00:52；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 14:02:23 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 字节，mtime 12:51:39；`bin != deployed`（**未部署预期**）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 34038bb41ebd3458f865e9223948412c70865761b3c07c98c2702298fa339014`（指向已部署件，`docs_check` 一致；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；`bin` 无 `*.tmp`，共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部同提交（无新提交）；`git status --short`：18 个既有已修改跟踪文件 + 既有未跟踪条目（未因本任务改源码/检查器/文档/`.gitignore`）。
- 源码/文档哈希与 §1 一致（`yghv_hv.cpp` `9ED09BA4…6EC10F0`/9514 行及其他均未变）。
- 同名备份干扰：`work/` 下无 `.c/.h/.cpp/.asm` 文件；唯一非 `.bak` 的 `.md` 为 `work/f3/F3-report.md`（此前分析报告，非源码同名备份/非检查器目标）；源码备份均为 `.bak`。`source_citation_check` 122 条 PASS、无漂移 FAIL。

## 7. 结论与边界

- 全部验收项通过：干净默认重建（`BUILD_ID=20261220_135647`，`BUILD_EXIT=0`、`Build Success`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `78A080BF…`/335,744 字节，与 t50 逐字节一致可复现）；全部 12 项门禁退出码 0（`island_entry` 57/60 无新 door）；8 个离线模型全部 EXIT=0（telemetry 30/0 + 源码审计旧 5 全局 0 次）；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `34038BB4…`）、未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、文档、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁、离线模型与源码文本审计结果；不是实机证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；ARCH-02c 槽化 telemetry 在真实热路径/并发下的行为仍需后续实机确认，不应据此升级 `device-current`。
