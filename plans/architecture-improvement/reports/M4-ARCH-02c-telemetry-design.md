# M4 ARCH-02c 设计规格：VMEXIT 遥测每 VCPU 槽计数与 PASSIVE 聚合（只读设计）

- 日期：2026-12-20（本地）；角色：arch02c-design（只读设计，未改源码/构建/部署）。
- 证据类别：**静态源码核对 + 计划门槛对照**；本报告不含实现、构建、门禁运行或实机证据。
- 当前基线：已部署/当前 `bin` 镜像 `34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 字节（ARCH-02b 完成件，服务 STOPPED，boot `2026-12-20 11:10:14`）；`YuanGuardHV/hv/arch/yghv_hv.cpp` **9461 行**，SHA-256 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`。
- 依据：`plans/architecture-improvement/README.md` M4 节第 6 项（`:297`）、`M2/ARCH-02-vmexit-context.md`、`reports/M4-ARCH-02b-decode-device-20261220.md`、当前 `yghv_hv.cpp` / `control_device.c` / `yghv_sentry.c` / `yghv_hv_x64.asm` / `control_ioctl.h` / `main.c` / `yghv_ctl.ps1`。
- 产物：仅本报告 `reports/M4-ARCH-02c-telemetry-design.md`。

## 1. 范围、结论摘要与不做项（摘要）

**目标**：把每个 VMEXIT 路径上的共享全局遥测计数器改成固定 64 槽（按 `VpData` 指针页号 hash 选槽）的槽内原子计数，读侧只在 PASSIVE/IOCTL/卸载日志处用普通 64 位载入求和；API 签名、IOCTL 线格式、客户端输出与 guest/host 行为均不变。

**v1 转换对象（全部在 `yghv_hv.cpp`）**：
1. 总 exit 计数 `g_yghv_hvExits`（每 exit 无条件的唯一全局 `InterlockedIncrement64`）；
2. per-exit-code 表 `g_yghv_hvExitByCode[0x40..0x8D]`（每 exit 若 code 在窗口内则 `InterlockedIncrement64`，共 78 项）；
3. `g_yghv_hvVmmcalls`（`VMEXIT_VMMCALL` 路径 `InterlockedIncrement64`）；
4. `g_yghv_hvHandlerTscTotal` / `g_yghv_hvHandlerTscCount`（`SvHandleVmExit` 的 `Exit:` 块在有效样本时 `InterlockedExchangeAdd64` + `InterlockedIncrement64`）。

**不纳入 v1、但已完整盘点为热路径共享原子点**：`yghv_sentry.c` 的 exit-latency（begin/end 每 exit 调 `KeGetCurrentProcessorNumber`，end 每 exit 做 `g_exit_count++` / `g_exit_total add` / `g_exit_worst` CAS 读）、TSC 策略共享原子（`g_TscOffset`/`g_TscMode`/`g_TscInterceptArmed`，默认路径每 exit 也会做 atomic 读/写）、CPUID 策略读取、NPF/#DB 诊断环的索引原子、ASM `g_inVmrunCount` 的 `lock inc/dec`。这些是语义/ABI/策略状态，不是纯遥测；未经单独设计与确认不在 02c 中改动（详见 §2）。

**关键设计决定**：
- 槽数 `YGHV_HV_TELE_SLOTS=64`（与 `SVM206_MAX_VPD=64` 一致；静加内存约 `704*64 = 45,056` 字节 BSS/数据）。
- 槽选择只用 `VpData` 指针：`slot = (UINT32)(((UINT64)(UINT_PTR)VpData >> 12) & 63)`；`VpData` 由 `SvAllocatePageAlingedPhysicalMemory` 保证页对齐（`yghv_hv.cpp:3234-3260`，调用点 `:7190-7191`），全程**不调用 `KeGetCurrentProcessorNumber()`**（9.637 崩溃教训，`yghv_hv.cpp:1150-1179`），不分配、不进 VPD 布局。
- **槽冲突策略：冲突即共享槽（合并计数）**，不设 owner、不做 per-exit 线性探测、不设 overflow 槽；每个 exit 恰好给其 VpData 的 hash 槽加 1，聚合时对全部 64 槽求和，因此总值与 per-code 值精确、无丢失/无重复；冲突只影响“槽级 per-VCPU 归因粒度”，不改变任何对外可观察的总量语义。
- **读侧 64 位撕裂取舍**：所有 writer 都在 8 字节对齐的 `volatile LONG64` 上执行 `Interlocked*64`；x64 上 8 字节对齐的普通 64 位载入是单次原子载入（无反汇编器拆成两个 32 位写/读），因此聚合用普通 `volatile LONG64` 载入即可，不引入每槽 seq/version 或 32 位计数（32 位会溢出；seq 需要每 increment 额外两次写，反转优化目的）。代价是跨槽**非原子快照**：读取期间仍在运行的 exit 可能被部分计入，结果瞬时略滞后/非一致快照，但单调不回退、下一次读数补上；API 本来就允许这种诊断窗口（现有读也是多个独立 atomic 读取）。
- 不改 `VIRTUAL_PROCESSOR_DATA`/`GUEST_REGISTERS`/VMCB/asm 偏移，不改 `SvHandleVmExit` 退出顺序，不改任何返回值/guest 行为，不改 `control_device.c`/IOCTL/客户端。

## 2. 当前热路径共享原子计数器盘点（精确行号）

### 2.1 每 exit 共享原子计数（v1 转换对象）

| 计数器/符号 | 定义位置 | 热路径写点与频率 | 读路径（当前） | 02c 处置 |
|---|---|---|---|---|
| `g_yghv_hvExits`（总 exit） | `yghv_hv.cpp:1947`（`extern "C" { volatile LONG64 g_yghv_hvExits = 0; }`） | `SvHandleVmExit` 首条语句 `yghv_hv.cpp:4647` `InterlockedIncrement64(&g_yghv_hvExits)`；**无条件每 exit** | `yghv_hv_exits_count` `:2821-2824`；`control_device.c:2518`（`yghv_ctl_op_exitmask` `out[3]`）；`main.c:4893-4898`（卸载 `hv exits at unload`） | **转为 64 槽 `slot.exits`**，读侧求和 |
| `g_yghv_hvExitByCode[0x40..0x8D]`（78 项 per-code） | `yghv_hv.cpp:1132` | `HvExitCount` `:1134-1140`（在 code 范围时 `InterlockedIncrement64(&g_yghv_hvExitByCode[idx])`），唯一调用 `:4685`（`HvExitCount(VpData->GuestVmcb.ControlArea.ExitCode)`）；**每 exit 条件执行**（窗口内） | `yghv_hv_exit_count_of` `:1142-1148` → `control_device.c:2402/2417-2420`（`IOCTL_YGHV_EXIT_CODES` 0x834）；`yghv_hv_exit_codes_observed` `:1910-1920` → `control_device.c:2517`（`exitmask out[2]`） | **转为 64 槽 `slot.byCode[78]`**，读侧按 code 求和 |
| `g_yghv_hvHandlerTscTotal` / `g_yghv_hvHandlerTscCount` | `yghv_hv.cpp:2479-2480` | `SvHandleVmExit` `Exit:` 块 `:6433-6434`；条件 `s521_tsc0 != 0 && d != 0 && d < 100000000`（当 `d != 0` 时）；`InterlockedExchangeAdd64` + `InterlockedIncrement64`；**每 exit 采样有效时** | `yghv_hv_handler_tsc_read` `:2482-2486`；`yghv_hv_handler_tsc_reset` `:2488-2492`；`control_device.c:2334-2380`（`IOCTL_YGHV_HANDLER_COST` 0x835，读/重置 `:2367-2373`） | **转为 64 槽 `slot.handlerTscTotal/Count`**，读/重置按槽求和/逐槽清零 |
| `g_yghv_hvVmmcalls` | `yghv_hv.cpp:1110` | `case VMEXIT_VMMCALL` `:5860` `InterlockedIncrement64(&g_yghv_hvVmmcalls)`；**每次 VMMCALL exit** | `yghv_hv_vmmcalls_count` `:2826-2829`；`control_device.c:2547-2548`（`exitmask out[5]`）；`main.c:4895/4899-4900`（卸载 `hv vmmcall at unload`） | **转为 64 槽 `slot.vmmcalls`**，读侧求和 |

补充：`g_yghv_hvStormArmed` 等 `HvStormWatch`（`:1298-1344`）在**未触发风暴的普通路径不使用任何原子操作**：`:1310-1343` 只对 hash 槽做普通载入/存储，`InterlockedIncrement64/Exchange64` 仅当同一 `(code,RIP)` 连续 `YGHV_HV_STORM_LIMIT=200000` 次（`:1327-1336`）才执行。它不是争用源，02c 保持不动；其槽 hash（`:1308`）正是本设计 VpData 槽 hash 的既有先例。

### 2.2 其余每 exit 共享原子点（盘点并分类，v1 不转换）

| 位置/符号 | 当前每 exit 行为 | 现有读路径 | 为什么不纳入 v1 / 后续约束 |
|---|---|---|---|
| `yghv_sentry.c:117-148` `yghv_sentry_exit_begin/end`（热状态 `:27-50`） | begin：`KeGetCurrentProcessorNumber()` `:119-120` + `InterlockedExchange64(g_sentry_hot.s.exit_start[c], tsc)` `:121`；end：`KeGetCurrentProcessorNumber()` `:125-127` + `InterlockedExchange64(exit_start[c],0)` `:130` + `InterlockedIncrement64(&g_exit_count)` `:137` + `InterlockedExchangeAdd64(&g_exit_total,delta)` `:138` + `InterlockedCompareExchange64(&g_exit_worst,0,0)` `:142`（delta 更大时 CAS 更新 `:145`）；调用点 `yghv_hv.cpp:4971`（固定每 exit）与 `:6061`（固定每 exit） | `yghv_sentry_timing_get` `sentry.c:296-302` → `control_device.c:2091-2107` `out[11..13]`；`yghv_sentry_escape_stats_get` `sentry.c:282-294`；客户端 `sys-sentry` | **热点独立、跨文件、且使用 `KeGetCurrentProcessorNumber`**；`exit_start[c]` 需按真实 CPU 唯一配对，简单改 VpData hash 在槽冲突时会让两核互相覆盖 start（错误 latency）。要纳入需另立设计：如何无 `KeGetCurrentProcessorNumber` 获得唯一配对槽（或已证安全的 current CPU 读取）、保持 `yghv_sentry_hot_t <= 4096`（`sentry.c:89-90`）及 `worst` 聚合语义。v1 不触碰，避免把已知风险带入 02c。 |
| 每 exit TSC 策略块 `yghv_hv.cpp:4843-4923`（`g_TscOffset` `:4844`、`g_TscMode` `:4845`、`g_TscInterceptArmed` 写 `:4920`，默认 `!want_armed` 时每 exit 都执行 `InterlockedExchange(&g_TscInterceptArmed,0)`） | 默认路径每 exit：2 次 `InterlockedCompareExchange64` 读 + 1 次 `InterlockedExchange` 写；RDTSC/RDTSCP 分支还有 `g_TscMode` 读取 `:5719`、`g_TscInterceptArmed` 写 `:5809` 与若干计数 `:5731/:5746/:5755/:5762/:5773/:5810` | `yghv_hv_tsc_stats` `:3044-3062` 等（`g_Tsc*`） | 这是**策略状态**而非遥测计数；去掉 atomic 会改变跨核可见性/策略语义与设备行为。列出为真正的次级争用点，不纳入 02c。 |
| CPUID/策略读 `yghv_hv_cpuid_view_get` `:905-908`（`InterlockedCompareExchange` 读 `g_CpuidView`） | 每 CPUID exit `SvHandleCpuid` 在 `:3543` / `:3563` / `:3584` 调用；`g_CpuidViewSuppressed` 在策略非 HONEST/OFF 时 `:3550/:3566/:3587` 原子自增 | `yghv_hv_cpuid_view_stats` `:912-919` | 策略读取；不是 exit 总计数；不改。 |
| NPF/VR/Deny/#DB 诊断环索引：`g_yghv_hvNpfIdx` `:5023`、`g_yghv_hvVrIdx` `:5303`、`g_yghv_hvDenyIdx` `:5461`、`g_yghv_hvDbgIdx` `:4377`；`g_DrHits/Stale/Injected` `:4551/:4584/:4596` | 仅在对应 exit 类型（写 NPF、VR 保护路径、DENY NPF、#DB）时 `InterlockedIncrement/Add`；不是每 exit 都执行（除非该 exit 类型风暴） | `yghv_hv_flush_deny_log`/VR/NPF/DBG 汇总（`yghv_hv.cpp:275-390` 等）；`sys-health`/`mem-bp` 读数 | 环形日志语义依赖单一原子索引分配唯一槽；改每槽索引会改变日志顺序/容量/读者 flush 协议，属另一改造，不在 02c。 |
| `g_BpInt3Aligns`/`g_BpInt3CoreMask` `:6407-6411`、`g_vp_force_hits` `:6345`、`yghv_sentry_escape` 的 `g_esc*`（`sentry.c:102-113`） | 仅特定条件（INT3 策略变化、强制表命中、escape 路径）发生，不是普通 exit 固定路径 | 相应诊断 IOCTL / `sentry stats` | 条件性/非遥测主路径；不改。 |
| ASM `g_inVmrunCount` `lock inc dword ptr [g_inVmrunCount]` `yghv_hv_x64.asm:241`，`lock dec ... :290` | 每次 `vmlaunch/VMRUN` 迭代（`vmload` 后、`vmrun` 前 inc；`vmsave` 后 dec），不是 C handler 计数；在 guest stub 的 VMMCALL 循环里频率与 exit 同阶 | `yghv_hv_invmrun_count` `:2714-2716` 等，卸载/liveness 读 | 这是**活跃 VMEXIT 生命周期/释放安全计数**，不是遥测；改它需改 ASM 与 unload 等待协议（ABI/asm 不变约束），明确不做。 |
| `HvStormWatch` 风暴全局计数 `g_yghv_hvStormFires/Disarms/EssentialSeen/Last*` `:1327-1336` | 仅 `Streak==200000` 触发时；普通 exit 不执行 | `yghv_hv_storm_stats/state` `:1346-1367` | 条件性诊断；不改；其每核槽（`:1308`）也不改。 |

**合计**：健康 stub/Win 正常运行中，每个 VMEXIT 至少触及：`g_yghv_hvExits` 1 次全局自增、`g_yghv_hvExitByCode` 1 次（窗口内）；以及 v1 之外仍存在的 sentry begin/end（2 次 `KeGetCurrentProcessorNumber` + 2 次 per-core/global `xchg`/`mov`、3 次全局 `g_exit_*` 原子操作读写）、策略块 2 读 + 1 写、handler TSC 2 次全局原子，以及 VMMCALL/CPUID 等分支附加计数。02c v1 先消除四个最直接的遥测争用点；**不得在结果里声称已消除所有 VMEXIT 争用**（sentry/策略/ASM 仍在，见 §8）。

## 3. 每 VCPU 槽布局（C 结构、hash、冲突与内存）

### 3.1 常量与结构（新代码放在 `yghv_hv.cpp` 原 `:1110-1148` 区域）

```c
/* 与 SVM206_MAX_VPD 相同上限 64；每槽 64B 对齐，避免槽间伪共享 */
#define YGHV_HV_TELE_SLOTS   64u
#define YGHV_HV_TELE_MASK    (YGHV_HV_TELE_SLOTS - 1u)
#define YGHV_HV_TELE_CODES   (YGHV_HV_EXITCODE_HI - YGHV_HV_EXITCODE_LO + 1u) /* 78 */
#define YGHV_HV_TELE_PAD     (704u - (sizeof(LONG64) * (4u + YGHV_HV_TELE_CODES))) /* 704-656=48 */

typedef struct DECLSPEC_ALIGN(64) _YGHV_HV_TELE_SLOT {
    volatile LONG64 exits;                       /* offset 0   */
    volatile LONG64 byCode[YGHV_HV_TELE_CODES];  /* offset 8..631 */
    volatile LONG64 vmmcalls;                    /* 632..639   */
    volatile LONG64 handlerTscTotal;             /* 640..647   */
    volatile LONG64 handlerTscCount;             /* 648..655   */
    UINT8           pad[(YGHV_HV_TELE_PAD)];     /* 656..703，保持 sizeof==704 */
} YGHV_HV_TELE_SLOT;

static_assert(sizeof(YGHV_HV_TELE_SLOT) == 704u, "tele slot stride");
static_assert(sizeof(YGHV_HV_TELE_SLOT) % 64u == 0u, "tele slot 64B aligned");
static_assert(YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD, "tele slots must match VPD table ceiling");
static_assert(offsetof(YGHV_HV_TELE_SLOT, byCode) % 8u == 0u, "8B aligned");

DECLSPEC_ALIGN(64) static YGHV_HV_TELE_SLOT g_yghv_hvTele[YGHV_HV_TELE_SLOTS]; /* 零初始化 BSS/数据 */
```

说明：`SVM206_MAX_VPD` 当前定义在 `:1449`，晚于遥测常量区；实现时把 `static_assert(YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD, ...)` 放在 `:1449-1450` 附近（或把该定义前置一行，不改数值），其余结构放在 `:1129` 前后替换旧 `g_yghv_hvExitByCode` 定义。`DECLSPEC_ALIGN(64)` 的具体放置需经 MSVC 构建验证（当前树使用 `DECLSPEC_ALIGN(PAGE_SIZE)` 于结构成员/全局）；即使编译器对 typedef 对齐处理有差异，显式 `pad` 保证每槽 stride 704 且数组起始 64B 对齐；编译后用 `static_assert`/`/d1reportSingleClassLayout` 或 dumpbin 验证。`YGHV_HV_TELE_SLOTS=64` 合计 `704*64 = 45,056` 字节，属于驱动静态数据（不分配内核池、不触碰 VPD/VMCB/ABI 偏移）。若后续实测 64 槽内存或冲突不可接受，可另评 128 槽（≈90KB）但本设计固定 64。

### 3.2 槽选择与冲突

```c
static __forceinline UINT32 HvTeleSlot(_In_ PVIRTUAL_PROCESSOR_DATA VpData)
{
    /* 纯指针位数运算：无 call、无分支、无内存写；不得改成 KeGetCurrentProcessorNumber。 */
    return (UINT32)(((UINT64)(UINT_PTR)VpData >> 12) & YGHV_HV_TELE_MASK);
}
```
- **对齐依据**：`SvVirtualizeProcessor` 在 `yghv_hv.cpp:7190-7191` 调用 `SvAllocatePageAlingedPhysicalMemory(sizeof(VIRTUAL_PROCESSOR_DATA))`；该函数 `:3231-3261` 先 over-allocate 再 `PAGE_ALIGN`，若 `raw` 已对齐则主动后移一页（`:3253-3254`），所以返回的 `VpData` 始终 4KB 对齐 → `(self >> 12)` 的 bit0..5 是稳定页号低位，且同一次加载内同一 `VpData` 永远落在同槽。
- **无 KeGetCurrentProcessorNumber**：不调用处理器号函数；`VpData` 是 `SvHandleVmExit` 已有入参（`yghv_hv.cpp:4630-4633`），每 exit 无需额外查核。
- **冲突处理**：不同 `VpData` 若低 6 位页号相同则共享同一槽；所有计数写入仍用槽内原子（`InterlockedIncrement64`/`InterlockedExchangeAdd64`），所以两个核心同槽不会丢计数，只是该槽是两者之和。**不保存 owner、不按存活 VpData 清理/过滤、不设额外 overflow 槽**：所有 64 槽永久参与求和；VPD 被回收后其历史计数仍保留在槽中，恰好保持原全局计数器“自加载起累计”的语义（不同于按存活 VPD 过滤会丢掉历史）。
- **为何不做 first-seen 分配/存储槽号**：`VIRTUAL_PROCESSOR_DATA` 受 `sizeof` 与 asm 偏移静态断言冻结（`:636-669`），没有安全的 per-VPD 槽号字段可写；每 exit 扫描 owner 表会增加延迟和新的读写竞争；合并 hash 槽则热路径只有常量次位运算+一次槽内原子。
- **多核/热插拔**：槽选择只依赖指针；不假设 `KeGetCurrentProcessorNumber` 与亲和 mask 一致（`yghv_hv.hpp:207-211` 已记录该陷阱）；核心迁移/热插拔不会改变已有 `VpData*` 的槽；新 `VpData` 按自身页号入槽。

### 3.3 每 VCPU 热路径写入（替换锚点）

```c
static __forceinline void HvExitCountSlot(_In_ UINT32 slot, _In_ UINT64 code)
{
    if (code >= YGHV_HV_EXITCODE_LO && code <= YGHV_HV_EXITCODE_HI)
        InterlockedIncrement64(&g_yghv_hvTele[slot].byCode[code - YGHV_HV_EXITCODE_LO]);
}
```
`SvHandleVmExit`（`yghv_hv.cpp:4630` 起）只加局部变量并替换写入目标，不改其它语句顺序：
```c
BOOLEAN NTAPI SvHandleVmExit(PVIRTUAL_PROCESSOR_DATA VpData, PGUEST_REGISTERS GuestRegisters)
{
    ...原有局部声明...
    UINT32 teleSlot = HvTeleSlot(VpData);   /* 新增：在首个计数前，纯位运算 */

    /* 原 :4647 */
    InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits);
    ...
    /* 原 :4685 */
    HvExitCountSlot(teleSlot, VpData->GuestVmcb.ControlArea.ExitCode);
    /* :4695 HvStormWatch(VpData) 原样保留 */
    ...
    /* 原 :5860 case VMEXIT_VMMCALL */
    InterlockedIncrement64(&g_yghv_hvTele[teleSlot].vmmcalls);
    ...
    /* 原 :6433-6434 Exit: 有效样本条件内 */
    InterlockedExchangeAdd64(&g_yghv_hvTele[teleSlot].handlerTscTotal, (LONG64)d);
    InterlockedIncrement64(&g_yghv_hvTele[teleSlot].handlerTscCount);
    ...
}
```
约束：`teleSlot` 是 `SvHandleVmExit` 栈上局部量（不落 VPD、不是全局）；总 exit 增量仍在进入函数后、任何分支/switch/exit 语义之前执行；`HvExitCount` 的窗口条件保持 `>=0x40 && <=0x8D`（窗口外 exit 仍不进 per-code 表，和现在一致）；`HvStormWatch`、`s521_tsc0`、TSC 质量门条件、`Exit:` 唯一出口均不改。新增 `HvTeleSlot`/`HvExitCountSlot` 是 `static __forceinline`，不导出、不增加 `Sv*` root、不引入阻塞/分配/API 调用。

## 4. PASSIVE 读侧聚合与返回值语义

### 4.1 读取原语与撕裂取舍

```c
/* 读侧只允许 PASSIVE/IOCTL/卸载日志路径调用；不得被 Sv* 热路径调用。 */
static __forceinline UINT64 HvTeleLoad64(_In_ volatile LONG64 *p)
{
    return (UINT64)(*p);   /* x64 8B 对齐单次 64-bit 载入；见下文取舍 */
}
```
**为什么不用 seq/version 或 32 位计数**：
- 每个字段是同一地址上单调递增的单一 64 位字，writer 用 `InterlockedIncrement64`/`InterlockedExchangeAdd64`（都是带 lock 的 8B 原子 RMW）；x64 架构保证 8 字节对齐 64 位普通 load/store 是单拷贝原子，不会出现高 32/低 32 撕裂。`static_assert` 固定 stride/字段 8B 对齐；离线反汇编与代码复核确认 volatile load 是单条 `mov r64, qword ptr [addr]`（不是两个 32-bit load）。
- 32 位对齐计数虽无撕裂但会在 2^32 次（旧实测首轮已 8e8 量级，长时间运行可越过）回绕，直接违背 per-code 诊断与总计数精确语义，因此拒绝。
- 每槽 seq/version 需要 writer 在每次 increment 前后各做一次原子写（甚至奇偶校验），把每个 exit 的 1 次原子操作变成 3 次并增加槽内竞争，抵消优化收益；且多个槽的完整一致快照仍需额外协议，本 API 不提供多字事务语义，因此不采用。
- 若未来要求更强的读取一致性，可在 PASSIVE 用 `InterlockedCompareExchange64(ptr,0,0)` 逐字段读取（强制 lock 读；但仍是多字段非原子快照，且 5000 次/命令的 lock 读在 PASSIVE 可接受却无必要）。当前选择普通 volatile 载入，代价是**聚合值跨槽为瞬时近似**：读取循环期间仍在跑的 exit 可能已被计入某些槽而未被另一些槽计入；因为每槽单调不回退，单线程连续两次调用聚合和单调不减（第二次循环开始晚于第一次结束，逐槽读取值不小于第一次），并在下一轮补齐，偏差上限约“读取循环期间的并发 exit 数”。`handler_tsc_read` 的 total/count 分槽读取也可能跨越样本窗口（原来两全局分离读也有同类问题），不新增保证。

### 4.2 各 API 聚合实现（签名与返回值语义不变）

```c
/* 放在读侧函数附近；static，非岛内入口。 */
static UINT64 HvTeleSumExits(VOID)
{
    UINT64 s = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) s += HvTeleLoad64(&g_yghv_hvTele[i].exits);
    return s;
}
static UINT64 HvTeleSumCode(UINT32 idx) /* idx in 0..77 */
{
    UINT64 s = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) s += HvTeleLoad64(&g_yghv_hvTele[i].byCode[idx]);
    return s;
}

extern "C" LONG64 yghv_hv_exits_count(VOID)              /* 原 :2821-2824 */
{ return (LONG64)HvTeleSumExits(); }

extern "C" LONG64 yghv_hv_exit_count_of(UINT64 code)      /* 原 :1142-1148 */
{
    if (code < YGHV_HV_EXITCODE_LO || code > YGHV_HV_EXITCODE_HI) return -1;
    return (LONG64)HvTeleSumCode((UINT32)(code - YGHV_HV_EXITCODE_LO));
}

extern "C" LONG yghv_hv_exit_codes_observed(VOID)         /* 原 :1910-1920 */
{
    LONG n = 0; UINT32 idx;
    for (idx = 0; idx < YGHV_HV_TELE_CODES; idx++)
        if (HvTeleSumCode(idx) != 0) n += 1;
    return n;
}

extern "C" LONG64 yghv_hv_vmmcalls_count(VOID)           /* 原 :2826-2829 */
{
    UINT64 s = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) s += HvTeleLoad64(&g_yghv_hvTele[i].vmmcalls);
    return (LONG64)s;
}

extern "C" void yghv_hv_handler_tsc_read(UINT64 *total, UINT64 *count) /* 原 :2482-2486 */
{
    UINT64 t = 0, c = 0; UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) {
        t += HvTeleLoad64(&g_yghv_hvTele[i].handlerTscTotal);
        c += HvTeleLoad64(&g_yghv_hvTele[i].handlerTscCount);
    }
    *total = t; *count = c; /* 与原实现相同的非空指针契约 */
}

extern "C" void yghv_hv_handler_tsc_reset(VOID)          /* 原 :2488-2492 */
{
    UINT32 i;
    for (i = 0; i < YGHV_HV_TELE_SLOTS; i++) {
        InterlockedExchange64(&g_yghv_hvTele[i].handlerTscTotal, 0);
        InterlockedExchange64(&g_yghv_hvTele[i].handlerTscCount, 0);
    }
}
```
说明：原 `yghv_hv_handler_tsc_read` 对 `total`/`count` 直接解引用（`:2484-2485`），实现时保持相同契约或加 NULL 防御但不改变正常输出；原 `yghv_hv_handler_tsc_reset` 用两次 `InterlockedExchange64` 清零；新实现逐槽 `InterlockedExchange64` 清零（PASSIVE；期间活动核仍可并发累加，和旧 reset 一样不是停止世界快照，窗口略长但无 API 变化）。旧 `g_yghv_hvExits`、`g_yghv_hvExitByCode`、`g_yghv_hvVmmcalls`、`g_yghv_hvHandlerTscTotal/Count` 在树内除本文件外无生产者/读者（§2 已列读路径全部走公开函数）；实现时删除/停止写这些旧热点全局，避免双写/双源（若构建检查发现外部引用则以编译错误/符号审计阻断，不得留可写别名）。

## 5. 精确修改锚点与不改变项

### 5.1 修改锚点（当前 9461 行 `yghv_hv.cpp`；行号以当前提交为准）

| 位置（当前行号） | 改动 |
|---|---|
| `hv/arch/yghv_hv.cpp:1107-1111` | 删除/停用 `static volatile LONG64 g_yghv_hvVmmcalls = 0;`（或保留注释说明移入槽）；新增遥测常量/结构/数组/内联 `HvTeleSlot`、`HvExitCountSlot` 于 `:1112-1148` 区段。 |
| `:1130-1148` | 替换 `g_yghv_hvExitByCode` 与 `HvExitCount` 为 `YGHV_HV_TELE_SLOT`/`HvExitCountSlot`；保留 `#define` LO/HI 数值不变；`yghv_hv_exit_count_of` 改为跨槽求和（签名不变）。 |
| `:1449` 附近 | 增加 `static_assert(YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD, ...)`（不改 `SVM206_MAX_VPD=64`）。 |
| `:1910-1920` | `yghv_hv_exit_codes_observed` 改为对 78 个 code 各自跨 64 槽求和后计数；返回 `LONG` 语义不变。 |
| `:1947` / `:2479-2492` / `:2821-2829` | 移除旧全局定义或停止使用；`yghv_hv_handler_tsc_read/reset`、`yghv_hv_exits_count`、`yghv_hv_vmmcalls_count` 改为 §4.2 聚合实现；公共签名不变。 |
| `SvHandleVmExit` `:4630-4647` | 新增局部 `UINT32 teleSlot = HvTeleSlot(VpData);`；`InterlockedIncrement64(&g_yghv_hvExits)` 改为槽 `.exits`；仍为进入 handler 后首个计数动作、任何分支前。 |
| `:4685` | `HvExitCount(VpData->...ExitCode)` → `HvExitCountSlot(teleSlot, VpData->...ExitCode)`；不改 `HvStormWatch`（`:4695`）。 |
| `:5860` | `case VMEXIT_VMMCALL` 的全局 vmmcalls 自增改为槽 `.vmmcalls`；RIP/NRip/VmrunShouldExit/ExitVm 顺序不变。 |
| `:6428-6436` | `Exit:` 块 handler TSC `InterlockedExchangeAdd64`/`InterlockedIncrement64` 改槽 `.handlerTscTotal/.handlerTscCount`；条件表达式与 `s521_tsc0` 局部变量不动。 |
| 注释更新 | 更新 `:1112-1129`、`:1923-1947`、`:2471-2486`、`:2819-2829`、`:4639-4647`、`:4673-4685` 注释，写明 64 槽/hash/冲突合并/PASSIVE 聚合；不改语义。 |

**不改文件/接口**：`hv/arch/yghv_hv_x64.asm`、`yghv_hv.hpp`、`hv/common/svm_defs.h`、`hv/common/yghv_cr_decode.h`、`hv/control/control_device.c`、`hv/common/control_ioctl.h`、`hv/main.c`、`build.bat`、`tools/yghv_ctl.ps1` 与测试脚本均不需要改；若实现中发现需要改它们，则超出 02c v1 设计，先停下复审。

### 5.2 不改变项（冻结清单）

- **ABI/函数签名**：`SvHandleVmExit(PVIRTUAL_PROCESSOR_DATA, PGUEST_REGISTERS) -> BOOLEAN`、`yghv_hv_exits_count(void)->LONG64`、`yghv_hv_exit_count_of(UINT64)->LONG64`、`yghv_hv_exit_codes_observed(void)->LONG`、`yghv_hv_vmmcalls_count(void)->LONG64`、`yghv_hv_handler_tsc_read(UINT64*,UINT64*)`、`yghv_hv_handler_tsc_reset(void)` 全部原签名。
- **IOCTL/线协议**：`IOCTL_YGHV_EXITMASK`（0x82A，`control_ioctl.h:292-294`；`control_device.c:2432-2579`，out[2]=distinct observed、out[3]=total exits、out[5]=vmmcalls）、`IOCTL_YGHV_EXIT_CODES`（0x834，`control_ioctl.h:563-567`；`control_device.c:2382-2430`，每 code qword）、`IOCTL_YGHV_HANDLER_COST`（0x835；`control_device.c:2334-2380`）字段下标、qword 单位、返回长度/`info` 与语义全不变；`main.c:4897-4900` 卸载 log 字段原样。
- **汇编/VMCB/VPD/GUEST_REGISTERS**：`VIRTUAL_PROCESSOR_DATA` 成员、`sizeof` 断言（`:636-669`）、Guest/Host VMCB 布局、`HostStackLayout` 偏移、`YghvHvLaunchVm`（`asm:114-456`）与 `SvHandleVmExit` 返回路径/栈帧/保存寄存器不改；`HvStormWatch`（`:1298-1344`）不改；`g_yghv_hvLiveVpd[64]`（`:1450`）及注册/卸载/并发遍历逻辑不改。
- **退出顺序/guest 行为**：所有 case 的 RIP/NRIP/EventInj/Cr2/CR3/CR4/`TlbControl`/`VmcbClean`/`ExitVm` 写点与顺序不变；total 计数仍最先；per-code 计数仍在 `ExitCode` 唯一读取点（不按 case 重复插桩）；不得在失败/退出路径遗漏或多计（`Exit:` 唯一出口不变）。
- **读数语义**：`-1` 仅由 `yghv_hv_exit_count_of` 对窗口外 code 返回；窗口内计数聚合为精确和（无饱和、无回绕策略改变）；`exit_codes_observed` 仍只统计 `0x40..0x8D` 中累计非零的 distinct code 数；`handler-cost` 的 total/count 含义与 reset 窗口语义不变（total 含 instrumentation 不变）；`exits`、`vmmcalls`、`exitmask out[2..3]` 在任一稳定时刻与旧全局值的累计值一致（除并发读取的瞬时滞后/快照差）。

## 6. 度量与验收（性能决定保留/回退）

### 6.1 离线与静态（必须在本机先全部通过，不依赖实机）
1. **离线模型（实现阶段新增 `plans/architecture-improvement/m4/telemetry_model.py`，本设计不创建）**：枚举 64 槽、不同页对齐 VpData 指针（含 hash 到同槽的冲突对、全部 64 槽边界地址、非对齐/高位 64-bit 地址只验证 mask 范围），模拟多核 interleaving 的 `exit`/`byCode`/`vmmcalls`/`handlerTsc` 原子累加与 PASSIVE 顺序读：断言 (a) 每槽 writer 只改本槽；(b) 总 exit 和 per-code 和等于事件总数（任何冲突/迁移/并发顺序）；(c) 78 code 映射索引无越界；(d) observed 等于非零 code 集合；(e) 单读者连续两次聚合单调不减，允许中间快照滞后；(f) reset 只清 handler TSC 槽，不清 exit/exitByCode/vmmcalls；(g) 槽偏移 8B 对齐/stride 704/数组总大小 45,056；(h) hash 对任意 64-bit 指针结果在 0..63。
2. **静态反汇编/符号审计**：用 MSVC/objdump 对最终对象检查 `SvHandleVmExit` 入口与 `Exit:` 附近不再出现 `lock inc qword ptr [rip+全局符号]` 形式，而是槽地址计算后 `lock inc qword ptr [reg+offset]`；`teleSlot` hash 无 `call`/无 `KeGetCurrentProcessorNumber` 引用（`yghv_hv.cpp` 的 grep 变化仅在既有位置之外为 0；注意既有 `:6409/:7106/:7243/:7318/:7424/:8356/:8411` 不在本任务删除范围）；聚合读循环为单次 64-bit `mov`；源文件行数/符号清单无新导出。
3. **构建静态断言**：`sizeof(VIRTUAL_PROCESSOR_DATA)`/`offsetof` 原有断言、`YGHV_HV_TELE_SLOT` 704B/64B 对齐断言、`YGHV_HV_TELE_SLOTS==SVM206_MAX_VPD` 断言全过；干净环境默认重建成功，候选镜像字节数与哈希记录（预计较 335,232 增加约 45KB 静态数据，实际以构建 manifest 为准）。
4. **既有模型回归**：`cr_decode_model_v2.py` `ARCH02B_CR_DECODE_V2 pass=208 fail=0`、`cr_decode_model.py` 10/10、`island_range_model.py` 11/11、`context_cache_model.py`/`retire_model.py`/`registry_model.py`/`reserve_model.py` 全部 EXIT 0。

### 6.2 可选实机测量（需用户另行明确确认部署/上机；本设计不执行）
- **环境限制**：当前无内核符号/性能采样器保证、无现成吞吐负载生成器；不要依赖 Windbg/kernel ETW；只用现有 USER-visible 控制面读数，避免新 ABI/新 IOCTL。
- **基线**：当前部署镜像 `34038BB4…`/335,232（服务 STOPPED；boot `2026-12-20 11:10:14`）。测量前记录 `handler-cost`、`exit-mask`、`exit-codes`、`sys-sentry` 的基础读数；部署候选后同一机器、同一负载、同一核数/服务配置测量，结束后恢复旧镜像并核对 `verify_artifact.ps1 -DeployCheck`。
- **固定负载协议**：选择一个可重复的既有操作序列（例如固定时长的 guest stub/既有自测负载，保持相同进程数/亲和/持续时间；不得为测量改源码或加驱动 hook），每个镜像至少 5 轮交替测量：在负载前 `yghv_ctl.ps1 handler-cost reset`，负载结束读 `handler-cost`（`total`、`samples`、`tsc now`）与 `exit-mask`（out[3] total、out[2] distinct、out[5] vmmcalls）或 `exit-codes`；用 TSC 差值算窗口；记录每轮 `avg_ticks = total/samples`、`exits_per_tsc = Δexits/Δtsc`、`vmmcalls` 增量与 per-code 分布。
- **正确性实机观察（必须）**：加载/停止正常（无新 1001/6008、boot 不变、服务 STOPPED）；`exit-mask` 的 out[2] distinct 与 `exit-codes` 非零 code 集合一致；`exit-codes` 的 per-code 和与 total 的差异只能由 `0x40..0x8D` 之外的退出码解释（正常 stub 若只有窗口内码应一致，若存在 NPF 等窗口外码则说明差值来源，不能盲判失败）；`handler-cost` total/count 非负且 count!=0；卸载 `hv exits at unload`/`hv vmmcall at unload` 仍为合理非零/单调值；卸载无残留（既有 `resume pages left`/`invmrun`/`vpd freed` 行与旧镜像一致）。
- **保留门限（先验，实测前不得改）**：在相同固定负载下，**中位 `avg_ticks`（handler-cost total/count）或相对 `exits_per_tsc`（exit-mask out[3]/TSC）至少一项相对基线改善 ≥3%**，且另一项不退化超过 2%，全部 5 轮数据无正确性失败/异常事件，才标记 02c 保留；若改善 **<3% 或落在测量噪声内（5 轮中位数差 <3%）**，按“未证明收益”**回退到 `34038BB4…/335,232`**，不保留 45KB 静态数据成本。若无法获得受控实机负载，本报告结论仅到静态/离线门禁，**不得宣称已保留/性能通过**。
- **测量注意**：handler-cost 的 `s521_tsc0` 起点在 `:4739`，只覆盖 handler 体到 `Exit:`，**不含**入口 `g_yghv_hvExits`/`HvExitCount`/`HvStormWatch` 开销；因此必须同时测 `exits/tick` 吞吐才能看到入口计数器收益。当前 v1 未改 sentry 每 exit 的全局原子（§2.2），它仍是瓶颈，预期吞吐改善会被限制；如实记录，不得把剩余争用归咎于本改动或声称彻底消除。

## 7. 静态门禁、文档同步与回退点

### 7.1 实现前/后必须跑的静态门禁

按 `README.md` 的 M4 t48 口径（实现后重新跑，不以历史通过代替）：
- `validate-plan.ps1`（records 格式/PASS）；
- `docs_check.ps1`（带 `YGHV_CHECK_STATS` 指向源码树外计数文件，避免 SKIP）；
- `source_citation_check.ps1`；
- `run_map_checks.ps1`；
- `island_alloc_check.ps1`（不得出现新分配可达；当前基线 0/88、139 funcs）；
- `island_write_check.ps1`（不得新写者；当前基线 195）；
- `irql_contract_check.ps1`（岛内无阻塞/等待；新 helper 不得引入 API）；
- `passive_api_check.ps1`（PASSIVE 读路径可达 PASSIVE 根；当前基线 139 island/778 PASSIVE）；
- `island_entry_check.ps1`（**57 doors / 预算 60** 当前基线；新 helper 必须 `static __forceinline` 或岛内仅在闭环中，不允许新外部门/宏隐藏，门数应保持 57）；
- `eol_check.ps1`；
- `exit_rip_contract.ps1`（38 cases；本次不改 switch/RIP，必须全 PASS）；
- 结构/布局/偏移相关现有检查（`struct_layout_check.ps1`、`page_layout_check.ps1`、`trapframe_guard_check.ps1`、`kernel_offset_check.ps1` 等，由 `run_source_checks.ps1` 汇总）以证明 VPD/asm 偏移未变；
- `verify_artifact.ps1 -DeployCheck`（若只构建未部署则记 built-current；实机部署另需用户确认）。

**source_citation 注意**：本报告新增不修改 `docs/`；实现修改 `yghv_hv.cpp` 会使其行号漂移，`docs/HANDOFF.md`/`docs/PLAN.md` 中对 `yghv_hv.cpp` 的 live 引用必须按惯例做独立 citation sync 并重跑 `source_citation_check.ps1`（只改 docs 的同步任务另报）；不要在实现任务中顺手改无关文档。

### 7.2 回退点（实现前先创建，不得跳过）
- 源码备份：实现前创建 `work/m4-arch02c/backup/`，复制 `YuanGuardHV/hv/arch/yghv_hv.cpp`（当前 9461 行，SHA-256 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`）及任何被选中修改的伴随文件（若仅 v1，则只有该文件），记录备份清单 SHA-256。
- 上一镜像/部署回退：已部署且已知可用镜像 **`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 字节**；按仓库惯例在 `work/m4-arch02c/backup/` 保存其副本（如 `yghv_pa.34038BB4.backup.sys`）并核对哈希；更早基线 `84DC9D5B…/334,208` 位于 `work/device-arch02b/yghv_pa.before-arch02b.bak.sys`，冻结源基线见 `D:/yuanguard_baseline_20261219/`。
- 回退动作：若静态门禁/构建失败或性能 <§6.2 门限，恢复 `yghv_hv.cpp` 备份（若改伴随文件一并恢复）、还原构建产物；若已部署则把 `C:/yghv_pa.sys` 与 `YuanGuardHV/bin/yuanguard_hv.sys` 恢复为 `34038BB4…/335,232` 并重跑 `verify_artifact.ps1 -DeployCheck`、`docs_check`/`emit_current.ps1`，同步 `docs/HANDOFF.md` image-hash（如需）；不提交 Git、不 push。

## 8. 明确不做项（边界）

1. **不证明弱内存模型/编译器优化正确性**：不写形式化内存序证明，不引入依赖 seq/版本的双字事务；只依赖 x64 8B 对齐原子写与单次对齐 64-bit 载入 + 单调聚合的明确工程假设，并在静态/离线门禁固定布局和代码生成检查。
2. **不处理跨 CPU/线程迁移语义**：`SvHandleVmExit` 一次调用内不迁移，`VpData` 指针与 hash 槽恒定；不按当前 CPU 索引、不用 `KeGetCurrentProcessorNumber`，不增加每个 VPD 的槽号字段/不改 `VIRTUAL_PROCESSOR_DATA` 布局。若未来出现跨核共享同一 VpData 的异常用法，槽合并求和仍不丢计数，但 per-VCPU 归因粒度不再细化（不新增此保证）。
3. **不新增遥测 ABI**：不增 IOCTL、不增/改结构体字段、不增客户端命令或输出格式、不改 `control_device.c`/`control_ioctl.h`/`yghv_ctl.ps1`；不暴露每槽计数给用户态，不新增 reset 接口（除既有 handler TSC reset 语义保持）。
4. **不改策略/生命周期/诊断环**：不改 TSC 冻结策略原子（`g_Tsc*`）、CPUID 策略原子（`g_CpuidView*`）、sentry 退出延迟（`yghv_sentry.c` 的 `g_exit_count/total/worst` 与 `exit_start[]`，其 `KeGetCurrentProcessorNumber` 用法留待独立小项重新设计）、NPF/VR/Deny/DBG 环索引、DR 计数、风暴全局计数/拦截位、`g_inVmrunCount` ASM 计数、`g_yghv_hvLiveVpd`/VPD 生命周期。
5. **不改 guest/host 可观察行为**：不改任何退出分支的 RIP/EventInj/Cr2/Cr3/Cr4/TlbControl/VmcbClean/ExitVm/返回值；不改变 `SvHandleVmExit` 退出顺序或汇编入口/退出路径；不增加岛内分配/free/等待/锁/API。
6. **未完成的度量不冒充完成**：本设计不声称 02c 已实现、已构建、已门禁或已实机通过；未取得用户确认不得修改源码/构建/部署；未按 §6.2 实测不标记保留。

## 9. 证据与行号索引（只读核对）

- 热路径与定义：`yghv_hv.cpp:1107-1148`（vmmcalls/exit-by-code 区）、`:1298-1344`（HvStormWatch）、`:1449-1452`（VPD 宏/LiveVpd）、`:1910-1920`（observed）、`:1947`（总 exits 定义）、`:2479-2492`（handler TSC）、`:2821-2829`（exit/vmmcalls 读）、`:3231-3262`（页对齐分配）、`:4630-4695`（SvHandleVmExit 入口）、`:4971/:6061`（sentry exit timing 调用）、`:5860`（VMMCALL）、`:6428-6436`（handler TSC exit）、`:7190-7191`（VPD 分配调用）。
- 调用方/协议：`YuanGuardHV/hv/control/control_device.c:2334-2380`（handler-cost）、`:2382-2430`（exit-codes）、`:2432-2579`（exitmask，out[2] :2517、out[3] :2518、out[5] :2548）、`:5582-5592`（IOCTL dispatch）；`main.c:4893-4900`；`control_ioctl.h:274-294`（exitmask 文档/0x82A）、`:545-567`（EXIT_CODES 0x834）；`tools/yghv_ctl.ps1:2325-2447`（客户端）。
- 其它原子点：`yghv_sentry.c:27-50`（hot 结构）、`:102-148`（escape/exit timing）、`:282-302`（stats/timing 读）；`yghv_hv_x64.asm:241/:290`（inVmrun lock inc/dec）、`:402`（SvHandleVmExit call）；`yghv_hv.cpp:4843-4923`（TSC 策略 hot 块）、`:905-919`（cpuid view）、`:1327-1336`（storm fires）、`:4377/:4551/:4584/:4596`（DBG/DR）、`:5023/:5303/:5461`（NPF/VR/DENY ring）、`:6407-6411`（BP align）。
- 前置报告/状态：`plans/architecture-improvement/README.md:297`（M4 order item 6）、`:546-597`（ARCH-02b 记录）、`:750`（当前入口）；`reports/M4-ARCH-02b-decode-device-20261220.md`（已部署 `34038BB4…/335,232`、`yghv_hv.cpp` 9461 行）；`m2/ARCH-02-vmexit-context.md`（入口/上下文/禁止 API 约束）。
- 本报告为只读设计产物；未修改任何源码、构建脚本、部署文件、docs 或测试文件。