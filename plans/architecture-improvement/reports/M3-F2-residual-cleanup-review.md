# M3 F2 独立只读复审：失败加载 Exit 残留清理（Variant A rollback-only）

- 日期：2026-12-20（Asia/Shanghai）
- 复审角色：`m3f2-review`（独立只读；**未改源码/构建脚本/部署/服务状态/备份，未执行构建或 sc start/stop**；本轮只写本文件）
- 复审对象：`YuanGuardHV/hv/arch/yghv_hv.cpp`、`YuanGuardHV/hv/main.c` 的 F2 改动；对照设计、实现报告、`work/m3f2/f2_residual_model.py`、既有门禁/构建日志与既有 M3 实机日志。

## 结论（verdict）

**`needs_revision`** —— **C 源码的 F2 改动本身静态复审通过**：所有权移交、释放顺序、幂等、活跃线程闸门、rollback 调用位置与正常路径零影响均成立，未发现需要修改 C 源码的 double-free / use-after-free / 误释放缺陷。

但**验证契约与离线模型有实质偏差，必须先修订后才能作为新 FI 镜像的实机验收依据**：

1. **F-01（High）**：设计 §1.5 / §3.3 / §6.3 对 FI-2 / FI-3 / FI-4 预期 `vpd before=0xc`、`vpd freed=0xc`、`entry rollback: residual vpd freed=0xc` 是**错的**。被迫故障注入的核在 `YghvHvCoreThread` 内跳过 `YghvHvVirtualizeC`（`yghv_hv.cpp:8510-8537`），从未分配/登记 VPD，也未写它的 `CoreVmcbPa` 槽；12 个线程中只有其余 **11 核**进入 `SvVirtualizeProcessor`→`SvPrepareForVirtualization`。正确预期应为 **`vpd before=0xb`、`vpd freed=0xb`、`vmcb slots cleared=0xb`、`msrpm freed=1`、`shared freed=1`、`live core threads=0`**，调用方 **`entry rollback: residual vpd freed=0xb`、`residual slots cleared=0xb`**（在既有实测“无核应答 SSVM”的配置下；若 devirt 的 SSVM 分支先释放了部分 VPD，则 freed 为 `0xb - k`，slots 仍对应实际非零槽）。按现在文档的 0xc 判据，正确实现会被误判 FAIL。**不需要改 C 代码；需要修正设计/验收文档的读数，且模型不得硬编码 12。**
2. **F-02（Medium）**：`work/m3f2/f2_residual_model.py` 在 FI-2/3/4 场景（T3/T7/T8）用 `alloc_vpds_and_threads(12)` / `alloc_vpds_and_threads(4)` 建模，把“创建的线程数”当成“VPD/slots 数”，断言 `freed=12 slots=12`，**正好掩盖了 F-01**；T1“正常路径 static 恒 NULL”只是在全新 `World` 上断言初值，属自证空转；T11 `--source` 只扫描 `yghv_hv.cpp`，未检查 `main.c` 调用点顺序，也未真正断言 helper 在 free **之前**把 `g_yghv_hvFailedSharedVp` 置 NULL（只查 `s = ...` 出现在 `SvFreeContiguousMemory` 之前），`devirt` 清指针只查两个字符串在文件任意位置存在。模型整体不是空转（确有状态迁移、顺序、二次调用和拒绝路径断言），但它是手写 Python 镜像，不是编译后 C 的行为证据，必须补强。

**说明**：F-01/F-02 是文档验收预期与离线模型保真度问题，不是 C 代码缺陷；在修正前，本报告不能把“验证通过”写成既成事实。新候选镜像也**未部署、未上机**（见 §7）。

## 0. 基线核对（只读实测）

| 文件 | 行数 | SHA-256 | 核对结果 |
|---|---:|---|---|
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-design.md` | 391 | `23792BFC3978D352793FA90BB3467180DA5A4646E188133083A969F5F0F35F2C` | 一致；设计已读全文 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-impl.md` | 66 | `54A269F4EF963C1EA292532BDAFE66E4EABFCF58051CB3B9CF3E3FE93CF1DC0B` | 复审期间生成（16:02:09），已读全文 |
| `YuanGuardHV/hv/arch/yghv_hv.cpp` | 9593 | `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA` | 与任务给定一致 |
| `work/m3f2/backup/yghv_hv.cpp.t58pre.bak` | 9514 | `B7256A358D12A44EB075FF54898C93AE2D0E0C7BD44893AEAC99F84577F63206` | 一致 |
| `YuanGuardHV/hv/main.c` | 6352 | `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574` | 一致 |
| `work/m3f2/backup/main.c.t58pre.bak` | 6340 | `A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477` | 一致 |
| `work/m3f2/f2_residual_model.py` | 280 | `8CF27669407E0354F5F98D5A32648CF5695042DB1FE3162D802F065965C3953E` | 一致；见 §5 重跑 |

- `git diff --no-index --numstat`（备份→当前）：`yghv_hv.cpp` **+79 / -0**，`main.c` **+12 / -0**；比对为纯新增，无删除/改写行（`Compare-Object` 同结果）。
- 源码 mtime：`yghv_hv.cpp` 15:51:39，`main.c` 15:51:47；均早于本轮门禁/构建日志与本次复审。
- 候选镜像 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：**338,304 字节**，SHA-256 **`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`**。
- 已部署 `C:/yghv_pa.sys`：**335,744 字节**，SHA-256 **`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`**（未变）；`sc.exe query yghvpa` → `STATE: 1 STOPPED`。**未部署。**

## 1. 所有权与幂等（核对通过）

- **静态指针**：`g_yghv_hvFailedSharedVp` 定义于 `yghv_hv.cpp:1498-1502`（`static PSHARED_VIRTUAL_PROCESSOR_DATA ... = nullptr`）。全仓 grep 其写入只有：初始化 NULL；`9107` 失败 Exit 赋值；`8115`（devirt 真 free 分支）、`9214`（`created==0` 既有 free 末尾）、`8844`（helper 取走所有权）三处置 NULL。`9107` 位于 `Exit:` 后 `if (!NT_SUCCESS(status))` 块内（`9103-9107`）；成功路径不经过该块，故正常加载成功后静态保持 NULL。
- **`created==0` 既有 free**：`9207-9215` 在 `sharedVpData != nullptr` 时先 `SvFreeContiguousMemory(MsrPermissionsMap)`、再 `SvFreePageAlingedPhysicalMemory(sharedVpData)`，随后 `9214` 置静态 NULL。若 `sharedVpData==nullptr`，`9107` 也只会把静态赋成 NULL。无遗留待释放指针。
- **devirt 真 free 分支**：`8107-8116` 在 `sharedVpData != nullptr && yghv_hv_invmrun_count()==0` 时释放 MSRPM/shared，然后 `if (g_yghv_hvFailedSharedVp == sharedVpData) g_yghv_hvFailedSharedVp = nullptr;`（`8114-8115`）。若 `invmrun != 0` 走 `8102-8106` 的 kept 日志分支，**不**清静态，留给之后 `live==0` 的 rollback 释放；不会丢所有权。
- **helper 的活跃线程自检**：`yghv_hv_release_failed_load_residuals`（`8814-8867`）在 `8827-8831` **直接扫描** `g_yghv_hvCoreThreads[0..SVM206_MAX_THREADS=64)`（非 NULL 计数），**不是**调用 `yghv_hv_live_core_threads()`（后者 `8791-8802` 是同一张表的同一判定，语义等价）；注释明确这是为了“no call”防未来调用方绕过规则。`live != 0` 时 `8834` 打印 `pfail residual: refused, live core threads` 并 `8835` 直接 `return 0`；此时尚未计 `before`、未取静态、未调 `free_residual_vpd`，`*VmcbSlotsCleared` 已在入口 `8821-8822` 置 0，静态指针/VPD 表/共享块全部保留（defer）。
- **与 main.c `liveNow==0` 闸门的关系**：`main.c:5442-5446` 先 `yghv_hv_reap_core_threads()` 再 `yghv_hv_live_core_threads()`；`5454-5466` 若 `liveNow != 0` 打印 `entry rollback: teardown deferred, core threads still alive`、关 trace、恢复 affinity 后**提前 return**，helper 不会到达。reaper 只有在 `KeWaitForSingleObject` 返回 `STATUS_SUCCESS`（线程已终止）时才 `ZwClose`、`g_yghv_hvCoreThreads[i]=nullptr`、清 active ctx、释放 ctx（`8751-8769`）；超时/失败走 `8771-8779` 保留 handle 与 ctx，所以 `live==0` 蕴含所有已创建核心线程对象已终止且句柄已清。helper 再扫同一张表（`8827-8831`）与 main.c 闸门使用同一事实；从 `liveNow==0` 到 helper 之间不存在再创建 hv 核心线程的代码。**闸门结论成立。**
- **幂等/各调用形态**：
  - **两次调用**：第一次 `yghv_hv_free_residual_vpd`（`3395-3422`）对 64 个 VPD 槽逐槽 `InterlockedExchangePointer(..., NULL)` 原子取走并释放，同时清零 64 个 `g_yghv_hvCoreVmcbPa[]` 非零槽；随后把静态 `s` 取走并把静态置 NULL（`8843-8845`）再释放 MSRPM/shared。第二次调用 `live==0`、`before=0`、`freed=0`、`slots=0`、`s==NULL` → 不 free 任何东西，返回 0，打印全 0 读数。安全。
  - **正常卸载后调用**：成功加载路径不给静态赋值，静态恒 NULL；正常卸载 `DriverUnload` 不调用 helper（全仓 helper 调用点仅 `main.c:5516`，且 `yghv_entry_rollback` 的唯一调用者是 `entry_failed` 标签 `main.c:6349-6351`）。若假设性调用 helper：线程已在 DriverUnload 被 reap（`live==0`），VPD 表已空、静态 NULL → 全 0 no-op，不会读已释放的 shared。
  - **成功加载路径调用**：`YghvHvEntry` 成功后静态仍 NULL，核心线程仍存活，`live != 0` → helper 拒绝并返回 0，不会错误释放 VPD；正常代码路径不调用它。
  - **正常路径下 VPD 表已清空但静态非 NULL 的假想状态**：只可能来自文档已列的限制路径（S0 resume 失败后静态保留指向未释放的块）；normal unload 从不调用 helper，不会解引用已释放 shared；若将来在该状态调用 helper 且 `live==0`，它读到的 `s` 是仍然有效的残留块（从未被 free），释放它是正确行为，不是 UAF。
- **低级别注意（F-03）**：shared 所有权交接是**普通读 + 普通写 NULL**（`8843-8844`），**不是** `InterlockedExchangePointer`；VPD 表才是原子取走。当前 helper 只在 PASSIVE、单线程 rollback 中调用，且失败时 power callback 已在 `YghvHvEntry` 返回前注销（`9315-9318`）、核心线程均已终止，因此当前实现无并发竞争；只是若未来增加并发调用者，建议改原子交换（见 F-03）。

## 2. 释放顺序与正确性（核对通过）

helper 实际顺序（`8814-8867`）：

1. 活跃线程闸门 `8827-8836`（不通过则返回，不释放任何内存）；
2. `before = yghv_hv_vpd_count()`（`8838`，已存在 `2567-2577`，只读表）；
3. `freed = (ULONG)yghv_hv_free_residual_vpd(&slots)`（`8839`）：对 64 个 VPD 槽原子取走并 `SvFreePageAlingedPhysicalMemory(v)`（VPD 含 24KB host stack + 3 页 VMCB/HostStateArea，整块一次 free）；同趟对 64 个 `g_yghv_hvCoreVmcbPa[]` 清零并计非零槽（`3401-3421`）；
4. `s = g_yghv_hvFailedSharedVp; g_yghv_hvFailedSharedVp = nullptr;`（`8843-8844`，先取走并清静态）；
5. `if (s != nullptr)`：先 `if (s->MsrPermissionsMap != nullptr) SvFreeContiguousMemory(s->MsrPermissionsMap); s->MsrPermissionsMap = nullptr; msrpmFreed=1;`（`8847-8852`）；再 `SvFreePageAlingedPhysicalMemory(s); sharedFreed=1;`（`8853-8854`）；
6. 打印 `pfail residual:` 读数（`8857-8862`），写回出参 `slots`（`8864-8865`），返回 `freed`。

顺序 = **活线程闸门 → (可选) VPD 全释放 + VMCB PA 槽清零 → MSRPM → shared 块**，满足“VPD 先于 shared/MSRPM、MSRPM 先于 shared”。

**签名/参数/返回类型核对**：

- `yghv_hv_free_residual_vpd`：`extern "C" int yghv_hv_free_residual_vpd(_Out_opt_ UINT64 *VmcbSlotsCleared)`（`3395`，既有未改）。helper 局部 `ULONG freed` 接收显式强转 `(ULONG)`（`8818/8839`），实际范围 0..64。
- `SvFreeContiguousMemory(PVOID BaseAddress)`：`static VOID`（`3472-3481`）→ `MmFreeContiguousMemory(BaseAddress)`；MSRPM 由 `SvAllocateContiguousMemory`（内部 `MmAllocateContiguousNodeMemory`，`3444-3464`）分配于 `8923-8924`；`MsrPermissionsMap` 字段为 `PVOID`（结构 `570-575`，字段 `572`）。free 函数与分配来源匹配。
- `SvFreePageAlingedPhysicalMemory(PVOID BaseAddress)`：`static VOID`（`3326-3349`）；空指针直接返回，取 `((PVOID*)BaseAddress)[-1]` 的 raw 指针后 `ExFreePoolWithTag(raw, 'MVSS')`。shared 由 `SvAllocatePageAlingedPhysicalMemory(sizeof(SHARED_VIRTUAL_PROCESSOR_DATA))`（`8911-8912`）分配；VPD 由同一分配器分配（`7248-7255`）。匹配。
- `SvDevirtualizeAllProcessors` 既有 free 写法（`8109-8110`）同样 `SvFreeContiguousMemory(sharedVpData->MsrPermissionsMap); SvFreePageAlingedPhysicalMemory(sharedVpData);`，helper 沿用同一对原语；`created==0` 既有分支（`9209-9213`）亦同。

**double-free / UAF 排查**：

- **devirt 已 free shared 后**：`8114-8115` 指针判等清静态；之后 helper `s==NULL`，跳过 4-5，只释放残余 VPD（可能部分核已在 `SvDevirtualizeProcessor` 的 `yghv_hv_unregister_vpd(vpData); SvFreePageAlingedPhysicalMemory(vpData)`（`8040-8046`）中自清自释，表里不再有它们）。**无 shared/MSRPM 二次释放**。
- **`created==0` 分支**：已 free shared/MSRPM 并清静态（`9207-9215`），且此时未创建任何核心线程、无 VPD 登记；helper 释放计数全 0。无二次 free。
- **VPD 表二次 free**：`free_residual_vpd` 逐槽原子交换取走（`3403-3406`）；`SvVirtualizeProcessor` 失败退出先 `yghv_hv_unregister_vpd(vpData)` 再 free 并清自己的 VMCB 槽（`7432-7488`；`unregister_vpd` 对匹配槽逐个原子置 NULL，`1521-1528`）；`SvDevirtualizeProcessor` 同样先 unregister 再 free（`8045-8046`）。不存在的/已清槽为 NULL，跳过。
- **释放后引用**：`live==0` 说明全部核心线程终止且句柄已关；`g_yghv_hvCoreCtx/CoreActiveCtx` 在 reaper 中同步清空/释放（`8754-8768`）；power callback 已在 `YghvHvEntry` 失败时 `ExUnregisterCallback`（`9315-9318`）；控制设备在 rollback 第 1 步清理（`main.c:5413-5416`），vprobe 已 unload（`5424`）；`g_yghv_hvStormVp[]` 只存指针值做比较、不解引用（设计 §2.1 已核对）；遥测槽为静态计数非指针。helper 之后 rollback 只剩 hide/teardown/trace_close/affinity 还原（`main.c:5520-5537`），不读 VPD/shared。`g_yghv_hvLiveVpd[]` 已全 NULL、`g_yghv_hvCoreVmcbPa[]` 已全 0，任何后续读表者（如 `force_devirtualize`）只会看到空表/零槽。
- **`MSR_VM_HSAVE_PA` 顺序**：`SvPrepareForVirtualization` 把每核 MSR 指向 VPD 内 HostStateArea（`yghv_hv.cpp:7180-7185`）；`svm_core_cleanup()` 的 `KeIpiGenericCall(svm_core_ipi_cleanup, 0)` 把各核 MSR 恢复为 `old_hsave`（`yghv_core.c:710-729`，注释明确要求 free VPD 前恢复）。helper 位于 `svm_core_cleanup` 之后（`main.c:5504-5507` 先，`5513-5519` 后），**无 HSAVE 指向已释放 VPD 窗口**。
- **`created>0` 但 devirt 在 reap 前释放 shared 的既有窗口**：设计 §7.5 已列为既有行为（本项不改其调用顺序）；新增判等清零只防止之后 rollback 二次释放，不放大也不修复该既有窗口。
- **`g_yghv_hvCoreVmcbSet` 计数**：`free_residual_vpd` 清槽但未递减该既有计数（设计 §7.2 已列，既有正常卸载同形）；仅影响诊断，不参与本 helper 闸门/释放。
- **S0 resume 失败**：`SvPowerCallbackRoutine` 在 `yghv_hv.cpp:9580` 调 `SvVirtualizeAllProcessors`；失败时静态会被赋值，但该路径无 DriverEntry rollback，helper 不会被调用（设计 §7.6 已列限制）。不会造成 double-free；仅残留泄漏。

## 3. main.c `yghv_entry_rollback` 调用点（核对通过）

- 调用点在 `main.c:5508-5519`：位于 `5504-5507` 的 `if (g_entry_ledger.svm_core_inited) { svm_core_cleanup(); ... }` 块**之后**、`5520-5528` 的 `hide_inited` 块**之前**，仍在 step 3 块内；`5530-5533` `yghv_trace_close()` **之前**。
- 位于 `5454-5466` `liveNow != 0` 提前 `return` **之后**：真驻留 defer 路径不会执行到 helper。
- **只由失败加载路径到达**：`yghv_entry_rollback` 的唯一调用者是 `main.c:6349-6351` 的 `entry_failed: yghv_entry_rollback(d); return sv;`。COEXIST 默认路径在 `YghvHvEntry` 成功后直接 `return STATUS_SUCCESS`（`6051-6060`，其中 `6053-6055` 仅 `if (sv) goto entry_failed`；`6058` 重装 DriverUnload；`6060` 返回），后续失败 goto 只属于非 COEXIST 构建。`DriverUnload` 不调用 `yghv_entry_rollback`，也不调用 helper（helper 唯一调用点 `5516`）。因此**正常卸载路径不会触发 helper 造成 double-free**。
- **FI-1（entry-mid-fail，位于 `6041-6048`）**：在 `YghvHvEntry` 之前 goto `entry_failed`；rollback 到达 helper 时 `reaper` 0/0、`liveNow=0`，VPD 表空、静态 NULL、shared 未分配 → helper 只打印全 0 读数（`vpd before=0, vpd freed=0, vmcb slots cleared=0, msrpm freed=0, shared freed=0, live core threads=0`）和调用方两行 0；无 free、无 double-free。**注意它并非“无任何副作用”**：会新增 8 行零值 trace（见 F-04），但内存语义是 no-op，符合设计 §6.3 “不出现非零 residual freed”。
- **trace 格式/门禁/退出码**：使用既有 `yghv_trace_u64`（`main.c:448-465`，`label=0x%016llx` 十六进制 16 位）。新增标签长度均小于 `max_label=44`（最长 `pfail residual: refused, live core threads` 42），不会被截断、不会缓冲区溢出。新增行前缀 `pfail residual:` 与既有 `pfail:` 区分；`entry rollback: residual vpd freed` / `residual slots cleared` 与既有 `entry rollback: core threads reaped` / `live core threads` 不冲突。rollback 返回类型 void，DriverEntry 返回的 `sv`（`6351`）未被 helper 修改；trace 只写日志，不改变退出码/服务状态判定。

## 4. 正常路径、ABI 与静态门禁（核对通过，带覆盖说明）

- **成功加载 + 正常卸载**：成功路径不进入失败 Exit 块，静态指针恒 NULL；`SvDevirtualizeAllProcessors` 仅在既有 free 分支多执行一次指针比较（`8114`），当静态 NULL 时条件恒假，free 次数/顺序/返回值、`kept` 分支均不变。新增 helper 不由 DriverUnload 调用，正常卸载既有 `yghv_hv_free_residual_vpd`（`main.c:5246`）/`yghv_hv_unregister_all_vpd`（`5295`）调用点、参数、顺序、返回值均未改。
- **ABI/布局/统计**：未改任何结构体字段、VPD/VMCB/shared 布局、asm、IOCTL、遥测槽/热路径计数器；新增仅 1 个文件静态 8 字节指针（map 中 `g_yghv_hvFailedSharedVp` 在 `0003:` 数据/BSS 段）与 1 个 `extern "C" ULONG` 新导出符号（map `0001:00043430 yghv_hv_release_failed_load_residuals`），不改既有导出/ABI。候选镜像较基线 335,744→338,304 字节（+2,560）为新增代码/ unwind 等正常增量。
- **静态门禁日志（`work/m3f2/final-*.ps1.log`，均为修改后源码对应时点 16:00:52–16:01:16）**：
  - `island_entry_check`：`140 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)` **PASS**（与基线一致，无新 door）；
  - `irql_contract_check`：`functions parsed: 1035`、`island set: 143 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`、`indirect calls on island paths: none` **PASS**；
  - `island_alloc_check`：`0 of 88 allocation call site(s) inside the island; 140 function(s) in island set` **PASS**；
  - `island_write_check`：`195 write-API call site(s) inspected, none reachable` **PASS**；
  - `passive_api_check`：`11 call site(s) ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (140 function(s) in the island set, 778 from the PASSIVE roots)` **PASS**；
  - `eol_check`：215 files scanned, 0 mixed **PASS**；`exit_rip_contract`：38 cases / 13 groups **PASS**；`source_citation`（构建内）：133 citations / 132 resolved / 1 `[HIST]` / 32 fenced **PASS**；
  - 构建内 `unload_resource_check`：16 allocation sites，全部有 DriverUnload 释放或 declared keep（2 kept）**PASS**；`tu_export_check`：PASS；`docs_check` 两遍 PASS；`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`。
- **覆盖盲区（F-05）**：`SvVirtualizeAllProcessors` / `SvDevirtualizeAllProcessors` 因定义前 `_IRQL_requires_max_` 等属性行被现有解析器误当函数名起头，不在 `^Sv` 17 根岛集合（设计 §3.5/§5.4 已记录）；新 helper 名不以 `Sv` 开头且只被 `main.c` 非岛 rollback 调用，因此 `island_entry / island_alloc / island_write / passive_api / irql` **均不检查 helper 函数体**，上述 PASS 数字不变**不等于**这些门禁覆盖了 helper。人工逐调用核对（`yghv_hv.cpp:8814-8867`）：仅调用 `yghv_trace_u64`（既有，`main.c:448-465`，`ZwWriteFile/ZwFlushBuffersFile`，rollback/既有代码大量在 PASSIVE 调用）、`yghv_hv_vpd_count`（`2567-2577`，纯表扫描）、`yghv_hv_free_residual_vpd`（`3395-3422`，InterlockedExchange + `SvFreePageAlingedPhysicalMemory`→`ExFreePoolWithTag`）、`SvFreeContiguousMemory`（`3476-3481`→`MmFreeContiguousMemory`）；**没有** `KeGetCurrentProcessorNumber`、没有 APC/IRQL 阻塞类调用、没有分配。调用点在 DriverEntry 失败 rollback（PASSIVE）。当前安全；只是门禁不能自动证明，属于设计已接受的解析器现状。

## 5. `f2_residual_model.py` 断言核对（需修订）

**独立重跑（只读，`python -B` 不写 pyc）**：

- `python -B work/m3f2/f2_residual_model.py --source YuanGuardHV/hv/arch/yghv_hv.cpp` → **`F2_RESIDUAL_MODEL pass=43 fail=0`**，exit 0；
- `python -B work/m3f2/f2_residual_model.py` → **`F2_RESIDUAL_MODEL pass=36 fail=0`**，exit 0；与 `work/m3f2/f2_residual_model_output.txt` / `f2_residual_model_source_output.txt` 一致。

**T1–T11 覆盖情况（按实现自身编号）**：

| 模型测试 | 覆盖内容 | 核对意见 |
|---|---|---|
| T1（`138-152`） | FI-1 `created==0` 释放并清静态；FI-2 真分支保留静态；正常路径静态 NULL + helper no-op | FI-1/FI-2 部分有效；**“正常路径”只是新建 `World()` 的初值断言 + 直接调 helper，未建模成功加载/正常卸载事件，属自证空转**。 |
| T2（`154-164`） | `live!=0` 拒绝：返回 0、无 free、静态/VPD/slots/MSRPM/shared 全保留、trace refusal | 有效；但模型返回值 `(0, None)` 与真实 C 把 `*VmcbSlotsCleared=0` 不同（见下）。 |
| T3（`166-175`） | `live==0` 全释放 12 VPD/slots/MSRPM/shared + trace 读数 | 迁移逻辑有效；**用 12 VPD 代表 FI-2/3，实际只有 11**（F-01/F-02）。 |
| T4（`177-181`） | free log 顺序 VPD×12→MSRPM→shared | 顺序断言有效；同样基于 12 VPD 场景。 |
| T5（`183-188`） | 二次调用返回 0/0、无新 free、trace 全 0 | 有效（模型层幂等）。 |
| T6（`190-199`） | FI-1 `created==0` Exit 释放后 helper no-op；pre-entry helper no-op | 有效（模型层无 double free）。 |
| T7（`201-221`） | FI-2/3 真分支 reap 后 helper 全释放；devirt SSVM+invmrun==0 消耗 shared 清静态、helper 仅释放 VPD；invmrun!=0 保留 shared 后由 helper 释放 | 分支逻辑覆盖好；**仍以 4/12 VPD 对应创建线程数，未建模故障核无 VPD**。 |
| T8（`223-236`） | FI-4 假分支 defer、线程 owned 时拒绝、rollback reap 后 `stopped=11 != created` 仍释放 12 VPD/slots/MSRPM/shared | 闸门思想有效；**同样 12 VPD，且实际 FI-4 故障核不分配 VPD**。 |
| T9（`238-250`） | 闸门看 live handles 不看 stopped：stopped=2<6 但 live=0 释放；stopped=6>=6 但 live>0 拒绝 | 有效（第二例手工设 `failed_shared`，不是真实 Exit 路径，但 helper 拒绝行为验证到位）。 |
| T10（`252-262`） | MSRPM NULL 仍释放 shared；重复 no-op；0 VPD 时仍清/计非零 VMCB slots | 有效（模型层边界）。 |
| T11（`264-275`） | `--source` 文本审计 7 项（`g_yghv_hv.cpp`） | **弱**：见下。 |

**模型具体问题/F-02**：

1. **VPD 数=线程数**：`alloc_vpds_and_threads(n)`（`38-47`）同时建 n 个 VPD、n 个线程；T3/T7/T8 对 FI-2/3/4 用 `n=12`/`4`。真实 FI-2/3/4：`created=12` 线程，但 `YGHV_FAULT_INJECT_CORE` 核跳过 `YghvHvVirtualizeC`，只有其余 11 核分配 VPD/写 slots。**模型无法发现验收预期的 0xc/0xb 错误**，应参数化 (`created_threads=12`, `vpd_count=11`, `slots=11`；SSVM 预释放 k 个时 `vpd=11-k`) 并重新断言 trace `vpd before=0xb`、`vpd freed=0xb`、`slots=0xb`。
2. **拒绝路径出参不一致**：模型 `release_failed_load_residuals`（`72-77`）在 `live!=0` 返回 `(0, None)`；真实 C 在 `8821-8822` 已把 `*VmcbSlotsCleared=0`，返回 0。实现报告 §3 写“slots 出参保持 0”，但模型断言的是 `slots is None`（`161/230/250`）。应让模型返回/断言 0（或显式注明模型 None 只是抽象），避免报告与模型不一致。
3. **T11 文本断言**：
   - 只检查 `src.count('static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;') == 1`；
   - “refusal before VPD free” 只比较 `pfail residual: refused...` 与 `freed  = (ULONG)yghv_hv_free_residual_vpd` 的 `find` 下标（`270`），不检查前面是否真在 `if (live != 0)` 分支/是否 return；若只把字符串移到注释也可能误过；
   - “takes ownership before free”（`271`）只查 `s = g_yghv_hvFailedSharedVp;` 出现在 `SvFreeContiguousMemory` 之前，**没有断言 `g_yghv_hvFailedSharedVp = nullptr;` 在 free 之前**（真实实现确实在 `8844`，但模型没有守）；
   - “devirt pointer equality clear present”（`274`）只查两个字符串在全文存在，不查是否在 `8114-8115` 的 free 分支内；
   - **完全没有审计 `main.c`**：没有验证唯一调用点在 `liveNow != 0` 提前 return 之后、`svm_core_cleanup` 之后、`yghv_trace_close` 之前，也没有 `extern` 原型匹配检查（设计 §8 建议的 T12 未实现）。
4. **是手写镜像而非 C 执行**：Python `World` 把期望的 free 逻辑直接编码后自测；未链接/调用 `work/m3f2/yghv_hv.msvc.obj`，无法捕捉 C 中的顺序错、漏清、错误指针等（只靠 T11 的有限文本钩子）。作为设计规格/回归自测有价值（确实断言了状态、顺序、幂等、拒绝），但不能替代新镜像的实机验证，也不足以单独为 F-01 的验收预期背书。

## 6. FI-2/3/4 的 rollback 时 `live==0` 风险核对（以及 F-01 的实机数值）

- **FI-2（core-fail）**：注入核在 `YghvHvCoreThread` 内直接 `ctx->Status=STATUS_UNSUCCESSFUL; State=FAILED`（`8513-8515`），父线程 barrier 见 failed → `status` 非成功 → `goto Exit`（`9073-9083`）；Exit `created=12 != 0`，stop-request + 等待 stopped，prior log `stoppedNow=0xc >= waitFor=0xc` → 真分支 `SvDevirtualizeAllProcessors(); yghv_hv_reap_core_threads();`（`9179-9183`）。prior log：`threads reaped=0xc/unreaped=0`，rollback `0/0 live=0`。rollback helper 运行。
- **FI-3（barrier-timeout）**：注入核在 `8521-8527` 等 stop 后设 FAILED 并继续到 `8683` 递增 stopped（FI!=4）；父线程 barrier 超时 `status=STATUS_IO_TIMEOUT` → Exit；prior log stopped=0xc → 真分支 devirt+reap 0xc/0，rollback 0/0 live=0。helper 运行。
- **FI-4（stop-ack-shortfall）**：注入核 `8529-8532` 设 FAILED，`8680-8683` 对注入核跳过 `g_yghv_hvCoresExitedAsm` 自增；Exit prior log `cores reported stopped=0xa`（设计写“停留在 created-1=0xb”：Exit 采样时为 0xa，全部线程结束后最终为 0xb；不影响结论）< waitFor=0xc → 假分支只打印 `pfail: not all stopped, teardown deferred` / `live core threads=0xc`（字面上是句柄槽计数，不是活线程数），不 devirt、不 reap、不释放（`9184-9197`）。rollback 的 reaper 对 12 个句柄逐个等待，prior log `threads reaped=0xc / unreaped=0x0`、`live core threads=0x0`，所以 helper 运行。
- **若某个线程在 rollback 仍真活着**：reaper 1s 等待超时 → `unreaped++`，不关句柄、不清 `g_yghv_hvCoreThreads[i]`（`8771-8779`）→ `liveNow != 0` → `main.c:5454-5466` 打印 `entry rollback: teardown deferred, core threads still alive`、关 trace、还原 affinity 后返回；**helper 不调用**，不会打印 `residual vpd freed` 非零，也不会释放任何 VPD/shared/MSRPM。达到设计“保守 defer”规则。
- **若 helper 自己遇到 live!=0**（当前 main.c 闸门之后不可达；仅未来其他调用者或理论竞态）：helper 打印 `pfail residual: refused, live core threads=N` 并返回 0；调用方接着打印 `entry rollback: residual vpd freed=0x0` / `residual slots cleared=0x0`（数值真实：没释放任何块，不会误报 freed>0），但**不会**打印 main.c 的 `teardown deferred...` 文本，且 rollback 会继续走余下 hide/trace_close（内存保持保留）。若未来要支持这种调用，建议调用方以返回/独立状态区分“拒绝”与“成功释放 0”，并在拒绝时不继续后续 teardown。当前 main.c 因 `liveNow==0` 先行检查且同一张表无新线程创建，实际不可达。
- **重要数值（F-01）**：三个既有 FI 日志（fi2/fi3/fi4）每个都有 `hv core barrier: created=0xc`，且 `hv core thread returned: status=` 行共 12 条，其中 **11 条 `status=0x0`**、1 条 `status=0xc0000001`（注入核）。只有进入 `YghvHvVirtualizeC` 的核才执行 `SvVirtualizeProcessor`：分配 VPD（`7248-7255`）→ `SvPrepareForVirtualization`（`7359`）→ `yghv_hv_register_vpd`（`6631`）+ 写 `g_yghv_hvCoreVmcbPa[coreIdx]`（`7163-7170`）。**所以 FI-2/3/4 实际登记的 VPD=11、非零 VMCB PA 槽=11**；`created==12` 只是线程数。正确的新增读数（既有 stub 无 SSVM 应答时）：`pfail residual: vpd before=0xb`、`vpd freed=0xb`、`vmcb slots cleared=0xb`、`msrpm freed=0x1`、`shared freed=0x1`、`live core threads=0x0`；随后 `entry rollback: residual vpd freed=0xb`、`entry rollback: residual slots cleared=0xb`。若 devirt SSVM 路径先释放了 k 个 VPD，则 freed=`0xb-k`、slots 仍为实际清除非零槽数。
- **真实 `liveNow != 0` 风险**：按设计，该分支无上机宏、不释放任何东西；本轮源码核对确认 `5454-5466` 提前 return 在 helper 前，保留 VPD/shared/ctx/句柄。限制（有意泄漏）与 §7.1/§7.8 一致。

## 7. 构建与部署证据（只读复核）

- `work/m3f2/build_729_final.log`（36,732 B，SHA-256 `20E545A514ABEED2528901E7FD5D68574F45F70FDEEBF5EA444A58FA2C6774D1`，16:00:38）：`BUILD_ID=20261220_155617`，`BUILD_EXIT=0`，`[YuanGuardHV] Build SUCCESS`，`ALL SOURCE CHECKS PASS`，`ALL MAP CHECKS PASS`；`image sha256=058F0A7F... size=338304 sig=UnknownError signer=CN=YuanGuardHV Test`（测试签名；非正式发布签名）。
- `work/m3f2/artifact_manifest_final.json`（16:00:38）：image 338,304 / `058F0A7F...`；map 256,789 / `DEF1C30159A620109965889B913A9A6C60D1DDA9AB8F15297C9DDFF17A2ADD0D`；deployed `C:\yghv_pa.sys` `78A080BF...`。本轮实测当前 bin / map / deployed 哈希与之一致。
- 复审期间另观察到一次后续构建日志 `logs/build_729.log`（`BUILD_ID=20261220_160324`，16:03:24 开始，16:07:23 完成）：再次全部门禁 PASS、`BUILD_EXIT=0`、image `058F0A7F... / 338,304`，当前 `bin/yuanguard_hv.sys` 时间戳 16:07:23、SHA-256 仍 `058F0A7F...`（同源码二次构建复现同哈希；非本复审执行）。
- `C:/yghv_pa.sys` 仍为 `78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744；`yghvpa` STATE STOPPED。**新候选镜像仅构建，未部署、未加载、未上机**；实现报告 §5 亦自述未实机。

## 8. Findings（严重度 + 所需修复）

| ID | 严重度 | 问题与证据 | 所需修复 |
|---|---|---|---|
| **F-01** | **High** | 设计 §1.5/§3.3/§6.3 对 FI-2/3/4 要求/预期 `vpd before=0xc`、`vpd freed=0xc`、`vmcb slots cleared` ≤0xc、`entry rollback: residual vpd freed=0xc`。但 `yghv_hv.cpp:8510-8537` 注入核跳过 `YghvHvVirtualizeC`，VPD 只在 `SvVirtualizeProcessor`（`7248-7255`）分配、在 `SvPrepareForVirtualization`（`6631`/`7163-7170`）登记；只有其余 11 核执行。既有 fi2/fi3/fi4 日志均显示 11 条 `status=0x0` + 1 条注入核 `status=0xc0000001`。按 0xc 判据会把正确实现误判失败。 | **不改 C 代码**。将设计 §1.5、§3.3、§6.3（及任何衍生验收脚本/记录）中 FI-2/3/4 的读数改为 **`0xb`（11）**：before/freed/slots=0xb，msrpm=1，shared=1，live=0；`entry rollback: residual vpd freed=0xb`、`residual slots cleared=0xb`；注明若 devirt SSVM 先释放 k 个则 freed=`0xb-k`。实机判据应以 `vpd before - vpd freed` 与释放前已登记数一致为准，不硬编码 12。 |
| **F-02** | **Medium** | `work/m3f2/f2_residual_model.py` 的 T3/T7/T8 用 12（或 4）VPD 对应同数线程，掩盖 F-01；T1 正常路径为新建 `World` 的初值断言（自证空转）；T11 仅查 `yghv_hv.cpp` 文本，未断言 `g_yghv_hvFailedSharedVp=nullptr` 在 free 前、未查 `main.c` 调用点顺序（liveNow 闸门之后/svm_core_cleanup 之后/trace_close 之前）；拒绝路径模型返回 `None` 与 C 把出参置 0 不一致（报告却写“保持 0”）。 | 修订模型：分离 `created_threads` 与 `vpd_count`（FI-2/3/4：created=12，vpd=slots=11，freed=11；再加 SSVM 预释放 k 个的变体）；为成功加载+正常卸载建立真实事件迁移并断言静态不被赋值/helper 未被调用（或明确 T1 只作初值检查）；把 T11 升级为范围明确的源码断言或增加 T12：检查 helper 在 `SvFreeContiguousMemory`/`SvFreePageAlingedPhysicalMemory(s)` 前执行 `g_yghv_hvFailedSharedVp = nullptr;`、拒绝分支先于 `free_residual_vpd` 且含 return、devirt 判等清空位于 free 分支内、以及 `main.c` 中唯一调用点位于 `liveNow != 0` 返回之后/`svm_core_cleanup` 之后/`yghv_trace_close` 之前；拒绝路径出参按 0 建模；重跑并更新实现报告的输出数字。 |
| **F-03** | **Low** | shared 所有权交接使用普通读 + 普通置 NULL（`8843-8844`），并非 `InterlockedExchangePointer`；live 自检直接非原子扫描 `g_yghv_hvCoreThreads[]`（`8827-8831`），未调用 `yghv_hv_live_core_threads()`。devirt 真分支在两次 free **之后**才清静态（`8109-8115`），存在极小的“静态指向已释放块”窗口。当前 helper 仅单线程 PASSIVE rollback 调用、核心线程已全部终止、power callback 已注销（`9315-9318`），**无现时缺陷**。 | 非阻塞加固：将 `s = g_yghv_hvFailedSharedVp; g_yghv_hvFailedSharedVp = nullptr;` 改为 `InterlockedExchangePointer((PVOID volatile*)&g_yghv_hvFailedSharedVp, nullptr)`（若顾及未来调用者），或在注释中明确“仅单线程 PASSIVE”；live 检查可改用 `yghv_hv_live_core_threads()` 或保留直接扫描但注明非原子/单线程前提；devirt 分支可先保存 `freedFailed = (g_yghv_hvFailedSharedVp == sharedVpData)`，在 `SvFreeContiguousMemory` 前置 NULL（保留当前行为亦可）。 |
| **F-04** | **Low** | FI-1 路径实际会调用 helper，虽内存 no-op/no double-free，但会多写 8 行全 0 trace（6 行 `pfail residual:` + 2 行 `entry rollback: residual ...`）并做表扫描，不是“零副作用”；设计 §6.3 FI-1 旧判据仍写“无 hv entry rc/barrier/pfail”，字面上与 `pfail residual:` 零行冲突；设计 §3.2 注释称 “no-op for FI-1”。 | 文档澄清：FI-1 判据区分旧 `pfail:`（应无）与新 `pfail residual:` 全 0（预期出现）；将 helper/调用点注释由 “no-op for FI-1” 改为 “memory no-op (zero frees), still emits zero-value residual trace lines”。无需改 C 行为。 |
| **F-05** | **Low** | 新 helper 不在岛集合/17 根内（`SvVirtualizeAllProcessors`/`SvDevirtualizeAllProcessors` 因 `_IRQL_` 属性行被解析器漏掉；helper 非 `Sv` 名且只由 `main.c` rollback 调用），因此 `irql_contract`/`island_alloc`/`island_write`/`passive_api`/`island_entry` 的 PASS 数字不覆盖 helper 函数体。人工核对 helper 仅调用 PASSIVE 安全的既有函数、无 `KeGetCurrentProcessorNumber`/APC 阻塞调用，调用点在 PASSIVE，当前无风险。 | 非阻塞：为 helper 增加显式 IRQL 注释/注解（如 `_IRQL_requires_(PASSIVE_LEVEL)`）或把 helper 纳入一个补充的 PASSIVE/危险 API 扫描；至少不要把“岛门禁全 PASS”表述为自动证明了 helper 的 IRQL 安全，保留人工核对结论。 |
| **F-06** | **Info** | S0 resume 失败（`SvPowerCallbackRoutine`，`yghv_hv.cpp:9580`）不经过 `yghv_entry_rollback`，helper 不运行；静态可能在 S0 失败后保留指向未释放块，且正常 DriverUnload 不调用 helper；该路径已由设计 §7.6/实现 §5 列为限制。若未来有调用方在 helper 内部 `live!=0` 时调用，调用方会打印 freed=0/slots=0 并继续后续 teardown（当前 main.c 不可达）。 | 保持文档限制声明，不把 S0 失败计入 F2 已修复范围；如实机出现 S0 路径失败，另行处理。若未来扩展调用方，建议调用方在 helper 返回 0 且 VPD/静态非空（或打印 refused 行）时也走 defer，而不是继续后续 teardown。 |

## 9. 复审边界与限制

- 本复审只读源码/文档/日志/哈希，并重跑了离线 Python 模型；**未修改任何源码、测试、检查器、构建脚本、备份或部署件；未运行构建/驱动加载/sc 操作**。本文件是本轮唯一新增文件。
- `work/m3f2/build_729_final.log`、`final-*.ps1.log`、`logs/build_729.log` 是复审期间读取到的既有产物/他人构建记录，不是本复审执行；本复审对当前源文件、候选镜像、部署件与模型输出重新计算了哈希/重跑验证。
- 新候选镜像 `058F0A7F...` / 338,304 仅为构建产物（测试签名），**没有新镜像的实机 FI-2/3/4 日志**；本报告对 FI 路径的判断属于静态源码 + 既有旧镜像日志的拓扑/计数推断 + 模型核对。必须修正 F-01/F-02，并在用户另行明确确认后再制作新 FI 影子镜像、实机验证（设计 §6.3 已要求另行确认；本复审未执行）。
