# YuanGuardHV v0.4.0 — 全核真 guest 成为默认（12 线程 1.05×，G25 17/17）

## 里程碑（相对 v0.3.0）

- **★ 全核真 guest 打通，并成为默认配置**。真实 Windows 以 guest 态运行在
  **全部 12 个逻辑核**上，12 线程吞吐 **1.05×**，G25 功能验证 **17/17**。
- **★ 停止问题解决**：此前七次蓝屏被归成一个原因（"结构上缺一个 host 执行流"），
  **那个归因是错的**。拆开看是两个独立缺陷，各有确定修法（见下）。
- 卸载 **4 秒 → 0.046 秒**：等待条件拿逻辑处理器数（12）当上界，而 206 只虚拟化
  6 个核，**条件不可满足**，每次卸载都空转等超时。

## ⚠️ Breaking Changes

**这一版有两个破坏性变更，升级前必须读。**

### 1. `RealGuestMode` 语义反转

| | 旧（≤ v0.3.0） | 新（v0.4.0） |
|---|---|---|
| `RealGuestMode=1` | 打开真 guest | **关闭真 guest**（退回桩模式） |
| 键不存在 | 关 | **开** |

注册表值现在是**禁用开关**。一台机器上如果留着旧约定写下的 `RealGuestMode=1`，
升级后会**被它自己的覆盖关掉**真 guest。

这个方向是有意选的 —— 事故应该倒向已验证的桩模式，而不是倒向较新的那条路。

### 2. `CoreCount` 默认值

从「物理核数（6）」改为「**全部处理器（12）**」。`0` 或键不存在 = 全核。

## 两个蓝屏根因（这一版的核心）

### `0xD1` @ `Sv206LaunchVm+0x1E` — guest 销毁了承载 VMRUN 帧的栈

`RtlCaptureContext` 把 guest RIP 设在 `SvVirtualizeProcessor` 内部；guest 走完
`return` 一路展开到 `Sv206CoreThread` 尾部执行 `terminateFn` —— **全程在 guest 里**。
承载 VMRUN 帧的那张内核栈被调度器回收，帧变野指针，卸载时 `vmsave` 从死页取指。

```
判据：桩模式    invmrun at unload = 0x0000000000000000
      真 guest  invmrun at unload = 0x0000000000000006   ← 六个孤儿帧
```

**`0x6` 从来不是"停止信号太弱"，是六个核的栈之记录已经不存在了。**
9.569 的强制反虚拟化救不了它 —— 清 SVME 只能弹出一个正要离开的核，
不可能复活一张已释放的栈。

**修法**：尾部改成 tick 循环，永不返回。线程活着 → 栈有效 → 停止握手有 exit 可答。

### `0x101 CLOCK_WATCHDOG_TIMEOUT` — tick 循环不让出 CPU

第一版 tick 循环是 `for(;;) { spin 200000; vmmcall; }`，每个虚拟化核一个 100% 忙线程。

```
6/12 虚拟化  → 还剩 6 个逻辑核给 Windows 处理时钟中断 → 撑得住
12/12 虚拟化 → 一个不剩                                → watchdog 响
```

dump 直接指出形状：`FAULTING_PROCESSOR: 4`，
`CLOCK_WATCHDOG_TIMEOUT_INTERRUPTS_DISABLED_nt!KiSystemCall64`。

**修法**：`KeDelayExecutionThread(KernelMode, FALSE, -1ms)` 让出处理器。
**CPU 100% → 21–29%。**

## 性能实测

基准 `tools/bench_core.cs`：固定工作量（12 线程 × 3 亿次 xorshift）、编译后执行、
**带正确性门**（12 条 lane 必须返回互不相同且非零的 sum）。
只报时间的基准分不清「快」和「错」。

| 配置 | 耗时 (ms) | 相对基线 |
|---|---|---|
| 基线（驱动 STOPPED） | 794 / 801 / 804 | 1.00× |
| 桩模式 6 核（v0.3.0 的默认） | 904 / 1070 | 1.13–1.34× |
| 桩模式 12 核 | 3211 / 3505 | 4.0–4.4× |
| 真 guest 6 核 | 815 / 825 / 875 | 1.03–1.09× |
| **真 guest 12 核（默认）** | **799 / 812 / 823 / 815 / 838** | **1.01–1.08×** |

**成本不在 hypervisor 里**：

```
handler 单次   : 1,394 ticks ≈ 0.4 us
全核总 CPU 时间 : 0.012 s
桩模式退出量    : 1,255,119
真 guest 退出量 :    27,914      ← 45 倍
```

桩的开销来自它自己的 `hlt/vmmcall` 空转。**"减核换性能"优化的是桩的空转，不是 hypervisor。**

## 验证

**G25 功能验证：17/17 ALL PASS**（全核真 guest，注册表清空走默认）。

| | v0.3.0（6 核桩） | **v0.4.0（12 核真 guest）** |
|---|---|---|
| G25 | 15/17（T7/T9 FAIL） | **17/17** |

T7 的关键判据：

```
hide 之前 driver 侧读到 : value=0xC0FFEE00C0FFEE00   （真实值）
hide 之后 GUEST 侧读到  : state=OK  value=0x0        ← DECOY 生效
```

读到 `0x0` 而不是 seed `0xC4C40000000000` —— 全核下判据进程没有被漏到 native 核上，
DECOY 对它真实存在。

**卸载**：`invmrun at unload = 0x0`，耗时 **0.07 s**。
**构建期检查**：13 脚本 / 24 条 PASS（含 9 条自检），0 FAIL。

## 新增基础设施

- **`tools/bench_core.cs`** —— 固定工作量、带正确性门的 CPU 基准。
  （第一版用 PowerShell 跑，12 线程 × 200 万次要 39.7 秒，测的是解释器不是 hypervisor。）
- **`tests/docs_check.ps1`** —— 文档门：相对链接、索引行数、空记录、最新编号、归档份数。
  上线当天就抓到两条刚写下的错（含"讨论链接语法的散文被当成链接"）。
- **`tests/docs_check_selftest.ps1`** —— 4 个真缺陷的变异自检 + 1 条反向对照。
- **`tests/stub_stack_contract.ps1`** —— `Sv206GuestStub` 体内禁移动 RSP，
  且必须仍有 `vmmcall`。把 9.444 那次 `0x1E`（外来栈上做上下文切换）钉成规则。

## 清理

删除 8 处确认零引用的死代码，以及两个死变量（`g_S206CoresExited` / `g_VmrunStopped`）。
后者不只是死，它还在污染诊断 —— `snap_vmrun_stopped` 每次都是 0，
"没有停过核"与"字段没接线"在 dump 里长得一样。

**保留**（不是漏掉）：18 个 `*_pad` 变量是故意的页隔离；两个
`*_unsafe_do_not_call` 是 Phase 2b 的设计记录；`yghv_s206_physical_cores()`
现在零调用，但保留为拓扑查询入口。

## 更正 v0.3.0 的一项结论

v0.3.0 的已知限制写着：

> 「12 个核持续在 guest 里运行，基线 29% → 加载后 **100%**，**无法在本机消除**；
> 唯一解法是换一台有 C-state 的机器。」

**那句话描述的是桩模式。** 真 guest 下 CPU **21–29%**，"换硬件"不再是解法 ——
换 guest 形态就够了。

## 资产

| 文件 | 说明 |
|---|---|
| `yuanguard_hv_v0.4.0_20261108.sys` | 稳定镜像 |
| `…sys.sha256` / `.sha1` / `.md5` | 校验文件（标准 `hash  filename` 格式）|

```
SHA256 : 90c6e804994f595c87b948e6709fba128f9e26554134347f1474f9d10d45c3e5
SHA1   : 858e459a3a66968434f4983f99a908e221ff30a0
MD5    : f68561c16f19ba3638ec8ef65e685ecb
大小   : 198528 字节
```

**签名状态**：自签名 `CN=YuanGuardHV Test`（自签根，**不在受信任根**）。
`Get-AuthenticodeSignature` 会报 `UnknownError` —— 这是自签驱动的正常表现，
不是文件损坏。校验请用上面的哈希，不要用签名状态判断完整性。

**运行需要**：管理员权限 + `testsigning=Yes`（+ 建议 `nointegritychecks=Yes`）。

**校验方式**：

```powershell
Get-FileHash .\yuanguard_hv_v0.4.0_20261108.sys -Algorithm SHA256
# 应等于 90c6e804…d45c3e5

certutil -hashfile .\yuanguard_hv_v0.4.0_20261108.sys SHA256   # 交叉验证
```

## 本机环境（复现参考）

- CPU：AMD Ryzen 5 5500（Zen3 Cezanne，Family 19h Model 50h，6 物理核 / 12 逻辑核）
- OS：Windows 10 Pro for Workstations 19045，16 GB，裸机
- 加载条件：`testsigning=Yes` + `nointegritychecks=Yes`
- 构建：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1 build.bat`

**未验证**：Zen1/2/4、Intel（本项目代码是 AMD SVM 专用）、Windows 11、嵌套虚拟化。

## 注意事项

- **升级前先清注册表**：如果 `HKLM\SYSTEM\CurrentControlSet\Services\yghvpa\Parameters`
  下有 `RealGuestMode`，删掉它才会走新的默认（真 guest 开启）。
- 测试时建议关闭 MuMu 模拟器 —— 其 `usbwifi.sys` 在本机曾独立崩溃
  （`0xD1`，空指针），会污染内核崩溃归因。
- 完整变更摘要见 [`CHANGELOG.md`](https://github.com/YuanNeoMax/YuanGuardHV-SVM-Stealth-Hypervisor/blob/main/CHANGELOG.md)；
  逐条工程记录（编号 9.x，当前 63 条）见 `docs/YUANMOD_HANDOFF_CURRENT.md`。
