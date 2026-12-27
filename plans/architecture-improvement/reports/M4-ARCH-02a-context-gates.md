# M4 ARCH-02a 干净重建、静态/文档/map 门禁与模型回归报告（t32 / gate-runner）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t32（attempt 1，attempt_id `85a1dd09-3631-420e-9e70-ce37964feadb`）
- 前置：t31 复审 PASS（N1/N2 为 Low 非阻断，仅记录）、t33 docs 行号同步完成；工作树 HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（18 个既有已修改跟踪文件，无新提交）
- 结论：**清空 `YGHV*` 干净环境重建成功且与 t30 最终构建可复现一致（镜像 `95A91050…`/335,232 字节）；全部要求的门禁退出码 0；6 个离线模型与 `full_callgraph_scan.py` 全部 EXIT=0 / 预期 PASS**。

## 1. 开工只读基线（10:08:08）

- 环境：`YGHV*` 变量 0 个；无并发构建/门禁进程。
- 开工时 `bin/yuanguard_hv.sys`（t30 最终构建）：SHA-256 `95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926`，335,232 字节，mtime 09:55:47；`bin/yuanguard_hv.map` `D61170F7AF25CC66F1B15B0CAE4FD25C313E79C46F4EBB3D13ABC7BFFA22D0F0` / 253,064 字节；`bin/artifact_manifest.json` `generated_at=2026-12-20 09:55:52`、`tracked_dirty_count=18`、image 同哈希、deployed `1E270791…`。
- `C:/yghv_pa.sys`：`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A` / 329,088 字节，mtime 08:28:11（已部署基线，本轮未部署）。
- `sc.exe query yghvpa`（只读）：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。
- 源码/文档哈希（构建/门禁前后不变；与 t31 复审记录一致）：
  - `YuanGuardHV/hv/common/mem_island.h` 102 行 `084211D3234DFE29B268A82A613C1F7CB15A2F71DE169218746A6A35EA1A592F`
  - `YuanGuardHV/hv/mem/mem_island.c` 449 行 `0E7070D46D43F792D218211DA1D86E841B30DB2B34A3366A07B0D6C9E828FBDB`
  - `YuanGuardHV/hv/arch/npt_core.c` 1985 行 `6C06215CAFB2C7379735250DA9B2B4812E9D2922C94590B70FBD8C50E563E32B`；`YuanGuardHV/hv/common/npt.h` 187 行 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`
  - `YuanGuardHV/hv/arch/yghv_hv.cpp` 9452 行 `2FF21F79F09935280F85E4B8DAB32D9B4BFD0C36AE2747A5F3E6C795ABF125FA`；`YuanGuardHV/hv/protect.c` 3023 行 `44DDF5117AB79ADCA9A79048200800A4A38FC3F9B6F4EE42AA40D62F638BF4D9`；`YuanGuardHV/hv/features/yghv_guard.c` 1861 行 `008369CE2BA0BE824D1E6EA8541455BC563E3208DE60F8053430395A669E45B5`；`YuanGuardHV/hv/main.c` 6315 行 `D707EA4DE0237D8871DB620763F39055C4168DDE9CDB2003D61CC548D408B69B`
  - `YuanGuardHV/build.bat` 299 行 `8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`；`YuanGuardHV/tests/island_entry_check.ps1` 145 行 `0F93197BC964BE1CADB3A10EACC4C15EC213E237072E0448BD84EBBFFFB26412`
  - `docs/HANDOFF.md` 8139 行 `42CE43563BB9EB3F95C6D54F43A80F8D2DF8E6518563DF172ECBCC03DC55801F`；`docs/PLAN.md` 588 行 `2F43EFE05C609A3406ACEE74C53F89B57A7EBE115E6C4E3AA857B6AF29940F3E`；`docs/HANDOFF_NEXT_SESSION.md` 97 行 `EC4E2D9C9C4E221CDAFD5A3EB12A2DBC454A18E5D5F1E752F405C26F169CDB55`
- 同名备份干扰核查：`work/` 下所有源码备份均为 `.bak`（`work/m4-arch02a/backup/{npt_core.c.bak,protect.c.bak,control_device.c.bak,npt.h.bak}` 等），不存在非 `.bak` 的 `.c/.h/.cpp/.md/.asm` 文件可被 `source_citation_check` 源索引收录；`work/` 下另有分析脚本 `arch02a_paths.py`、`m4-arch02a/{docs_drift.py,drift_map.py,island_dump.ps1,list_doors.py}` 属 `.py/.ps1` 分析工具（非源码同名副本、非备份），不影响该门禁。

## 2. 干净环境默认重建（`logs/run_build729.ps1`）

- 后台作业：`pwsh-0aeeaa5d013b4ad7`；命令逻辑：移除全部 `YGHV*` 环境变量（作业输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（脚本内部设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。
- 作业结束：**completed，exit code 0**；控制台尾输出 git CRLF warning。
- 构建日志 `logs/build_729.log`（471 行；归档副本 `logs/m4-arch02a/logs/build_729.log`，与当前文件 SHA-256 均 `DB2ED1C39D62BD5AAFA07B87BDE12E484D0DDB64A9244D1550802ED08081C433`；另有 raw/err 副本）关键行实读：
  - `1: # BUILD_ID=20261220_100818  started=10:08:18  step=206`
  - `223: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`
  - `295: [PASS] island entry: the number of ways into the island is within budget`
  - `299: check stats: scripts=47 passes=171 selftests=120  (written to D:\yuanguard\YuanGuardHV\bin\check_stats.txt)`
  - `303: ALL SOURCE CHECKS PASS`；`441: ALL MAP CHECKS PASS`
  - `444: Successfully signed: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`
  - `450: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（签名后复核）
  - `452: artifact manifest written: D:\yuanguard\YuanGuardHV\bin\artifact_manifest.json`
  - `453: image sha256=95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `454: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`455: BUILD_EXIT=0`
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
  - 构建内门禁/静态结果行：`:22` IRQL contract PASS；`:29` passive api 11 sites / 138 island funcs / 781 PASSIVE roots；`:36` island write 195 sites / 138；`:46` island alloc 0/88 / 138。
- 新产物（与 t30 最终 `BUILD_ID=20261220_095142` 逐字节一致，可复现）：
  - `bin/yuanguard_hv.sys` SHA-256 **`95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926`**，**335,232 字节**，mtime 10:12:21。
  - `bin/yuanguard_hv.map` SHA-256 `D61170F7AF25CC66F1B15B0CAE4FD25C313E79C46F4EBB3D13ABC7BFFA22D0F0`，253,064 字节。
  - `bin/artifact_manifest.json`：构建生成 10:12:27，`verify_artifact.ps1` 10:13:51 重写后 `generated_at=2026-12-20 10:13:51 +08:00`；`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=18`、`build_config=206+coexist+gnpt`、image `95A91050…`/335,232/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `D61170F7…`/253,064、deployed `1E270791…`。

## 3. 归档（`logs/m4-arch02a/`）

- `logs/build_729.{log,raw.log,err.log}`（`.log` 与当前同哈希 `DB2ED1C3…08081C433`）；`bin/` 71 文件全量（含 sys/map/obj/`artifact_manifest.json`/`check_stats.txt`）；`check_stats.txt`（`C89FE37E2142D2C56FC186054EE677861EB2715E25E48F66FFBCF806B04A095A`，`scripts=47 passes=171 selftests=120`）；`gates-t32-summary.json`（构建后摘要，manifest 已同步为 verify 后版本）；`gates-t32-final-state.json`（最终只读快照，10:14:06）。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `A6DF42BDF386D7B86183E3EA246FAD003DB5A62490A7B501A4D1AAC8677DEA5E`。
- 门禁/模型日志 SHA-256（`logs/m4-arch02a/`）：
  - `gate-validate-plan.log` `AFFEF6714E08B92412CA46C1E1EC7749DB59B8268D7CB11E84256B45D68CD5F1`（30 B）
  - `gate-docs-check.log` `D1F228B1B32471FC38C714C0BAC36EB53570C58C382F45F6237A4896F440894A`（123 B）
  - `gate-source-citation-check.log` `DEF4AF7730B3621C55AA4509244B298860483DCAAF46C17A83500FA9F6373DF8`（1207 B）
  - `gate-map-checks.log` `6C6666357516BB207BC08B82982CC3B4619920A851C7E4AE3CB398D9FC5CCE92`（4096 B）
  - `gate-island-alloc.log` `FE2E026B299792EBDBC8A4A27AC66CC708D9AD4B121CD829C93D8EE4483289E5`（822 B）
  - `gate-island-write.log` `48A112A092CFFE54B9C149AB867BC3C51AEF4FF61591488FDDF8EA0D48760D04`（1003 B）
  - `gate-irql-contract.log` `0A8A99D40FBF3FA8440837DEEA6B9302ECFC9B1B071E31207C1BE0D8BBAA689E`（619 B）
  - `gate-passive-api.log` `31CB12F076FFEC662A0393FCD42681DA1B9863482F91C620A5E06F93278B8C30`（1114 B）
  - `gate-island-entry.log` `433C3AB039239F1A44433B5DB5269F3A9EB2F90101830E33ADC05452B684E4EA`（186 B）
  - `gate-eol-check.log` `EFB5C8FB66A5343AA79DA97D3287E7F4884E10559DCA098E8ECC7280B9BA5B1C`（207 B）
  - `gate-verify-artifact.log` `DADD0B109E0F351BE229A41CF90BD85A3ACE50815F00E173BB10530A375E9E64`（2109 B）
  - `gate-context-model.log` `518142700723BB2BBF78BA7075D7561C48D3008F4B3BF343CE6E795D25BEA275`（2572 B）
  - `gate-cr-decode-model.log` `8814E5EAD7BDE49E03AC608A87FC964F6342D631BE9F6A2D793BF79F66B4C6F4`（1058 B）
  - `gate-island-range-model.log` `CF611F33467B90004CA0714011F27D34D2826B9F56428784DA984F7F678C1C95`（852 B）
  - `gate-retire-model.log` `62365418DDFC0261562DEE58F01358BBEA3C86D3EEE98780B4D9C73DDF560F34`（10807 B）
  - `gate-registry-model.log` `DE85BF8EE681D2778B2455D3FE050FC4F0709EBE7F1F48E221445D9E99B23218`（5476 B）
  - `gate-reserve-model.log` `8377B16620746AC8F2AD3EA33B167A06BCB43093FE515605DC288FF8F7DD8B3B`（7027 B）
  - `gate-full-callgraph-scan.log` `BBFF5E4967EEC88F1CD11305DA3AF7D204FCB2BD3D62DB522E4311F3D5037AFB`（444 B）
  - `gates-t32-final-state.json` `AD62329AD5D4057C52C4E6B0DBD14B71267EDB5E7F0FF1D540CC97AE7DDCA92D`（2705 B）；`gates-t32-summary.json` `99D0D4525CE032C13368F2BE217572A475F555454AC25B5D012EAD32602FF027`（1894 B，构建后、final 快照前）

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | 仅 1 行 PASS：`docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（统计计数与镜像哈希声明均实际比对；`image-hash` 行仍 `1e270791…`，命中已部署 `C:/yghv_pa.sys`，候选 `bin` 新哈希未部署不参与该声明） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；6 项自检全 PASS；2 条 `[INFO]` 同名歧义提示（`HANDOFF.md:802` cites `README.md` 存在 6 处；`HANDOFF_NEXT_SESSION.md:47` cites `build.bat` 存在 2 处）；**无漂移 FAIL**（t33 同步已生效，改前 t33 报 126 resolved + 1 FAIL） | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check.ps1` PASS（parsed 2537 symbols；guard state 拒绝列表含新增 `g_guard_pa_not_ready`/`g_protect_pa_ready`/`g_protect_pa_not_ready`/`g_protect_pa_lo`/`g_protect_pa_hi`；各 island region 校验通过）；`string_encryption_check.ps1` PASS（220-line table matches generator；6 direct imports；13 export names absent both encodings；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`[PASS] island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 138 function(s) in the island set)` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`[PASS] island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (138 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1030`；`island set: 138 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none (checked, not assumed)`；`[PASS] IRQL contract: reachability-derived island set; no gate, no unpaired hide, no lying *_bare; no positional pointer tables` | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`[PASS] passive api: 11 call site(s) of PsGetContextThread/PsSetContextThread/PsSuspendProcess/PsResumeProcess -- none reachable from a VMEXIT root, all reachable from a PASSIVE root (138 function(s) in the island set, 781 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 138 function(s) reachable from 17 VMEXIT root(s); 55 door(s) in (baseline 42, budget 60)`；`[PASS] island entry: the number of ways into the island is within budget`（详见 §4.1） | `gate-island-entry.log` |
| 10 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `214 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`；`[PASS] line endings: no file mixes CRLF with bare LF`；`[PASS] self-test: planted mixed-EOL file was caught, clean file was not` | `gate-eol-check.log` |
| 11 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `1E270791…`（与 bin 不同属未部署预期，故不跑 `-DeployCheck`）；`sig=UnknownError` 为测试证书链既有状态（脚本按设计只记录，不代表可加载性） | `gate-verify-artifact.log` |

补充：`build.bat` 已自动执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`，日志行 303；行 299 stats 47/171/120；行 223/302/450 docs PASS；行 295 island entry PASS；行 22/29/36/46 四个岛内静态 PASS）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）与签名后的 `verify_artifact.ps1`。

### 4.1 `island_entry_check` 预算与实测（captain 预先批准 57→60）

- `YuanGuardHV/tests/island_entry_check.ps1:30` 实读：`$maxEntryEdges = 60   # ARCH-02a approved 2026-12-20 (captain): bounded context-read/cache primitives (island_read/addr, ctx_phys_read/guest walk) may add real island entries; report exact names, no macro/forceinline hiding`；`:31` `$baselineEntryEdges = 42` 未变；`:135` 输出格式与 `:137` 超预算 FAIL 逻辑未弱化（仍 `$count -gt $maxEntryEdges` 即失败）。
- **批准理由与来源**：预算 57→60 是 captain 为 ARCH-02a 预先批准的显式变更，允许 bounded context-read/cache 原语（`island_read`/`addr`、`ctx_phys_read`/guest walk）引入真实岛内入口，并要求报告确切入口名、不得以宏/`forceinline` 隐藏。该注释已在脚本行内注明。
- **实测结果：55 doors / baseline 42 / budget 60，PASS，exit 0**——实际未用新增额度，较 ARCH-01c 的 57 doors 净降 2（新增入口 2 个：`yghv_ctx_phys_check <- yghv_island_write`、`yghv_ctx_phys_read <- yghv_island_read`；旧 4 个 ARCH-01c reader/writer 入口已减少/并回，净 -2；t30 实现报告一致）。`island_entry_check` 仍以 baseline 42 做回升校验，未改检查器逻辑、无宏隐藏。

## 5. 离线模型回归（全部 EXIT=0）

### 5.1 新模型 `plans/architecture-improvement/m4/context_cache_model.py` — `CONTEXT_MODEL_EXIT=0`（64 行，`RESULT: ALL CHECKS PASSED`）

- bounded physical read corpus：`CTX_READ_CORPUS pass=19 fail=0`（含 valid 1/8/15/页尾 8/最大 16 字节通过；len 0/17、零 PA、PA+len 64 位回绕、RAM 外低/高、跨 RAM 区间边界、未对齐 8 字节 PT 读、跨页 0x1FFC+8、跨页 allowed 标志、cache not-ready、空 direct-map base、低 base、base+pa 溢出等全部按预期拒绝/通过）。
- guest walk corpus：`GUEST_WALK_CORPUS pass=7 fail=0`（4k/2MB/1GB walk、跨 guest 页线性读、未对齐/出 RAM/not-ready 拒绝）。
- 旧行为反例仍被捕获：`OLD_COUNTEREXAMPLES caught=3/3`——cache 未就绪且无 DecodeAssist 时旧 fetch 调 MmGetVirtualForPhysical/越界读（mm_calls=1, oob_reads=1），新路径无字节返回 reason=`pt-read:not-ready` 走 CR 硬件 fallback R10；guest PT PA 0x800000 越 RAM 旧调 MM/越界，新拒绝 reason=`pt-read:outside-ram`；NPT pdpt_va 缓存缺失旧 `mm_fallback`、新 NULL-fail-closed。
- 事件归属矩阵 PASS：CR path `RIP=NRip` only，不写 CR2/EventInj；NPF 成功 `Cr2=gva/ec=e1 P/W/U`，失败 `Cr2=0/ec=P0(0x2|0x4)`。
- fuzz：`rounds=5000 allowed=618 refused=4382 violations=0 mm_calls=0`。

### 5.2 回归模型

| 模型 | 退出码 | 输出末行 / 关键结果 | 日志 |
|---|---|---|---|
| `m2/cr_decode_model.py` | 0 | `CR_DECODE_CORPUS pass=10 fail=0`（0F22 formA/formB、rsp→hardware fallback、扩展寄存器、DecodeAssist n=0、截断、错操作码、r12、跨页仅 2 字节→fallback R10 等 10 例） | `gate-cr-decode-model.log` |
| `m2/island_range_model.py` | 0 | `ISLAND_RANGE_CORPUS pass=11 fail=0`（窗口内、跨页允许/拒绝、len 0/9、va 回绕、窗口外等） | `gate-island-range-model.log` |
| `m4/retire_model.py` | 0 | `RESULT: ALL CHECKS PASSED`（335 行）；旧 3 残留 violations 10/10/1；新 4 穷举全 0（17091/10308/4380/1170 终端）；stress 1500/2980/0 | `gate-retire-model.log` |
| `m4/registry_model.py` | 0 | `RESULT: ALL CHECKS PASSED`（120 行）；旧 4 反例 36/60/8260/2400；新 7 组穷举全 0；stress 1500/2987/0 | `gate-registry-model.log` |
| `m4/reserve_model.py` | 0 | `RESULT: ALL CHECKS PASSED`（173 行）；旧 2 反例各 1；新 8 组穷举全 0；`[ABA]`/`[wrap]`/`[F1-fixed gen_cas]` PASS；stress 2500/4747/0 | `gate-reserve-model.log` |

说明：`cr_decode_model.py` 与 `island_range_model.py` 分别为 m2 的 10 例/11 例语料回归，其输出末行为各自语料计数而非 `RESULT: ALL CHECKS PASSED`；全部 `fail=0` 且退出码 0。

## 6. `full_callgraph_scan.py`（全源可达性扫描）— `FULL_CALLGRAPH_SCAN_EXIT=0`

- 完整输出存 `gate-full-callgraph-scan.log`（6 行）：
  - `total functions parsed: 1008`
  - `reachable from SvHandleVmExit: 126`
  - `hazard API hits in reachable set:` → `SvHandleVmExit -> ['KeBugCheckEx', 'KeLowerIrql', 'KeRaiseIrqlToDpcLevel', '__svm_stgi']`（仅 4 个显式 fatal/退出协议 API）
  - `Sv* reachable: ['SvHandleCpuid', 'SvHandleExceptionBp', 'SvHandleExceptionDb', 'SvHandleMsrAccess', 'SvHandleVmExit', 'SvHandleVmrun', 'SvInjectGeneralProtectionException']`
  - `non-Sv* reachable callers of MmGetPhysicalAddress/MmGetVirtualForPhysical:` 空（**无 MmGet* 可达调用者**）

## 7. 最终只读复核（10:14:06，`gates-t32-final-state.json`）

- `bin/yuanguard_hv.sys`：`95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926` / 335,232 字节，mtime 10:12:21；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 10:13:51 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A` / 329,088 字节，mtime 08:28:11；`bin != deployed`（**未部署预期**；未运行 `verify_artifact.ps1 -DeployCheck`）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`（指向已部署件，与 `docs_check` 通过一致；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；`bin` 无 `*.tmp`，共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部仍同一提交（无新提交）；`git status --short`：18 个既有已修改跟踪文件 + 既有未跟踪条目（未因本任务改源码/文档/`.gitignore`）。
- 源码/文档哈希与 §1 一致：`mem_island.h` `084211D3…1A592F`/102 行、`mem_island.c` `0E7070D4…28FBDB`/449 行、`npt_core.c` `6C06215C…63E32B`/1985 行、`npt.h` `EBECD426…85FE0B`/187 行、`yghv_hv.cpp` `2FF21F79…F125FA`/9452 行、`protect.c` `44DDF511…8BF4D9`/3023 行、`yghv_guard.c` `008369CE…E45B5`/1861 行、`main.c` `D707EA4D…08B69B`/6315 行、`build.bat` `8FC1B2B3…01B194C2`、`island_entry_check.ps1` `0F93197B…FFFB26412`、`HANDOFF.md` `42CE4356…C55801F`/8139 行、`PLAN.md` `2F43EFE0…9940F3E`/588 行、`HANDOFF_NEXT_SESSION.md` `EC4E2D9C…69CDB55`/97 行。
- 同名备份干扰：`work/` 下无非 `.bak` 的 `.c/.h/.cpp/.md/.asm` 文件（快照 `non_bak_source_like_in_work` 为空）；源码备份均为 `.bak`，不被 `source_citation_check` 源索引收录；该门禁 128 条引用 PASS、无漂移 FAIL。

## 8. 结论与边界

- 全部验收项通过：干净环境默认重建（`BUILD_ID=20261220_100818`，`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `95A91050…`/335,232 字节，与 t30 最终一致可复现）；所有门禁（`validate-plan`、`docs_check` 无 SKIP、`source_citation_check`、`run_map_checks`、`island_alloc`、`island_write`、`irql_contract`、`passive_api`、`island_entry` 55/60 经 captain 批准、`eol_check`、`verify_artifact` 不带 `-DeployCheck`）退出码 0；6 个离线模型 + `full_callgraph_scan.py` 全部 EXIT=0；归档完整；报告已写。
- t31 复审结论为 PASS，附带 N1/N2 两个 Low 非阻断限制（详见 `reports/M4-ARCH-02a-context-review.md`），本轮门禁与模型不改变其评审结论；本报告也不对 N1/N2 重新定性。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `1E270791…`）、未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、文档、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁与 Python 离线模型/全源调用图扫描结果；不是实机证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；ARCH-02a 的 direct-map/有界读取在真实 GIF=0 退出路径上的行为仍需后续实机确认，不应据此升级 `device-current`。
