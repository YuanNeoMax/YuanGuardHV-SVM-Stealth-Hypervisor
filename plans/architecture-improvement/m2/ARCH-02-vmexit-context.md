# ARCH-02 设计门槛报告：VMEXIT 执行上下文与纯解码（M2，仅设计/离线原型，不进默认构建）

- 日期：2026-12-19（本地）；证据类别：**静态断言**（入口/上下文源码核对）+ **离线差分夹具**（`m2/cr_decode_model.py`，10/10 PASS）。
- **未修改 `yghv_hv.cpp`/汇编/trampoline，未实机验证行为变更**。

## 1. 真实入口与上下文清单（静态，逐处核对源码）

| 入口 | 位置 | 进入时 GIF/IF | IRQL | 栈/保存寄存器 | 允许 API（按路径） | RIP/NRIP/EventInj 归属 |
|---|---|---|---|---|---|---|
| 206 主线 `YghvHvLaunchVm` → `call SvHandleVmExit` | `arch/yghv_hv_x64.asm:402`；C 定义 `arch/yghv_hv.cpp:4608` | VMRUN 退出后 GIF=0（launch 路径 `clgi` 后 `vmrun`）；C 内是否 `__svm_stgi` 视分支 `:6220` | 退出路径按 `HvStormWatch`/既有注释为 DISPATCH（`_IRQL_requires_same_`，不是 PASSIVE 入口） | asm 保存 XMM0–5 到红区式栈块 `sub rsp,80h`；`SvHandleVmExit(VpData, GuestRegisters)` 两参数；C 返回 BOOLEAN 由 `test al,al` 决定继续/退出 | 入口计数 `InterlockedIncrement64(g_yghv_hvExits)`、`HvExitCount`、`HvStormWatch`（原子/纯内存）；NPT 路径存在 `MmGetVirtualForPhysical`（见 §3） | 进入时 `StateSaveArea.Rip` = 触发指令；CR-write 路径在 `:5636` 把 `Rip = NRip`；NPF DENY 在 NPF 分支写 `EventInj`（`:5404`）、读 fault 写 `Cr2`（`:5395`）；TF 相关分支只改 Rflags（`:5346` 等） |
| 旧 C trampoline（legacy 路径） | `hv/yghv_trampoline.S:194` `clgi`/`:195 VMRUN`，`:233 stgi`（保存 guest GPR 后）、`:448` 默认保持 GIF=0 运行 host dispatch、`:454` INTR/NMI 切 host ISR 才 `:487 stgi` | GIF=0 进入 dispatch；`:233` 与 `:487` 处按路径 stgi | 与 206 不同上下文（旧路径），**不得把两套上下文互套结论** | trampoline 自己保存/恢复 guest GPR 到 `vcpu->regs`（`:199-232`），host 恢复 `:239+` | 旧路径有自己的 GIF/STGI 语义（`os_enter_host_isr_stgi`） | 另有一套退出/认证路径 |

## 2. 门禁根发现问题（静态）

- 现有 `irql_contract_check.ps1:109`、`island_entry_check.ps1:74`、`island_alloc_check.ps1:137`、`island_write_check.ps1:100` 均以 `$definedIn.Keys -cmatch '^Sv'` 作为 VMEXIT roots（区分大小写仅匹配 `Sv*`，但包含所有 `Sv*` 函数，包括 `SvHandleExceptionBp/Db`、各种 `SvHandleCpuid` 等）。
- 这些根是否都从真实 `call SvHandleVmExit` 入口可达未有显式调用图绑定；计划要求“门禁根发现改为实际入口清单，不再把所有 `Sv*` 当 VMEXIT 根”。本阶段给出入口清单样例（§1），完整覆盖集（每个 `Sv*` 定义的真实入口与调用图）留作 M2 后续/M4 前完成项。
- 旧 trampoline 与 206 是两套上下文：门禁需为每条真实入口标注上下文（GIF/IRQL/栈），不能混用。

## 3. 纯函数候选与现状障碍（静态）

- **CR 写解码**（`yghv_hv.cpp:5524–5586`）：`crIdx = ExitCode & 0xF`；优先用 `DecodeAssist` 字节（`NumOfBytesFetched > 0` 时取 `GuestInstructionBytes[0..min(8,n))`），否则若 `curCr3 != 0` 调 `yghv_protect_guest_va_to_pa(curCr3, rip)` → `MmGetVirtualForPhysical(pa)`（`:5544`，**GIF=0 下的静态契约冲突点**）→ direct-map 读取最多 8 字节。
- 解码规则（现行）：`0F 22 /r` → `rm=inst[2]&7`；或 `40–4F 0F 22 /r` → `rm=(inst[3]&7)|((REX&1)<<3)`；`rm==4` 判非法（RSP 源）后走硬件兜底；硬件兜底 `ExitInfo1`：`gpr=(e1>>6)&3`，若 bit63=1 则 `gpr=8+((e1>>8)&3)`；非扩展映射 `RAX/RCX/RDX/RBX`。
- **CR exits 无 DecodeAssist 字节**：源码注释（`:5510-5516`）记录实测 `NumOfBytesFetched=0`，所以字节解码主要靠自取指（需 mm 翻译/读页表），正是要在 M4 改为缓存 VMCB PA + 有界 direct-map/缓冲方案的原因。
- 纯函数候选（不访问全局，只吃 exit snapshot）：
  1. `decode_cr_write_gpr(const uint8_t *bytes, uint8_t n, uint64_t exit_code, uint64_t exit_info1)` → `{gpr, via, ok}`：合并字节解码与硬件兜底、RSP 源拒绝、非法长度处理；
  2. `cr_index_from_exit_code(uint32_t code)`；
  3. `range_ok(gva, len, page_size_buf)`：GVA 读取窗口必须完整落在经校验的 direct-map/缓冲内，处理溢出/回绕并 fail-closed。
- `mem_island` 校验：要求对 [va, va+len) 做无溢出区间检查（`len<=8`、`va+len>=va`、页内偏移+len<=4096 或显式跨页差分方案），校验失败返回拒绝码而非猜测地址。

## 4. 离线差分夹具（实际运行）

- 文件：`plans/architecture-improvement/m2/cr_decode_model.py`；命令：`python m2/cr_decode_model.py` → `CR_DECODE_CORPUS pass=10 fail=0`（exit 0）。
- 覆盖：`0F 22 /r` 正常解码(RAX/RBX)、`REX.B` 扩展（R8、R12）、RSP 源拒绝后 hardware fallback、DecodeAssist 存在/缺失（n=0 → fallback）、截断字节(2) fallback、错误 opcode(0F 20) fallback、硬件 bit63 扩展寄存器（R10）与“字节优先于硬件字段”的优先级、跨页/不足字节 fallback。
- 语料修正记录：初版语料有 3 条期望写错（ModRM 位手算错误、`2<<63` 非法位编码），均为测试期望错误而非实现问题，已修正并复跑全绿。

## 5. 验收对照与局限

| 验收项 | 本阶段结果 |
|---|---|
| 真实入口清单/上下文 | 已列 206 主线 + 旧 trampoline 两个真实入口与关键上下文；**全 `Sv*` 可达集未逐一闭环**（留作后续） |
| 每个根上下文有 API 清单并处理 MmGetVirtualForPhysical/MmGetPhysicalAddress | 已定位 CR 写路径 `MmGetVirtualForPhysical`（`:5544`）冲突点；全入口 API 清单未完成 |
| 差分语料覆盖 | 10 条全部 PASS（CR 写解码；REX.B/索引/RSP/截断/跨页不足/硬件 fallback/DecodeAssist 有无） |
| mem_island 区间/溢出/fail-closed | 设计要点已写；驱动侧 `mem_island` 区间校验未改未测 |
| 新增纯函数不改变 RIP/EventInj/返回语义 | 仅离线模型；未改驱动、未实机验证 |

**结论：ARCH-02 未达到“完成设计门槛”**，仅完成入口/上下文初查与 CR 解码离线差分原型；M4 不得开始。ARCH-01 同样只完成了 reserve 池部分（registry/代际/延迟回收未建模）。

## 6. M4 前置待办

- ARCH-01：补 registry 单写者/PDE 发布与回滚/同 PDE 串行/读者代际延迟回收的模型与反例；明确 RETIRED 队列容量与回退。
- ARCH-02：为每个真实入口产出 API 清单（禁止 API 可达集为零）；完成 `mem_island` 有界读取设计与 fail-closed 差分；出候选纯函数头文件级设计与 ABI 断言（不得改变汇编硬编码偏移、RIP/EventInj 语义）。
## 7. 静态扫描：Sv* 定义、SvHandleVmExit 可达闭包与禁止 API（`m2/entry_api_scan.py`）

- 脚本 `python m2/entry_api_scan.py` 以文本级正则读取 `yghv_hv.cpp`（只读），找到 **29 个 Sv* 定义**，并对 `SvHandleVmExit` 做 Sv* 间直接调用闭包（不含注释/预处理条件语义，**非 Sv* 辅助函数的传递调用未计入**）。
- `SvHandleVmExit`（4608–6407）直接调用的 Sv*：`SvHandleCpuid`、`SvHandleMsrAccess`、`SvHandleVmrun`、`SvHandleExceptionBp`、`SvHandleExceptionDb`、`SvDebugPrint`、`SvInjectGeneralProtectionException`；闭包（Sv* 间）共 12 个：`SvHandleVmExit, SvHandleCpuid, SvHandleMsrAccess, SvHandleVmrun, SvHandleExceptionBp, SvHandleExceptionDb, SvDebugPrint, SvInjectGeneralProtectionException, SvDevirtualizeAllProcessors, SvExecuteOnEachProcessor, SvFreeContiguousMemory, SvFreePageAlingedPhysicalMemory`。
- **不在闭包内的 Sv*（17 个）**：`SvAllocateContiguousMemory, SvAllocatePageAlingedPhysicalMemory, SvArmSurfaceFromMask, SvBuildMsrPermissionsMap, SvBuildNestedPageTables, SvDevirtualizeProcessor, SvDrApplyOnCore, SvDriverUnload, SvFakeNcr3Resync, SvGetSegmentAccessRight, SvIsSimpleSvmHypervisorInstalled, SvIsSvmSupported, SvPowerCallbackRoutine, SvPrepareForVirtualization, SvTscApplyOnCore, SvVirtualizeAllProcessors, SvVirtualizeProcessor` —— 说明“所有 `Sv*` 当 VMEXIT 根”会把装载/卸载/电源/调试等冷路径带入 island 根集，扩大假阳性（如 `KeAcquire`/`ExAllocate` 之类会误报或漏报）。
- **闭包内禁止/敏感 API 命中（静态文本级）**：
  - `SvHandleVmExit`：`MmGetPhysicalAddress`（`:6211` `__svm_vmload` 前）、`MmGetVirtualForPhysical`（`:5544` CR 写自取指）、`KeBugCheckEx`（`:5630` 非 CR3/CR4 退化的 BAD_CR 路径）
  - `SvHandleCpuid`：`MmGetPhysicalAddress`（调试打印/路径内）
  - `SvFreeContiguousMemory`：`MmFreeContiguousMemory`；`SvFreePageAlingedPhysicalMemory`：`ExFreePoolWithTag`（经 `SvDevirtualizeAllProcessors` 从 `SvHandleCpuid` 可达，属关停/去虚拟化冷路径，但静态闭包把它们算进根可达集）
- 备注：`SvHandleVmExit` 热路径中 `MmGetPhysicalAddress/MmGetVirtualForPhysical` 在 DISPATCH+GIF=0 下的契约冲突即 ARCH-02 的核心；`KeBugCheckEx` 为显式 fatal 降级路径（不在 M4 前改语义）。
- 局限：闭包只覆盖 `Sv*`→`Sv*` 边；`yghv_protect_guest_va_to_pa`、`HvDecodeStoreGva`、`__svm_*` 等非 Sv* 函数内是否再调 forbidden API 未由本脚本穷尽（`irql_contract_check.ps1` 现有 island 集合为 127 函数/17 根，说明全闭包含非 Sv* 函数）。完整 API 清单需把此扫描扩为全源调用图或复用现有检查器的 AST 解析。
- 与计划验收的差距：仍未把 `mem_island` 校验完整区间/溢出/回绕的 fail-closed 设计做成离线差分；纯函数候选未写成 C 头文件原型；全入口 API 清单（每个真实根）仅完成初版文本级扫描。ARCH-02 门槛维持 partial，M4 不开始。
## 8. 追加：全源调用图近似扫描与 mem_island 有界读取差分（2026-12-19 晚）

- **全源调用图** `m2/full_callgraph_scan.py`：解析 `hv/**.c, .cpp`（去注释）978 个函数定义，从 `SvHandleVmExit` 做传递闭包得 **115 个可达函数**（现有 `irql_contract_check.ps1` 报告 127 函数/17 根，两者根集合与解析方式不同；此为近似文本级）。
- 可达集中的 hazard API 命中（静态文本级）：`SvHandleVmExit -> [KeBugCheckEx, KeLowerIrql, KeRaiseIrqlToDpcLevel, MmGetPhysicalAddress, MmGetVirtualForPhysical, __svm_stgi]`；`HvDecodeStoreGva / HvReadGuestPt / npt_get_pd / npt_get_pdpt / yghv_pt_read -> MmGetVirtualForPhysical`；`npt_reserve_give_back -> MmFreeContiguousMemory`；`npt_va_to_pa / yghv_guard_state_add / yghv_guard_state_pa_init / yghv_guard_target_page / yghv_protect_page_is_npt / yghv_protect_state_page -> MmGetPhysicalAddress`。
- 意义：ARCH-02 的 M4 前置需把这些命中逐一分类为**热路径必须移除**（CR 写自取指 `MmGetVirtualForPhysical`、NPF 的 `HvDecodeStoreGva` 链、NPT 查表的 `npt_va_to_pa`/`npt_get_pd*` 等）、**退化/关停/异常路径**（`KeBugCheckEx`、`KeRaiseIrqlToDpcLevel`、`__svm_stgi`）与**非热路径误报**；`npt_reserve_give_back` 的 `MmFreeContiguousMemory` 与 ARCH-01 的“岛内不 free”退化策略直接对应。
- **mem_island 有界读取差分** `m2/island_range_model.py`：`ISLAND_RANGE_CORPUS pass=11 fail=0`，覆盖 len 0/9 拒绝、[va,va+len) 64-bit 回绕拒绝（`0xFFFFFFFFFFFFFFFE`/`0xFFFFFFFFFFFFFFFC`）、窗口外拒绝、页内跨界 `0x1FFE+4` 拒绝与 allow_cross_page 允许、末页边界 `0x1FFC+4` 接受。规则为 fail-closed（任何疑点拒绝）且只吃入参无全局。
- 仍在 M2 之后/M4 之前：把纯解码候选落成 C 原型（不改驱动行为）、逐根 API 清单分类定稿、RIP/EventInj/返回语义回归；因此 ARCH-02 在 records 中仍为 partial/static，M4 不开始。
## 9. 纯解码候选 C 原型与 hazard 分类定稿（2026-12-19）

### 9.1 纯函数原型（不进驱动构建）

- `m2/prototype/cr_decode_pure.h`：`yghv_crd_decode(exit_code, exit_info1, bytes, n) -> {status, gpr, via_bytes}`；无全局、无分配、无锁、无翻译调用；输入仅 exit snapshot；规则与当前 `SvHandleVmExit:5553-5585` 等价（`0F 22 /r`、`REX 40..4F 0F 22 /r` 的 REX.B 扩展、`rm==4` 视为 RSP 源走硬件兜底、`ExitInfo1` bits[7:6]/bit63/bits[9:8] 兜底）。
- `m2/prototype/cr_decode_pure_check.c`：独立编译验证：`clang-cl /nologo /c /TC /W4 /WX` → obj exit 0；host 自测 `CR_PROTO_SELFTEST=PASS`（RAX 正常解码、REX.B→R8、RSP 源→硬件兜底 RBX、bit63 扩展→R10）。
- 未改驱动、未接入默认构建；`RIP/EventInj` 仍由调用方在原型外负责（见 §1 归属表），M4 接入时需回归。

### 9.2 可达集 hazard API 逐根分类（基于 `m2/full_callgraph_scan.py` 命中）

| 函数 | 命中 API | 分类 | 说明/依据 |
|---|---|---|---|
| `SvHandleVmExit` | `MmGetVirtualForPhysical`(:5544)、`MmGetPhysicalAddress`(:6211)、`KeBugCheckEx`(:5630)、`KeRaiseIrqlToDpcLevel`/`KeLowerIrql`、`__svm_stgi` | 热路径必须移除（前两项）；退化/显式路径保留（后四项） | `:5544` 是 CR 写自取指的直接映射调用（M4 ARCH-02a 替换为缓存 PA+有界读取）；`:6211` 在 `__svm_vmload(MmGetPhysicalAddress(&GuestVmcb))` 的开关路径，需确认是否热；`KeBugCheckEx` 为 BAD_CR 显式 fatal；`__svm_stgi`/IRQL 抬高属既有退出/兼容语义，不在纯解码内改 |
| `HvDecodeStoreGva` | `MmGetVirtualForPhysical` | 热路径必须移除/改造 | NPF DENY 路径（`:5391` 调用）自取指/页表读取，GIF=0 下不得调翻译 API；M4 前需改为缓存 PA/页表读取边界方案并差分 |
| `HvReadGuestPt` | `MmGetVirtualForPhysical` | 热路径候选（经 NPF/CR 路径可达） | 需逐调用点确认是否 VMEXIT 热路径；若可达则同属 M4 改造面 |
| `npt_get_pd` / `npt_get_pdpt` / `npt_va_to_pa` / `yghv_pt_read` | `MmGetVirtualForPhysical` / `MmGetPhysicalAddress` | 热路径候选（NPT 查表/翻译） | NPT lookup 在岛内被调用；属 ARCH-01/02 联合改造面（缓存 PA 或专用叶原语） |
| `yghv_guard_state_add` / `yghv_guard_state_pa_init` / `yghv_guard_target_page` / `yghv_protect_page_is_npt` / `yghv_protect_state_page` | `MmGetPhysicalAddress` | 待逐调用点判定（可能是初始化/策略查询非热路径） | 需确认是否从 VMEXIT 根可达且处于 GIF=0 路径；若为初始化阶段则可标冷路径保留 |
| `npt_reserve_give_back` | `MmFreeContiguousMemory` | 岛内禁止；M4 按 ARCH-01 退化策略改为 RETIRED/PASSIVE 延迟回收 | 与 ARCH-01 §4 对应 |

### 9.3 结论

- 纯函数原型与离线差分（10/10 CR 语料、11/11 island 区间、115 函数全源闭包 hazard 清单）已具备；逐根分类表中仍有 6 个函数需逐调用点确认热/冷分类，且未做 RIP/EventInj 回归与驱动接入，故 ARCH-02 仍为 **partial/static**，M4 不开始。
- ARCH-01 与 ARCH-02 门槛剩余项须在 M3/M4 前补齐；当前不得把模型结论表述为实机修复。
