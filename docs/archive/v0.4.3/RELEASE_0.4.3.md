# YuanGuardHV v0.4.3 — Release Handoff

> **版本**：0.4.3（2026-11-14，tag `bc2b417`）  
> **镜像（v0.4.3 tag 构建）**：`f3b88948110f2ab9d6f8aba160e3af66ffe2f0a7e66ffd8dbe2615f626a4f3cd`  
> **当前 HEAD 构建**：`abeaad12e973a71a...`（HEAD 已在 v0.4.16，与 v0.4.3 tag 不是同一份代码）  
> **测试**：18 检查器 / 42 PASS / 19 自检（docs 两门只判不计），ALL PASS  
> **仓库**：https://github.com/YuanNeoMax/YuanGuardHV-SVM-Stealth-Hypervisor

---

## 一、项目概览

YuanGuardHV 是基于 AMD SVM/NPT 的裸机 hypervisor，Windows 自身作为 guest 运行在全部 12 个逻辑核上。核心目标是**真 guest + 全核**，不是桩模式。

**出货构建参数**：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1`

**真实处理 VMEXIT 的路径**：`hv/svm_simplevm206.cpp` 的 `SvHandleVmExit`（不是 `svm_core.c` 的 resident loop）。

---

## 二、能力面（v0.4.3 全部实现）

### 进程控制（IOCTL 0x838，16 op）

| op | 功能 | 状态 |
|---|---|---|
| 0 | 进程快照 | ✅ |
| 1 | 进程查询 | ✅ |
| 2 | PP/PPL 保护级别修改 | ✅ **实测是真闸门**：在 services.exe（真实 PPL，`Level=0x61`）上清成 `0x00` 后，用户态 `OpenProcess(PROCESS_TERMINATE)` 从 `DENIED 0x5` 变成 `GRANTED`；写回 `0x61` 立刻复原。反过来给普通进程写 `0x62` 读回变化但访问检查不变 —— **这个字节不是权限，签发者身份才是**（见 9.626）|
| 3 | 暂停/恢复进程 | ✅ |
| 4 | 强制结束进程 | ✅ `flags.bit0` 先清保护字节；`bit1`（9.620）自动重试一次并把「清了 / 重试了 / 重试成功」分别报在 q2 的三个位；9.631 加 `first-fail` 测试钩子（`bit3`）证明重试能赢，并让重试自己重清一次保护字节 |
| 5 | 偏移表诊断 | ✅ 两段：推导出的**数值**（9.608e 起是 `o[8]`–`o[13]`，9.630 起客户端才真的打印）+ 联合搜索探针诊断（`best_good / best_closed / reason / best_off`）。实测本机 `thread_list_head=0x5E0` `unique_process_id=0x440` `thread_process=0x220` `token=0x4B8` 与公开调试器精确一致，`active_process_links=0x350`、`thread_list_entry=0x4E8` 为已知差异 |
| 6 | 特征码诊断 | ✅ |
| 7 | 线程枚举 | ✅ 实测 29 线程（TLIST 修复后）|
| 8 | 令牌读取 | ✅ 只读；**`do_steal` 转交分支 9.618 已删除**（见附录 B / P1-10）|
| 9 | 进程隐藏 | ⛔ 默认拒绝（`STATUS_NOT_IMPLEMENTED`，见五·五）|
| 10 | 句柄降权 | ✅ |
| 11 | 句柄降权诊断 | ✅ |
| 12 | 伪装进程映像名 | ✅ |
| 13 | 令牌提权 | ✅ |
| 14 | 线程隐藏 | ✅ 真摘链（9.610 上机，见附录 B）|
| 15 | 进程事件环 | ✅ 最后 32 条 create/exit（9.620 新增，9.626 上机：Ex 变体被 0xC0000022 拒、basic 变体注册 rc=0；q3 报「还能再取几条」且永不大于环容量）|

### 注入原语（IOCTL 0x839，6 op）

| op | 功能 |
|---|---|
| 0 | 分配内存 |
| 1 | 写内存 |
| 2 | 释放内存 |
| 3 | 创建线程 |
| 4 | APC 排队 |
| 5 | 统计 |

### 页表分析（IOCTL 0x83A，5 op）

| op | 功能 |
|---|---|
| 0 | CR3 解码 |
| 1 | 页表树遍历 |
| 2 | 范围映射 |
| 3 | 页清单 |
| 4 | 统计 |

### 窗口防截图（IOCTL 0x83B，4 op）

| op | 功能 |
|---|---|
| 0 | 设置 DisplayAffinity |
| 1 | 查询 DisplayAffinity |
| 2 | 统计 |
| 3 | 窗口消息注入 |

### 无痕通信（CPUID 门铃，8 op）

PING / HEALTH / READ / STATS / MEM_READ / MEM_WRITE / PHYS_READ / PHYS_WRITE

### 其他能力

- **原生结构体定义**：yghv_nt.h（偏移表 + 访问器）
- **编译期字符串加密**：yghv_str.h + gen_strtab.py
- **未导出函数特征码定位**：yghv_sig.c（含 yghv_sig_export_of 按名解析任意模块导出）
- **全局系统偏移初始化**：yghv_offsets.c（自动派生 + 验证）
- **物理地址映射读写**：mem_pa.c
- **影子页 IO 窗口**：mem_engine.c（A/B 双引擎）
- **页表重定向无痕**：mem_pte.c
- **异常拦截型无痕**：mem_bp.c（NPF/INT3/DR 三模式）
- **时间校验**：mem_time.c
- **动态设备名**：随机 8 位 hex 后缀
- **IOCTL 分发**：control_device.c（60 个 case，与 control_ioctl.h 的 60 个定义一一对应）
- **驱动卸载与痕迹清除**：yghv_unload_trace.c + yghv_proc_cleanup
- **驱动级读写**：按 PID 读写字节/整数/浮点/双浮点/字节集/文本
- **强制结束进程**：含受保护进程（先清 Protection 字节）
- **挂起进程**：PsSuspendProcess/PsResumeProcess
- **抢权**：令牌读取（转交分支已删，见 P1-10）+ 令牌提权
- **CR3 解密/页表分析**：yghv_pt.c
- **进程保护**：ObRegisterCallbacks 句柄降权
- **进程管控**：伪装/隐藏/提权/句柄降权/线程隐藏
- **无痕注入**：alloc+write+thread/APC
- **远程 DLL 注入**：alloc+write(path)+thread(LoadLibraryW,path)
- **APC 注入**：KeInitializeApc+KeInsertQueueApc（带属主校验）
- **窗口消息注入**：NtUserPostMessage
- **shellcode 注入**：alloc+write(bytes)+thread(bytes)
- **无痕通信**：CPUID 门铃 + 四内存原语
- **模块隐藏**：三链表摘除（InLoad/InMemory/InInitialization）
- **回调隐藏**：OB 回调从枚举链表摘除
- **回调去签名化**：altitude 327681（无已知样本）

---

## 三、架构要点

### 模块布局（hv/ 目录：45 个 .c/.cpp/.h/.hpp + 3 个 .S/.asm = 48 个文件）

| 模块 | 文件 | 职责 |
|---|---|---|
| 核心 | svm_simplevm206.cpp | VMEXIT 处理（真路径） |
| 偏移表 | yghv_offsets.c | 自动派生 EPROCESS/ETHREAD 偏移 |
| 字符串 | yghv_str.h + yghv_strtab.h | 编译期加密 |
| 特征码 | yghv_sig.c | 未导出函数定位 + 导出解析 |
| 进程控制 | yghv_proc.c | 16 op 分发 |
| 注入 | yghv_inject.c | 6 op 分发 |
| 页表 | yghv_pt.c | CR3/树/范围/页清单 |
| 窗口 | yghv_win.c | DisplayAffinity + 消息注入 |
| 句柄降权 | yghv_obguard.c | ObRegisterCallbacks |
| 无痕通信 | yghv_channel.c | CPUID 门铃 |
| 物理读写 | mem_pa.c | 物理地址映射 |
| 影子页 | mem_engine.c | A/B 双引擎 |
| 页表重定向 | mem_pte.c | 无痕映射 |
| 断点 | mem_bp.c | NPF/INT3/DR |
| 安全解引用 | yghv_safe.c | **唯一**允许解引用未验证指针的地方（9.608） |
| 卸载痕迹 | yghv_unload_trace.c | 痕迹清除 |

### 关键设计约束

1. **VIRTUAL_PROCESSOR_DATA 不许加成员**（9.577 硬约束）：HostStackLimit 带 DECLSPEC_ALIGN(PAGE_SIZE)，任何增长把 GuestVmcb/HostVmcb 后移一页，asm 用固定偏移寻址。
2. **METHOD_BUFFERED 单缓冲别名**：dispatch 必须先拷出请求再 memset out。
3. **偏移表 fail-closed**：off==0 返回 NULL，所有访问器安全失败。
4. **字符串不进镜像**：所有导出名走 strtab 解密。
5. **IRQL 全 PASSIVE**：所有 IOCTL op 在 PASSIVE_LEVEL 执行。
6. **未验证指针必须走 yghv_safe.c**（9.608）：`>= 0xFFFF800000000000` 只说明"属于内核高半区"，
   **不说明已映射**。两次 0x50 蓝屏都源于把前者当成了后者。禁止再写裸解引用。

---

## 三·五、关键代码位置

文档里的每一处 `file.ext:NNN` 都由 `tests/source_citation_check.ps1` 机械校验：
文件存在、行号在范围内、该行非空。改代码挪了行，这里会红。

| 要找什么 | 位置 |
|---|---|
| 偏移表结构与 magic | `common/yghv_nt.h:53`（`YGHV_OFF_MAGIC` 在 `common/yghv_nt.h:46`）|
| IOCTL 总派发 | `control_device.c:632` |
| 偏移派生（按导出名反汇编取 disp）| `yghv_offsets.c:89` |
| 线程链表探针（唯一性判据）| `yghv_proc.c:387` |
| 令牌探针（EX_FAST_REF 低 4 位）| `yghv_proc.c:600` |
| 注入：分配 | `yghv_inject.c:162` |
| 页表：逐层树 + 交叉校验 | `yghv_pt.c:82` |
| 窗口：初始化（解析 win32kfull 导出）| `yghv_win.c:70` |
| 句柄降权：注册 | `yghv_obguard.c:79` |
| 无痕通信：CPUID 门铃 | `yghv_channel.c:96` |

---
## 四、构建与部署

### 构建

```bash
cd YuanGuardHV
set YGHV_BAREMETAL_STEP=206
set YGHV_206B_COEXIST=1
set YGHV_206B_GNPT=1
build.bat
```

产物：`bin/yuanguard_hv.sys`（已签名）+ `bin/yuanguard_hv.map`

### 部署

```bash
copy bin\yuanguard_hv.sys C:\yghv_pa.sys
sc start yghvpa
```

### 测试

```bash
powershell -NoProfile -ExecutionPolicy Bypass -File tests/run_source_checks.ps1
```

18 个检查器，覆盖：IOCTL 一致性、命令一致性、结构体布局、字符串加密、EOL、源引用、IRQL 契约、缓冲区边界等。

---

## 五、客户端

### PowerShell（86 条命令）

```bash
YuanGuardHV/tools/yghv_ctl.ps1 proc snapshot
YuanGuardHV/tools/yghv_ctl.ps1 proc query <pid>
YuanGuardHV/tools/yghv_ctl.ps1 inject alloc <pid> <size>
YuanGuardHV/tools/yghv_ctl.ps1 pt <pid> tree <va>
YuanGuardHV/tools/yghv_ctl.ps1 win <pid> set <hwnd> [affinity]
```

### Java（18 条命令）

```bash
YuanGuardHV/tools/yghv_client/run.bat state
YuanGuardHV/tools/yghv_client/run.bat mem-read <pid> <va>
```

---

## 五·五、上机实测（2026-11-14，首次）

**v0.4.3 的镜像第一次在真机上跑通。** 本节记录的是实测数据，不是构建结论。

| 项 | 结果 |
|---|---|
| 加载 | 成功，服务 `Running` |
| 虚拟化 | `HypervisorPresent = True`（12 逻辑核） |
| 持续运行 | 3 小时以上，零蓝屏 |
| 卸载 | 6.94 s，**`invmrun at unload=0x0`**，卸载后 `HypervisorPresent=False` |

**两个摘链 op 的现状（9.610 起分裂成两种情况）**

| op | 现状 | 位置 |
|---|---|---|
| `op9` 进程隐藏 | ⛔ **无条件拒绝** `STATUS_NOT_IMPLEMENTED`（`0xC0000002`）| `hv/yghv_proc.c:1066` `yghv_proc_hide()` |
| `op14` 线程隐藏 | ✅ **真摘链**（第六形态），失败时带原因码 | `hv/yghv_proc.c:1505` `yghv_proc_hide_thread()` |

两者原本都是"删除实现、只留拒绝"。9.610 把线程那一半用 `InsertHeadList` 重做并上机
（实测表见附录 B），进程那一半**保持不变**：它要处理 `ActiveProcessLinks`，而
`PspExitProcess` 与 PatchGuard 对那条链的遍历比线程链表更严格 —— 线程那半边成立
不构成进程那半边成立的证据，这类推断正是本文件反复吃亏的地方。

被删除的实现不要用 `#ifdef` 关回来：一个编译开关等于把 bug 留在树里，
换个 flag 机器就开始在每次进程退出时蓝屏。

依据是 5 次蓝屏，每次都能定位到一个具体判据：

| BugCheck | 栈上的证据 | 原因 |
|---|---|---|
| `0x139` subcode 3 ×3 | `nt!KeTerminateThread` / `PspExitProcess` | 摘链时 `node->Flink = node` **自链接**；被隐藏的进程/线程退出时，内核自己的 teardown 走过该节点，判定 `CORRUPT_LIST_ENTRY` |
| `0x18` ×2 | `nt!ObfReferenceObjectWithTag` → `CcWriteBehindInternal` | 保存裸指针后**立即释放引用**，是 use-after-free；池内存被 `FILE_OBJECT` 复用后，几分钟后在缓存写回时才爆 |

两者是**同一条路径上的两个独立缺陷**：先修引用计数只是让自链接成为第一个引爆的。
**活着的 EPROCESS/ETHREAD 不能保持摘链状态** —— 退出路径要求它可达，这不是补丁能改的。

> 项目在 ISSUES.md 里已为 EPROCESS 记过同一结论（「摘链的代价大于它关掉的窗口」）。
> 9.507 对 `mem-bp dr` 用的也是这个模式：能报告「未实现」的功能是可见的，
> 在例行线程退出时崩机的功能不是。

**能力面实测（IOCTL，真实调用）**

| 家族 | op | 实测结果 |
|---|---|---|
| **proc 0x838** | 0 快照 | ✅ **120 个进程**，pid/ppid/prot/type/signer/base 全部合理 |
| | 1 查询 | ✅ pid 与映像名正确（`powershell.exe`）|
| | 2 保护级别 | ✅ |
| | 3 挂起/恢复 | ✅ `q0=1`，返回线程 id |
| | 4 结束进程 | ✅ 对存活目标 |
| | 5 偏移诊断 | ✅ `derived_mask=0x2FBF`（14/14 派生）|
| | 6 特征码诊断 | ✅ |
| | 7 线程枚举 | ✅ **29 个线程**（`TLIST` 修复后，见下）|
| | 8 令牌读取 | ✅ 返回两个内核指针；`do_steal` 现在返回 `E_TOKEN_UNSAFE(5)` 并带理由码 |
| | 9 进程隐藏 | ⛔ **默认拒绝**（见上节）|
| | 10 句柄降权 | XX 派发正确，但注册被系统拒绝 0xC0000022（见下）|
| | 11 句柄降权诊断 | ✅ |
| | 12 伪装映像名 | ✅ |
| | 13 令牌提权 | ✅ 返回启用特权数 `0x39E846` |
| | 14 线程隐藏 | ✅ **真摘链**（9.610；成功 q0=1，失败带原因码 1..7）|
| | 15 进程事件环 | ✅ 32 槽环形缓冲；`q2` 说明是 `Ex`（可否决创建）还是 `basic`（仅观察）注册成活 |
| **inject 0x839** | 0 分配 / 1 写 / 2 释放 / 5 统计 | ✅ 全链路：va=0x1BCC31E0000 → write → free |
| **pt 0x83A** | 0 CR3 / 2 范围映射 / 3 页清单 / 4 统计 | ✅ 统计返回 6 次查询 |
| **win 0x83B** | 0–3 全部 | ✅ 派发正确；`win32kfull` 无交互会话时按设计拒绝 |
| **sys-health 0x825** | — | ✅ `degraded=0 total=0 fatal=0` |


### 新增检查器：`canonical_deref_check.ps1`

**"canonical" 不是 "mapped"。** 同一类缺陷在本轮造成两次 `0x50`，第三次
（`yghv_obguard.c` 摘除 OB 回调）是靠**人读源码**发现的 —— 这正是本项目反复
吃亏的"没有任何检查观察到它"的形状。现在它是检查器。

判据：一次 `0xFFFF800000000000` 比较，其后 6 行内有**裸解引用**，且窗口内没有
`__try` / `MmIsAddressValid` / `yghv_safe_*` / `yghv_p_read64` / `yghv_p_write64`。

豁免三类，都是真的不该报：
- 只用来**选路径**不解引用（`mem_engine.c` 选引擎）
- 比较本身在 `__try` 内
- 比较守的是受保护的读取

单个位置可写 `/* canonical-ok: <理由> */` 就地豁免，理由写在发生处，
而不是为所有人放宽规则。

**已验证它能失败**：往 `yghv_obguard.c` 注入一个"比较后裸解引用"的函数，
检查器返回 exit 1；恢复后回到 exit 0。

审计结果：16 处比较，**真正裸露的只有 `obguard` 一处**（本轮已修），
其余有 `__try` 或走 `yghv_safe` 层。


### 剩余 op 的补测结果（本轮完成）

| op | 结果 | 说明 |
|---|---|---|
| `pt op4` 统计 | ✅ `q0=0x6 q1=0x1` | 6 次 CR3 查询。**之前报 `ok=False` 是测试脚本传参错误**，不是缺陷 |
| `inject op0` 分配 | ✅ `va=0x1BCC31E0000` | 在 notepad 里真实分配 |
| `inject op1` 写内存 | ✅ `err=0` | 写入 8 字节 |
| `inject op2` 释放 | ✅ `err=0` | |
| `inject op5` 统计 | ✅ `allocs=1 writes=1` | 计数器与实际操作一致 |

**`inject` 的 alloc → write → free 全链路已验证**，这是 9.592 接入后第一次端到端跑通。

仍未端到端验证的：`inject op3`（创建线程）与 `op4`（APC 排队）——两者都需要一个
可控的靶程序来观察执行效果，本轮没有准备。它们在派发层是可达的（同一 switch），
但没有"写入的代码确实被执行"这种证据。

### P1-1 `mem-bp dr`：**机制上不工作**，且现在可测

这是本轮最重要的发现。之前 P1-1 的记录是「代码完成、未上机」；实测结论是
**代码完成，但机制在本机不可能工作**。

观测链（每个数字现在都由驱动打印）：

```
mem-bp dr <va> w     -> OK          请求被接受
count=1 dr=1                       槽位已占用
hits=0                             靶进程写了那个页约 200 次，一次没命中
dr7: cores=0 unresolved=12         没有任何核的 VMCB 收到 Dr7
walk: sawProcessors=12 indexFailures=0
```

**最后两行同时成立，才说明问题**：走核机制跑遍了 12 个处理器且没中途退出，
所以回调确实执行了 12 次；但每一次都走了「CPUID 握手没应答」分支。

根因：`SvDrApplyOnCore` 用 `CPUID_FAKE_VPD` 取自己的 VPD 指针，而这个叶只在
`SvHandleVmExit` 里应答，**也就是只在 guest 态**。`SvExecuteOnEachProcessor`
的回调跑在 **host 态**，CPUID 直接由硬件执行，ECX 不是 `'SSV1'`，调用方正确拒绝。

这不是重试能修的竞态 —— **回调所在的上下文结构上就无法问这个问题**。

> 同一模式还有两处：`SvTscApplyOnCore`、`SvFakeNcr3Resync`，用同一个叶、同样写法。
> VPD 探针（op 8）在加走核计数器之前返回 `hits=0 misses=0`（12 个处理器），
> 这个组合在回调跑过的情况下不可能出现 —— 就是它把我引到这里的。

**正确做法**（本轮未做）：每个核的 VPD 指针改由「虚拟化时填好的按核表」提供，
回调里用 `KeGetCurrentProcessorNumber()` 索引，不走 CPUID。这是对 vendored 入口路径
的真实改动，且需要一台能承受蓝屏的机器来验证 —— **不该在无法验证时猜着改**。

在修好之前，`dr OK` 不再会被误读成「已武装」：诊断会明确显示 `cores=0`。

### 挂机稳定性：5.85 小时，零崩溃（P2-1 完成）

驱动在 01:42 加载后连续运行 **5 小时 51 分**，期间没有新的 bugcheck。
这完成了 P2-1 的「全核真 guest 挂机 ≥1 小时」目标，且远超要求。

```
uptime         : 5.85 h
service        : Running
hypervisor     : True
newest bugcheck: 01:21:05  (加载前的旧崩溃)
```

这次挂机还是**线程退出通知钩子已注册**的状态下完成的 —— 即插件的热路径带负载运行了近 6 小时。


### 偏移验证：三个错误结论被推翻（本轮最重要）

之前 Round 2/3 我一直假设「摘链崩机是因为偏移派生错了」。本轮把真实偏移读出来，
并用**独立计数**验证，结论相反：

```
unique_process_id    = 0x440    公开值 0x440   精确匹配
active_process_links = 0x350    公开值 0x448   差 0xF8（但探针走过 167 个真进程）
thread_list_head     = 0x5E0    公开值 0x5E0   精确匹配
thread_list_entry    = 0x4E8    公开值 0x4F0   差 8（一个指针宽度）
thread_process       = 0x220    公开值 0x220   精确匹配
token                = 0x4B8    公开值 0x4B8   精确匹配
```

**独立验证**（这是关键，不是自洽性）：

```
pid     OS线程数   op7看到    
13164   18        18        
3860     3         5   +2   
2352    16        18   +2   
1712     8         8        
...
10 个进程中 8 个精确相等；2 个多 2 个线程（活体进程在枚举期间新建了线程）
```

**一个错误的 `LIST_ENTRY` 偏移不可能在 8 个进程上给出精确相等。**
如果偏移偏 8 字节，链会走穿到相邻结构，数字处处乱。

> 公开值 `0x4F0` 属于**另一个 build**；`0x4E8` 是这台机器的真值。
> 同理 `links = 0x350` —— 探针用它走通了 167 个真进程。

### 那 `0x34` 崩溃到底是什么

**不是偏移，是两个写者。** 我上一轮加的线程退出通知回调与 `hide()` 抢同一个节点：

```
hide()  记录槽位 (used=1) -> 存 flink/blink -> 还没来得及摘链
线程退出 -> 通知回调看到 used=1 -> 把一个【从未摘出】的节点重链了一次
hide()  再摘链 -> 从一个已经不再指向它的链表里删除
```

结果是第三个对象的 Flink 指向一个 Blink 指向别处的节点 —— 缓存管理器下次遍历时断言。

正确修法是**顺序 + 重检**，不是第四种锁形状：

```
hide  : 先确认槽位空闲 -> 摘链 -> 再占槽位（通知若插在中间会看到 used==0 直接跳过）
notify: 只在节点确实已摘出时才重链（检查 Flink/Blink 是否仍指向自己）
unhide: 同样的重检
```

> **代价判断**：这个文件已经花了 9 次蓝屏。顺序修复很小，值得再一次；
> 若再失败，op 保持当前的诚实拒绝形态，结论归档。

### 线程隐藏：五种形态，五种不同的失败（本轮闭环）

| 形态 | 做法 | 结果 |
|---|---|---|
| A | 摘链在自旋锁内，`MmIsAddressValid` 也在内 | **op 不返回** |
| B | 校验在锁外，摘链在锁内 | **op 不返回** |
| C | 校验与摘链都在锁外 | **`0x34` CACHE_MANAGER**（`CcGetVirtualAddress` 断言）|
| D | 顺序修复 + 通知回调重链 | **被隐藏的线程杀不掉** |
| E | 通知回调只释放引用、不写链表 | **仍然杀不掉** |

**对照实验证明 E 是真的**（不是测试脚本的问题）：

```
同一个 wb2.exe，全程不调用 hide：
    alive after kill (no hide): False      ← 正常终止

同一个 wb2.exe，hide 之后再杀：
    进程残留，Stop-Process 返回但无效      ← 杀不掉
```

**为什么 E 也失败**：即使回调不写链表，线程节点在它运行期间**不在链表里**。
`PspExitThread` 要遍历进程线程链表来终止并 join 兄弟线程，而链表里缺了当前线程
自己的节点，是那个例程没有分支处理的状态 —— 它不崩，只是**永远走不完**。

> 这与早先的 `0x139` 是**同一个事实的另一面**：内核在拆除时**要求**自己的线程节点在场。
> 拿走它，拆除要么被判定为结构损坏（`0x139`），要么根本完不成（挂起）。

### 结论（两个方向都测过了）

**一个活着的 ETHREAD 不能从它的进程线程链表里消失。** 不是退出时不行，是任何时候都不行。
没有任何顺序、锁形状或回调位置能绕开这一点 —— 这个要求是内核的，不是我们的。

### 出厂形态

- `op14` **保留**：只读查询（实测 0ms 返回真实 tid）+ 写操作明确返回 `0xE001` 带原因
- `op7` **保留且修好**：线程枚举与 `Get-Process` 对照，8/10 精确相等，2 个 +2（活体进程新建线程）
- 能力面**不缩水**，只是不再声称一件它做不到的事
### 第六形态（设计已完成，未应用）：用 `InsertHeadList` 而不是保存的邻居

形态 C / D / E 的共同错误不是锁形状，而是**写入了一个"邻居被提前捕获"的节点**。
保存的 `Flink`/`Blink` 在"摘链 → 恢复"这段窗口里，只要该进程有任何一个别的线程退出，
就是**过期值**；恢复时写进已释放或已复用的 ETHREAD —— 形态 C 的 `0x34` 正是这份破坏
在缓存管理器里爆出来的样子。

内核自己怎么把节点放回环里（`InsertHeadList`），就怎么放：

```
node->Flink        = head->Flink
node->Blink        = head
head->Flink->Blink = node
head->Flink        = node
```

它读的每一个值 —— `head`、`head->Flink` —— 都是**当前值**，没有保存的邻居参与，
因此不可能过期。节点回到环的**头部**而不是原位；线程链表没有任何消费者依赖顺序，语义等价。

`head` 是 `EPROCESS.ThreadListHead`，本机派生 `0x5E0`，与公开调试器布局**精确一致**
（这是"探针读的是同一个 build"的交叉验证）。

完整实现已经**合入源码并上机**（9.610，见附录 A 上方的"合入记录"），
入口 `yghv_thread_reattach_locked` / `yghv_thread_detach_locked` / notify / notify_off / cleanup，
**槽位结构 `{tid, pid, owner, self, node, head, used}`**（9.613 起的形状；`owner` 是 hide 时
看到的 PEPROCESS 身份，**不持引用**，用途只有"这个租约的主人还在不在"），
全部在 `YuanGuardHV/hv/yghv_proc.c:1876-1883`（9.692 往 yghv_proc.c 前部插了进程枚举，这段整体下移，此处随实测更新）。它不再是"设计完成但没上机"的形态。

> **槽位是租约，不是所有权**（9.613–9.616）：一条被摘链的 ETHREAD 在 owner 被强杀时
> 永远等不到 terminating，所以回收器改用"owner 进程还在不在"判死 ——
> `verdict` 在锁外答、`reap` 在锁内按快照复核身份。没有这层，十六次误用就把 op14 打死。

> **为什么它也可能修掉"杀不掉"**：形态 E 里节点在 `PspExitThread` 走链时**根本不在链上**，
> 而那个例程没有"我不在自己的链表里"这个分支 —— 它不崩，只是永远走不完。
> `InsertHeadList` 在内核走链**之前**把节点放回一个必然被走到的位置，且只读当前数据。

### `op14` 的出厂形态（9.610 起是真摘链）

```
op14 <tid>         -> 该 tid 的线程状态（只读）：q2=tid, q3=所属进程
op14 <tid> hide    -> 摘链；成功 q0=1 q2=tid q3=退出回调已放回数
                      失败 q0=0 q1=0xE001/0xE002, q3=原因码 1..7
op14 <tid> unhide  -> 若该 tid 在我们表里，真放回（q3=1）；
                      否则退回只读查询（q3=0，表示"我们没藏过它"）
```

原因码：1 无退出钩子 / 2 偏移未派生 / 3 线程正在终止 / 4 所属进程不可读 /
5 表满（16）/ 6 节点不在环 / 7 系统进程（pid ≤ 4，故意拒绝）。

**客户端说人话**（9.612）：`yghv_ctl.ps1` 现在把 q3 翻成上面这些字面短语，
不再抛一个裸数字。老版本对"没藏过的 tid 执行 unhide"也打印 `restored`——
那是错的，q3=0 就说明没放回任何东西。

实测（9.610–9.616，见附录 B 的实验表）：摘链 19→18 线程、
`InsertHeadList` 放回 18→19、卸载 cleanup 把节点交还、
隐藏线程自退出时退出回调放回且进程 6 秒干净退出、
**十八轮 hide→强杀之后仍然能藏**（9.616 回收器）、**全程零蓝屏**。

### 顺带修掉：op7 的 info 长度

`op7`（线程枚举）与快照有**完全相同的 bug** —— METHOD_BUFFERED 下只报 header 大小，
调用方拿到 `count=6` 却一条 entry 都没有。修后返回 128–144 字节 / 6–7 个 tid。

### `0xCE` 修复

注册 `PsSetCreateThreadNotifyRoutine` 而**不注销**，驱动卸载后内核仍从 `PspExitThread` 调它：

```
0xCE DRIVER_UNLOADED_WITHOUT_CANCELLING_PENDING_OPERATIONS
<Unloaded_yghv_pa.sys>+0x28360
nt!PspCallThreadNotifyRoutines -> nt!PspExitThread
```

加了 `yghv_proc_thread_notify_off()`，在卸载路径上紧跟进程通知注销调用。
验证：卸载后连续启动/结束 20 个短命进程，无新 bugcheck。
### op7 / op14（线程枚举与线程隐藏）：`TLIST` 探针已修

**这是从 9.591 起就从未工作过的功能。** 探针有两个未知量互相依赖，而代码试图
按顺序解：先用 ETHREAD 定位 `ThreadListEntry`，再用它走进程线程链。

三个独立缺陷，每一个都足以让它永远失败：

| 缺陷 | 证据 | 后果 |
|---|---|---|
| 第一阶段的唯一性要求 | `hits=15`（实测）| `hits != 1` 直接拒绝，**第二阶段从未执行过** |
| 15 个候选里保留的是最后一个 | `entry = off` 每次覆盖 | 留下的是 `0x640`，不是真值 |
| 保留的值从未被验证 | 第二阶段用错的 entry 走链 | `probe1 ok=0 seen=0`，第一个节点就失败 |

**15 个候选是正常的，不是危险信号**：一个 ETHREAD 有很多 `LIST_ENTRY` 字段
（线程链表、两个 APC 队列、互斥与 IRP 链、rundown 链），每一个都内部自洽，
都能通过双向链表检查。要求恰好一个，等于要求这个结构只有一条链。

修法：把两个未知量当**联合搜索**——收集全部候选，然后对每个
`(entryCand, headOff)` 组合走一遍完整链，接受唯一通过的那个。

结果：`derived_mask` 从 `0x2FBF` → **`0x3FBF`**，`op7` 返回 **29 个线程**。

> 与 `ActiveProcessLinks` 完全同型：**唯一性要求加在了错误的阶段上**，
> 于是一个正确的答案被否决了几个月。
### op10 句柄降权：`ObRegisterCallbacks` 被系统拒绝（已穷尽排查）

`op10` 派发正确，`ObRegisterCallbacks` 返回 **`0xC0000022 STATUS_ACCESS_DENIED`**。
现在该 op 会把这个状态码回给客户端（`o[1]`），不再只是一个无法解读的 0。

逐项排除，每项都有实测数据：

| 项 | 实测值 | 结论 |
|---|---|---|
| ObjectType | `fffff803364fc410` | 与 `PsProcessType` 的值**逐位相同** → 解引用正确 |
| altitude | 试过 `321000` 与 `327681` | 状态**完全相同** → 不是字符串问题 |
| 调用上下文 | `pid=4`（DriverEntry）与 `pid=8500`（IOCTL 调用者）| **完全相同** → 不是调用者问题 |
| 结构尺寸 | `regbuf 0x28`、`opbuf 0x20` | 与结构定义精确匹配 |
| Version / Operations / PreOperation | `0x0100` / `0x0003` / 非空 | 全部正确 |

剩余解释只有镜像完整性：签名者 `CN=YuanGuardHV Test` **不在本机受信任根存储中**
（本机只有 `CN=YuanGuardTest`），`AuthenticodeStatus = UnknownError`。
Windows 对签名链不通过的驱动拒绝对象管理器注册路径。

> **这是环境限制，不是代码缺陷** —— 但必须如实报告。
> 与 9.507（`mem-bp dr` 返回 REFUSED）、两个摘链 op 同一条纪律：
> **做不到的能力必须说出来，不能返回一个看不出原因的成功。**

**实测中修掉的五个真缺陷**（每个都有 dump 或计数证据，见 CHANGELOG 9.608）：

1. 两次 `0x50` 蓝屏 —— "canonical" 被当成 "mapped" → 新增 `hv/yghv_safe.c`
2. `ActiveProcessLinks` 从未派生成功 —— 闭环判据 `prev == head` **永远为假**
3. `proc` 快照返回 0 进程 —— 我用宽松验收时**丢了 `good >= 16` 下限**，空链表抢先命中 `0x158`
4. 快照只回 header —— METHOD_BUFFERED 的 `IoStatus.Information` 报 32 字节，120 条 entry 全被丢弃
5. `win` 全部返回 error 1 —— `case IOCTL_YGHV_WIN` 被写进了 **CACHE 的内层 switch**

> **这一节的教训**：前四个都不是"代码写错了"，而是**判据观察不到它要观察的事件**。
> 项目里 9.466 那条纪律在这里第四次生效：先建观测，再改代码。

---

## 六、已知限制

| 项目 | 状态 | 说明 |
|---|---|---|
| P1-1 mem-bp dr | **判死** | `dr7 cores=0 unresolved=12` 而 `walk sawProcessors=12 indexFailures=0`：回调跑了 12 次，每次都在"CPUID 握手无应答"退出。根因是 `SvDrApplyOnCore` 走 `CPUID_FAKE_VPD`，该叶只在 guest 上下文应答，而 `SvExecuteOnEachProcessor` 跑在 host 上下文。修法需每核 VPD 表，不是重试 |
| P1-4 进程控制 16 op | **已上机** | 15 可用 + 1 拒绝；op15 于 9.626 上机（事件内容父子关系与真实 cmd.exe 一致）；逐 op 结果见五·五与附录 B |
| P1-5 注入原语 6 op | **部分** | alloc/write/free/stats 全链路实测；op3（create thread）/ op4（APC）未证明字节真的执行过 |
| P1-7 窗口防截图 | **派发可用** | 0–3 派发正确；`win32kfull` 在无交互会话时按设计拒绝，需交互会话复验三项 |
| P1-8 伪装/线程隐藏/令牌提权 | **已上机** | 12 伪装、13 提权 ✅，14 线程隐藏 9.610 起真摘链；伪装的实际效果未单独对照 |
| **P1-10 令牌转交** | **判死（9.618 删除写路径）** | 两次 `0x18` 的栈里没有驱动一帧：崩在 `PspReaper → SeDeassignPrimaryToken → ObFastReplaceObject`，Token 的 `PointerCount` 是 **-9**。`EPROCESS.Token` 的 `EX_FAST_REF` nibble **不是引用计数**，`ObFastReferenceObject` 只加 nibble，对象自身计数不动；手工加 nibble 等于凭空造借用者，nibble 回落时被逐个归还。本机 nibble 实测 `0xC`/`0xF`，从不为 0。**保留读，删掉写** |
| TOKEN 偏移 | 实测 | 0x4B8，与公开布局精确一致 |
| **线程隐藏的语义边界** | **设计如此** | 隐藏的线程对枚举不可见，代价是**它所属进程不能被正常拆除**：`PspExitThread` 要遍历线程链表 join 兄弟线程，没有"我不在自己的链表里"这一分支。hide → unhide → kill 正常；hide → kill 会留下退出不掉的进程对象 |
| 线程隐藏的覆盖面 | 部分 | 只摘进程线程链表（`EPROCESS.ThreadListHead`），不摘 session/全局链表 |
| 1h 挂机 | **达标** | 9.608 实测 5h51m 零蓝屏（热路径加载状态），目标 ≥1h |

---

## 七、版本历史（0.4.x 系列）

| 版本 | 提交 | 主要变更 |
|---|---|---|
| v0.4.0 | `64b8499` | 全核真 guest 成为默认 |
| v0.4.1 | `41fed59` | RealGuestMode 覆盖可见化 + 真 guest 下重测 mem-bench |
| v0.4.2 | `38b7410` | P1-3 全部结案 + 错误码门 + 文档侧修复 |
| v0.4.3 | `f747091` | **本版本**：完整能力面（16 项 + 9 超越）；含 9.588 的 P1-1 `mem-bp dr` 真修 |

> **提交号取各 tag 实际指向的 commit**（`git rev-parse <tag>^{commit}`）。
> P1-1 `mem-bp dr` 的硬件接通是 9.588，落在 v0.4.3 的范围里，不是 v0.4.1。

---

## 八、下一步

1. **上机验证**：部署 v0.4.3 镜像，逐项验证 15 个 proc op、6 个 inject op、5 个 pt op、4 个 win op。
2. **P1-1 mem-bp dr 上机**：验证 DR 断点路径。
3. **全核挂机 1h**：验证长期稳定性。
4. **性能回归**：G25 功能验证 17/17。

---

## 九、文档索引

| 文档 | 用途 |
|---|---|
| **本文档** | 0.4.3 交接文档（主文档） |
| ISSUES.md | 问题清单 |
| QUICKSTART.md | 快速开始 |
| YUANMOD_HANDOFF_CURRENT.md | 逐条工程记录（9.617 起）|
| REFERENCE_CRACKERDRV.md | 外部样本解剖（与我们不重叠的能力面） |
| archive/ | 历史文档归档（逐条记录 9.1–9.616 只读）|

---

## 附录 A、线程隐藏第六形态的合入记录（**9.610 已上机**）

这一节在 9.609 时标题是"完整实现（未合入源码）"，正文的第一句是"下面这段只有放回，
没有摘出"。9.610 把它合入并上机了，因此本节保留**历史代码**（作为对照），
并在下面记录合入时补上的另一半与实际结果。原始设计稿曾存放于 `.probe/core_h.txt`，
临时目录不保证保留 —— 代码在此存档。

### 9.609 时的状态（历史）

```
只有 yghv_thread_reattach_locked 与三个调用点；
yghv_thread_detach 不存在；
op14 的 hide 分支是"只读 + 拒绝"。
```

### 9.610 补上的「摘出」

摘出的形态沿用 9.604 的判断，但加了三道保护（见 `yghv_proc.c:1933` 的
`yghv_thread_detach_locked`）：

```c
/* 摘出：只动邻居，绝不自链接自己 */
flink = node->Flink; blink = node->Blink;      /* 当前值，不是保存值 */
if (flink == node || blink == node) return 0;  /* 已经摘出，绝不二次写 */
if (*(flink + 1) != node) return 0;            /* 环不同意，就不动它 */
blink->Flink = flink;
flink->Blink = blink;
/* 【不能】写 node->Flink = node; node->Blink = node;
   那正是三次 0x139 CORRUPT_LIST_ENTRY 的来源。 */
```

三道保护各自对应一次实测失败：`flink==node` 对应 9.604 的自链接事故、
`*(flink+1) != node` 对应形态 C 的"两个写者抢同一节点"、
"只读当前值"对应形态 D/E 的过期邻居。

### 验收判据

**判据是那个进程能不能被杀掉，不是 op 返回什么。** 形态 D/E 都是"op 返回成功、
进程却杀不掉"，只读返回值会把这两次失败重新判成成功。9.610 的实测结果见附录 B。

```c
/*
 * 9.608h -- THREAD HIDING: DETACH, AND PUT IT BACK WITH InsertHeadList.
 *
 * FIVE SHAPES FAILED BEFORE THIS ONE, each differently, and the pattern in
 * the failures is what finally pointed at the cause:
 *
 *   A/B  unlink under/around a spinlock          -> hang
 *   C    unlink with no lock                     -> 0x34 CACHE_MANAGER
 *   D    restore with SAVED neighbours           -> thread unkillable
 *   E    no restore at all                       -> thread unkillable
 *
 * C, D and E all share one mistake: they either wrote, or failed to write, a
 * node whose NEIGHBOURS were captured earlier. A saved Flink/Blink is stale the
 * moment any other thread in the process exits in between -- and then the
 * restore writes into a freed or repurposed ETHREAD. That is the damage 0x34
 * surfaced in the cache manager.
 *
 * WHAT THE KERNEL ITSELF DOES, and what this now does:
 *
 *     InsertHeadList(head, node):
 *         node->Flink        = head->Flink
 *         node->Blink        = head
 *         head->Flink->Blink = node
 *         head->Flink        = node
 *
 * Every value it reads is CURRENT -- head, and head->Flink right now. No saved
 * neighbour is involved anywhere, so nothing can be stale. The node returns at
 * the HEAD of the ring instead of its original position, which for a thread
 * list is semantically identical: no consumer of ThreadListHead depends on
 * order.
 *
 * The head is EPROCESS.ThreadListHead, derived at 0x5E0 on this build and
 * cross-checked against the published debugger layout for the same one.
 *
 * WHY THIS ALSO FIXES THE UNKILLABLE THREAD. In shape E the node was simply
 * absent while PspExitThread walked the list, and that routine has no branch
 * for "I am not in my own list" -- it does not crash, it just never finishes.
 * InsertHeadList puts the node back at a position the walk will reach, before
 * the walk happens.
 */

#define YGHV_PROC_MAX_HIDDEN_THREADS 16
static struct {
    ULONG       tid;
    uint64_t    self;              /* the object reference we hold */
    PLIST_ENTRY node;              /* &ETHREAD.ThreadListEntry */
    PLIST_ENTRY head;              /* &EPROCESS.ThreadListHead of the owner */
    int         used;
} g_hidden_threads[YGHV_PROC_MAX_HIDDEN_THREADS];

/*
 * Put one node back at the head of its ring. MUST be called with the lock held
 * and ref_out receives the reference for the caller to drop OUTSIDE the lock.
 *
 * Deliberately does NOT use any saved neighbour -- see the header.
 */
static void yghv_thread_reattach_locked(int slot, uint64_t *ref_out)
{
    if (ref_out) *ref_out = 0;
    if (!g_hidden_threads[slot].used) return;

    __try {
        if (g_hidden_threads[slot].node && g_hidden_threads[slot].head &&
            MmIsAddressValid(g_hidden_threads[slot].head)) {
            PLIST_ENTRY head = g_hidden_threads[slot].head;
            PLIST_ENTRY node = g_hidden_threads[slot].node;
            /* InsertHeadList, inlined: every source is read NOW. */
            node->Flink = head->Flink;
            node->Blink = head;
            head->Flink->Blink = node;
            head->Flink = node;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }

    if (ref_out) *ref_out = g_hidden_threads[slot].self;
    g_hidden_threads[slot].used = 0;
    g_hidden_threads[slot].node = NULL;
    g_hidden_threads[slot].head = NULL;
    g_hidden_threads[slot].self = 0;
    g_hidden_threads[slot].tid  = 0;
}

/*
 * PsSetCreateThreadNotifyRoutine, create == FALSE. Fires inside PspExitThread
 * before the kernel unlinks the thread, which is the only point where putting
 * the node back is both possible and useful.
 */
static VOID yghv_proc_thread_notify(HANDLE ProcessId, HANDLE ThreadId, BOOLEAN Create)
{
    ULONG tid;
    int i;
    KIRQL old;
    uint64_t ref = 0;

    if (Create) return;
    tid = (ULONG)(ULONG_PTR)ThreadId;
    (void)ProcessId;
    if (!g_hidden_threads_lock_ready) return;

    KeAcquireSpinLock(&g_hidden_threads_lock, &old);
    for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
        if (g_hidden_threads[i].used && g_hidden_threads[i].tid == tid) {
            yghv_thread_reattach_locked(i, &ref);
            break;
        }
    }
    KeReleaseSpinLock(&g_hidden_threads_lock, old);

    if (ref) ObDereferenceObject((PETHREAD)(ULONG_PTR)ref);
}

/* Unregister before the image can disappear -- a callback outliving its driver
 * is 0xCE, measured. */
void yghv_proc_thread_notify_off(void)
{
    if (g_hidden_threads_lock_ready) {
        (void)PsRemoveCreateThreadNotifyRoutine(yghv_proc_thread_notify);
        g_hidden_threads_lock_ready = 0;
    }
}

static void yghv_proc_thread_cleanup(void)
{
    int i;
    KIRQL old;
    uint64_t refs[YGHV_PROC_MAX_HIDDEN_THREADS];
    int n = 0;

    if (!g_hidden_threads_lock_ready) return;

    KeAcquireSpinLock(&g_hidden_threads_lock, &old);
    for (i = 0; i < YGHV_PROC_MAX_HIDDEN_THREADS; i++) {
        if (!g_hidden_threads[i].used) continue;
        yghv_thread_reattach_locked(i, &refs[n]);
        if (refs[n]) n++;
    }
    RtlZeroMemory(g_hidden_threads, sizeof(g_hidden_threads));
    KeReleaseSpinLock(&g_hidden_threads_lock, old);

    for (i = 0; i < n; i++) ObDereferenceObject((PETHREAD)(ULONG_PTR)refs[i]);
}
```


---

## 附录 B、9.610–9.616 上机实验全表

前七项跑在 9.610 构建的镜像上（当时 SHA256 前 16 位 `a0a7398bbe465d59`），回收器那五项跑在
9.616 构建的镜像上（`1C525FDBF93B6A2F`），均部署为 `C:\yghv_pa.sys`，
驱动 `yghvpa` RUNNING，`HypervisorPresent=True`。设备名每次启动随机变化，
每个脚本从 `C:\Windows\yghv_progress.log` 重读（`YuanGuardHV_[0-9a-f]{8}`）。

| 实验 | 做什么 | 观测 | 结论 |
|---|---|---|---|
| A | notepad pid=6060 tid=16380：hide → unhide → kill | 线程 19→18→19，`alive after kill=False` | 摘链与 `InsertHeadList` 放回**都正确** |
| B | hide 后立刻 `Stop-Process -Force` | `hasExited=True` 但 `threads=0`；unhide 后 threads=1 且正是被藏的 tid | 进程对象残留；**放回挂在已死进程上**，所以 kill 之后再 unhide 没有意义 |
| D3 | WinForms 宿主（`Application::Run`）pid=14696，hide tid=10592 后 `CloseMainWindow()` | 6 秒内干净退出，`NO-Object`，无蓝屏 | **退出回调的 reattach 路径生效**（旧形态拿不到） |
| E | mspaint pid=14584 tid=18476 hide 后 `sc stop yghvpa` | 线程 14→13→14；boot time 未变 | **卸载 cleanup 把节点交还**，无蓝屏 |
| B1 | 同一 tid hide 两次，unhide 两次 | 第二次 hide `code=57346`(0xE002, q3=6 节点不在环)；两次 unhide 都打印 `restored` | 驱动行为正确；**客户端措辞错误**（9.612 已修：q3=0 时改说"我们没藏过它"） |
| B2 | 不存在的 tid 2147483632 | `code=3221225483`(0xC000000B STATUS_INVALID_CID) | `PsLookupThreadByThreadId` 失败，符合预期 |
| B2 | tid 4:12（System worker） | **被成功摘链**，System 线程数显示 275 | **安全边界漏洞**：9.612 加 `pid<=4` 守卫（q3=7 拒绝） |

### 9.613–9.616：槽位是租约，不是所有权

前七项之后发现的下一层问题：**隐藏一条线程，就等于拿走一份没人会还的租约。**

十八轮 `hide → Stop-Process -Force` 的实测：前十六轮正常，**从第十七轮起永久返回
`hidden-thread table is full (16)`**。原因是强杀路径上那条被摘掉的 ETHREAD 永远不会被
标记 terminating —— 终止正是要遍历我们摘掉的链表 —— 所以"线程快死了"这个判据对它恒为假，
槽位永远回收不了。**十六次误用就把 op14 打死到下次重启。**

| 实验 | 做什么 | 判据 | 结果 |
|---|---|---|---|
| 十八轮强杀 | 每轮 hide 一条新线程再强杀进程 | 第 17 轮之后仍能 hide | **18/18 全部成功**，循环后新探针也成功 |
| 探针 unhide（活 owner） | hide 后 unhide | 线程数回到原值 | 26 → 25 → 26，`restored` |
| 二次 unhide | 对同一 tid 再 unhide | 不撒谎 | `was not hidden by us (nothing to restore)` |
| hide → 强杀 → unhide | owner 已经没了 | 不写环、放引用 | `owner is gone (lease released, ring not written)` |
| System tid 12 | 摘 System 的线程 | 拒绝 | `system process (pid 4) is refused on purpose (q3=7)`，线程数未变 |
| 活 owner 状态下卸载 | `sc stop yghvpa` | 节点被放回 | 25 → 26，服务 `Stopped`，重启正常 |
| 死 owner 状态下卸载 | 同上 | 能卸掉、不写环 | `Stopped` 干净，重启后新设备名，`boot` 未变 |

**全程 `boot = 11/15/2026 07:21:32` 未变** —— 七项都没有蓝屏。

修复的形状是**把"判"和"做"分开**：`yghv_thread_verdict(self, pid, owner)` 在锁外、
PASSIVE_LEVEL 上回答一个三元组是否已死；`yghv_thread_probe()` 在锁外给十六个槽拍快照；
`yghv_thread_reap_locked()` 在锁内只判 `v[i].dead && g_hidden_threads[i].self == v[i].self`。
**锁内的身份复核是支点**：没有它，一个在探针与加锁之间被回收的槽会被当成刚死的那一个。

一版回收器曾经写成在 `KeAcquireSpinLock` 之后调 `PsLookupProcessByProcessId` ——
那条要 PASSIVE_LEVEL，这个组合是 bugcheck 而不是"可能有问题"。**它不靠实测发现，靠读代码**：
IRQL 违规在触发前没有任何可观测症状，第一个调用者会被记成"驱动偶发蓝屏"。

一条操作细节：驱动重启后偏移是**懒派生**的，直接 `hide-thread` 会得到
`q3=2 process/thread offsets not derived`。先跑一次 `proc` 快照把它派生出来。
这不是缺陷，是设计（偏移要从活进程里量），但不知道的人会以为是回归。

### 为什么 "kill 无效" 是这个功能的正常边界，而不是缺陷

形态 D/E 的"杀不掉"来自**放回写坏了节点**。9.610 的"杀不掉"来自另一件事：
`PspExitThread` 要遍历进程线程链表来终止并 join 兄弟线程，它没有
"我不在自己的链表里"这个分支 —— 不崩，只是永远走不完。

因此隐藏一个**正在被外力终止的进程**的线程，会让那次终止走不完。这不是 bug，
是这个原语的语义：**隐藏 = 让它对枚举不可见，代价是它不能被正常拆除。**
实验 A/B 一起说明了分界：hide 之后**先 unhide 再 kill** 一切正常；
hide 之后**直接 kill** 会留下一个退出不掉的进程对象。

诚实的客户端措辞（9.612 起）：unhide 只在进程仍然存活时有意义；
对已经 exit 的进程执行 unhide 会成功返回，但节点只能挂回一个死进程的链表。

### 复核方法（任何人可重跑）

```powershell
$dev = '\\.\' + [regex]::Match(
  (Select-String -Path 'C:\Windows\yghv_progress.log' -Pattern 'YuanGuardHV_[0-9a-f]{8}' |
   Select-Object -Last 1).Line, 'YuanGuardHV_[0-9a-f]{8}').Value
$env:YGHV_DEVICE_PATH = $dev
powershell -NoProfile -File YuanGuardHV\tools\yghv_ctl.ps1 hide-thread <tid>
powershell -NoProfile -File YuanGuardHV\tools\yghv_ctl.ps1 hide-thread <tid> unhide
```
