# M4 ARCH-01a 默认构建、门禁与离线模型回归报告（t11 / gate-runner）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅构建、归档、静态/文档/产物/map 门禁与离线模型回归；**未执行** `sc start` / `sc stop` / 加载 / 卸载 / 部署 / 故障注入）
- 任务：t11（attempt 1，attempt_id `82e979bd-6a71-4960-b427-3f15889e8ed5`）
- 前置：t10 复审通过（PASS）、t13 docs 引用同步完成；构建/门禁对象为当前工作树（HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`，含 12 个既有已修改跟踪文件，未新增提交）
- 结论：**干净环境默认重建成功且与 t14 最终构建可复现一致（镜像 `43E7226F…`/321,920 字节）；全部要求的门禁退出码 0；离线模型 `MODEL_EXIT=0` / `RESULT: ALL CHECKS PASSED`**。无阻断性失败。

## 1. 前置核对（开工只读）

- 环境变量：开工 `YGHV*` 为空；无并发构建/门禁进程。
- 开工时 `bin/yuanguard_hv.sys` 为 t14 最终构建：SHA-256 `43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`，321,920 字节，mtime 05:24:07；`bin/artifact_manifest.json` 记录 image 同哈希、map `28462DFBBD51CA823F4E5D954C465E25B49EFF3A32E5AF57D1DE9FFD161B80F4`/249,267 字节、deployed `D49DA108…`。
- `C:/yghv_pa.sys`：SHA-256 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`，320,384 字节（未部署基线）。
- `sc.exe query yghvpa`（只读）：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0。
- 源码/文档哈希（构建与门禁前后不变）：
  - `YuanGuardHV/hv/arch/npt_core.c` 1263 行，`115F880D40260DBDED46DB588F79E6363B9CE69E0C3690B10514E6400D03E670`，mtime 05:19:41
  - `YuanGuardHV/hv/common/npt.h` 148 行，`E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`，mtime 04:47:41
  - `YuanGuardHV/hv/arch/yghv_hv.cpp` 9437 行，`2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`
  - `YuanGuardHV/hv/main.c` 6288 行，`9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4`
  - `YuanGuardHV/build.bat` 299 行，`8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`
  - `docs/HANDOFF.md` 8133 行，`0CB24F99BE0C428F6EE4E08D7E856F1A306FB9BC21DCF4D138D18732AA23925E`；`docs/PLAN.md` 588 行，`A510FFB7E79553A6779BE78BC608F149ACF32816EC469CBEC5901A9116AA3C2E`
- 同名备份干扰核查：`work/m4-arch01a/` 下无任何 `.c/.h/.cpp/.md/.asm/.ps1/.bat/.py` 文件（仅 `.bak` 备份与 `.log/.txt/.json` 记录）；`.bak` 文件：`backup/npt_core.c.bak`、`backup/npt.h.bak`、`f1_backup/npt_core.c.t14pre.bak`、`f1_backup/reserve_model.py.t14pre.bak`、`f1_backup/reserve_model_output.txt.t14pre.bak`。`source_citation_check` 的源索引只收录 `.c/.h/...` 扩展名，`.bak` 与日志不参与，故不会把备份当源码。

## 2. 干净环境默认重建（`logs/run_build729.ps1`）

- 后台作业：`pwsh-b8c7dbbd908f4c3d`；命令逻辑：移除全部 `YGHV*` 环境变量（作业输出 `YGHV_VARS_BEFORE=0`）→ `& 'D:\yuanguard\logs\run_build729.ps1'`（脚本内部设 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。
- 作业结束：**completed，exit code 0**；控制台尾输出 `BUILD_EXIT=0` 及 git CRLF warning。
- 当前 `logs/build_729.log`（归档副本 `logs/m4-arch01a/logs/build_729.log`，与当前文件 SHA-256 相同；另存 raw/err；共 467 行）关键行（实读确认）：
  - `1: # BUILD_ID=20261220_053119  started=05:31:19  step=206`
  - `299: check stats: scripts=47 passes=171 selftests=120  (written to D:\yuanguard\YuanGuardHV\bin\check_stats.txt)`
  - `303: ALL SOURCE CHECKS PASS`；`441: ALL MAP CHECKS PASS`
  - `444: Successfully signed: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`
  - `450: [PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（签名后 docs 复核）
  - `452: artifact manifest written: D:\yuanguard\YuanGuardHV\bin\artifact_manifest.json`
  - `453: image sha256=43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE size=321920 sig=UnknownError signer=CN=YuanGuardHV Test`
  - `454: [YuanGuardHV] Build SUCCESS: D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`；`455: BUILD_EXIT=0`
  - 检索 `(?m)^.*\[FAIL\].*$`：**0 行**。
- 新镜像/产物：
  - `bin/yuanguard_hv.sys` SHA-256 **`43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`**，**321,920 字节**，mtime 05:34:49；与 t14 最终构建（`BUILD_ID=20261220_051954`）逐字节一致，可复现。
  - `bin/yuanguard_hv.map` SHA-256 `28462DFBBD51CA823F4E5D954C465E25B49EFF3A32E5AF57D1DE9FFD161B80F4`，249,267 字节。
  - `bin/artifact_manifest.json`（构建生成 05:34:53；`verify_artifact.ps1` 于 05:36:31 重写同一镜像字段）：`source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=12`、`build_config=206+coexist+gnpt`、image `43E7226F…`/321,920/sig `UnknownError`/signer `CN=YuanGuardHV Test`、map `28462DFB…`/249,267、deployed `D49DA108…`。
- 归档（`logs/m4-arch01a/`）：`logs/build_729.{log,raw.log,err.log}`；`bin/` 全量 71 文件（1,520,121 字节，含 sys/map/obj/manifest/check_stats 等）；`gates-t11-summary.json`；`check_stats.txt`；各 `gate-*.log`。归档 `bin/artifact_manifest.json` 已与最终当前 manifest 同步（SHA-256 均 `B88CD05D7144AC4CFA6C119B206F17AC280D5357FEF9CAF160105DD223DE5A48`）。

## 3. 门禁执行记录（重建完成后执行）

| # | 命令（workdir `D:/yuanguard`） | 退出码 | 输出摘要 | 日志（`logs/m4-arch01a/`） |
|---|---|---|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `gate-validate-plan.log` |
| 2 | `YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`（`YGHV_BUILD_IN_PROGRESS` 未设）`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | 仅 1 行 `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；**无 SKIP**（统计计数已比对；镜像哈希声明 `image-hash` 为 `d49da108…`，命中仍为基线的部署件 `C:/yghv_pa.sys`，故通过；候选 `bin` 为新哈希 `43E7226F…`，符合未部署预期） | `gate-docs-check.log` |
| 3 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `122 citation(s) in 5 document(s); 121 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 1 实引用静默 + 越界/空行/`[HIST]`/围栏/空树 6 项全 PASS；2 条 `[INFO]` 同名歧义提示：`HANDOFF.md:802` cites `README.md`（存在 6 处）、`HANDOFF_NEXT_SESSION.md:59` cites `build.bat`（存在 2 处），非阻断 | `gate-source-citation.log` |
| 4 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_map_checks.ps1` | 0 | `page_layout_check.ps1` PASS（parsed 2494 symbols；guard state/各 island region 校验通过）；`string_encryption_check.ps1` PASS（220-line table matches generator；6 direct imports；13 export names absent both encodings；2 self-tests caught）；`ALL MAP CHECKS PASS` | `gate-map-checks.log` |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/island_alloc_check.ps1` | 0 | 8 项自检 PASS；`[PASS] island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 130 function(s) in the island set)` | `gate-island-alloc.log` |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/island_write_check.ps1` | 0 | 5 项自检 PASS；`[PASS] island write: 195 write-API call site(s) inspected, none reachable from a VMEXIT root (130 function(s) in the island set; reads are allowed, they are MmCopyMemory)` | `gate-island-write.log` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/irql_contract_check.ps1` | 0 | `functions parsed: 1006`；`island set: 130 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；indirect calls on island paths: none (checked, not assumed)；`[PASS] IRQL contract: reachability-derived island set; no gate, no unpaired hide, no lying *_bare; no positional pointer tables` | `gate-irql-contract.log` |
| 8 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/passive_api_check.ps1` | 0 | 5 项自检 PASS；`[PASS] passive api: 11 call site(s) of PsGetContextThread/PsSetContextThread/PsSuspendProcess/PsResumeProcess -- none reachable from a VMEXIT root, all reachable from a PASSIVE root (130 function(s) in the island set, 760 from the PASSIVE roots)` | `gate-passive-api.log` |
| 9 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/verify_artifact.ps1`（**不带 `-DeployCheck`**，尚未部署） | 0 | `artifact manifest written`；`image sha256=43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE size=321920 sig=UnknownError signer=CN=YuanGuardHV Test`；脚本按设计仅校验 bin 映像存在/哈希/签名状态并写 `artifact_manifest.json`，不比较部署件；`sig=UnknownError` 为测试证书链既有状态（脚本只记录），不等于可加载性验证 | `gate-verify-artifact.log` |

补充：构建内部已执行 `run_source_checks.ps1`（`ALL SOURCE CHECKS PASS`，scripts=47 passes=171 selftests=120；统计写入并复制为 `logs/m4-arch01a/check_stats.txt`）与 `run_map_checks.ps1`（`ALL MAP CHECKS PASS`）；`verify_artifact.ps1` 亦由 `build.bat` 在签名后自动调用，上表 #9 为单独复跑。

## 4. 离线模型回归（`plans/architecture-improvement/m4/reserve_model.py`）

- 命令：`python plans/architecture-improvement/m4/reserve_model.py`（Python 3.12.10，`D:\DevTools\Python312\python.exe`），完整输出 173 行保存于 `logs/m4-arch01a/gate-reserve-model.log`。
- **`MODEL_EXIT=0`**；末行 **`RESULT: ALL CHECKS PASSED`**。
- 关键结果：
  - 旧协议（M2 v3 模型未改检查器）反例回归：`[old] topup vs take: terminal outcomes=5 states=94 violations=1`；`[old] give vs topup: terminal outcomes=5 states=51 violations=1`（旧缺陷仍被捕获）；其余 `take vs take` 25 状态/`topup vs topup` 39 状态/`give vs take` 22 状态均 violations=0。
  - 新协议穷举（小 CAP）：8 组全部 `violations=0`：`take_vs_take(CAP=1)` 42 terminals/127 nodes；`take_vs_take(CAP=2)` 82/311；`take_x3_empty(CAP=2)` 41454/117787；`pop_vs_topup(CAP=2)` 80/301；`give_vs_topup(CAP=2)` 210/903；`give_vs_take(CAP=2)` 231/896；`double_give_same_handle(CAP=2)` 248/829；`retire_vs_reclaim(CAP=2)` 21/95；均 `incomplete_depth=0 capped=False`。
  - 顺序 API 契约：`empty->None, unique pages, double/stale/bad handle rejected: PASS`；`topup only EMPTY; skips FREE/TAKEN/RETIRED: PASS`；`retired pending set full(CAP=3) then reclaim all: PASS`；`release frees FREE+RETIRED, leaves TAKEN for cleanup, idempotent: PASS`。
  - 定向 ABA/回绕：`[ABA] old-head idx=1 tag=1 vs current idx=1 tag=3; CAS rejected=1, stale handle rejected, final gen=4: PASS`；`[wrap] tag_max reached: take refused, give_back RETIRED, topup abort+freed, no head tag wrapped to 0: PASS`。
  - F1/F2 定向回归：修复前 `legacy_state_only` 同调度 G2(stale)=RETIRED、T 持 gen4 句柄、reclaim 后 `P0_freed=True`、violations 3 → UAF reproduced；修复后 `gen_cas` 同调度 `G2(stale)=REJECTED`，slot0 保持 `TAKEN(P0,gen=4)` 归 T，pending=0/retired=0，随后 `T.give_back=OK`，violations=0：PASS。
  - 随机交错压力：`[stress] rounds=2500 ops=4747 errors=0`；counters：`give_claims=967, give_claim_mismatch=107, give_ok=719, give_rejected=625, retired=248, reclaimed=248, aba_rejections=5, anomalies=0`；overlap_rounds：`take_topup=165, give_topup=92, give_take=693, double_give=321, retire=248, reclaim=233`。

## 5. 最终只读复核（门禁后）

- `bin/yuanguard_hv.sys` = `43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE` / 321,920 字节；`bin/artifact_manifest.json` 的 `image.sha256=43E7226F…`、`image.size=321920`、`generated_at=2026-12-20 05:36:31 +08:00`，`bin == manifest.image` 为 **True**；`map.sha256=28462DFB…`/249,267。
- `C:/yghv_pa.sys` 未触碰：`D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84` / 320,384 字节；与候选 `bin` 不同属**未部署预期**，因此 `verify_artifact.ps1 -DeployCheck` 不应运行（会按设计报 bin≠deployed）。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`，WIN32_EXIT_CODE 0；`bin` 下无 `*.tmp`（71 个文件）。
- `git rev-parse HEAD`：`6c022807e06370382afa469e0258fab1cf0e67f6`（与开工一致）；`git log -1`：`6c022807e06370382afa469e0258fab1cf0e67f6 2026-12-13 14:32:11 +0800 docs(readme): milestones split into history and capability, both counted from code`；`git reflog` 顶部仍为该提交，无新提交；`git status --short` 与开工列表一致（12 个既有已修改跟踪文件 + 既有未跟踪目录/文件，未因本任务产生源码/文档/忽略规则改动）。
- 源码/文档哈希构建前后一致（见 §1）；`work/m4-arch01a` 无同名 `.c/.h/.md/...` 备份干扰，`source_citation_check` 的 122 条引用均解析真实源码行（121 非空 + 1 `[HIST]`，无漂移 FAIL）。

## 6. 结论与边界

- 全部验收项通过：干净环境默认重建（`BUILD_ID=20261220_053119`，`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`，镜像 `43E7226F…`/321,920 字节，可复现）；全部门禁退出码 0；离线模型 `MODEL_EXIT=0`；归档完整；报告已写。
- 未做/禁止事项：未部署（`C:/yghv_pa.sys` 保持 `D49DA108…`），未执行 `sc start`/`sc stop`/加载/卸载/故障注入；未修改任何源码、检查器、docs、`.gitignore`；未 commit/push。
- **证据边界**：本报告仅为构建、静态/文档/产物哈希/map 门禁与 Python 离线模型结果；不是实机运行证据。`sig=UnknownError` 为测试证书链既有状态，不代表可加载性；上机加载/卸载/故障注入须由 captain 按团队规则在记录后另行确认执行，本报告不将 DEF-05/ARCH-03/ARCH-01a 升级为 `device-current`。
