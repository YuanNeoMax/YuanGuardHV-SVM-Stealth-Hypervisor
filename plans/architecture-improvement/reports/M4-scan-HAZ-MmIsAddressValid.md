# t37 F1 小项：`full_callgraph_scan.py` HAZ 纳入 `MmIsAddressValid` 报结（t55 / gate-runner，attempt 2）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（仅修改扫描脚本、运行静态审计与记录；**未改驱动源码/门禁脚本**、未部署、未 `sc start`/`sc stop`、未 commit/push）
- 任务：t55（attempt 2，attempt_id `4e362dca-b50c-46c9-8024-7b427c9e43af`）
- 对象：`plans/architecture-improvement/m2/full_callgraph_scan.py`（t37 复审 F1 Low：HAZ 列表未含 ARCH-02a t35 引入的 `MmIsAddressValid`）。

## 1. 修改（仅一项）

- 备份：`work/m2-scan/full_callgraph_scan.py.bak`，SHA-256 `7FB4B6E4576F6F88B7A97DEE91B1D9C83D627B81BE9EA6ACA0F97038DF8D2474`（3,154 B）。
- 改前 HAZ（原第 57–59 行，16 项）：`MmGetPhysicalAddress, MmGetVirtualForPhysical, MmAllocate, MmFree, ExAllocate, ExFree, KeAcquire, KeRelease, ExAcquire, ExRelease, KeWait, KeDelay, KeBugCheckEx, KeRaiseIrql, KfRaiseIrql, KeLowerIrql, __svm_stgi, __svm_clgi`（共 18 项）。
- 改后 HAZ：在原列表末尾追加 **`'MmIsAddressValid'`**（现第 59 行：`'KfRaiseIrql','KeLowerIrql','__svm_stgi','__svm_clgi','MmIsAddressValid']`）。
- 新文件 SHA-256 `3DC956E902FF13F3FE4E3E2D06D83482736B587F059A4040BA457D4F3E8C46AB`（3,173 B）；`git diff --no-index` 仅一行变化（`-...'__svm_clgi']` → `+...'__svm_clgi','MmIsAddressValid']`），未改其它逻辑/名称/正则。
- 匹配方式保持原样：`any(c.startswith(h) for h in HAZ)`，即 `MmIsAddressValid` 按前缀匹配（当前源树中不存在以该串为前缀的其它标识符）。

## 2. 运行结果

### 2.1 改前基线（`7FB4B6E4…`，14:56:50，存 `work/m2-scan/before-mmisadd.txt`）

- `total functions parsed: 1010`、`reachable from SvHandleVmExit: 128`（注：t38 时基线为 1008/126，本树已增长为 1010/128）。
- hazard 命中（旧 HAZ，不含 `MmIsAddressValid`）：
  - `HvDecodeStoreGva -> ['MmGetVirtualForPhysical']`
  - `HvReadGuestPt -> ['MmGetVirtualForPhysical']`
  - `SvHandleVmExit -> ['KeBugCheckEx', 'KeLowerIrql', 'KeRaiseIrqlToDpcLevel', 'MmGetPhysicalAddress', 'MmGetVirtualForPhysical', '__svm_stgi']`
  - `yghv_guard_state_add -> ['MmGetPhysicalAddress']`、`yghv_guard_state_pa_init`、`yghv_guard_target_page`、`yghv_protect_page_is_npt`、`yghv_protect_state_page`、`yghv_pt_read -> ['MmGetVirtualForPhysical']`
- `Sv* reachable`: `SvHandleCpuid, SvHandleExceptionBp, SvHandleExceptionDb, SvHandleMsrAccess, SvHandleVmExit, SvHandleVmrun, SvInjectGeneralProtectionException`。
- 非 `Sv*` 的 `MmGet*` 调用者列表同上述 `HvDecodeStoreGva`、`HvReadGuestPt`、`yghv_guard_*`、`yghv_protect_*`、`yghv_pt_read`。

### 2.2 改后（`3DC956E9…`，14:57:08，存 `work/m2-scan/after-mmisadd.txt`）与最新复跑（`work/m2-scan/after-mmisadd-latest.txt`）

- 结果与改前**逐行相同**：`total functions parsed: 1010`、`reachable from SvHandleVmExit: 128`；hazard 命中列表完全一致；**输出中没有出现 `MmIsAddressValid`**（改前/改后 diff 为空）。
- **原因（已用 `work/m2-scan/diag_scan.py` 复核）**：`MmIsAddressValid` 在 `mem_island.c` 中被调用 **2 处**，均在 `mem_island.c` 的 `static int yghv_ctx_phys_check(...)`（定义 `mem_island.c:197`，调用在 **`:250`（首字节 va）与 `:251`（末字节 last）**，均为真实代码）。但扫描器按函数定义起点 `/^[\w\*\s]*?\b(name)\s*\(...\)\s*\{/m` 解析时，`yghv_ctx_phys_check` 虽以 `static int ...` 定义并在 defs 中，却**不在 `SvHandleVmExit` 可达集**：它的调用者 `yghv_ctx_phys_read`（`:263`）与 `yghv_island_write`（`:434`）本身不可达；`yghv_island_read`←`yghv_ctl_op_island`（非 VMEXIT 路径）；`yghv_ctx_read_guest_linear` 在扫描器图中无 caller；`yghv_ctx_dm_init`←`DriverEntry`/`yghv_island_init`（非 VMEXIT）。因此新 HAZ 条目在本扫描器的可达集内**不产生命中**——这是「批准点只被非 VMEXIT 上下文（PASSIVE/初始化/IOCTL 自测）调用」的图可达性事实，不是遗漏。
- 为核对寂静原因，我编写了只读诊断脚本 `work/m2-scan/diag_scan.py`（不进仓库源码、不改扫描器）复刻其解析：`FUNC yghv_ctx_phys_check in_defs=True reachable=False callees_has_MAV=True callers=['yghv_ctx_phys_read','yghv_island_write']`；`HAZ MmIsAddressValid in reachable defs: []`。
- **说明**：任务文案与 t38 时的扫描输出称 `SvHandleVmExit 126 reachable`，但本次在当前源树（1008→1010 函数）实跑为 **128 reachable**；本报告以当前实跑为准。

## 3. 意外发现：扫描输出中存在多处 `MmGet*` 命中，且它们是当前源码的真实调用（需 captain 关注）

- 本次扫描（改前/改后/最新）除 `MmIsAddressValid` 外，hazard 列表还报出：`HvDecodeStoreGva -> MmGetVirtualForPhysical`、`HvReadGuestPt -> MmGetVirtualForPhysical`、`yghv_pt_read -> MmGetVirtualForPhysical`、`yghv_guard_state_add/state_pa_init/target_page -> MmGetPhysicalAddress`、`yghv_protect_page_is_npt/state_page -> MmGetPhysicalAddress`、`SvHandleVmExit -> ... MmGetPhysicalAddress, MmGetVirtualForPhysical ...`。
- 这些**不是注释误报**：实读当前源码确认 `yghv_hv.cpp:3973-3984 HvReadGuestPt` 直接 `MmGetVirtualForPhysical(pa)`；`yghv_hv.cpp:4011/4074/4302/4496/5624` 调用 `yghv_protect_guest_va_to_pa`；`protect.c:502-508 yghv_pt_read` 直接 `MmGetVirtualForPhysical`；`yghv_hv.cpp` 中 `MmGetPhysicalAddress` 出现于 6297/6639-6649/8219/8233 等；t35 的 bounded `yghv_ctx_*` 路径（ARCH-02a）**没有**出现在 `yghv_hv.cpp` 的热路径调用点（`Select-String yghv_ctx_` 在 `yghv_hv.cpp` 中 0 个代码调用，仅注释）。
- **并发时序**：本任务 14:56:20 开始时我仅检查了扫描脚本与 `mem_island.c`；`yghv_hv.cpp` 于 **14:57:13** 被另一任务（`t54`，fi-impl，in_progress，注释清理）修改（`9ED09BA4…` → `B7256A35…`，与 `work/m4-arch02c/backup/yghv_hv.cpp.t54pre.bak` 比对为 12 行替换且**全为注释**）。我改前/改后两次扫描（14:56:50/14:57:08）在它之前，最新复跑（14:58+）在其后，二者输出完全一致——所以这些 `MmGet*` 命中在 t50 完成后的 `9ED09BA4…` 树中就已存在，不是 t54 注释清理引入。
- 附注：`work/m4-arch02c/backup/yghv_hv.cpp.t54pre.bak`（`9ED09BA4…`）中 `MmGetPhysical` 9 次、`MmGetVirtual` 6 次，与当前树同量级，确认 t54 只动注释。
- **未解决疑问交回 captain**：此输出与 t38 时我在 `full_callgraph_scan` 上读到的“仅 `KeBugCheckEx/KeLowerIrql/KeRaiseIrqlToDpcLevel/__svm_stgi`，`MmGet*` 调用者为空”不一致；当前树（`9ED09BA4…` 起）实跑结果就是上述 `MmGet*` 命中。t52 构建/模型/门禁均为绿，本条仅为本静态扫描的发现，**不影响**本任务的 HAZ 追加，但建议 captain/t37 复审复核 ARCH-02a/t35 的 bounded 路径是否确已进入当前 `yghv_hv.cpp`（`yghv_pt_read`/`yghv_protect_guest_va_to_pa` 仍保留 `protect.c` 旧实现）。

## 4. `MmIsAddressValid` 批准点审计

- `mem_island.c`（475 行，SHA-256 `891C0C968B6CDEAF43A6035FBB3D64AD9FD7CC28B202D5D0458838E121E60B58`，mtime 11:23:11）全文 `MmIsAddressValid` 4 次：
  - 行 193/246：注释（`checks it asks MmIsAddressValid() ...` / `MmIsAddressValid is _IRQL_requires_max_(DISPATCH_LEVEL) ...`）；
  - **行 250：`if (!MmIsAddressValid((PVOID)(ULONG_PTR)va)) return 0;`**（首字节）；
  - **行 251：`if (!MmIsAddressValid((PVOID)(ULONG_PTR)last)) return 0;`**（末字节）；
  - 均位于 `static int yghv_ctx_phys_check(...)`（定义行 197；t35 crash-fix 注释块 240–249）内，仅此批准点；`mem_island.c` 其他函数无调用。
- 全 `hv/` 目录 `MmIsAddressValid` 分布（供参考，均为既有其它模块，非本任务新增）：`common/mem_island.h` 1（注释）、`common/yghv_safe.h` 2（注释）、`features/yghv_apc.c` 4、`features/yghv_inject.c` 3、`features/yghv_obguard.c` 4、`features/yghv_offsets.c` 7、`features/yghv_proc.c` 2、`features/yghv_safe.c` 4、`features/yghv_sig.c` 1、`mem/mem_island.c` 4。
- 这些其它模块的 `MmIsAddressValid` 调用在当前扫描器的 `SvHandleVmExit` 可达集中**均未出现**（扫描器 hazard 输出无它们），说明它们不被判为可达，或解析器未把它们计入（例如 `yghv_apc_collect`、`yghv_inj_frame`、`yghv_obguard_hide_callback`、`yghv_offsets_init`、`yghv_safe_range_precheck` 在诊断中带 token 但 reachable=False）。

## 5. 局限

1. **扫描器近似性**：`full_callgraph_scan.py` 用正则定义/调用匹配，不解析宏、函数指针、条件编译、原型声明与名称重载；函数调用边可能漏/误（如 `yghv_hv.cpp` 中 `yghv_ctx_*` 只在注释；`__declspec`/多行签名可能把定义归错）。因此它的“可达集”仅近似，不能当作安全性的充分证据。
2. **HAZ 前缀匹配**：`startswith` 会同时匹配以该 API 为前缀的标识符（当前无此情况），并可能误收注释/字符串外的同名 token；本次由 `strip_comments` 后匹配，无注释误报（但 AST 级未确认）。
3. **`MmIsAddressValid` 的 IRQL/DISPATCH 语义**：扫描器只做名字匹配，不验证 `yghv_ctx_phys_check` 的调用点是否都在合法 IRQL；该点由 t35 注释与 t38 静态门禁（`island_alloc`/`irql_contract`/`passive_api`）分别覆盖，不能由本扫描替代。
4. **未改驱动源码**：本轮仅改 `full_callgraph_scan.py` HAZ 一行与新增 `work/m2-scan/` 诊断文件；驱动二进制/源码、门禁脚本、docs 未变，未部署、未 `sc start`/`sc stop`、未 commit/push。
5. **并发**：`t54` 正在改 `yghv_hv.cpp` 注释（14:57:13），本扫描输出在 t54 前后一致；后续如再改 `yghv_hv.cpp` 需重跑。

## 6. 结论

- **HAZ 追加完成**：`full_callgraph_scan.py` 已按任务把 `MmIsAddressValid` 加入 HAZ（仅此一项，diff 一行，备份 `work/m2-scan/full_callgraph_scan.py.bak` 保留原 SHA）。
- **当前扫描输出中 `MmIsAddressValid` 无命中**：因为批准点 `yghv_ctx_phys_check`（`mem_island.c:197`，调用 `:250/:251`）在 `SvHandleVmExit` 可达集之外（仅由非 VMEXIT 的 `yghv_ctx_phys_read`/`yghv_island_write` 等调用）；若按任务期望在输出中“显示 hazard 含 MmIsAddressValid 可达点”，本树并不满足——如实记录。
- **附带异常**：扫描输出含多处当前源码真实的 `MmGetPhysicalAddress`/`MmGetVirtualForPhysical` 可达命中（`HvDecodeStoreGva`、`HvReadGuestPt`、`yghv_pt_read`、`yghv_guard_*`、`yghv_protect_*`、`SvHandleVmExit`），与 t38 当时读到沙盘输出不一致；已核对非注释误报、非 t54 引入，建议 captain/复审复核 ARCH-02a/t35 bounded 路径是否确在当前 `yghv_hv.cpp`。
