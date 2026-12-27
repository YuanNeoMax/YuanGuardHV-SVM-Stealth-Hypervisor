# M4 ARCH-01a 文档行号引用同步记录（t13 / records-integrator）

- 日期：2026-12-20 05:00–05:13（本地，Asia/Shanghai）发起与修改；§5 最终门禁 05:13 执行、05:16 报告定稿后复跑结果相同（PASS，源码哈希仍 CC5288B2…）。
- 角色：records-integrator（记录维护；未改源码、未改检查器、未改 bin/部署、未 commit/push）
- 任务：t13（attempt 1，attempt_id `23886442-c884-4d61-82ca-36ecdc70a6a3`）
- 写出范围：`docs/PLAN.md`（仅 242/243 两行中的 npt 引用及相关最小措辞）、`docs/HANDOFF.md`（仅 2836/2838/2879/2905/3032/5297/7843 的 npt 引用及相关最小措辞）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，带 `YGHV_CHECK_STATS`）**；**validate-plan PASS records=22（exit 0）**。

> **重要时序发现**：修改期间 `YuanGuardHV/hv/arch/npt_core.c` 被其他任务（t14 修 F1，时间 05:06:50）再次改动：当前为 1255 行、SHA-256 `CC5288B200EA813404869A92076DF2A1C45825D33E5CC546977E18120FEEFF9D`，与 t9 报告/task t13 描述所依据的 `EC026348A6896F602F16135A25531B430AC872C60A12BDB2D7D2B12834878C9B`（1234 行）不同（t14 的 `f1_backup/npt_core.c.t14pre.bak` 哈希即 EC026348…）。因此 t9 §4 的“新行号”在当前树已整体再下移约 21 行。本报告最终引用**全部按当前 `CC5288B2…` 实读行复核**，不是照抄 t9 数字。若 t11 前源码再次变动，需重跑门禁/复核。

## 1. 开工基线（t13 只读）

- 命令：`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1`（workdir `D:/yuanguard`）
- 基线输出：`121 citation(s) in 5 document(s); 119 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[FAIL] PLAN.md line 242 cites npt_core.c:537 - line 537 of npt_core.c is BLANK - the target moved and the number did not`；exit 1。
- `docs/`（flat）与仓库根 `README.md` 中全部 `npt_core.c:NNN` / `npt.h:NNN` 引用经 grep 共 11 处：`PLAN.md:242`（npt_core.c:537、npt.h:42）、`PLAN.md:243`（npt_core.c:466、:377、:514-515）、`HANDOFF.md:2836`（:302）、`:2838`（:259，另有裸“302 行”）、`:2879`（:302）、`:2905`（:451-454）、`:3032`（:466）、`:4924`（npt.h:29，围栏内引用）、`:5297`（:113）、`:7843`（:194）。
- 备份确认：`work/m4-arch01a/backup/npt_core.c.bak`（旧协议 40,421 字节）只作旧行语义比对；`work/m4-arch01a/f1_backup/npt_core.c.t14pre.bak`（1234 行、EC026348…）用于确认 t14 改动。仓库树中名为 `npt_core.c` 的唯一文件是 `YuanGuardHV/hv/arch/npt_core.c`（备份均已改名 `.bak`，不干扰 basename 解析）。
- 当前源码状态（最终复核）：
  - `YuanGuardHV/hv/arch/npt_core.c`：1255 行，SHA-256 `CC5288B200EA813404869A92076DF2A1C45825D33E5CC546977E18120FEEFF9D`，mtime `2026-12-20 05:06:50`。
  - `YuanGuardHV/hv/common/npt.h`：148 行，SHA-256 `E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`，mtime `2026-12-20 04:47:41`（与 t9 编辑后一致，t14 未改）。

## 2. 改动清单（前后行号与语义落点）

### 2.1 `docs/PLAN.md`

| 行 | 原文引用 | 新引用 | 当前目标行实读（hash CC5288B2…） | 处理说明 |
|---|---|---|---|---|
| 242 | `main.c:581` 经 `npt_core.c:537`、hook 路径… | `main.c:581` 经 `npt_core.c:797` 的 `npt_split_2mb_to_4kb`、hook 路径… | `npt_core.c:797`: `int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){` | 旧 537 现为空行（阻断项）；t9 时函数在 :776，t14 后为 :797。改写为“行号 + 符号”，避免再次裸数字漂移。 |
| 242 | `pt_reg` 只有 256 槽（`npt.h:42`） | `pt_reg` 只有 256 槽（`npt.h:51`） | `npt.h:51`: `#define NPT_PT_REG_CAP 256` | 旧 42 是 `npt_split_fill rewrites` 注释，早已漂移；改为定义行。 |
| 243 | `npt_merge_4kb_to_2mb`（`npt_core.c:466`） | `npt_merge_4kb_to_2mb`（`npt_core.c:857`） | `npt_core.c:857`: `int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {` | 旧 466 为注释星号；t9 时 :836，t14 后 :857。 |
| 243 | 全树唯一写 PS=1 的地方是 `npt_core.c:377`（建表时），其余全是读。 | 当时全树唯一写 PS=1 的地方是建表时的 `npt_identity_map_range`（现 `npt_core.c:751`；9.742 落地后 merge 也在 `npt_core.c:946` 写回），其余全是读。 | `npt_core.c:751`: `e2[p1].all=pa\|NPT_LARGE_PAGE_FLAGS;`；`npt_core.c:946`: `pd[p1].all = (base & 0x000FFFFFFFE00000ULL) \| refFlags \| NPT_LARGE_PAGE_FLAGS;` | 旧 377 早已不是写点；该句是“**旧记**：零实现痕迹”的历史表述，但“全树唯一”在 9.742 merge 写回后已不准确。保留“旧记”原意，改为“当时唯一”并列出当前两处写入（建表 :751、merge :946）。 |
| 243 | `npt_core.c:514-515` 明说会作用整 2MB | `npt_set_page_perm`，现 `npt_core.c:1053`：`large_page` 时直接改 PDE，作用整 2MB | `npt_core.c:1053`: `int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){`（`:1061-1062` `if(pd[p1].large_page){ e=&pd[p1]; }`） | 旧 514/515 的“作用整 2MB”注释已不存在；改为函数当前定义行并用符号说明机制。 |

- PLAN.md 仍为 588 行；除 242/243 两行外未动其他行（其余行引用不在本次范围）。

### 2.2 `docs/HANDOFF.md`

| 行 | 原文引用 | 新引用 | 当前目标行实读（hash CC5288B2…） | 处理说明 |
|---|---|---|---|---|
| 2836 | `npt_core.c:302` 的注释说它有（已修） | 旧行号 302 的注释说它有（已修；现行 9.381b 注释见 `npt_core.c:583`） | `npt_core.c:583`: `* 9.381b: NO MmGetVirtualForPhysical FALLBACK.` | 旧 302 行早已不是该注释；现 583 是现行（已修正的）9.381b 注释。保留“旧行号 302”描述历史错误，不再作为可点引用。 |
| 2838 | `npt_core.c:259` 明写 `9.381b: NO …`，而 302 行还写着 | `npt_core.c:583` 明写 `9.381b: NO …`，而当时 302 行还写着 | 同上 :583；旧 259 现为 take 内 `uint32_t idx = yghv_res_head_idx(old);` | 引用更新到 583；裸“302 行”改为“当时 302 行”，与“已修”历史叙述一致。 |
| 2879 | 表格 `npt_core.c:302` \| 「…takes the … fallback」… | 旧行号 302（现行 9.381b 注释见 `npt_core.c:583`） \| 同一原文 \| 9.381b 已移除，实际静默丢弃 | 同上 :583 | 该表记录“顺带修掉的过期注释”；保留旧行号/旧措辞的历史事实，并指向现行 9.381b 注释。 |
| 2905 | （`npt_core.c:451-454`）。用它做判据就会把「这里没有页」读成「不用拆」。 | （`npt_core.c:962-970`）。同上 | `npt_core.c:962`: `int npt_page_is_large(npt_mgr_t*m,uint64_t g){`；`:966`/`:968` 两处 `return 0`（mgr 无效 / 页表不存在）；`:969` `return pd[p1].large_page?1:0;`；`:970` `}` | **语义核对后修正了 t9 §4 的机械映射**：t9 建议 :725-728，那是 `npt_identity_map_range` 的 e2 分支，不是本句主语 `npt_page_is_large`；且旧 451-454 在 t9 前也早已错位。本句说“三种情况都返回 0”，当前对应 `npt_page_is_large` 的 :962-970（t14 前为 :941-949）。 |
| 3032 | `npt_merge_4kb_to_2mb`（`npt_core.c:466`） | `npt_merge_4kb_to_2mb`（`npt_core.c:857`） | 同 :857 | 旧 466 注释星号 → 当前函数定义行。 |
| 4924 | 围栏内 `hv/common/npt.h:29 MmGetVirtualForPhysical is empirically…` | **未改** | `npt.h:29`: `* MmGetVirtualForPhysical is empirically unreliable on this build (selective` | `npt.h:29` 未变；围栏内引用不计入 checked（quoted），保持原文。 |
| 5297 | 表格 `g_npt_res_va[]` (npt_core.c:113) \| 219 行…233 行… \| 正确 | `g_npt_res_va[]`（旧 npt_core.c 行号 113；M4 ARCH-01a 已删除旧池，新代际栈 `g_npt_res` 见 `npt_core.c:224`） \| 219 行…233 行…（旧协议） \| 当时正确；现协议已替换 | `npt_core.c:224`: `static YGHV_NPT_RESERVE g_npt_res;` | 旧数组 `g_npt_res_va[]` 已被 ARCH-01a 删除，旧 113 现为历史注释；改为旧行号文字（不再作为可点引用）+ 当前代际栈定义 :224；scope 只同步引用与必要的“旧协议/已替换”标注，不改 9.760 历史结论。 |
| 7843 | **D `npt_core.c:194`**：refill 时 `g_npt_res_va[i] = p;` … | **D（旧协议 `npt_core.c` 行号 194；M4 ARCH-01a 已删除旧池，新 `npt_reserve_topup` 见 `npt_core.c:442-508`）**：refill 时 … | `npt_core.c:442`: `void npt_reserve_topup(void) {`；`:508`: `}`（分配写槽在 `:469-471` 等） | 旧 refill 实现已删除；保留历史教训原文，旧行号改为“旧协议…行号 194”文字，并加当前 topup 范围。该条“明确登记不修”的历史状态不改写。 |

- HANDOFF.md 仍为 8133 行；除上述行外未改其他内容（包括 7750–7900 历史记录其他部分、9.783d 等）。
- 本次**未新增 `[HIST]` 豁免**：历史性行改为“旧行号 NNN（无文件冒号数字模式）”+ 当前正确指针，因此仍受检查；`[HIST]` 计数保持 1（HANDOFF.md:7768 原有），围栏 27 处不变。

## 3. 修改过程（两次对齐）

1. **第一次修改（05:05–05:09）**：按 t9 报告 §4 的 t9 时点行号（npt_core.c:776/:836/:730/:925/:1032/:562/:941-949/:220/:421-487）与实读 EC026348… 旧树落点完成 PLAN 5 处 + HANDOFF 7 处 edit（其中 HANDOFF 的 :562 三处、:1032 等）。
2. **第一次门禁（05:09）**：`docs_check` PASS、`validate-plan` PASS，但 `source_citation_check` **FAIL**：`PLAN.md line 243 cites npt_core.c:1032 - line 1032 of npt_core.c is BLANK`。核查发现 `npt_core.c` 已在 05:06:50 被其他任务（t14，F1 修复）改为 1255 行、hash `CC5288B2…`：插入的 gen-CAS claim 代码使 1032 变空行，整体再下移 21 行（旧 t9 后 :776→:797、:836→:857、:941→:962 等）。
3. **第二次对齐（05:12）**：重新实读当前 `CC5288B2…` 树的目标行（t14 diff 仅涉 reserve give_back 认证逻辑与相关注释，函数顺序/语义目标不变，只是行号再下移），把本次写入的所有 npt 引用统一更新为当前正确目标（见 §2 最终列）。未修改源码、未回退 t14、未改检查器。
4. **最终门禁（05:13）**：三项全部 PASS（§5）。

## 4. 未改动但与本次相邻的观察（不在 t13 范围，供后续记录任务参考）

- `docs/PLAN.md:242` 同一句中的 `main.c:5876`、`main.c:581` 与 `protect.c:2253` 经抽查在当前树不是对应语义：`main.c:5876` 现为 `goto entry_failed;`；`main.c:581` 现为 `}`，`npt_split_2mb_to_4kb(&g_npt, test_pa)` 调用现位于 `main.c:583`（`yghv_r1_npt_unit_test` 内，函数在 `main.c:553`，在 `main.c:5768`/`5867` 被调用）；`protect.c:2253` 现为 `if (op == 0xF6 || op == 0xF7) {`，`yghv_protect_npt_split_4k` 定义现位于 `protect.c:2719`。这些是 `main.c`/`protect.c` 引用，漂移早于 ARCH-01a，且不在 t9 §4 的 npt_core.c/npt.h 清单与 t13 写出范围，**本次未改**；建议后续专门核对 PLAN 48/49 行的 main.c/protect.c 引用（或由记录维护另开小项）。
- `plans/architecture-improvement/reports/M4-ARCH-01a-reserve-impl.md` §1/§4、`M2` 设计文档、`M4-ARCH-01a-reserve-design.md` 中仍含 t9 时点行号/旧协议描述（报告属历史记录，不受 docs 门禁扫描）；本报告不改它们。t9 实现报告本身记录的是 EC026348…（t14 前）状态，当前源码已为 CC5288B2…，相关行号以本报告 §2 为准。
- 其它 `docs/HANDOFF.md` 里历史 `yghv_hv.cpp`/`main.c` 引用不在本次范围，未触碰。

## 5. 最终门禁输出（05:13，改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `122 citation(s) in 5 document(s); 121 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检全 PASS；两条 `[INFO]` 为既有同名歧义提示（README.md 6 处、build.bat 2 处）。 |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP）。 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22`。 |

- 引用总数 121→122：`PLAN.md:243` 新增了 merge 写回 `npt_core.c:946` 这一当前真实写点（原句只有 `:377` 一个数字），其余为等量替换；resolved 119→121（原 FAIL 的 :537 恢复为有效 :797 + 新增 :946）。
- 最终复核时源码仍为 `npt_core.c` CC5288B2…/1255 行（mtime 05:06:50）、`npt.h` E9B0F4F8…/148 行（mtime 04:47:41）。若 t14 或其他任务在 t11 前再次修改 `npt_core.c`/`npt.h` 行数，请重跑 `source_citation_check.ps1` 并按本报告 §2 语义表再次对齐。

## 6. 约束遵守

- 未改任何源码/hv 文件/bin/部署/测试/检查器；未 commit/push；未改 `.gitignore`；未执行任何设备操作。仅改 `docs/PLAN.md` 与 `docs/HANDOFF.md` 的上述行，并新增本报告。
