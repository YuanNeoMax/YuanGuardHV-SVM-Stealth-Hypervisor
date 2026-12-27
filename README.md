# YuanGuardHV

> **客户端完整性保护 / 反作弊内核组件** —— AMD-V (SVM/NPT) 虚拟化层实现的进程与内存防篡改。
> 前身是内核驱动版 YuanGuard（Minecraft/Forge 进程保护），本仓库将其保护能力迁移到 AMD SVM 虚拟化层实现。

**它是什么**：一个跑在虚拟化层下的**反作弊 / 客户端完整性保护**产品内核组件。护着的进程，别的进程改不动 —— 内存写被 NPT 拦截并回滚、句柄被回调降权、线程与进程的终止被拦住、代码页与数据页的完整性由 hypervisor 侧裁决而非宿主内核。保护语义与宿主内核解耦：宿主内核对这套逻辑「看不见」，因此连**以管理员权限运行的工具**同样被拦在同一个裁决点上。

[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](https://opensource.org/licenses/MIT)

**⚠️ 实验性项目。** 本项目涉及内核模式虚拟化、驱动加载与反侦查（stealth）技术，仅供拥有合法授权的安全研究/学习用途。驱动加载需要管理员权限与测试签名环境，运行不当可能导致系统崩溃（蓝屏）。详见文末[合规与法律声明](#合规与法律声明)。

---

## 目录

- [一句话现状](#一句话现状)
- [项目背景](#项目背景)
- [核心架构](#核心架构)
- [性能（实测）](#性能实测)
- [目录结构](#目录结构)
- [功能与能力面](#功能与能力面)
- [已验证平台](#已验证平台)
- [环境要求](#环境要求)
- [构建](#构建)
- [加载与运行](#加载与运行)
- [客户端用法](#客户端用法)
- [测试](#测试)
- [文档索引](#文档索引)
- [已知限制与路线图](#已知限制与路线图)
- [版本与变更记录](#版本与变更记录)
- [合规与法律声明](#合规与法律声明)

---

## 一句话现状

**真实 Windows 以 guest 态运行在全部 12 个逻辑核上；页写保护、注入、内存引擎与卸载都在真机上验过。**

```
默认配置      : 真 guest + 全核（9.577 起）
12 线程吞吐   : 840-860 ms（基线 794-804 ms）≈ 1.05-1.08×
虚拟化计数    : entries=12  early-returns=12  cores-marked=12  disagrees=0
页写保护      : armed 页的用户态写入被拒（998 ERROR_NOACCESS），值不变
注入          : alloc/write/thread/free 全链，线程真的跑起来（tid 有效、running）
静态检查      : 56 个脚本 / 309 条 PASS / 225 条自检；[FAIL]=0
镜像          : 340,352 字节  SHA256 316095C3…（v0.5.1）
卸载          : 0.07 s，invmrun at unload = 0x0
```

> 判据 `invmrun at unload = 0x0` 是唯一可信的「没坏」证据：被虚拟化的每个核都干净离开了 VMRUN，镜像可以安全 unmap。

---

## 自 v0.5.0 以来的变化（v0.5.1）

本次是 **PATCH 版本**（无 Breaking 变更）：**M0–M5 架构改进与工程治理落地**、协议能力位追加、构建主线唯一化、NPT 代际回收加固、VMEXIT 元数据表与门禁，以及一次行为不变的结构拆分（M6）。完整条目见 [`CHANGELOG.md`](CHANGELOG.md) 的 v0.5.1 节。

**M0–M5（首次随本版发布）**：

| 里程碑 | 内容 |
|---|---|
| **M0** | 可信基线 + 独立构建入口（compile-only / link / gates / sign / verify）、产物身份清单、`verify_artifact -DeployCheck` |
| **M1** | 协议与设备可用性：DEF-01 设备发现统一（`YghvDevice\DeviceName`）、DEF-02 回复长度契约、DEF-03 Java unprotect、DEF-04 NO_DEVICE 清理 |
| **M2** | 设计门槛：ARCH-01 NPT 所有权/回收模型、ARCH-02 VMEXIT 上下文清单与纯 CR 解码（离线模型 + 反例） |
| **M3** | 生命周期与就绪：DEF-05 局部回滚（FI-1..4 实机 PASS）、DEF-06 核心状态 + 启动屏障、ARCH-03 owner/phase 台账（13 项） |
| **M4** | 低层落地：ARCH-01a 代际空闲栈、ARCH-01b PT registry、ARCH-01c reader-epoch 退休、ARCH-02a 岛内上下文、ARCH-02b 纯解码、ARCH-02c 每 VCPU 遥测 |
| **M5** | 服务/注册表/通道边界：`command_metadata.json` 单一来源、ETW/HIDE/APC typed shared services（`*_svc_exec`）、各通道鉴权独立、追加式能力位 |

| 项 | 位置 | 说明 |
|---|---|---|
| **U-03 能力注册表** | `YGHV_RC_PING` | v1 契约不变，追加 `out[2]` op 位图 / `out[3]` 能力位图 / `out[4]`/`out[5]` 位宽；能力位全部由编译期宏推导，无字面量 |
| **U-03 客户端常量** | `tools/yghv_client_consts.ps1` · `YghvClientConsts.java` | 由 `plans/.../m5/gen_client_consts.py` 从元数据三层交叉校验生成（117 常量），`--check` 检测漂移 |
| **U-01 构建主线唯一化** | `build.bat` | 未设 env 时自动 206+B+GNPT；非 206 在编译前 fail-closed，需显式 `YGHV_LEGACY_OPT_IN=1` |
| **U-02 NPT 代际回收** | `hv/arch/npt_core.c` | 代际栈 / registry / reader-epoch 退休 + 协议硬化（claim 后复检） |
| **U-04 VMEXIT 元数据** | `plans/.../m2/vmexit_route_table.json` | 38 个 `case VMEXIT_*` 的测试元数据表 + 门禁双向锁；**热路径仍是 switch，不做插件化** |
| **M6 结构拆分** | 纯搬运、行为不变：`hv/control/`、`hv/features/*_adapter.c`（七个）、`hv/protect_*.c`、`hv/common/yghv_trace.c` | 控制面 / 保护 / 诊断 / 配置拆分 + adapter 化 |
| **门禁** | 新增 build_default、npt_gen_reclaim、capability_registry、vmexit_route_meta、resource_ledger、arch04_metadata 等（见 `tests/`） | 另有三个 typed-service 源码门禁 |

---

## 项目背景

- 早期版本是运行在 Ring 0 的内核驱动（YuanGuard），直接挂钩内核函数来保护 Minecraft/Forge 进程。
- 本仓库（YuanGuardHV）把同样的一套保护逻辑（内存写保护、进程终止保护、句柄保护、常驻）**搬进 AMD SVM 虚拟化层**，通过 NPT（Nested Page Table）+ VMMCALL + VMEXIT 拦截实现：
  - 保护语义与宿主 OS 解耦，宿主内核对保护逻辑「看不见」；
  - **OS-as-guest 已打通**：vendored 上游 SimpleSvm 逐字进场，真实 Windows 以 guest 态运行，页写保护全链（arm→NPF→岛内裸判→重武装→看门狗→在线卸载）硬件实证。
- 双路线并存：非驻留合成 guest 路线（驱动在真实 Windows 中运行，用合成 resident guest 承载 VMRUN 验证链）+ **206 主线**（OS-as-guest，全核虚拟化下的跨进程页保护）。

---

## 核心架构

```
                    ┌──────────────────────────────────┐
   Ring 0 (kernel)  │   yuanguard_hv.sys (DriverEntry)  │
                    │   ├─ arch/yghv_hv.cpp  SVM 入口    │
                    │   ├─ arch/npt_core.c   NPT 映射/代际│
                    │   ├─ vmexit/            VMEXIT 分发 │
                    │   ├─ mem/               内存引擎     │
                    │   ├─ features/          功能件       │
                    │   ├─ control/           IOCTL 控制面 │
                    │   └─ protect*.c         保护逻辑     │
                    └──────────────┬───────────────────┘
                                   │ DeviceIoControl (\\.\YuanGuardHV)
                    ┌──────────────▼───────────────────┐
   User mode        │  yghv_ctl.ps1  /  YghvCtl (Java)  │
                    └──────────────────────────────────┘
```

- **SVM 虚拟化**：`VMRUN`/`VMLOAD`/`VMSAVE`/`CLGI`，VMCB 字段对照 AMD APM 实现。
- **206 主线（OS-as-guest）**：`yghv_hv.cpp`（vendored 上游 SimpleSvm 逐字进场，仅 4 处缝合）承载全核虚拟化；NPF/CR3/CR4/#DB 在 VMEXIT 内由**岛内裸判**处理（GIF=0、无锁、禁一切 NT API），页写保护裁决与遥测环全部岛内完成。
- **NPT 代际回收（ARCH-01a/b/c）**：reserve 池是带代际标记的无锁空闲栈；PT 槽退休后进入 RETIRING，仅当所有活跃 reader epoch 都更新后由 PASSIVE 的 `npt_retire_reclaim` 回收。
- **多通道共享服务（ARCH-04 M5）**：ETW/HIDE/APC 三族业务各一份 `*_svc_exec`，IOCTL 与 registry 两条通道都调它。

### guest 是什么：桩模式 vs 真 guest

| | 桩模式（stub） | **真 guest（默认）** |
|---|---|---|
| guest 是什么 | 合成 resident guest（驱动内） | 真实 Windows 以 guest 态运行 |
| 用途 | 验证链、应急回退 | 正式运行 |
| 切换 | 注册表 `RealGuestMode=1`（**禁用**真 guest） | 默认 |

---

## 性能（实测）

基准：`tools/bench_core.cs` —— 固定工作量（12 线程 × 3 亿次 xorshift）、编译后执行、**带正确性门**（12 条 lane 必须返回互不相同且非零的 sum）。只报时间的基准分不清「快」和「错」。

| 配置 | 耗时 (ms) | 相对基线 |
|---|---|---|
| 基线（驱动 STOPPED） | 794 / 801 / 804 | **1.00×** |
| 桩模式 6 核（9.527–9.576 的旧默认） | 904 / 1070 | 1.13–1.34× |
| 桩模式 12 核 | 3211 / 3505 | 4.0–4.4× |
| 真 guest 6 核 | 815 / 825 / 875 | 1.03–1.09× |
| **真 guest 12 核（默认）** | **799 / 812 / 823 / 815 / 838** | **1.01–1.08×** |

**handler 单次成本 0.4 µs**（1,394 ticks），全核总 CPU 时间 0.012 s。成本不在 hypervisor 里 —— 9.521 早就量过 handler 只占 0.7%，本轮数据与它一致。

CPU 占用：自旋版 100% → **阻塞版 21–29%**（tick 循环用 `KeDelayExecutionThread` 让出处理器）。

---

## 目录结构

```
YuanGuardHV/
├── build.bat                 构建（源级检查 → clang-cl → link → 签名）
├── hv/                       内核源码（9 个文件）
│   ├── arch/                 虚拟化主线（5：yghv_hv.cpp + .hpp + _x64.asm + yghv_core.c + npt_core.c）
│   ├── vmexit/               VMEXIT 处理（2：vmexit.c + vmmcall.c）
│   ├── mem/                  内存引擎（17：read/write/pte/bp/cache/frame/watch/...）
│   ├── features/             功能件（41：guard/sentry/pt/inject/proc/etw/hide/apc/... + 7 个 *_adapter.c + 3 个 *_service.c）
│   ├── control/              IOCTL 控制面（3：control_device.c + control_protect.c + control_mem.c）
│   ├── loader/               加载期反检测（1：loader_stealth.c）
│   ├── common/               头文件（63）
│   ├── protect*.c            页写保护（protect.c + protect_hook.c + protect_diag.c + protect_config.c）
│   └── main.c / selftest.c / multi_core.c / yghv_*.S
├── tests/  检查器（58 个脚本 + 2 个运行器）
├── tools/
│   ├── yghv_ctl.ps1          PowerShell 客户端（86 条命令）
│   ├── yghv_client_consts.ps1 生成的客户端常量（117 常量）
│   ├── yghv_client/          Java 客户端（18 条命令）+ YghvClientConsts.java
│   └── Yghv.CScan.psm1 / Yghv.ProbeCommon.psm1  共享 PowerShell 模块
└── （docs/、plans/ 的部分内容与 .zcode/ 是本地工作区，不入仓库）
tools/                        独立工具
├── bench_core.cs             CPU 基准（固定工作量 + 正确性门）
└── bench_load.ps1            早期 PowerShell 版（慢 400 倍，留作对照）
```

---

## 功能与能力面

### 工程里程碑

| 阶段 | 内容 | 状态 |
|---|---|---|
| Phase 1 | 骨架 + 核心头文件（VMCB/SVM/NPT/控制面）| ✅ |
| Phase 2a–2d | SVM init + VMRUN 单核 → 多核 DPC → 裸机回归 | ✅ |
| Phase 3 v1 | 内存写保护 / 终止保护 / 句柄保护 / 常驻（v27–v31）| ✅ |
| 真实目标 | Java/JNI 客户端、真实进程接入（`protect/unprotect/scan`）| ✅ |
| **206-A/B** | vendored 上游 SimpleSvm 进场 + coexist 全核虚拟化 + 512GB identity NPT + 在线卸载 | ✅ |
| **206-C1–C5** | IOCTL 控制面 → 页写保护端到端 → 控制面加固 → 跨进程保护 → 实进程试点 | ✅ |
| **C 线（周期同步守卫）** | 不翻转 NPT 权限，轮询快照比对 + 漂移回滚；延迟 92s → **2.3s** | ✅ |
| **★ 全核真 guest（9.573–9.577）** | 停止问题解决并成为默认；**1.05× 吞吐**、G25 **17/17**、`invmrun=0x0` | ✅ |
| **能力面扩张（9.588–9.696）** | 进程/线程控制、注入六条、页表分析、窗口、无痕通信、回调隐藏、令牌提权 | ✅ |
| **结构整理（9.697–9.723）** | 历史 squash 为 5 个版本、`docs/` 离开发布树、armed 页死锁修复 | ✅ |
| **同期能力面（9.724–9.773）** | ETW 落地、`pt split`/`merge`、原始 PTE、物理页反查 | ✅ |
| **全树审查（9.783–9.783j）** | 只读审查 117 个源文件 → 按严重度修约 53 条 | ✅ |
| **架构加固（M6 / U-01..U-04）** | 行为不变拆分、构建主线唯一化、NPT 代际回收、能力注册表、VMEXIT 元数据表 | ✅ |
| 旧 B 路线 | 整机进 guest 的 APIC 虚拟化实验 | ⛔ 已由 206 通路取代 |

### 当前能力面（11 个家族，89 个 op define）

总数取自构建门禁 `op_table_check` 的实测输出；明细按宏所在头文件归类。

| 家族 | 形态 | 数 | 能做什么 |
|---|---|---|---|
| `PROC` | op | 18 | 快照 / 查询 / 保护级别 / 暂停恢复 / 终止 / 偏移诊断 / 特征码 / 线程 / 令牌 / 隐藏 / 句柄降权 / 降权统计 / 伪装 / 提权 / 线程隐藏 / 进程事件 / 令牌字段 |
| `PT` | op | 14 | CR3 解码 / 树 / 映射 / 页列表 / 统计 / **反查** / **原始 PTE** / 自映射 / TLB 冲刷 / 影子差异 / **split** / **canmerge** / **merge** / **页面评级** |
| `INTEG` | act | 12 | 内核完整性：IDT / MajorFunction / 自身 .text / ntoskrnl 可执行段 / LSTAR / int 2E 门 / CSTAR-STAR-SFMASK / 派发表指针 / notify 回调存根等 |
| `INJECT` | op | 9 | 分配 / 写 / 释放 / 建线程 / APC / 统计 / **接管三条**（ctx / hijack / early）|
| `CH` | op | 9 | CPUID 门铃通道：握手 / 取命令 / 回结果 / 状态等 |
| `VPROBE` | act | 8 | NPT 视图探针：setup / status / source / teardown / obs-on / obs-off / force / abtest |
| `MAP` | op | 6 | 注入深度六条：section / manual / reloc / import / tls / entry |
| `WIN` | op | 4 | 窗口防截图：SET / GET / STATS / POST |
| `ETW` | op | 4 | QUERY / CLEAR / RESTORE / STATS |
| `HIDE` | op | 4 | 安装 / 恢复 / 统计 / 计数 |
| `APC` | op | 2 | RUN / STATS |

### 能力注册表（U-03）

`YGHV_RC_PING`（registry 通道 op 0）返回：`out[0]=1`（协议版本）、`out[1]=6`（ops 数）—— 这两槽是 v1 契约，**逐字不变**；v1.1 追加 `out[2]` op 位图（bit N = op N 受支持）、`out[3]` 能力位图（ETW/HIDE/APC/GNPT/READER_EPOCH/TYPED_SVC）、`out[4]`/`out[5]` 位宽（64）。实机读数：`out=[0x1,0x6,0x3F,0x3F,0x40,0x40]`。能力位由编译期宏推导，客户端可据此判断某个功能是否编进本镜像。

---

## 已验证平台

**只有下面这一台是真机验证过的。** 列出它是为了让读者能判断「我的机器像不像」，而不是暗示广泛兼容。

| 项 | 值 | 验证内容 |
|---|---|---|
| CPU | AMD Ryzen 5 5500（Zen3 Cezanne，Family 19h Model 50h，6 物理核 / 12 逻辑核） | 全核虚拟化、NPT、SVM、`INVLPGB` 缺失 |
| OS | Windows 10 Pro for Workstations 22H2（10.0.19045，x64） | 加载/卸载/功能全链 |
| 加载条件 | `testsigning=Yes` + `nointegritychecks=Yes` | 自签名驱动可加载 |
| 内存 | 16 GB | 512GB identity NPT 可用 |

**未验证**：Zen1/Zen2/Zen4、Intel（AMD SVM 专用，不支持 VT-x）、Windows 11、Server 版本、嵌套虚拟化环境。

---

## 环境要求

构建机需要：

| 工具 | 路径（本机示例） |
|---|---|
| clang-cl（LLVM） | `C:\Program Files\LLVM\bin\clang-cl.exe` |
| MSVC link.exe | Visual Studio 2022 BuildTools `…\MSVC\14.44.35207\bin\Hostx64\x64\link.exe` |
| Windows SDK / WDK | `C:\Program Files (x86)\Windows Kits\10`（Include 10.0.19041.0，signtool 10.0.26100） |
| signtool | WDK `…\bin\10.0.26100.0\x64\signtool.exe` |

运行（加载驱动）需要：管理员权限；内核开启测试签名（`bcdedit /set testsigning on`）；测试证书 `yuanguard_test.cer`。

---

## 构建

```bat
cd YuanGuardHV
build.bat
```

> **U-01 起无需设置任何环境变量**：三个变量为空时 `build.bat` 自动补齐 `YGHV_BAREMETAL_STEP=206` / `YGHV_206B_COEXIST=1` / `YGHV_206B_GNPT=1`。显式 env 仍然优先（日志 `config:` 行会标 `[env]` 或 `[default]`）。
> **非 206 目标在编译前 fail-closed**：设了别的 step 会被 preflight 直接拒绝（exit 1，提示 `YGHV_LEGACY_OPT_IN=1`）。旧路径是显式 legacy 实验目标，其测试结果不能当主线证据。

流程（`build.bat`）：

1. 先运行 `tests\run_source_checks.ps1`（**56 个脚本 / 309 条 PASS**，含 225 条自检；两个 docs 检查器只判门、不计入条数），失败即中止；
2. clang-cl 编译 `hv\*.c` / `hv\*.cpp` + `yghv_trampoline.S`（obj 增量由 `tools/obj_freshness.ps1` 预扫）；
3. MSVC link 链接为 `bin\yuanguard_hv.sys`，**同时产出 `bin\yuanguard_hv.map`**；
4. 运行 `tests\run_map_checks.ps1`（页布局检查，必须链接后跑）；
5. signtool 用 `yuanguard_test.cer` 签名；
6. 打印 SHA256 哈希。

### 运行时开关（注册表，`HKLM\SYSTEM\CurrentControlSet\Services\yghvpa\Parameters`）

**两个键都不存在 = 默认配置（真 guest + 全核）。**

| 值 | 类型 | 默认（不存在时） | 作用 |
|---|---|---|---|
| `RealGuestMode` | REG_DWORD | **开** | **非零 = 关闭真 guest，退回桩模式**（语义是「禁用」，9.577 起反转） |
| `CoreCount` | REG_DWORD | **全部处理器** | 限制虚拟化的核数；`0` 或不存在 = 全核 |

> ⚠️ **`RealGuestMode` 的语义在 9.577 反转了**：以前 `=1` 是打开，现在 `=1` 是关闭。

### 编译期门控（`set YGHV_XXX=1` 后构建）

| 变量 | 作用 |
|---|---|
| `YGHV_BAREMETAL_STEP` | 裸机 step 选择（`206` = OS-as-guest 主线，默认） |
| `YGHV_206B_COEXIST` / `YGHV_206B_GNPT` | 206 路线：coexist 全核虚拟化 + 512GB identity NPT（默认 1） |
| `YGHV_LEGACY_OPT_IN` | 显式 opt-in 到 legacy 实验目标（默认不设） |
| `YGHV_LOADER_STEALTH` | 启用加载隐藏（模块摘链，**默认不做**） |
| `YGHV_UNLOAD_GUARD` | 反卸载守卫 |
| `YGHV_SINGLECORE` | 单核 guest |
| `YGHV_CATCHALL` | 拦截 guest 全异常 + HLT（诊断） |
| `YGHV_R1_EXCLUDE_PRIVATE` / `YGHV_REAL_HOOK_TEST` | R1/真实 hook 实验 |

输出：`YuanGuardHV\bin\yuanguard_hv.sys`

---

## 加载与运行

以管理员身份运行（测试签名已开启）：

```powershell
# ① 构建
cd YuanGuardHV; cmd /c build.bat
#   看这三行：ALL SOURCE CHECKS PASS / ALL MAP CHECKS PASS / Build SUCCESS

# ② 部署（必须先看哈希，再 start）
Copy-Item .\bin\yuanguard_hv.sys C:\yghv_pa.sys -Force
(Get-FileHash C:\yghv_pa.sys -Algorithm SHA256).Hash.Substring(0,16)

# ③ 加载 + 冒烟
sc.exe start yghvpa
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\yghv_ctl.ps1 sys-health
powershell -NoProfile -ExecutionPolicy Bypass -File .\tools\yghv_ctl.ps1 virt-counts
#   默认配置应看到：entries=12  early-returns=12  cores-marked=12

# ④ 卸载（这是最重要的验收）
sc.exe stop yghvpa
Get-Content C:\Windows\yghv_progress.log | Select-String "invmrun at unload"
#   必须看到：s206 invmrun at unload = 0x0000000000000000
```

- 服务名：**`yghvpa`**（不是 `yuanguard`）；控制设备：`\\.\YuanGuardHV`。
- **卸载判据 `invmrun=0x0` 是唯一可信的「没坏」证据**。卸载耗时约 0.07 秒。
- 设备名可动态发现：驱动把可见名发布在 `HKLM\SYSTEM\CurrentControlSet\Services\YghvDevice\DeviceName`。

---

## 客户端用法

### PowerShell 客户端

`tools\yghv_ctl.ps1` —— **86 条命令**，覆盖控制面、内存引擎、保护、隐藏、进程控制、注入、页表分析、诊断。

```powershell
$ctl = 'D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1'
powershell -NoProfile -ExecutionPolicy Bypass -File $ctl sys-health
powershell -NoProfile -ExecutionPolicy Bypass -File $ctl mem-read <pid> <hex_va> u64
```

常用命令分组：

| 组 | 命令 |
|---|---|
| 诊断 | `sys-health` `virt-counts` `exit-codes` `handler-cost` `guest-start` `service-name` |
| 内存 | `mem-read` `mem-write` `mem-pte` `mem-bench` `mem-cache` `mem-frame` `mem-watch` |
| 保护 | `protect-page` `unprotect-page` `config-sync` `mem-bp` |
| 隐藏 | `sys-guard`（arm/verify/hidecore/list/uncovered）`npt-view` `npt-raw` `sections` `pa-section` `link-hide` `byovd-scan` |
| 观察 | `sys-sentry` `exit-mask` `cpuid-view` `mem-time` |
| 认证 | `sys-auth` `sys-crypto` |

### Java 客户端

`tools\yghv_client\`（18 条命令），用法见该目录 `README.md`。

### 客户端常量（U-03）

`tools\yghv_client_consts.ps1` 与 `tools\yghv_client\YghvClientConsts.java`（各 117 个常量）**由 `plans/architecture-improvement/m5/gen_client_consts.py` 生成**，不要手改。生成器从 `command_metadata.json` + 头文件布局 + 适配器回复投影三层交叉校验；`--check` 检测漂移、`--verify-clients` 比对现网客户端（19/19 组一致）。

---

## 测试

### 构建期检查器（`tests\`，58 个脚本 + 2 个运行器）

| 脚本 | 检查什么 |
|---|---|
| `ioctl_parity.ps1` | C ↔ PowerShell ↔ Java ↔ JNI 的 IOCTL 编号一致 |
| `command_parity.ps1` | README ↔ 两个客户端的命令一致 |
| `safety_checks.ps1` | 安全红线（pause-under-lock 作用域、`STATUS_DEVICE_BUSY`、`0x5AA` 命名）|
| `irql_contract_check.ps1` | IRQL 可达性、岛内读区域、不许有「说谎的 `*_bare`」；间接调用违规必须 **throw**（v0.5.1 修）|
| `exit_rip_contract.ps1` | 38 个 `#VMEXIT` case 的 RIP 契约（ADVANCE / INJECT / HOLD 三类断言）|
| `vmexit_route_meta_check.ps1` | U-04 VMEXIT 元数据表 ⇄ `SvHandleVmExit` switch 双向 38/38、`exit_value` 对齐 `#define` 宏值、`rip_class` 对齐 exit_rip_contract 三张清单 |
| `build_default_check.ps1` | U-01 默认 206+B+GNPT、legacy fail-closed、审计表覆盖条件点 |
| `npt_gen_reclaim_check.ps1` | U-02 代际回收契约：采样→复检→回滚，释放不早于判据；台账两行 |
| `capability_registry_check.ps1` | U-03 PING v1 契约、`out[2..5]` 只来自 `YGHV_CAPABILITY_*` 宏、能力位来源宏真实存在、`gen_client_consts --check` |
| `resource_ledger_check.ps1` | ARCH-03 owner/phase 台账：15 行 = 13 回滚步骤 + 2 个 NPT 子资源 |
| `arch04_metadata_check.ps1` | ARCH-04 M5 命令元数据单一来源（handler 行号、op 值）|
| `etw/hide/apc_service_source_check.ps1` | 三个 typed service 的源码级模型门禁 |
| `ioctl_buffer_size.ps1` · `ioctl_output_bounds.ps1` | 客户端缓冲覆盖它读的每个偏移；handler 先测 `out_len` |
| `count_as_extent.ps1` | 未压缩的表不许用「活计数」当扫描上界 |
| `intercept_clear_check.ps1` | 拦截位不许把机制位当性能位清掉 |
| `passive_api_check.ps1` | PASSIVE-only API 不许出现在 VMEXIT 可达集里 |
| `island_alloc_check.ps1` · `island_write_check.ps1` · `island_entry_check.ps1` | 岛内不分配、不写、入口清单 |
| `service_name_check.ps1` · `client_undefined_vars.ps1` | 服务名变量化；客户端变量先赋值 |
| `stub_stack_contract.ps1` | `Sv206GuestStub` 体内禁 push/pop/call/ret/lea rsp/[rsp] |
| `docs_check.ps1` | 文档门：链接、索引行数、空记录、最新编号、归档份数、镜像哈希、检查器数量、目录树份数 |
| `win32_error_names.ps1` | 错误码名门：文档里「数字 + `ERROR_*`」与 OS 表一致 |
| `eol_check.ps1` | 行尾门：同一文件不许混用 CRLF 与裸 LF |
| `source_citation_check.ps1` | 引用门：`文件.c:123` 必须指向真实存在的非空行 |
| `page_layout_check.ps1` · `string_encryption_check.ps1` | 页布局、字符串表逐字节一致（链接后跑）|

> **每个检查器都必须能失败**：每个门禁都带植入缺陷自测（各由自己的规则抓到），`-SelfTest` 可单独跑。
> **文档里的数字不靠人抄**：`run_source_checks.ps1` 把实测的 `scripts= / passes= / selftests=` 写进 `check_stats.txt`，`docs_check` 拿它比对 README / QUICKSTART 里的「N 脚本 / M PASS」。
> **计数口径**：带缓存的检查器复放其 `[CANONCOUNT]` 规范计数行，所以两代 `check stats` 都是 **56/309/225**；每行带 `[cached:miss|hit]` 标签。

### G25 功能验证（17 项，实机）

**当前默认配置：17/17 ALL PASS。** 另：v0.5.1 前在镜像 `316095C3…` 上做过完整实机回归 —— load 3/3、ioctl_channels 18/18、registry_channels 10/10、pt 10/10、apc 10/10、inject 16/18（2 项为已知 early op14 未采到）、unload 4/4、final 7/7；**hide 为偶发 flaky（两次分别在不同路径），已记录待跟踪**。

### 性能基准

```powershell
csc /nologo /optimize+ /out:tools\bench_core.exe tools\bench_core.cs
.\tools\bench_core.exe -threads 12 -iters 300000000
```

输出 `elapsed_ms` + `CHECK OK`。**只报时间的基准分不清「快」和「错」** —— 正确性门要求 12 条 lane 返回互不相同且非零的 sum。

---

## 文档索引

**发布树里只有三份文档**：本文件、`CHANGELOG.md`、以及 `tests/README.md`。

| 文档 | 内容 |
|---|---|
| **[`CHANGELOG.md`](CHANGELOG.md)** | 版本级变更摘要：两个版本之间发生了什么，含 Breaking 标注 |
| **[`YuanGuardHV/tests/README.md`](YuanGuardHV/tests/README.md)** | 58 个静态检查器各自判什么、怎么给自己做变体验证（其中 56 个计入 PASS 条数，2 个 docs 检查器只判门）|
| `README.md`（本文件） | 它是什么、怎么构建、怎么加载、怎么验证、边界在哪 |

> **作者本地的 `docs/` 不在本仓库**（`.gitignore` 排除）：那是工作笔记。需要版本级信息看 `CHANGELOG.md`；需要「为什么这么设计」看提交信息。
> `plans/architecture-improvement/` **在仓库里**：门禁（`tests/`）读取其中的离线模型、命令元数据与审计表。

---

## 已知限制与路线图

1. **OS-as-guest 已打通，且现在是默认**：vendored 上游 SimpleSvm 逐字进场 + coexist 全核虚拟化，真实 Windows 以 guest 态运行。
2. **Zen3 NPT TLB 限制（硬件事实，已绕开）**：NPT 翻译不响应任何已探索的软件冲刷机制；处置是换设计 —— 周期同步守卫**根本不翻转 NPT 权限**。
3. **同步守卫无法区分写入来源**：目标进程自己的合法写入同样被回滚（不依赖 TLB 的代价）。
4. **轮询间隔下限约 16ms**（系统定时器粒度）。
5. **WPM 内核中介写旁路**：`WriteProcessMemory` 类内核 API 以「目标 CR3 + cpl=0」完成写，现行裁决无法区分它与内核合法写（不再是主线阻塞）。
6. **DENY 的 AV 报告地址为 VA 0**（精确 GVA 重建在实测平台不可实现）；DENY 语义本身无损。
7. **隐形是尽力而为**：`loader_stealth` 默认不做；不承诺绕过任何具体反作弊产品。`.text`/`.rdata` 不可藏，`.pdata` 可藏。
8. **CPU 开销**：真 guest（默认）CPU **21–29%**，12 线程吞吐 **1.05×**。
9. **单机交互式内核调试不可行**（唯一路径 = 第二台物理机）。
10. **`RealGuestMode` 语义已反转**：现在是「禁用开关」。见[构建](#构建)。
11. **U-04 结论**：VMEXIT 热路径**仍是显式 switch**，不做函数指针插件化；元数据表只用于测试/文档。
12. **路线图**：真实产品目标（Minecraft/Forge）目标选择/页选取流程化 → R1 私有内存剔除 → MSR/IO/处理器层隐藏（需裸机/KVM）→ 产品化整合。

---

## 版本与变更记录

标签只打在确有形态变化的节点上：`v0.1.0` / `v0.2.0` / `v0.3.0` / `v0.4.0` / `v0.4.17` / `v0.5.0` / `v0.5.1`。每次发布的变更看 [`CHANGELOG.md`](CHANGELOG.md)。

| 版本 | 主题 | 关键数据 |
|---|---|---|
| **v0.5.1** | 能力注册表 + 构建主线唯一化 + NPT 代际回收加固 + VMEXIT 元数据表 + M6 拆分 | 镜像 `316095C3…`/340,352；56 脚本 / 309 PASS / 225 自检 |
| **v0.5.0** | ETW 落地 + 页表双向拆分/合并 + 全树审查（9.724–9.783j） | 镜像 `9296DB9D…`/314,752 |
| **v0.4.17** | 结构整理 + 全功能实机验证 + armed 页死锁修复（9.605–9.696） | 镜像 `e6091420`；42 道门禁 |
| v0.4.0 | 全核真 guest 成为默认 | 12 线程 **1.05×**、G25 **17/17**、卸载 0.07 s |
| v0.3.0 | 周期同步守卫（绕开 Zen3 NPT TLB 限制）| 延迟 92 s → **2.3 s** |
| v0.2.0 | OS-as-guest 206 里程碑 | 页写保护全链 PASS |
| v0.1.0 | 首个可用版本 | SVM + 多核 + 三种保护 |

> ⚠️ **v0.4.0 含破坏性变更**：`RealGuestMode` 的语义从「启用」反转为「禁用」。详见[构建](#构建)。
> v0.4.1–v0.4.16 不单独发版（其技术内容保留在 CHANGELOG 的历史分节里）；**v0.4.1/0.4.2/0.4.3 三个曾指向备份分支的孤儿标签已删除**，不再出现在发布历史中。

---

## 合规与法律声明

- 本项目为安全研究与学习用途，仅限在**你拥有或获授权**的机器上使用。
- 驱动加载需管理员权限与测试签名；内核级虚拟化若配置不当可能导致系统崩溃或数据丢失，风险自负。
- 与反作弊系统对抗可能违反游戏/平台服务条款。使用者须自行确认用途合规，作者不对滥用造成的封号、法律后果等负责。
- 本仓库采用 **MIT License**（见根目录 `LICENSE`）。

---

## 贡献

这个项目按「一次改动一件事」推进，提交信息写**为什么**而不只是**做了什么**。改动前先读一遍 `tests\` 里的门禁 —— 它们不是形式，每一条都对应一次真实事故：

```powershell
cd YuanGuardHV\tests
.\run_source_checks.ps1      # 56 个脚本 / 309 条 PASS / 225 条自检
```

任何改动都要过完整构建（`build.bat`），它会签镜像、跑全部门禁、再核对一遍文档与产物是否相符。**镜像哈希不是验收标准；但纯搬运的改动如果能做到逐字节相同，那是最强的证据。**

## 安全

这是个内核级虚拟化项目，缺陷的影响面比用户态程序大。**请不要开公开 issue 描述可导致蓝屏或内存破坏的具体路径** —— 先发给仓库维护者，等修复发布后再公开讨论。

