# M4 ARCH-01a 实施记录：reserve 代际标签无锁空闲栈（t9 / fi-impl）

- 日期：2026-12-20（本地）
- 角色：fi-impl（实现 + 默认构建；未 commit/push、未改 .gitignore、未 sc start/stop、未部署）
- 依据：`plans/architecture-improvement/reports/M4-ARCH-01a-reserve-design.md`（§2–§6）与 `plans/architecture-improvement/m4/reserve_model.py`（及 `reserve_model_output.txt`）。
- 写出范围：`YuanGuardHV/hv/arch/npt_core.c`、`YuanGuardHV/hv/common/npt.h`、`work/m4-arch01a/`、本报告。未改 `npt_pt_reg_t`、`npt_merge_4kb_to_2mb`、`npt_cleanup`、`main.c`、`control_device.c` 或任何调用点。

## 1. 实现改动摘要

### 1.1 `hv/arch/npt_core.c`

- 旧 reserve 协议整体替换（原 `:92-263` 的 `g_npt_res_va[]`、`g_npt_res_free`、`g_npt_res_busy`、`npt_reserve_*` 旧实现删除，旧全局符号不再存在；只在新注释中保留历史说明）。
- 新协议（`:92-536`）：
  - `g_npt_res`（`YGHV_NPT_RESERVE`）：512 个 `YGHV_NPT_RES_SLOT {page,state,gen,next}`；`head: LONG64 = tag(54)<<10 | idx(10)`，NIL=`0x3FF`，初值 `(tag=1)|NIL`；`free_gauge`、`topup_busy`、内部 `reclaim_busy`、`refills/refill_fail/busy_skips` 及诊断计数（`retired_count/reclaimed_count/give_rejected/retired_full/tag_wrap_stops/bad_head`）和 512-bit `retired_pending[8]`。
  - `npt_reserve_init`（`:223-242`，PASSIVE）：`RtlZeroMemory` 整个结构；按 0..n−1 预分配连续页，槽 `state=FREE, gen=1, next=i−1`；`head=(n−1, tag=1)`；`free_gauge=n`。部分分配失败保留已分配前缀，其余 EMPTY。
  - `npt_reserve_take(YGHV_NPT_RES_HANDLE *out)`（`:255-304`，岛内可调用）：循环读 head；`idx==NIL` 返回 NULL；验证 idx<512、tag 非 0 且 <TAG_MAX、槽 `state==FREE`、gen 未到 `UINT64_MAX`、next 合法；CAS head `(idx,tag)→(next,tag+1)`，失败重读重试；只有 CAS 赢家 `gen++`、`state=TAKEN`、`free_gauge--`、填写句柄 `{page,idx,new_gen}` 并返回 page。
  - `npt_reserve_give_back(const YGHV_NPT_RES_HANDLE *h)`（`:320-375`，岛内可调用）：先校验 `h`、idx、page、`state==TAKEN`、gen 完全匹配，不符则 `give_rejected++` 返回 `REJECTED`（不改槽、不置 RETIRED、不 free）；CAS `TAKEN→RETURNING` 排他认领（并发双还失败者同样 REJECTED）；认领后复核 gen/page/未到上限，`gen++`、`state=FREE`，循环写 `next=旧head.idx` 并 CAS head 发布 `(idx,tag+1)`，成功后 `free_gauge++` 返回 `OK`。仅 owner 认领后遇复核异常/head 损坏/`tag>=TAG_MAX` 时 `goto retire`：`state=RETIRED`、`InterlockedOr64` 置 `retired_pending[idx>>6]` 位、`retired_count++`、返回 `RETIRED`；**此函数内无任何 MmFree/分配/等待**。
  - `npt_reserve_reclaim_retired`（`:377-418`，仅 PASSIVE，内部 `reclaim_busy` CAS 单飞）：扫 8×64-bit pending 位图；仅当位对应槽 `state==RETIRED` 时取 page→置 NULL→`MmFreeContiguousMemory`→`gen++`→`state=EMPTY`→`reclaimed_count++`；随后清位；陈旧位只清不 free。只会被 `npt_reserve_topup`（持 `topup_busy` 时）或 `npt_reserve_release`（卸载/回滚独占阶段）调用。
  - `npt_reserve_topup`（`:421-487`，仅 PASSIVE）：`topup_busy` CAS（失败 `busy_skips++` 立即返回）；先 `npt_reserve_reclaim_retired()`；读 gauge（取非负）仅当 `< LOW(64)` 才扫描全部槽；只对 `state==EMPTY` 槽分配页、`RtlZeroMemory`、`gen++`，独占写 `page/next/state=FREE` 后 CAS head 发布；分配失败 `refill_fail++` 并停止扫描；`tag>=TAG_MAX`/head 损坏时新页从未发布，PASSIVE 释放新页并恢复 `EMPTY` 后停止扫描；低水分支退出时 `refills++`；释放 `topup_busy`。不使用 free 计数作下标，不覆盖 FREE/TAKEN/RETIRED 槽。
  - `npt_reserve_release`（`:502-536`，仅 PASSIVE，卸载/失败回滚）：先 `npt_reserve_reclaim_retired()`；遍历槽：FREE→摘 page/置 NULL、`state=EMPTY`、`gen++`、`MmFreeContiguousMemory(p)`；RETIRED 若仍在则同样的 PASSIVE 直接释放（`reclaimed_count++`）；**TAKEN 不 free、不改 page/state**（留给 `npt_cleanup` 的现有 PD walk）；RETURNING/异常只计 `bad_head`；清 pending 位图、gauge=0、head=INIT_HEAD；第二次调用只看到 EMPTY/TAKEN，幂等不再 free。
  - `npt_reserve_free_count/refill_count/refill_fail_count/busy_skip_count`（`:245、489-499`）：签名与返回类型不变；free_count 返回 `free_gauge` 原子读（近似 gauge，可出现瞬时偏差/为负，仅作 topup 低水位启发式与 trace，不承担所有权/空栈判定）。
- `npt_split_4k_safe`（`:972-1010`）：签名 `int npt_split_4k_safe(npt_mgr_t*, uint64_t)` 不变；先 registry room 分支原样；改为 `YGHV_NPT_RES_HANDLE h`、`pt=npt_reserve_take(&h)`，失败仍 `g_npt_split_refusals++` 且返回 `STATUS_INSUFFICIENT_RESOURCES`；`npt_split_fill` 失败改为 `(void)npt_reserve_give_back(&h)` 后 `g_npt_split_refusals++` 并返回 `STATUS_INSUFFICIENT_RESOURCES`。不再存在传裸指针的 `npt_reserve_give_back(pt)`，岛内路径无 `MmFreeContiguousMemory`。
- 注释同步：
  - `npt_core.c:92-159`：9.677 池背景 + 9.678/9.745 旧协议被删除的原因 + 新代际栈状态机/head 编码/gauge 语义/tag 回绕 fail-closed/RETIRED 位图/PASSIVE-only free + ARCH-01a 边界（merge/cleanup 仍直接 free，槽保持 TAKEN、release 跳过、容量缩水到 ARCH-01c）。
  - `npt_core.c:822-830`：`npt_merge_4kb_to_2mb` 头部原“take 把池槽置 NULL、npt_core.c:227”说明改为新协议（take 返回句柄后槽 TAKEN+新 gen；本函数仍直接 free 且不归还句柄；槽永久 TAKEN、release 跳过故不 double-free；每次 merge 缩水一槽直到 ARCH-01c）。merge 函数体未改。

### 1.2 `hv/common/npt.h`

- `npt.h:98-110`：`npt_split_4k_safe` 注释补 ARCH-01a：代际标签无锁栈、句柄 `{page,idx,gen}`、give_back 校验/认领、岛内不分配/等待/free（异常/满栈 RETIRED 交 PASSIVE）；签名/拒绝码/拒绝计数不变。
- `npt.h:121-141`：新增 ARCH-01a reserve 可观测性说明（free_count=gauge 非安全依据；init/release/topup PASSIVE only；refill/busy_skip/refill_fail 语义）；`npt_reserve_topup` 注释补 PASSIVE reclaim。符号与签名：`npt_reserve_free_count/init/release/topup/refill_count/refill_fail_count/busy_skip_count` 均保留不变；`npt_pt_reg_t` 未扩展。

### 1.3 备份与哈希

- 编辑前备份（按 captain 要求复制到工作树内、文件名改为 `.bak` 后缀以避免与正式源同名干扰 `source_citation_check` 的 basename 解析；哈希与原文件一致）：
  - `work/m4-arch01a/backup/npt_core.c.bak` — SHA-256 `5CDF86CC9F2A4A42CAE67702741204BE9EFE1EEAAE8C9938A71C25814C402BBA`（40,421 字节）
  - `work/m4-arch01a/backup/npt.h.bak` — SHA-256 `E0BF10D50275B3EB587415B0F0258581CF0F631336E32A2D1309F1F7B586ECCD`（6,802 字节）
- 编辑后工作文件：
  - `YuanGuardHV/hv/arch/npt_core.c` — `EC026348A6896F602F16135A25531B430AC872C60A12BDB2D7D2B12834878C9B`
  - `YuanGuardHV/hv/common/npt.h` — `E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`
- 未改 `.gitignore`；未 commit/push。

## 2. 离线模型回归

- 命令：`python plans/architecture-improvement/m4/reserve_model.py`；输出保存 `work/m4-arch01a/model_run_output.txt`（SHA-256 `49D115D0CF240FBAA10D4F00A1E3D5153704324CDADFB8F2FF6A780FAA4804E9`）。
- 结果：`MODEL_EXIT=0`，末行 `RESULT: ALL CHECKS PASSED`；旧协议回归 `[old] topup vs take` / `[old] give vs topup` 各 `violations=1`，其余 0；新协议穷举/定向/随机 `violations=0`、`errors=0`（该模型为 Python 离线抽象模型，不替代实机）。

## 3. 默认构建（干净环境，`logs/run_build729.ps1` 后台）

- 作业：`pwsh-991a145f40aa4e8f`（清除全部 `YGHV*` 环境变量后运行 `D:/yuanguard/logs/run_build729.ps1`）。
- `BUILD_ID=20261220_044915`；`BUILD_EXIT=0`；日志无 `[FAIL]`；`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- 新镜像 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`63CA778DEBC9C726F7A813A96F2AF7185AE64789D585AD315DD86B21B06F1321`**，**321,920 字节**（已测试签名，`sig=UnknownError`，signer `CN=YuanGuardHV Test`）；`artifact_manifest.json` 同步记录该哈希/大小与构建配置 `206+coexist+gnpt`。
- map：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.map` SHA-256 `D00F643FEDE13A1EBC18580E92F7E4930051A841E3582D0D7C8BDF56756560F5`。
- 已部署 `C:/yghv_pa.sys` 未被触碰，仍 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`（320,384 字节）；服务 `yghvpa` 保持 STOPPED。**本轮未部署、未 sc start/sc stop。**
- 单独检查：`island_alloc_check.ps1` PASS（0 of 88 allocation call sites in island，130 island functions）；`island_write_check.ps1` PASS（0 write API in island）；`irql_contract_check.ps1` PASS；`passive_api_check.ps1` PASS；`eol_check.ps1` PASS；`validate-plan.ps1` PASS `records=22`；`docs_check.ps1` standalone PASS（43 md/25 links/88 records；未比较构建后镜像）。
- **构建过程异常说明（必须如实告知）**：第一次运行前，`work/m4-arch01a/backup/` 中的同名 `npt_core.c`/`npt.h` 被 `source_citation_check` 的 basename 索引当作重复候选，导致检查错误地通过（显示 `120 resolved`）；之后把备份改名为 `*.bak` 后重跑 `source_citation_check`，真实暴露 **`[FAIL] PLAN.md line 242 cites npt_core.c:537 - line 537 of npt_core.c is BLANK`（exit 1）**。因此上表 `BUILD_EXIT=0 / ALL SOURCE CHECKS PASS` 是“检查器仍被同名备份干扰时”的结果；除该引用检查外，本次改动已通过 `clang-cl /Werror` 独立编译、链接、map 检查与签名；**干净树（备份不在扫描集合内）的最终门禁必因 `PLAN.md:242` 引用漂移失败，需 records 任务更新 docs 后由 t11 重跑**。本报告不修改检查器、不弱化门禁、不越界改 docs。

## 4. 被行号变动影响的 docs / 报告引用清单（交 records 任务更新）

本改动使 `npt_core.c` 在旧 `:92` 之后净下移（`npt_split_4k_safe` 原 `:694` → 新 `:972`；`npt_merge_4kb_to_2mb` 原 `:558` → 新 `:836`；`npt_cleanup` 原 `:878` → 新 `:1160`）。`npt.h` 在 `:103` 后插入注释（`npt_reserve_*` 原 `:116` → 新 `:133`，`npt_reserve_topup` 原 `:123` → 新 `:141`）。以下为只读核对出的当前引用与建议目标（**未改这些文件**）：

| 引用位置 | 当前引用 | 旧目标 / 现状 | 建议（新行号或改符号） |
|---|---|---|---|
| `docs/PLAN.md:242`（行内 `main.c:581 经 npt_core.c:537`） | `npt_core.c:537` | 旧 537 已漂移为空行；当前 537 为空 → **source_citation_check 唯一阻断项** | 语义应为 `npt_split_2mb_to_4kb`（现 `npt_core.c:776`）；该句历史语义可能仍指内部 `npt_split_fill` 调用（现 `:800/#L800`）或直接删除数字改符号，由 records 核定。 |
| `docs/PLAN.md:242`（同段前置 `pt_reg` 只有 256 槽） | `npt.h:42` | 旧行是 `npt_split_fill rewrites` 注释（非 `NPT_PT_REG_CAP` 定义） | `npt.h` 的 `#define NPT_PT_REG_CAP 256` 现 `:51`（数组 typo 旧引用）；建议同步 `npt.h:51`。 |
| `docs/PLAN.md:243`（“`npt_merge_4kb_to_2mb`（`npt_core.c:466`）”） | `npt_core.c:466` | 旧 466 为注释空 `*`，现 466 为 `}` | `npt_merge_4kb_to_2mb` 现 `:836`（头注释 `:807-835`）。 |
| `docs/PLAN.md:243`（同段“唯一写 PS=1 ... `npt_core.c:377`”） | `npt_core.c:377` | 旧 377 为注释空 `*`，现 377 为 `npt_reserve_reclaim_retired` 注释 | `NPT_LARGE_PAGE_FLAGS` 写入现 `:730`（建表处 `e2[p1].all=pa|NPT_LARGE_PAGE_FLAGS`）；另一处 merge 现 `:925`（该句历史“唯一”已不准确，由 records 判修）。 |
| `docs/PLAN.md:243`（同段“`npt_core.c:514-515` 明说会作用整 2MB”） | `npt_core.c:514`、`:515` | 旧 514/515 为 `9.745 ASK THE REGISTRY` 注释，现 514/515 为 `npt_reserve_release` 的 `p=s->page`/`s->page=NULL`（语义不符） | 关于 `npt_set_page_perm` 整 2MB 作用的历史注释已不在；对应函数现 `:1032`，建议改裸符号 `npt_set_page_perm` 或按实际语义重写。 |
| `docs/HANDOFF.md:2836`（“`npt_get_pt` 确实没有 fallback，而 `npt_core.c:302` 的注释说它有（已修）”） | `npt_core.c:302` | 旧 302 是旧 `npt_get_pt` 注释“turning it into a bogus pointer”；现 302 是 take 的 `return out->page` | 现 `9.381b: NO MmGetVirtualForPhysical FALLBACK` 注释在 `:562`（`npt_get_pt` 现 `:553`）；`:302` 应改 `:562`。 |
| `docs/HANDOFF.md:2838`（“`npt_core.c:259` 明写 `9.381b: NO ...`”） | `npt_core.c:259` | 旧 259 是旧 give_back 的 `MmFreeContiguousMemory`；现 259 是 `idx = yghv_res_head_idx` | `9.381b` 注释现 `:562`。 |
| `docs/HANDOFF.md:2879`（表格“`npt_core.c:302` | …takes the MmGetVirtualForPhysical fallback …”） | `npt_core.c:302` | 现 302 非旧注释 | 现 `9.381b` 注释 `:562`。 |
| `docs/HANDOFF.md:2905`（“`npt_core.c:451-454` … 用它做判据…”） | `npt_core.c:451` | 旧 451-454 是 `npt_identity_map_range` 的 `e2` 分支；现 451 是 take 内 `for(;;)` | 现 `npt_identity_map_range` 的 `e2` 选择/回退在 `:725-728`（`if(!e2)` 现 `:726`，回退现 `:727`）。 |
| `docs/HANDOFF.md:3032`（“底层是新的 `npt_merge_4kb_to_2mb`（`npt_core.c:466`）”） | `npt_core.c:466` | 旧 466 注释空 `*`；现 466 是 `}` | `npt_merge_4kb_to_2mb` 现 `:836`。 |
| `docs/HANDOFF.md:4924`（引用 `hv/common/npt.h:29`） | `npt.h:29` | 仍是同一行注释（本改动未动 `npt.h:29`） | 无需改；仍指向 `MmGetVirtualForPhysical is empirically unreliable` 注释。 |
| `docs/HANDOFF.md:5297`（表格“`g_npt_res_va[]` (npt_core.c:113) … 233 行取出后置 NULL”） | `npt_core.c:113` | 旧 113 为 `g_npt_res_va[]` 定义；现 113 是旧协议历史注释 | 该符号已删除（代际栈替换）；建议改符号说明或标注历史（当前新协议无 `g_npt_res_va`）。 |
| `docs/HANDOFF.md:7843`（“D `npt_core.c:194`：refill 时 `g_npt_res_va[i] = p;` …”） | `npt_core.c:194` | 旧 194 为 refill 写槽；现 194 是 `YGHV_NPT_RES_SLOT` 结尾 | 该旧协议代码已删除；新 refill 在 `npt_reserve_topup` `:421-487`（分配写槽在 `:441-475`）。这是历史教训条目，建议标注旧协议/改符号，由 records 定。 |
| `docs/HANDOFF.md:7662/7567/7568/7569/7600/7601` 等其它 `npt_core.c` 行号若有（旧历史） | （见检查器实际输出；本次 grep 非归档 docs 仅命中上列） | — | 以 `source_citation_check` 实际输出为准。 |
| `plans/architecture-improvement/m2/ARCH-01-npt-ownership.md:9`（设计报告记录旧协议） | `npt_core.c:175/:225/:253` | 旧协议实现行，现已删除；该文件是 M2 历史设计记录，非构建门禁。 | 建议保持历史原文或由 records 加“历史行号/已被 ARCH-01a 替换”标记；不得当作现行实现引用。 |
| `plans/architecture-improvement/reports/M4-ARCH-01a-reserve-design.md`（§2/§6 中的基线行号） | 多处 `npt_core.c:112-114`、`:175`、`:225`、`:253`、`:694-728` 等 | 该报告是改动前基线设计记录；保持原文即可，新行号见本报告 §1/§4。 | 无需改（历史设计依据）；可加指向本实施报告的注记。 |

说明：`docs/HANDOFF.md:4924` 的 `npt.h:29` 未变；`docs/PLAN.md:242` 的 `npt.h:42` 在改动前就已不是 `NPT_PT_REG_CAP` 定义行（漂移早于本轮），但本轮 `npt.h` 注释插入使 reserve API 行号也整体下移（`npt.h:116→133`、`:120→137`、`:123→141`）。`docs/HANDOFF.md` 的 `npt_core.c:302/259/451/466/113/194` 在改动前部分已为陈旧/历史引用；本轮替换后全部指向非原语义行，且 `PLAN.md:242` 的 `:537` 成为空行阻断项。

## 5. 限制与未完成项

- **merge/cleanup 未集成（按 captain 范围约束）**：`npt_merge_4kb_to_2mb`（现 `npt_core.c:932` 仍 `MmFreeContiguousMemory(pt)`）和 `npt_cleanup` 的 PD walk（现 `:1183` 等）仍直接释放已 TAKEN 的 PT 页；对应 reserve 槽保持 `TAKEN` 且句柄未保存（`npt_pt_reg_t` 未扩展），`npt_reserve_release` 按协议跳过 TAKEN（不会 double free）。结果是每次 merge/cleanup 后这些槽永久不入池，**可用 reserve 容量随 merge 次数缩水一个槽**；`npt_reserve_topup` 只回收 `RETIRED→EMPTY` 槽（异常归还或 tag 回绕），不会把正常 TAKEN 槽重新补满。属已知限制，归 ARCH-01c/后续 pt_reg handle 集成。
- **free_gauge 是近似值**：并发下可能瞬时偏大/偏小甚至为负；仅 topup 低水位启发式与诊断 trace 使用，不能用于安全判定、下标、边界、所有权或空栈；空栈只由 head==NIL 判定。
- **tag/gen 回绕**：head 54 位 tag 到 `TAG_MAX` fail-closed（take 拒、give_back owner 退休、topup 新页释放并中止），不发布 tag0；slot gen 64 位在 take 入口对 `UINT64_MAX` fail-closed（bad_head++），实际寿命不可达；未做回绕恢复（保留到下次 init）。
- **未上机**：本轮只做实现、离线模型回归与默认构建；未部署、未执行 `sc start`/`sc stop`/设备测试，未把 ARCH-01 记录改成 built-current/device-current。候选镜像 `63CA778D…` 仅是新构建产物；部署 `C:/yghv_pa.sys` 仍是 `D49DA108…`。
- **门禁状态**：干净树 `source_citation_check` 因 `PLAN.md:242 → npt_core.c:537`（现空行）失败，需 records 任务按 §4 更新 docs 引用后由 t11 重跑；其余静检/编译/链接/map/签名已通过。
- **证据文件**（`work/m4-arch01a/`）：`backup/npt_core.c.bak`、`backup/npt.h.bak`；`model_run_output.txt`；`build_729.log`（本次默认构建日志副本）、`build_key_lines.txt`、`artifact_manifest.json`；`source_citation_after.txt`、`docs_check_after.txt`、`gate_summary.txt`。

## 6. t14 修复：F1（High，give_back 校验/认领 TOCTOU 误 retire）与 F2（模型覆盖缺口）

- 日期：2026-12-20（本地）；task t14（attempt 1）；依据 `reports/M4-ARCH-01a-reserve-review.md`（t10 `needs_revision`）。
- 本小节记录的是 **t9 首版之后的修复**；上文 §1–§5 保留为 t9 首版实施/构建历史记录（其中 t9 镜像 `63CA778D…`、行号 `:320-375` 等是修复前状态）。

### 6.1 F1 根因回顾

- t9 首版 `npt_reserve_give_back` 先用非原子快照校验 `state==TAKEN && gen==h.gen && page==h.page`，随后只做 **state-only** CAS `TAKEN→RETURNING`，认领后再复核 gen/page；复核不匹配时 `goto retire` 把槽置 `RETIRED`+pending 位。
- 反例（评审 F1）：`G2` 快照通过后在认领 CAS 前被抢占 → `G1` 用同一句柄 `H=(P,i,g)` 完整归还（gen→g+1，压栈）→ 新所有者 `T` 正常 `take` 该槽（gen→g+2，`TAKEN`，持有有效句柄 `H_T`）→ `G2` 恢复，state-only CAS 把 `T` 的 `TAKEN` 误改为 `RETURNING`；复核 `g+2 != g` → 错误 `RETIRED`+pending → 下次 PASSIVE `reclaim_retired` 释放 `P`，而 `T` 仍持有它 → UAF/潜在 double-free。
- 原模型 `give_back` 在 claim 步骤把 state/gen/page 校验合并成一步，掩盖了上述交错（F2）。

### 6.2 F1 修法（candidate：原子 gen-CAS 认领，非 state-only+还原）

- 文件：`YuanGuardHV/hv/arch/npt_core.c`；最终 SHA-256 `115F880D40260DBDED46DB588F79E6363B9CE69E0C3690B10514E6400D03E670`。
- 新 `npt_reserve_give_back`（`:329-396`）：
  1. 参数/快照校验（`:332-342`）：`h!=NULL`、`idx<512`、`page!=NULL`、`state==TAKEN`、`s->page==h->page`、`h->gen!=UINT64_MAX`、`s->gen==h->gen`；任一不符 → `give_rejected++` 返回 `REJECTED`，不写任何槽/位图/计数（除拒绝计数）。
  2. **原子认领（`:343-352`）**：`InterlockedCompareExchange64((volatile LONG64 *)&s->gen, (LONG64)(h->gen + 1), (LONG64)h->gen) != h->gen` → 失败 `give_rejected++` 返回 `REJECTED`，不写 state/page/pending。CAS 把代际 `g→g+1` 作为排他认领的线性化点，条件包含完整当前代际（不是仅 state）。
  3. 认领胜者（`:353-361`）：此时 gen 已是 h->gen+1、无其他 giver 能匹配旧代际；再 CAS `state TAKEN→RETURNING`，并复核 `s->page==h->page`、`s->gen==h->gen+1`。只有这一 owner-only 复核不匹配才 `goto retire`（异常/损坏/后续 tag 回绕）；该路径不再可能由非 owner 到达。
  4. 正常归还（`:362-383`）：状态置 `FREE`（gen 已在认领时 +1），循环独占写 `s->next=旧 head.idx`、CAS 发布 head `(idx,tag+1)`，成功 `free_gauge++` 返回 `OK`；期间 tag 回绕/坏 head 仍走 owner-only `retire`（`:384-395`：`RETIRED`+`InterlockedOr64` pending 位+`retired_count++`，不 free）。
- **竞态论证（覆盖 F1 反例）**：
  - 设 `G2` 的旧句柄为 `H=(P,i,g)`，在快照后暂停。若 `G1` 用同一 `H` 归还：`G1` 的 gen-CAS 把 `g→g+1` 成功；`T` 随后 `take` 该槽时 `take` 再 `gen++` 得 `g+2`。`G2` 恢复后其 gen-CAS 期望 `g`，实际为 `g+2` → **失败并返回 REJECTED，无任何写**；`T` 的槽保持 `TAKEN(P,i,g+2)`，不会被 RETIRED/回收。
  - 若 `G1` 已认领但尚未归还：gen 已是 `g+1`，`G2` 的 gen-CAS 期望 `g` → 失败 REJECTED。
  - 两个 giver 同时越过快照：gen-CAS 只能一个成功（`g→g+1`），另一个失败 REJECTED；不需要 state-only CAS 的“先误领再还原”，因此也不会让合法所有者 `T` 的并发 `give_back` 因短暂 `RETURNING` 被误拒（避免额外 liveness/槽泄漏）。
  - 只有赢得 gen-CAS 的调用者才可能执行 `retire`：它证明自己持有的代际正是该槽当前代际（`g→g+1` 唯一成功），且在该代际内无其他所有者；`RETURNING` 复核失败、坏 head/tag 回绕都是 owner-only 异常。非 owner 在步骤 1/2 全部直接拒绝。
  - `gen` 单调：`init` 从 0→0/1，`topup` 分配 EMPTY `gen++`，`take` `gen++`，`give_back` 认领 `gen++`（并发布），`reclaim/release` `gen++`；`take` 拒绝 `gen==UINT64_MAX`、`give_back` 拒绝 `h.gen==UINT64_MAX`，故实际寿命内不回绕/不复用（ABA 需 2^64 次所有权变化，不可达且被 fail-closed 拦住）。
  - 对齐/布局：`YGHV_NPT_RES_SLOT` = `page`(8) + `state`(4)+pad(4) + `gen`(8) + `next`(4)+pad(4)，`gen` 在偏移 16、8 字节对齐；`head` 为结构内 8 字节对齐的 `LONG64`。末尾新增编译期断言（`:1260-1263`）：`sizeof(gen)==8`、`FIELD_OFFSET(...,gen)%8==0`、`sizeof(head)==8`、`FIELD_OFFSET(...,head)%8==0`。Windows x64 `Interlocked*` 为全屏障，CAS 本身完成发布/获取。
  - 岛内约束不变：`take`/`give_back` 仍只做普通读写/CAS/Interlocked，无 `MmAllocate*`/`MmFree*`/`KeWait*`/阻塞；`reclaim_retired` 仍只从 PASSIVE `topup`/`release` 调用。
- 注释同步：`npt_core.c:129-139` 状态机/说明更新为 gen-CAS 认领（g→g+1 + state=RETURNING）；`:316-328` give_back 头注释说明 8 字节对齐 gen 字 CAS 的所有权条件、陈旧 giver 抢占场景被 REJECTED；`:343-361` 内联竞态论证。`take`/`topup`/`reclaim`/`release`/`npt_split_4k_safe` 及 `npt.h` 未改（API/拒绝码/计数不变）。

### 6.3 F2 模型同步与 F1 回归

- 文件：`plans/architecture-improvement/m4/reserve_model.py`（SHA-256 `4C6F5C544B85F9E4D75D609A8EE4304811CF87FE1593BDA52DF71C52D0CC7FBA`）；输出 `plans/architecture-improvement/m4/reserve_model_output.txt`（SHA-256 `CB22F6170528B502F99249130E2C49C3E393D850F0C3549DC4F8F9207BB22903`；副本 `work/m4-arch01a/model_run_output.txt`）。
- `Pool.give_back` 改为与 C 一致：先 `yield "gb_validated"`（非原子快照 state/page/gen 校验）→ `yield "gb_claim"`（抢占点，位于校验之后、原子认领写之前）→ `gen_cas` 模式只 CAS `gen`（`g→g+1`，仅检查当前 gen==h.gen；失败计入 `give_claim_mismatch` 并 REJECTED）→ state TAKEN→RETURNING → `yield "gb_after_claim"` → 复核 `gen==h.gen+1/page/state` → 正常置 FREE 并 CAS head 压栈。
- 为证明回归有效，新增 `Pool(claim_mode='legacy_state_only')`（仅回归用，精确还原 t9 首版/C 的“state-only claim + 认领后 gen/page 不匹配就 RETIRED”缺陷）与 `run_f1_regression()`（main 调用、SUMMARY 增加 `f1_regression`）。
- 定向回归调度（与评审 F1 相同）：初始 `slot0=(P0,TAKEN,gen=2)`、`H=(P0,0,2)`；`G2=give_back(H)` 推进到 `gb_validated`/`gb_claim` 后暂停（快照已通过）；`G1=give_back(H)` 完整执行返回 `OK`；`T=take()` 得到新句柄 `Handle(P0,0,gen=4)`；恢复 `G2`。
  - **legacy_state_only（修前形状）**：`G2=RETIRED`；`T` 仍持有 `H_T=(P0,0,4)` 但 slot 被置 RETIRED；`check_invariants` 报 2 个违规（`held handle ... but slot state RETIRED` 等）；随后 `reclaim()` 释放 `P0` 且 slot 变 EMPTY，而 `T` 仍持有 `H_T` → 违规增至 3 条，`P0_freed=True` — **UAF 复现**，打印 `[F1-pre-fix legacy_state_only] ... UAF reproduced`。
  - **gen_cas（t14 修复）**：同一调度下 `G2=REJECTED`（`give_claim_mismatch=1`），slot0 仍 `TAKEN(P0,gen=4)` 属于 `T`，`pending=0`、`retired=0`、`check_invariants(pf,[H_T])==[]`；随后 `T.give_back(H_T)=OK`、`check_invariants(pf,[])==[]` — **0 violations**，打印 `[F1-fixed gen_cas] ... PASS`。
- 既有模型回归仍通过：`python plans/architecture-improvement/m4/reserve_model.py` → `MODEL_EXIT=0`，`RESULT: ALL CHECKS PASSED`。旧协议 `[old] topup vs take`（5/94/1）与 `[old] give vs topup`（5/51/1）仍各抓出 1 个反例；新协议穷举 8 组（`give_vs_topup` 210 terminals/903 nodes、`give_vs_take` 231/896、`double_give_same_handle` 248/829、`retire_vs_reclaim` 21/95 等）全部 `violations=0`；契约/ABA/回绕/tag_max 全 PASS；随机 stress `rounds=2500 ops=4747 errors=0`，counters 含 `give_claims=967`、`give_claim_mismatch=107`、`retired=248`、`reclaimed=248`、`anomalies=0`；SUMMARY `f1_regression.legacy_reproduced={g2_result:RETIRED, violations_before_reclaim:2, uaf_page_freed_after_reclaim:true, violations_after_reclaim:3}`、`f1_regression.fixed={g2_result:REJECTED, retired:0, give_claim_mismatch:1, violations:0}`。

### 6.4 F1/F2 修复后的编译、门禁与默认构建

- 独立编译：`clang-cl /Werror`（与 build.bat 同 flags）对 `npt_core.c` 两轮（修 F1 后、加 static_assert 后）均 `CLANG_EXIT=0`，无 warning/error。
- 单测门禁（修 F1 后执行，日志在 `work/m4-arch01a/t14-*.log`）：`island_alloc_check.ps1` PASS（0/88 island allocation sites, 130 island functions）；`island_write_check.ps1` PASS；`irql_contract_check.ps1` PASS；`passive_api_check.ps1` PASS；`eol_check.ps1` PASS；`validate-plan.ps1` PASS `records=22`；`source_citation_check.ps1` PASS exit 0（122 citations / 121 resolved / 1 [HIST] / 27 fenced）。take..give_back 区间 grep `MmAllocate|MmFree|KeWait|KeDelay|ExAllocate|ExFree` 命中 0。
- 默认构建（干净环境清除全部 `YGHV*` 后后台 `logs/run_build729.ps1`）：
  - 第一次尝试 `BUILD_ID=20261220_050938` 在编译前被 `source_citation_check` 拦下：`[FAIL] PLAN.md line 243 cites npt_core.c:1032 - line 1032 is BLANK`。原因是 t13/records 当时正按 t9 的旧行号更新 docs，而 t14 的 F1 修复使 `npt_core.c` 在 `:329` 之后再下移 20 行；并非实现/编译错误。
  - 随后 docs 引用更新到修复后的行号（例如 `PLAN.md` 引用 `npt_core.c:797/857/751/946/1053`、`HANDOFF.md` 引用 `:583/962-970/857`，`npt.h:51`/新 `g_npt_res` `:224` 等）；复跑 `source_citation_check` PASS exit 0，再执行干净默认构建成功。
  - 成功构建（含 `static_assert` 最终源码）：后台作业 `pwsh-9ccfebc4781b46ca`，**`BUILD_ID=20261220_051954`**（开始 05:19:54），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
  - **最终镜像** `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`**，**321,920 字节**，测试签名 `sig=UnknownError` / signer `CN=YuanGuardHV Test`；map SHA-256 `28462DFBBD51CA823F4E5D954C465E25B49EFF3A32E5AF57D1DE9FFD161B80F4`（249,267 字节）；`artifact_manifest.json` 同步。该哈希与修 F1 后、加 static_assert 前的成功构建（`BUILD_ID=20261220_051414`）相同，说明 static_assert/注释未改变镜像；与 t9 首版 `63CA778D…` 不同，F1 修复改变了 gen-CAS 认领代码。
  - 只读复核：`C:/yghv_pa.sys` 未触碰，仍 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84` / 320,384 字节；`yghvpa` 状态 `STOPPED`。未部署、未 `sc start`/`sc stop`。
- 证据归档（`work/m4-arch01a/`）：`t14-build_729.log`、`t14-build_key_lines.txt`、`t14-artifact_manifest.json`、`t14-source-citation.log`、`t14-*.ps1.log`、`t14-build-first-citation-drift.log`（仅 56 字节 header，随后被成功构建 wrapper 覆盖）；`model_run_output.txt`；`f1_backup/npt_core.c.t14pre.bak`（SHA-256 `EC026348…878C9B`）、`f1_backup/reserve_model.py.t14pre.bak`（`849DE767…E8FD8EF`）、`f1_backup/reserve_model_output.txt.t14pre.bak`（`F46CAD15…D0B04CA`）。

### 6.5 局限与回退点（t14）

- F1 修复仅作用于 `npt_reserve_give_back` 认领/复核路径与注释/编译期断言；未改 `take`/`topup`/`reclaim`/`release`/`npt_split_4k_safe`/`npt.h`，也未改 merge/cleanup（§5 的 TAKEN 槽容量缩水限制仍在）。
- 模型为单线程调度器上的原子步骤交错抽象，覆盖“校验通过后抢占→他人归还→重新 take→恢复认领”交错；不等价于弱内存模型/真实多核缓存一致性的形式证明；C 依赖 Windows x64 `Interlocked*` 全屏障与 8 字节对齐（static_assert 已冻结布局）。
- 未做任何实机加载/卸载/故障注入/部署；新镜像 `43E7226F…` 仅为默认构建候选，部署仍为 `D49DA108…`。
- **回退点**：如需撤销 t14，仅恢复 `work/m4-arch01a/f1_backup/npt_core.c.t14pre.bak` → `YuanGuardHV/hv/arch/npt_core.c`、`f1_backup/reserve_model.py.t14pre.bak`/`reserve_model_output.txt.t14pre.bak` → `plans/architecture-improvement/m4/`（并移除本 §6），然后重新默认构建；不得用 `git checkout` 覆盖其它既有工作树修改。

## 7. 实机补证回填（t12 引用 device 报告，2026-12-20 05:39–05:44）

- §6.4 的最终候选镜像 `43E7226F…`/321,920 字节（t11 干净环境 `BUILD_ID=20261220_053119`，与 t14 `BUILD_ID=20261220_051954` 逐字节一致）随后由 captain 在本机实机验收：`sc start` exit 0 RUNNING；progress 显示 `npt_init ok`、`npt: reserve pages=0x200`（512）、`npt set ok`、`regchan started=0x1`、`dev: link name = YuanGuardHV_36d2f09e`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_36d2f09e`；`yghv_ctl.ps1 state/mem-view/mem-engine/mem-bp` 全部 exit 0；`sc stop` exit 0 STOPPED。
- 卸载 progress：`hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`host rsp mismatch=0`；`npt: reserve pages left=0x200`（512 槽全部回收，含被归还的槽）、`npt: island split refusals=0x0`、refills/refill fails/refill skips 均 0；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`hv live vpd after clear=0x0`、`hv live vpd at end of unload=0x0`；`DeviceName` 移除。`LastBootUpTime=2026-12-20 00:33:37` 未变，无新 1001/6008，最新 Minidump 仍 `00:33:55`。
- 最终 `bin == C:\yghv_pa.sys == 43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`/321,920（`verify_artifact.ps1 -DeployCheck` PASS；`docs/HANDOFF.md` image-hash 行已由 captain 同步为 `43e7226f…`）；上一版 `D49DA108…`/320,384 备份 `work/device-arch01a/yghv_pa.D49DA108.backup.sys`。详见 `M4-ARCH-01a-reserve-device-20261220.md`（证据 `evidence-M4-ARCH-01a-20261220/arch01a-{load,unload}.progress.log`）。
- **范围限制未变**：实机仅正常加载/运行/卸载；未在内核触发池耗尽/补页/并发领取归还/失败回滚（由离线模型与静态门禁覆盖）；merge/`pt_reg` 未集成，`npt_merge_4kb_to_2mb`/`npt_cleanup` 仍直接释放 PT，TAKEN 槽容量缩水限制归 ARCH-01b/01c；`free_gauge` 近似、tag/gen 回绕 fail-closed 不变。§5/§6.5 中“未上机/未部署”等表述为当时时点状态，已由本轮实机验收取代（§1–§6 原文保留为历史）。

