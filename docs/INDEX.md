# YuanGuardHV 文档索引（v0.4.3）

> **主文档**：[RELEASE_0.4.3.md](RELEASE_0.4.3.md) —— 唯一入口。能力面、架构约束、构建、限制、下一步都在这一份里。
> **当前版本**：v0.4.3（2026-11-14）｜**最新编号**：9.695

---

## 现用文档（根目录 7 份）

| 文档 | 内容 | 什么时候读 |
|---|---|---|
| **[RELEASE_0.4.3.md](RELEASE_0.4.3.md)** | **主文档**：0.4.3 交接（能力面 / 架构 / 构建 / 限制 / 下一步） | 第一次来，或隔了一段时间回来 |
| [QUICKSTART.md](QUICKSTART.md) | 三分钟上手 / 当前状态 / 八个坑 | 要动手改代码之前 |
| [ISSUES.md](ISSUES.md) | **唯一问题清单**（P0–P3 分级 + 版本规划 + 判据纪律） | 想知道「还有什么没做」 |
| [REFERENCE_CRACKERDRV.md](REFERENCE_CRACKERDRV.md) | **外部样本解剖**（CrackerDrv 12,771 行逐条读，可拿 5 条 / 不要拿 6 条） | 想补「我们没有的那几块」之前 |
| [YUANMOD_HANDOFF_CURRENT.md](YUANMOD_HANDOFF_CURRENT.md) | **9.617 起的逐条工程记录**（含项目定位的完整表述） | 想知道「这个项目到底要成为什么」 |
| [PLAN.md](PLAN.md) | **418 条功能路线图**（target.txt 全量逐条标状态 + 分阶段下一步，2026-11-21 定稿） | 想知道「接下来做什么、做到哪了」 |
| [INDEX.md](INDEX.md) | 本文 —— 文档导航 | 找文档 |

**为什么只剩 7 份**：v0.4.3 之前根目录有 8 份、合计 7641 行，其中交接文档一份就 4928 行。第 7 份 PLAN.md 是 operator 明确要求的 418 条路线图，属「不再新开根目录文档」的唯一例外。
读者要找一个事实得先读一份读不完的文件，而这正是「文档写了但没人读」的形状。
0.4.3 把交接压成 913 行，其余全部归档 —— **归档不等于删除**，它们仍是可查的历史。

---

## 归档

| 目录 | 份数 | 内容 |
|---|---|---|
| [archive/v0.4.2/](archive/v0.4.2/) | **5** | v0.4.2 的根目录 5 份文档（交接 / 承接 / Tier 台账 / API 清单 / Guest 结论） |
| [archive/2026-11-08/](archive/2026-11-08/) | **26** | 2026-11-08 那一轮的分析与计划 |
| [archive/design/](archive/design/) | **7** | 内存引擎 Tier 设计计划书 |
| [superpowers/](superpowers/) | **2** | plans / specs 工作稿 |
| [`archive/*.md`](archive/) | **14** | 更早的交接与研究（9.1–9.499 等） |
**查历史编号（9.1–9.616）**：`archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md` 是逐条工程记录，
开头有索引（标题 + 真实行数）。**它是存档，只读不改** —— 里面写的是当时的认知，
修改存档等于伪造历史。

**9.617 起**的记录在根目录 [`YUANMOD_HANDOFF_CURRENT.md`](YUANMOD_HANDOFF_CURRENT.md)
（9.617–9.619 原本写进了存档，已按「存档不动」的规矩搬回该文件）。
`docs_check.ps1` 检查活动记录文件的内部自洽性（索引行数、空记录、索引标题公布的条数、
末尾状态块），并核对 INDEX 与 QUICKSTART 公告的最高编号。

---

## 当前状态（2026-11-21 17:46 实测）

- **版本**：v0.4.3 ｜ **最新编号**：9.695
- **镜像**：bin == 628128cb4321f2f6

  > 9.695：`bin\yuanguard_hv.sys` 换成 **628128CB…FCAD**（323,456 字节，已签名，**已部署**，22:17 上机）—— 反查的顺序就是答案的一半：内核半部从「第一个进程的回合里」搬到所有用户半部之后，两条出口都置 `KERNEL_SKIPPED`（bit 4），客户端在「命中为 0 且内核半部没扫完」时不再打印那句普通的「没有叶项映射这一页」；新门禁 `rev_order_check` 4 条规则 / 8 条自检，判顺序、判三态声明与生产、判置位点、判零不许冒充定论。上机读数（同一镜像）：不带提示 `pt rev 0x2111C5E28 64` → **158 个地址空间**被进入 + `KERNEL_SKIPPED` + `NOT FOUND, AND NOT FINISHED`（9.694 那次是「1 个地址空间」）；带提示 `... 64 0 19332` 命中 1 条（pid 一致、`base` 与 `mem-pte` 的 PA 同页）。22:21:21 宿主重启后 22:25 再加载一次（设备名 `488451cb`）复验：**不带提示也命中 1 条**（`1 hit(s) across 119 address space(s)`，`KERNEL_SKIPPED` 仍置位）—— 9.694 那句「不给提示注定不算完」被改掉了：零不再冒充定论，提示从「能不能」退成「省不省时间」。

  > 9.694 上机读数（同一镜像）：`pt rev 0x104C84E50 64 0 19332` 命中 1 条 —— pid 就是提示的那个进程，`base=0x104C84000` 与 `mem-pte` 给出的 `PA` 同页；反查报的是 4K 叶项的**页基址**，不是调用方那个精确 VA（差页内偏移）。不带提示的两次都是「1 个地址空间 + 32768 张表」：KVA shadow 关闭时内核半部只扫一次，但那一次就把预算吃光 ⇒ 在本机 `hint_pid` 不是优化而是可用性的那一半。raw `0x815` 也复验了两面：16 字节请求照旧能答，32 字节请求 `err=87`（`ERROR_INVALID_PARAMETER`）。
  > 承前 9.693 的 `bin\yuanguard_hv.sys` 是 **323,456 字节**：反查第一次上机拿回的是**另一个设备函数**的答案 —— 客户端把 `rev` 写进了 `mem-pte` 一族（发 `0x815` = `IOCTL_YGHV_PTE_PROBE`），而反查活在 `pt` 一族（`0x83A` = `IOCTL_YGHV_PT`）；PTE_PROBE 把请求第一个 dword 读成 pid、把 `va` 字段读成目标 VA，回显被客户端读成「1757184 个进程 / 11960660896 张表」。三处修：命令搬到 `pt rev <hex_pa> [max] [full] [pid]`；PTE_PROBE 入口从 `in_len >=` 改成 `!=` 即拒（形状不对要报错，不能用别人的字段答自己的问题）；反查加 `hint_pid`（指名进程先扫）与「真正进去扫了几个地址空间」的计数（撞表预算时「没找到」与「没扫完」必须是两个结论）。
  > 承前 9.692 的 `bin\yuanguard_hv.sys` 是 **323,456 字节**：`mem-pte rev <hex_pa> [max] [full]` 反查一个物理帧被哪些进程的哪条 VA 指着 —— 逐进程取 CR3、四级表整页读（不是逐项走 `yghv_pte_read_entry`），4K 精确比较、2M/1G 按区间并报基址与级别；两处预算（32768 张表 / 调用方给的 `max`）撞满时置 `TABLE_FULL`/`HIT_FULL` —— 在反查里「没找到」与「还没找完」是相反的结论；默认内核半部只扫一次（本机 KVA shadow 关闭时所有进程共享同一批表），`full` 才逐进程重扫。新门禁 `op_table_check` 双向判 op 表：op 号在同族内唯一、每个 define 被驱动源码引用、每个 case 标签还有 define（9.643 把 inject write 移出 switch，按 case 判会误报三处）。
  > 承前 9.691 的 `bin\yuanguard_hv.sys` 是 **320,384 字节**：映射类资源也进账 —— APIC 的两个 `MmMapIoSpace`（真页与 TPR 页）、一个 `MmAllocateContiguousMemory` 影子页，以及 `mem_selfmap` 的 MDL 与映射，全部在卸载路径归还（顺序在 `npt_cleanup(&g_npt)` 之后：叶子先消失，影子页才能释放）；两个记录页 `g_ut_page` / `g_svp_rec_page` 用 `YGHV-UNLOAD-KEEP` 显式声明保留。新门禁 `unload_resource_check` 逐函数判「存进模块级变量的分配必须有闭包内可达的释放」（拼成一个大字符串会让别人的释放替它作证，第一版就是这样假绿的）。承前 9.689：`teardown_pair_check` 判「每个注册在卸载路径上都有注销」，notify 类按 routine+风味逐条判。
  > 9.686 起 Early Bird 的 [early] 判据要看到线程站在 APC 例程上才算过（入队成功只是前提），判据不再由上一阶段的失败连带取消；`bin\yuanguard_hv.sys` 是 **9.685 起上下文调用按缓冲区的真实位置传 KernelMode —— `PsGetContextThread` 的第三参数说的是 CONTEXT 住哪，传 UserMode 时内核把栈上的结构当用户内存 probe，`inject ctx` 因此恒报 E_CTX 且 rip/rsp 全 0，原始 NTSTATUS 与阶段现在放进 out[8..11]；9.684 起注入的失败不再被状态码吃掉 —— `return STATUS_UNSUCCESSFUL` 会让 IOCTL 层把回复长度置 0（METHOD_BUFFERED 长度为 0 就一个字节都不拷回），`out[1]` 里刚写的错误码连同失败一起消失，用户态看到的「8 个 0」和「驱动没收到请求」完全同形（`inject ctx` 实测四次 `ret=0 out 全 0`）；现在整个 `hv/yghv_inject.c` 的结论都走 `out[0]/out[1]`、状态恒 SUCCESS，只有请求本身坏了才返回失败，新门禁 `inject_status_check` 对 9.684 之前的源码实测报 14 处；9.683 构建**（319,360 字节，已签名；一次被拒的分裂现在带原因码 —— `yghv_view_add_ex` 在视图没起来时自己调 `yghv_view_init` 并计 `lazy_init`，每个「不」回 0..7（`not_ready/bad_arg/irql/foreign/full/main_fail/alt_fail`），VIEW op 2 回 `installed/reason/ready/alt`，客户端与 `hide_check` 都打印它，新门禁 `view_reason_check` 保证「头文件定义、驱动能产生、客户端有文字」三方对齐（此前 `yghv_view_add` 首句 `if (!yghv_view_ready()) return 0;` 在计数之前，`view` 段就是这样「一个字都不说」地失败的；9.666 那次能过只因同 boot 里先跑过 `vprobe setup`）；`sys-bp-int3` 的读分支现在也答对齐计数器（`applied: N core-flip(s)`，`int3` PASS 条件不再恒假），`inject alloc` 接受 `0x` 前缀的十六进制参数（不再抛 `Parse`）；反射一条 `#BP` 时不再多压一个错误码 —— `EventInj` 原来带 `bit11`（error code valid）并塞了错误码 3，而 `#BP` 架构上不压错误码，guest 因此多压 8 字节、`RtlDispatchException` 读到坏帧，11:34 那次 `0x139` 的 `<stage>=8` 就是走到这条反射分支（新门禁 `eventinj_encoding_check` 常驻这条规则：带 `bit11` 的写入必须配一个真压错误码的向量）；同一条还让 `#BP` 的 GPA 翻译在 live walk 失败时回落到 arm 时记下的地址并分别计数（`live-walk misses` / `served from arm gpa` / `last arm gpa`，`mem-bp` 诊断从 22 槽扩到 25 槽）；9.679 修掉补页自己的并发（`InterlockedCompareExchange` 一把 busy 闸，撞上就跳过并计 `refill skips`）；承前 9.678：页表池不再只出不进：加载时预分配 512 页，低于 64 页水位时由 IOCTL 入口在 PASSIVE 补满（`npt_reserve_topup`，唯一调用点 `yghv_control_dispatch_ioctl`），补页函数自己不判上下文，`island_alloc_check` 实测「82 个分配站点里 0 个在岛内」，卸载时打印补页次数与失败次数；岛内分配这件事从「每个调用点自己小心」变成原语级规则：512 个页表页在加载时一次分配好，岛内 split 只从池里取、池空即拒绝并计数（`npt_split_4k_safe` / `npt_reserve_take`），因为判上下文这条路是错的 —— 第一版按 APCs-disabled 判，`irql_contract_check` 直接点名「岛内这个判据恒为真，分不清没事可做和做不了」，那条记录在 9.677；同一轮新增门禁 `island_alloc_check`（岛内不许出现 12 个分配 API，豁免是边级带标记），对旧树实测报 11 处，现在报 0 站点/123 岛函数。承前：9.676 起 #BP 的叶子翻转不再 split（INT3 断点的三条死亡路径（`remove` / `clear_mode` / arm 里补丁写失败）现在共用一个 `yghv_bp_release_shadow`：把叶项指回原帧、交还视图归属名额、释放影子帧，此前只有 `remove` 会释放而 clear 与 arm 失败都漏，漏满 24 个名额后 arm 恒返 -10；`#NPF` 的兜底放行改走 `yghv_protect_heal_page_bare`，不再被 `g_protect.active` 挡掉（页可能是 mem_bp 撤的 WRITE，它从不看那个标志）；含 `mem-bp` 拆除路径的归属闸（`yghv_bp_owns_page`）：重挂断点前先问这一页还有没有活槽位，没有就不动页权限 —— 2026-11-22 08:52 那次 0x139 的形状正是 `mem-bp clear 1` 之后一次单步残留标记把没有人认领的页改成只读；`sys-bp-int3` 现在报告「有几个核真的翻转了 VMCB 的 #BP 位」（aligns 与 64 位 core mask，写在翻位那三行里，所以不可能是假绿）；含 `mem-view` 侧两处修复：arm 一个 INT3 现在会自动置 #BP 策略位（每核在自己 VMRUN 前对齐，不再依赖 9.374 禁用的走核 `apply_all`），影子切换被拒时有原因码；含 `mem-view integrity nfyimage`：映像加载回调（`PsSetLoadImageNotifyRoutine`）也注册、也能被同一个值搜索在内核可写数据里找到（动作 11 单独开槽，不动 `notify` 已公布的 8 槽布局），判据与 `notify` 一致 —— 命中归零才是结论；含 `mem-view integrity notify`：在 ntoskrnl 的可写非执行段里按 4 KB 页搜我们的两个 notify 回调地址（数组符号不存在，`PsSetCreateProcessNotifyRoutineEx` 存低位置 1 的地址、线程那条存裸指针，比较前 `& ~1`），**命中数归零就是「注册被摘掉」的形状**，命中 >0 只算「仍被内核数据引用」，扫描上限 4096 页并单独报 `NFY_PARTIAL`；含 `mem-view integrity selfprot [capture|check]`：把 `MajorFunction` 每个槽的**指针**记下来再比对（不是哈希也不是「在镜像内」——钩子可以就在我们自己镜像里），另查 `DriverUnload` 与设备对象的回指；含 `mem-view integrity sysmsr [capture|check]`：从 `IA32_CSTAR` 读 32 位兼容入口、`IA32_STAR` 读 SYSCALL 载入的选择子对、`IA32_SFMASK` 读入口强制清掉的标志位，判据分两类 —— CSTAR 地址与前 32 字节与基线比（实测）、kernel CS 是否 `0x10` 与 SFMASK 是否同时清 IF/DF/AC（documented 值）；含 `mem-view integrity image <pid> [capture|check]`：对任何进程的 EXECUTE 段按 4 KB 页逐页读并用 FNV-1a 存基线或比对，比对前先问 pid + image base + SizeOfImage 是否与基线一致（不一致就报「基线属于别的进程」，不打无意义的差异），读失败报「一处都没比」而不是「没变」；含 `mem-view integrity syscall [capture|check]`：从 `IA32_LSTAR` 读 CPU 此刻真正跳转的系统调用入口，判它是否在镜像内、头 32 字节 FNV 与基线是否一致、以及 IDT 0x2E 门的归属；含 `mem-view integrity ci`：查 code-integrity options（`ZwQuerySystemInformation` 类 103）与内核调试器状态（`KUSER_SHARED_DATA+0x2A`，读不到记 0xFF 而不是"关"）；含内核自身可执行段比对 `mem-view integrity selft sys`：按加载器链表的 BaseDllName 找 ntoskrnl.exe、采 2048 页 FNV-1a 基线，并且先问「基线是不是这个镜像的」（换了镜像报 `[0]=3`，而不是打印一个无意义的差异）；含 P0 反蓝屏加固 + exit 风暴看门狗默认关闭（CPUID/MSR/VMMCALL/IRET/CR3 写/#BP 六个机制位只记录不清位）+ 强制表判据：帧归属白名单 /
  > 观察者绑 pid / decoy 帧改连续内存 / exit 风暴看门狗 + 注入面 12–14 三条线程原语 ctx/hijack/early：冻结进程、改 RIP、回读校验、Early Bird APC）。**部署态**：`C:\yghv_pa.sys` = 9.680 的
  > `6781b1a7…2ca8`（318,336 字节），13:13 上机、整机存活，INT3 形态第一次成立（`int3 hits=14 leaf_flips=1 refusals=0`，
  > 环里有真实的 `#14 INT3 X cpl=3` 记录）；`yghvpa` 现为 RUNNING，设备 `\\.\YuanGuardHV_cbbb0313`。9.664 / 9.669 / 9.671 / 9.674 / 9.679 曾上机取证，
  > **9.676 / 9.677 / 9.678 / 9.680 中前三者未部署；9.680 已于 13:13 上机**，因此「INT3 段不再崩」这条判据还没有读数。9.632 的注入深度 op6–op11：
  > Section 映射 / Manual Map / 重定位 / IAT / TLS / DllMain）。**那一次是最后一次真机取证**：当时的
  > `C:\yghv_pa.sys` 与 bin 逐字节相同、`yghvpa` RUNNING、HypervisorPresent = True。六条里四条拿到正面
  > 证据、两条结论需更正，实况见 [YUANMOD_HANDOFF_CURRENT.md](YUANMOD_HANDOFF_CURRENT.md) 的 9.632。
  > 发布用镜像是 **v0.4.3 tag 的** `f3b88948`（从 tag `bc2b417` 重新构建），见
  > [RELEASE_0.4.3.md](RELEASE_0.4.3.md)。
- **测试**：41 源级检查器 / 157 PASS / 112 自检（两个 docs 门只判门、不计入条数）
- **文档**：77 条记录（9.617–9.695）
- **能力面**：16 项清单全部实现 + 9 个超越功能；`op0`–`op16` 全部可达。`op9` 进程摘链为
  **明确拒绝（带理由码）**；`op14` 线程隐藏可用（system 进程被拦）；`op15` 进程事件环为新增；`op16` 内核三表核查（IDT / 自身 MajorFunction / 自身 .text）9.653 新增，9.654 起同一 op 也能比 ntoskrnl 自己的可执行段，9.655 起 `integrity ci` 报 CI options 与内核调试器状态，9.656 起 `integrity syscall` 读 CPU 正在用的系统调用入口，9.657 起 `integrity image <pid>` 哈希任何进程的可执行页，并修掉 op16 第二个参数从来没被读到过的错位（`baseline sys` 此前一直采的是我们自己的 .text），9.661 起 `integrity sysmsr` 读 32 位兼容入口与 SYSCALL 依赖的两个 MSR，9.662 起 `integrity selfprot` 按指针比对自家派发表，9.663 起 `integrity notify` 搜内核可写数据里还存不存在我们的两个 notify 回调，9.664 起 `integrity nfyimage` 对第三个（映像加载）做同样的事
- **上机状态**：**已上机**（2026-11-14 首次；2026-11-15 16:14 部署 9.631 镜像实测）：
  12 核虚拟化、3h 零蓝屏、5h51m 挂机、卸载 `invmrun=0x0`；op15 事件环、op4 FORCE、
  op2 保护字节闸门三项已于 11-15 实测。9.632 的注入深度六条**代码已落盘并构建通过，尚未上机**。
  逐 op 结果见 RELEASE 五·五；剩余缺口见 [ISSUES.md](ISSUES.md)

---

## 维护约定

1. **主文档只有一份**：`RELEASE_0.4.3.md`。写新内容先进它，不再新开根目录文档（`PLAN.md` 是 operator 明确要求的路线图，唯一例外）。
2. **问题只记一处**：`ISSUES.md` 是唯一问题清单，其他地方提到问题只链接过去。
3. **版本号**：只递增 PATCH（0.4.x），跨 MINOR 需 operator 确认。
4. **写数字前先量**：所有计数必须能被 `docs_check.ps1` 机械验证。
5. **归档不删除**：旧文档移进 `archive/<版本>/`，保持可查。
6. **每个检查器都必须能失败**：新增检查器必须配自检并植入真实缺陷。
