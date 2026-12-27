# U-02-b npt_retire_reclaim / reserve 路径静态审计（A1-A4）

> 任务：t2（U02-b，attempt 1）。**只读审计**，未改动任何 `hv/`、`tests/`、`docs/` 源文件；
> 新增文件仅本报告与 `work/u02/`。所有缺陷以 finding 登记 + 最小修复建议，等 captain 裁定。
> 审计对象：`hv/arch/npt_core.c` 的 `retire_reclaim` / `reserve_topup` / `give_back` / `take`，
> 以及与它们同一事务的 `npt_split_4k_safe` / `npt_split_publish` / `npt_merge_4kb_to_2mb` / `npt_cleanup`。

## 0. 方法与实测口径

- 提取器与调用图闭包用 `tests/tools/Yghv.CScan.psm1`（`irql_contract_check.ps1`、`passive_api_check.ps1` 用的是同一实现），
  根集口径与两个门禁一致：VMEXIT 根 = `^Sv` 大小写敏感（`tests/irql_contract_check.ps1:105`），
  PASSIVE 根 = `DriverEntry|DriverUnload|SvDriverUnload|yghv_control_dispatch_*|yghv_ctl_op_*`（`tests/passive_api_check.ps1:69`）。
- 实测规模：`definitions=1020`、`Sv* roots=17`、`island=143`、`PASSIVE 可达=786`。
  脚本与原始输出：`work/u02/probe_reachability.ps1`、`work/u02/probe_island2.ps1`、`work/u02/probe.log`。
- 三个静态门禁 + `source_citation_check.ps1` 的实跑结论见 §6（日志 `work/u02/gate-*.log`）。

## 1. 结论表

| 项 | 结论 | 一句话依据 |
|---|---|---|
| A1 PASSIVE-only 保证 | **成立，但保证是「调用图门禁」而非断言；且 FREE 侧尚无门禁覆盖（F-01）** | `npt_retire_reclaim` / `npt_reserve_topup` / `npt_reserve_release` / `npt_reserve_reclaim_retired` / `npt_split_2mb_to_4kb` 实测均**不在** island 集内，且均由 PASSIVE 根可达；函数体内无 IRQL 断言（本工具链 `KeGetCurrentIrql` 不可链接） |
| A2 旧 gen 释放 PT 后新 owner 拿同一槽 | **无窗口**（逐行见 §3）；残余风险只在 `retire_epoch` 的可见性依赖屏障（F-02） | PDE 先塌成 large 再抬 `reader_epoch`，之后才 RETIRING；归还栈只经 gen CAS，新 take 必拿到更大的 gen |
| A3 reserve 泄漏 | **无泄漏路径**；init/release 严格配对、topup 失败无残留、RETIRING 在 unload 有确定归宿；`0x1fe` 是**拆卸中途采样**而非泄漏 | `npt_cleanup` 必须在 `npt_reserve_release` 之前（顺序承重，F-03）；读数点早于 release 清零（F-05） |
| A4 free_count 近似 gauge | **成立**：全树无一处把它当权威计数用于安全判定 | 判空用 `head==NIL`、所有权用 `state/page/gen`、容量用 `ctl`、回收用 `pending+GATE+epoch`；gauge 只喂低水位启发式与 trace |

## 2. A1 —— PASSIVE-only 是否有断言或调用图保证

### 2.1 逐符号 island 归属（实测）

| 符号 | island | PASSIVE 可达 | 说明 |
|---|---|---|---|
| `npt_reserve_take` | **是** | 是 | 岛路径唯一取页口（`npt_core.c:1600`） |
| `npt_reserve_give_back` | **是** | 是 | 岛路径归还口（`npt_core.c:1623`） |
| `npt_split_4k_safe` | **是** | 是 | 岛路径分割（`npt_core.c:1575`） |
| `npt_split_publish` | **是** | 是 | 岛路径发布（`npt_core.c:1105`） |
| `npt_reg_claim` / `npt_reg_invalidate` | **是** | 是 | 注册表状态机，仅 CAS/写字段 |
| `npt_map_page` / `npt_get_pt_ref` / `npt_rd_enter_impl` / `npt_set_page_perm` | **是** | 是 | 读 Cookie + writer GATE 覆盖 |
| `npt_retire_reclaim` | **否** | 是 | 会 `MmFreeContiguousMemory` 与 give_back（`npt_core.c:1507`、`npt_core.c:1519`） |
| `npt_reserve_topup` | **否** | 是 | 会 `MmAllocateContiguousMemory`（`npt_core.c:491`） |
| `npt_reserve_reclaim_retired` | **否** | 是 | 会 `MmFreeContiguousMemory`（`npt_core.c:457`） |
| `npt_reserve_init` / `npt_reserve_release` | **否** | 是 | 分配/释放（`npt_core.c:258`、`npt_core.c:572`） |
| `npt_split_2mb_to_4kb` / `npt_merge_4kb_to_2mb` / `npt_cleanup` | **否** | 是 | PASSIVE 独占路径 |
| `npt_write_entry` / `npt_read_entry` / `npt_translate` | **否** | 是 | 仅 PASSIVE 侧 |

### 2.2 断言：不存在，且**不可能**存在

- `npt_retire_reclaim` 函数体（`npt_core.c:1466`）里没有任何 IRQL 断言，只有前置条件注释（`npt_core.c:1452`）。
- 想加也加不了：本工具链上 `KeGetCurrentIrql()` 不链接（`mem_engine.c:258`、`yghv_integrity.c:50`），
  而 `KeAreAllApcsDisabled()` 在 DISPATCH 上恒为真，用它做判据正是第 15 次崩溃的机制，
  已被 `irql_contract_check.ps1` 按名字拒绝（`tests/irql_contract_check.ps1:145`），
  设计侧也写死了「岛内不做上下文判定」的理由（`npt_core.c:126`）。
- 所以 A1 的保证只能来自「调用图 + 门禁」，不能来自函数内自证。这与 ARCH-01a 的既定取舍一致。

### 2.3 调用图保证的强度（含一处真实缺口）

**(-) 成立的部分。** `npt_retire_reclaim` 的 4 个调用点全部落在 PASSIVE 根上且都不是岛：
IOCTL 分发口（`control_device.c:3196`、`control_device.c:3197`）、unhide 后的 best-effort 合并
（`protect.c:2258`，其所在函数以 `KeAreAllApcsDisabled()` 先行拒绝，`protect.c:2251`）、
PT 运维 op（`yghv_pt.c:1386`，前面同样有 APC 门，`yghv_pt.c:1374`）。
`npt_reserve_topup` 的唯一调用点是同一个 IOCTL 分发口（`control_device.c:3189`）。
`npt_reserve_release` 的两个调用点都是 DriverUnload / 入口回滚段（`main.c:5036`、`main.c:5535`）。
若将来有人从 NPF/VMEXIT 里调它们，`passive_api_check` 的 (a) 分支**不会**报错——因为它的 P 集只含四个 Ps* 阻塞 API
（`tests/passive_api_check.ps1:45`），`npt_*` 根本不在其中；但 `irql_contract_check` 的 island 集与
`island_alloc_check` 的分配闭包会立刻把新的调用边算进岛集，所以「分配」这一侧仍能拦住。

**(-) 缺口（→ F-01）。** 两个门禁对**释放**没有覆盖：`island_alloc_check` 的 API 白名单只有分配类 13 个名字
（`tests/island_alloc_check.ps1:43`），`irql_contract_check` 只禁 `KeAreAllApcsDisabled()`；
`MmFreeContiguousMemory`、`KeWaitForSingleObject` 之类**不在任何名单里**。
现状能过是因为 `npt_reserve_reclaim_retired`（`npt_core.c:435`）与 `npt_retire_reclaim` 恰好都不在岛集内，
而这是「今天恰好」而非「结构上被禁止」——与 9.677 之前 `npt_split_2mb_to_4kb` 的处境同型。

## 3. A2 —— 「claim 旧 gen 后释放 PT」是否存在让新 owner 拿到同一槽的窗口

**结论：不存在。** 逐行：

**(1) 取页与所有权生成。** `npt_reserve_take` 只在 head CAS 成功后才拥有槽（`npt_core.c:323`），
随后 `InterlockedIncrement64(&s->gen)`（`npt_core.c:327`）与 `state=TAKEN`（`npt_core.c:328`），
handle 记录 `{page,idx,gen}`。取页前只校验 `state==FREE`（`npt_core.c:309`）——即「在栈上」。

**(2) 发布阶梯（读侧永远看不到半成品）。** 填私有 PT（`npt_core.c:1120`）→ 注册表 READY
（`npt_core.c:1123`，字段先私有写后 Exchange 发布，`npt_core.c:716`）→ 唯一 PDE 写是
`large(saved) -> small(pt_pa)` 的 64 位值 CAS（`npt_core.c:1127`）→ READY→LEASED（`npt_core.c:1133`）。
读侧只接受 READY/LEASED 的双快照（`npt_core.c:954`、`npt_core.c:830`），RESERVED/RETIRING/EMPTY 不可见。

**(3) 所有 PT VA 的取用都在 reader cookie 之下。** 全文件 `npt_get_pt_ref` 的 6 个调用点逐一对上 cookie：
`npt_map_page`（`npt_core.c:1649` 进 / `npt_core.c:1654` 用）、`npt_set_page_perm`（`npt_core.c:1699` /
`npt_core.c:1700`）、`npt_translate`（`npt_core.c:1751` / `npt_core.c:1760`）、`npt_write_entry`
（`npt_core.c:1782` / `npt_core.c:1783`）、`npt_get_entry`（`npt_core.c:1966` / `npt_core.c:1972`）、
以及 `npt_exclude_self` 经兼容包装（`npt_core.c:1852` / `npt_core.c:1853`）。
唯一无 cookie 的 PT VA 消费者是 `npt_merge_4kb_to_2mb` 自己（经 `npt_reg_find_stable`），
它取得 VA 后**先拿 GATE 再解引用**（`npt_core.c:1294` 取，`npt_core.c:1306` 拿门，`npt_core.c:1317` 才读），
拿门失败即返回，不存在悬空解引用。

**(4) 退休阶梯（顺序是证明的核心）。** 合并方持 `access==GATE`（`npt_core.c:1306`，CAS 在 `npt_core.c:1216`），
先把 PDE 塌回 large（`npt_core.c:1360`），**然后**推进 `reader_epoch` 并把旧 epoch 落到槽上
（`npt_core.c:1374`、`npt_core.c:1375`），**最后**才把 `ctl` 打成 RETIRING（`npt_core.c:1391`）。
此步不释放、不归还（注释 `npt_core.c:1256`）。

**(5) 回收门槛。** `npt_retire_reclaim` 先对 256 个 reader 槽取 `min_active`（`npt_core.c:1471`…`npt_core.c:1477`），
再要求 `access==GATE`（`npt_core.c:1487`）与 `min_active > retire_epoch`（`npt_core.c:1491`），
才 CAS RETIRING→RECLAIMING 抢到唯一赢家（`npt_core.c:1502`）。

**(6) 因此没有窗口。** 设退休时 `retire_epoch = R`，则 `reader_epoch` 已 ≥ R+1。
- 在 R 之前进入的 reader（epoch ≤ R）：`min_active ≤ R` 成立 → 第 1491 行 continue，PT 不释放，直到它退出。
- 在 R 之后进入的 reader（epoch ≥ R+1）：它拿不到旧 VA，因为 PDE 在 R 之前（第 1360 行）已塌成 large，
  `npt_get_pt_ref` 对 large PDE 直接返回 0（`npt_core.c:946`）；它也拦不住回收是**正确**的，而不是漏洞。
- 不存在「旧 VA 仍可取得」且「`min_active > R`」同时成立的时刻，故无窗口。

**(7) 槽复用侧的独立证明。** 页面只能经 give_back 的 push 回到栈（`npt_core.c:406`），而 push 之前必须赢得
`gen: g -> g+1` 的 CAS（`npt_core.c:376`），即 handle 的 gen 必须等于槽的当前 gen；重复/过期/外来 handle 走
`YGHV_NPT_GB_REJECTED`（`npt_core.c:378`），不改槽、不释放、不置 RETIRED。新 owner 的 take 会再 `gen++`
（`npt_core.c:327`），故新 owner 的 gen 严格大于旧 owner。**同一页面不可能同时有两个 take 赢家**。

**(8) 残余（如实列出）。**
- `slot->retire_epoch` 是普通 64 位存储（`npt_core.c:1375`），回收侧是普通读（`npt_core.c:1491`）。
  可见性靠「volatile 字段（`npt.h:77`）+ 发布 RETIRING 的 `InterlockedCompareExchange64`（`npt_core.c:1391`）
  在 x64 上是全屏障」。若哪天把 RETIRING 的发布改成普通写，读到 stale `retire_epoch=0` 会让第 1491 行
  **更激进**地放行，从而释放仍被 reader 持有的 PT——这是危险方向。→ F-02（加固建议）。
- RETIRING 但 `access != GATE` 的槽会被回收与清理双方跳过（`npt_core.c:1487`、`npt_core.c:1909`），
  归入 quarantine（`npt_core.c:1900`），永不释放/复用——设计如此（fail-closed）。

## 4. A3 —— reserve 泄漏审计

### 4.1 init / release 全周期配对

- `npt_reserve_init` 全树唯一调用点：`main.c:5832`；紧接着置 ledger 位 `main.c:5833`；
  ledger 行定义在 `main.c:5388`（`fini = npt_reserve_release`，`quiesce = (none)`）。
  置位在 init **之后**是安全的：init 不会失败中止（分配失败只是提前 `break`，`npt_core.c:260`），
  且其后到下一个 `goto entry_failed` 之间没有早退点。
- `npt_reserve_release` 两个调用点：DriverUnload（`main.c:5036`，位于 invmrun 判定通过的 `inside==0` 分支内）
  与入口回滚段（`main.c:5535`，由 `reserve_inited` 位守护，`main.c:5533`）。两处释放顺序一致：
  `yghv_protect_cleanup`（`main.c:4921` / `main.c:5503`）→ `npt_cleanup`（`main.c:5032` / `main.c:5529`）
  → `npt_reserve_release`（`main.c:5036` / `main.c:5535`）。
- 幂等：release 末尾把 gauge 与 head 复位（`npt_core.c:587`、`npt_core.c:588`），第二次调用只看得到
  EMPTY/TAKEN，不再释放。`npt_reserve_init` 会 `RtlZeroMemory(&g_npt_res, ...)`（`npt_core.c:255`）
  后重填，因此**「init 之前必须 release」是承重不变量**——目前靠唯一调用点保证，见 F-06。

### 4.2 topup 失败残留

- 分配失败：立刻 `refill_fail++` 后 `break`（`npt_core.c:494`），此时页还未绑到槽上，无残留。
- 头异常 / tag 耗尽：`stop_scan` 两条出口（`npt_core.c:510`、`npt_core.c:515`）会先解除 page/pa/next 绑定、
  置 EMPTY，再 `MmFreeContiguousMemory(p)`（`npt_core.c:529`…`npt_core.c:533`）——页在 PASSIVE 上被释放，不留下
  「EMPTY 却挂着活页」的槽。
- push 前的 `for(;;)`（`npt_core.c:502`）只由三种情况退出：push 成功、两条 stop_scan、tag 到顶；
  每次失败 CAS 都让 tag 前进（`npt_core.c:520`），故最坏在 TAG_MAX 处 fail-closed，不会无界自旋。

### 4.3 RETIRING 槽在 unload 时是否可能非空

**可能，且有确定归宿。** `npt_cleanup` 对 RETIRING 单独放行（`npt_core.c:1903`），但要求 `access==GATE`
（`npt_core.c:1909`），随后 CAS 到 RECLAIMING（`npt_core.c:1914`），按 origin 分流：
reserve-origin 走 `npt_reserve_give_back`（`npt_core.c:1918`），alloc-origin 直接 `MmFreeContiguousMemory`
（`npt_core.c:1930`）。give_back 被拒则进 BROKEN quarantine（`npt_core.c:1921`），页与字段都保留、不释放——
**这是 unload 期间唯一合法的非空残留**，且被 `g_npt_retire_quarantine_left` 计数（`npt_core.c:1923`）。

### 4.4 `reserve pages left=0x1fe` 的读数口径（与 t70 基线 0x200 的差异）

- 读数点 `protect.c:562` 在 `yghv_protect_cleanup` 内，**早于** `npt_reserve_release`（`main.c:5036`）；
  也正是「早于」才使读数有意义——release 末尾会把 gauge 清零（`npt_core.c:587`），之后读只会得到 0。
- 因此 0x1fe 是**拆卸中途的栈深度**：两次 hide 各从一个 2MB 区取走 1 页（`yghv_hide.c:445` / `yghv_hide.c:454`），
  unhide 当时不 merge，两个 handle 在读数时刻仍是 TAKEN（不在栈上）→ 512-2=510=0x1fe。
- 它们并没有泄漏：`yghv_protect_alt_cleanup`（`main.c:5008`）→ `npt_cleanup(&g_npt_alt)` 会把 alt 侧 handle 归还，
  但这一步发生在读数**之后**，所以 0x1fe 是保守偏小的采样值。
- 9.3 修复后 unhide 调 merge（`yghv_hide.c:578`、`yghv_hide.c:579`）并立即 `npt_retire_reclaim`
  （`protect.c:2258`），页在读数前就回到池里 → 实测恢复 0x200。该差异按「已解释、非泄漏」结案。

### 4.5 无泄漏路径的正面证据（逐个终局）

| 槽状态 | 谁负责 | 证据 |
|---|---|---|
| FREE（在栈上） | `npt_reserve_release` 释放后置 EMPTY（`npt_core.c:565`…`npt_core.c:572`） | 一次性，页置 NULL |
| TAKEN（PT 在用） | `npt_cleanup` 抽注册表 → give_back（`npt_core.c:1918`）→ 变 FREE → release 再释放 | 顺序承重（F-03） |
| RETIRED | `npt_reserve_reclaim_retired` 释放（`npt_core.c:457`）；unload 时 release 也认（`npt_core.c:565`） | 位清在释放之后（`npt_core.c:463`） |
| EMPTY（无页） | topup 补页（`npt_core.c:491`） | 只在 PASSIVE |
| RETURNING | 仅 give_back 临界区内瞬时；release 见到即计 bad_head（`npt_core.c:577`） | 非驻留状态 |
| BROKEN / RECLAIMING | quarantine，永不释放/复用（`npt_core.c:1899`） | fail-closed，计入 `quarantine_left` |

## 5. A4 —— `free_count` 是近似 gauge 非所有权

声明：`npt.h:162` 起明确写「approximate stack-depth gauge, NOT an ownership or emptiness authority」，
并给出理由（CAS 与 gauge 更新是两条指令、可短暂相差一、可为负），实现只是读它（`npt_core.c:277`）。

全树该 gauge 的**全部**读写点（排除 `.bak`）：`npt_core.c:272`（init 置位）、`npt_core.c:329`（take 后减一）、
`npt_core.c:408`（give_back 归还后加一）、`npt_core.c:523`（topup 发布后加一）、`npt_core.c:479`（topup 低水位判定）、
`npt_core.c:587`（release 清零），以及两处 trace：`main.c:5835`（加载）与 `protect.c:562`（卸载）。
除此之外无任何消费者。

逐项确认「没有被当成权威计数」：

- **判空**用 `head == NIL`（`npt_core.c:295`），不是 gauge。
- **所有权**用 `state/page/gen` 三元组 + gen CAS（`npt_core.c:366`、`npt_core.c:376`），不是 gauge。
- **容量**用注册表 `ctl` 状态扫描（`npt_core.c:690`，`npt_core.c:998`），不是 gauge。
- **回收**用 pending 位 + `state==RETIRED` + `access==GATE` + epoch（`npt_core.c:1487`、`npt_core.c:1491`、`npt_core.c:1502`）。
- gauge 只有一个消费者会产生后果：topup 的低水位启发式（`npt_core.c:479`…`npt_core.c:484`）。
  偏小 → 多扫一次（只碰 EMPTY 槽，`npt_core.c:489`，不覆盖任何在用槽）；偏大 → 本次跳过补页，下次调用再补。
  两种偏差都不影响「一页一所有者」。这与被删除的 9.678 形态（把计数当数组下标，注释 `npt_core.c:135`）形成对照。
- 上位约束另有独立佐证：`topup` 的槽扫描以 `EMPTY` 为唯一入口（`npt_core.c:489`），而 EMPTY 只可能由
  `reclaim_retired`（`npt_core.c:460`）与 `release`（`npt_core.c:570`）产生，两者都在 PASSIVE 且都先把页摘下来。

## 6. Findings（等 captain 裁定，均未改码）

| id | 级别 | 位置 | 问题 | 最小修复建议 |
|---|---|---|---|---|
| F-01 | 中 | `tests/island_alloc_check.ps1:43` | 门禁只覆盖**分配**，`MmFreeContiguousMemory` / `KeWaitForSingleObject` 不在任何名单，岛内释放当前无门禁 | 在 `$allocApis` 增加释放/阻塞类名字（或新增 `island_free_check`），复用同一闭包；先跑一遍确认现状全 PASS 再加 |
| F-02 | 低 | `npt_core.c:1375` + `npt_core.c:1491` | `retire_epoch` 普通存/普通读，正确性依赖 x64 上 RETIRING 发布的 Interlocked 全屏障；改成普通写会朝危险方向失效 | 改用 `InterlockedExchange64` 存 `retire_epoch`，或就地加一句「屏障依存在此」注释 |
| F-03 | 低 | `main.c:5032` 与 `main.c:5036` | `npt_cleanup` 必须先于 `npt_reserve_release`（cleanup 把 handle 还成 FREE，release 才释放）。顺序若反转即 double free，但目前只有注释间接说明 | 在 `npt_reserve_release` 头注释写明前置「所有 manager 的 `npt_cleanup` 已完成」，或在 release 里对 TAKEN 槽计数以便顺序错时可见 |
| F-04 | 中 | `npt_core.c:258`、`npt_core.c:491` | reserve 池页**不经** `npt_alloc_table`（`npt_core.c:108`），故 `yghv_npt_note_pa` 不记录它们；这些页随后成为 PT（`npt_core.c:1120`），使 `yghv_npt_is_our_page` / `yghv_npt_pa_range` 对 reserve-origin PT 答错，与 9.384「记录在唯一分配点、不会漏页」（`npt_core.c:57`）的口径冲突 | 在两处 `RtlZeroMemory` 之后各加一行 `yghv_npt_note_pa(MmGetPhysicalAddress(p).QuadPart);`；同时复核 `YGHV_NPT_PA_MAX`(512) 与 512 池页的余量 |
| F-05 | 低 | `protect.c:562` | 卸载读数有效性依赖「早于 release 清零」的时序（`npt_core.c:587`）；一旦顺序变化，读数会静默变 0 并被读成「页全被占用」 | 在 `protect.c:562` 旁注明时序前提，或改读一个不归零的单调计数 |
| F-06 | 信息 | `npt_core.c:255`、`main.c:5832` | `npt_reserve_init` 先 `RtlZeroMemory` 再重填，若在未 release 的情况下二次调用会泄漏上一批 512 页；当前靠唯一调用点保证 | 在 init 入口断言 head/槽全为初值（或在 release 里置 `inited=0` 并在 init 校验），保持零成本 |
| F-07 | 信息 | `npt_core.c:481` | `have >= YGHV_NPT_RESERVE_PAGES` 分支不可达（栈深上限即 512，且下一条件已覆盖 `>= LOW(64)`），是死条件 | 删除该半条件，或改注释说明它是上界自检 |

**未登记为缺陷但需记录的两条观察：**

1. `npt_reserve_reclaim_retired` 的 pending 位清除（`npt_core.c:463`）只会清它**本轮读到**的那一位，
   因此 `give_back` 在 `npt_core.c:419` 新置的位不会被误清；反之「位已置但状态非 RETIRED」本轮只是跳过，
   位被清掉后该页要到 unload 才由 release 释放——属降级不是泄漏。
2. `npt_reserve_release` 见到 EMPTY 却挂着活页时只计 `bad_head`（`npt_core.c:580`），不释放；
   正常路径不会出现（topup 的 stop_scan 先摘页再 EMPTY），保留为 fail-closed 不变式检查是合理的。

## 7. 未决 / 需上机才能定性的项

- A2 的屏障依赖（F-02）与 F-03 的顺序依赖，是**代码不变式**问题；两者都没有现成门禁覆盖，上机也测不出。
  建议与 t3 的 `npt_gen_reclaim_check` 合并考虑：把「`npt_cleanup` 在 `npt_reserve_release` 之前」
  与「`retire_epoch` 用 Interlocked 存」做成文本断言，成本极低。
- F-04 需要一次上机复验：对 reserve-origin 的 PT PA 调 `yghv_npt_is_our_page` 应返回 1，当前预期返回 0。
- `0x1fe` 已在 9.3 修复后回到 0x200，本次审计只解释口径，不重开该结论。

## 8. 复现命令（全部只读）

```powershell
cd D:\yuanguard
pwsh -NoProfile -File work\u02\probe_reachability.ps1   # island / PASSIVE 归属 + 调用点清单
pwsh -NoProfile -File work\u02\probe_island2.ps1        # 分配类路径的 island 归属
pwsh -NoProfile -File work\u02\verify_citations.ps1     # 本报告 file:line 逐条落地校验
pwsh -NoProfile -File YuanGuardHV\tests\irql_contract_check.ps1
pwsh -NoProfile -File YuanGuardHV\tests\passive_api_check.ps1
pwsh -NoProfile -File YuanGuardHV\tests\island_alloc_check.ps1
pwsh -NoProfile -File YuanGuardHV\tests\source_citation_check.ps1
```

---

写完本报告后重跑四个门禁的实测结果见 `work/u02/gate-summary.txt`；
`source_citation_check.ps1` 的默认扫描域是 `docs/*.md` + 根 `README.md`（`tests/source_citation_check.ps1:90`），
不含 `plans/`，因此另以 `YGHV_DOCS_ROOT` 指向本报告目录跑了一次同构校验，证明本报告内的
`file:line` 全部落在真实且非空的行上。

## 9. 门禁实跑记录（本报告落盘后）

| 门禁 | exit | 摘要 |
|---|---|---|
| `irql_contract_check.ps1` | 0 | `[PASS]` 解析 1045 个函数；island 146 个（17 个 `Sv*` 根），14 个 `*_bare` |
| `passive_api_check.ps1` | 0 | `[PASS]` 11 个 PASSIVE-only 调用点；island 143；PASSIVE 可达 786 |
| `island_alloc_check.ps1` | 0 | `[PASS]` 岛内 0 个分配点（全树 90 个），island 143 |
| `source_citation_check.ps1` | 0 | `[PASS]` 141 条引用 / 5 篇文档；140 条落到真实非空行；1 条 `[HIST]` |

补充交叉验证（不改变上表口径）：把同一脚本的 `YGHV_DOCS_ROOT` 指向本报告所在目录再跑一次，
本报告 0 finding；同目录其他 16 篇既有报告共报 16 个历史漂移 `[FAIL]`（非本次引入，未改动）。
默认扫描域是 `docs/*.md` + 根 `README.md`（`source_citation_check.ps1:90`），`plans/` 不在其中，
所以上表的 exit 0 就是验收口径；额外那次是为了证明本报告自身的 `file:line` 可落地。
另用自写只读校验 `work/u02/verify_report_citations.ps1` 独立复算：132 条唯一引用全部 in-range 且非空，failures=0。

日志：`work/u02/gate-{irql,passive,island,cite,cite-reportsdir}.log`、`work/u02/gate-summary.txt`。
