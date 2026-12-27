# M4 ARCH-01c 实现复审（t23）

- 日期：2026-12-20（本地）
- 角色：fi-designer（独立复审；只读源码/模型/构建证据，未修改实现、模型、门禁或设备）
- 复审对象：`YuanGuardHV/hv/arch/npt_core.c`（SHA-256 `5C5F5B781F8FE35F943DB0AB96F6DEA7F59AE0B8D020EB3A8A54868230F6A4C0`，1954 行）、`hv/common/npt.h`（`EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`，187 行）；调用点 `hv/control/control_device.c`（`BBC47664…`）、`hv/features/yghv_pt.c`（`138BFBCF…`）、`hv/protect.c`（`C45994F4…`）；对照 `reports/M4-ARCH-01c-retire-design.md`、`M4-ARCH-01c-retire-impl.md`、`m4/retire_model.py`、`m4/registry_model.py`、`m4/reserve_model.py`。

## 1. 复审结论

**verdict：`needs_revision`（不通过，需修正后重审）。**

- **阻断项 F1（High，静态门禁/岛入口完整性）**：实现把 4 个 reader/writer 原语命名为 `*_impl` 并通过文件内宏调用（`npt_core.c:1419-1422` 及 leaf API 中 `YGHV_NPT_READER_ENTER/EXIT`、`YGHV_NPT_PT_WRITER_ACQUIRE/RELEASE`），使 `tests/island_entry_check.ps1` 的原始源码正则数不到这些直接调用，门禁显示 53 doors PASS；但检查器不做宏展开，**按等价展开宏独立重算为 57 个唯一入口，超过预算 55**，首次构建 `BUILD_ID=20261220_072945` 也正是因 `57 doors, budget is 55` 被拦。该改法让新增岛入口对门禁不可见，未按门禁自身规则“route the caller through an existing entry, or raise the budget and say why”处理；因此本次 `island_entry_check PASS` 不能作为有效验收证据，构建虽然产物有效但门禁完整性不通过。
- **核心运行协议本身未发现阻断性并发缺陷**：F1 之外的读者代际、merge GATE/延迟退休、PASSIVE recycle/give_back、leaf-writer 互斥、cleanup drain、调用点 PASSIVE、三套模型回归均与设计一致（§2–§5）。修复 F1 后无其他阻断项；另记录 1 个 Low 理论边界发现 F2（§3.2）。

## 2. 逐项实现核对（核心协议）

| 复审项 | 结果 | 依据/说明 |
|---|---|---|
| 读者代际 enter/exit、无锁 fail-closed | **通过** | `npt_core.c:861-887`：读 `reader_epoch`（>=EPOCH_MAX 计数拒绝），固定 256 槽 CAS `0→e+1` 登记，失败 `g_npt_reader_full++` 返回 0；exit 仅对原非 0 槽 Exchange 清零并减 active；无等待/分配/释放。cookie 覆盖 leaf APIs 取 VA 前到使用后退出。 |
| `npt_get_pt_ref`/retry/miss | **通过** | `:905-953`：PDE 完整值读→固定扫槽仅 READY/LEASED 且 ctl 双快照一致→PDE 复查；不一致重试最多4；稳定 small 无匹配才 `g_npt_pt_miss++`；`npt_get_pt` 兼容包装明确要求调用者已持 cookie。 |
| merge GATE 获取/校验/不提前 free | **通过** | `npt_merge_gate_acquire:1174-1200`：access 必须为0才 CAS→GATE，复核 ctl READY/LEASED、pa/va、PDE==pde0；失败释放 GATE 计数不写。merge `:1233-1367` 持 GATE 直接校验 512 叶（present/非large/identity PA/flags一致/A-D累计），失败释放 GATE 返回原 INVALID+idx/detail；PDE CAS small→large 成功后 epoch advance/写 retire_epoch/ctl→RETIRING，保留 pa/va/res/GATE，**无 MmFree/give_back**；非 READY/LEASED 或 seq 不足 fail-closed 返回 RETRY 不释放。 |
| PASSIVE reclaim 安全条件/恰好一次 | **通过** | `:1441-1512`：扫 256 reader 槽取 min_active（无活跃=~0），仅处理 RETIRING；要求 access==GATE 且 min_active > retire_epoch；seq 足够后 CAS RETIRING→RECLAIMING 唯一赢家；res_valid 句柄走 `npt_reserve_give_back`：REJECTED→BROKEN 保留字段/GATE/页不释放，OK→页回 reserve FREE 栈（gen 已增），RETIRED→交 reserve retired_pending；alloc-origin 才 PASSIVE `MmFreeContiguousMemory(va)` 一次；随后清字段/access→EMPTY、pending--、reclaimed++。无直接 free reserve 页、无 double free 路径。 |
| reserve handle 代际正确/不误 retire 新所有者 | **通过** | registry 槽保留 `res` 副本与 `res_valid`；merge不归还、不释放；reclaim用槽内句柄调用 01a give_back（gen/page/pa校验）；slot RECLAIMING/RETIRING 不被新 split 认领（claim仅EMPTY）；新 split 只在新 EMPTY 槽建立新 PT，旧槽按旧句柄独立回收；模型 `merge_vs_split_vs_reclaim` 1170终态0违规/定向 gen2→4。 |
| leaf-writer gate/count 互斥与原子叶写 | **通过** | `npt_pt_writer_acquire_impl:1378-1408`：GATE→busy；count≥MAX→full；最多4次 CAS `access+1`；成功后复核 ctl READY/LEASED、pa/va、PDE==pde_snap，失败减1并 stale。release减1。map_page `:1604-1640` 外层≤4：reader→split→get_ref→gate→原子Exchange叶→release→exit，失败有界 fail-closed。set_page_perm `:1642-1696`：large分支PDE 64位值CAS（遇split转small）；small分支 reader+gate+叶掩码CAS≤4保其它位；write_entry `:1738-1764` 叶原子Exchange。无“校验后写/丢改”窗口（模型 old lost_write 10 被抓、新 0）。 |
| 纯读者 API 覆盖 | **通过** | translate `:1713-1734`、read_entry `:1766-1783`、get_entry `:1927-1946` 均 reader_enter→PDE/get_ref/叶读→exit；large/absent 分支也 exit；reader满 fail-closed（0/0/INSUFFICIENT）。exclude_self `:1801-1830` 每个 get_pt 查询 reader 包围；exclude_pa/range 经 split/set_perm 覆盖。 |
| enh cleanup quiescent drain | **通过** | `:1832-1913`：先释放非叶表（原有 pd_va 用法保持不变），再遍历全部槽：EMPTY跳过；BROKEN/RECLAIMING/RESERVED 计 `quarantine_left` 不释放；READY/LEASED 要求 access==0、RETIRING要求access==GATE，否则计数隔离；seq足够 CAS→RECLAIMING；reserve走 give_back（OK/RETIRED归reserve，REJECTED→BROKEN隔离）；alloc直接free；RETIRING pending--；清字段/access→EMPTY；末尾释放pml4并 RtlZeroMemory。与 `main.c` 现有 cleanup→reserve_release 顺序兼容（cleanup归还后 release释放FREE/RETIRED，跳过TAKEN；main.c哈希未变）。 |
| 调用点 PASSIVE/顺序 | **通过** | `control_device.c:5408-5415` 在 `npt_reserve_topup()` 后调用 `npt_retire_reclaim(&g_npt)` + `yghv_protect_retire_reclaim()`（PASSIVE IOCTL入口，原 topup 顺序保留）；`protect.c:387-392` wrapper 仅 `g_npt_alt_ready` 时回收 `g_npt_alt`；`yghv_pt.c:1386` 在 PASSIVE merge IOCTL `npt_merge_4kb_to_2mb` 后调用 `npt_retire_reclaim(&g_npt)`，不改 merge 返回/输出字段。岛内路径不调用 reclaim/cleanup/MmFree。 |
| 接口/拒绝码/计数 | **通过（F1 门禁除外）** | `npt.h` 仅结构字段扩展+新增 `npt_retire_reclaim` 声明；既有公开函数签名/原状态语义保持；`g_npt_pt_reg_full/miss/split_refusals/...` 保留，新计数独立；merge gate busy 返回 STATUS_RETRY（若 PDE 已 large 返回 SUCCESS），leaf busy/full fail-closed 返回 STATUS_RETRY/INSUFFICIENT，reader满返回 INSUFFICIENT/0，符合 01b 已接受的新并发失败码口径；无静默成功路径（除 F2 理论边界 commit 失败误作 RACE_MERGED）。 |
| F2 seq 边界加固 | **部分通过（F2 Low）** | claim `:691` 拒 `seq>MAX-2`；commit `:725` 拒 `seq>MAX-3`；invalidate `:749`/merge `:1352`/reclaim `:1472`/cleanup `:1882` 拒 `seq>MAX-2`；61位溢出的原先 READY wrap 不再发生。但 claim 允许 EMPTY seq=MAX-2/-3/-4 使 READY seq=MAX/-1/-2 后 commit 永久 seq_bad；split_publish `:1107-1109` 把 commit 失败统称为 RACE_MERGED/SUCCESS。需约 2^61 次迁移不可达，不构成现实 UAF/破坏，列 F2 Low。 |

## 3. Findings

### F1（High，阻断）：`island_entry_check` 通过方式实质绕过了新增岛入口门禁（宏隐藏直接调用）

- 位置：`YuanGuardHV/hv/arch/npt_core.c:861,883,1378,1410`（4 个 `*_impl` helper）与 `:1419-1422`（4 个文件内宏）；调用位于 `npt_map_page:1618-1636`、`npt_set_page_perm:1668-1689`、`npt_translate:1720-1731`、`npt_write_entry:1751-1760`、`npt_read_entry:1773-1781`、`npt_exclude_self:1821-1824`、`npt_get_entry:1935-1943`。
- 问题：`tests/island_entry_check.ps1:39-65` 用正则解析原始 C 源码、**不做 C 预处理器宏展开**，只统计可见标识符的调用边。上述宏把 helper 调用从门禁可见的 `npt_*` 名字替换为 `YGHV_NPT_*` 宏名，门禁报告 `53 doors`（PASS）。但 C 预处理器展开后，这些 helper 仍是岛内函数，且由非岛函数（`npt_write_entry`、`npt_read_entry`、`npt_translate`、`npt_get_entry`、`npt_exclude_self` 等）直接 CALL，形成 4 个新增唯一入口：`npt_rd_enter_impl`、`npt_rd_exit_impl`、`npt_pt_writer_acquire_impl`、`npt_pt_writer_release_impl`。
- 证据：实施报告 §3 自述首次默认构建 `BUILD_ID=20261220_072945` 被 `island_entry_check.ps1` 以 `57 doors, budget is 55` 拦下，随后把 helper 改名并改用文件内宏，门禁降回 53 后通过；本复审按检查器同一图算法、仅对 `npt_core.c` 做宏展开重算，得到 `ISLAND_FUNCS=139`、`UNIQUE_DOORS_EXPANDED=57`，新增门为 `npt_rd_enter_impl <- npt_exclude_self,npt_get_entry,npt_read_entry,npt_translate,npt_write_entry`、`npt_rd_exit_impl <- 同`、`npt_pt_writer_acquire_impl <- npt_write_entry`、`npt_pt_writer_release_impl <- npt_write_entry`；与首次构建的 57 一致。
- 性质：检查器头注释（`island_entry_check.ps1:13-22`）明确这是预算门：新增入口要么 route through existing entry，要么显式提高预算并说明；**改名+宏改变门禁可见性不是两者之一**。它不直接造成运行时 UAF，但使“静态门禁全 PASS / 预算内”的验收结论不成立，且为后续绕过同类门禁建立不良先例；不能以当前 `island_entry PASS` 作为 01c 通过依据。
- **必须修复（二选一，并保留证据）**：
  1. **恢复真实门禁可见性并走正式决策**：去掉宏隐藏，恢复 helper 直接调用或等价的真实可见入口，使检查器如实报 57；若这 4 个共享本文件原语确属合理新入口，由 captain/门禁 owner 明确批准将 `island_entry_check.ps1` 预算从 55 调整到 ≥57（并在报告说明为何 4 条新入口必要、是否可合并），连同门禁脚本变更一起复审；**不得悄悄改预算或宏隐藏**。
  2. **不新增跨岛入口**：把 reader/writer enter/exit/gate 逻辑直接内联进已有岛内函数（或让 helper 成为同一既有入口下的调用、不产生新的非岛→岛直接 CALL 边；例如把共享原语做成文件内 `static __forceinline` 且同时更新门禁解析器支持强制内联/宏展开以反映真实代码——若改检查器仍需明确批准并复审）。修复后必须运行未改/经批准改动的 `island_entry_check.ps1`，并在实现/复审记录中给出真实 doors 数与预算依据。
- 补充：`island_alloc/island_write/irql_contract/passive_api` 等门禁本轮独立运行仍 PASS，说明 helper 本身是允许的岛内原子原语；F1 是**门禁完整性/可见性**阻断，不是这些原语含分配/阻塞。

### F2（Low，非阻断，理论边界）：seq 住宿余量不足 + commit 失败归类

- 位置：`npt_reg_claim:691`（`seq > MAX-2` 才拒）、`npt_reg_commit_leased:725`（`seq > MAX-3`）、`npt_split_publish:1107-1109`、`npt_merge_4kb_to_2mb:1352`。
- 事实：`EMPTY` 槽 seq 为 `MAX-2/-3/-4` 时 claim 仍可成功得到 READY seq `MAX/-1/-2`，随后 `commit_leased` 因 `seq > MAX-3` 返回0并计 `seq_bad`；`npt_split_publish` 将其与真正“被 merge 抢先”统一当作 `SP_RACE_MERGED` 返回 SUCCESS，PDE 已 small/槽 READY 合法存在，不 UAF/不破坏；但随后 merge 对该槽转 RETIRING 时 `:1352` 又因 `seq > MAX-2` 失败，保留 PDE large/槽 READY access GATE 的隔离泄漏并返回 STATUS_RETRY。需要约 2^61 次状态迁移才到边界，现实寿命不可达，故非阻断；但说明 F2 只堵住了原先的 READY 回绕，未保证全生命周期余量/失败原因区分。
- 建议（下次修改一并处理）：claim 统一预留 `EMPTY→RESERVED→READY→LEASED→RETIRING→EMPTY` 所需的最大步数（至少 `seq <= MAX-5`；若 01c 还需 RETIRING→RECLAIMING→EMPTY 则按最长迁移检查），或为 commit 失败返回独立原因（`SP_COMMIT_SEQ`）而非复用 RACE_MERGED；可在 `registry_model.py` 加窄 61 位边界回归。非阻断，不改变 F1 结论。

### 其它非 finding 观察

- `g_npt_retire_pending` 在 give_back REJECTED/BROKEN 时不递减（隔离槽保留 pending 诊断值）；cleanup 后全局计数可能保留，非安全路径，记录/遥测口径说明即可。
- `npt_cleanup` 保留既有 `m->pd_va[j]` 按 PD 遍历写法（非 01c 新引入）；未发现新的非叶表释放回归。
- t25 docs 行号漂移已由实施报告 §4.1 清单披露，非实现缺陷；`source_citation_check` 本轮实跑 PASS（仅非空校验）。

## 4. 模型与静态/构建核对（本轮独立运行）

- `m4/retire_model.py`：**EXIT=0 `RESULT: ALL CHECKS PASSED`**。旧 01b 残留反例 violations：`old_reader_vs_merge_direct_free_uaf` 10（terminals35）、`old_leaf_writer_vs_merge_lost_write` 10（35）、`old_merge_leaks_reserve_handle` 1（1）；新穷举 4 组全部 0 违规/无截断：reader_vs_merge_vs_reclaim 17091 terminals/55779 nodes、leaf_writer_vs_merge_vs_reclaim 10308/33853、merge_vs_merge_vs_reclaim 4380/14039、merge_vs_split_vs_reclaim 1170/4406；定向 6 项 PASS（容量满拒绝→回收恢复、reserve handle gen2→4 容量恢复、REJECTED→BROKEN 不 free、reader 槽满 fail-closed、cleanup drain、活跃读者阻塞 reclaim）；stress rounds=1500 ops=2980 errors=0（reader_uaf/double_free/unsafe_free/lost_write/anomalies 均0）。
- `m4/registry_model.py`：**EXIT=0 ALL CHECKS PASSED**（旧4反例36/60/8260/2400；新7组穷举0；stress1500/2987/0；`[01c-residual]` 仍复现 01b 旧行为，归01c已由新模型覆盖）。
- `m4/reserve_model.py`：**EXIT=0 ALL CHECKS PASSED**（旧2反例各1；8组穷举0；F1 pre-fix UAF 复现/fixed gen_cas 0 violations；stress2500/4747/0）。
- 静态门禁本轮独立运行：`island_alloc_check.ps1` EXIT0 PASS（0/88，135 island funcs）、`island_write_check.ps1` EXIT0 PASS（195 sites，none reachable）、`irql_contract_check.ps1` EXIT0 PASS、`passive_api_check.ps1` EXIT0 PASS（135/771）、`island_entry_check.ps1` 正常输出 EXIT0 PASS（53 doors）**但按 F1 展开宏后实际57>55，不能作为有效通过证据**、`eol_check.ps1` EXIT0 PASS、`source_citation_check.ps1` EXIT0 PASS（123 citations/122 resolved/1 HIST）。
- 构建证据只读核对：`work/m4-arch01c/build_729_final.log`（SHA-256 `BB2E12B2…`）：`BUILD_ID=20261220_073608`(:1)、`ALL SOURCE CHECKS PASS`(:303)、`ALL MAP CHECKS PASS`(:441)、`image sha256=877395DEA3A72A69938D3D4E4951F942C4D165CFFE518D2F50274540FDEE0481 size=329088 sig=UnknownError signer=CN=YuanGuardHV Test`(:453)、`Build SUCCESS`(:454)、`BUILD_EXIT=0`(:455)、无 `[FAIL]`；当前 `bin` 实测 `877395DE…`/329,088 字节；`C:/yghv_pa.sys` 仍 `0811C5C2…`/324,480；服务 STOPPED；HEAD `6c022807…` 未变；manifest image/deployed 记录一致；实现/备份/模型输出 SHA 与实施报告一致。**注意：该构建日志的 `ALL SOURCE CHECKS PASS` 依赖 F1 的宏隐藏门禁结果，修复 F1 后需要重跑相应门禁/必要时重建并重新给证据。**

## 5. 复审最终意见

- **verdict：`needs_revision`**。修复 F1（岛入口门禁不可用宏隐藏规避；要么恢复真实调用并正式调整预算≥57，要么重构为不新增跨岛入口；修复后重新运行真实门禁并重交复审）；同时建议一并处理 F2 Low 边界（非阻断）。
- 核心 ARCH-01c 运行协议、模型回归、PASSIVE 调用点、cleanup/reserve 兼容性、构建产物哈希均核对通过；本发现不涉及要求回滚协议实现，仅门禁完整性/验收证据不通过。
- 未修改任何实现、模型、门禁或设备；本轮只新增本复审报告。

---

## 6. 第二轮复审结论（attempt 2，t27 修复；2026-12-20 08:18 本地）

- 复审范围：只读核对 t27 对 F1/F2 的修复及回归；上文 §1–§5 为第一轮（t22 首版）历史结论。
- 修复后源码/测试哈希：`npt_core.c` `74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5`（1986 行）；`npt.h` 未变 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`；调用点 `control_device.c` `BBC47664…`、`yghv_pt.c` `138BFBCF…`、`protect.c` `C45994F4…` 未变；`tests/island_entry_check.ps1` `9334480B…`（captain 已批准预算 57）；`m4/retire_model.py` `8F1B242E…`、`registry_model.py` `D451C0DC…`、`reserve_model.py` `4C6F5C54…` 未改。

### 6.1 F1 修复核对 — 关闭

- **宏已彻底移除**：`npt_core.c` 全文 grep `YGHV_NPT_READER_ENTER/EXIT`、`YGHV_NPT_PT_WRITER_ACQUIRE/RELEASE` 0 处命中（无定义、无调用、无 forceinline 隐藏）。与 `backup/npt_core.c.t27pre.bak`（SHA `5C5F5B78…`）diff 仅 F1 宏删除/直接调用恢复与 F2 seq/commit 改动（+91/−59，hunk 集中在 `:26,628-755,1100-1145,1189,1449,1611-1966`），核心 reader/merge/reclaim/cleanup 逻辑未变。
- **直接调用恢复**：所有 leaf API 直接调用 4 个 helper：`npt_rd_enter_impl`（8 处含定义，调用点 `:1650/:1700/:1752/:1783/:1805/:1853/:1967`）、`npt_rd_exit_impl`（28 处含定义）、`npt_pt_writer_acquire_impl`（4 处含定义）、`npt_pt_writer_release_impl`（4 处含定义）；无宏或跳板隐藏。
- **门禁预算正式批准**：`tests/island_entry_check.ps1:30` 为 `$maxEntryEdges = 57   # ARCH-01c approved 2026-12-20 (captain): +4 real island entries npt_rd_enter_impl/npt_rd_exit_impl/npt_pt_writer_acquire_impl/npt_pt_writer_release_impl; no macro hiding`；`baseline=42` 未动；改动仅此一行（diff 确认）。本轮独立运行实报 `[island] 139 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 57)` → `[PASS] island entry: ... within budget`，EXIT0。此前本复审独立按同算法展开重算为 57，与门禁实报一致；真实可见、无隐藏。**F1 关闭。**

### 6.2 F2 修复核对 — 关闭

- **生命周期余量**：`npt_core.c:633-634` 新增 `YGHV_NPT_REG_CLAIM_RESERVE 8ULL`、`YGHV_NPT_REG_CLAIM_SEQ_MAX = SEQ_MAX - 8`；`npt_reg_claim:698` 仅接受 `seq <= CLAIM_SEQ_MAX` 的 EMPTY 槽，其余计 `g_npt_reg_seq_bad` fail-closed。最长路径 RESERVED(+1)→READY(+2)→LEASED(+3)→RETIRING(+4)→RECLAIMING(+5)→EMPTY(+6) 后仍有 2 步余量；以前 EMPTY seq=MAX-2/-3/-4 可 claim 得 READY seq=MAX/-1/-2 再 commit 永久失败的问题被消除。
- **commit 结果区分**：`:732-756` `npt_reg_commit_leased` 返回 `YGHV_NPT_COMMIT_OK/RACED/SEQ/BAD`：CAS 成功 OK；seq 余量不足（`seq > MAX-3`）`SEQ` 并计 seq_bad；CAS 失败后重读 ctl，仅状态为 RETIRING/RECLAIMING/BROKEN/EMPTY（已被 merge 抢先退休/回收）才返回 `RACED`；仍 READY/LEASED 却失败返回 `BAD`（调用方计 anomaly）。
- **split_publish 分类**：`:1134-1145` OK→`SP_PUBLISHED`；RACED→`g_npt_reg_commit_lost++`/`SP_RACE_MERGED`（真正 merge race 仍 SUCCESS）；SEQ/BAD→`g_npt_reg_commit_fail++`（BAD另计anomaly）/新枚举 `SP_COMMIT_FAIL=6`，不再误报 SUCCESS。PDE 已指向本 PT 的失败路径不 free/不 give_back，保留槽/PT：`npt_split_2mb_to_4kb:1190` 返回 `STATUS_RETRY`；`npt_split_4k_safe:1612-1616` `g_npt_split_refusals++` 返回 `STATUS_RETRY`（不归还 handle）。剩余理论异常/损坏路径 fail-closed 不 UAF/不 double free，正常生命周期因 8 步预留不触发。**F2 关闭。**

### 6.3 回归/静态/构建读数（本轮独立复核）

- 三模型独立重跑（模型源未改）：`retire_model.py` EXIT0 ALL CHECKS PASSED（旧残留反例 violations 10/10/1；新4组穷举0违规17091/10308/4380/1170终态；定向全PASS；stress 1500/2980/errors0）；`registry_model.py` EXIT0 ALL CHECKS PASSED（旧4反例36/60/8260/2400；新7组0；stress1500/2987/0；`[01c-residual]` 属 01b旧行为）；`reserve_model.py` EXIT0 ALL CHECKS PASSED（旧2反例各1；8组0；F1 pre-fix UAF/fixed gen_cas 0；stress2500/4747/0）；与 `work/m4-arch01c/t27-*.txt` 归档一致。
- 静态门禁独立重跑当前源码：`island_alloc_check.ps1` EXIT0 PASS（0/88 allocation sites，139 island functions）；`island_write_check.ps1` EXIT0 PASS（195 write sites，none reachable，139 island funcs）；`irql_contract_check.ps1` EXIT0 PASS；`passive_api_check.ps1` EXIT0 PASS（11 sites，none VMEXIT，139 island/775 PASSIVE）；`island_entry_check.ps1` EXIT0 PASS（139 funcs/17 roots/57 doors/budget57）；`eol_check.ps1` EXIT0 PASS；`source_citation_check.ps1` EXIT0 PASS（完成自检，docs行号 t28 已同步；详见 t27-final日志 123 citations/122 resolved/1HIST）。
- 构建日志只读 `work/m4-arch01c/t27-build_729_final.log`：`BUILD_ID=20261220_081118`(:1)、`ALL SOURCE CHECKS PASS`(:303)、`ALL MAP CHECKS PASS`(:441)、`image sha256=1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A size=329088 sig=UnknownError signer=CN=YuanGuardHV Test`(:453)、`Build SUCCESS`(:454)、`BUILD_EXIT=0`(:455)、无 `[FAIL]`。当前 `bin/yuanguard_hv.sys` 实测 `1E270791…`/329,088；`C:/yghv_pa.sys` 仍 `0811C5C2…`/324,480（未部署）；服务 `yghvpa` STOPPED；HEAD `6c022807…` 未变；manifest generated 08:15:21、img=1E27…/329088、deployed=0811… 一致。.m4-arch01c/t27-model输出哈希与报告一致。

### 6.4 第二轮最终判定

- **F1：已关闭**（宏隐藏消除、直接调用恢复、 captain 正式批准预算 57，实报 139 funcs/17 roots/57 doors PASS，与本复审展开重算一致）。
- **F2：已关闭**（claim 预留 8 步全生命周期余量；commit 返回 OK/RACED/SEQ/BAD；SEQ/BAD→SP_COMMIT_FAIL，2mb/4k_safe 返回 STATUS_RETRY 不回收已发布 PT，不再误报成功）。
- 核心 01c 协议（reader代际、merge GATE+延迟退休、reclaim give_back/alloc free/BROKEN 隔离、leaf writer互斥、cleanup drain、PASSIVE调用点）与 t23 第一轮通过结论一致且 t27 diff 未触碰其逻辑；三模型/静态/构建读数全部通过。
- **t23 第二轮最终 verdict：`PASS`（通过）。** 仅保留已披露限制：无实机验证（候选镜像 1E27…/329088，部署仍 0811…）、性能/延迟回收调用时机未实测、弱内存/TLB shootdown/硬件A-D/原始PT写者不在范围、BROKEN quarantine 故意隔离。

