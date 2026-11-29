# 快速承接 · YuanGuardHV

> **30 秒版**：AMD SVM 管理程序驱动，Windows 自己是 guest。代码在 `D:\yuanguard`，
> 分支 `main`，构建一条命令，加载一条命令。
> **当前最新编号 9.695**。默认真 guest + 全 12 核，12 线程 **1.05-1.08×**，卸载 **0.06-0.23 s**，`invmrun at unload = 0x0`。

---

## 0. 文档入口

**→ 看 [`HANDOFF.md`](../../HANDOFF.md)。** 本文件只讲「现在什么状态、下一步做什么」。

---

## 1. 这是什么

一个运行在**真实 Windows** 上的 AMD SVM/NPT 管理程序。Windows 以 guest 态运行，
驱动是 host。提供三样东西：

| 能力 | 命令 | 实测数据 |
|---|---|---|
| 跨进程内存读写 | `mem-read` / `mem-write` / `mem-bench` | 实测比 API 快 **3.96×**（javaw，32MB 范围，9.449）|
| 页写保护 | `protect-page` / `unprotect-page` / `config-sync` | 不翻转 NPT 权限（周期比对 + 回滚）|
| 自我隐藏 | `section-hide` / `link-hide` / `sys-guard hidecore` | `.pdata` 段 DECOY 隐藏，guest 读零 |

---

## 2. 三分钟上手

```powershell
# ① 构建（约 10 分钟；判据不是 md5，重签名会变）
$env:YGHV_BAREMETAL_STEP='206'; $env:YGHV_206B_COEXIST='1'; $env:YGHV_206B_GNPT='1'
cd D:\yuanguard\YuanGuardHV; cmd /c build.bat
#   看这三行：ALL SOURCE CHECKS PASS / ALL MAP CHECKS PASS / Build SUCCESS

# ② 部署（必须先看哈希，再 start）
Copy-Item D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys C:\yghv_pa.sys -Force
(Get-FileHash C:\yghv_pa.sys -Algorithm SHA256).Hash.Substring(0,16)

# ③ 加载 + 冒烟
sc.exe start yghvpa
powershell -NoProfile -ExecutionPolicy Bypass -File D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1 sys-health

# ④ 卸载（这是最重要的验收）
sc.exe stop yghvpa
Get-Content C:\Windows\yghv_progress.log | Select-String "invmrun at unload"
#   必须看到：s206 invmrun at unload = 0x0     （12 个核全部干净离开）
```

**卸载判据 `invmrun=0x0` 是唯一可信的"没坏"证据。** 卸载耗时 **0.046 s**（9.556；
此前 1.88–4.12 秒是「等待条件不可满足，每次都在空转等超时」）。

---

## 3. 当前状态（2026-11-15 实测）

| 项 | 值 |
|---|---|
| 分支 / HEAD | `main`，**不写死 commit** —— 写下的那一刻就开始过期，看 `git log -1` |
| 驱动 | `yghvpa` · **RUNNING**（`STATE=4`，`WIN32_EXIT_CODE=0`；9.695 在 22:17 与 22:25 各加载一次，中间 22:21:21 宿主重启，两次都无冻机）· `HypervisorPresent=True` · 设备名 **每次启动随机**，从 `C:\Windows\yghv_progress.log` 里读 `YuanGuardHV_[0-9a-f]{8}`（当前是 `YuanGuardHV_488451cb`，22:25 那次加载）|
| 最新编号 | **9.695** |
| 工作树 | 干净（9.636–9.695 全部已本地提交，**未 push**；commit 号看 `git log -1`） |
| 静态检查 | **46 个源级脚本 / 170 条 PASS**（含 **120** 条自检；两个 docs 检查器只判门、不计入条数）+ 2 个 map 脚本（`page_layout_check` / `string_encryption_check`），两个运行器全绿；客户端 **PowerShell 86 / Java 18** 条命令、IOCTL **60** 个 |
| 构建产物 | `bin/yuanguard_hv.sys` = `628128cb4321f2f6`（9.695 构建，323,456 字节 —— 反查的内核半部从第一个进程的回合里搬到所有用户半部之后，预算被一个人吃光的形态不再冒充「没人映射这一页」，`KERNEL_SKIPPED`（bit 4）由头文件声明、驱动两处生产、客户端读回并给出自己的结论；门禁 `rev_order_check` 判顺序 / 三态 / 置位点 / 零不许冒充定论；承前 9.693 构建 323,456 字节，反查第一次上机把请求发给了 `mem-pte` 的 `0x815` 而不是 `pt` 的 `0x83a`，拿回的是 PTE_PROBE 对另一个问题的回答 —— 命令搬到 `pt rev <hex_pa> [max] [full] [pid]`、PTE_PROBE 入口改严格长度、反查加 `hint_pid` 与「真正进去扫了几个」的计数；承前 9.692 构建，323,456 字节，已签名；`mem-pte rev` 反查物理帧被哪些进程的哪条 VA 指着，2M/1G 报基址与级别，撞预算置 `TABLE_FULL` 而不是说「找不到」，门禁 `op_table_check` 双向判 op 表；承前 9.691：320,384 字节，已签名；映射类资源也在卸载路径归还 —— APIC 的两个 `MmMapIoSpace` 与一个影子页、`mem_selfmap` 的 MDL 与映射，两个记录页用 `YGHV-UNLOAD-KEEP` 显式保留，门禁 `unload_resource_check` 逐函数判；承前 9.690：影子帧与克隆 NPT 表由 `teardown_ownership_check` 逐文件 + 逐表名判；9.687 起 319,872 字节，直接读写 `KTHREAD::TrapFrame`（偏移 0x090，三道守卫），`PsGetContextThread` 只作 `[api]` 回退，bits 16/32/64 与 `inject stats` 报出是哪一道拒绝的，门禁 `trapframe_guard_check` 常驻；上下文调用按缓冲区的真实位置传 `KernelMode` —— `PsGetContextThread` 的第三参数是 PreviousMode（说缓冲区住哪），传 `UserMode` 时内核把栈上的 CONTEXT 当用户内存 probe，`inject ctx` 因此恒报 E_CTX 且 rip/rsp 全 0；原始 NTSTATUS / 阶段 / 两个 CONTEXT flags 现在放进 `out[8..11]`，新门禁 `context_mode_check` 常驻；承前 9.684：注入的失败不再被状态码吃掉（`out[0]/out[1]` 即结论，状态恒 SUCCESS），门禁 `inject_status_check` 对旧源码报 14 处；9.683：`view` 段失败带原因码、`sys-bp-int3` 读分支答对齐计数、`inject alloc` 收十六进制；9.680：反射 `#BP` 不再多压错误码 |
| 部署镜像 | `C:\yghv_pa.sys` = `628128CB…FCAD`（9.695，323,456 字节，11-28 22:17 落盘；上机读数见 9.695）—— 22:17 与 22:25 各加载一次（中间 22:21:21 宿主重启），两次都 RUNNING、无冻机；上一个 9.693 备份在 `C:\yghv_pa.sys.9_693.bak`（`89B2CF7C…ABD8`，工作区另存 `logs/yghv_pa.sys.9_693.bak`），再往前 9.692 在 `9_692.bak`（`BCECDD11…38D2`）、9.687 在 `9_687.bak`（`AF910E41…34C4D`，载入 6 秒后一次 `0xA`，见 9.688）|
| **部署后取证** | 三份手册都不启动驱动（服务必须已 Running）：`tools/yghv_probe9645.ps1` 取注入面四条（write/ctx/hijack/early，9.646），`tools/yghv_probe_membp.ps1` 取 mem-bp NPF/INT3 两条（9.647），`tools/yghv_probe9640.ps1` 取 271 前提六条（9.641）。两次重启的教训是：一次部署要把能取的判据一次取完 |
| **最近一次卸载** | `invmrun at unload = 0x0`，无蓝屏（9.513）|
| **性能（9.575-9.577 实测）** | 默认 **真 guest + 全部 12 个逻辑核**：12 线程 **1.05-1.08×**。旧默认（6 核桩模式）是 1.13-1.34× 且 G25 只有 15/17；现在 G25 **17/17**。可用 `CoreCount` / `RealGuestMode` 覆盖 |
| **G25** | **17/17 ALL PASS** —— 12 核真 guest 默认配置（9.577 实测）；15/17 是 9.533 的旧 6 核桩模式数字 |

> **G25 的 target→T12 间隔 1056 秒**，`mmf-hold` 寿命 3600 秒 —— 余量 3.4×。
> 这个数必须一起记：9.447 就是把「镜像慢」误判成「驱动回归」的那一次。

---

## 4. 下一步（按优先级）

| # | 事项 | 为什么这个顺序 |
|---|---|---|
| **1** | **取舍决策（operator）：三选一，不是二选一** | 9.537 补测了中间点 —— **6 核 1.2×（T7 FAIL）/ 11 核 ≈4×（T7 PASS）/ 12 核 11.6×**。11 核留 1 个空闲逻辑核给 Windows，所以代价停在 4× 而非 11.6×（那个台阶是「一个核都不剩」）|
| 2 | **G25 17 项重跑** | 9.498 之后的改动（`on_dr` 上界、DR 拒绝、3 条新 IOCTL、72→**79** 条命令、IOCTL 49→**56**）**全部没被回归覆盖** |
| 3 | **Tier 6.1 启动期控制验收** | 台账唯一悬空项。**需重启，窗口不可回滚** |

**已结案（不是待办）**：`.data` 段隐藏（目标不成立，见 RESUME 8.6.3）、
`loader_stealth`（9.499）、`mem-bp dr`（9.507 已改成拒绝）。

> **G25 已完成（9.497）**，不再是待办。它跑在 9.465 的 RIP 推进与 9.448 的 35 个 VMEXIT
> case 之上 —— 那两条都在每个核的每轮热路径里，所以这一轮不能由「卸载通过」替代。

### G25 的四个参数（被实测打过脸，别改回去）

```
各命令 -TimeoutSec  : 150 / 180
HangTimeoutSec      : 240
mmf-hold 寿命       : 3600 秒
脚本                : D:\aaaaaavm\g25_tier7.ps1
```

> `mmf-hold` 目标到期退出后，`mem-read` 返回 `FAILED status=0x00000000`、
> `mem-pte` 返回 `NOT MAPPED` —— **看起来完全像驱动回归，实际是测试工具超时**。9.446 误判过一次。

---

## 5. 会浪费你时间的八个坑

| 坑 | 症状 | 处置 |
|---|---|---|
| **每条命令 25–60 秒** | 看着像挂死 | **不是挂死**：12 核在 guest 里跑，每个 IOCTL 排队。超时设 **≥300 秒** |
| `Copy-Item` 部署 | `sc start` 成功但在跑旧镜像 | **先看哈希再 start** |
| `[IO.File]::ReadAllText/WriteAllText` 反复整文件替换源码 | 文件变成二进制 | **用 `edit` 原子替换**；坏了就 `git checkout` |
| pwsh 的 `cd` 不持久 | 文件写到错误目录 | **用绝对路径** |
| `yghv_stealth_check.ps1` 不传 `-ServiceName` | 所有项报 `CLEAN` | 服务名是 `yghvpa` 不是 `yuanguard` |
| `npt-view` 的 `frame` | 大页上不是该页的帧，误判「可见」 | **先排除 `large=1`**，再判 UNMAP/DECOY |
| PowerShell 双引号里写 Markdown | 反引号被当成转义符，文件内容静默损坏（且肉眼难辨）| **改写含反引号的文档走 Python**，不要走 PS 的双引号字符串 |
| `git push` 连不上 | 代理或直连失效 | **先探测两边**（`Test-NetConnection 127.0.0.1 -Port 7890` 和 `github.com -Port 443`），谁通用谁 |

---

## 6. 四条方法论（比任何单个修复都值钱）

### 一、判据的局限 ≠ 被测对象的结论

`npt-view` 只认 `present=0`，于是把 DECOY 模式的**成功隐藏**报成「没隐藏」，
据此写下了「NPT 条目没真正落地」——**那句结论是错的**。同形态已复发五次。

> **写结论前问一句「我的判据能观察到这个事件吗」。**

### 二、参数怎么调读数都不变时，先确认它有没有被执行

9.463/9.464 两轮都在解释「为什么 `pause`/`hlt` 不起作用」，真相是
`VMEXIT_VMMCALL` 不推进 RIP，**那些指令根本没走到**。修一行后退出率降 **19200 倍**。

### 三、观测窗口里没看到，不等于从未发生

9.511 量出「54 页里 7 页被访问」，据此写下「47 页从未被触及」。
9.512 用同一台机器、同一份二进制、同一个判据重复，**最短窗口就有 13–35 页**。

> **「在我看的这 N 秒里没有 A」是观测；「从未被触及」是关于全部时间的断言。**

同一个坑在本树已出现两次：9.447（换一个变量结果就变）与这次（换一个窗口读数就变）。

### 四、检查器必须自证能失败

三个检查器都曾报假失败，有两版正则够不到要检查的文本、**注入 bug 后仍 PASS**。

> **每个检查器都要注入一次真缺陷、确认能抓到、再恢复。永不失败的检查器等于没有。**

---

## 7. 操作纪律

- **改变机器状态的命令必须先得到明确确认**：`sc create/start/stop/delete`、
  驱动加载/卸载、压测、重启、启动链修改、GitHub 推送。
- **只读可直接执行**：读源码、`dumpbin`、`kd` 分析 dump、读日志。
- **构建和蓝屏取证不需要确认。**
- 蓝屏后：**自动取证 → 定位 → 修复 → 重跑**，不中断问人。
- 优先级：**重启类最后、压测最后、小爆炸半径优先**。
- 每个改动记进 `YUANMOD_HANDOFF_CURRENT.md`，编号接着上一个，**不跳号**。

---

## 8. 文档地图

| 想知道什么 | 读哪个 | 大小 |
|---|---|---|
| **新会话第一步** | `docs/INDEX.md`（按问题索引）| 5 KB |
| 现在在哪、这一步做了什么 | `docs/archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md`（9.500 起，开头有索引：标题 + 真实行数）| 181 KB |
| 哪些功能做了 / 哪些不做 / 为什么 | `docs/archive/v0.4.2/TIER_LEDGER.md` | 15 KB |
| **写内核代码前** | `docs/archive/v0.4.2/KERNEL_API_CHECKLIST.md` | 36 KB |
| 目录总览 | `docs/archive/v0.4.2/RESUME_PROMPT.md`（深一层：铁律/约束/观测）| 35 KB |
| 考古（9.1–9.299） | `docs/archive/_ARCHIVE_HANDOFF_9.1-9.299.md` | 1027 KB |

> 大小取整到 KB，是「这文档多长」的规模提示，**不是断言**。真正的断言是行数与记录数，
> 那两个数由 `docs_check.ps1` 核对。

---

## 9. 一句话

**这个项目的难点不是写代码，是「在没有观测能力的路径上，任何改动都不可验证」。**

所以：先建观测，再改代码；改完先确认它被执行到。
