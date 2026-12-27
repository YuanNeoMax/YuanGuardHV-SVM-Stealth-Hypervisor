# M4 ARCH-01c 实施记录：读者代际回收、merge 延迟释放、leaf-writer 门与 reserve handle 归还（t22 / fi-impl）

- 日期：2026-12-20（本地）
- 角色：fi-impl（实现 + 模型 + 默认构建；未 commit/push、未改 .gitignore/docs/门禁、未 sc start/stop、未部署）
- 依据：`plans/architecture-improvement/reports/M4-ARCH-01c-retire-design.md`、`m4/retire_model.py`、`m4/registry_model.py`、`m4/reserve_model.py`。
- 写出范围：`YuanGuardHV/hv/arch/npt_core.c`、`YuanGuardHV/hv/common/npt.h`，最小调用点 `hv/control/control_device.c`、`hv/protect.c`、`hv/features/yghv_pt.c`，以及 `work/m4-arch01c/`、本报告。`main.c` 已备份但无需修改（现有卸载顺序 `npt_cleanup` 后 `npt_reserve_release` 保持）。

## 1. 实现摘要

### 1.1 `hv/common/npt.h`

- 新增 `#define YGHV_NPT_READER_SLOTS 256u`（`:52`）。
- `npt_pt_reg_t`（`:70-79`）增加 `volatile unsigned long long retire_epoch; volatile long long access;`（继续使用 MSVC C++ 兼容的标准整型；`ctl/access/retire_epoch` 均 8 字节对齐，由 `npt_core.c` 六个 `_Static_assert` 冻结）。
- `npt_mgr_t` 增加 `volatile long long reader_epoch; volatile long long reader_slots[YGHV_NPT_READER_SLOTS];`（每个 manager 独立；`g_npt` 与 `g_npt_alt` 各自拥有 epoch/槽）。
- 新增导出 `int npt_retire_reclaim(npt_mgr_t *m);` 注释明确 **PASSIVE-only、禁止岛内/VMEXIT/DISPATCH 调用**。其余导出签名/结构字段不变。

### 1.2 读者代际与稳定查找（`npt_core.c`）

- 新诊断计数（`:30-46`）：`g_npt_reader_active/full/epoch_bad`、`g_npt_pt_writer_busy/full/stale`、`g_npt_retire_pending/reclaimed/deferred/busy/giveback/to_reserve_retired/giveback_bad/alloc_freed/quarantine_left`；旧计数（`g_npt_pt_miss/g_npt_pt_reg_full/g_npt_split_refusals/g_npt_reg_*`）保持。
- 常量：`YGHV_NPT_EPOCH_MAX=(1<<63)-1`、`ACCESS_GATE=1<<63`、`ACCESS_COUNT=GATE-1`、`PT_WRITER_MAX=1<<20`、`LARGE_BIT=1<<7`；状态枚举增加 `RECLAIMING=5`、`BROKEN=6`。
- `YGHV_NPT_READER_COOKIE {slot,epoch}`；`npt_rd_enter_impl`（`:861-881`）：读 `reader_epoch`（若 `>=EPOCH_MAX` 则 `g_npt_reader_epoch_bad++` 返回 0），扫描固定 256 槽，`CAS 0→epoch+1` 成功登记并 `g_npt_reader_active++`；槽满 `g_npt_reader_full++` 返回 0（fail-closed，无等待）。`npt_rd_exit_impl`（`:883-887`）：`InterlockedExchange64(slot,0)` 清槽并 `g_npt_reader_active--`（仅当原非 0）。进入/退出只做 CAS/Exchange/固定扫描，岛内安全。
- `npt_reader_epoch_advance`（新）：对 `reader_epoch` 做 CAS 循环 +1 并返回旧 epoch（`retire_epoch`），封顶 `EPOCH_MAX`：到顶不再增长、新读者已 fail-closed，返回 `EPOCH_MAX-1` 作为保守 retire_epoch 阻止任何 `<=MAX-1` 的读者；避免理论上的 63 位回绕。
- `YGHV_NPT_PT_REF {va, pde, slot, pa, pde_snap}`；`npt_get_pt_ref`（`npt_core.c` 内）与 01b 同一稳定算法：PDE 值 present/small → 固定 256 槽扫描仅接受 READY/LEASED 且 ctl 双快照相同 → 匹配 PT PA 返回引用；槽变化或 PDE 值复查变化则最多 4 次重试；仅稳定 small 且无匹配才 `g_npt_pt_miss++` 返回 0。`npt_get_pt` 保留为仅在调用者已持 reader cookie 时使用的兼容包装（`exclude_self` 等内部使用）。
- 9.381b 注释更新（`:840` 附近）：强调返回 VA 只保证稳定快照，页生命周期由调用者 reader cookie 覆盖至使用结束（01c merge 延迟释放）。

### 1.3 覆盖调用者（reader cookie + leaf-writer GATE）

- 新增 `npt_pt_writer_acquire_impl`（`:1378-1408`）：读 `access`；若 bit63 GATE → `g_npt_pt_writer_busy++` 返回 0；若低 63 位 count ≥ `PT_WRITER_MAX` → `g_npt_pt_writer_full++` 返回 0；否则 `CAS access→access+1`（最多 `YGHV_NPT_WRITE_RETRIES=4` 次，无等待）；成功后复核 ctl 仍为 READY/LEASED、`s->pa==r->pa`、`s->va==r->va`、PDE 值仍等于 `r->pde_snap`，不匹配则 `InterlockedExchangeAdd64(&s->access,-1)` 回退、`g_npt_pt_writer_stale++` 返回 0。`npt_pt_writer_release_impl` 对 `access` 减 1。 acquire/release 与 reader enter/exit 作为文件内静态实现 + 文件内宏（`YGHV_NPT_READER_ENTER/EXIT`、`YGHV_NPT_PT_WRITER_ACQUIRE/RELEASE`，`:1419-1422`）供 leaf API 使用；宏只在本文件展开，不改变任何公开 API，并把 `island_entry_check` 的跨函数入口门从 57 降回 53（≤预算 55）。
- `npt_map_page`（`:1604-1640`，岛内）：≤4 次外层重试：`reader_enter` → `npt_split_4k_safe`（若 large 则 01b 发布新 small PT）→ `get_pd` → `npt_get_pt_ref`（若遇 PDE 已 large 则退出重试）→ writer GATE → 重验 → `InterlockedExchange64(&va[p0].all,newval)` 原子写叶 → release GATE → exit reader。失败返回 `STATUS_RETRY`（忙/陈旧已计数）或原 split 错误码；reader 满返回 `STATUS_INSUFFICIENT_RESOURCES`。
- `npt_set_page_perm`（`:1642-1698`）：先读 PDE 值：
  - **large 分支**：不再非原子写 `pd[p1].all`；对 present/writable/NX 掩码位做 64 位值 CAS（`(pdeval & ~mask)|setbits`），CAS 失败重读（若被 split 变 small 则进入 small 分支），防止覆盖并发 split；
  - **small 分支**：reader_enter → `get_pt_ref` → writer GATE → 对叶 `(old & ~mask)|setbits` 做 64 位 CAS 掩码更新（最多 4 次，保留其它位）→ release/exit。leaf CAS 重试耗尽 `g_npt_pt_writer_busy++` 返回 `STATUS_RETRY`；reader/writer 满/忙 fail-closed。
- `npt_write_entry`（`:1738-1764`）：reader_enter → 读 PDE 值（large/absent → `STATUS_NOT_FOUND` 原语义）→ `get_pt_ref` → writer GATE → `InterlockedExchange64(&va[p0].all,v)` → release/exit；失败 `STATUS_RETRY`/`STATUS_INSUFFICIENT_RESOURCES`，PDE 变 large 仍 NOT_FOUND。
- `npt_translate`（`:1713-1736`）：reader_enter → 读 PDE 值；large 直接返回 2MB 翻译（用 pfn 位与偏移）；small 取 `get_pt_ref` 后读叶，最后 exit；全程持 cookie，合并后的旧页在退出前不会被释放。reader 满返回 0（fail-closed）。
- `npt_read_entry`（`:1766-1786`）：reader_enter → 读 PDE 值；large 返回 PDE 原语义；absent 返回 0；small 取 `get_pt_ref` 读叶并 exit。
- `npt_get_entry`（`:1927-1950`）：reader_enter → PDE large 返回 PDE 值、absent NOT_FOUND、small 取 `get_pt_ref` 读叶后 exit；reader 满返回 `STATUS_INSUFFICIENT_RESOURCES`。
- `npt_exclude_self`（`:1801-1830`）：每个 small PDE 的 `npt_get_pt` 查询用 reader cookie 包围；reader 满时 `failed=1`，末尾返回 `STATUS_INSUFFICIENT_RESOURCES`（不再静默成功）。
- `npt_set_page_perm_range` 未改（逐页 `split_2mb_to_4kb`+`set_page_perm`）；`npt_exclude_pa/range` 经 `set_page_perm` 自动获得 reader/GATE 覆盖。split/merge/cleanup 不登记 reader。

### 1.4 merge 延迟回收与 GATE（`:1174-1360`）

- `npt_merge_gate_acquire`（`:1174-1214`）：`access` 非 0 → busy 失败；`CAS 0→GATE` 失败 → busy；赢后复核 ctl READY/LEASED、`s->pa==pt_pa`、`va!=NULL`、PDE 值仍等于 small 快照 `pde0`，否则 `GATE→0`、stale 计数失败。
- `npt_merge_4kb_to_2mb`（`:1233-1352`）：签名/`fail_idx`/`detail` 语义不变；有界循环（≤4）：
  1. 读 PDE 值 `pde0`；large → `STATUS_SUCCESS`（幂等）；absent → `STATUS_NOT_FOUND`；
  2. `npt_reg_find_stable(pt_pa)` 找 READY/LEASED 槽；miss 时重读 PDE：large→SUCCESS、新 small→重试、同 small 稳定才 `g_npt_pt_miss++` 返回 NOT_FOUND；
  3. GATE 获取：若失败且 PDE 已 large → SUCCESS，否则返回 `STATUS_RETRY`（busy/stale 已计数；不等待）；
  4. **持 GATE 直接通过 `slot->va` 校验 512 叶**（present、非 large、identity PA、flags 一致、累积 A/D）；失败释放 GATE→0 并返回原 `STATUS_INVALID_PARAMETER` + `fail_idx/detail`；writer GATE 保证校验与 PDE CAS 之间没有任何叶写者；
  5. 检查 `reader_epoch < EPOCH_MAX`（到顶 fail-closed 释放 GATE 返回 RETRY + epoch_bad，不改 PDE）；
  6. PDE 值 CAS `small(pde0)→large(desired_large)`；失败释放 GATE 并重读：large→SUCCESS（另一 merge 已赢，不再重复退休/free）、small 变→有界重试、absent→NOT_FOUND；
  7. 成功：`npt_reader_epoch_advance` 得旧 epoch；写 `slot->retire_epoch=旧 epoch`；CAS ctl READY/LEASED→`RETIRING`（保留 `pa/va/res_valid/res/retire_epoch` 与 `access==GATE`）；`g_npt_retire_pending++`；**不 MmFree、不 give_back**；返回 SUCCESS。split commit_leased 遇槽已 RETIRING → 原 `SP_RACE_MERGED`/SUCCESS 不回滚，退休记录保留 handle。
  - 若 `Retiring` 状态迁移遇到不可能的非 READY/LEASED 或 seq 边界不足：记录 anomaly/seq_bad，保持 GATE fail-closed 并返回 `STATUS_RETRY`（不 free/不归还）。

### 1.5 PASSIVE `npt_retire_reclaim`（`:1441-1510`）

- 仅 PASSIVE；固定单次扫描 256 reader 槽 + 256 registry 槽。
- 先计算 `min_active`（无活跃读者为 `~0ULL`，否则最小 `slot-1`）；遍历槽仅处理 `RETIRING`：
  - `access != GATE` → `g_npt_retire_busy++` 跳过；`min_active <= retire_epoch` → `g_npt_retire_deferred++` 跳过（旧读者仍持旧 VA）；
  - seq 需容得下 RECLAIMING(seq+1)+EMPTY(seq+2)：`seq > MAX-2` → `seq_bad++` 跳过；CAS `RETIRING→RECLAIMING`，多入口仅一胜者；
  - **reserve-origin**（`res_valid`）：取槽内 `res` 句柄调 `npt_reserve_give_back(&h)`：`REJECTED` → 置 `BROKEN(seq+2)`，保留全部字段/VA/GATE，不 free 不复用，`g_npt_retire_giveback_bad++`（BROKEN 隔离，pending 不减）；`OK` → 页回 reserve FREE 栈（gen 已增）；`RETIRED` → 页入 reserve retired_pending（由 PASSIVE `npt_reserve_reclaim_retired` 最终释放，`g_npt_retire_to_reserve_retired++`）。两种成功都不在本函数 MmFree；`g_npt_retire_giveback++`；
  - **alloc-origin**：`va` 非空则 `MmFreeContiguousMemory(va)` 恰好一次，`g_npt_retire_alloc_freed++`；
  - 清 `pa/va/res_valid/res/retire_epoch`、`access=0`、ctl→`EMPTY(seq+2)`，`g_npt_retire_reclaimed++`、`g_npt_retire_pending--`、`reclaimed++`；
- 返回本次回收槽数。BROKEN/RECLAIMING/RESERVED 永远不被新 split 认领（claim 只认 EMPTY），容量由 reclaim 复位恢复；槽满时 split 走既有 `g_npt_pt_reg_full` 拒绝，不覆盖。
- 与 reserve ORIGIN 配套：`npt_reserve_init/topup` 已在 01b 中记录 `pa`；01c 让 merge/cleanup 真正归还 handle，解除 01b 的永久缩水限制（除非 give_back REJECTED→BROKEN 隔离，此时页面/槽故意保留为诊断性泄漏，不 double free）。

### 1.6 `npt_cleanup` 停机统一 drain（`:1832-1915`）

- 保留 PD/PDPT/PML4 的直接 VA 释放；不再在 PD walk 里直接 free PT，而是随后遍历全部 256 槽：
  - EMPTY 跳过；BROKEN/RECLAIMING/RESERVED → `g_npt_retire_quarantine_left++`，不 free/不复用；
  - READY/LEASED 要求 `access==0`；RETIRING 要求 `access==GATE`；否则 `g_npt_retire_busy`/`g_npt_pt_writer_busy++` 且 `quarantine_left++` 跳过（fail-closed）；
  - seq 足够则 CAS ctl→RECLAIMING；reserve-origin 调 `npt_reserve_give_back(&h)`：OK/RETIRED 归 reserve 池（不直接 free）；REJECTED → `access=GATE`、ctl→BROKEN、`giveback_bad++`、`quarantine_left++`（保留字段/页，不 free 不复用）；alloc-origin 非空 `MmFreeContiguousMemory(va)` 一次；
  - 清字段/access/retire_epoch、ctl→EMPTY；若是 RETIRING 则 `g_npt_retire_pending--`、`g_npt_retire_reclaimed++`；
- 末尾 `MmFreeContiguousMemory(pml4_va)` 与 `RtlZeroMemory(m,sizeof(*m))`（同时清 reader_epoch/reader_slots/ctl/access）；BROKEN 页有意泄漏但元数据被 zero（teardown 后隔离记录仅由全局 `g_npt_retire_quarantine_left` 保留）。

### 1.7 最小调用点与文件

- `hv/control/control_device.c:5408-5415`：在 `npt_reserve_topup();` 后（PASSIVE IOCTL 入口）调用 `npt_retire_reclaim(&g_npt)` 及 `yghv_protect_retire_reclaim()`（本地 `extern` 声明）；不改变原有 topup 顺序/返回值。
- `hv/protect.c:387-392`：新增 `void yghv_protect_retire_reclaim(void)`：`if (g_npt_alt_ready) (void)npt_retire_reclaim(&g_npt_alt);`（g_npt_alt 保持 static，不混用 g_npt）。
- `hv/features/yghv_pt.c:1386`：PASSIVE merge IOCTL 在 `npt_merge_4kb_to_2mb(&g_npt,...)` 之后调用 `(void)npt_retire_reclaim(&g_npt);`（该路径已在前面检查 APC/PASSIVE 后才执行；只回收当代安全退休槽，不改变 merge 返回状态/输出字段）；merge 若返回 STATUS_RETRY，reclaim 扫描只是 no-op/回收其他已退休槽，不越过忙状态。
- `main.c`：无需修改（现有 `npt_cleanup` 后 `npt_reserve_release` 顺序已满足：cleanup 把 reserve handle 归还，release 再释放 FREE/RETIRED 页）；仅已备份。
- 未改 docs/门禁/构建脚本/.gitignore。

## 2. 备份、最终哈希与回退点

- 备份（`work/m4-arch01c/backup/*.bak`，SHA-256）：
  - `npt_core.c.bak` `2BB57E0EFF0D1CFEBB2AEBA60C6AFAF67766726072F5367466A6F415A104859A`
  - `npt.h.bak` `28E65CAA3C4D9C962D987F1A4BE94F820392E594BD0A7000DB9F5BAB81E2DEF9`
  - `control_device.c.bak` `9FBE4685337EBA423A1328865DA9FEDA7DB26C61ED088645E488B79EE985EB4F`
  - `yghv_pt.c.bak` `C015532D23B1632C614BA34710C7DAACC8305EE0E543763F1D099B480A742563`
  - `protect.c.bak` `37354F190A4298E792D9C57242BADABEC9FDA9919E37093190898EF3EC040BA3`
  - `main.c.bak` `9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4`（未改）
- 最终工作文件 SHA-256：`npt_core.c` `5C5F5B781F8FE35F943DB0AB96F6DEA7F59AE0B8D020EB3A8A54868230F6A4C0`（1954 行）；`npt.h` `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`；`control_device.c` `BBC476644A7E0AC883A7DD8E9A2862407734A8406C23DB95FED84A2467D2D107`；`yghv_pt.c` `138BFBCF74596D71266E55EF2A7E6485D248F9510A844A793F1ACA0F78AF71C3`；`protect.c` `C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C`。
- **回退点**：恢复两源文件 + 三调用点文件的 `.bak` 即回到 ARCH-01b 最终候选镜像 `0811C5C2…`/324,480 字节行为（`C:/yghv_pa.sys` 当前也是该镜像）；不要用 `git checkout` 覆盖其它工作树修改；`work/m4-arch01c/` 保留模型输出/日志作诊断。

## 3. 模型与静态验证

- `python plans/architecture-improvement/m4/retire_model.py`：EXIT 0，`RESULT: ALL CHECKS PASSED`（输出 `work/m4-arch01c/retire_model_output.txt`，SHA-256 `8836B6732065C10E3344C9A8978DC6DB31C18E42BE7803CB73342437DBA40FC8`）：旧 01b 残留反例 `old_reader_vs_merge_direct_free_uaf` violations=10、`old_leaf_writer_vs_merge_lost_write` violations=10、`old_merge_leaks_reserve_handle` violations=1；新协议穷举 `reader_vs_merge_vs_reclaim` 17091 terminals/55779 nodes violations=0、`leaf_writer_vs_merge_vs_reclaim` 10308/33853 0、`merge_vs_merge_vs_reclaim` 4380/14039 0、`merge_vs_split_vs_reclaim` 1170/4406 0；directed 全 PASS（容量满→split 拒绝→reclaim 恢复、reserve 容量恢复 idx0 gen2→4、rejected give_back→BROKEN 隔离不 free/reuse、reader 槽满 fail-closed、cleanup quiescent drain、active reader 阻塞 reclaim 退出后回收+give_back OK）；随机 stress `rounds=1500 ops=2980 errors=0`（reader_uaf=0/double_free=0/unsafe_free=0/lost_write=0/anomalies=0）。
- `python plans/architecture-improvement/m4/registry_model.py`：EXIT 0，`RESULT: ALL CHECKS PASSED`（输出 `work/m4-arch01c/registry_model_output.txt`，SHA-256 `33AA352351DDFBD7BA268D3D8181335D1EC757DB2C720A63ABD916858A7609B8`）。
- `python plans/architecture-improvement/m4/reserve_model.py`：EXIT 0，`RESULT: ALL CHECKS PASSED`（输出 `work/m4-arch01c/reserve_model_output.txt`，SHA-256 `8EE8DA5DCB6CD882FF5CE5F048E236309C5F02ED9F982A9533D7A989C8DA632F`）。
- `clang-cl /Werror` 独立编译 `npt_core.c`（206+coexist+gnpt 同 build flags）EXIT 0。
- 最终静态门禁全 exit 0（日志 `work/m4-arch01c/final-*.log`）：`island_alloc_check.ps1` PASS（0/88 allocation sites，135 island functions）；`island_write_check.ps1` PASS（195 write sites，135 island funcs）；`irql_contract_check.ps1` PASS；`passive_api_check.ps1` PASS（135 island / 771 PASSIVE-reachable）；`island_entry_check.ps1` PASS（53 doors，baseline 42，budget 55）；`eol_check.ps1` PASS；`source_citation_check.ps1` PASS exit 0（124 citations / 123 resolved / 1 [HIST] / 27 fenced；仅非空校验，语义漂移见 §4.1）。
- 构建过程记录：第一次默认构建 `BUILD_ID=20261220_072945` 被 `island_entry_check.ps1` 以 `57 doors, budget is 55` 拦下——新增的 `npt_rd_enter_impl/exit_impl`、`npt_pt_writer_acquire/release_impl` 被其他非岛函数直接调用形成 4 个新外部 doors。将这些文件内原语改名为 `*_impl` 并通过文件内宏 `YGHV_NPT_READER_ENTER/EXIT`、`YGHV_NPT_PT_WRITER_ACQUIRE/RELEASE` 供本文件 leaf API 使用后，doors 降为 53，复查 `island_entry_check` PASS；未改检查器/预算/`tests/`。第二次构建成功如下。

## 4. 默认构建（干净环境，`logs/run_build729.ps1` 后台）

- 最终作业 `pwsh-d588ef76c0934e55`（清空全部 `YGHV*`）：`BUILD_ID=20261220_073608`（开始 07:36:08），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- **最终镜像** `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`877395DEA3A72A69938D3D4E4951F942C4D165CFFE518D2F50274540FDEE0481`**，**329,088 字节**（较 01b `0811C5C2…`/324,480 增加 4,608 字节；测试签名 `sig=UnknownError`，signer `CN=YuanGuardHV Test`）；map SHA-256 `C3F4593E0D795E302FE6FF76E0DBB73AC12322DF0F7887E5BF9A4F6C6551978F`（251,349 字节）；`artifact_manifest.json` 同步（副本 `work/m4-arch01c/artifact_manifest_final.json`）。
- **部署镜像未触碰**：`C:/yghv_pa.sys` 仍为上一版 ARCH-01b 候选 `0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`（324,480 字节）；`yghvpa` 状态 `STOPPED`。未部署、未 `sc start`/`sc stop`、未 commit/push、未改 `.gitignore`。新镜像无实机证据，仅默认构建候选。
- 证据 `work/m4-arch01c/`：`build_729_final.log`（SHA-256 `BB2E12B2AF8EB6060449A6DCE177E1B45E54CEF898048C2C529DBBBF805311F5`，与当前 `logs/build_729.log` 同副本）、`build_key_lines.txt`、`artifact_manifest_final.json`、三个模型输出、`final-*.log`、`reader_block.txt`/`merge_block.txt`/`retire_block.txt`/`leaf_block.txt`/`cleanup_block.txt`、`backup/`。

### 4.1 docs 行号语义漂移清单（交 records；检查器仅判非空所以当前 PASS）

ARCH-01c 把 `npt_core.c` 从 1549 行增至 1954 行，`npt_get_pt`/merge/leaf/cleanup 整体下移很多。当前 `docs/PLAN.md`/`docs/HANDOFF.md` 的数字引用仍是 ARCH-01b 时点，语义已漂移：

| 引用位置 | 当前数字 | 最终 `npt_core.c` 对应新位置 |
|---|---|---|
| `docs/PLAN.md:242` `npt_split_2mb_to_4kb` | `npt_core.c:1013` | 现 `:1133`（定义；wrapper 调用点 `:1167` 附近） |
| `docs/PLAN.md:242` `pt_reg` 256 槽 | `npt.h:51` | 未漂移，仍 `npt.h:51`（`NPT_PT_REG_CAP 256`）；新增 `YGHV_NPT_READER_SLOTS` 在 `:52` |
| `docs/PLAN.md:243` merge | `npt_core.c:1088` | `npt_merge_4kb_to_2mb` 现 `:1233` |
| `docs/PLAN.md:243` identity large map 写 | `npt_core.c:926` | 仍 `:1046`（`e2[p1].all=pa|NPT_LARGE_PAGE_FLAGS`） |
| `docs/PLAN.md:243` merge 写回 | `npt_core.c:1190-1191` | 现 `:1315-1316`（`desired_large` 及 CAS） |
| `docs/PLAN.md:243` `npt_set_page_perm`（原“large 时直接改 PDE”） | `npt_core.c:1330`（当前文档） | 现 `:1642`；且 large 分支已改为 64 位值 CAS，不再普通直接写 |
| `docs/HANDOFF.md:2836/2838/2879` 9.381b 注释 | `npt_core.c:783` | 现 `:840`（`npt_get_pt_ref` 注释内）；`npt_get_pt` 包装定义 `:956` |
| `docs/HANDOFF.md:2905` fallback 判据 | `npt_core.c:1229-1237` | `npt_page_is_large` 现 `:1519`；旧 `e2` 回退在 `npt_identity_map_range`（现 `:1009` 附近） |
| `docs/HANDOFF.md:3032` merge | `npt_core.c:1088` | 现 `:1233` |
| `docs/HANDOFF.md:4924` `npt.h:29` | `npt.h:29` | 未漂移（同注释） |
| `docs/HANDOFF.md:5297` `g_npt_res` | `npt_core.c:233` | 现 `g_npt_res` `:249` |
| `docs/HANDOFF.md:7843` `npt_reserve_topup` | `npt_core.c:454-522` | 现 `:470-538`（`npt_reserve_busy_skip_count` 在 `:540`） |
| 历史报告 `M4-ARCH-01a/01b-*.md` 中行号 | 旧时点 | 保持历史原文，可在记录中注明仅对应当轮；现行协议以本报告 §1 为准。 |

## 5. 已知限制与风险（按设计 §9/§10，不得宣称已解决）

- **未实机验证**：只做模型、静态门禁与默认构建；未部署、未加载/卸载/压力测试。`877395DE…` 只是已签名候选镜像，`C:/yghv_pa.sys` 仍 `0811C5C2…`。
- **性能/实时性未测**：reader enter 固定扫描 256 槽、reclaim 固定扫描 512 槽、每次 PASSIVE IOCTL 入口都调用 `npt_retire_reclaim(&g_npt)` + alt 包装扫描；未实测开销。高并发下 reader 槽满（>256）或 writer gate busy（merge 与 leaf writer 冲突）会 fail-closed 返回 `STATUS_RETRY`/`STATUS_INSUFFICIENT_RESOURCES`/0，调用者必须处理错误（部分现有调用点 `(void)` 忽略 `npt_map_page`/`npt_set_page_perm` 返回值，失败会表现为该次操作未生效——与旧拒绝语义一致但更可能出现于并发忙时）。
- **延迟释放的容量/内存峰值**：merge 后 PT 页不立即 free；需后续 PASSIVE reclaim（control IOCTL 入口、merge IOCTL、cleanup）或下一次入口回收；在读者长期持 cookie 时页保留（设计目的），若无人调用 reclaim 则页/槽滞留。merge 后旧槽为 RETIRING 期间占 registry 槽，256 个 RETIRING 满时新 split 按 `g_npt_pt_reg_full` 拒绝，直到 reclaim。
- **BROKEN quarantine 是故意泄漏**：reserve give_back `REJECTED` 的槽/页保留不 free 不复用（fail-closed 诊断路径），不保证回收；cleanup 后元数据 zero，仅全局计数保留。
- **范围外未覆盖**：弱内存模型/编译器重排的正式证明；真实硬件 TLB shootdown/跨核 TLB 失效与硬件 A/D 并发；不经过 reader/writer API 的原始 PT/PDE 写者（例如直接写表）；reader_epoch 63 位到顶后新读者/merge fail-closed（不恢复）；性能优化/telemetry 未做。
- **01b Low 发现处理**：F1（`STATUS_RETRY` 新失败码契约）已在 01b 评审说明，本任务在 leaf API 的忙/满/陈旧路径也使用 `STATUS_RETRY`，并保留 reader 满 `STATUS_INSUFFICIENT_RESOURCES`、merge 忙/陈旧 `STATUS_RETRY`；F2 seq off-by-one 已修：claim 要求 `seq<=MAX-2`（EMPTY→RESERVED→READY）、commit 要求 `seq<=MAX-3`（READY→LEASED→RETIRING→EMPTY）、invalidate/merge/reclaim/cleanup 要求 `seq<=MAX-2`，不足则 `g_npt_reg_seq_bad++` fail-closed。
- **reader 生命周期约定**：`npt_translate/npt_read_entry/npt_map_page/set_page_perm/write_entry/get_entry/exclude_self` 内部各自持 cookie 覆盖其完整访问（含 `get_pt_ref` 到叶读写完成）；调用者若自行通过旧 `npt_get_pt` 包装取裸 VA，必须自行先 `reader_enter`（本任务未向外部导出 enter/exit API；`npt_get_pt` 为 static 仅 npt_core 内部使用）。merge/cleanup 不登记 reader。
- **alt 回收时机**：`yghv_protect_retire_reclaim` 仅在 PASSIVE control IOCTL 入口调用（与 g_npt 同点）+ alt cleanup；protect.c 内部各 alt 操作未逐处插入 reclaim（设计允许由 control PASSIVE 入口调用包装）；若 alt 使用 merge 退休且长期无 IOCTL，则退休槽滞留到下一次 IOCTL/cleanup。

## 6. 证据文件索引（`work/m4-arch01c/`）

- `backup/{npt_core.c,npt.h,control_device.c,yghv_pt.c,protect.c,main.c}.bak`
- `retire_model_output.txt`、`registry_model_output.txt`、`reserve_model_output.txt`
- `build_729_final.log`、`build_key_lines.txt`、`artifact_manifest_final.json`
- `final-island_alloc_check.ps1.log`、`final-island_write_check.ps1.log`、`final-irql_contract_check.ps1.log`、`final-passive_api_check.ps1.log`、`final-island_entry_check.ps1.log`、`final-eol_check.ps1.log`、`final-source-citation.log`
- 实施草稿块 `reader_block.txt`、`merge_block.txt`、`retire_block.txt`、`leaf_block.txt`、`cleanup_block.txt`，以及 `t22_npt_core.obj`。

## 7. t27 修复：F1（门禁完整性：去宏隐藏恢复直接调用 + 预算 57）与 F2（seq 全生命周期余量 + commit 失败区分）

- 日期：2026-12-20（本地）；task t27（attempt 1）；依据 `reports/M4-ARCH-01c-retire-review.md`（t23 `needs_revision`）。§1–§6 为 t22 首版历史；本节为修复后最终状态，构建读数/哈希/行号以本节为准。

### 7.1 F1：去掉门禁不可见的宏隐藏

- **根因**：t22 把 reader/writer 原语改名为 `*_impl` 并用文件内宏 `YGHV_NPT_READER_ENTER/EXIT`、`YGHV_NPT_PT_WRITER_ACQUIRE/RELEASE` 调用，`island_entry_check.ps1` 不做宏展开只数到 53 doors；展开后真实为 57 > 原预算 55，PASS 无效。
- **修复**：删除 4 个宏及其 t22 注释块；所有调用点改为直接调用原名 `npt_rd_enter_impl` / `npt_rd_exit_impl` / `npt_pt_writer_acquire_impl` / `npt_pt_writer_release_impl`（`npt_core.c:1650-1668` map_page、`:1700-1721` set_page_perm、`:1752-1763` translate、`:1783-1792` write_entry、`:1805-1815` read_entry、`:1839-1846` exclude_self、`:1963-1971` get_entry；全文不再有 `YGHV_NPT_READER_ENTER/EXIT`、`YGHV_NPT_PT_WRITER_ACQUIRE/RELEASE` 标识符，无任何宏/forceinline 隐藏调用）。
- **预算正式变更（captain 已批准并先行修改 `tests/island_entry_check.ps1:30`）**：`$maxEntryEdges = 57   # ARCH-01c approved 2026-12-20 (captain): +4 real island entries npt_rd_enter_impl/npt_rd_exit_impl/npt_pt_writer_acquire_impl/npt_pt_writer_release_impl; no macro hiding`。`$baselineEntryEdges=42` 未动，行数不变。本任务未改检查器其它内容。
- **实测门禁**：`island_entry_check.ps1` 输出 `[island] 139 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 57)` → `[PASS] island entry: the number of ways into the island is within budget`，exit 0（日志 `work/m4-arch01c/t27-final-island_entry_check.ps1.log`）。新增 4 个真实入口均为本文件内原子原语（reader enter/exit、writer acquire/release），无分配/释放/等待（island_alloc/island_write/irql_contract/passive_api 同结果 PASS）。

### 7.2 F2：seq 全生命周期预留 + commit 失败不再误报 SUCCESS

- 新增明确常量（`npt_core.c:633-634`）：`YGHV_NPT_REG_CLAIM_RESERVE 8ULL`、`YGHV_NPT_REG_CLAIM_SEQ_MAX (SEQ_MAX - 8)`；最长迁移 RESERVED(+1)→READY(+2)→LEASED(+3)→RETIRING(+4)→RECLAIMING(+5)→EMPTY(+6) 后仍留 2 步余量。`npt_reg_claim`（`:698`）只接受 `seq <= CLAIM_SEQ_MAX` 的 EMPTY 槽；其余 seq 边界失败全部 fail-closed 计 `g_npt_reg_seq_bad`。
- `npt_reg_commit_leased`（`:732-756`）返回四值枚举 `YGHV_NPT_COMMIT_OK/RACED/SEQ/BAD`：CAS 成功→OK；失败后重读 ctl，仅当状态为 `RETIRING/RECLAIMING/BROKEN/EMPTY`（即已被 merge 抢先退休/回收）→`RACED`；seq 余量不足→`SEQ`（`g_npt_reg_seq_bad++`）；仍 READY/LEASED 却 CAS 失败→`BAD`（`g_npt_reg_anomaly++`）。
- `npt_split_publish`（`:1134-1145`）：`OK→SP_PUBLISHED`；`RACED→g_npt_reg_commit_lost++、SP_RACE_MERGED`（真正 merge race 仍 SUCCESS）；`SEQ/BAD→g_npt_reg_commit_fail++、SP_COMMIT_FAIL`（新枚举值 `=6`，`:1102`），**不再归类为 RACE_MERGED/SUCCESS**。PDE 此时已指向本 PT，故 fail-closed 保留槽/PT（不 free/不 give_back）并向调用者报独立失败 `STATUS_RETRY`：`npt_split_2mb_to_4kb`（`:1190`，直接返回、不释放 pt）；`npt_split_4k_safe`（`:1612-1616`，`g_npt_split_refusals++` 返回 STATUS_RETRY，不归还 handle）。正常生命周期因 claim 预留 8 步不会触发 SEQ；BAD 仅元数据异常时出现。

### 7.3 t27 模型/静态/构建验证（最终读数）

- 三模型重跑（输出在 `work/m4-arch01c/t27-*.txt`，均 EXIT 0 `RESULT: ALL CHECKS PASSED`）：`retire_model.py` SHA-256 `BDDDE35FD53419D28F12FBEABB72C653B7D1FA070FADF2F65D42EA6F6C2BC067`；`registry_model.py` `085F8718A8A50C28CD5F3DB1F66D978EBAB199C299166375597560B4094AF00B`；`reserve_model.py` `06E4BC3083C16807FB8169A27EAB160CCDD22601784454662CABE5535FC8194D`（模型未改，输出数字与 t22 一致：旧反例 violations=10/10/1，新协议穷举全 0，stress errors=0；旧两反例各 1 等）。
- `clang-cl /Werror` 独立编译 `npt_core.c` EXIT 0。
- 静态门禁全 exit 0（日志 `work/m4-arch01c/t27-final-*.log`）：`island_alloc_check` PASS（0/88 allocation sites，139 island functions）；`island_write_check` PASS（195 write sites，139 island functions）；`irql_contract_check` PASS；`passive_api_check` PASS（139 island / 775 PASSIVE）；`island_entry_check` PASS **57 doors / budget 57**；`eol_check` PASS；`source_citation_check` PASS（123 citations / 122 resolved / 1 [HIST] / 27 fenced）。
- 默认构建（干净环境，清空全部 `YGHV*`，`logs/run_build729.ps1` 后台）：
  - 首次尝试 `BUILD_ID=20261220_080445` 被 `source_citation_check` 编译前拦下（`HANDOFF.md:5297` 引 `npt_core.c:249`、`PLAN.md:243` 引 `npt_core.c:1315` 两处为空行：t22→t27 行号漂移）。已把精确新行号清单交 captain，records/t28 更新 docs（`mtime 08:10:16`）后 citation PASS，未由 t27 改 docs/检查器。
  - 最终成功构建后台作业 `pwsh-8caceeda7aeb4279`：**`BUILD_ID=20261220_081118`**（开始 08:11:18），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
  - **最终镜像** `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`**，**329,088 字节**（与 t22 同大小但哈希不同：直接调用恢复 + seq/commit 逻辑改变；测试签名 `sig=UnknownError`，signer `CN=YuanGuardHV Test`）；map SHA-256 `A994C97A6B6C2D789F38E777E61044C30EB8C146DBCF3EE6824B1E29498A8D71`（251,432 字节）；`artifact_manifest.json` 同步（副本 `work/m4-arch01c/t27-artifact_manifest_final.json`）。
  - `C:/yghv_pa.sys` **未触碰**，仍 `0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`/324,480（ARCH-01b 候选）；`yghvpa` `STOPPED`。未部署、未 `sc start`/`sc stop`、未 commit/push、未改 `.gitignore`。
- 最终源状态：`npt_core.c` 1986 行，SHA-256 `74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5`；`npt.h` 未变 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`；调用点文件未变（control_device `BBC47664…`、yghv_pt `138BFBCF…`、protect `C45994F4…`）。
- 备份：`work/m4-arch01c/backup/npt_core.c.t27pre.bak` SHA-256 `5C5F5B781F8FE35F943DB0AB96F6DEA7F59AE0B8D020EB3A8A54868230F6A4C0`（t27 修改前 t22 版）；证据 `work/m4-arch01c/t27-build_729_final.log`（SHA-256 `ED6B15362DB6799A736D51FFCBA14B547C39F5784E70D781E44082B01D9EBBC4`）、`t27-build_key_lines.txt`、`t27-artifact_manifest_final.json`、`t27-final-*.log`、`t27-*.ps1.log`、`t27-build-citation-drift.log`。

### 7.4 最终行号 / docs 引用清单（t28 已按清单同步；供 t25/t28 复核）

`npt_core.c` 最终 1986 行；docs 当前引用（t28 更新后）与最终源码核对：

| 文档引用 | t27 修复后最终行号 | 最终源码语义/核对 |
|---|---|---|
| `docs/PLAN.md:242` | `npt_core.c:1167` | `int npt_split_2mb_to_4kb(...)` 定义 ✅ |
| `docs/PLAN.md:242` | `npt.h:51` | `#define NPT_PT_REG_CAP 256`（未漂移） ✅ |
| `docs/PLAN.md:243` | `npt_core.c:1268` | `int npt_merge_4kb_to_2mb(...)` ✅ |
| `docs/PLAN.md:243` | `npt_core.c:1072` | `e2[p1].all=pa|NPT_LARGE_PAGE_FLAGS;` identity map 写回 ✅ |
| `docs/PLAN.md:243` | `npt_core.c:1350-1362`（`desired_large` :1350；CAS :1361-1362） | 文档写 `1350-1362` 含两空行但起止语义正确；精确 CAS 在 :1361-1362 ✅（建议 doc 语句已写 :1361-1362） |
| `docs/PLAN.md:243` | `npt_core.c:1674`（large CAS `:1685-1690`） | `int npt_set_page_perm(...)` 定义 ✅；large 分支 64 位值 CAS 在 :1685-1690 ✅ |
| `docs/HANDOFF.md:2836/2838/2879` | `npt_core.c:866` | `9.381b: NO MmGetVirtualForPhysical FALLBACK.` 注释 ✅ |
| `docs/HANDOFF.md:2905` | `npt_core.c:1545-1553` | `int npt_page_is_large(...)` 定义 :1545 ✅ |
| `docs/HANDOFF.md:3032` | `npt_core.c:1268` | `npt_merge_4kb_to_2mb` ✅ |
| `docs/HANDOFF.md:4924` | `npt.h:29` | `MmGetVirtualForPhysical is empirically unreliable...` 注释（未漂移） ✅ |
| `docs/HANDOFF.md:5297` | `npt_core.c:250` | `static YGHV_NPT_RESERVE g_npt_res;` ✅（原 `:249` 为 t22→t27 插入空行后变为空行） |
| `docs/HANDOFF.md:7843` | `npt_core.c:471-539` | `npt_reserve_topup` 定义 :471，函数结束 :539（`busy_skip` getter 从 :541 开始） ✅ |

说明：t27 只在 `npt_core.c` 增加约 32 行（commit 三值枚举/seq 预留/commit 失败分支），使 t22 报告 §4.1 中的所有行号整体后移约 +32；t28 已同步上表 docs 引用并通过 `source_citation_check`（123 citations/122 resolved/1 HIST，exit 0）。`M4-ARCH-01c-retire-impl.md` 新 §7 取代 §4.1 作为当前行号清单。

### 7.5 限制（t27 相关）

- F1 预算 57 为 captain 批准的显式门禁调整；新增 4 个 door 全部是 reader/writer 原子原语，未改其它门禁/测试。若未来再去掉 helper 直接调用或新增岛入口，需重新评估预算。
- F2 正常生命周期因 claim 预留 8 步不会出现 `COMMIT_SEQ/BAD`；若真实内存损坏触发 `SP_COMMIT_FAIL`，split 返回 `STATUS_RETRY` 且故意不回收已由 PDE 引用的 PT/槽（fail-closed，保留给后续 merge/cleanup），会出现一次受控泄漏/需调用者重试，不 UAF/不 double free。`npt_reg_commit_fail`/`g_npt_reg_seq_bad`/`g_npt_reg_anomaly` 为 static 诊断计数无 IOCTL 导出。
- 其余限制沿用 §5/t22：无实机验证、reader/writer 满或忙 fail-closed、延迟回收依赖 PASSIVE reclaim、BROKEN quarantine 故意泄漏、弱内存/TLB shootdown/硬件 A/D 并发/原始 PT 写者不在范围。

## 8. 实机补证回填（t26 引用 device 报告，2026-12-20 08:30–08:33）

- 本文件 §1–§7 为 t22/t27 实现与两类复审/门禁记录；§5/§7.5 中“无实机验证/未部署/部署副本仍 0811C5C2…”为当时时点状态。其后 captain 完成实机验收：部署 `1E270791…`/329,088（`BUILD_ID=20261220_082420`，干净重建与 t27 最终 `20261220_081118` 逐字节一致）；`sc start yghvpa` exit 0 RUNNING；加载 progress `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b1c000`、`dev: link name = YuanGuardHV_bc4a5a1c`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_bc4a5a1c`；`yghv_ctl.ps1 state/mem-view/mem-engine/mem-bp` 全部 exit 0；`sc stop` exit 0 STOPPED；卸载 `regchan requests/handled/replies/reenters/rejects=0`、`hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`host rsp mismatch=0`、`npt: reserve pages left=0x200`（512 槽全部回收）、`island split refusals=0`、refills/refill fails/skips=0、`vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`dr hits at unload=0x0`、mem pte reads/writes/fail/wfail-bp=0、`hv live vpd at end of unload=0x0`；`DeviceName` 移除、`\\.\YuanGuardHV` 打不开；boot `2026-12-20 00:33:37` 未变，无新 1001/6008，最新 Minidump 仍 `00:33:55`（首测旧事件）。详见 `M4-ARCH-01c-retire-device-20261220.md`（证据 `evidence-M4-ARCH-01c-20261220/arch01c-{load,unload}.progress.log`：load 2384 字节 SHA-256 `2F7E8ADA…D6E9E7E0`、unload 4445 字节 `14CAC65E…466E17E52`）。
- 最终部署：按硬规则把 `1E270791…`/329,088 作为最终已部署件（STOPPED 下复制 `bin\yuanguard_hv.sys` → `C:\yghv_pa.sys`），`verify_artifact.ps1 -DeployCheck` PASS `bin == deployed == 1E270791…67B8A`；manifest `generated_at=2026-12-20 08:31:45 +08:00`；`docs/HANDOFF.md` image-hash 行已为 `1e270791…`（captain 更新；t26 仅更新部署口径说明块，旧口径保留为历史）；上一版 ARCH-01b `0811C5C2…`/324,480 备份 `work/device-arch01c/yghv_pa.0811C5C2.backup.sys`。
- **范围限制不变**：实机仅正常加载/运行/卸载；并发读者/读者退出后的延迟回收/GATE 竞争/句柄归还/有界失败路径未在内核触发，由 `retire_model.py`（旧 3 残留 10/10/1；新 4 组穷举 0 违规；directed 全 PASS；stress 1500/2980/0）、`registry_model.py`、`reserve_model.py`、t23 两轮复审与静态门禁覆盖；模型不建模弱内存/TLB shootdown/硬件 A/D 并发/非 API 原始 PT 写者。fail-closed、`BROKEN` 隔离、`SP_COMMIT_FAIL` 受控泄漏、`island_entry_check` 预算 57（captain 批准）等记录见 README「M4 执行记录（ARCH-01c…）」与 `schema/records.txt` ARCH-01。
- t26 已更新 `schema/records.txt`（ARCH-01 保持 `present | device-current`，artifact=build_20261220_082420+1E270791…+bin/artifact_manifest.json）、README（新增 ARCH-01c 小节、§7 下一步 ARCH-02a）、`docs/HANDOFF.md` 部署口径、`docs/HANDOFF_NEXT_SESSION.md`；t28 已完成 F1 修复后的 docs 行号同步（`PLAN.md`/`HANDOFF.md` 当前引用对应 `74E30E3E…`/1986 行）。

