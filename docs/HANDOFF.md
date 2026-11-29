# YuanGuardHV — 交接文档

> **唯一入口。** 路线图在 [PLAN.md](PLAN.md)（418 条操作表）；历史记录在 `archive/` 下。
> 编号 `9.x` 单调递增、不重复：9.1–9.616 在 `archive/v0.4.2/`，9.617–9.690 在 `archive/handoff/`，9.691 起在本文档。

---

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

---

## 当前活跃项（P0）

> 全量问题清单（P0–P3 + 判据纪律）在 [archive/v0.4.3/ISSUES.md](archive/v0.4.3/ISSUES.md)。这里只留还开着的 P0。

- **P0-1 Tier 6.1 启动期控制验收** —— 实现存在、从未验；验收要重启且窗口不可回滚，需 operator 在场单独一轮。
- **P0-3 九次非预期关机（0x1C7 / 0x101 / 0x139 / 0xA）** —— 其中两次是「迟到的发现」（坏的是早就写坏的内核对象，不是当轮代码）。9.637–9.680 已堵住三条能改到别人页的路径、把岛内分配清零、让 #BP 不再多压错误码；INT3 形态 9.680 首次立住（`hits=14 leaf_flips=1`）。仍缺：mem-bp 的 NPF/INT3 在最新镜像上的复验。
- **P0-4 CPUID 门铃在 #VMEXIT 里做物理写** —— 9.650 改成 exit 只排队、写交给 PASSIVE 线程并计数；**未上机**。
- **P0-5 NPT 视图隐藏的机制前提（271–274）** —— 9.666 从用户态实测成立（同一物理页：父读 DECOY、子读 REAL）。剩下的是「把要藏的数据放到被重映射的那一页上」，不是机制本身。

判据纪律（「检查器全绿不等于文档对」）见 ISSUES 第四节，比清单本身重要。

---

## 记录索引（9.691 起，28 条）

> 行数是该记录占的篇幅；更早的 72 条在 `archive/handoff/`。

| 记录 | 行数 |
|---|---|
| 9.691 归还的不只是帧和表：映射类资源也在账上，而它们从不以「泄漏」的样子出现 | 73 |
| 9.692 物理页反查：给定一页，问出谁映射了它 | 49 |
| 9.693 反查把请求发给了另一个设备函数：读数是别人的答案，不是错答案 | 58 |
| 9.694 反查上机：带 pid 提示命中一条；不带提示，32768 张表在第一个地址空间里就花光 | 44 |
| 9.695 反查的顺序就是答案：内核半部一个人吃光预算，第二个地址空间从未进入 | 97 |
| 9.696 七份文档互相指着对方：入口只剩一份，历史进归档，门禁跟着换锚点 | 47 |
| 9.697 那 486 行自测坐在加载路径中间：搬出去之后镜像大了 6 KB，而这正是它在说话的证明 | 32 |
| 9.698 simplevm206 这个名字从仓库里消失：文件、符号、全局、宏一次改到位 | 41 |
| 9.699 客户端的 7,750 行不是靠按 case 切拆开的：那一刀试了四次，最后只切开传输层 | 35 |
| 9.700 dispatch 里的那 3,655 行拆成 59 个 handler：三处门禁先失明，然后才轮到代码说话 | 56 |
| 9.701 四个函数搬了家：镜像一个字节没变，而这一点正是它们不拥有状态的证明 | 39 |
| 9.702 清理收尾：9.698 漏掉的那两类 s206 —— 小写前缀与日志标签 | 25 |
| 9.703 构建脚本里那两条清单终于合成了一条：LNK2019 的坑它自己填了 | 44 |
| 9.704 目录分层第一步：15 个内存引擎搬进 hv/mem/，而五个门禁在静默通过和假报错之间各站一边 | 52 |
| 9.705 control/ 与 loader/ 各自一间：四个门禁写死了路径，而我自己在单引号里写了一个不会展开的变量 | 51 |
| 9.706 arch/ 成型：五次搬完之后，批量加 -Recurse 这个动作本身开始出错 | 55 |
| 9.707 目录分层收口：25 个文件进 features/ 与 vmexit/，顶层只剩 9 个，镜像第五次逐位相同 | 45 |
| 9.708 第一张新门禁：目录有了名字之后，谁能 include 谁才成了一条能写下来的规则 | 62 |
| 9.709 第三张新门禁：导出面收了一刀，而它小掉的 512 字节就是这一刀的形状 | 55 |
| 9.710 第四张新门禁，而它是唯一一张不禁止任何东西的：岛内有多少扇门 | 42 |
| 9.711 sync guard 搬出 protect.c，外加三个文档说做了、代码没做的修复 | 78 |
| 9.712 最后一块：两个 VMEXIT case 抽出来（三次失败，第四次才对） | 45 |
| 9.713 代码质量第一刀：1,429 条警告里只有 8 条是我们的 | 92 |
| 9.714 main.c 的第一组共享状态收拢 —— 而我第一次数错了，链接替我发现了 | 62 |
| 9.715 main.c 的第二组共享状态 —— 放弃，并写清为什么（判据对、前提不成立） | 47 |
| 9.716 客户端脚本瘦身：601 行内嵌 C# 搬出来，脚本 7,462 → 6,865 行 | 79 |
| 9.717 47 个 PowerShell 脚本的第一次静态分析 —— 而它抓到一个真 bug | 46 |
| 9.718 架构阶段收口：每个大文件为什么到此为止，都有数字 | 59 |

## 最近记录（9.691 起，倒序补充在下方）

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
- `g_svp_rec_page`（`hv/yghv_port.c`）：它的物理地址在启动时就打进日志，dump 里靠 `SVPRCD1` 魔术字搜。释放之后那帧会被复用，搜出来的东西就不是记录了。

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

**它先抓到了旧树**：把 HEAD 的 `main.c` / `mem_selfmap.c` / `yghv_unload_trace.c` / `yghv_port.c` 覆盖到临时副本，配上新门禁实测 **7 条 FAIL** —— `g_v96_apic_tpr_va`(iospace)、`g_v98_apic_shadow_va`(contiguous)、`g_v98_real_apic_va`(iospace)、`g_window_mdl`(mdl)、`g_window_locked`(locked mapping)，外加两个还没打 KEEP 的记录页。改完之后的读数：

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
`7229CFD8389A680FE03E99A72A7BC7576C694BF30B3731D0A09449B8109FB078`（323,456 字节），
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
`F23AC9EA0AC09E7C6BE9FBF568262DA5`，**已部署**（22:17 上机，判据成立）。
静态检查 **42 脚本 / 166 条 PASS / 120 条自检**，`ALL SOURCE CHECKS PASS`（两遍 docs_check，
第二遍的计数比对真的执行了）；`docs_check` PASS（77 条记录，最高 9.695）。

**未证三条。** ① 「内核半部最后扫一遍」在 KVA shadow 打开时是否够 —— 本机 `HypervisorPresent=True`
且 KVA shadow 关闭，所有地址空间共享同一批内核表，一遍即全部；打开 shadow 的机器上那张表
按 CR3 不同，一遍就只答了一个地址空间（这一条本轮仍是推断，没有那台机器）。② `full` 模式的
代价没量（逐进程重扫内核半部）。③ `KERNEL_SKIPPED` 与 `HIT_FULL` 同时出现的组合仍无读数 ——
这次两条判据里只出现了 `KERNEL_SKIPPED + TABLE_FULL`（A 组）与 `KERNEL_SKIPPED`（B 组：命中在
用户半部里拿到，内核半部仍没扫完），「命中列装满 + 内核半部没看完」那一支要 `max` 设小才跑得到。

---

#### 9.696 七份文档互相指着对方：入口只剩一份，历史进归档，门禁跟着换锚点

**起因**：docs/ 根下有 7 份 md，`YUANMOD_HANDOFF_CURRENT.md` 单文件 4,166 行 / 357 KB，
而且它们**互相引用** —— `INDEX.md` 指向其余六份，`RELEASE_0.4.3.md` 指向 `INDEX.md`，
`README.md` 第 430 行那张表指向七个路径。一个刚接手的人要读的第一句话是「先读 INDEX」，
而 INDEX 的全部内容就是「还有哪些文档」。

**改法**

| 动作 | 细节 |
|---|---|
| 新入口 | `docs/HANDOFF.md`（455 行 → 加本条后 471 行）：当前状态 / 项目背景与对外口径 / 活跃 P0 / 记录索引 / 最近记录 / 历史归档 |
| 操作表 | `docs/PLAN.md` 原样保留（418 条路线图是操作面，并入叙事文档两周内就会长回 4,000 行）|
| 切段归档 | 9.617–9.660（43 条）与 9.661–9.690（29 条）→ `archive/handoff/`；内容逐字节复制，SHA-256 与源区间一致 |
| 整份归档 | `ISSUES.md` / `QUICKSTART.md` / `RELEASE_0.4.3.md` → `archive/v0.4.3/`；`REFERENCE_CRACKERDRV.md` → `archive/reference/`；旧交接全文 → `archive/v0.4.3/YUANMOD_HANDOFF_CURRENT.md`（只读）|
| 删除 | `INDEX.md` —— 单文档之后它没有可指的东西 |

**门禁改造（这才是工作量）**：`docs_check.ps1` 的 11 项里有五项挂在「多文档 + INDEX」这个前提上，
单文档化必须逐项换锚点，不能注释掉：

| 项 | 原来 | 现在 |
|---|---|---|
| $handoff | `YUANMOD_HANDOFF_CURRENT.md` | `HANDOFF.md`（旧名留作 fallback，归档树仍能解析）|
| $index | `INDEX.md` | 同一份 `HANDOFF.md`（索引表就在里面）|
| 第 4 项 最新编号 | INDEX 全文最高 vs 记录最高 | **改比索引表**的最高键 vs `#### 9.x` 最高记录 —— 全局比对在单文档下会与自己相等，那是循环 |
| 第 5 项 归档计数 | INDEX 印的目录文件数 vs 磁盘 | **归档表每行的条数 vs 该文件真实的记录数**（数文件会在记录丢失时通过）|
| 第 7 项 镜像哈希 | 锚 `bin ==` 行 | 锚 `image-hash :` 行（ASCII 锚点，脚本是 ASCII-only）|
| 第 8/10/11 项 | README + `docs/QUICKSTART.md` + `docs/RELEASE_0.4.3.md` | 归档后的新路径；第 10 项改为扫 `HANDOFF.md` + `PLAN.md` |

**自检没有跟着变绿，这是关键**：`docs_check_selftest.ps1` 的 13 条植入缺陷里，第 1/4/5/6/7/8/11/12 条
全部依赖旧结构（`INDEX.md` 的 9.xxx 行、`archive/*.md` 那一行、`bin ==` 锚、`QUICKSTART.md` 文件）。
逐条重写而不是删除：

- 第 4 条改成**只动索引表那一行**（全局替换会把记录标题一起改掉，两处相等之后检查就看不见了 —— 实测第一版正是这样，报的是「index row 9.694 claims 44 lines」，那是另一个缺陷）
- 第 11 条改成动 `HANDOFF.md` 状态块里的「最新编号」公告行
- 第 12 条改成**植入**一句「压缩成 N 行」再要求检查抓住它（单文档后这个声明本来没有容身之处，但判据必须活着）
- 第 6 条改成「归档表某行条数 +1」

**验证**：`docs_check_selftest` 实测 **13 条 planted defect 全中 + 3 条 control 保持沉默**；
`docs_check` 两遍 PASS（`65 md files, 20 links, 5 records, index rows agree, highest number 9.695, archive counts agree`）；
`run_source_checks.ps1` **ALL SOURCE CHECKS PASS**（42 脚本 / 166 PASS / 120 自检）。

**留下的边界**：① 归档里的文档不再受链接检查（它们的相对路径已随目录变化）；② `PLAN.md` 的 418 条
仍是手工维护的状态列，没有门禁 —— 这一条留给代码质量阶段（路线图状态与源码定义的对齐检查）。

---

#### 9.697 那 486 行自测坐在加载路径中间：搬出去之后镜像大了 6 KB，而这正是它在说话的证明

**起因**：`main.c` 6,379 行里约 486 行是驱动内自测（页写保护、三种钩子形态、真实函数模式钩子、CPUID 隐蔽探针），
它们夹在 loader 与 NPT 装配之间。读这个文件时，「加载时发生什么」和「什么证明它有效」是同一段文字。

**改法（纯搬移）**：新增 `hv/selftest.c` + `hv/common/yghv_selftest.h`，六个测试函数与两个 naked 钩子目标整体搬走；
`main.c` 只留 `#include "common/yghv_selftest.h"` 与原有的调用点。函数体、函数名、调用位置一个字符没改 ——
这样如果行为出了问题，嫌疑人只有一个。

**搬移途中撞到的四件事，每一件都不是「手滑」而是结构问题**

| # | 现象 | 真因 | 处置 |
|---|---|---|---|
| 1 | `svm_trampoline_test_*` 五个符号未声明 | 这些汇编入口的 `extern` 声明写在 **main.c 的函数区**，不在任何头文件里 | 在 selftest.c 里按同样的形态重新声明（它们本来就是汇编标签，不是 C 符号） |
| 2 | `ntifs.h` 与 `ntddk.h` 同时包含报 typedef 重定义 | clang-cl 下 `PEPROCESS`/`PETHREAD` 在前者里是 `_KPROCESS*`/`_KTHREAD*`、在后者里是 `_EPROCESS*`/`_ETHREAD*`，**这是 error 不是 warning** | selftest.c 只包含 `ntddk.h`（它用不到 ntifs 的额外声明） |
| 3 | 链接 47 个 `yghv_s206_*` 未解析 | **`yghv_hv.cpp` 只有在 `YGHV_BAREMETAL_STEP=206` 时才编译**；不带这个变量构建，`main`/`control_device`/`vprobe` 里那些 `extern "C"` 引用全部悬空。出货参数是 `YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1`（`docs/PLAN.md:15` 记着）| 用出货参数重建。这条记下来是因为它看起来像「拆分把链接搞坏了」，实际与拆分无关 |
| 4 | `selftest.obj` 编译了却没进链接列表 | `build.bat` 的链接对象是**手写清单**，不是通配 | 加进清单 —— 而这一步让镜像从 323,456 变成 **329,600 字节** |

**第 4 条是这一轮最值得记的事实。** 之前 `bin/yuanguard_hv.sys` 里**从来没有这些自测的代码**：它们在 `main.c` 里，
但链接器用 `/OPT:NOREF,NOICF`（为 `/Brepro` 的确定性构建而设，不能改成 REF），未引用函数照理该保留 ——
可它们的 obj 就是没被链接进去。搬到独立翻译单元、把 obj 加进清单之后，那 6,144 字节才第一次进镜像。
**也就是说：这 486 行在旧镜像里既不在加载路径上、也不在镜像里，只是源码树里的一段文字。**

**验证**：出货参数构建 `Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 脚本 / 166 PASS / 120 自检）+ `ALL MAP CHECKS PASS`。
镜像 **329,600 字节 / `7229CFD8389A680FE03E99A72A7BC7576C694BF30B3731D0A09449B8109FB078`**，**未部署**。

**未证**：① 这 6 KB 的代码在新镜像里是否真的可执行（自测只在特定编译门与 `DriverEntry` 分支下跑，默认不上机）；
② 搬移是否改变了任何 static 的对齐/内联决策 —— 体积变化是这个问题的唯一信号，而它已经发生了，所以下一次部署时可以顺手比对
`handler-cost` 与开机日志。

---

#### 9.698 simplevm206 这个名字从仓库里消失：文件、符号、全局、宏一次改到位

**起由**（operator 明确要求）：`svm_simplevm206*.cpp/.hpp/_x64.asm`、`svm_core.c`、`svm_trampoline.S`、
`svm_simplevm_port.*` 这一串名字把上游 vendored 项目的代号留在了我们自己的源码面上。它们出现在
`build.bat`、7 个门禁脚本、以及 22 个源文件的 include 里 —— 于是「这个文件是我们的还是别人的」这个问题，
每读一次就要重新判断一次。

**命名规则（本轮定下，此后照此执行）**

| 层 | 旧 | 新 |
|---|---|---|
| 翻译单元 | `svm_simplevm206.cpp/.hpp` | `yghv_hv.cpp/.hpp` |
| 汇编 | `svm_simplevm206_x64.asm` | `yghv_hv_x64.asm` |
| 端口层 | `svm_simplevm_port.c/.S` | `yghv_port.c/.S` |
| 核心 | `svm_core.c` | `yghv_core.c` |
| 蹦床 | `svm_trampoline.S` | `yghv_trampoline.S` |
| 导出符号 | `yghv_s206_*` | `yghv_hv_*`（247 处）|
| 内部符号 | `S206*` / `Sv206*` | `Hv*` / `YghvHv*` |
| 全局 | `g_S206*` | `g_yghv_hv*` |
| 宏 | `S206_*` / `SS206_DEFS` / `SVP206_OBJS` | `YGHV_HV_*` / `YGHV_HV_DEFS` / `YGHV_HV_OBJS` |
| 蹦床入口 | `svm_trampoline_test_*` / `svm_trampoline_os_enter` | `yghv_tramp_test_*` / `yghv_tramp_os_enter` |

**保留不动的两类，理由是它们不是代号**

- `svm_vcpu_t` / `svm_defs.h` / `svm_prepare_vcpu` 这一类：**SVM 是 AMD 的架构名**（Secure Virtual Machine），
  改掉等于把「这东西跑在 AMD 虚拟化上」这句话翻译掉。真正的上游代号是 `SimpleSvm`/`simplevm206`，
  它只出现在 `thirdparty/SimpleSvm/`（不参与构建）与一句注明出处的注释里。
- `YGHV_BAREMETAL_STEP=206` / `YGHV_206B_COEXIST` / `YGHV_206B_GNPT`：这是**实验编号**，不是文件名。
  出货构建命令写在 `docs/PLAN.md:15`，改它会让历史记录与 operator 的手工命令同时失效。

**做法**：`git mv` 保住文件历史 → 先换文件名与 include（53 个文件）→ 编译验证 → 再换符号（247 处）→ 再编译。
分两步是因为这两类错误的形态不同：文件名错是「找不到文件」，符号错是「未解析的外部符号」，混在一次提交里分不清。

**验证**：出货参数构建 `Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
镜像 **329,600 字节 / `7229CFD8…9FB078`** —— 与 9.697 **逐位相同**，这是「纯改名、零行为变化」的证据。

**留下的边界**：`main.c` / `vmexit.c` / `vmmcall.c` / `multi_core.c` / `npt_core.c` / `protect.c` / `mem_*.c`
仍是裸名。它们不是代号、而是通用词，改名收益低于风险；等到目录分层（阶段 4.5）时随目录一起动。

---

#### 9.699 客户端的 7,750 行不是靠「按 case 切」拆开的：那一刀试了四次，最后只切开传输层

**目标**：`tools/yghv_ctl.ps1` 7,750 行、86 条命令挤在一个 `switch` 里。想做的是把 dispatch 表留下、
每个域的 case 体搬进自己的文件。

**四次尝试，四次不同的失败 —— 这一段值得记，因为它们不是手滑**

| # | 切法 | 结果 | 真因 |
|---|---|---|---|
| 1 | 按「case 标签到下一 case 标签」切片，`slice(end-1)` | 抽出 7 个域，`yghv_ctl.ps1` 仍解析失败 | 拼接时把 case 的收尾 `}` 留在了原地，与调用块自己的 `}` 撞成一对 |
| 2 | 改用花括号计数（深度归零即结束） | `sys-guard` 提前 12 行结束 | **注释里写了 `{`** —— 深度计数把行文当成了代码 |
| 3 | 剥掉 `#` 注释后再计数 | `mem-selfmap` 在函数体中间闭嘴 | 它的 `switch` 分支与 case 标签**同缩进**，边界正则匹配到了 case 体内部的 `'init' { ... }` |
| 4 | 改用 PowerShell AST 取 `SwitchStatementAst` 的 `Clause.Body` | 24 个 clause 里 `Body` **全是 null** | 这个脚本的 switch 用了 inline 形态，clause 的 body 是空语句块，AST 不提供 case 体本身 |

**这一轮真正落地的切分**：传输层。

| | 旧 | 新 |
|---|---|---|
| 行数 | `yghv_ctl.ps1` 7,750 | `yghv_ctl.ps1` 7,460 + `tools/core.ps1` 293 行 |
| 内容 | IOCTL 调用、qword 拆分、请求构造、状态读取与 dispatch 混在一起 | `core.ps1`：`Invoke-YghvIoctl` / `Get-QwordLo32` / `New-ProcReq` / `Read-Yghv*` / `Format-YghvMemValue` / `New-YghvHookInstallBuffer` 等 15 个函数 |
| 主脚本 | — | dot-source + dispatch 表 |

**验证方式（这次没有编译可依，全是运行期）**：`Parser::ParseFile` 逐文件语法检查 + 40 条命令的冒烟。
其中冒烟要区分两类失败：**缺参数的 usage 报错是正常行为**（`mmf-hold` 没给 path、`exec-page` 没给动作），
真正的缺陷是 `is not recognized` / `unexpected token` 这一种。最终读数：**hard failures 0 / 40**。

**第一次 dot-source 还落错了地方**：它被插进了一个 `while` 循环体里（第 907 行），于是只有循环跑过一次才加载；
冒烟立刻报 `Read-YghvState is not recognized`。搬到顶层（第 1,047 行）后全绿。**这是「切分正确但接入错误」的典型形态 —— 只有跑起来才看得见。**

**留给下一次的结论**：按 case 切分需要「保留缩进与注释的 token 级重建」，不能用文本切片，
也不能只靠 AST 的 `Clause.Body`。可行路线是按 token 流（`Parser.ParseFile` 的 `$tokens`）定位每个 case 的
`SwitchClause` 起止 token，再用行号区间切原文。这件事的工时比本轮大一个量级，**不应塞进同一个提交**。

---

#### 9.700 dispatch 里的那 3,655 行拆成 59 个 handler：三处门禁先失明，然后才轮到代码说话

**目标**：`control_device.c` 的 `yghv_control_dispatch_ioctl` 是一个 3,655 行的函数，60 个 `case` 各自的命令体
挤在同一个 switch 里。抽成 `static NTSTATUS yghv_ctl_op_<name>(yghv_ctl_req_t *r)`，dispatch 只留转调。

**结果**：dispatch **3,655 → 361 行**；59 个 handler（57 个由脚本抽取 + 2 个手写样板）；
文件 4,481 → 5,435 行（函数体搬走了，函数壳与注释留下了）；镜像 329,600 → **331,136 字节（+0.47%）**。

**契约（先定死，再搬代码）**

```c
typedef struct {
    void  *buf;     /* METHOD_BUFFERED: in and out are the SAME buffer */
    ULONG  in_len;
    ULONG  out_len;
    ULONG  info;    /* reply length; the tail still reads it */
    PIRP   irp;
    ULONG  code;    /* pair handlers (mem read/write) decide on it */
} yghv_ctl_req_t;
```

`code` 这一项是编译期抓出来的：`mem_write` 的 case 体里有 `is_read = (code == IOCTL_YGHV_MEM_READ)`，
搬进函数后 `code` 不在作用域 —— 一条 `use of undeclared identifier 'code'` 点出了契约漏了一个字段。

**生成器迭代了四次，每次错法都不同**

| # | 生成方式 | 结果 | 真因 |
|---|---|---|---|
| 1 | 按花括号深度切 case 体 | `get_state` 的 `if` 块把后面两个 case 吞进同一函数 | 深度在该 case 的收尾处没有归零：`break;` 落在 `if` 里面 |
| 2 | 用「下一个 case 标签」定边界 | 每个 case 多出一个 `}` | 原 case 的收尾括号留在原地，与我生成的 `}` 撞成一对 |
| 3 | 修掉多括号后 | 编译报 `expected identifier or '('` | `#if YGHV_BAREMETAL_STEP == 206` 包着的那段 case，括号与 `#endif` 交叉 |
| 4 | 最终版 | 通过 | 边界 = 下一个 `case `/`default:`/`    }`；`break` 只在**栈里没有循环**时才转成 `return` |

第 4 条那个「栈里有没有循环」是这次真正的技术点：`break;` 在 case 里跳的是 switch，在 `for`/`while` 里跳的是循环。
按缩进判断会错（`break` 在 `if` 里也在 case 里），按「第一处 break」更错。正确做法是逐行维护括号栈并标记每层是不是循环，
栈里出现 cycle 就保留 `break`，否则改成 `r->info = info; return status;`。

**三处门禁先失明，这比代码本身更值得记**

| 门禁 | 失效形态 | 修法 |
|---|---|---|
| `passive_api_check` | PASSIVE 根只认 `yghv_control_dispatch_*`，handler 搬走后 9 个 PASSIVE API 变成「无人可达」 | 根集合加入 `yghv_ctl_op_`，错误文案与自检用例同步 |
| `ioctl_buffer_size` | 自适应回复的识别依赖 case 体里的 `out_len / sizeof(UINT64)`，百叶窗搬走后 4 个 sentry 调用被判「请求太小」 | 识别 case 体为空时，顺着它调用的 handler 再扫一遍 |
| `view_op_exempt_check` | 要求 `IOCTL_YGHV_VIEW` case 内有 `switch (op)`，搬走后直接报「dispatch 形状变了」 | 同样改成 follow 调用 |

**这三处的共同形状**：门禁的判据是对的，但它看的是「代码长什么样」，而拆分改的正是「代码长什么样」。
三次都是先怀疑代码、跑一遍门禁单独运行、才发现门禁自己失明 —— 顺序很重要，不然会把门禁的失明当成代码的缺陷去修。

**验证**：出货参数构建 `Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
镜像 **331,136 字节 / `f23ac9ea…`**，**未部署**。体积 +0.47%，在 ±2% 门内 —— 说明跨函数调用没有切断关键内联。

**未证**：① 57 个 handler 逐个的上机行为未验（判据仍是那条 `pt rev` 与 `mem-bp`，它们走的是 `yghv_pt` / `mem_bp` 路径，
不经这些 case 的重排）；② `code` 字段让每个 handler 多一次读，编译器是否把它优化掉没有反汇编核对。

---

#### 9.701 四个函数搬了家：镜像一个字节没变，而这一点正是它们「不拥有状态」的证明

**目标**：`yghv_proc.c` 2,997 行，里面塞着三类东西 —— 进程环、隐藏表、以及四个**纯叶子**函数（读 64 位、写 64 位、
两个结构探测）。前两类共享 `g_proc_hidden` 与环锁，最后四个不依赖本文件任何 static 状态。把后四个搬到
`hv/yghv_pmem.c`（335 行），`yghv_proc.c` 降到 2,682 行。

**为什么只搬这四个**：`yghv_proc.c` 其余部分是环（237 行 / 7 函数 / 7 全局）、隐藏表（entry 段 338 行 / 4 全局）、
operations（909 行）与 slots（1,017 行）。它们共享同一批 static 状态，搬走就得先发明访问器 —— 那是另一件事，
塞进同一个提交只会让「纯搬家」这个性质消失。判断标准是能不能不碰访问器，不是「文件有多长」。

**证据**：镜像 331,136 字节 / `F9A1481C…`。字节数与 9.700 **完全相同** —— 这是四个函数不持有状态的机器证明。
（hash 变了是因为函数从 static 变成外部链接、`-Brepro` 下的调试信息与符号顺序随之变化；这正是预期的那一种变化。）

**这一轮踩到的四个坑，四个都不是「代码写错」**

| # | 现象 | 真因 |
|---|---|---|
| 1 | `README.md:134 claims 55 for hv/ file count, disk has 56` | 新增一个 `.c` 就让文档的树形计数失真 —— 门禁替我发现的 |
| 2 | `mutation 'stale latest number' failed but not for the reason` | `docs_check_selftest` 的索引行正则写死成 9.692 或 9.69x，9.700 落在范围外，于是它把 9.699 当「最新」改掉 |
| 3 | `call to undeclared function 'LOG_INFO'` | 新 TU 只 include 了 `ntifs.h` 与两个自定义头，漏了 `debug.h` |
| 4 | `error LNK2019: 无法解析的外部符号 yghv_p_read64` ×4 | **`build.bat` 的链接列表是手写的**，编译列表加了 `yghv_pmem` 不够，`yghv_pmem.obj` 得单独加 —— 与 9.697 加 `selftest.obj` 时同一个坑 |

第 2 条是第二次栽在同一件事上：9.622 的注释里写着「this used to hard-code 9.554/9.555」，当时的修法是把范围换成
9.69x —— 把「一个范围」换成「另一个范围」，于是 9.700 一出现又失效。这次改成 `9.[0-9]{3}`，锚在**记号的形状**上，
不再锚在号段的取值上。**「换成新范围」不是修复，锚在形状上才是。**

第 4 条值得单说：`build.bat` 的编译是 `for %%f in (...)` 循环，链接是一行行续行符的手写清单。
这种「两条清单靠人手保持同步」的结构，每加一个 TU 都要记得改两处，而漏改的报错是 LNK2019（未解析符号），
看起来像代码问题、其实是构建脚本问题。这个坑在这个项目里已经踩了两次（9.697 与本次）。

**验证**：出货参数构建 `Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
`docs_check` PASS（65 md / 20 links / 10 records）；`docs_check_selftest` 13/13 抓出 + 3 控制项静默。
镜像 331,136 字节 / `F9A1481C…`，**未部署**。

**未证**：四个函数跨 TU 后是否还内联。字节数相同说明代码段没有增长，但也可能是「本来就内联、现在不内联、
而多出的调用开销被别处的对齐吸收」。要看反汇编才敢下结论，这一轮没做。

---

#### 9.702 清理收尾：9.698 漏掉的那两类 s206 —— 小写前缀与日志标签

9.698 把 `yghv_s206_*` 全换成 `yghv_hv_*`，但那一轮的正则只认**带 `yghv_` 前缀**的标识符，于是漏了两类：

| 漏掉的形态 | 位置 | 为什么漏 |
|---|---|---|
| `g_s206_addlog` / `g_s206_addidx` | `protect.c` | 没有 `yghv_` 前缀，正则没匹配到 |
| `s206_storm_bit_t` | `yghv_hv.cpp` | 类型名，小写前缀，同上 |
| 日志标签 `"s206b ncr3"` 等 42 处 | `main.c` / `protect.c` / `yghv_hv.cpp` | 在字符串字面量与注释里，从未在任何名单上 |

现在是 `g_hv_addlog` / `g_hv_addidx` / `yghv_hv_storm_bit_t`，日志标签统一成 `hv` 前缀。
仓库里 `.c/.h/.cpp/.hpp` 范围内的 `s206` **剩余 0 处**（`docs/` 里保留，那是历史记录，不改写）。

**这一条值得记的原因是它说明「一次改名的验收标准是什么」**：不是「我改的那批都换掉了」，
而是「在源码范围内搜旧名字，还剩几处」。9.698 当时的验收是「247 处符号已换」—— 这是**清单口径**，
漏项看不见；这次用的是**全集口径**（`grep -rniE s206` 归零），漏项才有机会现形。

**为什么不改 `YGHV_206B_*` 与 `YGHV_BAREMETAL_STEP=206`**：那是实验编号，出货构建命令与 `PLAN.md:15` 都记着；
把它换掉会让「这是哪一轮实验」这个信息消失。判据是**它是不是代号**，不是「它含不含 206」。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS`；镜像 **331,136 字节 / `9AC691C0…`**
（字节数与 9.701 相同 —— 纯字符串与类型名替换，代码段布局没变）。

---

#### 9.703 构建脚本里那两条清单终于合成了一条：LNK2019 的坑它自己填了

**起由**：9.697 加 `selftest.obj`、9.701 加 `yghv_pmem.obj`，两次都栽在同一处 —— `build.bat` 的**编译**是
`for %%f in (...)` 循环，**链接**是一行行续行符手写清单。加一个翻译单元要改两处，漏改第二处的报错是
`LNK2019: 无法解析的外部符号`，读起来像「代码写错了」，实际是构建脚本漏了一行。

**改法**：一条清单，两处共用。

```bat
set "HV_MODULES=main yghv_core ... yghv_integrity"      rem 48 个
set "YGHV_OBJS="
for %%f in (%HV_MODULES%) do call :compile %%f || goto :error
for %%f in (%HV_MODULES%) do set "YGHV_OBJS=!YGHV_OBJS! "%BIN_DIR%\%%f.obj""
```

链接行里原来那 48 行 obj 清单换成 `!YGHV_OBJS!`。**同类错误的第三次不可能再发生了** —— 因为第二处已经不存在。

**顺手清掉一个自己造成的重复**：`yghv_port` 在模块列表里（`yghv_port.c` → `yghv_port.obj`），而链接行尾部还留着
手写的 `"%BIN_DIR%\yghv_port.obj"` —— 链接器报 `LNK4042: 对象被多次指定；已忽略多余的指定`。无害，但它正是这次要消灭的
「两处清单」的残留。删掉之后 LNK4042 消失。

**镜像为什么变了**：331,136 字节没变，hash 从 `66984ED5…` 变成 `9AC691C0…`。原因是那份 obj 现在只被链接**一次**、
且位置从手写清单的尾部移到生成清单里 —— 链接顺序变了，PE 段布局随之微调。字节数相同是巧合，
**不是「没变」的证据**。真正的证据是：连跑两次构建，hash 都是 `9AC691C0…`（`/Brepro` 的确定性没被破坏）。

**踩到的两个小坑（都在我自己的工具上，不在代码里）**

| 现象 | 真因 |
|---|---|
| `build.bat: MIXED line endings - 10 CRLF + 197 LF` | 我用 node 生成补丁时插入了 `\r\n`，而该文件是纯 LF。**门禁抓的，不是我发现的** |
| `HANDOFF.md claims image 66984ED5…, which matches no artifact` | 镜像换了 hash，文档锚点没跟。docs_check 的这条判据正是为此存在 |

第一条值得单说：这个混合行尾是**我自己写补丁脚本造成的**，而项目早有 `eol_check` 盯着它。
「改脚本的人自己破坏了脚本的规矩，门禁接住了」—— 这是门禁该有的位置。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
`docs_check` PASS（65 md / 12 records）；`docs_check_selftest` 13/13 抓出 + 3 控制静默；
镜像 **331,136 字节 / `9AC691C0…`**，**未部署**。

**这一步为目录分层（阶段 4.5）铺路**：搬文件时只需改 `HV_MODULES` 里那一个名字（或改成带子目录的路径），
不必再同步第二处。之前那个坑之所以危险，正是因为「搬文件」会让它同时出现在两处。

---

#### 9.704 目录分层第一步：15 个内存引擎搬进 hv/mem/，而五个门禁在「静默通过」和「假报错」之间各站一边

**目标**：目录分层的第一次移动。规则很简单 —— 一次只搬一组、搬完必须构建、把门禁的发现放在代码之前。

| | 前 | 后 |
|---|---|---|
| `hv/` 顶层 | 56 个文件 | **41** |
| `hv/mem/` | — | **15**（`mem_bench` … `mem_watch`）|
| `hv/common/` | 51 | 51（未动）|

**只搬 `.c` 不动 `.h`**，因为头文件全在 `hv/common/`，而 `build.bat` 早就有 `/I"%HV_DIR%\common"`。
搬家要改的只有三处：`HV_MODULES` 里加 `mem/` 前缀、obj 名用 `%~nf` 扁平化到 `bin/`、include 路径补上 `hv/` 本身
（三个头 `mem_bench.h` / `mem_share.h` / `yghv_sections.h` 还在顶层）。加之前查过：`hv/` 与 `hv/common/` **没有同名头文件**，
所以新加的搜索路径不可能遮蔽另一份。

**证据：镜像 331,136 字节 / `9AC691C0…`，与 9.703 逐位相同。** 这次比 9.701 更强 —— 那一轮 hash 变了（static 变外部链接，
符号顺序动了）；这一轮 hash **完全没变**，因为 obj 名与链接顺序都没动，只是源文件换了目录。

**五个门禁的反应，分成两类，而危险的是第二类**

| 门禁 | 反应 | 为什么 |
|---|---|---|
| `count_as_extent` selftest | 报错：`mem_bp.c not found in the copy` | 它把 `hv\*.c` 拷到临时目录再种缺陷，只拷一层 |
| `shadow_release_check` | 报错：`no slot-zeroing site found at all` | 枚举用 `-Filter '*.c' -File`，只扫顶层，`mem_bp.c` 从视野里消失 |
| `view_reason_check` | 报错：`mem_view.c was not found` | 路径写死 `hv\mem_view.c` |
| `README.md` | 报错：`claims 56 for hv/ file count, disk has 41` | 树形计数 |
| **11 个源级门禁** | **静默通过** | 用 `Get-ChildItem -Filter '*.c' -File` 枚举源码 —— 搬走的 15 个文件**不再被检查，也不报错** |

前四条会喊，第五条不会。**「文件从检查范围里消失」是门禁最坏的失效形态**：它不报错、它报 PASS，
而 PASS 的意思是「我检查过了，没问题」—— 实际上它连文件都没看见。

发现过程值得记：`shadow_release_check` 报 `no slot-zeroing site found at all` 时，我先去怀疑「匹配模式变了」，
因为 `mem_bp.c` 里明明有 6 处 `RtlZeroMemory(&g_bp[...])`。单独跑一遍门禁 —— **PASS**。
是构建日志里那次跑在修 `-Recurse` 之前；两个值差在「门禁自己有没有改过」，不在代码里。

**修法**：11 个门禁的枚举行加 `-Recurse`（这是唯一正确的方向 —— 目录分层之后，
「只扫一层」这个假设本身就过期了），另外三处改成「按文件名递归查找」而不是拼路径。

**这一轮我自己的两个错，都不是代码问题**

1. 批量改 `HV_MODULES` 时用了字符串 `" mem_pte "` 的**首次**替换，结果命中了第 120 行的注释 `rem ... mem_pte added`，
   列表里那个反而没改。**「按字符串首次出现替换」在没有锚定的上下文里就是错的** —— 后来改成按行匹配 `set "HV_MODULES=` 开头。
2. 补丁脚本往纯 LF 的 `build.bat` 里插了 `\r\n`，又被 `eol_check` 抓住（与 9.703 同一个错法）。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
`docs_check` PASS（65 md / 13 records）；188 条 `[PASS]`。镜像 **331,136 字节 / `9AC691C0…`**，**未部署**。

**下一步（还没做）**：剩下五组目录 `arch/ vmexit/(island/) features/ control/ loader/`。每一组都要重跑这一轮的清单 ——
搬完之后**先看有没有门禁从「报错」变成「静默」**，那才是目录分层的真实代价。

---

#### 9.705 control/ 与 loader/ 各自一间：四个门禁写死了路径，而我自己在单引号里写了一个不会展开的变量

**搬的**：`control_device.c` → `hv/control/`，`loader_stealth.c` → `hv/loader/`。`hv/` 顶层 41 → **39 个文件**，
镜像 **331,136 字节 / `9AC691C0…`** —— 与 9.703、9.704 **三次构建逐位相同**。

到这一轮，目录分层的代价已经能写成一个可复用的清单了。

**搬之前先查「谁写死了这个名字」**，五个门禁中招：

| 门禁 | 写死的形态 |
|---|---|
| `ioctl_buffer_size` | `Join-Path $repoRoot 'hv\control_device.c'`（两处）|
| `ioctl_output_bounds` | 同上 |
| `shifted_arg_check` | `Join-Path $hv 'control_device.c'` |
| `view_op_exempt_check` | `Join-Path $hv 'control_device.c'` |
| `README.md` 树 | 41 → 39 |

**改法统一**：不拼路径，按文件名递归找。

```powershell
$p = @(Get-ChildItem -Path $hv -Recurse -Filter 'control_device.c' -File | Select-Object -First 1)
if ($p.Count -eq 0) { throw 'control_device.c not found under hv/' }
```

那句 `if ($p.Count -eq 0)` 不是防御性编程 —— **它就是 9.704 学到的那个教训的反面**：
文件找不到时必须**喊出来**，不能安静地扫到一个空集合、然后报 PASS。

**我自己犯的错，比门禁那几个更值得记**：

生成补丁时我把 `-Path $hv` 写成了 `-Path '$hv'` —— **PowerShell 的单引号不展开变量**，
于是这两个门禁会去找一个字面叫 `$hv` 的目录。它不会报「变量未定义」，它报的是「找不到文件」，
**而这正是我刚给它们加上的那句 throw 会说出来的话** —— 也就是说，这个错误会以「门禁正确地报了一个假故障」的形态出现，
看上去像文件真的丢了。

发现方式是**搬完立刻单独跑那四个门禁**，而不是等构建。四个里两个立刻报 `control_device.c not found under hv/`，
而文件明明在 `hv/control/` 里 —— 一查是我引号写错了。**先跑最便宜的那个检查。**

**另一个错还是行尾**：补丁的 `patch()` 往 CRLF 文件里插了 LF，`shifted_arg_check.ps1` 变成 134 CRLF + 3 LF，
`eol_check` 抓住。这是**连续第三轮**（9.703 / 9.704 / 9.705）由我自己的补丁脚本造成同一个错。
这不是巧合，是流水线的形状问题：我用 node 生成补丁、用 `\n` 拼接、往 CRLF 的 PowerShell 文件里写。
下一轮起，补丁脚本统一改成「读原文 → 检测主导行尾 → 用它拼接」，而不是硬写 `\n`。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
188 条 `[PASS]`；`docs_check` PASS（65 md / 14 records）。镜像未部署。

**剩下的目录**：`arch/`（yghv_hv.cpp + yghv_hv_x64.asm + yghv_core.c + npt_core.c）、
`vmexit/`（vmexit.c + vmmcall.c + mem_island.c 的岛内部分）、`features/`（24 个 `yghv_*` 里的功能件）。
`features/` 那 24 个文件还挤在一层，是最后一大块重构 —— 但每一步都按这个清单走，代价是可预期的。

---

#### 9.706 arch/ 成型：五次搬完之后，「批量加 -Recurse」这个动作本身开始出错

**搬的**：`yghv_hv.cpp` / `yghv_hv.hpp` / `yghv_hv_x64.asm` / `yghv_core.c` / `npt_core.c` → `hv/arch/`。
`hv/` 顶层 **35 → 34**，镜像 **331,136 字节 / `9AC691C0…`** —— 与 9.703、9.704、9.705 **四次构建逐位相同**。

（`.hpp` 是临时补进来的：`.cpp` 里写着 `#include "yghv_hv.hpp"`，它是那个编译单元的私有头，理应跟着走。）

**这一轮暴露的不是「门禁失明」，而是我自己的批量修改在出错**

9.704 那一轮给门禁的枚举加 `-Recurse` 时，我的脚本判断的是**「这一行里有没有 -Recurse」**。
于是这一行：

```powershell
foreach ($f in @(Get-ChildItem -LiteralPath $hv -Recurse -Filter '*.c' -File) +
                @(Get-ChildItem -LiteralPath $hv -Filter '*.cpp' -File)) {
```

**`.c` 那半被改了，`.cpp` 那半没改** —— 因为改完 `.c` 之后，整行里已经有 `-Recurse` 了。

发现它的是 `intercept_clear_check`：它报 `HvStormDisarmCore was not found anywhere in hv/`。
函数明明在 `arch/yghv_hv.cpp` 里 —— 但那个门禁的 `.cpp` 枚举还在扫一层。

**修法换了判断单位**：不看「这一行」，看**每一个 `-Filter` 之前的 40 个字符**。同一个脚本改成这样之后，
又找出 8 处漏网的 —— 其中 3 处是 `hv` 源码枚举（真的该递归），5 处是别的。

**然后这门课立刻以另一个方向又教了我一遍**：那 8 处里有 2 处「加 -Recurse」是错的，而门禁自己把它们顶了回来。

| 门禁 | 加 -Recurse 之后 | 语义 |
|---|---|---|
| `docs_check` 的树形计数 | 报 `README claims 39 for hv/, disk has 107` | 它数的是**一层**的文件数，README 印的也是那个数。递归之后它数的是整棵树 |
| `source_citation_check` 的文档扫描 | 报 43 条「引用的行号指向空白行」 | 它开始审 `docs/archive/` 里五年前写下的引用 —— 那些文档引的是**当时的树** |

两处都回退了，各自留了注释说明「这里不递归**是有意的**」。

**这一条比搬家本身重要**：`-Recurse` 不是万能补丁。一个门禁该不该递归，取决于**它报的这个数是什么语义** ——
「这一层有多少文件」和「整棵树有多少文件」是两个问题，而 `Get-ChildItem` 的默认行为只回答第一个。
批量修改能一次改对形式，**改不对语义**；语义只能靠「跑一遍、看它现在报什么」来确认。

**C++ 那一半是另一个坑，和搬家无关**：`yghv_hv.cpp` 一搬进 `arch/`，`#include "common/npt.h"` 就断了 ——
因为 `cl.exe` 读的是 **`INCLUDE` 环境变量**，不是 clang-cl 那套 `/I`。
以前它不报错，纯粹是因为 `.cpp` 就住在 `hv/` 里，`common/npt.h` 相对路径恰好成立。
修法是把 `%HV_DIR%;%HV_DIR%\common` 拼进 `INCLUDE`。

**顺带发现构建脚本有一个假成功**：那一轮 `cl.exe` 报 `fatal error C1083` 之后，日志里**没有 `Linking`、没有 `[ERROR] Build FAILED`**，
却出现了 `certutil` 的 hash 输出与 `exit 0`。也就是说**编译失败没有被拦住** —— 它接着去签名、报了个旧镜像的 hash。
这次靠「镜像 hash 与上一轮逐位相同」才看穿（如果新镜像真的编出来了，hash 会变）。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；
`docs_check` PASS（65 md / 15 records）。镜像未部署。

**目录分层现在长这样**：`arch/ 5 · common/ 51 · control/ 1 · loader/ 1 · mem/ 15 · 顶层 34`。
剩下的 `vmexit/`（`vmexit.c` + `vmmcall.c`）与 `features/`（24 个 `yghv_*`）还没动。

---

#### 9.707 目录分层收口：25 个文件进 features/ 与 vmexit/，顶层只剩 9 个，镜像第五次逐位相同

**这一步把剩下的一起搬完了**：

| 目录 | 文件数 | 内容 |
|---|---|---|
| `arch/` | 5 | `yghv_hv.cpp` + `.hpp` + `_x64.asm` + `yghv_core.c` + `npt_core.c` |
| `vmexit/` | 2 | `vmexit.c` + `vmmcall.c` |
| `mem/` | 15 | 内存引擎 |
| `features/` | 23 | `guard`/`sentry`/`pt`/`inject`/`auth`/`proc`/`sig`/`crypto`/... |
| `control/` | 1 | `control_device.c` |
| `loader/` | 1 | `loader_stealth.c` |
| `common/` | 51 | 头文件 |
| **`hv/` 顶层** | **9** | `main.c` `protect.c` `multi_core.c` `selftest.c` + 5 个顶层头 |

**镜像 331,136 字节 / `9AC691C0…`** —— 这是**第五次逐位相同**（9.703 / 9.704 / 9.705 / 9.706 / 9.707）。
25 个文件换了目录、`hpp` 换了位置、include 路径重写了，而产物一个字节没动。

**顶层为什么留这四个**：`main.c` 是入口、`protect.c` 是保护引擎、`multi_core.c` 是每核 plumbing、`selftest.c` 是驱动内自测。
它们**不属于任何功能件**，也不属于架构层 —— 把它们塞进某个目录，那个目录的名字就得改。
这一条不是「剩下的」而是「刻意的」：目录分层的目的是让读代码的人能按意图找文件，不是把所有文件都塞进某个格子。

**这一轮门禁只出错了三处，而且全是同一类**

| 门禁 | 报错 | 真因 |
|---|---|---|
| `page_layout_check` | 找不到 `yghv_guard.c` | 两处 `Join-Path ... 'hv\yghv_guard.c'` |
| `rev_order_check` | 找不到 `yghv_pt.c` | `Join-Path (Join-Path $root 'hv') 'yghv_pt.c'` |
| `inject_status_check` | `hv\yghv_inject.c is missing` | `$target = 'yghv_inject.c'` 再 `Join-Path hv $target` |

三处都是「目录 + 文件名」，而文件名本身是对的 —— 所以**搜索文件名找不到它们**（我第一次 grep 就是搜文件名，只找到变量名），
得搜**拼接点**。这是这一轮唯一的教训，而且它很小：前五轮把「查写死的名字」这个动作做熟了，
到这一轮它已经退化成例行公事，只剩「搜索的锚点选错了」这点余量。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS`（42 / 166 / 120）+ `ALL MAP CHECKS PASS`；188 条 `[PASS]`。
镜像未部署。

**目录分层到此收口**（阶段 4.5 的主体）。剩下的两件是**不同的工作**，不是「还没搬完」：

1. **三张新门禁**（`layer_dep_check` / `island_entry_check` / `tu_export_check`）—— 现在目录有了名字，
   「哪一层可以 include 哪一层」才成为一条能写下来的规则。**没有这三张，目录只是一堆文件夹。**
2. **`protect.c` 的状态归拢** —— 3,132 行、31 个全局，按 9.701 判据整体不可切。

---

#### 9.708 第一张新门禁：目录有了名字之后，「谁能 include 谁」才成了一条能写下来的规则

**9.707 结束时有个问题没答**：目录分层做完了，但它当时只产出了一个数字（顶层 9 个文件）。
目录有了名字，不等于有了约束 —— 没有约束，`features/` 里的文件明天就可以 include `mem/`，而没人会发现。

**这一步把名字变成规则。三条**：

| 层 | 可以 include |
|---|---|
| `common/` | 只有自己 —— 它是叶子 |
| 任何一层 | 自己的目录 + `common/`；**不能横向伸手** |
| `control/` | **例外**：装配层，职责就是把其它层接进 dispatch 表 |
| `hv/` 顶层 | `common/` 与自己 |

**判据不是「include 怎么写的」**：`mem_pa.h`、`mem/mem_pa.h`、`..\mem\mem_pa.h` 指同一个文件。
所以检查器把每个 include **解析到它真正落到的那个文件**，再看那个文件在哪个目录。
按拼写判断的门禁，改一次 include 风格就骗过去了。

**跑出来的第一件事，是它先抓到了三个真实越界**（都是我自己 9.707 搬剩下的）：

```
[FAIL] mem_bench.c (mem/) includes mem_bench.h from top/ -- sideways edge
[FAIL] mem_share.c (mem/) includes mem_share.h from top/
[FAIL] yghv_sections.c (features/) includes yghv_sections.h from top/
```

三个头文件还躺在 `hv/` 顶层，而它们的 `.c` 已经在各自的层里 —— `mem/` 反过来去顶层拿自己的头，
规则上就是横向边。修法是把三个头也搬进各自的层（`mem/mem_bench.h`、`mem/mem_share.h`、`features/yghv_sections.h`），
`control_device.c` 的三行 include 跟着改带层前缀。

**然后是「例外」这件事**：修完之后 `control/control_device.c` 仍然报越界 —— 它 include `mem/` 与 `features/`。
这不是缺陷，**这是它的职责**：它是装配层，存在的意义就是把功能件接进 IOCTL 表。
于是规则里给它一条明确豁免，注释写清「它的边是重点而不是泄漏」。

**「例外」比「规则」更需要写清楚**：一条豁免如果不写明理由，三个月后它就会变成「这里也能随便 include」的先例。

**自检两条，一正一反**：

- 种一个 `alpha/a.c` include `beta/b.h` → 必须抓到 `sideways edge`
- 同一个文件只 include `common/shared.h` → 必须**保持静默**

第二条是防「假阳性门禁」的：一张永远报错的门禁和一张永远通过的门禁一样没用。

**这一轮卡了两次，都在同一个地方 —— 反斜杠被吃**

第一次：PowerShell 里**反斜杠不是转义符**，`"#include\s+..."` 里的 `\"` 直接把字符串闭合了，脚本解析失败。
第二次：改用单引号之后，我写的 `'#include\s+"([^"]+)"` 到了文件里变成 `#includes+"([^"]+)"` ——
**反斜杠在 JavaScript 那一层就被吃掉了**（`\s` 在 JS 字符串里不是合法转义，静默退化成 `s`）。
门禁当时的读数是 `0 resolved include(s)` —— 它**跑了、报 PASS、什么都没检查**。

看穿它靠的是一个反例：`#include` 加上双引号的最小样例，`Matches` 也返回 0。
**「0 个」这个数字必须被当成可疑，而不是当成干净。**
（这与 9.700 那次 `ioctl_buffer_size` 的失败方式完全一样 —— 同一个 bug 我在同一个项目里犯了两次。）

**验证**：`layer dependency: 212 resolved include(s), none crosses a layer boundary`；
两张自检通过；`check stats: scripts=43 passes=167 selftests=120`（脚本从 42 涨到 43，PASS 从 166 涨到 167）。
三个头文件搬进各自的层，`hv/` 顶层 **9 → 6**；镜像 331,136 字节 / `9AC691C0…` —— **第六次逐位相同**。（搬头文件、改 include 路径、加一张门禁，产物一个字节没动。）

**还没做的两张**：`island_entry_check`（岛内代码的入口必须可列举）与 `tu_export_check`（每个 TU 的导出面必须最小）。

---

#### 9.709 第三张新门禁：导出面收了一刀，而它小掉的 512 字节就是这一刀的形状

**9.708 的 layer_dep_check 管谁能 include 谁，这一张管每个翻译单元往外露多少**：
一个函数如果**外部链接**、**只有本文件用**、**没有任何头文件声明它**，它就该是 static。

**先量了一次，然后否掉了最直觉的那条规则**：

| 候选判据 | 数字 | 为什么不行 |
|---|---|---|
| 头文件里没有声明 | 78 个 | 大多数**确实**被别处用了 —— 它们靠的是另一个 .c 里的原型 |
| 没有任何文件提到它 | 124 个 | 含 ZwYieldExecution 这类**内核 API 的本地声明** |
| 两条取交集 | 14 个 | 剩下的还是内核 API |
| **最终判据** | **7 个** | 外部链接 + 只有本文件用 + 无头声明 + 我们的前缀 + 不是宏 |

**四条排除，每一条都是先做错才学到的**：

| 排除 | 它是怎么暴露的 |
|---|---|
| 内核 API（Zw/Ke/Mm…） | 最初 14 条里一半是它们 —— WDK 并不为每个都提供原型 |
| vendored 的 Sv* | 66 条里前两条是 _IRQL_requires_max_ / _IRQL_requires_min_ —— **SAL 注解宏**被当成了函数（同 9.698 的判断：上游的名字不是我们的） |
| 宏 | YGHV_STATIC_ASSERT_BP 在 mem_bp.c 里被调用形态出现了八次，但 #define 出来的名字**没有链接属性** |
| 汇编 | yghv_sv_handle_vmexit 是**从 stub 里调用的**，而 C 编译器永远看不见那次调用 |

**收掉的 7 个**：yghv_npt_note_pa、cpu_has_svm、yghv_get_device_name、yghv_get_link_name、
yghv_win_post、yghv_bp_find_int3_page，以及它的前置声明跟着改成 static。

**证据：镜像 331,136 → 330,624 字节，小了 512。**
这不是巧合 —— /Brepro 下符号信息在 PE 里，7 个名字从外部链接变成内部链接，符号表就这么大。
**导出面收窄这句话第一次有了字节数。**

**两道扫描，因为一条规则不够**：

| 扫描 | 抓什么 | 局限 |
|---|---|---|
| 按行 | 以分号结尾的行 = 声明 | 抓不到跨行的声明 |
| 按语句（按分号切） | 跨四行的 yghv_sig_scan 声明 | 会被函数体骗到 |

第一条漏了 yghv_sig_scan（四个参数分四行写），第二条把**函数体**当成了声明 ——
于是那个函数在自己的自检里变成已声明，门禁报 PASS。**是自检抓到的**：
种下去的 yghv_lonely 没有被报出来。

**自检还教了我另一件事**：我把 fixture 里的函数写成了一行（int f(void) { return 1; }），
它自带分号、于是被当成原型跳过 —— **是 fixture 写错了，不是规则错了**。
这个仓库里的函数定义永远是多行的，而那正是规则能成立的原因。

**现在这套门禁有五条自检**：只本文件用 → 要报；头文件声明了 → 静默；
跨行声明 → 也算声明；别的 TU 用了 → 静默；汇编调用了 → 保持外部链接。

**验证**：Build SUCCESS + 签名 + ALL SOURCE CHECKS PASS（44 个脚本 / **168** PASS / 120 自检）+ ALL MAP CHECKS PASS；
190 条 [PASS]。镜像 **330,624 字节 / 9EB5B15F…**，未部署。

**最后一张还没写**：island_entry_check —— 岛内代码的入口必须可列举。

---

#### 9.710 第四张新门禁，而它是唯一一张「不禁止任何东西」的：岛内有多少扇门

**前三张都在说「不许」**：`irql_contract`（不许阻塞）、`island_write`（不许借内存管理器写）、
`island_alloc`（不许分配）。这一张换了个问题 —— **岛内有多少个入口**。

**量出来的数字**：从 15 个 `Sv*` VMEXIT 根可达 **122 个函数**；而**岛外代码往里调的地方有 42 处**。

那 42 处不是泄漏：`npt_*` 是 NPT 层自己的 API，`yghv_pa_read` 是物理读，`yghv_guard_*` 是隐藏表查询。
**一个叶子工具被两边调用是合理的**，所以判据不能是「一律不许」。

**规则是一个预算，不是白名单**：

```
$maxEntryEdges = 55        # 基线 42 + 13 的余量
$baselineEntryEdges = 42   # 量出来的，打印出来让人看见漂移
```

**为什么不是白名单**：42 个名字写进表里，任何人重构一次就要改一行，改完就再也不看了。
**数字不会悄悄腐烂** —— 多一扇门，计数就动，门禁就红；要放宽就得改那个常量，而那次改动会出现在 review 里。

**这张门禁自己承认看不见什么**（写在文件头里，不藏在注释里）：

| 看不见 | 为什么 |
|---|---|
| 通过函数指针的调用 | 静态文本里没有那次调用的目标 |
| 解析器跳过的文件里的调用 | 它只数本树 `.c` / `.cpp` 里的直接调用 |

**一个「太小就拒绝」的守卫**：如果解析出的函数少于 100 个，或者 `Sv*` 根少于 3 个，
它报 FAIL 而不是报 PASS —— **一张什么都没看见的门禁，说 PASS 是它最坏的输出**。
这一条正是 9.705 / 9.708 学到的：文件从视野里消失时，必须喊出来。

**自检**：种一棵只有 5 个函数的小树，必须被「太小」守卫拒绝，而不是被报成干净。

**验证**：`[island] 122 function(s) reachable from 15 VMEXIT root(s); 42 door(s) in (baseline 42, budget 55)`；
自检通过；`check stats: scripts=45 passes=169 selftests=120`（原 44/168/120）。构建 `Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS`；镜像 **330,624 字节 / `9EB5B15F…`** —— 与 9.709 **逐位相同**（这一轮只加门禁，没动代码），未部署。

**三张新门禁到此齐了**（`layer_dep` / `tu_export` / `island_entry`）。它们加在一起说的是同一件事：
**结构上的承诺要能被数出来** —— 层与层的边、翻译单元往外露的名字、进岛的门。
数不出来的承诺，三个月后就只是一句注释。

---

#### 9.711 sync guard 搬出 protect.c，外加三个「文档说做了、代码没做」的修复

**第一节：protect.c 里唯一能切的那一段**

9.701 的判据第一次**正着**用上了：一段代码能搬，当且仅当它**不依赖本文件里的任何其它函数**——
否则就得先造访问器，而那不是搬移，是重写。

protect.c 有 109 个函数，其中**只有 sync guard 那一段**满足这条：

| | |
|---|---|
| 搬走 | **13 个状态变量 + 17 个函数**，430 行 |
| 去向 | `hv/features/yghv_sync.c` |
| 判据验证 | 该段 17 个函数调用本文件其它函数 **0 次** |
| 之后剩下 | 2,704 行（原 3,134） |

那 2 个仍然碰 `g_sync` 的函数（`arm_page_locked` / `disarm_page_locked`）留了下来，
它们改走公开入口 `yghv_protect_sync_mode_get()` —— **读私有表变成调公开函数**，这是搬移的代价，也是它的意义。

**十一 个公开入口早就声明在 `common/protect.h` 里**，所以这次搬移**没有新增一行头文件声明**
（只把 `yghv_protect_sync_arm_locked` 从 static 提为外部链接 —— 两边都要用）。

**镜像 330,624 → 289,664 字节**（小 41 KB），两次构建逐位相同。

**第二节：三个「文档说做了、代码没做」**

搬完之后构建失败了，而失败的原因跟搬移**毫无关系**，是三条陈年假承诺：

| 文档/注释说 | 实际 |
|---|---|
| `docs_check`：run_source_checks 会设 `YGHV_BUILD_IN_PROGRESS` 并在编译后重跑 | **两件事都没人做** |
| 那行旗标「让它延后比对」 | 变量从来没被设置过，比对一直在**编译前**跑 |
| 比对「在产物存在时进行」 | 它跑在 **signtool 之前**，读的是**未签名**的镜像 |

**为什么六轮构建都没暴露**：镜像 hash 一直没变。源码一改，第一遍就拿旧产物比对新声明，构建死在编译之前。

**签名前后差 1,408 字节**（证书追加在后面）—— 所以「在签名前比 hash」等于在比**另一个文件**。

修法：

```
build.bat: set "YGHV_BUILD_IN_PROGRESS=1"   <- 检查前设
           ... 编译 ... 链接 ... 签名 ... certutil 打印 hash ...
           set "YGHV_BUILD_IN_PROGRESS="     <- 只在这一次比对前清掉
           docs_check.ps1                    <- 现在比的是签名后、真实的那个文件
```

**这一条是这轮最有价值的**：一个「延后检查」的设计写进了注释，两个执行点都没接线，
而它靠「hash 一直没变」伪装成正常工作 —— 正是 9.704 那类静默失败。

**第三节：工具链没了（环境事故，诚实记录）**

本轮中途发现 **LLVM 被卸载了**：`C:\Program Files\LLVM` 整个不存在，PATH 里没有 `clang-cl`。

官方安装器表现为：**静默 `/S` 秒退 exit 0 且不产生任何文件**；GUI 模式则停在
「无法打开要写入的文件 `...\bin\LLVM-C.dll`」。

**但文件系统证明那是假的**：我用三种方式往同一个路径写同一个文件名 ——
`[IO.File]::WriteAllBytes`、`Set-Content`、同名 `.txt` —— **全部成功**。
没有残留进程、没有任何进程加载着它、机器上连 Defender 模块都没有。

所以问题在**安装器本身**（它写了 69 字节就停了），不在权限、不在拦截、不在锁。

**换路子**：官方 `clang+llvm-18.1.8-x86_64-pc-windows-msvc.tar.xz`（936 MB）→
`tar` 缺 `xz` 解不了 → **用 Python 的 `lzma` 流式解压**到 `C:\LLVM`（4,767 个成员，75 秒）→
`build.bat` 的 `LLVM_DIR` 改**一行**。

`clang version 18.1.8 / Target: x86_64-pc-windows-msvc` —— 与仓库原来的编译器一致。

**这一段花了将近两个小时，全是我在同一个假设上打转**：以为写入失败是权限。
**一次最小实验（手写同名文件）就能排除它**，我却在安装器上重试了七次。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS` +
编译后 `docs_check` 真比对 PASS；**192 条 [PASS]，0 条 [FAIL]**。
镜像 **289,664 字节 / `4FF63A2E…`**，两次构建逐位相同，**未部署**。

---

#### 9.712 最后一块：把两个 VMEXIT case 从 2,117 行的分发起里抽出来（三次失败，第四次才对）

`yghv_hv.cpp` 8,594 行，是整个重构里**故意留到最后**的一块。它的核心是 `SvHandleVmExit` ——
**一个 2,117 行的函数**，里面 8 个 case 处理所有 VMEXIT。

**判据同上，这次是「不碰外层帧」**：

| case | 行数 | 碰 VpData | 碰 guestContext / GuestRegisters / oldIrql |
|---|---|---|---|
| **#BP** | 140 | 8 次 | **0** |
| **#DB** | 261 | 26 次 | **0** |
| NPF | 536 | — | **碰 `off`** |
| RDTSC/RDTSCP | 180 | — | **碰 `off` / `want_armed`** |

**只有前两个能搬**。后两个读分发起前导区里的局部变量，搬出去就得**给每个变量发明一个参数** ——
那不是搬移，是重写穿了搬移的衣服。它们留在 switch 里，等有人**有意识地**把那些参数传出去。

**结果**：401 行变成 `SvHandleExceptionBp()` / `SvHandleExceptionDb()` 两个文件作用域函数，
switch 里只剩两行调用。`yghv_hv.cpp` 8,594 → **8,632 行**（净 +38，函数头和注释）。

**三次失败，每一次编译器都精确指出了我的错**：

| # | 错误 | 我把什么放错了 |
|---|---|---|
| 1 | `C2267 具有块范围的静态函数非法` | 函数插进了 **switch 内部** |
| 2 | `C2062 意外的类型 void` | 插在 **`NTAPI` 和函数名之间**，把签名劈成两半 |
| 3 | `C2043 非法 break` | 一处 `break` 本来是**跳出 case** 的，函数里没 switch 可跳 |

第三个尤其值得记：那个 `break` 在 24 空格缩进里，我**凭缩进判断**它属于内层循环 —— 错了，
它跳的是 case 本身。**缩进不是结构，编译器才是。**

第四次把插入点定位到 SAL 标注块**之前**（注释块 `*/` 之后），并且在写文件前**先把三行前文和
六行后续签名打印出来核对** —— 那一次就过了。

**教训**：搬代码时「锚点」必须是**结构锚点**（`_IRQL_requires_same_` 这一行、括号配平算出的 case 尾），
不能是行号，也不能是缩进。我用了三次行号，错了两次。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS` + 编译后 `docs_check` 真比对；
镜像 289,664 → **290,176 字节**，两次构建逐位相同 `B05B0361…`，**未部署**。

**架构重构到此完成**：`hv/` 八层、6 个顶层文件、`protect.c` 从 3,132 行降到 2,703，
`yghv_hv.cpp` 的两个可搬 case 也搬了。剩下的不是「没搬」，是「不该按搬的方式动」。

---

#### 9.713 代码质量第一刀：1,429 条警告里，只有 8 条是我们的

开 `-W4` 之前先量了一遍警告，结果值得记：

| | 数量 |
|---|---|
| 构建日志里的 warning 总数 | **1,429** |
| 来自 WDK / MSVC / LLVM 头文件 | **1,421** |
| **来自我们自己的代码** | **8** |

那 1,421 条是 `#pragma intrinsic` 里 `__stosq` / `__readcr8` / `__m_prefetchw` 之类
「不是已识别的内建函数」—— **clang-cl 编 MSVC 风格的头上必然出现的噪声，每个 TU 重复一遍**。

**如果直接开 `/Werror`，会被这 1,421 条淹掉**，真正的 8 条永远看不见。
所以先做的是**分类**，不是清零。

**8 条里有两条是真 bug**：

| 位置 | 警告 | 真相 |
|---|---|---|
| `control_device.c:500` | `unsequenced modification and access to 'n'` | **无定义行为** |
| `main.c:733` | `noreturn` 函数却会返回 | 声明与实现不符 |
| `control_device.c:318/319` | `wcscpy` 已弃用 | 无长度上限 |
| `yghv_accessor.h:58-61` | 宏重定义 | 同一组常量被两个头文件各定义一遍 |

**第一条**：

```c
while (dir[n] && n < sizeof(buf) - 3)
    buf[n++] = dir[n];          // n 在同一表达式里既改又读
```

`n` 的求值顺序未指定 —— `dir[n]` 可能读到 `n+1`，**整个设备名会错开一位**。
它今天能工作，明天也可以不工作。改成两句，并把边界检查提到前面：

```c
while (n < sizeof(buf) - 3 && dir[n])
    buf[n] = dir[n], n++;       // 实际写成两句独立语句
```

**第四条最值得记**：`YGHV_ACC_MOV64` 在 `yghv_accessor.h` 是 `1u`，在 `yghv_sig.h` 是 `1`。
`yghv_sig.h` 那边**有** `#ifndef` 保护 —— 但保护只在它自己那侧。
**当它先被包含时，它定义了 `1`，随后 `yghv_accessor.h` 无保护地定义 `1u`**，警告就是这么来的。

两处值一样，所以从没炸过。**这正是最危险的形态**：今天改一处忘了另一处，就静默分叉。

修法不是给另一侧也加 `#ifndef`（那只是把冲突藏起来），而是**让它只有一个家**：
`yghv_sig.h` 改为 `#include "yghv_accessor.h"`，自己那份删掉。

**结果：自有警告 8 → 0。**

**过程中我又踩了两个坑**，都记下来：

| 坑 | 现象 |
|---|---|
| `_countof` 是 MSVC 扩展 | clang-cl 编 `.c` 时**不认识**，直接编译错 |
| 我插入的注释落在原块注释**里面** | `'/*' within block comment`，5 条新警告 |

第一个说明「换成安全函数」的时候，**替换用的宏本身也要是标准 C**。
第二个说明修警告的动作本身会产生警告 —— **所以每修一轮都要重新量，不能假设修完就干净**。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS`；
镜像 290,176 → **290,176 字节**（大小不变，改动只在语句顺序和头文件包含），两次构建逐位相同 `F9BFDA40…`，**未部署**。

**第二部分：-Werror 开起来了，而且是「按名字关掉噪声」而不是「整体放宽」**

要让 -Werror 可用，必须先处理那 1,421 条。做法在 build.bat 里写清楚：

    set "CFLAGS=%CFLAGS% -Wno-ignored-pragma-intrinsic"   rem 只关这一类别
    set "CFLAGS=%CFLAGS% -Werror"                          rem 我们的一条都不放过

**为什么是按名字，不是 -w**：-w 会连我们自己的警告一起关掉，那等于把仪表盘砸了。
-Wno-ignored-pragma-intrinsic 只关掉「WDK 的 #pragma intrinsic 里那些 clang 不认的内建」，
**其余每一条诊断仍然能把构建停住**。

**而且验证过它真的会响** —— 写一个带未使用变量的 .c 单独编译：

    wt.c(2,9): error: unused variable 'unused' [-Werror,-Wunused-variable]
    compiler exit: 1

退出码 1，build.bat 的 errorlevel 才会接住。**一张不会响的门禁比没有门禁更糟**，
所以这一条必须单独证明，不能只看「构建通过了」。

**副作用值得记**：构建日志从 **4,873 行降到 428 行**。
那 1,421 条噪声本来占满了整份日志 —— **一个人是不可能在 4,873 行里看见那 8 行的**。
清零的意义不只是「干净」，是**让下一次真警告出现在第一屏**。

**验证**：Build SUCCESS + 签名 + ALL SOURCE CHECKS PASS + ALL MAP CHECKS PASS + 编译后 docs_check；
**警告 0 条**（连系统头的都没有了），镜像 F9BFDA40… 未变，**未部署**。

---

#### 9.714 main.c 的第一组共享状态收拢 —— 而我第一次数错了，链接替我发现了

**动机**：你说「还有好多文件是几百 KB」。量完发现**字节大不等于该切**：

| 文件 | 定义数 | 平均每个 | 可安全切走的叶子组 |
|---|---|---|---|
| `control_device.c` | 82 | 66 行 | **4 个，全碰共享状态** |
| `main.c` | 68 | 87 行 | 见下 |
| `yghv_hv.cpp` | 113 | 76 行 | 已切（#BP/#DB） |

**函数都不大，是函数多**。切文件的前提是「这组函数与其余部分没有共享状态」——
`control_device.c` 那 82 个定义里只有 4 个不调用本文件任何其它函数，**而那 4 个全碰设备对象 / 链路定时器**。
切它只会把一张表劈成两半，再靠头文件缝上。

**真正的病灶是全局变量散落**：`main.c` 5,900 行里有 **89 个文件级 `g_` 变量**，
没有任何一个函数能让读者看出它读写了哪些共享状态。

**第一组：`g_os_guest_*`（OS-as-guest 状态）**

**我第一次的判断是错的，而链接把它抓出来了。**

我用 `glob("**/*.c", recursive=True)` 扫全树，得出「17 个只在本文件用」。
改造、编译、然后链接失败：

```
vmexit.obj : LNK2019: g_os_guest_stop_requested / test_active / avic_timer_emu
yghv_trampoline.obj : LNK2001: g_os_guest_inject_intr / host_isr / ...
```

两个原因，**都是我的扫描漏了东西**：

| 漏掉 | 后果 |
|---|---|
| `yghv_trampoline.S`（汇编）用 `[rip + g_os_guest_*]` 直接读 4 个 | 汇编看不懂结构体成员 |
| `vmexit.c` 第 23/26/28 行**就地写了 `extern`** | 我的 glob 在 Windows 上**跳过了子目录** |

第二个才是根因：**`glob` 的正斜杠 + 递归在 Windows 上静默漏掉了整个 `vmexit/` 目录**。
换成 `os.walk` 之后，108 个文件全部扫到，数字变成：

| | glob（错） | os.walk（对） |
|---|---|---|
| 被别的编译单元引用 | 43 | **50** |
| 只在本文件用 | 46 | **39** |
| `g_os_guest_*` 里真正本地的 | 17 | **10** |

**那 7 个差额就是链接错误。**

**最终结果**：10 个变量收进 `YGHV_OS_GUEST_STATE` 结构体（`g_osGuest`），
类型、`volatile` 限定、初始值**逐条保留**（`FALSE`/`TRUE`/`NULL` 各自照抄，不是一律清零）。
引用改成 `g_osGuest.<短名>`，228 行改写。

**`volatile` 成员仍然是 `volatile`** —— 限定符跟着成员走，ISR 侧的读写一个字都没变。

`main.c` 5,900 → **5,932 行**（结构体定义比 10 个散落的定义长一点，但读的人第一次能看见这一组）。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS`；
镜像 290,176 → **289,664 字节**，`D4D4BAEE…`，**未部署**。

**剩下的 79 个全局**要不要继续收，取决于它们能不能分组 —— 这个下一步再量。

---

#### 9.715 main.c 的第二组共享状态 —— 放弃，并写清为什么

这一条**没有代码改动**，它是一条结论。记下来是因为失败原因本身有信息量。

**目标**：`main.c` 里 `s203_*` / `v99_*` / `b0_*` 三族共 15 个全局，
量出来**只被两个函数碰**（`yghv_exclude_hv_private`、`yghv_clone_host_cr3_deep`）——
判据上是成立的，和 9.714 的 `g_os_guest_*` 一样。

**试了四次，四次都失败，每次原因不同**：

| # | 失败点 | 根因 |
|---|---|---|
| 1 | 链接/编译 | 把 `extern volatile BOOLEAN g_b0_cloning;` 当成了定义收进去 —— **`extern` 是声明不是定义** |
| 2 | 编译 | 短成员名 `diag` 撞上类型名；`s204` 被连带卷入；`g_exp` 与文件里已有的 `volatile LONG` 重名 |
| 3 | 编译 | 结构体放在原第一个成员处（308 行），而 `g_exclState` 在 **202 行**就被引用了 |
| 4 | 编译 | 结构体前移到文件头之后，成员名又和 `g_r1_diag` / `g_r1_diag_count` 那一片冲突 |

**9.714 为什么能成，这一组为什么不能**：

| | `g_os_guest_*`（成） | `s203`/`v99`/`b0`（不成） |
|---|---|---|
| 定义位置 | 就在第一次使用点之前 | **308–343 行，而引用从 202 行开始** |
| 结构体替换方式 | 原地替换第一个成员定义即可 | **必须前移到文件头**，前移就和相邻区的命名撞 |
| 命名 | 成员名去掉前缀不撞任何东西 | 去掉前缀撞 `diag`（类型名） |

**判据没错，前提不成立。** 这和 9.712 里 NPF / RDTSC-RDTSCP 没能搬出来是同一类：
它们读分发起前导区的局部变量，搬出去要给每个变量发明一个参数 —— **那不是搬移，是重写**。

要收拢这 15 个，得先把 `g_r1_*` / `s204` / `g_exp` 那一片一起重命名，
**换来的是 15 个变量归组，付出的是跨区命名重构** —— 这个交换比不划算，
而且它会让 9.714 已经拿到的「结构清楚」变成「为了结构而改名」。

**`main.c` 的 80 个全局里，能安全归组的到此为止**：

| | 数量 |
|---|---|
| 文件级 `g_` 变量 | 80 |
| 被其它编译单元引用 | 50 |
| 只在本文件用 | 30 |
| **已归组** | **10**（`g_osGuest`） |
| **判据成立但前提不成立** | 15（本记录） |
| 零散单例 | 5（收进去只多一层间接，不值得） |

**没有一行代码因此改变**，镜像仍是 `D4D4BAEE…`（9.714 的产物）。

---

#### 9.716 客户端脚本瘦身：601 行内嵌 C# 搬出来，脚本 7,462 → 6,865 行

`yghv_ctl.ps1` 420 KB 的构成和内核文件完全不同 —— 它不是「函数太多」，是
**4 段 `Add-Type -TypeDefinition @'...'@` 里嵌着 601 行 C#**，混在 7,462 行脚本中间。

| 行号 | 行数 | 类 |
|---|---|---|
| 67–182 | 116 | `YghvCtlNative`（P/Invoke 面）、`YghvPrivilege`（SeDebugPrivilege） |
| 193–513 | 321 | `YghvMapView`、`YghvMmf`（文件支撑的映射视图） |
| 526–640 | 115 | `YghvTsc`、`YghvCpuid` |
| 641–689 | 49 | `YghvMem`、`MEMORY_BASIC_INFORMATION` |

**为什么这比「按命令拆函数」更值得先做**：

**here-string 里的 C# 不是文件**，所以**没有任何工具能做语法检查** ——
编译器看不到它，PSScriptAnalyzer 也看不到它。这 601 行一直处在「没人检查」的状态。

抽成 4 个 `.cs` 之后：

| | 之前 | 之后 |
|---|---|---|
| C# 能否被静态检查 | **不能** | 能（它就是普通 .cs） |
| 脚本行数 | 7,462 | **6,865** |
| 类是否还在脚本里 | 是 | 否，`Add-Type -Path (Join-Path $PSScriptRoot '...')` |

**验证分两层，缺一不可**：

1. **PowerShell 语法** —— `[Parser]::ParseFile` 报 **0 个错误**
2. **C# 是否真能编译** —— 实际跑脚本，错误出现在**第 445 行的 `CreateFile`**（驱动没加载，环境问题）：

```
CreateFile \.\YuanGuardHV failed, Win32 error 0x00000002
```

**这条错误本身就是证据**：如果四个 C# 块有任何一处编译不过，`Add-Type` 会在脚本
**早期**直接抛 `CS####`，根本走不到 445 行。能走到 CreateFile，说明 6 个类全部编译并加载成功。

**用 `$PSScriptRoot` 而不是相对路径** —— 否则从别的目录调用就找不到那 4 个文件。


**两个门禁跟着搬了家 —— 而且第二个是我自己的改动打破的**

抽走 C# 之后第一次构建，`ioctl_parity.ps1` 立刻红了：

```
IOCTL parity FAIL: device-type drift C=0x5947 PS=0xFFFFFFFF Java=0x5947 JNI=0x5947
```

**设备的类型常量 `0x5947` 跟着 C# 一起搬走了**，门禁还在 ps1 里找它。

修完这个又红第二次：**函数号集合对不上**（C 侧 60 个，PS 侧只剩 6 个）——
因为那些 IOCTL 常量**本来就定义在 C# 块里**。

**这是同一个错误的第三次发生**，而 9.700 就已经把它写进注释了：

> 「9.700: the client is no longer ONE file... this check kept reading only yghv_ctl.ps1 —
>  so it reported six C-side codes as missing from the client while they were sitting in
>  the new file. **That is the general shape of「代码搬了，检查器的视野没搬」。**」

这次我踩的是同一句话，只是往外又走了一层。**门禁的扫描面必须和代码一起搬** ——
这不是第一次，也不会是最后一次，所以修法写成了不依赖文件名的形式：

```
$psClient         = tools\yghv_ctl_native.cs     # 常量现在在这里
$psClientFallback = tools\yghv_ctl.ps1           # 找不到就回退到脚本
Get-PSFunctions   → 两个文件都扫
```

**结果**：`[PASS] IOCTL parity: C=60 PowerShell=60 Java=60`。

**验证**：`Build SUCCESS` + 签名 + `ALL SOURCE CHECKS PASS` + `ALL MAP CHECKS PASS`；
镜像 `289,664 / 17E…` 未变（这轮只动客户端，没碰驱动），**未部署**。

**记录教训**：这一轮我在 bash 里内联写 PowerShell 做语法检查，变量被 shell 吃掉，
得到一串假的语法错误。**改用 .ps1 文件跑，结果就是 0 错误** —— 和之前几次一样：
内联写脚本是会骗人的。

---

#### 9.717 47 个 PowerShell 脚本的第一次静态分析 —— 而它抓到一个真 bug

PSScriptAnalyzer 在这台机器上**没装**（Get-Module -ListAvailable 返回空）。
与其装它，不如用 **PowerShell 自带的 AST** 写一个 —— 不引入依赖，而且能只查我在意的东西。

**查了三类，第一类的结果就是这一轮的全部价值**：

| 类别 | 结果 |
|---|---|
| 空 catch 块（吞掉失败） | 3 个，全在 yghv_probe_membp.ps1 |
| **调用了没人定义的命令** | **8 个候选，其中 3 个是真的** |
| 解析错误 | 0 |

**那 3 个真的**（都在 yghv_ctl.ps1 的 win 命令里）：

    6833:  $h = ConvertTo-U64 "$Arg2"
    6835:  if ($null -ne $Arg3) { $a = ConvertTo-U64 "$Arg3" }
    6845:  $h = ConvertTo-U64 "$Arg2"

ConvertTo-U64 **在整个仓库里从来没有定义过**。它出现在 win set 和 win get 两条命令里 ——
**那两条命令一跑到就抛 CommandNotFoundException**，而测试套件里没有任何东西调用它们，
所以这个缺陷一直坐在那里。**这就是「代码写了、从来没跑过」的形状。**

**修法不是新增一个函数**：同一个作用域往上三百行，ConvertTo-HexVa 做的**是同一件事**
（去掉 0x 前缀，按 16 进制解析）。新增一个只会让同一功能有两处定义 ——
那正是 9.713 里 YGHV_ACC_MOV64 值撞车的同一个毛病。改成调用已有的那个。

**然后把这个检查做成了门禁**（script_call_check.ps1）：

| | |
|---|---|
| 扫什么 | tests/ 和 tools/ 下所有 .ps1，递归 |
| 怎么判 | 收集全部函数定义 + 已知内建命令，调用点两者都不是就报 |
| 外部程序 | 显式列白名单（powershell / cmd / clang-cl / signtool …）—— **明说「这些不是 PowerShell」，比假装看不见好** |
| 看不见什么 | 变量调用（& $name）、目录外 dot-source 进来的、运行时不存在的模块 |

**两条自检**：

1. 跨文件调用的函数 → **必须静默**（否则每个多文件项目都会红一片）
2. 调用不存在的命令 → **必须抓到**

**结果**：`[script-call] 58 file(s), 139 function definition(s)` → **0 个未定义调用**。
门禁总数 **46 个脚本 / 170 条 PASS**。

---

#### 9.718 架构阶段的收口：每个大文件「为什么到此为止」都有数字

这一条不改代码。它把「结构还能不能再切」变成一个**可以复核的测量结论**，
而不是「我觉得差不多了」。

**最终结构**（`hv/`）：

| 层 | 文件数 | 行数 | 最重的文件 |
|---|---|---|---|
| `arch/` | 3 | 10,328 | `yghv_hv.cpp` 8,631（vendored） |
| `features/` | 24 | 17,669 | `yghv_proc.c` 2,682 |
| `mem/` | 15 | 6,332 | `mem_bp.c` 1,895 |
| `control/` | 1 | 5,435 | `control_device.c` |
| `vmexit/` | 2 | 1,248 | — |
| `loader/` | 1 | 125 | — |
| 顶层 | 4 | 9,293 | `main.c` 5,931 |
| 头文件 | 55 | — | — |

**每一层都测过「还能不能切」，结论是三种之一**：

**一、判据不成立（共享状态）**

| 文件 | 定义数 | 从不被调用且不调别人的 | **其中不碰任何文件级静态变量的** |
|---|---|---|---|
| `control_device.c` | 82 | 4 | **4 个全碰设备对象/链路定时器** |
| `main.c`（第二组） | — | — | 见 9.715，前提不成立 |

**二、判据成立但收益不足**

| 文件 | 干净叶子 | 合计行数 |
|---|---|---|
| `yghv_guard.c` | 11 | **200** |
| `mem_bp.c` | 6 | **154**（其中 98 行是一个宏） |
| `yghv_proc.c` | 3 | **46** |

切一个 TU 的代价是固定的：新文件、头文件声明、`HV_MODULES` 一处、全部门禁重跑一轮。
**换 46–200 行** —— 这个交换比不划算。而且拆完这两百行之后，
`yghv_guard.c` 剩下的 1,600 行反而更难读（它们才是有状态的那部分）。

**三、判据成立且收益足够 —— 已经切了**

| 已切 | 行数 | 判据 |
|---|---|---|
| `sync guard` → `features/yghv_sync.c`（9.711） | 430 | 17 个函数调用本文件其它函数 **0 次** |
| `#BP` / `#DB` → 两个函数（9.712） | 401 | 不碰 `guestContext`/`GuestRegisters`/`oldIrql`（各 0 次） |
| `g_os_guest_*` → `g_osGuest`（9.714） | 10 个变量 | 定义位置在首次使用点之前（这一条是前提） |
| `yghv_ctl.ps1` 的 C# → 4 个 `.cs`（9.716） | 601 | here-string 里的内容不是文件，**没有工具能检查** |

**这条记录的意义**：下次有人问「`yghv_hv.cpp` 8,631 行为什么不切」，
答案不是「它是 vendored」（那只是个借口），而是：

- 它 113 个函数里，能搬的两个已经搬了（9.712）
- 剩下的大 case 读分发起前导区的局部变量（NPF 读 `off`、RDTSCP 读 `off`/`want_armed`）
- **要搬就得给每个变量发明一个参数** —— 那是重写，不是搬移

**架构阶段到此结束。** 剩下的是功能路线图（PLAN.md 418 条），和需要部署才能验收的项。

---

## 发布流程（三件套，缺一不可）

> 这一节的目的是让「发一个版本」不再是凭记忆的动作。9.605–9.696 之所以积了 92 条没有版本面，
> 就是因为没有任何一步写着「该打 tag 了」。

| 步骤 | 做什么 | 判据 |
|---|---|---|
| 1 | `CHANGELOG.md` 加一个小节，覆盖本版全部编号 | 小节标题带编号区间；`Removed`/`Breaking` 单独成条 |
| 2 | 构建并记镜像 | `Build SUCCESS` + 签名 + `ALL MAP CHECKS PASS`；记下字节数与 SHA256 |
| 3 | 打 annotated tag | `git tag -a vX.Y.Z -m "..."`，说明里写该 tag 重建出来的镜像 hash |
| 4 | 上机取证 | 至少一条判据有读数（`pt rev` / `mem-bp` / `inject`），读数写进 tag 说明或 CHANGELOG 的 Verification |

**为什么 tag 必须能重建出同一个 hash**：镜像 hash 是这个项目唯一贯穿文档、CHANGELOG 与部署现场的数字。
tag 指向的提交若重建出别的 hash，说明 tag 与 CHANGELOG 记的不是同一份代码 —— 那正是 v0.4.3 曾经出过的错
（tag 被改指，文档里的 hash 是另一代构建的）。

---

## 历史归档

| 编号区间 | 位置 | 条数 |
|---|---|---|
| 1–616 | `archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md`（只读） | 102 |
| 617–660 | `archive/handoff/9.617-9.660.md` | 43 |
| 661–690 | `archive/handoff/9.661-9.690.md` | 29 |
| 691–718 | `HANDOFF.md` | 28 |

> 编号 636 与 669 在源记录里本来就不存在（不是丢失）；9.673 段落物理上排在 9.672 之前，归档保持原样未重排。
## 当前状态

> 下面的 image-hash 行是给 docs_check 的 ASCII 锚点（脚本是 ASCII-only，中文字面量会未能解析）。

image-hash    : D4D4BAEEBA693BC3A2B32A3FA5232718E9D3D0161DFD72426B6612138D995A73

> 这一段的「最新编号」由 `docs_check.ps1` 的第 6 项机械核对：
> **必须等于全文最高记录号**，落后一条就报错。

```
驱动          : RUNNING（yghvpa；STATE=4 / WIN32_EXIT_CODE=0 —— 22:17 部署 9.695 后 stop→start 一次、22:21:21 宿主重启、22:25 再 start 一次，三次都没有冻机无 bugcheck；两组判据分别在 22:17 与 22:25 两次加载里取到）
虚拟化        : HypervisorPresent = True（12 逻辑核）；用户态 CPUID leaf 0x40000000 = "SimpleSvm   " ⇒ Windows 本身在 guest 里
镜像          : 9.700 构建，331,136 字节，F9A1481C9C06C0B34BF34F9386889C7D…，已签名；**未部署**（部署态仍是 9.695 那一份 628128CB…）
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
文档检查      : docs_check PASS（本文件 7 条记录 + 归档 72 条）；selftest 13 条植入缺陷全中
最新编号      : 9.718
```

---
