# M3 ARCH-03 独立门禁复核报告（t66 / gate-runner，attempt 2）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t66（attempt 2，attempt_id `e0f01210-5528-4952-be6e-919812a0507e`）
- 对象：ARCH-03 正式 owner/phase 元数据台账（t64 实施：`main.c` 6490 行、新增 `tests/resource_ledger_check.ps1` 243 行并接入 `run_source_checks.ps1`）；`yghv_hv.cpp` 9593 行；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（21 个既有已修改跟踪文件，无新提交）。
- 结论：**清空 `YGHV*` 干净重建成功且与 t64 构建逐字节一致（镜像 `4CE1EDA2…`/338,816 字节）；全部 13 项门禁退出码 0（含 `resource_ledger_check` 5 PASS + 2 自检）；全部离线模型/审计 EXIT=0（`RESOURCE_LEDGER_MODEL pass=137 fail=0`、`F2_RESIDUAL_MODEL` 基础 47/0 与 source 70/0、`ARCH02C_TELEMETRY 30/0` 等）。**

## 1. 开工只读基线（17:22:38）

- `YGHV*` 环境变量 0 个；无并发构建/门禁进程。
- `bin/yuanguard_hv.sys`（t64 最终构建）：`4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488` / 338,816 字节，mtime 17:18:46；`bin/yuanguard_hv.map` `CD7FBA6F3BD5E384C8896EA71992E29721B806840C09220B4046B70DFB56DE55` / 257,262 字节；manifest `generated_at=2026-12-20 17:18:52`、`tracked_dirty_count=21`、deployed `058F0A7F…`。
- `C:/yghv_pa.sys`：`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` / 338,304 字节（已部署的 ARCH-02c t52 镜像；本轮未部署）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；boot=`2026-12-20 11:06:30`。
- 源码/文档哈希（构建/门禁前后复核未变）：`main.c` 6490 行 `CF12A485FF52479C6B36C4E05BCFC6BCD460B3B6AAA08DBC2E061102F99D4654`；`yghv_hv.cpp` 9593 行 `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA`；`resource_ledger_check.ps1` 243 行 `B85DA5D64B2F24896955CE05DF7BEC9F0FA5340635829D642C8F6546D3ABC544`；`run_source_checks.ps1` 559 行 `5F4600ED03D89EA00D9245D6C16BA17DA42DDB42DCE67E0EBAA7193647A30469`；`island_entry_check.ps1` 145 行 `0F93197B…FFFB26412`；`build.bat` 317 行 `26AB2B70…29B7FA25`；`docs/HANDOFF.md` 8150 行 `49730A1D…64277A21`；`docs/PLAN.md` 588 行 `0E105419…83002A0E`；`docs/HANDOFF_NEXT_SESSION.md` 119 行 `CE9DA73C…ABC5C5F1`；`README.md` 584 行 `10E459A0…8BB76EE87B`；`work/m3arch03/resource_ledger_model.py` `A18550BA…EEE413A`；`work/m3f2/f2_residual_model.py` `2752ED59…531875F9`。
- 构建前 `bin/check_stats.txt` 已是 `scripts=48 passes=178 selftests=122`（t64）；`logs/m3-gates-t4/check_stats.txt` 为旧 `47/171/120`；`tests/check_stats.txt` 当时为 `47/171/120`。

## 2. 干净环境重建（`logs/run_build729.ps1`）

- 后台作业 `pwsh-cc25f5bb99f741b4`：移除全部 `YGHV*`（输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（内部 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。作业 **completed，exit code 0**。
- 构建日志 `logs/build_729.log`（488 行；归档副本 `logs/m3arch03/logs/build_729.log` 与当前同 SHA-256 `D6260502E594A87D66CBF88AD2E49FF56231A26918DFA914208BCA43462B03DE`；另存 raw/err）关键行实读：
  - `1: # BUILD_ID=20261220_172251  started=17:22:51  step=206`
  - `22: [PASS] IRQL contract ...`；`29: [PASS] passive api ... 140 function(s) in the island set, 779 from the PASSIVE roots`；`36: [PASS] island write ... 195 ... 140`；`46: [PASS] island alloc ... 0 of 88 ... 140`；`50: [PASS] VMEXIT RIP contract ...`
  - `220: [RUN] resource_ledger_check.ps1`；`221: [PASS] resource ledger: 13 unique resources, orders 1..13, 5 ENTRANCE before 8 DATA`；`222: [PASS] ... QUIESCING->RELEASED cover 15 guarded branches`；`223: [PASS] ... 15 acquisition sites carry ACQUIRED within 4 lines`；`224: [PASS] ... 13 ids use ACQUIRED/QUIESCING/RELEASED; static asserts present`；`227: [PASS] resource ledger: owner/phase metadata ledger is consistent`
  - `231: [PASS] docs ...`；`302: [PASS] island entry ...`；`306: check stats: scripts=48 passes=178 selftests=122`；`310: ALL SOURCE CHECKS PASS`；`456: ALL MAP CHECKS PASS`；`459: Successfully signed`；`465: [PASS] docs ...`；`467: artifact manifest written`
  - `468: image sha256=4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488 size=338816 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `469: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`470: BUILD_EXIT=0`；检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
  - 构建内预编译 `docs_check` 按设计对镜像哈希/计数延后（行 229/230/308 `[SKIP]`），签名后行 465 实际 PASS；`check stats` 新值 `scripts=48 passes=178 selftests=122`。
- 新产物：`bin/yuanguard_hv.sys` **`4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488`** / **338,816 字节**，mtime 17:27:21 —— 与 t64 `BUILD_ID=20261220_171431` 镜像**逐字节一致（可复现）**；`bin/yuanguard_hv.map` `CD7FBA6F3BD5E384C8896EA71992E29721B806840C09220B4046B70DFB56DE55` / 257,262 字节；`artifact_manifest.json`（verify 17:29:03 重写）`generated_at=2026-12-20 17:29:03 +08:00`、`source_commit=6c022807…`、`tracked_dirty_count=21`、`build_config=206+coexist+gnpt`、image 同哈希/338,816/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `CD7FBA6F…`/257,262、deployed `058F0A7F…`。
- `check_stats.txt` 归档与 `bin/check_stats.txt` 一致：`scripts=48 passes=178 selftests=122`（SHA-256 `D14F61E8E09A183B5C798BFE49F3D608E6CD1E7B12732D2BEEAF661B9291FD1D`）。

## 3. 归档（`logs/m3arch03/`）

- `logs/build_729.{log,raw.log,err.log}`（副本同哈希 `D6260502…43462B03DE`）；`bin/` 71 文件全量；`check_stats.txt`；`gates-t66-summary.json`（构建后摘要，manifest 已同步至 verify 后）；`gates-t66-final-state.json`（17:29:27 最终快照）；全部门禁/模型日志。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `1B251482615BD42D3F37F4B38FC7CBC4EEBD2D23A3247945C88447F5EF602826`。
- 日志 SHA-256：`gate-validate-plan.log` `AFFEF671…D68CD5F1`；`gate-docs-check.log` `D1F228B1…F440894A`；`gate-source-citation-check.log` `51624BD58A2DE442A64F551D5E9480656EC9A5447FF0115B67DA5CD49FA29CBF`；`gate-resource-ledger-check.log` `195C93D9B609142E4E0A49E98EC5138D3D3FF64AFBF223881B7EA78141A613D8`；`gate-map-checks.log` `118570D89A093E690B19B84F3AE3532AA2B0F08EBE4678D5A4BE9A3C07372E27`；`gate-island-alloc.log` `B6BAE4A9…D81C3A0`；`gate-island-write.log` `D8B8A36F…CE9FCB`；`gate-irql-contract.log` `73E20A00…78FDFA77`；`gate-passive-api.log` `05FF5E78…BB86E67B`；`gate-island-entry.log` `8C009C76…E6764289`；`gate-eol-check.log` `67A17444…C38B40C1B`；`gate-exit-rip-contract.log` `4485872B…E0E7950A`；`gate-verify-artifact.log` `87E9F025CDFBCECDB87AA4F80B07DD28FA0396EF2C35290A813528B4B3FD648A`。
- 模型日志：`gate-resource-ledger-model.log` `940634F754C03A22C866B0F6EA7007BE19BC04ADAA2BEEF4819AE66B43A5D92D`；`gate-f2-residual-model-base.log` `C7B30F0821F809617FA7CE8B2465AF6A37941F6A936AE08C13CA9D0DED14E01E`；`gate-f2-residual-model-source.log` `79D105E596922DE6F8620F4564596EC8BE92CBFEAB2F77B55F9D0B81B2977448`；`gate-telemetry-model.log` `EEDBF040F4C4402EF5C049279175BEE53E81F8A0B65B36347A010F012B7E4037`；`gate-cr-decode-v2-model.log` `827C5BCA…B41321CF`；`gate-cr-decode-model.log` `8814E5EA…B4C6F4`；`gate-island-range-model.log` `CF611F33…678C1C95`；`gate-context-model.log` `51814270…25BEA275`；`gate-retire-model.log` `85C309CC32CC37898A69E03CD8B20D84807FAE459B5C9D2F55338973DEC3C2F9`；`gate-registry-model.log` `B2E34154D9DF964D56E0089281BD62187F162BD4603284C6CF11EA3F95702595`；`gate-reserve-model.log` `E0B32A2306AF4F2CF08EA33053791E86179290829B8DB6726A881E79111A7636`；`gates-t66-final-state.json` `15569F305F2B93E6936A957D61A80037B86B40E9DFCE715E6E397791E0D92E16`；`gates-t66-summary.json` `694D4B571214CB82C05E4735374996940FFD9EE6AB334AEFC6C4695F8CF44CE3`。

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3arch03\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（使用新的 `scripts=48 passes=178 selftests=122` 统计；`image-hash` 行仍 `058f0a7f…` 命中部署件 `C:/yghv_pa.sys`；候选 `bin` 新哈希未部署不影响该声明） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `133 citation(s) in 5 document(s); 132 resolved to a real, non-blank line; 1 line(s) marked [HIST], 31 inside fenced blocks`；`[PASS] citations`；6 项自检 PASS；仅 1 条 `[INFO]`（`HANDOFF.md:802` cites `README.md` 6 处）；**无漂移 FAIL** | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/resource_ledger_check.ps1` | 0 | 5 项 PASS：`13 unique resources, orders 1..13, 5 ENTRANCE before 8 DATA`；`rollback phases QUIESCING->RELEASED cover 15 guarded branches`；`15 acquisition sites carry ACQUIRED within 4 lines`；`13 ids use ACQUIRED/QUIESCING/RELEASED; static asserts present`；`owner/phase metadata ledger is consistent`；2 自检：planted missing RELEASED caught、planted ENTRANCE after DATA caught | `gate-resource-ledger-check.log` |
| 5 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check` PASS（parsed 2578 symbols）；`string_encryption_check` PASS（220-line；6 direct imports；13 absent；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 6 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 140 function(s) in the island set)` | `gate-island-alloc.log` |
| 7 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (140 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 8 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1036`；`island set: 143 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none`；PASS | `gate-irql-contract.log` |
| 9 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`passive api: 11 call site(s) ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (140 function(s) in the island set, 779 from the PASSIVE roots)`（较 t60 的 778 +1 新 helper，与 t64 报告一致） | `gate-passive-api.log` |
| 10 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 140 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)`；PASS —— 与 t60/t64 相同 57 doors，无新 door；预算 60 原批准注释未变（脚本 `0F93197B…FFFB26412`） | `gate-island-entry.log` |
| 11 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `216 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`（较 t60 的 214 +2：新增 `resource_ledger_check.ps1` 与 ARCH-03 报告/文件）；PASS + self-test PASS | `gate-eol-check.log` |
| 12 | `YuanGuardHV/tests/exit_rip_contract.ps1` | 0 | `38 case(s) in 13 fallthrough group(s)`；`4 classified inject, 31 classified advance`；PASS；self-test planted VMEXIT_VMMCALL defect caught | `gate-exit-rip-contract.log` |
| 13 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=4CE1EDA2… size=338816 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `058F0A7F…`（未部署预期，不跑 `-DeployCheck`） | `gate-verify-artifact.log` |

补充：`build.bat` 已自动执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`，行 310；行 220–227 resource ledger 新门禁全 PASS；行 22/29/36/46/50 静态 PASS；行 302 island entry PASS；行 306 stats 48/178/122；行 231/309/465 docs PASS）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）与签名后的 `verify_artifact.ps1`。`irql_contract` 口径 143 与 alloc/write/passive 140 的差异属各工具自身可达集口径，均 PASS。

### 4.1 关于 `docs_check` 与未部署候选（任务提示的澄清）

- `docs/HANDOFF.md` 的 `image-hash` 行仍 `058f0a7f0afd5d4c0fb1e04fc5f71a591c781a3b8c1898a15bf1e4194eb22a4d`（指向已部署 `C:/yghv_pa.sys` = `058F0A7F…`/338,304）；`docs_check` 将声明与 deployed 或 bin 任一匹配即接受，因此无需因候选 `bin=4CE1EDA2…` 改文档，**带 `YGHV_CHECK_STATS=logs/m3arch03/check_stats.txt` 的独立 `docs_check` PASS、无 SKIP**，未出现 FAIL。
- 候选 `4CE1EDA2…` 尚未部署；部署后的 image-hash 同步/doc/`verify_artifact -DeployCheck` 由 captain 按其流程处理。

## 5. 离线模型回归（全部 EXIT=0）

| 模型 | 退出码 | 输出/关键结果 | 日志 |
|---|---|---|---|
| `work/m3arch03/resource_ledger_model.py --source D:/yuanguard/YuanGuardHV/hv/main.c` | 0 | 8 行，末行 **`RESOURCE_LEDGER_MODEL pass=137 fail=0`**；T1 initial all UNACQUIRED；T2 single resource transition；T3 progressive failure i=0..13；T4 ENTRANCE before DATA in rollback；T5 idempotent second rollback；T6 deferred live!=0 keeps DATA ACQUIRED；T7 normal path + source audit（13 资源/顺序/获取点/静态断言与 main.c 对照） | `gate-resource-ledger-model.log` |
| `work/m3f2/f2_residual_model.py`（基础） | 0 | 12 行，末行 **`F2_RESIDUAL_MODEL pass=47 fail=0`**（t61 修订版：created 与 VPD/slot 计数分离、正常路径状态迁移等） | `gate-f2-residual-model-base.log` |
| `work/m3f2/f2_residual_model.py --source <hv.cpp> <main.c>` | 0 | 12 行，末行 **`F2_RESIDUAL_MODEL pass=70 fail=0`**（T11/T12 同时审计 `yghv_hv.cpp` 与 `main.c` 的结构/顺序断言） | `gate-f2-residual-model-source.log` |
| `m4/telemetry_model.py --source <hv.cpp>` | 0 | 1 行，`ARCH02C_TELEMETRY pass=30 fail=0` | `gate-telemetry-model.log` |
| `m4/cr_decode_model_v2.py` | 0 | 15 行，`ARCH02B_CR_DECODE_V2 pass=208 fail=0` | `gate-cr-decode-v2-model.log` |
| `m2/cr_decode_model.py` | 0 | 11 行，`CR_DECODE_CORPUS pass=10 fail=0` | `gate-cr-decode-model.log` |
| `m2/island_range_model.py` | 0 | 12 行，`ISLAND_RANGE_CORPUS pass=11 fail=0` | `gate-island-range-model.log` |
| `m4/context_cache_model.py` | 0 | 64 行，`RESULT: ALL CHECKS PASSED`（CTX 19/19、GUEST 7/7、旧反例 3/3、fuzz 5000 violations 0 mm_calls 0） | `gate-context-model.log` |
| `m4/retire_model.py` | 0 | 335 行，`RESULT: ALL CHECKS PASSED`（旧 3 残留 10/10/1；新 4 穷举全 0；stress 1500/2980/0） | `gate-retire-model.log` |
| `m4/registry_model.py` | 0 | 120 行，`RESULT: ALL CHECKS PASSED`（旧 4 36/60/8260/2400；新 7 全 0；stress 1500/2987/0） | `gate-registry-model.log` |
| `m4/reserve_model.py` | 0 | 173 行，`RESULT: ALL CHECKS PASSED`（旧 2 各 1；新 8 全 0；stress 2500/4747/0） | `gate-reserve-model.log` |

说明：模型均在仓库根 `D:/yuanguard` 下以绝对脚本/源路径调用并保存原始输出；`resource_ledger_model.py` 默认源路径亦为仓库 `YuanGuardHV/hv/main.c`，本次显式 `--source` 指向同一文件。

## 6. 最终只读复核（17:29:27，`gates-t66-final-state.json`）

- `bin/yuanguard_hv.sys`：`4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488` / 338,816 字节，mtime 17:27:21；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 17:29:03 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` / 338,304 字节，mtime 16:07:23；`bin != deployed`（**未部署预期**；本轮未 `sc start`/`sc stop`/部署）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 058f0a7f0afd5d4c0fb1e04fc5f71a591c781a3b8c1898a15bf1e4194eb22a4d`（指向已部署件，`docs_check` 通过一致；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；boot=`2026-12-20 11:06:30` 未变；`bin` 无 `*.tmp`，共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部同提交（无新提交）；`git status --short`：21 个既有已修改跟踪文件 + 既有未跟踪条目（含新增 `tests/resource_ledger_check.ps1`、`state` 变更由 t64/t65 产生；本任务未改源码/检查器/文档/`.gitignore`）。
- 源码/文档哈希与 §1 一致（`main.c` `CF12A485…F99D4654`/6490 行、`yghv_hv.cpp` `4675CFF8…13ED86FA`/9593 行、`resource_ledger_check.ps1` `B85DA5D6…6D3ABC544`/243 行、`run_source_checks.ps1` `5F4600ED…7A30469`/559 行、`island_entry_check.ps1` `0F93197B…FFFB26412`、`HANDOFF.md` `49730A1D…64277A21`/8150 行、`PLAN.md` `0E105419…83002A0E`/588 行、`NEXT` `CE9DA73C…ABC5C5F1`/119 行、`README.md` `10E459A0…8BB76EE87B`/584 行、`resource_ledger_model.py` `A18550BA…EEE413A`、`f2_residual_model.py` `2752ED59…531875F9`）。
- 归档 `check_stats.txt` 与 `bin/check_stats.txt` 一致：`scripts=48 passes=178 selftests=122`。
- 同名备份干扰：`work/` 下无同名 `.bak` 之外的 `main.c`/`yghv_hv.cpp` 备份；非 `.bak` 的 `.md` 为 `work/f3/F3-report.md`，源码类文件为 `work/m3f2/mutations/p*.{hv.cpp,main.c}`（此前 t61 植入缺陷的变异夹具，具前缀名、非 `main.c`/`yghv_hv.cpp` 同名，未被 docs 引用为同名目标）；`source_citation_check` 133 条 PASS、无漂移 FAIL。实际应用源码备份（若需）均 `.bak`。

## 7. 结论与边界

- 全部验收项通过：干净默认重建（`BUILD_ID=20261220_172251`，`BUILD_EXIT=0`、`Build Success`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `4CE1EDA2…`/338,816 字节，与 t64 逐字节一致可复现）；全部 13 项门禁退出码 0（`resource_ledger_check` 5 PASS + 2 自检；`island_entry` 57/60 无新 door；`passive_api` 779）；全部离线模型 EXIT=0（`RESOURCE_LEDGER_MODEL 137/0`、`F2_RESIDUAL_MODEL 47/0` 与 `70/0`、`ARCH02C_TELEMETRY 30/0` 等）；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `058F0A7F…`）、未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、文档、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁与 Python 离线模型/源码文本审计结果；不是实机证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；ARCH-03 owner/phase 台账在真实加载/卸载与失败回滚路径上的行为仍需 captain/后续按需另行确认上机，不应据此升级 `device-current`。
