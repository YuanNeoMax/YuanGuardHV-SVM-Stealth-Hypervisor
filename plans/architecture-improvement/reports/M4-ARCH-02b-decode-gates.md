# M4 ARCH-02b 独立门禁复核报告（t48 / gate-runner，attempt 2）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t48（attempt 2，attempt_id `b1c3c2bb-7e63-493d-8a16-f7687a88e21c`）
- 对象：ARCH-02b 解码增强（t46 实现）当前工作树（`yghv_hv.cpp` 9461 行、`yghv_cr_decode.h` 129 行、`svm_defs.h` 293 行）；HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（18 个既有已修改跟踪文件 + 既有未跟踪文件，无新提交）。
- 结论：**清空 `YGHV*` 干净重建成功且与 t46 构建逐字节一致（镜像 `34038BB4…`/335,232 字节）；全部 12 项门禁退出码 0；7 个离线模型全部 EXIT=0（`cr_decode_model_v2` pass=208 fail=0）。**

## 1. 开工只读基线（12:47:44）

- `YGHV*` 环境变量 0 个；无并发构建/门禁进程。
- 开工时 `bin/yuanguard_hv.sys`（t46 最终构建）：`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 字节，mtime 12:43:57；`bin/yuanguard_hv.map` `C9A130635F07AAEA871803B66C2E0053A057289200DB3BDBB15CF5C65A2051D3` / 254,865 字节；manifest `generated_at=2026-12-20 12:44:02`、`tracked_dirty_count=18`。
- `C:/yghv_pa.sys`：`84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB` / 334,208 字节，mtime 11:39:07（已部署基线；本轮未部署）。
- `sc.exe query yghvpa`（只读）：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。
- 开工时源码/文档哈希（构建与门禁后复核未变）：
  - `YuanGuardHV/hv/arch/yghv_hv.cpp` 9461 行 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`
  - `YuanGuardHV/hv/common/yghv_cr_decode.h` 129 行 `121C6DFE2B452FC7F6C7D4C0A0A81CE58482901C917C937C89C1CCC0357575E1`
  - `YuanGuardHV/hv/common/svm_defs.h` 293 行 `A1A18194AB004CA834DA83BBF61C879D53A80F068E5567EAFC803B84841324DA`
  - 其他：`mem_island.c` 475 行 `891C0C968B6CDEAF43A6035FBB3D64AD9FD7CC28B202D5D0458838E121E60B58`、`main.c` 6340 行 `A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477`、`npt_core.c` `6C06215C…63E32B`/1985 行、`build.bat` 317 行 `26AB2B70…29B7FA25`、`tests/island_entry_check.ps1` 145 行 `0F93197B…FFFB26412`
  - `docs/HANDOFF.md` 8141 行 `B87B90A67968FCDD9FE209EAD8867317A63F6B93E775A3EC108F0CA0146CDE7F`；`docs/PLAN.md` 588 行 `ADADD4C0BE67AFE9A0C160187526A6DD4BB3A1E8FF6BFD1C5FF1E3779F6A63AD`
  - `island_entry_check.ps1:30`：`$maxEntryEdges = 60   # ARCH-02a approved 2026-12-20 (captain): ...`（预算 60 未变）；`:31` baseline 42 未变。

## 2. 干净环境重建（`logs/run_build729.ps1`）

- 后台作业 `pwsh-8fbe040ea0624cda`；命令逻辑：移除全部 `YGHV*` 环境变量（输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（脚本内部设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。作业 **completed，exit code 0**。
- 构建日志 `logs/build_729.log`（482 行；归档副本 `logs/m4-arch02b/logs/build_729.log` 与当前同 SHA-256 `EE50462357D6A7AD5238DD840D370F0D53AC7A960D27F5BEE889EAEBEAB007B5`；另存 raw/err）关键行实读：
  - `1: # BUILD_ID=20261220_124752  started=12:47:52  step=206`
  - `22: [PASS] IRQL contract ...`；`29: [PASS] passive api ... 11 ... 139 function(s) in the island set, 778 from the PASSIVE roots`；`36: [PASS] island write ... 195 ... 139`；`46: [PASS] island alloc ... 0 of 88 ... 139`
  - `50: [PASS] VMEXIT RIP contract: every instruction case can reach NRip, every injection case injects`
  - `223: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`
  - `298: [PASS] island entry: the number of ways into the island is within budget`；`302: check stats: scripts=47 passes=171 selftests=120`
  - `306: ALL SOURCE CHECKS PASS`；`452: ALL MAP CHECKS PASS`；`455: Successfully signed`
  - `461: [PASS] docs ...`（签名后复核）；`463: artifact manifest written`
  - `464: image sha256=34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `465: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`466: BUILD_EXIT=0`
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新产物：`bin/yuanguard_hv.sys` **`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`** / **335,232 字节**，mtime 12:51:39 —— 与 t46 `BUILD_ID=20261220_124011` 镜像**逐字节一致（可复现）**；`bin/yuanguard_hv.map` `C9A130635F07AAEA871803B66C2E0053A057289200DB3BDBB15CF5C65A2051D3` / 254,865 字节；`artifact_manifest.json`（`verify_artifact` 12:53:26 重写）`generated_at=2026-12-20 12:53:26 +08:00`、`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=18`、`build_config=206+coexist+gnpt`、image 同哈希/335,232/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `C9A13063…`/254,865、deployed `84DC9D5B…`。

## 3. 归档（`logs/m4-arch02b/`）

- `logs/build_729.{log,raw.log,err.log}`（副本同哈希 `EE504623…EAB007B5`）；`bin/` 71 文件全量；`check_stats.txt`（`C89FE37E…04A095A`，`scripts=47 passes=171 selftests=120`）；`gates-t48-summary.json`（构建后摘要，manifest 已同步至 verify 后）；`gates-t48-final-state.json`（12:53:56 最终快照）；各门禁/模型日志。
- 归档 `bin/artifact_manifest.json` 与当前 manifest 同 SHA-256 `9E0EC0FF0B6ACE13F5301B1A0E39D5E4209D3A1A22F574A7D9FFFAA249F20168`。
- 日志 SHA-256：`gate-validate-plan.log` `AFFEF671…D68CD5F1`；`gate-docs-check.log` `D1F228B1…F440894A`；`gate-source-citation-check.log` `C6F0A7A722941A8B8695DED71DC9FBCBBA31B6014B503C3802E2E2949F730184`；`gate-map-checks.log` `4E061FADAC03A18515607CBCEBD7584797E9019434997272C6763009E3C5011E`；`gate-island-alloc.log` `89940F4A…F9706C`；`gate-island-write.log` `7872FCA0…F6C3AD`；`gate-irql-contract.log` `769020F5169FEA9311B773644E64B1716057177EFAF0C91D7458E38D4549A153`；`gate-passive-api.log` `F6D16EFA3DA9F0F19F26DDA632220F0E2C081A225E4E3F72347698E242C82A15`；`gate-island-entry.log` `AF785AF3D3411E9058E2FAA87DA59CAB74FCFDD7B079DE8A067848B21AFE21C0`；`gate-eol-check.log` `99772464E1384CC7CE099F64A2469C3A561F5A13B5AF20EBC857C357E6CB03E2`；`gate-exit-rip-contract.log` `4485872B9113C01D361518714FBB47A87BC7CB485F816D593624663BF0E7950A`；`gate-verify-artifact.log` `F2A1800E3CE87978E9DC0B4C8E59910CEB4BB66448ABC3B807B8AAB3BF544A53`。
- 模型日志：`gate-cr-decode-v2-model.log` `827C5BCADE1035C63279A6FF410F43B2E8211229302295CED29679C5B41321CF`；`gate-cr-decode-model.log` `8814E5EA…B4C6F4`；`gate-island-range-model.log` `CF611F33…678C1C95`；`gate-context-model.log` `51814270…25BEA275`；`gate-retire-model.log` `35E945F4B0D77E980FCB3A862E9D3DD0065BD3D40E1C7428494E5859366C247B`；`gate-registry-model.log` `55D673F54D3DD395F85B0EBBBBEB06ED8563E7A3FE23D66C842E2E1353519716`；`gate-reserve-model.log` `2AFA99119269F3FF821C4FC6CA41D9FB21221B998BEFEA8F45A80C40202C19E5`；`gates-t48-final-state.json` `D93913DBE67C6ABEBCB49F324801B4354E9A30AB1C61717F5B5EFD02A24B8D6A`；`gates-t48-summary.json` `33759BCAA2DA2EE85C5D974DD5A48907633AE8EA95FCDC41DA40632562D2A307`。

## 4. 门禁执行记录（全部退出码 0）

命令前缀 `powershell -NoProfile -ExecutionPolicy Bypass -File`，workdir `D:/yuanguard`；`docs_check` 环境 `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`、`YGHV_BUILD_IN_PROGRESS` 未设。

| # | 命令/对象 | 退出码 | 输出摘要 | 日志 |
|---|---|---|---|---|
| 1 | `plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（统计计数与镜像哈希声明均实际比对；`image-hash` 行仍 `84dc9d5b…` 命中已部署 `C:/yghv_pa.sys`） | `gate-docs-check.log` |
| 3 | `YuanGuardHV/tests/source_citation_check.ps1` | 0 | `121 citation(s) in 5 document(s); 120 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；6 项自检 PASS；`[INFO]` 同名歧义提示（HANDOFF.md:802→README.md 6 处；HANDOFF_NEXT_SESSION.md:24/:33/:62→build.bat 2 处，:62 重复一次）；**无漂移 FAIL** | `gate-source-citation-check.log` |
| 4 | `YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check` PASS（parsed 2555 symbols；guard state/island region 校验通过）；`string_encryption_check` PASS（220-line table matches generator；6 direct imports；13 export names absent both encodings；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 139 function(s) in the island set)` | `gate-island-alloc.log` |
| 6 | `YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (139 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1030`；`island set: 142 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；`indirect calls on island paths: none (checked, not assumed)`；PASS | `gate-irql-contract.log` |
| 8 | `YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`passive api: 11 ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (139 function(s) in the island set, 778 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `YuanGuardHV/tests/island_entry_check.ps1` | 0 | `[island] 139 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)`；PASS —— **57 doors / budget 60**，为 ARCH-02a 已批准预算（`:30` 注释未变）；相对 ARCH-02a 的 55 增加 2 个真实入口（解码原语），**本次无新增预算/无新批准、无宏隐藏**；检查器哈希 `0F93197B…FFFB26412` 未变 | `gate-island-entry.log` |
| 10 | `YuanGuardHV/tests/eol_check.ps1` | 0 | `215 text file(s) scanned; 0 mixed; 1 allow-listed with a reason`；PASS + self-test PASS | `gate-eol-check.log` |
| 11 | `YuanGuardHV/tests/exit_rip_contract.ps1` | 0 | `38 case(s) in 13 fallthrough group(s)`；`enumerated 38 VMEXIT case(s); 4 classified inject, 31 classified advance`；`[PASS] VMEXIT RIP contract: every instruction case can reach NRip, every injection case injects`；`[PASS] self-test: planted defect in VMEXIT_VMMCALL was caught` | `gate-exit-rip-contract.log` |
| 12 | `YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**） | 0 | `artifact manifest written`；`image sha256=34038BB4… size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`；`deployed` 记 `84DC9D5B…`（未部署预期；`-DeployCheck` 按设计会因 bin≠deployed 失败，未运行） | `gate-verify-artifact.log` |

补充：`build.bat` 已自动执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`，行 306；行 50 exit_rip PASS；行 298 island entry PASS；行 302 stats 47/171/120；行 223/305/461 docs PASS）、`run_map_checks.ps1`（`ALL MAP CHECKS PASS`）与签名后的 `verify_artifact.ps1`。`irql_contract` 打印的 island 计数（142）与 island_alloc/write/passive 打印的 139 略有差异，系各工具自身可达集口径不同，均 PASS（如实记录，不互相替代）。

## 5. 离线模型回归（全部 EXIT=0）

| 模型 | 退出码 | 输出/关键结果 | 日志 |
|---|---|---|---|
| `m4/cr_decode_model_v2.py`（ARCH-02b 新模型） | 0 | 15 行，末行 **`ARCH02B_CR_DECODE_V2 pass=208 fail=0`**；T1–T14：全 16 GPR×CR3/CR4、REX/encoding 边界、RSP 源 vs 占位、RAX 源、cr_index_from_exit_code、DecodeAssist count/priority、truncation/NULL/length、canonical hardware fallback 0..15、invalid hardware/old bits、bytes 优先于 hardware、failure no-write + order、range_ok 边界、page-tail self-fetch、statuses/failure 不读 GPR | `gate-cr-decode-v2-model.log` |
| `m2/cr_decode_model.py` | 0 | 11 行，`CR_DECODE_CORPUS pass=10 fail=0` | `gate-cr-decode-model.log` |
| `m2/island_range_model.py` | 0 | 12 行，`ISLAND_RANGE_CORPUS pass=11 fail=0` | `gate-island-range-model.log` |
| `m4/context_cache_model.py` | 0 | 64 行，`RESULT: ALL CHECKS PASSED`；`CTX_READ_CORPUS 19/19`、`GUEST_WALK_CORPUS 7/7`、`OLD_COUNTEREXAMPLES caught=3/3`、event matrix PASS、`[fuzz] rounds=5000 allowed=618 refused=4382 violations=0 mm_calls=0` | `gate-context-model.log` |
| `m4/retire_model.py` | 0 | 335 行，`RESULT: ALL CHECKS PASSED`；旧 3 残留 violations 10/10/1；新 4 穷举全 0（17091/10308/4380/1170 终端）；`[stress] rounds=1500 ops=2980 errors=0` | `gate-retire-model.log` |
| `m4/registry_model.py` | 0 | 120 行，`RESULT: ALL CHECKS PASSED`；旧 4 反例 36/60/8260/2400；新 7 组穷举全 0；`[stress] rounds=1500 ops=2987 errors=0` | `gate-registry-model.log` |
| `m4/reserve_model.py` | 0 | 173 行，`RESULT: ALL CHECKS PASSED`；旧 2 反例各 1；新 8 组穷举全 0；ABA/wrap/F1 gen_cas PASS；`[stress] rounds=2500 ops=4747 errors=0` | `gate-reserve-model.log` |

## 6. 最终只读复核（12:53:56，`gates-t48-final-state.json`）

- `bin/yuanguard_hv.sys`：`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 字节，mtime 12:51:39；`bin == manifest.image == True`；`manifest.generated_at=2026-12-20 12:53:26 +08:00`。
- `C:/yghv_pa.sys` 未触碰：`84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB` / 334,208 字节，mtime 11:39:07；`bin != deployed`（**未部署预期**）。
- `docs/HANDOFF.md` image-hash 行仍 `image-hash    : 84dc9d5ba1e1cfeb1242514e0d3233eba2e2dd8fe5584954551f87467558dcdb`（指向已部署件，`docs_check` 通过一致；本任务未改任何文档）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；`bin` 无 `*.tmp`，共 71 个文件。
- `HEAD`=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`git reflog` 顶部仍同一提交（无新提交）；`git status --short`：18 个既有已修改跟踪文件 + 既有未跟踪条目（含新增 `YuanGuardHV/hv/common/yghv_cr_decode.h` 由实现方创建；本任务未修改源码/检查器/文档/`.gitignore`）。
- 源码/文档哈希与开工一致（`yghv_hv.cpp` `9AB1A151…6198346E`/9461 行、`yghv_cr_decode.h` `121C6DFE…0357575E1`/129 行、`svm_defs.h` `A1A18194…84841324DA`/293 行、`mem_island.c` `891C0C96…121E60B58`、`mem_island.h` `CBB349FF…D319C57C`、`main.c` `A607EA3B…AC3477`、`npt_core.c` `6C06215C…63E32B`、`protect.c` `C45994F4…3FB2C35C`、`build.bat` `26AB2B70…E29B7FA25`、`island_entry_check.ps1` `0F93197B…FFFB26412`、`HANDOFF.md` `B87B90A6…46CDE7F`、`PLAN.md` `ADADD4C0…9F6A63AD`）。
- 同名备份干扰：`work/` 下 `.c/.h/.cpp/.asm` 文件为空；唯一非 `.bak` 的 `.md` 为 `work/f3/F3-report.md`（此前分析报告，非源码同名备份/非 `.c/.h` 备选，不被 `source_citation_check` 引用为目标）；源码备份均为 `.bak`。`source_citation_check` 121 条 PASS、无漂移 FAIL。

## 7. 结论与边界

- 全部验收项通过：干净默认重建（`BUILD_ID=20261220_124752`，`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `34038BB4…`/335,232 字节，与 t46 逐字节一致可复现）；全部 12 项门禁退出码 0（含 `exit_rip_contract` PASS、`island_entry` 57/60 PASS、`source_citation_check` PASS）；7 个离线模型全部 EXIT=0（`cr_decode_model_v2 pass=208 fail=0`）；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 仍 `84DC9D5B…`）、未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改源码、检查器、文档、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物/map 门禁与 Python 离线模型结果；不是实机证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；ARCH-02b 解码增强在真实 GIF=0/VMEXIT 路径上的行为仍需后续实机确认，不应据此升级 `device-current`。
