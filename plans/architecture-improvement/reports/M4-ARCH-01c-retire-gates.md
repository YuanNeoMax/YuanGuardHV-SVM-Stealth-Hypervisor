# M4 ARCH-01c 干净重建、静态/文档/map 门禁与模型回归报告（t24 / gate-runner）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t24（attempt 1，attempt_id `b7ec538b-fb77-45d9-bb5a-5199f3ed8bb9`）
- 前置：t23 第二轮复审 PASS（F1/F2 已由 t27 修复并复审通过）、t25/t28 docs 行号同步已完成；工作树 HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（15 个既有已修改跟踪文件，无新提交）
- 结论：**清空 `YGHV*` 干净环境重建成功且与 t27 最终构建可复现一致（镜像 `1E270791…`/329,088 字节）；全部要求的门禁退出码 0；三个离线模型均 `EXIT=0` / `RESULT: ALL CHECKS PASSED`**。

## 1. 开工只读基线（08:24:05）

- 环境：`YGHV*` 变量 0 个；无并发构建/门禁进程。
- 开工时 `bin/yuanguard_hv.sys`（t27 最终构建）：SHA-256 `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`，329,088 字节，mtime 08:15:15；`bin/yuanguard_hv.map` `A994C97A6B6C2D789F38E777E61044C30EB8C146DBCF3EE6824B1E29498A8D71` / 251,432 字节；`bin/artifact_manifest.json` `generated_at=2026-12-20 08:15:21`、`tracked_dirty_count=15`、image 同哈希、deployed `0811C5C2…`。
- `C:/yghv_pa.sys`：`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4` / 324,480 字节，mtime 06:47:24（未部署基线）。
- `sc.exe query yghvpa`（只读）：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。
- 源/文档哈希（构建与门禁前后不变）：
  - `YuanGuardHV/hv/arch/npt_core.c` 1986 行 `74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5`
  - `YuanGuardHV/hv/common/npt.h` 187 行 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`
  - `YuanGuardHV/hv/features/yghv_pt.c` 1551 行 `138BFBCF74596D71266E55EF2A7E6485D248F9510A844A793F1ACA0F78AF71C3`
  - `YuanGuardHV/hv/protect.c` 3028 行 `C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C`
  - `YuanGuardHV/hv/control/control_device.c` 6020 行 `BBC476644A7E0AC883A7DD8E9A2862407734A8406C23DB95FED84A2467D2D107`
  - `YuanGuardHV/hv/arch/yghv_hv.cpp` 9437 行 `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`；`YuanGuardHV/hv/main.c` 6288 行 `9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4`；`YuanGuardHV/build.bat` 299 行 `8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`
  - `docs/HANDOFF.md` 8137 行 `62BAAFADC635CAECC0CD7E78F35991567A87BEC3D64993189E282368C0643527`；`docs/PLAN.md` 588 行 `865284D3C6F6104D6303F7E57B44C5159382170A971BDB2F7E56D6129C93BE18`；`docs/HANDOFF_NEXT_SESSION.md` 100 行 `DAF66FED93A8E0DC2EFE0F16D4E9838AE0B0C9A0AB2310DE95BA83ADAF0A2FD2`
  - `YuanGuardHV/tests/island_entry_check.ps1` 145 行 `9334480B3665CBD88D0409E50B670888ECE8479713D9965BECE4D15DE0755945`
- 同名备份干扰核查：`work/m4-arch01c/backup/` 及其他 `work/` 下的源码备份均为 `.bak` 扩展名（`npt_core.c.bak`、`npt_core.c.t27pre.bak`、`npt.h.bak`、`main.c.bak`、`control_device.c.bak`、`protect.c.bak`、`yghv_pt.c.bak`），无同名 `.c/.h/.cpp/.md/.asm` 文件可被 `source_citation_check` 源索引收录；`work/` 下唯一 `.ps1` 为早前 captain 实机验收留下的 `work/device-arch01b/{ctl,precheck,stop}.ps1`（非本任务产物，亦非源码引用备选）。

## 2. 干净环境默认重建（`logs/run_build729.ps1`）

- 后台作业：`pwsh-3d15bb4717d84b72`；命令逻辑：移除全部 `YGHV*` 环境变量（输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（脚本内部设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。
- 作业结束：**completed，exit code 0**；控制台尾输出 git CRLF warning。
- 构建日志 `logs/build_729.log`（469 行；归档副本 `logs/m4-arch01c/logs/build_729.log`，与当前文件 SHA-256 均 `5C9F5D4DBF71CB67211383713B01F822A65B23A03FDDF02D1BA7658AB74F5C0F`；另有 raw/err 副本）关键行实读：
  - `1: # BUILD_ID=20261220_082420  started=08:24:20  step=206`
  - `223: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`
  - `295: [PASS] island entry: the number of ways into the island is within budget`
  - `299: check stats: scripts=47 passes=171 selftests=120  (written to D:\yuanguard\YuanGuardHV\bin\check_stats.txt)`
  - `303: ALL SOURCE CHECKS PASS`；`441: ALL MAP CHECKS PASS`
  - `444: Successfully signed: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`
  - `450: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（签名后复核）
  - `452: artifact manifest written: D:\yuanguard\YuanGuardHV\bin\artifact_manifest.json`
  - `453: image sha256=1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A size=329088 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `454: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`455: BUILD_EXIT=0`
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新产物（与 t27 最终构建逐字节一致，可复现）：
  - `bin/yuanguard_hv.sys` SHA-256 **`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`**，**329,088 字节**，mtime 08:28:11。
  - `bin/yuanguard_hv.map` SHA-256 `A994C97A6B6C2D789F38E777E61044C30EB8C146DBCF3EE6824B1E29498A8D71`，251,432 字节。
  - `bin/artifact_manifest.json`：构建生成 08:28:16，`verify_artifact.ps1` 08:29:38 重写后 `generated_at=2026-12-20 08:29:38 +08:00`；`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=15`、`build_config=206+coexist+gnpt`、image `1E270791…`/329,088/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `A994C97A…`/251,432、deployed `0811C5C2…`。

## 3. 归档（`logs/m4-arch01c/`）

- 构建日志副本：`logs/build_729.{log,raw.log,err.log}`（`.log` 与当前同哈希 `5C9F5D4D…4F5C0F`）；`bin/` 71 文件全量（含 sys/map/obj/`artifact_manifest.json` 等）；`check_stats.txt`（`C89FE37E…04A095A`，`scripts=47 passes=171 selftests=120`）；`gates-t24-summary.json`（构建结束摘要，manifest 在 verify 后同步）；`gates-t24-final-state.json`（最终只读快照）。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `2F3E171E42D0CC3F2F524CC0BF1F57808480286E3142947CF7FE9BF618C61888`。
- 门禁/模型日志及 SHA-256：
  - `gate-validate-plan.log` `AFFEF6714E08B92412CA46C1E1EC7749DB59B8268D7CB11E84256B45D68CD5F1`（30 B）
  - `gate-docs-check.log` `D1F228B1B32471FC38C714C0BAC36EB53570C58C382F45F6237A4896F440894A`（123 B）
  - `gate-source-citation-check.log` `375B878C1FD407291A1EA6AA6818339DA2AAC91EC2BF22620C00997C0DD0B9EB`（1207 B）
  - `gate-map-checks.log` `B719FAFD9D683D232AF702B1FA7B786BF421C5C9F8F0810630D19B0A17050412`（3996 B）
  - `gate-island-alloc.log` `89940F4A0EE0D41C710F43FBC785370C32EF46A3CF7FE77C72986100CEF9706C`（822 B）
  - `gate-island-write.log` `7872FCA071E17DD18F171939C93CF3847569B9B7DFA579CA5E1992B2A3F6C3AD`（1003 B）
  - `gate-irql-contract.log` `CFF1B656050833AFEE3AD76C94A093864DE5A0893F02CEEB01226A6317215984`（619 B）
  - `gate-passive-api.log` `BD83E4942794ECA5BDA1832744BF2D9C5DA1535B63B1588986A1AE79311AE176`（1114 B）
  - `gate-island-entry.log` `ECE2FDA82C3F388E1D2471CBD98061EB41F959AA02E95E4E03A1A3260C94F48C`（186 B）
  - `gate-eol-check.log` `EFB5C8FB66A5343AA79DA97D3287E7F4884E10559DCA098E8ECC7280B9BA5B1C`（207 B）
  - `gate-verify-artifact.log` `0C433D11D07438C1AAFC9F6BACA76F9FDBF931D1617C7BEF471D5758252124C4`（1856 B）
  - `gate-retire-model.log` `FF8388FA03B5916B861312B66A6A8DB770AF9542243CE30F2AB666177C3843E4`（10807 B）
  - `gate-registry-model.log` `8AA076F8343B2479CD4BEFAE4E72E76FAB17B3EA30A64C38EC03F44D1C03A8A2`（5476 B）
  - `gate-reserve-model.log` `BA525F1C2A2DB5F3E398A17E0E2DDB7EFFC7F299E78E1E9BD1C28E094ECBDAC6`（7027 B）
  - `gates-t24-final-state.json` `7F2D04D436E8C1C99AC9DBB195E9AA06176DB06789C99113F2BF035EBA2F5DC2`（2502 B）
  - `gates-t24-summary.json` `BE106AF5D011C932D9E158F84B547F332FFE377E1B9B1C226386D26A2DB49AE8`（1894 B，构建后、manifest 同步前计算的归档清单快照；其中 manifest 字段已在 verify 后更新，JSON 字节以该哈希为准）

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | 仅 1 行 PASS：`docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（统计计数与镜像哈希声明均实际比对；`image-hash` 行仍 `0811c5c2…`，命中未部署基线 `C:/yghv_pa.sys`，候选 `bin` 新哈希不参与该声明） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；6 项自检全 PASS；2 条 `[INFO]` 同名歧义提示（`HANDOFF.md:802` cites `README.md` 存在 6 处；`HANDOFF_NEXT_SESSION.md:50` cites `build.bat` 存在 2 处）；**无漂移 FAIL** | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check.ps1` PASS（parsed 2520 symbols；guard state/各 island region 校验通过）；`string_encryption_check.ps1` PASS（220-line table matches generator；6 direct imports；13 export names absent both encodings；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`[PASS] island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 139 function(s) in the island set)` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`[PASS] island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (139 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1022`；`island set: 139 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none (checked, not assumed)`；`[PASS] IRQL contract: reachability-derived island set; no gate, no unpaired hide, no lying *_bare; no positional pointer tables` | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`[PASS] passive api: 11 call site(s) of PsGetContextThread/PsSetContextThread/PsSuspendProcess/PsResumeProcess -- none reachable from a VMEXIT root, all reachable from a PASSIVE root (139 function(s) in the island set, 775 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 139 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 57)`；`[PASS] island entry: the number of ways into the island is within budget` | `gate-island-entry.log` |
| 10 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `214 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`；`[PASS] line endings: no file mixes CRLF with bare LF`；`[PASS] self-test: planted mixed-EOL file was caught, clean file was not` | `gate-eol-check.log` |
| 11 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A size=329088 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `0811C5C2…`（与 bin 不同属未部署预期，故不跑 `-DeployCheck`）；`sig=UnknownError` 为测试证书链既有状态（脚本按设计只记录，不代表可加载性） | `gate-verify-artifact.log` |

补充：`build.bat` 已自动执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`；行 295 island entry PASS；scripts=47 passes=171 selftests=120）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）与签名后的 `verify_artifact.ps1`。

### 4.1 `island_entry_check` 预算 55→57（captain 已批准的显式变更）

- `YuanGuardHV/tests/island_entry_check.ps1:30` 实读：`$maxEntryEdges = 57   # ARCH-01c approved 2026-12-20 (captain): +4 real island entries npt_rd_enter_impl/npt_rd_exit_impl/npt_pt_writer_acquire_impl/npt_pt_writer_release_impl; no macro hiding`；`:31` `$baselineEntryEdges = 42` 未变。
- **批准来源与理由**：captain 明确批准将预算由 55 放宽为 57；新增的 4 个 reader/writer 同步原语入口（`npt_rd_enter_impl`、`npt_rd_exit_impl`、`npt_pt_writer_acquire_impl`、`npt_pt_writer_release_impl`）确为 ARCH-01c 岛内读者代际/writer gate 所需的真实新入口，函数被直接调用（无宏隐藏）；`island_entry_check` 仍以 baseline 42 做回升校验，仅预算常量按批准行调整。
- 本轮独立实跑结果：`139 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 57)`，exit 0 PASS——刚好在 57 预算内，无超出，未弱化检查器（t23 复审已独立计数 57 一致）。

## 5. 离线模型回归（全部 `EXIT=0`，末行 `RESULT: ALL CHECKS PASSED`）

### 5.1 `plans/architecture-improvement/m4/retire_model.py`（ARCH-01c 新回收模型）— `RETIRE_MODEL_EXIT=0`

- 输出 335 行，归档 `gate-retire-model.log`。
- OLD（01b）残留反例仍被捕获：`old_reader_vs_merge_direct_free_uaf` terminals=35 violations=10；`old_leaf_writer_vs_merge_lost_write` terminals=35 violations=10；`old_merge_leaks_reserve_handle` terminals=1 violations=1。
- 新协议 4 组穷举 interleavings（`incomplete_depth=0 capped=False`）全部 **violations=0**：`reader_vs_merge_vs_reclaim` terminals=17091/nodes=55779；`leaf_writer_vs_merge_vs_reclaim` 10308/33853；`merge_vs_merge_vs_reclaim` 4380/14039；`merge_vs_split_vs_reclaim` 1170/4406。
- 定向检查全 PASS：queue/capacity full → bounded split refusal → reclaim restores EMPTY；reserve capacity restored（handle idx=0 gen 2→4）；rejected give_back → BROKEN quarantine（page 不 free/reuse、无 double free）；reader slot full → READER_FULL fail-closed、退出后下一读者可得 VA；cleanup quiescent drains LEASED + RETIRING（reserve give_back + alloc free exactly once）；active reader epoch blocks reclaim（1 blocked）→ 退出后 reclaimed=1、give_back OK。
- 随机交错压力：`[stress] rounds=1500 ops=2980 errors=0`；counters：`anomalies=0, alloc_freed=75, cleanup_freed=0, cleanup_giveback=0, double_free=0, epoch_inc=164, give_ok=89, give_rejected=0, give_retired=0, lost_write=0, merge_already=382, merge_busy=35, merge_cas_fail=0, merge_gate_ok=317, merge_invalid=153, merge_ok=164, merge_retry=0, merge_stale=7, quarantine=0, reader_full=0, reader_miss=0, reader_nopt=384, reader_uaf=0, reader_va=316, reclaim_blocked_access=0, reclaim_blocked_reader=0, reclaimed=164, retired_pending=0, rolled_back=6, split_already=181, split_ok=164, split_refused_full=2, split_refused_res=0, split_retry=0, unsafe_free=0, writer_busy=34, writer_full=0, writer_ok=247, writer_stale=0`。

### 5.2 `plans/architecture-improvement/m4/registry_model.py` — `REGISTRY_MODEL_EXIT=0`

- 输出 120 行，归档 `gate-registry-model.log`。
- OLD 协议 4 反例均被捕获：violations=36 / 60 / 8260 / 2400（terminals 78 / 105 / 10430 / 2732）。
- 新协议 7 组穷举全部 violations=0：`split_safe_vs_reader(large)` 52 terminals/303 nodes；`split_safe_vs_split_safe(large)` 796/2669；`split_safe_vs_split_alloc(large)` 796/2669；`split_safe_vs_merge(from_small)` 77/399；`split_safe_vs_merge(from_large)` 64/395；`merge_vs_merge(small)` 9358/38463；`merge_vs_reader(small)` 3755/14423。
- 历史边界段 `[01c-residual]` 仍复现 reader 持 VA 而 01b merge 释放 PT 的悬垂（仅作旧协议基线，ARCH-01c 的回收模型见 5.1）；`[stress] rounds=1500 ops=2987 errors=0`。

### 5.3 `plans/architecture-improvement/m4/reserve_model.py` — `RESERVE_MODEL_EXIT=0`

- 输出 173 行，归档 `gate-reserve-model.log`。
- OLD 反例：`topup vs take` states=94 violations=1；`give vs topup` states=51 violations=1（其余 `take vs take` 25 / `topup vs topup` 39 / `give vs take` 22 均 violations=0）。
- 新协议 8 组穷举全部 violations=0（`take_vs_take` 42/82、`take_x3_empty` 41454、`pop_vs_topup` 80、`give_vs_topup` 210、`give_vs_take` 231、`double_give_same_handle` 248、`retire_vs_reclaim` 21 terminals）。
- 契约/ABA/wrap/F1：`[ABA]` CAS rejected=1、stale rejected、final gen=4 PASS；`[wrap]` no wrap->0 PASS；`[F1-fixed gen_cas]` G2=REJECTED、slot 保持 TAKEN(P0,gen=4)、pending=0/retired=0、T.give_back=OK、violations=0 PASS（legacy_state_only 对照仍复现 UAF）。
- `[stress] rounds=2500 ops=4747 errors=0`（counters 与 t17 一致）。

## 6. 最终只读复核（08:29:48，`gates-t24-final-state.json`）

- `bin/yuanguard_hv.sys`：**`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`** / 329,088 字节，mtime 08:28:11；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 08:29:38 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4` / 324,480 字节，mtime 06:47:24；`bin != deployed`（**未部署预期**；因此未运行 `verify_artifact.ps1 -DeployCheck`）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 0811c5c2359983f69ee76acff1533407e01c7e1e2eda7a7380346f8621ca99a4`（指向已部署件，与 `docs_check` 通过一致；按 t25 记录 captain 指示未改为候选镜像 `1E270791…`；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；`bin` 无 `*.tmp`、共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部仍同一提交（无新提交）；`git status --short`：15 个既有已修改跟踪文件 + 既有未跟踪条目（未因本任务改源码/文档/`.gitignore`）。
- 源码/文档哈希与 §1 一致：`npt_core.c` `74E30E3E…1F5F58A5`/1986 行、`npt.h` `EBECD426…9C85FE0B`/187 行、`yghv_pt.c` `138BFBCF…F78AF71C3`、`protect.c` `C45994F4…3FB2C35C`、`control_device.c` `BBC47664…67D2D107`、`island_entry_check.ps1` `9334480B…0755945`、`HANDOFF.md` `62BAAFAD…643527`、`PLAN.md` `865284D3…93BE18`、`HANDOFF_NEXT_SESSION.md` `DAF66FED…0A2FD2`。
- 同名备份干扰：`work` 下不存在 `.c/.h/.cpp/.md/.asm` 非 `.bak` 文件；所有源码备份均为 `.bak`，不会被 `source_citation_check` 源索引收录；该门禁 PASS 且无漂移 FAIL。`work/m4-arch01c` 内另有 t22/t23 的构建/门禁日志与模型输出（`.log/.txt`），不影响检查器。

## 7. 结论与边界

- 全部验收项通过：干净环境默认重建（`BUILD_ID=20261220_082420`，`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `1E270791…`/329,088 字节，与 t27 最终一致可复现）；所有门禁（`validate-plan`、`docs_check` 无 SKIP、`source_citation_check`、`run_map_checks`、`island_alloc`、`island_write`、`irql_contract`、`passive_api`、`island_entry` 57/57 经 captain 批准、`eol_check`、`verify_artifact` 不带 `-DeployCheck`）退出码 0；三个模型 `EXIT=0` / `RESULT: ALL CHECKS PASSED`；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `0811C5C2…`），未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、docs、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁与 Python 离线模型结果；不是实机证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；ARCH-01c `reader/writer` 满/忙 fail-closed 返回码、延迟回收在线行为仍需后续实机确认，`DEF-05`/`ARCH-03`/`ARCH-01c` 不应据此升级为 `device-current`。
