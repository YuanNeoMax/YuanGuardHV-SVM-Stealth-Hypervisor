# 问题清单与解决规划（2026-11-08 盘点｜2026-11-15 按 9.608 实测重判）

> 触发：operator 要求「重新审视之前的问题清单，规划解决」，
> 并规定**下一版是 0.4.1，未经要求不跨大版本**。
>
> 本文是**唯一的问题清单**。以前的清单散在 `TIER_LEDGER.md`（Tier 完成度）、
> `RESUME_PROMPT.md` §8（剩余工作）、`README.md`（已知限制）三处，
> 且互相有冲突。**以本文为准**，那三处保留为历史视角。

---

## 零、先修掉的一个文档缺陷（本次已做）

`WINDOWS_AS_GUEST_FINDINGS.md` 第五节在 9.573–9.576 之后**自相矛盾**：

| 位置 | 说的是 | 事实 |
|---|---|---|
| 一句话结论 | 「无法在运行时干净停止，因此编译期封禁」 | 已打通，且是默认 |
| 5.6 | 「不要把默认 CoreCount 改成 12」「RealGuestMode 仍是 opt-in」 | 9.577 已把两者都改成默认 |
| 5.0–5.4 | 9.572 的「此路已封」 | 被 9.573 用另一条修法解决 |
| 第七节 | 「解除封禁的方法：删除那个 `return 0`」 | **代码里已经没有那行了** |

**同一份文档同时写着「封禁」和「已打通」，而且教人去删一个不存在的语句。**
这比没有文档更危险 —— 下一个会话会照第七节操作，然后发现对不上。

处置：编号归一（5.1–5.8 无重复），把 9.569–9.572 与 9.567 的旧计划降为
「历史」小节并保留教训，重写一句话结论与第七节。

---

## 一、真正还开着的（按优先级）

### P0 — 会直接导致误用或误判

| # | 项 | 现状 | 风险 | 建议 |
|---|---|---|---|---|
| **P0-1** | **Tier 6.1 启动期控制验收** | 实现存在，从未验 | 台账唯一悬空项。验收要重启，**窗口不可回滚** | 单独一轮、要 operator 在场。**不建议放进 0.4.1** |
| ~~**P0-2**~~ | ~~`RealGuestMode` 语义反转的下游影响~~ | ✅ **9.578 已做**：决定做出时写两行日志（含原始注册表值）；三种场景实测 | — | — |
| **P0-3** | **三次非预期关机：两次 `0x1C7`（内存压缩 chunk 缓冲 hash 不符）+ 一次 `0x101`（CPU0 关中断自旋）** | 9.637 已把三条「能改到别人页」的路径堵上：① `mem_view` 的 decoy 帧改为**必须本驱动登记**（`own_frame`/`is_owned`，24 槽），`mem-view split` 的用户态用法因此收紧，需先 `own` 或 `allow 1`；② 观察者槽位绑 pid，进程退出由 notify 摘除，pick 跳过 dead 槽（9.636 实测 `to_alt` 对已退出进程涨到 2400）；③ `mem_bp` 影子帧改 `MmAllocateContiguousMemory` 且**释放前先把 NPT 叶还原 identity**（原顺序是反的，活跃叶指向已释放池页正是 0x1C7 的形态）。另加 exit 风暴看门狗：同核同 `(ExitCode,RIP)` 连击 200000 次清掉该核对应拦截位。**9.638 修的是这个看门狗自己**：9.637 部署后两次 `sc start` 都在 `s206b entry rc=0` 后一秒内整机冻死（2/2，无 bugcheck、无新 dump），而 9.637 在 #VMEXIT 热路径上只加了这一样东西，且原表把 `CPUID`/`MSR_PROT`/`VMMCALL`/`IRET` 与性能位并列、无豁免 —— 清掉 `VMMCALL` 就是 guest stub 再也回不来（形态与「没有 dump」完全一致）。9.638 起看门狗**默认关闭**（`armed=0` 时首行直接返回），四个机制依赖位标 `essential` 只计数不清位，`CR3` 写 exit 同样不清；9.640 又把异常向量的 `#BP`（`bit 3`）补进同一类 —— 那是 mem_bp 的 INT3 策略位，被清掉就是断点的 `0xCC` 留在镜像里没人接管。 | 9.638 起共九份已构建（最新 9.653 / 302,976 字节 / `8a3567e8…`），**全部未部署、未上机**。未证：① 9.637 的挂死没有 dump 栈，死因是「唯一新增热路径改动 + 表内容 + 无 dump 形态」的推断链，`essential_storms` 是否真的非零只能在 9.638 上 arm 之后测；② 探针读数没有变好（pick 的输入仍是过期 CR3，属 P0 ① 的未答问题），9.638 只加了量它的 `mem-view vprobe source`；③ `to_alt` 对已退出进程仍会匹配的问题（9.636 实测 2400）9.637 已在代码里堵上（`vprobe obs-on` 改 `yghv_view_add_observer_pid` + 过期 CR3 刷新），但同样**没有上机**验证。 | 部署后**第一件事是 `mem-view vprobe abtest force`**（9.639 新判据）：`[ok] forced run` + `[ok] honoured` + `[ok] s2 DECOY` 三条同时成立 ⇒ 表切换与可见性都没问题，271 卡住的只是 pick 的输入；只有 `honoured` 而 s2 仍是 REAL ⇒ 换表这件事本身对 guest 不可见，pick 修好也没用。然后跑 `mem-view storm`（`armed=0`、`essential_storms` 记到非零也算正常）、`mem-view observers`（应全空）、`mem-view vprobe setup` 再 `vprobe source 0`（判定 pick 的输入是不是过期值），最后 `storm-arm on` 单独一轮观察 `last_disarmed` 是否出现 `2`；确认不冻机后再压长短混合负载看 0x1C7 是否复现。同一轮部署顺手取 9.653 的内核三表：`mem-view integrity status`（bit3/bit4 为 0 只表示没跑过，不是干净）→ `baseline`（先存基线）→ `selft`（现在应一致；故意改一次再比才证明它真在看）→ `idt`（`nonimage` 应为 0 或只落在已知的 KPTI trampoline）→ `major 0`（分页翻到续抓点为 0，任一槽 `nonimage` 即被改过）。9.654 再加一条：`mem-view integrity baseline sys`（采 ntoskrnl.exe 的可执行段）→ `selft sys`（应一致；若报 `[0]=3` 说明基线不是当前内核镜像的，重采即可），这一对才回答「补掉 ntoskrnl 内部字节的 inline hook 看不看得见」—— 9.653 的三表只判地址归属，字节被改它照样通过；9.655 再加一条（这条不是反蓝屏，是同一次部署顺手取回的判据）：`mem-view integrity ci` 报 `ZwQuerySystemInformation(103)` 的 options 与 `KUSER_SHARED_DATA+0x2A` 的内核调试器字节 —— `out[0]=1` 才表示查到了，`[6]=1` 表示共享页读不到（那不等于「调试器关」），这两条决定上面所有「谁改过内核」的判据在这台机器上有没有意义；9.656 再加一条：`mem-view integrity syscall`（先 `capture` 再 `check`）—— 它读的是 CPU 此刻真正跳的系统调用入口（`IA32_LSTAR`），所以哪怕 IDT 三表全绿，这一条仍可能报出「入口被改」；`SC_LSTARMOVED` 出现时哈希比对不作数，要重新 capture 9.657 再补一条，并且**顺带修掉 op16 第二个参数从来没被读到过**（`baseline sys` / `syscall capture` 此前静默按 SELF / 只报执行，因为 dispatch 的 `a` 才是客户端动作名之后的第一个参数）：部署后用新镜像复验一次 `baseline sys` → `selft sys`；目标进程页用 `integrity image <pid> capture` → `check`（先改一次目标页再比，才证明它真在看；`bit 8` 出现表示只哈希了前 192 页）。9.659 又抓到**同一族的第三例**：op9 的 `vprobe force alt` / `abtest force` / `source <n>` 读的也是恒 0 的那个参数（`force alt` 实际执行的是 release，`abtest force` 跑的是未强制序列），已在 `hv/yghv_vprobe.c` 改成读调用方第一个参数，并加 `tests/shifted_arg_check.ps1` 门禁（按 `(uint32_t)a` 形态调用的派发器必须在函数体里写 ARGUMENT MAPPING）。**旧镜像（部署中的 3cabfea7 / 9.637）上 `abtest force` 这条判据不成立**，必须用 9.659 之后的镜像才叫真绕过 pick。9.660 再把风暴看门狗的 CR 分支补全：prepare arm 的是 `0x0018`（CR3 **和** CR4），而 9.638 只豁免了 CR3 —— CR4 位被清掉就是 `KiSwapContext` 的 `mov cr4 / mov cr3 / mov cr4` 一半在硬件、一半在模拟（同 9.637 的形态）；现在两者都只记录不清位，`tests/intercept_clear_check.ps1` 的守卫清单也从四条扩到五条。9.661 再补 32 位那条路径：`integrity sysmsr capture/check` 读 `IA32_CSTAR`（只对 32 位调用者生效的入口，64 位检查看不见它）与 SYSCALL 依赖的 `IA32_STAR` / `IA32_SFMASK`；判据分两类写清 —— 与基线比是实测，kernel CS `0x10` 与 SFMASK 清 IF/DF/AC 是 documented 值。9.662 补自保护：`integrity selfprot capture/check` 按指针相等比对自家 `MajorFunction` 全表 + `DriverUnload` + 设备对象回指 —— 「在镜像内」这条判据看不见「钩子就在我们自己镜像里」，指针相等看得见；另标 handler 不被任何镜像认领的那一支。  9.663 起 op16 另有一条 `integrity notify`：在 ntoskrnl 可写数据里搜我们的两个 notify 回调地址（没有数组符号可用），命中数归零就是「注册被摘掉」的形状 —— 这条与反蓝屏无关，是防改动面的判据，部署后顺手一起读。 ；9.664 起多一条 `mem-view integrity nfyimage`（映像加载回调专属，命中归零=注册被摘） ；9.670 起 mem-bp 的 INT3 形态不再是空操作：arm 会自动置 `#BP` 策略位（每核在自己 VMRUN 前对齐，绕开 9.374 禁用的走核 `apply_all`），影子切换被拒时给出原因码（1=gpa 0 / 2=无槽 / 3=无影子帧 / 4=split 拒 / 5=map 拒）。两轮实测（9.665 / 9.669）INT3 都 FAIL 且 `refusals=0` —— 那是「#BP 没到」的形状，与反蓝屏无关  9.671 部署后又多一次 `0x139`（2026-11-22 08:52:51，`nt!KiFastFailDispatch`，PROCESS `powershell.exe`，栈里没有 yghv 帧、`.ecxr` 拿不到异常上下文）：发生在 `mem-bp clear 1` 当刻，同轮 NPF 段读数全 PASS（13 次命中全在 `gpa=0x151BD6000`，cpl=3）。9.672 修掉其中可静态证明的一块 —— #DB 的重挂路径原本不问归属就给 `GuestPaOfGhcb` 指的页撤 WRITE，而那个标记由消费它的 #DB 清零、不由拆除方清零，于是 clear 之后残留标记能替一个已无人认领的页撤权限（guest 以为可写、NPT 不可写、无槽位匹配 ⇒ 通用路径）。现在重挂前先问 `yghv_bp_owns_page`；这一条不声称修掉 0x139，只声称移除了一个可证的错误所有权行为。9.672 已构建（315,776 字节 / `a369d5ad…`，与 9.671 同尺寸、内容不同）。9.673 接着修下游：`NONE + write` 的兜底放行原本走 `yghv_protect_reopen_page_bare()`，它的首行 `if (!g_protect.active) return;` 让这次 heal 在 quiesce 窗口里变成空操作（页可能是 mem_bp 撤的 WRITE，而 mem_bp 从不看这个标志）⇒ guest 重试 store → 再 #NPF → 循环，形态是「一颗核在 GIF=0 里转、别的核饿死」（与 21:00 那次 `0x101` 同族），不是带栈的 bugcheck；现改走 `yghv_protect_heal_page_bare()`（唯一前置 `g_npt.pml4_pa`），并加门禁 `tests/heal_path_check.ps1`。9.673 已构建（315,776 字节 / `f961b138…`）。9.674 再把 INT3 的影子帧释放收口：`clear_mode` 与 arm 里补丁写失败这两条死亡路径原本既不还原叶项、也不交还视图归属名额、也不释放影子帧（只有 `remove` 会），而归属表上限 24 —— 漏满之后所有 INT3 arm 恒返 -10，被测功能自己变成坏功能（探针已漏 2 个名额）；现在三条路径共用一个 `yghv_bp_release_shadow`，并加门禁 `tests/shadow_release_check.ps1`（对改动前的 `mem_bp.c` 实测 6 个 FAIL）。9.674 已构建（315,776 字节 / `c899ec01…`），未部署。 9.676 追加：第三次 0x139 的真因在 INT3 的岛内 split —— `yghv_bp_shadow_switch` 第一步 `npt_split_2mb_to_4kb` 在页仍是 2MB 身份映射时会 `MmAllocateContiguousMemory`（DISPATCH/GIF=0 下分配），dump 读数吻合（slot0 `mode=2`、`hits=1`、`shadow_switches=0`、槽位与影子帧都没清）；修法为 arm 时预拆 + 岛内只问 `npt_page_is_large` 并拒绝 + 岛内阶段面包屑，镜像 316,288 字节 / `9b8a8736…`。9.677 把同一类分配从「一个调用点」变成原语规则：512 页预分配池（`npt_reserve_init` / `npt_reserve_take`），岛内 split 只取不分配、池空即拒绝并计数（第一版按 APCs-disabled 判上下文被 `irql_contract_check` 否掉，岛内该判据恒真）；新增门禁 `tests/island_alloc_check.ps1`（旧树 11 处 → 现 0 站点 / 123 岛函数）。镜像 317,824 字节 / `370f2e37…`。9.678 给池加了唯一回程：`npt_reserve_topup`（低水位 64）只在 IOCTL 入口（PASSIVE）补页，自己不判上下文，`island_alloc_check` 实测 82 个分配站点 0 个在岛内，卸载打印补页/失败计数；9.679 再把补页自己串行化（两个 IOCTL 同时进来会填同一批槽：覆盖即泄漏、重复计数即空槽 ⇒ split 随机被拒，而池看着是满的），加 busy 闸并计 `refill skips`。镜像 317,824 字节 / `b4698a1b…`，未部署，与 9.676/9.677/9.678 一起等一次部署（判据里还要看 `npt: reserve refills` 是否真的大于 0）。  **9.680（第四次 11:34 的真因）**：`MEMORY.DMP` 读回 `g_bp_island_stage = 8` ⇒ 走到「反射 `#BP` 给 guest」那一支，`EventInj` 带着 `bit11`（error code valid）与错误码 3，而 `#BP` 不压错误码 ⇒ guest 多压 8 字节 ⇒ `RtlDispatchException` 读坏帧 ⇒ `0x139` 子码 4。已改成不带 `bit11` 并加门禁 `eventinj_encoding_check`（11 处 `EventInj` 写入全合规），`#BP` 的 GPA 翻译同时加了 arm-gpa 回落与三个计数器（`mem-bp` 诊断第 23–25 槽）。镜像 318,336 字节 / `6781b1a7…`，未部署。  **9.681 起部署后第一件事改成跑 `tools/yghv_evidence.ps1`**（一次把 view/inject/membp 三段取完，每步都把 `C:\Windows\yghv_progress.log` 复制到 `D:\yuanguard\logs\evidence_<时间戳>/`，危险的 mem-bp INT3 腿排最后）。  9.682 起，部署那一次的输出不必再猜：`tools/yghv_evidence.ps1` 每步前写 `START`、后写 `END` 并附最新 minidump 指纹，`-Report <目录>` 只读回放并指名未闭合的那一步（退出码 2，附该步日志最后八行） 9.680 的部署（operator 已同意）第一次让 INT3 形态成立：`int3 hits=14 leaf_flips=1 refusals=0 why=0`，环里有真实 `#14 INT3 X cpl=3` 记录，整机存活。剩余是客户端假阴性：`yghv_probe_membp.ps1:296` 要 `$aligns -ge 1` 而 `applied:` 行只在写分支打印（探针两次都走读）；`inject alloc` 把十六进制参数交给 `[uint32]::Parse` 直接抛。9.683 把这两条读取面修掉，并定住 `view` 段失败的原因：`yghv_view_add` 首句 `if (!yghv_view_ready()) return 0;` 在计数之前，而 `g_view_up` 只有 VIEW op 0 会置 —— 本轮无人发 op 0（`hide_check` 不初始化、客户端 op 2 无打印），9.666 能过只因同 boot 里先跑过 `vprobe setup`。修法：`yghv_view_add_ex` 未就绪时自调 `yghv_view_init` 并计 `lazy_init`，每个「不」回 0..7 原因码，op 2 回 `installed/reason/ready/alt`，客户端与 `hide_check` 都打印，新增 `tests/view_reason_check.ps1` 守三方契约。9.683 已构建（318,848 字节 / `5e43b65e…`），**未部署** **9.684**：注入的失败过去被状态码吃掉（`STATUS_UNSUCCESSFUL` ⇒ IOCTL 层把回复长度置 0 ⇒ METHOD_BUFFERED 一个字节都不拷回，`out[1]` 的错误码随之消失；`inject ctx` 实测四次 `ret=0 out 全 0`，与「没收到请求」同形）。现在 `hv/yghv_inject.c` 的结论一律走 `out[0]/out[1]`、状态恒 SUCCESS，只有请求本身坏了才失败；门禁 `inject_status_check` 生效（对 9.684 之前源码报 14 处）。9.683 上机读数：干净 boot 上视图自举 `lazy_init=1`、`hide_check -Stage both` 三条全过、INT3 二次成立 `hits=15 leaf_flips=1`、`inject write` 64 字节含前 24 字节全等。 **9.685 定住 `inject ctx` 的 E_CTX**：9.684 部署后第一次真机读数 `NO (22 = E_CTX) rip=0x0 rsp=0x0 bits=0x1` —— 冻结位已置（`PsSuspendProcess` 成功），失败发生在上下文调用里且一次都没读到。`PsGetContextThread` / `PsSetContextThread` 的第三参数是 **PreviousMode**（说的是 CONTEXT 缓冲区住哪），而这个 CONTEXT 在内核栈上，传 `UserMode` 等于让内核把一个内核地址当用户内存去 probe ⇒ 调用必然失败。改成 `KernelMode`，并把原始 NTSTATUS / 阶段（1 读 / 2 写 / 3 回读 / 4 Suspend）/ 两个 CONTEXT flags 放进 `out[8..11]`，新门禁 `tests/context_mode_check.ps1` 常驻。另记 14:17 第五次非预期关机（`0x139/3`，dxgmms2 的 VAD 链表，PROCESS `csrss.exe`）：dump 里 `g_view_hot` / `g_bp_region` / `g_bp_island_stage` 全空、`npt_reserve` 一页未取 ⇒ 归因保留，不许当成已定因。9.686 把 Early Bird 的判据从「队列收下了」改成「线程站在那里」：`[early]` 现在要看到线程停在 jmp-$ 例程上，且 jmp-$ 例程与 `$loopVa` 的赋值从 hijack 分支里提出来（判据不再被上一阶段的失败连带取消）；脚本只在 `-NoStart` 下跑过。 9.687：`inject ctx` 的 `PsGetContextThread` 对 notepad 19/19 线程、freeze/nofreeze 两模式全返 `0xC0000001`（stage=1），定因是它内部排队内核 APC 抓 trap frame；9.687 改直接读写 `KTHREAD::TrapFrame`（偏移 0x090，三道守卫，bits 16/32/64 与 `inject stats` 报拒因），部署后先看 `[ctx]` 是否给出真实 rip，再看 hijack/early。 9.687 起 `inject ctx` 的失败原因换掉了（不是参数错，是 `PsGetContextThread` 抓不到 TrapFrame），上下文读写改走 `KTHREAD::TrapFrame`；9.688 起第八次非预期关机（`0xA`，`NtTerminateProcess` 清扫句柄表时碰上锁字段为空的内核对象）记成「迟到的发现」—— 栈里无我方帧、9.687 的注入代码一次都没执行，与第三次 `0x1C7` 同形：破坏在早、发现在晚。八次里两次迟到的发现 ⇒ 「载着的 hypervisor 会让任意内核内存变坏」这条事实优先于任何单次签名；要分开「卸载收尾」与「hypervisor 在跑」只需一次干净启动（当前 boot 里驱动从未加载）再 `sc start` 一次，每次都要 operator 明确同意。 9.689 加了门禁 `teardown_pair_check`（注册与注销成对，notify 按 routine+风味逐条判），8 个自检 + 1 个「两处注册只注销一处」用例；实测 13 处注册 site 全配对，副本树删注销即红 ⇒ 下一次「回调漏注销」在构建期就能看见，不用等第九次关机。 **9.690**：9.689 只判注册/注销配对，运行期拿走的资源仍无人交还 —— `hv/mem_bp.c` 的影子帧每轮 unloading 留一个（归属表 24 满后 arm 恒返 -10）、`g_npt_alt` 克隆表整张逐轮泄漏。已加 `yghv_bp_unload` / `yghv_protect_alt_cleanup`（只在 `inside == 0` 的卸载分支调用）与门禁 `teardown_ownership_check.ps1`（逐文件 + 逐表名，副本树删调用即红）。未上机执行过卸载路径。 **9.691**：映射类资源也没人还给内核 —— `g_v98_apic_shadow_va`（连续页）、`g_v98_real_apic_va` / `g_v96_apic_tpr_va`（`MmMapIoSpace`）、`mem_selfmap` 的 `g_window_mdl` / `g_window_locked` 全树只在 IOCTL 停止分支释放，DriverUnload 不调。已加 `yghv_v98_apic_teardown()` 与 `yghv_selfmap_stop()` 到卸载的 `inside == 0` 分支（在 `npt_cleanup(&g_npt)` 之后），两个记录页用 `YGHV-UNLOAD-KEEP` 保留；门禁 `unload_resource_check.ps1` 逐函数判五个家族，对 HEAD 旧树实测 7 FAIL。未上机。 9.692 把「这个物理帧被谁的哪条 VA 指着」做成功能（`mem-pte rev`），因为 271 剩下的两条候选与每次 `0x1C7` 判读都要先问它；门禁 `op_table_check.ps1` 双向判 op 表（op 号唯一 / define 有 handler / case 有 define），对重复号与幽灵 case 各实测红一次。套件 41 脚本 / 157 PASS / 112 自检；镜像 323,456 字节 / `bcecdd11…`（未部署）。 9.693：反查第一次上机拿回的是另一个设备函数的答案（命令落在 `mem-pte` 的 `0x815` 上，反查活在 `pt` 的 `0x83a` 上）⇒ 命令搬族 + PTE_PROBE 入口严格长度 + 反查加 `hint_pid`/「真正扫了几个」计数；镜像 323,456 字节 `89b2cf7c…` 已部署（11-28 20:53，设备 YuanGuardHV_14f465bd）。 9.694 上机：反查带 `pid` 提示命中 1 条（`base` 与 `mem-pte` 同页），不带提示两次都是「1 个地址空间 + 32768 张表」——预算在本机内核半部就耗尽，据此把 `hint_pid` 记为可用性前提而非优化；raw `0x815` 32 字节请求已 `err=87`。 |
| **P0-4** | **CPUID 门铃在 #VMEXIT 里做物理写（9.650 修，未上机）** | `hv/yghv_channel.c` 的 `MEM_WRITE` / `PHYS_WRITE` 两个 op 在门铃里直接调 `yghv_pa_write_u64` → `yghv_pa_write`，后者逐页构造 MDL 再 `MmMapLockedPagesSpecifyCache` —— 也就是在 CPUID exit（DISPATCH + GIF=0）里走内存管理器。树里早有同一条的实测：`hv/common/mem_bp.h` 记着 9.373 在 `#BP` exit 里调它，**一次能活、20 Hz 重复就 0x139 `MISSING_GSFRAME_STACKPTR` 重启**，9.373 因此把「island 内不碰内存管理」定成规矩。9.650 改成 exit 只排队（32 槽环 + `KeSetEvent`）、PASSIVE 线程排空、guest 用 `YGHV_CH_OP_REPLY`(8) 按序号取结果（OK / PENDING / FAULT），没有排空线程时回 FAULT 而不是 PENDING | 静态门禁 `tests/island_write_check.ps1` 已把这条形状变成 FAIL（对真树证伪：改回直写报 3 处，改回排队则 `[PASS] 190 call site(s)`）。**未证**：① 排队路径从未上机（`yghvpa` 仍 STOPPED/1077）；② `REPLY` 协议今天没有 guest 端使用者（客户端只有 `guest-cpuid`）；③ 卸载时与排空线程的竞态只做了推理（`KeWaitForSingleObject` 等对象，未跑过一次卸载）。**这条属于「修的是规矩，不是一次已复现的崩溃」** —— 本门铃频率由 guest 决定，从没在事故记录里出现过。9.651 补上读取路径：这五个计数器此前 `yghv_channel_stats_get()` 全树无调用者，现在由 `mem-view chan [drain]` 走 VIEW op 14 读出来（未上机）。9.652 再补一条：这条路径本身也没有人跑过 —— 门铃的唯一发布者要求用户态原生发 CPUID，本仓库没有，所以队列恒空、`drained` 只能是 0；op 15（`mem-view chan-selftest`）由驱动自己分配一页，用真发布函数入队、真 drain 落帧、按物理读回判据，`done != 0` 才释放该页，超时（20 ms）宁可泄漏也不留指向已释放帧的排队写（未上机） | 部署后第一步 `mem-view chan-selftest`（VIEW op 15：驱动自分配一页，真发布 → 真 drain → 按物理读回；返回 1 = 帧里就是那个值，2 = 排了但 20 ms 内没排空且该页被故意泄漏）—— 这一步不需要 guest 配合，它先把「发布→环槽→排空→物理写」整条链证掉；然后 `mem-view chan` 看 `no_thread`（不为 0 = drain 线程没建起来，整条写路径关闭）。压这条：guest 侧连续发 `PHYS_WRITE` 请求（≥ 1000 次，中间不断 `REPLY` 取结果），看 `queued` / `drained` / `queue_wrap` 与机器是否稳定；判据不是「收到 OK」，而是**写真的落到目标帧**（旁路用 `mem-read` 读回） |
| **P0-5** | **NPT 视图隐藏的机制前提（271–274）** | 9.666 实测成立：`tools/yghv_hide_check.ps1` 从用户态读自己的页 —— 登记本进程 CR3 后得 DECOY（含已缓存翻译的页），两个进程映射同一物理页、只登记父的 CR3 时父 DECOY / 子 REAL。9.635 的「机制前提待证」作废，理由是当年从 host 侧测（驱动代码在 host：CPUID 不产生 #VMEXIT、页访问不经 NPT）| 剩下的是「把要藏的数据放到被重映射的那一页」：QSI 返回缓冲由调用方分配，所以正解是重映射**观察者自己的输出缓冲**；这条路与 9.637 的帧归属白名单（`yghv_view_is_owned`）正面冲突 —— 外来帧放行策略要先定 | 9.668 把「重映射枚举者输出缓冲」这条用法证伪（写读同翻译，写进去读出来还在）⇒ 271 改走系统调用级过滤（316–327）或 272–274 的源结构副本；后者是内核也写的页，动手前必须先证枚举窗口内不被写 |

### P1 — 已知缺陷，影响可用性

| # | 项 | 现状 | 建议 |
|---|---|---|---|
| **P1-1** | `mem-bp dr` **机制在结构上不可能工作（9.608 已判死）** | **9.588 的实现是真的，但它问错了上下文。** 实测：`mem-bp dr <va> w` 回 `OK`、`count=1 dr=1`，目标写该页约 200 次后 `hits=0`；`dr7 cores=0 unresolved=12`，而 `walk sawProcessors=12 indexFailures=0` —— 后两行合起来是决定性的：遍历在 12 核上全跑过、从未中断，所以回调执行了 12 次，每次都在"CPUID 握手无应答"分支退出。<br>**根因**：`SvDrApplyOnCore` 通过 `CPUID_FAKE_VPD` 取 VPD，该叶只在 `SvHandleVmExit` 里应答——即**只在 guest 上下文**；而 `SvExecuteOnEachProcessor` 把回调跑在 **host 上下文**，CPUID 原生执行，ECX 永远不是 `'SSV1'`。`SvTscApplyOnCore` / `SvFakeNcr3Resync` 同病 | **不是重试能修的**。真正的修法：每核 VPD 表，虚拟化时填充，回调里用 `KeGetCurrentProcessorNumber()` 读——不 CPUID、不竞态。那是 vendored 入口路径的改动，需一台能承受蓝屏的机器验证，**不靠猜改**。当前状态已可测（`yghv_s206_dr7_apply_stats` 导出 cores-programmed/unresolved/walk-failed），"dr OK"不再能读成"已武装"。<br>**替代路径的判据已固化**：`tools/yghv_probe_membp.ps1`（9.647）分两段取 NPF / INT3 —— 判据是命中计数 + 环里 mode/GPA 相符的记录（INT3 另加 `shadow leaf flips>0`），不看"ioctl 返回 OK"。两段都没上机；9.670 用两轮实测收口：**NPF 形态 PASS**（`npf_mode=1`、hits=13、环记录 GPA 与 armed 相符），**INT3 形态 FAIL 且 `refusals=0`**（#BP 从未到达 hypervisor，根因是策略位运行期从未打开）。部署 9.670 后重跑同一手册即判；9.671 补上读数面：`sys-bp-int3` 除 flag 外还报 `aligns`（(core,flip) 对数）与 64 位 `core mask`，两者只在翻位那三行里写 ⇒ 「策略有没有到核上」是测量而不是推断。手册的 `[int3]` 段因此改成 arm 后 3 秒再读一次，PASS 条件加 `aligns>=1` |
| **P1-4** | `IOCTL_YGHV_PROC` 的 16 个 op **已上机（9.608 + 9.610 + 9.626），15 可用 + 1 拒绝** | 实测：0 快照回 **120 个进程**（pid/ppid/prot/base 全部合理）；1 查询、2 保护级别、3 挂起/恢复、4 结束、5 偏移诊断、6 特征码、7 线程枚举（29 线程）、8 令牌偷取、11 诊断、12 伪装、13 提权全部 ✅；**14 线程隐藏 9.610 起真摘链**（成功 q0=1 q3=退出回调已放回数；失败 q1=0xE001/0xE002 + q3 原因码 1..7），实测见 RELEASE 附录 B；**9 进程隐藏**仍回 `STATUS_NOT_IMPLEMENTED`（理由见 P1-9）；**15 进程事件环**于 9.620 新增、9.626 上机（环形 32 槽 + 序列号校验，`q2` 报注册形态、`q3` 报还能再取几条且受环容量约束）。实测：Ex 变体在本机被 `0xC0000022` 拒、basic 变体注册成功（`rc=0`），事件内容父子关系与真实 `cmd.exe` 一致 | 只剩两项：① `op9` 需要对 ActiveProcessLinks 做与 `op14` 同型的验证；② 进程隐藏的 `PspExitProcess` 遍历行为未测，不能靠"线程那一半成了"推断。`op9` 保持拒绝是正确状态 |
| **P1-5** | `IOCTL_YGHV_INJECT` **9 个 op（0–5 + 12–14），只有 0/1/2/5 上机过（9.608）** | 实测全链路：`alloc` → `va=0x1BCC31E0000` → `write`（8 字节，err=0）→ `free`（err=0）→ `stats`（allocs=1 writes=1）。**9.643 发现那次 8 字节写之所以看起来正常，是因为 payload 前 24 字节本来就是 0**：`METHOD_BUFFERED` 下请求 40 字节头之后就是 payload，而回复头的 64 字节清零把它一起清了 —— 已改成「先 stage 到堆、再清零、再写」，**修法未上机**。9.645 新增 12 `ctx` / 13 `hijack` / 14 `early`（冻结进程 + 取设上下文 + 回读校验；内核无 suspend thread，粒度只能到进程），**同样未上机**。**仍未证明**的还有 op3（create thread）与 op4（APC）：dispatch 可达，但没有证据表明写进去的代码真的执行过 | 一条判据已固化：`tools/yghv_probe9645.ps1`（9.646）在一次部署里依次取回 ① 64 字节写含前 24 字节的逐字节回读 ② `ctx` 只读往返（冻结/读/解冻，目标仍活） ③ `hijack` 把 RIP 指到 `EB FE` 自旋页再指回（两次回读都 matched；**还原失败就不释放那一页**，宁泄漏不留 use-after-free） ④ `early` 的 APC 插入 + RIP 未移动 + 已解冻。op3/op4 仍各需一个可控目标程序，且要证明写进去的字节真的被执行过 |
| **P1-6** | `IOCTL_YGHV_PT` 5 个 op **已上机（9.608）** | 实测：op0（CR3）、op2（范围映射）、op3（页清单）、op4（统计，`q0=0x6 q1=0x1`=6 次 CR3 查询）全部 ✅。**op4 早先报 `ok=False` 是测试脚本传了零长度输出缓冲，不是缺陷** | 剩下的是 `tree` 的**交叉校验盲区**：它现在「两条路径一致就算对」，而两条路径共用同一个 `yghv_pte_read_entry`——表读取本身写错时两条会一起错、校验一起沉默。要挑一个 2M 大页与一个未映射 VA 各验一次，与 `pte-probe` 的 PA 逐点对齐 |
| **P1-7** | `IOCTL_YGHV_WIN` 4 个 op **已上机（9.608），派发可用** | 实测：0–3 全部派发正确；`win32kfull` 在无交互会话时按设计拒绝。修掉了一个真缺陷：`case IOCTL_YGHV_WIN:` 原本被写进 `IOCTL_YGHV_CACHE` 的内层 switch（它按 op 字段 0..3 分发），**错 switch 里的 case 是合法 C**——无错误、无警告、自 9.594 起不可达，四个 op 全回 `error 1` | 剩下三项要在**交互会话**里验：① UI 线程调 `win set` 能否真拿到 win32kfull 导出地址；② Set 后回读一致（`verify_fail` 应为 0）；③ 工作线程调应报 code 3（NO_GUI）而不是瞎猜 |
| **P1-8** | DISGUISE / 线程隐藏 / 令牌提权 —— **已上机（9.610–9.616），令牌转交于 9.618 收回** | 12 伪装映像名 ✅、13 特权提升（`SeDebugPrivilege` 一类，返回启用数 `0x39E846`）✅、14 线程隐藏 = **真摘链并已验收**（见 P1-9）。**8 号 op 的"转交"分支已删除**：见 P1-10，那条写入路径是两次 0x18 的成因 | 只剩伪装效果的对照观测；`proc token` 现在只剩读 |
| **P1-10** | **令牌转交（op8 的 do_steal 分支）在结构上不安全 —— 9.618 已整条删除** | 两次 `0x18 REFERENCE_BY_POINTER`（11:32 Arg4=-4、11:34 Arg4=-9）的栈里**没有驱动一帧**，崩溃在 `PspReaper → PspProcessDelete → SeDeassignPrimaryToken → ObFastReplaceObject`。`!object` 显示目标 Token 的 `PointerCount = 0xFFFFFFFFFFFFFFF7`（即 -9）。真因：`EPROCESS.Token` 是 `EX_FAST_REF`，那个 nibble **不是引用计数**——`ObFastReferenceObject` 只加 nibble，对象自身 `PointerCount` 在前 0xE 个借用者身上不动，所以手工加 nibble 等于凭空造出借用者，nibble 回落时 `ObFastReplaceObject` 逐个归还它们。本机实测普通进程 nibble 是 `0xC`/`0xF`，**从不为 0**，故"nibble==0 才写"是永不触发的守卫，强清 0 又会让所有活借用者下溢 | **保留读，删掉写**（`yghv_proc_token` 只剩 `yghv_p_read64`）。`do_steal` 时返回 `out[1]=YGHV_PROC_E_TOKEN_UNSAFE(5)`、`out[3]` 给理由（1=目标槽位有活借用者／2=目标 pid 解不出／3=槽位不 canonical），IOCTL 本身仍成功。**修复已编译，未上机** |
| **P1-9** | **摘链隐藏：第六形态已上机（9.610），"杀不掉"被重新定性为语义边界，不是缺陷** | **五次失败**（A/B 挂起、C `0x34` CACHE_MANAGER `CcGetVirtualAddress` 断言、D 顺序修复+回调重链→隐藏后进程杀不掉、E 回调只释放引用不写链表→仍杀不掉）指向同一个错误：它们写、或者没写，一个**邻居被提前捕获**的节点。第六形态改用 `InsertHeadList`，只读当前值。<br>**9.610 上机**：摘链 19→18 线程、放回 18→19、`alive after kill=False`（实验 A）；卸载 cleanup 交还节点（实验 E）；隐藏线程自退出时退出回调放回、进程 6 秒干净退出（实验 D3）；零蓝屏。<br>**分界线**：hide 之后**先 unhide 再 kill** 一切正常；hide 之后**直接 kill** 会留下退出不掉的进程对象——`PspExitThread` 要遍历线程链表 join 兄弟线程，它没有"我不在自己的链表里"这一分支。<br>**9.612 补的边界**：`pid<=4` 的 System 线程被拒绝（q3=7），此前实测 tid 4:12 被成功摘链而 System 仍在跑——那是真实风险且没有诊断价值。<br>**9.613–9.616 补的第三层**：槽位**是租约不是所有权**。十八轮 `hide→强杀` 实测前 16 轮正常、第 17 轮起永久 `table is full`——强杀路径上被摘的 ETHREAD 永远不会被标记 terminating（终止正是要遍历我们摘掉的链表），所以"线程快死了"对它恒为假。回收器改用 **owner 进程还在不在**判死：`verdict` 在锁外答、`reap` 在锁内按快照复核身份。修复后 **18/18 全部成功**，死 owner 卸载也能干净 `Stopped`。 | **接线正确，语义要说清**：隐藏 = 对枚举不可见，代价是**该进程不能被正常拆除**。诚实的客户端措辞已写进 `RELEASE` 附录 B。`op9` 进程隐藏仍是 `STATUS_NOT_IMPLEMENTED`——它要处理 ActiveProcessLinks，而 `PspExitProcess`/PatchGuard 对那条链的遍历更严格，未做同型验证前不启用。复核方法见附录 B 末节。剩余工作：无（op14 已收口） |
| **P1-2** | `DENY` 的 AV 报告地址为 VA 0 | `MmGetVirtualForPhysical` 选择性失效 | 语义无损（确定性递 AV、零风暴）。**接受为限制**，不修 |
| **P1-3a** | ~~同步守卫的计数器不可读~~ | ✅ **9.582 已做**：`sync-stats` 读出 8 个计数器（含 `hits`=回滚次数）；真 guest 下开 sync 稳定 | — |
| **P1-3b** | ~~`protect-page` 对 mmf 页返回 `0x490`~~ | ✅ **9.584 实测确认**：缺 `set-target <pid>` 时报 `0x490 ERROR_NOT_FOUND`，补上后同页同 pid 立即 `OK`。根因确认，非 mmf 限制 | — |
| ~~**P1-3c**~~ | ~~同步守卫无法区分写入来源~~ | ✅ **9.584 实测**：**目标自写 10/10 存活**（`hits` 不变）；**外来写 1/1 被回滚**（`hits` 0→1）。守卫实际能区分，但**机制不明**——代码不检查写入者 CR3，可能是 COW 或缓存一致性导致 | — |

### P1-3 的进展（9.582 → 9.584）

先解决「能不能看」，再谈「看到什么」：

| 步骤 | 状态 |
|---|---|
| 同步守卫的计数器可读 | ✅ `sync-stats`（8 个计数器，含 `hits`）|
| 真 guest 下开 sync 稳定 | ✅ 3900+ 轮，`sys-health` 干净 |
| 让 `hits` 从 0 变非零 | ✅ **9.584 实测**：`set-target` → `protect-page` → `start` → `wpm-write` → `hits` 0→1 |
| 目标自写是否被回滚 | ✅ **9.584 实测**：10/10 存活，`hits` 不变 |

**`hits` 就是 P1-3 的全部故事，而它同时也是那个歧义本身**：
轮询只看到「页变了」，看不到「谁改的」——目标恢复自己的写、
和外部写入被挡住，加的是同一个计数器。现在这条限制**可测量**了，
但还没被测。

**9.583 的教训（错误码名字写错，代价是整轮排查方向错）**：

```
当时记录  0x490 ERROR_NOT_READY  [HIST]  -> 暗示「时机不对」，于是去试 config sync 0、换 mmf 页
实际      0x490 = 1168 = ERROR_NOT_FOUND
          RtlNtStatusToDosError 实测：只有 STATUS_NOT_FOUND (0xC0000225) 映射到 1168
          该状态在 add_page_for_pid 上唯一来源是 protect.c:1099「按 pid 查不到槽」
```

**错误码不是标签，它是从某一行 `return` 返回的。记下它之前先翻译回那一行。**

**9.584 实测记录**：

```
# P1-3b 根因确认
protect-page 3172 0x26824AB0000           -> 0x490 ERROR_NOT_FOUND
set-target 3172
protect-page 3172 0x26824AB0000           -> OK

# P1-3c 目标自写 vs 外来写
# 目标进程 selfwrite_hold.exe 自己写自己 armed 的页（10 次，间隔 200ms）
#   10/10 SURVIVED —— hits 不变（仍为 1）
# 外来进程 wpm-write 写同一页
#   1/1 ROLLED BACK —— hits 0→1，readback 为写入前的值

# 结论：守卫实际能区分来源，但代码不检查写入者 CR3
# 可能机制：COW（目标写触发 copy-on-write，守卫读原始页无差异）
#           或缓存一致性（MmCopyMemory 读物理页 vs 用户态写入缓存）
```

### P2-3 的最终结论（9.579 → 9.580 → 9.581）

判据补完了，结论仍然是不做。三段：

| 轮次 | 做了什么 | 结果 |
|---|---|---|
| 9.579 | 发现判据只成立一半 | `npt-remap` 会覆盖 DECOY，不能当刷 TLB 用 |
| **9.580** | 新增 `npt-raw <pa> f`：只刷 TLB、不改映射 | ✅ flush 后 DECOY 完好，A 位确实被清 |
| **9.581** | 新增 `sys-guard consistent`：比对 `hidden` 与 NPT 实际状态 | ✅ 四场景全对（含 2MB 大页误报修复）|

**现在「藏页之后有没有人读」这个问题可以回答了。**
但答案是：**那 54 页不该藏** —— 9.535 已经证明页上是驱动自己的
`g_npt` / `g_watchdog_stop` / `g_os_guest_stop_requested` 等 25 个控制流变量，
DECOY 会让驱动自己读到零。

判据的价值不在于让这件事变得可做，而在于让「不做」这个结论**可验证**而不是靠推测。

### P2-3 的实测结果（9.579）

**没有做全藏，因为前置判据只证明了一半。** 这一轮的价值是把"不知道"变成"知道缺什么"：

| 判据要素 | 结果 |
|---|---|
| 2MB 页让 54 个读数退化成 1 个恒等式 | 已解决（`npt-remap <gpa> <gpa>` 拆页）|
| 藏页后**没人读**，A 保持 False | ✅ 成立（20 秒 + 真实负载，A 始终 False）|
| 藏页后**有人读**，A 置位 | ❌ **未证** —— 需要一个不改映射的刷 TLB 手段 |
| `hidden` 计数与实际状态一致 | ❌ **不一致**（remap 后矛盾，且无检测）|

**硬阻塞是第三行**：`npt-remap` 被当成刷 TLB 用，但它**会把 DECOY 覆盖掉**
（`prev=0x0 → spa=真实页`，A 立刻变 True）。所以"有人读"这一半测不了。

**在它被补上之前，藏 54 页的成败仍然只能靠"跑一天没蓝屏"** ——
而那正是台账明确拒绝接受的判据。

### P2 — 可测但未测 / 可做但未做

| # | 项 | 为什么值得做 | 成本 |
|---|---|---|---|
| ~~**P2-1**~~ | ~~全核真 guest 下的长期稳定性~~ | ✅ **9.608 已做**：驱动连续运行 **5 小时 51 分**，零蓝屏；超额完成（目标 ≥1 小时，余量 5.8×）。而且是在**线程退出通知钩子已注册**的状态下跑的——即热路径带负载 | — |
| ~~**P2-2**~~ | ~~全核真 guest 下的 `mem-bench` 重测~~ | ✅ **9.578 已做**：真 guest 1.81–2.38×（同字节同命中）；B 引擎比桩模式慢 13%（NPT 翻译代价）| — |
| ~~**P2-3a**~~ | ~~「有人读到了零」的判据（刷 TLB 而不改映射）~~ | ✅ **9.580 已做**：`npt-raw <pa> f`，一次调用完成「清 A + 刷 TLB」，DECOY 完好 | — |
| ~~**P2-3b**~~ | ~~`hidden` 计数与 NPT 实际状态的一致性检查~~ | ✅ **9.581 已做**：`sys-guard consistent`，四场景实测（含 2MB 大页误报已修）| — |
| **P2-3c** | `.data` 段隐藏（54 页） | 判据已齐（a/b 完成），但 **9.535 证明那 54 页就是驱动自己的 25 个控制流变量** —— 藏它们等于让驱动自己读零。**结论：不该做** | — |
| **P2-4** | `yghv_s206_physical_cores()` 零调用 | 已在注释里说明保留理由 | — |

### P3 — 文档/工程卫生

| # | 项 | 建议 |
|---|---|---|
| P3-1 | `README` 的 `homepageUrl` 为空 | 有主页再填，**不要填占位** |
| P3-2 | 三个旧 tag 是 lightweight | 0.4.1 起统一用 annotated（0.4.0 已是）|
| ~~**P3-3**~~ | ~~`archive/` 里 13 份未索引的旧文档~~ | ✅ **9.583 已做**：`docs/archive/README.md` 逐份说明（是什么 / 该不该读 / 结论是否仍有效），INDEX 已链 |
| ~~**P3-4**~~ | ~~`reference/` 目录未清理~~ | ✅ **9.583 已做**：`reference/README.md` 记明来源与用途（Intel VT-x 对照，**不参与构建**）；`SymbolicAccessKM.lib`（1.1 MB 无引用二进制）`git rm --cached` + 进 `.gitignore`，文件仍在本机 |
| ~~**P3-5**~~ | ~~文档里有「机器能查却没人查」的过期值~~ | ✅ **9.583 已做**：`docs_check` 新增第 6/7/8/9 项（状态块自洽、镜像哈希、检查器数量、目录树份数），变异自检 4 → 10 个，反向对照 1 → 2 条 |
| ~~**P3-6**~~ | ~~错误码名字写错，导致排查方向错一整轮~~ | ✅ **9.583 已做**：新增 `win32_error_names.ps1` + 5 条自检。名字表由 OS 现场提供；`[HIST]` 标记允许记录引用自己纠正过的错误；`checked==0` 直接判 FAIL（跑起来什么都没比 == 没查）|

> **P3-5 是 9.583 的由来。** 前一轮 `docs_check` 的 5 项**全部通过**，
> 而文档里至少还有三处错（正文与末尾状态块互相矛盾、镜像哈希停在上一代、
> 写死的 `HEAD` 在任何时刻都不可能是对的）。教训已写进 `tests/README.md`：
> **检查器全绿不等于文档对**，只等于「它看的那几处对」。

---

## 二、已结案（不要再当待办）

这些在旧清单里还挂着，**实际已经解决**：

| 项 | 结案依据 |
|---|---|
| RealGuestMode 停止 | ✅ 9.573+9.574，判据 `invmrun=0x0` |
| RealGuestMode 封禁 | ✅ 9.577 解除，现在是默认 |
| 卸载 4 秒 | ✅ 9.556，0.046 s |
| `mmf-hold` 多页 | ✅ 9.529（台账 9.506 那段是**修复前**的记录，未更新）|
| `.data` 段隐藏的目标 | ⛔ 9.535：藏 `g_npt` 页不是死锁，是把 25 个控制流变量一次清零。**列为不可藏** |
| `loader_stealth` | ⛔ 9.499：PatchGuard 巡视的表 + 部分 stealth 比不 stealth 更糟 |
| `mem-bp dr` 的"假成功" | ✅ 9.507 改成拒绝 → 9.588 真实现 → **9.608 判死**：实现是真的，但它问错了上下文（CPUID 只在 guest 应答，回调跑在 host）。见 P1-1 |
| 摘链隐藏（进程） | ⛔ **仍判死**（op9）：活着的 EPROCESS 不能离开 ActiveProcessLinks，且 `PspExitProcess` 的遍历未做同型验证。见 P1-9 |
| 摘链隐藏（线程） | ✅ **9.610–9.616 已验收**（op14）：第六形态 `InsertHeadList` 上机，摘链/放回/退出回调/卸载 cleanup/槽位回收五条全部实测通过。见 P1-9 |
| P2-1 全核挂机 | ✅ **9.608**：5 小时 51 分零蓝屏 |
| 首次上机 | ✅ **9.608**：加载/12 核虚拟化/3h 零蓝屏/卸载 `invmrun=0x0` |
| Tier 5.1 TSC freeze | ⛔ 台账有理由（冻结无法证明可释放）|
| Tier 8.1/8.3/8.4/9.3/9.4 | ⛔ 台账逐条有理由 |

---

## 三、版本规划（0.4.1 起，不跨大版本）

### v0.4.1 — 建议范围（**只做 P0-2 + P2-1 + P2-2**）

| 项 | 内容 | 状态 |
|---|---|---|
| P0-2 | 启动时检测 `RealGuestMode` 配置与实际生效不一致，写进 progress.log | ✅ **9.578 完成** |
| P2-1 | 全核真 guest 挂机 ≥1 小时 | ⏭️ **operator 跳过** |
| P2-2 | 真 guest 下重测 `mem-bench` | ✅ **9.578 完成** |

**为什么是这三个**：都低风险、都可回滚、都不改保护/隐藏路径。
P0-1（启动期控制）和 P1-1（`mem-bp dr`）都需要独立一轮且风险高，**不进 0.4.1**。

### v0.4.1 的实测结论

**P0-2** —— 三种场景（键不存在 / `=1` / `=0`）都验过，行为符合设计：

```
键不存在 : early-returns=12，无日志（默认开着）
=1       : early-returns=0，两行日志（含 raw=0x1）
=0       : early-returns=12，无日志
```

**P2-2** —— 真 guest 下 `mem-bench` 仍可用：

| 模式 | B 引擎中位数 | faster（A/B） |
|---|---|---|
| 桩 | 18,702,972 cycles | 2.16–2.47×（一个 5.12× 离群） |
| **真 guest** | **21,146,805 cycles** | **1.81–2.38×** |

**B 比 A 快 1.8–2.4×，且真 guest 下 B 比桩模式慢约 13%** ——
方向合理（B 走物理读，真 guest 下每次访问过 NPT 翻译）。

> **判据纪律**：A 的方差很大（44–89M），**比值不可靠**；要看 B 的绝对值。
> 另外 9.449 的 3.96× 与这里的 2.4× **不能直接对比** ——
> 目标进程（javaw 32MB vs explorer 6MB）、范围、页密度都不同。

### 版本号规则（operator 已明确）

```
默认 0.4.x —— 只递增 PATCH
需要跨 MINOR（0.5.0）时，先向 operator 说明并取得同意
MAJOR 不在 0.x 阶段使用
```

破坏性变更**不自动升级版本号** —— 在 CHANGELOG 与 Release 里标注 **Breaking** 即可，
版本号仍按 operator 的要求走 PATCH。

---

## 四、判据纪律（这一节比清单本身重要）

盘点时发现的问题，几乎都是**判据失效**而非代码失效：

| 实例 | 判据怎么骗人的 |
|---|---|
| `invmrun=0x6` 被读成"停止信号太弱" | 它其实是"六个核的栈已不存在" |
| `early-returns=0` 被打印成"缺陷" | 桩模式下这是**正确读数** |
| `npt-view` 只认 `present=0` | 把 DECOY 的**成功隐藏**报成"没隐藏" |
| `mem-pte` 报 6/8 | 时序假象，不是缺陷 |
| 9.511 的"47 页从未被触及" | 观测窗口太短，**不是关于全部时间的断言** |
| 索引行数写 18 行 | 那条记录**根本没有正文** |
| 桩模式 11.6× 被当成全核代价 | 那是**桩自己空转**的开销 |

**所以每一条待办在开工前先回答两个问题**：

1. **我的判据能观察到这个事件吗？**（9.466 那条）
2. **如果这次读数变了，是代码变了还是判据变了？**

答不上来就先建观测，不要先改代码。
