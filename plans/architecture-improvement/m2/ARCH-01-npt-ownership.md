# ARCH-01 设计门槛报告：NPT 所有权与回收（M2，仅设计/离线模型，不进默认构建）

> **历史基线说明（t12，2026-12-20）**：本文件是 M2 设计门槛时点的记录；§1「现状」描述的是 ARCH-01a 之前的旧 reserve 协议（`g_npt_res_free` + `g_npt_res_va[]`）及当时源码行号（如 `npt_reserve_topup`/`take`/`give_back` 旧 `:175/:225/:253`）。该旧协议已被 M4 ARCH-01a 的代际标签无锁空闲栈替换（现行 `npt_core.c` 见 `reports/M4-ARCH-01a-reserve-impl.md` 与 `M4-ARCH-01a-reserve-device-20261220.md`）；本文件仅作历史设计依据保留，不得当作现行实现引用。

- 日期：2026-12-19（本地）
- 证据类别：**静态断言**（源码复核）+ **离线模型**（`m2/npt_model.py`，Python 3.12.10）。**未修改驱动，未做实机行为验证**。
- 模型位置：`plans/architecture-improvement/m2/npt_model.py`；运行：`python plans/architecture-improvement/m2/npt_model.py`。

## 1. 现状（静态，源码核对）

- 补页与领取共用一个 `g_npt_res_free` 计数 + `g_npt_res_va[]` 槽数组：`npt_reserve_topup`（`hv/arch/npt_core.c:175`）读 `have=free`，从 `have` 到 cap 分配写入并 `InterlockedIncrement(free)`；`npt_reserve_take`（`:225`）先 `InterlockedDecrement(free)` 再读 `slots[n]` 并置 NULL；`npt_reserve_give_back`（`:253`）先 `InterlockedIncrement(free)-1` 得 n，若槽占用则 `free--` 并直接 `MmFreeContiguousMemory(p)`（在岛内路径被调用时存在 free 风险）；否则 `slots[n]=p`。
- topup 自身有 `g_npt_res_busy` CAS 保证同一时刻只有一个补页者，但 **take/give_back 不经过该锁**。take 与 topup 可任意交错；give_back 与 topup 也可交错。
- registry `npt_reg_pt`（`:328`）+ `pt_reg[]`/`pt_reg_count`：线性扫描复用空洞或追加，满则返回 0；`npt_reg_has_room` 先检查再分配（TOCTOU：两个并发 split 可同时通过检查）。
- 发布顺序 `npt_split_fill`（`:473`）：先写 PT 内容，再改写 PDE，最后 `npt_reg_pt`；失败时恢复 saved PDE。读者 `npt_get_pt`（`:280`）在 registry 里按 PA 线性查找，找不到返回 NULL（无 MmGetVirtualForPhysical 回退）。**先改写 PDE 后注册**意味着窗口内另一读者可见新 PDE 但 registry 查不到该 PT。
- merge `npt_merge_4kb_to_2mb`（`:558`）：校验全部 512 leaf 后先捕获 PT PA、查 registry，随后改写 PDE 为 2MB，再把 slot 清空并 `MmFreeContiguousMemory(pt)`。无读者代际/quiescent 检查：并发的 lookup/访问可能已拿到 PT VA。
- 岛内约束：`npt_split_4k_safe`（`:694`）在 GIF=0 路径被调用，只允许无锁、无等待、无分配/释放（take 从预留池拿页；但失败路径 `npt_reserve_give_back` 会 `MmFreeContiguousMemory`）。

## 2. 目标状态机（每条 2MB 区域/每个 PT 槽）

```
FREE --reserve--> RESERVED --publish--> READY --take--> LEASED --give_back--> READY
  ^                                                          |
  |                                                          v (split refused / merge safe / reclaim)
  +-------------------- RETIRED <------ quiescent(读者代际安全) --+
```

- FREE：无所有者，仅存在于空闲栈。
- RESERVED/PUBLISHING：已被补页分配，正在写 PT 内容；不可被领取、不被读者看到。
- READY：PT 内容已填好且 registry 已登记（或从 LEASED 归还后重新可领取）。
- LEASED：被一个 2MB 区域的 PDE 引用（所有者=该区域），take 返回的句柄携带 (page, slot, generation)。
- RETIRED：不再被任何 PDE 引用且 registry 已失效，等待读者代际安全后回收；**此状态只可在非岛内（PASSIVE）回收**。
- 读者可见性：读者只看 READY/LEASED 且 registry 可查的 PT；PDE 写入必须先于/原子于 registry 发布对外可见，或读者在 registry 缺失时 fail-closed。

## 3. 旧协议离线反例（v3 模型实际输出）

模型从初始状态 `slots=(A,B,NULL,NULL), free=2, CAP=4` 枚举原子语句级交错；只在所有调用返回后的稳定态判不变量。

- **[topup vs take]**：`take: free-- ->1, n=1`；`topup: have=free=1`；topup 依次填 slots[1..3] 并各 `free++` 至 4；take 再从 slots[1] 取走页。终态 `slots=(A,NULL,new@11-2,new@12-3), free=4`，非空槽仅 3 → **free(4) != 非空槽(3)**（topup 把 take 拿走的槽位也计入了 free；后续 take 将出现 NULL 或越界）。
- **[give vs topup]**：topup 读 `have=2` 后，give 先 `free++ ->3` 并写 `slots[2]=X`；topup 继续 `i=2` 写 `slots[2]=new` 并 `free++ ->4`；终态 `slots=(A,B,new@20-2,NULL), free=4` → 非空 3，且 **give 归还的页 X 被覆盖丢失（泄漏）**。
- `[take vs take]`、`[topup vs topup]`、`[give vs take]` 在本模型的小状态初始配置下终态无违规（不代表其他交错安全）。

模型命令与结果：`[topup vs take] terminal outcomes=5 states=94 violations=1`；`[give vs topup] terminal outcomes=5 states=51 violations=1`；其余 3 类 0 违规；`CANDIDATE gen-stack random interleavings: errors= 0 []`。

## 4. 候选协议（供 M4 评估，尚未实现进驱动）

**代际标签空闲栈（每槽单字 CAS）**：
- 每个槽 i 的元数据含 `page`、`state(FREE|TAKEN)`、`generation`、`next_idx`；空闲栈顶 head 编码 (idx, gen) 于一个字中，push/pop 各为一次 `InterlockedCompareExchange64`，失败重读重试（无锁、无等待、无分配）。
- `take()`：CAS 弹出栈顶，校验该槽状态/gen，返回 `(page, idx, gen_after_pop)`；池空返回 NULL（调用方按既有拒绝码处理）。
- `give_back(page, idx, gen)`：仅当该槽状态为 TAKEN 且 generation 等于调用方持有值时，才允许以 CAS 将其压回栈顶；代际不匹配（过期/双重归还/含 ABA）直接拒绝返回 FALSE（调用方不得释放该页，按退化策略留置或交给 PASSIVE 回收）。
- `topup()`：仅把**新分配的**槽以 RESERVED→READY 压入栈（每压入一页 free 计数/栈深原子递增）；不使用“已有 free 计数作下标”的旧写法；因而不存在与并发 take 的计数竞争。

**registry 与 PDE 写者所有权**：
- 每个 2MB 区域同一时刻只允许一个写者（split/merge 串行化到区域级或由调用上下文保证）；split 失败回滚顺序：恢复 saved PDE → 归还 PT（带代际 give_back；若失败则 RETIRED 延迟回收）→ 递减计数。
- 发布顺序改为：申请 PT（RESERVED）→ 填 PT 内容 → **registry 登记成功（READY）** → 最后写 PDE（读者可见）→ 标记 LEASED；保证读者不会看到“已使用但不可查找”的 PDE。
- merge：先确认无并发写者，再失效 PDE→2MB，**registry 失效但不立即 free**；将 PT 放入 RETIRED 列表，待读者代际/quiescent 安全后由 PASSIVE 回收；岛内不分配/不等待/不释放。

**退化策略**：若 M4 前无法证明无锁 give_back 的代际安全，取消岛内归还：split 失败把 PT 标记 RETIRED 留给 PASSIVE 延迟回收（最坏泄漏一页，不以并发正确性换页回收）。

## 5. 验收对照（本阶段可判定项）

| 验收项 | 本阶段结果 |
|---|---|
| 旧协议能产生反例 | 是：topup/take 与 give/topup 两个交错反例（模型输出） |
| 成功状态一页一所有者、无重复槽、空闲计数等于可领取槽、释放后无读者 | 候选模型随机交错检查 0 errors（单线程抽象；未覆盖真正并行 CAS 的 ABA 细节与 reader epoch，列为 M4 前剩余证明项） |
| 池空/表满/部分发布失败有稳定状态 | 设计已定义（take 返回 NULL、registry 满拒绝并回滚、publish 失败恢复 saved PDE）；模型未覆盖 registry/PDE 部分（仅 reserve 池）；**未完成** |
| GIF=0 路径无锁/阻塞/分配/释放 | 设计约束已写明（岛内仅 CAS pop/push，不 free；give_back 失败 RETIRED 交 PASSIVE）；旧代码 give_back 失败路径存在 `MmFreeContiguousMemory`——列为 M4 必须移除项 |

## 6. 局限与下一步（M4 前置）

- 本阶段未修改驱动、未实机测试；候选协议仅是设计候选，非可宣称已修复。
- 待补模型：registry 并发（两写者、lookup/回收交错、TOCTOU `has_room`）、读者代际/RCU 式回收、give_back 失败 RETIRED 队列的容量与上限。
- M4 ARCH-01a reserve 实施时需保留 split/merge 调用接口与拒绝码可观测，并以本模型反例回归注入验证。
## 7. 补充：registry 发布顺序与读者代际回收模型（`m2/registry_epoch_model.py`）

- **有界穷举 BFS**（状态字段：pde∈{large,small}、reg∈{none,ok}、pt∈{pool,leased,freed}、最多 2 个读者(状态,epoch)、retired 队列≤1、epoch≤3、深度≤12）。
- 运行结果（`python m2/registry_epoch_model.py`）：
  - `[old] states=16 maxdepth=7 violations=4`：反例路径 `W(split): PDE->small (reg=none)` → `reg_pt ok` → `R: acquire VA (epoch=0)` → `W(merge): PDE->large, reg invalid, FREE PT` → `R: use VA (epoch=0)`，状态 `('large','none','freed', (('use1',0),), (), 0)` = **读者持 VA 时页被释放（UAF）**。
  - 同一模型还体现旧发布顺序窗口：`PDE->small` 时 `reg=none`，读者 lookup miss（该窗口内页不可用）；以及旧 `has_room` 先查后用的 TOCTOU 在同 PDE 交错下可导致两个 split 互相覆盖 PDE（见 §3 与源码 `:473–500`）。
  - `[new] states=25 maxdepth=10 violations=0`：候选协议（先 register READY → 再写 PDE 发布 → LEASED；merge 后 PT 进入 RETIRED(epoch)，仅当无活跃读者 epoch ≤ retire epoch 且当前 epoch 更大时才回收）在该有界交错空间内无违规。
- 边界：模型抽象到页/入口/epoch 级；未覆盖多区域并发、registry 容量满/部分发布失败回滚、retired 队列满时 merge 阻塞的细节（模型中 retired 满时 merge 无转移，仅作保守阻塞）；这些是实现 M4 前仍需补齐的证明/设计项。驱动未修改，未进默认构建。
- 前次全状态 BFS 因 reader 组合与 retired 队列无界增长导致状态爆炸，已于 2026-12-19 终止进程并改为上述有界枚举；结论只以有界枚举输出为准。
