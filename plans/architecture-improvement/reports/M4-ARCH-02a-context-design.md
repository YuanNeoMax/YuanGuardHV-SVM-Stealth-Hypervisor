# M4 ARCH-02a 设计规格：GIF=0 上下文原语与有界读取（缓存 PA 替代 MM 翻译）

- 日期：2026-12-20（本地）
- 角色：fi-designer（设计 + 离线模型；**只读源码，未改驱动**）
- 证据类别：静态源码/当前全源调用图扫描（`m2/full_callgraph_scan.py`：1000 个函数定义，`SvHandleVmExit` 可达 127 个；captain 最新扫描）+ 离线模型（`m4/context_cache_model.py`）；无实现/构建/实机证据。
- 依据：`plans/architecture-improvement/README.md` M4 节；`m2/ARCH-02-vmexit-context.md`（§7-§9）；`m2/prototype/cr_decode_pure.h`；`m2/cr_decode_model.py`、`m2/island_range_model.py`；`reports/M4-ARCH-01c-*.md`；当前 `YuanGuardHV/hv/arch/npt_core.c`（`74E30E3E…`/1986 行）、`hv/common/npt.h`、`hv/arch/yghv_hv.cpp`、`hv/protect.c`、`hv/features/yghv_guard.c`、`hv/mem/mem_island.c`。

## 1. 范围与结论摘要

**目标**：ARCH-02a 只移除 GIF=0 VMEXIT 热路径上的 MM 翻译调用（`MmGetPhysicalAddress` / `MmGetVirtualForPhysical`），以 PASSIVE 时已验证的 direct-map 物理窗口/缓存 PA + 有界读取替代；保持退出顺序、RIP/NRIP、EventInj/Cr2 归属、VMCB/VPD/汇编 ABI 与既有成功语义不变。

**本设计结论**：
1. 现有 `mem_island` 仅有 base+pa 的粗略检查，不能拒跨 RAM 区间、未对齐、跨页或 PT/MMIO 页；本设计硬化/新增 `yghv_ctx_read_phys` 与 `yghv_ctx_guest_va_to_pa`（bounded direct-map reads），在 PASSIVE 记录已验证的 direct-map base + 物理 RAM 区间列表，岛内只做范围校验 + 纯 load，无 MM/锁/等待/分配。
2. 所有当前从 `SvHandleVmExit` 可达的 MmGet* hazard 分三类：**热路径必须移除**（CR 自取指、NPF GVA 解码/guest PT walk、NPT lookup 的 MmGetVirtualForPhysical 回退、guard/protect 的懒 MmGetPhysicalAddress、vmload 的 MmGetPhysicalAddress）、**显式 fatal/退出协议保留**（Bad-CR 的 KeBugCheckEx、既有 IRQL/STGI/unload 分支）、**冷路径/初始化保留但移出岛可达**（guard state_add/state_pa_init、protect resolve_va_for/IOCTL/fake 等仅 PASSIVE；需给出不可达证明/静态门禁）。
3. NPT 查表：`pdpt_va[]`/`pd_va[]` 已是 manager 的 direct VA 缓存，`pt_reg` 已是 registry VA；删除 `npt_get_pdpt/pd` 的 MmGetVirtualForPhysical 回退，未命中/越界 fail-closed 返回 NULL（既有调用者映射为 NOT_FOUND/0/miss），初始化按“先填缓存指针、后发布 present 项”的屏障顺序。`npt_va_to_pa` 仅 PASSIVE init/identity_map/split_2mb 可达（当前 127 可达集无调用者），保留冷路径并注明；如需可缓存表 PA。
4. guard/protect 的 MmGetPhysicalAddress 从热路径移除：新增 PASSIVE `yghv_guard_pa_init`/`yghv_protect_pa_init` 在启动/使能前一次性解析 state_objs、target tables、protect/manager 页 PA 并发布；热函数只读缓存，未就绪 fail-closed 返回保守拒绝（1）并计数，不再懒初始化；`state_add/state_pa_init`、`yghv_protect_resolve_va_for` 等保留为 PASSIVE/cold 并须满足静态不可达/显式入口约束。
5. CR-write/NPF 语义保持：CR 路径只替换自取指来源（DecodeAssist 优先，缺失走 bounded guest walk + per-page direct-map read；失败硬件 ExitInfo1 fallback），仍只改 CR3/CR4、Padding1、fake-alt/TLB、最后 Rip=NRip，不写 Cr2/EventInj；NPF DENY 仍由 `haveGva=(reason==0)` 决定 `Cr2=gva` 或 0、EventInj P/W/U/vec 字节，失败回退 P=0 ec=0x6；vmload PA 取已缓存 `HostStackLayout.GuestVmcbPa`，不改 VPD/VMCB/asm 偏移。

## 2. 当前可达集与 hazard 分类（静态，逐点核对）

### 2.1 扫描基线

- `python plans/architecture-improvement/m2/full_callgraph_scan.py` 本轮独立运行：`total functions parsed: 1000`、`reachable from SvHandleVmExit: 127`；可达 `Sv*`：`SvHandleCpuid, SvHandleExceptionBp, SvHandleExceptionDb, SvHandleMsrAccess, SvHandleVmExit, SvHandleVmrun, SvInjectGeneralProtectionException`。
- 扫描命中的直接 hazard（函数 -> API）：

| 函数 | 命中 API | 当前调用链（源/行） | 分类 |
|---|---|---|---|
| `SvHandleVmExit` | `MmGetVirtualForPhysical`（CR 自取指）、`MmGetPhysicalAddress`（vmload）、`KeBugCheckEx`、`KeRaiseIrqlToDpcLevel/KeLowerIrql`、`__svm_stgi` | `SvHandleVmExit`（`yghv_hv.cpp:2645` 起）直接调用；CR 自取指 `:5562`，vmload `:6229`；Bad CR fatal `:5648`；STGI `:6238` | **MmGetVirtualForPhysical/MmGetPhysicalAddress：热路径必须移除**；KeBugCheckEx/IRQL/STGI：显式 fatal/退出协议保留（§2.3） |
| `HvDecodeStoreGva` | `MmGetVirtualForPhysical` | `SvHandleVmExit` → `HvDecodeStoreGva`（`yghv_hv.cpp:3932`，NPF DENY `:5409`）；内部经 `HvReadGuestPt`（`:3919-3929`）、`:3978/4025/4032` | **热路径必须移除**（NPF DENY 真实可达；失败回退语义保留） |
| `HvReadGuestPt` | `MmGetVirtualForPhysical` | `SvHandleVmExit → HvDecodeStoreGva → HvReadGuestPt`（`yghv_hv.cpp:3926`） | **热路径必须移除**，改为 bounded PT entry read |
| `yghv_pt_read` | `MmGetVirtualForPhysical` | `SvHandleVmExit → yghv_protect_guest_va_to_pa`（`protect.c:510`）→ `yghv_pt_read`（`protect.c:502/505`）；CR 自取指与 NPF 解码均经此 | **热路径必须移除**，改为 direct-map 有界 PT 读；`yghv_protect_guest_va_to_pa` 保留 API/返回值语义 |
| `npt_get_pdpt` | `MmGetVirtualForPhysical` | `SvHandleVmExit → yghv_guard_remap_bare → npt_split_4k_safe → npt_get_pd → npt_get_pdpt`（`npt_core.c:591-603`） | **热路径必须移除**，使用 `pdpt_va[]` 缓存；缺失 NULL fail-closed |
| `npt_get_pd` | `MmGetVirtualForPhysical` | 同上 `:598-604`；也被所有 NPT reader/leaf APIs 调用 | **热路径必须移除**，使用 `pd_va[]`（p4==0/p2<512）缓存；缺失 NULL fail-closed |
| `yghv_guard_state_pa_init` | `MmGetPhysicalAddress` | `SvHandleVmExit → SvHandleExceptionDb → yghv_guard_rehide_bare/do_hide/mode_for → yghv_guard_state_page`（`yghv_guard.c:580`）→ `state_pa_init`（`:532-577`，`state_add` 内 `:525/571-574`） | **热路径必须移除懒初始化**：改为 PASSIVE 启动前一次性 init；冷 helper 保留，但不得由岛内调用；未就绪 fail-closed |
| `yghv_guard_state_add` | `MmGetPhysicalAddress` | 仅由 `yghv_guard_state_pa_init` 调用（`yghv_guard.c:516-529`） | **初始化冷路径保留**（在 state_pa_init PASSIVE 中）；从 hot reachable 移除 |
| `yghv_guard_target_page` | `MmGetPhysicalAddress` | `SvHandleVmExit → SvHandleExceptionDb → yghv_guard_rehide_bare → do_hide → mode_for → guard_target_page`（`yghv_guard.c:666-726`，`706-721` 每次调用解析 3 张表） | **热路径必须移除**：precache table PA/bytes；未就绪 fail-closed 返回1（保守拒绝） |
| `yghv_protect_page_is_npt` | `MmGetPhysicalAddress` | `SvHandleVmExit → ... → guard_state_page → protect_page_is_npt`（`protect.c:3009-3025`，`3017/3019` 懒解析 NPT manager 页） | **热路径必须移除**：PASSIVE 预解析 `npt_pa/npt_alt_pa`；热路径纯比较，未就绪返回1 |
| `yghv_protect_state_page` | `MmGetPhysicalAddress` | `SvHandleVmExit → ... → guard_state_page → protect_state_page`（`protect.c:268-286`，`:274` 懒解析 `g_protect`） | **热路径必须移除**：PASSIVE 预解析并缓存 span；热路径纯比较，未就绪返回1 |
| `npt_va_to_pa` | `MmGetPhysicalAddress` | 仅在 `npt_core.c:1017` `npt_init`、`:1053/:1064` `npt_identity_map_range`、`:1187` `npt_split_2mb_to_4kb`（`protect.c:1133` 附近调用）出现；当前 127 可达集无调用者 | **冷/初始化 PASSIVE 保留**（无需岛内替代）；实现后静态门禁需持续证明不可从 VMEXIT 到达；如未来进入热路径则改为预存表 PA（§4.3） |

- 其它 MmGet* 站点分类（不是当前 `SvHandleVmExit` 可达 hazard，但必须保留可证明的冷路径隔离）：
  - `yghv_hv.cpp:6571-6581`（`MmGetPhysicalAddress(&VpData->GuestVmcb/HostVmcb/HostStateArea/Pml4Entries/MsrPermissionsMap)`）在 VPD prepare 初始化（PASSIVE）中；`:8151/8165` 为相关初始化/自检路径，保持 PASSIVE，不新增岛内调用。
  - `protect.c:536/553`（`yghv_protect_resolve_va_for`，`KeStackAttachProcess`/`MmCopyVirtualMemory` 本身要求 PASSIVE）、`:1299/:1401`（fake/arm 路径）、`:2340/2342/:2523`（其它 protect 辅助）当前不在 `SvHandleVmExit` 127 可达集的 hazard caller 列表；保留 cold/PASSIVE，须由静态门禁/调用图确认不进入岛内；若进入须按本节缓存方案处理。
  - `yghv_guard.c:181/1263/1397` 的其它 `MmGetPhysicalAddress` 站点不在当前 hazard caller 集合；保持 cold/初始化；不得被 hot guard path 重新引入。
  - `npt_core.c:594/602`（`npt_get_pdpt/pd` 回退）、`:1058/1069`（`npt_identity_map_range` 的 MmGetVirtualForPhysical 备用；identity map 限制 p4=0 且 PASSIVE load-time）与 `npt_va_to_pa` 一并按 §4 处理：热路径回退删除；identity_map 备用建议删除/改为缓存缺失 fail-closed（init 失败），不给岛内增加任何 fallback。
  - `protect.c:505 yghv_pt_read` 替换后，`yghv_protect_guest_va_to_pa` 里所有 guest PT 读均用 §3 的 bounded direct-map read，不再有 `MmGetVirtualForPhysical`；原 `HvDecodeStoreGva` 的前置探针 `MmGetVirtualForPhysical(pml4pa)`（`:3978`）也删除/改为 ctx cache readiness检查（见 §3.3）。

### 2.2 热路径/冷路径判定原则

- **热路径**：从 `SvHandleVmExit`（206 主线 VMEXIT）或 `SvHandleExceptionBp/Db`、`SvHandleVmrun`、`SvHandleCpuid/MsrAccess` 等实际可达路径，运行在 GIF=0/DISPATCH（或至少不能假定 PASSIVE）的调用链。对所有 hazard 必须移除 MM 调用或改为显式 fail-closed/fatal。
- **冷路径/初始化**：只在 PASSIVE 驱动加载/初始化/IOCTL/`KeStackAttachProcess`/卸载/去虚拟化路径执行，且当前调用图不可从 `SvHandleVmExit` 127 可达集到达；保留 MmGetPhysicalAddress/MmGetVirtualForPhysical 时须以静态门禁（`island_alloc/write` 之外的 `MmGet*` 可达扫描/hot-callgate）持续证明不可达，并列出入口清单。
- **显式 fatal/退出协议**：不尝试降级为缓存读取；保留 `KeBugCheckEx`（Bad-CR/不可恢复状态）、既有 `KeRaiseIrqlToDpcLevel/KeLowerIrql/__svm_stgi`、`_disable`/vmload/`__writemsr` 等退出/恢复/GIF 语义；这些不是 MM 翻译，不能为了“零 hazard”删改。

### 2.3 显式 fatal/退出/兼容路径（保留，需在实现后静态回归证明）

- `SvHandleVmExit` CR-write 未知 CR index（非3/4）：`yghv_fail_degrade(1, ...)` 失败时 `HvRecordFatal` + `KeBugCheckEx(0xE2,...)`（当前 `:5641-5651`）；为显式 fatal 降级，不改为静默继续。
- `KeRaiseIrqlToDpcLevel` / `KeLowerIrql`：当前扫描在 `SvHandleVmExit` 可达集命中；属既有退出/CPU 锁/去虚拟化/IRQL 恢复协议，保持不动（本设计不新增/不删 IRQL 变化；实现前需逐分支标注其触发条件，热 normal VMEXIT 不应新增 IRQL 变化）。
- `__svm_stgi`（`:6238`）与 `__svm_vmload`/`_disable`/`__writemsr(EFER)`/`__writeeflags`：退出恢复/GIF 顺序保持原样；只将 vmload 的 PA 来源替换为缓存（§2.1）；不得提前/延后 STGI、不得改 GuestVmcb/HostVmcb 结构偏移。

## 3. 有界 direct-map 物理读取与 guest walker 设计

### 3.1 现有 `mem_island` 的缺口

`mem_island.c:91-128` 的 `yghv_island_read(pa,dst,len)` 只检查 `ready/base`、`va>=YGHV_DIRECTMAP_MIN`、`va>=base`（防加法溢出）；**没有检查**：len 上限/0、`pa=0`、`pa+len` 回绕、目标物理页是否属于已验证物理 RAM（MMIO/空洞可能在 direct-map 中不映射，plain load 会 #PF/蓝屏）、跨页/跨 RAM 区间、8 字节 PT 项对齐、目标页是否超过 direct-map 已验证范围、以及 guest 提供的 `GPA/CR3` 是否可信。现 `yghv_island_init` 仅在控制 IOCTL/自检中使用（`control_device.c:4776`），并未在驱动加载时自动初始化；因此本设计需**先在 PASSIVE 启动期验证并发布缓存**，再让岛内边界原语使用。

### 3.2 新边界原语 `yghv_ctx_phys_read` / `yghv_ctx_guest_va_to_pa`

**数据结构（PASSIVE 发布，岛内只读）**：

```c
#define YGHV_CTX_MAX_READ      16u       /* max instruction 15B / PT entry 8B */
#define YGHV_CTX_MAX_RAM_RANGES 32u      /* fixed; overflow => cache not ready/fail-closed */
typedef struct { uint64_t lo, hi; } yghv_ctx_phys_range_t; /* [lo,hi) */
typedef struct {
    volatile LONG64 valid;               /* 1 only after all fields published (release) */
    uint64_t base;                       /* direct-map base, canonical high-half, page aligned */
    uint64_t max_phys;                   /* highest validated PA end */
    uint32_t nranges;
    yghv_ctx_phys_range_t ranges[YGHV_CTX_MAX_RAM_RANGES];
    volatile LONG64 generation;          /* init/reset counter, diagnostics */
} yghv_ctx_dm_cache_t;
```
- **PASSIVE 发现/验证**：`yghv_ctx_dm_init(a_va,a_pa,b_va,b_pa)`（扩展现有 `yghv_island_init`）：要求两个已知 (VA,PA) 对各自 page-aligned 得到相同 `base`，且 `base` 在 canonical 高半区（`>=0xFFFF800000000000`、`base+pa` 不回绕）、页对齐；通过 `MmGetPhysicalMemoryRanges()`（PASSIVE；只在 init 调用）枚举 RAM 区间，合并/排序/截断到 `MAX_RAM_RANGES`（若实际区间超过固定 cap：不发布 valid，fail-closed，不让 hot path 误读）并验证 probe 页位于 RAM 区间内。所有字段写完后再 `InterlockedExchange(&valid, 1)`；失败保持 valid=0，计数器记录。复位/卸载时 `valid=0` 先于清字段。
- **岛内读取** `int yghv_ctx_phys_read(uint64_t pa, void *dst, size_t len, uint32_t align, int allow_cross_page)`：
  1. `valid==1` 且 `base!=0,dst!=NULL,len>0,len<=YGHV_CTX_MAX_READ`；否则拒绝（计数 `g_ctx_refusals`）。
  2. `pa!=0`；`pa <= UINT64_MAX-len`（无 64-bit 回绕）；若 `align>1`：`(pa & (align-1))==0`（PT entry 8 字节对齐；指令读取 align=1）。
  3. 找到单个 RAM 区间满足 `lo <= pa && pa+len <= hi`（跨区间/MMIO/空洞拒绝）；`pa < max_phys`。
  4. 页内规则：默认 `allow_cross_page==0` 要求 `(pa & 0xFFF) + len <= 4096`；调用者要跨页必须显式分段（`allow_cross_page` 仅用于纯字节/指令的 per-page 段，且段内仍 ≤page；PT entry 8 字节永不允许跨页）。
  5. direct-map VA 检查：`base >= DM_MIN`，`pa <= UINT64_MAX-base`，`va=base+pa >= DM_MIN` 且 `va <= UINT64_MAX-len`（防加 len 回绕/非 canonical）。
  6. 通过后只做普通 `volatile`/`RtlCopyMemory` 读取 `va..va+len-1`（无函数调用、无锁、无等待、无分配、无 MmGet*）；`g_ctx_reads++` 返回 1。任何一步失败返回 0 并带出 `reason`（诊断枚举，不带指针给调用者）。
- **原 `yghv_island_read/write` 兼容**：保留旧 API/签名给 Phase 6 control 自检，但内部改用相同 `yghv_ctx_phys_read` 校验/读取（旧 `yghv_island_addr` 不再作为唯一检查）；`yghv_island_write` 因岛内禁止任意物理写，仅保留原 host 自检语义或明确仅 PASSIVE 工具使用；不新增任何岛内写。

### 3.3 Guest 页表遍历与线性地址读取（无 MM 翻译）

```c
/* Returns 0 on failure; out_gpa only written on success. No MmGet*. */
static int yghv_ctx_guest_va_to_pa(uint64_t cr3, uint64_t va, uint64_t *out_gpa);
static int yghv_ctx_read_guest_linear(uint64_t cr3, uint64_t va,
                                      uint8_t *dst, uint32_t len, uint32_t *out_got);
```
**walker 规则（保留当前 `yghv_protect_guest_va_to_pa`/`HvDecodeStoreGva` 的地址语义）**：
1. `cr3`：`pml4_pa = cr3 & 0x000FFFFFFFFFF000`（PCID/低12位忽略）；`pml4_pa` 必须 4KB 对齐、`yghv_ctx_phys_read(pml4_pa + idx*8, 8, align=8)` 成功且该页属于 RAM；失败返回 0（NPF decode reason11/16 或 CR fallback）。
2. 逐级读 PML4E→PDPTE→PDE→PTE，每项使用 `yghv_ctx_phys_read(table_pa + index*8, 8, align=8)`；校验 `present`（bit0）；present 项地址字段 `entry & 0x000FFFFFFFFFF000` 必须 4KB 对齐且作为下一级表 PA 能通过同样的 bounded read/range 校验（不能仅靠 present 位信任 guest 输入）。
3. 大页：PDPTE bit7=1 按 1GB 页（`addr & 0x000FFFFFC0000000 | va & 0x3FFFFFFF`）；PDE bit7=1 按 2MB 页（`addr & 0x000FFFFFFFE00000 | va & 0x1FFFFF`）；输出 GPA 做 64-bit/物理范围检查（`gpa` 必须在 `[base_phys, max_phys)` 且无溢出；后续 `yghv_ctx_phys_read` 还会按 RAM 区间复核）。
4. 每级索引 `(va>>39/30/21/12)&0x1FF` 固定；无递归、无动态分配、最多 4 次 8 字节读；失败立即返回 0（fail-closed，不猜测下一级）。
5. **线性跨页读取** `yghv_ctx_read_guest_linear(cr3,va,dst,len)`：len 仅允许 `1..YGHV_CTX_MAX_READ`（≤16）；循环按 `part=min(rem, 4096-(gpa&0xFFF))` 分段：每段重新 walk 当前 guest virtual page（不假设相邻 guest VA 物理连续），用 `yghv_ctx_phys_read(gpa, part, align=1, allow_cross_page=0)` 读；剩余地址 `cur+part` 若 64-bit 回绕拒绝；最多 2 个 guest 页（16 字节最多跨 2 页；超过 2 页/loop >2 拒绝）。任一页 walk/读失败，返回 0（调用方整次 fail-closed；不返回部分垃圾作为成功；若 CR 解码只接受部分前缀，由调用方显式以 `len` 截断并走硬件 fallback）。

### 3.4 CR-write 自取指替换（`yghv_hv.cpp:5516-5656`）

- 新 helper `yghv_ctx_fetch_cr_bytes(VpData, curCr3, rip, buf[8], *n)`：
  1. `NumOfBytesFetched = n_assist`；若 `n_assist>0`：**保持现有优先逻辑** 复制 `min(8,n_assist)` 个 DecodeAssist 字节到 `buf`，返回 `n=min(8,n_assist)`，不调用 walker/direct map（成功路径语义与原实现完全一致）。
  2. 否则若 `curCr3!=0`：调用 `yghv_ctx_read_guest_linear(curCr3, rip, buf, 8)`；成功得到 8 字节；若失败返回 `n=0`（不解码 buf）。原 `:5558-5567` 的 `yghv_protect_guest_va_to_pa → MmGetVirtualForPhysical` 被替换。
  3. `curCr3==0`/失败：保持 `inst=NULL/n=0`，随后原 `[REX] 0F 22 /r` 字节解码不成立，走硬件 `ExitInfo1` fallback（`:5584-5604`）；后续 CR 值/CR3/CR4/fake-alt/TlbControl/Rip=NRip 全保持原顺序。
- **跨页**：`rip & 0xFFF > 0xFF8` 时线性读自动按两页 walk/direct-map 读取；若任一页不可读，返回失败并硬件 fallback（不会读相邻物理页/越界）。DecodeAssist 路径不经过 ctx reader，不受影响。
- **不得**在 CR 路径删改硬件 fallback（ExitInfo1 优先级/bit63 扩展/regIdx 映射保持）或改 `StateSaveArea.Rip=NRip`/`Padding1`/fake-alt 处理；不得改 `guestContext.VpRegs` 的 PUSHAQ 索引或新增 VPD 字段。

### 3.5 NPF `HvDecodeStoreGva`/`HvReadGuestPt` 替换

- `HvReadGuestPt(table_pa,index)`：改为 `uint64_t v; if(!table_pa) return 0; if(!yghv_ctx_phys_read(table_pa + index*8,&v,8,align=8,0)) return 0; return v;`（无 `MmGetVirtualForPhysical`）。table_pa 为 guest 页表 PA（guest 输入），bounded reader 做对齐/范围/页内检查。
- `HvDecodeStoreGva`：
  * `curCr3==0`/`rip&0xFFF` 边界保护保持（`:3951-3954`）；
  * 优先用 `yghv_protect_guest_va_to_pa`（已替换为 §3.3 的 bounded walker，返回 0 on fail）或直接 `yghv_ctx_read_guest_linear`；原 `:3957/4020` walker 与前后诊断保持返回值/含义；
  * 原 `:3978 MmGetVirtualForPhysical(pml4pa)` 探针删除/改为 `yghv_ctx_dm_ready()/yghv_ctx_phys_read(pml4pa,8,...)` 的 bounded read；失败返回既有 DG_NO_DIRECTMAP/诊断 reason（不调用 MM）；
  * `:4025/:4032` MmGetVirtualForPhysical 取指令 15 字节改为 `yghv_ctx_read_guest_linear`/分段 bounded read（`rip & 0xFF8` 已在 `:3953` 限制；15 字节不跨页）；成功时 `ib[0..14]` 与原逻辑相同，任何失败走原 reason/fallback；
  * 失败仍 `*gva=0`、reason 非0；**不改变** NPF DENY 分支 `haveGva=(dReason==0)`、`Cr2=haveGva?gva:0`、`EventInj` 构造（§5）。
- **语义差异边界**：旧 `MmGetVirtualForPhysical` 成功但返回错误/直读越过 RAM 的罕见环境，新代码会 fail-closed 返回解码失败并进入硬件 fallback；这是设计要求（不猜地址）；正常 direct-map ready/RAM 内成功路径返回相同字节/相同 GVA/GPR。

## 4. NPT 查表缓存与 `npt_va_to_pa` 分类

### 4.1 `npt_get_pdpt` / `npt_get_pd`（当前 `npt_core.c:591-604`）

```c
static npt_entry_t *npt_get_pdpt(npt_mgr_t *m, uint32_t p4) {
    if (!m || !m->pml4_va || p4 >= 512 || !m->pml4_va[p4].present) return NULL;
    return m->pdpt_va[p4];            /* no MmGetVirtualForPhysical fallback */
}
static npt_entry_t *npt_get_pd(npt_mgr_t *m, uint32_t p4, uint32_t p2) {
    npt_entry_t *pdpt = npt_get_pdpt(m, p4);
    if (!pdpt || p2 >= 512 || !pdpt[p2].present) return NULL;
    if (p4 == 0) return m->pd_va[p2]; /* only p4==0 identity map is cached */
    return NULL;                      /* fail-closed: no cache, no MM fallback */
}
```
- 当前 `npt_identity_map_range`（`npt_core.c:1048-1074`）只允许 `ae <= NPT_PML4_ENTRY_SPAN`（512GB，p4=0），并在首次分配时填充 `pdpt_va[p4]`（p4<512）与 `pd_va[p2]`（p4==0&&p2<512）；`npt_get_pt_ref` 的 PT VA 已通过 `pt_reg[].va`（ARCH-01a/01b registry）获取，不再走 MM。因此删除两处 fallback 后，所有正常 identity mapping 的 NPT 查表成功路径使用缓存指针，结果不变。
- **并发发布顺序（初始化）**：当前 `:1053-1054` 先写 `pml4_va[p4].all=present` 再写 `pdpt_va[p4]=d`；`:1064-1065` 先写 `d[p2].all` 再 `pd_va[p2]=e2`。设计改为**先写 cache 指针 + release/Interlocked barrier，后发布 present 项**。因 NPT map/init 是 PASSIVE load-time（在 VMCB/VMRUN 发布前完成），现有热路径不并发修改这些槽；排序只使将来动态 map 也安全；若 cache 缺失/越界，`npt_get_pdpt/pd` 返回 NULL → 上层 `npt_get_pt_ref`/split/merge 按既有 NULL/`g_npt_pt_miss`/NOT_FOUND 路径 fail-closed，不调用 MM。
- **不再使用 MmGetVirtualForPhysical**：`:594/:602` 删除；`npt_identity_map_range` `:1058/:1069` 的备用翻译也应删除（缺失即初始化失败/fail-closed，不再尝试 MM）；`npt_core.c` 中剩余 `MmGetVirtualForPhysical` 清零。`pt_reg` 与 ARCH-01c reader/GATE 兼容：NPT 查表只需 manager 内 cached VA，reader cookie 仍由 01c leaf APIs 覆盖；NPT reader 不改变 `pd_va/pt_reg` 发布。

### 4.2 `npt_va_to_pa` 与表 PA 预存

- 当前调用点：`npt_init:1017`（pml4 PA）、`npt_identity_map_range:1053/:1064`（pdpt/pd PA）、`npt_split_2mb_to_4kb:1187`（新 PT PA，PASSIVE `npt_alloc_table` 路径）；当前从 `SvHandleVmExit` 可达集无 caller（本报告全源图），且 `npt_split_2mb_to_4kb` 一直依赖 PASSIVE 分配。分类：**PASSIVE/初始化冷路径保留**，不需要在岛内调用；但必须继续由 `island_alloc/write`、`passive_api`/全源 hazard 可达扫描证明零岛内调用。
- 可选加固（非 02a 必需）：`npt_alloc_table` 改为返回 PA 记录的 `npt_alloc_table_pa(&pa)`（PASSIVE 处记录），在 manager 增 `pdpt_pa[512]`/`pd_pa[512]` 或在分配时预存，这样 `npt_va_to_pa` 未来也可移除；当前 02a 仅要求它不在 GIF=0 路径。`npt_split_4k_safe` 使用 `h.pa` 预存（01b），不调用该函数。

## 5. guard / protect 的 MmGetPhysicalAddress 逐点分类与缓存设计

### 5.1 `yghv_guard.c`

| 函数/位置 | 当前行为 | 分类与设计 |
|---|---|---|
| `yghv_guard_state_add`（`:516-529`） | 每次注册对象调用 `MmGetPhysicalAddress(va)`，写 `g_state_objs[i].pa` | **初始化冷路径保留**：仅由 PASSIVE `yghv_guard_state_pa_init` 调用；不得从 VMEXIT 直接/间接调用；可加 `PASSIVE-only` 注释/门禁。 |
| `yghv_guard_state_pa_init`（`:532-577`） | 懒初始化：若 `g_state_pa_ready==0` 调用 state_add/`MmGetPhysicalAddress` 并发布 ready | **热路径懒初始化必须移除**：在 PASSIVE 启动/guard init（使能拦截前）显式调用一次；完成全部 `g_state_objs`、`g_state_pa_*` 后 release 发布 `g_state_pa_ready`。`yghv_guard_state_page` 不再调用它；未 ready 时直接 fail-closed 返回1（保守视为 guard state/拒绝隐藏）并计 `g_guard_pa_not_ready`。 |
| `yghv_guard_state_page`（`:580-612`） | 调用 `state_pa_init` 后读缓存对象范围 + `protect_page_is_npt/state_page` | **热路径**：删除 `state_pa_init` 调用；`g_state_pa_ready==0` 返回1；对象范围用已缓存 `g_state_objs[].pa/bytes`；对 `protect_page_is_npt/state_page` 的调用两侧改为纯缓存查询（§5.2）。 |
| `yghv_guard_target_page`（`:666-726`） | 每次用 `MmGetPhysicalAddress` 解析 bp/frame/view 表 VA 的 lo/hi（3 表×2 次） | **热路径必须移除**：在 PASSIVE guard init（或表建立/更新时，表创建 API 调用处）把每个表的 `[lo_page,hi_page]` 预存到 `g_guard_target_ranges[3]` 并发布 ready；热路径只扫固定 3 个范围，不做 MM 翻译。若 VA/bytes 为空或 cache 未 ready：返回1（保守拒绝，防隐藏目标页）；不得 lazy resolve。 |
| `yghv_guard.c:181`（`MmGetPhysicalAddress(va)`，非 hazard 列表） | 其它 guard 路径（具体函数上下文属冷/初始化/非 127 可达） | 保留 cold；实现后以 hazard 可达扫描证明不在 `SvHandleVmExit` 可达 hazard set；若进入须缓存在 guard init。 |
| `yghv_guard.c:1263/1397`（decoy/其它路径） | `MmGetPhysicalAddress` | 同上：当前不在 hazard caller 列表，保留冷/PASSIVE；需在实现中按调用链复核/加不可达断言。 |

### 5.2 `yghv_protect.c`

| 函数/位置 | 当前行为 | 分类与设计 |
|---|---|---|
| `yghv_protect_state_page`（`:268-286`，`MmGetPhysicalAddress(&g_protect)` 懒惰 `static pa`） | 每次未缓存时 `MmGetPhysicalAddress(&g_protect)` | **热路径必须移除懒解析**：在 PASSIVE `yghv_protect_pa_init()`（protect init/guard init）一次性解析 `g_protect` 的 `pa/lo/hi` 并发布 `g_protect_pa_ready`；热函数仅比较 `page` 与缓存区间；未 ready 返回1（保守拒绝）并计 `g_protect_pa_not_ready`，不调用 MM。 |
| `yghv_protect_page_is_npt`（`:3009-3025`，`MmGetPhysicalAddress(&g_npt/&g_npt_alt)` 懒惰 `static`） | 首次调用解析 NPT manager 物理页 | **热路径必须移除懒解析**：同一 PASSIVE init 解析并发布 `g_npt_pa_cached/g_npt_alt_pa_cached`；热路径纯比较；未 ready 返回1（保守视为 NPT 管理页/拒绝）；不再调用 MmGetPhysicalAddress。 |
| `yghv_pt_read`（`:502-508`，`MmGetVirtualForPhysical(table_pa)`） | guest PT 读取，被 `yghv_protect_guest_va_to_pa` 调用 | **热路径必须移除**：改调 `yghv_ctx_phys_read(table_pa + index*8, 8, align=8,0)`；失败返回0；保留 `yghv_protect_guest_va_to_pa` 返回0/成功 GPA 的语义；`MmGetVirtualForPhysical` 在 protect.c 的 hot 路径清零。 |
| `yghv_protect_resolve_va_for`（`:527-556`，`KeStackAttachProcess` + `MmGetPhysicalAddress`，含 MmCopyVirtualMemory 触发缺页） | 目标进程用户 VA 解析，必须在 PASSIVE 附加上下文 | **冷/PASSIVE 保留**：函数本身使用 PASSIVE-only API，当前调用图不在 `SvHandleVmExit` 可达 hazard 集合；保留并加不可由 VMEXIT/岛内调用的门禁/注释；不得将它作为 CR/NPF/guard 热路径 fallback。 |
| `protect.c:1299/1401`（fake/arm 路径 `MmGetPhysicalAddress(sc)`）及 `:2340/2342/:2523`（其它 protect 辅助） | IOCTL/fake/策略路径 | 当前不属于 127 可达集 hazard caller；**保持 PASSIVE/cold**，不岛内调用；若未来能热达，按缓存/ctx 原语替换。`:274/:3017/:3019` 按上两行缓存化。 |
| `protect.c:2400+`（`yghv_protect_guest_va_to_pa` 对应 `yghv_pt_read` 的其它调用/`yghv_protect_control_walk_gpa`） | 控制 walk 复用 `yghv_pt_read`/`MmGetVirtualForPhysical`（经 helper） | 随 `yghv_pt_read` 替换自动改为 bounded direct-map；保留控制诊断返回码/aux，不新增 MM。 |

### 5.3 发布/并发与 fail-closed 规则

- PASSIVE init 流程（建议在 `DriverEntry`/`YghvHvInitialize` 中、VPD/VMRUN 发布前，且先于任何 guard/protect 使能）：`yghv_ctx_dm_init(...)`（direct-map base/RAM ranges）→ `npt_init/identity_map` 填 `pdpt_va/pd_va` → `yghv_guard_pa_init()`（state objs/target tables）→ `yghv_protect_pa_init()`（protect manager spans）→ `InterlockedExchange` ready 标志（release）。尚未 ready 时任何岛内调用安全拒绝（上述返回1/0/硬件 fallback），绝不调用 MM。
- `yghv_guard_state_pa_init`/`yghv_guard_state_add`/`yghv_protect_pa_init` 仅在 PASSIVE 调用；为防误用，可在 hot 路径保留 `ready` 只读检查并在静态门禁/CP 调用图中检查 `MmGetPhysicalAddress` 不再位于 127 可达集。
- 语义影响：guard/protect 失败时返回保守拒绝（1）只影响异常未初始化状态，不影响正常 ready 成功路径；不改变正常 hide/allow/verdict 结果。

## 6. 退出顺序、RIP/NRIP、EventInj/Cr2 与 ABI 不变性

### 6.1 出口/返回协议

- `SvHandleVmExit` 的签名、返回 `BOOLEAN` 语义、`guestContext.VpRegs`/`VpData` 参数、PUSHAQ 保存/恢复、asm 调用点（`YghvHvLaunchVm`）不变；不新增/移动 VPD/VMCB 结构字段（`VIRTUAL_PROCESSOR_DATA` 的 `KERNEL_STACK_SIZE+3*PAGE`、`GuestVmcb`/`HostStackLayout.GuestVmcbPa`/`HostExitRsp` 偏移 static_assert 保持）。
- 退出尾段顺序保持：`__svm_vmload(guestVmcbPa)`（PA 来源见下）→ `_disable()` → `__svm_stgi()` → 既有 EFER/SVME、RFLAGS、返回/退出分支；不提前/延后 STGI，不改 IRQL 抬升/降低路径；`MmGetPhysicalAddress(&VpData->GuestVmcb)` 仅替换为 `VpData->HostStackLayout.GuestVmcbPa`（prepare 已在 PASSIVE 用 MmGetPhysicalAddress 写入并验证 page/非零/48-bit；见 `yghv_hv.cpp:7036/7072/7329-7335`），VPD 无新增成员。若缓存为0/错误（理论不可达），按现有 fatal 路径 fail-closed，不回到 MM 调用。
- `HostStackLayout.GuestVmcbPa` 仅在 prepare PASSIVE 初始化；运行期无并发写，字段与 asm 的 `[rsp]`/HostRsp 用途保持一致（不得改变其语义/偏移）。

### 6.2 CR-write 路径

- 进入 `VMEXIT_CR3_WRITE/CR4_WRITE` 分支：`crIdx=ExitCode&0xF`；优先 `DecodeAssist`（`NumOfBytesFetched>0`）字节；否则 bounded guest walk + direct-map 取指（新）；解码规则 `[REX] 0F 22 /r` 与 RSP 源拒绝不变；失败硬件 `ExitInfo1` gpr 字段 fallback 不变；从 `guestContext.VpRegs` 取新值（索引语义不变）。
- CR3：写 `StateSaveArea.Cr3`、`HostStackLayout.Padding1`；若 fake alt active 且 `NCr3==fake_alt_pa`：调用 `yghv_protect_fake_invpga_armeds`、`NCr3=fake_main_pa`、`TlbControl=1` 保持原顺序；CR4：写 `StateSaveArea.Cr4`；其它 index：`yghv_sentry_escape` + `HvRecordFatal` + `yghv_fail_degrade(1,...)`，失败 `KeBugCheckEx` 保留（显式 fatal）。
- 统一尾部：`TlbControl=1; StateSaveArea.Rip=ControlArea.NRip` 保持；CR-write 分支**不写 Cr2、不写 EventInj**；新增取指失败只让 `n=0` 进入原硬件 fallback，不改变 RIP/NRIP 更新与返回。

### 6.3 NPF DENY 路径

- `HvDecodeStoreGva` 成功（reason==0）→ `haveGva=1`：`StateSaveArea.Cr2 = gva`；`ec` 从 `ExitInfo1` bit0/1/2 取 P/W/U；`ControlArea.EventInj=(1<<31)|(3<<8)|(1<<11)|0x0E|(ec<<32)`（vec=0x0E，#PF，error-code）；失败（reason!=0，含任何新 direct-map/RAM/跨界/未就绪拒绝）→ `haveGva=0`：`Cr2=0`，`ec=0x2|0x4`（P=0,W=1,U=1），EventInj 同构造（原 9.261 fallback）。
- `g_yghv_hvLastProtectHit=gpa`、deny ring 4-slot `dAux` 诊断保持原写入顺序/字段；新 reader 失败仅改变 `haveGva` 的 reason 路径（新增 reason 值不得影响既有 reason 分布/ring 语义；可新增独立计数器，不改既有 reason 编码含义）。
- 其它 NPF ALLOW/reflect 分支的 EventInj（`:5510-5512`）不动；不改变 `TlbControl`/hide/heal/verdict 流程。

### 6.4 ABI/常量

- 不改 `yghv_hv_x64.asm` 的硬编码偏移（`0FD0h/5FD0h/6110h/KTRAP_FRAME_SIZE 190h`）、不增删 VPD union 成员、不改 `VMCB`/`GUEST_REGISTERS` 布局、不改 `ExitInfo1/ExitCode` 解释常量、不改 `cr_decode_pure.h` 原型语义（10/10 语料保持）。OS/DriverEntry/IOCTL 既有输出字段不变；`mem_island` stats 可扩展但旧字段保持。

## 7. 离线模型 `m4/context_cache_model.py` 与结果

### 7.1 模型覆盖

- `CtxCache.phys_read(pa,len,align,allow_cross_page)`：模拟 direct-map base、RAM range 列表、ready、PA 非零、len 1..16、`pa+len` 64-bit wrap、PA 对齐、RAM 区间包含（跨区间拒绝）、页内跨界规则（unless caller splits）、base+PA wrap/canonical、`allow_cross_page` 仅用于显式分段；成功才 read；拒绝返回 reason；**不调用 MM**（`stats.mm_calls` 保持0）。
- `GuestWalker`：4 级 walk（PML4/PDPT/PD/PT）全部走同一 bounded read；检查表页对齐、present、叶子 GPA 1GB/2MB/4KB 计算；`read_guest_linear` 按 guest 页分段（每段 gpa 重新 walk），16 bytes 最多2页，拒绝 VA 回绕/过多页/越界/缺页；为模型中的 guest 表用 deterministic contents（映射 0x100000 虚拟页→0x300000 物理等）。
- `fetch_cr_new`：DecodeAssist>0 优先；否则 guest walk+read 8 bytes；失败返回空字节/原因，随后 `decode_cr_write` 走硬件 `ExitInfo1` fallback。`fetch_cr_old`：模拟旧路径无条件调用 MmGetVirtualForPhysical/越界读，保留旧反例计数。
- 事件归属矩阵：CR-success/fail 均不写 Cr2/EventInj、只 `Rip=NRip`；NPF decode success 写 `Cr2=gva`/ec=e1 P/W/U，failure `Cr2=0`/ec=P0(0x6)。

### 7.2 运行结果（本轮 `python m4/context_cache_model.py`，输出归档 `m4/context_cache_model_output.txt`）

```text
CTX_READ_CORPUS pass=19 fail=0
GUEST_WALK_CORPUS pass=7 fail=0
[old-counterexample] cache not ready, no DecodeAssist: old fetch calls MmGetVirtualForPhysical/reads OOB (mm_calls=1, oob_reads=1); new returns no bytes/reason=pt-read:not-ready -> CR hardware fallback R10
[old-counterexample] guest PT PA 0x800000 outside RAM: old calls MmGetVirtualForPhysical and reads OOB; new rejects reason=pt-read:outside-ram
[old-counterexample] NPT pdpt_va cache missing: old=mm_fallback; new=NULL-fail-closed
OLD_COUNTEREXAMPLES caught=3/3
[PASS] CR path: RIP=NRip only, no CR2/EventInj; NPF: decode success Cr2=gva/ec=e1 P/W/U, failure Cr2=0/ec=P0(0x2|0x4)
[fuzz] rounds=5000 allowed=618 refused=4382 violations=0 mm_calls=0
RESULT: ALL CHECKS PASSED
```

- 19 条 bounded-read 语料覆盖：len 0/17、zero PA、PA+len 64-bit wrap、RAM 低/高越界、跨 RAM 区间、未对齐 8-byte PT、跨页（拒绝与显式允许对照）、direct-map base 0/低半区/base+pa 溢出、not-ready。
- 7 条 guest-walk 语料覆盖：4K/2MB/1GB 成功、跨页指令 8 字节按页拆分、表 PA 未对齐拒绝、表 PA 在 RAM 外拒绝、direct-map 未就绪拒绝。
- 旧反例 3/3 被抓：旧 CR 取指在 cache 未就绪仍调 MmGetVirtualForPhysical 并 OOB（新路径不调 MM，返回空字节→R10 hardware fallback）；旧 guest PT 越 RAM 读取（新拒绝）；旧 NPT pdpt_va 缺失走 MM fallback（新 NULL fail-closed）。
- fuzz 5000 轮：allowed=618 全部满足属性 re-check、refused=4382、violations=0、`mm_calls=0`。
- 既有模型回归本轮独立运行：`m2/cr_decode_model.py` → `CR_DECODE_CORPUS pass=10 fail=0`（exit0）；`m2/island_range_model.py` → `ISLAND_RANGE_CORPUS pass=11 fail=0`（exit0）。M2 原件未修改，新模型独立在 m4/。
- 模型局限：单线程确定性，不模拟真实页表内容/硬件并发/中断/编译器重排/实际 direct-map 布局；`read_bytes` 用 PA 派生伪字节用于流程/边界验证，不验证真实指令解码语义（cr_decode 另行覆盖）；guest 表 1GB/2MB 只验证地址合成公式；`phys_read` 建模 RAM ranges 仅32条上限的拒绝策略（模型未枚举超限场景，实现需计数 fail-closed）。

## 8. 明确不在 ARCH-02a 范围（不得过度声称）

1. **不修改驱动/不接入默认构建**：本轮只设计/离线模型；实现、构建、静态门禁、实机加载需后续任务与用户明确确认。
2. **不证明硬件/弱内存/并发**：direct-map base/PA 缓存依赖 PASSIVE 初始化时的 `MmGetPhysicalMemoryRanges` 与 probe；不提供内存模型形式证明；实际 direct-map 对特定平台/内存加密/隔离帧的覆盖率需实机验证，缓存未 ready 只 fail-closed。
3. **TLB/跨核一致性与真实 NPT/guest 页表并发**：不改 vCPU 退出/抢占/guest 自修改页表；guest walker 不保证与 guest 页表写入的原子一致（read 失败不得猜地址；guest 页表一致性沿用既有硬件/客户语义）；不处理 NPT TLB shootdown。
4. **不改变 fatal/IRQL/STGI/vmload/卸载协议**：KeBugCheckEx、KeRaiseIrqlToDpcLevel/KeLowerIrql、__svm_stgi、__writemsr EFER、vCPU 去虚拟化/卸载序列保持；不把 fatal 改成静默继续，也不把 IRQL/STGI 改动当作 02a 优化。
5. **不覆盖非 127 可达集的全部 MmGet* 冷点**：protect/guard 的初始化、`KeStackAttachProcess`、IOCTL、fake/arm、selftest、`main.c` 自检等 MmGetPhysicalAddress 保留在 PASSIVE/cold；实现后需以调用图/hot hazard gate 证明不可达，不能声称全驱动没有 MmGet*。
6. **外设/MMIO/设备内存与 DMA/用户映射**：guest 访问 MMIO/decode 指向设备物理页时 bounded reader 会因不在 RAM range 拒绝并 fallback；不新增设备映射读取。
7. **性能/遥测**：固定 walk ≤4 读+≤2 段指令、固定 reader 表扫描未实测；ARCH-02b 纯解码/ARCH-02c 每 VCPU 遥测不属于本设计落地。

## 9. 实施修改点（后续 implementer 清单）与验证/回退

| 文件/区域（当前行号） | 02a 设计改动 |
|---|---|
| `hv/common/mem_island.h` / `hv/mem/mem_island.c`（当前 `yghv_island_*`） | 新增 direct-map base + RAM range cache（`yghv_ctx_dm_init`, `yghv_ctx_dm_ready`, `yghv_ctx_phys_read`, `yghv_ctx_read_guest_linear`/guest walk 可在 protect/yghv_hv 或 mem_island 共享；不改旧 stats API 字段）；把 `yghv_island_read/write` 纳入 bounded 检查；PASSIVE init 由驱动加载调用（目前只在 control IOCTL 自检 `control_device.c:4776`）。 |
| `hv/arch/yghv_hv.cpp:3919-3930 HvReadGuestPt` | 用 `yghv_ctx_phys_read` 读 guest PT entry；无 MmGetVirtualForPhysical。 |
| `yghv_hv.cpp:3932-4055 HvDecodeStoreGva` | 删除 `:3978/4025/4032 MmGetVirtualForPhysical`；walker/instruction read 改 bounded direct-map；保持 reason/aux/地址合成/失败回退语义。 |
| `yghv_hv.cpp:5516-5656 CR-write` | `:5562 MmGetVirtualForPhysical` 改 `yghv_ctx_fetch_cr_bytes`（DecodeAssist优先/失败硬件fallback）；保持 CR3/CR4/Padding1/fake-alt/TlbControl/Rip=NRip；`:6229 MmGetPhysicalAddress(&GuestVmcb)` 改 `VpData->HostStackLayout.GuestVmcbPa`（已prepare缓存，VPD布局不改）。 |
| `hv/protect.c:502-525` | `yghv_pt_read` 改 bounded ctx PT read；`yghv_protect_guest_va_to_pa` 保留返回语义/大页公式，guest walker 走 same bounded read。 |
| `hv/protect.c:268-286 / 3009-3025` | `yghv_protect_state_page/page_is_npt` 改只读 PASSIVE 预发布缓存（不 lazy MmGetPhysicalAddress）；新增 `yghv_protect_pa_init` 在 PASSIVE init 调用；未 ready 返回1保守并计数。 |
| `hv/features/yghv_guard.c:516-577 / 580-612 / 666-726` | `state_add/state_pa_init` 仅 PASSIVE init；`state_page` 删除 lazy init，未 ready 返回1；`target_page` 改缓存表 PA/bytes 范围，未 ready 返回1；hot 路径无 MmGetPhysicalAddress。 |
| `hv/arch/npt_core.c:591-604` | 删除 `npt_get_pdpt/pd` 的 MmGetVirtualForPhysical fallback，只读 `pdpt_va[]/pd_va[]`（p4/p2边界检查），缺失 NULL fail-closed；`identity_map_range` `:1053-1069` cache指针先于present项发布并移除备用 MmGetVirtualForPhysical（load-time失败 fail-closed）。 |
| 初始化调用点 | `DriverEntry`/`YghvHv...` PASSIVE init（在 VPD/VMRUN 发布前）调用 `yghv_ctx_dm_init`（用已知 VA/PA probe；可复用 mem_island init API 扩 RAM ranges）、`yghv_guard_pa_init`、`yghv_protect_pa_init`；保护这些 init 仅 cold，VMEXIT 路径不调用。 |
| 静态门禁/实现报告 | 实现后必须运行 `island_alloc/write/irql_contract/passive_api/island_entry`，并新增/扩展 hot hazard 可达扫描证明 `SvHandleVmExit` 可达集无 `MmGetPhysicalAddress/MmGetVirtualForPhysical`（保留 fatal/IRQL/STGI 例外已分类）；`context_cache_model.py`（19/7/3/4/5000）、`cr_decode_model.py` 10/10、`island_range_model.py` 11/11 回归；实机需用户明确确认。 |

- **回退**：本轮不改源码；实现前备份 `yghv_hv.cpp`/`protect.c`/`yghv_guard.c`/`npt_core.c`/`mem_island.*`；若实机/门禁回归，只撤回 02a 改动并恢复既有 ARCH-01c 镜像/代码（`npt_core.c 74E30E3E…`、当前 deployed/candidate 由 records 持有），不得把旧的 MM fallback 保留为 island 成功路径。

## 10. 本轮只读验证

- 全源扫描：`python m2/full_callgraph_scan.py` → `total functions parsed: 1000`, `reachable from SvHandleVmExit: 127`，hazard 列表与 §2 一致（含 SvHandleVmExit→MmGetPhysicalAddress/MmGetVirtualForPhysical、HvDecodeStoreGva/HvReadGuestPt/npt_get_pd/npt_get_pdpt/yghv_pt_read、guard/protect 5 个 MmGetPhysicalAddress 函数）。
- 源码逐点核对：`yghv_hv.cpp` CR-write/NPF/HvDecode/HvReadGuestPt/vmload/prepare、`npt_core.c` npt_get_pdpt/pd/identity_map/split/reader、`protect.c` state_page/page_is_npt/pt_read/guest_va_to_pa/resolve_va_for、`yghv_guard.c` state_add/state_pa_init/state_page/target_page、`mem_island.c` 现有检查缺口。
- 离线模型：`m4/context_cache_model.py` EXIT0 `RESULT: ALL CHECKS PASSED`（19/19、7/7、旧3/3、事件4、fuzz5000/0 violations/mm_calls0）；`m2/cr_decode_model.py` 10/10 PASS；`m2/island_range_model.py` 11/11 PASS。
- **未修改 `YuanGuardHV` 源码/构建/设备、未 commit/push；只新增 `plans/architecture-improvement/reports/M4-ARCH-02a-context-design.md`、`m4/context_cache_model.py`、`m4/context_cache_model_output.txt`。**
