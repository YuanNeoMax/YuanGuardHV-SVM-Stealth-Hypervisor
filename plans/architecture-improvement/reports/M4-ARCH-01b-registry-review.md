# M4 ARCH-01b registry/PDE 实现复审（t17）

- 日期：2026-12-20（本地）
- 角色：fi-designer（独立复审；只读核对实现/构建证据；未修改实现、模型、文档或设备）
- 复审对象：`YuanGuardHV/hv/arch/npt_core.c`（SHA-256 `2BB57E0EFF0D1CFEBB2AEBA60C6AFAF67766726072F5367466A6F415A104859A`，1549 行）、`YuanGuardHV/hv/common/npt.h`（`28E65CAA3C4D9C962D987F1A4BE94F820392E594BD0A7000DB9F5BAB81E2DEF9`，172 行）；备份 `work/m4-arch01b/backup/npt_core.c.bak`（`115F880D…`）、`npt.h.bak`（`E9B0F4…`）；对照 `reports/M4-ARCH-01b-registry-design.md`、`m4/registry_model.py`、`m4/reserve_model.py`、`reports/M4-ARCH-01b-registry-impl.md`。

## 1. 复审结论

**verdict：`PASS`（通过）。未发现阻断性的并发、岛内、回滚或接口回归缺陷。** 记录 2 个 Low 级非阻断发现（F1 `STATUS_RETRY` 新失败码契约说明；F2 registry seq 边界 off-by-one 的理论 fail-closed 缺口），建议在后续小修/记录中处理，不影响本轮实现通过。

- ARCH-01b 核心协议已按设计落地：64 位 ctl 原子槽、READY 先于 PDE 发布、PDE 完整 64 位值 CAS 作为同 PDE 写者闸门、稳定双快照 reader、merge/cleanup invalidate、PA 预存避免岛内翻译、失败回滚先 invalidate 再 give_back/free。
- 实现正确修正了设计报告 §4.2 伪代码中 `SP_ALREADY` 在 2mb 路径先 return 后 free 的笔误：真实 `npt_split_2mb_to_4kb` `:1036-1043` 对非 PUBLISHED/RACE_MERGED 一律先 `MmFreeContiguousMemory(pt)` 再按结果返回（ALREADY→SUCCESS 且私有页已释放）。**此修正正确，采纳。**
- merge 保留 PASSIVE 直接 `MmFreeContiguousMemory(old_va)`（`:1215`），cleanup 仍直接 free PT；reader-held-VA UAF、leaf-writer vs merge、merge/cleanup reserve handle 延迟归还、RETIRING 延迟清理均在报告 §5 如实列为 ARCH-01c，未宣称解决。
- 本轮只读运行两个离线模型、静态门禁与构建/部署哈希复核，读数均与实施报告一致（§5–§7）。

## 2. 逐项实现核对

| 复审项 | 结果 | 源码依据与说明 |
|---|---|---|
| registry ctl 编码/对齐/状态机 | **通过**（F2 边界除外） | `npt_core.c:609-630`：3 位 state、61 位 seq、`ctl=(seq<<3)|state`；`_Static_assert` ctl 8 字节及偏移对齐；`npt.h:70-77` 槽字段顺序 8 字节对齐。状态 EMPTY/RESERVED/READY/LEASED/RETIRING 与设计一致。F2 见 §3.2（需 2^61 次迁移，理论不可达）。 |
| 双线程 `npt_reg_claim` 原子认领/独占写/READY 发布/满计数 | **通过** | `:648-683`：固定扫描 256 槽，仅 EMPTY 且 seq<MAX 时 CAS `EMPTY(s)→RESERVED(s+1)`；失败继续扫描无等待；唯一赢家私有写 pa/va/res_valid/res（`:664-672`），CAS 高水位 `pt_reg_count`（`:632-639`），再 `InterlockedExchange64` 发布 READY（`:674-675`）；无空槽才 `g_npt_pt_reg_full++` 返回 0（`:681`）。两线程不可能同选槽/覆盖。 |
| registry 失效原语与 PA 防护 | **通过** | `:704-751`：循环 CAS `READY/LEASED→RETIRING`；只有赢家核对 `pa==expect_pa`（不符 `g_npt_reg_anomaly++` 并保留 RETIRING fail-closed，不清不放）；捕获 va/res 到输出，清字段后再 CAS RETIRING→EMPTY；自身无 alloc/free/wait。 |
| `npt_get_pt` 稳定快照/PDE 复查/有界重试/miss | **通过** | `:804-839`：读 PDE（present 且 small）→固定扫 256 槽，只接受 READY/LEASED 且 ctl1==ctl2 的 pa/va→重读 PDE 值必须仍相同；ctl 变化或 PDE 变化 `continue` 重试最多 4 次；PDE 稳定 small 且无匹配才 `g_npt_pt_miss++`/NULL；重试耗尽亦 miss/count。RESERVED/RETIRING/EMPTY 对读者不可见，不返回撕裂/半写对。 |
| 发布顺序（READY 先于 PDE）与 split 回滚 | **通过** | `npt_split_publish:959-1011`：填私有 PT→`npt_reg_claim` READY→`InterlockedCompareExchange64(&pd[p1].all,desired,saved)`（`:981-982`）→成功后 `npt_reg_commit_leased`；CAS 失败先 `npt_reg_invalidate(slot,pt_pa)`（`:996-1002`）再读 PDE：absent→NOT_FOUND、small→ALREADY、large 变化→有界重试（≤4）后 RETRY。commit 失败（merge 抢折叠）→`g_npt_reg_commit_lost++`/`SP_RACE_MERGED`（`:983-991`）不回滚、不 double free/give_back。 |
| 两条 split 入口/拒绝码/回滚顺序 | **通过** | `npt_split_2mb_to_4kb:1013-1045`：保留参数/预检/分配/`npt_va_to_pa`（PASSIVE），非 PUBLISHED/RACE_MERGED 先 free 私有页，再映射 SUCCESS/NOT_FOUND/INSUFFICIENT；`npt_split_4k_safe:1260-1308` 岛内 take→publish→非成功先 `npt_reserve_give_back(&h)` 再映射 status，SP_ALREADY→SUCCESS 且柄已归还，SP_PUBLISHED/RACE_MERGED 柄归区域不再归还；签名/原 status 集合保持（新 RETRY 见 F1）。 |
| 同 PDE 写者串行（split vs split / split vs merge / merge vs merge） | **通过** | `npt_split_publish` 与 `npt_merge_4kb_to_2mb:1088-1222` 中所有 PDE 形态写均为完整 64 位值 CAS：split `large(saved)→small(pt_pa)`（`:981`），merge `small(pde0)→large(desired_large)`（`:1191-1192`）。CAS 失败方重读：目标已达成（split 见 small / merge 见 large）清理自身/返回成功；值变重试≤4；merge 仅 PDE CAS 赢家执行 invalidate→free（`:1198-1216`），输家返回 SUCCESS 不双 free。无 per-region 自旋锁/睡眠。 |
| merge leaf 验证失败/PDE 变化/registry miss 重查 | **通过** | `:1118-1174` 每处 `npt_get_entry`/leaf 条件失败前先重读 PDE：若 `now!=pde0` 且已 large→SUCCESS，small 变化→redo/continue，避免并发 merge/split 被误报；`:1178-1187` registry stable lookup miss 后重读 PDE，已 large→SUCCESS、small 变化→重试，只有仍为同一 `pde0` 才 `g_npt_pt_miss++`/NOT_FOUND。吻合设计 §6.1（含模型首跑发现的修正）。 |
| merge/cleanup reserve handle 与 01c 边界 | **通过（如实披露）** | merge `:1200-1216` 经 `npt_reg_invalidate` 捕获 old_h/has_h 后不使用，保留直接 `MmFreeContiguousMemory(old_va)`；cleanup `:1475-1498` 固定扫描 ctl/pa→invalidate→free，不归还 reserve handle；reserve `npt_reserve_release:542-572` 跳过 TAKEN 幂等。实施报告 §5/设计 §8 明确列为 01c，无过度声称。 |
| ARCH-01a 小扩展 PA 预存/句柄 | **通过** | `npt.h:56-61` handle `{page,idx,gen,pa}`；`npt_core.c:246` init 记录 `MmGetPhysicalAddress(p)`、`:482` topup 记录、`:438/:551` reclaim/release 清 pa、`:316` take 填 `out->pa=s->pa`；`npt_reserve_give_back:340-407` 代际认领逻辑未改；`npt_split_4k_safe` 用 `h.pa`（`:1295`）不在岛内取 PA。reserve F1/gen 回归模型通过。 |
| 岛内/IRQL 约束（无锁等待/alloc/free/新 MM 翻译） | **通过（静态）** | `npt_split_4k_safe→npt_split_publish→npt_reg_claim/commit/invalidate/note_highwater` 只用内存读写+`Interlocked*`（CAS 重试有界/无等待），`npt_get_pt`/`npt_reg_find_stable` 固定扫描+≤4 重读；`MmFreeContiguousMemory` 只在 merge/cleanup/topup/release/2mb PASSIVE 回滚，`MmGetPhysicalAddress` 只在 PASSIVE reserve 分配与 2mb 路径。独立实跑静态门禁 PASS（§6）。 |
| 接口/拒绝码/计数/签名 | **通过（F1 提示）** | `npt.h` 函数原型均未改；`npt_split_4k_safe/2mb/merge/map/cleanup/stats` 签名保持；原 status `SUCCESS/INVALID_PARAMETER/NOT_FOUND/INSUFFICIENT_RESOURCES` 语义保持；`g_npt_split_refusals` 在各拒绝路径递增（`:1281/:1287/:1305`）、`g_npt_pt_reg_full` 预检/claim 计数、`g_npt_pt_miss` 稳定 miss/重试耗尽；stats count=原子高水位。新增诊断计数独立；merge 新增 STATUS_RETRY 见 F1。 |
| 与 M3 回滚/卸载兼容 | **通过（静态）** | `main.c` 正常卸载/失败回滚仍在 `npt_cleanup` 后调 `npt_reserve_release`（未改调用）；cleanup 先 invalidate/free PT，release 跳过 TAKEN 且幂等；`npt_init` zeroes 新 ctl→EMPTY；M3 失败注入钩子未受 npt.h 结构字段扩展之外影响（默认构造新镜像已编译通过）。未实机验证（本任务只读）。 |

## 3. Findings（均 Low，非阻断）

### F1（Low，API 契约说明）：merge 新增 `STATUS_RETRY` 失败码

- 位置：`YuanGuardHV/hv/arch/npt_core.c:1207`（invalidate 失败/无 VA）与 `:1221`（4 次重试耗尽）返回 `STATUS_RETRY`；`npt_pde_retry_refusals++`（`:1219`）。
- 事实：`npt_merge_4kb_to_2mb` 原有文档/行为失败码为 `STATUS_INVALID_PARAMETER`、`STATUS_NOT_FOUND`、`STATUS_SUCCESS`；`STATUS_RETRY` 是仅在并发 PDE 形态持续变化/失效故障路径出现的新码。设计 §6.1 原文允许“返回 STATUS_RETRY，或实现固定为 STATUS_INSUFFICIENT_RESOURCES”，t16 报告 §1.5 明确固定为 `STATUS_RETRY`。
- 影响核对：唯一内核调用者 `hv/features/yghv_pt.c:1382-1399` 对 `!NT_SUCCESS(st)` 统一按失败上报 `o[4]=failIdx?3:6`（failIdx 为 0 时 reason6），不导致误判成功；无用户态可见返回码/ABI 变化。若外部契约严格要求“函数失败码集合不新增”，需改为既有 `STATUS_INSUFFICIENT_RESOURCES`（保留新计数）或由 captain 明确接受 `STATUS_RETRY`。
- 建议：在实施/记录中保留该说明；若选择改码，改动极小（两处 return），无需模型改动（模型只检查成功/失败语义）。**不阻断本轮通过**，但请 captain/records 明确契约口径。

### F2（Low，边界 fail-closed）：`npt_reg_claim` 对 `seq == SEQ_MAX-1` 的允许会令 READY 发布序列回绕到 seq0

- 位置：`npt_core.c:657-675`。当前仅在 `seq >= YGHV_NPT_REG_SEQ_MAX` 拒绝；当 `seq == SEQ_MAX-1` 时：RESERVED 得到 `seq=SEQ_MAX`，随后 `yghv_reg_ctl(seq+2=SEQ_MAX+1, READY)` 左移溢出 64 位并截断为 `state=READY, seq=0`（`yghv_reg_ctl` 未对 seq 做掩码/检查），slot 静默发布 seq0；commit 可继续到 LEASED seq1。若从 READY `seq=SEQ_MAX-1` 走 invalidate，RETIRING seq=MAX 后 EMPTY 转换因 `seq<SEQ_MAX` false 而保留 RETIRING（此路径 fail-closed 安全）。
- 影响：需要某单槽完成约 `2^61−1` 次状态迁移才到达边界（约 2.3e18，实际寿命不可达）；不构成现实可触发 UAF/破坏，但违背设计“seq 到顶不发布回绕控制字”的严格保证。当前 Python 模型使用任意精度整数且未模拟 64 位截断，未覆盖此边界。
- 建议修复（下次触碰 `npt_core.c` 时）：claim 入口条件改为 `if (seq > YGHV_NPT_REG_SEQ_MAX - 2) { seq_bad++; continue; }`（保证 RESERVED/READY 两步都在 61 位内），并在 commit/invalidate 处保持 `seq < SEQ_MAX` 检查并在模型加 seq 窄位宽边界回归。**不阻断本轮通过**。

### 其它核对记录（非 finding）

- 设计报告 §4.2 伪代码在 `npt_split_2mb_to_4kb` 分支曾把 `SP_ALREADY` 放在 `MmFreeContiguousMemory(pt)` 之前 return；实现 `:1036-1043` 已按正确逻辑“非 PUBLISHED/RACE_MERGED 一律先 free 私有页，再 ALREADY→SUCCESS”处理。**判定：实现正确，设计伪代码笔误无需追责实现。**
- 报告 §4.1 的 docs 旧行号语义漂移（`PLAN.md:242/243`、`HANDOFF.md:2838/2875/...`）由 t20 同步，已知且 `source_citation_check` 当前 PASS 仅因非空行；不记为实现缺陷。
- 未实机测试：本复审只静态/模型/构建证据；新镜像 `0811C5C2…` 无加载/卸载/并发实机证据，记录中不得标 device-current。

## 4. 尝试构造并发反例的结果

1. **双线程 npt_reg_claim 竞争**：`ctl` CAS EMPTY→RESERVED 唯一赢家；读者只接受 READY/LEASED；无共享计数下标/append。模型旧 `registry_slot_claim_race` 抓 36 violating terminals，新协议 exhaustive 0。未构造出覆盖/重复槽反例。
2. **先 PDE 后注册窗口**：实现已改为 READY 后 CAS PDE；模型旧 `pde_before_registry_reader_miss` 60 个 violating；新 `split_safe_vs_reader` 52 终态 0 违规、无 reader MISS。
3. **两 split 同 PDE**：实现只用 PDE 值 CAS；输家 CAS 失败后 invalidate 自己 registry、再 give_back/free 私有页；模型 `split_safe_vs_split_safe` 796 终态、`split_safe_vs_split_alloc` 796 终态、stress split_split=371 均 0 违规。未构造出双赢/覆盖/孤儿 registry。
4. **split vs merge（含 commit 窗口）**：模型 `split_safe_vs_merge(from_small)`77 / `(from_large)`64 终态 0 违规；覆盖 split PDE CAS 成功后 merge 折叠导致 commit 失败→RACE_MERGED（不回收）以及 merge 后新 split。`npt_reg_commit_leased` 失败只在 slot 被 merge 失效时出现；实现返回 RACE_MERGED，不误回滚。
5. **两 merge 同 PDE**：PDE CAS small→large 仅一方胜；输家重读 large→SUCCESS 不 invalidate/free；模型 `merge_vs_merge`9358 终态 0 违规，stress merge_merge=124；未构造出双 free。
6. **失败回滚顺序**：`npt_split_publish` CAS 失败先 `npt_reg_invalidate`（READY→RETIRING→清字段→EMPTY）再返回；4k_safe caller 再 `npt_reserve_give_back(&h)` 使用 gen-CAS 代际校验；2mb caller free 私有页。无 registry 还指向已归还/释放页的窗口（RETIRING 对读者不可见）。
7. **读者 lookup 一致性**：`npt_get_pt` 双快照+PDE 复查+有界重试；模型 reader_miss=0；旧协议初始 MISS 反例被抓住。未构造出撕裂 pa/va 或稳定 small PDE 下 miss。
8. **岛内新 API grep/静态**：`npt_split_4k_safe`、`npt_split_publish`、`npt_reg_claim/commit/invalidate/note_highwater`、`npt_get_pt` 无 alloc/free/wait/睡眠/新 MM 翻译；`h.pa` 来自 PASSIVE 预存；`island_alloc/write`、`irql_contract`、`passive_api` 独立实跑 PASS。
9. **已知 01c 残留**：强制 reader 取得 VA 后 merge 直接 free 仍可 UAF（模型 `[01c-residual]` 复现）；这是实现/报告已披露 01c，不当作 01b 新缺陷。

## 5. 模型独立运行结果（本轮只读重跑）

- `python plans/architecture-improvement/m4/registry_model.py`：**EXIT=0，`RESULT: ALL CHECKS PASSED`**。
  - 旧协议：`registry_slot_claim_race violations=36`、`pde_before_registry_reader_miss=60`、`same_pde_two_splits_no_serial=8260`、`same_pde_two_merges_double_free=2400`；
  - 新协议 7 组穷举全部 `violations=0`（split_safe_vs_reader 52、safe_vs_safe 796、safe_vs_alloc 796、split_vs_merge small77/large64、merge_vs_merge 9358、merge_vs_reader 3755 终态）；
  - stress `rounds=1500 ops=2987 errors=0`；`[01c-residual]` 悬垂复现（归01c）；输出与 `work/m4-arch01b/registry_model_output_final.txt` 哈希一致（`F7344C15…`）。
- `python plans/architecture-improvement/m4/reserve_model.py`：**EXIT=0，`RESULT: ALL CHECKS PASSED`**；旧两反例各 violations=1；F1 pre-fix UAF 复现、F1-fixed gen_cas `G2(stale)=REJECTED`/violations=0；stress 2500 轮/4747 ops/errors=0，counters `give_ok=719/give_rejected=625/retired=248/reclaimed=248/aba=5/anomalies=0`；输出与 work final 哈希一致（`D21BF7D0…`）。

## 6. 编译/静态门禁/构建与部署核对

- 当前源码 `npt.h` 用 `long long/unsigned long long/long` 解决 MSVC C++ 编译（t16 报告首次 062018 失败原因为 C4430/C3646；最终构建通过，不留下接口/布局问题）。
- 本轮独立只读实跑：`island_alloc_check.ps1` EXIT0 PASS（0/88 allocations，135 island funcs）、`island_write_check.ps1` EXIT0 PASS（195 write sites，none reachable）、`irql_contract_check.ps1` EXIT0 PASS、`passive_api_check.ps1` EXIT0 PASS（11 sites，none VMEXIT）、`source_citation_check.ps1` EXIT0 PASS（当前检查通过；语义漂移见 t20 待办，非实现缺陷）。
- 最终构建日志 `work/m4-arch01b/build_729_final.log`：`BUILD_ID=20261220_062943`（:1）、`ALL SOURCE CHECKS PASS`（:303）、`ALL MAP CHECKS PASS`（:441）、`image sha256=0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4 size=324480 sig=UnknownError signer=CN=YuanGuardHV Test`（:453）、`Build SUCCESS`（:454）、`BUILD_EXIT=0`（:455）、无 `[FAIL]`；日志 SHA-256 `32E1DC19…` 与 work 归档一致。
- 当前 `bin/yuanguard_hv.sys` 只读实测 `0811C5C2…CA99A4`/324,480 字节；`C:/yghv_pa.sys` 仍上一版 ARCH-01a `43E7226F…26AE`/321,920 字节（未部署）；服务 `yghvpa` STOPPED；HEAD `6c022807…` 未变、无 commit；manifest image=0811…、deployed=43E… 一致。
- 建议/记录：F1 的 `STATUS_RETRY` 口径与 F2 的 seq 边界修复可在下一小修/记录任务处理；本轮不修改实现。
