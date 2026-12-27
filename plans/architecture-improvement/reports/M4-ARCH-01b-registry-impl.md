# M4 ARCH-01b 实施记录：registry 原子槽、发布顺序与同 PDE 写者串行（t16 / fi-impl）

- 日期：2026-12-20（本地）
- 角色：fi-impl（实现 + 默认构建；未 commit/push、未改 .gitignore、未 sc start/stop、未部署）
- 依据：`plans/architecture-improvement/reports/M4-ARCH-01b-registry-design.md`（§3–§7/§10）、`m4/registry_model.py`（及输出）。
- 写出范围：`YuanGuardHV/hv/arch/npt_core.c`、`YuanGuardHV/hv/common/npt.h`、`work/m4-arch01b/`、本报告。本报告为新增文件，未改 docs/门禁/构建脚本/其它源码。

## 1. 实现摘要

### 1.1 `hv/common/npt.h`

- 将 ARCH-01a 句柄 `YGHV_NPT_RES_HANDLE` 提升到头文件（`:56-61`），字段 `{ page, idx, gen, pa }`：`pa` 为 PASSIVE 预存的 PT 物理地址；供 `npt_pt_reg_t.res` 记录 reserve 来源。
- `npt_pt_reg_t`（`:70-77`）由 `{pa,va}` 改为 `{ volatile long long ctl; volatile unsigned long long pa; npt_entry_t * volatile va; volatile long res_valid; YGHV_NPT_RES_HANDLE res; }`。使用标准整数类型而非 `LONG64/ULONG64` 是刻意的：该头文件也被 C++ 编译的 `yghv_hv.cpp` 包含，`ntddk.h` 的 `LONG64` 在 MSVC C++ 模式下不可见；布局仍为 8 字节对齐，`npt_core.c` 中 `_Static_assert` 冻结。
- `npt_mgr_t.pt_reg_count` 改为 `volatile long` 原子高水位（`:85`），只用于 stats；所有扫描固定走 `0..NPT_PT_REG_CAP-1`。`NPT_PT_REG_CAP=256` 与所有导出函数原型均不变。

### 1.2 ARCH-01a 小扩展（reserve PA 预存，设计 §3.4/§10）

- `npt_core.c` `YGHV_NPT_RES_SLOT` 增加 `uint64_t pa`（slot 布局仍保持 `gen`/`head` 8 字节对齐，既有 static_assert 通过）。
- `npt_reserve_init`（`:236-256`）：每分配一页记录 `slots[i].pa = MmGetPhysicalAddress(p).QuadPart`（PASSIVE，加载期）。
- `npt_reserve_topup`（`:454-522`）：仅对 EMPTY 槽分配时记录 `s->pa = MmGetPhysicalAddress(p)`（PASSIVE，IOCTL 入口）；tag_max/坏 head 放弃未发布新页时清 `pa=0`。
- `npt_reserve_reclaim_retired` / `npt_reserve_release`：槽转 EMPTY 时清 `pa=0`。
- `npt_reserve_take`（`:269-319`）：CAS 获胜后填 `out->pa = s->pa`；`npt_reserve_give_back` 仍按 idx/page/gen 校验与认领（未改逻辑）。岛内 `npt_split_4k_safe` 只用 `h.pa`，**不在岛内调用 `MmGetPhysicalAddress`**；`npt_split_2mb_to_4kb` 为 PASSIVE 路径，仍用 `npt_va_to_pa(pt)`。

### 1.3 `hv/arch/npt_core.c` registry 原子槽（`:600-878`）

- 新诊断计数（`:24-30` 附近）：`g_npt_reg_claims/g_npt_reg_aborts/g_npt_reg_commit_lost/g_npt_pde_retry_refusals/g_npt_reg_seq_bad/g_npt_reg_anomaly`（仅追加，不替代旧计数）。
- 控制字常量/状态（`:609-625`）：`ctl = (seq61 << 3) | state3`，状态 `EMPTY=0/RESERVED=1/READY=2/LEASED=3/RETIRING=4`；`YGHV_NPT_REG_SEQ_MAX=(1<<61)-1`；`YGHV_NPT_GETPT_RETRIES=4`、`YGHV_NPT_WRITE_RETRIES=4`。`_Static_assert`（`:631-632`）冻结 `sizeof(ctl)==8` 与 `FIELD_OFFSET(npt_pt_reg_t,ctl)%8==0`。
- 旧 `npt_reg_pt`（非原子扫描 pa/va + `pt_reg_count++`）已删除；改为：
  - `npt_reg_claim`（`:648-684`）：逐个固定槽读 ctl，仅 `EMPTY` 且 `seq<SEQ_MAX`（否则 `g_npt_reg_seq_bad++`）才 CAS `EMPTY(seq)→RESERVED(seq+1)`，失败继续扫描（不等待）；唯一赢家私有写 `pa/va/res_valid/res`（无 handle 时 res 清零），`npt_reg_note_highwater` 用 CAS 把 `pt_reg_count` 提到 `max(old,idx+1)`，然后 `InterlockedExchange64` 发布 `READY(seq+2)`，`g_npt_reg_claims++`。无可用槽时 `g_npt_pt_reg_full++` 返回 0（唯一权威满计数点）。
  - `npt_reg_commit_leased`（`:686-696`）：`READY(seq)` → CAS `LEASED(seq+1)`；仅 PDE CAS 成功发布 small 后调用。
  - `npt_reg_invalidate`（`:704-752`）：`READY/LEASED → RETIRING` 循环 CAS（输家重读状态），唯一赢家校验 `pa==expect_pa`（不符 `g_npt_reg_anomaly++` 并保持 RETIRING fail-closed、不清不释放），捕获 `va` 与 `res_valid/res` 到输出（若 reserve 来源但无 out_h 仅计 anomaly 仍清理），随后清 `pa/va/res_valid/res=0`，再 CAS `RETIRING→EMPTY`（seq 到顶则 `seq_bad++` 保留 RETIRING），`g_npt_reg_aborts++`，返回 1。该原语本身**不分配、不释放、不等待**，岛内可调用。
  - `npt_reg_find_stable`（`:754-780`）：merge/cleanup 用稳定 PA 查找；`READY/LEASED` 槽读 ctl1→pa/va→ctl2，若 ctl1!=ctl2 则整轮重试（≤4），匹配返回 idx/va/ctl。
  - `npt_reg_has_room`（`:849-857`）：只读扫描固定 256 槽，存在 `EMPTY` 返回 1；仍是 hint，权威拒绝在 claim。
  - `npt_pt_reg_stats`（`:859-865`）：`count_out` 返回 `InterlockedCompareExchange(&pt_reg_count,0,0)` 原子高水位；`cap=256`、`dropped=g_npt_pt_reg_full`、`miss=g_npt_pt_miss` 语义保持。
- `npt_get_pt` 稳定查找（`:783-840`，保留 9.381b 说明）：读 PDE 值（present 且 small 才继续）→ 扫描固定 256 槽，仅接受 `READY/LEASED` 且 ctl1==ctl2 的稳定槽，匹配 PDE 的 PT PA 返回 va；任一槽 ctl 变化或 PDE 值复查变化则重试，最多 4 次；仅稳定 small PDE 且无匹配才 `g_npt_pt_miss++` 返回 NULL。`RESERVED/RETIRING/EMPTY` 槽（半写/已失效）对读者不可见。无分配/free/等待/新的 MM 翻译。

### 1.4 发布顺序与两条 split（`:930-1100`、`:1260-1318`）

- 旧 `npt_split_fill`（先填 PT→普通写 PDE small→再注册→失败恢复 saved PDE）已删除，改为共享 `npt_split_publish`（`:959-1011`）：
  1. 从 PDE 值快照 `saved` 检查 present/large；用 `saved` 的 2MB base/flags 填私有 PT 的 512 叶；
  2. `npt_reg_claim(pt_pa,pt_va,h,has_handle)` 发布 registry `READY`（**在 PDE 可见之前**）；
  3. 以唯一 PDE 写形式 `InterlockedCompareExchange64(&pd[p1].all, small(pt_pa), saved)` 作为写者闸门；`desired = pt_pa | NPT_4K_PAGE_FLAGS`；
  4. CAS 成功后 `npt_reg_commit_leased(slot, ready_ctl)` 置 `LEASED`；若 merge 已抢先折叠并失效本槽导致 commit 失败：`g_npt_reg_commit_lost++`，返回 `YGHV_NPT_SP_RACE_MERGED`（对本 split 线性化为成功，PT/handle 已归 merge，绝不回滚/free/give_back）；
  5. CAS 失败：自己的 small 从未发布 → **先 `npt_reg_invalidate(slot, pt_pa)`**（READY→RETIRING→清字段→EMPTY）再读当前 PDE 决定结果：absent→`SP_NOT_FOUND`；small→`SP_ALREADY`（另一 split 已达成）；仍 large 但值变了（如 split+merge 循环）→ 有界重试（≤4，重新填 PT/重新 claim）；耗尽→`SP_RETRY`。
- `npt_split_2mb_to_4kb`（`:1013-1055`，PASSIVE）：保留入口检查、`npt_reg_has_room` 预检（false → `g_npt_pt_reg_full++` 返回 `STATUS_INSUFFICIENT_RESOURCES`）、`npt_alloc_table` 与 `npt_va_to_pa`；调用 publish（`has_handle=0`）。`SP_PUBLISHED/SP_RACE_MERGED` → 成功且页交区域；其余 → `MmFreeContiguousMemory(pt)`（含 `SP_ALREADY`，释放自己私有页；修正了设计伪代码中 ALREADY 返回前漏 free 的笔误，按其注释“ALREADY/FAIL 都释放”实现）；`SP_ALREADY` 返回 `STATUS_SUCCESS`、`SP_NOT_FOUND` 返回 `STATUS_NOT_FOUND`、`SP_RETRY` 计 `g_npt_pde_retry_refusals++` 后返回 `STATUS_INSUFFICIENT_RESOURCES`、`SP_REG_FULL` 返回 `STATUS_INSUFFICIENT_RESOURCES`（已由 claim 计数）。
- `npt_split_4k_safe`（`:1260-1298`，岛内）：签名不变；预检满仍 `g_npt_pt_reg_full++` + `g_npt_split_refusals++` 返回 `STATUS_INSUFFICIENT_RESOURCES`；`h` 零初始化后 `npt_reserve_take(&h)`；publish 用 `h.pa`；仅 `SP_PUBLISHED/SP_RACE_MERGED` 直接成功（句柄已交区域/merge，绝不归还）；其余先 `(void)npt_reserve_give_back(&h)`（ARCH-01a 代际校验：OK 回栈、RETIRED 交 PASSIVE reclaim、REJECTED 计账；岛内不 free），然后 `SP_ALREADY` 返回 `STATUS_SUCCESS`（自己私有页已归还），`SP_RETRY` 计 `g_npt_pde_retry_refusals++`，`g_npt_split_refusals++`，`SP_NOT_FOUND` 返回 `STATUS_NOT_FOUND`，其余返回 `STATUS_INSUFFICIENT_RESOURCES`。precheck 的空指针/缺 PD/不存在/large 快速路径保持原样。

### 1.5 merge 同 PDE 串行与 registry 失效（`:1060-1225`）

- `npt_merge_4kb_to_2mb` 签名/参数/`fail_idx`/`detail` 语义不变；改为有界重试循环（最多 `YGHV_NPT_WRITE_RETRIES=4`）：
  1. 读 small 完整值快照 `pde0`（present 且 `!large`；large 幂等返回 SUCCESS；absent 返回 NOT_FOUND）；捕获 `pt_pa = pde0 & 0x000FFFFFFFFFF000ULL`；
  2. 用新 `npt_get_entry`（走新 `npt_get_pt`）重验 512 叶（present、非 large、identity frame、flags 一致，累积 A/D；`fail_idx/detail` 保持原语义）。若验证失败但重读 PDE 发现已变化（另一 merge 折叠→SUCCESS；另一 small→有界重试；缺失→重试/最终 NOT_FOUND），避免把并发已完成的 merge 报成叶子错误；
  3. 用 `npt_reg_find_stable(pt_pa)` 捕获 READY/LEASED 槽索引；若 miss：重读 PDE，若已 large→SUCCESS，若换成另一 small→重试，仅当 PDE 仍是同一 `pde0` 时才 `g_npt_pt_miss++` 返回 NOT_FOUND；
  4. **PDE 值 CAS** `small(pde0) → large(desired_large)`；失败重读：large→SUCCESS（另一 merge 已赢，**不**再次失效/free，杜绝双释放）；small 变化→有界重试；absent→NOT_FOUND；
  5. CAS 成功后：`npt_reg_invalidate(pt_slot, pt_pa, &old_va, &old_h, &has_h)` —— 只有 READY/LEASED→RETIRING 的 CAS 赢家取字段/清字段/置 EMPTY；随后 `MmFreeContiguousMemory(old_va)`（仍为 PASSIVE 直接释放，01c 范围不变）。若失效失败/无 VA：fail-closed 返回 `STATUS_RETRY` 不释放未知页；
  6. 重试耗尽：`g_npt_pde_retry_refusals++`，`fail_idx=0`，返回 `STATUS_RETRY`。**新增返回码固定为 `STATUS_RETRY`**（仅重试耗尽/fail-closed 失效异常；原 SUCCESS/INVALID_PARAMETER/NOT_FOUND 语义不变）。
- reserve 来源的合并：`npt_split_publish` 在 claim 时把完整 `h`（含 idx/gen/page/pa）写入 registry 槽 `res_valid=1/res`；merge 的 `npt_reg_invalidate` 捕获 `old_h` 但 01b **不 give_back**（句柄保留为 TAKEN 泄漏，容量每次 merge 缩水一槽；`npt_reserve_release` 跳过 TAKEN 安全），留给 ARCH-01c 的延迟回收/epoch 机制。`old_h` 已在代码中捕获但本阶段不消费（编译器 `(void)` 标明意图）。
- 两个 merge 同区：仅 PDE CAS 赢家执行 invalidate→free；输家 CAS 失败读 large 返回 SUCCESS，不清槽不 free。split-vs-merge 由方向互斥（split 仅 large→small、merge 仅 small→large）的 PDE CAS 线性化；split 在 small 上返回 ALREADY 并回收自身；merge 校验期间 split 看到 small 也返回 ALREADY。

### 1.6 `npt_cleanup`（`:1458-1504`）

- PD walk 不再按 `pt_reg_count` 线性扫 `pa` 后直接清 `pa/va`；改为固定 256 槽按 ctl→pa 找 READY/LEASED 的 `pt_slot`，调用 `npt_reg_invalidate(m, pt_slot, pt_pa, &old_va, &old_h, &has_h)` 取 VA/handle 后再 `MmFreeContiguousMemory(old_va)`。仍保持 fail-closed（仅失效成功且有 VA 才 free）；仍不在此归还 reserve handle（TAKEN 留给 `npt_reserve_release` 跳过），为 ARCH-01c 保留 `old_h`。末尾 `RtlZeroMemory(m,sizeof(*m))` 不变。

## 2. 备份与回退点

- 编辑前备份（`.bak` 后缀避免 source_citation_check 同名 basename 干扰）：`work/m4-arch01b/backup/npt_core.c.bak` SHA-256 `115F880D40260DBDED46DB588F79E6363B9CE69E0C3690B10514E6400D03E670`；`work/m4-arch01b/backup/npt.h.bak` SHA-256 `E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`。
- 最终工作文件：`npt_core.c` SHA-256 `2BB57E0EFF0D1CFEBB2AEBA60C6AFAF67766726072F5367466A6F415A104859A`（1549 行）；`npt.h` SHA-256 `28E65CAA3C4D9C962D987F1A4BE94F820392E594BD0A7000DB9F5BAB81E2DEF9`。
- **回退点**：仅撤回本任务两文件（恢复上述 `.bak` 到 `YuanGuardHV/hv/arch/npt_core.c` 与 `hv/common/npt.h`）后重新默认构建即回到 ARCH-01a 最终镜像 `43E7226F…`/321,920 字节；不要用 `git checkout` 覆盖其它既有工作树修改。`work/m4-arch01b/` 的备份/模型输出保留作诊断资产。
- 未 commit/push；未改 `.gitignore`；未改 docs/门禁/构建脚本/其它源码。

## 3. 模型与静态验证

- `python plans/architecture-improvement/m4/registry_model.py`：EXIT 0，`RESULT: ALL CHECKS PASSED`；输出保存 `work/m4-arch01b/registry_model_output_final.txt`（SHA-256 `F7344C157824DE224C5FFDC79E946436304B2B6580A1D2D8270944FDD8B83872`）。旧协议 4 类反例均被抓：`[old] registry_slot_claim_race violations=36`、`[old] pde_before_registry_reader_miss violations=60`、`[old] same_pde_two_splits_no_serial violations=8260`、`[old] same_pde_two_merges_double_free violations=2400`；新协议 7 组穷举全部 `violations=0`（`split_safe_vs_reader(large)` 52 terminals/303 nodes、`split_safe_vs_split_safe` 796/2669、`split_safe_vs_split_alloc` 796/2669、`split_safe_vs_merge(from_small)` 77/399、`split_safe_vs_merge(from_large)` 64/395、`merge_vs_merge(small)` 9358/38463、`merge_vs_reader(small)` 3755/14423）；`[01c-residual]` 仍复现 reader 取得 VA 后 merge 直接 free 的悬垂（明确归 01c）；随机 stress `rounds=1500 ops=2987 errors=0`、`double_free=0/reader_miss=0/anomalies=0/merge_inv_fail=0`。
- `python plans/architecture-improvement/m4/reserve_model.py`：EXIT 0，`RESULT: ALL CHECKS PASSED`；输出 `work/m4-arch01b/reserve_model_output_final.txt`（SHA-256 `D21BF7D053E78E60B54294E242D0FFF66B60976154ECD78A96C49C2BACBB1345`）；旧两反例仍各 1；F1 legacy 复现/修复回归仍通过（`F1-fixed ... violations=0`）；stress 2500 rounds/4747 ops/0 errors。
- `clang-cl /Werror` 独立编译 `npt_core.c`（与 build.bat 同 flags：206 + coexist + gnpt）EXIT 0；`npt.h` 为标准 C/C++ 兼容类型（`long long/unsigned long long/long`）。
- 最终代码静态门禁（日志 `work/m4-arch01b/t16-final-*.log`）：`island_alloc_check.ps1` PASS（0/88 allocation sites，135 island functions，`npt_split_4k_safe`→`npt_split_publish`/registry 无 alloc 可达）；`island_write_check.ps1` PASS（195 write sites，135 island functions）；`irql_contract_check.ps1` PASS；`passive_api_check.ps1` PASS（135 island / 767 PASSIVE-reachable）；`eol_check.ps1` PASS；`source_citation_check.ps1` PASS exit 0（123 citations / 122 resolved / 1 [HIST] / 28 fenced；仅非语义的空白行检查，见 §4 语义漂移清单）。

## 4. 默认构建（干净环境，`logs/run_build729.ps1` 后台）

- 首次构建尝试 `BUILD_ID=20261220_062018` 失败：`npt.h` 新字段用 `LONG64/ULONG64`，在 MSVC C++ 编译 `yghv_hv.cpp` 时 `ntddk.h` 未引入 → `npt.h(71): error C4430/C3646 ctl`（clang C 的 `npt_core.c` 无此问题）。改为标准 `long long/unsigned long long/long` 后独立编译与默认构建均通过。该失败未改动任何其它文件。
- 首次通过构建 `BUILD_ID=20261220_062420`：BUILD_EXIT=0、Build SUCCESS、镜像 `F496B692765E565743FCE5E6B46866D6A52E98999CDD3E316765DC6F8F8A4D9D`（324,480 字节）；其后又补了 merge 验证失败分支的 PDE 变化重试（`redo`/重读 PDE），故以最终构建为准。该中间日志留存 `work/m4-arch01b/build_062420_f496_before_merge_retry.log`。
- **最终构建**（后台作业 `pwsh-6816841b8a92480b`，清空全部 `YGHV*` 后运行）：`BUILD_ID=20261220_062943`（开始 06:29:43）；`BUILD_EXIT=0`；无 `[FAIL]`；`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- **最终镜像** `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`**，**324,480 字节**（较 ARCH-01a `43E7226F…` 的 321,920 字节增加 2,560 字节；测试签名 `sig=UnknownError`，signer `CN=YuanGuardHV Test`）；map SHA-256 `422D61DE3D3C09083CBB93F8C596F4D3C8EB086DC8D03410BB2EB4BA832DE1AD`（249,931 字节）；`artifact_manifest.json` 同步记录（`work/m4-arch01b/artifact_manifest_final.json`）。
- 只读复核：`C:/yghv_pa.sys` **未触碰**，仍为上一版 ARCH-01a 最终候选 `43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`（321,920 字节）；`yghvpa` 状态 `STOPPED`。**本任务未部署、未 `sc start`/`sc stop`**；新镜像仅为默认构建候选，不是实机验证过的镜像。
- 证据归档 `work/m4-arch01b/`：`build_729_final.log`（SHA-256 `32E1DC196B71C47A264F7E557231293B347CEFB8DE4FCCF55720B7BF0A169F77`，与当前 `logs/build_729.log` 同副本）、`build_key_lines.txt`、`artifact_manifest_final.json`；`registry_model_output_final.txt`、`reserve_model_output_final.txt`；`t16-final-*.log`；`source_citation_check_final.log`；`backup/`；另保留中间块草稿 `registry_block.txt`/`split_block.txt`/`merge_block.txt` 与首次失败/中间通过构建备份。

### 4.1 docs 行号语义漂移清单（交 records 任务；source_citation_check 当前 PASS 仅因非空行）

ARCH-01b 使 `npt_core.c` 在旧 `:102` 之后整体下移：最终 `npt_core.c` 共 1549 行；`npt_reserve_topup` 原 `:421`→`:454`，`npt_get_pt` 原 `:583`→`:783`，`npt_split_2mb_to_4kb` 原 `:797`→`:1013`，`npt_merge_4kb_to_2mb` 原 `:857`→`:1088`，`npt_set_page_perm` 原 `:1053`→`:1330`，`npt_cleanup` 原 `:1181`→`:1458`，`g_npt_res` 原 `:224`→`:233`。当前 `docs/PLAN.md`/`docs/HANDOFF.md` 中的 `npt_core.c` 数字引用仍是 ARCH-01a 时点行号，已经语义漂移（检查器只验证非空，故未报错）；建议 records 按下列新行号同步（本轮不改 docs）：

| 引用位置 | 当前数字 | 现在指向的语义/现状 | 建议新目标 |
|---|---|---|---|
| `docs/PLAN.md:242` | `npt_core.c:797` | 现 797 为 `npt_get_pt` 附近注释，非 `npt_split_2mb_to_4kb` | 新 `npt_core.c:1013`（定义）/ `:1051` 调用点。 |
| `docs/PLAN.md:242` | `npt.h:51` | 仍是 `#define NPT_PT_REG_CAP 256`（未漂移） | 保留；新行号同 `:51`。 |
| `docs/PLAN.md:243` | `npt_core.c:857` | 现 857 为 `npt_pt_reg_stats` 附近，非 merge | `npt_merge_4kb_to_2mb` 现 `:1088`。 |
| `docs/PLAN.md:243` | `npt_core.c:751` | 现 751 为 `npt_reg_invalidate` 尾，非 identity map 的 `NPT_LARGE_PAGE_FLAGS` 写 | identity map 写回现 `:926`；merge 的 `desired_large` 写回现 `:1190`。 |
| `docs/PLAN.md:243` | `npt_core.c:946` | 现 946 为 `npt_split_publish` 注释/枚举附近，非 merge 写回 | merge 写回现 `:1190`（`desired_large`）/:1191 CAS。 |
| `docs/PLAN.md:243` | `npt_core.c:1053` | 现 1053 为 `npt_split_4k_safe` 附近，非 `npt_set_page_perm` | `npt_set_page_perm` 现 `:1330`。 |
| `docs/HANDOFF.md:2836/2879` | `npt_core.c:583` | 现 583 为旧 reserve 注释附近，非 `9.381b` 注释 | `9.381b: NO MmGetVirtualForPhysical FALLBACK` 现 `:783`（`npt_get_pt` 定义 `:804`）。 |
| `docs/HANDOFF.md:2838` | `npt_core.c:583` | 同上 | `:783`。 |
| `docs/HANDOFF.md:2905` | `npt_core.c:962-970` | 现 962-970 为 `npt_split_publish` 的 claim/CAS 段，非 `npt_page_is_large`/旧 fallback 判据 | `npt_page_is_large` 定义现 `:1229`；旧 `e2` 回退现 `npt_identity_map_range` `:734-737` 附近（`npt_get_pd` 现 `:566`）。该历史引用语义需 records 对照原文修正。 |
| `docs/HANDOFF.md:3032` | `npt_core.c:857` | 非 merge | `:1088`。 |
| `docs/HANDOFF.md:4924` | `npt.h:29` | 仍是 `MmGetVirtualForPhysical is empirically unreliable` 注释（未漂移） | 保留。 |
| `docs/HANDOFF.md:5297` | `npt_core.c:224` | 现 224 在 reserve 结构/静态实例前注释，`g_npt_res` 实际在 `:233` | `g_npt_res` 现 `:233`；旧 `g_npt_res_va` 已删除。 |
| `docs/HANDOFF.md:7843` | `npt_core.c:442-508` | 现 442 起为 `npt_reserve_topup` 的新实现，但该函数现实际 `:454-522`（`:442` 是前序注释） | `npt_reserve_topup` 现 `:454-522`。 |
| `plans/architecture-improvement/m2/ARCH-01-npt-ownership.md:9`（历史设计记录） | `npt_core.c:175/:225/:253` | ARCH-01a 时即已删除的旧协议实现行 | 保留历史原文或标“历史旧协议”；非现行引用。 |
| `plans/architecture-improvement/reports/M4-ARCH-01a-reserve-design.md` / `M4-ARCH-01a-reserve-impl.md`（t9/t14 历史实施记录） | 旧 reserve 行号 | 历史记录，现协议行号见本报告 §1.2/§1.3 | 无需改历史报告；可加指向本报告的注记。 |

## 5. 已知限制与未解决风险（不得宣称为 01b 已解决）

- **Reader-held-VA vs merge free（UAF）仍在**：`npt_get_pt` 只保证返回时 VA 来自稳定 READY/LEASED 槽且 PDE 未变；返回后并发 merge 折叠 PDE、失效槽并（01b 仍）`MmFreeContiguousMemory(old_va)` 时，已取得 VA 的读者没有 epoch 保护。模型 `[01c-residual]` 复现悬垂；需 ARCH-01c 读者代际/延迟回收。
- **Leaf writer vs merge 校验**：`npt_map_page`/`npt_set_page_perm*`/`npt_write_entry`/hook leaf 写者仍不参与 PDE 形态写者串行；merge 校验 512 叶后若 leaf 被改写，折叠可丢失修改/清散不一致。属 ARCH-01c（区域 reader/writer epoch）。
- **reserve handle 回收未实现**：merge/cleanup 捕获的 reserve handle `{page,idx,gen,pa}` 仅写入/取出于 registry，不 give_back；reserve 槽保持 TAKEN，`npt_reserve_release` 跳过 TAKEN（安全不 double-free），但每次 merge/cleanup 永久减少可用 reserve 容量一槽（继承并显式化 01a 限制），由 01c 等 epoch 安全后归还/退休。
- **registry 槽 RETIRING 延迟清理未实现**：01b invalidate 在当前 PASSIVE 内立即清字段并转 EMPTY；01c 若需 reader epoch 期间保留 RETIRING 将减少容量，需与 retired 队列/epoch 一起设计。
- **无实机验证**：本轮仅实现、模型、静态门禁与默认构建；未部署、未加载/卸载、未做并发/耗尽实机测试；`0811C5C2…` 仅是已签名候选镜像，部署副本仍 `43E7226F…`。
- **其它范围外**：`npt_reg_find_stable` 当前不单独区分“重试耗尽”和“真无匹配”（返回 0 后 merge 重读 PDE；若 PDE 稳定不变且确实无槽则 miss 计数并返回 NOT_FOUND；并发场景由 merge 有界重试验证）。`npt_reg_seq_bad`/`g_npt_reg_anomaly`/`g_npt_reg_claims` 等新诊断计数为 static 观测，不暴露 IOCTL（未改 ABI）。`npt_split_publish` 中 4k_safe 的 PT 填表依赖 `h.pa` 为 PASSIVE 时记录的真实 PA；若分配时 PA 记录异常（理论上不可能）会 fail-closed 在 PDE 值上体现，而非在岛内重新翻译。

## 6. 证据文件索引（`work/m4-arch01b/`）

- 备份：`backup/npt_core.c.bak`、`backup/npt.h.bak`。
- 模型：`registry_model_output.txt`/`_final.txt`、`reserve_model_output.txt`/`_final.txt`、`registry_model_output_before.txt`、`reserve_model_output_before.txt`。
- 构建：`build_729_final.log`、`build_key_lines.txt`、`artifact_manifest_final.json`；中间 `build_729.log`、`build_062420_f496_before_merge_retry.log`、`artifact_manifest.json`/`_before_merge_retry.json`。
- 静态：`t16-final-{island_alloc,island_write,irql_contract,passive_api,eol}_check.ps1.log`、`source_citation_check_final.log`（及同名无 `-final` 的早期运行）。

## 7. 实机补证回填（t19 引用 device 报告，2026-12-20 06:45–06:48）

- 本文件 §1–§6 实施/构建/门禁记录保留为 t16/t18 原文；§5 中“无实机验证/部署副本仍 43E7226F…”为当时时点状态。其后 captain 完成实机验收：`sc start yghvpa` exit 0 RUNNING；加载 progress `npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b2f000`、`dev: link name = YuanGuardHV_a433a1c5`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x2`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_a433a1c5`；`yghv_ctl.ps1 state/mem-view/mem-engine/mem-bp` 全部 exit 0；`sc stop` exit 0 STOPPED；卸载 `hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`npt: reserve pages left=0x200`（512 全回收）、`npt: island split refusals=0x0`、refills/fails/skips=0、`vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`dr hits at unload=0x0`、mem pte reads/writes/fail/wfail-bp=0、`hv live vpd at end of unload=0x0`；`DeviceName` 移除，`\.YuanGuardHV` 打不开。boot `2026-12-20 00:33:37` 未变，无新 1001/6008，最新 Minidump 仍 `2026-12-20 00:33:55`（首测旧转储）。详见 `M4-ARCH-01b-registry-device-20261220.md`（证据 `evidence-M4-ARCH-01b-20261220/arch01b-{load,unload}.progress.log`）。
- 最终部署：按硬规则把 `0811C5C2…`/324,480 作为最终已部署件（STOPPED 下复制 `bin\yuanguard_hv.sys` → `C:\yghv_pa.sys`），`verify_artifact.ps1 -DeployCheck` PASS `bin == deployed == 0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`；`docs/HANDOFF.md` image-hash 行已为 `0811c5c2…`；上一版 ARCH-01a `43E7226F…`/321,920 备份 `work/device-arch01b/yghv_pa.43E7226F.backup.sys`。
- 实机仅正常加载/运行/卸载；并发竞态未内核触发（由 `registry_model.py` 7 组穷举 0 违规、stress 1500/2987/0 与 t17 复审覆盖）；§5 的 ARCH-01c 残留（reader-held-VA vs merge free、leaf-writer vs merge、merge/cleanup 不归还 reserve handle 容量缩水、RETIRING 延迟清理）**仍未解决**，模型 `[01c-residual]` 仍复现；复审 Low F1 `STATUS_RETRY` 口径已由记录明确接受、F2 seq 边界列后续加固。
- t20 已同步 docs 行号引用（`PLAN.md:242/243`、`HANDOFF.md:2836/2838/2879/2905/3032/5297/7843`）；t19 更新 `schema/records.txt`、本报告、README、HANDOFF 部署口径与 `docs/HANDOFF_NEXT_SESSION.md`。
