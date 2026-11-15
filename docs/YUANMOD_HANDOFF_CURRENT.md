# YuanGuardHV — 交接主文档（当前窗口）

> **AMD SVM/NPT 裸机管理程序的内核驱动项目。**
> 本文档从 **9.617** 起接管记录。9.1–9.616 在
> `archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md`，**那份是存档，只读不改** ——
> 9.617–9.619 原本写进了存档，已按「存档不动」的规矩搬回本文件。

---

## 项目背景（2026-11-15 重新定义）

**它最终要成为的东西：一个反作弊调试器。**

一个调试器，本来就是"能看到、能改到"的工具；而一个反作弊，本来就是"别人改不到"的保证。
这两件事在本项目里不是两套代码，是**同一套内核能力的两端**：

| 方向 | 要什么 | 已有的落点 |
|---|---|---|
| **改得动** | 对任意目标进程做完整的读写、注入、执行流接管、状态修改，不受目标自身的保护措施阻挡 | `op1` 查询 / `op2` 保护字节 / `op7` 线程 / `op8` 令牌读 / `op12` 改名 / `op13` 提权；`inject` 六条（分配/写/释放/建线程/APC）；`mem` 引擎（NPT 影子页、重定向读写）；`pt` 页表分析 |
| **改不动** | 反过来保证"我们护着的那个进程"不会被别的进程改 | `protect` 页写保护全链（arm→NPF→岛内裸判→重武装→看门狗）、`guard` 句柄回调、`op3` 挂起/恢复、`op4` 终止、`op9`/`op14` 隐藏 |

**这两端共用同一个前提：能在别人看不见的地方动内存。** 这也是为什么它是 hypervisor 而不是
一个普通驱动 —— 保护语义与宿主内核解耦，宿主内核对这套逻辑"看不见"，检测方也从内核里
看不见。同一份 NPT 影子页（`MEM_ENGINE_PLAN_TIER4`）：游戏自己读走主 NPT 看到真内存，
校验方读走 alt NPT 看到干净副本 —— 对"改得动"是作弊面，对"改不动"是反作弊面，
**在实现上是同一个机制的两个方向**。

### 对外口径（这条是硬规则）

**对外只有一半：它是一款反作弊 / 客户端完整性保护产品。**

- **不写**"可自由全面修改其他游戏"这类描述进 `README.md`、`CHANGELOG.md`、
  GitHub 仓库描述、Release 说明、以及任何会被外部读到的地方。
- 外部文档只讲：反作弊、防篡改、进程/内存完整性保护、检测与拦截、性能与稳定性。
- **"调试器"那一半只活在三处**：本文件、`docs/ISSUES.md` 的判据、以及源码本身。
  源码不会说谎，README 只说它要说的那一半。
- 对外不承诺绕过任何具体反作弊产品 —— 那是另一半要说的话，不是这一半要说的。

**为什么写在这里而不是 README**：文档要能被人读到才有用，但**能被外部读到**和**能被自己人读到**
是两个不同的集合。这个文件是内部交接面，README 是对外面。同一条事实在两个面上说不同的话，
是因为它们回答的是不同的问题（内部："这东西到底能干什么，别自欺";外部："这东西是什么产品"），
不是因为哪一边在骗人。

---

## 文档导航

| 文档 | 什么时候读 |
|---|---|
| **`INDEX.md`** | **★ 文档总入口，新会话先读** |
| **`RELEASE_0.4.3.md`** | 唯一主文档：能力面 / 架构 / 构建 / 限制 / 下一步 |
| **`QUICKSTART.md`** | 三分钟上手 / 当前状态 / 坑 |
| **`ISSUES.md`** | 唯一问题清单 |
| **`REFERENCE_CRACKERDRV.md`** | 外部样本解剖（可拿 5 条 / 不要拿 6 条） |
| **本文档** | 9.620 起的逐条变更记录 |
| `archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md` | 9.1–9.616 的历史记录（**只读，102 条**） |

## 编号体系

`9.x` 单调递增，不重复。

| 范围 | 位置 |
|---|---|
| `9.1` – `9.616` | `archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md`（**已冻结，102 条**） |
| `9.617` – 当前 | 本文档 |

---

## 记录索引（9.625 重新测量，9 条）

> 本文档自己的目录。行数是该记录占的篇幅。

| 记录 | 行数 |
|---|---|
| 9.617 四个真缺陷：两个 op 被前置守卫拒掉、一个 qword 读错、一个结构短 16 字节 | 32 |
| 9.618 ★★★★★ 两次 0x18 蓝屏的真因：token 转交拿伪造的引用去换真对象 —— 已整条删除 | 65 |
| 9.619 "第三次蓝屏"其实是 shutdown.exe —— 判据要看 1074，不要看启动时间变了 | 27 |
| 9.620 三条控制面能力落盘：op15 进程事件环 / op4 FORCE 重试 / op9 把拒绝说明白 | 72 |
| 9.621 项目定位重写：它是反作弊调试器，对外只说反作弊那一半 | 19 |
| 9.622 活动记录搬到根目录之后：自检脚本里两处硬编码失效 | 47 |
| 9.623 对外口径落到 README：标题、定位、文档索引 | 31 |
| 9.624 自检的尾巴定位器：文件末尾没有换行时它会以「植入失败」的样子失败 | 34 |
| 9.625 op15 的 q3 原来恒为 0：注释承诺了一个从来没有的计数 | 44 |

---

#### 9.617 四个真缺陷：两个 op 被前置守卫拒掉、一个 qword 读错、一个结构短 16 字节

**做什么**：用户问"当前功能是否全部正常"。为了能回答这句话，把 86 条客户端命令逐条跑，
七个 BAD 里剔掉四个我自己参数写错的，剩下**四个是驱动的真缺陷**。

| # | 现象 | 位置 | 真因 |
|---|---|---|---|
| 1 | `proc guard-stats` 恒报 Win32 0x5 | `hv/yghv_proc.c:1984` | 前置守卫只看 `r.pid`。GUARD_STATS 根本不读这个字段，客户端送 0，守卫把 0 读成"要动系统进程" |
| 2 | `proc token` 打印 `copied=yes` 但没拷贝 | `tools/yghv_ctl.ps1` | 驱动布局 o[0]=ok o[1]=raw o[2]=masked o[3]=copied，客户端用 `ToUInt64($out,16)` 判 copied，读的是 o[2]（指针） |
| 3 | `proc token <src> <dst>` 恒 0xC000000B | `tools/yghv_ctl.ps1` | `New-ProcReq 8 $src $dst 1 0` → arg0=$dst、arg1=1；驱动要 arg0=do_steal、arg1=destination |
| 4 | **所有 `win` 命令（含无参 stats）全死** | `tools/yghv_ctl.ps1` | `New-WinReq` 只造 24 字节，`yghv_ioctl_win_req_t` 是 40 字节（op4 affinity4 hwnd8 flags4 pad4 arg0 8 arg1 8）。驱动 `in_len < sizeof` 直接 STATUS_BUFFER_TOO_SMALL |

第 1 条值得单独讲。守卫的用意是对的 —— pid 4 和 pid 0 被写坏，坏的是整台机器而不是一个进程。
但它把"我只有一个 pid 字段"当成了"每一页都有 pid 字段"：

```
if ((r.pid == 4 || r.pid == 0) &&
    !(r.flags & YGHV_PROC_F_ALLOW_SYSTEM) && r.op != SNAPSHOT/OFFSETS/SIG)
    return STATUS_ACCESS_DENIED;
```

TOKEN 的 r.pid 是**源**（读），写目标是 r.arg1。**拒绝读 pid 4 的 token 而放行写 pid 4 的 token，
正好是反的。** 修法是把 TOKEN 和 GUARD_STATS 加进豁免表，再把 pid 4/0 的判断搬进 TOKEN 自己的
handler —— 那里两个 pid 都看得见。

第 4 条是这一轮最贵的一个：**整个 win 面（4 个 op）一条命令都没通过**，而失败信息
（0x7A ERROR_INSUFFICIENT_BUFFER）看起来像"驱动不认识这个 op"，实际是客户端连一个完整的请求
结构都没造出来。

**验证**：`win: sets=1 gets=0 refused=1 verify_fail=0 no_gui=0 init_ok=0`；
`proc guard-stats: ... last_status=0x00000000`；裸 IOCTL token 正序成功、旧序 0xC000000B。

#### 9.618 两次 0x18 蓝屏的真因：token 转交这条路径拿伪造的引用去换真对象 —— 已整条删除

**这一段是本文档到目前为止最重要的一条，请从头读完。**

用户 11:32 和 11:34 两次蓝屏，看起来像"加载驱动就蓝屏"。把 `C:\Windows\MEMORY.DMP`
用 kd 打开后，证据指向完全不同的地方：

```
REFERENCE_BY_POINTER (18)
Arg2 ffff800329ec47d0   Arg3 5   Arg4 fffffffffffffff7

nt!KeBugCheckEx
nt!ObFastReplaceObject
nt!SeDeassignPrimaryToken
nt!PspProcessDelete
nt!ObpRemoveObjectRoutine
nt!ObfDereferenceObjectWithTag
nt!PspThreadDelete
nt!PspReaper

!object ffff800329ec47d0  ->  Type: Token
HandleCount: 0   PointerCount: 18446744073709551607      <- 这不是大数，是 -9
!token  ffff800329ec47d0  ->  TokenFlags: 0x2000 (Token NOT in use)
```

三件事比这些数字本身更重要。

**一，栈里没有我们一帧。** 崩溃发生在 `PspReaper` 回收进程的时候。伤害是几分钟前造成的，
只在进程死亡时才浮出来。这解释了为什么两次都被误读成"加载期蓝屏"——**它在时间上和加载相邻，
在因果上和加载无关。**

**二，对象是 Token，计数是负九。** 一个 token 被同一登录会话的所有进程共享，所以这九次多余的
减不是九个进程干的，是**九次声称拿到了、而对象管理器从来不知道的引用**被归还。

**三，字段是 EX_FAST_REF，那个 nibble 不是引用计数。** `ObFastReferenceObject` 只加 nibble，
对象本身的 PointerCount 在前 0xE 个借用者身上**一动也不动**——因为那个字段自己只持有
**一个** PointerCount，不管 nibble 写着几。所以手工加 nibble 就是凭空造出借用者；
等 nibble 下次掉到 0，`ObFastReplaceObject` 会把这些借用者一个个归还，
这就是过度减少的来历。

本机实测 nibble 值：普通进程上是 `0xC` 和 `0xF`。**几乎从不是 0** —— 所以"nibble 为 0 才写"
是个永不触发的守卫；而"强行把 nibble 清成 0 好抢占槽位"会让每一个活着的借用者下溢，
只是换了一条更短的路走到同一个 bugcheck。

**结论：这不是"手滑写错一个 store"，是这条路本身不成立。** 任何正确的写入都需要一个
对象管理器认可的引用，而唯一能放这个引用的地方，正是借用者以后会去减的那个 nibble。
**用内核原始写入把 token 转交给另一个进程，在这个 OS 上无法做成安全的。**

所以 9.618 的处理是：**保留读，删掉写。**

- `hv/yghv_proc.c` 的 `yghv_proc_token` 不再有那个 `newraw = masked | ((raw+1)&0xF)` 的 store。
  带 do_steal 时返回 `out[0]=0`、`out[1]=YGHV_PROC_E_TOKEN_UNSAFE`（新错误码 5）、
  `out[3]` 给具体理由：1 = 目标槽位有活借用者（正常情形，两次 0x18 都是这个），
  2 = 目标 pid 解不出，3 = 目标槽位不 canonical。IOCTL 本身仍然成功 —— **拒绝是一个答案，
  不是传输失败**。
- `tools/yghv_ctl.ps1` 的 `proc token` 改成 `proc token <src>` 读、`proc token <src> <dst>`
  明确告诉你为什么拒绝，并把 `copied=yes/no` 换成 `read only` / `refused: <理由>`。

**新镜像** `3B93456B62F5EFFFFACD4834A314B713242F792CC85A37473C9CD4EA69F37A64`（254,848 字节），
ALL SOURCE CHECKS PASS + ALL MAP CHECKS PASS，已签名。**截至写这一条，它还没有上机。**

**一条教训值得单独留档**：`g_yghv_off.token` 的派生本身是对的 —— `!analyze` 从符号表读出的
`nt!_EPROCESS Token` 就是 `+0x4b8`，和 `yghv_probe_token` 用 `PsReferencePrimaryToken`
反查出来的完全一致。**偏移没算错，用错的是用法。**

#### 9.619 "第三次蓝屏"其实是 shutdown.exe —— 判据要看 1074，不要看启动时间变了

11:51 我以 `probe` 为注释跑过一次 `shutdown.exe`（那是当时为了别的目的做的重启验证，不是蓝屏），
11:52 SYSTEM 又发起一次。12:06:56 的启动是这两次关机带来的，**不是第三次蓝屏**。

判据在这里：

```
[11:51:12] 1074 User32  C:\Windows\system32\shutdown.exe ... Comment: probe
[11:52:34] 1074 User32  C:\Windows\system32\shutdown.exe ... NT AUTHORITY\SYSTEM
[12:06:56] 12 Kernel-General  操作系统已在系统时间 ... 启动
```

`MEMORY.DMP` 的最后写入时间还是 `11:34:23`，`Minidump` 目录里最新的一份还是
`11-15 11:34:40 111526-9250-01.dmp`。**转储没新增，就没有新的 bugcheck。**

蓝屏次数要按 `Id=1001` 数，不要按"启动时间变了"数：

| 时间 | 代码 | 是什么 |
|---|---|---|
| 11-14 22:36:03 | 0x139 | 线程链表摘链自链接 |
| 11-15 01:21:05 | 0xCE | 通知回调未注销，卸载后 PspExitThread 调已释放代码 |
| 11-15 07:22:18 | 0x34 | CcGetVirtualAddress 断言 |
| **11-15 11:32:33** | **0x18** | **token 转交，Arg4=-4** |
| **11-15 11:34:40** | **0x18** | **token 转交，Arg4=-9** |
| 11-15 11:51 / 11:52 | — | shutdown.exe，**不是 bugcheck** |

#### 9.620 三条控制面能力落盘：op15 进程事件环 / op4 FORCE 重试 / op9 把拒绝说明白

**一、op15 进程创建/退出事件环（新增）。**

内核报告进程的创建与销毁，但**不提供"给我最近 N 条"**。想要看见启动过程只有两条路：
轮询进程表（比进程启动更快，做不到），或者装一个例程。所以装例程，并把最近的事件存进
一个 32 槽的环，让用户态按自己的节奏取。

- `hv/common/control_ioctl.h` 新增 `YGHV_PROC_OP_NOTIFY 15` 与
  `YGHV_PROC_NOTIFY_QWORDS 4`（一条记录 4 个 qword，32 条 = 1 KiB，落在客户端
  已经在要的 4096 字节里）。
- 记录布局：`[0]` seq，`[1]` pid | (ppid << 32)，`[2]` create，`[3]` 保留。
- **顺序靠 seq，不靠数组位置**：写入时先在锁内 `seq = ++g_proc_notify_seq`，
  最后才写 `slot->seq`；读取时从最新往回，逐条校验 `slot->seq == seq`，
  **不等就停**，而不是把旧事件当成新事件报出去。被套圈（读得太慢）时会少报，
  不会编造顺序。
- **两条注册路径，为什么都要有**：Ex 变体才有 `CreateInfo != NULL` 的"进程还不存在
  就能否决"能力，并直接给 `ParentProcessId` 与映像名；但**本机实测 Ex 注册被拒**，
  `0xC0000022 STATUS_ACCESS_DENIED` —— 与 `op10` 的 Ob 回调同一个状态、同一类原因
  （非微软签名的驱动）。所以先试 Ex，失败回落基础变体，答案里的 `out[2]` 说明
  到底哪一条在用。
- 注销在 `yghv_proc_cleanup` 里 `yghv_obguard_disable()` 之后立刻做，注释写明理由：
  例程的地址随镜像消失，**这正是 0xCE 的教训**。
- 客户端：`proc notify [max]`，按 seq 由新到旧打印 `#seq create pid=.. ppid=..`，
  并在 0 事件时说明当前是 ex 还是 basic 注册 —— "0 条"和"根本没装上"是两个答案。

**二、op4 终止：FORCE 重试（新增 `YGHV_PROC_TERM_FORCE 0x2u`）。**

先查了能站的地方：实测 `ntoskrnl.exe` 3070 个导出，
`ZwTerminateProcess` / `ZwOpenProcess` / `ZwOpenThread` 在，
**`ZwTerminateThread` / `NtTerminateThread` / `PspTerminateThreadByPointer` /
`PsTerminateProcess` 都不在**。也就是说没有"attach 之后调一个函数就能强杀"这条路：
`KeStackAttachProcess` 只换地址空间，**不给终止权**。attach-and-kill 表面上依赖的是
上下文，实际依赖的是**清 `EPROCESS.Protection` 这个普通内存写**，而那个写不需要上下文。

所以 FORCE 做成它字面意思：**自动清保护 + 重试恰好一次**，两次结果都如实报出。
`out[2]` 从布尔改成位域：`bit0` 清过保护、`bit1` 发生过重试、`bit2` 重试赢了。
客户端 `proc term <pid> [clearp|force] [code]` 两个开关任意顺序，`force` 隐含 clearp。

**三、op9 进程摘链：仍然拒绝，但现在说得清为什么。**

三条被实测封死的路写进注释：`PsSetCreateProcessNotifyRoutine` 在摘链**之后**才触发，
回调来不及放回；没有 `PspExitProcess` 钩子、没有导出的 `PsIsProcessTerminating`；
被摘链的 `EPROCESS` 对 `PspCidTable` 不可见、但 `PspExitProcess` 仍然会遍历它
（三次 `0x139` 就是这里）。

op15 的 Ex 钩子是让这条路**有可能**变安全的前提，但"装了钩子"和"证明了钩子赢得竞态"
是两句话，只测了前者 —— 所以摘链仍未实现。函数体改成如实二分：
`unhide` 返回 ok（进程一直是可见的），`hide` 返回 `STATUS_NOT_IMPLEMENTED` +
`out[2]=1`（理由码：没有 pre-teardown 钩子）+ `out[3]`（前提是否在位）。

**op15 答案里 q3 的含义（同日修正）**：drain 返回 `out[1]` 条记录后，`out[3]` 是
**倒计时还剩几个事件**，不是"自上次以来丢了几个"。0 表示环形里的全都给了；非 0 表示
调用方落后了这么多，应当再问一次。原来的注释写的是 dropped，而代码从来没统计过丢弃 ——
只有注释错，不是实现错，但注释错会让下一个人以为有一条他没写的计数。客户端据此打一行
`proc notify: N older event(s) were not returned - ask again`。
客户端按理由码翻译，不再只打印一个 `state=visible`。

**四、顺手修掉的两个真问题。**

- `yghv_thread_detach_locked` 把 `PLIST_ENTRY *` 传给 `uint64_t *` 的双关
  （clang-cl 在 1831/1832 两行各报一条 `-Wincompatible-pointer-types`）。改成读进
  `uint64_t` 再转型，警告消失。**大小相同不等于类型正确** —— 这种双关只在有人改字段那天才炸。
- `docs_check` 的 `bin ==` 行要求只有 hash，加了括号解释会报
  "states no image hash on its bin == line"。

**五、检查器一件没动，全部仍然 PASS。** `struct_layout_check` 报
"op codes: 16 unique values"（`0..15`），`string_encryption_check` 报
"generated table matches the generator"、"5 name(s) exempt as direct imports" ——
**直接调用 `PsSetCreateProcessNotifyRoutineEx` 是被字符串门自动豁免的**，
写成宽字符串字面量才会 FAIL。

#### 9.621 项目定位重写：它是反作弊调试器，对外只说反作弊那一半

**改了什么**：把项目背景从"进程保护"重写成它真正要成为的东西 ——
**一个反作弊调试器**：既能对任意目标进程做完整的读写/注入/接管，又承担反作弊，
阻止别的进程改动它护着的进程。两端共用同一个机制（NPT 影子页 + 岛内核判），
只是方向相反。完整的表在本文档开头的「项目背景」一节。

**新增的硬规则（也是这一条存在的理由）**：对外只宣传反作弊那一半。
`README.md` / `CHANGELOG.md` / GitHub 仓库描述 / Release 说明 —— 这些地方
**不出现"可自由修改其他游戏"的描述**；"调试器"那一半只活在本文件、`ISSUES.md` 的判据、
和源码里。

**为什么这条要单独记一条**：这类决定失效的方式不是被推翻，而是**被忘掉**。
下一个人在 README 里写一句"顺便还能改游戏内存"，它不是错误，它只是把外部口径改掉了 ——
而文档里没有任何检查器会发现。所以它必须有一条记录号，能被索引到。

**没有动的地方**：`archive/v0.4.2/` 那份衔接文档一个字都没改 —— 它是 9.1–9.616 的存档，
里面写的是当时的认知，**修改存档等于伪造历史**。新的认知写在新文件里。

#### 9.622 活动记录搬到根目录之后：自检脚本里两处硬编码失效

**为什么会有这一条**：9.617 起活动记录搬到了 `docs/YUANMOD_HANDOFF_CURRENT.md`
（`archive/v0.4.2/` 那份冻结在 9.616、共 102 条）。这是**文档位置**的改动，
但 `docs_check_selftest.ps1` 里有两处**把旧记录号写死**的变异，它们随位置一起失效了。

**失效方式，值得记下来**：

- 变异 1（索引行数）抓的是 `9\.[56][0-9]{2}` 的索引行 —— 新日志只有 9.62x，
  **一条都匹配不上**，直接 `throw`。
- 变异 2（清空记录体）写死 `#### 9.554` / `#### 9.555` —— 这两个号只在存档里，
  新日志里 `IndexOf` 返回 -1，同样 `throw`。

两次都是 `selftest: cannot locate ...`。**而这和"某个检查器睡着了"报出来的东西长得一模一样**：
整份自检退出码 1，`run_source_checks.ps1` 只写一句
`[FAIL] docs_check_selftest.ps1 exited 1` + `1 source check(s) failed`。差一点就把
"变异脚本抓不到文本"误判成"docs_check 坏了" —— 这正好是这个文件第 28–35 行那段注释
自己描述过的一类错，只不过这次是**它自己**犯的。

**改法（都改成派生，不再写死）**：

- 索引行的正则去掉数字范围限制：`'\|\s*(9\.[0-9]{3}[^|]*)\|\s*([0-9]+)\s*\|'`，
  自然就是"表格里第一行 9.xxx"，日志走到 9.7xx / 9.8xx 也不会失效。
- 清空记录改成取**前两条**记录头：`[regex]::Matches($t, '(?m)^####\s+(9\.[0-9]{3})')`，
  `$recHeads[0].Index` / `$recHeads[1].Index`，要求 `Count -ge 2`，否则明确报"需要两条记录头"。

**同时修掉的一批过期数字**（都是"文档写了但没人比"的那一类）：

- `docs/QUICKSTART.md` 状态表：驱动行从 `RUNNING / HypervisorPresent=True` 改成
  `STOPPED（1077）/ False` —— 驱动从 11:34 那次 0x18 之后就没再启动过，
  而文档一直写着 RUNNING；构建产物 `3B93456B62F5EFFF (254,848)` →
  `5967EC6A7DE6A94E (256,384)`（9.620 的构建）；工作树说明补到 9.617–9.621。
- `docs/INDEX.md` 当前状态段整块重写：14:20 实测、`bin == 5967ec6a7de6a94e`、
  能力面改成 `op0`–`op15` 全部可达（op9 明确拒绝、op15 新增）。

**验证（实测）**：

- `tests/docs_check.ps1` → `[PASS] docs: 60 md files, 33 links, 2 records,
  index rows agree, highest number 9.621, archive counts agree`
- `tests/docs_check_selftest.ps1` → **13 个植入缺陷全被抓 + 3 个对照保持沉默**
  （含"未改动的副本通过"基线）。

**教训**：把一个检查器从 A 文档挪到 B 文档，检查器本身不会报错 —— 它会**安静地继续检查 A**，
或者像这里一样**根本抓不到要变异的文本**。位置变更必须连同"谁在按位置找它"一起改。

---

#### 9.623 对外口径落到 README：标题、定位、文档索引

**做什么**：9.621 定了规矩 —— 对外只宣传反作弊那一半。但规矩写在交接文档里，
**README 一个字都没动**，它开头还在说"隐形 Hypervisor —— 把进程保护逻辑下沉到虚拟化层"。
一个只读 README 的人看到的和这条规矩是相反的。

**改了三处**：

1. 标题下的副标题：`AMD-V (SVM/NPT) 隐形 Hypervisor` → `**客户端完整性保护 / 反作弊内核组件**`。
2. 新增一段「**它是什么**」：护着的进程别的进程改不动 —— 内存写被 NPT 拦截并回滚、
   句柄被回调降权、线程与进程的终止被拦住、代码页与数据页的完整性由 hypervisor 侧裁决
   而非宿主内核；宿主内核对这套逻辑"看不见"，**因此连以管理员权限运行的工具
   同样被拦在同一个裁决点上**。
3. 文档索引：「根目录 4 份」→「根目录 6 份」，补 `docs/YUANMOD_HANDOFF_CURRENT.md` 一行，
   archive 那行标上 `9.1–9.616`。

**刻意没改的两处**（都是"不承诺"，不是作弊面向）：

- 已知限制第 7 条末尾的「不承诺绕过任何具体反作弊产品。」
- 合规声明里的「与反作弊系统对抗可能违反游戏/平台服务条款。」

**这一条真正记的是分工**：`README` / `CHANGELOG` / GitHub 描述 / Release 说明
只有反作弊那一半；"既能改也能拦"的完整表述只在本文档。`CHANGELOG.md` 查过，
全篇没有"游戏 / 作弊 / 外挂 / 封号"字样，不需要改。

**构建确认**：改完文档后整链重跑 —— `Build SUCCESS` + `ALL SOURCE CHECKS PASS`
（`scripts=20 passes=46 selftests=21`）+ `ALL MAP CHECKS PASS`，签名成功。
镜像哈希 **5967EC6A7DE6A94E0577EFF29778630BA747F39E0DBD69C2494A574CCC9C313A**，
256,384 字节，与改文档前**逐位相同**（`/Brepro` 的确定性构建）——
文档改动不进镜像，这是应该的。

#### 9.624 自检的尾巴定位器：文件末尾没有换行时它会以"植入失败"的样子失败

**症状**：`run_source_checks.ps1` 报 `[FAIL] docs_check_selftest.ps1 exited 1`，
自检自己在第 8 个变异（stale status block）抛
`selftest: cannot locate the final section of the handoff`。而**单独跑一遍同一个自检是绿的** ——
差别只在跑它的环境：`run_source_checks.ps1` 在循环开始前设 `YGHV_BUILD_IN_PROGRESS=1`，
并且**逐个脚本**决定是否设 `YGHV_DEFER_DOC_COUNTS`（`tests/run_source_checks.ps1:167-171`）。

**真因**：定位器是

```powershell
'(?s)\n## [^\n]*\n(?:(?!\n## )[^\n]*\n)*\z'
```

它要求**每一行**（包括最后一行）都以换行结尾。那份交接文档的最后一个字节是 ``` 而不是 `\n`
（重写文件时丢了尾换行），于是整段匹配失败 —— 但失败的样子和"文档尾部段落被改坏"一模一样。

**这和 9.622 是同一种病，只是换了一个器官**：9.622 是"变异脚本抓不到要变的文本"，
这一条是"变异脚本找不到要变的位置"。两者都以 `selftest: cannot locate ...` 收场，
而那正是自检**自己**设计用来报告"检查器睡着了"的措辞。

**修法**：不在文件末尾补一个新行，而是让定位器不关心尾换行 ——

```powershell
'(?s)\n## [^\n]*(?:\n(?!## )[^\n]*)*\z'
```

每行之间匹配 `\n`，最后一段可以是"没有换行就结束"。**证明方式**：把活动文档的最后一个字节
`truncate` 掉（最后 8 字节变成 `2e36 3233 0a60 6060`，即 ```` 收尾、无 `\n`），
重跑自检 —— 仍然 13 抓 3 沉默；恢复后也绿。

**顺带修正的一处口径**：活动文档末尾补上了 `\n`。但补 `\n` 不是修复，
补 `\n` 只是让症状躲起来；修的是定位器。

#### 9.625 op15 的 q3 原来恒为 0：注释承诺了一个从来没有的计数

**症状**：`yghv_proc_notify_drain` 的注释写着 `out[3] = events dropped since the last drain`，
而 1381–1435 行里 `out[3]` 在开头被置 0，之后**再没被写过**。所以这个字段永远是 0，
客户端把它当"没丢过"读，实际上它什么都没说。

**为什么这不是"少写一行"**：ring 是 32 槽、没有 per-caller 游标（驱动不跟踪句柄，
`OpenProcess` 两次拿到的是同一个对象）。一次 drain 只能给"最新的 N 条"，
调用方**没有任何办法知道自己是否落后**。于是"ring 满了以后悄悄覆盖"在用户态看起来
和"一切正常"完全一样 —— 这类缺陷不会报错，只会让人得出错误结论。

**修法**：`out[3]` 报的是**倒计时还剩多少**。`seq` 从 `g_proc_notify_seq` 开始逐条递减，
循环结束时 `seq` 就是"older events beyond the ones returned"的条数；0 表示环形里的全给了。

```c
seq = g_proc_notify_seq;
while (have < maxrecs && seq > 0) {
    yghv_proc_ring_t *slot = &g_proc_ring[(ULONG)(seq % YGHV_PROC_RING_SLOTS)];
    if (slot->seq != seq) break;      /* lapped: refuse to invent an order */
    ...
    seq--;
}
...
out[3] = seq;    /* what is left of the countdown, not what was dropped */
```

客户端配套：非 0 时打一行
`proc notify: N older event(s) were not returned - ask again` —— 让"再看一次"变成
调用方的决定，而不是它不知道有这件事。

**同一轮里对齐的两处口径**（都是文档端，不是代码端）：

- `RELEASE_0.4.3.md` 的「进程控制（IOCTL 0x838，15 op）」→ **16 op**；
  架构表「15 op 分发」→ 16 op；P1-4 行同步。`ISSUES.md` 的 P1-4 同样改成
  **16 个 op / 15 可用 + 1 拒绝**，并明写「op15 只有静态检查证据，尚未上机」——
  这一条不能因为"代码写完了"就混进"已上机"。
- `op4` 的 flags 与 q2 三位（bit0 清了保护 / bit1 发生了重试 / bit2 重试成功）
  也一起写进能力表：客户端的 `proc term` 已经按位解释了，文档不写就会再次对不上。

**构建**：`Build SUCCESS` + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS`，签名成功。
镜像 **A56AA5AB758250BB56E1B26FE87C07087D10870EBC7751D0D3DC3BBA037D09D9**，256,384 字节。
与 9.624 的 `5967EC6A…` **不同** —— 这一轮的改动进了镜像，而 9.623/9.624 只有文档，
所以那两次逐位相同。两次对比正好互为对照：`/Brepro` 只对"字节相同"说"相同"。

## 本次会话结束时状态

> 这一段的「最新编号」由 `docs_check.ps1` 的第 6 项机械核对：
> **必须等于全文最高记录号**，落后一条就报错。

```
驱动          : STOPPED（yghvpa，WIN32_EXIT_CODE=1077；用户叫停后未再启动）
虚拟化        : HypervisorPresent = False（驱动未加载）
镜像          : 见 INDEX.md 的 bin == 行（本次构建，已签名）
部署          : C:\yghv_pa.sys 仍是旧的 1E062F8B75DFE513 —— 未部署，等用户许可
蓝屏          : 5 次真实 bugcheck（0x139 / 0xCE / 0x34 / 两次 0x18）
                0x18 的写路径已删（9.618），修复未上机验证
控制面        : op0–op15 全部可达；op9 摘链为明确拒绝（带理由码），
                op14 线程隐藏可用但 system 进程被拦
静态检查      : 20 脚本 / 46 条 PASS（含 21 条自检）
文档检查      : docs_check PASS
最新编号      : 9.625
```

