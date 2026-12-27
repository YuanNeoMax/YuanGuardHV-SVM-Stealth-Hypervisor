# M4 ARCH-02a 实施预备清单：岛内物理/虚拟翻译 hazard 逐点盘点与替代方案草稿（只读）

- 日期：2026-12-20（本地）；角色：fi-impl（只读预备，不改源码/不改 t29 设计文件）
- 基线：`npt_core.c` 1986 行 SHA-256 `74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5`；`yghv_hv.cpp` `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`；`protect.c` `C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C`；`yghv_guard.c` `C8F449AC8827F2FB1D2F83368066FC30947B7A592C841121DE2510B24026818E`。
- 方法：运行现有 `plans/architecture-improvement/m2/full_callgraph_scan.py`（输出 `work/arch02a_full_callgraph.txt`）与 `m2/entry_api_scan.py`（`work/arch02a_entry_api.txt`），并用同规则的全源 BFS 脚本 `work/arch02a_paths.py` 取每条 hazard 的调用链，最后逐点实读源码交叉核对。**只读；未改驱动/检查器/模型/t29 文件。** 本清单是实施预备，正式 t30 以 fi-designer 的 t29 设计报告为准。

## 1. 扫描读数与差异说明

- `full_callgraph_scan.py`：解析 1000 个函数，从 `SvHandleVmExit` 可达 **127** 个；hazard（`MmGet*`）直接命中函数：`SvHandleVmExit`、`HvDecodeStoreGva`、`HvReadGuestPt`、`npt_get_pd`、`npt_get_pdpt`、`yghv_pt_read`、`yghv_guard_state_add`、`yghv_guard_state_pa_init`、`yghv_guard_target_page`、`yghv_protect_page_is_npt`、`yghv_protect_state_page`。
- `entry_api_scan.py`（仅 `yghv_hv.cpp`，不剥注释）报告 `SvHandleVmExit` 直接命中 `MmGetPhysicalAddress`/`MmGetVirtualForPhysical`；`SvHandleCpuid` 命中 `MmGetPhysicalAddress` 是**注释误报**（`yghv_hv.cpp:3627` 代码注释内出现该词；去注释的 full scan 与实读均无执行调用）。`SvHandleCpuid→SvDevirtualizeAllProcessors→SvFree*` 的 `ExFree/MmFree` 属既有 CPUID_UNLOAD 停止冷路径，不在本清单的 `MmGet*` 改造面（不改其语义）。
- 现有静态门禁的 island 根集是所有 `Sv*`（当前 `island_entry_check` 报 139 island functions/57 doors），高于 full scan 的 127；本清单以 full scan + BFS 路径为依据，并用 `irql_contract_check`/`island_alloc_check` 的 island 集交叉复核（139 集中包含下列全部函数）。
- 重要交叉核对：`yghv_protect_guest_va_to_pa` 本身不直接调 `MmGet*`，hazard 在它的 `yghv_pt_read`（`protect.c:505`）；`yghv_protect_control_walk_gpa` 的 hazard 同理由 `guest_va_to_pa→pt_read` 间接产生。其调用链必须按传递闭包列入，不能只看直接命中表。

## 2. 从 `SvHandleVmExit` 可达 / GIF=0 岛内的 `MmGet*` 逐点清单

“热路径”判定：**是** = 每次该退出/操作都可能执行，位于 VMEXIT 的 DISPATCH/GIF=0 路径；**条件/首次** = 只在特定分支或懒初始化首次调用时执行，但静态可达且可能发生在岛内；**PASSIVE 冷路径** = 不在 `SvHandleVmExit` 可达集，另行列于 §2.1，不需为 02a 改动。

| # | 位置（文件:行） | 函数 | 从 SvHandleVmExit 调用链 | 真热路径？ | 当前用途/问题 |
|---|---|---|---|---|---|
| R1 | `yghv_hv.cpp:3926` | `HvReadGuestPt` | `SvHandleVmExit→HvDecodeStoreGva→HvReadGuestPt` | 是（NPF DENY 解码的页表遍历；逐级调用） | `va=(UINT64*)MmGetVirtualForPhysical(pa)` 读取 guest PT 槽；NPF 热路径直接翻译，GIF=0 违规；`table_pa`/`index` 未检查对齐/越界/回绕 |
| R2 | `yghv_hv.cpp:3978` | `HvDecodeStoreGva` | `SvHandleVmExit→HvDecodeStoreGva` | 条件（`curCr3` 遍历失败后的诊断分支） | `if(!MmGetVirtualForPhysical(pml4pa)) return 16;` 仅探测 direct map 是否可用，却用翻译 API；应改为有界读取探测/直接移除依赖 |
| R3 | `yghv_hv.cpp:4025` | `HvDecodeStoreGva` | 同上（control walk 路径） | 条件（walk 失败后 CONTROL 校验路径） | `va=MmGetVirtualForPhysical(pa)` 读 15 字节指令（`gpa` 来自 control walk）；无边界/跨页校验 |
| R4 | `yghv_hv.cpp:4032` | `HvDecodeStoreGva` | 同上（正常 walk 路径） | 是（NPF DENY 且需要还原 faulting GVA 时） | `va=MmGetVirtualForPhysical(pa)` 读 15 字节指令（`gpa=guest_va_to_pa(curCr3,rip)`）；上面 :3953 仅排除 `rip&0xFFF > 0xFF0`，未处理 64 位回绕/PA 上限/读失败原因语义 |
| R5 | `yghv_hv.cpp:5562` | `SvHandleVmExit`（CR3/CR4 write 分支） | 直接 | 是（每次 CR3/CR4 写退出，DecodeAssist 字节缺失时） | `pa=gpa; va=MmGetVirtualForPhysical(pa)`，从 guest 取指读 `0x0F 0x22 /r` 以取得 `newCr`；`gpa` 来自 :5558 `yghv_protect_guest_va_to_pa(curCr3,rip)`。GIF=0 直接翻译；读 8 字节未检查 `gpa` 边界/跨页；失败必须走既有硬件 `ExitInfo1` 兜底，不能把错误值写 CR |
| R6 | `yghv_hv.cpp:6229` | `SvHandleVmExit`（guest state vmload 收尾） | 直接 | 条件/非 NPF 每退出（执行该收尾路径时每次；非普通退出热路径） | `__svm_vmload(MmGetPhysicalAddress(&VpData->GuestVmcb).QuadPart)`；在 GIF=0/DISPATCH 内重复翻译 VMCB PA；该 PA 已在 prepare `:6571` 计算、`:7072` 写入 `VpData->HostStackLayout.GuestVmcbPa`（并在 `:7065-7072`/`:7329-7335` 做非零/页对齐/<2^48 校验），可直接用缓存 |
| R7 | `protect.c:505` | `yghv_pt_read` | `SvHandleVmExit→{CR-write :5558 / HvDecodeStoreGva :3957,:4020 / SvHandleExceptionBp :4248 / SvHandleExceptionDb :4442 / yghv_protect_control_walk_gpa :1233}→yghv_protect_guest_va_to_pa→yghv_pt_read` | 是（以上全部路径，每个页表层一次） | `MmGetVirtualForPhysical(PHYSICAL_ADDRESS{.QuadPart=table_pa})` 读 64-bit guest 页表项；无 `table_pa` 页对齐/`index<512`/PA 上界/回绕/跨页校验；GIF=0 违规。单点改此函数即可覆盖所有 guest PT walk 调用者 |
| R8 | `protect.c:510` | `yghv_protect_guest_va_to_pa` | 同上（调用 R7 的包装） | 是（CR-write、NPF DENY HvDecodeStoreGva、BP/DB handler、control walk 均用） | 4 级/大页 guest walk；本身无 MmGet* 但通过 R7 触达；返回 GPA（0 失败）。修 R7 后自动无 hazard；需保留 4K/2M/1G 掩码与失败返回 0 语义 |
| R9 | `protect.c:274` | `yghv_protect_state_page` | `SvHandleVmExit→SvHandleExceptionDb(:4429 rehide_bare)→yghv_guard_do_hide→yghv_guard_mode_for→yghv_guard_state_page→yghv_protect_state_page` | 条件/首次（`static pa==0` 时懒初始化；后续缓存命中不调 API；但首次可能发生在岛内） | 首次 `pa=MmGetPhysicalAddress(&g_protect)` 并算 `hi`；`state_page` 是 guard 判定/PASSIVE hide 共用；应改全局缓存并由 PASSIVE load 初始化 |
| R10 | `protect.c:3017`、`:3019` | `yghv_protect_page_is_npt` | `SvHandleVmExit→SvHandleExceptionDb→yghv_guard_rehide_bare→yghv_guard_do_hide→yghv_guard_mode_for→yghv_guard_state_page→yghv_protect_page_is_npt` | 条件/首次（`static npt_pa/npt_alt_pa` 懒初始化） | 首次对 `&g_npt`/`&g_npt_alt` 调 `MmGetPhysicalAddress` 并缓存；后续仅比较；应改 PASSIVE 显式初始化，函数只读缓存 |
| R11 | `yghv_guard.c:525` | `yghv_guard_state_add` | `SvHandleVmExit→SvHandleExceptionDb→rehide_bare→yghv_guard_do_hide→yghv_guard_mode_for→yghv_guard_state_page→yghv_guard_state_pa_init(:584)→yghv_guard_state_add` | 条件/首次（`state_page` 懒调用 init；首次从岛内触发时 20+ 次 API） | 每个 guard 状态对象做一次 `MmGetPhysicalAddress(va)` 存 `g_state_objs[i].pa`；`state_page` 在每次岛内 mode_for 时会调用 `state_pa_init`（但其内部 `g_state_pa_ready` 只在首次通过） |
| R12 | `yghv_guard.c:571-574`（及 `:525` 的调用） | `yghv_guard_state_pa_init` | 同上 | 条件/首次（懒初始化） | 除 `state_add` 外又对 `g_code_start/g_code_size/g_decoy_pa/g_decoy_va` 再调 4 次 `MmGetPhysicalAddress`；应改为 PASSIVE load 显式初始化，`state_page` 不再调用它（未 ready fail-closed） |
| R13 | `yghv_guard.c:706-707`、`:713-714`、`:720-721` | `yghv_guard_target_page` | `SvHandleVmExit→SvHandleExceptionDb→rehide_bare→yghv_guard_do_hide→yghv_guard_mode_for→yghv_guard_target_page` | 条件（`do_hide` 的 `mode==AUTO` 才调用；#DB rehide 通常传已记录显式 mode，但静态图可达；hide_core PASSIVE 也走 AUTO） | 每次调用对 bp/frame/view 三张表各 2 次 `MmGetPhysicalAddress(va)`（共 6 次）重算页范围；应缓存三张表 `{lo,hi}`（PASSIVE 初始化，溢出安全计算），岛内只做数值比较 |
| R14 | `npt_core.c:594` | `npt_get_pdpt` | `SvHandleVmExit→…→npt_map_page/npt_set_page_perm/npt_write_entry/npt_translate/npt_read_entry/npt_get_entry/npt_get_pt_ref/npt_split_4k_safe/npt_page_is_large→npt_get_pd→npt_get_pdpt` | 是（每个 NPT leaf API；`p4` 的缓存缺失时触发） | `if (p4<512 && m->pdpt_va[p4]) return ...; else return MmGetVirtualForPhysical(pml4[p4].pfn<<12)`；`pdpt_va` 由 `npt_identity_map_range` 正常分配时填充，但 fallback 仍在岛内可达；应删除 fallback，缓存缺失返回 NULL fail-closed（`p4>=512` 也拒绝） |
| R15 | `npt_core.c:602` | `npt_get_pd` | `SvHandleVmExit→…→npt_get_pd`（所有 leaf API / `npt_get_pt_ref` / merge/cleanup 等） | 是（`pd_va[p2]` 缺失或 `p4!=0` 时触发 fallback） | `if (p4==0 && p2<512 && m->pd_va[p2]) return ...; else return MmGetVirtualForPhysical(pdpt[p2].pfn<<12)`；`pd_va` 仅对 p4==0 记录且 `npt_identity_map_range` 拒绝 >512GB（NPT_PML4_ENTRY_SPAN），合法配置不会需要 fallback；应 fail-closed 返回 NULL，并保证 `npt_identity_map_range` 所有分配同时填 `pdpt_va/pd_va`，不再用翻译 API |

### 2.1 同文件中不在 `SvHandleVmExit` 可达集 / 非岛内的 `MmGet*`（区分与处置）

| 位置 | 函数/上下文 | 分类与理由 |
|---|---|---|
| `yghv_hv.cpp:6571-6573`、`:6579-6581` | `SvPrepareForVirtualization`（PASSIVE，prepare 阶段） | 非 `SvHandleVmExit` 闭包（entry_api_scan 标为未在 Sv closure）；用于准备阶段计算 VMCB/共享页 PA。**不改**，但 R6 复用其结果 `HostStackLayout.GuestVmcbPa` |
| `yghv_hv.cpp:8151`、`:8165` | `SvBuildNestedPageTables`（PASSIVE 初始化） | 不在 `SvHandleVmExit` 闭包；非热路径，保留 |
| `npt_core.c:115`、`:119`、`:263`、`:499`、`:1058`、`:1069` | `npt_alloc_table` / `npt_va_to_pa` / `npt_reserve_init` / `npt_reserve_topup` / `npt_identity_map_range` | PASSIVE 初始化/分配路径；`npt_reserve_take` 使用预存 `s->pa`，`npt_split_4k_safe` 不用 `npt_va_to_pa`。**`npt_va_to_pa` 非热路径，02a 不需要改**；`npt_identity_map_range` 的两次 `MmGetVirtualForPhysical` 是缓存缺失 fallback，建议顺手改 fail-closed（`pdpt_va/pd_va` 正常已填） |
| `protect.c:536`、`:553` | `yghv_protect_resolve_va_for` | PASSIVE（`KeStackAttachProcess` + `MmGetPhysicalAddress` 目标进程）非岛内；保留 |
| `protect.c:1299`、`:1401` | protect 的 scratch/映射设置路径（PASSIVE control/protect 操作） | 不在 `SvHandleVmExit` 闭包；保留 |
| `protect.c:2340-2342`、`:2523` | hook install/remove（PASSIVE，持 `g_protect_lock`） | 配置路径；保留；可后续用缓存 func PA 但不属于 02a island hazard |
| `yghv_guard.c:181`、`:1263`、`:1397` | `yghv_guard_add_va`（PASSIVE）、`yghv_guard_decoy_init`（PASSIVE）、`yghv_guard_hide_core`（PASSIVE control IOCTL） | 不在 `SvHandleVmExit` 闭包；保留。`hide_core` 的 `MmGetPhysicalAddress(va)` 可复用 §3 的 guard table PA cache 以统一代码，但它不是 GIF=0 岛内 |
| `yghv_guard.c:571-574` 的 `state_pa_init` | 懒初始化函数本身 | 若按 §3 改为 PASSIVE load 显式调用并移除 `state_page` 岛内懒调用，则不再从 island 可达；保留其 PASSIVE 用途 |
| `main.c` / `mem_*.c` / `selftest.c` 等其余 `MmGet*` | PASSIVE load/测试/通道 | full_callgraph 不在 Sv 可达集；保留（`mem_island.c` 的 direct-map 读取是本次替代基础，见 §3） |

## 3. 可直接实施的替代方案草稿（按点）

### 3.1 公共基础：有界 direct-map 读取（`mem_island.c/.h`）

- 现有 `yghv_island_read/write` 已是“无调用、纯 load/store、可 DISPATCH/GIF=0”的设计，但当前 `yghv_island_init` 只在 control IOCTL 手动触发，且 `yghv_island_addr` 的校验不足：只检查 `va<MIN`、`va<base`，未检查 `len` 溢出、`pa+len` 回绕、物理上界、跨页、`base+pa+len` 上溢；`yghv_island_read` 对任意 `len` 调 `RtlCopyMemory`。
- **载入期初始化（PASSIVE）**：在 `DriverEntry`/PASSIVE 初始化（VMEX 启动前）用两块已知内核页（如非分页池/驱动自身页，`MmGetPhysicalAddress` 得到 PA；PASSIVE 允许）调用 `yghv_island_init(va_a,pa_a,va_b,pa_b)`；增加独立返回值/失败标志，若两对不一致或 base 非 kernel-half 则保持 `g_island_up=0`，所有岛内读 fail-closed（绝不回退 `MmGetVirtualForPhysical`）。
- **修 `yghv_island_addr`/`read`（草稿）**：
```c
#define YGHV_ISLAND_MAX_PA   (1ULL << 39)   /* 512GB，与 NPT_PML4_ENTRY_SPAN/identity 范围一致；t29 可另定 */
static int yghv_island_read_bounded(uint64_t pa, void *dst, SIZE_T len) {
    uint64_t base = (uint64_t)InterlockedCompareExchange64(&g_island_base, 0, 0);
    uint64_t last_pa, va, last_va;
    if (!g_island_up || !base || !dst || len == 0 || len > 0x1000 || pa == 0) goto refuse;
    last_pa = pa + ((uint64_t)len - 1ULL);
    if (last_pa < pa) goto refuse;                 /* 64-bit PA wrap */
    if (last_pa >= YGHV_ISLAND_MAX_PA) goto refuse; /* explicit physical bound */
    if ((pa >> 12) != (last_pa >> 12)) goto refuse; /* cross-page -> fail-closed (caller splits/fallback) */
    va = base + pa;
    last_va = va + ((uint64_t)len - 1ULL);
    if (va < base || va < YGHV_DIRECTMAP_MIN || last_va < va || last_va > YGHV_DIRECTMAP_MAX) goto refuse;
    RtlCopyMemory(dst, (const void *)(ULONG_PTR)va, len);
    InterlockedIncrement64(&g_island_reads); return 1;
refuse:
    InterlockedIncrement64(&g_island_refusals); return 0;
}
```
  `yghv_island_read` 改为调用该有界实现（或直接把边界逻辑内联进 `yghv_island_read`；注意不要让同一 helper 同时被岛内 `read` 与非岛 `write` 调用而额外制造 door，见 §4）。`yghv_island_write` 如保持非岛 PASSIVE 可保留自己的另一套边界包装；若也改为岛内用则必须同样做边界校验。`YGHV_ISLAND_MAX_PA` 是显式 fail-closed 上界；t29 若需更大物理范围，应在 PASSIVE 探测阶段确定真实最大值并写入只读全局，不能只写死当前 `DIRECTMAP_MAX`。
- 供各点复用的读取草稿：
  - 8 字节页表槽：`if (!table_pa || index >= 512 || (table_pa & 0xFFF)) return 0; uint64_t v; if (!yghv_island_read(table_pa + (index<<3), &v, 8)) return 0; return v;`（表项读取始终在单页内：`0xFF8+8=0x1000`；`table_pa` 掩码后页对齐）。
  - 15 字节指令：调用方先验证 `rip&0xFFF <= 0xFF0`（`HvDecodeStoreGva:3953` 已做）且 `gpa` 位于单页；`if (!yghv_island_read(gpa, ib, 15)) return 4;`；经校验的 PA 偏移与页内偏移一致，故 `gpa&0xFFF <= 0xFF0` 同样保证不跨页。
  - 8 字节 CR 取指：仅当 `(gpa & 0xFFF) <= 0xFF8` 才 `yghv_island_read(gpa, ib, 8)`；否则不读、保留 `inst=NULL` 走硬件 `ExitInfo1` 兜底（见 R5）。

### 3.2 R7/R8：`protect.c` 的 `yghv_pt_read` → direct-map 读取（所有 guest VA→GPA 调用者自动受益）

```c
static uint64_t yghv_pt_read(uint64_t table_pa, uint64_t index) {
    uint64_t v = 0;
    if (!table_pa || index >= 512ULL || (table_pa & 0xFFFULL)) return 0;
    if (!yghv_island_read(table_pa + (index << 3), &v, sizeof(v))) return 0;
    return v;
}
```
- `yghv_protect_guest_va_to_pa` 保持签名、4 级 walk、1GB/2MB 掩码、失败返回 0；建议对传入 `cr3`/`va` 的页表地址先做上述边界（`yghv_pt_read` 内做）。可额外在返回 GPA 前检查 `< YGHV_ISLAND_MAX_PA`（不满足返回 0）。这样 R7/R8 覆盖 `yghv_hv.cpp` 的 CR-write (:5558)、`HvDecodeStoreGva` (:3957/:4020)、`SvHandleExceptionBp` (:4248)、`SvHandleExceptionDb` (:4442)、`yghv_protect_control_walk_gpa` (:1233) 全部路径，且**不新增对 yghv_hv.cpp 的批量改动**。
- 若 `yghv_island_read` 未 ready 或边界失败：`yghv_pt_read` 返回 0 → `guest_va_to_pa` 返回 0 → 各调用者按现有失败路径处理（CR-write 走 ExitInfo1 硬件兜底；HvDecodeStoreGva 返回 DG_WALK_FAIL/既有 reason；BP/DB 走既有 `gpa=0`/已记录 arm-time gpa 兜底）。不引入错误翻译回退。

### 3.3 R1/R2/R3/R4：`HvReadGuestPt` 与 `HvDecodeStoreGva`

- `HvReadGuestPt`（:3919-3930）：替换为 `if (!table_pa || index >= 512) return 0; uint64_t v; if (!yghv_island_read(table_pa + (index<<3), &v, 8)) return 0; return v;`（保留 page 对齐 masking：`table_pa` 已是 PFN<<12）。
- `HvDecodeStoreGva` 诊断 probe :3978：用 `uint64_t probe; if (!yghv_island_read(curCr3 & PT_ADDR_MASK, &probe, 8)) { if(auxOut)*auxOut=curCr3 & mask; return 16; }` 取代 `MmGetVirtualForPhysical(pml4pa)`；不改变 `auxOut` 语义（仍写入 PML4 PA）。
- :4025 与 :4032 的 15 字节取指：`if (!yghv_island_read(gpa, ib, 15)) return 4;`（`DG_NO_DIRECTMAP` 原因码含义变为“bounded direct-map 读失败”，仍返回 4）。:3953 的页尾检查保留；建议再在读取前确认 `gpa & 0xFFF <= 0xFF0`（正常 walk 保留 rip 页内偏移，但防御性验证）。
- 不改变后续 opcode/ModRM/SIB/FS-GS 解码、失败 reason、`*gva` 输出、`*aux` 输出；`HvDecodeStoreGva` 调用者 NPF DENY 仍按 `dReason==0` 设置 CR2/EventInj（:5408-5424）。

### 3.4 R5：`SvHandleVmExit` CR-write 自取指 :5558+:5562

```c
UINT8 n = VpData->GuestVmcb.ControlArea.NumOfBytesFetched;
if (n > 0) { /* unchanged: copy DecodeAssist bytes into ib; inst = ib */ }
else if (curCr3 != 0) {
    UINT64 gpa = yghv_protect_guest_va_to_pa(curCr3, rip);
    if (gpa && ((gpa & 0xFFFULL) <= 0xFF8ULL)) {
        if (yghv_island_read(gpa, ib, 8)) inst = ib;
    }
    /* if gpa==0 / page-cross / direct-map refusal: inst stays NULL -> hardware ExitInfo1 fallback */
}
```
- 保留 DecodeAssist 优先级、`[REX] 0F 22 /r` 解码规则、`rm==4` 拒绝、`newCr` 从 `guestContext.VpRegs` 取值的索引；`!ok` 时既有 `ExitInfo1` 主兜底（:5584-5604）不变。
- 边界：禁止从 `gpa` 读跨页 8 字节；若指令位于物理页最后 7 字节（页内偏移 `0xFF9..0xFFF`）则不再自取指，直接走硬件字段（原 `MmGetVirtualForPhysical` 可直接跨页读 VA；这是严格 fail-closed 的行为差异，硬件路径是代码声称的 PRIMARY 兜底，需在 t29/报告记录）。也可选：若必须支持页边界，以两次有界单页读取拼 8 字节（每页均过边界校验）并在 t29 明确；默认建议 fail-closed。
- 不改 CR 模拟顺序：仍 `StateSaveArea.Cr3/Cr4 = newCr`、`Padding1` 更新、`TlbControl=1`、`StateSaveArea.Rip = ControlArea.NRip`；不新增/修改 EventInj（CR 写分支不注入 #PF），不改 `Cr2`；失败/不支持 CR index 的 sentry/degrade/bugcheck 保持原样。

### 3.5 R6：`SvHandleVmExit` vmload :6229 改用缓存 PA

```c
/* prepare :6571/:7072 already computed+validated this per-VPD value; no translation API here */
UINT64 guestVmcbPa = VpData->HostStackLayout.GuestVmcbPa;
if (guestVmcbPa == 0 || (guestVmcbPa & 0xFFFULL) != 0 || guestVmcbPa >= (1ULL << 48)) {
    /* fail-closed: record sentry/trace and do not issue vmload with a bad PA; t29 to specify exact existing abort/degrade path */
}
__svm_vmload(guestVmcbPa);
```
- `HostStackLayout.GuestVmcbPa`（VPD+0x5FD0，现有 static_assert `yghv_hv.cpp:657-659` 冻结；不要改 VPD 布局/偏移或 asm）。确认赋值仅 prepare `:7072`（`rg` 核对仅一处写入），`SvPrepareForVirtualization` 的 `guestVmcbPa` 来自 `MmGetPhysicalAddress(&VpData->GuestVmcb)`（PASSIVE）并在 `:7065-7072` 校验；`SvVirtualizeProcessor` 在 launch 前 `:7329-7335` 再校验。故缓存值与当前 `MmGetPhysicalAddress` 同源同值、页对齐、<2^48。
- 对该收尾路径的失败语义 t29 需明确（例如沿用已有 VMEXIT 返回/停止处理，绝不可把 0/坏 PA 传入 `__svm_vmload`）；不改 `__svm_stgi`、`_disable`、EFER.SVME 清除、RFLAGS 恢复顺序。

### 3.6 R9/R10/R11/R12/R13：`protect.c`/`yghv_guard.c` 的 lazily cached PA → PASSIVE 预缓存

- **`yghv_protect_state_page`（R9）**：在 `protect.c` 顶层加 `static uint64_t g_protect_state_pa, g_protect_state_hi; static volatile LONG g_protect_state_pa_ready;`；新增 PASSIVE `void yghv_protect_pa_cache_init(void)`（由 `yghv_protect_init`/DriverEntry 在 VMEX 启动前调用）：
  `uint64_t pa=(uint64_t)MmGetPhysicalAddress(&g_protect).QuadPart & ~0xFFFULL; g_protect_state_pa=pa; g_protect_state_hi=(pa + sizeof(g_protect)-1) & ~0xFFFULL; InterlockedExchange(&g_protect_state_pa_ready,1);`（若 `pa==0` 保持 not ready）。`yghv_protect_state_page` 只读 ready/两个全局，未 ready 返回 0（fail-closed，绝不调用 API）；移除函数内 `extern MmGetPhysicalAddress` 与 lazy `static pa`。
- **`yghv_protect_page_is_npt`（R10）**：将 `static uint64_t npt_pa, npt_alt_pa` 提升为文件级；在同一个 PASSIVE init 中计算 `g_npt_pa_base = MmGetPhysicalAddress(&g_npt).QuadPart & ~0xFFFULL`、`g_npt_alt_pa_base = MmGetPhysicalAddress(&g_npt_alt).QuadPart & ~0xFFFULL`、ready 标志；函数只比较 `(phys_page&~0xFFFULL)` 与两个缓存值；未 ready 返回 0。保留“先取 PA 再比较”的 NAMING 规则注释。
- **`yghv_guard_state_page`/`state_pa_init`/`state_add`（R11/R12）**：`yghv_guard_state_pa_init()` 改为仅在 PASSIVE load 初始化阶段调用（`yghv_guard_init`/DriverEntry 在 VMEX 前；`yghv_guard_state_why` 也不要在运行时懒调 API，若 ready 直接读；可在 `state_why` 保留仅在 PASSIVE 下调用 init 的守卫或由 main 保证）；`yghv_guard_state_page` **删除 `:584` 的 `yghv_guard_state_pa_init()` 调用**，改为 `if (!InterlockedCompareExchange(&g_state_pa_ready,0,0)) return 0;`（fail-closed “not covered”，与原翻译失败返回 0 的保守行为一致，避免首次岛内翻译）。`state_add` 的 `MmGetPhysicalAddress(va)` 保留但只会在 PASSIVE init 运行；`g_state_pa_ready` 在全部条目/标量计算完后用 `InterlockedExchange(...,1)` 发布（现有顺序保持）。
- **`yghv_guard_target_page`（R13）**：新增 `typedef struct { uint64_t lo_page, hi_page; volatile LONG ready; }` 三槽缓存（bp/frame/view）；PASSIVE 初始化（同一 load init 或 `yghv_guard_state_pa_init` 尾部，在表 VA 已可用之后）对每表 `va/bytes` 调 `MmGetPhysicalAddress(va)` 一次，按 `lo=pa&~0xFFF; last=pa+bytes-1; if(last<pa) fail; hi=last&~0xFFF;` 计算并发布 ready。`yghv_guard_target_page` 只遍历 3 个缓存区间做比较；未 ready 返回 0（fail-closed 不认领）；函数内删除 6 次 `MmGetPhysicalAddress`。`yghv_guard_hide_core`（PASSIVE :1397）可复用同一缓存（非必需；PASSIVE 不在 02a 岛内）。
- **`yghv_guard_add_va`（:181）/`decoy_init`（:1263）**：PASSIVE-only，保留；不需要 02a 修改（若 t29 要求“全源码无懒翻译”可另列）。

### 3.7 R14/R15：`npt_get_pdpt` / `npt_get_pd` 删除 fallback 翻译

```c
static npt_entry_t *npt_get_pdpt(npt_mgr_t *m, uint32_t p4) {
    if (!m || !m->pml4_va || p4 >= 512 || !m->pml4_va[p4].present) return NULL;
    return m->pdpt_va[p4];   /* NULL if not cached: fail-closed, never translate */
}
static npt_entry_t *npt_get_pd(npt_mgr_t *m, uint32_t p4, uint32_t p2) {
    npt_entry_t *pdpt = npt_get_pdpt(m, p4);
    if (!pdpt || p2 >= 512 || !pdpt[p2].present) return NULL;
    if (p4 == 0) return m->pd_va[p2];  /* NULL if not cached: fail-closed */
    return NULL;  /* NPT_PML4_ENTRY_SPAN forbids p4>0 (identity map <=512GB) */
}
```
- 保证 `npt_identity_map_range` 在创建 pdpt/pd 时同步写 `pdpt_va[p4]`/`pd_va[p2]`（现有代码已做；只删 `:1058`/`:1069` 的 `MmGetVirtualForPhysical` fallback，改为 fail-closed 返回错误并保留 errno/status 语义）。若未来支持 >512GB/p4>0，必须新增显式 PD VA 缓存数组/分配链，不能用翻译 API。
- 影响面：`npt_get_pdpt/pd` 是 `npt_map_page/set_page_perm/translate/write_entry/read_entry/get_entry/merge/split/get_pt_ref/page_is_large/exclude_self` 的公共路径；删除 fallback 后所有 NPT leaf API 不再含 `MmGetVirtualForPhysical`（`island_alloc/write/irql/passive` 与 `source` 检查应保持 PASS）。
- `npt_va_to_pa`（:119）：不在岛内可达（仅 PASSIVE `npt_identity_map_range`/`npt_split_2mb_to_4kb` 等）；`npt_reserve_init/topup` 的 `MmGetPhysicalAddress` 也是 PASSIVE 预存；02a 不改，需在 t29 注明保持 PASSIVE-only（不要被 `npt_split_4k_safe` 调用；它已用 `h.pa`）。

## 4. 预计改动文件/函数、风险、可能新增门禁入口

| 文件 | 预计改动函数 | 内容 |
|---|---|---|
| `hv/mem/mem_island.c` / `.h` | `yghv_island_addr`/`yghv_island_read`（可加内部 bounded helper；`yghv_island_init` 文档） | 严格边界校验（len/PA 回绕/上限/跨页/VA 回绕/规范高半区）；载入期 PASSIVE 初始化由 main 调用；保留现有 `yghv_island_write` 非岛语义 |
| `hv/protect.c` | `yghv_pt_read`、新增 `yghv_protect_pa_cache_init`、`yghv_protect_state_page`、`yghv_protect_page_is_npt` | direct-map 页表读；state/NPT PA 缓存改全局 + PASSIVE init；移除函数内 lazy API |
| `hv/features/yghv_guard.c` | `yghv_guard_state_pa_init`、`yghv_guard_state_page`、`yghv_guard_target_page`、可选 `yghv_guard_hide_core` | 仅在 PASSIVE load 调 `state_pa_init`，state_page 不懒调；target table 三槽 `{lo,hi}` 缓存；`g_state_ready` fail-closed；复用缓存 |
| `hv/arch/yghv_hv.cpp` | `HvReadGuestPt`、`HvDecodeStoreGva`、`SvHandleVmExit`（CR-write :5562、vmload :6229） | 全部改有界 `yghv_island_read` / 缓存 `HostStackLayout.GuestVmcbPa`；不改变退出状态机/解码兜底 |
| `hv/arch/npt_core.c`（`.h` 若有声明调整） | `npt_get_pdpt`、`npt_get_pd`（`npt_identity_map_range` 可选同步清理） | 删 fallback `MmGetVirtualForPhysical`，缓存缺失 return NULL；不动 leaf API 语义 |
| `hv/main.c`（或既有 PASSIVE 初始化入口） | DriverEntry/load init 顺序：新增调用 `yghv_island_init(probe pairs)`、`yghv_protect_pa_cache_init`、`yghv_guard_pa_cache_init`（具体函数名/位置由 t29 定） | 必须在 `YghvHvEntry`/首个 VMEX 前、相关对象/表可用后；失败使岛内读 fail-closed，不得回退翻译 API |

**可能新增的检查器入口（必须显式报告，禁止宏/forceinline 隐藏）**：
- `island_entry_check.ps1` 会把任何从岛内函数调用、且原先非岛的跨函数目标计为新 door：最可能新增的是 **`yghv_island_read`（现有 mem_island.c 导出，原仅 control PASSIVE 调用）** 被 `yghv_pt_read`/`HvReadGuestPt`/`HvDecodeStoreGva`/`SvHandleVmExit` 调用；`control_device.c` 原先已调用 `yghv_island_read`，它成为 island 后会产生 `yghv_island_read <- control_device(PASSIVE)` 一条新 door，预计预算 57→58。
- 若 `yghv_island_read` 继续调用共享的 `yghv_island_addr`，而 `yghv_island_write`（仍非岛）也调用 `yghv_island_addr`，则 `yghv_island_addr` 也会成 island，新增 `yghv_island_addr <- yghv_island_write`（+1 door，可能到 59）。**建议把边界检查内联进 `yghv_island_read`（或拆出仅供 read 使用的 helper），让 write 保留自己的非岛路径/helper，避免第二个不必要 door**；不要用宏/forceinline/改名逃避计数。若 t29 选择其它设计仍产生新 door，须由 captain 明确批准 `$maxEntryEdges` 并说明原因，复审后重跑门禁。
- `island_alloc_check`/`island_write_check`/`irql_contract_check`/`passive_api_check`：`yghv_island_read` 进入 island 后必须通过：plain `RtlCopyMemory`（无 MmAllocate/MmFree/KeWait/锁）；不得调用 `yghv_pa_read`（`MmCopyMemory` 在 mem_island.h 注释中为 APC/PASSIVE 上限，不可在 DISPATCH/GIF=0 用）或任何 `MmGet*`。运行后以实际 gate 输出为准；`island_entry_check` 应报实际 door 数（预计 58；不得再出现宏隐藏）。

**主要风险点**：
1. `yghv_island_init` 目前未被 load 自动调用；若 t30 忘记在 PASSIVE 初始化且 CR/NPF 先运行，所有 direct-map 读 fail-closed → CR-write 只好走硬件兜底（功能应可继续，但自取指/解码路径失效）、NPF DENY GVA 回落 CR2=0（既有 fallback）、BP/DB `guest_va_to_pa` 返回 0 的行为需回归；必须在 load 完成两个独立 probe 验证并使 `g_island_up=1`。若 probe 页不在 direct map/机器布局不支持，需 t29 定义可接受的降级策略（仍不得用翻译 API 在岛内）。
2. 跨页 fail-closed 改变 CR-write 在页尾最后 7 字节的自取指行为（改走硬件 ExitInfo1；原有 PRIMARY 兜底），需在 t29 模型/报告中明确并用 `cr_decode_model.py` 回归；`HvDecodeStoreGva` 已有 15 字节页界检查，保持不变。
3. `npt_get_pdpt/pd` 删 fallback 后，任何绕过 `npt_identity_map_range` 手工填 pml4 但未填 `pdpt_va/pd_va` 的路径（如测试/旧代码/部分初始化）将返回 NOT_FOUND/NULL；需确认所有合法 NPT 表创建都记录直接 VA（当前 `npt_identity_map_range`/`npt_init` 已记录；`npt_core` 其他直接写 pml4 的地方要 t29/实现审查）。
4. Guard 缓存初始化必须在表 ready 后、VMEX 启动前完成；`g_state_pa_ready`/table PA cache 未 ready 时 `state_page/target_page` 返回 0 会让 guard 的“状态/目标页拒绝”暂时不生效（可能允许 hide 自己的表），所以初始化顺序和失败处理必须谨慎，建议 init 失败在 load 阶段显式报错/禁止 hide（而非静默运行）。`yghv_protect_state_page/page_is_npt` 未 ready 返回 0 同理（只影响 hide 拒绝，不直接影响 NPT 正确性）。
5. `yghv_island_read` 的 `YGHV_ISLAND_MAX_PA` 若小于实际需要（如 >512GB 物理内存上的某些页），会 fail-closed 导致 `guest_va_to_pa`/NPT 检测失败；t29 应以 probe/启动内存信息确认上限或与 NPT identity range 一致并在报告说明。
6. `SvHandleVmExit:6229` 使用 `HostStackLayout.GuestVmcbPa` 前要确认它未被其他路径清零/覆盖（当前仅 prepare 一处写）；若在失败/未准备路径到达，需基于现有 abort/degrade 语义 fail-closed，不可把 0 传 vmload。

## 5. 必须保持不变的退出顺序 / RIP / NRIP / EventInj / Cr2 / ABI 清单（t30 回归断言）

1. **入口 ABI/栈**：`SvHandleVmExit(PVIRTUAL_PROCESSOR_DATA VpData, PGUEST_CONTEXT GuestContext)` 的调用约定、参数寄存器/返回 BOOLEAN (AL) 与 `yghv_hv_x64.asm:402` 调用/`test al,al` 判定不变；XMM0–5 红区保存/POPAQ/PUSHAQ 布局不变；`VPD` 与 `GUEST_CONTEXT` 所有 static_assert 偏移（尤其 `HostStackLayout.GuestVmcbPa` VPD+0x5FD0）不变；不改 `HostStackLayout`/asm。
2. **RIP/NRIP**：NPF DENY 分支保持 saved RIP 指向故障指令（不改为 NRip；写重执行语义保留）；CR3/CR4 write 分支保持 `StateSaveArea.Rip = ControlArea.NRip`；其它分支的 RIP 赋值/不赋值均不变；自取指/解码失败不改变 RIP 处理。
3. **EventInj**：NPF DENY 仍设置 `EventInj = (1<<31)|(3<<8)|(1<<11)|0x0E|(ec<<32)`，`haveGva` 时 ec 从 ExitInfo1 bits 0/1/2 得到，失败时 ec=0x2|0x4(P=0,W=1,U=1)；EventInj 其他既有设置分支（NPF ALLOW 等）不变；CR-write 路径不新增/修改 EventInj；HvDecodeStoreGva 返回 `dReason==0` 与 `gva` 的判定保持。
4. **Cr2**：NPF DENY 仍 `StateSaveArea.Cr2 = haveGva ? gva : 0`；decode 失败回退行为一致（direct-map 失败映射到既有 reason/`haveGva=false`）；CR3/CR4 分支不写 Cr2；其他分支不新增 Cr2 写入。
5. **CR 写语义顺序**：先解码 `newCr`（DecodeAssist → 自取指 → `ExitInfo1` 硬件兜底；字节规则 `0F 22 /r`/`REX 0F 22 /r`，`rm==4` 拒绝），再按 `crIdx==3` 更新 `Cr3`/`Padding1`/可选 fake-alt 切回；`crIdx==4` 更新 `Cr4`；其他 index 进入原 sentry/fail-degrade/BAD_CR bugcheck 路径；最后 `TlbControl=1`、`Rip=NRip` 顺序不变；`newCr` 扩展寄存器/E1 bit63 规则不变。
6. **NPF DENY 顺序**：`HvDecodeStoreGva` 调用 → `haveGva` → 设置 `Cr2` → `EventInj` → `g_yghv_hvLastProtectHit=gpa` → deny ring 原子 reservation `InterlockedAdd(g_yghv_hvDenyIdx,6)-6`、`slot+6<=192` 与 6 槽布局（`curCr3,gpa,Cpl,gva或0xDEAD0000|reason,Rip,dAux`）完整保留；不改变 `break`/返回继续语义。
7. **GIF/IRQL/锁**：GIF=0、DISPATCH 下仍只有 plain load/store、原子/读表算术；不引入 `MmCopyMemory`、`MmGetVirtualForPhysical`、`MmGetPhysicalAddress`、分配/释放、阻塞锁、`KeWait*`、睡眠、`KeDelay`；`yghv_protect_guest_va_to_pa`/`yghv_pt_read`/`HvReadGuestPt`/`HvDecodeStoreGva`/CR 写路径仍可在 `SvHandleVmExit` 上下文执行；直接映射读失败走既有失败/兜底。
8. **NPT 语义**：`npt_get_pdpt/pd` 只读缓存 VA；缓存缺失 fail-closed 返回 NULL，不改变 NPT 映射/权限/split/merge 语义、不改变公开签名/拒绝码/计数；`npt_va_to_pa`/reserve init/topup 仍 PASSIVE-only 不变。
9. **Guard/protect 语义**：`yghv_protect_state_page`/`page_is_npt`/`yghv_guard_state_page`/`target_page` 的页范围比较/返回值与 `state_why` 位掩码保持；缓存未 ready 时 fail-closed（return 0）不虚假认领；`g_state_objs` 20+ 条目和 `g_state_pa_*` 标量完整；decoy/hide 行为在 PASSIVE 不变。
10. **构建/门禁契约**：不改 asm、不改 build.bat flags（`YGHV_BAREMETAL_STEP=206`+coexist+gnpt）；`island_alloc_check/island_write_check/irql_contract_check/passive_api_check/island_entry_check/eol_check/source_citation_check` 全 PASS；新增 door 必须显式报告并经批准更新预算（不得宏/forceinline 隐藏）；未实机前只报告构建/静态/模型，不把期望写成实测。

## 6. 只读证据位置

- `work/arch02a_full_callgraph.txt`（full_callgraph_scan.py 原始输出）；`work/arch02a_entry_api.txt`（entry_api_scan.py 原始输出）；`work/arch02a_paths.py`（只读 BFS 调用链辅助脚本）。本预备清单未修改任何源码/构建/测试/文档（除新增本报告），未构建/未上机/未部署。
