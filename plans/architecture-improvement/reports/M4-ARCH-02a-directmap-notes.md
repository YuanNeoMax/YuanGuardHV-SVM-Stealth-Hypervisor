# M4-ARCH-02a direct-map 取证与退路调研（2026-12-20）

- 角色：directmap-notes（只读调研）。范围：只读源码/文档/已归档日志，并检索公开资料；**未**构建、部署、启停驱动、写内存、跑实机或改任何其它文件。唯一产出为本文件。
- 结论级别：已实机证实的项目证据（t39 日志/源码）与外部公开资料旁证分开；本文提出的验证步骤均为**待另行确认后执行**，不是已通过的结果。

## 0. 结论摘要

1. **两个 probe 推出不同 base 不是 0x4000 量级的算术/对齐假象，而是输入页本身不是统一的线性 direct-map 别名。** t39 的 PA A 比 PA B 大 0x1000，但 API 返回的 VA A 反而比 VA B 小 0x3000；因此 `(VA&~FFF)-(PA&~FFF)` 必然相差 `0x3000 - (-0x1000) = 0x4000`。
2. **不能把 `MmGetVirtualForPhysical` 的返回值当成“某个全局 direct-map base + PA”。** 它返回的是该物理页的一个系统空间 VA（历史实现按 PFN 的 PTE 主/已有映射反查）；物理页没有唯一 VA，主映射、池映射、每分配映射和 direct-map 别名可以不同。当前探针还恰好是 `MmAllocateContiguousMemory` 分配的 NPT 页，不是 direct-map 锚点。
3. **本机没有可直接引用的、文档化的“取真正 direct-map base”内核 API 经本文核实。** KUSER_SHARED_DATA 的固定内核 VA 只能给候选；`MmGetPhysicalMemoryRanges` 只给 RAM 描述；`MmAllocateContiguousMemory` 只保证分配的物理/虚拟连续，不保证其 VA 是 direct map；未发现可依赖的导出字段。公开资料里未找到可靠导出，不等于证明所有 Windows 版本绝无内部方法；内部符号/扫描只能算未验证的逆向路线。
4. **务实退路**：ARCH-02a 的“GIF=0 热路径零 MmGet* + 通用有界 direct-map 读”当前不达成，保持 `partial`，bounded 保持默认禁用。保留 ARCH-01c 热路径并明确记为“审慎例外”；同时优先推进 **ARCH-02b：从 ExitInfo1 正确取完整 16 GPR**，消除 CR 写路径对自取指/旧 API 的硬依赖，但先在本机 CPU/固件实测字段，不得直接照现有注释改。它也不能自动解决 NPF `HvDecodeStoreGva` 的依赖或证明 direct-map 可用。
5. **额外风险发现（源码静态观察）**：t39 恢复后的当前 ARCH-01c CR-write 路径在 `MmGetVirtualForPhysical` 返回 NULL 时仍会落入同一份不完整 ExitInfo1 回退（`yghv_hv.cpp:5584-5604`）。t39 实机 PASS 只覆盖正常加载/运行/卸载；并不证明自取指失败时安全。不能把“旧路径现在可用”写成“旧路径任何失败都 fail-safe”。

## 1. t39 读数复核：为什么相差 0x4000

证据：`reports/evidence-M4-ARCH-02a-t39-20261220/arch02a-t39-load.progress.log:15-31`；`reports/M4-ARCH-02a-context-device-20261220.md:21-23,41,62`；`reports/M4-ARCH-02a-context-impl.md` §8、§9。

| 项 | probe A | probe B | 差值（B−A） |
|---|---:|---:|---:|
| PA（4KB 对齐） | `0x00000000c7b30000` | `0x00000000c7b2f000` | `-0x1000` |
| 返回 VA（4KB 对齐） | `0xffffb380bb33b000` | `0xffffb380bb33e000` | `+0x3000` |
| `(VA&~FFF)−(PA&~FFF)` | `0xffffb37ff380b000` | `0xffffb37ff380f000` | `+0x4000` |

- 若存在同一 base 使 `VA=B+PA`，PA 增大 0x1000 时 VA 也必须增大 0x1000。实测方向相反，两个形状都不符合同一线性关系：`B_A + PA_A = VA_A`，但用 B_A 算 PA_B 得 `0xffffb37ff380c000`，不等于 `VA_B=...bb33e000`。
- 地址均为 canonical 高半区且页对齐，没有 64 位回绕；0x4000 的差值来自 VA 与 PA 的相对变化，不是页内 offset 舍入。
- 代码路径（只读）：`main.c:5778-5790` 选 `probe_pa_a=g_npt.pml4_pa`、`probe_pa_b=g_npt.pml4_va[0].pfn<<12`，对两者直接调 `MmGetVirtualForPhysical`，再把返回 VA 当 direct-map 别名传入 `yghv_ctx_dm_init`。`main.c:5775-5777` 的注释“must be direct-map aliases”是**假设，不是 API 保证，且已被该读数否定**。
- 探针页来自 `npt_alloc_table()`：`npt_core.c:108-119` 用 `MmAllocateContiguousMemory` 取得系统 VA，再用 `MmGetPhysicalAddress` 得 PA；`npt_core.c:1013-1017` 把两者放进 `pml4_va/pml4_pa`。所以 A/B 是驱动自己的 NPT 页；底层是何种 PTE（池/系统映射）仅凭日志未直接取证，**不能**把日志具体样式当作“返回池别名”的证明，足以证明的是两值不共线。
- `mem_island.c:74-76` 先算 `base_a/base_b`，不相等写 `init_fail_stage=2` 并 `goto failed`；因此 **没有**执行 stage 9 的 `MmGetPhysicalMemoryRanges`，也没有执行对齐/范围/probe 复核/stage 17 RAM 检查。t35/t39 trace 的 `ram ranges=0/max phys=0/base=0` 是失败清理结果，不是“API 返回空 RAM 列表”的证据。
- `mem_island.c:58-76,174-182` 先清 `valid/base/max_phys/nranges`，失败置 `valid=0`、计 `g_ctx_init_failures` 并返回 0。`yghv_ctx_phys_check` 第一步（`mem_island.c:204`）检查 `valid==1`，故所有 `yghv_ctx_phys_read`/legacy wrappers 立即拒绝，`MmIsAddressValid` 与 plain load 从未执行。`ctx refusals=0` 与“热路径未消费过该缓存”一致；不能把 bounded 路径说成实机触发过 0x50。
- 两次事故的因果链（init 失败 → CR 自取指失效 → 进入不完整回退 → 错写 CR → guest 复位）是 t39 trace + 当时源码 + 现象吻合的因果结论；两次均无 dump，不能声称拿到了 fault RIP。本文不重审该事故链。

### 1.1 MmGetVirtualForPhysical 返回的到底是什么

- 本会话检索到的该 API 微软 Learn 页面路径返回 404，未取得官方在线正文；因此不冒充官方措辞。历史 Windows Research Kernel（WRK v1.2，仅历史参考，不是现代 Windows 源码/ABI 文档）的 `MmGetVirtualForPhysical` 实现是取 `PageFrameIndex = PhysicalAddress >> PAGE_SHIFT`、`Pfn = MI_PFN_ELEMENT(PageFrameIndex)`，返回 `MiGetVirtualAddressMappedByPte(Pfn->PteAddress) + BYTE_OFFSET(PhysicalAddress)`；其注释是返回物理地址的相应 VA，前提是 primary VA 在 system space。这支持“从 PFN/PTE 的主映射反查”，而非“按固定 direct-map 基址计算”。[WRK `iosup.c` 历史源码](https://raw.githubusercontent.com/mic101/windows/master/WRK-v1.2/base/ntos/mm/iosup.c)
- 进一步旁证：OSR 讨论明确说物理页不归属于某进程、同页可在多进程/多个 VA 出现，物理地址没有唯一 VA；[OSR: Physical address to Virtual Address](https://community.osr.com/t/physical-address-to-virtual-address/58439)。ReactOS PR #8247 曾按“PFN → PteAddress → VA”提出同类实现，但该 PR 已关闭且不是 Windows 实现，只能当概念旁证：[ReactOS PR #8247](https://github.com/reactos/reactos/pull/8247)。**三者均不替代本机实测。**
- 项目历史实测进一步限定了适用范围：`npt.h:28-33` 记载 9.271–9.273“selective NULL / wrong aliases”；HANDOFF 归档 9.271–9.273（`docs/archive/_ARCHIVE_HANDOFF_9.1-9.299.md:5424-5448,5463-5466`）记录返回 NULL 导致走表失败；9.299（`HANDOFF.md:4921-4929`、归档 `6203-6278` 与源码 `yghv_sync.c:155-161`）记录用户页解引用崩 0x3B，改为 MmCopyMemory；9.305.2（归档 `6800-6821`）记录用户页表也会 NULL 或返回指针但内容错。
- 因此：**不保证返回线性 direct-map 别名；也不保证非 NULL 就一定正确。** 本机 t39 的两个非 NULL 返回只是两个不一致的别名；是否每个都指向正确字节，本日志未验证，不应据此推断某个具体 return 是野指针。

## 2. 能否可靠取得“真正的 direct-map base”？逐项评估

判定目标：得到一个按本次 Windows 启动有效的 `B`，使所需 `PA` 的 direct-map VA 为 `B+PA`，且该 VA 在 GIF=0 下可安全读取。**只让几个探针推导值相等，不等于证明这一点。**

| 途径 | 能说明什么 | 为什么不足 / 可否实机验证 | 建议 |
|---|---|---|---|
| 继续用 `MmGetVirtualForPhysical` 探更多页/换 probe 类型 | 对每页得到 API 选中的某个系统 VA | 该 VA 取决于 PFN/PTE；分配类型可能不同（池、连续内存、图片、共享页），无保证共用线性基址。探针多只能碰运气，且 API 已知可能 NULL/错别名。 | **否决作为 base 来源**；不再以两对或四对一致作为充分条件。 |
| `KUSER_SHARED_DATA` 的固定内核 VA `0xFFFFF78000000000` | 用来相减可产生一个**候选锚点**；低 PA 内容可核对 | 固定的是 VA，不是 PA，更不保证页面所在映射是普通 direct-map 主别名；可给“候选”，不能证明全局。项目历史：9.310（归档 `7258-7262`）记 PA `0x575E000` 得 `0xFFFFF77FFA8A2000`；归档 9.315/KERNEL_API 十六写 `0xFFFFF77FFA8A1000`（归档 `7861-7868`、`docs/archive/v0.4.2/KERNEL_API_CHECKLIST.md:321-344`），与 `mem_pa.c:84-85` 的 probe PA `0x575F000` 算术一致，但与 9.310 的 `0x575E000` 相差 0x1000。现有记录只能确认低地址帧曾验证，无法判定哪份 probe 记录更准确；采样探针页并不构成同一 direct-map base 的 ABI 保证。 | 只可做 PASSIVE 候选与交叉核对，**不能单独宣布 base**；不同文档值须视为历史记录不一致而非 stable ABI。 |
| `MmAllocateContiguousMemory` + `MmGetPhysicalAddress` | 官方文档保证分配的物理页连续，并映射为系统地址空间中一段连续 VA；返回分配块虚拟基址。[Learn: MmAllocateContiguousMemory](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-mmallocatecontiguousmemory) | 文档未说该 VA 是 direct map；系统保留这段连续 VA 也可能由专用/池 PTE 支持。当前 NPT 页正是这种分配且已实测差值不对。可作**已知内容、生命周期可控的测试页**，不能直接当任意 PA 的 direct-map。 | 仅用于 anchor/候选比较，且必须核对映射类型；不能据此翻译别的 PA。 |
| `MmGetPhysicalMemoryRanges()` | 枚举系统 RAM 的起始/长度，`mem_island.c:89-160` 用它校验 probe 所属 RAM、合并范围、计算 max_phys | 它描述 RAM，不是“direct map 已映射的 VA 区间”。`mem_pa.c:83-93` 9.321 实测 `PA 0x355C17000` 写 `base+PA` 触发 `0x50 PAGE_FAULT_IN_NONPAGED_AREA`，而 MDL 路径能写（历史归档 9.315.6）。RAM 成员资格不保证覆盖；若 base 本身错还会指向无关内容。 | 只能作附加边界检查，**不能替代 base/映射验证**；`valid=0` 时必须继续禁用。 |
| 文档化内核导出/结构体字段（base/PTE_BASE 等） | 希望找 OS 直接提供 | 本会话未查到可引用的 WDK 文档化 API 可返回 direct-map base；`MmGetVirtualForPhysical`/`MmGetPhysicalMemoryRanges`/`MmAllocateContiguousMemory` 都不提供该保证。PFN 数据库/内部 PTE 基址属未公开实现细节，无稳定导出证据；不应把逆向常量伪装成 API。 | **不采用未验证内部字段**；若未来有人提出，必须给出本 Windows build 的实机证据和版本适用范围，不能带入产品热路径。 |
| `MmIsAddressValid` 作为可读性验证 | 文档说返回 TRUE 表示“此 VA 不会缺页”，IRQL ≤ DISPATCH。[Learn: MmIsAddressValid](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ntddk/nf-ntddk-mmisaddressvalid) | 同一文档警告：即使 TRUE，访问仍可能 fault，除非页面被锁定/有效 nonpaged；它不 pin、不保证生命周期，更不证明“这是对的 direct map 目标页”。在 GIF=0 下真正缺页后果严重；且它仍是 MM 服务调用，不满足纯零 MM 调用的目标。 | 仅 fail-closed 筛选的一部分；不能当安全读的充分条件，也不能靠它把错 base 变安全。 |
| 缓存每页 VA（含缓存 NPT 页的 direct/已有 VA） | 对本驱动自己持续存活的页，可保存已有可用 VA，避免热路径反复调用旧 API | 只适用于**已知且保持存活的特定页**，不能由目标 PA 任意查得；`MmGetVirtualForPhysical` 还可能不返回希望的那一别名。缓存必须绑定对象生命周期，页释放/复用后过期会写错页。用于 guest 页表/任意帧不能预知所有 PFN，更不能替代翻译。 | 仅可做小范围清理旧 API 的工程优化（限自有持久页）；**不解决 ARCH-02a 通用 bounded 读**。 |
| 继续用 ARCH-01c 旧 API 的受控路径作例外 | 有 t39 正常加载/运行/卸载实机证据，是当前可用路径 | 不是 GIF=0 零 MmGet*；有选择性失败历史；当前 fallback 不完整且无内容校验。保留能保可用性，但必须记为例外/残余风险（见 §0 第 5 点与 §4.2）。 | **近期务实选择**，同时优先修 ExitInfo1 与失败策略；不得标成 ARCH-02a 达成。 |

### 2.1 对“可靠、可实机验证”的直接回答

**没有找到可直接交付的可靠来源。** 没有可引用的 WDK 文档化 API，也没有本机新实测证明某个候选是真正全局 direct-map base。不要重构 `yghv_ctx_dm_init` 去换一对 probe 或把 `KUSER_SHARED_DATA` 硬编码成 base 即上线。

如果还要把“寻找 base”当研究课题，最低限度的候选验证应是（**设计建议，未执行**）：
1. 仅在 PASSIVE 由不同分配类型/不同物理地址量级、保持存活的至少 4 页建立独立锚点（如共享页、自有持久池页、连续页；高 PA 页若可得）。对每页用 `MmGetPhysicalAddress`/物理读 API 得 PA，与候选 `B+PA` 做内容指纹比对（含自写 nonce 的自有页），并核实候选 VA 的映射确属共享 direct-map 映射而非各个别 pool PTE；不能只看候选值相等。
2. 以独立途径（离线内核调试器查宿主 PTE/`!pte` 类比或已证实映射类型）验证候选区域是 direct map；记录 Windows build、启动随机化、CPU 固件条件。历史上 9.310/9.315 已证明低地址成功不代表高地址覆盖；因此即使 base 一致，也要逐页/逐区间确认覆盖，不能宣称全 RAM。
3. 任何热启用仍需满足 §4.1 的 PASSIVE gates、白名单范围、失败关闭与独立实机确认。若拿不到上述独立映射证据，结论就是**回到退路，不继续猜 base**。

## 3. 与 direct-map 无关但必须先消除的脆弱点：ExitInfo1 完整 GPR 解码

这是与 base 问题相互独立的安全改进，价值在于即使旧 API 自取指失败也不该写错 CR；它本身**不**给 direct map、不自动完成 ARCH-02a。

- 当前源码 `yghv_hv.cpp:5528-5569`：CR-write 先 DecodeAssist 字节，再自取指（`yghv_protect_guest_va_to_pa` + `MmGetVirtualForPhysical`）；`5563` 失败时 `inst` 仍 NULL。随后 `5584-5604` 进硬件 fallback，写 `newCr`；`5605-5609` 直接发布到 `StateSaveArea.Cr3`/`Padding1`。故自取指失败并不安全关闭。
- fallback 只用 `(e1>>6)&3` 映射 RAX/RCX/RDX/RBX；`bit63` 时仅 `8+((e1>>8)&3)` 得 R8..R11，缺 RSI/RDI/R12..R15。[t30/t35 事故报告 `M4-ARCH-02a-context-device-20261220.md:22` 与 `impl §8`] 已记载此链。
- **外部位域旁证（需本机实证，不能直接上机改）**：AMD64 APM Vol.2 第 15 章中文译本 Rev 3.45 §15.8.1 表 15-2 写 MOV CRx 的 `EXITINFO1[3:0]` 为 GPR 编号、`[62:4]` 为 0、`[63]` 指示 MOV CRx（LMSW/CLTS 不提供，CR0 有例外）；[译文来源](https://blog.hhhhhi.com/archives/19/)（非 AMD 官方站点，仅辅助阅读；官方手册入口：[AMD APM Vol.2](https://docs.amd.com/v/u/en-US/24593_3.46_APM_Vol2)）。Linux KVM 的 `svm.c` 在检查 `X86_FEATURE_DECODEASSISTS` 且 `exit_info_1 & (1ULL<<63)` 后，以 `reg = exit_info_1 & 0xF` 读取 0..15 的通用寄存器；[Linux KVM `svm.c`](https://raw.githubusercontent.com/torvalds/linux/master/arch/x86/kvm/svm/svm.c) `kvm_register_read(vcpu, reg)` 路径。两者都与项目现用 `bits[7:6]`+`bits[9:8]` 两段式“扩展寄存器”说法不符。
- **不确定性**：上述是公开文档译本与另一内核实现，不是本机 `ExitInfo1` 原始捕获；字段是否有效可能依赖 CPUID `Fn8000_000A_EDX[DecodeAssists]`/CPU 型号/固件，CR0 特例及 LMSW/CLTS 必须区分。不可把 `bit63=0` 一律当 RAX 或扩展寄存器。
- **务实路线（把“消除 CR 写硬依赖旧 API”作为目标）**：
  1. 先在离线模型中覆盖全部 16 GPR、REX.B、R8–R15、DecodeAssist 缺失/bit63=0/无效字段等；现有 `cr_decode_pure.h` 仍是旧的“仅低 2 位组”，不能把模型绿当成硬件对。
  2. 在**另行批准的隔离测试/实机诊断镜像**，只读采集各源寄存器的原始 `ExitInfo1` 与独立已知指令字节/预期寄存器，先确认位域；绝不在未确认前允许热路径按猜测解码写 CR。若无诊断能力或风险不可接受，则不启用硬件改法。
  3. 证实后才让 CR-write 在硬件字段有效时完整解码（或作为可靠 fallback），字段无效/自相矛盾时不写猜测 `newCr`；保持原 CR3/CR4/Padding1/fake-alt/TlbControl/Rip=NRIP 顺序及 ABI。验收：离线 16/16 + 负向拒绝；目标机原始字段证据；新镜像独立实机正常路径；审计热路径不再因自取指 NULL 进入缺失寄存器回退。
  4. 即使 CR-write 完整，`HvDecodeStoreGva`/`HvReadGuestPt`/`yghv_pt_read` 等 NPF-store 解码仍走旧 API；故这只是 **ARCH-02b 优先项 / ARCH-02a 风险减缓**，不是 ARCH-02a 零 MmGet* 达标证明。

## 4. 兜底建议：ARCH-02a 的 GIF=0 bounded 目标怎么处置

**推荐：当前不交付通用 bounded 读；将 ARCH-02a 记录为 `partial`（零 MmGet* 未达成），保留 ARCH-01c 热路径为明确标注的审慎例外。** 同时把“完整硬件寄存器解码”列为下一优先验证项；它可从根上移除 CR 写对旧 API 的硬依赖。若组织必须坚持完整 ARCH-02a 零 MM 目标，则需接受：在出现可独立验证的 base/direct-map 区间证据前，该目标不开绿灯，不做“看似有界实际猜地址”的替代。

### 4.1 bounded 代码/Gating 的验收判据

以下为**将来重新开启的最低条件**，不是当前状态；当前 `stage=2` 不满足，应保持 `valid=0` 与 bounded 不接线。

1. **PASSIVE 初始化关卡**：部署件正常 PASSIVE 路径产生原始 trace：`dm_called=1`、init rc=1、`ready=1`、`base!=0`、`base` 页对齐/canonical、`ram_ranges>0`、`init_failures` 相对调用前不增加（fresh boot 或先记录基线/清统计）、`init_fail_stage=0`；并且有**独立来源**证明该 base 是 direct-map 而非另一个别名的巧合（§2.1）。仅有“四个探针一致”或 `MmIsAddressValid(base+pa)==TRUE` 不够。
2. **覆盖范围关卡**：不把 `MmGetPhysicalMemoryRanges` 的 RAM 范围当映射图；只对经物理内容比对/独立映射证据确认覆盖的 PA 区间启用。任何“全 RAM 任意帧”声明需有跨高低物理地址/热插拔等覆盖证据；否则限定低地址/白名单和明确失败域。当前历史 0x50 未解释为何高位未映射，不能靠新 base 猜测自动消失。
3. **默认关闭与最小接入**：保留 `valid==0 → yghv_ctx_phys_check 返回 0`；不自动 fall through 到旧 API；不在同一次改动同时切换 CR 与 NPF 等多路径。第一次实机启用仅一个只读消费点（给定已知 PA 的 bound self-test，优先 CR 自取指读取），先看统计与内容一致，再考虑其它路径。
4. **Fail-closed 负向验收**：无效/零 PA、越界、跨页未拆分、未发布缓存、非 canonical/对齐/溢出必须返回 0，不触碰源地址；`MmIsAddressValid` 仅辅助，不能作为 pin；失败不写 CR/不返回错页内容。统计应能区分 init 失败、refusal、walk 失败（已有字段）。
5. **热路径验收**：确认调用图/静态门禁显示目标热路径不再经旧 `MmGetVirtualForPhysical`/`MmGetPhysicalAddress`；动态原始日志出现正的 `ctx_reads` 且结果与独立读取 API（在 PASSIVE 对照，如 `MmCopyMemory(PHYSICAL)`）字节一致；负向读计数为 refusal；随后单独实机加载/控制面/停止正常、无新增未预期崩溃事件/dump、boot 未因本次测试改变（按项目已有实测口径核对事件/dump/boot）。
6. **回滚**：保留已知良好 `84DC9D5B…`/t39 镜像与备份；任何新镜像未通过上述关卡或任何一次失败，不启用 bounded，回到 ARCH-01c 受控例外并保持 records `partial`。任何新实机测试须按合同另行明确确认。

### 4.2 若最终没有可靠 base：记录口径

- 在 README/records/架构例外表写明：**“ARCH-02 当前保留 ARCH-01c 的旧 MmGetVirtualForPhysical/MmGetPhysicalAddress 热路径，作为有实机正常路径证据的谨慎例外；GIF=0 零 MM 调用目标未达成，bounded direct-map 读未启用。”**
- 不再使用“direct-map 覆盖漏洞导致 t30/t35 崩溃”这一已被推翻的归因；不把诊断用 `mem_island.c` 的保留等同于功能完成。
- `mem_island.c` 头注释 `kernel_va = direct_map_base + pa` 的安全前提、`main.c:5775-5777` 的别名注释、`yghv_hv.cpp:5585-5603` 的扩展寄存器注释均只能标为未证实/与实测或公开资料不符，不能继续作为设计依据（本次仅指出，未改源码）。
- 记录“保留 ARCH-01c”不等于宣称它零风险：当前 self-fetch 失败仍落到不完整 fallback；在 ARCH-02b/EiS 修复前，任何加强经验证的异常注入/压力、或旧 API NULL 行为都可能重现事故。

## 5. 证据索引（本会话实读）

| 事实 | 证据 | 性质 |
|---|---|---|
| 两探针 VA/PA/derived 与 stage=2；valid 未发布 | `reports/evidence-M4-ARCH-02a-t39-20261220/arch02a-t39-load.progress.log:15-31`；`reports/M4-ARCH-02a-context-device-20261220.md:21-23,41,60-63`；`impl.md §8-§9` | 实机 trace 归档 + 复盘；本文只读未重跑 |
| init 计算/失败/发布与 bounded 首检 | `YuanGuardHV/hv/mem/mem_island.c:48-183`（计算 74-111，失败 174-182）、`:197-253`（valid 首检 204、MmIsAddressValid 250-251）、`:256-273` | 当前源码 |
| 探针来源/分配/参数 | `YuanGuardHV/hv/main.c:5773-5817`；`YuanGuardHV/hv/arch/npt_core.c:108-119,1013-1018`；`YuanGuardHV/hv/common/npt.h:80-91` | 当前源码 |
| 9.321 direct-map 高 PA 0x50 与缓存 API 选择历史 | `YuanGuardHV/hv/mem/mem_pa.c:4-16,80-94`（注释：写 PA `0x355C17000` 时 `base+PA` 在 0x50；MDL 路回退）；`docs/archive/v0.4.2/KERNEL_API_CHECKLIST.md:321-344`；归档 9.315 `7861-7907` | 项目历史记录/注释，非本轮实测 |
| API 9.299/9.305 用户页/页表页问题、9.280 设计 | `YuanGuardHV/hv/features/yghv_sync.c:155-168`；`docs/archive/_ARCHIVE_HANDOFF_9.1-9.299.md:6203-6278,6800-6821`；`npt_core.c:51-55`；`npt.h:28-33`；`HANDOFF.md:4921-4973,7441-7442` | 项目历史记录 + 源码注释；9.305 说明即使页表也非保证 |
| 当前 CR-write 自取指与不完整硬件 fallback | `YuanGuardHV/hv/arch/yghv_hv.cpp:5528-5569`（DecodeAssist/自取指）、`:5584-5604`（fallback 仅 4+4 位组）、`:5605-5609`（写 CR3/Padding1） | 当前源码静态分析；未注入/实机执行此分支 |
| 外部 API 语义/限制 | WRK `iosup.c` 历史源码；OSR 讨论；ReactOS PR #8247（仅旁证）；Learn `MmAllocateContiguousMemory`、`MmIsAddressValid`、`MmCopyMemory`、`MmMapLockedPagesSpecifyCache`（见正文链接） | 外部资料，不等于目标 Windows 版本/构建的保证 |
| ExitInfo1 公开位域旁证 | AMD APM Vol.2 §15.8.1 中文译本表 15-2；Linux KVM `arch/x86/kvm/svm/svm.c`（CR_VALID / `exit_info_1 & 0xF`） | 外部公开资料；本机字段未实测，待验证 |

## 6. 局限与未做事项

- 本会话没有新的实机、驱动、内核调试器、内存写、原始硬件 ExitInfo1、CPU CPUID/型号数据；两探针解释完全来自已有归档 trace 与算术。
- 没有反汇编 ntoskrnl、没有依赖未公开 PFN 结构偏移、没有验证任何可获取 base 的私有导出；公开文档检索可能不全，因此“未找到”不是“绝不存在”。WRK v1.2/ReactOS 只作旧机制/概念旁证，不冒充现代 Windows 源码。
- 未改任何源码、构建产物、部署件或报告；本文中的 API 测试、字段确认、gating 均为后续需单独确认的建议。
