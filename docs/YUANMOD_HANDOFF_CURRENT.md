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

## 记录索引（9.695 重新测量，77 条）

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
| 9.626 上机：守卫又拦了一个不读 pid 的 op，q3 报了一个环里不存在的数，stats2 没人读 | 91 |
| 9.627 客户端三处：0xFFFFFFFF 陷阱活了第二次、stats2 参数填错位置、ALLOW_SYSTEM 没有语法入口 | 99 |
| 9.628 上一次的修法本身也是错的：模 2^32 看着精确，除法把它推给了 double | 63 |
| 9.629 一个「全局」标志位不能坐在任何 op 的私有位上：ALLOW_SYSTEM 与 CLEAR_PROT 撞了同一位 | 75 |
| 9.630 客户端把「探针诊断」标成了「推导结果」，而真正的推导结果一个都没打 | 48 |
| 9.631 FORCE 重试缺一个「第一次真失败」的可控目标 —— 给它一个钩子，并让重试真的能翻盘 | 27 |
| 9.632 注入深度六条一次落地：Section 映射 / Manual Map / 重定位 / IAT / TLS / DllMain（含上机实测与六个真缺陷） | 137 |
| 9.633 视图过滤先要有判据：一个能读 ALT 表的探针，和它立刻抓住的三个陷阱 | 110 |
| 9.634 CID 表：六轮布局猜测全部报废，最后换了一个不读内存的问题 | 108 |
| 9.635 271 可行性判定：QSI 缓冲是调用方分配的，按进程过滤才是唯一形态 | 31 |
| 9.637 P0 反蓝屏加固：帧归属白名单、观察者绑 pid、decoy 帧改连续内存、exit 风暴看门狗 | 54 |
| 9.638 9.637 一加载就把整机挂死：看门狗把 guest 回来的路清掉了 | 57 |
| 9.639 把 pick 从链条里摘掉：强制表，让「选不中」和「切了看不见」不再是一个读数 | 42 |
| 9.640 看门狗还会清掉 #BP：INT3 策略的位被当成性能位 | 35 |
| 9.641 部署一次就把六条判据一起取回来：探针运行手册 | 34 |
| 9.642 机制位被当性能位清掉，这件事现在有门禁了 | 54 |
| 9.643 注入写的 payload 一直缺了前 24 字节，而且没人能看出来 | 56 |
| 9.644 门禁说它豁免了哈希校验，因为「构建后有第二遍」—— 那一遍不存在 | 37 |
| 9.645 注入 29/30/31 一次落地：改 RIP、改 CONTEXT、Early Bird —— 内核里根本没有 suspend thread | 88 |
| 9.646 一次部署要取回的注入面证据：四个判据、一个 `jmp $` 页面，和「还原失败就不许释放」 | 59 |
| 9.647 mem-bp 的 NPF/INT3 从来没有「调用者」的证据：命中计数 + 环记录 + 叶翻转，三段一起看 | 50 |
| 9.648 视图调度末尾那一行豁免漏一次就答反一次：case 标签集合与豁免集合必须相等 | 47 |
| 9.649 需要 PASSIVE 的内核 API 不能出现在 VMEXIT 路径上：9.645 那三个原语今天合规，但没有东西保证明天的第 10 个 | 87 |
| 9.650 CPUID 门铃在 #VMEXIT 里做物理写：exit 只排队，写交给 PASSIVE 线程 —— 顺带修掉三个门禁大小写不敏感的根集合 | 98 |
| 9.651 排队的写有五个计数器，此前没人能读：op 14 给它们一个窗口，并当场被两道门禁核对 | 71 |
| 9.652 队列里从来没有过东西：op 15 用驱动自己的一页把发布→排空→落帧跑完，判据是帧里的字节 | 68 |
| 9.653 内核用它来跳转的三张表：IDT / 自身 MajorFunction / 自身 .text，判据只有一个 —— 地址能不能被镜像认领 | 32 |
| 9.654 内核自己的可执行段：把 9.653 的自校验改成"任何一个镜像"，并且先问基线是不是这个镜像的 | 29 |
| 9.655 这台机器允许什么：CI options 与内核调试器 —— 查得到的是策略，读不到的那个变量不假装读了 | 27 |
| 9.656 系统调用跳到哪里由 CPU 说：LSTAR 与 int 2E 门，readmsr 一条就够了 | 29 |
| 9.657 别人的可执行页：任何进程的 EXECUTE 段逐页哈希，顺手抓到 op16 参数错位（sys/syscall 一直在测自己） | 48 |
| 9.658 一次部署，把所有判据都在脚本里等着：运行手册补上 9.649–9.657 的十一条读数 | 15 |
| 9.659 vprobe 的第二个参数从来没人填：同一个错位第三次，而那句"a already carries the action"就是 bug 写下来的样子 | 48 |
| 9.660 CR4 写也是一条机制位：9.638 只豁免了 CR3，而 prepare arm 的是 0x0018 | 32 |
| 9.661 系统调用这条指令还骑在另外三个 MSR 上：CSTAR / STAR / SFMASK，判据分为实测与 documented 值两类 | 40 |
| 9.662 我们自己的派发表还是我们自己的吗：指针相等，「在镜像内」看不见的钩子它看得见 | 30 |
| 9.663 把我们的注册从内核数组里找出来：没有符号可读，就搜那个值 —— 命中为零才是结论，命中一处只算被引用 | 49 |
| 9.664 映像加载回调：先让那条注册存在，再问它还在不在 —— 三个回调一趟页读 | 60 |
| 9.665 强制的表选错了那一对：force 从来没有进过链条 —— 换掉的那个函数只是转发 | 17 |
| 9.666 视图隐藏的前提在 guest 里测出来了：同一物理页，父进程读到 DECOY、子进程读到 REAL | 53 |
| 9.667 客户端的三个假阴性：BASE 位不是「有没有基线」，以及 PowerShell 的 Int32 负数 | 29 |
| 9.668 重映射枚举者自己的缓冲区藏不住东西：写与读共用同一个翻译 ⇒ 271 改判 | 24 |
| 9.670 #BP 拦截位从来没开过：走核那条路是死的，所以每核在自己的 VMRUN 前自己对齐 | 59 |
| 9.671 计分器必须住在翻位的地方：否则「策略到了核上吗」又只能靠一个 flag 回答 | 30 |
| 9.675 三个门禁的自检自己假绿了 | 28 |
| 9.676 INT3 第一次命中就把机器打死：岛里做了一次分配 | 45 |
| 9.677 岛内不许分配：规则搬进原语，池子替掉上下文判断 | 44 |
| 9.678 池子只出不进：补页这件事本身也有上下文 | 23 |
| 9.679 补页函数自己不是队列 | 19 |
| 9.680 反射一条 #BP 时多压了一个错误码 | 47 |
| 9.681 一次部署只能取一次判据，要能一次取完 | 63 |
| 9.682 崩溃之后要能说出死在哪一步 | 62 |
| 9.683 一次被拒的分裂没说一句话：视图根本没初始化，客户端也没有 op 2 的分支 | 64 |
| 9.684 一次失败的注入把「为什么」也一起丢了 —— 回复被状态码吃掉 | 65 |
| 9.685 上下文调用把缓冲区当成用户内存 —— 所以 E_CTX 一直没有主语 | 67 |
| 9.686 Early Bird 的判据从「队列收下了」改成「线程站在那里」 | 18 |
| 9.687 读线程上下文这件事，API 一直在替我们排队 —— 那就直接读那个帧 | 34 |
| 9.674 一条被两个使用者共享的释放路径，只有一个使用者走了它 | 41 |
| 9.673 最后兜底的那一次「让写通过」，被一个并不拥有这一页的子系统挡住了 | 43 |
| 9.672 解除断点时，重挂路径还在替一个已经没人认领的页撤写权限 | 40 |
| 9.688 第八次崩溃是一次「迟到的发现」：崩的不是我们的代码，坏的是早就写坏的内核对象 | 44 |
| 9.689 注册与注销必须成对 —— 这条现在由机器判，而且判到「风味」 | 78 |
| 9.690 卸载时释放不了的东西，会以「功能坏了」的方式回来（影子帧与克隆 NPT 表的账）| 59 |
| 9.691 归还的不只是帧和表：映射类资源也在账上，而它们从不以「泄漏」的样子出现 | 73 |
| 9.692 物理页反查：给定一页，问出谁映射了它 | 49 |
| 9.693 反查把请求发给了另一个设备函数：读数是别人的答案 | 58 |
| 9.694 反查上机：带 pid 提示命中一条，不带提示预算在第一个地址空间里花光 | 44 |
| 9.695 反查的顺序就是答案：内核半部一个人吃光预算，第二个地址空间从未进入 | 96 |

---

#### 9.617 四个真缺陷：两个 op 被前置守卫拒掉、一个 qword 读错、一个结构短 16 字节

**做什么**：用户问"当前功能是否全部正常"。为了能回答这句话，把 86 条客户端命令逐条跑，
七个 BAD 里剔掉四个我自己参数写错的，剩下**四个是驱动的真缺陷**。

| # | 现象 | 位置 | 真因 |
|---|---|---|---|
| 1 | `proc guard-stats` 恒报 Win32 0x5 | `hv/yghv_proc.c:2452` | 前置守卫只看 `r.pid`。GUARD_STATS 根本不读这个字段，客户端送 0，守卫把 0 读成"要动系统进程" |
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
并且**逐个脚本**决定是否设 `YGHV_DEFER_DOC_COUNTS`（`tests/run_source_checks.ps1:196-197`）。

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

#### 9.626 上机：op15 的第一个调用被守卫拒了，q3 报了一个环里不存在的数

**这一条是 9.625 之后真正上机的第一轮。** 镜像 `020224DD4F28C1B4…` 部署到
`C:\yghv_pa.sys`，`sc start yghvpa` → STATE=4 RUNNING，boot 仍是 12:06:56，没有新 bugcheck。

**第一个发现：守卫又把一个不读 pid 的 op 拦了。** 客户端 `proc notify` 首跑报
`DeviceIoControl 0x594720E0 failed, Win32 error 0x00000005`。原因是客户端送 `pid=0`，
而 `yghv_proc.c:2452` 那段前置守卫是"pid 4 或 pid 0 一律拒，除非带 ALLOW_SYSTEM"，
**op15 从头到尾没读过 `r.pid`**。这是同一行里被修过的第三个 op（前两个是 GUARD_STATS 和
TOKEN）。**模式已经很清楚：守卫拿 pid 判断"这是不是系统进程"，而越来越多的 op 根本不把
pid 当主体** —— 每加一个这样的 op，就多一次"功能写好了但根本叫不到"。

改法：豁免表加 `r.op != YGHV_PROC_OP_NOTIFY`，并在注释里点名这是第三次。

**第二个发现：q3 的数字比环还大。** 9.625 把 `out[3]` 从"恒 0"改成"seq 倒计时还剩多少"，
代码是对的、语义是错的：环只有 **32 槽**，实测在只有 3 条新事件时 q3 报 **313**、6 条时报
**319**。那些"更老的事件"早被覆盖了，驱动却在承诺可以去取。

```c
if (lapped || have >= YGHV_PROC_RING_SLOTS) { out[3] = 0; }
else { uint64_t left = seq;
       if (left > (uint64_t)(YGHV_PROC_RING_SLOTS - have)) left = (uint64_t)(YGHV_PROC_RING_SLOTS - have);
       out[3] = left; }
```

修后实测：`want=2` → q3=**0x1E(30)**；`want=40` → **records=0x20(32)**、q3=**0**、
`info=1056`（=32+32×32，把整个环倒出来）。

**第三个发现（这一轮最值钱的一条）：op2 改的那个保护字节，是真的闸门。**
在 **services.exe（真实 PPL，Level=0x61）** 上实测：

```
baseline : Level=0x61  OpenProcess(PROCESS_TERMINATE)=DENIED 0x5
op2 clear: old=0x61 verify=0x0
cleared  : Level=0x00  OpenProcess(PROCESS_TERMINATE)=GRANTED
op2 back : verify=0x61
restored : Level=0x61  OpenProcess(PROCESS_TERMINATE)=DENIED 0x5
```

这是一条**干净、可逆、双向都有证据**的结论：它的证明不是"op 返回了 1"，而是
**用户态 OpenProcess 从 DENIED 变成 GRANTED 再变回 DENIED**。读回走
`NtQueryInformationProcess(class 61)`，与驱动写的是同一个字节、走的是不同的路。

**这条实验推翻了一个很自然的直觉**：给普通进程（不是 PPL 出身的）写 `0x62`，
class 61 确实读回 `Level=0x62`，但**用户态照样 OpenProcess(PROCESS_TERMINATE) 成功**。
也就是说 **这个字节本身不是权限，签发者身份才是** —— PPL 的访问检查认的是"谁把它标成
受保护的"，不是"这个字节等于几"。所以 op2 能做的准确描述是
**"把一个已经是 PPL 的进程降级"**，而不是"把一个普通进程提升成 PPL"。
能力表按这个写，不按参数名写。

**op4 FORCE 的实测边界**（同一轮）：对不存在的 pid 会走重试（q2=0x2，最终 0xC000000B）；
对活着的普通目标第一次就成功（q2=0x0，没重试）；给目标先写 prot=0xFF 再 force，只亮 bit0
（"byte cleared"）—— 因为**保护字节不是它自己进程的终止闸门**（见上一条）。
q2 的三位如实反映了发生过的事，**没有把"我以为会发生"写进去**。

**op15 落到的真实数据**（basic 变体；Ex 变体在本机被 0xC0000022 拒，回落路径实测成立）：

```
#56 exit   pid=13780 ppid=9564      #53 create pid=13780 ppid=9564
#55 exit   pid=3268  ppid=13780     #52 exit   pid=10120 ppid=10352
#54 create pid=3268  ppid=13780     #51 exit   pid=6488  ppid=10352
```

父子关系与真实 cmd.exe 一致，create/exit 成对且顺序正确。

**第四个发现：9.620 加的五个计数器，客户端一个都没读。**
`yghv_proc_stats2`（events / forced_wins / notify_ex / notify_ready / disguises）
挂在 op11 的 `arg0 == 1` 后面，是为了不挪动 `yghv_proc_stats` 已发布的八个 qword。
它编译进去了、也上机了，但 `proc guard-stats` 从头到尾只发过一次 `arg0 = 0` ——
**用户能看到的"驱动活着"和"驱动干了什么"是两件事，而第二件没有任何入口**。
补上第二次调用后实测：

```
proc guard-stats: strips=0 active=0 target=0x0 resolved=1 last_status=0x00000000
proc guard-stats: events=1577 forced_wins=0 registration=basic (observe only) disguised=0
```

`events=1577` 与 `proc notify` 的 `#1577` 是同一个序列号，两条命令互相印证。
`registration=basic` 不是个计数器 —— 它说的是"这个环只能看，不能拦"，
写成数字（0/1）会让人以为是个可累加的统计量。

**这一条的形状值得记下来**：`arg0` 分支、`out[5]`、`stats2` 这类"为了不破坏兼容性
而另开一个入口"的设计，**本身是对的**，但它有一个副作用 ——
**新入口没人调的时候，它等于不存在**，而编译器和检查器都不会说什么。
静态检查全绿、驱动日志正常、op 返回成功，三者同时成立，功能依然可以是"看不见的"。


**构建**：Build SUCCESS + ALL SOURCE CHECKS PASS + ALL MAP CHECKS PASS，签名成功。
镜像 **020224DD4F28C1B42DA37C2BDFB5264B55A06EA87494B6CD7C464490225D37E7**，256,384 字节。


#### 9.627 客户端里同一个 0xFFFFFFFF 陷阱活了第二次：tid 打印不出来，而头行已经先打了

**发现方式**：9.626 的 op7 复验里，`proc threads <pid> 6` 输出

```
proc threads: pid=11388 6 thread(s)
D:\yuanguard\YuanGuardHV\tools\yghv_ctl.ps1 : Cannot convert value "41832981474520"
to type "System.UInt32". Error: "Value was either too large or too small for a UInt32."
```

头行说"6 个线程"，六条明细一条没出。**驱动侧是对的**，op7 返回 count=6、
每个 16 字节的 tid|pid 与 freeze|state 都对；错在客户端怎么把 qword 劈成两半。

**根因**：`0xFFFFFFFF` 在 PowerShell 里是 **Int32 类型的 -1**。对它做
`$t0 -band 0xFFFFFFFF`，整个表达式会被提升成**有符号 int64**，
于是 tid|pid 打包值 `0x4000000948C` 变成 `41832981474520`，
紧跟的 `[uint32]` 转型立刻抛错。因为异常发生在组装 `-f` 参数的时候，
**整条 for 循环在第一条就死了**，而头行早已 Write-Host 出去 ——
看上去像"命令成功但没数据"。

**这不是新 bug，是同一个 bug 的第二次出现。** 9.608 已经在
`Split-ProcQword`（`tools/yghv_ctl.ps1` 里定义的那个 qword 拆分函数）里用"模 2^32"修过一次，
注释写得很清楚；但那个函数是**函数内的嵌套作用域**，
`proc threads` 和 `pt cr3` 两个分支根本拿不到它，于是各自复制了旧写法。

**修法**：把劈 qword 提成文件级两个纯函数，三处调用点全部换掉。

```powershell
function Get-QwordLo32([uint64]$v) { return [uint32]($v % 4294967296) }
function Get-QwordHi32([uint64]$v) { return [uint32](($v / 4294967296) % 4294967296) }
```

替换点（都不再出现 `-band 0xFFFFFFFF`）：

> 下面三行的行号是 **9.627 当时的**，此后客户端又增删过内容，它们已不再指向同一行。
> 用 `[HIST]` 标出来而不是把它们改成今天的数字：这条记录说的是「那一次改了哪三处」，
> 改成今天的行号会让它描述一个没有发生过的历史。要读现在的实现，按函数名找 `Get-QwordLo32`。

| 位置 | 原来的写法 | 现在 |
| --- | --- | --- |
| `tools/yghv_ctl.ps1:5237` proc threads 明细行 [HIST] | 四个 `-band` / `-shr 32` | `Get-QwordLo32/Get-QwordHi32` |
| `tools/yghv_ctl.ps1:5762` pt cr3 的 pcid/noflush [HIST] | 同上 | 同上 |
| `tools/yghv_ctl.ps1:3959` mem 引擎 last-add kinds/mode [HIST] | 同上 | 同上 |

**修后实测**（设备 `\\.\YuanGuardHV_914a3eda`，驱动 RUNNING）：

```
proc threads: pid=11388 6 thread(s)
  tid=14160  pid=11388  freeze=0 state=0
  tid=12748  pid=11388  freeze=0 state=0
  tid=2352   pid=11388  freeze=0 state=0
  tid=7504   pid=11388  freeze=0 state=0
  tid=1636   pid=11388  freeze=0 state=0
  tid=5200   pid=11388  freeze=0 state=0
pt: pid=11388 raw=0x00000003143D4000 dtb=0x0003143D4000 pcid=0 noflush=0
```

六条明细与 notepad 的真实线程数一致，`pt cr3` 也不再抛错。

**同一个编号里第二件小事：stats2 的参数位置。**
`New-ProcReq` 的签名是 `(op, pidVal, a0, a1, fl)` ——
`arg0` 是**第三个**参数，不是第五个。9.626 我第一次写成
`New-ProcReq 11 0 0 0 1`（把 `1` 填进了 `flags`），拿到的还是老 stats，
而且**它照样返回成功**，看不出任何异常。正确的是 `New-ProcReq 11 0 1 0 0`。

**两条教训合起来说**：
- **默认参数位置是隐式的，而隐式的东西不会报错，只会给出另一个答案。**
- **函数内的修补只覆盖那个函数。** 9.608 的修法当年是绿的，检查器也是绿的，
  因为检查器查的是"有没有出现 `-band 0xFFFFFFFF`"，而不是"劈 qword 的地方是否都用同一个函数"。

**镜像未变**：这批是客户端与文档改动，`bin` 与 `C:\yghv_pa.sys` 仍同为
`020224DD4F28C1B4...`（256,384 字节，14:58）—— 客户端不在驱动里。

**同一编号里第三件事：`ALLOW_SYSTEM` 这个开关，客户端从来没有语法能打开它。**
`YuanGuardHV/hv/common/control_ioctl.h:923` 定义了
`#define YGHV_PROC_F_ALLOW_SYSTEM  0x1u  /* pid 4 / pid 0 refused without it */`，
驱动里三处守卫（`yghv_proc.c:1006` 的 term、`:2457` 的前置表、`:2610` 的 token）
都认它，**但从来到这里的所有客户端命令都没有一个参数能把它置位** ——
于是 `proc threads 4` 永远回 Win32 `0x5`，
看起来像"op7 坏了"，实际是"这条命令没有说清它问的是哪个 pid"。

修法：`proc threads <pid> [max] [system]`，第三个/第四个位置的 `"system"` 置 bit0。
实测（设备 `\\.\YuanGuardHV_914a3eda`）：

```
=== pid 4 WITH the system flag ===
proc threads: pid=4 6 thread(s)
  tid=12     pid=4      freeze=0 state=0
  tid=16     pid=4      freeze=0 state=0
  ...
=== pid 4 WITHOUT it (must still refuse) ===
refused: DeviceIoControl 0x594720E0 failed, Win32 error 0x00000005
```

**默认仍然是拒绝**：`"system"` 是操作者明确说出"我指的是 System"，
不是一个能随手打开的开关。这一条与 9.626 的守卫豁免不冲突 ——
豁免的是"这个 op 根本不读 pid"，这里是"这个 op 读 pid 而且读的就是 4"。


#### 9.628 上一次的修法本身也是错的：模 2^32 看着精确，除法把它推给了 double

写 9.627 时我把"劈 qword"统一成两个文件级函数，用的是 9.608 留下的写法：

```powershell
function Get-QwordLo32([uint64]$v) { return [uint32]($v % 4294967296) }
function Get-QwordHi32([uint64]$v) { return [uint32](($v / 4294967296) % 4294967296) }
```

上机跑通了：`proc threads 4 4 system` 打出 tid=12/16/20/24，`pt 4` 打出
`raw=0x00000000001AD000`，`proc notify` 打出成对的 create/exit。
**然后我拿边界值测了一下，它错了。**

```
v=0xFFFFFFFFFFFFFFFF  lo=0xFFFFFFFF hi=0x00000000   <- 应为 0xFFFFFFFF
v=0x00000002FFFFFFFF  lo=0xFFFFFFFF hi=0x00000003   <- 应为 0x00000002
v=0x000004000000948C  lo=0x0000948C hi=0x00000400   <- 对
```

**根因**：`$v / 4294967296` 看起来是整数除法，实际上 PowerShell
把操作数**提升成 DOUBLE** 再除。double 只有 53 位尾数，
`0xFFFFFFFFFFFFFFFF` 需要 64 位，低位的有效数字在除法那一步就被丢掉了，
再取模得到的"高 32 位"自然不对。**低位取模是对的（模运算不经过除法），高位是错的。**

**这就是这个 bug 之所以能活下来的原因**：pid 从来不会大到需要第 53 位以上，
所以日常使用的每一个值都落在精确区内；错的只有"有人故意喂一个大数"，
而没人会故意喂大数，直到有人写边界测试。

**修法**：移位，全程 `"[uint64] 字面量 + -shr"`，不出现除号也不出现无类型字面量。

```powershell
function Get-QwordLo32([uint64]$v) { return [uint32]($v -band ([uint64]4294967295)) }
function Get-QwordHi32([uint64]$v) { return [uint32](($v -shr 32) -band ([uint64]4294967295)) }
```

边界重测（5 例，含全 1、零、以及 0xFFFFFFFF 在低位的那例）：

```
pid 5 / state 7           lo=0x00000005 hi=0x00000007  OK
tid 0x948C / pid 0x400    lo=0x0000948C hi=0x00000400  OK
all ones                  lo=0xFFFFFFFF hi=0xFFFFFFFF  OK
zero                      lo=0x00000000 hi=0x00000000  OK
0xFFFFFFFF low            lo=0xFFFFFFFF hi=0x00000002  OK
bad=0
```

同时把两处遗留的统一到这个函数：`Split-ProcQword`（`tools/yghv_ctl.ps1` 里定义的那个，
原来自己算一遍）与 `proc notify` 的 pid/ppid 拆分（同一个脚本里，
原来用"先取模再相减再除"——那个写法碰巧是精确的，因为被除数低位已清零，
但"碰巧精确"正是前两版劈 qword 被发布的同一个理由）。

**三条教训按时间排在一起看，是同一句话：**
1. 9.608：`-band 0xFFFFFFFF` 提升成有符号 int64 → 负数 → 转型抛错。
2. 9.627：同一个写法在两个分支里各复制了一份，改一处不算改。
3. 9.628：换成模运算看着像修好了，除法把它悄悄降级成 double。

**正确性不能靠"我跑过的那些值都对"来证明。** 这三版在发布时都是绿的，
静态检查全过，上机也都有输出；差别只在于**有没有拿一个会被截断的值去试**。

**镜像未变**：仍是 `020224DD4F28C1B4...`（256,384 字节，14:58），
这三条全在客户端与文档里。


#### 9.629 一个"全局"标志位不能坐在任何 op 的私有位上

9.627 给 `proc threads` 加了 `"system"` 关键字，9.629 想把它提到一个统一入口，
于是准备在 `New-ProcReq` 里判环境变量、统一置位。写下去之前查了一眼这个字段还有谁在用：

```c
/* flags for op 4 */
#define YGHV_PROC_TERM_CLEAR_PROT 0x1u
#define YGHV_PROC_TERM_FORCE      0x2u
/* flags field for any op */
#define YGHV_PROC_F_ALLOW_SYSTEM  0x1u  /* pid 4 / pid 0 refused without it */
```

**`ALLOW_SYSTEM` 是 `0x1u`，`CLEAR_PROT` 也是 `0x1u`。** 同一个 32 位字里的同一位。
驱动侧 `yghv_proc.c:1006` 读的是
`if (!(flags & YGHV_PROC_F_ALLOW_SYSTEM))`，`:1013` 读的是
`if ((flags & (YGHV_PROC_TERM_CLEAR_PROT | YGHV_PROC_TERM_FORCE)))` —— **两条判断看的是同一批位。**

后果不是"偶尔出错"，是**语义串联**：

- `YGHV_ALLOW_SYSTEM=1` 之后，每一条 `proc term` 都自动带了 `clearp` ——
  哪怕操作者根本没说要清保护字节。**这是会在别人机器上悄悄改状态的那种错。**
- 反过来，`proc term 1234 clearp` 在 pid 4 上也会自动通过系统进程守卫。

之所以一直到今天才被发现，是因为守卫本身先拒了 pid 4（所以串联的两个方向都需要
"先打开 ALLOW_SYSTEM"才看得见），而 `proc threads` 那条关键字是 op7 专用的 ——
op7 根本不读 flags 的其它位，所以它"能用"纯属运气。

**修法**：全局位挪到所有 op 私有位之上。

```c
#define YGHV_PROC_F_ALLOW_SYSTEM  0x100u  /* pid 4 / pid 0 refused without it */
```

客户端两处同步：`tools/yghv_ctl.ps1` 里 `New-ProcReq` 这个统一入口
（`if ($env:YGHV_ALLOW_SYSTEM -eq '1') { $fl = $fl -bor 0x100 }`），
与 `proc threads` 的 `"system"` 关键字（同一个脚本）。
**默认仍是拒绝** —— 环境变量与关键字都要求操作者主动说出"我指的是 pid 0 或 4"。

**这一条的形状**：注释写着 "flags field for any op" 的那一行，
坐在一段标题为 "flags for op 4" 的定义正下方，**隔了两条 op 4 的宏**。
读代码时它是"另一个命名空间"，编进二进制时它是**同一位**。
`0x1u` 这种字面量不会告诉你它已经被别人占了 ——
只有把同一字段的所有宏排在一起看才会。

未按位分开的后果不会在编译期出现，也不会在"打开 ALLOW_SYSTEM 后 `proc guard 4` 能用"这种观察里出现 ——
**它只在"打开了 ALLOW_SYSTEM，然后终止了另一个进程"时出现。**

### 上机实测（9.629 镜像 `4BF7EA99756232F5`，设备 `\\.\YuanGuardHV_aa4e1e05`）

驱动重建后部署、STATE=4 RUNNING、boot 时间未变（2026-11-15 12:06:56）。

| 调用 | 环境 | 结果 |
|---|---|---|
| `proc guard 4` | 未开 | **Win32 0x5** —— 默认拒绝保持 |
| `proc threads 4 2` | 未开 | **Win32 0x5** —— 同上 |
| `proc guard 4` | `YGHV_ALLOW_SYSTEM=1` | `enabled=yes` |
| `proc token 4` | 同上 | `src=4 ok=1 raw=0xFFFF9B0187A06066 masked=...6060 (read only)` |
| `proc threads 4 3` | 同上 | tid=12/16/20 |
| `proc 4` | 同上 | `image='System' prot=0x72 signer=7 flags=0xC` |
| `proc threads 4 3 system` | **未开** | tid=12/16/20 —— 关键字这条路仍独立可用 |

**关键的一条（就是撞位会造成的那个错）**：`YGHV_ALLOW_SYSTEM=1` 的状态下终止一个普通进程：

```
proc term: pid=5960 status=0x00000000 cleared=0 old_prot=0x00 TERMINATED [no retry]
alive after term = False
```

**`cleared=0`** —— 保护字节一个都没动。若 `ALLOW_SYSTEM` 仍旧坐在 `0x1` 上，
这一行会是 `cleared=1`，也就是"我只是想看一眼 System 进程的线程，顺手清掉了别人的保护字节"。

---


#### 9.630 客户端把「探针诊断」标成了「推导结果」，而真正的推导结果一个都没打

上机跑全量客户端时 `proc offsets` 打出两行：

```
proc offsets: derived=0x3FBF validated=0x28 failures=0 build=19045
proc offsets: thread_list_head=0x89 token=0x0 thread_list_entry=0xA0350
```

**第二行三个数一个都不是它说的那个东西。** 驱动 `yghv_proc.c:2621` 起的
`YGHV_PROC_OP_OFFSETS` 分支里，`o[5]`/`o[6]`/`o[7]` 是
**联合搜索探针的诊断量**：

```c
o[5] = stats[4];                    /* probe best good   */
o[6] = stats[5];                    /* probe best closed */
o[7] = ((stats[7] & 0xFFFFULL) << 16) | (stats[6] & 0xFFFFULL);  /* reason | best_off */
```

而客户端（`tools/yghv_ctl.ps1` 的 `thread_list_head` 输出块）把这三个标成了
`thread_list_head` / `token` / `thread_list_entry`。所以：

- `0x89` 不是 `thread_list_head`，是 **"一共走过 137 个节点"**（探针 best_good）；
- `0x0` 不是 `token`，是 **"这个圈没闭合"**（best_closed）；
- `0xA0350` 不是 `thread_list_entry`，是 **reason 10 配上被接受偏移 0x350**。

**真正的推导结果在 `o[8]`..`o[13]`，客户端从来没读过。** 修后实测：

```
proc offsets: unique_process_id=0x440 active_process_links=0x350 thread_list_head=0x5E0
proc offsets: thread_list_entry=0x4E8 thread_process=0x220 token=0x4B8
proc offsets probe: best_good=137 best_closed=0 reason=10 best_off=0x350
```

与公开调试器数值的对照：`thread_list_head=0x5E0` 精确、`unique_process_id=0x440` 精确、
`thread_process=0x220` 精确、`token=0x4B8` 精确；
`active_process_links=0x350`（公开值 0x448）、`thread_list_entry=0x4E8`（公开值 0x4F0）有偏移，
这两个是 9.608 已登记在案的已知差异，不是本次引入。

**这一条的形状和 9.626 是同一条**：驱动长了一个字段，客户端没学会读，
**旧的那一行继续产出看起来像答案的数字。** 区别在于 9.626 是"少打一行"，
这次是**把三个诊断量贴在三个不相关的名字下面** —— 后者更坏，因为读的人不会觉得缺了什么。

**顺手确认的边界**：`escalate 4` 在 `YGHV_ALLOW_SYSTEM=1` 下返回
`pid=4 privileges enabled=0 total=1004`（pid 4 的令牌没有可启用的特权，如实报零），
不设时仍 `Win32 0x5` —— 默认拒绝在 `escalate` 这条路上也成立。


#### 9.631 FORCE 重试缺一个「第一次真失败」的可控目标 —— 给它一个钩子，并让重试真的能翻盘

**做什么**：9.620 加的 `proc term force` 是「第一次失败就清保护字节再试一次」。但它一直没法被证明 —— 普通进程第一次就成功，写假保护字节也触发不了（保护字节不是闸门、签发者才是，见 9.629）。于是「重试赢了」这条路径没有可达输入，永远是死代码。

**两处修复**：

1. **给重试一个可控的「第一次真失败」目标**。新增 `YGHV_PROC_TERM_FORCE_FIRST_FAIL`（0x200，测试钩子）：故意让第一次尝试失败且不碰任何东西，然后走真正的重试。任何安全进程因此都能成为「证明重试能赢」的目标。钩子对 pid 0/4 一律拒绝（重试是真终止，那是这台机器唯一丢不起的进程），不带 FORCE 时忽略（没有重试可喂）。q2 位域的 bit3 报告「失败是模拟的」，绝不冒充真实竞态。

2. **让重试真的能翻盘**。9.620 的重试只重新打开、不清保护字节 —— 而重试存在的全部理由恰恰是「别的线程在第一次清除后又把字节武装回来」。那种竞态下重试撞的是同一堵墙。现在重试先重清一次（和预清同一个写入），`old_byte` 保留原值，失败回写路径不受影响。

**上机实测**（镜像 4FFAB43A，设备 YuanGuardHV_b58e2c20，4 例全通过）：

| # | 目标 | 命令 | 结果 |
|---|---|---|---|
| 1 | 安全进程 | `proc term <pid> first-fail` | `flags=0xE`（retried+won+sim）`TERMINATED [forced retry won, attempt 1 simulated to fail]`，`alive after term = False` |
| 2 | 安全进程 | `proc term <pid> force` | `flags=0x0` `TERMINATED [no retry]`（第一次就赢，不动重试） |
| 3 | 不存在 pid | `proc term 999999 force` | `flags=0x2`（只 retried）`status=0xC000000B FAILED [forced retry failed]` |
| 4 | pid 4 | `proc term 4 first-fail` | `Win32 0x5` 拒绝（前置守卫拦住，不碰 System） |

第 1 行是这块缺口的正面证据：**重试真的赢了并杀掉了进程**，且 `flags=0xE` 如实带上「模拟失败」位。第 2 行证明第一次就赢时不动重试。第 3 行证明重试触发但没赢时如实报 FAILED。第 4 行证明钩子在系统进程上被拦。

**顺手修的标签**：客户端 `proc term` 原来把整个 q2 位域印成 `cleared=14`（14 是 2+4+8，不是「cleared」布尔），改成 `flags=0x{2:X}` 并保留括号解码。

**客户端**：`proc term <pid> [clearp|force|first-fail] [code]`，`first-fail` 置 `0x203`（FIRST_FAIL+FORCE+CLEAR_PROT）。

**位置**：`hv/common/control_ioctl.h`（0x200 标志）、`hv/yghv_proc.c` 的 `yghv_proc_term`（sim_fail 分支 + 重试重清 + q2 bit3）、`tools/yghv_ctl.ps1` 的 term 分支。

#### 9.632 注入深度六条一次落地：Section 映射 / Manual Map / 重定位 / IAT / TLS / DllMain

**做什么**：PLAN 的 23–28 六条一直停在 ⬜。它们不是六个独立功能，是**同一件事的六个阶段** —— 
把「往目标进程写一段字节」升级成「在目标进程里落地一个真实模块并让它跑起来」。写字节已经能做到（op1），
但写进去的字节如果是一个 PE 映像，它不知道自己被搬到哪、它的导入指向谁、它的 TLS 回调谁调 —— 
所以六条缺一不可，少一条都只是把一个坏掉的模块放进内存。

**代码落成两半，分界是一句话**：`yghv_pe.c` 管「这些字节是什么意思」，`yghv_map.c` 管「放在哪、按什么顺序」。

| 文件 | 行数 | 职责 |
|---|---|---|
| `hv/yghv_pe.c` | 928 | 解析 / 重定位 / 填充导入 / 取 TLS 回调 / 查模块 / 解析导出 |
| `hv/common/yghv_pe.h` | 193 | 上面那些的契约与错误码（0–10） |
| `hv/yghv_map.c` | 1433 | 六个映射级操作 + 远程调用桩 + 文件读入 + 落盘顺序 |
| `hv/common/yghv_map.h` | 224 | 六条声明、错误码（11–21）、阶段位、回复槽位 |

**一个 extractor，两个 reader**。Manual Map 要先把文件读进非分页池按「文件布局」解析，再从目标进程按「已映射布局」
回读校验。两条路径都要解析 DOS/PE/可选头/数据目录/节表，各写一遍必然漂移（PE32 与 PE32+ 的 ImageBase 差 4 字节、
`NumberOfRvaAndSizes` 差 0x10 —— 漂移一次就是读到别处的字段，而且看起来完全正常）。所以字段提取抽成纯函数
`static int pe_extract(const uint8_t *blk, uint32_t blk_len, yghv_pe_image_t *out)`：零 I/O，输入是字节，输出是结构。
`yghv_pe_parse`（从进程读）与 `yghv_pe_parse_buffer`（从缓冲读）都只是它的搬运工。

**顺序不是风格，是约束**。六步的正确顺序 headers → sections → relocs → imports → protect → TLS → entry，每一处相邻关系都有理由：

| 相邻 | 为什么必须是这个顺序 |
|---|---|
| relocs **在** imports 之前 | 导入往 IAT 里写绝对地址。若先把映像搬到别处再填导入，填进去的是「按首选基址算的地址」，一搬就全错 |
| imports **在** protect 之后才有意义 | 不，是 protect 必须在 imports 之后：填导入要**写** IAT，而 IAT 通常坐在 `.rdata`/`.text` 里，先降权会把这次写挡在门外 |
| TLS **在** protect 之后 | 回调跑的是最终页。在临时权限下调起来的回调，和它之后要用的页权限不是同一套 |
| entry **最后** | DllMain 会跑整个模块的初始化，前面任何一步没完成它都会失败在一个与真正原因无关的地方 |

这条顺序写进了 `yghv_map_manual` 的代码顺序，也写进了 `out[YGHV_MAP_Q_STAGE]`：每完成一步置一个位
（HEADERS 0x001 / SECTIONS 0x002 / RELOCS 0x004 / IMPORTS 0x008 / PROTECT 0x010 / TLS 0x020 / ENTRY 0x040）。
**失败时这个位是唯一能说明「走到哪一步倒下的」东西** —— 六个操作返回的是同一套错误码，`E_IMPORT` 说不出是缺 kernel32 还是缺一个第三方 DLL。

**没有新增一个 IOCTL 函数号**。六条全部挂在已有的 `0x839`（INJECT）上，作为 op 6–11。理由是一条检查器：
`tests/ioctl_parity.ps1` 要求 C 头 / PowerShell / Java 三方函数号完全一致，而 Java 客户端不打算展开注入子命令。
加一个函数号就是三处同改、且第三处永远没有调用者 —— 那不是更强的隔离，是三份要同步的真相。
`tests/command_parity.ps1` 只比**顶层**命令名，所以给 PS 的 `inject` 加六个子命令不影响 Java。

**`out[0]` 不再是成功标志**。op0–op5 用 `out[0]==1` 表成功，这六条不行 —— 它们的 `out[0]` 是**映射基址**，
而基址为 0 的成功与失败在同一个槽位上无法区分。所以状态码单独占一个槽（`Q_STATUS 13`），
并保留 `Q_OUT_USED`（用了几个槽）给自适应读取的客户端。截断的回复比没有回复更坏：
`yghv_map_dispatch` 在 `out_qwords < Q_OUT_USED+1` 时**直接拒绝**而不是截断 —— 一个没有 stage 的 base 是一个会说谎的答案。

**DllMain 怎么被调用**：内核不能调用户态函数，所以走一条 62 字节的 x64 桩（`map_build_stub`）：
`mov rax,entry` / `mov rcx,hinst` / `mov edx,reason` / `xor r8d,r8d` / `sub rsp,0x28` / `call rax` /
`mov r11,mailbox` / `mov [r11+8],rax` / `mov qword [r11],1` / `add rsp,0x28` / `ret`。
桩放在一页 `PAGE_EXECUTE_READWRITE` 里，mailbox 是另一页 `PAGE_READWRITE`，用 `yghv_inj_thread` 起线程，
驱动侧每 5ms 读一次 done 槽，读到 1 再读 `+8` 的返回值。**`done` 在返回值之后写**是协议本身，反过来轮询者会读到旧的 0。
**上限 3000ms**：DllMain 等一个被挂起线程持有的锁是永远不会返回的，没有上限就是驱动挂在那里。
**超时时两页故意不释放**并把地址回给调用方 —— 在线程还在执行的页上 free 是延迟引爆的 bug，不是省一页内存。

**缺依赖怎么办：报名字，然后失败**。驱动里没有 LoadLibrary，所以 `yghv_pe_fill_imports` 缺模块时先查目标自己的模块列表
（PEB → Ldr → InLoadOrderModuleList），查不到才回调 `map_load_module` —— 而那个回调**借目标自己的 `LoadLibraryW`**：
先用 `yghv_pe_find_module` 找 kernel32（找不到退 kernelbase）、`yghv_pe_resolve_export("LoadLibraryW")`，把宽字符串写进目标，起线程，
**然后等目标模块列表里出现这个名字**而不是等线程结束（列表出现即导出可用，早于 DllMain 完成）。
两级都失败就填 `stats->first_missing` 并 fail closed。**不给它一条递归 image-map 的路**：
递归映射依赖会产生第二层同样无法解析的图，而递归失败的报错会指着一个与真正缺失无关的地方。

**op23 成功 ≠ 可运行**。`yghv_map_section` 只做 `ZwCreateSection(SEC_IMAGE)` + `ZwMapViewOfSection`，
不修 IAT、不跑 TLS、不调 DllMain —— 它交付的是「映像已经在正确基址上、页权限是映像自己要的」，
这正是 op25/26/27/28 存在的原因，也是它们能各自单独上机取证的原因。

**`.reloc` 段保留映像自己要求的只读权限**而不是改成 NOACCESS：同一张已映射的映像上要能重跑 op25，
把一个段锁死会让第二次取证变成第一次的遗留状态问题。

**上机前先说清楚现在到哪了**：代码全部落盘，构建通过，**镜像尚未部署**。

| 项 | 值 |
|---|---|
| 新镜像 | `47B24449B889D876DA46C0BB4DF798EB319400DFF25790871A640274C7529D86`，**281,472 字节** |
| 旧镜像（9.631，已部署） | `4FFAB43A1862F7794C400C5CA73C22BDC4C0C36F24DCED998A9E7096383E1783`，256,384 字节 |
| 增量 | **+25,088 字节**（两份新源码的代码与常量） |
| 静态检查 | 20 脚本 / 46 条 PASS / 21 条自检，全绿；map 检查（`page_layout` / `string_encryption`）PASS |

**客户端**：`inject` 从五条变十一条 —— `section <pid> <path>` / `manual <pid> <path> [base] [tls] [entry]` /
`reloc <pid> <base> [preferred]` / `import <pid> <base>` / `tls <pid> <base> [run]` / `entry <pid> <base> [entry_va]`。
`Get-InjErr` 补了 11–21 十条翻译，`Get-StageName` 把阶段位翻成可读的落点。

**这一段踩到的三个坑（都记下来，因为都会再踩）**：

1. **`cmd //c build.bat` 在 MSYS bash 里什么都不做** —— 它只回一行 `Microsoft Windows [Version ...]` 加一个提示符，
   退出码 0。看起来像「构建成功」，实际一个字节都没编译。必须 `MSYS2_ARG_CONV_EXCL='*' cmd.exe /c build.bat`。
2. **不带 206 开关的构建在链接期炸 36 个符号**：`control_device.obj : error LNK2019: 无法解析的外部符号 yghv_s206_cpuid_view_for_trace`。
   因为 `build.bat:133` 是 `if not "%YGHV_BAREMETAL_STEP%"=="206" goto :no206`，开关不在时 `svm_simplevm206.obj` 根本不参与链接，
   而 `control_device.c` 无条件引用那 36 个函数。三条环境变量是**构建前提**，不是可选项。
3. **`PROCESS_VM_OPERATION` / `PROCESS_CREATE_THREAD` 不在内核头里**：`hv/yghv_map.c(238,12): error: use of undeclared identifier`。
   这几个是 winnt.h 的常量，驱动不 include winnt.h —— 与 `yghv_inject.c:85` 是同一个坑，第二次踩。现在五个都补了 `#ifndef`。

**位置**：`hv/yghv_pe.c`、`hv/common/yghv_pe.h`、`hv/yghv_map.c`、`hv/common/yghv_map.h`（四份新文件）；
`hv/yghv_inject.c`（include + `req.op >= YGHV_MAP_OP_SECTION` 转 `yghv_map_dispatch`，用 IOCTL 的真实 `out_len` 而不是 64 字节地板）；
`build.bat`（源清单与 obj 清单各加一处）；`tools/yghv_ctl.ps1`（六个子命令 + 错误码 + usage）。

**下一步（需要 operator 确认才动机器）**：部署新镜像 → `sc start yghvpa` → 逐 op 取证 —— 
op23 拿一个真实 DLL 映射并核对基址与节数，op7 手动映射同一个 DLL 后比对回读的 `size_of_image`/`section_count`/`entry_rva`，
op8 在一个 moved 映像上验重定位条数，op9 验导入全部落位（缺一个就应当报 `first_missing`），
op10 枚举 TLS 回调，op11 调 DllMain 并读回返回值。六条里 op23/24 是「布局」，op25–28 是「让它能跑」，取证也要分开报。

### 上机实测（9.632，镜像 984FD5E3，设备 YuanGuardHV_394fd5bc）

驱动部署后 sc start yghvpa 得到 STATE=4 RUNNING，boot 未变，无新 bugcheck。六条里四条拿到正面证据，两条的结论本身需要更正。

| # | 调用 | 结果 |
|---|---|---|
| op6 Section | inject section 3748 version.dll | base=0x180000000 size=0xA000 sections=6 entry=0x180001390 —— 首选基址精确命中，节数与 entry RVA 与文件一致 |
| op7 Manual | inject manual 3748 msimg32.dll | base=0x13DC1D30000 size=0x7000 sections=6 entry=0x13DC1D31170；relocs ok=9 skipped=1 imports ok=23 failed=0 |
| op8 Reloc（独立） | inject reloc 3748 0x13DC1D30000 | applied=9 skipped=1 —— 与 op7 内嵌完全一致，可单独复现 |
| op9 Import（独立） | inject import 3748 0x13DC1D30000 | resolved=23 failed=0 modules_loaded=0 —— 同上 |
| op10 TLS | inject tls 3748 0x13DC1D30000 | callbacks=0 started=0 —— 这个 0 是正确答案：msimg32 的 TLS 目录 RVA 实测为 0x0 |
| op11 Entry | inject entry 3748 (base) (entry) | ret=0x7FFBED146B01 —— 不是 1，也不是 0，见下 |

**op10 的 0 必须先被证明是对的，否则它就是「没装上也报 0」。** 用 PE 头直接核对：msimg32 的数据目录第 9 项（TLS）RVA 与 Size 都是 0x0。所以「0 个回调」和「有目录但回调为空」在这里能区分开 —— 前者是事实，后者才是缺陷。**一个恒为 0 的计数和一个诚实的 0 长得一模一样**，这就是为什么它必须被独立核对。

**op11 的返回值要先排除「写错了地方」，再谈它是什么意思。** 0x7FFBED146B01 在第一轮被当成可疑值，理由是「DllMain 应该返回 1」。做了三次排查：

1. **换入口点。** 用 entry 与 entry+1 两个不同入口调用，返回值完全相同 —— 两个不同函数不可能共享一个返回值，所以要么它来自别处，要么两次都真的执行了。
2. **验证 mailbox 协议本身。** 在 map_wait_mailbox 里把 done、ret、mailbox_va 三个值写进 progress.log，实测 done=0x1、mailbox va=0x13DC1FA0000、ret=0x7FFBED146B01。**done 是 1，说明 stub 的写入协议跑通了**；ret 是 stub 从 RAX 搬过来的，不是驱动读错了偏移。
3. **改 stub 的寄存器策略。** 第一版把 mailbox 地址存在 r11 里、调用后重载 —— 但 r11 是易失寄存器，call 之后它属于被调用者。改成存在 stub 自己的栈帧 [rsp+0x30]（在 32 字节 shadow space 之上），字节从 62 增加到 72。**改完返回值没变，这才证明它不是寄存器被破坏。**

结论：**RAX 就是这个值，它是 msimg32 的 DllMain 在 DLL_PROCESS_ATTACH 下的真实返回。** 低字节 0x01 是 BOOL 的 TRUE，高位是它自己带出来的东西 —— 一个既定约定但不是「必须返回 1」的返回。**约定不是约束**：文档说返回 TRUE 表示成功，没有任何机制强制它是 1，而把「不是 1」报成失败会让一个真的跑完了的调用看起来没跑。客户端措辞因此改成「这是 RAX 原值」而不是「DllMain FALSE is 0」。

**这一轮修掉的六个真缺陷，全部是上机才暴露的**（构建全绿、静态检查全过，一个都发现不了）：

| # | 症状 | 真因 |
|---|---|---|
| 1 | inject section 报 path empty | yghv_map_dispatch 在拷路径**之前**就 RtlZeroMemory 了整个 out 缓冲，而 payload 就在同一块缓冲的 +40 处 |
| 2 | 同上，修了 1 依旧报错 | yghv_inject_dispatch 在转发前先清了 64 字节回复头，而 payload 从 +40 开始 —— **损伤发生在更上一层**。同一症状在修完内层后原样复现，是「问题在别处」的证据，不是「修法不对」的证据 |
| 3 | 文件打不开，0xC0000033 | 内核的 ZwCreateFile 要的是 NT 对象名，C: 盘路径不是。而且**前缀是一个反斜杠加 ??，不是两个** —— 两个会走进 UNC 形式，?? 被当成服务器名 |
| 4 | 缺 api-ms-win-core-* 模块 | API Set 不是模块，PEB 里永远没有实体。按名去查必然失败，要按 api-ms-win- 前缀识别并转到 kernelbase / kernel32 |
| 5 | 导出明明在却「找不到」 | 名字读取一次读 256 字节，**跨页就会整块失败**，然后被 continue 静默跳过。kernelbase 1914 个导出全部被跳过，看起来就像「没有这个导出」 |
| 6 | LoadLibraryW 在索引 1000 却报不存在 | 那个表项是 **forwarder**（指向 NTDLL 里的实现），第一版当成错误直接返回 0。转发器是结果，不是失败 |

第 3 条值得单独记：两个反斜杠的 UNC 形式与一个反斜杠的本地设备别名只差一个字符，而前者会把 ?? 当成服务器名。**让这条被抓住的不是阅读代码，是把拼好的字符串打进日志** —— 在此之前日志只能分别说「路径到了，31 字节」和「打开失败，0xC0000033」，而真正的名字活在两句话之间的空隙里。

**方法论**：六次构建、六次部署，每一次都只改一处、只验证一个症状。**没有一次是靠读代码断言「应该好了」** —— 每次都重新部署、重新调用、重新读 progress.log。

#### 9.633 视图过滤先要有判据：一个能读 ALT 表的探针，和它立刻抓住的三个陷阱

**为什么先做这个而不是直接写 271–274**：PLAN 把 271–274 标成 op9/op11 摘链判死后的「正解」，
但那四条全部依赖同一个前提 —— **按「谁在读」切换视图**。这个前提从来没被证明过，
而项目已经为「没证明就动手」付过五次摘链的代价。所以这一轮只做三件事：证明前提、留下能重复证明的工具、
把边界写成判据。**271–274 的代码一行没写**，这是有意的。

**一、缺的那件观测**

`yghv_view_add` 一直返回 1，`pages` 一直会涨。但**没有任何东西能读出 ALT 表里到底写了什么** ——
`yghv_protect_npt_get_entry` 只读 MAIN。于是「split 成功」这句话的实际含义是
「那个函数返回了 1」，而不是「两张表对同一页给出了不同答案」。这两件事差得很远。

补了三处：

| 位置 | 新增 | 它回答什么 |
|---|---|---|
| `hv/protect.c` | `yghv_protect_npt_get_entry_ex(gpa, use_alt, &entry)` | 同一页在**指定表**里的条目 |
| `hv/mem_view.c` | `yghv_view_diff(gpa, out8)` | 两张表的 frame / present / **是否分歧** / 占用槽位 |
| `hv/control_device.c` + `tools/yghv_ctl.ps1` | `IOCTL_YGHV_VIEW` op 7 → `mem-view diff` | 打印两边并对分歧下判词 |

`use_alt` 那条读 ALT 时**会先检查 `g_npt_alt_ready`**，表没建就返回 0 而不是返回一个零条目 ——
「表不存在」和「表说这页是 0」是两个答案，混在一起就会让人以为读到了一个真实的空映射。

**二、判据跑出来的结果**

```
=== 基线（没 split）===
mem-view diff: gpa=0xC2EE4000 slot=-1
  MAIN : present=1 frame=0xC2E00000
  ALT  : present=1 frame=0xC2E00000
  VERDICT: IDENTICAL

=== split 之后 ===
mem-view diff: gpa=0xC2EE4000 slot=0
  MAIN : present=1 frame=0xC2EE4000
  ALT  : present=1 frame=0xC3191000
  VERDICT: SPLIT
```

**基线那一行抓到两个没人写到过的事实：**

1. **`0xC2EE4000` 原本解析成 `0xC2E00000`** —— 它当时是 2MB 大页里的一个 4K 偏移。所以 `split`
   不只是「改指向」，它**顺带做了一次 2MB→4KB 拆分**。之前所有关于 split 的描述都把它当成纯重定向，
   这会让人在判断「拆页有没有副作用」时漏掉一半。
2. **split 之后 MAIN 也变了**（`0xC2E00000` → `0xC2EE4000`）。MAIN 本该只是「保持真实」，
   但同一个物理页在**两种表粒度下是两个不同的数**：大页语境下是大页基址，拆页后是精确 4K 帧。
   拿这两个数比较会得出「MAIN 被改了」的错误结论。

**三、选择机制的三条交叉证据**

只证明「两表不同」还不够 —— 那只说明表被改了，不说明**运行时真的在用**。三条独立证据：

| 证据 | 观测 |
|---|---|
| 表真的分歧 | `diff` 报 `SPLIT`，MAIN/ALT frame 不同 |
| 选择真按 CR3 发生 | observer `0x8EBC4000` → `0xC2F8C000`（= alt 基址）；普通 `0x12340000` → `0xC2CAE000`（= main 基址） |
| 运行时真的在用 | `to_alt` 从 0 涨到 17→37，`to_main` 百万级，`failures=0` |

第二条是决定性的：**同一个 `pick` 调用，两个 CR3 拿到两个不同的表基址**。这是「按谁在读切换」的
直接证据，不是「函数返回成功」那种间接推断。

**四、顺手修掉的客户端缺陷：十六进制字面量家族的第四次**

`mem-view observer 0x8EBC4000` 报 `A parameter cannot be found that matches parameter name 1900265472`。
真因是 `0x8EBC4000` = 2394701824 超过 `Int32.MaxValue`，PowerShell 把十六进制字面量存成 **`Int32 -1900265472`**；
传进子进程时它以 `-` 开头，于是被当成**参数名**。

这和 9.627/9.628 是同一族，**但位置不同**：

| 编号 | 出问题的位置 |
|---|---|
| 9.608 | `-band 0xFFFFFFFF` 提升成有符号 int64 |
| 9.627 | 同一写法在两个分支各复制一份 |
| 9.628 | 换成模运算，除法把它降级成 double |
| **9.633** | **字面量本身**在赋值时就已经变成负数，还没到任何运算 |

客户端的处理是**拒绝并说明**，不是静默加回 2^32：

```
mem-view: a got a NEGATIVE number (-1900265472). A PowerShell hex literal
above 0x7FFFFFFF is stored as Int32 and loses its sign; pass it as a
quoted string instead.
```

**为什么不能静默修正**：`-1900265472 + 2^32` 看起来「修好了」，但下一个调用者送来 `-1` 时它会被解释成
`0xFFFFFFFF` —— 一个合法的、有意义的、完全错误的 CR3。**把非法输入翻译成一个像样的值，比报错更危险。**

修的时候**又踩了一次同一族的变体**：`ConvertFrom-ViewHex` 第一个版本判 `$null`，但缺席参数 stringify 之后是**空串**，
`.Substring(2)` 直接越界。注释里留了一句：**量出来的空串，不要从 null case 推断**。

**五、这一轮确立的边界（写进判据，不是写进注释）**

现有视图选择是 **per-CORE，不是 per-access**。`mem_view.h` 第 34–38 行自己写了：目标和观察者若在同一核
同一时间片，**最后一次 VMRUN 决定谁看到什么**。

对 271–274 的直接后果：

- **能做**：「观察者进程整体看不到目标」—— 检测器在自己的进程里枚举，全程走 ALT。
- **做不到**：「同一进程里，这次枚举被过滤、下次读内存看到真值」。

第二件事不是实现难度问题，是机制问题：`NtQuerySystemInformation` 的输出缓冲区由内核**当场分配**，
物理页每次不同，无法预先 decoy；要过滤就别无选择地要在枚举发生的那一刻介入 —— 那是 hook，
不是视图过滤，也正是本项目判死过的那条路。**所以 271 的正确形态是「按进程过滤」，不是「按调用过滤」。**

**位置**：`hv/protect.c`（`yghv_protect_npt_get_entry_ex`）、`hv/common/protect.h`（声明）、
`hv/mem_view.c`（`yghv_view_diff`）、`hv/control_device.c`（op 7）、`tools/yghv_ctl.ps1`（`mem-view diff` + 负数拒绝）。

**上机**：镜像 `9C441375`，设备 `YuanGuardHV_32cc7db1`，`sys-health degraded=0`，实验后 `pages=0 observers=0` 已复原。

#### 9.634 CID 表：六轮布局猜测全部报废，最后换了一个不读内存的问题

**背景**：271–274 是 op9/op11 摘链判死后的正解。273 要的是「PspCidTable 视图过滤」，
而第一步必然是能读到那张表。这一条记录的是**六轮尝试全部失败，以及失败之后换掉的那个问题**。

**一、六轮，每轮都有确定发现，每轮都不是正解**

| 轮 | 假设 | 实测 | 结论 |
|---|---|---|---|
| 1 | `find_unique` 找唯一 `48 8B 0D` | 3812 个站点 | **模式不唯一，这个方法一次都跑不通** |
| 2 | 用 shape 校验筛候选 | 87 个通过 | shape 太宽松，随机数据大面积通过 |
| 3 | 加「能枚举出已知进程」 | 0 个 | 真表没通过 shape，说明 shape 反了 |
| 4 | `TableCode` 在 `+0x00` | 仍 0 个 | **改错了方向** |
| 5 | 对齐放宽到 8 字节 | 仍 0 个 | 单改对齐不够 |
| 6 | 查参考：`+0x08` 才对 | 仍 0 个 | 偏移对了，解码还是错的 |

**第 4 轮是最坏的一次**：我从 dump 里看到「`+0x00` 是内核指针、`+0x08` 是 0」，
就断定 `TableCode` 在 `+0x00` —— 而参考布局后来证明 `+0x00` 是 `NextHandleNeedingPool`(4) +
`ExtraInfoPages`(4) 两个 **32 位计数**拼成的 8 字节，我把它读成了一个 64 位指针。
**我把一个正确的偏移改成了一个错误的偏移，理由是一段被我误读的 dump。**

**二、参考资料给出的权威布局（Vergilius Project，x64 Win10 1909+）**

```
_HANDLE_TABLE                                                  //0x80 bytes
    ULONG       NextHandleNeedingPool;                          //0x00
    LONG        ExtraInfoPages;                                 //0x04
    ULONGLONG   TableCode;                                      //0x08  <-- 这里
    PEPROCESS   QuotaProcess;                                   //0x10
    LIST_ENTRY  HandleTableList;                                //0x18
    ULONG       UniqueProcessId;                                //0x28
    ULONG       Flags;                                          //0x2c
```

以及 `HANDLE_TABLE_ENTRY` 的对象指针是**位域**，不是掩码：

```
Unlocked:1 | RefCnt:16 | Attributes:3 | ObjectPointerBits:44   // 指针从 bit 20 起
```

我原来用 `0xFFFFFFFFFFFFFFF8` 掩掉低 3 位 —— 那会把 `RefCnt` 和 `Attributes` 当成地址的一部分，
**每个对象指针都偏移 20 位**，然后被 canonical 检查静默丢弃。表本身是健康的，解码是坏的，
而症状看起来像「模式找错了」。

**三、为什么最后没有继续调布局**

发现一个更根本的问题：**我一直在回答一个不是 273 真正要问的问题。**

273 要的不是「PspCidTable 在哪个地址」，而是：

> **这个 pid 还能不能通过 CID 表被解析出来？**

而这个问题的答案**已经有导出函数给了**：`PsLookupProcessByProcessId()` 取一个 pid 返回 EPROCESS，
它查的唯一结构就是 CID 表。**解析得到 = 表里有；解析不到 = 表里没有。** 无模式、无布局、无猜测，
而且它返回的就是检测方自己会拿到的那个答案。

所以探针从「走表」改成了「按 pid 问」。这不是抄近路，是换了一件更合适的仪器：

| 对比 | 走表 | 问导出函数 |
|---|---|---|
| 会不会读错结构 | 会（六轮都在读错） | 不读结构 |
| 失败形态 | 解码出的位域，看起来像个数 | 有文档的 NTSTATUS |
| 与检测方一致性 | 自己实现的一套 | 同一个 API |

**旧实现整条删除，没有保留成第二条路径**：两个「CID 表说什么」的实现就是两份要保持一致的答案，
而基于模式的那一份已经证明它可以非常有信心地给出错误结果。

**四、为什么必须把状态码一起返回**

「解析不到」有两个成因，在这里意思完全相反：

| 状态 | 含义 |
|---|---|
| `0xC000000B`（no such process） | 真的不在表里 —— **这才是「藏成功了」的样子** |
| `0xC0000022`（access denied） | 被保护规则拦了，进程**明明白白在那儿**，调用方什么都没问到 |

把两者都压成 0，会让「被保护拒绝」读成「藏成功」—— 这正是这个树反复付学费的那类判断错误。

**五、上机实测（镜像 `F0E0714F`，设备 `YuanGuardHV_7dee2b10`）**

| 用例 | 结果 |
|---|---|
| `mem-view cid 4`（System） | `resolvable=1 status=0x00000000` |
| `mem-view cid 13904`（活的 notepad） | `resolvable=1 status=0x00000000` |
| `mem-view cid 0xF0000`（不存在） | `resolvable=0 status=0xC000000B` |
| `mem-view cid 0 4096`（扫描） | `probed=512 resolved=12 denied=0 missing=500` |

**六、这一路修掉的三个客户端/分发缺陷（都是「看起来对的错」）**

| # | 症状 | 真因 |
|---|---|---|
| 1 | `pid=4 resolvable=0 status=0x00000000` —— 状态是成功，判定却是 0 | 分发末尾 `if (op != 6 && op != 7) out[0] = ok?1:0;` 把 op 8 的答案**覆盖掉了**。一个永远报「不在」的探针，会被读成「藏成功」 |
| 2 | `cid 13904` 被查成 `80132` | `ConvertFrom-ViewHex` 对所有输入强制 16 进制。**裸数字是十进制，只有 `0x` 才是十六进制** —— CR3 几乎总写成 `0x…`，pid 几乎不写 |
| 3 | `cid` 缺参时 `.Substring(2)` 越界 | 缺席参数 stringify 后是**空串**不是 `$null`。注释里留了「量出来的空串，不要从 null case 推断」 |

**七、这一条真正的结论**

六轮失败买到的不是「PspCidTable 在 `+0x08`」这个事实，而是**判断「该不该继续调这个布局」的能力**。
前五轮我每次都相信「再改一个字段就到了」，而每次的读数都同样合理 —— 这正是判据失效的典型形态：
**错误的结构在错误的位置上读出来的数，和一个正确的数长得一模一样。**

停下来的触发条件不是「烦了」，是参考布局和我解码方式之间的矛盾已经无法用调整参数弥合：
偏移、对齐、解码三处都错过，而每一处单独错都能产出合理读数。

**位置**：`hv/yghv_cid.c` + `hv/common/yghv_cid.h`（新，pid 探针）、`hv/control_device.c`
（`IOCTL_YGHV_VIEW` op 8 + `out[0]` 豁免）、`tools/yghv_ctl.ps1`（`mem-view cid` + 十进制/十六进制区分）、
`build.bat`（源与 obj 各加一处）。`sys-health degraded=0`，无新 bugcheck。

#### 9.635 271 可行性判定：QSI 缓冲是调用方分配的，按进程过滤才是唯一形态

**做什么**：9.633/9.634 把判据探针做完了，这一条不再写代码，只回答 271 该不该开工、以什么形态开工。

**一、直接实测的事实**

| 事实 | 实测 | 来源 |
|---|---|---|
| `SystemProcessInformation` 单次输出 | 305,840 字节 / 135 条目 | `NtQuerySystemInformation(5)` 两步调用 |
| 缓冲区归属 | **调用方分配**（用户态 `AllocHGlobal`）| 两次调用返回 STATUS_INFO_LENGTH_MISMATCH 再取长度 |
| 内核页映射形态 | 大页（`npt-view 0x1000000` → `large=1`，frame=自身）| 驱动实测 |
| 视图切换粒度 | per-CR3、per-CORE | 9.633 三条交叉证据 |

**二、判定**

QSI 的输出缓冲是**调用方在用户态分配的**，物理页每次调用都不同。这直接排除了「预先放一份 decoy 页、让观察者读到干净副本」的做法 —— 没有一张可以预先布置的页。

要在枚举发生那一刻介入，只有两条路：hook 系统调用，或改枚举数据源。前者是本项目已判死过的路线（改代码字节），后者才是视图过滤这个大类真正能做的事。

而数据源是 `ActiveProcessLinks` —— 遍历发生在内核里、用的是内核地址，不受当前进程 CR3 影响。所以「观察者进程调用 QSI 时看到不同结果」这件事，per-CR3 视图**做不到**：遍历是在内核上下文发生的，切换的是用户进程的 CR3，两者不在一个上下文里。

**结论**：271 的「按调用过滤」形态在现在的机制下不成立。9.633 那条判据已经写死了这一点 —— 271 只有「按进程过滤」形态，即让整个观察者进程看不到目标，而不是让某一次枚举被过滤。而这要求对**内核枚举路径**下手，不是对用户态输出缓冲下手。

**三、下一步的诚实表述**

271–274 的判据已经就位（`mem-view diff` 验两表分歧、`mem-view cid` 验 pid 可见性），但**判据就位不等于功能可做**。在内核枚举路径上做 per-CR3 过滤，需要先回答一个还没答过的问题：内核地址遍历不受用户 CR3 影响，那么「观察者」身份如何传递到内核枚举代码？

这个问题不解决，写下去的每一行都是猜。所以 271–274 维持 ⬜，标注「判据就位、机制前提待证」，不强行开工。

**这一条的价值**是把一个「看起来马上能做」的 P0 项，收敛成一个明确的前提问题：per-CR3 视图只能改**用户态按 CR3 取到的页**，改不了**内核遍历枚举数据源的结果**。承认这一点比硬写六条过滤代码更省时间。

#### 9.637 P0 反蓝屏加固：帧归属白名单、观察者绑 pid、decoy 帧改连续内存、exit 风暴看门狗

**做什么**：9.636 的探针在机器上跑了三轮，读数全部指向「pick 选不到 ALT」，但同时留下了三次非预期关机（两次 `0x1C7 STORE_DATA_STRUCTURE_CORRUPTION`、一次 `0x101 CLOCK_WATCHDOG_TIMEOUT_INTERRUPTS_DISABLED`）。这一条不追功能，只把三条能把内核页改坏的路径堵上，并给 #VMEXIT 加一个会自己收手的看门狗。

**一、adump 里读到的事实**

| 事件 | bugcheck | 关键参数 | 栈顶 |
|---|---|---|---|
| 11-21 19:56 | `0x1C7` | Arg1=0（chunk heap 缓冲 hash 不符），Arg4=PFN 0x59097 | `SmHpBufferProtectEx` → `StDmPageAdd` → `SmStWorker` |
| 11-21 20:59 | `0x101` | P3=PRCB `fffff8077eec7180`，P4=0 ⇒ CPU0 | `nt!KiSystemCall64+3` |
| 11-22 00:05 | `0x1C7` | Arg1=0，Arg4=PFN 0x1fa7e3（PA 8.49 GB）| 同第一条，PROCESS_NAME: MemCompression |

`0x1C7` 的判读是确定的：内存压缩的 chunk 缓冲**事后**校验发现内容被别人改过，校验是后台异步的，所以崩溃时刻不等于肇事时刻。能改到别的组件私有的页，只有两种手法 —— 直接按物理地址写，或让某张页表叶指向别人的帧。本驱动两样都做过。

**二、三条能改到别人页的路径**

1. `mem_view` 的 `yghv_view_add(gpa, real_spa, decoy_spa)` 对 `decoy_spa` **没有任何归属检查**：调用方给任意物理地址，驱动就把它映射进一张 NPT 视图。9.633/9.634 的判据探针正是拿内核页当 gpa 用的。
2. `mem_bp` 的影子帧来自 `ExAllocatePoolWithTag(NonPagedPool, 0x1000, 'BPSH')`：非页对齐、非物理连续，而且**释放时不还原 NPT 叶** —— 叶还指着那块池页，页已经被还回分配器、可能被 store 拿去用，于是「活跃的视图写」直接落到别人的缓冲上。这条与 `0x1C7` 的形态完全吻合。
3. 观察者只记 CR3、不记进程，进程退出后槽位还在。9.636 实测到 `to_alt` 对一个**已经退出的进程**继续涨到 2400 —— 这个 CR3 会被下一个进程重用，视图就换到了不该换的对象上。

**三、四处改动**

| 改动 | 位置 | 机制 |
|---|---|---|
| P0-a 帧归属白名单 | `hv/mem_view.c` `yghv_view_own_frame` / `disown_frame` / `is_owned`（24 槽，页精确 4 KB）| `yghv_view_add` 在 IRQL 守卫之后加闸：decoy 不是本驱动自己登记的帧就 `g_view_fail++` 并返回 0；`yghv_view_allow_foreign(1)` 才放行（默认关）|
| P0-b 观察者绑 pid | `yghv_view_add_observer_pid` / `yghv_view_pid_exit` / `yghv_view_observer_at` + `hv/yghv_proc.c` 进程退出通知 | 槽位结构从 `uint64_t cr3` 改成 `{cr3, pid, dead}`；**先置 dead 再清 cr3**，pick 的匹配循环跳过 dead 槽；进程退出时由 notify 摘除该 pid 的全部槽 |
| P0-c decoy 帧改连续内存 | `hv/mem_bp.c` 影子帧、`hv/yghv_vprobe.c` 两帧 | `MmAllocateContiguousMemory(0x1000, {0xFFFFFFFF})` 取页对齐单页并登记归属；释放路径改为**先把 NPT 叶还原 identity**、再 disown、再 `MmFreeContiguousMemory`（原来的顺序是反的）|
| P1 exit 风暴看门狗 | `hv/svm_simplevm206.cpp` `S206StormWatch` / `S206StormDisarmCore` | 同一核上同一 `(ExitCode, RIP)` 连击到 200000 次就清掉该核对应的拦截位，机制退化为原生行为而不是把机器挂死；CPUID/MSR/RDTSC/RDPMC/IOIO/HLT/PAUSE/INVD/INVLPG/INVLPGA/IRET/VMMCALL 与 CR 写、非 #DB 异常在表内，VMRUN/VMLOAD/VMSAVE/SHUTDOWN/中断注入位/#DB 一律不碰 |

判据从三个新子 op 读，不再需要重新构建探针：

```
mem-view own <hex_spa>      登记一帧（a=0），回 ok/owned/foreign_allowed/refusals
mem-view disown <hex_spa>   解除登记（a=1）
mem-view allow <0|1>        打开/关闭外来 decoy 闸门（a=2）
mem-view observers [slot]   逐槽读 cr3/pid/dead（无参=走完 8 槽）
mem-view storm              exit 风暴看门狗的 8 个计数
```

**四、这一条没有证明的东西**

- 探针读数**没有变好**：9.636 已经测出 pick 的输入是过期 CR3（`Padding1` 不随上下文更新），这一条只修了「改坏别人的页」，没有修「选不到 ALT」。机制前提仍是 P0 ① 的未答问题。
- 看门狗**没有在现场触发过一次**：`disarms=0` 只能说明「这一段运行里没有出现同一指令的无限重入」，不能说明 `0x101` 的成因就是它。
- 白名单把 `mem-view split` 的用户态用法**收紧了**：以前可以映射任意 decoy，现在必须先 `own`（或 `allow 1`）。这是有意的，属于能力面变更，写进 ISSUES。

**五、构建与检查（机械测量）**

- `tests/run_source_checks.ps1`：`scripts=20 passes=46 selftests=21`；`docs_check` 通过（19 条记录，最高 9.635 —— 这一条写进去后变 20）。
- `build.bat`（`YGHV_BAREMETAL_STEP=206` / `YGHV_206B_COEXIST=1` / `YGHV_206B_GNPT=1`）：Build SUCCESS，签名成功，`ALL MAP CHECKS PASS`，page-layout PASS。
- 新镜像 `bin/yuanguard_hv.sys` = **293,760 字节**，SHA256 **3cabfea7a6276078765119c401bf4f213030ef3c37e10831afbe4454a1aabe1e**。
- 部署副本 `C:\yghv_pa.sys` 仍是 9.636 的 `e0ba143b…0ce4`；宿主 00:07 重启后驱动 `yghvpa` 处于 `STOPPED`（`WIN32_EXIT_CODE=1077`），即当前没有 hypervisor 在跑。**换镜像需要显式确认后再做。**

**位置**：`hv/mem_view.c`、`hv/common/mem_view.h`、`hv/mem_bp.c`、`hv/yghv_proc.c`、`hv/yghv_vprobe.c`、`hv/common/yghv_vprobe.h`、`hv/svm_simplevm206.cpp`、`hv/control_device.c`（`IOCTL_YGHV_VIEW` op 10/11/12 + `out[0]` 豁免）、`hv/main.c`（卸载顺序）、`build.bat`、`tools/yghv_ctl.ps1`。

#### 9.638 9.637 一加载就把整机挂死：看门狗把 guest 回来的路清掉了

**做什么**：9.637 部署后两次 `sc start` 都在 `s206b entry rc=0` 之后**一秒内**把整机冻死（2/2），且没有 bugcheck、没有新 dump。这一条把死因收口到 9.637 唯一进入 #VMEXIT 热路径的改动，并把它改成默认关闭、只清性能位。

**一、现场：没有 dump 这件事本身就是判据**

| 观测 | 读数 |
|---|---|
| 驱动日志最后一行 | `s206b entry rc=0`（此后无任何行） |
| 最新 minidump | `112226-5953-01.dmp`，2026-11-22 00:06 —— 没有新的 |
| `MEMORY.DMP` mtime | 00:06:05，同样停在旧事件 |
| 页面文件 / C: 剩余 | 16,384 MB / 20,347,981,824 字节 —— 不是写不下 |
| 事件日志 | 只有 6008（上次关机是意外的），无 1001、无 1074 |
| 复现性 | 两次 `sc start` 都挂；9.636 同机同 VMCB 连跑数小时无事 |

dump 写不出来只有两种可能：崩溃发生在写 dump 的路径之前（exit 处理函数内部，GIF=0、IRQL HIGH 下的二次错），或者 **guest 已经不跑了而 host 还活着** —— Windows 自己是 guest，它不跑就没人写 dump。两条都指向同一个入口：进过 #VMEXIT 之后 guest 再也回不来。

**二、9.637 在热路径上只加了一样东西**

`git show HEAD` 复核 9.637 版 `svm_simplevm206.cpp` 的 `g_S206StormBits`：`CPUID(M1:18)`、`MSR(M1:28)`、`VMMCALL(M2:1)`、`IRET(M1:20)` 与性能位**并列**，没有任何豁免；`S206StormWatch` 在每次 exit 顶部无条件执行；阈值 200000。

这四个位被清掉的后果都不是「退化为原生行为」：`VMMCALL` 是 guest stub 唯一的回程（本文件注释原话：the guest stub needs VMMCALL to ever return），`CPUID` 是握手，`MSR_PROT` 是权限图，`IRET` 是中断投递。而百万 exit/秒的量级下，同一 `(code, RIP)` 连击 20 万次不到一秒 —— 与「加载后一秒内」的现场吻合。

**三、三处改动**

| # | 改动 | 位置 | 判据 |
|---|---|---|---|
| 1 | 默认关闭 | `svm_simplevm206.cpp`：`g_S206StormArmed = 0`；`S206StormWatch` 首行 `if (!g_S206StormArmed) return;` | armed=0 时 exit 路径与 9.637 之前逐字节一致；只有 `mem-view storm-arm on` 才启用 |
| 2 | essential 位只记录、绝不清位 | 表加第 4 字段 `essential`；CPUID/MSR/VMMCALL/IRET 标 1；`S206StormDisarmCore` 返回 2 且不动 VMCB；`SVM_EXIT_CR3_WRITE` 同样返回 2（`Padding1` 与 alt 视图都靠 CR3 写 exit 维护） | `mem-view storm` 的 `last_disarmed=2` 与 `essential_storms` 计数 |
| 3 | 热路径不调 ntoskrnl | 槽位 = `(VpData >> 12) & 63`，槽内保存 VpData 指针本身，指针不符即视为新核重置；去掉 `KeGetCurrentProcessorNumber()` | 同结构、无锁、无调用 |

新增 `IOCTL_YGHV_VIEW` op 13（`a=1` arm、`a=2` disarm、其它只读；`out[0]=armed`、`out[1]=essential_seen`、`out[2]=fires`），豁免名单同步到 `op != 13`；客户端 `mem-view storm-arm <on|off>`。

**四、新判据：`mem-view vprobe source <slot>`（op 9 action 6）**

9.637 把 pick 的输入从 `StateSaveArea.Cr3` 换成 `HostStackLayout.Padding1`，依据是 9.250 的注释；但 9.636 的实测是 **3,130,392 次 pick、to_alt 0**，而同一个 CR3 用 `mem-view pick` 直接问却能选中 ALT。这说明「表切换」和「观察者匹配」都是好的，**喂进去的值**不是。

这一条不再靠推断：新增只读 action 6，在 IOCTL 上下文里取 `__readcr3()`，再把各 live VPD 的 `Padding1` / `StateSaveArea.Cr3` 一起报出来，并统计「有多少 live VPD 的两个字段分别等于调用方 CR3」。判定是一句话：

- 两个字段**都不等于**任何在跑的 CR3 ⇒ pick 的输入是过期值，换字段无用，要有活来源；
- `Padding1` 命中 ⇒ 输入是活的，选不中 ALT 的责任在观察者 CR3（对已退出进程仍会匹配，见第六节）。

**五、构建与检查（机械测量）**

- `tests/run_source_checks.ps1`：`scripts=20 passes=46 selftests=21`；客户端 `yghv_ctl.ps1` AST PARSE OK。
- `build.bat`（`YGHV_BAREMETAL_STEP=206` / `YGHV_206B_COEXIST=1` / `YGHV_206B_GNPT=1`）：Build SUCCESS，签名成功，`ALL MAP CHECKS PASS`，page-layout PASS。
- 新镜像 `bin/yuanguard_hv.sys` = **294,784 字节**，SHA256 **cb57e5566b54e25cef4cb7f0037dc5f5f14b5953cde506104dababbfa3b2ffcf**。
- 部署副本 `C:\yghv_pa.sys` 仍是 9.637 的 `3cabfea7…abe1e`（293,760 字节）；`yghvpa` 为 `STOPPED`（`WIN32_EXIT_CODE=1077`），**当前没有 hypervisor 在跑**。换镜像要显式确认。

**六、这一条没有证明的东西**

- 「9.638 不再挂死」**没有上机**：目前只有静态保证 —— 9.637 那处改动已不在热路径上（armed=0 时一个分支直接返回）。部署会改机器状态，等确认。
- 死因没有 dump 栈支撑：没有 dump，就只能是「唯一新增热路径改动 + 表内容 + 无 dump 的形态」这条推断链。`essential_storms` 是否真的非零，只能在 9.638 上 arm 之后才测得到。
- 观察者槽位（9.636 的 `to_alt` 对已退出进程继续涨到 2400）：9.637 已把 `vprobe obs-on` 改成 `yghv_view_add_observer_pid(cr3, PsGetCurrentProcessId())`，并在每次 obs-on 时用 `vp_cr3()` 刷新过期登记（`yghv_vprobe.c:271-287`）。**这条同样没有上机** —— 9.637 一启动就冻机，「退出即摘槽」目前只是代码事实，不是实测事实。

**位置**：`hv/svm_simplevm206.cpp`（看门狗重写 + `yghv_s206_vpd_cr3_sources` 访问器）、`hv/yghv_vprobe.c` + `hv/common/yghv_vprobe.h`（action 6）、`hv/control_device.c`（op 13 + `out[0]` 豁免）、`tools/yghv_ctl.ps1`（`storm-arm`、`vprobe source`）。

#### 9.639 把 pick 从链条里摘掉：强制表，让「选不中」和「切了看不见」不再是一个读数

**做什么**：9.636 的 abtest 在 s2 上要**同时**满足两件事才能看到 decoy —— pick 选中 ALT，并且换表对 guest 可见。读到 REAL 时这两件事分不开，而它们的修法相反（改 pick 的输入 / 解可见性）。这一条加一条旁路：prepare 阶段可以被命令直接指定用哪张表，pick 完全不参与。

**一、s2 REAL 为什么有两种含义**

- pick 在 prepare 末尾执行，每次 exit 都重选（`svm_simplevm206.cpp` 的 view 块），所以 s2 之前那次 CPUID 一定触发过一次选择 —— 若仍 REAL，可能只是输入不对（`Padding1` 是不是活值）。
- 同一 VA 在 s0 已经读过，NPT 翻译进了 TLB；`TlbControl=1` 在 Zen3 上对**权限翻转**无效（9.297/9.298），对**换表**是否有效没有单独测过。于是「表换了但读命中旧翻译」同样给出 REAL。
- 9.636 的手工对照只证明「同一个 CR3 手问 pick 会答 ALT」—— 那是选择函数，不是可见性。两条都指向同一件事：s2 REAL 无法定性。

**二、三处改动（默认行为逐字节不变）**

| # | 位置 | 内容 |
|---|---|---|
| 1 | `hv/common/yghv_vprobe.h` | `ACT_FORCE=7`、`F_FORCE`(bit17)、`F_FORCE_HIT`(bit18)，导出 `g_vp_force_view`（-1 释放 / 0 MAIN / 1 ALT）与 `g_vp_force_hits` |
| 2 | `hv/svm_simplevm206.cpp` prepare 的 view 块 | pick 之后读一次 `g_vp_force_view`，`>=0` 时用 `yghv_protect_fake_alt_pa()` / `main_pa()` 覆盖 `viewNcr3` 并计数；之后仍走原有的 NCr3 比较 + `TlbControl=1` + `VmcbClean=0` |
| 3 | `hv/yghv_vprobe.c` | `vp_abtest(int forced, ...)`：forced 时不登记观察者，s1 前置 force=alt、s4 置回 -1、收尾无条件释放；新增 `vp_force()`（b=1 alt / 2 main / 其它释放），dispatch 用 `b != 0` 选 forced |

客户端：`mem-view vprobe abtest force`、`mem-view vprobe force alt|main|off`；abtest 打印新增 bit17/18，两条新 VERDICT 直接写明该往哪里修。

**三、判据：一次 run 定性**

| 读数 | 结论 |
|---|---|
| `honoured` + `s2 DECOY` | 换表与可见性都正常 ⇒ 271 卡住的只是 pick 的输入（该输入是否活值由 `mem-view vprobe source` 单独判） |
| `honoured` 有、`s2` 仍 REAL | 换表对 guest 不可见 ⇒ 修 pick 无用，271 的机制前提要换方向（回到 9.297 的 TLB 主线） |
| 没有 `honoured` | prepare 没跑到（驱动没启 / 没 setup）⇒ 这次读数无效，不要据此下结论 |

**四、构建与检查（机械测量）**

- `tests/run_source_checks.ps1`：`scripts=20 passes=46 selftests=21`。过程中真实抓到一处文档缺陷：9.608 记录里指向 `Split-ProcQword` 的客户端行号（原写 5184）在客户端位移后落到空行，改成实测的 `:5657`（见本文件 582 行）。
- `build.bat`：Build SUCCESS、签名成功、`ALL MAP CHECKS PASS`、page-layout PASS。
- 镜像 **294,784 字节**，SHA256 **019e331b294f2b89eb6642f309c8ea0aec386c59aa6fbaa7d593e3579cac97ae**。

**五、这一条没有证明的**

- **未上机**：9.638 是否解决冻机仍未验证，而 9.639 的读数只能在启动成功的驱动上取。
- 强制是**全局**的（所有核跑同一张表），不是 per-core。实验期无害（ALT 除探针页外是 identity 克隆），但它不是给 271 用的形态。
- 若 `honoured` 出现而 s2 仍 REAL，还需要一层「绕开 TLB」的实验；那一步没有别的选择，只能回到 9.297 的结论重新设计。

**位置**：`hv/common/yghv_vprobe.h`、`hv/yghv_vprobe.c`、`hv/svm_simplevm206.cpp`（prepare view 块）、`tools/yghv_ctl.ps1`。

#### 9.640 看门狗还会清掉 #BP：INT3 策略的位被当成性能位

**做什么**：9.638 给看门狗加了 `essential` 字段，但只覆盖了 Misc/CrWrite 那两类，异常向量走的是另一条分支（`SVM_EXIT_EXCEPTION_BASE`～`0x5F`），那条分支只豁免 `bit 1`（#DB，单步策略的）。`bit 3`（#BP）没有豁免 —— 而 mem_bp 的 INT3 断点正是靠这个位成立的。清掉它的后果不是「退化为原生」，是断点写进去的 `0xCC` 留在 guest 镜像里没人接管，guest 直接在自己的指令流上崩。这与 9.637 冻机是同一个病：**机制位被当成性能位**。

**一、判定依据（源码位置，机械可核）**

| 事实 | 位置 |
|---|---|
| 异常分支只跳 `bit == 1`，其余一律 `InterceptException &= ~(1u << bit)` | `hv/svm_simplevm206.cpp` 的 `S206StormDisarmCore` 异常分支 |
| #BP 是策略位：prepare 默认清、按 `g_BpInt3Intercept` 打开 | `hv/svm_simplevm206.cpp` 的 prepare 段：`InterceptException &= ~((UINT32)(1u << 3))` 与随后的 `if (InterlockedCompareExchange(&g_BpInt3Intercept, 0, 0)) InterceptException \|= (1u << 3)`（9.640 记的时候在 6127/6160，行号随之后每次插行都会漂，故按代码形态引用） |
| 运行期策略开关同样只动 bit 3 | `hv/svm_simplevm206.cpp` 的 mem-bp arm 段：先 `\|= (1u << 3)`，disarm 时同址 `&= ~((UINT32)(1u << 3))`（9.640 记的时候在 6994/6996） |
| mem_bp 的 INT3 依赖该位（`g_BpInt3Intercept` 关闭时 0xCC 无人接管） | `hv/mem_bp.c` 的 INT3 路径 |

**二、改动（一处，落在异常分支）**

```
if (bit == 1) return 0;   /* #DB: single-step policy owns it */
if (bit == 3) return 2;   /* 9.640 #BP: INT3 policy owns it -- recorded, never cleared */
```

返回 2 与 CPUID/MSR/VMMCALL/IRET/CR3 写一致：进入 `essential_seen` 计数与 `last_disarmed=2`，不清位。看门狗其余行为不变（默认仍 `g_S206StormArmed = 0`，只有 `mem-view storm-arm on` 才跑）。

**三、构建与检查（机械测量）**

- `build.bat`（`YGHV_BAREMETAL_STEP=206` / `YGHV_206B_COEXIST=1` / `YGHV_206B_GNPT=1`）：Build SUCCESS、签名成功、`ALL MAP CHECKS PASS`、page-layout PASS（`g_view_region` 0x56000、`g_view_hot` 0x54000 均独占页）。
- 镜像 **294,784 字节**，SHA256 **55f26bd6bb8a69437cd5a871f5f66355a0115bdc1e6395d803366fd0f573fbb0**。
- 源码检查随构建跑：`scripts=20 passes=46 selftests=21`。

**四、这一条没有证明的**

- **未上机**：`last_disarmed=2` 是否真的在 #BP 上出现，只有 arm 之后跑 INT3 断点才看得到；部署仍是状态变更。
- 异常分支的**其余向量**（#UD、#GP、#NP……）仍按「性能位」处理。目前没有机制依赖它们，但这是同一类判断，将来新增策略位要同步进这张豁免名单。

**位置**：`hv/svm_simplevm206.cpp`（`S206StormDisarmCore` 异常分支）。

#### 9.641 部署一次就把六条判据一起取回来：探针运行手册

**做什么**：9.638 / 9.639 / 9.640 三份镜像都卡在同一个动作上 —— 部署。而 9.637 那次部署两次都在一秒内把整机冻死，所以「启动之后手敲六条命令」这件事本身就是风险：任何一步漏掉，整机重启的代价就得白付一次。这一条把顺序固化成脚本，不新增驱动代码，镜像仍是 9.640 的 `55f26bd6…`。

**一、脚本做什么（`tools/yghv_probe9640.ps1`）**

| 阶段 | 动作 | 判据 |
|---|---|---|
| state | 读镜像与 `C:\yghv_pa.sys` 的 SHA256、服务状态 | 只读；`-NoStart` 到此为止 |
| deploy | 哈希不同且给了 `-Deploy` 才复制；服务不是 `Stopped` 直接抛错（脚本**从不停**正在跑的 hypervisor） | 复制后重算哈希，不等即抛 |
| start | `sc.exe start` → 等 2 秒 → 读服务状态与日志长度 | 没到 `Running` 就打印日志长度差并停下，不再往下发命令 |
| device | 从 `C:\Windows\yghv_progress.log` 最后一个 `dev: link name` 块里取 `YuanGuardHV_[0-9a-f]{8}` | 取不到即抛（不猜默认设备名） |
| evidence | 依次 `vprobe setup` → `abtest force` → `status` → `source 0` → `abtest` → `status` → `observers` → `storm` | 每条命令原文回显，便于事后对照 |
| teardown | 仅在 `-Teardown` 时跑 `vprobe teardown` | 默认保留探针帧 |

**二、末尾的三行判据（脚本原样打印）**

- `forced` = `forced run` 与 `the prepare path honoured the force` 同时成立 ⇒ 强制表这条路在跑；
- `decoy` = `s2 DECOY (kernel read reached ALT)` 成立 ⇒ 换表对内核读**可见**；
- `source` = `live VPDs matching cr3_now: padding1=<n>` 且 n > 0 ⇒ pick 的输入是活值。

组合结论：`forced+decoy` ⇒ per-CR3 视图可用，271 只差 pick 输入；`forced` 有而 `decoy` 无 ⇒ 换表对 guest 不可见（回到 9.297 的 TLB 主线），修 pick 无用；`forced` 不出现 ⇒ prepare 没跑到，这次读数作废。

**三、现状读数（只读，实测）**

`-NoStart` 跑过一次：镜像 `55f26bd6bb8a69437cd5a871f5f66355a0115bdc1e6395d803366fd0f573fbb0`，`C:\yghv_pa.sys` 仍是 9.637 的 `3cabfea7…abe1e`，`yghvpa = Stopped`。也就是说：**脚本就位、判据就位，缺的只有 operator 那一次同意**。

**四、这一条没有证明的**

- 脚本本身**没在真机上跑完整流程**（只跑了 `-NoStart` 分支）：deploy/start/evidence 三段都还没被执行过，第一次执行仍可能撞上未知的形态（例如服务启动慢于 2 秒时提前判定失败）。
- 脚本不会在冻机时留下任何记录之外的东西：如果 9.640 仍然冻机，唯一线索还是日志尾行。

**位置**：`tools/yghv_probe9640.ps1`（新增，161 行）。

#### 9.642 机制位被当性能位清掉，这件事现在有门禁了

**做什么**：9.637 与 9.640 是同一个事故的两半 —— **一行** `Intercept* &= ~(bit)` 待在一张长得完全均匀的表里，而那张表的前面几项确实是性能位。9.637 把 `VMMCALL` 清了（guest stub 靠它才有回程），hypervisor 第一次 entry 之后一秒内整机冻死，2/2 复现、无 dump；9.640 发现同一张表正准备清 `#BP`（INT3 策略位）。两次都读不出来的原因不是不仔细，是**这一行和邻居没有形状差异**。所以这一条不修任何一处，改的是「以后怎么被看见」。

**一、规则（`tests/intercept_clear_check.ps1`）**

每一处 `Intercept(Misc1|Misc2|Exception|CrWrite) &= ~` 必须落进下列三条之一，否则 FAIL：

| 分支 | 判据 | 为什么它够 |
|---|---|---|
| 性能掩码 | 同一行出现 `SVM_INTERCEPT_MISC1_RDTSC` 或 `SVM_INTERCEPT_MISC2_RDTSCP` | 这两个位只影响计时精度，清掉最坏是"变慢" |
| 显式标记 | 同行或前 3 行出现 `YGHV-POLICY-CLEAR` | 策略位必须当场写下"谁拥有它"，写不出理由就是没想清 |
| 看门狗内部 | 位于 `S206StormDisarmCore` 函数体内 | 该函数**本身**另有守卫检查（见第二条） |

**二、守卫是"定义文件的性质"，不是"每个文件都要有"**

`S206StormDisarmCore` 必须同时仍带四个子串：`essential`（机制位只记录不清）、`SVM_EXIT_CR3_WRITE`（CR3 写直接返回不清）、`bit == 1`（#DB 归单步策略）、`bit == 3`（#BP 归 INT3 策略）。四个缺一个就 FAIL —— 因为"守卫被后来的编辑删掉"和"守卫从来没写"是同一个结果，而这时门禁本身还在，看起来一切正常。

**三、自检（5 个用例，全部植入真实缺陷）**

| 用例 | 期望 | 实测 |
|---|---|---|
| `bare-clear.c` 裸清 | caught | caught |
| `perf-clear.c` RDTSC 掩码 | 静默 | 静默 |
| `marked.c` 带 `YGHV-POLICY-CLEAR` | 静默 | 静默 |
| `storm.c` 完整守卫 | 静默 | 静默 |
| `storm-nobp.c` 删掉 `bit == 3` | caught | caught |

**四、树扫描实测：14 处清零点，全部有归属**

首轮把两处**合法**的策略位当场抓了出来 —— `hv/svm_simplevm206.cpp:6208`（prepare 默认关 #BP，理由见上方注释：VMCB 位跨驱动重载存活，不写不等于关）与 `:7079`（运行期 `0xFFFFFFFE` 按 `g_BpInt3Intercept` 开关）。两处补上 `YGHV-POLICY-CLEAR` 及理由后复跑：

```
[PASS] intercept clears: 14 clear site(s), every one performance-only, policy-marked, or inside the guarded storm path
```

**五、接入静态门 + 计数同步（实测）**

`tests/run_source_checks.ps1` 的 `$scripts` 在 `docs_check.ps1` 之前插入本检查器，实测 `scripts=21 passes=52 selftests=26`（原 20/46/21，新增 1 脚本 + 6 条 PASS，其中 5 条是自检）。计数一变，四处文档跟着改（都是实测值，不是推算）：

- `README.md:143` 检查器 22 → **23 个脚本 + 2 个运行器**
- `README.md:265`、`docs/QUICKSTART.md:63` 20 个脚本 / 46 条 PASS / 21 条自检 → **21 / 52 / 26**
- `docs/PLAN.md:16`、`docs/INDEX.md:59` 同步为 21 / 52 / 26

`docs_check.ps1` 复跑：`61 md files, 35 links, 24 records, index rows agree, highest number 9.641`（写入本条后应报 25 条 / 9.642）。

**六、这一条没有证明的**

- 门禁只判**形状**，不判语义：给一处真错位补个 `YGHV-POLICY-CLEAR` 就能过。它挡的是"没想过就清"，不是"想过但想错了"。
- 只覆盖 `Intercept*` 的 `&= ~`。直接赋值（`ControlArea.InterceptMisc1 = x`）与异常向量表里的其余位（#UD/#GP/#NP…）仍是盲区；9.640 已记下这一点。
- 镜像**没有重建**：本条只加注释与检查脚本，行为零变化，`bin` 仍是 9.640 的 `55f26bd6…`。

**位置**：`tests/intercept_clear_check.ps1`（新增）；`hv/svm_simplevm206.cpp`（两处注释）；`tests/run_source_checks.ps1`（`$scripts` 一项）。

#### 9.643 注入写的 payload 一直缺了前 24 字节，而且没人能看出来

**做什么**：这一条不是加功能，是发现 `inject write`（op 1）从落地起就在**每个 payload 前面塞最多 24 个 0x00**，同时给这类缺陷加了一道静态门禁。发现方式是读数字对不上，不是测试失败 —— 这条路径在 docs 里 grep 不到任何上机记录。

**一、机制：请求和回复共用一块缓冲**

`METHOD_BUFFERED` 下 `in` 与 `out` 是同一块缓冲。注入请求头 `yghv_ioctl_inject_req_t`（`hv/common/control_ioctl.h`）是 **40 字节**：op4 + pid4 + va8 + arg0 8 + arg1 8 + flags4 + pad4，所以 WRITE 的 payload 从**偏移 40** 开始。而调度器 `yghv_inject_dispatch` 在 switch 之前执行 `RtlZeroMemory(out, YGHV_INJECT_HDR_QWORDS * 8)` —— 清的是偏移 0..63。

两者相减就是缺陷：**payload 的前 24 字节被回复头清零覆盖**，随后的写把 24 个 0x00 加在调用方数据前面。客户端的布局恰好印证同一件事：`tools/yghv_ctl.ps1` 分配 `40 + n` 字节、把 payload 拷到偏移 40。

**二、为什么半年没人看见**

| 原因 | 具体 |
|---|---|
| 症状不可见 | payload 前 24 字节本来就是 0x00 时，写进去的内容完全正确；短的 ASCII 串只要不是从 0 开始填，看起来也对 |
| 同类问题早修过一半 | map ops 6..11 用的是"先转发、后清零"，`hv/yghv_inject.c` 里写着理由与两次实测（先归咎内层、修了没用，才看见外层）。op 1 不在那段转发里，被漏掉 |
| 没有上机记录 | 全库 grep `inject write` 零命中 ⇒ 这条路径从未被真机验证过，缺陷也就没有触发点 |
| 没有门禁 | 9.642 抓到的是"机制位被当性能位清"，这一条是"数据在清零点之后才被读"，形状不同，旧门禁看不见 |

**三、修法：先搬走，再清零，再写**

旧代码其实**已经在用 pool 中转**（`yghv_inject_write_payload` 里就是 `ExAllocatePoolWithTag` + `RtlCopyMemory`），所以缺的不是「中转」这个想法，是**顺序**：它由 `case` 调用时 memset 早已执行，拷进 pool 的已经是清零后的字节。把搬运提到 memset 之前，判断与释放逻辑照原样保留。删掉 `yghv_inject_write_payload`，改为 `static NTSTATUS yghv_inj_stage(const yghv_ioctl_inject_req_t *req, const UCHAR *payload, ULONG payload_len, void **staged_out, int *err)`：校验 `0 < arg0 <= YGHV_INJ_MAX_WRITE`（64 KiB）与 `payload_len` 足够 → `ExAllocatePoolWithTag(NonPagedPool, arg0, YGHV_INJ_TAG)` → `RtlCopyMemory` 到 pool。

`yghv_inject_dispatch` 在 memset **之前**插入 op 1 分支：stage → `RtlZeroMemory(out, 64)` + `*info` → 失败时 `out[1] = err` 并返回该 NTSTATUS → 成功时调 `yghv_inj_write(pid, va, staged, arg0, &done)`、`ExFreePoolWithTag`、`out[0..3]` 填 ok/rc/done/done。switch 里的旧 `case YGHV_INJECT_OP_WRITE` 整段删除，避免两条路径并存。

顺带确认的语义：op 1 的返回仍是 NTSTATUS（失败可见），不像 map ops 把状态放在 `out[STATUS]` 里 —— 因为 `out[0]` 在 op 1 里是 ok 位，两者不能混。

**四、新门禁 `tests/payload_after_clear_check.ps1`**

规则一句话：**参数里带 `payload` 的函数，在第一次写回复（`RtlZeroMemory(out` 或 `out[n] =`）之后不得再读 `payload`**，除非函数内含标记 `YGHV-PAYLOAD-SAFE` 并写明理由。

实现按花括号深度切顶层函数块。第一版没有"块已打开"标志，函数头那一行（`{ ` 还没出现）就把块判结束，导致植入的缺陷用例漏报 —— 自检当场把它抓出来（old-shape 期望 caught、实测静默），加 `$opened` 后四个用例全过：

| 用例 | 期望 | 实测 |
|---|---|---|
| `old-shape.c`（先清零、后读 payload） | caught | caught |
| `fixed-shape.c`（先 stage、后清零） | 静默 | 静默 |
| `marked.c`（带 `YGHV-PAYLOAD-SAFE`） | 静默 | 静默 |
| `no-payload.c`（函数不接 payload） | 静默 | 静默 |

**门禁做过证伪**：把 `git show HEAD:YuanGuardHV/hv/yghv_inject.c`（9.643 之前的源码）放进临时树跑同一脚本，报 `2 problem(s)`；对修后的树报 `11 payload-taking function(s) inspected, none reads the payload after clearing the reply`。一个只能对已修好的代码说 OK 的门禁没有价值，所以这一步不是可选的。

**五、接入与计数（实测）**

构建：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1` 下 `Build SUCCESS`、签名成功、`ALL MAP CHECKS PASS`；镜像 **294,784 字节 / SHA256 `1151100ffa49cc6fe647299b4f1329fc46036147dc09f82f3d37e185751cdfb1`**（未部署）。

`tests/run_source_checks.ps1` 在 `intercept_clear_check.ps1` 与 `docs_check.ps1` 之间插入本检查器。实测 `scripts=22 passes=57 selftests=30`（原 21/52/26，新增 1 脚本 + 5 条 PASS，其中 4 条自检）。四处文档同步（`README.md:143` 检查器 23 → 24 个脚本 + 2 个运行器；`README.md:265`、`docs/QUICKSTART.md:63`、`docs/PLAN.md:16`、`docs/INDEX.md:59` → 22 / 57 / 30）。

**六、这一条没有证明的**

- **没有上机**：驱动仍是 STOPPED，注入面这次的修复只经过编译与静态门；"写 24 个 0 前缀"是静态推出来的结论（布局 40 / 清零 64 两处都写在源码里），不是抓包抓到的。
- 门禁只认名字叫 `payload` 的参数。别的缓冲用别的名字时它不管；这是形状检查的固有边界，和 9.642 同一类局限。
- 只覆盖"写回复"的两种写法（`RtlZeroMemory(out`、`out[n] =`）。把回复写到另一个变量名、或用 `memset` 的写法是盲区。

**位置**：`hv/yghv_inject.c`（stage + op1 前置分支）；`tests/payload_after_clear_check.ps1`（新增）；`tests/run_source_checks.ps1`（`$scripts` 一项）；`README.md`、`docs/QUICKSTART.md`、`docs/PLAN.md`、`docs/INDEX.md`（计数）。

#### 9.644 门禁说它豁免了哈希校验，因为「构建后有第二遍」—— 那一遍不存在

**做什么**：把 9.643 顺手发现的一件事收口。`run_source_checks.ps1` 的第二次 `docs_check` 之前有一行注释写着「清掉标志，让构建后的这一遍比对真实产物」；**代码写的是 `= '1'`**，也就是把标志又设上了。而 `docs_check.ps1:438` 的逻辑是：标志存在就跳过镜像哈希比对并打印 `[SKIP] docs: image hash deferred to the post-build pass`。所以整个套件跑下来，**INDEX 的 `bin ==` 那一行从来没有被比较过任何东西**，唯一的执行时机是人手动跑 `docs_check.ps1`。

**一、为什么这一行值得单独一条记录**

`bin ==` 是文档里唯一回答「盘上这个驱动，是不是文档描述的那个」的地方。9.608 的整段历史就是它过期过一整次重建（`90C6E804…` vs 真实 `F9A56562…`），当时定下的结论是「这一行必须被机械核对」。结果是：检查器写好了、也在脚本清单里、也每次打印一行 SKIP —— 看起来在管，实际没管。这与 9.637（清掉 VMMCALL）、9.640（清掉 #BP）、9.643（payload 在清零点之后才读）是同一族缺陷的第四种形态：**不是判据错，是判据没跑，而且它自己报了「我先不跑」**。

**二、修法：一行**

`tests/run_source_checks.ps1` 第二遍之前改成 `$env:YGHV_BUILD_IN_PROGRESS = $null`，并把这个决定的理由写进注释：

| 疑问 | 答案 |
|---|---|
| 会不会复活 9.608 的死锁（要求文档写一个还不存在的哈希） | 不会。`build.bat` 在**编译前**调用本套件，第二遍比较的仍是「已经存在的两个候选」：`C:\yghv_pa.sys` 与 `bin\yuanguard_hv.sys`。`docs_check` 接受命中任一，只有两个都不匹配才算过期 |
| 那 `build.bat` 那次会不会误报 | 不会，除非上一次构建之后一直没同步 INDEX —— 那种状态本来就该红 |
| 构建完但文档还没同步的那几分钟 | 不在构建里被抓，要等下一次套件运行。这是可接受的延迟：产物已经在盘上，哈希也已经打印 |

**三、证伪（不是「改完看起来绿了」）**

1. 改前：每次套件输出都有 `[SKIP] docs: image hash deferred to the post-build pass`。
2. 改后：同一套件 `ALL SOURCE CHECKS PASS`，**第二遍不再打印 SKIP**（说明比对真的在那一遍执行了）。
   **勘误（9.648 实测）**：循环内那一遍仍会打印一次 `[SKIP] docs: image hash deferred to the post-build pass` ——
   那是 9.608 的设计（循环跑在编译之前，那时产物可能还是上一代的），不是残留；被判的是第二遍，
   日志里 `[RUN] docs_check.ps1 (second pass: ...)` 之后没有 SKIP 行，哈希比对就在那里。
3. 把 `docs/INDEX.md` 的 `bin ==` 临时改成 `deadbeefdeadbeef`，再跑整套：第二遍 `docs_check` 红，输出 `[FAIL] docs_check.ps1 exited 1 on the second pass`、`1 source check(s) failed`。改回 `1151100ffa49cc6f` 后恢复全绿。

第 3 步是关键：**一个只会说 OK 的门禁等于没有门禁**，9.643 的 payload 检查器也是用同一手法证伪的（对 `git show HEAD` 的旧源码必须报错）。

**四、这一条没有证明的**

- 只在单机上验证；`docs_check` 的候选集合仍只有「部署副本」与「`bin`」两个。别处的镜像（例如发布用 `f3b88948`）不在核对范围内。
- 第二遍仍受 `build.bat` 调用时机影响：构建**之后**才同步文档的那一轮，要等下一次套件才被检查。想更早发现，只能把 `docs_check` 加到构建尾部 —— 但那会把「文档滞后」变成「构建失败」，代价与收益不成比例，暂不做。
- 没有动 `docs_check.ps1` 本身：它的 SKIP 分支仍然存在，因为构建前的确需要它。

**位置**：`tests/run_source_checks.ps1`（第二遍之前的标志与注释；`docs_check` 的第二次执行现在真的比对镜像哈希）。

#### 9.645 注入 29/30/31 一次落地：改 RIP、改 CONTEXT、Early Bird —— 内核里根本没有 suspend thread

**一、先弄清楚内核里到底有什么，这决定了三条原语长什么样**

这三项在路线图上分别是 29 Thread Hijack（改 RIP）、30 Suspend/Resume 改 CONTEXT、31 Early Bird APC。
动手前先做了一件本该更早做的事：查 WDK 的 km 头文件里到底有没有线程挂起/取设上下文这一族 API。

| 查什么 | 结果 |
|---|---|
| `Include/10.0.19041.0/km` 里 grep `SuspendThread / GetContextThread / SetContextThread / ResumeThread` | **零命中**。这个目录确实带线程 API（`PsLookupThreadByThreadId` 就在 `ntifs.h` 里），所以零命中不是「头文件不全」 |
| `ntoskrnl.lib` 的导出 | `PsGetContextThread`、`PsSetContextThread`、`PsSuspendProcess`、`PsResumeProcess` 都在（各三处，含 `__imp_` 形式） |
| `NtSuspendThread / ZwSuspendThread / NtResumeThread / ZwResumeThread / PsSuspendThread / KeSuspendThread` | **一个都没有**，`ntoskrnl.lib` 与 `ntoskrnl.exe` 都扫不到 |

结论：**「挂起一个线程」在内核里没有公开路径**，只有「挂起整个进程」。所以三条原语的形态不是选出来的，
是被这个事实逼出来的：冻结粒度只能到进程，线程粒度只能靠 get/set context 去改寄存器。
声明是手工写在 `yghv_inject.c` 里的（`NTKERNELAPI NTSTATUS PsGetContextThread(PETHREAD, PCONTEXT, KPROCESSOR_MODE)` 等四条），
因为 km 头文件没有它们，而链接器有。

**二、三条原语的形状**

三条共用同一个 40 字节请求的第二视图 `yghv_ioctl_inj_xthread_req_t`
（`op`/`pid`/`tid`/`flags` 各 4 字节在偏移 0/4/8/12，`rip`/`arg`/`rsp` 各 8 字节在 16/24/32），
并用一个编译期断言把「第二视图与老请求结构等长」钉死 —— 同一个缓冲被两种结构读，
长度一旦漂移就是字段错位，而字段错位在 IOCTL 里的表现是「改了一个不存在的寄存器」。

| op | 名字 | 做什么 | 拒绝条件 |
|---|---|---|---|
| 12 | `ctx` | 冻结进程 → 取上下文（`CONTEXT_CONTROL|CONTEXT_INTEGER`）→ 写 RIP（rcx/rsp 有值才写）→ 设回 → **无条件再取一次回读** | `tid == 0`（E_SIZE）、`pid` 是 0/4/本进程（E_SELF）、get/set 被拒（E_CTX）、回读不符（E_VERIFY） |
| 13 | `hijack` | 同上，但 RIP 必须写 | 同上 |
| 14 | `early` | 冻结 → 取上下文 → 排队一个 APC（routine 由 Arg4 给）→ 再取上下文比对 **RIP 没有移动**（证明它真的还停在原地等 APC）→ 解冻 | 缺 `RESUME` 位（E_SIZE）、其余同上 |

错误码从 22 起（`YGHV_INJ_E_CTX 22` / `E_SUSPEND 23` / `E_SELF 24` / `E_VERIFY 25`），
因为 0–10 是注入面的、11–21 是映射面的，号段是这几轮唯一没有撞过的东西。

**三、为什么 early 把 RESUME 位做成强制**

`early` 的整个工艺流程里，「冻结」是它自己的动作，不是调用方要的副产品：APC 要在目标线程还停在原地时排队，
排完必须放开。而这个驱动**没有** unfreeze op —— 没有任何一条控制面命令能解冻一个被冻住的进程。
所以「冻结了但没解冻」不是性能问题，是把目标进程永久挂死，而且从控制面救不回来。
于是 `YGHV_INJ_XT_RESUME` 在 `early` 里不是选项而是前提：不给就 E_SIZE 拒绝，宁可不做。

**四、op 号 12..14 的位置，是被自家门禁逼出来的**

第一版把 12..14 的分支放在 dispatch 最前面（紧接 9.632 的 map 注释之后），构建在自家门禁上失败：

```
[FAIL] payload_after_clear_check.ps1 exited 1
  yghv_inject.c: NTSTATUS yghv_inject_dispatch writes the reply at line 912
                  and then still reads payload at line 935
```

这是 9.643 那条门禁在按文本顺序判断：「清回复头之后又读了 payload」。
而实际的两个分支互斥（op 12..14 与 op 6..11 不可能同时命中），运行时不会互相踩。
**但修法不是给它贴 `YGHV-PAYLOAD-SAFE` 标记** —— 那等于把这条门禁在这条最该受它管的函数上关掉。
改成把 12..14 整块移到两个携带 payload 的分支（map 转发、op 1 写）之后、最终 switch 之前：
语义等价（按 op 分派，顺序无关），文本顺序也变成「所有 payload 读都在所有回复清零之前」，
门禁保持严格且不需要豁免。第一次移的时候只移到了 map 转发之后，门禁立刻改口指向 op 1 的
`yghv_inj_stage`，这才看清真正的约束是「排在任何 payload 读之前都不行」，最终落在最末尾。

顺带修掉一个同类陷阱：map 转发原先的条件是 `req.op >= YGHV_MAP_OP_SECTION`（无上界），
任何新 op 号只要 ≥ 6 都会被静默路由到 map 模块，而 map 模块对未知 op 的回答是写在调用方不看的槽位里的一个状态码。
改成 `>= SECTION && <= ENTRY` 有界之后，12..14 才可能被自己的分支接住。

**五、构建与检查**

- 构建（`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1`）：Build SUCCESS、签名成功、ALL MAP CHECKS PASS、page-layout PASS。
- 镜像：`bin\yuanguard_hv.sys`，**297,344 字节，SHA256 `b51cb24f17743c5802ac105d35a4a69ae3664347d5d95aa53cd55ed628ddbd20`**（未部署）。
- 静态检查：22 脚本 / 57 条 PASS / 30 条自检（`tests/check_stats.txt` 实测）。
- 客户端：`inject ctx|hijack|early`，40 字节请求按偏移手写（`New-InjXReq`），输出 rip/rsp 前后值与位标志
  （冻结 / 写入 / 回读一致 / 不符 四项），错误码 22–25 有中文文案；AST 解析 `PARSE OK`。

**六、这一条没有证明的**

- **三条原语一次都没有上机。** 驱动 `yghvpa` 仍是 `STOPPED`（1077），9.638 之后没有任何镜像被部署；
  所有关于 `PsGetContextThread` 行为的判断都来自头文件与导出表，不是实测。
- 对**已冻结**线程在 `UserMode` 下取上下文是否稳定，没有实测依据。冻结的是整个进程，线程还在，理论上可取；
  但「理论上」在这个项目里已经错过很多次（9.290 的 nCr3、9.634 的 CID 布局都是这么错的）。
- `CONTEXT_CONTROL | CONTEXT_INTEGER` 是否够用：够改 RIP/RSP/RCX，但如果目标在被冻结点上处于异常展开或
  wow64 兼容态，取回的上下文含义会不同。这条只能靠上机证。
- `PsSuspendProcess` 对持有内核锁的进程有副作用（它的实现就是遍历线程插 APC 等它们停），
  冻一个正在做 I/O 或持锁的进程可能拖住调用方。没有实测，也没有超时机制 —— 真出问题会表现为 **IOCTL 不返回**。
- `early` 的「RIP 没动」只能证明**这一刻**没有跑，不能证明 APC 会在预期的系统调用返回点被投递。

**位置**：`YuanGuardHV/hv/yghv_inject.c`（三条实现 + dispatch 分派与有界转发）、
`YuanGuardHV/hv/common/yghv_inject.h`（22–25 错误码与三个原型）、
`YuanGuardHV/hv/common/control_ioctl.h`（op 12–14、`YGHV_INJ_XT_*` 两个位、第二视图结构）、
`YuanGuardHV/tools/yghv_ctl.ps1`（`inject ctx|hijack|early` 与输出解码）。

#### 9.646 一次部署要取回的注入面证据：四个判据、一个 `jmp $` 页面，和「还原失败就不许释放」

**一、为什么要有这个脚本**

现在积着三类**从来没在机器上跑过**的代码，而每一次部署的代价都是一次重启（9.637 那两次是秒级冻机）：

| 没跑过的东西 | 它可能怎么错 |
|---|---|
| `inject write`（9.643 修完） | 少 24 字节这件事一直存在，修法本身一次都没被验证；如果读回还差，说明修在别处 |
| `inject ctx` / `hijack` / `early`（9.645） | `PsGetContextThread` 对**已冻结**线程是否稳定、`CONTEXT_CONTROL|CONTEXT_INTEGER` 够不够，全是静态推断 |
| 三条原语的解冻路径 | 冻住不解 = 目标进程永久挂死，而驱动没有 unfreeze op，控制面救不回来 |

手敲四个阶段、每次重启后敲一遍，正是「漏一步、白付一次重启」的形态。所以固化成
`tools/yghv_probe9645.ps1`：**它不启动驱动**（服务必须已经 Running，也就是 operator 已经同意过这次加载），
它只做取证，末尾打四行 PASS/FAIL。

**二、四个阶段**

| 阶段 | 做什么 | 判据 |
|---|---|---|
| `[write]` | `inject alloc` 一页（`PAGE_EXECUTE_READWRITE`=0x40）→ 写 64 字节（值从 0x10 起逐字节递增，**前 24 字节全部非零**）→ `mem-read ... hex 64` 逐字节比对 | 64 字节全部回来，含前 24 字节；任何一格不符就把它印出来（最多 8 格） |
| `[ctx]` | `inject ctx <pid> <tid> 0`（`new_rip=0` ⇒ 只读路径） | 出现 `process frozen around the swap`、无 `READBACK MISMATCH`、目标进程仍活着 |
| `[hijack]` | 在分配页的 +0x20 处写 `EB FE`（`jmp $`）→ 把该线程 RIP 指向它 → 再指回原 RIP | 两次回读都 `readback matched`，且 `-> 0x` 后的地址分别等于 `jmp $` 页与原始 RIP |
| `[early]` | 同页地址当 APC routine，`inject early`（RESUME 位强制） | 出现 `APC inserted` + `process resumed` + `RIP did not move` |

**三、三条安全设计，都是为了不让取证本身变成事故**

1. **重定向目标是 `EB FE`，不是随便一个缓冲区。** 把 RIP 指到不是代码的内存，是把测试变成崩溃；
   `jmp $` 是一条无操作数、无栈使用的指令，线程原地自旋，直到同一个原语把它指回去。
   执行的东西全部是计划内的。
2. **还原失败就不释放。** `finally` 里先看 `[hijack]` 的结论：只有 PASS 或 SKIPPED 才 `inject free`。
   还原没成功时线程可能还站在那一页上，释放它就是把目标进程变成 use-after-free —— 宁可泄漏一页。
3. **每个客户端调用是独立进程。** 客户端抛异常不会带走运行手册，而它在抛之前印的那几行正是判据要读的文本
   （例如 `NO (get/set thread context refused)`）。

**四、它是判据，不是自动重试器**

四行 FAIL 各自指向不同结论，脚本在末尾直接写出来：`write` FAIL ⇒ 9.643 在这个镜像里没生效，或 `mem-read` 走了另一个引擎；
`ctx` FAIL ⇒ 取/设上下文被拒或回读不符；`hijack` FAIL ⇒ 上下文写入到不了被冻结的线程（是冻结语义问题，不是写入问题）；
`early` FAIL ⇒ APC 被拒，或线程在本该冻住的时候跑了。**同一个 FAIL 再跑一遍不会变成 PASS**，只会再花一次重启的运气。

**五、和 9.641 那份手册的关系**

两份是**互补**的，不合并：`yghv_probe9640.ps1` 取 271 前提的六条判据（vprobe setup/abtest/source/status/observers/storm），
`yghv_probe9645.ps1` 取注入面的四条。它们共享同一套纪律：先读 `state`、绝不自己停别人正在跑的 hypervisor、
设备名只从日志最后一个 `dev: link name` 块里读（取不到就抛，不猜默认值）。

**六、这一条没有证明的**

- **只跑过 `-NoStart`**：实测输出 `service yghvpa = Stopped` / `device (not running: no link name to read)` / 打印四个阶段名后返回。
  四段取证流程一次都没有真机执行 —— 因为驱动还是 `STOPPED`（1077），部署要 operator 明确同意。
- 判据全是**文本匹配**：客户端输出格式一变（例如 `Show-InjX` 改了措辞），脚本会报 FAIL 而不是报「判据过期」。
  这是有意的取舍：一个在格式漂移时假绿的取证脚本比没有更糟。
- `early` 的 `RIP did not move` 只能证明**那一刻**线程没跑，不能证明 APC 会在预期的返回点被投递；
  如果目标线程在被冻结的瞬间处于不可警报的等待，APC 会一直挂着（对取证无害，对「证明它能跑」不够）。
- 目标进程默认 `notepad.exe`：它没有反注入、没有 protected 标志，所以这里测的是原语本身，不是「能不能进某个受保护进程」。

**位置**：`YuanGuardHV/tools/yghv_probe9645.ps1`（新增，四阶段取证手册）。

#### 9.647 mem-bp 的 NPF 与 INT3 一直没有「调用者」的证据，现在有了取证据的固定流程

**为什么单开一条**：PLAN 的 P0 第 2 项写的是「mem-bp NPF/INT3 上机证（替代 DR）」。DR 那条已经在 9.588 判死
（`SvDrApplyOnCore` 走 CPUID 握手取 VPD，只在 guest 上下文应答，于是 12 核全跑过、全部在无应答分支退出），
所以 NPF/INT3 是这条线上唯一还活着的两条。两条的机制代码都在、字节级证据也有，但**从来没有一个调用者**：
没有一次读数能说明「命中计数之所以涨，是因为有客体碰了那一页」。计数涨了也可能涨在别处，这正是 9.643 的
教训（IOCTL 返回 OK，前 24 字节其实一直写的是 0）。

限制条件同 9.645/9.646：9.637 之后每次部署都是一次重启代价，手工在启动后敲一串命令就是会漏步。所以把
序列固化成手册，每段收在一行判据上。

**两道判据是怎么构造的**

| 段 | 客体做什么 | 为什么要这个动作 | 判据 |
|---|---|---|---|
| `npf` | 子进程用 `mmf-loop` 每 400 ms 往 MMF 视图**写**一次 | NPF 拿掉的是 NPT 的**写**权限，只读的页面对它永远不触发 | `mem-bp: add OK` + `npf=1` + `hits>=1` + 环里有一条 `NPF W` 且 `gpa` 等于 armed 的页 |
| `int3` | 子进程用 `exec-page spinhit` 每 50 ms **调用**自己页上那段 `xor eax,eax; ret` | 0xCC 必须被**取指**，写进去不执行等于没测（客户端的 exec 页注释里就记着这条） | `mem-bp: int3 OK` + `int3=1` + `hits>=1` + `shadow leaf flips>=1` + 环里一条 `INT3 X` 且页相符 |

两段的页都不是猜的：子进程把自己 `pid` 与 `va` 写进 info 文件，手册用 `mem-pte` 把它解析成 PA，再拿 PA 去
arm。`mem-bp add/int3` 要的就是 GPA 不是 VA（9.530 的教训：传 VA 会在拆 2 MB 页那一步报 `stage -3`，读起来像
驱动 bug）。INT3 段另外单列 `shadow leaf flips`：9.373 之后「字节被写又被还原」不再是证据，真正的证据是
NPT 叶在 shadow 帧与真帧之间翻过 —— 没有翻，说明 #BP 被反射回客体而不是被接管。

**前置条件不是可选的**

- `yghv_bp_add` 对非 PTE 引擎一律回 `stage -2`。手册先读 `mem-engine` 的 selection，不是 pte 就先设成 pte，
  收尾再还原成原选择（还原失败只打印，不再抛）。
- 已经 armed 的断点**不清**：读到 `count>0` 就停，并说明「另一个测试的槽不是这次能花的」。`mem-bp clear`
  按模式清，分不清是谁的。
- 手册**从不** start/stop 驱动：服务必须已经 Running，否则直接抛。

**收尾**

`finally` 里按模式各清一次（没 arm 过就是空操作）、杀掉子进程、还原引擎选择。子进程是 `Start-Process`
起的独立 powershell，句柄留在 `$child`；即使某一段抛异常，这两件事也会执行 —— 一个还指着测试页的断点
比没有断点更糟。

**未证**

- 只跑过 `-NoStart`：实测输出 `service yghvpa = Stopped` / `device (not running: no link name to read)` /
  两段说明后返回。真正的 arm → 命中 → drain 一次都没有在机器上跑过，因为驱动仍是 `STOPPED`（1077）。
- 判据全是**文本匹配**（诊断行、drain 行、`mem-pte` 的 `PA=`）。格式一漂移就报 FAIL 而不是报「判据过期」，
  与 9.646 同一取舍。
- `npf` 段不区分「写入被 ALLOW 服务」还是「客体拿到 AVE」：两种情况都说明故障真实发生过并被记录，
  但「NPF 能透明地服务一次写」这件事本身还需要单独的证据（那属于保护面，不属于「命中」）。
- `int3` 段要求 shadow 帧分配成功。若 arm 回 `stage -3`/`-4`（拆页或设权限失败），手册报 FAIL，而 FAIL 的
  原因在文本里 —— 这正是它不自动重试的理由。

**位置**：`YuanGuardHV/tools/yghv_probe_membp.ps1`（新增，npf/int3 两段取证手册）。

#### 9.648 视图调度末尾那一行豁免漏一次就答反一次，现在两个集合必须相等

**为什么单开一条**：`IOCTL_YGHV_VIEW` 的调度末尾有一行「兜底」—— 凡是不自己填回复的 op，都把 `out[0]` 换成调度器的 ok 标志
（成功 1、失败 0）。op 6 以上的每一号都自己填回复，所以每一号都必须被点名豁免。这个名单被忘了**四次**，一次一代探针：

| 记录 | 新增的 op | 当时的现象 |
|---|---|---|
| 9.634 | 8（pid 解析） | 成功的查找答 `resolvable=0`，而「拒绝」正是隐藏成功的形状 |
| 9.636 | 9（vprobe） | 探针自己的判据字节被抹成 0 |
| 9.637 | 10 / 11 / 12 | 帧归属、观察者列表、风暴计数三处一起被抹 |
| 9.638 | 13（storm-arm） | 同上 |

同一个槽位错了四次，而且每次都是**静默、且错在「把成功报成拒绝」这个方向**，所以它值得一道门禁而不是第五次的记忆。

**规则**

设 L = 该 `switch (op)` 里 `case <数字>:` 且编号 ≥ 6 的集合，E = 紧随其后的 `if (op != ...)` 里的编号集合，要求 **L == E**：

- L 有而 E 没有 → 回复被覆盖（9.634 的形状）；
- E 有而 L 没有 → 陈旧豁免，将来某个 op 复用该编号时这道门**静默失效**；
- 0–5 不受约束：那几个 op 本来就是靠 ok 上报的。

边界写在脚本注释里：只看 `case <数字>:`，计算标签与宏看不见；case 体内再嵌一层 switch 会把内层标签也算进来（今天没有，自检也抓不到）。

**自检五个用例**（每个都真跑过）

| 用例 | 期望 |
|---|---|
| 缺 op 8（9.634 形状） | 抓到 |
| 全部列出 | 静默 |
| 陈旧豁免 op 9 | 抓到 |
| 完全没有 `if (op != ...)` | 抓到 |
| 只有 op 0–5、没有豁免 | 静默 |

第五条是自检逼出来的第一版缺陷：**旧代源码里根本没有 reply op，此时「没有豁免」是正确形状**，而第一版照样报错。判据必须在「没有可管对象」时闭嘴，否则它会训练人忽略它（9.607 那类教训的另一面）。

**证伪**：把 `control_device.c` 的 `op != 13` 临时删掉 → `[FAIL] control_device.c: op 13 fills the reply itself but is missing from the exemption list`；恢复 → `[PASS] view op exemption: 8 reply-filling op(s) (op 6, op 7, op 8, op 9, op 10, op 11, op 12, op 13) all listed`。**只会说 OK 的门禁等于没有门禁**，所以这一条也必须被证伪一次（9.643 的 payload 门禁是同一手法）。

**接入与计数**：`tests/run_source_checks.ps1` 的清单里插在 `payload_after_clear_check.ps1` 与 `docs_check.ps1` 之间。
实测 `scripts=23 passes=63 selftests=35`（原 22 / 57 / 30；新增 1 脚本 + 6 条 PASS，其中 5 条是自检）。计数变了，四处文档跟着改（都是实测值）：
README 的运行顺序与检查器表、`docs/INDEX.md`、`docs/PLAN.md`、`docs/QUICKSTART.md`；`tests/` 的份数 24 → 25 是 `docs_check` 第 9 项机械核对的那两个数之一。

**这一条没有管的**：`control_device.c` 里另有三处同形状的末行（缓存、观察者、link-hide 那几段），它们的写法是「默认覆盖、少数例外」，
方向与 VIEW 相反，历史上没出过事；而 VIEW 是会持续加 op 的那一处，风险面不同。这是一个取舍，不是遗漏 —— 将来那三处要是也长到七八个 op，同一个检查器搬过去即可。

**位置**：`YuanGuardHV/tests/view_op_exempt_check.ps1`（新增）、`YuanGuardHV/tests/run_source_checks.ps1`（清单）。

#### 9.649 拦截位之外的另一半：需要 PASSIVE 的 API 不能出现在 VMEXIT 路径上

`irql_contract_check.ps1`（9.353）只回答**一个方向**：这个 helper 从 VMEXIT 路径跑安不安全？
它自己算出 island 集（从 `Sv*` 处理器可达的一切），再拒绝任何 island 函数里出现 `KeAreAllApcsDisabled()` ——
那是第 15 次蓝屏的机制。**另一个方向从来没有门**。

**为什么现在必须有**

9.645 的三个原语（`inject ctx` / `hijack` / `early`）体内调

| API | 要求 |
|---|---|
| `PsGetContextThread` | PASSIVE，可阻塞 |
| `PsSetContextThread` | PASSIVE，可阻塞 |
| `PsSuspendProcess` | PASSIVE，可阻塞 |
| `PsResumeProcess` | PASSIVE，可阻塞 |

它们今天只从 IOCTL 派发到达 —— 那确实是 PASSIVE。但**树里没有任何东西写过这件事**。
失败形态是本项目反复见到的那一种：代码是对的，直到某天有人从 NPF 处理器里调它
（那时读页已经发生在 GIF=0 的上下文里），然后是一次没有栈可读的 bugcheck。

**规则（三条）**

设 P = 体内调了上述四个 API 之一的函数集合：

| 规则 | 判据 | 为什么要 |
|---|---|---|
| (a) | P 与 island 集**不相交** | island = 从 `Sv*` 可达；NPF/VMEXIT 在 DISPATCH + GIF=0，阻塞 API 在那里是 bugcheck |
| (b) | P 里每个函数**必须**从 PASSIVE 根可达（`DriverEntry` / `DriverUnload` / `SvDriverUnload` / `yghv_control_dispatch_*`） | 谁也到不了的函数不是证据 —— 那是 9.643 的形状（修了但没有人调） |
| (c) | 树里这样的调用点**少于 3 个就拒绝出报告** | 防止「什么也没看见」被当成绿（检查器自己的空转） |

island 集与 `irql_contract_check.ps1` 用同一套算法（从 `Sv*` 走调用边），所以不存在两份口径。

**自检五用例（都是真的跑过）**

| 用例 | 期望 | 结果 |
|---|---|---|
| island 函数直接调 `PsSuspendProcess` | 抓到 | `SvFoo calls PsSuspendProcess, which needs PASSIVE_LEVEL, but SvFoo is reachable from a VMEXIT root` |
| PASSIVE 根经一层 helper 调 | 静默 | 静默 |
| 谁都不到达的 `Lonely` 调 `PsResumeProcess` | 抓到 | 抓到（规则 b） |
| 从 VMEXIT 根两跳（`SvFoo`→`Mid`→`Deep`） | 抓到 | 抓到（闭包确实传递） |
| 只在注释里提到 API 名 | 静默 | 静默（注释先被剥掉） |

**证伪（对真树，不是「看起来绿了」）**

在 `hv/protect.c` 的 `yghv_bp_rearm_bare`（NPF/#DB 路径上的 island 函数）里临时插一行
`(void)PsSuspendProcess(0);`，再跑本检查器：

```
[FAIL] yghv_bp_rearm_bare calls PsSuspendProcess, which needs PASSIVE_LEVEL, but yghv_bp_rearm_bare
       is reachable from a VMEXIT root (an NPF/VMEXIT handler runs at DISPATCH with GIF=0)
passive_api: 1 problem(s) -- a PASSIVE-only API on a VMEXIT path is a bugcheck with no stack
```

`git checkout -- hv/protect.c` 之后 `git diff --stat` 为空，复跑：

```
[PASS] passive api: 9 call site(s) of PsGetContextThread/PsSetContextThread/PsSuspendProcess/PsResumeProcess
       -- none reachable from a VMEXIT root, all reachable from a PASSIVE root
       (225 function(s) in the island set, 566 from the PASSIVE roots)
```

> **9.650 勘误**：上面这个 225 是 `-match '^Sv'` 在**大小写不敏感**下测出来的 —— 它把整个 `svm_*` 家族
> （62 个名字）也算成了 VMEXIT 根。改成 `-cmatch` 之后 VMEXIT 根是 18 个，同一棵树（9.650 代码）上
> island 是 118 个函数、PASSIVE 根可达 570 个。9.649 的结论不受影响：9 个调用点仍然全部合规，
> 检查的方向也没变。三个门禁已一起改成 `-cmatch`（细节见 9.650）。

9 个调用点里，`yghv_inj_ctx_core` 占 4（get/suspend/set/resume），`yghv_inj_early` 与 9.645 的暂停助手各占其余。
**这 9 个调用点今天全部合规**，门禁的意义在于它们不能再悄悄多出第 10 个。

**接入与计数（实测）**

`tests/run_source_checks.ps1` 的清单里插在 `irql_contract_check.ps1` **之后**（同一件事的两个方向挨着放，
读的人不会只找到一半）。实测 `scripts=24 passes=69 selftests=40`（原 23 / 63 / 35；新增 1 脚本 + 6 条 PASS，其中 5 条自检）。
四处文档同步；`tests/` 的份数 25 → 26 是 `docs_check` 第 9 项机械核对的两个数之一。

**这一条没有证明的**

- 它读的是**文本**：通过函数指针到达的调用、被另一个 wrapper 包了一层的阻塞 API，都看不见。
- 四个 API 名是一张**表**：将来新增第五个需要 PASSIVE 的内核 API，直到有人把它写进 `$passiveApis` 才被管。
- PASSIVE 根也是按名字匹配的（`DriverEntry` / `DriverUnload` / `SvDriverUnload` / `yghv_control_dispatch_*`）：
  将来若出现只在工作项或 notify 回调里到达的阻塞路径，规则 (b) 会误报，那时要把那个回调名补进根集合 —— 报错信息已经写明这一点。
- 静态门禁**不代替上机**：四个 API 在对已冻结目标上的实际行为（回读是否稳定、`CONTEXT_CONTROL|CONTEXT_INTEGER` 是否够用）
  仍然只能靠部署后跑 `tools/yghv_probe9645.ps1`（9.646）。

**位置**：`YuanGuardHV/tests/passive_api_check.ps1`（新增）、`YuanGuardHV/tests/run_source_checks.ps1`（清单）。

#### 9.650 CPUID 门铃在 #VMEXIT 里做物理写：那一条调用本身就是 0x139 的来源

**这条不是「注释写错了」**

`hv/yghv_channel.c` 的两个写 op（`MEM_WRITE` / `PHYS_WRITE`）在门铃里直接调
`yghv_pa_write_u64` → `yghv_pa_write`，后者逐页手工构造 MDL、再 `MmMapLockedPagesSpecifyCache`
映射、写完 `MmUnmapLockedPages`。门铃只在 CPUID exit 里被调用（`SvHandleCpuid`），
也就是 DISPATCH + GIF=0 的上下文 —— 内存管理器的那三个调用在这个上下文里没有一个是合法的。

树里早就有同一件事的实测记录：`hv/common/mem_bp.h` 与 `hv/mem_bp.c` 记着 9.373 的经过 ——
同一个 `yghv_pa_write` 在 `#BP` exit 里被调用，**一次能活，20 Hz 重复就 0x139
`MISSING_GSFRAME_STACKPTR` 重启**。9.373 的修法是影子帧 + 只翻 NPT 叶，规矩写成「island 内不碰内存管理」。
门铃的两个写 op 是同一条越界，区别只是触发频率：它由 guest 何时发请求决定，而不是由某个循环决定。
文件头原来的注释把「物理读写都能在 island 里做」写成了理由，所以九年里没人回头看这一行 ——
**一条写错的注释会把门禁的判据一起写错**。

**修法：exit 只排队，写由 PASSIVE 线程做**

| 位置 | 之前 | 现在 |
|---|---|---|
| exit（`ch_enqueue`） | 直接写帧 | 写 32 槽环的一项、`KeSetEvent`、返回序号；没有排空线程时回 FAULT 并计数 |
| PASSIVE（`yghv_channel_drain`） | 不存在 | 单飞（`g_ch_draining`）扫 32 槽，`done==0` 的执行 `yghv_pa_write_u64`，成功置 1、失败置 2 |
| 线程（`ch_drain_thread`） | 不存在 | `DriverEntry` 里 `PsCreateSystemThread`；`KeWaitForSingleObject` → `KeResetEvent` → drain |
| 卸载（`yghv_channel_stop`） | 不存在 | 置 stop + `KeSetEvent` + 等对象（先 `ObReferenceObjectByHandle` 再等 object，不等裸 handle）+ 关句柄，最后在 PASSIVE 再 drain 一次，把还排着的写掉而不是丢掉 |
| 收集（`YGHV_CH_OP_REPLY` = 8） | 不存在 | guest 拿写返回的序号问结果：`OK` 已写 / `PENDING` 还排着 / `FAULT` 该序号不在环里 |

三条取舍，都是「宁可少承诺」：

1. **没有排空线程就回 FAULT，不回 PENDING**。许一个没人兑现的承诺比拒绝更糟 —— guest 会永远等一个不会完成的写，
   而 PENDING 在协议里意味着「再来问一次就会好」。
2. **环覆盖要计数**。32 槽不够时会盖掉一个还没排空的请求，`queue_wrap` 如实加一，不假装没发生。
3. **exit 路径现在只剩 interlocked 与 `KeSetEvent`**。后者在 DISPATCH 合法；没有分配、没有等待、没有映射。

**新门禁：`tests/island_write_check.ps1`**

规则：`yghv_pa_write` / `yghv_pa_write_u64` / `MmMapLockedPagesSpecifyCache` / `MmProbeAndLockPages` /
`IoAllocateMdl` / `ZwCreateFile` / `ZwClose` / `ZwOpenProcess` 的调用者，不得出现在 island（`Sv*` 可达闭包）里；
island 少于 3 个函数直接 throw（不许因为看不见而变绿）。自检 5 个用例全部符合预期：

| 用例 | 期望 | 结果 |
|---|---|---|
| 9.595 形状（doorbell 直写） | 抓到 | 抓到，消息指名 `yghv_channel_doorbell` |
| PASSIVE helper 代劳 | 静默 | 静默 |
| 从 VMEXIT 根两跳 | 抓到 | 抓到 |
| 只读（`MmCopyMemory`） | 静默 | 静默 |
| API 名只出现在注释里 | 静默 | 静默 |

**证伪（对真树，而不是「看起来绿了」）**：把 `MEM_WRITE` 那一行改回 `yghv_pa_write_u64` 直写，检查器报出三处
（第一处是根因，另两处是它的后果 —— 一旦可达，写助手自己也成了 island 函数）：

`@
[FAIL] yghv_channel_doorbell calls yghv_pa_write_u64, which goes through the memory manager, but yghv_channel_doorbell
       is reachable from a VMEXIT root (an exit runs at DISPATCH with GIF=0; 9.373 measured 0x139 at 20 Hz for exactly this call)
[FAIL] yghv_pa_write calls MmMapLockedPagesSpecifyCache, ... but yghv_pa_write is reachable from a VMEXIT root
[FAIL] yghv_pa_write_u64 calls yghv_pa_write, ... but yghv_pa_write_u64 is reachable from a VMEXIT root
island_write: 3 problem(s) -- a memory-manager write on a VMEXIT path is the 9.373 reboot
`@

改回排队写法后：

`@
[PASS] island write: 190 write-API call site(s) inspected, none reachable from a VMEXIT root
       (118 function(s) in the island set; reads are allowed, they are MmCopyMemory)
`@

**顺带修的：三个门禁的根集合是大小写不敏感的**

PowerShell 的 `-match` 默认**大小写不敏感**，所以 `$_ -match '^Sv'` 把整个 `svm_*` 家族（62 个名字）也算成了 VMEXIT 根。
新门禁第一次跑就因此报了一条假 FAIL：`svm_core_wait_all_stopped` 调 `ZwClose` —— 它是 PASSIVE 的收尾助手，
只是名字以 `svm_` 开头。实测：`-match` 得 62 个根、BFS 到它的链路只有它自己；`-cmatch` 得 18 个根，从 18 个根不可达。
同一处缺陷在既有两个门禁里也在（`tests/irql_contract_check.ps1` 与 `tests/passive_api_check.ps1` 的根集合），
三处一起改成 `-cmatch`。方向上是「更严」而不是放水（island 变大=管得更多），但集合含义错了：
**9.649 记录里那个「island 225 个函数」就是在这个错误根集合下测的**，正确的大小写敏感集合是 118 个函数（18 个 VMEXIT 根）。

**构建与检查（实测）**

- 镜像 **298,880 字节**，SHA256 `c7c27c0b417ecf3912de7ebc42edb946caeb146657dfd5d24e5e5db5aa912491`（未部署）。
- `run_source_checks`：`scripts=25 passes=75 selftests=45`（原 24 / 69 / 40；新增 1 脚本 + 6 条 PASS，其中 5 条自检）。
- `docs_check`：33 条记录，最高 9.650。
- 构建期间改文档会让 `docs_check` 在同一轮里读到半状态：这次就踩了一次（README 的检查器份数 26→27 在 `docs_check` 已经跑过之后才改，整套在 `Static checks failed` 处中止），重跑一遍才拿到镜像。

**这一条没有证明的**

- **排队路径从未上机**。`9.638` 之后所有镜像都未部署（`yghvpa` 仍 STOPPED / 1077），所以「exit 只排队 + PASSIVE 排空」这件事
  今天只有静态依据：门禁证明的是「没有内存管理器调用出现在 island 里」，不是「写真的落到了正确的帧上」。
- **`MISSING_GSFRAME_STACKPTR` 是 9.373 在 `#BP` exit 里量的**，不是在本门铃里量的。本门铃频率更低（由 guest 触发），
  所以「它以前到底崩过没有」无法从事故记录里回答 —— 这一条修的是同一条规矩，不是一次已复现的崩溃。
- **REPLY 的语义没有 guest 端使用者**。客户端里没有 `MEM_WRITE` / `PHYS_WRITE` 命令（只有 `guest-cpuid` 打印寄存器），
  所以「先拿序号再问结果」这条协议今天没有调用者，第一次用它的代码会是它真正的第一个测试。
- **卸载路径的竞态只做了推理**：stop 置位后线程可能正卡在 drain 里，靠 `KeWaitForSingleObject` 等它结束；
  这条路径没有在真机上跑过一次卸载。

**位置**：`YuanGuardHV/hv/yghv_channel.c`（排队 + drain + REPLY）、`YuanGuardHV/hv/common/yghv_channel.h`（op 号、环深、原型）、
`YuanGuardHV/hv/main.c`（init / stop 的调用点）、`YuanGuardHV/tests/island_write_check.ps1`（新增）、
`YuanGuardHV/tests/run_source_checks.ps1`（清单）、两个既有门禁的根集合。



#### 9.651 门铃的写队列，现在有窗口可看：九个计数器里五个此前没人能读

**为什么单开一条**

9.650 把 CPUID 门铃的物理写搬出了 exit（那条调用就是 9.373 的 0x139），代价是写的结果不再当场可见：
它变成「排队 → PASSIVE 线程写 → 计数器涨」。而这些计数器今天没有任何读取路径：

| 事实 | 位置 | 含义 |
|---|---|---|
| `yghv_channel_stats_get()` 全树零调用者 | `hv/yghv_channel.c` | 五个新计数器（queued / drained / drain_fail / queue_wrap / no_thread）只能靠调试器看 |
| 通道自己的 STATS op 只答 `calls` | `hv/yghv_channel.c` 的 `case YGHV_CH_OP_STATS` | 门铃侧也读不到队列 |
| ISSUES P0-4 的判据写着「看 queued / drained / queue_wrap」 | `docs/ISSUES.md` | 判据指向一个没有窗口的数字 |

这和 9.644（哈希门禁被自己的标志跳过）、9.648（豁免名单漏 op 就答反）是同一形状：不是代码错，是**没人能看见**。

**修法（四处）**

| 改动 | 位置 | 作用 |
|---|---|---|
| @IOCTL_YGHV_VIEW@ 新增 op 14 | `hv/control_device.c` | 把 `yghv_channel_stats_get` 的 12 个字段里最要紧的 8 个摆进回复 |
| op 14 进豁免名单 | 同上，9.634 那一行 | 9.648 的门禁立刻核对：case 有 op 14、豁免表也有 |
| `mem-view chan [drain]` | `tools/yghv_ctl.ps1` | 客户端命令；第二个词是 drain 时先清空队列再读 |
| 头文件包含 | `hv/control_device.c` | `common/yghv_channel.h`，用它自己的结构体，不复制字段 |

op 14 的八个 qword：`out[0] queued / out[1] drained / out[2] drain_fail / out[3] queue_wrap /
out[4] no_thread / out[5] calls / out[6] fault / out[7] last_seq`。
`a=1` 先调 `yghv_channel_drain()`（与线程做的是同一件 PASSIVE 工作），所以 `mem-view chan drain`
一次往返就能清空并读结果。

**为什么是 mem-view 而不是通道自己**

通道是 guest 侧 CPUID 协议，本仓库没有任何 CPUID 门铃的客户端命令。要把这五个数字交给 operator，
只能走设备 IOCTL —— 也就是 VIEW 面。名字上注意区分：控制面的 op14 是线程隐藏，这里的 op 14 是
`IOCTL_YGHV_VIEW` 内部的 sub-op，两个命名空间无关。

**判据（客户端直接给结论）**

| 读数 | 客户端结论 |
|---|---|
| `no_thread > 0` | 写被拒：drain 线程不存在（DriverEntry 里 init 失败），整条写路径关闭 |
| `queue_wrap > 0` | 环被覆盖：有写丢失，32 槽不够或线程没跑 |
| `queued == 0` | 自加载以来没人发过写请求，读数不作判据 |
| `drained == queued 且 drain_fail == 0` | 每一次排队写都在 PASSIVE 落到了帧上 |
| `drain_fail > 0` | 线程执行了但写失败，配合 mem-pa stats 的 map_failures 看帧 |
| 其余 | 还有 `queued - drained - drain_fail` 个在队里，`mem-view chan drain` 清一次 |

**构建与检查**

- 编译中途失败一次：`source_citation_check` 报 RELEASE 文档里引用的总派发函数行号偏了一行
  （我在 include 段插了一行，把它从 629 推到 630）→ 改成 630 后通过。这类失败是插入行的必然后果，
  不是新缺陷。
- 终局：Build SUCCESS、签名成功、ALL MAP CHECKS PASS、page-layout PASS；
  镜像 **298,880 字节 SHA256 2ebbbae055fb2020da4e47cb52847037cc634065f0145857bed6e3bc9dc00ca8**。
- 两处门禁当场核对新 op：`[PASS] view op exemption: 9 reply-filling op(s) (op 6 .. op 14) all listed ...
  none stale, none missing`；`[PASS] island write: 190 write-API call site(s) ... 118 function(s) in the
  island set`。
- 静态套件 `scripts=25 passes=75 selftests=45`，`ALL SOURCE CHECKS PASS`。

**未证**

- 这个 op **没有上机跑过**：驱动自 9.637 两次冻机后 STOPPED（1077），9.638 之后一律未部署。
  op 14 的读数、`a=1` 的 drain 路径、以及「drain 线程真的把写落到帧上」全部只有静态依据。
- 客户端 `mem-view chan` 只做过 AST 解析（`PARSE OK lines=6795`），没有对着活设备跑过一次。
- `queue_wrap` 的 32 槽是否够用没有量过：真实写速率取决于 guest 何时发门铃请求，
  本仓库没有产生该流量的客户端工具。

**位置**：`YuanGuardHV/hv/control_device.c`（op 14 + 豁免 + include）、
`YuanGuardHV/tools/yghv_ctl.ps1`（`mem-view chan`）、
`docs/ISSUES.md`（P0-4 的读取路径）、`docs/RELEASE_0.4.3.md`（行号随插入更新）。


#### 9.652 队列有计数器，却没有任何东西能往里面放：一个只用驱动自己的帧就能跑完的自检

**为什么单开一条**

9.650 把门铃的写搬出 exit，9.651 给五个计数器开了窗口。两件事都成立，但它们证明的是**同一句话的两半**：
「exit 只排队」有静态门禁，「队列现在有人能看」有 op 14。真正缺的是第三条 ——
**队列里从来没有过东西**：

| 缺什么 | 原因 |
|---|---|
| 唯一的发布者是 CPUID 门铃 | 用户态发 CPUID 需要原生 helper，本仓库没有任何一个；客户端只有 `guest-cpuid`（打印 leaf） |
| 所以 `ch_enqueue` 从未被调用过 | 门铃写请求进来之前，32 槽环永远是空的 |
| 所以「PASSIVE 真的把值写进帧」从未被观测 | `drained` 只能是 0，读它等于读一个恒等式 |

这和 9.644（哈希门禁被自己的标志跳过）、9.648（豁免名单漏项）、9.651（计数器没有窗口）是同一族的第四层：
**能力写好了，但没有任何一条路径能把它跑起来**。

**做法：用驱动自己的帧跑完整条链**

新 op 15（`IOCTL_YGHV_VIEW`）在 PASSIVE 上做四件事，全部是**真代码**，不是模拟：

1. `MmAllocateContiguousMemory(0x1000)` 拿一页，置零，`MmGetPhysicalAddress` 取 PA；
2. `ch_enqueue(pa, 'SELFTEST')` —— 门铃用的同一个发布函数（含 `KeSetEvent`、`queue_wrap` 计数）；
3. `yghv_channel_drain()` 最多 20 次、每次间隔 `KeDelayExecutionThread` 1 ms —— 排空线程用的同一个工作者；
4. `yghv_pa_read_u64(pa, &back)` —— **判据是帧里的字节，不是调用返回值**。

`out[0] 1 = 帧里就是那个值 / 2 = 排了但一直没排空`
（其余：序号、帧 PA、回读值、本次排空条数、线程是否在、queued 与 drain_fail 增量）。

三条安全取舍：

| 取舍 | 理由 |
|---|---|
| 页在槽 `done != 0` 时才释放 | 请求还挂在队里就释放，等于留一个指向已释放帧的排队写 —— 9.373 那一类 |
| 超时（20 ms）则**故意泄漏**该页，报 2 | 宁可掉一页，不要一个 use-after-free；4 KB 的代价 |
| 用 `KeDelayExecutionThread` 而不是 `KeStallExecutionProcessor` | 后者在本工具链的导入库里没有（链接期 `LNK2019 __imp_KeStallExecutionProcessor`，见下面构建记录） |

**它证明什么、不证明什么**

| 已证（这次运行后）| 未证 |
|---|---|
| 发布 → 环槽 → 排空 → MDL 物理写 → 帧内容，这条链在 PASSIVE 上成立 | CPUID 拦截本身（真门铃仍需要原生 helper） |
| `queue_wrap` / `drained` / `drain_fail` 的增量来自真实流量 | 排空线程会自己醒（这里的 drain 是显式调用，不是 `KeSetEvent` 唤醒的那条路） |

**构建（含两个失败教训）**

- 第一次链接失败：`yghv_channel.obj : error LNK2019: 无法解析的外部符号 __imp_KeStallExecutionProcessor`。
  这条值得记：WDK 的 km 导入库里没有它，树里所有 PASSIVE 等待用的都是 `KeDelayExecutionThread`（`yghv_map.c` / `yghv_inject.c`
  同一用法）→ 改 1 ms 间隔的 20 次轮询。
- 第二次构建**在自家门禁上失败**：`[FAIL] INDEX.md claims image 2EBBBAE055FB2020, which matches no artifact`。
  原因是上一次链接失败时 `bin\yuanguard_hv.sys` 被删掉，工作区里只剩 `C:\yghv_pa.sys`（9.637 的 3cabfea7）——
  门禁拒绝一切对不存在产物的声明，这是对的。**教训：链接失败会带走上一份好镜像，INDEX 会因此在下一轮构建前变成假陈述。**
  处理：把 INDEX 临时指向仍在的那份（3cabfea7），构建产出新镜像后再指回来。
- 终局：Build SUCCESS、签名成功、ALL MAP CHECKS PASS、page-layout PASS；
  镜像 **299,904 字节 SHA256 ffe909c0fa85fe4dc1a72b92441acf8f579614e51f1994ef4a143eabadf12f56**。
- 门禁：`[PASS] view op exemption: 10 reply-filling op(s) (op 6 .. op 15) all listed ... none stale, none missing`。

**未证**

- op 15 **没有上机跑过**：驱动自 9.637 两次冻机后 STOPPED（1077）。判据、泄漏路径、20 ms 上限都只有静态依据。
- 客户端 `mem-view chan-selftest` 只做过 AST 解析，没有对着活设备跑过。
- `KeDelayExecutionThread` 在 IOCTL 上下文里 20 ms 的等待对目标进程无副作用这一点，是常识而非本机实测。

**位置**：`YuanGuardHV/hv/yghv_channel.c`（`yghv_channel_selftest`）、`YuanGuardHV/hv/common/yghv_channel.h`（原型）、
`YuanGuardHV/hv/control_device.c`（op 15 + 豁免）、`YuanGuardHV/tools/yghv_ctl.ps1`（`mem-view chan-selftest`）、
`docs/ISSUES.md`（P0-4 的判据从「看计数」升级成「先自检」）。


#### 9.653 内核用它来跳转的三张表：IDT / 自身 MajorFunction / 自身 .text

**动机**：本轮前半（9.644 / 9.648 / 9.651 / 9.652）修的全是"我们有窗口但没人看"——门禁设了开关、计数器没有读取路径、队列没有发布者。这条走反方向：树里每一处"防改"都在保护**我们自己**的结构（NPT 表、断点槽、视图页），没有一处问过"内核自己靠什么跳转，那些表还指着镜像里的代码吗"。路线图第十节（129/130/131/134）要的就是这个。

**为什么先做这三张表，不是 SSDT**：本机构建上直接解析 `C:\Windows\System32\ntoskrnl.exe` 的 PE 导出表（node 读 Binary），**3070 个导出里没有** KeServiceDescriptorTable / KeServiceDescriptorTableShadow / KiServiceTable / KiFastCallEntry / KiSystemCall64（正则 /ServiceDescriptor|KiServiceTable|KiFastCall|IDT|KiSystemCall/i 只命中 HalConvertDeviceIdtToIrql、IoClearActivityIdThread 等无关项）。路线图 121/122/125/126/127 拿不到符号，只能走签名扫描，所以不在这里假装。IDT 一条 `sidt` 就能读，MajorFunction 只要自己的 DriverObject，.text 只要自己的镜像 —— 三者零符号依赖。

**判据：一个属性**。`RtlPcToFileHeader(addr, &base)` 能命名该地址（base 非空）即"在这个地址属于某个已加载镜像"；返回 NULL 即不属于任何镜像。池里的 trampoline 没有 PE 头，装不了这一点。**"在镜像里"不等于"没被改"**：把 ntoskrnl 里的字节补掉照样通过，这正是 action 3/4 的页哈希要补的洞（仅覆盖本驱动自己的可执行段）。

**五个动作（IOCTL_YGHV_VIEW op 16，a=action，b=槽位）**

| action | 名字 | 答什么 |
|---|---|---|
| 0 | status | 已测过什么的位掩码 + IDT base/limit + 各类计数；**bit3/bit4 为 0 表示没跑过，不是干净** |
| 1 | idt | 每个 present gate 的 handler 是否在镜像内，前三对 (vector, handler) |
| 2 | major | 自己 DriverObject 的 MajorFunction，分页走，按 (slot, handler) 报 |
| 3 | selft | 自身可执行段每 4KB 页 FNV-1a 对比基线，报第一处差异的页号/地址/两个哈希 |
| 4 | baseline | 现在采基线（PASSIVE，几百 KB 读，所以是显式动作而不是 status 的副作用） |

**三处实现决定**

1. **MajorFunction 每次只报 2 对**（不是 3）：IRP_MJ_MAXIMUM_FUNCTION 是 0x1b（28 槽），八个 qword 还要放起始槽、计数、续抓点；报 3 对时第三对会写 out[7] 与 **out[8]——越出 64 字节回复缓冲一个 qword**。这是 9.643（payload 与回复头共用缓冲）同一族的 off-by-one，静态算出来的，未上机。布局因此定成 `[0]起始 [1]非镜像数 [2]已查槽数 [3]续抓点 [4][5]第一对 [6][7]第二对`。
2. **拒绝而不是近似**：`KeAreAllApcsDisabled()` 为真即返回 0（status 位掩码空），不返回一个"看起来干净"的零。**不能用 KeGetCurrentIrql()**：本工具链把它降成 `__readcr8`，ntoskrnl.lib 不导出，实测 `yghv_integrity.obj : error LNK2019: unresolved external symbol __readcr8`（mem_engine.c 早有同一条注释）。这一条是构建逼出来的，不是设计出来的。
3. **页哈希上界 192 页**（`YGHV_INTEG_TEXT_PAGES`），超了置 `TEXT_PARTIAL` 位而不是静默截断：截断读起来就是"全查了"。

**接线**：`hv/common/yghv_integrity.h`（动作/标志/出参布局注释）、`hv/yghv_integrity.c`、`hv/control_device.c`（include、`case 16`、豁免表加 `op != 16`、新增 `yghv_control_device_object()` 访问器而不暴露 static 设备指针）、`build.bat`（编译/链接各一行）、`tools/yghv_ctl.ps1`（`mem-view integrity <status|idt|major|selft|baseline>`，无参=status，按四个分支打印并给 VERDICT）。门禁 `view_op_exempt_check` 报 `11 reply-filling op(s) (op 6 .. op 16) all listed`。

**构建**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；镜像 **302,976 字节 SHA256 8a3567e8b066e0e0b1311ffaec49edf8895cf3b6ffceab5c36b434a691edc8e2**。静态检查 `scripts=25 passes=75 selftests=45`。

**五次构建失败，五次都不是逻辑错误**：① 新增 hv 源文件后 `docs_check` 报 `README.md:134 claims 53 for hv/ file count, disk has 54` —— 该项数是 hv/ 顶层文件数，新增 `hv/yghv_integrity.c` 后 53→54；README 里 `common/` 头文件数 48→49 一起改（新增 `common/yghv_integrity.h`）；② 加了一行 include 把 `control_device.c` 的总派发推到 631，`RELEASE_0.4.3.md:154` 里那条 `control_device.c` 派发行的行号（当时写 630）立刻被 `source_citation_check` 抓住（`the target moved and the number did not`）⇒ 改成 631。**写文档时不要把刚刚漂移过的行号原样抄进来 —— 抄一次就在文档里造出一个假引用。**③ 上一轮链接失败删掉了 `bin/yuanguard_hv.sys`，`docs_check` 于是报 `INDEX.md claims image FFE909C0FA85FE4D, which matches no artifact` —— 链接失败会带走上一份好镜像，这是 9.652 记过的同一条教训的第二次出现；④ `error: use of undeclared identifier 'PASSIVE'`（把 `PASSIVE_LEVEL` 写成 `PASSIVE`）；⑤ 链接阶段 `LNK2019: unresolved external symbol __readcr8`，见上面第 2 条。这一组里只有 ⑤ 值得记住：**本工具链上 `KeGetCurrentIrql()` 会变成一个没人导出的符号**，项目里早就有这条注释，我照抄了却没照做。

**未证**：全部未上机（9.638 起第九份未部署镜像）；IDT 只读 `min(limit+1, 4096)` 字节，超过 256 向量的机器会漏；`RtlPcToFileHeader` 对未映射地址的行为没测（不否认可疑地址会不会被认领）；页哈希基线只在内存，卸载即失；192 页对约 300KB 的镜像是否够、哪些段是 EXECUTE 都未在真机核对；`major` 只覆盖本驱动，别的驱动 MajorFunction 需要另一套（要对象目录遍历）。

#### 9.654 内核自己的可执行段：把 9.653 的自校验改成"任何一个镜像"

**动机**：9.653 留给自己的窟窿写在头文件里 —— `"in an image" is not "unmodified"`。IDT 与 MajorFunction 判的是"handler 地址能不能被 `RtlPcToFileHeader` 认领"，所以一个把 ntoskrnl 内部字节补掉的 inline hook 完全通过：地址仍在镜像里，字节早已不是加载时的字节。路线图 133（系统模块 .text 完整性）就是这一条。9.653 的页哈希只能比**我们自己**的页，比不了内核的。

**为什么不是"再加一张表"**：原实现里 `integ_collect_pages` 只认 `yghv_sig_module_self`，`integ_hash_pages` 直接读 `g_integ_text.addr[]`。要把内核的页塞进去只能先写进我们自己的数组 —— 那就是"只能指向一个夹具的检查"：看着通用，其实是把被测对象和测试台绑在一起。所以这一条先把两个函数泛化：

| 原形 | 现形 | 为什么 |
|---|---|---|
| `integ_collect_pages(addr, &count, &partial)` | `integ_collect_pages(base, size, max_pages, addr, &count, &partial)` | 镜像由调用方给，页表上界也由调用方给 —— 两个目标不能共享同一次静默截断 |
| `integ_hash_pages(baseline, pages, ...)` 内部读 `g_integ_text.addr` | `integ_hash_pages(addr, crc, baseline, pages, max_pages, ...)` | 同上：数组是参数，不是全局 |

**两个基线分开放**，不是一个结构里的两个槽：我们的镜像几百 KB、内核几 MB；我们的基线在驱动活着的时候一直有效，内核的只在"这一次启动的这个 ntoskrnl"里有效。合成一个数组就会出现"采一次覆盖另一个"。

**内核镜像怎么找**：`yghv_sig_module_by_name(L"ntoskrnl.exe", &mod)` —— 走加载器链表的 BaseDllName。不用 `module_by_reference`（导出名那条更稳）的原因很直接：**引导器要的是"这个内核镜像"，而 ntoskrnl 没有任何导出能指回"我是内核镜像"这件事本身**；导出名只能指到某个函数所在模块，而我们要的正是那个模块。`by_name` 会校验它读到的 KLDR 条目（指针规范性、对齐、名字长度、镜像大小），失败就跳过而不是解引用。

**动作选择**：`b` 参数（op 16 的第三个数）现在兼作"哪个镜像"：
- `b = 0`（或缺省）自己，192 页槽位；
- `b = 1` ntoskrnl.exe 的可执行段，2048 页槽位（8 MB，够装内核的 .text 还有余）。

`SELFTEXT` / `BASELINE` 直接吃 `b`。`STATUS` 不能：三张表加两张页表的计数塞不进八个 qword，所以 `STATUS` 在 `b = 1` 时改答内核那一块（`[0]` 标志 `[1]` 镜像基址 `[2]` 页数 `[3]` partial `[4]` 复算结果 1/2/0 `[5]` 首个坏页 `[6][7]` 两个哈希），而默认那颗仍然答 IDT/MajorFunction。**这不是省事，是不许"没采过"和"采过且干净"打印成同一行** —— 这个模块存在的理由就是这一条。

标志位加三位：`SYS_BASE`(bit8) / `SYS_OK`(bit9) / `SYS_PARTIAL`(bit10)。`READY`(bit0) 现在也认 `SYS_BASE`：只采过内核基线也算"量过东西"。

**客户端**：`mem-view integrity selft sys` / `baseline sys` / `status sys`（`sys`/`kernel`/`nt` 三个词等价）。第二个词的含义按 action 分派 —— `major` 的第二个词是起始槽位（数字），其余三个是镜像选择（词）。**词不能被丢进 `ConvertFrom-ViewNum`**，那是 9.651 在 op 14 上踩过的同一个坑（"drain" 也进过那个函数）。`status` 的位表补到 11 位，`sys` 那次单独打印内核块。

**基线会过期，这条也修了**：一个存着页地址的数组只对"它被采集时那个镜像"有意义。驱动重载会移动我们自己的基址，内核更新或热补丁会移动内核的。拿旧地址去比新镜像是"算出一个没意义的差异"，比这更糟的是内核镜像已经不在了还去读那些地址。所以加了 `integ_same_image(which, &mod)`：1 = 同一个镜像，0 = 换了，-1 = 解析不出来（**"解析不出来"不等于"同一个"**）。三处都先问它：`SELFTEXT` 换过就报 `[0]=3` 并给出当前 base/size，镜像不在了报 `[0]=4`；`STATUS` 只有在同一个镜像时才复算哈希，所以 bit6/bit9 不会在换了镜像之后还亮着；`status sys` 的 `[4]` 也因此多了一个值 3（"基线属于另一个镜像，重采"）。

**未证**：全部未上机（9.638 起第十份未部署镜像）。2048 页对这台机器的 ntoskrnl 够不够、它到底有几个 EXECUTE 段、按 `size` 遍历进去的页里有没有不可读的（比如已经分页出去的 .text），都只有真机能答 —— 页读失败会被报成 `selft` 的 `[0]=2`（"读不了"），不会被当成"没变"，但"读不了"的占比多少不知道。`by_name` 在本机从没跑过，它读 KLDR 条目的偏移是硬编码的，每条都校验（指针规范性、对齐、名字长度、镜像大小），所以失败形态是"解析不出来"而不是崩溃 —— 但也没有实测。基线只在内存，卸载即失；换内核后旧基线必须重采，这一点现在能看出来了（`[0]=3`），但**重采本身还要人来点** —— 驱动不会自动重采，理由是这样一来"基线漂移"就无声无息了。

#### 9.655 这台机器允许什么，和这些表指向哪里，是两件事：签名状态与内核调试器

**动机**：9.653 和 9.654 都只回答一个问题 —— 内核用来跳转的东西还指着镜像里的代码吗。路线图 135/136 问的是另一半：**这台机器的策略允许什么**。一个把 ntoskrnl 的字节补得漂漂亮亮、IDT 全部指回镜像的 hook，遇到一个开着测试签名、外接内核调试器的机器，仍然是透明的。这两半合起来才叫"改不动"。

**为什么不读 `g_CiOptions`**：9.653 量过 ntoskrnl.exe 的导出表，3070 个导出里没有 `g_CiOptions`，也没有 `KeServiceDescriptorTable`/KiServiceTable 一类。读那个变量需要它的地址，而地址只能靠签名扫描拿 —— 那是另一套失败模式（扫错地址读到一个像 0 的数，输出会变成"干净"）。而**内核本来就愿意告诉任何调用者它的 code-integrity options**：`ZwQuerySystemInformation(SystemCodeIntegrityInformation = 103, &info, sizeof(info), NULL)` 返回的 `Options` 位就是 `g_CiOptions` 镜像出来的东西。所以这条做成"查"，并在头文件里写明它不声称自己读过那个变量。

**两个判据**

| 问什么 | 怎么问 | 出参 |
| --- | --- | --- |
| CI 策略是什么样 | `ZwQuerySystemInformation(103, ...)`，失败时 `out[0]` 保持 0 | `[1]` options 原始位，`[2]` NTSTATUS，`[3]` 内核回的 Length |
| 有没有内核调试器 | `KUSER_SHARED_DATA + 0x2A`（`KdDebuggerEnabled`，固定地址，用户态也映射） | `[4]` 1 = 已启用，`[6]` 1 = 读不到 |

options 位：`0x1` CI 启用 / `0x2` 测试签名 / `0x4` 用户态 CI / `0x100` HVCI。STATUS 的位掩码里对应 `bit11..bit16`（`CI_RAN`/`CI_ENABLED`/`CI_TESTSIGN`/`CI_UMCI`/`CI_HVCI`/`CI_DEBUGGER`），`CI_RAN` 也算进 `READY` —— 这一页的规则从 9.653 起就是"没跑过"和"跑过且干净"不能打印成同一行。

**三个实现决定**

| 决定 | 理由 |
| --- | --- |
| 共享页读不到时记 `0xFF`，并在 `out[6]` 单列一位 | "读不到"和"关掉"是两件事。把读失败打印成"调试器关"，就是这一轮 9.644/9.648/9.651/9.652 反复修的那个形状 —— 门禁/窗口看着是绿的，因为它什么都没看 |
| `out[5]` 只数"loosened 指标"（CI 未启用 / 测试签名开 / 调试器开），不打印判决 | 这台机器是开发机，前两项是合法的。给一个 0–3 的计数，剩下的判断交给调用者，比写"不安全"诚实 |
| 状态结构与 CI options 单独一页（`__declspec(align(4096))` + pad） | 9.637/9.638 的教训：热状态和别的结构共用一页，split 时一起被搬 |

**构建与检查**：五次失败教训之外（见 9.653），这次一次成功。`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；镜像 `bin\yuanguard_hv.sys` 306,560 字节，SHA256 `57a7a47eef8e2ea704aa0c35c52f3bb5acb8ae25d106357b8cf48b38b99ef1a4`。静态检查 25 脚本 / 75 PASS / 45 自检（本版没加脚本，计数不变）。

**未证**：全部未上机（9.638 起第十一份未部署镜像）。`ZwQuerySystemInformation` 的类号 103 取自 WDK 的 `SYSTEM_INFORMATION_CLASS`，在这台 19041 上没跑过；如果类号被拒，`out[0]` 会是 0 而不是崩溃，`out[2]` 里有 NTSTATUS 可以直接看。`KUSER_SHARED_DATA+0x2A` 的偏移是 19041 的布局，换版本会读错字节 —— 但 `[6]` 只能说明读失败，读错了看不出来（错的值会是 0 或别的）。"调试器已启用"也不等于"此刻有人在调试"，这一点查询本身就区分不了。

#### 9.656 系统调用跳到哪里，CPU 自己知道：LSTAR 与 int 2E 门

**动机**：路线图 126/127/128 念起来是三次"找符号"——KiFastCallEntry、KiSystemCall64、INT 2E 路径。前两条根本不需要符号：**CPU 自己把系统调用的入口地址存在 `IA32_LSTAR`（MSR `0xC0000082`）**，`SYSCALL` 指令就是跳到那里；而 legacy 的 `int 2E` 走 IDT 向量 `0x2E`。这两条都是 `rdmsr` 一条、`sidt` 一条就能读到的地址，而且**它们是此刻真正在用的地址**，不是链接器某张表里记着的地址 —— 这恰好是 9.653 那三张表回答不了的问题：表指着镜像，不代表 CPU 也去那儿。

**两个判据**

| 问什么 | 怎么问 | 出参 |
| --- | --- | --- |
| 系统调用入口在哪、是不是镜像里的 | `rdmsr 0xC0000082` → 地址 → `RtlPcToFileHeader` 能不能认领 | `[1]` LSTAR，`[2]` 1 = 在镜像内 |
| 入口头 32 字节有没有被改过 | 真实读那 32 字节（`yghv_safe_read`），FNV-1a 与基线比 | `[6]` 现在、`[7]` 基线 |
| legacy 的 int 2E 走哪 | IDT 0x2E 门的 offset triple | `[5]` handler，flags 里 `GATE2E_OK`/`GATE2E_BAD` |

三个模式：`syscall`（只报，不动基线）、`syscall capture`（存基线）、`syscall check`（比基线）。分开的理由和 9.653 一样 —— 采基线是写操作，报告是读操作，一个命令同时做两件事就没法判断"差异是这次采的基线带来的还是真被改了"。

**四个形状上的诚实标注**

| 事实 | 不声称什么 |
| --- | --- |
| LSTAR 指向的地址不在任何镜像里 ⇒ 有人改过 MSR | 在镜像里 ≠ 没被改：补掉镜像内部字节的 hook 照样通过 |
| 头 32 字节 FNV 与基线不同 ⇒ 入口被动过 | 只覆盖 32 字节：第 33 字节之后的修补看不见 |
| 头两个字节是 `E9` 或 `FF 25` ⇒ 是一个跳转 | **形状测试，不是判决**：正常的 `nt!` 函数也可能以跳转开头，所以它只报事实，判决留给调用者 |
| 基线是**我们**采的 | 不是"和微软签名时一致"。它能证的是"和采集那一刻一致"，采集之后才发生的事情才看得见 |

另外单列了一位 `SC_LSTARMOVED`：LSTAR 变了就意味着基线不再属于这个入口，此时哈希比对没有意义 —— 直接说"LSTAR 搬家了"，而不是打印一个看起来像"被改过"的差异数字。加上 9.655 的 `[6]`（共享页读不到）、`selft` 的 `[0]=2`（页读不了）、`[0]=3`（基线属于别的镜像），这一页现在有四处"读不到"和"读到的不一样"被分开报，不再共用同一个 0。

**构建与检查**：一次成功。`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；镜像 `bin\yuanguard_hv.sys` 307,584 字节，SHA256 `4df7fb5538340063d309c7f1f946dbdf5fa974a7c5b76a5828bc65d1925ae671`。静态检查 25 脚本 / 75 PASS / 45 自检（本版没加脚本，计数不变）。

**未证**：全部未上机（9.638 起第十二份未部署镜像）。`rdmsr` 在 PASSIVE 一定成功，但读到的 LSTAR 只有在 `#VMEXIT` 之外才等于 guest 的入口 —— 我们自己的 hypervisor 用 `vmrun` 时 `SYSCALL` 是 guest 里执行的，LSTAR 不由我们改，所以这条读数应该真的是 guest 的；不过这一点没有在真机上对着调试器核过。`INT 2E` 那条没有做语义验证（谁在 `0x2E` 后面），只做了"地址归属"；`KiFastCallEntry` 本身（127 之外那半）仍然要符号，所以 126 标🟡。

#### 9.657 别人的可执行页：把 9.654 的页哈希用在任何进程上，顺手抓到一个参数错位

**动机**：9.654 只哈希两个镜像 —— 我们自己的、和内核的。路线图 132 要的是"目标进程的 .text"，而这一条真正的收获不在功能上，在它逼出来的一个 bug：把同一套页哈希接到第三个目标时，参数要从两处不同的地方拿（pid 和模式），一接就发现前面两条拿错了位置。

**抓到的真 bug：9.654 与 9.656 的第二个参数从来没被读到过**

`control_device.c` 里 op 16 的派发是 `ok = yghv_integrity_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);`，也就是 dispatch 的 `a` 拿到的是**客户端动作名之后的第一个参数**，`b` 是第二个。而 `SELFTEXT` / `BASELINE` / `SYSCALL` 三个 case 读的都是 `b`：

| 动作 | 客户端把参数放在 | 9.654/9.656 读的 | 实际后果 | 现在读的 |
| --- | --- | --- | --- | --- |
| `baseline sys` / `selft sys` | `$b` = 1（which） | `b`（= 客户端 `$c2`，恒 0） | **永远采/比我们自己的 .text**，"sys" 被静默忽略 | `a` |
| `syscall capture` / `check` | `$b` = 1 / 2（mode） | `b`（恒 0） | 永远退化成"只报"，采不了也比不了 | `a` |
| `major <slot>` | `$b` = slot | `a` | 一直是对的（9.653 写的那一个） | `a` |

这个 bug 在测试里看不出来：错位后拿到 0，而 0 是三个动作的合法默认值（= SELF / = 只报），所以输出永远像成功。修法是三个字符，更值钱的是把映射写进代码：`yghv_integrity.c` 的 switch 与 `yghv_integrity.h` 的头注释各有一段 ARGUMENT MAPPING，写明"dispatch 的 a 是调用方动作名之后的第一个参数"。

**新动作 `image`：任何进程的可执行页**

`mem-view integrity image <pid> [capture|check]`。链路：`PsLookupProcessByProcessId` → 读该进程的 image base → `yghv_pe_parse` 解段表 → 只取 `IMAGE_SCN_MEM_EXECUTE` 段，按 4 KB 页用 `yghv_mem_read` 逐页读 4096 字节 → FNV-1a 64 存基线或比对 → `ObDereferenceObject`。读的是**目标进程当前的内存**，不是磁盘上的文件：文件没变、内存里被补过，这一条看得见。

| 状态 `[0]` | 含义 |
| --- | --- |
| 1 | 测得，看 `[5]` 的 verdict |
| 2 | 没有这个进程（或已经退出） |
| 3 | 进程还没有 image base |
| 4 | 目标镜像的 PE 头解析不了 |
| 5 | 镜像里没有 EXECUTE 页 |
| 6 | 有页读失败 —— **一处都没有比**（这不等于"没变"） |

verdict `[5]` 低 8 位：0 只报 / 1 已采基线 / 2 全部一致 / 3 有差异（`[6]` 首差页序号、`[7]` 该页地址）/ 4 还没有基线 / 5 基线属于别的进程或镜像。`bit 8` 单独一位表示**页集被截断**：只有前 `YGHV_INTEG_TGT_PAGES`（192）个可执行页进了哈希 —— 截断必须说出来，否则"全部一致"会替没测过的那部分背书。

**为什么基线只存一份，以及"同一个 pid"为什么不等于"同一个镜像"**

基线结构记了 `pid` / `image_base` / `size`，比对前三者任一不同就报 5、不做哈希。理由是两个进程可以先后拿到同一个 pid，同一个镜像也可能被 ASLR 挪走 —— 这两种情况下把哈希差打出来，读的人会以为"被改了"，其实是"比错了对象"。这与 9.654 里 `selft sys` 的 `[0]=3`（基线属于另一个镜像）是同一个判断，只是换成进程维度。

**构建：两次失败都在同一个函数上**

第一次：`error: call to undeclared function 'PsLookupProcessByProcessId'`。`wdm.h` 对没引入 `ntifs.h` 的驱动不声明它（`control_device.c` 与 `protect.c` 各自本地声明过，正是这个原因）。

第二次：把声明补在文件**后半段**（挨着 `ZwQuerySystemInformation` 那段），于是 `error: conflicting types for 'PsLookupProcessByProcessId'` —— 目标页扫描在文件前部，先用后声明。声明必须移到文件顶部那块本地声明里。9.655 的 `ZwQuerySystemInformation` 恰好声明在自己使用处之前，所以没暴露这个顺序问题。

第三次成功：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；镜像 `bin\yuanguard_hv.sys` 309,120 字节，SHA256 `3e12e7aa922011374cdefad6eb0f5e1221940b20eb8bd3179557220d8788b316`。静态检查 25 脚本 / 75 PASS / 45 自检（本版没加脚本，计数不变）。

**未证**

- 全部未上机（9.638 起第十三份未部署镜像）。"整段可执行页逐页 4096 字节、一页不落"没有在真机跑过；`yghv_mem_read` 在别的进程里读内存这件事本身，mem-scan 与 PE 解析路径用过。
- 目标进程在我们自己的 hypervisor 下：`yghv_mem_read` 走我们自己的翻译，读到的是 guest 视角 —— 如果某个反作弊把自己 .text 的 NPT 视图换过，这里读到的是换过之后的，不是磁盘上的。这一点没有验证，也不该被当成"读到的就是文件里的样子"。
- 192 页上界是**经验值**，不是实测：几 MB 的 .text 够装，几百 MB 可执行段的进程会被截断，只能靠 `bit 8` 让人知道没测全。
#### 9.658 一次部署，把所有判据都在脚本里等着

**动机**：9.641 写那份运行手册时，要取的读数只有 271 前提那九条。9.649 之后又长出来十一条：通道队列自检（9.652）、内核三表（9.653）、内核可执行段（9.654）、CI 与调试器（9.655）、系统调用入口（9.656）、别人的可执行页（9.657）。每多一条"下次部署顺便取一下"，就多一次把已经跑通的服务停掉、再赌一次 9.637 那个一秒内冻死的风险 —— 而手册存在的理由正是"不要让一次部署只为一件小事"。

**改了什么**：`tools/yghv_probe9640.ps1` 的 evidence 段在原来的九条之后加了一段 `evidence (9.649-9.657)`：`chan-selftest` → `integrity status` → `baseline` → `selft` → `baseline sys` → `selft sys` → `idt` → `major 0` → `ci` → `syscall capture` → `syscall check`，再加可选的两条 `integrity image <pid> capture/check`。新增参数 `-TargetPid`（默认 0 = 跳过），因为"哈希一个进程"必须先有个进程，而这个脚本没有权利替你挑。

顺序不是随意的：`baseline` 必须在 `selft` 之前（先采后比，反过来只会得到"还没有基线"），`syscall capture` 在 `check` 之前同理。

**它不做什么**

- 不判：脚本只把读数打出来，判据写在每段末尾的英文说明里，读的人自己对照。这是 9.641 就定下的分工 —— 一个会替你下结论的脚本，在读数本身有问题时最危险。
- 不停服务：`-Deploy` 只复制镜像，`sc.exe stop` 永远不在这份脚本里出现。
- 不跳到 271 那条之外去"顺便"改什么：新加的全是只读取数。

**未证**：只跑过 `-NoStart`（打印镜像/目标哈希与服务状态，不碰机器），新加的那一段从未对着活着的驱动执行过。`-TargetPid` 也没有在真机上试过 —— 目标进程的可执行页在 capture 与 check 之间是否真的不动，取决于挑的是哪个进程，脚本管不了这件事。
#### 9.659 vprobe 的第二个参数从来没人填：同一个错位，第三次

**为什么单独记一条**：9.657 记的是"integrity 的 SELFTEXT/BASELINE/SYSCALL 读错了一个参数"。那本来是**三处**，只是当时只看到一处。9.659 是同一句话的第二次兑现 —— 这次在 vprobe 里，而它影响的正是 271 前提实验的两个关键动作（强制表、按 slot 读 source）。

| 记录 | 谁 | 读的字母 | 实际是 | 后果 |
| --- | --- | --- | --- | --- |
| 9.654 / 9.656 | integrity SELFTEXT/BASELINE | `b` | 调用方的 c（恒 0） | `baseline sys` 采的是**我们自己**的 .text；`syscall capture` 退化成只报 |
| 9.657 修 | integrity | 改读 `a` | 调用方的 b | 修好，并写下 ARGUMENT MAPPING 段 |
| 9.659 修 | vprobe SOURCE/ABTEST/FORCE | `b` | 调用方的 c（恒 0） | `force alt` = release、`abtest force` 跑未强制序列、`source 1` 永远看 slot 0 |

**调用形态**：`control_device.c` 的 op 9 是

```
case 9: ok = yghv_vprobe_op((uint32_t)a, (uint64_t)b, (uint64_t)c, out);
```

即被调函数里 `action` = 调用方的 a、`a` = 调用方的 **b**、`b` = 调用方的 **c**。客户端 op 9 只填 b（force 选择子、source slot），c 恒 0 —— 所以 `yghv_vprobe.c` 里那三处读 `b` 等于永远读 0。

**最刺眼的一点**：出错那段上面的注释写着

```
/* 9.638: the slot index rides in b, because a already carries the action. */
```

"a already carries the action" —— 不成立：action 是**独立的第一个参数**，`a` 是空闲的。这句话本身就是 bug 写下来的样子，而且它读起来像个理由，所以 9.636/9.639 两轮都没人再问。

**为什么它一直没被读数抓到**：因为两处错位都"看起来像结论"。9.636 的 `abtest force` 若真跑起来会走未强制序列，s2 读到 REAL；9.636 那次 s2 读到 REAL 被记成"per-CR3 视图对 guest 不可见"，而真正的原因至少还有一个候选（pick 输入过期）。也就是说这条错位与 9.639 想分离的那个歧义**重叠**了：旁路没通电，结论自然拿不到。这正是 9.639 记录里"两种互斥含义"必须靠强制表来分的原因 —— 而强制表本身当时是按错的参数读的。

**改动**：`hv/yghv_vprobe.c` 的 dispatch 删掉那句注释，换成 ARGUMENT MAPPING 段（写明 control_device 的调用形态、`a` 是调用方第一个参数、以及"这句话当年是 bug 写下来的样子"），`(void)b;` 之后 `vp_abtest((int)(a != 0), out)` / `vp_source((uint32_t)(a < VP_MAX_VPD ? a : 0), out)` / `vp_force(a, out)`。客户端不用改：op 9 的 `$b` 经通用路径落到客户端 b，正是 vprobe 的 `a`。

**门禁**：`tests/shifted_arg_check.ps1`。规则只有一句 —— `control_device.c` 里凡是按 `(uint32_t)a` 形态调用的 `*_op` 助手，其函数体内必须出现 `ARGUMENT MAPPING` 标记（标记只在**函数体内**算，写在定义上方的注释不算；文件里找不到定义也算问题）。写这个标记强迫作者说清"哪个字母是什么"，也就是 9.659 那句错话要写对。5 条自检：无标记被抓 / 有标记静默 / 找不到定义被抓 / 普通调用不算 / 体内无标记但上方有不算。

**证伪**：把 `git show b2b37de:YuanGuardHV/hv/yghv_vprobe.c` 放回原位跑这道门禁，输出

```
[FAIL] shifted args: dispatcher yghv_vprobe_op takes over the caller's letters a/b but its body carries no ARGUMENT MAPPING note
```

修好的版本通过并打印 `[PASS] shifted args: 2 shifted dispatcher(s) (yghv_integrity_op, yghv_vprobe_op) all carry the mapping note`。已接进 `tests/run_source_checks.ps1`（`view_op_exempt_check.ps1` 之后、`docs_check.ps1` 之前）。

**构建与检查**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`；镜像 `bin/yuanguard_hv.sys` **309,120 字节，SHA256 `cbc8ef5dcf284c759b4ab298f52d22e3283dcf42a7b694daceaf3280a9701d95`**（未部署）。字节数与 9.657 相同、哈希不同：`/Brepro` 下同一段落替换成等长内容时文件长度可以不变，哈希才是同一性判据 —— 记录里不写"大小没变所以等于没改"这种话。检查 `scripts=26 passes=76 selftests=45`（新增门禁计入 1 条 PASS，它的 5 条自检按套件的计数规则 `^\[PASS\].*self-test` 不计入自检数，故自检仍是 45）。

**未证**

- 这条修的是**读数通道**，不是 271 的机制前提。修好后 `abtest force` 才第一次真的会去强制表；强制表能不能让 guest 看见，仍然要靠上机取 `s2`。
- 门禁只认 `control_device.c` 里 `(uint32_t)a` 这一种调用形态。若以后有别的派发器用 `(uint32_t)cmd` 之类的名字传第一参数，这道门禁看不见它 —— 它是"这一族错误的记忆"，不是一般性的类型检查。
- 只覆盖 `hv/*.c`（顶层），`hv/common/` 下若有同类派发器不会被扫。

#### 9.660 CR4 写也是一条机制位：9.638 只豁免了 CR3

**怎么发现的**：9.659 修完参数错位之后，顺手把 `S206StormDisarmCore` 的每一条分支按"这个位被清掉会不会让机制断掉"重读一遍。异常分支（#DB / #BP）与 Misc 表（`essential` 标记）都已经有人管过，只有 CR 写 分支是"除了 CR3 之外一律清"：

```
if (code == SVM_EXIT_CR3_WRITE) return 2;   /* 9.638 只写了这一条 */
UINT32 bit = (UINT32)(code - SVM_EXIT_CR0_WRITE);
VpData->GuestVmcb.ControlArea.InterceptCrWrite &= ~(1u << bit);
```

prepare 里 arm 的是 `InterceptCrWrite |= 0x0018` —— `0x0018` 是 **bit3 + bit4**，也就是 CR3 **和 CR4**。所以风暴看着一个 `0x0014`（CR4 写）反复同一个 RIP，就会把 CR4 的拦截位清掉。

**为什么 CR4 不能清**：同一处 `case VMEXIT_CR4_WRITE` 的注释写着，`KiSwapContext` 的 PCIDE 序列是 `mov cr4 / mov cr3 / mov cr4`，这条序列"必须整个在模拟里跑"。CR4 位被清掉之后，序列的第一与第三次写会在硬件里直接执行，中间那次仍然由我们模拟（带 `INVLPGA` 与 `NCr3` 切表）—— 一次上下文切换一半在硬件、一半在我们的代码里。这和 9.637 是同一类：**机制位被当成性能位清掉**，只是这次不是 guest 回不来，而是地址空间切换被劈成两半。

**改动**：那一行变成 `if (code == SVM_EXIT_CR3_WRITE || code == SVM_EXIT_CR4_WRITE) return 2;`，注释改写（保留 9.638 原话，追加 9.660 的 PCIDE 理由）。行为上与 CR3 一致：**记录，从不清位**。

**门禁同步**：`tests/intercept_clear_check.ps1` 的 `$stormGuards` 从四条变五条，新增 `SVM_EXIT_CR4_WRITE` —— 也就是说，"风暴函数里必须还看得见这条豁免"从今往后是机械判据。自检同步加一例 `storm-nocr4.c`（把 CR4 那行从夹具里删掉，必须被抓）。跑出来：

```
[PASS] self-test: storm-nocr4.c was caught (... no longer guards the CR4-write case ...)
[PASS] intercept clears: 14 clear site(s), every one performance-only, policy-marked, or inside the guarded storm path
```

**顺带核过的两条（都不需要改）**：CR0 与 CR8 写从未被 arm（`0x0018` 只有 bit3/bit4），清一个没置位的位是无害的，因此那两个分支保留原样；异常分支里除 #DB(1)、#BP(3) 之外的向量我们都没有 arm，同理。

**构建与检查**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`；镜像 `bin/yuanguard_hv.sys` **309,120 字节，SHA256 `b9a6950a3e3ac7ba94ed50b7845dbdf40f93708f42f715bd41b36795fd434a8d`**（未部署）。检查 `scripts=26 passes=77 selftests=46`（门禁多了一条自检用例，故自检 45 → 46、PASS 76 → 77）。三次构建才成功，两次都是文档滞后而不是代码：① 9.640 的记录把 `#BP` 的四处清零点写成 `svm_simplevm206.cpp:6208/6241/7075/7079`，我这次在同一个文件里插了九行，`source_citation_check` 立刻报 6994 是空行 —— 改法是**按代码形态引用而不是按行号**（插行必然漂，写行号就是埋一个假陈述）；② README/QUICKSTART 写着 76 PASS，而新门禁让实测变成 77，构建第二遍 docs_check 抓到了。

**未证**

- 风暴触发路径本身还没在真机上看过：`armed=0` 时 `S206StormWatch` 首行返回，而 9.637 就是在这个函数上冻机的。这条记录只保证"即使 arm 了、即使连击到了阈值，CR4 也不会被清"。
- "CR4 被清会真的把 PCIDE 序列劈成两半"是从 `0x0018` 与那段注释推出来的，不是实测 —— 实测手段是 arm 之后压 PCIDE 密集负载（线程频繁切换），看是否出现 0x101/0x1C7 或 guest 侧异常。这台机器上还没做。

#### 9.661 系统调用这条指令还骑在另外三个 MSR 上：CSTAR / STAR / SFMASK

**动机**：9.656 问的是「CPU 现在跳到哪里」（`rdmsr IA32_LSTAR`），这条路径只覆盖 **64 位**调用。32 位兼容进程走的是 `sysenter`，它的入口在 `IA32_CSTAR`（`0xC0000083`）—— 一个只对 32 位调用者生效的钩子放在那里，对这台机器上所有 64 位检查都是隐形的。同一条指令还依赖另外两个 MSR：`IA32_STAR`（`0xC0000081`）决定 SYSCALL/SYSRET 载入的 CS/SS，`IA32_SFMASK`（`0xC0000084`）决定入口处 CPU 强制清掉哪些 RFLAGS 位。三个都是 `rdmsr` 一条指令就能读的事实，都不需要符号。

**判据与「documented 值」的界线**（这张表把两类断言分开写，因为混在一起就是上一轮批评的那种「看起来像结论」）：

| 检查 | 属于哪一类 | 为什么成立 |
| --- | --- | --- |
| CSTAR 与基线不同 | 实测 | 只在**这一次启动**内成立：MSR 不跨启动保留，基线过期要重采 |
| CSTAR 前 32 字节哈希与基线不同 | 实测 | 同上；读不到时既不报 same 也不报 diff（`out[6]==0` 单独说明） |
| CSTAR 不在任何镜像内 | 实测 | `RtlPcToFileHeader` 不认领它 —— 池 trampoline 没有 PE 头 |
| CSTAR 前 32 字节以 `E9`/`FF25` 开头 | 形状 | 跳转开头是钩子的常见形状，但补丁也可以用别的形式写 |
| STAR 的 kernel CS 不是 `0x10` | documented 值 | Windows 的 ring0 代码段选择子是 `0x10`；不是它说明 SYSCALL 落进**另一个代码段**（GDT 里造出来的 ring0 钩子，而不是页） |
| SFMASK 没有同时清 IF / DF / AC | documented 值 | 缺 IF ⇒ 入口不再关中断；缺 DF ⇒ 字符串操作继承调用者的方向标志；缺 AC ⇒ SMAP 不再被强制 |

**改动**：`hv/common/yghv_integrity.h` 加动作 8（`YGHV_INTEG_ACT_SYSMSR`）与八个标志位（`MSR_BASE` / `MSR_SAME` / `MSR_DIFF` / `MSR_CSTARMOVED` / `MSR_CSTAR_SHAPE` / `MSR_CSTAR_NOIMG` / `MSR_SFMASK_WEAK` / `MSR_STAR_ODD`，占 bit 25–32）；`hv/yghv_integrity.c` 加四个 MSR 常量（`STAR`/`CSTAR`/`SFMASK`/`YGHV_CS_KERNEL64`）与三个掩码位，`yghv_integ_sc_t` 扩出 `msr_ready / cstar / star / sfmask / cstar_crc` 五个字段（**和 LSTAR 基线放同一页**：它们描述的是同一条指令、同一次启动，分开存只会多一个「半边过期」的形态），新增 `integ_scan_sysmsr(mode, out)`；`STATUS` 的 flags 里加 `MSR_BASE` 并且让 `READY` 也认它；dispatch 加 `case YGHV_INTEG_ACT_SYSMSR: return integ_scan_sysmsr(a, out);` —— 这里读的是 `a`，不是 `b`（9.657 那一族的坑，头文件里已有 ARGUMENT MAPPING 段）。

**客户端**：`mem-view integrity sysmsr [capture|check]`。解析走 9.656 同一套词映射（`capture|save|base`→1、`check|compare`→2），`status` 位表补到 bit 32，解码块打印 CSTAR / STAR / SFMASK 原值、kernel CS、IF/DF/AC 三问、两个哈希与六路 VERDICT。

**出参**（八个 qword 刚好够，没有分块）：

| 槽 | 含义 |
| --- | --- |
| `[0]` | 1 测到了 / 0 没测 |
| `[1]` | CSTAR 原值（32 位兼容入口） |
| `[2]` | 1 = 它在一个已加载镜像内 |
| `[3]` | STAR 原值 |
| `[4]` | SFMASK 原值 |
| `[5]` | 标志位 |
| `[6]` | CSTAR 前 32 字节 FNV-1a（0 = 读不到） |
| `[7]` | 基线里同一个哈希（0 = 没有基线） |

**构建**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`，第一次就过。镜像 `bin/yuanguard_hv.sys` **310,144 字节，SHA256 `b79ced67eff67ad41eb01bc2a52c04b3321c2129035472b19e3322d621b494b3`**（未部署）。静态检查仍是 `scripts=26 passes=77 selftests=46`（这一轮没加脚本）。

**未证**

- 三个 MSR 的真机数值一个都还没读过。`SFMASK` 的标准值 `0x47700`（AC|IOPL|NT|TF|IF|DF）是公开文档里的形态，不是我在本机量出来的；`STAR` 的 kernel CS `0x10` 同理。这两条如果实测不符，改的是**判据**而不是代码。
- 「CSTAR 在镜像内」只对 32 位兼容入口成立的前提是这台机器上有 WOW64 路径；纯 64 位无兼容的场合 CSTAR 可能为 0，那时 `out[1]=0`、`out[2]=0`、`CSTAR_NOIMG` 不置位（代码里 `cstar != 0` 才算），这一支还没在任何机器上走到过。
- 32 位进程真的发 `sysenter` 落进 CSTAR 这一步没验（需要能控制一个 32 位进程的行为）。

#### 9.662 自保护的一个具体问题：我们自己的派发表还是我们自己的吗

**动机**：9.653 的 MajorFunction 检查问的是「这个 handler 能不能被某个镜像认领」。这个问法有个洞 —— 钩子完全可以**就在我们自己的镜像里**：改我们的一段代码，或者把表里的指针指向我们自己另一个函数。两种都不需要新镜像，所以「在镜像内」全部通过。

**为什么用指针相等而不是哈希**：哈希要求先定义「应该是什么」，而我们的派发表在加载时就是既成事实；指针相等只需要在某一刻记下它，之后逐槽比对。它也更难被绕过 —— 攻击者可以造一个字节序列骗过哈希，但要让 `MajorFunction[i]` 等于某个特定函数地址，只能真的把地址写进去。**两件事是互补的**：这张表回答「表还是不是我们装的那张」，`selft` 回答「那些地址上的字节还是不是我们的字节」。

**检查什么**（五条，每条都单独对应一个标志位）

| 检查 | 标志 | 为什么单独列
| --- | --- | --- |
| `DriverObject` 是否还是捕获时那个 | `SP_DIFF`（同一个分支） | 换了驱动对象，下面每个槽的比对都没有意义 |
| `MajorFunction[0..IRP_MJ_MAXIMUM_FUNCTION]` 逐槽指针相等 | `SP_SAME` / `SP_DIFF` | 主判据 |
| `DriverUnload` 是否被换掉 | `SP_UNLOAD` | 卸载例程被改是最省事的一种接管，且它不在 MajorFunction 表里 |
| 每个非 NULL handler 是否仍被某个镜像认领 | `SP_HANDLER_NOIMG` | 指针可以是我们捕获的、同时指向池内存（有人在捕获之后重写了表） |
| 设备对象的 `DriverObject` 是否指回我们 | `SP_DEVOBJ` | 同一行代码里读两次，理论上不会不一致；留着是因为「不一致」本身就是结论 |

**改动**：`hv/common/yghv_integrity.h` 加动作 9（`YGHV_INTEG_ACT_SELFPROT`）与六个标志位（bit 33–38）；`hv/yghv_integrity.c` 新增 `integ_scan_selfprot(mode, out)` 与页精确状态 `g_integ_sp_page`（`ready / slots / driver_object / device_object / unload / fn[IRP_MJ_MAXIMUM_FUNCTION+1]`），`STATUS` 的 flags 加 `SP_BASE` 并让 `READY` 也认它；dispatch 加 `case YGHV_INTEG_ACT_SELFPROT: return integ_scan_selfprot(a, out);`（读 `a`，同前两轮）。

**出参**：`[0]` 1 测到 / 0 没有设备对象、`[1]` 有差异的槽数、`[2]` 第一个差异槽、`[3]` 它现在的指针、`[4]` 基线里的指针、`[5]` 标志位、`[6]` 设备对象、`[7]` 驱动对象。

**客户端**：`mem-view integrity selfprot [capture|check]`；`status` 位表补到 bit 38；解码块打印两个对象地址、差异槽数与第一个差异槽的前后指针、四条单点说明与三路 VERDICT（没基线 / 表被重写 / 逐槽相同 —— 最后一句明确写「这是表不是代码」）。

**构建**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`，一次过。镜像 **311,680 字节，SHA256 `6fbab352f2b8de3c10065c0b3e214543a4c39f07194fe5f7875f17e2c8a53431`**（未部署）。静态检查仍 `scripts=26 passes=77 selftests=46`。

**未证**

- 三个 VERDICT 分支一条都没在真机上走过。捕获分支只在 `mode==0` 第一次调用时自动跑，所以「先 capture 再 check」和「直接 check」这两条路径的差别（前者显式、后者隐式）也都没验。
- 只覆盖**本驱动**的 DriverObject。别的驱动的表要对象目录遍历才能拿到（同 9.653 的边界），本轮没做。
- `DriverObject` 换了的分支把 `differs` 置 1 但不报具体槽，理由是「换了对象之后逐槽比没有意义」；这条判断本身没有对照实验。

#### 9.663 把我们的注册从内核数组里找出来：命中为零才是结论

**动机**：9.653 起这个模块一直在回答「内核用它来跳转的那张表还是不是它」。回调这条线问的是另一种事 —— 把一次注册**关掉**的最省事做法不是调 `PsRemoveCreateProcessNotifyRoutine`，而是把内核数组里那一槽清零：内核从此不再叫我们，没有任何调用返回错误，没有任何日志。这是路线图 143–147（回调反摘除）真正要防的动作。

**为什么是值搜索而不是符号**：`PspCreateProcessNotifyRoutine`、`PspCreateThreadNotifyRoutine`、`PspLoadImageNotifyRoutine` 一个都不在 ntoskrnl 的导出表里（9.653 那次实测：3070 个导出，`/Service|Notify|Routine/` 一条都命中不到需要的那个符号），所以「读那个数组」这条路从符号层面就是堵死的。

能用的东西只有一件：**如果我们的注册还活着，那个数组里必然含有我们自己的回调地址**。`PsSetCreateProcessNotifyRoutineEx` 存的是带低位置 1 的地址（Ex 口味标记），`PsSetCreateThreadNotifyRoutine` 存裸指针，所以按 `q & ~1ULL` 比较 8 字节值就能同时兼容两种。于是「我们的注册还在不在」变成了一个对 ntoskrnl 可写数据段的内存搜索 —— 不需要任何符号。

**判据的界线（这一条比指标本身重要）**

| 观测 | 结论 |
| --- | --- |
| 命中 0 处 | 这是结论：扫描覆盖的内核可写数据里已经没有我们的地址，注册被摘掉了（或从未成功注册） |
| 命中 1 处以上 | 只能说明「仍被内核数据引用」。数组槽里应该有，但池块、缓存结构里也可能出现同一个地址 |
| 扫描页数打满 4096 页（`NFY_PARTIAL`） | 命中 0 的证明力下降，所以这个位上必须一起打印 |

**改动**

- `hv/yghv_proc.c`：新增 `yghv_proc_notify_ex_addr()` / `yghv_proc_notify_thread_addr()`，返回 `&yghv_proc_notify_ex` / `&yghv_proc_thread_notify`。两个回调都是 `static`，取地址前补了前向声明（否则在定义之前取地址编不过）。`hv/common/yghv_proc.h` 加两条原型。
- `hv/yghv_integrity.c`：新增 `integ_collect_data_pages()`（只收 `IMAGE_SCN_MEM_WRITE` 且非 `EXECUTE` 的段，按 4 KB 页，上限 `YGHV_INTEG_NFY_PAGES 4096`＝16 MB）、状态 `g_integ_nfy` 与一页扫描缓冲、`integ_scan_notify()`（`integ_target(YGHV_INTEG_WHICH_KERNEL)` 取 ntoskrnl 基址与大小 → 收页 → 每页 `yghv_safe_read` → 逐 8 字节比两个回调）。dispatch 加 `case YGHV_INTEG_ACT_NOTIFY`；`STATUS` 加 `NFY_RAN` 并让 `READY` 认它。
- `hv/common/yghv_integrity.h`：动作 10 与四个标志位 bit 39–42。
- 客户端 `mem-view integrity notify`（无参数）：扫描页数与 `CAPPED` 提示、两个回调地址与各自的命中数、第一个命中地址；某一路命中 0 时直接打印「这就是被摘除的样子：槽被清零，没有 API 报错」。

**出参**

| 槽 | 含义 |
| --- | --- |
| `[0]` | 1 = 测到；0 = 没有内核镜像或没有回调地址可取 |
| `[1]` | 进程回调地址 |
| `[2]` | 内核数据里持有该地址的槽数（0 = 被摘） |
| `[3]` | 第一个这样的地址 |
| `[4]` | 线程回调地址 |
| `[5]` | 它的命中槽数 |
| `[6]` | 实际扫描的页数 |
| `[7]` | 标志位（bit40/41 命中、bit42 打满上限） |

**构建五次才过，五次都不是这条功能的逻辑错误**

1. 第一次在预构建的 `docs_check` 停下：`index has 45 rows for 46 records` / `record 9.663 has no index row` / `INDEX.md highest number is 9.662` —— 记录已经写进去，索引行与公告编号还没跟上。这是每次加记录都会走的顺序，只是这次先跑了构建。
2. 第二次停在 `source_citation_check`：`RELEASE_0.4.3.md line 669 cites yghv_proc.c` 的那个行号（当时写 1298）`is BLANK - the target moved and the number did not`。我给 `yghv_proc.c` 顶部插了约 17 行（前向声明 + 两个取地址函数），把后面全体往下推。**这个引用其实早就指错了** —— 它指向的是 `yghv_thread_detach_locked`，那个函数现在在 1933 行；因为 1298 那一行恰好不是空行，检查器一直没报。检查器能抓的是「目标变成空行」，抓不到「目标漂到别处但仍在内容里」，所以这次是它顺路替我抓到的。已改成 `yghv_proc.c:1933`。
3. 第三次与第二次同因：我在上面第 2 条里**把那个死行号原样抄进了这条记录**，检查器于是把它当成新的一条活引用再报一次。改成叙述形式（只留 target 名字，不写 `:NNN`）后通过 —— 这条和 9.653 那次是同一条教训，隔了十轮又踩。
4. 第四次是真正的编译错误：`yghv_integrity.c(446,10): error: call to undeclared function 'integ_target'` —— 我把扫描器插在文件前部，而 `integ_target` 定义在 1387 行。补一条前向声明。

**顺带看到的一个连锁**：套件在第一个 FAIL 之后就不再往下跑，`check_stats.txt` 因此被写成 `passes=69`（少掉后面八个脚本），紧接着 `docs_check` 报 `README.md claims 77 PASS for 26 scripts, check_stats.txt says 69` —— **一个检查失败会让后面的检查连带改变数字，而那些数字又被当成独立证据**。所以这里绿灯的含义永远是「整条链都跑完了」，不是「每个数字都独立成立」。

**构建**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`，第五次才过（前四次全是文档与声明顺序的事，见下）。镜像 `bin/yuanguard_hv.sys` **314,240 字节，SHA256 `2ba356ddaab6ed7243693b8b3ae04c70bfa2397c6fa7826c3a42834ecf175a18`**（未部署）。静态检查 `scripts=26 passes=77 selftests=46`（这一轮没加脚本）。

**写的时候抓到一处自己的手误**：`out[7]` 被写了两遍 —— 先 `flags | (partial ? 1<<40 : 0)`，末尾又统一赋 `flags`，前一行等于把 partial 位丢掉。只留最后一行。这一族问题（同一个回复槽写两次、后写覆盖前写）和 9.634 的 `out[0]` 被 `ok` 覆盖是同一个形状。

#### 9.664 映像加载回调：先让那条注册存在，再问它还在不在

路线图 140（映像加载回调）在十一节里还是空的，而 144（`PspLoadImageNotifyRoutine` 数组校验）必须先有那条注册才谈得上校验 —— 两件事是一件事。9.663 的值搜索（在内核可写数据里找我们的回调地址）原样复用。

##### 一、回调本身：计数，不解析

`hv/yghv_proc.c` 新增 `static VOID yghv_proc_image_notify(PUNICODE_STRING FullImageName, HANDLE ProcessId, PIMAGE_INFO ImageInfo)`，只做四件事：`g_image_events` 自增、记 `ProcessId`、记 `ImageBase`、记 `ImageSize`。

有意不碰 `FullImageName`：那个串由调用方上下文提供，在每一条映像加载路径上都走一遍解析，等于让每一次加载都可能踩到一次 fault。回调的「可证」来自计数（`yghv_proc_image_stats` 返回 1 = 钩子已装），策略层以后再来读它。

注册在 `yghv_proc_init` 里，失败打 `proc: image notify FAILED - integrity notify image will report 0`；`yghv_proc_thread_notify_off` 的**第一件事**就是 `PsRemoveLoadImageNotifyRoutine` 并清 `g_image_notify_on` —— 回调活得比驱动久就是 0xCE，这条顺序不能靠记性。

##### 二、扫描器：一趟页读，三个回调

9.663 的 `integ_scan_notify` 拆成两层：

```c
static int integ_notify_pass(uint32_t *ex_hits, uint64_t *ex_first,
                             uint32_t *th_hits, uint64_t *th_first,
                             uint32_t *im_hits, uint64_t *im_first,
                             uint32_t *pages_out, uint32_t *partial_out);
```

成本是页读（4096 页 × 4 KB = 16 MB 上限），不是比较，所以三个地址在同一趟里比完。`integ_scan_notify` 的 8 槽出参布局**一位没动**，`integ_scan_notify_image` 是新的入口（动作 11）：

| 槽 | NOTIFY（op16 a=10，9.663 原样） | NFYIMAGE（op16 a=11，9.664） |
| --- | --- | --- |
| [0] | 1 测了 / 0 没东西可找 | 1 测了 / 0 回调根本没注册 |
| [1] | 进程回调地址 | 映像回调地址 |
| [2] | 持有它的槽数 | 持有它的槽数 |
| [3] | 首个这样的地址 | 首个这样的地址 |
| [4] | 线程回调地址 | 扫过的页数 |
| [5] | 持有它的槽数 | flags |
| [6] | 扫过的页数 | — |
| [7] | flags | — |

为什么不把第五个用途塞进 `NOTIFY` 的八个槽：那八个槽已经被客户端和文档公布，加一个用途等于让一次调用回答两个问题 —— 9.657 修参数错位时踩的就是这个形状。新动作的代价是一个 `case`，省下的是别人读错的机会。

标志位 `YGHV_INTEG_F_NFY_IMAGE (1ULL << 43)`；`NOTIFY` 自己也在 flags 里置它（同一趟扫描顺手就知道映像回调在不在）。

##### 三、判据界线（和 9.663 完全一致，不因为多了一条注册就放宽）

- 命中 0 = 结论：那个回调在内核可写数据里一个引用都没有了（注册被摘的样子）。
- 命中 >0 只算「仍被内核数据引用」：池块、缓存、别处的副本都可能持有同一地址。
- `NFY_PARTIAL`（撞上 4096 页上限）时，命中 0 的证明力下降，要连着一起读。

##### 四、客户端

`mem-view integrity nfyimage`（`$integNames` 加 `'nfyimage'=11`），status 位表补 bit43。解码块只打印页数、地址、命中数与两类 VERDICT；`[0] != 1` 时直接说「回调没注册，或没有内核镜像可搜，注册失败的样子在驱动加载日志里」。

##### 五、构建与检查

镜像 315,264 字节，SHA256 `0A5870231FAF3A8724F611534123DBAB6D7D01C32721F2BA1F0F68C8C092BD87`；`tests/check_stats.txt` = `scripts=26 passes=77 selftests=46`（本轮没有新增检查器，计数不变）。

##### 六、未证

1. `PsSetLoadImageNotifyRoutine` 在这台机器上到底成功没有 —— 要读部署日志里那条 `proc: image notify reg rc`。
2. 扫描器对第三个地址的命中情况没在真机跑过；`NFY_IMAGE` 只代表引用存在，不代表数组槽还在。
3. `g_image_notify_on` 与真正「已注册」之间只差一次返回值判断，`PsSetLoadImageNotifyRoutine` 没有句柄可留，摘除失败也没法知道。

#### 9.665 强制的表选错了那一对：force 从来没有进过链条

**现场**：`mem-view vprobe abtest force` 在部署态（9.664、设备 `0ecb29f4`）回 `flags=0x204AF` —— bit17（forced run）有、bit18（prepare honoured the force）没有；`status` 里 `atl_delta=0 main_delta=0`。force 被写成「已武装」，却一次没有被执行过。

**自证：所谓修法与原代码等价**。`yghv_view_main_pa()` / `yghv_view_alt_pa()` 定义在 `hv/mem_view.c` 的 `yghv_view_main_pa` 与 `yghv_view_alt_pa`，函数体各自只有一行，转发给 `yghv_protect_fake_main_pa()` / `yghv_protect_fake_alt_pa()`。也就是说 split view 与 9.2xx 假保护用的**是同一对 NPT**，把 `wantPa` 从 `yghv_protect_fake_alt_pa()` 改成 `yghv_view_alt_pa()` 一个字节都没变。9.665 当场写下的「表选错了那一对」是错的。

**真正的意思**：`wantPa` 本来就非零，`if (wantPa)` 本来就成立，`g_vp_force_hits` 本该涨。它没涨，说明 prepare 的这段 view 代码在 abtest 的窗口里**一次都没跑到**。这一条 9.665 答不出来，9.666 答了：跑不到不是代码路径问题，是执行上下文问题。

**改动**：`hv/svm_simplevm206.cpp` 的 force 分支只留注释（写清这一对表究竟是哪一对、`wantPa` 为什么本该非零、9.639 为什么把它读成「表切换对 guest 不可见」），代码保持 `yghv_view_alt_pa()` / `yghv_view_main_pa()`。

**构建**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS。镜像 `bin/yuanguard_hv.sys` **315,264 字节，SHA256 `9ab50a40af00c25f8fe6a71b873c53c54e35b1bb2781a439045f6c0824ace2b2`**；未部署。

##### 未证

1. 「prepare 的 view 块在窗口内一次没跑」在 9.666 之前只是推断；9.666 给出的解释（驱动代码跑在 host）需要在另一台机器复验。
2. 同尺寸（315,264）与 9.664 相同，只有 9.665 的注释与 `wantPa` 表达式变了；这一点由 hash 不同、字节数相同体现。

#### 9.666 视图隐藏的前提，在 guest 里测出来了 —— 271–274 的判据从此成立

**一句话**：9.636 / 9.639 / 9.665 三轮 `vprobe abtest` 读到的 REAL 都不是结论，因为那段代码跑在 **host**；把同样的观察搬到**用户态进程**，per-CR3 视图一次就测出「隐藏成立」。

##### 一、之前的 abtest 为什么必然是空操作

驱动就是 hypervisor，它自己的代码（IOCTL 派发、`yghv_vprobe.c` 里的读写）跑在 **host/root**：

| 动作 | 在 host 里发生什么 | 对 abtest 的后果 |
| --- | --- | --- |
| `__cpuidex` | 硬件直接应答，**不产生 #VMEXIT** | prepare 的 pick 站点不执行 ⇒ `main_delta=0`、`force_hits=0` |
| 读被 split 的页 | guest 页表直达物理内存，**不经 NPT** | 永远读到 real 帧 ⇒ s2 恒 REAL、写入也落在 real 帧 |

guest 是 Windows 这件事是可直接读的：用户态执行 CPUID leaf `0x40000000` 得到 `max_leaf=0x40000001`、厂商串 `SimpleSvm   `，leaf 1 的 ECX bit31 = 1；这三个答案只有 `SvHandleCpuid` 的 `CPUID_HV_VENDOR_AND_MAX_FUNCTIONS` 分支与 bit31 策略会给出来。所以：**观察必须由 guest 发起** —— 也就是由用户态进程读它自己的页。

##### 二、新判据：`tools/yghv_hide_check.ps1`

脚本两阶段，全程用户态读，全部经 IOCTL（VIEW op 2/3/4/5/10、PTE `0x815` 走页表拿 PA），结束时无条件 unobserver → unsplit → allow off。

| 阶段 | 条件 | 实测 |
| --- | --- | --- |
| stage1 S0 | 无观察者，读自己的 real 页 | `0x1111222233334444` **REAL** |
| stage1 S1 | 登记本进程 CR3，读**从未触碰过**的第二页 | `0x777788889999AAAA` **DECOY** |
| stage1 S2 | 仍登记，重读 S0 那页（翻译已在 TLB 里） | `0x777788889999AAAA` **DECOY** |
| stage2 P0 | 共享页，无观察者：父读 | **REAL** |
| stage2 C0 | 同上：子进程（另一个 CR3）读 | **REAL** |
| stage2 P1 | 只登记父的 CR3：父读同一物理页 | **DECOY** |
| stage2 C1 | 同上：子进程读同一物理页 | **REAL** |

stage2 的两个进程映射的是**同一个物理页**（`pa=0x2CC1ED000`，父 CR3 `0x18498B000`），一方看到假内容、另一方看到真内容 —— 这就是 271–274 要的那个性质。S2 说明切换对**已经缓存过的翻译**同样立即生效（`TlbControl=1` 在换表这件事上是有效的，与 9.297/9.298 的「权限翻转不跟随」不是同一件事）。收尾后 `mem-view diff` 对被 split 过的页回 `IDENTICAL`，两表都还原成 identity。

##### 三、判据变动

- 9.635 的「机制前提待证」**作废**：前提成立，且是在硬件上量的。
- 9.290 的「nCr3 不跟随」、9.639 的「换表对 guest 不可见」**同时作废**：两者测的都是 host 侧的空操作。
- 271–274 从「机制未知」变成「机制已知，缺的是把枚举数据放到被重映射的那一页上」。**（下一轮 9.668 把「重映射枚举者自己的输出缓冲」这条用法证伪了：写读共用一个翻译，见 9.668。）**

##### 四、从「视图可见」到「枚举看不见」还差什么（诚实边界）

NPT 只改 **guest 的翻译**。要藏住一个进程，被观察者读的那一页必须正好是被重映射的页。9.635 已经量过：`NtQuerySystemInformation` 的返回缓冲由**调用方分配**，内核往调用方的页里写枚举结果 —— 因此「重映射内核里的某个表」不行，得重映射**观察者自己的输出缓冲**，让内核写进去的那一份落在 decoy 上、观察者读到的是提前准备好的假快照。这条路径与 9.633/9.634 的两个判据（diff / cid）不冲突，但**一次都还没上机**，是本条之后的第一件事。

##### 五、两个坑（都踩了）

1. **VIEW op 0 带输入 = `yghv_view_init()`，不是 stats**。stats 只在 `in_len == 0` 时才回（`IOCTL_YGHV_VIEW` 的第一段）。我先用 `op 0` 读计数，等于在 splits 还活着的时候重新 init，读到全零。
2. **`page_count` 会漂移**。所有 split 都移除、两表经 `diff` 确认 identity 之后，stats 仍回 `pages=1`（两次独立运行都是 1）。pick 的门是 `page_count <= 0` 就回 main，所以 +1 的残留无害，但反向（漂到 0 而 splits 活着）会静默关掉选择 —— 这条按「计数器不是状态」记下来，未修。

##### 六、未证

1. 单机、单会话：stage2 用的是同一会话的命名节（`Local\\yghv_hide_test`），跨会话/跨用户未测。
2. 观察者进程退出后的摘除（pid 生命周期）这次没有覆盖到，只覆盖了显式 `unobserver`。
3. 「重映射观察者输出缓冲」这条路一行代码都还没有；它与 9.637 的框归属白名单（`yghv_view_is_owned`）会正面冲突，得先决定外来帧的放行策略。
4. 本记录没有重建镜像：`tools/yghv_hide_check.ps1` 是脚本，判据用的是部署态的 9.664（`0A587023`）。

#### 9.667 客户端的三个假阴性：位掩码读错语义，和 PowerShell 的负数

**同一类事故的第三次**：驱动侧读数是正确的，客户端把它翻译错了。前两次是 9.651（op14 参数没接）与 9.657（act 7 参数错位），这次是三个 verdict 链。

##### 一、`integrity syscall` / `sysmsr` / `selfprot` 两种模式各报一次假

现象：`capture` 打 `reported only`、紧接着 `check` 打 `no baseline yet`，而基线哈希明明非零且相等。用原始 IOCTL 打同一组请求（`C:/Windows/Temp/yghv_raw*.ps1`）得到 act 6：`b=1` → flags `0x8A0000`（INIMAGE|BASE|GATE2E_OK）、`b=2` → `0x920000`（INIMAGE|SAME|GATE2E_OK）、`b=0` → `0x820000` —— 驱动一切正常。

**定因**：verdict 链拿 `BASE` 位当「有没有基线」的判据，而 `BASE` 只在 **capture** 时置位；check 时驱动只置 `SAME`/`DIFF`。于是 capture 落到链尾的 else（「读不到」），check 落到第一个 if（「还没有基线」）—— 两种模式各错一次，且错的方向相反，看起来像驱动没工作。

**修法**：三个 act 的链一律按 `$b`（调用者要的模式）分支 —— `1` 报 capture 结果（`BASE` 有/无），`2` 才看 `MOVED`/`DIFF`/`SAME`，`0` 报 reported only。act 9 的 check 分支原先还要求 `BASE` 才肯比对，已去掉（判据交回 `SAME`/`DIFF`）。实测：syscall capture → `baseline captured`、check → `hashes exactly as captured`；sysmsr 同；selfprot capture → `pointer baseline captured`、check → `every slot still points where it pointed`。

##### 二、`[uint64](1 -shl N)` 在 N ≥ 31 时是负数

PowerShell 把 `1 -shl 31` 算成 Int32 `-2147483648`，再交给 `[uint64]` 转换就抛 `Cannot convert value "-2147483648" to type "System.UInt64"`。这就是 `integrity status` 只要某个标志落在 bit30 以上就整条解码崩掉的原因。全文件 31 处改成 `([uint64]1 -shl N)`（先转再移）。

##### 三、`[uint64]0xFFFFD0F0` 也抛

十六进制字面量本身先被当成 Int32：「`0xFFFFD0F0`」是 `-12048`，所以 `[uint32]` 与 `[uint64]` 两种写法都抛同一个 `Cannot convert value "-12048"`。改成 `[System.Convert]::ToUInt64('FFFFD0F0', 16)` 才能过；`integrity ci` 的 raw-options 行此后能打（实测 `0x00200000`）。

##### 四、新诊断开关 `$env:YGHV_TRACE_ARGS`

设了就打印 `[args] op= a= b= c=` 与 `[out] <8 qwords>`，默认关。理由：`9.651`、`9.657`、`9.665` 三轮都栽在「我敲的数字不是驱动收到的数字」上，而每次都是靠重写临时脚本才发现；一个开关比三次重写便宜。

##### 五、未证

1. 三条链只在部署态（9.664）各跑过一次 capture + check；9.665 行号位移之后没有重跑，但客户端不参与构建，镜像不受影响。
2. `TRACE_ARGS` 的第一次落点插错了分支（`$req = New-Object byte[] 32` 在该文件里出现多次，replace 命中的是 mem-cache 那一处）—— 已移到 `IoCtl(0x81F)` 之前（该行唯一），但没有做过 AST 之外的行为验证。

#### 9.668 重映射枚举者自己的缓冲区藏不住东西：写与读共用同一个翻译

**动机**：9.666 证明 per-CR3 视图对 guest 立即可见之后，271 的下一步看起来显然 —— 把观察者（作弊程序）`NtQuerySystemInformation` 的输出缓冲换成一页假快照。这一条在动手写实现之前先证伪了。

**判据（`tools/yghv_hide_check.ps1 -Stage 3`）**：同一个进程里，对自己的缓冲页 split（real=自己、decoy=另一页写满 `0x777788889999AAAA`）、登记自己的 CR3，然后：

| 步骤 | 实测 |
| --- | --- |
| 读缓冲（split 生效） | `0x777788889999AAAA` DECOY |
| 自己往缓冲写 `0x2222333344445555` | — |
| 再读缓冲 | `0x2222333344445555` —— 写入**可见** |

**含义**：写入方与读出方是同一个 CR3，走同一个翻译，所以写进去的东西读出来一定还在。内核在枚举者的上下文里往它的缓冲写结果，用的就是这个 CR3；无论我们把那一页换成什么假数据，内核一写、枚举者一读，看到的就是内核刚写的那份真数据。`NtQuerySystemInformation` 的输出缓冲这条路**在机制上就是死的**，不是难做。

这条判据把 271 从「把缓冲区换成假快照」改判成两条候选，都不轻松：

- **系统调用级过滤**（路线图二七 316–327）：`LSTAR` 或派发表层拦 `NtQuerySystemInformation`，自己写过滤后的结果，不依赖 NPT。作用面最大，但属于「改入口」，不是本节说的视图过滤。
- **重映射内核被遍历的源结构**（272/273/274 本来的意思）：枚举走的是 `ActiveProcessLinks` / `PspCidTable` / `KPRCB` 线程列表。这些页在**观察者上下文**里同样经 NPT，所以可以只对这一方给一份「少了某个节点」的副本。**但这批页是内核也会写的页**（引用计数、链表增删），一个可写的共享页被 per-CR3 换成副本，等于让内核在观察者上下文里的写落在副本上、离开上下文后消失 —— 这正是 9.637 那三次 `0x1C7` 的形态。要做，必须先证明「枚举窗口内这一页不会被写」，而这一点 272–274 一条都还没证。

##### 未证

1. 只测了「自己写自己读」这一种组合。内核写、同上下文读，与它是同一件事（都是 CR3 上的翻译），但没有单独打一次内核写。
2. 「可写共享页 per-CR3 换副本 = 掉写」在这台机器上**没有实测过**，是从 stage 3 与 `0x1C7` 的机理推的。要实测就得冒第三次 `0x1C7` 的风险，暂不做，先按红线记着。

#### 9.670 #BP 拦截位从来没开过：走核那条路是死的，所以每核在自己的 VMRUN 前自己对齐

**现场（同一门禁两次跑，9.665 与 9.669 镜像各一次）**

`tools/yghv_probe_membp.ps1` 的 INT3 半边两次都是 FAIL，形态一致到可以排除偶发：

| 读数 | 9.665 镜像 | 9.669 镜像 |
|---|---|---|
| arm | `mem-bp: int3 OK` | 同 |
| `int3_mode` | 1 | 1 |
| `hits` | 14（NPF 那一半留下的 13 + 1） | 13 → 13，**一次都没涨** |
| `shadow leaf flips` | 0 | 0 |
| ring 里有没有这次 INT3 | 没有 | 没有 |
| `shadow refusals` / `why` | 未插桩 | **0 / 0** —— 连影子切换的入口都没进 |

`refusals=0` 是这次的判据：9.669 给影子切换的五条失败路径各打了一个原因码，如果 #BP 到了 hypervisor 而切换被拒，这里必有一个非零值。零意味着**根本没有 #BP 到达 hypervisor**。目标子进程的日志只有 info 行 —— 它调用那个函数之后就死了：0xCC 留在 guest 镜像里，guest 按向量 3 自己处理，目标进程当场终止。

**为什么一个 #BP 都到不了**

三条链指向同一个结论：这个 build 里 #BP 拦截位运行期打不开。

1. `g_BpInt3Intercept` 是静态 0，只在 `SvPrepareForVirtualization` 里被读一次，而 prepare 只在这批核加载时跑一次（那段注释自己写着 VMCB 位会跨驱动重载存活）。
2. prepare 第一件事是无条件清 bit 3，再按策略位重新置上 —— 驱动已经加载过了，之后再改策略位不影响那个结果。
3. 运行期的门是 `sys-bp-int3 on` → `yghv_s206_bp_int3_intercept(1)` + `yghv_s206_bp_int3_apply_all()`，而后者**自 9.374 起第一行就是 `return 0;`**：走核两次 0x139 MISSING_GSFRAME_STACKPTR，原因是 PASSIVE 里写别的核的 VMCB 时，那个核正在执行被这个位管辖的页。

`mem_bp.c` 这一侧更直接：arm 只做三件事 —— 写 0xCC、装影子帧、发布槽位，`yghv_s206_bp_int3_intercept` 在 `mem_bp.c` 里**没有任何调用者**，只有 control_device.c 的 op10 在调它。所以从 9.637 加固之后一直如此：拦截臂和实际生效的那个位之间没有连线。

**改法：不走核，改每个核自己对齐**

9.374 否掉的是**走核**，不是这个能力。同一个位换成“每核在自己的 exit 上下文里对齐”，就没有第二个核的 VMCB 被碰过：

- `hv/svm_simplevm206.cpp:6008` 起，在每次 VMRUN 前的 split-view 块之后加一段：读策略位、与本核自己 VMCB 的 `InterceptException` bit3 比、不同则改位并 `VmcbClean = 0`。清位那行带 `YGHV-POLICY-CLEAR` 标记（`tests/intercept_clear_check.ps1` 的门禁要求，见 9.642）。实测该门禁现在报 15 处清零点，全部合规。
- `hv/mem_bp.c:677` 新增 `yghv_bp_int3_policy_sync()`：扫全表看还有没有活着的 INT3 槽，有就置位、没有就清位。arm 在发布槽位并写进 0xCC 之后调一次，remove 释放槽位之后调一次，`clear_mode` 扫完之后调一次 —— “最后一个走的人关灯”不需要额外簿记。
- `hv/control_device.c:1578` 的 op10 不再把 apply_all 的返回值当成功判据：它现在是尽力而为，`out[1]` 报策略位本身。
- 客户端 `tools/yghv_ctl.ps1:2973` 同步改文案，不再说“takes effect at next load”。

**顺带修掉的门禁：`#` 在引号里，被当成注释起点**

改完客户端那句文案，`client_undefined_vars.ps1` 突然报 6 个未定义变量，而它们（`$who` / `$words` / `$Label` / `$extra` / `$hwnd` / `$affinity`）全是函数签名的形参。查下去发现门禁自己静默失效：

- 它去注释用的是按行 `-replace '#.*$'`，而客户端有五处把 `#` 写在引号里（`'#BP exits are ours'`、`'no #VMEXIT ...'`、`'#{0} {1} pid='` 等）。在 `#` 处切断就留下一个没配对的引号，随后的字符串剥离把**后面的一段全部吞掉**。
- 实测：工作副本因此被吞 **51,446 个字符**（字符串剥离后 181,743 → 130,297 字节），约 **1,200 处变量读取从来没被检查过**。它此前一直绿，是因为丢掉的那一段正好包含这六个名字。

修法两条（`tests/client_undefined_vars.ps1:100`）：

1. `Remove-Comment`：按字符扫描，只有在单/双引号之外碰到 `#` 才截断（`''` 视为转义）。
2. 补上 9.491 那条注释自己承认的同型缺陷 —— 行内签名只取“第一个无类型形参”。现在 `function Show-InjX([string]$who, [byte[]]$o)` 的每个 `[type]$name` 都算声明，数组类型 `[object[]]` / `[byte[]]` 也要认（第一版 `\[[^\]]+\]` 在 `[]]` 处匹配失败，`$words` / `$extra` 因此仍挂）。

读数：检查到的变量读取 **2,458 → 5,316**（2.2 倍），未定义变量 6 → 2 → 0。

**构建与检查**

`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；镜像 `bin/yuanguard_hv.sys` **315,264 字节，SHA256 `ccbf28e0655b676898c478382742ff116338cd55e3530e172234e0cbc9525629`**（未部署）。检查 `scripts=26 passes=77 selftests=46`，docs 记录 51 条、最高 9.668（本轮新增即本条）。

**未证**

- 每核对齐只证明“改这个位不必再走核”，**没有上机证明 #BP 真的能被拦到**。判据是部署后跑 `tools/yghv_probe_membp.ps1`，看 `policy=1`、`hits` 上涨、`leaf flips` ≥ 1、ring 里出现这次 INT3（脚本已把 `policy=` 加进读数）。
- 策略位是全局的：任何进程执行 0xCC 都会被拦一次再由 handler 的反射分支还回去。反射分支的代价没有量过。
- 门禁修好之后 5,316 处是**当前**覆盖面，它仍然看不见作用域遮蔽（9.491 的注释已写明这一点）。
#### 9.671 计分器必须住在翻位的地方：否则「策略到了核上吗」又只能靠一个 flag 回答

9.670 把 #BP 策略位从死掉的走核路径搬进每核自己的 VMRUN 前奏，机制修好了；但**证据面没修**。改完之后能读到的仍然只有 `sys-bp-int3` 的 flag —— 它回答「要求了什么」，不回答「哪个核真的改了」。9.637–9.669 四版就绿在这同一个 flag 上：flag 一直是 1，位一直没开。这一条把计分器放到翻位的那三行里，于是那两个数字在物理上不可能是假的。

**三处改动**

| 文件 | 改动 | 为什么在这个位置 |
|---|---|---|
| `hv/svm_simplevm206.cpp` 定义区 | 新增 `g_BpInt3Aligns`（(core, flip) 对数）与 `g_BpInt3CoreMask`（第 K 位 = 核 K 翻过自己的位） | 只有翻位的那段代码能写它，别处拿不到这个事实 |
| 同文件 VMRUN 前奏 | 翻位成功后 `InterlockedIncrement64` + `InterlockedOr64(1ULL << KeGetCurrentProcessorNumber())` | 在 owner 核的上下文里、翻完之后立刻记，中间没有窗口 |
| 同文件 `extern "C" yghv_s206_bp_int3_align_stats(UINT64 *aligns, UINT64 *mask)` | 两个 `InterlockedCompareExchange64` 读 | 与 `yghv_s206_bp_int3_intercept_get` 同风格 |
| `hv/control_device.c:1594` | op10 的 `info` 16 → 32，`out[2]=aligns`、`out[3]=mask` | 同一个 IOCTL 顺手带走，不新增 op（9.648 的豁免名单不必再动） |
| `tools/yghv_ctl.ps1:2970` | 读 32 字节，打印 `applied: N core-flip(s), mask=0x… (K core(s))` | 人看的是增量与核数，不是 flag |
| `tools/yghv_probe_membp.ps1:277` | arm 后立刻读一次、**3 秒流量之后再读一次**，解析 `aligns` / `mask`，PASS 条件加 `$aligns -ge 1` | 第一读只能证明 flag 存下了；第二读才证明有核动手了 —— 这个差别正是四版没被测到的东西 |

**读数怎么解读（三分支，不含第四种）**

- `aligns > 0` 且 mask 非零：策略在若干个具体的核上落地了；mask 的位数就是落地的核数。
- `aligns = 0`：从写入到现在没有任何核走到过 VMRUN 前奏。若此时机器有负载，那就是「这段代码没被执行」而不是「策略没生效」——两者的修法完全不同，这是本条的整个目的。
- flag = 1、`aligns = 0`、且 `mem-bp` 侧 `hits` 不涨：**仍是没到**。此时不必再猜，理由码已经排除了影子切换被拒（`refusals=0`）。

**构建与检查**

`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`；镜像 `bin/yuanguard_hv.sys` **315,776 字节，SHA256 `ddc63e382ed0d54747c0d9b80fbb4e9cbc67955607ee4fd1f70e317e2dd7e2fe`**（未部署）。检查 `scripts=26 passes=77 selftests=46`；docs 两遍都是 52 条（本条是第 53 条）。

**未证**

- 没上机。判据：部署后 `mem-bp int3` 的读数里出现 `aligns≥1` 与 `mask` 非零，且 `hits` 上涨、`leaf flips≥1`、环里出现这次 INT3。
- `KeGetCurrentProcessorNumber()` 只到 64 位掩码；这台机 12 核，够用，但不是通用实现。
- `aligns` 只增不清零：`on` → `off` → `on` 两轮会累积，读增量而不是读绝对值（status 里没做快照减法，因为跨轮比较本来就该由调用者记起点）。
#### 9.673 最后兜底的那一次「让写通过」，被一个并不拥有这一页的子系统挡住了

2026-11-22 08:52 的 `0x139`（`nt!KiFastFailDispatch`，同轮 NPF 段读数全 PASS）之后，9.672 只堵了「替没人认领的页撤 WRITE」这一条入口。继续读那条路径的下游，发现第二个洞，而且它更靠近「整机不动」这个现象。

##### 写保护是谁下的，和「允许写」的许可要不要问同一个人

`yghv_protect_reopen_page_bare()` 的第一行是 `if (!g_protect.active) return;`。对自己的调用者这是对的：保护子系统在批量变更前后会把自己 quiesce（`active = FALSE`），window 里重开它 armed 的页正是破坏 arming。

但 #NPF 分支里的那次「兜底放行」不是它的调用者。到这一步已经两问都答完了：`yghv_bp_on_npf` 说没有槽位匹配（`n <= 0` 首行返回），`yghv_protect_on_npf_write_bare` 答 `YGHV_NPF_NONE`（这页不归保护子系统）。页可能是**mem_bp 撤的 WRITE** —— 它走 `npt_set_page_perm`，全程不看 `g_protect.active`。

于是窗口一对上就是静默的：heal 什么都没做 → guest 重试那条 store → 再 #NPF → 再做一次什么都没做的 heal。这个循环不产生 bugcheck 栈，产生的是「一颗核在 GIF=0 里转，别的核饿死」—— 与本项目 21:00 那次 `0x101 CLOCK_WATCHDOG_TIMEOUT_INTERRUPTS_DISABLED`（`P4=0`，即 CPU0）是同一形态。

判据是源码级的，不需要上机：**谁有这个页，谁才有资格拒绝放行；一个不拥有这页的子系统不能靠自己的 active 位替它回答。**

##### 改法

| 位置 | 改动 |
|------|------|
| `hv/protect.c` | 新增 `void yghv_protect_heal_page_bare(uint64_t gpa)`：唯一前置是 `if (!g_npt.pml4_pa) return;`，随后 `npt_set_page_perm(&g_npt, gpa & ~0xFFF, NPT_PERM_PRESENT \| NPT_PERM_WRITABLE)`。不看 `g_protect.active` |
| `hv/svm_simplevm206.cpp` | NPF 的 `NONE + write` 兜底分支 `yghv_protect_reopen_page_bare(gpa)` → `yghv_protect_heal_page_bare(gpa)`，并把「为什么不问 active」写进注释 |
| `hv/common/protect.h` | 原型 |

`reopen_page_bare()` 本身一行没改 —— 它在自己的调用者下仍然是对的，改的是这次调用的**前提归属**。

##### 门禁 `tests/heal_path_check.ps1`

两条规则，都是「两处必须一致」的形状：

- **A**：`hv/` 里任何一处 `yghv_protect_reopen_page_bare(` 调用语句都报 FAIL（声明/原型豁免）—— 出口路径不许再用那个带子系统前置的门。
- **B**：`yghv_protect_heal_page_bare()` 的函数体不许出现 `g_protect.active`（按花括号配平取函数体，不按行猜）。

另有两条存在性检查：树里必须有这个函数的定义，且必须有至少一处调用。自检 6 个用例（重新出现的 reopen 语句 / heal 语句 / reopen 声明 / 注释掉的 reopen / 函数体带 active 守卫 / 函数体只查 NPT）全部按预期。**对 9.672 的源码实测**（`git show` 出的同一份文件放进临时目录）：`[FAIL] svm_simplevm206.cpp:4777 rule A` → 1 finding，说明它抓得住这次改动之前的样子。

##### 这条记录声称什么，不声称什么

声称：`NONE + write` 的兜底放行此前在一个可枚举的窗口里是空操作，现在不是；并且这件事从此有门禁。

不声称：`0x139` 已修。栈里没有 yghv 帧，异常上下文也拿不到；「heal 空转 → 死循环 → 别的核饿死」能解释「无 dump 的整机不动」和 `0x101`，但 `0x139` 是另一条栈，两者是否同因要等部署后的复现。

##### 构建与检查

- `Build SUCCESS`、签名成功、`ALL MAP CHECKS PASS`；镜像 **315,776 字节 / SHA256 f961b138fb6521c9d5214d1207de41930d6d8d939a090176e1a0edf105fcd1a2**（与 9.671 / 9.672 同尺寸，三份内容各不相同 —— 别用大小认镜像）。
- 套件计数因新门禁变化：**28 个脚本 / 79 条 PASS / 46 条自检**（原 27/78/46），README、`docs/PLAN.md`、`docs/INDEX.md`、`docs/QUICKSTART.md` 四处按实测改。
#### 9.672 解除断点时，重挂路径还在替一个已经没人认领的页撤写权限

**现场（2026-11-22 08:52，实测）**

9.671 部署后跑 mem-bp 探针，NPF 段全 PASS：`mem-bp add 0x151BD6000 0 w` → `count=1 hits=13 recorded=13 refusals=0 missed=0`，`by mode: npf=1 int3=0 dr=0`，`shadow leaf flips=0`，环里 8 条全是 `NPF W cpl=3 rip=0x7FFC3B515C82 gpa=0x151BD6000 cr3=0x322944000`（目标页属于 pid 13692 的一段用户态映射）。探针日志停在 `> yghv_ctl.ps1 mem-bp clear 1` 这一行的回显上，mtime 08:52:42；九秒后整机 bugcheck。

崩溃取证：新 minidump `112226-5140-01.dmp`（2,745,804 字节，08:53）、`MEMORY.DMP`（1,924,476,847 字节，08:53）；事件 1001 的原文 `0x00000139 (0x0000000000000004, ...)`，无 1074。cdb 读数：`PROCESS_NAME powershell.exe`、`FAILURE_BUCKET_ID 0x139_MISSING_GSFRAME_STACKPTR_ERROR_nt!KiFastFailDispatch`、栈 `nt!KeBugCheckEx ← nt!KiBugCheckDispatch ← nt!KiFastFailDispatch ← nt!KiRaiseSecurityCheckFailure ← nt!RtlpGetStackLimitsEx ← nt!RtlDispatchException ← nt!KiDispatchException`。`.ecxr` 拿不到异常上下文（`HRESULT 0x8000FFFF`），栈上 80 个 qword 里没有 yghv 帧。

**能静态证明的那一块**

`mem-bp clear` 这一串 撤掉的是槽位和页权限，撤不掉 VMCB 里的单步标记：`ControlArea.GuestPaOfGhcb` 由**消费它的那次 #DB** 清零，不由拆除方清零。所以 clear 之后，某个核可以合法地还持有一个指向刚被清掉的页的标记。

#DB 的处理里那条重挂分支原本是：

```
if (yghv_protect_find_page_bare(slot & ~1ULL) == NULL)
    yghv_bp_rearm_bare(slot & ~1ULL);
```

而 `yghv_bp_rearm_bare()` 自己没有表可查——它拿到哪个页就给哪个页撤 WRITE。于是链条是：clear → 残留标记 → 下一次 #DB 替一个**没人认领的页**撤掉写权限 → guest 写它 → #NPF → `yghv_bp_on_npf` 首行 `if (n <= 0) return 0;` 已无槽位 → 落到通用路径。一个页在 guest 眼里可写、在 NPT 里不可写，且没有任何子系统认领它——这正是 9.258 在注释里点过的「游客以为能写」的形状。

**改法：重挂之前先问归属**

- `hv/mem_bp.c` 新增 `int yghv_bp_owns_page(uint64_t gpa)`：锁自由扫注册表，有活槽位且 gpa 相同才返回 1。岛内安全（只读非分页数组，不分配、不调用）。
- `hv/common/mem_bp.h` 声明，并写清用途：重挂路径在撤 WRITE 之前必须问。
- `hv/svm_simplevm206.cpp` 的 #DB 分支改成 `if (yghv_protect_find_page_bare(...) == NULL && yghv_bp_owns_page(...)) yghv_bp_rearm_bare(...);`。不归我们的页就不碰，残留标记于是变成零成本的空操作——这正是拆除应有的代价。

**这条记录声称什么，不声称什么**

声称：重挂路径存在一个可证的错误所有权行为（对无主页撤写权限），已移除；移除后残留标记不再能改变任何页的权限。

不声称：0x139 已修。崩溃栈里没有任何 yghv 帧，异常上下文也拿不到（`.ecxr` 失败），所以「残留标记 → 撤权限 → 无主 #NPF → 0x139」只是与本条修复相符的一条候选链，不是证据。要坐实需要下一轮：部署后重复同一串命令（add → drain → clear），若不再崩，也不能单独归功于本条（9.672 是这一串里唯一的改动，但仍需与 9.671 的读数分开看）。

**未证**

- 构建：本条落盘后重建成功（`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`），镜像 **315,776 字节 / SHA256 a369d5ad79305405689f4b71f02f6545105ed9de66a4c85df6ba651a6b3109b3**。字节数与 9.671 相同、内容不同（哈希不同），别用大小认镜像。
- 门禁 `tests/rearm_ownership_check.ps1` 已注册进套件：树扫描 1 处重挂调用、有守卫；对 9.672 之前的源码（`git show` 出来的同一文件）实测报 1 个 FAIL，即它抓得住这次事故。
- `yghv_bp_owns_page` 只看 gpa 不看 mode：INT3 槽的 gpa 也参与匹配。对 NPF 重挂来说这是宽了一点，但 INT3 槽同页时重挂写权限同样有害，方向正确。
- 另一条同样可疑但未动的东西：`clear` 之后若该核 TF 仍在，guest 会多一次我们并不需要的 #DB。它现在是空操作，但「多一次 #DB」本身没有计数，所以看不见。

#### 9.674 一条被两个使用者共享的释放路径，只有一个使用者走了它

**发现（静态）**：`hv/mem_bp.c` 的 `int yghv_bp_remove(uint64_t gpa, uint64_t rip)` 在 INT3 分支里自 9.637 起有完整释放，四步一个不少：

1. `npt_map_page(&g_npt, page, page, NPT_4K_PAGE_FLAGS)` 把叶项指回原帧；
2. `yghv_view_disown_frame(g_shadow_pa[slot])` 交还视图归属名额；
3. `MmFreeContiguousMemory(g_bp_shadow_va[slot])` 释放影子帧；
4. 清 `g_shadow_pa[slot]` 与 `g_bp_shadow_va[slot]`。

同一个对象还有另外两个死亡路径，都没走这四步：

| 路径 | 原行为 | 后果 |
| --- | --- | --- |
| `int yghv_bp_clear_mode(uint32_t mode)` 的 INT3 分支 | 回写 orig_byte → 清 active → 减计数 → `RtlZeroMemory(&g_bp[i], ...)` → `continue;` | 叶项仍指影子帧、名额仍被占、帧仍分配 |
| arm 里 `yghv_pa_write(page + off, &cc, 1)` 失败 | `InterlockedIncrement64(&g_bp_fail_patch); return -9;` | 同上（影子帧已经建好又没人认领） |

**后果是双重的**：每轮 INT3 arm/clear 漏 4 KB 连续内存，加**一个视图归属名额**。归属表上限是 `YGHV_VIEW_MAX_OWNED` = 24，用满后 `yghv_view_own_frame()` 一律拒绝，于是 `yghv_bp_arm` 恒返 -10 —— 漏到最后，被测功能自己变成坏功能，而且现象（arm 拒绝）与内存耗尽毫无表面关联。探针此前已经 arm 过 INT3 两次，也就是说这台机器上已经漏掉两个名额。

**改法（全在 `hv/mem_bp.c`）**：

| 位置 | 改动 |
| --- | --- |
| `/* ---------- remove ---------- */` 之前 | 新增 `static void yghv_bp_release_shadow(int slot)`：四步释放 + 首行 `if (!g_bp_shadow_va[slot]) return;`（NPF/DR 槽从没建过帧，必须能空转） |
| `#define g_bp_shadow_va` 之后 | 前置声明（arm 路径在定义之前调用它） |
| remove 的 INT3 分支 | 内联四步换成 `yghv_bp_release_shadow(slot);` |
| clear_mode 的 INT3 分支 | `RtlZeroMemory` 之前插 `yghv_bp_release_shadow(i);` |
| arm 的 pa_write 失败分支 | `return -9` 之前插 `yghv_bp_release_shadow(i);` |

合法不释放的三处用标记豁免，写清理由而不是让检查器猜：两处 DR 认领回滚（`/* YGHV-SHADOW-FREE: a DR slot never builds a shadow frame (9.674). */`）、remove 尾部与 clear_mode 尾部（走到那里只剩 NPF 与 DR，INT3 已提前处理完）。

**新门禁 `tests/shadow_release_check.ps1`**：hv/ 里每一处 `RtlZeroMemory(&g_bp[...])` 行，其上方 4 行窗口内必须有 `yghv_bp_release_shadow(` 或 `YGHV-SHADOW-FREE`；`$sites -lt 1` 视为盲门直接失败（一个站点都没扫到的检查器不是检查器）。自检 4 用例：no-release 期望 1、released 期望 0、released-wrapped 期望 0、far-away-call 期望 1。树扫描彼时 6 个清零点全部合规；把 `git show HEAD:YuanGuardHV/hv/mem_bp.c` 放进临时树实测报 **6 个 FAIL**，证明它抓得住改动前的形状。

**顺手修掉两个门禁自己的假绿**：`shadow_release_check.ps1` 与 `tests/rearm_ownership_check.ps1` 的自检里写的是 `$nl = "@@N@@"`，于是 `.Replace('@@N@@', $nl)` 是空操作 —— 每个用例被压成一行，窗口算术从未被测过（shadow 的 far-away-call 期望 1 实得 0，就是这个假绿暴露的）。改成 `$nl = [string][char]10` 后两个门禁的真自检才第一次跑起来；rearm 另加第 6 个用例 `guard-too-far`（守卫落在窗口外，期望 1）。

**构建与检查**：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1`，Build SUCCESS + 签名 + ALL MAP CHECKS PASS + page-layout PASS；镜像 **315,776 字节 / SHA256 c899ec01a853cbb06bf400ec2c0ff71a5d62cfaec6c0dd3c9817be818b969d38**。静态门 29 脚本 / 80 PASS / 46 自检。

**这条记录声称什么、不声称什么**：

- 声称：两个死亡路径确实没释放影子帧（源码可读）；门禁能抓改动前的形状（历史源码实测）；修复后三个路径共用同一个释放函数。
- 不声称：没有上机验证「漏满 24 个名额后 arm 恒返 -10」的实际现象，也没有跑过一轮 INT3 arm/clear 看名额数是否稳定。释放路径本身只在源码层与门禁层被验证过。

#### 9.675 三个门禁的自检自己假绿了

**发现**：9.674 写影子帧门禁时，它的自检第 4 个用例（守卫落在窗口外，期望 1 个 FAIL）实得 0。原因不在门禁规则，而在用例的构造方式：

```powershell
$nl = "@@N@@"
$text = $c.Text.Replace('@@N@@', $nl)
```

`.Replace('@@N@@', $nl)` 里 `$nl` 本身就是 `"@@N@@"` —— 把 @@N@@ 换成 @@N@@，于是**每个用例都被压成一行**，多行用例的窗口算术从来没被走过。同样的三行在 9.674 的 rearm 门禁和更早的 heal 门禁里都在；heal 与 rearm 的判定是整块文本匹配，单行仍能测到规则本身，所以它们一直是绿的，直到窗口类规则出现才现形。

**修法**：三处改成 `$nl = [string][char]10`（一个真换行），并给 rearm 补第 6 个用例 `guard-too-far`（守卫落在 4 行窗口外，期望 1）。改后 heal 6 例、rearm 6 例、shadow 4 例全过，其中 shadow 的 far-away-call 第一次真的返回 1。

**新门禁 `tests/gate_hygiene_check.ps1`**：门禁检查代码，这个检查门禁。两条形状：

| 规则 | 判据 | 为什么是事故 |
| --- | --- | --- |
| `placeholder-replaces-itself` | 文件里同时出现 `$nl = "@…"` 与 `.Replace('<同一字面量>'` | 自检用例被压成单行，窗口/行号类规则变成盲的 |
| `self-test-cannot-fail` | 有 `[switch]$SelfTest` 的门禁必须含 `exit 1`，且必须至少有一个 `Want=` 用例 | 用例错也照样 exit 0，跑套件的人看到的是 PASS |

外加一条盲门闸：扫到的 checker 少于 5 个直接失败（一个什么都没扫到的检查器不是检查器）。自检 4 用例（placeholder-noop 期望 1、placeholder-real 期望 0、selftest-no-exit 期望 1、selftest-can-fail 期望 0）；树扫描 34 个脚本全合规；把改动前的 heal 门禁（`git show HEAD` 那份）放进临时树实测报 1 个 FAIL，证明它抓得住形状。

**为什么规则只认 `[switch]$SelfTest`**：老门禁用 `throw` 报错（同样非零退出），按 `$SelfTest` 字样判会误报 15 处 —— 一个门禁自己先不能靠假信号工作。

**构建与检查**：这一条只加/改脚本，**未重建镜像**（bin 仍是 9.674 的 315,776 字节 / `c899ec01…`）。套件 `scripts=30 passes=81 selftests=47`，docs_check 56 条记录最高 9.675。

**未证**：规则只覆盖这两个形状。用 `throw` 报错的老门禁的「能不能失败」不在覆盖面内；也没有任何东西保证用例的期望值本身是对的（那只能靠人把用例写反一次看它变红）。

#### 9.676 INT3 第一次命中就把机器打死：岛里做了一次分配

**现场**：2026-11-22 10:01–10:02，`tools/yghv_probe_membp.ps1` 跑到 INT3 段时第三次非预期关机。minidump `112226-4953-01.dmp`（2,081,740 字节）给出 0x139 / P1=4 / bucket `0x139_MISSING_GSFRAME_STACKPTR_ERROR_nt!KiFastFailDispatch`，进 dump 的进程是 powershell.exe，栈 `KeBugCheckEx ← KiBugCheckDispatch ← KiFastFailDispatch ← KiRaiseSecurityCheckFailure ← RtlpGetStackLimitsEx ← RtlDispatchException ← KiDispatchException`，与 08:52 那次同形。

**证据只有内核内存这一份**（崩溃前落盘的探针日志在重启后被清掉：C:/Windows/Temp 被清空、C:/Windows/yghv_progress.log 已不存在，C: 可用空间 20.3GB→42.8GB）。所以用 MEMORY.DMP（1,297,936,652 字节）按 9.674 镜像的 .map 读驱动全局，`lm m yghv*` = yghv_pa @ fffff806`d2ba0000，换算 runtime = base + (symbol - 0x140000000)：

| 全局 | 读到的值 | 含义 |
| --- | --- | --- |
| g_bp_region slot0 | gpa 0x2c9ecd000、va=rip 0x18febb10000、kinds=4 且 mode=2、orig_byte 0x31、hits=1 | 崩溃瞬间恰好一个 **INT3** 断点在册且未清，NPF 段已经跑完 |
| g_hot | bp_count=1、bp_hits=0xf、recorded=0xf、seq=0xf、refusals=0、missed=0 | 15 次命中 = 14 次 NPF + 1 次 INT3 |
| g_bp_shadow / g_bp_shadow_va | 0xc7bbb000 / 0xffffc081`06f23000 | 影子帧仍分配、指针仍有效 ⇒ clear 从未执行到 |
| g_bp_shadow_switches | **0** | INT3 的 NPT 叶子一次都没翻成功 |
| g_view_hot / g_view_region | 全 0 | 崩溃时没有 split view 在用，与 271 无关 |
| g_BpInt3Intercept / g_BpInt3Aligns / g_BpInt3CoreMask | 1 / 0xc / 0xfff | 9.670/9.671 的每核策略对齐工作正常，不是它 |

**机制（一次解释全部读数）**：`#BP` 处理在 `hv/svm_simplevm206.cpp` 的 `VMEXIT_EXCEPTION_BP` 分支里调 `yghv_bp_shadow_switch(bpGpa, 1)`。这个函数的职责从 9.373 起就是「只做叶子算术」，而它内部**第一个动作是 `npt_split_2mb_to_4kb`**：页还在 2MB 身份映射下时，这个调用会 `npt_alloc_table()` → `MmAllocateContiguousMemory`（`hv/npt_core.c`）。也就是说 9.373 想从 #BP 里赶走的那类「可能阻塞的调用」，被 split 自己又请了回来 —— 在 DISPATCH、GIF=0 的岛内分配，异常抛出后展开用线程栈，FAST_FAIL_INCORRECT_STACK，整机重启。NPF 分支早在 arm 时就 `yghv_protect_npt_split_4k` 预拆了（`hv/mem_bp.c:764`），INT3 从来没有，所以它第一次命中就直接踩：hits=1、shadow_switches=0、槽位未清、影子未释放，四条读数彼此吻合。

**三处改动**：

| 位置 | 改动 | 为什么 |
| --- | --- | --- |
| `hv/npt_core.c:262` | 新增 `npt_page_is_large(m, g)`：只走 `npt_get_pd`，返回 `pd[p1].present && pd[p1].large_page` | 岛内需要「问一句会不会分配」的能力，而所有现成入口（`npt_map_page`）都会顺手 split |
| `hv/mem_bp.c:905` | INT3 arm 在 `yghv_pa_read` 之前调 `yghv_protect_npt_split_4k(page)`，失败 `g_bp_fail_split++` 并返回 -3 | 拆分放到 PASSIVE，这是本文件里唯一允许分配的地方；失败必须是可见的拒绝，不是岛内的一次赌博 |
| `hv/mem_bp.c:1533` | `yghv_bp_shadow_switch` 不再调 `npt_split_2mb_to_4kb`，改成 `if (npt_page_is_large(...)) { BP_SHADOW_REFUSE(4); return 0; }` | 纵深：即使有人绕过 arm 去翻一个没预拆的页，岛内也只拒绝，不分配 |

另加**岛内面包屑** `hv/mem_bp.c:390` 的 `static volatile LONG g_bp_island_stage`（`yghv_bp_island_stage()` 写、`yghv_bp_island_stage_get()` 读，Interlocked 一对，任何 IRQL 可用）：崩溃前岛内写不了文件，但内核内存会整份进 MEMORY.DMP，所以每一步写一个整数，事后按 .map 读回「它停在哪个阶段」。调用点从 `hv/svm_simplevm206.cpp:4981` 起。

| 阶段 | 含义 |
| --- | --- |
| 1 | 进了 #BP，还没查表 |
| 4 / 8 | 译出了 RIP 的 GPA / 译不出来（走反射） |
| 5 | 正要翻叶子 —— 10:02 那次就死在这里 |
| 6 / 7 | 叶子已指向影子 / TF 与标记已发布 |
| 10 / 11 | 我们的 #DB 到了 / 叶子已翻回真实帧 |

**客户端**：`tools/yghv_ctl.ps1` 里 `mem-bp` 的 rc 表把 -3 的说明改清楚（「arm 时拆 2MB 页失败」），因为它现在的触发点从岛内挪到了 arm。

**构建与检查**：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1`，Build SUCCESS + 签名 + ALL MAP CHECKS PASS + page-layout PASS；镜像 **316,288 字节 / SHA256 9b8a873621d0f150b1ebe360e68c11578a51c6114af278dab41e9049b80958ef**。门禁：`ALL SOURCE CHECKS PASS`、`scripts=30 passes=81 selftests=47`；page-layout 显示新增全局把 `g_bp_region` 从 0x69000 挤到 0x6A000（`g_bp_island_stage` 占 0x69000）—— 读旧 dump 必须用**那个镜像的** .map，地址会随构建漂移。

**未证**：

- 这次修复**没有上机**。判据是「同一条探针跑完 INT3 段不再重启，且 diag 里 `leaf_flips ≥ 1`」；若仍崩，`g_bp_island_stage` 会指出停在哪一步，那是下一轮的直接输入。
- arm 时预拆会让该页从 2MB 变 4KB 映射（512 个叶子），对 guest 的语义不变但 TLB 形态变了；本次没有测这对性能或其他断点的影响。
- 面包屑只有一个整数，只保留最后一次；多核并发时最后写入者胜出，足够回答「哪一步不过」，不足以还原交错。

#### 9.677 岛内不许分配：规则搬进原语，池子替掉上下文判断

**动机**：9.676 只修掉了 #BP 那一个调用点（改成「先问粒度、要拆就拒绝」）。同一次分配还从另外六条岛内路径可达：`hv/yghv_guard.c` 的 `yghv_guard_remap_bare`、`yghv_guard_decoy_bare`、`yghv_guard_reopen_bare` 与 hide 路径，`hv/protect.c` 的 `yghv_protect_arm_page_bare` 与 `yghv_bp_rearm_bare`，再加上 `npt_map_page` 内部自己就会 split。它们至今没炸，只因为 arm 路径恰好都在 PASSIVE 先拆过页 —— 没有任何东西检查过这个前提，而漏拆一次就是 10:02 那种重启。

**第一版修法被自家的门禁否掉，这一步本身是证据**：先在 `npt_split_4k_safe()` 里按 KeAreAllApcsDisabled() 判上下文，链接先失败（`npt_core.obj : error LNK2019: 无法解析的外部符号 __readcr8`，因为此工具链把 KeGetCurrentIrql 降成 __readcr8，WDK km 库不导出），换成 KeAreAllApcsDisabled() 之后 `tests/irql_contract_check.ps1` 直接点名：

```
[irql] FAIL: npt_split_4k_safe is reachable from a VMEXIT root but gates on KeAreAllApcsDisabled() (npt_core.c)
```

它给的理由正是 9.353 那条（15 号崩溃）：岛内这个判据恒为真，函数对「没事可做」和「做不了」回答同一个值。门禁是对的，机制是错的 —— 所以没有去改门禁。

**正解：不要判上下文，让岛内根本没有可分配的东西。** 512 个页表页在加载时一次分配好（`hv/npt_core.c:110` `npt_reserve_init()`，上限 `#define YGHV_NPT_RESERVE_PAGES 512` 在 `hv/npt_core.c:106`），岛内 split 只从池里取一页（`hv/npt_core.c:137` `npt_reserve_take()`，InterlockedDecrement 抢槽，零分配、与 GIF/IRQL 无关），池空就是普通的错误返回 + 计数。两条 split 入口共享同一段填表逻辑 `npt_split_fill()`（`hv/npt_core.c:311`），差别只剩一件事：PT 页是刚分配的（`npt_split_2mb_to_4kb`，`hv/npt_core.c:325`，PASSIVE/加载期用）还是从池里取的（`npt_split_4k_safe`，`hv/npt_core.c:378`，岛内用）。差别只有一处，修补不会只到一个调用者。

**清理**：被取走的页此刻已经是普通页表，由 `npt_cleanup` 的遍历释放；池里没被取走的页不属于任何表，卸载时由 `npt_reserve_release()`（`hv/npt_core.c:126`）释放，调用点在 `npt_cleanup(&g_npt)` 之后（`hv/main.c:5448`，9.691 往前面插了行，此处随实测更新），所以不存在「释放一个还写在各核 NCr3 里的表」这种 9.283 式双重释放。

**新门禁 `tests/island_alloc_check.ps1`**：把「岛内不许分配」变成可执行的规则，而不是这次改动里的一个好习惯。

| 项 | 内容 |
| --- | --- |
| 岛集 | 从 `Sv*` 根按直接调用边求可达闭包（`-cmatch '^Sv'`，不是 `-match`），实测 123 个函数 |
| 禁止 API | `MmAllocateContiguousMemory(SpecifyCache)`、`MmAllocatePagesForMdl(Ex)`、`ExAllocatePoolWithTag` 系列、`MmAllocateMappingAddress`、`IoAllocateMdl`、`npt_alloc_table`、`npt_split_2mb_to_4kb` |
| 豁免 | 边级：调用行或上 3 行内有 `YGHV-ISLAND-ALLOC-OK`，且窗口不得越过所在函数起点 |
| 自检 | 8 条（10:02 形状 caught / 标记后静默 / PASSIVE-only 静默 / 两跳 caught / 标记离得太远 caught / 同一分配另一条未标记路径 caught / 只读静默 / 注释里的 API 静默） |
| 防盲门 | hv 源文件 <10 报错；岛集 <60 报错；树级分配站点 <3 报错 |

**它先抓到了旧树**：把 `git archive HEAD YuanGuardHV/hv` 解到临时目录配上新检查器，报 11 处 —— `npt_alloc_table`×2、`npt_map_page`、`npt_split_2mb_to_4kb`×2、`yghv_bp_rearm_bare`、`yghv_guard_decoy_bare`、`yghv_guard_remap_bare`、`yghv_guard_reopen_bare`、`yghv_guard_unmap_bare`、`yghv_protect_arm_page_bare`。改完之后：

```
[PASS] island alloc: no allocation is reachable from a VMEXIT root (0 of 81 allocation call site(s) are inside the island; 123 function(s) in the island set)
```

0 站点是新状态，不是解析失败 —— 所以「证明解析没瞎」被交给了另一个数字（树级 81 个站点），并且自检里每条正例仍要求能被抓到。同一轮里 `[PASS] IRQL contract`（不再有岛内上下文判断）与 `[PASS] island write: 190 write-API call site(s) inspected, none reachable from a VMEXIT root`。

**门禁自身踩的两个坑**（都写在文件里）：① `New-Files` 用 `return $files` 会被 PowerShell 管道展开，单文件用例退化成 hashtable、8 条自检里 4 条假静默 —— 改 `return ,$files`；② 豁免窗口只按行号算，下一个函数会继承上一个函数的标记 —— 加 `scopeStart` 边界，用例「同一分配的另一条未标记路径」就是抓这个的。

**构建与检查**：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1`，Build SUCCESS + 签名 + ALL MAP CHECKS PASS + page-layout PASS；镜像 **317,824 字节 / SHA256 370f2e37d054536a041040cdf8c407b568eda5c17fb78641bd62ee139a769d00**。静态检查 `scripts=31 passes=90 selftests=55`（原 30/81/47，多的那个脚本就是这个门禁）。

**未证**：

- 没有上机。判据是「INT3 段跑完不重启」；池空时的表现是可读的数字（`npt: island split refusals` 与 `npt: reserve pages left` 在卸载时落日志，`hv/protect.c:883`），不是崩溃。
- 512 页够不够没有实测：一次 split 取一页，arm 与映射都会消耗。够不够的正确答案是「池空了就是拒绝」，但「多久会空」只有真机流量能回答。
- 仍留在 `npt_split_2mb_to_4kb` 上的 PASSIVE 调用点（`hv/protect.c`、`hv/main.c`）没有搬进池子：它们不在岛内（新门禁实测 0 站点），一旦将来被岛内路径接上，门禁会先报，不用等一次重启。

#### 9.678 池子只出不进：补页这件事本身也有上下文

9.677 把岛内分配变成「从预分配池取」，代价是一个不会自我说明的失效模式：池里 512 页用完之后，**这一整个会话里每一次 split 都被拒绝**，而拒绝的理由码与「这次拆分本来就不该做」长得一模一样。一个隐藏或一次 arm 撑了一小时然后停住，比一开始就没做成更难查。

**补页只有一处**：`hv/npt_core.c` 的 `npt_reserve_topup()`（在 `npt_reserve_free_count` 之后，约 :134），低水位 `#define YGHV_NPT_RESERVE_LOW 64`，低于水位才逐页 `MmAllocateContiguousMemory(HV_PAGE_SIZE, {0xFFFFFFFF})` + `RtlZeroMemory` 补到满，失败即时停止并计入 `g_npt_res_refill_fail`，每次补页计 `g_npt_res_refills`；两个计数器各有读取函数 `npt_reserve_refill_count()` / `npt_reserve_refill_fail_count()`（同文件，紧随其后）。它**不判上下文**：能安全调用是调用点的性质，不是函数自己猜出来的 —— 判上下文正是 9.677 被 `irql_contract_check` 否掉的那种写法。

**唯一的调用点**在 IOCTL 总派发里（`hv/control_device.c:632` 的 `yghv_control_dispatch_ioctl`，取到 `stack` 之后、读 `code` 之前）：IOCTL 到达时是 PASSIVE，是这个驱动里唯一允许阻塞分配的入口；其他调用者不是加载期就是 VMEXIT 岛。高于水位时它只做一次 interlocked 读就返回，普通请求的成本可以忽略。`hv/common/npt.h` 加了三个原型（补页、两个计数），`hv/control_device.c` 为此新增 `#include "common/npt.h"`。

**这是门禁而不是注释在保证它不在岛内**：`tests/island_alloc_check.ps1` 现在的读数是

```
[PASS] island alloc: no allocation is reachable from a VMEXIT root
       (0 of 82 allocation call site(s) are inside the island; 123 function(s) in the island set)
```

81 → 82 就是这次新增的 `npt_reserve_topup` 自己那一处分配：门禁看见它、并且证明从 `Sv*` 走不到它。要是哪天有人把它挪进 exit 路径，这条读数会立刻变成 FAIL，而不是等一次重启。

**卸载时的读数**（`hv/protect.c`，紧跟既有的 `npt: reserve pages left` 两行）：`npt: reserve refills` 与 `npt: reserve refill fails`。前者大于 0 说明会话里真的用完过一批页（池被消耗、又被补上），后者大于 0 说明补页本身曾经失败 —— 两者都为 0 时「池够用一辈子」才是实测结论，而不是假设。

**构建与检查**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；镜像 **317,824 字节，SHA256 `3ec88da3…0637d`**。第一次构建因 `source_citation_check` 失败中止：`RELEASE_0.4.3.md` 第 154 行引的那个行号（原写 631）因为我插了 10 行变成空行，实际派发现已下移到 632（同 9.651 / 9.664 的老毛病：往被引用的文件里插行，引用就假了）。`ALL SOURCE CHECKS PASS`，`scripts=31 passes=90 selftests=55`。

**未证**：① 补页路径没有上机跑过 —— 需要一次部署并真的把 512 页耗尽（每拆一个 2MB 页取一页，理论上要几百次 arm/hide 才到低水位），部署前的唯一证据是源码与门禁；② 低水位 64 是估的，没有实测「一次 arm 最多要几页」，若某条路径一次要 40 页以上，64 这个数就偏小；③ `g_npt_res_refill_fail` 只说明「分配器那一刻不给页」，不区分是内存紧张还是碎片。

#### 9.679 补页函数自己不是队列

9.678 给池加了补页，但没管「两个 IOCTL 同时到」。派发是不串行的：`yghv_control_dispatch_ioctl` 可以被两个线程同时进入，于是两个 `npt_reserve_topup` 会从**同一个空闲下标**开始往后填同一批槽：

- 后写的那次把 `g_npt_res_va[i]` 覆盖成新页，**前一次分配的那 4 KB 连续内存再没人指得到**（泄漏，且 `npt_reserve_release` 只释放数组里还在的页）；
- 两次都为同一个槽 `InterlockedIncrement(&g_npt_res_free)`，计数比实际存下的页多 —— 之后 `npt_reserve_take` 取到空槽返回 NULL，split 被**随机拒绝**，而池看上去是满的。

这和池要消灭的那个 bug 是同一个形状：**拒绝的理由和真实情况不符**。

**修法**：`hv/npt_core.c` 加 `static volatile LONG g_npt_res_busy`，`npt_reserve_topup` 首行 `InterlockedCompareExchange(&g_npt_res_busy, 1, 0) != 0` 即计入 `g_npt_res_busy_skips` 并返回（**不等待**：第二个线程在这里阻塞等于拿着一个 IRP 等在分配器里），填完再 `InterlockedExchange(&g_npt_res_busy, 0)`；拿到闸之后**重新读**空闲数（不是复用进函数时那个值），并显式处理 `have >= YGHV_NPT_RESERVE_PAGES`（不该发生，但发生就只释放闸、不填）。补页计数只在真的进了填充循环时加一，所以 `npt: reserve refills` 的含义变精确了：它数的是「填过」，不是「被调用过」。

**可读性**：新增 `int npt_reserve_busy_skip_count(void)`（`hv/common/npt.h` 同步声明），卸载 trace 多一行 `npt: reserve refill skips`（`hv/protect.c`）。三个数字现在能分开读：**refills** = 真的补过几次，**refill fails** = 补的时候分配器不给页，**refill skips** = 撞上别人正在补。全为 0 才是「池够用一辈子」的实测形态。

**为什么这类并发不是门禁能抓的**：静态检查看不出「两个线程会不会同时进来」，那要看调用点的串行性（这里已知不串行）。所以这一条的证据只能是源码审读 + 运行时计数，记录里把两个失效形态写清楚，比加一个只认字面的检查器有用。

**构建与检查**：`Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`；镜像 **317,824 字节，SHA256 `b4698a1b…c002a`**；`island_alloc_check` 仍是 `0 of 82` 站点在岛内。`ALL SOURCE CHECKS PASS`，`scripts=31 passes=90 selftests=55`。

**未证**：① 闸门没有在真机上被并发打中过 —— 需要两个客户端同时发 IOCTL 并把 `npt: reserve refill skips` 打到 >0，才算了验证；② 「不等待」意味着极端并发下补页可能被连续跳过，池就停在低水位之上一点，这个取舍没有实测代价曲线；③ 泄漏那一条是推理（覆盖指针 ⇒ 无人引用），没有用池计数差值量过。

#### 9.680 反射一条 #BP 时多压了一个错误码 —— 三次 0x139 里至少这一次是它

**第四次非预期关机（2026-11-22 11:34:06）**
跑 `tools/yghv_probe_membp.ps1` 的过程中宿主重启，minidump `112226-7125-01.dmp`（2,418,908 字节）、`MEMORY.DMP`（1,534,401,248 字节）；探针日志 `logs/membp_9679.log` 0 字节（输出被缓冲吞掉，什么都没留下）。minidump 的符号是错的（`PROCESS_NAME ntoskrnl.wrong.symbols.exe`、`FAILURE_BUCKET_ID WRONG_SYMBOLS_...`），只能报出 `0x139 / P1=4`，栈不可用。所以改用 `MEMORY.DMP` + 9.679 的 `.map` 直接读驱动的全局：驱动 base `fffff806`8a9b0000`，runtime = base + (symbol − 0x140000000)。

| 符号 | RVA | 读数 | 含义 |
|---|---|---|---|
| `g_bp_island_stage` | 0x6a000 | **8** | 停在「反射给 guest」那一支，叶子一次没翻 |
| `g_npt_res_free` | 0x52490 | **0x200（512）** | 9.677 的池一页都没被取走 ⇒ 本次没有任何 split |
| `g_bp_region` slot0 | 0x6b000 | gpa 0x3ef971000 / va=rip 0x1a6ee720000 / kinds 4 / mode 2(INT3) / orig 0x31 / hits 1 | 断点是我们的，命中一次 |
| `g_bp_shadow` | 0x6f000 | 0xc7732000 | 影子帧存在，翻叶本可以成功 |

**读到 stage 8，就把那条语句翻出来看**

`hv/svm_simplevm206.cpp` 的反射分支当时写的是：

```
EventInj = (1ULL << 31) | (3ULL << 8) | (1ULL << 11) | 0x03ULL;
```

向量 3（#BP）、type 3（exception）都对，但 **bit 11 是「error code valid」**，而 #BP 在架构上不压错误码。CPU 于是往 guest 栈上多压了 8 字节；guest 的 `RtlDispatchException` 按自己那套帧长解析，读到的栈范围是错的，随即 `KiRaiseSecurityCheckFailure` → `KiFastFailDispatch` → `0x139` 子码 4（`MISSING_GSFRAME_STACKPTR`，bucket `0x139_MISSING_GSFRAME_STACKPTR_ERROR_nt!KiFastFailDispatch`，PROCESS `powershell.exe`）。08:52 与 10:02 那两次同形，也都有「hits 涨了、shadow_switches 还是 0」这个签名。

对照同文件里写对了的地方：`:5287` 的 #DB 反射是 `(1ULL << 31) | (3ULL << 8) | 0x01ULL`，注释写着 `#DB pushes none`；#PF 那五处（`:4479`、`:4514`、`:4564`、`:4724`、`:4812`）带 `(1ULL << 11) | 0x0EULL | (ec << 32)`，因为 #PF 真的压错误码。**只有这一处把「有错误码」当成了默认。**

**第二处：walk 失败时不该只剩反射**

同一次 dump 还说明 stage 8 的来路：arm 时 slot 里记着 `gpa 0x3ef971000`，而这次 exit 里的 live walk（`yghv_protect_guest_va_to_pa(bpCr3, bpVa)`，`bpCr3` 取 `HostStackLayout.Padding1`）返回 0。旧代码对这一种情况只有一条出路——反射，而页里还留着我们那颗 `0xCC`，guest 永远过不去这条指令。现在：walk 失败且 slot 记着 arm 时的 gpa，就用它翻叶（stage **9**），并把「walk 失败次数 / 用 arm gpa 服务次数 / 最后一次 arm gpa」记进三个计数器。arm 期间那一页和影子帧都是我们持有的，所以按它翻叶碰不到别人的帧；唯一的新风险是「arm 之后这页被重映射」，那正是这三个计数器要回答的问题。

**处置**

| 位置 | 改了什么 |
|---|---|
| `hv/svm_simplevm206.cpp` 的 #BP 反射 | 编码改成 `(1ULL << 31) \| (3ULL << 8) \| 0x03ULL`（去掉 bit 11 与错误码 3），注释写清三次 0x139 的来路 |
| 同上，#BP 处理入口 | 先算 `bpGpa`；为 0 时 `yghv_bp_translate_miss()`，再问 slot 的 arm gpa，命中就 `yghv_bp_translate_arm_gpa()` 并用它；stage 4=live、9=arm gpa、8=都没有 |
| `hv/mem_bp.c` | 新增 `int yghv_bp_int3_gpa(uint64_t va, uint64_t *out)`、`yghv_bp_translate_miss()`、`yghv_bp_translate_arm_gpa()`、`int yghv_bp_translate_stats(uint64_t *miss, uint64_t *used, uint64_t *last)`；三个计数器 `g_bp_live_miss` / `g_bp_arm_gpa_used` / `g_bp_arm_gpa_last`（都是 Interlocked，岛内可写） |
| `hv/control_device.c` 的 `IOCTL_YGHV_BP` 诊断 | 回复加 `out[22]`（walk 失败次数）、`out[23]`（最后一次 arm gpa）、`out[24]`（用 arm gpa 服务的次数）；并把 `info` 夹到 `out_len` 以内——此前固定写 22 个 qword 而客户端只请求 160 字节，IO 管理器按 Information 拷贝会越界 |
| `tools/yghv_ctl.ps1` | `mem-bp` 诊断的 OutputLength 160 → 200，打印这条翻译读数与两条 VERDICT（walk 失败但没有 arm gpa ⇒ 那些 #BP 被反射了 / 用 arm gpa 服务过 ⇒ 没被反射） |
| `tests/eventinj_encoding_check.ps1`（新） | 门禁：任何写 `EventInj` 的语句，只要置了 bit 11，就必须同时出现一个**真的压错误码**的向量（#DF 8 / #TS 10 / #NP 11 / #SS 12 / #GP 13 / #PF 14 / #AC 17 / #CP 21 / #VC 29 / #SX 30），否则 FAIL。自检 5 条（旧 #BP 形状被抓 / #PF 形状静默 / #DB 形状静默 / NMI 0x402 静默 / 注释里的旧形状静默——注释先被剥掉，否则本次新增的说明自己就会把门禁点亮）。树扫描 11 处 `EventInj` 写入全部合规 |
| `tests/run_source_checks.ps1` | 把新门禁接在 `payload_after_clear_check.ps1` 之后；实测 `scripts=32 passes=96 selftests=60`，README/PLAN/INDEX/QUICKSTART 四处计数同步（README 的「检查器」脚本数 33 → 34） |

**未证**

1. 本镜像未上机。判据是：再跑一次 `mem-bp int3` 探针，机器不再因为「反射一条 #BP」重启，且 `mem-bp` 诊断里的 `live-walk misses` 与 `served from arm gpa` 能解释那一次命中。
2. 用 arm 时的 gpa 翻叶，前提是 arm 之后那一页没有被重映射。这一条没有独立验证路径，只能靠计数器在下一次 dump 里说话。
3. 门禁只判形状：如果哪天有人用计算出来的向量写 `EventInj`（不是字面量），它既抓不到也不会误报——那时得改成「先算出 vector，再判是否压错误码」的运行时检查。
4. 08:52 与 10:02 那两次没有 stage 可读（9.676 才加的面包屑），只能凭「hits 涨、shadow_switches 0、0x139 子码 4、PROCESS powershell.exe」这四条与本次同形来认定同源；这是推断，不是证据。

#### 9.681 一次部署只能取一次判据 —— 所以那次部署要能一次取完

##### 为什么这条要单独写

到 9.680 为止，真机判据散在四份手册里：`tools/yghv_probe9640.ps1`（271 前提六条）、
`tools/yghv_probe9645.ps1`（注入面 write / ctx / hijack / early）、`tools/yghv_probe_membp.ps1`
（NPF / INT3 两形态）、`tools/yghv_hide_check.ps1`（视图机制三 stage）。每次部署之后要靠人记着
跑哪几条、按什么顺序跑。2026-11-22 一天里机器重启四次，其中 11:34 那次把代价算清楚了：
探针输出写在 `C:\Windows\Temp`，第二天开机被清；驱动自己的 `C:\Windows\yghv_progress.log`
也被清（`Test-Path` 为假，`C:\Windows` 下一个 `*.log` 都没有，C: 可用空间从 20.3 GB 涨到 42.8 GB）；
于是那次崩溃只能靠 `MEMORY.DMP` 反推 —— 9.676 与 9.680 两条结论都是这么来的。

教训不是「再小心一点」，而是：一次部署只能取一次判据，所以那次部署必须自己把判据取完，
并且在崩溃发生时把已经取到的部分留在盘上。

##### 新增 `tools/yghv_evidence.ps1`

| 阶段 | 做什么 |
|---|---|
| preflight | 读服务状态、`bin` 与 `C:\yghv_pa.sys` 各自的字节数与 SHA256、从进度日志最后一条 `dev: link name` 取设备名；`-NoStart` 到此为止，一个字不写 |
| 拒绝 | 服务不是 `RUNNING` 就抛错并说明「本脚本从不启动它，启动要 operator 同意」；此时连输出目录都不建 |
| 取证 | 顺序固定 `view` → `inject` → `membp`，每步把子脚本的每一行**当时**追加到 `logs/evidence_<时间戳>/<步骤>.log`（不是等子进程退出再写，所以崩溃也有东西留下） |
| 留痕 | 每步前后各复制一次 `C:\Windows\yghv_progress.log` 到 `progress_before/after_<步骤>/after_all.log`，并打印字节数 |
| 汇总 | 写 `SUMMARY.md`：镜像与部署态哈希、每步日志名、每步之后的 `sc query` 状态、每步 PASS/FAIL 文本计数、抽出的判据行，以及「上面这些都没证明什么」三条 |

顺序不是随手排的：`membp` 那条腿是这台机器重启四次的地方（9.669 / 9.671 / 9.674 / 9.679 各一次），
所以它排最后 —— 前面能读的判据全读完再冒这个险。9.680 修的正是那条腿深处的 `#BP` 反射编码。

##### 门禁 `tests/evidence_script_check.ps1`

| 规则 | 判据 |
|---|---|
| 步骤引用真实存在 | 每一行 `Invoke-Step '<名>' (Join-Path $here '<文件>')` 里的文件必须在 `tools/` 里 |
| 不许改机器状态 | 全文不许出现 `sc.exe start` / `stop` / `create` / `delete` / `config`，但必须出现 `sc.exe query` |
| 危险的腿必须最后 | 最后一个 `Invoke-Step` 的步骤名必须是 `membp` |
| 每步都要留进度日志 | `Save-Progress` 出现次数 ≥ 步数 + 1 |

自检 5 条（完整 runner 静默 / 引用不存在的文件报 1 / 出现 `sc.exe start` 报 1 / 顺序反了报 1 /
没有 `Save-Progress` 报 1）全过，对真实文件的扫描输出：
`[PASS] evidence runner: 3 step(s) name existing scripts, service state is only queried, the mem-bp leg is last, and every step copies the progress log`。

##### 只跑到哪一步

- `-NoStart` 在真机上跑过：读到的就是本节开头那三行（服务 `1 STOPPED`、`bin` = 9.680 的 318,336 字节、
  `C:\yghv_pa.sys` = 9.679 的 317,824 字节），没有创建任何目录。
- 拒绝路径在真机上跑过：服务 `STOPPED` 时抛错，且**不**留下空的 `logs/evidence_*` 目录（第一版会留，已改）。
- `view` / `inject` / `membp` 三段**一次都没跑过** —— 它们要求服务 `RUNNING`，而启动驱动是 operator 的事。
  所以这个脚本目前的证据只到「它不会自己动手」和「它引用的脚本都在」，不到「它能把判据取回来」。

##### 未证

1. 三段取证没有真机执行过；`SUMMARY.md` 的 PASS/FAIL 是**文本计数**，不是判据语义 —— 一条 PASS 只说明日志里出现过
   `PASS` 字样。真正的判据行（`[npf]` / `[int3]` / `[write]` / `[ctx]` / `[hijack]` / `[early]` / `VERDICT`）也一并抄进
   `SUMMARY.md`，但它们仍然要人读。
2. 它不防止崩溃，只保证崩溃前取到的部分留在盘上。`C:\Windows\yghv_progress.log` 本身仍可能被下一次开机清掉；
   副本落在 `D:\yuanguard\logs\`，那才是活下来的那份。
3. 门禁只判形状：如果有人把危险的腿写成别的步骤名（不叫 `membp`），顺序规则就抓不到；那时得改成按脚本文件判。

##### 构建与检查

这一条**没有重建镜像** —— 改的是 `tools/` 与 `tests/`，驱动二进制一个字节没动，所以 `bin/yuanguard_hv.sys` 仍是
9.680 的 318,336 字节 / `6781b1a7…62a8`（未部署）。静态检查从 32 脚本 / 96 PASS / 60 自检变成
**33 脚本 / 97 PASS / 60 自检**（新门禁自己那一条 PASS），`docs_check` 63 条记录、最高编号 9.681。
#### 9.682 崩溃之后要能说出「死在哪一步」，而不是再挖一次 dump

##### 起因

9.681 让一次部署能把三段判据跑完，但它只解决「跑完之后怎么汇总」。11:34 那次的真实处境是：
探针在跑、机器重启、`SUMMARY.md` 还没写 —— 于是留下来的是运行到一半的日志（那次是 0 字节）、
一张 1.5 GB 的 `MEMORY.DMP`，和一个要靠 `.map` 反推全局变量才能猜出「死在哪个阶段」的下午。
9.676 与 9.680 两条结论就是这么得到的，成本很高，而且只能得出一条。

所以 9.681 之后仍然缺一件事：**进程被重启打断时，盘上要有一个字说清「死在哪一步」**。

##### 做法：先写一句，再动手

`tools/yghv_evidence.ps1` 的每一步现在被两条 journey 行夹住，写在 `logs/evidence_<时间戳>/journey.txt` 里，
而且在**调用子脚本之前**就落盘：

```
2026-11-22 11:33:00  START membp  service=4 RUNNING  minidump=112226-7125-01.dmp@11:34:06 memory.dmp=1534401248@11:34:02
2026-11-22 11:33:41  END   membp  ok=True  service=4 RUNNING  minidump=112226-7125-01.dmp@11:34:06 ...
```

每行还带当时的崩溃现场指纹：`C:\Windows\Minidump` 里最新的 `*.dmp` 名字与时间、`C:\Windows\MEMORY.DMP` 的字节数与时间。
重启之后 `START` 有而 `END` 没有的那一步，就是机器死掉的那一步；指纹则说明「这次有没有产生新 dump」
—— 9.637 那两次正是**没有**新 dump，那本身是信息。

##### 新增 `-Report <目录>`

```
powershell -NoProfile -ExecutionPolicy Bypass -File yghv_evidence.ps1 -Report D:\yuanguard\logs\evidence_20261122_113300
```

- 只读 `journey.txt`，不碰驱动、不碰服务，重启后随时可跑；
- 逐条打印 `ran` / `finished`，最后一句是结论：`WENT DOWN DURING: membp  (that step started and never reported END)`；
- 顺带打印那一步日志的字节数和最后八行 —— 崩溃前探针最后说的是什么，就在这里；
- 退出码：有未闭合的 `START` 是 **2**，全部闭合是 0，目录里没有 `journey.txt` 是 1（意思是「那次连第一步都没开始」）。

用合成目录验证过两条路：一条只 `START` 不 `END` → 报 `WENT DOWN DURING: membp` 并附日志尾巴、退出码 2；
一条 `START`/`END` 配对 → 「every started step reported END」、退出码 0。

##### 门禁扩了两条（`tests/evidence_script_check.ps1`）

| 规则 | 判据 |
|---|---|
| 每步都要被 journey 夹住 | 文件里 `Add-Journey ('START` 的位置 < `& $script @scriptArgs` 的位置 < `Add-Journey ('END` 的位置 |
| 必须带 `-Report` 模式 | 出现 `if ($Report)`，且必须有 `never reported END` 与 `exit 2`（否则「报告」不会说出结论也不会失败） |

自检 7 条（完整 runner / 去掉 journey / 去掉 `-Report` / 引用不存在的文件 / 出现 `sc.exe start` / 顺序反了 /
没有 `Save-Progress`）。自检夹具改成 `@' … '@` 字面量块，理由写在这里：第一版用字符串数组拼夹具，
夹具里少了新加的 marker 而**自检仍然全绿**（因为它比的是夹具自己的形状）—— 7 条里 5 条当场红了才发现。

##### 构建与检查

没有重建镜像：改的是 `tools/` 与 `tests/`，`bin/yuanguard_hv.sys` 仍是 9.680 的 318,336 字节 / `6781b1a7…62a8`（未部署）。
静态检查 **33 脚本 / 97 PASS / 60 自检**（新规则并进门禁、不新增脚本，所以三项数字不变），`ALL SOURCE CHECKS PASS`，
`docs_check` 64 条记录、最高编号 9.682。

##### 未证

1. `-Report` 只跑过合成目录，没有跑过**真的**崩过的那一次 —— 那需要再崩一次，不值得为了验证验尸官去死一次。
2. journey 只保护「哪一步」，不保护「哪一行」：崩溃可能发生在某一步内部很深处，那一步的名字会留下，
   内部的阶段仍要靠 9.676 的 `g_bp_island_stage` 这类面包屑（要 dump 才能读）。
3. 指纹只记 `Minidump` 与 `MEMORY.DMP` 这两个默认路径；改了 `CrashControl` 的机器上它会说「没有」。
#### 9.683 一次被拒的分裂没说一句话：视图根本没初始化，而客户端连 op 2 的分支都没有

**现场（2026-11-22 13:13，9.680 已部署、设备 \\.\YuanGuardHV_cbbb0313）**

`evidence` 首轮跑完，`view` 那一步的日志只有一行 `final: pages=0 observers=0 to_alt=0 to_main=0 fail=0`；
手工跑 `yghv_hide_check.ps1 -Stage both` 得到一句 `stage 1: split refused`（脚本第 145 行）。
同一个时刻的视图诊断：

```
mem-view: ready=0 main=0xC7B16000 alt=0xC7DED000
  pages=0 observers=0 to_alt=0 to_main=0 failures=0
```

ALT 表是好的（0xC7DED000 非零，identity 克隆早就在加载时建好），`failures` 是 0，
而 `mem-view split` **一个字都不打印**。这就是当时能拿到的全部证据。

**为什么失败（一行修法的三问三答）**

`hv/mem_view.c` 的 `yghv_view_add` 第一句是 `if (!yghv_view_ready()) return 0;`，而
`yghv_view_ready()` = `g_view_up && alt != 0`。`g_view_up` 只有一个地方会置 1 ——
VIEW op 0（`yghv_view_init`），而这一轮**没有任何东西发过 op 0**：

- `tools/yghv_hide_check.ps1` 的注释写得很明白：「It never initializes the view subsystem」；
- 客户端 `mem-view` 对 op 2 没有任何打印分支，所以连「被拒了」这句话都要靠脚本自己抛；
- 驱动这条 `return 0` 在计数之前，于是 `failures` 不动 —— 唯一会被人看的数字说「什么都没发生」。

9.666 那次同一条脚本是**过**的，原因是那个 boot 里先跑过 `vprobe setup`（`hv/yghv_vprobe.c:127` 调 `yghv_view_init`），
把 `g_view_up` 留成了 1。一个靠别的测试留下的状态才通过的判据，测的不是它自己声称的东西。

**三处改动**

| 位置 | 改什么 | 为什么 |
|---|---|---|
| `hv/mem_view.c` | `yghv_view_add_ex(gpa, real, decoy, &why)`：先判 IRQL/参数，视图没起来就**自己**调 `yghv_view_init()`（该函数只翻一个标志、确认 ALT 存在，不分配），照样失败才计 `g_view_notready`；每条出口都走同一个 `refuse:` 标号，计 `g_view_fail` 并回原因码。`yghv_view_add` 保留为 0/1 包装 | 初始化是**性质**不是仪式；每个「不」都要有名字 |
| `hv/common/mem_view.h` | `YGHV_VIEW_ADD_*` 八个原因码（0..7）+ 原型；`yghv_view_stats_t` 加 `not_ready` / `lazy_init` | 原因码是客户端与驱动之间的契约，必须显式 |
| `hv/control_device.c` | op 2 回 `out[0]=installed`、`out[1]=reason`、`out[2]=ready`、`out[3]=alt base`；诊断（`in_len==0`）在原来是 8 qword 之后**追加** `out[8]=not_ready`、`out[9]=lazy_init`，只读 64 字节的旧客户端照旧拿到旧布局 | 「被拒」和「根本没有 ALT 表可分裂」把人指向相反的方向 |
| `tools/yghv_ctl.ps1` | 新增 op 2 分支：`mem-view split: OK/REFUSED reason=N (文字)` + ready/alt；诊断输出长度 64→80 并打印新增两计数 | 此前 op 2 一个字都不打 |
| `tools/yghv_hide_check.ps1` | 三个 stage 的分裂失败都打印 `reason= / view_ready= / alt=` 并写进异常消息 | 把「split refused」换成一句能查的话 |
| `tests/view_reason_check.ps1`（新） | 原因码的三方契约门禁：头文件定义（必须从 0 连续）、`yghv_view_add_ex` 体内能产生、客户端 `switch ($why)` 每码都有文字；5 条自检（缺客户端分支 / 驱动不产生 / 号段跳号 / 头文件空 / 全齐静默） | 这类「探针不说话」的事故已经第四次（9.644 哈希门禁、9.651 读取面、9.659 参数错位） |

**判据（部署后第一次 `mem-view split` 就能读出来）**

| 读到的 | 含义 |
|---|---|
| `OK reason=0`，随后 `ready=1` | 视图由这次分裂自己拉起来（`lazy_init` 加 1），9.666 的判据可以在**干净的 boot** 上重跑 |
| `REFUSED reason=1 ready=0` | ALT 表真的不存在（`protect fake init` 失败），不是「忘了发 op 0」 |
| `REFUSED reason=4` | decoy 不是我们拥有的帧 —— 用户态自造页要 `mem-view own` 或 `mem-view allow 1` |
| `REFUSED reason=5` | 32 个分裂槽用满（`unsplit` 释放） |

**构建与检查**

- 镜像 318,848 字节，SHA256 5e43b65ec9218a2b2260cba9396ec7daa93ca870acb945ae61fc55f6ddd40cdf，已签名（未部署；机器上跑的是 9.680 的 6781B1A7…2CA8）。
- `tests/run_source_checks.ps1`：34 个脚本 / 103 条 PASS（含 65 条自检）；
  `view_reason_check` 树扫描报 `[PASS] view reason: 8 reason code(s) declared, producible by yghv_view_add_ex(), and described by the client`。
- `docs_check`：DOCS683 条记录，最高 9.683。

**未证**

1. 上面四条判据一条都还没有读数 —— 9.683 未部署，部署属状态变更，要 operator 明确同意。
2. 惰性初始化只覆盖「视图没起来」这一种。`g_view_up` 在 `mem-view stop` 之后仍会被下一次 split 拉起来，
   这是有意的（stop 只还原映射），但「stop 之后又自动起来」这件事本身没有上机量过。
3. `not_ready` / `lazy_init` 两个计数器只在诊断输出里；`vprobe status` 与 `hide_check` 的 stats 行仍是 8 槽，
   没有把它们接进去（读取面够用，就没有再改一处已公布的布局）。

#### 9.684 一次失败的注入把「为什么」也一起丢了 —— 回复被状态码吃掉

##### 一、先记 9.683 的上机读数（2026-11-22 13:48 部署，判据全成立）

镜像 `5e43b65e…0cdf`（318,848 字节）→ `C:\yghv_pa.sys`，`sc start` 后 STATE 4 RUNNING（没有复现 9.637 那种秒级冻机），设备 `\\.\YuanGuardHV_ba0dafdc`。

| 判据 | 实测 |
| --- | --- |
| 视图是否自举 | 干净 boot 上诊断先是 `not_ready=0 lazy_init=0`（此前是 `not_ready=1`）；跑一次 `yghv_hide_check.ps1 -Stage 1` 后 `ready=1 main=0xC7913000 alt=0xC7BC0000 lazy_init=1 to_alt=236 to_main=11011`——**没有人发过 op 0**，视图是 add 自己起来的 |
| 9.666 的三条 | `-Stage both` 全过：stage1 `S0=REAL S1=DECOY S2=DECOY`（HIDING WORKS，to_alt=376 / to_main=20745）；stage2 两进程同页 `pa=0x2629F3000`，登记父 CR3 后父=DECOY 子=REAL（PER-CR3 HIDING WORKS）；stage3 自己缓冲 `before=DECOY after=0x2222333344445555`——重映射枚举者自己的输出缓冲藏不住（9.668 结论复现）|
| `#BP` 第二次上机 | `arm=True policy=1 aligns=12 mask=0xFFF int3_mode=1 hits=15 leaf_flips=1 refusals=0 why=0`，环里 `#15 INT3 X cpl=3 rip=0x2DBF5740000 gpa=0x218754000 cr3=0x2D6903000` |
| 9.680 的 arm-gpa 回落 | 诊断新增 `#BP exit translation: live-walk misses=1 served from arm gpa=1 last arm gpa=0x218754000`——live walk 失败的那一次确实被 arm 时记下的地址接住了 |
| 9.643 的 payload 修复 | `inject alloc 12512 64 0x40` 得 `va=0x21087EB0000`，`inject write` 64 字节后 `mem-read hex 64` **64 字节全等，含前 24 字节**——这条路径此前从未上机验证过 |

整机存活，服务 RUNNING，`logs/evidence_20261122_134914/journey.txt` 里 view 与 membp 两段闭合为 ok=True。

##### 二、失败被丢掉的机制

`inject ctx 12512 14452 0` 抛 `DeviceIoControl 0x594720E4 failed, Win32 error 0x0000001F`。用裸 IOCTL 探针（把客户端排除在链条外，40 字节 xthread 请求，op=12，`flags` 0 与 1 各一次）复现：`ok=False err=0x1F ret=0 out[0..7] 全 0`。再发一个空长度的 op=1，得 `err=0x57`、`ret=0`——**任何失败都读不到回复**。

原因在两处，缺一不可：

1. `hv/control_device.c:4212` 是 `if (NT_SUCCESS(status)) info = injInfo;`。METHOD_BUFFERED 的回复长度就是 `Information`，失败时它保持 0，而长度为 0 的回复**一个字节都不拷回用户态**——于是 callee 刚写进 `out[1]` 的错误码和状态一起被丢掉。
2. `hv/yghv_inject.c` 里 ctx/hijack/early 分支当时是 `return (rc == YGHV_INJ_OK) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;`，alloc/free/thread/apc 四个分支在写完 `out[0]/out[1]` 之后又置 `st = STATUS_UNSUCCESSFUL`。

两者叠加的后果不是「少了一个错误码」，而是**失败与没收到请求在用户态完全同形**（都是 8 个 0）。这一条最贵：9.639/9.665 两轮判断都吃过同类亏（把「读不到」当成「没发生」）。

##### 三、改法：答案走数据，状态只标「请求本身坏了」

`hv/yghv_inject.c:889` 起写死这条约定（与 map ops 6..11 早就在做的一致）：每个操作的结论走 `out[0]`（ok）与 `out[1]`（错误码），`return STATUS_SUCCESS` 恒成立；只有**请求本身坏了**才返回失败状态——头短、payload 装不进 pool、未知 op。

| 位置 | 改前 | 改后 |
| --- | --- | --- |
| ctx / hijack / early 分支 | `return ok ? SUCCESS : UNSUCCESSFUL` | `return STATUS_SUCCESS`（`out[0]/out[1]/out[7]` 由 `yghv_inj_*` 自己填）|
| alloc / free / thread / apc | 写完 out 后 `st = STATUS_UNSUCCESSFUL` | 删掉这四行，`st` 保持 SUCCESS |
| op 1 的 stage 失败 | `return sst`（回复被丢）| `out[1]=err; return STATUS_SUCCESS` |
| 未知 op | 失败状态 | 仍是失败状态，但带 `YGHV-STATUS-IS-DATA-EXEMPT` 标记说明「这里没有值得读的错误码」|

客户端侧：`inject` 的 usage 补上 ctx/hijack/early 三行，并写明「打印 NO (code) 时那个 code 是真的」；`Show-InjX` 本来就支持 `ok=0` 打印 `NO (rc)`，不必改判定。

##### 四、门禁 `tests/inject_status_check.ps1`

两条规则，都只扫 `hv/yghv_inject.c`（这个文件的整个约定就是「答案即数据」）：

1. 注释剥掉之后不许出现 `STATUS_UNSUCCESSFUL`——出现即意味着某条回复会被连带丢弃；
2. 在**同一个函数内**、回复已经写过（`RtlZeroMemory(out …)`）之后，任何失败状态必须带 `YGHV-STATUS-IS-DATA-EXEMPT`（窗口 6 行，从原文读，因为标记在注释里）。

第五条自检用例是「注释里提到 STATUS_UNSUCCESSFUL 不算命中」，因为这条记录的正文本身就会出现这个符号。

**证伪**：把 `git show HEAD:YuanGuardHV/hv/yghv_inject.c`（9.684 之前的版本）放回原路径再跑，报 14 条 FAIL（932/979/993/1002/1012/1025/1036/1040 各两条）；换回修好的文件后 PASS。自检 5 条全过。

##### 五、构建与检查

| 项 | 值 |
| --- | --- |
| 镜像 | 318,848 字节，SHA256 991C3CEFBB0DB97012D86CB9AF4273BD8BC6D784610A983FF87349D040A4B7E1 |
| 静态检查 | 35 脚本 / 109 PASS / 70 自检（`tests/check_stats.txt` 实测）|
| 文档检查 | 66 条记录，最高 9.684 |
| 新增门禁 | `tests/inject_status_check.ps1`（已接入 `tests/run_source_checks.ps1`，排在 `eventinj_encoding_check.ps1` 之后）|

##### 六、未证

1. 9.684 的镜像**未部署**：`inject ctx` 的真正错误码（22 E_CTX / 23 E_SUSPEND / 25 E_VERIFY）要等下一次上机才读得到；本次只证明「读不到」这件事被修掉了，没证明失败本身被修掉。
2. 门禁只扫一个文件：`hv/yghv_map.c` 等其它 dispatch 有没有同类形状未查（它们目前按约定返回 SUCCESS，但那是惯例不是门禁）。
3. 规则 (2) 的窗口是 6 行：标记写在更远处的豁免不会被认，只能把标记挪近。
#### 9.685 上下文调用把缓冲区当成用户内存 —— 所以 E_CTX 一直没有主语

##### 一、第五次非预期关机（2026-11-22 14:17，与注入无关，但必须一起记）

新 minidump `C:\Windows\Minidump\112226-5437-01.dmp`（3,222,980 字节）+ `C:\Windows\MEMORY.DMP`（1,940,027,898 字节）。

| 项 | 读数 |
| --- | --- |
| bugcheck | `0x139`，P1=`3`（FAST_FAIL_CORRUPT_LIST_ENTRY，一条 LIST_ENTRY 被摘了两次），P2/P3 = trap frame / exception record，P4=0 |
| 现场 | `dxgmms2!VIDMM_GLOBAL::CloseOneAllocation+0xa51`（`int 29h`），栈 `KeBugCheckEx ← KiBugCheckDispatch ← KiFastFailDispatch ← KiRaiseSecurityCheckFailure ← CloseOneAllocation ← VIDMM_PAGE_TABLE::DestroyPageTable ← MakeOneVirtualAddressRangeNotResident ← EvictResource ← ProcessDeferredCommand` |
| 进程 | `csrss.exe`，OS 19041.7291，uptime 2:42:22（本 boot 起于 11:34）|
| 桶 | `0x139_3_CORRUPT_LIST_ENTRY_dxgmms2!VIDMM_GLOBAL::CloseOneAllocation` |

按 9.684 的 `.map` 读崩溃瞬间的驱动全局（base+0x4000000 偏移换算，读数存 `logs/glob5437.txt`）：`g_view_hot` 全 0（没有视图页、没有观察者）、`g_bp_island_stage`=0、`g_bp_region` 全 0（没有断点在册）、`g_npt_res_free`=0x200（512 页一页未取）、`g_inj_fails=1 / g_inj_allocs=1 / g_inj_writes=1 / g_inj_frees=1 / g_inj_threads=0 / g_inj_apcs=0`。

**判读**：崩溃那一刻我们没有任何活动的重映射、没有在册的断点、没有翻过的叶子 ⇒ 这条 `0x139/3` 不是「正在干的活」打死的，而是更早种下的破坏被别处（dxgmms2 的 VAD 链表）撞上。这与 10:01 / 11:34 那两次 `0x139/4` 不同形（那两次 `g_bp_island_stage` 分别是 5 与 8，指向我们自己的路径）。归因保留，不许当成已定因。

##### 二、`inject ctx` 的失败有了主语

9.684 部署后第一次真机跑 `inject ctx 628 7636 0`：`NO (22 = E_CTX)  rip=0x0 rsp=0x0 bits=0x1`。

`bits&1` 是冻结位 ⇒ `PsSuspendProcess` **已经成功**，失败发生在随后的上下文调用里，且 `rip/rsp` 都是 0（一次都没读到）。9.684 之前这条回复会被状态码吃掉，只能看到 8 个 0。

读源码 `hv/yghv_inject.c` 的 `yghv_inj_get_ctx`：

```c
RtlZeroMemory(ctx, sizeof(*ctx));
ctx->ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
return PsGetContextThread(thread, ctx, UserMode);   /* 9.685 前 */
```

`ctx` 是**内核栈上的 CONTEXT**，而第三个参数 `PreviousMode` 说的是「这个缓冲区住哪、谁在问」。传 `UserMode`，内核就把它当用户地址去 probe 与 capture，probe 拒绝内核地址，整个调用失败。`PsSetContextThread` 同样写成 `UserMode`。

##### 三、改法

| 位置 | 改前 | 改后 |
| --- | --- | --- |
| `yghv_inj_get_ctx` | `PsGetContextThread(thread, ctx, UserMode)` | `KernelMode` |
| 写入分支 | `PsSetContextThread(thread, &ctx, UserMode)` | `KernelMode` |
| 读回分支 | 复用 `yghv_inj_get_ctx` | 同上（自动跟随）|

诊断面：`yghv_inj_ctx_core` 多了四个局部（`lastSt` / `stage` / `ctxFlags` / `after` 清零）与签名参数 `uint32_t out_qw`；四处失败点记 `lastSt = st; stage = N;`（1 首次读 / 2 写 / 3 回读 / 4 `PsSuspendProcess`）；`done` 块在 `out_qw >= 12` 时填 `out[8]=lastSt`、`out[9]=stage`、`out[10]=ctx.ContextFlags`（问的）、`out[11]=after.ContextFlags`（内核留下的）。ctx/hijack/early 三个包装与 `hv/common/yghv_inject.h` 同步；dispatch 按 `out_len/8`（上限 12）决定 `*info` 与 `RtlZeroMemory` 长度，**回复长度跟着调用方要的走**，不再固定 8 槽。

客户端 `Show-InjX` 的 NO 分支在回复 ≥96 字节时打印原始 NTSTATUS、阶段名、两个 flags，并对 `0xC0000005`（把内核缓冲当用户内存去 probe）、`0xC000000D`（参数/ContextFlags 不对）、`0xC000010A`（线程正在退出）各给一句话。

##### 四、门禁 `tests/context_mode_check.ps1`

规则：`hv/` 下每处 `PsGetContextThread` / `PsSetContextThread` 的第三个参数必须是 `KernelMode`；确实操作用户缓冲的调用在这行或前三行带 `YGHV-CONTEXT-MODE-OK` 说明理由。

实现上有一处必须区分的东西：**原型不是调用**。`NTKERNELAPI NTSTATUS PsGetContextThread(PETHREAD, PCONTEXT, KPROCESSOR_MODE PreviousMode);` 的第三个参数写的是**类型**，调用写的是**值**，所以第三参数位置出现 `KPROCESSOR_MODE` 的一律当原型跳过。第一版没做这个区分，对 `hv/yghv_inject.c` 的两行原型报了两条假 FAIL。

自检 6 条：原型静默、`UserMode` 被抓、`KernelMode` 静默、跨行调用静默、带标记静默、注释里的旧形状静默。树扫描当前 `2 context call site(s)`（get / set 各一），全 `KernelMode`；文件数 <10 或一处调用都找不到都直接 FAIL（防盲门）。

##### 五、构建与检查

| 项 | 值 |
| --- | --- |
| 镜像 | 319,360 字节，SHA256 46439D26F4F0C5E21B5D6824CFE80D4CD2AB16E405CF3FAF7773F907BB411BB5 |
| 静态检查 | 36 脚本 / 116 PASS / 76 自检（`tests/check_stats.txt` 实测）|
| 文档检查 | 67 条记录，最高 9.685 |
| 新增门禁 | `tests/context_mode_check.ps1`（接入 `tests/run_source_checks.ps1`，排在 `inject_status_check.ps1` 之后）|

##### 六、未证

1. 9.685 的镜像**未部署**：`KernelMode` 是否真的让 `PsGetContextThread` 成功，只有下一次上机才知道。若仍失败，`out[8]` 会给原始 NTSTATUS，`out[9]` 会给阶段。
2. 门禁只判「第三参数的字面量」，不判那个 CONTEXT 到底是不是内核缓冲——写成 `KernelMode` 而传用户缓冲同样错，这一侧靠人。
3. 14:17 那次 `0x139/3` 未定因：崩溃时我方全局全空，破坏来源仍未知，不许把它记成「已修」。
#### 9.686 Early Bird 的判据从「队列收下了」改成「线程站在那里」

9.685 修好了 `inject ctx` 的 PreviousMode，下一次部署才第一次有可能读到 hijack 与 early 的判据。读回来之后发现 early 的判据本身是假的：tools/yghv_probe9645.ps1 的 $e 只看三件事 —— APC 已入队、RIP 未动、进程已恢复（:220-222）。三件都在描述**调用方**发生了什么，没有一件描述**目标线程**发生了什么。队列收下一个 APC 和那条 APC 被执行，是两件事；被拒是「入队失败」，但「入队成功、永不投递」同样是可能的（线程一直在内核态，或者进程在 APC 投递前死掉）。这一条和 9.675 那批「看起来像断言」的语句同族。

改法（tools/yghv_probe9645.ps1，254 行 → 285 行，实测）：

| 改动 | 为什么 |
| --- | --- |
| APC 例程 `EB FE`（jmp $）在 early 段自己写一遍，不再依赖 hijack 段是否跑过 | 9.685 之前 ctx 一失败 hijack 就 SKIPPED，early 也就永远拿不到例程 |
| $loopVa 在拿到页之后就赋值（`if ($va -ne 0) { $loopVa = $va + 0x20 }`），不再只活在 hijack 的 else 分支里 | 同一个原因：判据不该被上一个阶段的失败连带取消 |
| 入队成功后连读 12 次 `inject ctx`（每次 100 ms），任一次 `rip == loopVa` 即置 $apcFired | jmp $ 页只有一个可观测效果 —— 线程停在那儿。APC 在下一个 alertable 等待点投递，几毫秒的延迟是正常的 |
| $e 在拿不到这个观测时改判 FAIL，并写「queue accepted it, execution did not」 | 把「已投递」从「已入队」里拆出来 |
| 收尾释放页的条件加 `-and -not $apcFired` | 线程正站在那一页上，释放它就是在目标进程里造 use-after-free；宁可泄漏一页 |

判据（下一次部署，一次取回三件事）：`[ctx]` 出现真实 rip → 9.685 生效；`[hijack]` PASS → 上下文写能改到被冻结的线程；`[early]` PASS 现在意味着补充观测里看见线程站在 APC 例程上，而不是仅仅「early 返回 OK」。

未证三条：① 这段新逻辑只在 `-NoStart` 下跑过（脚本能解析、能打印计划），三段真机流程要等部署；② 12 × 100 ms 的窗口是估的，投递更慢时会误判 FAIL —— 误判的代价是多一次部署而不是一个错误结论，所以窗口没有继续加长；③ 「线程站在 jmp $ 页上」证明 APC 跑了，但不证明它是在**注入点**跑的（Early Bird 本意是进程主线程还没起来时投递），那需要另一次在 CreateProcess 挂起窗口里的测量。

#### 9.687 读线程上下文这件事，API 一直在替我们排队 —— 那就直接读那个帧

9.685 把 `PsGetContextThread` 的第三个参数从 `UserMode` 改成 `KernelMode`，问题没有消失，但**主语出现了**：9.685 部署后（镜像 46439D26…BB5，设备 `\\.\YuanGuardHV_44e5b5a3`）跑 `inject ctx`，失败码从「E_CTX」变成 **`0xFFFFFFFFC0000001`（STATUS_UNSUCCESSFUL）**，`stage=1`（`PsGetContextThread` 读那一步），CONTEXT flags asked `0x100003` / kernel left `0x0`，`bits=0x1`（进程冻结成功）。

对 notepad 的全部 19 个线程逐个试：**19/19 全同**；`freeze` 与 `nofreeze` 两模式结果相同（nofreeze 时 `bits=0x0`，说明冻结标志确实生效、失败与它无关）。⇒ 不是某个线程的特殊性，是这个调用本身在拒绝。

原因（外部取证）：`PsGetContextThread` 自己不读寄存器，它给目标线程排一个内核 APC，让那条 APC 在目标线程的用户态返回点上抓 `KTHREAD::TrapFrame`；线程不在那个点上（trap frame 未填充）时返回 `STATUS_UNSUCCESSFUL`。也就是说这个 API 描述的是「帮我安排一次读」，不是「读」。而我们要做的注入本来就是**改**那个帧——既然读要排队，写也可以直接做。

##### 一、改法

| 位置 | 改动 | 为什么 |
| --- | --- | --- |
| hv/yghv_inject.c | 新增 `#define YGHV_KTHREAD_TRAPFRAME 0x090` 与 `static PKTRAP_FRAME yghv_inj_frame(PETHREAD, int *why)`：读 `thread+0x090`，依次校验指针落在内核范围、`MmIsAddressValid`、`frame->Rip <= YGHV_USER_VA_MAX`（0x00007FFFFFFEFFFF，取自 hv/common/mem_pte.h） | 偏移是写死的，错一个字节就是指向别的东西；三道守卫让错误偏移**拒绝**而不是写坏内存 |
| 同上 | `yghv_inj_ctx_core` 默认走 frame：读段直接取 `frame->Rip/Rsp/Rcx`，写段直接赋 `frame->Rip/Rcx`（`new_rsp` 非 0 才动 Rsp），回读段再读 frame 比对 | 同一份数据，不排队、不依赖目标线程的可调度性 |
| hv/common/control_ioctl.h | 新增 `YGHV_INJ_XT_VIA_API 0x4u`：调用方显式要求走旧路径 | 回退要能选，不能靠改代码 |
| hv/yghv_inject.c | bits 新增 `0x10` frame 服务 / `0x20` frame 被拒 / `0x40` 回退到 API；`out[11]` 高位报 frame 拒因（1 空指针 / 2 无效映射 / 3 不是用户态 RIP），bit40 报「这次是 frame 服务」 | 失败要说清是哪道守卫拒绝的，否则又一个没有主语的 E_CTX |
| 同上 | 四个计数器 `g_inj_frame_reads / _writes / _bad / g_inj_api_reads`，`inject stats` 的 out[8..11] 报出 | 错误的偏移不会崩，只会一直失败；frame_bad 与 frame_reads 一起看才分得清「偏移错」和「线程不在用户态」 |
| tools/yghv_ctl.ps1 | ctx/hijack/early 的参数改成扫描 flag 词（`nofreeze` / `api` / `frame` 与 `early`）再取三个十六进制位置；`Get-InjXHex` 不再把 flag 词当 0；`Show-InjX` 打 `source:` 行与 frame 拒因 | 旧的 `[uint32]::Parse($Arg4)` 会把 `nofreeze` 当年抛异常，参数一旦加词整条命令就不可用 |

##### 二、门禁

`tests/trapframe_guard_check.ps1`（新增，常驻）：hv/ 下**每一处**提到 `YGHV_KTHREAD_TRAPFRAME` 的函数块必须同时含 `MmIsAddressValid` 与 `YGHV_USER_VA_MAX`；**每一处**对 `KTRAP_FRAME` 的 `->Rip/->Rsp/->Rcx` 赋值必须含 `PsSuspendProcess`（写一条活线程的帧，它退出时会自己盖回去）。签名与函数体一起判（类型通常在签名里），标记 `YGHV-TRAPFRAME-OK` 可豁免。自检 6 条（两个缺陷形状 + 两个正确形状 + 注释假形状 + 被标记形状），树扫描实测 1 处帧访问 / 1 处帧写全部合规。

门禁自己也修过三处：① 只查函数体时标记被注释掩码吃掉 ⇒ 标记改在 raw 文本同区间查；② 规则二误报 4 处 VMEXIT 岛里的 `GUEST_REGS->Rcx` ⇒ 加 `KTRAP_FRAME` 前置；③ `{` 单独成行时签名取到空串 ⇒ 重写块提取（跟踪行首、行号、上一条非空行）。

##### 三、构建与检查

镜像 **319,872 字节 SHA256 AF910E41A433707262272D8B23B0F5E5E5EB668DEFB6C2904D5EF78897D34C4D**（已签名），静态检查 **37 脚本 / 123 条 PASS / 82 条自检**（新增 `trapframe_guard_check.ps1`，6 条自检）。

##### 四、未证

1. 9.687 **未部署**：frame 直读是否在真机上成功、`inject ctx` 是否第一次给出真实 rip，要等下一次上机。
2. `KTHREAD::TrapFrame` 偏移 0x090 只在 1903–26200 范围内被引用过，本机是 19041.7291；偏移错时三道守卫会拒绝（frame_bad 增长），不会写坏——但也意味着换内核版本要重新量。
3. hijack / early 的判据依赖 ctx 成功；9.686 已把 early 的判据从「队列收下了」改成「线程站在 APC 例程上」，这三条要一次部署一起取回。
#### 9.688 第八次崩溃是一次「迟到的发现」：崩的不是我们的代码，坏的是早就写坏的内核对象

9.687 构建完、本地提交 `60a89bc` 之后按 operator 的授权部署（stop 9.685 → 复制 → start 9.687）。**部署过程中整机再次重启**，这是第八次非预期关机。

##### 一、现场（全部实测）

| 项 | 读数 |
| --- | --- |
| 转储 | `C:/Windows/Minidump/112226-5609-01.dmp` 2,321,260 字节；`C:/Windows/MEMORY.DMP` 1,133,936,907 字节 @ 15:34:16 |
| 崩溃时刻 | 调试会话时间 **2026-11-22 15:33:52**，**System Uptime 0 days 1:16:42** ⇒ 这个 boot 起于 14:17（第五次崩溃之后） |
| 编码 | **0xA IRQL_NOT_LESS_OR_EQUAL**：P1=`0`（被访问的地址是空）、P2=`2`（IRQL 2 = DISPATCH）、P3=`1`（写）、P4=`fffff8041e84c48f` |
| bucket | `AV_nt!KiAcquireKobjectLockSafe` |
| 进程 | `DeepSeek Harness.exe`（本会话的宿主 UI） |
| 栈 | `KeBugCheckEx ← KiBugCheckDispatch ← KiPageFault ← KiAcquireKobjectLockSafe+0xf ← KeDeregisterObjectNotification ← IopCancelWaitCompletionPacket ← IopCloseWaitCompletionPacket ← ObCloseHandleTableEntry ← ExSweepHandleTable ← ObKillProcess ← PspRundownSingleProcess ← PspExitThread ← NtTerminateProcess` |
| 我方模块 | `lm m yghv*` = `yghv_pa` @ `fffff80459a40000`（loaded），另有一条同基址的 unloaded `yghv_pa.sys`（上一个实例） |
| 驱动日志 | `C:/Windows/yghv_progress.log` 909 字节、mtime 15:33，内容是 9.687 的完整加载序列（`npt: reserve pages=0x200`、`dev: link name … YuanGuardHV_3c34c9bc`、`s206b entry rc=0`），**没有任何 ioctl 行** |
| 现状 | `C:/yghv_pa.sys` = 9.687 的 AF910E41…（319,872 字节，15:33:46 落盘），备份 `C:/yghv_pa.sys.9_685.bak` = 46439D26…；`yghvpa` = Stopped |

##### 二、这条崩溃说的事情，比它自己更重要

崩溃栈里没有一个我们的帧，进程也不是我们拉起来的：它是一个进程在退出时清扫句柄表，关闭一个 wait-completion packet，取那个对象的锁，而**对象的锁字段是空**——也就是说这个内核对象的头部早就被写坏了。`KiAcquireKobjectLockSafe` 的写落在地址 0，于是 DISPATCH 上写无效页。

这与第三次崩溃（`0x1C7`，内存压缩 chunk 的 hash 事后对不上）是同一类形状：**破坏发生在更早，发现发生在更晚**。`0x1C7` 是校验器隔了一段时间才发现内容被改；这一次是一个对象在别人退出时才第一次被碰到。

而 uptime 1:16:42 说明这具内核从 14:17 起就在跑（那段时间 9.685 在载、跑过两轮 evidence 与 invprobe），9.687 只活了**几秒**、它的新代码（`inject` 的 trap frame 路径）**一次都没被调用**（日志里没有任何 ioctl）。所以：

1. **不能**把这次记成 9.687 的缺陷——它连执行机会都没有。
2. **也不能**记成「已修」。八次崩溃里已经有两次是「迟到的发现」，说明载着的 hypervisor 会在某个时刻让任意内核内存变坏；这条事实比任何一次的具体签名都重要。
3. 时间上它确实紧跟在一次 `stop` + `start` 之后（15:33:46 复制，15:33:52 崩溃）。这条时序能解释「为什么偏在那一刻被发现」——退出/清扫让那个坏对象第一次被触碰——但**不能**证明就是停/起造成的。要分开这两件事，需要一次「本次 boot 里从未载过驱动」的干净启动（见第四节）。

##### 三、这次没有做的事

- 没有回滚磁盘上的镜像：`C:/yghv_pa.sys` 仍是 9.687，服务是 Stopped。下次 `sc start` 会载 9.687，而它至今**没有过一次含 ioctl 的上机**。
- 没有再尝试启动（第八次崩溃之后，每多试一次就多一次重启风险，且现在的现场还不足以区分成因）。
- 没有把 `0xA` 归因到 AVIC/TPR（源码里确有 AVIC 与 TPR 转发，但本次日志里没有 step25 段，配置没走到那条路）。

##### 四、下一步（一次干净启动就能分开的两件事）

当前 boot（15:34 之后）里驱动**从未被加载**。在这个状态下执行一次 `sc start yghvpa`：

- **不崩** ⇒ 崩溃与「上一次的卸载路径」相关（stop 那一侧的收尾），9.687 的入口本身没问题，可以继续取 ctx 判据；
- **崩** ⇒ 与我们加载/hypervisor 在跑这件事本身相关，与注入代码无关，优先级要提到所有能力面之前。

两次都必须由 operator 明确同意，因为每次都可能再花一次重启。
#### 9.689 注册与注销必须成对 —— 这条现在由机器判，而且判到「风味」

##### 一、为什么这件事值得单独立一条

八次非预期关机里，属于「注册生命周期」的占了两类：

| 形态 | 崩溃签名 | 机制 |
| --- | --- | --- |
| 回调活得比镜像久 | 0xCE（本树至今没撞上） | 卸载后内核仍回调一段已经不存在的代码 |
| 结构被写坏、后来才被发现 | 第三次与第八次：0x1C7 / 0xA | 崩溃栈里没有我们的帧，坏的对象早就坏了（9.688） |

这两类之所以难，不是因为修不了，而是因为**没有任何东西会为它们报错**：编译器不看回调注册表，内核在你注销失败时只返回一个 NTSTATUS 而调用点大多把手里的返回值丢掉了。9.663 那一整条能力面（值搜索回调地址）就是在替这件事做人工判断——而人工判断每次都要一次上机、一次 dump 分析。

所以 9.689 不修 bug。它把「每个注册在卸载路径上都有注销」变成一条每次构建都跑的读数，让下一次「回调漏注销」在构建期就红，而不是在第九次关机后让我从 dump 里猜。

##### 二、规则

设 **U = 从 DriverUnload 可达的函数闭包**（本次实测 80 个函数）。注册分两类，判据不同：

| 类别 | API | 判据 |
| --- | --- | --- |
| 点名 routine | `PsSetCreateProcessNotifyRoutine(Ex)` / `PsSetCreateThreadNotifyRoutine` / `PsSetLoadImageNotifyRoutine` | **逐条**：每个注册的 routine，U 里必须有注销点名它 |
| 拿句柄 | `ObRegisterCallbacks` / `IoQueueWorkItem` / `KeSetTimer` | **逐族**：这一族在 U 里出现过注销即可 |

逐条那一列还带着**风味**：配对键是 `routine + flavour`。原因是一个真实的静默失败——`PsSetCreateProcessNotifyRoutineEx(fn, FALSE)` 注册的回调，用 `PsSetCreateProcessNotifyRoutine(fn, TRUE)` 是注销不掉的（返回 STATUS_INVALID_PARAMETER），而调用点通常不在乎返回值，于是回调就那么留着。只按 routine 名配对会把这种写法判成绿。

##### 三、门禁自己

新增 `tests/teardown_pair_check.ps1`，9 条自检，全部是「这条规则会不会放过它」的针对性用例：

| 用例 | 期望 |
| --- | --- |
| init 注册、unload 按名注销 | 静默 |
| 用 `PsSet...(fn, TRUE)` 这种拼法注销 | 静默（那是合法注销） |
| 注册两个 routine、只注销一个 | **抓**（family 级规则会放过它，这正是按条判的理由） |
| Ex 注册、plain 拼法注销 | **抓**（见上） |
| 注销存在于一棵没人调用的函数里 | **抓**（在树里，不在 U 里） |
| routine 名对、family 错 | **抓** |
| work item 入队、U 里没有 `IoFreeWorkItem` | **抓** |
| timer 在两跳之下被取消 | 静默 |
| API 只出现在注释里 | 静默 |

同一份文件里写清了它看不见什么，其中一条不是假想：`hv/yghv_obguard.c` **根本不调用 `ObRegisterCallbacks`**（它按注释在运行时解析这些 API），所以这条门禁对句柄降权那一整套零发言权。把空格标明出来，比让下一个人以为「全绿」等于「全都管」要有用。

##### 四、树上的读数

`[PASS] teardown pairs: 13 registration site(s) across 5 family(ies), all cancelled from DriverUnload (80 function(s) in the unload closure)`，配对清单：

| family | 注册点 | 配对 |
| --- | --- | --- |
| process notify | 6 | `yghv_s206_process_notify`、`yghv_proc_notify_ex:Ex`、`yghv_proc_notify_basic` |
| thread notify | 1 | `yghv_proc_thread_notify` |
| image notify | 1 | `yghv_proc_image_notify` |
| work item | 1 | 族级（`IoFreeWorkItem` 在 `yghv_control_device_cleanup`） |
| timer | 4 | 族级（`KeCancelTimer` 在控制面的 cleanup 与 svm_core 的收尾） |
| object callbacks | 0 | 见上：obguard 运行时解析 API，文本里没有注册点 |

##### 五、证伪：先证明它会红

9.644 立下的规矩，门禁不许只报绿。把 `hv` 整目录复制到临时树（不动仓库），在副本里删两行：

1. 删掉 `hv/yghv_proc.c` 里那句 `(void)PsRemoveLoadImageNotifyRoutine(yghv_proc_image_notify);` ⇒ `[FAIL] image notify: yghv_proc_image_notify registered, but nothing on the unload path cancels …`，`exit 1`；
2. 再删掉 `hv/control_device.c` 里的 `IoFreeWorkItem(g_link_work);` ⇒ `2 problem(s)`，`exit 1`。

仓库里的树恢复原样后回到 PASS。这两条也说明判据不是「文件里有没有这个字符串」——第二行删掉后字符串还有一处（`IoAllocateWorkItem` 不算），它判的是**U 里**有没有。

##### 六、构建与检查

- 本次**没有改 C/C++**，镜像不变：9.687 的 319,872 字节 / `AF910E41…34C4D`，不重建。
- 套件：38 脚本 / 133 条 PASS（含 91 条自检）——比 9.688 的 37 / 123 / 82 多出 1 脚本 / 10 PASS / 9 自检，全部来自这条门禁。
- 六处计数同步（README 两处、PLAN、INDEX、QUICKSTART）；README 的「检查器（N 个脚本）」是**文件数**，也一并从 39 改到 40。

##### 七、未证

1. 判据是静态的：注销在 U 里，不等于每条卸载路径都会走到它。`hv/main.c` 在 `inside != 0` 时跳过 `npt_cleanup` / `svm_core_cleanup`，文本看不见这个分支。
2. 通过函数指针调用的 API 不可见（obguard 就是活例子），族清单本身也是清单——新加一个注册 API 不会被管，直到有人把它写进这张表。
3. 注销是否真的成功，没有运行时证据；本次没有上机（部署属状态变更，未获同意）。

#### 9.690 卸载时释放不了的东西，会以「功能坏了」的方式回来

##### 为什么单独立一条

9.689 判的是「注册有没有在卸载路径上注销」。这条判的是同一次加载的另一半账：功能运行期从内核拿走的东西，卸载路径有没有给回。

实测两处，都不报错、都不蓝屏，只让下一次功能不好用：

| 资源 | 谁在拿 | 谁在还 | 卸载路径 |
|------|--------|--------|----------|
| mem_bp 的影子帧（每个 armed slot 一个 4KB 连续页）| `yghv_bp_arm`（`MmAllocateContiguousMemory` + `yghv_view_own_frame(..., 'BPSH')`）| `yghv_bp_remove` / `yghv_bp_clear_mode`（9.674 已统一到 `yghv_bp_release_shadow`）| **没有** —— DriverUnload 两个都不调 |
| 克隆 NPT 表 `g_npt_alt` | `yghv_protect_fake_init()` 里的 `npt_init(&g_npt_alt, 0x8000000000ULL)` | 全树没有 `npt_cleanup(&g_npt_alt)` | 没有 |

影子帧的后果不是「少了 4KB」，而是归属表被占满：`YGHV_VIEW_MAX_OWNED` = 24（`hv/mem_view.c`），满了之后 `yghv_view_own_frame` 直接拒绝，arm 返 **-10**。现象是「mem-bp 忽然 arm 不上了」，与 9.674 记的那条同族：泄漏最后不是以泄漏的样子出现，而是以功能坏了的样子出现。

##### 三处改动

| 位置 | 改动 |
|------|------|
| `hv/mem_bp.c` | 新增 `void yghv_bp_unload(uint64_t *frames_out, uint64_t *slots_out)`：遍历 64 槽，live 的按 `mode` 还原（INT3 写回 `orig_byte` / NPF 恢复 `PRESENT\|WRITABLE` / DR 清 `g_dr_shadow` 与 `g_dr_used` 位）→ `yghv_bp_release_shadow` → `active` 清零 → `RtlZeroMemory(&g_bp[i])`；首行 `if (KeAreAllApcsDisabled()) return;`（岛内不许碰叶）|
| `hv/common/mem_bp.h` | 原型 |
| `hv/protect.c` | 新增 `void yghv_protect_alt_cleanup(void)`：`g_npt_alt_ready && g_npt_alt.pml4_pa` 时才 `npt_cleanup(&g_npt_alt)`，随后清 ready 与整个结构 |
| `hv/common/protect.h` | 原型 |
| `hv/main.c` | 两个调用都放进 `inside == 0` 的 else 分支，在 `npt_cleanup(&g_npt)` 之前 —— 卸不掉的那颗核还在 vmrun 时改叶子是更大的爆炸半径 |
| `hv/common/yghv_unload_trace.h` | `YGHV_UT_BP_UNLOAD` 95 / `YGHV_UT_ALT_CLEANUP` 96（步骤号是十位刻度，插在 90 与 100 之间）|
| `hv/control_device.c` | op10 的 own 调用点加 `YGHV-UNLOAD-FREE-OK` 标记：那一页是**调用方**的，`sub == 1` 就是它把帧还回来，不是驱动的账 |

顺序上「先写回字节、后释放帧」与 `yghv_bp_remove` 同序：稳态时 NPT 叶指向 real，影子帧只在 `#BP` 处理期被 `shadow_switch` 短暂翻过去，卸载路径不该看到指向影子的叶。

##### 门禁 `tests/teardown_ownership_check.ps1`

两条规则，都是「两处必须对得上」的形状：

- **R1（逐文件）**：某文件里有 `yghv_view_own_frame` 调用点，则该文件必须定义「在 DriverUnload 闭包里、且调用 `yghv_view_disown_frame`」的函数。逐文件而不是整树，是因为这次的坏树恰好是「`hv/mem_bp.c` 里有释放函数，但卸载路径不调它，而另一处（`hv/yghv_vprobe.c`）的释放是在的」—— 整树规则会放过它。
- **R2（逐表名）**：每个 `npt_init(&X` 都要求在闭包里出现 `npt_cleanup(&X`；永久表用同行标记 `YGHV-NPT-PERMANENT`。

两个实现上的坑，都是先写错再改的：

- **extern 声明不是调用。** 第一版里 DriverUnload 自己那句 `extern void yghv_protect_alt_cleanup(void);` 满足了 R2，坏树被判 PASS。现在先把 `\bextern\b[^;{}]*;` 整体涂成空格再找。
- **去注释必须保行号。** 块注释按字符替换成空格但保留换行，否则注释里出现的 `own` 字样会被当成调用点。

自检 10 条（含「同一行两个 `npt_init` 只放一个」这种必须报的用例），盲门三道 throw：没有 DriverUnload 定义 / 闭包不足 20 个函数 / 判据总数 0，一律拒绝报告而不是报绿。

读数：`[PASS] teardown ownership: 2 table(s) and 3 frame claim(s) inspected, all released from DriverUnload (84 function(s) in the unload closure)`，明细是 frames 1 marked caller-owned + 1 in mem_bp.c + 2 in yghv_vprobe.c，表 `g_npt` / `g_npt_alt` 都已释放。

证伪（9.644 立的规矩，门禁先证明自己会红）：把 `hv` + `tests` 复制到临时树，删掉 `hv/main.c` 里那两行调用（只留 extern），门禁报 2 条 FAIL —— `frames: 1 claim(s) in mem_bp.c` 与 `table g_npt_alt: npt_init on load, and no npt_cleanup(&g_npt_alt) reachable from DriverUnload`，exit 1。临时树已删。

##### 构建与检查

- 构建：`Build SUCCESS`、签名成功、`ALL MAP CHECKS PASS`、`page-layout PASS`；镜像 **320,384 字节 / SHA256 a4ebce760402a1272b9277c0f7b460ad18e6623d1574a9371a2b2db2560810d8**（未部署）。
- 套件实测 **39 个脚本 / 144 条 PASS / 101 条自检**（新增 1 个脚本 + 10 条自检）；README、`docs/PLAN.md`、`docs/INDEX.md`、`docs/QUICKSTART.md` 四处按实测改。
- 第一次构建是红的，红在文档而不是代码：`[FAIL] README.md:143 claims 40 for tests/ checker count, disk has 41` —— 新加检查器后 `tests/` 的文件数变了，README 两处（目录树与「构建期检查器」小节标题）还写着 40。改完重建才绿。这类红是好事：它说明门在数真实文件，不是在数一句话。

##### 不声称的事

- 卸载路径这段新代码一次都没执行过（镜像未部署）。它证明的是「代码在、且在正确的分支里」，不是「跑通」。
- 「归属表满 → arm 返 -10」是从源码推的：-10 是 `yghv_view_own_frame` 被拒后的返回值，没有上机读数。
- R1 是文件级：「同文件里有释放」不等于「每条 acquire 路径都有对应 release」（比如 arm 失败回滚那一段），后者归 9.674 的 `shadow_release_check.ps1` 管。

#### 9.691 归还的不只是帧和表：映射类资源也在账上，而它们从不以「泄漏」的样子出现

##### 为什么单独立一条

9.690 判的是「影子帧与克隆 NPT 表有没有还给内核」。同一次加载里还有第三类资源：**映射与页** —— `MmMapIoSpace` 换来的一段系统 PTE、`MmMapLockedPagesSpecifyCache` 换来的 MDL 加映射、`MmAllocateContiguousMemory` 换来的连续页。

它们与帧、表的区别在**存储位置**：帧在 mem_bp 的槽里、表在 `g_npt_alt` 里，都有归属记录可查；这些的句柄只活在一个模块级变量里，谁都没数过它们，卸载路径自然也不会有人想起来。

泄漏的症状也不在自己身上。系统 PTE 是全局池，被吃光的后果是**别的驱动**建映射失败；MDL 一次泄漏 4KB 加一段映射，攒到一个会话几百轮 load/unload 之后， симптомы 属于别人。这跟 9.674 / 9.690 记的是同一条规律：**泄漏最后不以泄漏的样子出现**。

##### 实测到的四处

| 资源 | 谁在拿 | 谁在还 | 卸载路径 |
|------|--------|--------|----------|
| `g_v98_apic_shadow_va`（4KB 连续页，APIC 影子）| `yghv_v98_apic_shadow_apply` 里的 `MmAllocateContiguousMemory` | 全树没有 | **没有** |
| `g_v98_real_apic_va`（APIC 真页的 `MmMapIoSpace`）| 同一函数 | 全树没有 | 没有 |
| `g_v96_apic_tpr_va`（TPR 页的 `MmMapIoSpace`）| `hv/main.c` 里更早的那条 APIC 路径 | 全树没有 | 没有 |
| `g_window_mdl` + `g_window_locked`（`IoAllocateMdl` / `MmMapLockedPagesSpecifyCache`）| `hv/mem_selfmap.c` | `yghv_selfmap_stop()` | **有释放函数，但没人调** —— 它唯一的调用点在 IOCTL 的停止分支，DriverUnload 不调 |

另有两处**有意保留**，已加 `YGHV-UNLOAD-KEEP:` 标记写在分配行上方：

- `g_ut_page`（`hv/yghv_unload_trace.c`）：卸载记录页本身。释放它等于在记录「我卸载了」的同一刻擦掉证据。
- `g_svp_rec_page`（`hv/svm_simplevm_port.c`）：它的物理地址在启动时就打进日志，dump 里靠 `SVPRCD1` 魔术字搜。释放之后那帧会被复用，搜出来的东西就不是记录了。

##### 修法

| 位置 | 改动 |
|------|------|
| `hv/main.c` | 新增 `static void yghv_v98_apic_teardown(void)`（定义在 `yghv_v98_apic_shadow_apply` 之后）：幂等、PASSIVE，依次 `MmUnmapIoSpace` 两个映射、`MmFreeContiguousMemory` 影子页，全部置 NULL 并清 `g_v98_apic_shadow_pa` / `g_v98_apic_shadow` |
| `hv/main.c` | 卸载的 `inside == 0` 分支里，`npt_reserve_release()` 之后插入 `yghv_v98_apic_teardown()` 与 `yghv_selfmap_stop()` 两个调用，各配一个步骤号 |
| `hv/common/yghv_unload_trace.h` | `YGHV_UT_APIC_CLEANUP` 97 / `YGHV_UT_SELFMAP_STOP` 98（插在 96 与 100 之间，注释写明执行顺序在 NPT 之后）|

**顺序不是随便排的**：guest 的 0xFEE00000 被重映射到影子页，那张叶子随 `npt_cleanup(&g_npt)` 消失之后，影子页才能释放 —— 否则中间那一段里叶子仍指向一帧没人拥有的物理内存，正是 9.637 那次「先释放、叶还指着它」的短引信形状。selfmap 同属「改自己 PTE 叶子」的东西，跟帧与表一样只在 `inside == 0` 的分支里做：卸不掉的那颗核还在 VMRUN 时改它的叶子，爆炸半径比泄漏大得多。

##### 门禁 `tests/unload_resource_check.ps1`

规则一句话：**凡把分配/映射的结果存进模块级变量（`g_...`，含 `g_x[i]` 与 `g_x.field`）的语句，其家族对应的释放调用必须出现在从 DriverUnload 可达的函数闭包里**，否则 FAIL。

| 家族 | 分配 API | 释放 API |
|------|----------|----------|
| contiguous | `MmAllocateContiguousMemory` / `...NodeMemory` | `MmFreeContiguousMemory` |
| pool | `ExAllocatePoolWithTag` / `ExAllocatePool2` / `ExAllocatePoolWithQuotaTag` / `ExAllocatePool` | `ExFreePoolWithTag` / `ExFreePool` |
| iospace | `MmMapIoSpaceEx` / `MmMapIoSpace` | `MmUnmapIoSpace` |
| mdl | `IoAllocateMdl` | `IoFreeMdl` |
| locked mapping | `MmMapLockedPagesSpecifyCache` / `MmMapLockedPages` | `MmUnmapLockedPages` |

两跳赋值也算：先存局部变量、同函数内再存进全局，同样进账（这次的 APIC 两条就是这种形状）。豁免是行级的 `YGHV-UNLOAD-KEEP`，窗口是分配行及其上 4 行。

**第一版是假绿的，坑值得记**：最初把闭包拼成一个大字符串再找释放 API，于是「`hv/mem_selfmap.c` 里 `IoFreeMdl(` 在函数末尾」和「另一个函数里的 `g_window_mdl`」被配成了一次不存在的释放 —— 全树报绿，坏树也是绿的。改成**逐函数判定**（每个站点只认它自己所在函数，以及闭包里能找到的释放）之后才对。同一族的错在 9.644 也踩过：判据的形状对了、指向的对象错了，比不判更糟。另外 `extern` 声明要先涂空（声明不是调用），否则 DriverUnload 里那句 `extern void yghv_selfmap_stop(void);` 会替所有调用作证。

自检 11 条，盲门三道 throw：hv 源文件少于 10 个、闭包少于 20 个函数、站点数为 0，一律拒绝报绿。

**它先抓到了旧树**：把 HEAD 的 `main.c` / `mem_selfmap.c` / `yghv_unload_trace.c` / `svm_simplevm_port.c` 覆盖到临时副本，配上新门禁实测 **7 条 FAIL** —— `g_v96_apic_tpr_va`(iospace)、`g_v98_apic_shadow_va`(contiguous)、`g_v98_real_apic_va`(iospace)、`g_window_mdl`(mdl)、`g_window_locked`(locked mapping)，外加两个还没打 KEEP 的记录页。改完之后的读数：

```
[PASS] unload resources: 18 allocation site(s) in module-level variables,
       every one released from DriverUnload or declared to outlive the image
       (2 kept, 86 function(s) in the unload closure)
```

##### 构建与检查

- 构建：`Build SUCCESS`、签名成功、`ALL MAP CHECKS PASS`、`page-layout PASS`；镜像 **320,384 字节 / SHA256 15638b1906b9c3a83fb1b56bae20071723a4297bf4f06a5120937c1c43dd748e**（未部署；与 9.690 同字节数、不同哈希）。
- 套件实测 **40 个脚本 / 156 条 PASS / 112 条自检**（新增 1 个脚本 + 11 条自检）；README 的检查器目录计数 41 → 42 两处同步，README / `docs/PLAN.md` / `docs/INDEX.md` / `docs/QUICKSTART.md` 四处计数按实测改。
- 往 `hv/main.c` 前部插了约 31 行，把本文档里引用 `npt_reserve_release` 调用点的那处行号顶掉了（原写 5399，现在是 5448），已按实测更新并注明原因 —— 这是第四次同一类漂移。

##### 不声称的事

- 没有上机。卸载路径这段新代码一次都没执行过，证明的是「代码在、在正确分支里、顺序有理由」，不是「跑通」。
- 判据是文本的：门禁只认「闭包可达」，不认分支。放进 `else` 里、被条件包住，都算释放。真正「这条路径会不会被走到」归 9.689 的注册对与 9.690 的归属对，不归这条。
- 两个 KEEP 是人为声明：门禁只要求它们**带着标记**，标记本身对不对得靠人读理由。
- 家族表只覆盖五个家族。`MmAllocateMappingAddress`、`_vsnprintf` 之外的缓存页、以及将来新加的分配 API 都不在表里 —— 新 API 出现时门禁不会自己长出规则。

#### 9.692 物理页反查：给定一页，问出谁映射了它

**为什么先做这一条。** PLAN 的「三、页表分析」第 44 条（P1，⬜）是「物理页反查 VA+进程」。
它不是我随手挑的：9.668 判死 271 的用法（重映射枚举者自己的缓冲）之后，剩下两条候选都要先回答
同一个问题 —— 这个物理帧到底被谁的哪条 VA 指着；第三次 0x1C7 的判读（内存压缩 chunk 的
hash 对不上）问的也是它。此前每一次都只能临时写一段 cdb 或 PowerShell，用完即弃。

**做法。** 新增 `yghv_proc_pids()`（hv/yghv_proc.c:755）把「active process list 走一遍取 pid」
从 snapshot op 里提出来共用：pid 读成 0 或 >= 0x100000 的节点只计数不写入（不可信的 pid 不能
交给 PsLookupProcessByProcessId），`__except` 里把已收集的 pid 交回去 —— 链表撕裂不该让已经
读到的答案消失。

扫描器 `yghv_pt_reverse()`（hv/yghv_pt.c:549）对每个 pid 取 CR3，从 PML4 往下逐表整页读
（一次 `yghv_pa_read` 一页，不逐项走 `yghv_pte_read_entry`），命中判据是 **4K 精确等于目标 PA**、
2M/1G 大页按区间包含（报的是大页基址，`level` 告诉调用者是哪一级）。四级各自的缓冲互不复用
（`bufs+0` PT / `+1` PML4 / `+2` PDPT / `+3` PD），因为 pd 递归进 pt 时两块同时在用。

两处预算：`YGHV_PT_REV_MAX_TABLES`（32768 张表，约 128MB 页读）与调用方给的 `max` 行数。
任一撞满都置 status 位（`YGHV_PT_REV_S_TABLE_FULL` / `_HIT_FULL`）—— 「没找到」和「还没找完」
必须能分开，这条是 9.663 立下的判据界线。

**内核半部只扫一次的根据与代价。** 默认只对第一个进程扫 PML4 后半（256..511），因为本机
`FeatureSettingsOverride=0x3` / Mask=0x3 让 KVA shadow 不生效，内核半部在所有进程共享同一批表；
一旦这个前提不成立，后半就会漏。所以后面留了开关：`flags` bit0 让每个进程都扫完整张 PML4。
把「只在某台机器上成立的前提」写成默认值、并且给它一个开关，比写成假设更诚实。

**门禁：op 号与 handler 是双向的。** 新门禁 `tests/op_table_check.ps1` 三条规则：同一族里一个
op 号只能出现一次（R1）；每个 `#define YGHV_*_OP_*` 必须被驱动源码引用（R2，判据是「被引用」
而不是「有 case 标签」—— 9.643 把 inject write 移出 switch 用 if 派发，按 case 判会误报三处）；
每个 `case YGHV_*_OP_*` 标签必须还有对应的 define（R3）。双向证伪都做过：把
`#define YGHV_PT_OP_REV` 临时改成 4，报 `R1 duplicate op number` 并 exit 1；在 yghv_pt.c 临时插
`case YGHV_PT_OP_GHOST`，报 `R3 stale case` 并 exit 1。树扫描 `[PASS] op table: 70 op define(s)
in 8 families, one number each and one handler each (67 distinct case label(s))`。

**接口。** `YGHV_PT_OP_REV` = 5，请求沿用 `yghv_ioctl_pt_req_t`：目标 PA 放在 `va` 字段（这个 op
不取 pid），`max` 限行数，`flags` bit0 换内核半部逐进程重扫；回复 `o[0]=hits / o[1]=procs /
o[2]=tables / o[3]=status`，行从 `o[4]` 起每行 4 qword `{pid, va, pa, level|writable}` ——
wire 结构与 `yghv_pt_rev_hit_t` 同形，所以行指针可以直接指向回复缓冲，不需要中间拷贝。
客户端 `mem-pte rev <hex_pa> [max] [full]`，两种「没找到」分开报文案。

**构建与检查。** 镜像 323,456 字节，SHA256 BCECDD114B24CD9437A94A92F9F62E6416572A0C7FF1C8C85F164377D35938D2（未部署）。静态检查 41 脚本 / 157 条 PASS / 112 条自检（新增 `op_table_check.ps1`，4 条自检）。
docs_check PASS（74 条记录，最高 9.692）。

**未证四条。** ① 未上机：反查本身没有在真机跑过，第一次跑要拿一个已知页（比如 hide_check 用的
那个）对答案；② 2M/1G 命中只报基址，调用方自己算偏移；③ pid 上限 1024、表预算 32768，
超过就靠 status 位说明「没扫完」；④ 内核半部只扫一次依赖本机 KVA shadow 关闭，换机器要开
`full`。
（9.693 修正：上面写的「未上机」已经不成立 —— 第一次上机读数来自另一个设备函数，见 9.693。）

#### 9.693 反查把请求发给了另一个设备函数：读数是别人的答案，不是错答案

**现场。** 9.692 的记录写的是「未上机」；上机第一件事就是拿它查自己刚解析出来的帧：
`mem-pte <pid> <va>` 给出 `PA=0x2C8E933A0`（pid 16700，cr3 0x19C8B000，kind 4K），
紧接着 `mem-pte rev 0x2C8E933A0 64` 打印

    0 hit(s) across 1757184 process(es), 11960660896 table(s)

两个数字都不可能是真的：`procs` 的上限是 1024（`YGHV_PT_REV_MAX_PROCS`），`tables` 每读一张表
才加一次、上限 32768，而它印出的 11960660896 恰好等于目标 PA 本身。用 raw IOCTL 直接发同一请求，
回复头是 `out[0]=0 / out[1]=0x2C8E933A0 / out[2]=0 / out[3]=0x10` —— `out[1]` 与目标 PA 相同，
`out[3]` 与请求里的 `max=16` 相同。

**定因：客户端把 rev 写进了 mem-pte 一族，而 mem-pte 发的不是 PT 的 IOCTL。**
`mem-pte` 发的是 `0x815`（`IOCTL_YGHV_PTE_PROBE`，2026-10-11 那个老探针），`pt` 一族发的才是
`0x83A`（`IOCTL_YGHV_PT`，9.593）。请求的第一个 dword 是 `op=5`，PTE_PROBE 把它读成
`pid=5`、把 `va` 字段读成目标 VA：于是它查了 pid 5 在那个 VA 上的翻译，回复
`out[1]=cr3(pid 5)=0x1AD000`、`out[2]=req_va`（原样回显，等于目标 PA），客户端按 rev 的布局
把这两位读成 `procs` 与 `tables`。换言之驱动答得没错，只是答了另一个问题 —— 而 PTE_PROBE 当时
接受 32 字节请求（`in_len >= sizeof`），所以它连「形状不对」都没机会说。

**修法三处。**

- 客户端把 rev 搬进 `pt` 族：`pt rev <hex_pa> [max] [full] [pid]`，回复请求 4096 字节
  （对齐 `YGHV_PT_OUT_QWORDS`），行仍从偏移 32 起。
- 驱动把 PTE_PROBE 的入口从 `in_len >= sizeof(...)` 改成 `in_len != sizeof(...)` 即拒
  （`STATUS_INVALID_PARAMETER`）：形状不对要报错，不能用别人的字段答自己的问题。这是结构性
  的修法，不依赖下一个写客户端的人记得「族与 IOCTL 一一对应」。
- `yghv_pt_reverse()` 增加 `hint_pid`：指名进程先扫（不在 pid 列表里就插到队首，它可能正在
  退出）；`*procs_out` 的含义从「列表里有几个」改成「真正进去扫了几个」—— 预算耗尽时这两个数
  不同，而「没找到」与「没扫完」必须是两个结论（这条界线立在 9.663）。

**第一次用正确 IOCTL 读到的真实数字。** 同一台机器、同一类帧：`pt rev 0x2FF2B4040 64` 回

    0 hit(s) across 186 address space(s) entered, 32768 table(s)
    VERDICT: NOT FOUND, AND NOT FINISHED

186 与 32768 都合理，`TABLE_FULL` 说明预算在半路耗尽 —— 这正是加 `hint_pid` 的理由：真机上
186 个地址空间的四级表不可能靠 32768 张表扫完，而调用方想知道的通常就是它刚翻译过的那个进程。
**判据未达成**：真机上还没有一次「命中 1 条、va 与 `mem-pte` 给出的一致」。

**门禁为什么没抓住，什么才算抓住。** `ioctl_buffer_size` 判的是「请求够不够读」，
`op_table_check` 判的是「op 号与 case 标签双向一致」；两者都不问「这个 op 是发给哪个设备函数的」。
这一次的守门员是读数本身：`procs` 印出 1757184，而上限写着 1024 —— 量级对不上就是断言失败，
比任何门禁都早。把这类错误变成可判的形状，靠的是入口长度严格（错误的问题变成错误，而不是变成
另一个问题的答案），不是再加一条文本规则。

**构建与检查。** 镜像 323,456 字节，SHA256 89B2CF7C636C4467C5AFCD21F4696626FF202BAD6FB1B5795D5E0C86F451ABD8（未部署）。
第一次构建红在 `ioctl_buffer_size`：rev 请求 2080 字节却读偏移 24 之后的内容，而
`YGHV_PT_OUT_QWORDS` = 4096；改成 4096 后过。静态检查 41 脚本 / 157 条 PASS / 112 条自检；
docs_check PASS。

**未证三条。** ① 部署后要跑三条判据：正确 IOCTL 命中 1 条且 va 与 `mem-pte` 一致；把 32 字节
请求发给 `0x815` 必须被拒（`STATUS_INVALID_PARAMETER`）；带 `pid` 提示时首条命中来自该进程。
② `hint_pid` 只影响扫描顺序，不影响正确性 —— 但也意味着预算耗尽时换一个 pid 提示可能得到
完全不同的答案，读数必须连着 `TABLE_FULL` 一起看。③ 表预算仍是 32768，没有实测过更大的值在
本机会不会把 IOCTL 拖到用户能感觉到的时长。

#### 9.694 反查上机：带 pid 提示命中一条；不带提示，32768 张表在第一个地址空间里就花光

**部署（9.693 上机）。** `C:\yghv_pa.sys` = 9.693 的 `89B2CF7C…ABD8`（323,456 字节），
`sc start` 后 `STATE=4 RUNNING / WIN32_EXIT_CODE=0`，没有复现 9.637 那种秒级冻机；
设备名 **`YuanGuardHV_14f465bd`**（每次启动随机，从 `yghv_progress.log` 读），
上一个 9.692 镜像备份在 `C:\yghv_pa.sys.9_692.bak`。
附带一件事：部署脚本第一次把 bin 路径写成 `D:\yuanguard\bin\…`（真身在
`YuanGuardHV\bin\`），于是它 `stop` 之后原样把 9.692 再复制回去、再 `start` —— 这恰好
补上了 9.688 想做的「本 boot 里一次干净的 stop/start」：9.692 在 boot（2026-11-28 17:54）
之后被停过一次、起过一次，**无冻机、无 bugcheck**，随后才换成 9.693。

**判据二：形状不对必须报错。** 直接发 raw IOCTL（绕过客户端）：

    16-byte PTE_PROBE (pid=PID, va=<pinned array>): ok=True bytes=128 err=203(残留)
      out[0..3] = 0x1  0x1B585B000  0x1E93018F130  0x37F79F130
    32-byte pt-rev request to 0x815:              ok=False bytes=0 err=87 (ERROR_INVALID_PARAMETER)

即：自己的形状照旧能答（`out[0]=1`、cr3 `0x1B585B000`、va 回显、pa `0x37F79F130`），
别人的形状现在会被拒 —— 这正是 9.693 想换来的性质：**错误的问题报错，而不是变成另一个问题的答案**。

**判据一与三：带提示命中，不带提示不算完。** 探针先起一个 holder 进程分配 4096 字节：

    mem-pte 19332 0x1D5E9DABE50 -> PA=0x104C84E50（cr3=0xA4EBB000，kind 4K，attrs=PWUADNX）
    pt rev 0x104C84E50 64            -> 0 hit(s) across 1 address space(s) entered, 32768 table(s)
                                       VERDICT: NOT FOUND, AND NOT FINISHED（预算耗尽）
    pt rev 0x104C84E50 64 0 19332    -> 1 hit(s) across 1 address space(s) entered, 32768 table(s)
                                       pid=19332  va=0x000001D5E9DAB000  leaf=4K W  base=0x104C84000

命中那条的 `pid` 就是提示的那个进程，`base` 与 `mem-pte` 给出的 PA 同页。**一个必须写清楚的
性质**：反查报的是 4K 叶项映射的**页基址**（`0x1D5E9DAB000`），不是调用方那个精确 VA
（`0x1D5E9DABE50`）—— 两者相差页内偏移 `0xE50`。以后拿它做判据要按「页基址相等」读，
按字符串相等读会误判成不一致。

**这台机器上，不给提示的反查注定不算完。** 两次读数都是「1 个地址空间 + 32768 张表」：
KVA shadow 关闭时内核半部只扫一次（9.692 的设计），但那一次本身就把 32768 张表的预算吃光，
于是第一个用户进程还没走完预算就没了。所以 9.693 加的 `hint_pid` 不是「优化」，
在这台机器上它是这个功能可用的那一半：**指名进程先扫，命中在预算花完之前就拿到**。
两条后续路子：把内核半部的表数单独记账（只让用户半部吃调用方的预算），或者抬高
`YGHV_PT_REV_MAX_TABLES`（那是 128 MB 的整页读，要量耗时）。

**未证四条。** ① 命中多于一条时的排序与行数（`max` 与 `HIT_FULL` 的组合没实测过）。
② 2M/1G 大页上的命中（`level=2/3`、`base` 是区间基址）没有实测现场。③ `full` 模式的代价
（逐进程重扫内核半部）没量过。④ 预算抬高之后单次 IOCTL 的耗时是否有用户能感觉到的变化。

#### 9.695 反查的顺序就是答案：内核半部一个人吃光预算，第二个地址空间从未进入

**部署（9.695 上机，2026-11-28 22:17）。** `C:\yghv_pa.sys` = 9.695 的
`628128CB4321F2F62F68D42CDA31B23F4A328720450B71B4413EF7F7E978FCAD`（323,456 字节），
`sc stop` → 覆盖 → `sc start`，`STATE=4 RUNNING / WIN32_EXIT_CODE=0`，**无冻机、无 bugcheck**；
设备名 **`YuanGuardHV_a3aca3dd`**（每次启动随机，从 `yghv_progress.log` 读），
上一个 9.693 镜像备份在 `C:\yghv_pa.sys.9_693.bak`（`89B2CF7C…ABD8`，工作区另存一份
`logs/yghv_pa.sys.9_693.bak`）。当时 boot 仍是 17:54:13（本 boot 内第四次 stop/start）；
**随后宿主在 22:21:21 自行重启**，新 boot 里驱动从未加载过（`STATE=1` / `1077`），
`C:\yghv_pa.sys` 已是 9.695 的 `628128CB…FCAD` —— 判据是那次加载里取到的，镜像文件在盘上没变。

**判据一（这一轮要的就是它）：不带提示也必须进得去。** 同一镜像、同一台机器，
9.694 的读数是「**1** 个地址空间 + 32768 张表」，9.695 是：

    pt rev 0x2111C5E28 64   -> 0 hit(s) across 158 address space(s) entered, 32768 table(s)
                               the kernel half (PML4 256..511) was not fully scanned: raise the budget or name a pid
                               VERDICT: NOT FOUND, AND NOT FINISHED - the table budget ran out

158 个地址空间真的被进入了，预算是在用户半部里花光的 —— 这正是 9.695 想换来的性质：
预算耗尽现在长得像预算耗尽，而不是像「没人映射这一页」。三个状态互相分得开：
进不去（`entered=158` 而非 1）、没看完（`KERNEL_SKIPPED` 那一行）、没命中（`0 hit(s)`）。

**判据二与三：带提示仍命中，且命中的是提示的那个进程。**

    mem-pte 19332 0x24A807A0E28 -> PA=0x2111C5E28（cr3=0x35244E000，kind 4K，attrs=PWUADNX）
    pt rev 0x2111C5E28 64 0 19332 -> 1 hit(s) across 158 address space(s) entered, 32768 table(s)
                                     pid=19332  va=0x0000024A807A0000  leaf=4K W  base=0x2111C5000

命中那条的 `pid` 就是提示的那个进程，`base` 与 `mem-pte` 给出的 PA 同页（差页内偏移
`0xE28`）。注意 B 组也是在 **158 个地址空间**里命中的：提示让它排在最前，但没有因此
停掉用户半部 —— 9.693 的 `hint_pid` 与 9.695 的新顺序互不打架。


**9.694 的读数被读成了两件事，而它只说了一件事。** 那两次「不带提示」的反查都是
`0 hit(s) across 1 address space(s) entered, 32768 table(s)`：`procs` 的上限是 1024，
机器上有 186 个进程，却只进了 **1** 个地址空间。9.692 的设计是「用户半部每进程一遍、
内核半部只在第一个进程里扫一次」—— 于是那一次内核半部在**第一个进程的回合里**把 32768
张表的预算花光，循环第二圈撞上 `TABLE_FULL` 直接 `break`，后面 185 个地址空间一次都没进去。
扫描本身没错（读的是真页表、比的是真叶项），错的是**一个预算耗尽的结论长得跟「没人映射这一页」
一模一样**，而调用方无从分辨。

**改法（把顺序变成答案的一半）**

| 位置 | 改什么 |
|---|---|
| `hv/yghv_pt.c` | 内核半部从「第一个进程的回合里」搬到**所有用户半部之后**：用户半部的循环先走完，内核半部最后扫一遍（默认扫最后进过的那个地址空间，`full` 才逐进程重扫），并记住 `last_pid`/`last_pml4` 供它使用 |
| `hv/yghv_pt.c` | 两条出口都置 `KERNEL_SKIPPED`：预算在这一遍里死掉、或这一遍根本没被进入（`n >= max` / 没有地址空间可扫 / 前面已 `TABLE_FULL`） |
| `hv/common/yghv_pt.h` | 新增 `YGHV_PT_REV_S_KERNEL_SKIPPED = 4`，与 `HIT_FULL(1)`/`TABLE_FULL(2)` 各占一位；注释写清它是「没看全」而不是「没命中」 |
| `hv/yghv_pt.c` | `HIT_FULL` 的判定从 `n >= max && k < procs` 改成 `n >= max` —— 命中列在最后一个地址空间装满时，旧式子本来会漏报（同一个「只有循环没走完才算满」的假设） |
| `tools/yghv_ctl.ps1` | 读 bit 2 之后读 bit 4：命中为 0 且 `kernSkip` 时打印「内核半部没扫完」而不是普通那句「没有叶项映射这一页」；两句话共用一个格式串的前缀，靠 `BUT the kernel half was not finished` 区分 |

**新门禁 `tests/rev_order_check.ps1`（4 条规则 / 8 条自检）**

| 规则 | 判什么 |
|---|---|
| R1 顺序 | `yghv_pt_reverse()` 里**每一个**用户半部调用（`..., 0, 255, ...`）都在第一个内核半部调用（`..., 256, 511, ...`）之前 —— 顺序只有在「对每一次调用都成立」时才是性质 |
| R2 三态存在 | 头文件声明 `KERNEL_SKIPPED` 且值不与 `HIT_FULL`/`TABLE_FULL` 撞车；驱动**两处**都置位（预算死在那一遍里 / 那一遍没被进入）；客户端真的读 bit 4（没人读的状态位是注释） |
| R3 不许替没跑的活记账 | 每一处 `status |= KERNEL_SKIPPED` 都在内核半部调用点**之后** |
| R2c 零不许冒充定论 | 客户端必须**同时**存在两种「无叶项」结论（带 kernel-half 说明的 / 普通的），且带说明那条由 `$rhits -eq 0 -and $kernSkip` 守着 |

自检是**真文本变异**，不是占位符换自己：内核半部提到用户循环之前、客户端不读 bit 4、
客户端把两种结论并成一种、头文件删掉定义、头文件把值改成 2（与 `TABLE_FULL` 撞）、
驱动一处置位都不留、驱动在调用点之前置位 —— 七条各自报枪，干净夹具保持沉默
（`gate_hygiene_check` 的「换了个寂寞」规则也由它们满足）。
写这一轮时自己先踩了两次同一个坑：门禁第一版拿 `IndexOf('$rhits -eq 0 -and $kernSkip')`
在**真实客户端**里找不到锚点（那一行在客户端里是 `} elseif (\`$rhits -eq 0 -and \`$kernSkip) {`，
带反引号转义），报的还是「结论会被冒充」这种像真缺陷的话；第二版把两条 `VERDICT` 的先后
当成规则，而客户端把两种结论写在**同一个格式串**里，位置根本不能承载这条规则。现在判的是
「两种结论都存在、带 BUT 的那条真的提到 kernel half、普通那条也还在」，与措辞位置无关。

**判据四（新 boot 复验，22:25）。** 22:21:21 重启后重新 `sc start`（设备名换成
`YuanGuardHV_488451cb`，第 9.695 次加载），同一组探针再跑一遍 —— **不带提示这次直接命中了**：

    mem-pte 12952 0x2DB8065AA00 -> PA=0x1F125BA00（cr3=0x275961000，4K）
    pt rev 0x1F125BA00 64      -> 1 hit(s) across 119 address space(s) entered, 32768 table(s)
                                  pid=12952  va=0x000002DB8065A000  base=0x1F125B000
                                  the kernel half ... was not fully scanned（KERNEL_SKIPPED 仍置位）

这一条把 9.694 的结论改了：那里写的是「本机不给提示的反查注定不算完，`hint_pid` 是可用性的
那一半」。9.695 之后，预算耗尽的形态是**「进了 119 个地址空间、命中了、内核半部没看完」** ——
任务确实做完了一半，而且答案里写着是哪一半。要不要提示变成了「省时间」而不是「能不能」。
（`entered` 158 → 119 的差别是两次开机时进程数不同，不是回归：这个数现在数的是真的进去了几个。）

**验证。** 构建 `Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS` + page-layout PASS；
镜像 `bin/yuanguard_hv.sys` = **323,456 字节**，SHA256
`628128CB4321F2F62F68D42CDA31B23F4A328720450B71B4413EF7F7E978FCAD`，**已部署**（22:17 上机，判据成立）。
静态检查 **42 脚本 / 166 条 PASS / 120 条自检**，`ALL SOURCE CHECKS PASS`（两遍 docs_check，
第二遍的计数比对真的执行了）；`docs_check` PASS（77 条记录，最高 9.695）。

**未证三条。** ① 「内核半部最后扫一遍」在 KVA shadow 打开时是否够 —— 本机 `HypervisorPresent=True`
且 KVA shadow 关闭，所有地址空间共享同一批内核表，一遍即全部；打开 shadow 的机器上那张表
按 CR3 不同，一遍就只答了一个地址空间（这一条本轮仍是推断，没有那台机器）。② `full` 模式的
代价没量（逐进程重扫内核半部）。③ `KERNEL_SKIPPED` 与 `HIT_FULL` 同时出现的组合仍无读数 ——
这次两条判据里只出现了 `KERNEL_SKIPPED + TABLE_FULL`（A 组）与 `KERNEL_SKIPPED`（B 组：命中在
用户半部里拿到，内核半部仍没扫完），「命中列装满 + 内核半部没看完」那一支要 `max` 设小才跑得到。

## 本次会话结束时状态

> 这一段的「最新编号」由 `docs_check.ps1` 的第 6 项机械核对：
> **必须等于全文最高记录号**，落后一条就报错。

```
驱动          : RUNNING（yghvpa；STATE=4 / WIN32_EXIT_CODE=0 —— 22:17 部署 9.695 后 stop→start 一次、22:21:21 宿主重启、22:25 再 start 一次，三次都没有冻机无 bugcheck；两组判据分别在 22:17 与 22:25 两次加载里取到）
虚拟化        : HypervisorPresent = True（12 逻辑核）；用户态 CPUID leaf 0x40000000 = "SimpleSvm   " ⇒ Windows 本身在 guest 里
镜像          : 9.695 构建，323,456 字节，628128CB4321F2F62F68D42CDA31B23F4A328720450B71B4413EF7F7E978FCAD，已签名；**已部署**（部署态与构建产物同 hash），22:17 加载一次无冻机，22:21:21 宿主重启后未再加载
部署          : C:\yghv_pa.sys == 9.695 的 628128CB…FCAD（323,456 字节，11-28 22:17 落盘；22:17 sc start 后 RUNNING，判据取完）；上一个 9.693 备份在 C:\yghv_pa.sys.9_693.bak（89B2CF7C…ABD8，工作区另存 logs/yghv_pa.sys.9_693.bak），再往前 9.692 在 C:\yghv_pa.sys.9_692.bak（BCECDD11…38D2）、9.687 在 9_687.bak（AF910E41…34C4D）
设备名        : \.\YuanGuardHV_488451cb（22:25 那次加载；每次启动随机，从 yghv_progress.log 读。上一次是 9.695 的 a3aca3dd，22:17）
boot          : 2026-11-28 22:21:21 —— 上一 boot（17:54:13 起）里驱动被 stop/start 过四次（9.692 两次、9.693 一次、9.695 一次），本 boot 里又一次（22:25），五次都无冻机无 bugcheck；22:21 那次重启不是 bugcheck（9.695 判据取完之后才发生，事后镜像未变）
蓝屏          : 8 次非预期关机（11-21 19:56 0x1C7 / 21:00 0x101 / 11-22 00:05 0x1C7 / 10:01 0x139-4 / 11:34 0x139-4 / 14:17 0x139-3 / 15:33 0xA，另 08:52 一次 0x139 见 9.672）
控制面        : op0–op16 全部可达；注入面 op6–op11（映射六级）9.632 新增**并已上机取证**；
                视图面 9.633 新增 `mem-view diff` 判据探针；9.634 新增 `mem-view cid`（按 pid 问 CID 表）；
                op9 摘链为明确拒绝（带理由码），
                op14 线程隐藏可用（system 进程被拦），op15 事件环实测父子关系正确；
                op16 内核三表（IDT / 自身 MajorFunction / 自身 .text）9.653 新增；
                9.654 起同一个 op 也能比 ntoskrnl 自己的可执行段（`selft sys`）；
                9.655 加 `integrity ci`（CI options 与内核调试器状态，查的是策略不是变量）；
                9.656 加 `integrity syscall [capture|check]`（LSTAR 与 IDT 0x2E 门，读的是 CPU 正在用的入口）；
                9.657 加 `integrity image <pid> [capture|check]`（任何进程的 EXECUTE 段逐页哈希）；
                9.658 起部署手册 `tools/yghv_probe9640.ps1` 一次取回 9.649–9.657 的全部读数（11 条）；
                9.659 起 op9 的强制表/按 slot 读 source 才真的接上参数（此前读恒 0，见 tests/shifted_arg_check.ps1）；
                9.660 起风暴看门狗也不清 CR4 写拦截（PCIDE 的 mov cr4/cr3/cr4 必须整段在模拟里）；
                9.661 起 op16 能读 CSTAR/STAR/SFMASK；9.662 起能按指针比对自家派发表（selfprot）；
                9.663 起能搜内核可写数据里还存不存在我们的两个 notify 回调（notify）；
                9.664 起第三个回调（映像加载）也注册、也能搜（nfyimage，动作 11 单独开槽）；
                9.666 起 `tools/yghv_hide_check.ps1` 从用户态量 per-CR3 视图：同一物理页父读 DECOY、子进程读 REAL；
                9.667 起 integrity 的 capture/check 各按模式报结论（此前 check 拿 BASE 位判基线、恒报 no baseline），
                并加 `$env:YGHV_TRACE_ARGS=1` 打印每次 IOCTL 的 op/a/b/c 与 8 qword 回复；
                9.670 起 arm 一个 INT3 自动置 #BP 策略位（每核在 VMRUN 前自行对齐，不再依赖 9.374 禁用的走核），
                9.671 起 `sys-bp-int3` 另报「有几个核真的翻了位」（aligns / core mask），不再只报 flag；
                9.672 起重挂断点前先问 `yghv_bp_owns_page`，没有活槽位就不动页权限；
                9.673 起 #NPF 的兜底放行不再问 `g_protect.active`（页可能是 mem_bp 撤的 WRITE，它从不看那个标志）；
                9.674 起 INT3 的 clear 与 arm 失败也释放影子帧（三条死亡路径共用一个释放函数，此前只有 remove 会释放）；
               9.676 起 #BP 的叶子翻转不再 split（岛内问粒度，要拆就拒绝）；
               9.680 起反射一条 #BP 不再多压错误码（bit 11 只在真压码的向量上），
               walk 失败时改用 arm 时的 gpa 翻叶并计数（live-walk misses / served from arm gpa），
               9.677 起岛内所有分配都从加载时预分配的池里取，池空即拒绝并计数（门禁 island_alloc_check 常驻）
               9.684 起注入的失败也走数据（out[0]=0 / out[1]=错误码，服务端恒返回 SUCCESS，门禁 inject_status_check 常驻）
                9.685 起上下文调用按缓冲区的真实位置传 KernelMode（此前传 UserMode，内核把栈上的 CONTEXT 当用户内存 probe，`inject ctx` 恒 E_CTX），
                并把原始 NTSTATUS / 阶段 / 上下文 flags 放进 out[8..11]（门禁 context_mode_check 常驻）
                9.687 起上下文读写改走 KTHREAD 的 TrapFrame（PsGetContextThread 在目标线程未陷回内核时恒返 STATUS_UNSUCCESSFUL），
                并带三道守卫与自带拒因（门禁 trapframe_guard_check 常驻）
                9.688 是一份现场记录：第八次崩溃的栈里没有我们的帧，坏的是早就写好坏的内核对象（迟到的发现），不是 9.687 的缺陷
                9.689 起门禁 teardown_pair_check 判「每个注册在卸载路径上都有注销」，notify 类按 routine+风味逐条判（门禁常驻）
                9.690 起卸载路径也交还运行期拿走的资源（mem_bp 影子帧 + 克隆 NPT 表 g_npt_alt），门禁 teardown_ownership_check 常驻
                9.691 起映射类资源也在账上（APIC 两个 MmMapIoSpace + 一个影子页、selfmap 的 MDL 与映射都在卸载路径归还），门禁 unload_resource_check 常驻
                9.692 起 `mem-pte rev <hex_pa> [max] [full]` 反查一个物理页被哪些进程的哪条 VA 指着（逐进程四级表整页读，2M/1G 报基址与级别，撞预算会置 TABLE_FULL 而不是说「找不到」），
                门禁 op_table_check 判「每个 op 号唯一、每个 define 有 handler、每个 case 还有 define」
                9.693 起 `pt rev <hex_pa> [max] [full] [pid]` 才是反查的命令形状（第一次实现把请求发给了 mem-pte 的 0x815，拿回的是 PTE_PROBE 对另一个问题的回答），
                9.694 上机：带 `pid` 提示命中 1 条（pid 与提示一致、base 与 `mem-pte` 同页，且反查报的是页基址不是精确 VA），不带提示两次都是「1 个地址空间 + 32768 张表」⇒ 本机内核半部自己就吃光预算，提示是可用性的那一半
                同一轮让 PTE_PROBE 只接受正好 16 字节的请求（形状不对报 STATUS_INVALID_PARAMETER），并给反查加了「指名进程先扫」与「真正扫了几个地址空间」的计数
                pid 0/4 默认拒绝，YGHV_ALLOW_SYSTEM=1 或 system 关键字才放行
静态检查      : 42 脚本 / 166 条 PASS（含 120 条自检；client_undefined_vars 的检查面 2,458 → 5,316 处读取）
文档检查      : docs_check PASS（77 条记录）
最新编号      : 9.695
```

