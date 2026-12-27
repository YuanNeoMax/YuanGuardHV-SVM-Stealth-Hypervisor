# M4 ARCH-02a 崩溃修复（t35）独立门禁复核报告（t38 / gate-runner）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t38（attempt 1，attempt_id `876b4c29-774b-493f-8295-be9921a8df53`）
- 背景：ARCH-02a 首轮默认镜像实机崩溃后的 t35 修复（direct-map 首末字节 `MmIsAddressValid` 校验等）；t35 实现报告 `reports/M4-ARCH-02a-context-impl.md`、引用同步 `reports/M4-ARCH-02a-citation-sync-t35.md`。
- 结论：**干净环境重建与 t35 构建逐字节一致（`BUILD_ID=20261220_110239`，镜像 `7653CE83…`/335,232 字节）；全部门禁退出码 0；6 个离线模型 + `full_callgraph_scan.py` 全部 EXIT=0；`mem_island.c` 的 `MmIsAddressValid` 仅 2 处真实调用且都在批准点 `yghv_ctx_phys_check` 内。**

## 1. 开工只读基线（11:02:29）

- `YGHV*` 环境变量 0 个；无并发构建/门禁进程。
- `bin/yuanguard_hv.sys`（t35 最终构建）：`7653CE83B3692BCA0462004269FA4BBA4F38513ABA2921C4A032518C94500D66` / 335,232 字节，mtime 10:59:45；`bin/yuanguard_hv.map` `E545B357DA38279722BCB82382185654E091CB9D0EF67688D476643434403A5B` / 253,719 字节；manifest `generated_at=2026-12-20 10:59:50`、`tracked_dirty_count=18`、deployed `1E270791…`。
- `C:/yghv_pa.sys`：`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A` / 329,088 字节，mtime 08:28:11（此前部署的 ARCH-01c 镜像；本轮未部署）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`（只读；`WIN32_EXIT_CODE : 1077 (0x435)` 为当前 SCM 记录的既存值，与本轮构建/门禁无关）。
- 源/文档哈希（构建与门禁前后不变）：
  - `YuanGuardHV/hv/mem/mem_island.c` 463 行 `AE57BCF7D516F643D26D60E9433BA2E5F9BE23324052F061B9D9DEAA3FE5C022`
  - `YuanGuardHV/hv/common/mem_island.h` 105 行 `96BC27785807FD5AB2027095714320DBA226E8E775847ED94B4A7E495170A14E`
  - `YuanGuardHV/hv/main.c` 6332 行 `206363AFF7EDCA2468C3093D71C7D964947E13EC19E1A6D0AB45FF37A5654D4D`
  - 未变的其他文件：`npt_core.c` `6C06215C…63E32B`/1985 行、`npt.h` `EBECD426…85FE0B`/187 行、`yghv_hv.cpp` `2FF21F79…F125FA`/9452 行、`protect.c` `44DDF511…8BF4D9`/3023 行、`yghv_guard.c` `008369CE…E45B5`/1861 行、`build.bat` `8FC1B2B3…01B194C2`、`tests/island_entry_check.ps1` `0F93197B…FFFB26412`
  - `docs/HANDOFF.md` 8139 行 `56DEF131A226A203491BEB9C426161384E96B4CA681DBC3DE8F05F7CCC685E4E`；`docs/PLAN.md` 588 行 `3DD51A4F8E507FC5D1A1E51B0DE8556B9BBB92CFE7743CE77C1EB7EF5B6BE431`
  - `tests/island_entry_check.ps1:30`：`$maxEntryEdges = 60   # ARCH-02a approved 2026-12-20 (captain): ...`（ACT 02a 预算 60，注释完整）；`:31` baseline 42 未变。
- 同名备份干扰：`work/` 下不存在 `.c/.h/.cpp/.md/.asm` 非 `.bak` 文件（快照 `non_bak_source_like_in_work=[]`）；所有源码备份仍为 `.bak`，不被 `source_citation_check` 索引收录。

## 2. 干净环境重建（`logs/run_build729.ps1`）

- 后台作业 `pwsh-143ce338ed424d67`；命令逻辑：移除全部 `YGHV*` 环境变量（输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（脚本内部设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。作业 **completed，exit code 0**。
- 构建日志 `logs/build_729.log`（471 行；归档副本 `logs/m4-arch02a-t35/logs/build_729.log`，与当前同 SHA-256 `51CD32A34C3552258A7D02E9399B0835E50E30259177E7561F5F95B3536B6ED4`；另存 raw/err）关键行实读：
  - `1: # BUILD_ID=20261220_110239  started=11:02:39  step=206`
  - `22: [PASS] IRQL contract ...`；`29: [PASS] passive api ... 138 function(s) in the island set, 781 from the PASSIVE roots`；`36: [PASS] island write ... 195 ... 138`；`46: [PASS] island alloc ... 0 of 88 ... 138`
  - `223: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`
  - `295: [PASS] island entry: the number of ways into the island is within budget`
  - `299: check stats: scripts=47 passes=171 selftests=120`
  - `303: ALL SOURCE CHECKS PASS`；`441: ALL MAP CHECKS PASS`；`444: Successfully signed`
  - `450: [PASS] docs ...`（签名后复核）；`452: artifact manifest written`；`453: image sha256=7653CE83B3692BCA0462004269FA4BBA4F38513ABA2921C4A032518C94500D66 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `454: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`455: BUILD_EXIT=0`
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新镜像/产物：`bin/yuanguard_hv.sys` **`7653CE83B3692BCA0462004269FA4BBA4F38513ABA2921C4A032518C94500D66`** / **335,232 字节**，mtime 11:06:42 —— 与 t35 `BUILD_ID=20261220_105450` 镜像**逐字节一致（可复现）**；`bin/yuanguard_hv.map` `E545B357DA38279722BCB82382185654E091CB9D0EF67688D476643434403A5B` / 253,719 字节；`artifact_manifest.json`（`verify_artifact` 11:08:02 重写）`generated_at=2026-12-20 11:08:02 +08:00`、`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=18`、`build_config=206+coexist+gnpt`、image 同哈希/335,232/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `E545B357…`/253,719、deployed `1E270791…`。

## 3. 归档（`logs/m4-arch02a-t35/`）

- `logs/build_729.{log,raw.log,err.log}`（构建日志副本同哈希 `51CD32A3…536B6ED4`）；`bin/` 71 文件全量（含 sys/map/obj/manifest/check_stats）；`check_stats.txt`（`C89FE37E…04A095A`，`scripts=47 passes=171 selftests=120`）；`gates-t38-summary.json`（构建后摘要，manifest 已同步至 verify 后）；`gates-t38-final-state.json`（11:08:15 最终只读快照）；`mmisaddressvalid-audit.txt`（行审计）；各门禁/模型/调用图日志。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `5E3D5EC24955805AFE199C6819D262A86E37BC848B04D16F7BBEDA566B5647AF`。
- 日志 SHA-256：`gate-validate-plan.log` `AFFEF671…D68CD5F1`；`gate-docs-check.log` `D1F228B1…F440894A`；`gate-source-citation-check.log` `DEF4AF77…F6373DF8`；`gate-map-checks.log` `C3A9E58C568409A04AA32D4A1CC4D5AD3E5BBE25DA181A1D3F9FCA4EE874FA24`；`gate-island-alloc.log` `FE2E026B…83289E5`；`gate-island-write.log` `48A112A0…48760D04`；`gate-irql-contract.log` `0A8A99D4…5BBAA689E`；`gate-passive-api.log` `31CB12F0…78B8C30`；`gate-island-entry.log` `433C3AB0…4B684E4EA`；`gate-eol-check.log` `EFB5C8FB…B9BA5B1C`；`gate-verify-artifact.log` `DED7341B2448A5A2C0F144A810AEE12E76EE544E0D6EC22FE47F4CAA1D85844B`。
- 模型/扫描日志：`gate-context-model.log` `51814270…25BEA275`；`gate-cr-decode-model.log` `8814E5EA…B4C6F4`；`gate-island-range-model.log` `CF611F33…678C1C95`；`gate-retire-model.log` `F94F238C99666198FC31035826F5A6D51A0CCC3B27C72CD0AFD2463F57C3436B`；`gate-registry-model.log` `F58743C97136D2DD33CA6D82D3D2B078221C215F9FADBF58594F3927E0D0B284`；`gate-reserve-model.log` `1FEAA9636838529F7D24FE0468A2762500D87E9ECCC6EAB5CC1F0287CA677191`；`gate-full-callgraph-scan.log` `BBFF5E49…3DA5037AFB`；`gates-t38-final-state.json` `973C09AB990831CB08B64B4BE918193705B8237C4FAA727F6ACF3E5AD2409167`；`gates-t38-summary.json` `F51E3D58C604B38BECE1F7757BD39A1AF25E410A211388B61C8C2B3759C0325A`；`mmisaddressvalid-audit.txt` `DFA6F2B8249956B0FFA2BF87AB77D4C5A380002568EC4E14DADEA854BEB33910`。

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（统计与镜像哈希声明均实际比对；`image-hash` 行仍 `1e270791…` 命中已部署 `C:/yghv_pa.sys`） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations`；6 项自检全 PASS；2 条 `[INFO]` 同名歧义（`HANDOFF.md:802`→README.md 6 处；`HANDOFF_NEXT_SESSION.md:47`→build.bat 2 处）；**无漂移 FAIL** | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check` PASS（parsed 2544 symbols）；`string_encryption_check` PASS（220-line/6 exempt/13 absent/2 self-tests）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`island alloc: ... 0 of 88 ... 138 function(s) in the island set` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (138 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1030`；`island set: 138 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none`；PASS | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`passive api: 11 ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (138 function(s) in the island set, 781 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 138 function(s) reachable from 17 VMEXIT root(s); 55 door(s) in (baseline 42, budget 60)`；PASS —— **与 ARCH-02a 一致：55 doors、无新 door**；预算 60 为 captain 批准注释（`island_entry_check.ps1:30`，未变 `0F93197B…FFFB26412`），无宏隐藏（参见 §4.1） | `gate-island-entry.log` |
| 10 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `214 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`；PASS + self-test PASS | `gate-eol-check.log` |
| 11 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=7653CE83… size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `1E270791…`（未部署预期；不跑 `-DeployCheck`，该开关按设计会因 bin≠deployed 失败） | `gate-verify-artifact.log` |

### 4.1 `island_entry` 与宏隐藏

- `tests/island_entry_check.ps1:30` 的预算 `60` 带 captain 批准注释（ARCH-02a bounded context-read/cache 原语，报告确切入口名、无宏/`forceinline` 隐藏），baseline 42 未变。本轮实跑 `[island] 138 function(s) reachable from 17 VMEXIT root(s); 55 door(s) in (baseline 42, budget 60)` PASS：与 t30/t31 后的 55 一致，**无新 door**；t35 仅修改 `mem_island.c`/`mem_island.h`/`main.c` 注释与检查，不改变门数。
- `island_alloc`/`island_write`/`irql_contract`/`passive_api` 均保持 138 岛内函数、0/88 分配点、195 写点无 VMEXIT 可达、11 个 PASSIVE API 调用点全 PASSIVE 可达。`run_source_checks` 内建 `script_call_check`/`island_entry` 亦在构建日志 PASS（行 295 等）。

## 5. 离线模型与全源调用图（全部 EXIT=0）

| 模型 | 退出码 | 输出/关键结果 | 日志 |
|---|---|---|---|
| `m4/context_cache_model.py` | 0 | 64 行，`RESULT: ALL CHECKS PASSED`；`CTX_READ_CORPUS pass=19 fail=0`；`GUEST_WALK_CORPUS pass=7 fail=0`；`OLD_COUNTEREXAMPLES caught=3/3`；事件归属矩阵 PASS；`[fuzz] rounds=5000 allowed=618 refused=4382 violations=0 mm_calls=0` | `gate-context-model.log` |
| `m2/cr_decode_model.py` | 0 | 11 行，`CR_DECODE_CORPUS pass=10 fail=0` | `gate-cr-decode-model.log` |
| `m2/island_range_model.py` | 0 | 12 行，`ISLAND_RANGE_CORPUS pass=11 fail=0` | `gate-island-range-model.log` |
| `m4/retire_model.py` | 0 | 335 行，`RESULT: ALL CHECKS PASSED`；旧 3 残留 violations 10/10/1；新 4 穷举全 0（17091/10308/4380/1170 终端）；`[stress] rounds=1500 ops=2980 errors=0` | `gate-retire-model.log` |
| `m4/registry_model.py` | 0 | 120 行，`RESULT: ALL CHECKS PASSED`；旧 4 反例 violations 36/60/8260/2400；新 7 组穷举全 0；`[stress] rounds=1500 ops=2987 errors=0` | `gate-registry-model.log` |
| `m4/reserve_model.py` | 0 | 173 行，`RESULT: ALL CHECKS PASSED`；旧 2 反例 violations=1；新 8 组穷举全 0；ABA/wrap/F1 gen_cas PASS；`[stress] rounds=2500 ops=4747 errors=0` | `gate-reserve-model.log` |
| `m2/full_callgraph_scan.py` | 0 | 6 行：`total functions parsed: 1008`；`reachable from SvHandleVmExit: 126`；`SvHandleVmExit -> ['KeBugCheckEx', 'KeLowerIrql', 'KeRaiseIrqlToDpcLevel', '__svm_stgi']`；`Sv* reachable: ['SvHandleCpuid', ...]`；`non-Sv* reachable callers of MmGetPhysicalAddress/MmGetVirtualForPhysical:`（空） | `gate-full-callgraph-scan.log` |

说明：`full_callgraph_scan.py` 仅统计 `MmGetPhysicalAddress`/`MmGetVirtualForPhysical`，**不包含 `MmIsAddressValid`**；对后者的独立审计见 §6。

## 6. `MmIsAddressValid` 独立审计（`mem_island.c`）

- 命令：`Select-String -Path YuanGuardHV/hv/mem/mem_island.c -Pattern MmIsAddressValid`；另对 `mem_island.h` 及全 `YuanGuardHV` `.c/.cpp/.h` 做了上下文核对。审计文件 `logs/m4-arch02a-t35/mmisaddressvalid-audit.txt`。
- **`mem_island.c` 出现次数：4 次**（全文正则计数 4）：
  - 行 183：注释 `checks it asks MmIsAddressValid() (<= DISPATCH, PTE inspection, no lock)`
  - 行 236：注释 `MmIsAddressValid is _IRQL_requires_max_(DISPATCH_LEVEL): this is pure`
  - **行 240：`if (!MmIsAddressValid((PVOID)(ULONG_PTR)va)) return 0;`**（首次字节）
  - **行 241：`if (!MmIsAddressValid((PVOID)(ULONG_PTR)last)) return 0;`**（末字节）
- 位置归属：两处真实调用都在 **`static int yghv_ctx_phys_check(uint64_t pa, SIZE_T len, uint32_t align, int allow_cross_page, uint8_t **out_va)`** 内（定义在 `mem_island.c:187-244`），位于 t35 注释标明的 ARCH-02a crash fix 块（`:230-241`）：先做长度/对齐/PA 回绕/RAM range/base 校验与 `last = va+len-1`、`last<va || last<YGHV_DIRECTMAP_MIN` 拒绝，然后对 direct-map `va` 与 `last` 各做一次 `MmIsAddressValid`，两者皆真才 `*out_va`；**仅此批准点**，`mem_island.c` 其它函数（`dm_init`、`yghv_ctx_phys_read`、`yghv_ctx_guest_va_to_pa`、`yghv_ctx_read_guest_linear`、`yghv_island_read/write` 等）无 `MmIsAddressValid` 调用；`mem_island.h:13` 仅注释提及。`#include`/声明无其它 token。
- 全仓上下文（供参考，非本轮改动）：其它 `MmIsAddressValid` 调用位于 `yghv_apc.c`、`yghv_inject.c`、`yghv_obguard.c`、`yghv_offsets.c`、`yghv_safe.c` 等既有代码；本轮要求的 `mem_island.c` 审计范围仅指向上述 240/241 两处，未见其它新增调用。

## 7. 最终只读复核（11:08:15，`gates-t38-final-state.json`）

- `bin/yuanguard_hv.sys`：`7653CE83B3692BCA0462004269FA4BBA4F38513ABA2921C4A032518C94500D66` / 335,232 字节，mtime 11:06:42；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 11:08:02 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A` / 329,088 字节，mtime 08:28:11；`bin != deployed`（**未部署预期**）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`（指向已部署件，`docs_check` 通过一致；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`（`WIN32_EXIT_CODE 1077 (0x435)` 为 SCM 既存值）；`bin` 无 `*.tmp`，共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部仍同一提交（无新提交）；`git status --short`：18 个既有已修改跟踪文件 + 既有未跟踪条目（未因本任务修改源码/文档/`.gitignore`）。
- 源码/文档哈希与 §1 完全一致（`mem_island.c` `AE57BCF7…E5C022`/463 行、`mem_island.h` `96BC2778…170A14E`/105 行、`main.c` `206363AF…5654D4D`/6332 行、`npt_core.c` `6C06215C…63E32B`、`yghv_hv.cpp` `2FF21F79…F125FA`、`protect.c` `44DDF511…8BF4D9`、`yghv_guard.c` `008369CE…E45B5`、`build.bat` `8FC1B2B3…01B194C2`、`island_entry_check.ps1` `0F93197B…FFFB26412`、`HANDOFF.md` `56DEF131…685E4E`、`PLAN.md` `3DD51A4F…7EF5B6BE431`）。
- 同名备份干扰：`work` 下无非 `.bak` 的 `.c/.h/.cpp/.md/.asm` 文件（快照 `[]`）；源码备份均为 `.bak`；`source_citation_check` 128 条 PASS 且无漂移 FAIL。

## 8. 结论与边界

- 全部验收项通过：干净默认重建（`BUILD_ID=20261220_110239`，`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `7653CE83…`/335,232 字节，与 t35 逐字节一致可复现）；全部 11 项门禁退出码 0（`island_entry` 55/60 无新 door）；6 个离线模型 + `full_callgraph_scan.py` 全部 EXIT=0；`mem_island.c` 的 `MmIsAddressValid` 仅 2 处真实调用且都在 `yghv_ctx_phys_check`（批准点 240/241），另有 2 处注释；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `1E270791…`）、未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、文档、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁、离线模型与全源调用图/文本审计结果；**不是实机验证**。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；t35 修复在真实 GIF=0 退出路径上的行为仍需后续实机确认，不应据此升级 `device-current`。
