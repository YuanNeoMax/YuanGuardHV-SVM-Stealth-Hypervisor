# M4 ARCH-01a reserve 代际栈实现复审（t10）

- 日期：2026-12-20（本地）
- 角色：fi-designer（独立静态复审；只读核对实现/构建证据，未修改实现、模型或文档）
- 复审对象：`YuanGuardHV/hv/arch/npt_core.c`（当前 SHA-256 `EC026348A6896F602F16135A25531B430AC872C60A12BDB2D7D2B12834878C9B`）、`YuanGuardHV/hv/common/npt.h`（`E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`），对照 `work/m4-arch01a/backup/npt_core.c.bak`、`npt.h.bak`、设计 `reports/M4-ARCH-01a-reserve-design.md`、模型 `m4/reserve_model.py`、实施报告 `reports/M4-ARCH-01a-reserve-impl.md`。
- **复审结论：`needs_revision`（发现 1 个 High 严重度并发正确性缺陷 + 1 个 Medium 模型覆盖缺陷；其余检查项通过）。**

## 1. 阻断性发现

### F1（High，必须修复）：`npt_reserve_give_back` 的校验与 `TAKEN→RETURNING` 认领不是同一原子条件；并发双重归还可误领并 RETIRE 新所有者的 TAKEN 槽，导致 UAF/错误释放

- **位置**：`YuanGuardHV/hv/arch/npt_core.c:320-375`，关键点：
  - `:328-332` 先读 `state == TAKEN`、`s->gen == h->gen`、`s->page == h->page` 校验（`:328` 是 `InterlockedCompareExchange(&s->state,0,0)`，`:329` 是普通/volatile 字段读）；
  - `:333-337` 再单独执行 `InterlockedCompareExchange(&s->state, RETURNING, TAKEN)`，**这一步只比较 state，不比较 gen/page**；
  - `:338-339` 认领之后才复核 `s->gen != h->gen || s->page != h->page || s->gen == ~0`，不匹配便 `goto retire`；
  - `:363-374` `retire` 直接 `InterlockedExchange(&s->state, RETIRED)`、置 `retired_pending` 位并返回 `GB_RETIRED`；
  - `:403-412` PASSIVE `npt_reserve_reclaim_retired` 随后对 `state==RETIRED` 的槽 `MmFreeContiguousMemory(s->page)`。
- **反例调度（真实并发/抢占足以发生）**：设槽 `i` 当前 `TAKEN, page=P, gen=g`；同一句柄 `H=(P,i,g)` 被两个调用者 `G1/G2` 并发调用 `give_back`（双重/重复归还正是本协议要求安全拒绝的输入）：
  1. `G2` 执行 `:328-329`：读到 `state==TAKEN`、`gen==g`、`page==P`，校验通过；在 `:333` CAS 前被抢占/暂停，尚未做任何写。
  2. `G1` 用同一 `H` 完整执行 `give_back`：`:328-329` 通过，`:333` CAS `TAKEN→RETURNING` 成功；`:338` 复核通过；`:340` `gen→g+1`；`:341` `state=FREE`；`:342-361` 写 `next` 并 CAS 发布回 head；返回 `YGHV_NPT_GB_OK`。
  3. 正常新所有者 `T` 调用 `npt_reserve_take`：`:292-294` CAS pop 槽 `i`；`:296` `gen→g+2`；`:297` `state=TAKEN`；`T` 获得 `H_T=(P,i,g+2)`（P 仍由槽 page=P 引用；无需重新分配）。
  4. `G2` 在 `:333` 恢复执行：此时 `state==TAKEN`（属于 `T`，gen 已是 `g+2`），`G2` 的 CAS 只比较 state，**成功把 `T` 的 TAKEN 改成 RETURNING**；`:338` 复核读到 `s->gen(g+2) != h->gen(g)` → `goto retire`；`:365` 把槽置 `RETIRED`、`:370` 置 pending 位、返回 `GB_RETIRED`。
  5. 结果：`T` 仍持有有效句柄 `H_T` 且其 PDE/registry 仍引用页 `P`，但槽已是 `RETIRED`；下一次 PASSIVE `topup`/`release` 的 `reclaim_retired`（`:403-412`）会 `MmFreeContiguousMemory(P)`。随后 `T` 的页表访问/`give_back(&H_T)` 将面对已释放页（UAF；若 `T` 误用还会产生与 cleanup 的 double-free 风险）；`G2` 对旧句柄本应只返回 `REJECTED` 且零副作用。
- **触发条件说明**：不必是同一线程重入；只需两个线程持有同一 `H` 并发调用 `give_back`（或一个线程在 `:329` 后长时间被抢占，另一个线程完成归还+新 take）。这正是任务要求“并发双重 give_back 拒绝/过期 gen 拒绝不得破坏新所有者”的契约场景。单线程顺序 double give_back 在 `:328 state!=TAKEN` 直接拒，因此基础顺序契约测试和随机模型未触发；但内核下预抢占/多核可发生。
- **为何 `:329` 首次校验不能独自保护**：`G2` 在第一次校验时确实是合法当前持有者（`gen=g/page=P`）；风险来自校验与 `:333` CAS 之间窗口，槽被 `G1` 完整归还并被 `T` 重新领取后，`G2` 仍用旧许可去 CAS 只检查 state；`:338` 复核对不上时又错误地把“别人当前的 TAKEN 槽”当成自己的异常页退休。
- **修复要求（实现者任选其一并覆盖并发回归）**：
  1. **首选：让认领条件包含代际**。例如对槽 `gen` 执行 `InterlockedCompareExchange64(&s->gen, h->gen + 1, h->gen) == h->gen` 作为排他认领（并保证 `h->gen != UINT64_MAX`、state 必须 TAKEN/page 匹配；若不匹配在不动槽的前提下拒绝或可安全恢复），或把 `state+gen` 打包成单个 64 位原子字段 CAS；仅 CAS 赢家可写 `next/state`。之后 `:338` 复核不匹配时不得直接 `goto retire` 把当前 TAKEN 槽退休。
  2. **最小 fail-closed 修正**：若保留 `TAKEN→RETURNING` 认领 CAS，则在 `:338` 复核发现 gen/page 不匹配时**不要 `goto retire`**；必须用 CAS `RETURNING→TAKEN` 还原当前状态（该状态可能属于新所有者），返回 `REJECTED`、不置 retired 位、不 free、不改 page/gen；只有“认领前即证明自己仍是 TAKEN+gen+page owner”的换页异常/tag_wrap 才能退休。注意还原期间会让新所有者的并发 `give_back` 短暂看到 RETURNING 而拒绝，但不损坏所有权。
  3. **不能采用的修法**：在 `:338` 简单改成 `goto reject` 但保留已 `RETURNING` 的槽、或仅删 `retire` 路径——前者会让槽永久卡在 RETURNING 且新所有者无法归还，后者缺少异常/tag 回绕时的安全处理。
  4. 增加离线模型回归：让模型 `give_back` 的初次校验、`claim CAS`、认领后复核成为可分别调度的原子步骤（与 C 一致，claim 只比较 state），并加入“G2 校验通过后暂停 → G1 完整归还 → T take → G2 恢复认领”的交错；修复前必须能复现上述 RETIRED 误标/`held` 与新 owner 不变量失败，修复后必须 0 violations。

### F2（Medium，模型/门禁覆盖缺口，随 F1 修）：离线模型 `give_back` 在 claim 步骤重新校验 gen/page，掩盖了 F1；现行随机/穷举未覆盖“校验后抢占”的交错

- **位置**：`plans/architecture-improvement/m4/reserve_model.py:149-168`（`give_back`）：`:155 yield "gb_claim"` 后在 `:156-162` 同一步检查 `state TAKEN`、`gen==h.gen`、`page==h.page`，随后 `:164` 直接置 `RETURNING`；`:166 yield "gb_after_claim"` 之后 `:167` 才复核。C 代码在 `npt_core.c:333` 的 CAS 只检查 state，gen/page 检查停留在 `:328-329` 之前且不在 CAS 中。因此模型把 C 的两段校验合并为 claim 原子条件，随机双重归还测试只会覆盖到“一个 claim 已获胜后第二个在 claim 才校验”的路径，永远不会让第二个调用者带着先前已通过的 gen/page 校验去误领新 all owner；`python m4/reserve_model.py` 仍 EXIT 0 / ALL CHECKS PASSED（见 §3），不能证明 F1 不存在。
- **要求**：按 F1 第 4 点把模型 claim 步骤改为仅原子检查/切换 state（或按最终采用的新原子 claim 语义建模），新增失败前复现回归；实施者修复 C 后模型应给出 0 violations。模型修复前本轮复审不采信其“并发出栈全通过”作为 F1 等价证明。

## 2. 其他复审项（通过/不通过汇总）

| 审查项 | 结论 | 依据/说明 |
|---|---|---|
| head 编码 `tag54<<10 | idx10`、NIL=0x3FF、初值 tag1 | **通过** | `npt_core.c:160-179` 常量/编码与设计一致；`yghv_res_head` 用 `TAG_MAX` 掩码、idx 掩码；`:223-242` init 预填栈底0→顶n-1、head `(n-1,tag1)`、gen=1、gauge=n；部分分配失败保留前缀（`:227-238`）。 |
| `take` CAS pop、独占、gen++、TAKEN、ABA tag | **通过** | `:255-304`：读 head/idx/tag，NIL 返回 NULL；校验 idx、tag!=0、tag<TAG_MAX、state==FREE、next 合法、gen!=UINT64_MAX；`:292` CAS old→(next,tag+1)；胜者 `:296` gen++、`:297` TAKEN、`:298` gauge--、填 handle 返回（`:299-302`）。无锁/无等待/无分配/free；ABA 由完整 head tag CAS 防止；tag/gen 上限 fail-closed（`:273-276`、`:282-285`）。**取 handle 后到置 TAKEN 的窗口**：state 仍 FREE、gen 未变、slot 不在栈，旧句柄 give_back 会因 state!=TAKEN 被拒，安全。 |
| `give_back` 校验 TAKEN+gen/page、独占写、推回栈 | **不通过（F1）** | 正常路径（`:333` claim 唯一胜者、`:340/341` gen++/FREE、`:342-361` 独占写 next/CAS 发布）和顺序拒绝路径（`:328-331` 双重/过期直接拒绝不写槽）逻辑符合设计；但 `:328-329` 校验与 `:333` state-only CAS 之间的 TOCTOU 如 F1，可误领新所有者并错误 retire。 |
| 双重/过期归还拒绝不破坏新所有者 | **不通过（F1）** | 顺序与单抢占点下的简单场景通过；并发“校验通过后抢占、他人归还+重新 take、原线程恢复 claim”会 RETIRE 新所有者槽 → 违反。需按 F1 修。 |
| RETIRED 入口仅 owner；异常页入 pending；PASSIVE reclaim | **基本通过（依赖 F1 修正）** | `:363-374` `retire` 仅从已赢 `RETURNING` 的路径（`:338` 复核异常或 `:347-353` bad head/tag wrap）到达；`:370` `InterlockedOr64` 置 pending，无 free；`:386-418` reclaim 仅 `state==RETIRED` 时摘 page→free→gen++→EMPTY→清 bit，陈旧位只清不 free。但 `:338` 异常路径的“owner 证明”当前不成立（F1）；修 F1 后正常。 |
| `reclaim_retired` PASSIVE-only、无岛内调用 | **通过** | 静态调用点：`:428`（`npt_reserve_topup` 内）、`:509`（`npt_reserve_release` 内）；`npt_reserve_take`/`give_back` 不调用它；`npt_split_4k_safe` 不调用它；`reclaim_busy` CAS 单飞（`:388-389`）；free 仅在 `:407`、`npt_reserve_topup` abort `:481`、`npt_reserve_release` `:519`，均为 PASSIVE 路径。 |
| `free_gauge` 语义/非安全依据 | **通过** | `:244-247` 只读 gauge；`:298` take--，`:359` give OK++，`:472` topup++，init `:241`=n，release `:534`=0；`take` 空栈只查 head idx==NIL（`:264`）；topup 低水位用 gauge（`:429-434`）但不作索引/边界；符合设计 §4。 |
| 岛内可达路径无 MmFree/MmAllocate/阻塞/等待 | **通过（静态）** | `npt_core.c` grep：reserve take/give_back 区间 `:255-375` 无 `MmFreeContiguousMemory`/`MmAllocateContiguousMemory`/`KeWaitForSingleObject`/`KeDelayExecutionThread`/`ExAcquire*/ExAllocate*`；`npt_split_4k_safe:972-1010` 仅调用 `npt_reserve_take`/`npt_split_fill`/`npt_reserve_give_back`，无 alloc/free/wait。free 仅在 `:407` reclaim、`:481` topup abort、`:519` release 以及未改的 merge/cleanup 非 island 路径。只读运行 `island_alloc_check.ps1` PASS（0/88 call sites，130 island funcs）、`island_write_check.ps1` PASS（195 write sites，0 reachable）、`irql_contract_check.ps1` PASS、`passive_api_check.ps1` PASS。 |
| `npt_split_4k_safe` 签名/拒绝码/`g_npt_split_refusals` 不变 | **通过** | `npt.h:110` 声明 `int npt_split_4k_safe(npt_mgr_t*, uint64_t);` 未改；`npt_core.c:972-1010`：registry full 分支 `:991-995` 仍 `g_npt_pt_reg_full++` + `g_npt_split_refusals++` + 返回 `STATUS_INSUFFICIENT_RESOURCES`；`:997-1001` take NULL 分支 refusal++ + 同拒绝码；`:1002-1008` split_fill 失败 `give_back(&h)` 后 refusal++ + 同拒绝码（give_back 结果不 free、不等待；REJECTED/RETIRED 也走同一拒绝语义，注释诚实）。`npt_split_refusal_count():1012-1014` 未变。`npt_map_page:1016-1029` 调用点不变。 |
| `npt_reserve_free_count` 等可观测 API/签名 | **通过** | `npt.h:133-144` 声明仅注释扩展，函数名/参数/返回类型保持；`npt_core.c:245-247` free_count；`:489-499` busy_skip/refill/refill_fail 都保留原名并从 `g_npt_res` 读取；`npt_reserve_init/topup/release` 签名保留。 |
| topup 仅 PASSIVE、只对 EMPTY 槽分配、不复用旧计数下标 | **通过** | 唯一调用点 `control_device.c:5406` 在 `yghv_control_dispatch_ioctl` PASSIVE 入口（注释/既有 9.678 结构未变）；`npt_core.c:421-487`：topup_busy CAS（`:424-426` busy_skips++ 即返）→ `reclaim_retired()`（`:428`）→ gauge<LOW 才扫描（`:429-434`）→ 仅 `state==EMPTY` 槽（`:439-440`）分配/zero/独占写 page/gen/FREE/next（`:441-475`）→ CAS 发布（`:470-473`）→ alloc 失败 refill_fail++ 停止（`:443-446`）→ bad_head/tag_max abort 释放未发布新页恢复 EMPTY 并停止（`:457-483`）→ `refills++`/释放 busy（`:485-486`）；从不把 gauge 作数组下标，不覆盖非 EMPTY 槽。 |
| release 语义（FREE/RETIRED free，TAKEN 交 cleanup，幂等） | **通过** | `:507-536`：先 `reclaim_retired`；只对 `state==FREE || RETIRED` 摘 page/free/EMPTY/gen++；`TAKEN` 分支 `:522-523` 不 free 不改 page；`RETURNING` 异常计数不 free；清 pending 位/`gauge=0`/head=INIT。第二次 release 只见 EMPTY/TAKEN，不再 free；与 `npt_cleanup` 顺序（当前 `main.c:5095-5099` 正常卸载、`:5496-5501` 失败回滚均 cleanup 先 release 后）兼容，且即使调换 release 跳过 TAKEN 仍安全。 |
| M3 失败注入/回滚路径兼容、幂等 | **通过（静态）** | `main.c:5500` 失败回滚在 `npt_cleanup(&g_npt)` 后调 `npt_reserve_release()`；`g_entry_ledger.reserve_inited` 守卫保留；`npt_reserve_release` 幂等，只 free FREE/RETIRED；`npt_reserve_init` 在 `main.c:5763`；FI 变体未改这些调用和顺序；M3 `D49DA108` 默认构建仍可保留旧 reserve? 本轮实现后新镜像 63CA…；回滚下第一次 release 释放 FREE/已 RETIRED，第二次 release 只 EMPTY/TAKEN 不再 free，无新增失败注入冲突。**F1 是运行时并发归还缺陷，不是 M3 回滚顺序问题。** |
| 与 M3/M4 引擎接口兼容（merge/cleanup 边界） | **通过（已知限制）** | `npt_merge_4kb_to_2mb`（现 `:836` 起）与 `npt_cleanup`（现 `:1160` 起）未改，仍直接 `MmFreeContiguousMemory(pt)`（`:932`、`:1183`）；`npt_pt_reg_t` 未扩展（`npt.h:52` 仍是 pa/va）；槽保持 TAKEN 不入池、release 跳过，安全不会 double-free，但每次 merge/cleanup 使 reserve 可用容量永久缩水一槽，属报告已知的 ARCH-01c/后续 handle 集成范围，不是本实现未披露问题。 |

## 3. 构建/门禁/模型核对

- **离线模型运行**（本轮只读执行 `python plans/architecture-improvement/m4/reserve_model.py`，未改文件）：`MODEL_EXIT=0`；旧协议 `topup vs take`（states=94）与 `give vs topup`（states=51）各 `violations=1`（旧 checker 仍抓住）；其余旧组 0；新协议 8 组穷举全部 `violations=0`、契约全 PASS、ABA/wrap PASS、随机 `rounds=2500 ops=4650 errors=0`，`RESULT: ALL CHECKS PASSED`。**但如 F2 所述，当前模型实现与 C 的 give_back claim 语义不一致，因此该 PASS 不能覆盖 F1；需按 F2 修模型并复现 F1 后再以模型成功作为验收。**
- **构建证据**（只读核对现存 `work/m4-arch01a/build_729.log` / `gate_summary.txt`）：`BUILD_ID=20261220_044915`，`BUILD_EXIT=0`，`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`/`Build SUCCESS`；当前 bin SHA-256 `63CA778DEBC9C726F7A813A96F2AF7185AE64789D585AD315DD86B21B06F1321`（321,920 字节，签名）与 manifest 一致；部署 `C:/yghv_pa.sys` 仍 `D49DA108…CE84`（320,384 字节），服务 STOPPED；HEAD 未变。**重要限定**：该次 build 的 `ALL SOURCE CHECKS PASS` 是在 `work/m4-arch01a/backup/` 同名备份导致 `source_citation_check` 误过时得到；备份改名 `.bak` 后独立重跑 `source_citation_check` 当前失败 `PLAN.md:242 cites npt_core.c:537`（空行），为 t9 已披露、由 t13 处理的 docs 引用漂移**已知待同步项，非实现本身门禁问题**。其余静态门禁本轮重新只读运行均 PASS（§2 岛内项）；`island_alloc/write/irql/passive_api` 不检测 F1 这种并发数据竞争。
- 工作树范围：只读看到 `npt_core.c`/`npt.h` 修改；`git status` 还含历史其他任务/文档变更，无新 commit（HEAD `6c022807…`）。未改实现/设备；本轮只新增 `reports/M4-ARCH-01a-reserve-review.md`。

## 4. 复审最终意见

- **verdict：`needs_revision`**。必须修复 F1（High，`npt_core.c:328-339` / `:363-374` 的 give_back 校验-认领-误退休竞态）；同时修复 F2（Medium，模型未覆盖该校验/认领分离窗口并补失败回归）。
- F1 通过率高但不可降级为文档/风格问题：它直接违反“双重/过期 give_back 拒绝且不破坏新所有者”以及“RETIRED 仅 owner 可入”的核心协议性质；在 `G2` 校验通过后抢占、`G1` 完成归还、`T` 重新 take 并仍持有有效句柄后，`G2` 的 state-only CAS 会把 `T` 的 TAKEN 槽置 RETIRED，下一次 PASSIVE reclaim 释放 `T` 正在使用的页，构成 UAF/潜在 double-free。
- 未发现其他阻断项：head 编码/take/CAS/ABA/tag 回绕、岛内约束（take/give_back 无 alloc/free/wait）、topup/release 语义、`npt_split_4k_safe` 签名/拒绝码/计数、`npt_reserve_free_count` 等 API、M3 回滚/卸载顺序均静态符合设计；merge/cleanup 容量缩水与 docs 引用漂移均为已披露/范围外事项。
- 建议实施者修 F1/F2 后重新提交 t10 复审（无需重跑实机；默认构建/静态门禁在最终修复后应重新执行并确认干净树除 t13 已知 docs 引用外无 FAIL）。

---

## 5. 第二轮复审结论（attempt 2，2026-12-20 05:26 本地）

- 复审范围：仅复核 t14 对 F1/F2 的修复、最终静态门禁与构建读数；上文 §1–§4 保留为第一轮（t9 首版）历史结论。
- 修复后文件哈希：`npt_core.c` `115F880D40260DBDED46DB588F79E6363B9CE69E0C3690B10514E6400D03E670`；`npt.h` 未变 `E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`；`m4/reserve_model.py` `4C6F5C544B85F9E4D75D609A8EE4304811CF87FE1593BDA52DF71C52D0CC7FBA`。

### 5.1 F1 修复核对 — 关闭

- **新认领算法**（`YuanGuardHV/hv/arch/npt_core.c:329-396`）：
  - 参数/快照校验 `:332-342`：`h`、idx、page 非空；`:337` 以 `InterlockedCompareExchange64(&s->gen,0,0)` 取当前 gen；`:338-339` 检查 `state==TAKEN`、`s->page==h->page`、`h->gen!=~0`、`cur_gen==h->gen`；不符仅 `give_rejected++` 返回 `REJECTED`，**不写 state/page/gen/pending**。
  - **原子认领 `:343-352`**：`InterlockedCompareExchange64(&s->gen, h->gen+1, h->gen) != h->gen` 即失败 → `give_rejected++` 返回 `REJECTED`，对 `state/page/pending` 零写入（只增加拒绝计数）；成功者独占把 gen `g→g+1`。
  - 胜者 `:353-361` 才 CAS `state TAKEN→RETURNING`，并复核 `s->page==h->page` 与 `gen==h->gen+1`；不匹配才 `goto retire`（此时确为该代际唯一 owner，异常/后续坏 head/tag_max 属 owner-only）。正常路径 `:362` 置 FREE，`:363-383` 独占写 `next` 并 CAS 发布 head；`:384-395` RETIRED+pending 仍仅 owner 可达且无 free。
  - **F1 并发反例复检**：槽 `TAKEN(P,i,g)`、同一 `H=(P,i,g)` 的 `G2` 在 `:337-342` 快照通过后（即 `:348` gen-CAS 前）暂停；`G1` 用同一 `H` 完成归还（gen-CAS `g→g+1`，FREE，压栈）；`T` 正常 `take` 该槽（`take` gen++ 得 `g+2`，TAKEN，持有 `H_T=(P,i,g+2)`）；`G2` 恢复执行 `:348` gen-CAS 期望 `g`，当前为 `g+2` → **失败返回 `REJECTED`，不写 state/page/pending、不置 RETIRED、不 free**；`T` 的槽保持 `TAKEN(P,i,g+2)`，pending/retired 不变。若 `G1` 已认领但未归还则 gen=`g+1`，`G2` 同样失败；若 `G1/G2` 同时越过快照，gen-CAS 仅一方成功、另一方 REJECTED。**第一轮 F1 阻断关闭。**
- 代码差异范围：对比 `work/m4-arch01a/f1_backup/npt_core.c.t14pre.bak`，仅 `give_back` 认领/复核逻辑、相关注释与末尾 `static_assert` 变化；`take`/`topup`/`reclaim_retired`/`release`/`npt_split_4k_safe`、`npt.h` 与调用点未改。先前正常路径结论（head 编码/tag ABA、take CAS/独占/gen++/TAKEN、gauge、reclaim PASSIVE、topup仅EMPTY、release跳过TAKEN）仍有效。
- **static_assert 布局冻结**（`npt_core.c:1257-1263`）：`sizeof(slot.gen)==8`、`FIELD_OFFSET(YGHV_NPT_RES_SLOT,gen)%8==0`、`sizeof(res.head)==8`、`FIELD_OFFSET(YGHV_NPT_RESERVE,head)%8==0`。结构实际布局 `page`(8)+`state`(4)+pad(4)+`gen`(8,@16)+`next`(4)+pad(4)；断言与最终编译通过共同证明 64 位 `InterlockedCompareExchange64` 的自然对齐；`head` 在结构内也 8 字节对齐。**通过。**

### 5.2 F2 模型修复与回归 — 关闭

- `m4/reserve_model.py:154-248` 已与 C 对齐：`:165 yield "gb_validated"`（非原子快照 state/page/gen）→ `:174 yield "gb_claim"`（抢占点）→ `gen_cas` 模式仅以 `s->gen == h->gen` 为 CAS 条件（`:175-186`，失败 `give_claim_mismatch++` 返回 REJECTED，无槽/位图写）→ `state TAKEN→RETURNING`（`:189-194`）→ `:207 yield "gb_after_claim"` 才复核 owner 异常（`:211-215`）→ 压栈。`legacy_state_only` 模式仅用于回归，精确还原 t9 首版的 state-only claim + 错绑新 owner RETIRED。
- 本轮实跑 `PYTHONUTF8=1 python plans/architecture-improvement/m4/reserve_model.py`（只读运行，未改模型）：**`MODEL_EXIT=0`，`RESULT: ALL CHECKS PASSED`**。关键输出：
  - 旧协议：`[old] topup vs take: terminal outcomes=5 states=94 violations=1`；`[old] give vs topup: terminal outcomes=5 states=51 violations=1`；其余三组 `violations=0`（旧两个反例仍被抓住）。
  - 新协议 8 组穷举全部 `violations=0`：`give_vs_topup` 210 终态/903 节点、`give_vs_take` 231/896、`double_give_same_handle` 248/829、`retire_vs_reclaim` 21/95、`take_x3_empty` 41454 终态/117787 节点等，`incomplete_depth=0 capped=False`。
  - 契约/ABA/wrap 全 PASS；随机压力 `rounds=2500 ops=4747 errors=0`，counters：`give_claims=967, give_claim_mismatch=107, give_ok=719, give_rejected=625, retired=248, reclaimed=248, aba_rejections=5, anomalies=0`；overlap `double_give=321, give_take=693, give_topup=92, take_topup=165, retire=248, reclaim=233`。
  - **F1 回归**：`[F1-pre-fix legacy_state_only] G2(stale)=RETIRED`，T 仍持有 `Handle(P0,0,gen=4)`，slot 被改为 RETIRED；调用 `reclaim()` 后 `P0_freed=True` 而 T 仍持有 P0 → `violations_before_reclaim=2`、`violations_after_reclaim=3` → **UAF 复现**。`[F1-fixed gen_cas]` 同一调度：`G2(stale)=REJECTED`，slot 保持 `TAKEN(P0,gen=4)` 属于 T，`pending=0`、`retired=0`、`give_claim_mismatch=1`，`check_invariants([H_T])=[]`，随后 `T.give_back(H_T)=OK`、`violations=0` → **PASS**。
- 结论：F2 模型覆盖缺口已关闭，且模型现在能区分修前 UAF 与修后拒绝，不再掩盖 F1。

### 5.3 岛内约束、接口/拒绝码/计数、M3 兼容与构建读数（修复后复验）

- **岛内路径**：`npt_core.c:255-307 take`、`:329-396 give_back` 仅内存读写/`Interlocked*`；grep `MmAllocate|MmFree|KeWait|KeDelay|ExAllocate|ExFree|KeAcquire|ExAcquire|KeStall|YieldProcessor` 在 reserve 岛内路径无命中；`free` 仍仅在 reclaim（现 `:428`）、topup abort（`:502`）、release（`:540` 等）及未改 merge/cleanup（`:822/:953/:1204...`）的 PASSIVE 路径。本轮实跑 `island_alloc_check.ps1 PASS`（0/88，130 funcs）、`island_write_check.ps1 PASS`（195 sites，0 reachable）、`irql_contract_check.ps1 PASS`、`passive_api_check.ps1 PASS`（11 sites，0 VMEXIT）。
- **接口/拒绝码/计数**：`npt.h` 未改（仅本轮之前注释）；`npt_split_4k_safe:972-1010` 签名/三分支拒绝码/`g_npt_split_refusals++` 未变；`npt_reserve_free_count/refill_count/refill_fail_count/busy_skip_count` 等签名/行为未变（行号因 F1 修复仅 `give_back` 后/末尾略增，以当前文件为准）。
- **topup/release/M3 回滚/卸载**：topup 唯一调用点仍 `control_device.c:5406`（PASSIVE），仅处理 EMPTY；`npt_reserve_release` 仍仅 free FREE/RETIRED、TAKEN 交 `npt_cleanup`、幂等；`main.c:5095-5099` 正常卸载与 `:5496-5501` 回滚均仍 cleanup→reserve_release；F1 修复未触碰这些。merge/cleanup 容量缩水的 ARCH-01c 已知限制不变（已披露）。
- **最终构建/门禁**（只读核对 `work/m4-arch01a/t14-build_729.log` 等）：`BUILD_ID=20261220_051954`（log:1）、`ALL SOURCE CHECKS PASS`（:303）、`ALL MAP CHECKS PASS`（:441）、`image sha256=43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE size=321920 sig=UnknownError signer=CN=YuanGuardHV Test`（:453）、`Build SUCCESS`（:454）、`BUILD_EXIT=0`（:455）、无 `[FAIL]`。当前 `bin/yuanguard_hv.sys` 只读实测哈希 `43E7226F…26AE`/321,920 字节（mtime 05:24:07），`artifact_manifest.json` generated 05:24:13 记录同哈希/大小；`C:/yghv_pa.sys` 仍 `D49DA108…CE84`/320,384；服务 `yghvpa` STOPPED；HEAD `6c022807…` 未变，无 commit。`source_citation_check.ps1` 当前独立实跑 PASS（122 citations / 121 resolved / 1 [HIST] / 27 fenced）——t13 已同步行号，t9 旧已知 FAIL 已消除。

### 5.4 第二轮最终判定

- **F1：已关闭**（gen-CAS 原子认领；反例 REJECTED 且零写；owner-only 复核/retire 成立）。
- **F2：已关闭**（模型 claim 与 C 对齐；legacy_state_only 复现 UAF，gen_cas 0 violations；旧两反例仍被抓）。
- 其余六项复审内容均通过（含最终构建/门禁无 FAIL、部署未变）。
- **t10 复审最终 verdict：`PASS`（通过）。** 无残留阻断项；仅保留已知范围限制：merge/cleanup 未接 handle 导致 reserve 可用槽随 merge 缩水（ARCH-01c），以及模型为单线程原子步骤交错抽象、不等价于弱内存/真机并发证明（未上机）。

