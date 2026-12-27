# M4 ARCH-01c（F1 修复后）docs 行号引用同步记录（t28 / records-integrator）

- 日期：2026-12-20 08:09–08:11（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；未改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t28（attempt 1，attempt_id `a5851134-5faf-4a53-840e-5f8911d8d70c`）；fi-impl 的 t27 干净构建被 `source_citation_check` 拦截，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（242/243 两行的 npt 行号及相关最小措辞）、`docs/HANDOFF.md`（2836/2838/2879/2905/3032/5297/7843 的 npt 行号）、`docs/HANDOFF_NEXT_SESSION.md`（仅 L29 的“当前源码”锚点清单）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改（仍 `0811c5c2…`）。

## 1. 当前源码实读（t27 后；以当前文件为准）

- `YuanGuardHV/hv/arch/npt_core.c`：**1986 行**，SHA-256 `74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5`，mtime 08:04:20。
- `YuanGuardHV/hv/common/npt.h`：**187 行**，SHA-256 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`，mtime 07:21:22（自 t25 起未变）。
- 改动前基线 `source_citation_check`（exit 1）：`[FAIL] HANDOFF.md line 5297 cites npt_core.c:249 - line 249 of npt_core.c is BLANK`；`[FAIL] PLAN.md line 243 cites npt_core.c:1315 - line 1315 of npt_core.c is BLANK`（共 123 citations / 120 resolved）。
- 当前关键位置（实读）：`g_npt_res:250`（:249 为空行）、`npt_split_2mb_to_4kb:1167`、`npt_merge_4kb_to_2mb:1268`、`npt_identity_map_range` 大页写 `:1072`、`desired_large:1350`、merge PDE 64 位值 CAS `:1361-1362`（:1351 空行，:1352-1359 为 reader_epoch 检查）、`npt_page_is_large:1545-1553`、`npt_set_page_perm:1674`（large 分支 :1685 读 pdeval、:1686 large 判定、:1690 CAS 成功 :1691 返回）、9.381b 注释 `:866`（`npt_get_pt_ref:931`、兼容包装 `npt_get_pt:982`）、`npt_reserve_topup:471-539`；`npt.h:51`（`NPT_PT_REG_CAP 256`）与 `npt.h:29` 未漂移。

## 2. 改动清单（旧 → 新，当前行实读）

### 2.1 `docs/PLAN.md`（仍 588 行；242/243 共 5 处数字，`npt.h:51` 未改）

| 行 | 旧引用 | 新引用 | 当前目标行实读（`74E30E3E…`） |
|---|---|---|---|
| 242 | `main.c:581` 经 `npt_core.c:1133` 的 `npt_split_2mb_to_4kb` | `main.c:581` 经 `npt_core.c:1167` 的 `npt_split_2mb_to_4kb` | `:1167`: `int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){` |
| 242 | `pt_reg` 只有 256 槽（`npt.h:51`） | **未改** | `npt.h:51`: `#define NPT_PT_REG_CAP 256` |
| 243 | `npt_merge_4kb_to_2mb`（`npt_core.c:1233`） | `npt_merge_4kb_to_2mb`（`npt_core.c:1268`） | `:1268`: `int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {` |
| 243 | （现 `npt_core.c:1046`；9.742 落地后 merge 也在 `npt_core.c:1315-1327` 写回：`:1315` 算 `desired_large`，`:1326-1327` 完整 64 位值 CAS） | （现 `npt_core.c:1072`；9.742 落地后 merge 也在 `npt_core.c:1350-1362` 写回：`:1350` 算 `desired_large`，`:1361-1362` 完整 64 位值 CAS） | `:1072`: `e2[p1].all=pa\|NPT_LARGE_PAGE_FLAGS;`；`:1350`: `desired_large = (base & 0x000FFFFFFFE00000ULL) \| refFlags \| NPT_LARGE_PAGE_FLAGS;`；`:1361-1362`: `if (InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, (LONG64)desired_large, (LONG64)pde0) != (LONG64)pde0) {` |
| 243 | （`npt_set_page_perm`，现 `npt_core.c:1642`：`large_page` 时对 PDE 完整 64 位值做 CAS 改权限位（`:1653-1660`），作用整 2MB） | （`npt_set_page_perm`，现 `npt_core.c:1674`：`large_page` 时对 PDE 完整 64 位值做 CAS 改权限位（`:1685-1690`），作用整 2MB） | `:1674`: `int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){`；`:1685` 读 `pdeval`、`:1686` `if(pdeval & YGHV_NPT_LARGE_BIT)`、`:1689-1690` 计算 `nv` 并做完整 64 位值 CAS、`:1691` 成功返回 SUCCESS |

### 2.2 `docs/HANDOFF.md`（仍 8137 行；7 行共 7 处数字）

| 行 | 旧引用 | 新引用 | 当前目标行实读 |
|---|---|---|---|
| 2836 | 现行 9.381b 注释见 `npt_core.c:840` | `npt_core.c:866` | `:866`: ` * 9.381b: NO MmGetVirtualForPhysical FALLBACK.`（现位于 `npt_get_pt_ref:931` 注释内；兼容包装 `npt_get_pt:982`） |
| 2838 | `npt_core.c:840` 明写 `9.381b: NO …` | `npt_core.c:866` | 同上 |
| 2879 | 表格 现行 9.381b 注释见 `npt_core.c:840` | `npt_core.c:866` | 同上 |
| 2905 | （`npt_core.c:1519-1527`） | （`npt_core.c:1545-1553`） | `:1545`: `int npt_page_is_large(npt_mgr_t*m,uint64_t g){`；`:1549`/`:1551` `return 0`；`:1552` `return pd[p1].large_page?1:0;`；`:1553` `}` |
| 3032 | `npt_merge_4kb_to_2mb`（`npt_core.c:1233`） | `npt_core.c:1268` | 同 PLAN :1268 |
| 4924 | 围栏内 `hv/common/npt.h:29 MmGetVirtualForPhysical is empirically…` | **未改** | `npt.h:29` 仍为 ` * MmGetVirtualForPhysical is empirically unreliable on this build (selective` |
| 5297 | 新代际栈 `g_npt_res` 见 `npt_core.c:249` | `npt_core.c:250` | `:250`: `static YGHV_NPT_RESERVE g_npt_res;`（:249 为空行） |
| 7843 | 新 `npt_reserve_topup` 见 `npt_core.c:470-538` | `npt_core.c:471-539` | `:471`: `void npt_reserve_topup(void) {`；`:539`: `}`（`npt_reserve_busy_skip_count` 在 :541） |

### 2.3 `docs/HANDOFF_NEXT_SESSION.md`（仍 100 行；仅 L29 锚点清单更新）

- L29 踩坑 2 的“当前源码”锚点清单原为 t25 的 ARCH-01c（`5C5F5B78…`/1954 行）行号；更新为 **ARCH-01c F1 修复（t27）后 t28 同步（`npt_core.c` `74E30E3E…`/1986 行）**：`npt_split_2mb_to_4kb:1167`、`npt_merge_4kb_to_2mb:1268`、建表写 `:1072`、merge `desired_large`/PDE CAS `:1350-1362`、`npt_set_page_perm:1674`（large 分支 `:1685-1690`）、9.381b 注释 `:866`、`npt_get_pt_ref:931`/包装 `npt_get_pt:982`、`npt_page_is_large:1545-1553`、`g_npt_res:250`、`npt_reserve_topup:471-539`；`npt.h:51/:29` 未漂移；指向本报告 §2。L34 已是历史说明（无现锚点），未动。完整 NEXT 重写仍待 t26/收口记录任务。

## 3. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |

- 两处空行 FAIL 已消除（`HANDOFF.md:5297 → :250`、`PLAN.md:243 → :1350`）；无新增引用、未新增 `[HIST]`，计数与改动前相同（123/122/1/27）。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `865284D3C6F6104D6303F7E57B44C5159382170A971BDB2F7E56D6129C93BE18`，mtime 08:10:16；`docs/HANDOFF.md` 8137 行，SHA-256 `62BAAFADC635CAECC0CD7E78F35991567A87BEC3D64993189E282368C0643527`，mtime 08:10:16；`docs/HANDOFF_NEXT_SESSION.md` 100 行，SHA-256 `DAF66FED93A8E0DC2EFE0F16D4E9838AE0B0C9A0AB2310DE95BA83ADAF0A2FD2`，mtime 08:10:16。
- 未触碰：`YuanGuardHV/hv/arch/npt_core.c`（`74E30E3E…`/1986 行）、`npt.h`（`EBECD426…`/187 行）、`bin/yuanguard_hv.sys`（`877395DE…`/329,088）、`C:/yghv_pa.sys`（`0811C5C2…`/324,480）、`docs/HANDOFF.md` image-hash 行（仍 `0811c5c2…`）、检查器、`schema/records.txt`、`README.md`、`.gitignore`。t28 未执行设备操作、未 commit/push。

## 4. 给 fi-impl 的构建放行说明

- `source_citation_check.ps1` 现 exit 0；`docs_check`/`validate-plan` PASS。t27 干净默认重建可立即重跑（构建前不再被 docs 引用拦截）。源码未改；若构建前 `npt_core.c` 行数再有变动，请通知 records 再次同步。

## 5. 范围外备注

- `plans/architecture-improvement/README.md`（ARCH-01 锚点、M4 记录）与 `schema/records.txt`（ARCH-01 证据）仍为 ARCH-01b/01c 早期状态，需在 t26/最终收口任务统一更新为 ARCH-01c 实现、复审与实机结果。历史报告内旧行号按历史保留。
