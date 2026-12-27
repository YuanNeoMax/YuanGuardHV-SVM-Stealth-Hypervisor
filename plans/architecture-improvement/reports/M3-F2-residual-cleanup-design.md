# M3 F2 设计规格：失败加载 Exit 的 VPD / sharedVpData / MSRPM 残留清理（只读设计）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：m3f2-design（只读设计；**未改源码、未构建、未部署、未执行 sc start/stop、未写备份目录**）；本文件是唯一产物。
- 对象：YuanGuardHV M3 F2 —— 受控失败注入 FI-2 / FI-3 / FI-4 的失败 Exit 路径不释放 SvVirtualizeAllProcessors 自身分配的 VIRTUAL_PROCESSOR_DATA（VPD）/ sharedVpData / MSRPM 等，属于“失败加载后一次性泄漏”。
- 证据类别：**静态源码核对 + 既有实机日志只读复核 + 结构门禁只读基线**；不含实现/构建/新的实机证据。

## 0. 基线（只读实测）

> **基线说明（t61/t62 注）**：本节及 §4 的哈希/行号/锚点均为**设计前（只读设计时点）基线**，保留作历史对照；当前已完成实现（t58，C 源 `yghv_hv.cpp` 9593 行 `4675CFF8…`、`main.c` 6352 行 `8896A8CF…`；t61/t62 未改 C）。当前行号/哈希以 `M3-F2-residual-cleanup-impl.md` 与实现后源码为准。

- 当前源：`YuanGuardHV/hv/arch/yghv_hv.cpp` **9514 行**，SHA-256 `B7256A358D12A44EB075FF54898C93AE2D0E0C7BD44893AEAC99F84577F63206`（不是 HANDOFF 所记 9ED09BA4；以实际文件为准）；`YuanGuardHV/hv/main.c` **6340 行**，SHA-256 `A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477`；`YuanGuardHV/hv/arch/yghv_hv_x64.asm` 806 行 `BA0AA098…26B038`；`YuanGuardHV/build.bat` 317 行 `26AB2B7018B4258D2235D5BF43CCE5F6DF43E09EBD2AA80813CF4AFE29B7FA25`。
- 当前部署镜像（文档值，本设计未重新验证）：`78A080BF…`/335,744（ARCH-02c）；服务 `yghvpa` STOPPED。本设计未执行任何写操作/驱动操作。
- 只读门禁基线（本轮实际运行，仅读取）：`island_entry_check.ps1` → `[island] 140 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)` PASS；`irql_contract_check.ps1` PASS；`island_alloc_check.ps1` → `0 of 88 allocation call site(s) inside the island; 140 function(s) in the island set` PASS；`island_write_check.ps1` → `195 write-API call site(s) inspected, none reachable` PASS；`passive_api_check.ps1` → `140 function(s) in the island set, 778 from the PASSIVE roots` PASS。
- FI 变体影子树（只读实测，存在）：`D:/yuanguard_fi/m3-fi1` `426683AC…99C2CD`/320,384；`m3-fi2` `91CEC674…5B3E6B`/320,384；`m3-fi3` `323F7DB7…EC8569`/320,896；`m3-fi4` `E670BD2D…905AD`/320,384；`m3-nodevice` `9D5D2A36…927834F`/295,296——与 M3 记录一致，但都是 **D49DA108 时代源码**（fi2 树 `yghv_hv.cpp` `2C069A6E…`/9437 行、`main.c` `9937C29D…`/6288 行），**不含**当前 ARCH-01a…02c 改动，不能直接作为新代码的失败注入镜像；`work/m3f2/` 目前**不存在**（备份目录须由实现阶段新建）。
- 既有实机日志只读复核：`work/device-fi/fi2.progress.log`、`fi3.progress.log`、`fi4.progress.log`、`fi1.progress.log`（与 `plans/architecture-improvement/reports/evidence-M3-20261220/` 归档同源）。

## 1. 结论摘要（设计决定）

1. **所有三类残留（VPD、sharedVpData、MSRPM）都只在 `SvVirtualizeAllProcessors` 一个函数里分配**（`yghv_hv.cpp:8836-8855` 共享块/MSRPM；VPD 由每核线程在被调用的 `SvVirtualizeProcessor` 内分配 `:7243-7250`）。host stacks 不是单独分配，而是 VPD 的前 `KERNEL_STACK_SIZE`（0x6000）字节；`+ 3 pages` 的其余部分 = GuestVmcb(0x1000) + HostVmcb(0x1000) + HostStateArea(0x1000)，整块由一个 `SvAllocatePageAlingedPhysicalMemory` 分配，`static_assert(sizeof(VIRTUAL_PROCESSOR_DATA) == KERNEL_STACK_SIZE + PAGE_SIZE*3)`（`:636`）。
2. **只新增一个释放入口**：`yghv_hv.cpp` 导出 `yghv_hv_release_failed_load_residuals(UINT64 *VmcbSlotsCleared)`；**唯一调用点**放在 `main.c` 的 `yghv_entry_rollback` 中，位于既有 reaper + `liveNow != 0` 提前返回之后、且在 `svm_core_cleanup()` 之后。`DriverUnload`、`SvDevirtualizeAllProcessors`、正常成功路径的行为不变（只在 `SvDevirtualizeAllProcessors` 的既有“释放 shared”分支里加一条对失败态静态指针的清除，正常路径恒不命中）。
3. **闸门 = “reap 确认所有已创建核心线程对象已终止且句柄已关闭”（`yghv_hv_live_core_threads() == 0`）**，而不是 `stoppedNow >= waitFor` 或 `invmrun == 0`：FI-4 的 stopped 计数在 Exit 采样时是 `created-2`（0xa，注入核未递增），全部线程结束后最多 `created-1`（0xb），永远达不到 `waitFor=created`（0xc），不能用它当释放条件；invmrun 计数器在 LeaveToHost 路径可能失真，只作诊断不设闸。任何 `live != 0` → **不释放、保持现有 defer 语义**。
4. **所有权用 1 个文件静态指针显式移交**：`static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;`。它只在 `SvVirtualizeAllProcessors` 失败 Exit 内赋值；谁释放谁清空；VPD 表清空 + 指针清空使释放幂等。`SvDevirtualizeAllProcessors` 若已在 Exit 真分支中把 shared 释放掉，会在释放点同步清空该静态指针，杜绝 rollback 二次释放。正常路径从不给该静态赋值，因此 rollback 与 helper 在正常路径上不存在。
5. **覆盖范围**：FI-2 / FI-3（Exit 真分支已 devirt+reap）与 FI-4（Exit 假分支 defer；rollback reap 12/0、live=0）都在 `yghv_entry_rollback` 收口释放 → **实际登记的 11 个 VPD（0xb）**全回收、VMCB PA 槽清零、MSRPM+shared 块回收，残留计数 0xb → 0。注意：FI-2/3/4 会创建 **12 个核心线程（created=0xc）**，但被注入的 core index 1 在 `YghvHvCoreThread` 的 `YGHV_FAULT_INJECT_CORE` 分支（`yghv_hv.cpp:8510-8537`）直接失败并跳过 `YghvHvVirtualizeC`，从未调用 `SvVirtualizeProcessor`/`SvPrepareForVirtualization`，因此不分配/不登记 VPD、也不写 `g_yghv_hvCoreVmcbPa[coreIdx]`；只有其余 **11 核**进入 `SvVirtualizeProcessor`（VPD 分配 `:7249`、`yghv_hv_register_vpd` `:6631`、VMCB 槽 `:7167`）。所以 VPD 残留计数是 **11（0xb），不是 12（0xc）**（详见 §11 修订记录/F-01）。FI-1（未创建线程）原本已在 Exit else 分支释放 shared/MSRPM（`:9129-9136`），不重复释放；`NO_DEVICE=1` 正常卸载路径不受影响。
6. **不在本项做**：不改正常卸载/正常加载的释放顺序与计数语义；不改 `SvVirtualizeAllProcessors` 的 alloc 布局/ABI/对象大小；不改 ARCH-02b 解码、ARCH-02c 遥测；不补 `unregister_all_vpd` 到失败路径（用 VPD 表原子取走后释放即可，见 §3.6）；不修“正常卸载下 shared/MSRPM 只在 SSVM 分支才释放”的相邻旧账（见 §2.4，仅记录）。

## 2. 精确盘点：失败 Exit 时已分配/未释放的资源与正常卸载释放点

### 2.1 SvVirtualizeAllProcessors 的分配（`yghv_hv.cpp:8800-9140`）

| # | 资源 | 分配点（当前行号） | 大小/形态 | 初始所有权 | 现有释放点 |
|---|---|---|---|---|---|
| R1 | `SHARED_VIRTUAL_PROCESSOR_DATA sharedVpData` | `:8836-8843` `SvAllocatePageAlingedPhysicalMemory(sizeof(...))` | 页对齐池块（`ExAllocatePoolWithTag(..., 'MVSS')`，多分配 1 页 + 头部保存 raw 指针，`:3280-3312`；结构见 `:570-575`：`MsrPermissionsMap` + 4KB Pml4Entries + 2×PML4E_TREE） | 调用者；后续 `ctx->SharedVpData`（`:8925`）、VPD `HostStackLayout.SharedVpData`（`:7102`）、VMCB `MsrpmBasePa`（`:6649` 起）引用 | ① Exit `numOfProcessorsCompleted==0` 分支 `:9129-9136`（free MSRPM 后 free shared）；② `SvDevirtualizeAllProcessors` 的 `sharedVpData != nullptr && invmrun==0` 分支 `:8102-8106`（仅当某核在 devirt 时应答 'SSVM' 并返回 shared 指针）。**失败 Exit 的 `numOfProcessorsCompleted!=0` 且真/假分支都不释放它**。 |
| R2 | `sharedVpData->MsrPermissionsMap`（MSRPM） | `:8848-8855` `SvAllocateContiguousMemory(SVM_MSR_PERMISSIONS_MAP_SIZE)`；尺寸 `yghv_hv.hpp:17` = `PAGE_SIZE * 2` = 0x2000 字节；实现 `MmAllocateContiguousNodeMemory` `:3449` | 连续物理内存 8 KB（物理地址写入每核 VMCB `MsrpmBasePa`，`:6649`） | 同 R1 | 仅两处：`:9131-9134`（else 分支）与 `:8104`（devirt 的 shared 分支）。与 R1 必须**先 free MSRPM，后 free shared**（现有顺序即如此）。 |
| R3 | 每核 `VIRTUAL_PROCESSOR_DATA`（VPD）：内含 host stack（`HostStackLimit[KERNEL_STACK_SIZE]`，主机栈 + KTRAP_FRAME + 布局字段）、GuestVmcb、HostVmcb、HostStateArea | `SvVirtualizeProcessor` `:7243-7250` `SvAllocatePageAlingedPhysicalMemory(sizeof(VIRTUAL_PROCESSOR_DATA))`；KERNEL_STACK_SIZE=0x6000 ⇒ sizeof=0x9000；`static_assert` `:636`、`:659-667` 冻结内部偏移 | 每核 0x9000 字节（36,864 B，含 24 KB host stack，**不是独立分配**）；`SvPrepareForVirtualization`（`:6610-7187`）把它登记进 `g_yghv_hvLiveVpd[]`（`:6626` → `yghv_hv_register_vpd` `:1502-1514`），并登记 `g_yghv_hvCoreVmcbPa[coreIdx]`（`:7162-7164`） | `SvVirtualizeProcessor`；成功后归该核线程；`g_yghv_hvLiveVpd[]` 是残留下的“注册表”引用 | ① 自身失败 Exit `:7435-7484`：`(!NT_SUCCESS(status) && vpData)` → `yghv_hv_unregister_vpd(vpData)` + `SvFreePageAlingedPhysicalMemory(vpData)` + 清自己 `g_yghv_hvCoreVmcbPa[c]`；② `SvDevirtualizeProcessor` `:8035-8041`（仅 'SSVM' 应答核）：`unregister_vpd` + free；③ **`yghv_hv_free_residual_vpd` `:3390-3417`**：遍历全部 64 槽 `InterlockedExchangePointer(&g_yghv_hvLiveVpd[i], NULL)` 取走指针后 `SvFreePageAlingedPhysicalMemory(v)`，并对全部 `g_yghv_hvCoreVmcbPa[i]` 做 `InterlockedExchange64(...,0)` 计非零槽数。**只被 `main.c:5246`（正常 DriverUnload）调用**。 |
| R4 | 每核 `SV206_CORE_THREAD_CONTEXT ctx`（'2CvS'）+ 线程 HANDLE | `:8913-8954` `ExAllocatePoolWithTag(NonPagedPool,sizeof(ctx),'2CvS')` + `PsCreateSystemThread(&threadHandle, ..., YghvHvCoreThread, ctx)` | 小池块 + 线程句柄（M3 已在失败路径回收） | `g_yghv_hvCoreThreads[i]` / `g_yghv_hvCoreCtx[i]` / `g_yghv_hvCoreActiveCtx[]`，另有 `ctx->SharedVpData` 指针副本（`:8925`） | `yghv_hv_reap_core_threads` `:8722-8775`（ObReference + `KeWaitForSingleObject` 1s；仅 `ws == STATUS_SUCCESS` 才 `ZwClose(h)`、清 active、`ExFreePoolWithTag(ctx,'2CvS')`、置空，reaped++；超时/失败只 unreaped++ **保留 ctx 与句柄**）。失败 Exit 真分支 `:9104` 已调用；rollback `main.c:5443` 再调用（幂等）；正常卸载 `main.c:4865` 调用。**非本项改动对象（已正确回收）**。 |
| R5 | `SvVirtualizeProcessor` 内 `contextRecord`（`ExAllocatePoolWithTag(..., 'MVSS')` `:7227-7237`） | 每核局部 | CONTEXT | 局部 | 自身 Exit `:7431-7434` 总是 `ExFreePoolWithTag(contextRecord,'MVSS')`（无论成功失败）。**不在残留清单**。 |

**不是分配、无需 free 但会被引用/被写入的状态（盘点以便判断释放前提）**：
- `g_yghv_hvLiveVpd[SVM206_MAX_VPD=64]`（`:1487`）、`g_yghv_hvCoreVmcbPa[64]`（`:1494`）、`g_yghv_hvCoreVmcbSet`（`:1495`）：静态 BSS。
- `g_yghv_hvCoreThreads/CoreCtx/CoreActiveCtx[64]`（`:77-82`）、`g_yghv_hvCoresStarted`（`:83`）、`g_yghv_hvCoresExitedAsm`（`:102`）、`g_inVmrunCount`（`:2678`）、`g_VmrunStopRequested`（`:2587`）。
- 每核 `SVM_MSR_VM_HSAVE_PA`（`:7180` 写 HostStateArea 物理地址）；`svm_core_cleanup` 的 IPI 负责恢复 `vcpu->old_hsave`（`yghv_core.c:710-729`），其注释明确 “restoring that … must be undone before the VPD is freed”。**这是把释放放到 `svm_core_cleanup()` 之后的原因之一**。
- `g_yghv_hvTele[64]`（ARCH-02c 遥测槽，`:1137`）为孤立静态，不是指针；`g_yghv_hvStormVp[]`（`:1252`）保存 VpData **指针值仅作键比较**，不解引用（`:1346-1354`），仅在 `yghv_hv_storm_arm(1)` 时清零（`:1409-1413`）；失败加载不会经过热路径，释放后不会被解引用。不是分配，无需清理（不改 02c 区域）。

### 2.2 失败 Exit 的结构与 FI 场景映射（`yghv_hv.cpp:9027-9138`）

- `Exit:` → `if (!NT_SUCCESS(status))`：
  - `numOfProcessorsCompleted != 0`（= created > 0）：**先** `yghv_hv_vmrun_stop_request()`，循环 waited<20000 轮（每轮 kick + `YieldProcessor`×2000），随后采样 `stoppedNow`（`:9072-9100`）。
    - 真分支 `stoppedNow >= waitFor`：`SvDevirtualizeAllProcessors(); yghv_hv_reap_core_threads();`（`:9101-9105`）。→ **FI-2 / FI-3**。
    - 假分支：只打印 `pfail: not all stopped, teardown deferred` 与 `pfail: live core threads`，不 devirt、不 reap、不释放（`:9106-9119`）。→ **FI-4**。
    - 之后函数返回 status；**两条分支都不再碰 sharedVpData**（`:9123-9137` 的 else 只在 created==0 时进入）。
  - `numOfProcessorsCompleted == 0`（= created==0；含 SVM 不支持、shared/MSRPM 分配失败、首核之前失败、created==0）：`if (sharedVpData != nullptr) { if (MsrPermissionsMap) SvFreeContiguousMemory(...); SvFreePageAlingedPhysicalMemory(sharedVpData); }`（`:9123-9137`）→ **FI-1** 走这里（未创建线程，`sharedVpData` 已释放；实测 fi1 日志无 `hv core barrier`/`hv core reap`/`vpd` 行）。
- `YghvHvEntry`（`:9153-9242`）：先 `ExCreateCallback`/`ExRegisterCallback`（`:9195-9215`）；`status = SvVirtualizeAllProcessors();`（`:9220`）；Exit：失败时 `ExUnregisterCallback(callbackRegistration)`（`:9236-9239`）并 return status；成功才把句柄存 `g_PowerCallbackRegistration`（`:9229`）。**因此 DriverEntry 失败的 FI-2/3/4 不会留下 power callback 注册**（正常卸载才由 `yghv_hv_power_callback_release` 释放）。
- `main.c` `DriverEntry` 206-B 共存分支：`sv = YghvHvEntry(d, r);`（`:6039`）→ `yghv_trace_u64("hv entry rc", ...)`（`:6040`）→ `if (sv) goto entry_failed;`（`:6041-6043`）→ `entry_failed: yghv_entry_rollback(d); return sv;`（`:6337-6339`）。
- `yghv_entry_rollback`（`main.c:5396-5526`）在 `liveNow==0` 时继续执行：`yghv_share_down` → protect/bp/alt/decoy/guest pages/frame → `npt_cleanup(&g_npt)` → `npt_reserve_release` → `svm_core_cleanup()`（`:5504-5507`）→ `yghv_hide_release_all + hide_teardown`（`:5508-5516`）→ `yghv_trace_close()`（`:5518-5521`）→ affinity 还原。**这里就是本设计新增一处调用的位置。**

### 2.3 正常卸载的释放链（对照；本项不改）

`DriverUnload`（`main.c:4488` 起）→ `yghv_hv_power_callback_release()`（`:4757`）→ `YghvHvCoopUnload()`（`:4761`；`yghv_hv.cpp:9303-9374`：注销 callback（若还在）+ 可选 force-devirt（默认编译出）+ `SvDevirtualizeAllProcessors()`）→ 等 stopped（以 `yghv_hv_vpd_count()` 为 waitFor，`:4811-4854`）→ `yghv_hv_reap_core_threads()`（`:4865`）→ 后续 teardown 中 `yghv_hv_free_residual_vpd`（`:5246`，前置检查 `insideNow==0` 且 `stoppedNow>=vpdBefore`，`:5236-5253`）→ `yghv_hide_*` → `yghv_hv_unregister_all_vpd()`（`:5295`）→ 其余。实测正常卸载读数：`vpd residual before=0xc freed=0xc slots cleared=0xc reason=0`、`hv live vpd at end of unload=0x0`（`M3-device-20261220.md`、`M3-fault-injection-records-t7.md` 等）。

### 2.4 静态推算（既有记录口径 + 本次细化）

- **VPD = 12 × 0x9000 = 0x6c000 字节（442,368 B）**，与 M3 记录的静态推算一致；其中包含 12 × 0x6000（0x48000）host stack、12 × 0x1000 GuestVmcb、HostVmcb、HostStateArea。
- **sharedVpData**：`sizeof(SHARED_VIRTUAL_PROCESSOR_DATA)` 按结构对齐 = 1 页（PVOID + pad 到 PAGE 对齐的 `Pml4Entries[512]`）+ 4KB + `2 × PML4E_TREE`（每 tree：`PdptEntries[512]` 4KB + `PdEntries[512][512]` 8B×262,144 = 2MB → 每 tree ≈ 2MB + 4KB；两个 tree ≈ 4MB + 8KB）。**即 shared 块本身约 4.1 MB 量级（非仪器测量，按源码静态推算，按实际结构对齐以编译期 sizeof 为准；报告中勿写成已测值）。**
- **MSRPM = 0x2000 字节**（2 页，`SVM_MSR_PERMISSIONS_MAP_SIZE = PAGE_SIZE*2`，`yghv_hv.hpp:17`）。
- 失败路径残留合计（FI-2/3/4，created=0xc 线程但仅 11 核登记）：**11 VPD = 0xb × 0x9000 = 0x63000 字节（405,504 B）** + shared（~0x40A000 量级静态推算）+ MSRPM（0x2000）；12 VPD/0x6c000 是正常无注入时全部 12 核登记的推算，不适用于 FI-2/3/4（见 §11 F-01）。具体按实现后 `sizeof` 定稿。
- ⚠ **相邻观察（仅记录，不在本项修复）**：正常卸载的唯一 shared/MSRPM 释放点是 `SvDevirtualizeAllProcessors` 的 `sharedVpData != nullptr` 分支（`:8102-8106`），而它只在某核 CPUID 应答 'SSVM' 时被赋值（`SvDevirtualizeProcessor` `:8016-8041`）。正常卸载实测 `vpd residual before=0xc`（12 个 VPD 全部仍在 `g_yghv_hvLiveVpd` 中，说明 devirt 没有释放过任何 VPD）⇒ sharedVpData 在 `SvDevirtualizeAllProcessors` 内也是 nullptr ⇒ **按现有源码，正常卸载同样没有释放 shared/MSRPM（每次正常加载/卸载也泄漏同一对块）**，除非某些未观测配置下 devirt 出现 SSVM 应答。既有记录只写了“正常卸载通过 main.c 的 yghv_hv_free_residual_vpd / yghv_hv_unregister_all_vpd 释放残留 VPD”，未记录 shared/MSRPM 的这条缺口。本设计**不改正常路径**；若后续要做，可让 DriverUnload 复用同一个共享块回收辅助（需另立小项、单独设计/实机确认）。本报告后文提到“正常卸载释放 shared/MSRPM”时，均指“仅当 devirt 返回 shared 指针的既有分支”。
- 另：`yghv_hv_unregister_all_vpd`（`:1545-1549`）只清 `g_yghv_hvLiveVpd[]` 指针、不释放内存，且只在 `main.c:5295` 正常卸载调用。失败路径不应调用它（会丢掉待释放指针）；本设计让 `yghv_hv_free_residual_vpd` 做原子取走+释放，表自然清空。

### 2.5 实机日志证据（既有，只读复核）

- `work/device-fi/fi2.progress.log`：`hv core barrier: failed=1 waits=0`（88-89）→ `pfail: cores asked to leave=0xc`（90）→ `cores reported stopped=0xc`（91）→ `wait passes used=0x4e20`（92）→ `hv core reap: threads reaped=0xc / unreaped=0`（93-94）→ `hv entry rc=0xffffffffc0000001`（95）→ rollback `hv core reap: ... reaped=0x0 unreaped=0x0`（96-97）→ `entry rollback: core threads reaped=0x0 / live core threads=0x0`（98-99）→ `npt: ...`（100-104）。全文**无** `hv vpd residual*`、`hv live vpd*`、`devirt: shared vpd kept`、rollback deferred。
- `fi3.progress.log`：同型；目标核 1 在 barrier 超时释放后退出，Exit 真分支 devirt+reap 12/0；`hv entry rc=0xffffffffc00000b5`；rollback 0/0、live=0。无 residual 行。
- `fi4.progress.log`：`pfail: cores reported stopped=0xa`（90，较 `created=0xc` 少 2）→ `wait passes used=0x4e20`（91）→ `pfail: not all stopped, teardown deferred=0x2`（92）→ `pfail: live core threads=0xc`（93，句柄槽计数，不是活线程）→ `hv entry rc=0xffffffffc0000001`（94）→ 迟到 `hv core thread returned: status=0`（95）→ rollback `hv core reap: threads reaped=0xc unreaped=0`（96-97）→ `entry rollback: core threads reaped=0xc / live core threads=0x0`（98-99）→ `npt: ...`（100-104）。无 rollback deferred。
- `fi1.progress.log`：`fi: entry mid fail injected` → reaper 0/0 → rollback reaped 0 / live 0 → `npt: ...`；**无** `hv entry rc` / barrier / pfail / devirt（共享块已在 Exit else 释放）。
- 结论：三类失败路径 rollback 结束时的共同点是 `live core threads == 0`，且 `yghv_entry_rollback` 走到第 3 步（npt 清理行 100-104 即证）。故把释放逻辑挂在 rollback 的“liveNow==0 之后”能同时覆盖 FI-2/3/4；**唯一例外**是真正的 `liveNow != 0`（rollback 提前 return，无实机覆盖），必须继续保持 defer。

## 3. 安全释放方案

### 3.1 不变量（证明责任）

- **I1（谁可释放）**：只有当 `yghv_hv_reap_core_threads()` 已把每个已创建核心线程对象 `KeWaitForSingleObject` 等到 `STATUS_SUCCESS`（线程终止）、`ZwClose` 句柄并置空槽位后，`yghv_hv_live_core_threads()` 才为 0；此后不存在执行驱动/guest 代码的核心线程，VPD 的 host stack/VMCB/HostStateArea、shared 块、MSRPM 不再可能被访问。
- **I2（VPD 先于 shared）**：VPD 的 `HostStackLayout.SharedVpData` 与 VMCB `MsrpmBasePa` 引用 shared/MSRPM；释放时先 `yghv_hv_free_residual_vpd`（原子取走并清空 `g_yghv_hvLiveVpd[]`，释放全部 VPD；同时清 `g_yghv_hvCoreVmcbPa[]` 防止任何残留物理地址写入），再 free MSRPM（`SvFreeContiguousMemory`），最后 free shared 块（`SvFreePageAlingedPhysicalMemory`）。释放后 VPD 表全 NULL，shared 静态指针置 NULL，任何后续 `yghv_hv_vpd_count`/`kick_parked_cores`/`apply_extra_intercepts`/`force_devirtualize` 都看到空表。
- **I3（唯一释放者 / 幂等）**：`g_yghv_hvFailedSharedVp` 和 VPD 表是唯一所有权凭据。释放动作 = 原子取走（`InterlockedExchangePointer` / 先读取再置 NULL）→ 释放；第二次调用看到 0 个 VPD 且指针 NULL，不做任何 free。`SvDevirtualizeAllProcessors` 若已在 Exit 真分支里消耗了 shared（`sharedVpData != nullptr && invmrun==0`），必须在同一临界路径里把 `g_yghv_hvFailedSharedVp` 置 NULL，保证 rollback 不再 free 第二次。
- **I4（正常路径零影响）**：`g_yghv_hvFailedSharedVp` 只在 `SvVirtualizeAllProcessors` 的 `if (!NT_SUCCESS(status))` 块里被赋值；成功路径（正常加载 + 正常卸载）它恒为 NULL；rollback 在成功路径不被调用；`DriverUnload` 不调用新函数。`SvDevirtualizeAllProcessors` 既有 free 分支里新增的判空清除在正常路径上恒为 false。正常路径的 alloc/free 数量、顺序、读数和返回值完全不变（编译后仅新增失败路径代码和一条空判分支）。
- **I5（不依赖停止计数/不依赖 invmrun）**：FI-4 的 `g_yghv_hvCoresExitedAsm` 永远为 `created-1`（目标核跳过 +1，`yghv_hv.cpp:8670-8673` 的 `#if FI==4`），所以任何 `stopped >= waitFor` 都不能用作 rollback 释放闸门；`g_inVmrunCount` 在 ASM 的 LeaveToHost 路径（`yghv_hv_x64.asm:735` 直接 `lock inc g_yghv_hvCoresExitedAsm` 后 `PsTerminateSystemThread`，绕过 `:290` 的 `lock dec g_inVmrunCount`）可能永久失真，也不能作为能否释放的判据。唯一可信的是 reaper 的等待结果（`live == 0`）。

### 3.2 新状态与 helper（推荐方案 A：rollback 唯一释放点）

**(1) 文件静态（插入 `yghv_hv.cpp` `:1496` 之后，`g_yghv_hvForceDevirtTouched` 定义之后、`yghv_hv_register_vpd` 之前）**

~~~c
/* M3 F2: shared block owned by a FAILED SvVirtualizeAllProcessors() call.
 * Set ONLY inside the failure Exit; this is nullptr on every healthy path.
 * Whoever frees the block must clear this first, so a late rollback cannot
 * free it again after SvDevirtualizeAllProcessors already did. */
static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;
~~~

**(2) 新导出函数（插入 `yghv_hv.cpp` `:8792` 之后，`yghv_hv_live_core_threads()` 的结束花括号与 `SvVirtualizeAllProcessors` 的 `_IRQL_requires_max_` 注释块之间；此处 `SvFreePageAlingedPhysicalMemory`(3325)、`SvFreeContiguousMemory`(3471)、`yghv_hv_free_residual_vpd`(3390)、`yghv_hv_live_core_threads`(8792) 均已定义/可见）**

~~~c
/* M3 F2: release what a FAILED SvVirtualizeAllProcessors() load left behind.
 * Caller: yghv_entry_rollback() (main.c), ONLY after the reaper has confirmed
 * every created core thread terminated (live == 0). Safe to call twice and on
 * paths that already released everything (returns 0, prints 0 freed).
 *
 * Gate is deliberately NOT yghv_hv_vmrun_stopped_count(): FI-4's target core
 * skips its stopped increment, so that count stays created-1 forever even
 * after every thread is dead. The reaper's per-thread wait result is the only
 * fact that proves no core thread can still reach VPD/shared/MSRPM.
 * Must run at PASSIVE (ExFreePoolWithTag / MmFreeContiguousMemory). */
extern "C" ULONG yghv_hv_release_failed_load_residuals(_Out_opt_ UINT64 *VmcbSlotsCleared)
{
    UINT64 slots = 0;
    int before;
    ULONG i, live = 0, freed, msrpmFreed = 0, sharedFreed = 0;
    PSHARED_VIRTUAL_PROCESSOR_DATA s;

    if (VmcbSlotsCleared != nullptr)
        *VmcbSlotsCleared = 0;

    /* Defense in depth: the caller already checked liveNow == 0 after the
     * reaper. Re-check here directly on the handle table (static array in this
     * TU, no call) so a future caller cannot bypass the rule. */
    for (i = 0; i < SVM206_MAX_THREADS; i++)
    {
        if (g_yghv_hvCoreThreads[i] != nullptr)
            live += 1;
    }
    if (live != 0)
    {
        yghv_trace_u64("pfail residual: refused, live core threads", (UINT64)live);
        return 0;                       /* conservative retention; never free */
    }

    before = yghv_hv_vpd_count();
    freed  = (ULONG)yghv_hv_free_residual_vpd(&slots);   /* gate 1: VPDs + VMCB PA slots */

    /* gate 2: shared block LAST, after every VPD referencing it is gone.
     * Take ownership and clear the static BEFORE freeing (idempotent on repeat). */
    s = g_yghv_hvFailedSharedVp;
    g_yghv_hvFailedSharedVp = nullptr;
    if (s != nullptr)
    {
        if (s->MsrPermissionsMap != nullptr)
        {
            SvFreeContiguousMemory(s->MsrPermissionsMap);   /* MSRPM first */
            s->MsrPermissionsMap = nullptr;
            msrpmFreed = 1;
        }
        SvFreePageAlingedPhysicalMemory(s);                 /* then shared block */
        sharedFreed = 1;
    }

    yghv_trace_u64("pfail residual: vpd before", (UINT64)before);
    yghv_trace_u64("pfail residual: vpd freed", (UINT64)freed);
    yghv_trace_u64("pfail residual: vmcb slots cleared", slots);
    yghv_trace_u64("pfail residual: msrpm freed", (UINT64)msrpmFreed);
    yghv_trace_u64("pfail residual: shared freed", (UINT64)sharedFreed);
    yghv_trace_u64("pfail residual: live core threads", (UINT64)live);

    if (VmcbSlotsCleared != nullptr)
        *VmcbSlotsCleared = slots;
    return freed;
}
~~~
说明：`yghv_hv_vpd_count()` 是已存在的普通读取（`:2562-2572`），可用；若想少一次调用也可不取 before，直接打印 freed。`yghv_trace_u64` 在文件内已大量使用（例如 `:9096`），trace 未关；rollback 调用点位于 `yghv_trace_close()` 之前。

**(3) `SvVirtualizeAllProcessors` Exit：两处小改（只在 `if (!NT_SUCCESS(status))` 内）**

~~~c
Exit:
    if (!NT_SUCCESS(status))
    {
        /* M3 F2: record the shared block owned by this FAILED load. The
         * success path never sets this. Cleared by whoever frees it. */
        g_yghv_hvFailedSharedVp = sharedVpData;
        ...
        else /* created == 0: the existing self-contained free */
        {
            if (sharedVpData != nullptr)
            {
                if (sharedVpData->MsrPermissionsMap != nullptr)
                    SvFreeContiguousMemory(sharedVpData->MsrPermissionsMap);
                SvFreePageAlingedPhysicalMemory(sharedVpData);
                g_yghv_hvFailedSharedVp = nullptr;   /* freed here; rollback must not */
            }
        }
    }
~~~
- 真分支（FI-2/3）保持现有 `SvDevirtualizeAllProcessors(); yghv_hv_reap_core_threads();` 原样，**不**在本分支直接 free（由 rollback 统一收口）；若 devirt 消耗了 shared，则由 (4) 清空静态指针。
- 假分支（FI-4）保持原样（只打印 deferred/live），静态指针保留给 rollback。
- 在 rollback 到达之前，Exit 返回前 `YghvHvEntry` 失败退出会注销 power callback（`:9236-9239`）；不涉及共享块。

**(4) `SvDevirtualizeAllProcessors` `:8102-8106` 的既有 free 分支里加 1 行（仅失败态命中）**

~~~c
        else
        {
            SvFreeContiguousMemory(sharedVpData->MsrPermissionsMap);
            SvFreePageAlingedPhysicalMemory(sharedVpData);
            /* M3 F2: if this was the failed load's block, it is now freed;
             * a later rollback must not free it a second time. On the normal
             * path g_yghv_hvFailedSharedVp is always nullptr: no effect. */
            if (g_yghv_hvFailedSharedVp == sharedVpData)
                g_yghv_hvFailedSharedVp = nullptr;
        }
~~~
（声明位置在 `:1496` 之后，早于该函数 `:8059`，可见。）当 `invmrun != 0` 走 `kept` 分支时不清指针：共享块未释放，rollback 之后在 live==0 时释放它。**不改**返回值/签名。

**(5) `main.c` `yghv_entry_rollback` —— 新增唯一调用点**

位置：`g_entry_ledger.svm_core_inited` 块结束之后（现 `:5507`）、`hide_inited` 块（现 `:5508`）之前，仍在 step 3 内、`yghv_trace_close()`（`:5518`）之前：

~~~c
    /* M3 F2: all core threads are confirmed dead (liveNow == 0 above) and the
     * HSAVE MSRs are restored (svm_core_cleanup just ran). Release what the
     * failed SvVirtualizeAllProcessors() load left: residual VPDs (incl. host
     * stacks), then MSRPM, then the shared block. Idempotent; no-op for FI-1
     * and for failures before YghvHvEntry. */
    {
        extern ULONG yghv_hv_release_failed_load_residuals(UINT64 *VmcbSlotsCleared);
        UINT64 residualSlots = 0;
        ULONG residualVpd = yghv_hv_release_failed_load_residuals(&residualSlots);
        yghv_trace_u64("entry rollback: residual vpd freed", (UINT64)residualVpd);
        yghv_trace_u64("entry rollback: residual slots cleared", residualSlots);
    }
~~~
（`main.c` 在其他函数体内用 `extern` 局部声明跨 TU 函数是既有风格，如 `:5225`、`:5402`。）

> **注释保留说明（t62/F-10）**：上面模板中的 C 注释原文（含 “Idempotent; no-op for FI-1”）在 t58 实装于 `main.c:5508-5519` 时**原样保留**（C 源码不改）。该 “no-op for FI-1” 仅指**内存语义**：FI-1 无 VPD/无残留 shared（Exit else 已释放并清静态），helper 不 free、不 double-free；但 FI-1 仍会调用 helper 并打印全 0 的 6 行 `pfail residual:` + 2 行 `entry rollback: residual ...` trace（见 §3.3 FI-1 行、§6.3、§11）。验收判据以 §6.3/§11 为准；未来若允许改 C，再更新该注释。
- **为什么放在 `svm_core_cleanup()` 之后**：`svm_core_ipi_cleanup` 把 `MSR_VM_HSAVE_PA` 恢复为 `old_hsave`（`yghv_core.c:710-723`），其注释要求先恢复再 free VPD；此时 NPT/reserve/svm_core 已清理，剩下来的 hide/teardown/trace_close 不读 VPD/shared/MSRPM。
- **为什么不在 rollback 开头（liveNow==0 后立刻）**：也可以（线程已死，语义正确），但放最后让所有既有 teardown 的读写顺序保持完全一致，并把“free 后的世界”缩到最短。
- 提前 `return` 的 `liveNow != 0` 分支（`:5454-5466`）在调用点之前 → 真驻留路径永不进入 helper，保持 defer 语义。

### 3.3 各失败场景的逐步路径（方案 A）

| 场景 | Exit 分支 | Exit 后状态 | rollback | 新 helper 结果 |
|---|---|---|---|---|
| FI-2（core-fail） | 真分支：devirt（无 SSVM → shared 未释放；静态保留）+ reap 12/0 | created=0xc 线程；**VPD 注册表=0xb**（注入核 core 1 跳过，仅 11 核登记），shared 静态=非空，线程 0 | reap 0/0，liveNow=0 → 第3步 → svm_core_cleanup → helper | **k=0（既有 stub 无 SSVM）：before=0xb，freed=0xb，slots=0xb，msrpm=1，shared=1**。若 devirt 的 SSVM 分支已先释放 k 个 VPD（k>0）：这些核在 `SvDevirtualizeProcessor` 中已 `yghv_hv_unregister_vpd`+free（从表取走），故 helper 入口 **before=0xb-k、freed=0xb-k**；但 SSVM 路径**不清 `g_yghv_hvCoreVmcbPa[]`**，helper 的 `free_residual_vpd` 仍清零全部原先非零的 11 个槽 → **slots cleared=0xb**；若 devirt 同时已 free shared/MSRPM（SSVM+invmrun==0）则 msrpm/shared freed=0；状态归零；再次调用 freed=0/0/0 |
| FI-3（barrier-timeout） | 同 FI-2 真分支 | 同上（created=0xc，VPD=0xb） | 同上 | 同 FI-2：k=0 时 before/freed/slots=0xb；k>0 时 before=freed=0xb-k、slots cleared=0xb |
| FI-4（stop-ack-shortfall） | 假分支：不 devirt、不 reap；只打印 deferred；静态保留 | **VPD=0xb**（注入核无 VPD）+shared 静态，线程仍 owned（live 槽=0xc） | reap 12/0，liveNow=0（最终）；无 deferred | 同 FI-2：k=0 时 before=freed=slots=0xb；**0xb VPD** + slots=0xb + MSRPM + shared 全释放；再次调用全 0 |
| FI-1（entry-mid-fail，YghvHvEntry 之前 goto） | 未调用 SvVirtualizeAllProcessors | 无 VPD，无 shared | rollback reap 0/0 live=0 → helper（仅 memory no-op） | **会调用 helper 并打印全 0 trace**（before=0 freed=0 slots=0 msrpm=0 shared=0 live=0；Exit else 已释放 shared/MSRPM 并清静态）；无 free/无 double free；判据见 §6.3 |
| 早于 YghvHvEntry 的其他失败 | 同上 | 无 | 同上 | 同 FI-1（memory no-op，仍打印零值 residual trace） |
| 正常加载 + 正常卸载 | 不进入失败块；静态恒 NULL | — | rollback 不运行 | helper 不运行；读数与行为不变 |
| 真 liveNow != 0（无上机宏） | 任意（可能真/假分支） | 线程仍可能 live | rollback 提前 return | **不释放**；keep defer（限制见 §7） |
| S0 resume 失败（SvPowerCallbackRoutine，`:9501`） | Exit 走相应分支（静态照常赋值） | 无 DriverEntry rollback | 不存在 | **不释放**（仅记录限制；可选 Variant B 见 §3.5） |

### 3.4 方案 A 的释放顺序（每步一行）

1. 闸门：`live==0`（直接扫描 `g_yghv_hvCoreThreads[]`；此前 `yghv_entry_rollback` 已 `reap` 并 `liveNow==0`）。
2. `freed = yghv_hv_free_residual_vpd(&slots)`：对 64 槽原子取走 VPD → `SvFreePageAlingedPhysicalMemory`（`ExFreePoolWithTag(raw,'MVSS')`）；对 64 个 `g_yghv_hvCoreVmcbPa[]` 做 `InterlockedExchange64(...,0)` 计 slots。VPD 表由该函数置空。
3. `s = g_yghv_hvFailedSharedVp; g_yghv_hvFailedSharedVp = nullptr;`（先夺所有权，再释放）。
4. `if (s->MsrPermissionsMap) SvFreeContiguousMemory(...)`（`MmFreeContiguousMemory`）。
5. `SvFreePageAlingedPhysicalMemory(s)`（`ExFreePoolWithTag(raw,'MVSS')`）。
6. trace 读数；返回 freed。

每一步之后的中断/重复进入都不会导致 double free：第 2 步是原子的表项取走；第 3 步在释放前清空指针。若第 3 步已在 `SvDevirtualizeAllProcessors` 里被消耗（同指针对比），则跳过 4-5（msrpm/shared freed=0），只做第 2 步（释放不属于 devirt 的残余 VPD）。

### 3.5 可选 Variant B（如果需要“Exit 当场释放 / 覆盖 S0 resume 失败”）

在 §3.2（3）的 Exit 真分支里，`yghv_hv_reap_core_threads();` 之后追加一行调用 `yghv_hv_release_failed_load_residuals(nullptr)`（函数自身复检 live==0；若仍有线程未终止则直接拒绝返回 0，静态指针保留，后续 rollback 再试）。这样：
- FI-2/FI-3 在 Exit 即完成释放；rollback 的第二次调用变成真实实机上的**幂等复验**（读数全 0）；FI-4 仍由 rollback 释放；S0 resume 失败也能在 Exit 收口。
- 顺序注意：此时 `svm_core_cleanup()` 尚未运行 → `MSR_VM_HSAVE_PA` 仍指向被释放的 HostStateArea（物理页）直到 `svm_core_cleanup` 的 IPI 恢复 `old_hsave`。线程已全部终止且不再有 VMRUN，属于“无消费者”的悬挂 MSR 值；严格按 `yghv_core.c:708` 的告诫，**优先选 Variant A（先恢复 HSAVE 再释放）**。若采用 B，应说明该窗口并在实机前评审。
- 门禁影响：按当前解析器 `SvVirtualizeAllProcessors` 因 `_IRQL_requires_max_` 属性宏被捕获成别的“函数名”而不在岛集合内（实测 `defined=False`，与既有 t52 报告中 island 140/17 roots 一致），调用 helper 不改变 57 doors / 140 funcs；但这是解析器现状，**若未来修复属性宏解析，helper 会变成岛内函数、main.c→helper 增加 1 door（58），helper 对 `SvFreePageAlingedPhysicalMemory`/`SvFreeContiguousMemory` 等既有根的调用各 +1 door（仍 ≤60 预算，但须重新核对）**。方案 A 把 helper 只挂在 main.c rollback（非岛），无论解析器怎么修都**不新增 door**。

### 3.6 为什么 VPD 走 `yghv_hv_free_residual_vpd` 而不复用 `unregister_all_vpd`

- VPD 表的每个槽位是唯一所有权记录；`yghv_hv_free_residual_vpd`（`:3396-3406`）用 `InterlockedExchangePointer(..., NULL)` 原子取走非空项再释放，天然幂等、并发安全（虽然失败路径是单线程 PASSIVE）；并且它同趟清 `g_yghv_hvCoreVmcbPa[]`（`:3408-3412`），这是 `yghv_hv_force_devirtualize`（`:9389-9457`）消费者要看的槽，必须清。
- `yghv_hv_unregister_all_vpd` 只清指针不 free，会丢指针；失败路径**不调用**它（仅保留正常卸载 `main.c:5295`）。
- 复用 `yghv_hv_free_residual_vpd` 还保持与正常卸载相同的 free 原语（`SvFreePageAlingedPhysicalMemory`），不会 new/delete 混用。
- `yghv_hv_free_residual_vpd` 返回 `int`（实际是已释放块数），不改它、不新增参数（若想在正常卸载的返回值上扩展语义需另报，本项不做）。

### 3.7 对 sharedVpData 字段/指针的额外注意

- `SHARED_VIRTUAL_PROCESSOR_DATA` 中的 `Pml4Entries`/`Pml4eTrees` 是内嵌子结构（`sizeof` 包含），不需要单独 free；唯一子分配是 `MsrPermissionsMap`。
- 若 `MsrPermissionsMap == nullptr`（MSRPM 分配失败），helper 仍按判空跳过；`SvFreeContiguousMemory` 仅接受来自 `MmAllocateContiguousNodeMemory` 的指针，`MsrPermissionsMap` 正是该来源（`:8848-8849`→`:3449`）。
- 释放后任何还活着的 `g_yghv_hvCoreCtx[i]` 指针？reaper 在释放 ctx 前已把 `g_yghv_hvCoreCtx[i]=nullptr`，且把 `g_yghv_hvCoreActiveCtx[]` 中等于该 ctx 的清零（`:8751-8757`）；live==0 ⇒ 没有 ctx 残留。
- `yghv_hv_kick_parked_cores`/`apply_extra_intercepts`/`vpd_cr3_sources` 等遍历 `g_yghv_hvLiveVpd[]` 的读取者在表清空后看到全 NULL，不会再解引用已释放 VPD。`yghv_vprobe.c:527` 的 `yghv_hv_vpd_cr3_sources` 只在 `yghv_vprobe_unload`（rollback 早于 helper，`:5424`）之前被调用；helper 之后不再有调用者。`control_device.c` 的控制设备已在 rollback step 1（`:5413-5416`）清理，之后无 IOCTL 入口。

## 4. 精确修改锚点（设计时实际行号，均在只读核对后；**实现前基线**，当前实现行号见实现报告）

| # | 文件 | 函数 | 锚点（当前行） | 改动 |
|---|---|---|---|---|
| 1 | `YuanGuardHV/hv/arch/yghv_hv.cpp` | 文件静态 | `:1496` 之后（`g_yghv_hvForceDevirtTouched` / `g_yghv_hvForceDevirtRounds` 定义区之后、`yghv_hv_register_vpd` 之前，`:1496-1501` 之间） | 新增 `static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;` + 注释。 |
| 2 | 同上 | 新函数 | `:8792` 之后（`yghv_hv_live_core_threads` 结束与 `:8794` `_IRQL_requires_max_` 之间） | 新增 `extern "C" ULONG yghv_hv_release_failed_load_residuals(UINT64 *VmcbSlotsCleared)`（§3.2(2)）。不放在 `Sv*` 命名下（避免成为门禁根/岛内）。 |
| 3 | 同上 | `SvVirtualizeAllProcessors` | `:9027-9030`（`Exit:` → `if (!NT_SUCCESS(status))` 开头） | 加 `g_yghv_hvFailedSharedVp = sharedVpData;`。 |
| 4 | 同上 | `SvVirtualizeAllProcessors` | `:9129-9136`（else 分支已有 free 后） | 加 `g_yghv_hvFailedSharedVp = nullptr;`。 |
| 5 | 同上 | `SvDevirtualizeAllProcessors` | `:8102-8106`（`else` 里两行 free 之后） | 加 `if (g_yghv_hvFailedSharedVp == sharedVpData) g_yghv_hvFailedSharedVp = nullptr;`。 |
| 6 | `YuanGuardHV/hv/main.c` | `yghv_entry_rollback` | `:5507` 与 `:5508` 之间（`svm_core_inited` 块结束后、`hide_inited` 块前） | 新增 `extern ULONG yghv_hv_release_failed_load_residuals(...)` 调用 + 两行 trace（§3.2(5)）。 |
| — | 不改 | `DriverUnload` | `main.c:4488`…（含 `:5222-5261`、`:5292-5298`） | 零改动。 |
| — | 不改 | `yghv_hv_free_residual_vpd` / `unregister_all_vpd` / `reap` / `live_core_threads` | `yghv_hv.cpp:3390-3417` / `:1545-1549` / `:8722-8792` | 零改动。 |
| — | 不改 | `yghv_hv_x64.asm`、`yghv_hv.hpp`、VPD/VMCB 结构、ARCH-02b 的 CR 解码/适配器（`yghv_hv.cpp:4680+`/`yghv_cr_decode.h`）、ARCH-02c 的 `g_yghv_hvTele` 槽宏/读写侧（`:1107-1183`、`:1486`、`:2521+` 等） | — | 零改动。 |

原型/可见性：`main.c` 用函数体内 `extern ULONG yghv_hv_release_failed_load_residuals(UINT64 *VmcbSlotsCleared);`（同文件既有风格），无需改头文件/ABI/导出表。`yghv_hv.cpp` 内 helper 调用 `yghv_hv_vpd_count`（`:2562` 定义在前）、`yghv_hv_free_residual_vpd`（`:3390`）、`SvFreeContiguousMemory`（`:3471`）、`SvFreePageAlingedPhysicalMemory`（`:3325`）、`yghv_trace_u64`（已在本文件使用）。`PSHARED_VIRTUAL_PROCESSOR_DATA` 已在 `:570-575` 定义。模板中 `_Out_opt_` 注解可照现有代码风格使用（文件内已有大量同款）。

## 5. 对现有正常路径零影响的论证

1. **控制流**：新增代码只在 `if (!NT_SUCCESS(status))`（Exit 失败块）和 `yghv_entry_rollback`（仅 DriverEntry → entry_failed 调用；成功加载不进入）内。正常加载 `status == STATUS_SUCCESS` → Exit 不进失败块、静态不变（NULL）、不调用 helper。
2. **正常卸载**：`DriverUnload` 不调用 helper；`yghv_hv_free_residual_vpd`/`unregister_all_vpd` 原调用点、参数、顺序、返回值全部不变。唯一改到共享路径的是 `SvDevirtualizeAllProcessors` free 分支多一条 `if (g_yghv_hvFailedSharedVp == sharedVpData) g_yghv_hvFailedSharedVp = nullptr;`：正常路径静态恒 NULL，`sharedVpData` 非空 → 条件恒假，无 free 变化、无 trace 变化、只有一次比较+不跳转分支。`invmrun != 0` 的 `kept` 分支不变。
3. **ABI/布局/热路径**：不新增/修改任何结构体字段、VMCB/VPD 布局、asm、IOCTL、导出签名；不改 `g_yghv_hvLiveVpd` 容量；不改 telemetry 槽/热路径计数器/宏；异步/回调/中断/DPC 路径零改动。新增静态 8 字节（BSS）对布局无影响（该符号不与 ABI 冻结对象相邻）。
4. **门禁影响（按当前解析器实测）**：当前 17 个 `^Sv` 根不含 `SvVirtualizeAllProcessors`（其定义前的 `_IRQL_requires_max_` 属性行被正则误当作函数名起始，实测 `defined=False`；这是既有门禁盲区，不在本项修改）；新 helper 名字不以 `Sv` 开头且只被 main.c 调用 → island 仍 140 functions / 17 roots / 57 doors；不改分配/写 API/IRQL 规则；`irql_contract`/`island_alloc`/`island_write`/`passive_api` 的计数不变（仍 PASS）。helper 里的 `ExFreePoolWithTag`（经 `SvFreePageAlingedPhysicalMemory`）/`MmFreeContiguousMemory` 不在 `island_alloc_check.ps1` 的 allocApis 表（该表只列 MmAllocate…/ExAllocate…/npt_alloc_table 等 alloc 与 split）；`unload_resource_check` 只看“存入模块级变量的、直接来自 MmAllocateContiguousMemory/ExAllocatePool* 字面调用的赋值”，新静态只接收局部 `sharedVpData` → 预计无 finding；实现后仍须实跑确认。`tu_export_check`：新函数被 `main.c` 使用，非“仅本文件使用却外部链接”，不触发。
5. **大小/性能**：正常加载/卸载路径没有新增执行语句（`SvDevirtualizeAllProcessors` 那条假分支成本可忽略）；失败路径只增加一次 O(64) 槽遍历与若干池释放。
6. **工作树/门禁预期**：源码改动后默认构建哈希必变（不再是 `78A080BF…`/335,744），这是预期的；在新镜像**完成独立干净重建 + 实机确认前**，不得把新哈希写入文档/升级 `device-current`。`docs_check` 的 image-hash 对照的是已部署件/声明，实现阶段重建后若尚未部署，按既有规则处理并如实记录。

## 6. 验证设计

### 6.1 离线模型（实现阶段新增，建议放 `work/m3f2/f2_residual_model.py`，不进源码树检查面；示例输出 `F2_RESIDUAL_MODEL pass=N fail=0`）

抽象状态：`shared_state ∈ {absent, owned_by_fail, freed}`；`vpd_registered`（0..64）；`threads_alive`（未 reap 的句柄数）；`ctx_live`；`stopped_count`；`inv_mrun`；`stash`。事件：`alloc_shared(ok/fail_msrpm/fail_shared)`、`create_threads(n)`、`thread_prepare(i)`（VPD register）、`thread_prepare_fail(i)`（自己的 VPD 先 unregister 再 free，计数不增）、`exit_fail(created)` → 分支 `created==0: free_all_else`、`stopped>=waitfor: devirt(ssvm cores)`、`else: defer`；`devirt(ssvm_cores)` 若 sharedVpData 返回且 invmrun==0 则 free shared/MSRPM 并清 stash；`reap(confirmed_k)`；`rollback`；`release_helper()`。必须覆盖并断言：

> **测试编号对齐（t62/F-11）**：以下设计早期清单 T1–T11 为实现前的抽象编号；**实际实现模型 `work/m3f2/f2_residual_model.py` 为 T1–T12**，编号以此为准（设计早期 T2 FI-1 → 模型 T6+T1；T4/T5 SSVM 变体 → 模型 T7；T6 FI-4 → 模型 T8；T7 真 defer → 模型 T2/T9；T8 幂等 → 模型 T5；T9 → 模型 T6；T10 → 模型 T3/T9；T11 错误闸门反例为设计可选、模型未单独实现，由 T9 真实闸门用例覆盖）。实际模型覆盖：
- T1 正常加载（created=12 → 12 VPD/12 slots、static NULL、helper 未调）→ 正常卸载（DriverUnload 既有路径不调 helper，static 始终 NULL）→ 事后假设调用 helper 0/0 no-op；另覆盖 FI-1 Exit else 释放清静态。
- T2 live!=0 拒绝 defer：返回 freed=0、slots_out=0（对应 C 入口置 0），不释放任何 VPD/slots/MSRPM/shared，静态保留，trace refused。
- T3 FI-2/FI-3（Exit 真分支，devirt 无 SSVM）：created=12 线程、注入核无 VPD → **vpd/slots=11（0xb）**；rollback reap→live=0→helper：freed=slots=0xb、msrpm=1、shared=1；trace 0xb。
- T4 释放顺序：11×VPD → MSRPM → shared（free log 精确顺序）。
- T5 幂等：第二次/再次调用 freed=0/slots=0、msrpm=0、shared=0、无新 free、trace 全 0。
- T6 FI-1（created==0）及 pre-entry：Exit else 已释放并清静态；helper 仍被调用、内存 no-op（0/0、无 free），打印全 0 trace。
- T7 FI-2/FI-3 真分支 + SSVM 变体：k=0/2/5/11 预释放 VPD（SSVM+invmrun==0 同时释放 shared/MSRPM、清静态）→ helper **before=freed=11-k、slots cleared=11**、msrpm=0/shared=0、无 shared double free；invmrun!=0 预释放 3 → devirt 保留 shared+静态，helper freed=8、**slots cleared=11**、msrpm=1/shared=1。
- T8 FI-4（Exit 假分支）：Exit 不释放；rollback reap 12/0 → helper freed=**0xb** + slots=0xb + msrpm=1 + shared=1；stopped_count 在 Exit 采样为 10（0xa）、全部线程结束后仅 11（0xb），达不到 waitFor=12 不影响（证明闸门不用 stopped）。
- T9 闸门只信 live handles 不信 stopped：stopped=2<6 但 rollback reap 后 live=0 → 释放；stopped=6>=6 但 handle 仍 live → 拒绝 0/0。
- T10 边界：无 MSRPM 时只释放 shared；零 VPD 时仍计数清除非零 VMCB slots。
- T11/T12 源码文本烟雾审计（`--source hv.cpp main.c`）：先剥注释与 `#if 0`；对 helper 起止锚点、拒绝块花括号范围、所有权/先清静态再 free、Exit 赋值、devirt free 分支判等清空、main.c rollback 函数体与调用顺序、DriverUnload 起止锚点做存在性/顺序断言，锚点缺失或调用被注释/`#if 0` 包裹即 fail（纯文本烟雾审计，不是编译执行证据、不证明不可绕过）。
- 可选 C 离线编译/host 小测：用 stub 分配器把 `yghv_hv_free_residual_vpd` 内的 `InterlockedExchangePointer`/`ExFreePool` 换桩，验证 helper 对 mock 表的两次调用计数。不要求上机。

### 6.2 静态门禁清单（实现后按现有命令全跑；下列为当前只读基线，供对照）

| 门禁 | 命令（workdir `D:/yuanguard`） | 当前基线（本轮只读实跑） | 实现后预期 |
|---|---|---|---|
| island_entry | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/island_entry_check.ps1` | `140 function(s) from 17 roots; 57 door(s) (baseline 42, budget 60)` PASS | 期望 140 funcs/17 roots/57 doors 不变（helper 非岛）；若未来解析器变化可能 +1..3，须实跑并审批，不得私自改预算（60，脚本 :30） |
| irql_contract | `…/irql_contract_check.ps1` | PASS（1035 parsed；143 island/17 roots；indirect none） | PASS 不变（helper 不调 KeAreAllApcsDisabled/阻塞 API） |
| island_alloc | `…/island_alloc_check.ps1` | PASS（0 of 88 alloc sites in island） | PASS 不变 |
| island_write | `…/island_write_check.ps1` | PASS（195 write sites inspected） | PASS 不变 |
| passive_api | `…/passive_api_check.ps1` | PASS（140 island / 778 from PASSIVE roots） | PASS 不变 |
| exit_rip | `…/exit_rip_contract.ps1` | PASS（38 cases / 13 groups） | 未改 VMEXIT 退出顺序/汇编 → 不变 PASS |
| source_citation | `…/source_citation_check.ps1` | 只扫描 `docs/*.md`（非递归）+ 根 `README.md`（脚本内 `$docsRoot`），不扫 `plans/`；本报告不产生其条目 | 实现不改 docs 则不变；若改 docs 行号同步后须 PASS |
| 其它静态 | `run_source_checks.ps1` 全部（teardown_pair/ownership、unload_resource、struct_layout、tu_export、eol_check、layer_dep 等） | 47 脚本 all PASS（t52 记录） | 全 PASS；重点看 `unload_resource_check`/`tu_export_check` 对新静态/新函数无 finding |
| 默认构建 | `logs/run_build729.ps1`（清空 YGHV*；206/coexist/gnpt） | 当前 `78A080BF…`/335,744（可复现） | `BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`；**新哈希**待独立干净重建后记录，不写旧值 |
| map | `run_map_checks.ps1` | PASS | PASS；新 helper 符号出现在 map；`g_yghv_hvFailedSharedVp` 在 BSS/data 段 8 字节 |
| 模型回归 | `python plans/architecture-improvement/m4/telemetry_model.py --source YuanGuardHV/hv/arch/yghv_hv.cpp`、`cr_decode_model_v2.py` 等 8 项 | 全 EXIT0 | 全 EXIT0；新增离线模型 EXIT0 |
| 产物 | `tools/verify_artifact.ps1`（不带 -DeployCheck） | 记录 image 哈希；部署另跑 -DeployCheck | 同既有流程；(只在明确确认后才部署) |

### 6.3 实机验收判据（需用户另行明确确认；本设计不执行）

**镜像准备（实现阶段）**：当前 `D:/yuanguard_fi/m3-fi2|fi3|fi4` 是旧基线源码（fi2 树 `yghv_hv.cpp 2C069A6E…`/9437 行），**不能用**；`run_fi_shadow_build.ps1` 会拒绝覆盖已存在影子树，且默认 `-ExpectedRealHash` 仍是旧的 `D49DA108…`。需从新树用同一脚本逻辑复制到**新影子基目录**（如 `D:/yuanguard_fi2/m3f2-fi2/3/4`）+ `YGHV_FAULT_INJECT_VARIANT=1, YGHV_FAULT_INJECT=2|3|4, YGHV_FAULT_INJECT_CORE=1, YGHV_BAREMETAL_STEP=206, YGHV_206B_COEXIST=1, YGHV_206B_GNPT=1` 构建（F3 校验：VARIANT=1 必须精确 1..4 且 206/COEXIST；NO_DEVICE 不可组合）。默认镜像与各 FI 变体的新哈希须分别记录；**每个变体只用于一次上机并恢复**。
**每场景步骤**：确认前服务 STOPPED、当前 boot/事件/dump 基线；备份现部署件；部署候选 → `sc start yghvpa` → 记录退出码/STATE/progress.log → 检查注册表 `DeviceName`、设备打开、系统 1001/6008、LastBootUpTime、Minidump → 恢复原部署 → `verify_artifact.ps1 -DeployCheck`。

**逐场景期望（在原有 M3 判据上新增 F2 断言）**：

| 场景 | 旧判据（保留） | 新增 F2 通过判据 |
|---|---|---|
| FI-2（core-fail） | 既有：barrier failed=1；pfail asked/stopped=c；Exit reap c/0；hv entry rc 0xc0000001；rollback reap 0/0 live=0；无 deferred | **k=0（既有 stub 无 SSVM）**：progress.log 出现 `pfail residual: vpd before=0xb`、`vpd freed=0xb`、`vmcb slots cleared=0xb`、`msrpm freed=0x1`、`shared freed=0x1`、`live core threads=0x0`；`entry rollback: residual vpd freed=0xb`、`entry rollback: residual slots cleared=0xb`；**无** `refused, live core threads`；无第二次非零 freed（方案 A 只调一次）；无新 1001/6008、boot 不变、无新 dump、无 deferred。**k>0（devirt SSVM 先释放 k 个 VPD）**：helper 入口表已少 k 个 → `vpd before=0xb-k`、`vpd freed=0xb-k`；SSVM 路径不清 `g_yghv_hvCoreVmcbPa[]`，helper `free_residual_vpd` 仍清全部原先非零槽 → `vmcb slots cleared=0xb`；若 devirt 已 free shared/MSRPM 则 `msrpm freed=0`/`shared freed=0`，否则为 1/1；`entry rollback: residual vpd freed=0xb-k`、`residual slots cleared=0xb`；不得硬编码 12/0xc |
| FI-3（barrier-timeout） | 既有：released idx=1；Exit reap c/0；entry rc 0xc00000b5；rollback 0/0 live=0 | 同 FI-2：k=0 时 vpd before=0xb、freed=0xb、slots cleared=0xb、msrpm=1、shared=1；entry rollback residual vpd freed=0xb / slots cleared=0xb；k>0 时 before=freed=0xb-k、slots cleared=0xb、msrpm/shared 按是否已释放；无新蓝屏 |
| FI-4（stop-ack-shortfall） | 既有：stopped=0xa、deferred=2、live core threads=c（句柄槽）；entry rc 前无 reap；rollback reap c/0；rollback live=0；无 rollback deferred | **rollback 阶段**出现 vpd before=0xb / freed=0xb / vmcb slots cleared=0xb / msrpm freed=1 / shared freed=1 / live core threads=0；`entry rollback: residual vpd freed=0xb`、`residual slots cleared=0xb`；无 `refused`；无 deferred；无新蓝屏 |
| FI-1（回归） | 既有：无 hv entry rc/barrier/pfail（旧的 `pfail:` 行不应出现） | helper 会运行并打印全 0 trace：`pfail residual: vpd before=0`、`vpd freed=0`、`vmcb slots cleared=0`、`msrpm freed=0`、`shared freed=0`、`live core threads=0` 及 `entry rollback: residual vpd freed=0` / `residual slots cleared=0`；**无非零 residual freed、无 `refused`、无 `pfail:` 旧行、无 double free/蓝屏**（见 F-04 澄清） |
| 正常路径（回归，可选但建议） | 正常 load RUNNING、barrier 全 ready、unload 读数与现在一致（vpd residual before=c freed=c slots c reason=0、live vpd at end=0 等） | 新增代码在正常加载/卸载不执行：日志无 `pfail residual:` 行；既有卸载读数逐项不变 |

- **可选幂等实机证据**：若采用 Variant B（Exit + rollback 两处调用），FI-2/FI-3 日志应看到 Exit 处第一次 freed=0xb/msrpm=1/shared=1，rollback 再打印 freed=0/slots=0/msrpm=0/shared=0——直接证明实机幂等；方案 A 下幂等只由离线模型 + 代码路径证明，若要在实机观测需临时宏在 rollback 第二次调用（不推荐为此改验收镜像）。
- 判定失败：出现任何新 1001/6008、boot 改变、新 Minidump、服务未回 STOPPED、`entry rollback: teardown deferred`、`refused, live core threads` 非零、或 FI-2/3/4 未出现预期读数（k=0：vpd before=0xb 且 freed=0xb、slots cleared=0xb；k>0：vpd before=0xb-k、freed=0xb-k、slots cleared=0xb；在既有 stub 无 SSVM 配置 k=0 下应 freed=slots=0xb，否则说明资源仍残留/UAF/double-free 风险未闭环）。**注意：不可用 0xc/12 判据——注入核 core index 1 跳过 `YghvHvVirtualizeC`（`:8510-8537`），只登记 11 个 VPD；用 0xc 会把正确实现误判 FAIL（F-01）；k>0 时也不能把 before 写成仍 0xb（F-09）。**
- **证据边界提醒**：既有 FI 实机日志中 `pfail: live core threads=0xc` 是句柄槽计数；`invmrun` 未在失败日志中打印；新镜像的新哈希、新读数均为预期，**本设计不代表已实现/已实机**。任何 `sc start/stop` 或部署都需用户另行确认；本设计只做只读。
- **补充（F-04）**：FI-1（entry-mid-fail）现在也会在 rollback 中调用 helper；helper 是内存 no-op（无 free、无 double free、无 shared 残留），但会发出 6 行全 0 `pfail residual:` 与 2 行 `entry rollback: residual ...` trace。旧判据“无 pfail”应理解为“无旧 `pfail:` 非零 deferred 行、无 refused、无非零 residual freed”；不要把它误读为 `pfail residual:` 零行。

## 7. 风险与限制（诚实清单）

1. **真 `liveNow != 0` 的 deferred retention**：rollback 在 `main.c:5454-5466` 提前 return → helper 永不调用；VPD/shared 保留为有意泄漏（与 M3 规则一致）。该分支仍无上机宏；只要核心线程可能活着，就**绝不**释放（线程活着时释放 VPD/共享池 → UAF/0xD1/0xCE）。
2. **释放后旧指针/悬挂引用**：本设计中所有释放都发生在 `live==0` 且 VPD 表原子清空、VMCB PA 槽清零、静态指针在 free 前清零之后；若未来有人在 helper 之后再次调用读 VPD 的 API（`kick_parked_cores`/`apply_extra_intercepts`/`force_devirtualize`/`vpd_cr3_sources`），它们看到全 NULL（`vpd_cr3_sources` 只在 vprobe，rollback 已先卸载）。`g_yghv_hvStormVp[]` 存的是指针值仅比较不解引用；`g_yghv_hvTele` 为静态槽计数非指针。**风险残留**：`g_yghv_hvCoreVmcbSet` 计数器不被 `free_residual_vpd` 递减（既有正常卸载同样如此，只影响诊断计数，不做语义改动）；`g_inVmrunCount` 若因 LeaveToHost 路径保持非零只是计数脏，不代表真实 VMRUN（I5）。
3. **`MSR_VM_HSAVE_PA` 窗口**：方案 A 在 `svm_core_cleanup()`（恢复 `old_hsave` 的 IPI）之后 free VPD，无窗口；若采用 Variant B（Exit 提前 free），直到 `svm_core_cleanup` 之前该 MSR 指向已释放页，虽然当时无线程在 VMRUN，仍是不应长期保留的状态 → 推荐 A。
4. **devirt 已 free shared 的二次释放风险**：靠 §3.2(4) 的判空清静态；若实现时漏掉这行，在“某核 devirt 应答 SSVM 且 invmrun==0”的配置下 rollback 会 double free shared/MSRPM（模型 T4 专门守）。必须在实现时加并复审。
5. **`SvDevirtualizeAllProcessors` 的既有 free 时机**：它在 Exit 真分支发生在 `yghv_hv_reap_core_threads()` 之前（既有代码）；若它释放了 shared/VPD，而某个线程尚未终止，则属既有行为（`invmrun==0` 守卫），本项**不改**该函数的调用顺序/条件，仅加静态清除。是否要在未来把它挪到 reap 之后，另立小项（会改变正常路径，不做）。
6. **S0 resume 失败路径（`SvPowerCallbackRoutine` `:9501`）**：方案 A 不覆盖（该调用没有 DriverEntry rollback）；共享块/VPD 仍残留（原有泄漏的窄分支，非本次 FI-2/3/4 场景）。可选 Variant B 可覆盖，但带来 §7.3 窗口 + 门的重新评估。
7. **相邻的 shared/MSRPM 正常卸载缺口**（§2.4）：按静态和正常卸载读数推断，正常卸载只通过 devirt 的 SSVM 分支释放 shared/MSRPM，实测 `vpd residual before=0xc` 表明该分支未走，故 shared/MSRPM 正常卸载也可能泄漏。**本设计不修改正常路径**；若后续统一回收（让 DriverUnload 也复用共享块回收），需单独设计/门禁/实机确认，不能顺手扩 scope。
8. **新 helper 被误用**：它只适用于“失败加载、所有核心线程已终止”的状态；名字与注释标明失败残置；`live==0` 自检防止在运行中误调（运行中 live>0 → 拒绝并 trace）。不要在 DriverUnload 中调用它来替代既有 `free_residual_vpd`（正常路径的语义不需要改动）。
9. **本次只读设计的证据边界**：行号基于当前 `yghv_hv.cpp` B7256A35…/9514 行；若实现前源码再变，所有锚点须重读对位（行号漂移是常态，符号名为准）。模型/门禁数字为设计预期或当前基线，不是实现后结果。`D:/yuanguard_fi` 的旧变体是旧源码构建，**不能**当作新代码实机验证。
10. **未建 `work/m3f2/backup/`**：本只读任务未做；实现阶段第一步应把 `YuanGuardHV/hv/arch/yghv_hv.cpp`、`YuanGuardHV/hv/main.c` 原样复制到 `work/m3f2/backup/yghv_hv.cpp.bak`、`main.c.bak`（记录 SHA-256 与行数；`.bak` 后缀避免 `source_citation_check` 同名备份干扰，见 HANDOFF 教训），并可选备份当前已部署镜像；回退 = 恢复两文件 + 重建（应回到当前基线哈希，若源码未改；部署回退另按既有镜像备份流程）。

## 8. 需补的离线模型 / 单元自检（清单）

- 上述 `work/m3f2/f2_residual_model.py`（T1–T11）。建议再做一个小的源码文本断言脚本（或模型内含 T12）：确认 (a) helper 在 `yghv_hv_free_residual_vpd` 调用前存在 live==0 返回路径；(b) 静态指针在 `SvFreePageAlingedPhysicalMemory(s)` 之前被置 NULL；(c) `SvDevirtualizeAllProcessors` free 分支含对静态指针的清除；(d) `main.c` 调用点位于 `liveNow != 0` 提前 return 之后且在 `yghv_trace_close()` 之前。
- 现有 8 模型全部回归（至少 `telemetry_model.py --source`、`cr_decode_model_v2.py`）；它们不应受新增代码影响。
- 可选 mock-C 小测（非必须）：验证 `yghv_hv_release_failed_load_residuals` 的返回值和重复调用计数（离线，用桩方法替换 Interlocked/ExFree）。
- 不在本设计内执行任何模型/构建。

## 9. 回退点

- 源码备份（实现阶段创建）：`work/m3f2/backup/yghv_hv.cpp.bak`（当前 `B7256A35…`/9514 行）、`work/m3f2/backup/main.c.bak`（当前 `A607EA3B…`/6340 行）；实现后对比 `git diff`（仅上述 6 个锚点/新增 helper）。`work/m3f2/` 当前不存在，需由实现者创建。
- 回退操作：恢复这两份 `.bak` → 清理 `YGHV*` 重建默认镜像应逐字节回到 `78A080BF…`/335,744（可复现基线；若该哈希在实现时已不是最新部署件，以 `work/` 中最近备份/实测为准）；若已部署新镜像，按既有 `work/device-*` 备份镜像流程恢复并重跑 `verify_artifact.ps1 -DeployCheck`、`docs_check.ps1`、`emit_current.ps1`。**本设计未做任何备份/构建/部署**。
- 镜像回退（若新镜像上机异常）：在用户确认的测试计划中使用既有备份件（例如 `work/m4-arch02c/backup/yghv_pa.34038BB4.backup.sys` 等历史件仅作参照；当前部署基线以 `work/device-arch02c/` 或实测 `C:/yghv_pa.sys` `78A080BF…` 为准；本设计不执行恢复）。

## 10. 明确不做项

1. 不改正常加载/正常卸载路径的任何行为、顺序、读数、计数语义、free 次数（`free_residual_vpd`/`unregister_all_vpd` 原调用点保持只有 `main.c:5246`/`:5295`）。
2. 不改 ABI/结构体/导出表/IOCTL/客户端/遥测槽/ARCH-02b（CR 解码与适配器）/ARCH-02c（每 VCPU 遥测）任何已实机通过的区域；不改 `yghv_hv_x64.asm`。
3. 不改 ARCH-02a/02b/02c、NPT/retire/reserve/registry、protect/guard/hide/bp 等无关模块；不修 §2.4 的相邻正常卸载 shared/MSRPM 缺口。
4. 不为真 `liveNow != 0` 分支提供上机宏或放宽 defer 规则；不在核心线程可能存活时释放任何内存。
5. 不修改检查器/预算（`island_entry_check.ps1` 预算 60 不动）、不 commit/push、不部署/不启动服务、不改 docs/HANDOFF/README/records（记录收口由后续记录任务负责）；实现阶段也不顺带改其他文件。
6. 本文件本身仅新增 `plans/architecture-improvement/reports/M3-F2-residual-cleanup-design.md`；未改任何源码/构建/部署/备份。

## 11. 修订记录（t61 / 复审 F-01/F-04 后）

- 2026-12-20：m3f2-review 复审 verdict=needs_revision（`M3-F2-residual-cleanup-review.md`），C 源码静态复审通过（不改 C）。F-01（High）修正 FI-2/FI-3/FI-4 的验收读数：注入核 core index 1 在 `yghv_hv.cpp:8510-8537` 的 `YGHV_FAULT_INJECT_CORE` 分支跳过 `YghvHvVirtualizeC`，不调用 `SvVirtualizeProcessor`/`SvPrepareForVirtualization`，故不分配/不登记 VPD、不写 `g_yghv_hvCoreVmcbPa[coreIdx]`；`created=0xc` 是线程数，实际 VPD 只在 VPD 分配 `:7249`、`yghv_hv_register_vpd` `:6631`、VMCB 槽 `:7167` 对其余 11 核登记。因此 FI-2/3/4 正确预期（k=0，既有 stub 无 SSVM）为 `vpd before=0xb`、`vpd freed=0xb`、`vmcb slots cleared=0xb`、`msrpm freed=0x1`、`shared freed=0x1`、`live core threads=0x0`；调用方 `entry rollback: residual vpd freed=0xb`、`entry rollback: residual slots cleared=0xb`。§1.5、§2.4、§3.3、§6.1、§6.3 及判定失败判据已同步；正常无注入时 12 核登记（0xc）不变，仅 FI-2/3/4 注入拓扑为 0xb。**（t62/F-09 修正：若 devirt 的 SSVM 分支预先释放 k 个 VPD，则 helper 入口 before=freed=0xb-k；slots cleared 仍=0xb（SSVM 路径不清 `CoreVmcbPa[]`），见 §11 t62 条。）**
- 2026-12-20：F-04 澄清 FI-1（entry-mid-fail）也会调用 helper：内存 no-op（Exit else 已释放 shared/MSRPM 并清静态，无 VPD），但会打印全 0 的 6 行 `pfail residual:` + 2 行 `entry rollback: residual ...` trace；旧判据“无 pfail”仅指无旧 `pfail:` 非零 deferred 行、无 refused、无非零 residual freed。
- F-02（模型保真度）、F-03（普通读写 NULL/直接扫数组/清静态时机，单线程 PASSIVE 下安全、未来加固）、F-05（helper 不在 17 root 岛门禁覆盖范围，人工核对仅 PASSIVE 安全调用）、F-06（S0 resume 失败不覆盖）的处置见 `M3-F2-residual-cleanup-review-response.md`；本修订仅改报告/模型/work 证据，未改 C 源码（yghv_hv.cpp 4675CFF8…/9593 行、main.c 8896A8CF…/6352 行）或镜像。
- **t62（二次复审 F-07..F-11 后，仅文档/模型；未改 C 源码/镜像）**：
  - **F-07（Medium，模型 slots oracle）**：t61 模型 `_unregister_free_one_vpd` 错把 SSVM 核的 `g_yghv_hvCoreVmcbPa[]` 槽提前清 0；C 的 `SvDevirtualizeProcessor` 只 `yghv_hv_unregister_vpd`+`SvFreePageAlingedPhysicalMemory`（`yghv_hv.cpp:8045-8046`），不清该数组；只有 `free_residual_vpd`（`:3415`）清所有原先非零槽。故 k>0 时 **before=freed=0xb-k、slots cleared 仍=0xb**（k=0 时 before=freed=slots=0xb）。t62 已修模型并改 §3.3/§6.3/§11 及实现/回应报告措辞。
  - **F-08（Low，文本审计 fail-open）**：模型 `audit_sources` 已改为先剥注释与 `#if 0`，并对 helper 起止锚点、拒绝块花括号范围、所有权/先清静态再 free、Exit 赋值、devirt free 分支判等清空、main.c rollback 函数体与调用顺序、DriverUnload 起止锚点做存在性断言，缺失/注释化/`#if 0` 即 fail；仍明确为文本烟雾审计，不是编译执行证据。
  - **F-09（Low，条件性 before）**：§3.3/§6.3/§11 已改为 k>0 时 before=0xb-k、freed=0xb-k、slots cleared=0xb；k=0 主判据 0xb 不变。
  - **F-10（Low，C 注释原文保留）**：§3.2 模板与 `main.c:5508-5519` 注释中的 "Idempotent; no-op for FI-1" 为实装原文保留（本次不改 C）；FI-1 内存语义 no-op、仍打印全 0 residual trace，判据以 §6.3/§11 为准。
  - **F-11（Info，测试编号/基线标注/恒真断言）**：§6.1 增补测试编号对齐（设计早期 T1–T11 → 实现模型 T1–T12 映射与实际覆盖）；§0/§4 标注为设计前基线（哈希/行号为历史，当前以实读/实现报告为准）；模型 `normal_unload` 的 `or True` 恒真断言删除，改为 reap 后真实断言 `live_threads()==0`。
  - 处置明细见 `M3-F2-residual-cleanup-rereview-response.md`；t62 仅改报告/模型/work 证据，未改 C 源码或镜像。

