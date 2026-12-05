# YuanGuardHV v0.4.3 — 首次上机实测版本

## 变更范围

v0.4.2..v0.4.3（工程记录 9.588–9.608）

## 这一版和上一版 v0.4.3 的区别

上一版只通过构建检查，**从未在真机上运行过**。这一版是第一次真正跑起来的版本，
过程中修掉 9 个缺陷，其中 7 次蓝屏、4 次功能性不可达。

## 上机实测（2026-11-14/15）

| 项 | 结果 |
|---|---|
| 加载 | 成功 |
| 虚拟化 | `HypervisorPresent = True`（12 逻辑核）|
| 卸载 | 6.14 s → **`invmrun at unload = 0x0`** → `HypervisorPresent = False` |
| sys-health | `degraded=0 total=0 fatal=0` |

### 能力面（IOCTL 真实调用）

| 家族 | 结果 |
|---|---|
| **proc 0x838** | 15 op 中 **13 个可用**：快照 **120 进程**、查询、保护级别、挂起/恢复、结束、偏移诊断（`mask=0x3FBF`）、特征码、**线程枚举 7 个线程**、令牌偷取、句柄降权及诊断、伪装、令牌提权 |
| **inject 0x839** | alloc → write → free **全链路通过**（`va=0x1EB18320000`，err=0）|
| **pt 0x83A** | CR3 / 范围映射 / 页清单 / 统计 全部通过 |
| **win 0x83B** | 派发正确（`win32kfull` 无交互会话时按设计拒绝）|

## 修复的缺陷

| # | 缺陷 | 证据 |
|---|---|---|
| 1 | **两次 `0x50`**：canonical 被当成 mapped | 读 `ffff84a988200000`（规范**且**页对齐）→ 新增 `hv/yghv_safe.c` |
| 2 | **`ActiveProcessLinks` 从未派生** | 闭环判据 `prev == head` **永远为假** |
| 3 | 修 2 时我自己引入的 | 丢了 `good >= 16` 下限，空链表抢先命中 `0x158` |
| 4 | 快照 120 进程 0 字节 | `IoStatus.Information` 只报 32 字节 header |
| 5 | `win` 全部返回 error 1 | `case IOCTL_YGHV_WIN` 写进了 **CACHE 的内层 switch** |
| 6 | `GUARD_STATS` 少一个 `}` | 后续 3 个 case 被吞 |
| 7 | `ObRegisterCallbacks` 恒失败 | 传的是**变量地址**而非 `POBJECT_TYPE` |
| 8 | 两次 `0x18` + 三次 `0x139` | 摘链：悬空指针（UAF）+ 自链接节点 |
| 9 | **`TLIST` 探针从未成功** | `hits=15` 就拒绝；候选值从未被验证 |

### 关于 8 和 9：同一种形状

两个都是**判据加在了错误的地方**。摘链：活着的 EPROCESS/ETHREAD 不能保持摘链状态，
内核自己的退出路径要求它可达 —— 两个 op 现在默认 `NOT_IMPLEMENTED`，实现已**删除**。
`TLIST`：唯一性要求加在第一阶段，真正的判别器在第二阶段，于是第二阶段**从未执行过**；
改成联合搜索后 `mask` 从 `0x2FBF` → `0x3FBF`。

## P1-1 `mem-bp dr`：**机制上不工作**

```
mem-bp dr <va> w     -> OK          请求被接受
count=1 dr=1                       槽位已占用
hits=0                             靶进程写了那个页约 200 次，一次没命中
dr7: cores=0 unresolved=12         没有任何核的 VMCB 收到 Dr7
walk: sawProcessors=12 indexFailures=0
```

走核跑遍 12 个处理器且没中途退出，回调执行了 12 次，每次都在
「CPUID 握手没应答」分支退出。

**根因**：`SvDrApplyOnCore` 用 `CPUID_FAKE_VPD` 取 VPD 指针，而这个叶只在
`SvHandleVmExit` 里应答（**guest 态**）。回调跑在 **host 态**，CPUID 直接由硬件执行，
ECX 不是 `'SSV1'`。**不是重试能修的竞态 —— 上下文结构上就问不了这个问题。**

> 同一模式还有 `SvTscApplyOnCore` 与 `SvFakeNcr3Resync`。

修复方向：按核的 VPD 表在虚拟化时填好，回调里用 `KeGetCurrentProcessorNumber()` 索引。
这是对 vendored 入口路径的真实改动，**不在无法验证时猜着改**。

## 新增检查器

`canonical_deref_check.ps1` —— `0xFFFF800000000000` 比较后裸解引用、且无
`__try` / `yghv_safe_*` 时报警。**已验证能失败**（注入缺陷 exit 1，恢复 exit 0）。

log_api_name_check.ps1: flags an API name in a dead LOG_* format string.
Measured: seven API names were readable in the image through such literals. Verified in both directions.

## 验证

```
check stats: scripts=20 passes=46 selftests=21
ALL SOURCE CHECKS PASS
镜像 SHA256  e9b52ced5e01024e1b42593205a6167a7b83376ddf88b1c629137f9d4dd5cc42
```

## 已知限制

- `mem-bp dr` 机制不工作（见上）
- `op9` / `op14` 摘链隐藏已删除（会崩机）
- `op10` 句柄降权受环境限制（返回 `0xC0000022`）
- `inject op3`（创建线程）/ `op4`（APC）无执行证据，需要专门靶程序
- 长期稳定性最长连续约 3 小时，未做小时级挂机
- 测试机为 AMD Ryzen 5 5500 / Windows 10 22H2，其他平台未验证

## 构建

```
set YGHV_BAREMETAL_STEP=206
set YGHV_206B_COEXIST=1
set YGHV_206B_GNPT=1
build.bat
```

**完整说明见 `docs/RELEASE_0.4.3.md`。**