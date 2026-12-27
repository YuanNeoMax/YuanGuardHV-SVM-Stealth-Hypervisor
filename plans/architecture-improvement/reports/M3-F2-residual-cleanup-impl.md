# M3 F2 实现记录：失败加载 Exit 残留清理（Variant A rollback-only；t58 / fi-impl；t61 修订验收读数与模型）

- 日期：2026-12-20（本地）；任务 t58（attempt 2，attempt_id 461b7a64-6abe-4201-b3c7-1b15f1e83e1d）。
- 依据：`plans/architecture-improvement/reports/M3-F2-residual-cleanup-design.md`（391 行）；基线 `yghv_hv.cpp` 9514 行 `B7256A35…`、`main.c` 6340 行 `A607EA3B…`、bin==deployed==`78A080BF…`/335,744（ARCH-02c）。
- 未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`/docs/tests/检查器/构建脚本。

## 1. 改动

### 1.1 `YuanGuardHV/hv/arch/yghv_hv.cpp`（9514 → 9593 行，+79；SHA-256 `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA`）

- **文件静态指针**（`:1498-1502`，`g_yghv_hvForceDevirtTouched` 之后、`yghv_hv_register_vpd` 之前）：`static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;`；注释写明仅失败 Exit 赋值、成功路径恒 NULL、谁释放谁先清空。
- **导出 helper**（`:8804-8868`，`yghv_hv_live_core_threads` 结束之后、`SvVirtualizeAllProcessors` 的 `_IRQL_requires_max_` 注释块之前）：`extern "C" ULONG yghv_hv_release_failed_load_residuals(_Out_opt_ UINT64 *VmcbSlotsCleared)`（设计 §3.2 原文）：
  - 入口先把 `*VmcbSlotsCleared = 0`（非空时）。
  - **自带 live==0 自检**（不依赖调用方）：直接遍历 `g_yghv_hvCoreThreads[0..SVM206_MAX_THREADS)`，任一非 NULL 即 `live!=0` → `yghv_trace_u64("pfail residual: refused, live core threads", live)` 并 `return 0`；不释放任何 VPD/shared/MSRPM，静态指针保留 defer。
  - live==0：`before = yghv_hv_vpd_count()`；`freed = yghv_hv_free_residual_vpd(&slots)`（内部遍历 `g_yghv_hvLiveVpd[64]` 原子取走并 `SvFreePageAlingedPhysicalMemory`，同时清零 `g_yghv_hvCoreVmcbPa[64]` 非零槽并计数）。
  - 然后 `s = g_yghv_hvFailedSharedVp; g_yghv_hvFailedSharedVp = nullptr;`（**先夺所有权并清空静态再释放**）；`s != nullptr` 时：若 `s->MsrPermissionsMap != nullptr` 先 `SvFreeContiguousMemory(s->MsrPermissionsMap)` 并置 `s->MsrPermissionsMap = nullptr`（`msrpmFreed=1`），再 `SvFreePageAlingedPhysicalMemory(s)`（`sharedFreed=1`）。顺序：VPD → MSRPM → shared。
  - 打印 trace：`pfail residual: vpd before`、`vpd freed`、`vmcb slots cleared`、`msrpm freed`、`shared freed`、`live core threads`；返回 `freed`，并把 `slots` 写入非空出参。重复调用：VPD 表空 + 静态 NULL → 0 释放、返回 0/0。未使用 `yghv_hv_vmrun_stopped_count`/`invmrun` 作为闸门。
- **SvVirtualizeAllProcessors 失败 Exit**（`:9105-9107`）：仅在 `if (!NT_SUCCESS(status))` 块入口赋值 `g_yghv_hvFailedSharedVp = sharedVpData;`（成功路径不赋值）。`created==0`（`numOfProcessorsCompleted==0`）既有 else 分支释放 shared/MSRPM 后（`:9214`）加 `g_yghv_hvFailedSharedVp = nullptr;`，避免 rollback 二次释放（FI-1）。真分支（`:9101-9104` 原文）保持 `SvDevirtualizeAllProcessors(); yghv_hv_reap_core_threads();`，不在 Exit 直接 free；假分支（FI-4）保持 defer 打印与不释放，静态指针留给 rollback。
- **SvDevirtualizeAllProcessors** 既有 free 分支（`:8102-8115`）：在 `SvFreeContiguousMemory(sharedVpData->MsrPermissionsMap); SvFreePageAlingedPhysicalMemory(sharedVpData);` 之后增加 `if (g_yghv_hvFailedSharedVp == sharedVpData) g_yghv_hvFailedSharedVp = nullptr;`（仅该次失败加载的块命中；正常路径恒 NULL 无影响；`invmrun != 0` 的 kept 分支不清，留给之后 live==0 的 rollback 释放）。
- 未改：正常加载/正常卸载路径、alloc 布局/ABI、遥测槽、ARCH-02b、`yghv_hv_x64.asm`、其它模块。

### 1.2 `YuanGuardHV/hv/main.c`（6340 → 6352 行，+12；SHA-256 `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574`）

- `yghv_entry_rollback` 在 `g_entry_ledger.svm_core_inited` 块（`svm_core_cleanup()`）结束后、`hide_inited` 块之前（`:5508-5519`）新增：局部 `extern ULONG yghv_hv_release_failed_load_residuals(UINT64 *VmcbSlotsCleared);`，`UINT64 residualSlots = 0;`，`ULONG residualVpd = yghv_hv_release_failed_load_residuals(&residualSlots);`，并 `yghv_trace_u64("entry rollback: residual vpd freed", (UINT64)residualVpd);` 与 `yghv_trace_u64("entry rollback: residual slots cleared", residualSlots);`。
- 位置理由：此处已通过 `liveNow==0` 闸门（`liveNow!=0` 分支提前 return，不调用 helper），且 `svm_core_cleanup()` 已恢复 `MSR_HSAVE_PA`；仍在 `yghv_trace_close()` 之前；正常成功加载不进入 rollback。

## 2. 备份与回退

- `work/m3f2/backup/yghv_hv.cpp.t58pre.bak`：`B7256A358D12A44EB075FF54898C93AE2D0E0C7BD44893AEAC99F84577F63206`（9514 行）。
- `work/m3f2/backup/main.c.t58pre.bak`：`A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477`（6340 行）。
- `work/m3f2/backup/yghv_pa.78A080BF.backup.sys`：`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`（335,744 字节，ARCH-02c 已部署件副本）。
- 回退：恢复 `yghv_hv.cpp.t58pre.bak` 与 `main.c.t58pre.bak` 即回到 ARCH-02c 基线 `78A080BF…`/335,744。未覆盖历史备份。

## 3. 离线模型（T1–T11）

- `work/m3f2/f2_residual_model.py`（SHA-256 `8CF27669407E0354F5F98D5A32648CF5695042DB1FE3162D802F065965C3953E`）：
  - 基础运行（t62 修订版）：**`F2_RESIDUAL_MODEL pass=47 fail=0`**（`work/m3f2/f2_residual_model_output.txt`，SHA-256 `C7B30F0821F809617FA7CE8B2465AF6A37941F6A936AE08C13CA9D0DED14E01E`）。
  - `--source hv/arch/yghv_hv.cpp hv/main.c` 源码审计钩子（t62 修订版，fail-closed 锚点 + 去注释/`#if 0`）：**`F2_RESIDUAL_MODEL pass=70 fail=0`**（`work/m3f2/f2_residual_model_source_output.txt`，SHA-256 `79D105E596922DE6F8620F4564596EC8BE92CBFEAB2F77B55F9D0B81B2977448`）。
  - 模型文件 SHA-256：`2752ED59395F72A9961EBDB4A1B9B70B5476198CADCD32C6A3B63D68531875F9`（t62 修订版）；备份 `work/m3f2/backup/f2_residual_model.py.t62pre.bak`（t61 版 `F54CCAC1…`）、`f2_residual_model.py.t58pre.bak`（`8CF27669…`）。
  - 覆盖（**t62 修订版**；见 `M3-F2-residual-cleanup-rereview-response.md`）：T1 真实迁移“正常加载（12 VPD/12 slots，static NULL）→ 正常卸载（DriverUnload 既有路径，不调 helper，static 始终 NULL）→ 假设调用 helper 0/0 no-op”，另含 normal unload SSVM 分支 shared 只释放一次、FI-1 created==0 Exit else 释放清静态；T2 live!=0 拒绝 defer（返回 0、**slots 出参=0**（不是 None）、VPD/slots/MSRPM/shared 全保留、静态保留、trace refusal）；T3 FI-2/3 拓扑 **created=12 线程、仅 11 核登记 VPD/slots=0xb**（注入核 core 1 无 VPD/无 VMCB 槽）、live==0 全释放 freed=slots=11（0xb）+ MSRPM + shared，trace `vpd before=0xb`/`vpd freed=0xb`/`vmcb slots cleared=0xb`；T4 顺序 11×VPD→MSRPM→shared；T5 幂等二次 0/0 无 free、trace 全 0；T6 FI-1 created==0 Exit else 释放后静态清空、helper 0/0 无 double free 且打印全 0 residual trace（内存 no-op）、pre-entry 同；T7 FI-2/3 真分支静态保留、live=0 后 helper 释放 0xb；devirt SSVM+invmrun==0 且预先释放 k 个 VPD（k=0/2/5/11）→ SSVM 只注销/释放 VPD 不清 `g_yghv_hvCoreVmcbPa[]`，故 helper **before=freed=0xb-k、slots cleared 仍=0xb**、devirt 后 11 槽仍非零、静态清空、无 shared double free、trace `msrpm freed=0/shared freed=0`；invmrun!=0（预释放 3 个）→ devirt 保留 shared+静态且 11 槽仍非零，helper 释放余 8 VPD（before=freed=8）、**slots cleared=0xb（11）** + MSRPM + shared；T8 FI-4 假分支 defer（线程仍 owned 时 helper 0/0 拒绝、不释放）→ rollback reap 12/0 live=0（stopped 最终=11<waitFor=12）→ helper 释放 0xb VPD+slots+MSRPM+shared；T9 闸门只看 live handles：stopped=2<6 但 rollback reap 后 live=0 必须释放；stopped=6>=6 但 handle 仍 live 必须拒绝 0/0；T10 无 MSRPM 只释放 shared、零 VPD 仍计数清除非零 VMCB slots；T11/T12 `--source` 审计 yghv_hv.cpp + main.c（**t62/F-08 修订：先剥 `//`、`/* */` 注释与预处理行/`#if 0` 块；所有切片锚点缺失即 fail，不再静默跳过**；仍为文本烟雾审计而非编译执行证据）：helper 起止锚点（定义至其后 `_IRQL_requires_max_(APC_LEVEL)`）存在；helper 的 `if (live != 0) { trace(refused); return 0; }` 花括号块范围完整结束于 `before=vpd_count()`/`free_residual_vpd` 之前；领所有权后先 `g_yghv_hvFailedSharedVp=nullptr` 再 MSRPM free、MSRPM 置 null 再 shared free、`if (s != nullptr)` 守护；静态指针定义恰一次；`g_yghv_hvFailedSharedVp=sharedVpData` 全文仅 1 处且位于 `SvVirtualizeAllProcessors` 的 `Exit:` 后 `if(!NT_SUCCESS(status))` 花括号块内；created==0 else free 后清静态；devirt 锚点起止存在，函数区域内 `invmrun` kept 花括号块结束 < `else` < `SvFreePageAlingedPhysicalMemory(sharedVpData)` < `if (g_yghv_hvFailedSharedVp == sharedVpData)` 且 clear 语句位于该 guard 到其分号之间（单语句 if，无花括号），kept 块只 log 不清；main.c `yghv_entry_rollback` 函数花括号范围存在，extern 原型/`residualSlots=0`/唯一调用在 rollback 内，调用在 `liveNow!=0` 花括号块（含 early `return;`）之后、`svm_core_cleanup()` 后、`hide_inited` 前、`yghv_trace_close()` 前、两 trace 在调用后；helper 名只在 rollback（extern+call=2）；`yghv_entry_rollback` 仅 1 次调用且匹配 `entry_failed:` label；DriverUnload 起止锚点存在且函数体内（去注释）无 helper/rollback 调用。
- 既有模型回归全 EXIT0（`work/m3f2/m-*.txt`）：`cr_decode_model_v2` 208/0、旧 `cr_decode_model.py` 10/0、`island_range_model.py` 11/0、`telemetry_model.py --source` 30/0、`context_cache_model.py`/`retire_model.py`/`registry_model.py`/`reserve_model.py` 全 `RESULT: ALL CHECKS PASSED`。
- MSVC `cl.exe /kernel /O2 /std:c++17` 单独编译修改后的 `yghv_hv.cpp` exit0（`MSVC_HV_EXIT=0`）；`main.c` 由完整构建编译/链接确认。

## 4. 静态门禁与干净构建

- 静态门禁全 exit0（`work/m3f2/final-*.ps1.log`）：`island_alloc_check` PASS（0/88，140 funcs）；`island_write_check` PASS（195，140 funcs）；`irql_contract_check` PASS；`passive_api_check` PASS（140 island/778 PASSIVE）；`island_entry_check` PASS（140 funcs，**57 doors**，baseline42，budget60 — 与基线相同，无新 door，17 个 `Sv*` 根未包含带 `_IRQL_` 属性的 SvVirtualizeAllProcessors/SvDevirtualizeAllProcessors）；`eol_check` PASS；`exit_rip_contract` PASS；`source_citation_check` PASS（133 citations / 132 resolved / 1 [HIST] / 32 fenced）。`docs_check` 由构建内两次 pass 带 counts 通过。
- 默认干净构建（清空 `YGHV*`，后台作业 `pwsh-38fe2ef25d2b40dd`，`logs/run_build729.ps1`）：**`BUILD_ID=20261220_155617`**（开始 15:56:17），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- 新镜像 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`**，**338,304 字节**（较 ARCH-02c 基线 78A080BF…/335,744 +2,560 字节；测试签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`）；map `DEF1C30159A620109965889B913A9A6C60D1DDA9AB8F15297C9DDFF17A2ADD0D`（256,789 字节）；manifest 副本 `work/m3f2/artifact_manifest_final.json`；build log 副本 `work/m3f2/build_729_final.log`（SHA-256 `20E545A514ABEED2528901E7FD5D68574F45F70FDEEBF5EA444A58FA2C6774D1`）。
- **部署镜像未触碰**：`C:/yghv_pa.sys` 仍 `78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`/335,744（ARCH-02c）；`yghvpa STOPPED`。新镜像仅构建候选，未部署/未上机；未 `sc start/stop`、未 commit/push。
- docs 漂移：`yghv_hv.cpp` +79（9514→9593）且 `main.c` +12（6340→6352）。首次 citation FAIL 2 处（HANDOFF:7568 yghv_hv.cpp 8954→9029、HANDOFF:8073 2513→2518）；完整映射 `work/m3f2/drift.txt` 已交 records t59（`M3-F2-citation-sync.md`）：PLAN.md 5 处（yghv_hv.cpp 6784→6789、5149→5154、5418→5423；main.c 5928→5940、5978→5990），HANDOFF.md 18 行（含 yghv_hv.cpp 2765/2782/2785/2793/2821/2833/3146/7337/7567/7568/7569/7600/7601/7662/7663/8073、main.c 2846/6716），NEXT 顺手把 t57 的 yghv_hv.cpp:1959→1964；fenced/[HIST] 历史引用保留。同步后 `source_citation_check` PASS（133/132/1 HIST），构建内 citation PASS。未由 t58 改 docs。

## 5. 限制

- **未实机验证**：新镜像 `058F0A7F…`/338,304 仅构建候选；所有 FI-2/FI-3/FI-4 路径行为由离线模型 + 源码审计推断，未经实机加载/失败注入验证；是否部署/上机需用户另行明确确认。
- **Variant A rollback-only**：只在 `yghv_entry_rollback`（DriverEntry 失败路径）释放；真实 `liveNow != 0`（无上机宏）仍提前 return defer，不释放任何内存（保留原安全规则，见设计 §7）；S0 resume 失败（`SvPowerCallbackRoutine`）不经 `yghv_entry_rollback`，其 shared 残留不在本次覆盖；Variant B（真分支 reap 后立即释放）未实现。
- **相邻旧账未修**：正常卸载路径下 shared/MSRPM 仅在 `SvDevirtualizeAllProcessors` 返回 shared 的 SSVM 分支才释放（设计 §2.4 记录的正常加载/卸载既有缺口）；本次不改正常路径所有权/行为/计数。
- 若 `SvDevirtualizeAllProcessors` 在 `invmrun != 0` 时 kept 了 shared，rollback 的 helper 在 live==0 后释放它；若未来有并发第三方在 rollback 期间访问 shared/VPD，本设计仅以防重复所有权和 live 闸门防护；未新增锁（沿用既有 teardown 单线程假设）。
- `yghv_hv_release_failed_load_residuals` 假定 PASSIVE（ExFreePoolWithTag/MmFreeContiguousMemory 要求），调用点位于 `yghv_entry_rollback` 的 PASSIVE 上下文；未用 IRQL 断言，静态门禁 `irql_contract_check` PASS。
- 证据中的 VPD/0x9000、MSRPM 0x2000、shared ~4.1MB 为设计静态盘点，不是本次实测；未执行 dumpbin/内存统计。**数量澄清（t61/F-01）**：正常无注入时 12 核登记 12 VPD；FI-2/3/4 注入核 core index 1 在 `YghvHvCoreThread` 的 `YGHV_FAULT_INJECT_CORE` 分支（`yghv_hv.cpp:8510-8537`）跳过 `YghvHvVirtualizeC`，不分配/登记 VPD、不写 CoreVmcbPa 槽，只有其余 11 核登记 → FI-2/3/4 的残留 VPD/slots 是 **0xb（11）**不是 0xc（12）。
- **F-03（Low，非阻塞加固项）**：shared 所有权交接采用普通读 + 普通写 NULL（`s = g_yghv_hvFailedSharedVp; g_yghv_hvFailedSharedVp = nullptr;`），不是 `InterlockedExchangePointer`；live 自检直接非原子扫描 `g_yghv_hvCoreThreads[]`（未调用 `yghv_hv_live_core_threads()`）；devirt 真分支在两次 free 之后才清静态（极小“静态指向已释放块”窗口）。当前 helper 只在 PASSIVE、单线程 rollback 调用，核心线程已全终止、power callback 已注销，**当前无现时缺陷**；未来若增加并发调用者或 devirt/free 并发，建议改原子交接/先判等清静态再 free。本任务按复审“不改 C 源码”未改 C。
- **F-04（Low，文档澄清）**：FI-1（entry-mid-fail）会到达 helper；内存语义是 no-op（无 free、无 double-free、shared 已在 Exit else 释放并清静态），但会打印全 0 的 6 行 `pfail residual:` + 2 行 `entry rollback: residual ...` trace。旧判据“无 pfail”应澄清为“无旧 `pfail:` 非零 deferred 行、无 `refused`、无非零 residual freed”；不要把 `pfail residual:` 零行混同。**（t62/F-10）**：设计 §3.2 模板与 `main.c:5508-5519` 的 C 注释原文仍写 “Idempotent; no-op for FI-1”（t58 实装时原样保留；本轮不改 C）——该处仅指内存语义，判据以设计 §6.3/§11 与本报告为准。
- **F-05（Low，门禁覆盖说明）**：`SvVirtualizeAllProcessors`/`SvDevirtualizeAllProcessors` 因 `_IRQL_` 属性行不在 17 个 `Sv*` VMEXIT 根岛集合；新 helper 名不以 `Sv` 开头且只由 main.c rollback 调用，因此 `island_alloc/island_write/irql_contract/passive_api/island_entry` **不解析 helper 函数体**；PASS 数字不代表自动覆盖 helper。已人工核对：helper 仅调用 `yghv_trace_u64`、`yghv_hv_vpd_count`、`yghv_hv_free_residual_vpd`（→`SvFreePageAlingedPhysicalMemory`→`ExFreePoolWithTag`）、`SvFreeContiguousMemory`（→`MmFreeContiguousMemory`）、`SvFreePageAlingedPhysicalMemory`，无 `KeGetCurrentProcessorNumber`、无 APC/阻塞调用、无分配；调用点在 PASSIVE DriverEntry 失败 rollback。
- **F-06（Info）**：S0 resume 失败（`SvPowerCallbackRoutine`）不经过 `yghv_entry_rollback`，helper 不运行；该路径 shared/VPD 残留不在 F2 修复范围。若未来支持非 main.c rollback 的其他调用方且 helper 因 live!=0 拒绝（返回 0），调用方目前会打印 freed=0/slots=0 并继续后续 teardown（当前 main.c 因先检查 liveNow==0 不可达）；届时调用方应以 refused/残留非空走 defer。
- **模型证据边界**：`work/m3f2/f2_residual_model.py` 是手写 Python 镜像 C 设计，不是编译后 C 执行证据；T11/T12 只是文本/结构顺序烟雾审计（t62 已剥注释/`#if 0` 并 fail-closed 锚点，仍不能证明编译执行行为）。不能替代另行确认后的实机 FI-2/3/4 验收。
- **t62 修订摘要（F-07..F-11，仅模型/文档）**：F-07 修正模型 `_unregister_free_one_vpd`（SSVM 不清 `CoreVmcbPa[]`）与 T7：k>0 时 before=freed=0xb-k、slots cleared=0xb（invmrun!=0 预释放 3 → freed=8/slots=11）；F-08 audit_sources 存在性断言与去注释/`#if 0`；F-09 设计 §3.3/§6.3/§11 条件表述 before=0xb-k；F-10 C 注释原文保留说明；F-11 设计 §6.1 测试编号对齐/§0§4 基线标注/删除 `normal_unload` 的 `or True`。未改 C 源码/镜像。
- **设计预期修订（F-01）**：设计 `M3-F2-residual-cleanup-design.md` 已同步 FI-2/3/4 的 before/freed/slots/entry rollback residual 预期为 0xb（11），并保留 devirt SSVM 先释放 k 个时 freed=0xb-k；见该报告 §11 修订记录与 `M3-F2-residual-cleanup-review-response.md`。

## 6. 证据索引

- 源码：`YuanGuardHV/hv/arch/yghv_hv.cpp`（4675CFF8…，9593 行）、`YuanGuardHV/hv/main.c`（8896A8CF…，6352 行）。
- 备份：`work/m3f2/backup/{yghv_hv.cpp.t58pre.bak, main.c.t58pre.bak, yghv_pa.78A080BF.backup.sys}`。
- 模型：`work/m3f2/f2_residual_model.py`（t62 修订版 `2752ED59…`）、输出 `f2_residual_model_output.txt`（基础 **pass=47 fail=0**）与 `f2_residual_model_source_output.txt`（`--source hv/arch/yghv_hv.cpp hv/main.c` **pass=70 fail=0**）、审计变异探针 `work/m3f2/t62-audit-mutation-probes.txt`、回归 `t61-m-*.txt`；备份 `work/m3f2/backup/f2_residual_model.py.{t58pre,t62pre}.bak`；处置 `M3-F2-residual-cleanup-rereview-response.md`。
- 构建/门禁：`work/m3f2/build_729_final.log`、`artifact_manifest_final.json`、`final-*.ps1.log`、`gate-*.ps1.log`、`citation*.log`、`drift.txt`。
- 设计/同步：`reports/M3-F2-residual-cleanup-design.md`、`M3-F2-citation-sync.md`（records t59）。
