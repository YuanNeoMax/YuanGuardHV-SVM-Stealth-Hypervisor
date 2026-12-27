# M4 ARCH-01b 默认构建、静态/文档/map 门禁与模型回归报告（t18 / gate-runner）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t18（attempt 1，attempt_id `383fee33-923e-4637-93cb-12d4490d2c77`）
- 前置：t17 复审 PASS、t20 docs 行号同步完成；工作树 HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（12 个既有已修改跟踪文件，无新提交）
- 结论：**干净环境默认重建成功且与 t16 最终构建可复现一致（镜像 `0811C5C2…`/324,480 字节）；全部要求的门禁退出码 0；`registry_model.py` 与 `reserve_model.py` 均 `EXIT=0` / `RESULT: ALL CHECKS PASSED`**。

## 1. 关键时序与并发说明（必须如实区分）

- t18 开工只读基线（06:43:07）：`bin/yuanguard_hv.sys`=`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4` / 324,480 字节（t16 最终构建，mtime 06:33:27），`C:/yghv_pa.sys`=`43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE` / 321,920 字节（当时未部署），`yghvpa`=`STOPPED`，`docs/HANDOFF.md` SHA-256 `FE7B54B82349A4DCA09C78303B2A57663E4148FC1DF93FA5F6020E85488AAC4C`（06:40:50）。
- 我的动作：清空 `YGHV*` 后后台 `logs/run_build729.ps1` 重建（06:43:14 起，见 §2），运行两个离线模型（06:43:21/06:43:24），随后跑门禁（06:47:48–06:48:40）；归档与复跑最终文档门禁（06:50:38–06:50:58）。
- **并发外部动作（非 gate-runner 执行）**：队长/captain 在 t18 期间按另行确认执行 ARCH-01b 实机验收：`C:/yghv_pa.sys` 于 06:47:24 更新为 `0811C5C2…`/324,480 字节（与我的重建 `bin` 逐字节相同）；`docs/HANDOFF.md` 于 06:48:45 更新为 `image-hash : 0811c5c2…`（SHA-256 `19562460C5634E2683835A408CD6CD289AB7EE615D70EE617E9B013FF6F14CAF`）；`work/device-arch01b/` 出现 `precheck.ps1`、`arch01b-load.progress.log`、`ctl.ps1`、`stop.ps1`、`arch01b-unload.progress.log`、`yghv_pa.43E7226F.backup.sys`（06:46:55–06:48:27）。这些实机动作与设备报告（`reports/M4-ARCH-01b-registry-device-20261220.md`、`evidence-M4-ARCH-01b-20261220/`）不属于本报告的证据范围，本报告也不对其背书；本报告仅记录其对最终文件状态的影响。
- 因文档在首轮门禁之后更新，**对最终文档（SHA-256 `19562460…F14CAF`）复跑了 `validate-plan` / `docs_check` / `source_citation_check`**（`gate-*-final.log`，均 exit 0），并保存最终状态快照 `gates-t18-final-state.json` 与当时 `bin` 副本 `yuanguard_hv.postdeploy.bin.sys`、`build_729.postdeploy.log`。
- 最终状态（06:51:16 只读快照）：`bin == C:/yghv_pa.sys == manifest.image == 0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4` / 324,480 字节；服务 `STOPPED`；`bin` 无 `*.tmp`。

## 2. 干净环境默认重建（`logs/run_build729.ps1`）

- 后台作业：`pwsh-9b4e5337ed984eb9`；命令逻辑：移除全部 `YGHV*` 环境变量（作业输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（脚本内部设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。
- 作业结束：**completed，exit code 0**。
- 构建日志 `logs/build_729.log`（归档副本 `logs/m4-arch01b/logs/build_729.log`，两者 SHA-256 均 `E023B8F1825C1CEAA95BD40225614B5E53C9A9DB1181AF32D90F17DC0D6E1EEA`；467 行）关键行实读：
  - `1: # BUILD_ID=20261220_064314  started=06:43:14  step=206`
  - `223: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`
  - `299: check stats: scripts=47 passes=171 selftests=120  (written to D:\yuanguard\YuanGuardHV\bin\check_stats.txt)`
  - `303: ALL SOURCE CHECKS PASS`；`441: ALL MAP CHECKS PASS`
  - `444: Successfully signed: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`
  - `450: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`
  - `452: artifact manifest written: D:\yuanguard\YuanGuardHV\bin\artifact_manifest.json`
  - `453: image sha256=0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4 size=324480 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `454: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`455: BUILD_EXIT=0`
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新产物：
  - `bin/yuanguard_hv.sys` SHA-256 **`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`**，**324,480 字节**，mtime 06:47:24；与 t16 最终构建（`BUILD_ID=20261220_062943`）逐字节一致，可复现。
  - `bin/yuanguard_hv.map` SHA-256 `422D61DE3D3C09083CBB93F8C596F4D3C8EB086DC8D03410BB2EB4BA832DE1AD`，249,931 字节。
  - `bin/artifact_manifest.json`：`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=12`、`build_config=206+coexist+gnpt`、`signature_status=UnknownError`、`signer=CN=YuanGuardHV Test`；构建生成 06:47:29，`verify_artifact.ps1` 06:48:48 重写后 `generated_at=2026-12-20 06:48:48 +08:00`，`image`=`0811C5C2…`/324,480、`map`=`422D61DE…`/249,931、`deployed`=`0811C5C2…`（因并发部署；重写前 06:47:35 `gates-t18-summary.json` 记录 deployed 仍 `43E7226F…`）。
- `check_stats.txt`：`scripts=47 passes=171 selftests=120`（归档 `logs/m4-arch01b/check_stats.txt`，SHA-256 `C89FE37E2142D2C56FC186054EE677861EB2715E25E48F66FFBCF806B04A095A`）。

## 3. 归档（`logs/m4-arch01b/`）

- `logs/build_729.log`、`build_729.raw.log`、`build_729.err.log`（构建日志副本与当前一致）；另有部署后副本 `logs/build_729.postdeploy.log`。
- `bin/`：71 个文件（构建产物全量，含 `yuanguard_hv.sys`/`.map`/obj/`artifact_manifest.json` 等）；另有部署后镜像副本 `yuanguard_hv.postdeploy.bin.sys`（SHA-256 与 `bin` 相同）。归档 `bin/artifact_manifest.json` 与当前 manifest 相同（SHA-256 `3A493859A396990A09D87E596569B132900ADCB40134F044B1642F35C7639C4B`）。
- `check_stats.txt`；`gates-t18-summary.json`（构建结束时摘要：通过时 deployed 仍 `43E7226F…`）；`gates-t18-final-state.json`（最终只读快照，含 `bin==deployed==manifest.image`、HANDOFF sha、image-hash 行、HEAD、service 等）。
- 门禁日志：`gate-validate-plan.log`、`gate-docs-check.log`、`gate-source-citation-check.log`、`gate-map-checks.log`、`gate-island-alloc.log`、`gate-island-write.log`、`gate-irql-contract.log`、`gate-passive-api.log`、`gate-verify-artifact.log`，以及在更新后最终文档上复跑的 `gate-validate-plan-final.log`、`gate-docs-check-final.log`、`gate-source-citation-check-final.log`；模型输出 `gate-registry-model.log`、`gate-reserve-model.log`。
- 归档清单哈希（SHA-256）：`check_stats.txt` `C89FE37E…04A095A`；`gate-docs-check*.log` `D1F228B1…F440894A`；`gate-validate-plan*.log` `AFFEF671…D68CD5F1`；`gate-source-citation-check*.log` `FFFC28F2…AFA4B939`；`gate-map-checks.log` `25E2F326…BC591A`；`gate-island-alloc.log` `12D9EE30…ACC1692`；`gate-island-write.log` `E9946832…6223FBB5`；`gate-irql-contract.log` `FACB8654…AEE58BB7`；`gate-passive-api.log` `E6C92E02…8E65D9BE`；`gate-verify-artifact.log` `5DE58911…7E53D7BB`；`gate-registry-model.log` `3ED04F95…392C90EB`；`gate-reserve-model.log` `1368ED90…2735366E7`；`gates-t18-final-state.json` `99452945…C9CEF1`；`gates-t18-summary.json` `D3CD3755…7031550F`。

## 4. 门禁执行记录

命令前缀均为 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、不设 `YGHV_BUILD_IN_PROGRESS`。

| # | 命令/对象 | 首次退出码/时间 | 最终复跑退出码/时间 | 输出摘要 | 归档日志 |
|---|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 / 06:47:48 | 0 / 06:50:38 | `PASS records=22` | `gate-validate-plan.log`；`gate-validate-plan-final.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 / 06:47:51 | 0 / 06:50:40 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；仅此 1 行 PASS、**无 SKIP**（统计计数与镜像哈希声明均实际比对） | `gate-docs-check.log`；`gate-docs-check-final.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 / 06:48:09 | 0 / 06:50:58 | `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；6 项自检 PASS（实引用静默、越界、空行、`[HIST]`、围栏、空树）；2 条 `[INFO]` 同名歧义：`HANDOFF.md:802` cites `README.md`（6 处）、`HANDOFF_NEXT_SESSION.md:48` cites `build.bat`（2 处）；**无漂移 FAIL** | `gate-source-citation-check.log`；`gate-source-citation-check-final.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 / 06:48:19 | — | `page_layout_check.ps1` PASS（parsed 2502 symbols；guard state/island region 校验）；`string_encryption_check.ps1` PASS（220 line(s)；6 exempt direct imports；13 export names absent both encodings；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 / 06:48:24 | — | 8 项自检 PASS；`[PASS] island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 135 function(s) in the island set)` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 / 06:48:28 | — | 5 项自检 PASS；`[PASS] island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (135 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 / 06:48:34 | — | `functions parsed: 1013`；`island set: 135 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none (checked, not assumed)`；`[PASS] IRQL contract: reachability-derived island set; no gate, no unpaired hide, no lying *_bare; no positional pointer tables` | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 / 06:48:37 | — | 5 项自检 PASS；`[PASS] passive api: 11 call site(s) of PsGetContextThread/PsSetContextThread/PsSuspendProcess/PsResumeProcess -- none reachable from a VMEXIT root, all reachable from a PASSIVE root (135 function(s) in the island set, 767 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 / 06:48:40 | — | `artifact manifest written`；`image sha256=0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4 size=324480 sig=UnknownError signer=CN=YuanGuardHV Test`；该次运行发生于并发部署之后，故 manifest `deployed` 记 `0811C5C2…`。`sig=UnknownError` 为测试证书链既有状态（脚本按设计只记录，不代表可加载性） | `gate-verify-artifact.log` |

补充：`build.bat` 构建内已自动运行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`；scripts=47 passes=171 selftests=120）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）和签名后的 `verify_artifact.ps1`；表中为上表列出的独立复跑。`-DeployCheck` 由 captain 另行执行（报告其已 PASS），不在 gate-runner 本次命令内。

## 5. 离线模型回归

### 5.1 `plans/architecture-improvement/m4/registry_model.py`

- 命令：`python plans/architecture-improvement/m4/registry_model.py`（Python 3.12.10）；归档 `gate-registry-model.log`，120 行。
- **`REGISTRY_MODEL_EXIT=0`**；末行 **`RESULT: ALL CHECKS PASSED`**。
- 关键输出：
  - OLD 协议 4 个反例均被捕获：`registry_slot_claim_race` terminals=78 violations=36；`pde_before_registry_reader_miss` terminals=105 violations=60；`same_pde_two_splits_no_serial` terminals=10430 violations=8260；`same_pde_two_merges_double_free` terminals=2732 violations=2400。
  - 新协议 7 组穷举 interleavings（`incomplete_depth=0 capped=False`）全部 **violations=0**：`split_safe_vs_reader(large)` 52 terminals/303 nodes；`split_safe_vs_split_safe(large)` 796/2669；`split_safe_vs_split_alloc(large)` 796/2669；`split_safe_vs_merge(from_small)` 77/399；`split_safe_vs_merge(from_large)` 64/395；`merge_vs_merge(small)` 9358/38463；`merge_vs_reader(small)` 3755/14423。
  - `[01c-residual]` 仍复现：reader 持 VA 而 01b merge 释放 PT，held VA 悬垂 → 明确归 ARCH-01c，未宣称解决。
  - 随机交错压力：`[stress] rounds=1500 ops=2987 errors=0`；counters：`anomalies=0, double_free=0, leaked_taken=256, leased_commit_lost=0, leased_commits=414, merge_already=431, merge_ok=413, merge_retry=0, pt_freed=413, reader_miss=0, reader_nopt=306, reader_retry=37, reader_va=325, reg_aborts=112, reg_claims=526, reg_full=0, rolled_back=112, split_already=929, split_ok=414, split_refused_res=169` 等。

### 5.2 `plans/architecture-improvement/m4/reserve_model.py`

- 命令：`python plans/architecture-improvement/m4/reserve_model.py`（Python 3.12.10）；归档 `gate-reserve-model.log`，173 行。
- **`RESERVE_MODEL_EXIT=0`**；末行 **`RESULT: ALL CHECKS PASSED`**。
- 关键输出：
  - OLD 协议反例仍被捕获：`topup vs take` states=94 violations=1；`give vs topup` states=51 violations=1；`take vs take` 25/`topup vs topup` 39/`give vs take` 22 均 violations=0。
  - 新协议 8 组穷举全部 **violations=0**：`take_vs_take(CAP=1)` 42 terminals/127 nodes；`take_vs_take(CAP=2)` 82/311；`take_x3_empty(CAP=2)` 41454/117787；`pop_vs_topup(CAP=2)` 80/301；`give_vs_topup(CAP=2)` 210/903；`give_vs_take(CAP=2)` 231/896；`double_give_same_handle(CAP=2)` 248/829；`retire_vs_reclaim(CAP=2)` 21/95。
  - 契约/ABA/wrap/F1 回归：`[ABA]` CAS rejected=1、stale handle rejected、final gen=4 PASS；`[wrap]` take refused、give_back RETIRED、topup abort+freed、no tag wrap PASS；`legacy_state_only` 复现 reclaim 后 `P0_freed=True` 且 violations=3（UAF reproduced）；`gen_cas` 同调度 G2=REJECTED、slot0 保持 TAKEN(P0,gen=4)、pending=0/retired=0、T.give_back=OK、violations=0 PASS。
  - `[stress] rounds=2500 ops=4747 errors=0`；counters：`give_claims=967, give_claim_mismatch=107, give_ok=719, give_rejected=625, retired=248, reclaimed=248, aba_rejections=5, anomalies=0`；overlap rounds `take_topup=165, give_topup=92, give_take=693, double_give=321, retire=248, reclaim=233`。

## 6. 最终只读复核（06:51:16 快照，`gates-t18-final-state.json`）

- `bin/yuanguard_hv.sys`：`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4` / 324,480 字节，mtime 06:47:24。
- `C:/yghv_pa.sys`：同哈希 / 324,480 字节，mtime 06:47:24（**并发由 captain 部署**；t18 开工时为 `43E7226F…`/321,920）。`bin == deployed == manifest.image == True`。
- `bin/artifact_manifest.json`：`generated_at=2026-12-20 06:48:48 +08:00`；image `0811C5C2…`/324,480；map `422D61DE…`/249,931；deployed `0811C5C2…`；归档副本同哈希 `3A493859…639C4B`。
- `docs/HANDOFF.md`：8135 行，SHA-256 `19562460C5634E2683835A408CD6CD289AB7EE615D70EE617E9B013FF6F14CAF`，mtime 06:48:45；`image-hash : 0811c5c2359983f69ee76acff1533407e01c7e1e2eda7a7380346f8621ca99a4`（并发由 captain 更新）。`docs/PLAN.md`：588 行，SHA-256 `CF66F0B00336E2A261812C43DBBD016865F0B8D7A801E2935CA0A6F5D1AC0919`（未变）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。`bin` 下 `*.tmp` 0 个、共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6`（未变）；`git reflog` 顶部仍 `6c02280 HEAD@{0}` 同一提交（无新提交）；`git status --short`：12 个既有已修改跟踪文件 + 8 个未跟踪条目（与开工一致，未因本任务改源码/文档/`.gitignore`）。
- 源码哈希（构建/门禁前后不变）：`npt_core.c` 1549 行 `2BB57E0EFF0D1CFEBB2AEBA60C6AFAF67766726072F5367466A6F415A104859A`；`npt.h` 172 行 `28E65CAA3C4D9C962D987F1A4BE94F820392E594BD0A7000DB9F5BAB81E2DEF9`；`yghv_hv.cpp` 9437 行 `2C069A6E…3C68F22`；`main.c` 6288 行 `9937C29D…1A9BFDF4`；`build.bat` 299 行 `8FC1B2B3…01B194C2`。
- 同名备份干扰核查：所有 `*.bak` 仍仅位于 `work/m4-arch01a`、`work/m4-arch01b`（`npt_core.c.bak`、`npt.h.bak` 等），扩展名 `.bak` 不被 `source_citation_check` 源索引收录；`work` 下不存在 `.c/.h/.cpp/.md/.asm` 非 `.bak` 文件。`work/device-arch01b/` 下的 `precheck.ps1`/`ctl.ps1`/`stop.ps1` 及加载/卸载日志为 captain 并发实机验收产物（非备份、非本任务写出）；`source_citation_check` 仍 PASS、无漂移 FAIL。

## 7. 结论与边界

- 全部验收项通过：干净默认重建（`BUILD_ID=20261220_064314`，`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `0811C5C2…`/324,480，可复现）；`validate-plan`、`docs_check`（带 `check_stats`、无 SKIP，首轮与最终文档复跑）、`source_citation_check`（首轮与最终文档复跑）、`run_map_checks`、`island_alloc`、`island_write`、`irql_contract`、`passive_api`、`verify_artifact`（不带 `-DeployCheck`）全部退出码 0；`registry_model.py` 与 `reserve_model.py` 均 EXIT 0 / `RESULT: ALL CHECKS PASSED`；归档完整；报告已写。
- 未做/非本任务动作：gate-runner 未执行 `sc start`/`sc stop`/加载/卸载/部署/故障注入；未修改任何源码、检查器、docs、`.gitignore`；未 commit/push。并发部署与文档更新由 captain 完成（详见 §1/§6 与 captain 的实机报告）。
- **证据边界**：本报告是构建、静态/文档/产物/map 门禁与 Python 离线模型回归记录；不构成本身实机结论。实机结果以 captain 的 `reports/M4-ARCH-01b-registry-device-20261220.md` 与 `evidence-M4-ARCH-01b-20261220/` 为准；`sig=UnknownError` 为测试证书链既有状态，不代表可加载性。`ARCH-01c` 残留（reader-held-VA vs merge-free UAF、leaf-writer vs merge、merge/cleanup reserve handle 延迟释放、RETIRING 延迟清理）仍按设计与复审范围未解决，本次模型输出复现了 `[01c-residual]`。
