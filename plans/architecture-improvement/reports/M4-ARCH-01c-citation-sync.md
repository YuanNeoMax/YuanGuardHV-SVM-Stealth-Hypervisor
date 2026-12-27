# M4 ARCH-01c 文档行号引用同步记录（t25 attempt 2 / records-integrator）

- 日期：2026-12-20 07:47–07:51（本地，Asia/Shanghai）
- 角色：records-integrator（记录维护；未改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t25（attempt 2，attempt_id `3faabea2-71e0-4b65-9764-e23e082334c6`）
- 前置：attempt 1 因 t22 尚未实现（无漂移）而失败并报告；重派时 t22 已完成（ARCH-01c 实现，报告 `reports/M4-ARCH-01c-retire-impl.md` §4.1 漂移清单）。
- 写出范围：`docs/PLAN.md`（242/243 两行中的 npt 引用数字及相关最小措辞）、`docs/HANDOFF.md`（2836/2838/2879/2905/3032/5297/7843 的 npt 引用数字）、`docs/HANDOFF_NEXT_SESSION.md`（仅原 t19 版本中已过时的两处 npt 行号说明/引用，最小更新；避免其自称的“当前”锚点与 README 无关）、本报告。
- 结论：**source_citation_check PASS（exit 0）**、**docs_check PASS（exit 0，无 SKIP）**、**validate-plan PASS records=22（exit 0）**。

## 1. 当前事实（t25 只读核对）

- 源码（t22 后）：`YuanGuardHV/hv/arch/npt_core.c` **1954 行**，SHA-256 `5C5F5B781F8FE35F943DB0AB96F6DEA7F59AE0B8D020EB3A8A54868230F6A4C0`，mtime 07:35:52；`YuanGuardHV/hv/common/npt.h` **187 行**，SHA-256 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`，mtime 07:21:22。
- 构建产物：`YuanGuardHV/bin/yuanguard_hv.sys` = `877395DEA3A72A69938D3D4E4951F942C4D165CFFE518D2F50274540FDEE0481`，329,088 字节（t22 默认构建候选，mtime 07:39:59，未部署）。
- 已部署 `C:\yghv_pa.sys` 仍为 ARCH-01b 的 `0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`/324,480，mtime 06:47:24；`yghvpa` STOPPED。`docs/HANDOFF.md` image-hash 行仍为 `0811c5c2…`（captain 指示**不要改成 877395DE**；t25 未改该行，也未改部署口径块）。
- 基线门禁（改动前，已 PASS 但仅判非空）：validate-plan `PASS records=22`；docs_check PASS 无 SKIP；source_citation_check `124 citations/123 resolved/1 [HIST]/27 fenced` PASS。漂移为语义层面（ARCH-01c 把 `npt_core.c` 1549→1954 行），详见 `M4-ARCH-01c-retire-impl.md` §4.1。
- 当前 `npt_core.c` 关键位置（实读）：`npt_split_2mb_to_4kb:1133`、`npt_merge_4kb_to_2mb:1233`、identity map 大页写 `:1046`、`desired_large:1315` + PDE 64 位值 CAS `:1326-1327`、`npt_page_is_large:1519-1527`、`npt_set_page_perm:1642`（large 分支 `:1653-1660` 完整 64 位值 CAS）、9.381b 注释 `:840`（`npt_get_pt_ref:905`、兼容包装 `npt_get_pt:956`）、`g_npt_res:249`、`npt_reserve_topup:470-538`；`npt.h:51`（`NPT_PT_REG_CAP 256`）与 `npt.h:29`（MmGetVirtualForPhysical 说明）未漂移。

## 2. 改动清单（旧 → 新，及当前目标行实读）

### 2.1 `docs/PLAN.md`（仍 588 行；242/243 两行共 5 处数字替换，`npt.h:51` 未动）

| 行 | 旧引用 | 新引用 | 当前目标行实读（SHA-256 `5C5F5B78…`） | 说明 |
|---|---|---|---|---|
| 242 | `main.c:581` 经 `npt_core.c:1013` 的 `npt_split_2mb_to_4kb` | `npt_core.c:1133` 的 `npt_split_2mb_to_4kb` | `:1133`: `int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){` | 新定义行；保留符号。 |
| 242 | `pt_reg` 只有 256 槽（`npt.h:51`） | **未改** | `npt.h:51`: `#define NPT_PT_REG_CAP 256` | 未漂移（新增 `YGHV_NPT_READER_SLOTS` 在 :52，不影响本引用）。 |
| 243 | `npt_merge_4kb_to_2mb`（`npt_core.c:1088`） | `npt_core.c:1233` | `:1233`: `int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {` | 新定义行。 |
| 243 | （现 `npt_core.c:926`；9.742 落地后 merge 也在 `npt_core.c:1190-1191` 写回） | （现 `npt_core.c:1046`；9.742 落地后 merge 也在 `npt_core.c:1315-1327` 写回：`:1315` 算 `desired_large`，`:1326-1327` 完整 64 位值 CAS） | `:1046`: `e2[p1].all=pa\|NPT_LARGE_PAGE_FLAGS;`；`:1315`: `desired_large = (base & 0x000FFFFFFFE00000ULL) \| refFlags \| NPT_LARGE_PAGE_FLAGS;`；`:1326-1327`: `if (InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, (LONG64)desired_large, (LONG64)pde0) != (LONG64)pde0) {` | 建表写新行 :1046；merge 现在不是紧邻的 :1315-1316 两行（:1316 为空行，随后 reader_epoch 检查），CAS 实际在 :1326-1327，故范围按实读写为 :1315-1327 并标注精确 CAS 行。 |
| 243 | （`npt_set_page_perm`，现 `npt_core.c:1330`：`large_page` 时直接改 PDE，作用整 2MB） | （`npt_set_page_perm`，现 `npt_core.c:1642`：`large_page` 时对 PDE 完整 64 位值做 CAS 改权限位（`:1653-1660`），作用整 2MB） | `:1642`: `int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){`；`:1653` 读 `pdeval`；`:1658-1659` 完整 64 位值 CAS 成功后返回 SUCCESS | 行号更新；**措辞同步**：ARCH-01c 已将 large 分支从“直接改 PDE”改为以 PDE 完整 64 位值 CAS 改权限位（:1655-1660），旧措辞“直接改”不再准确。 |

### 2.2 `docs/HANDOFF.md`（仍 8137 行；7 行共 7 处数字替换）

| 行 | 旧引用 | 新引用 | 当前目标行实读 | 说明 |
|---|---|---|---|---|
| 2836 | 现行 9.381b 注释见 `npt_core.c:783` | `npt_core.c:840` | `:840`: ` * 9.381b: NO MmGetVirtualForPhysical FALLBACK.` | 注释现位于 `npt_get_pt_ref` 注释内（函数 :905）；`npt_get_pt` 兼容包装定义 :956。保留“旧行号 302”历史措辞。 |
| 2838 | `npt_core.c:783` 明写 `9.381b: NO …` | `npt_core.c:840` | 同上 | 同上。 |
| 2879 | 表格 现行 9.381b 注释见 `npt_core.c:783` | `npt_core.c:840` | 同上 | 同上。 |
| 2905 | （`npt_core.c:1229-1237`） | （`npt_core.c:1519-1527`） | `:1519`: `int npt_page_is_large(npt_mgr_t*m,uint64_t g){`；`:1523` `return 0`（mgr 无效）；`:1525` `return 0`（页表缺失）；`:1526` `return pd[p1].large_page?1:0;`；`:1527` `}` | 本句主语 `npt_page_is_large`，当前函数体 :1519-1527（三种情况返回 0 的语义不变）。 |
| 3032 | `npt_merge_4kb_to_2mb`（`npt_core.c:1088`） | `npt_core.c:1233` | 同 PLAN :1233 | 新定义行。 |
| 4924 | 围栏内 `hv/common/npt.h:29 MmGetVirtualForPhysical is empirically…` | **未改** | `npt.h:29`: ` * MmGetVirtualForPhysical is empirically unreliable on this build (selective` | 未漂移，围栏内引文保留。 |
| 5297 | 新代际栈 `g_npt_res` 见 `npt_core.c:233` | `npt_core.c:249` | `:249`: `static YGHV_NPT_RESERVE g_npt_res;` | 新定义行。 |
| 7843 | 新 `npt_reserve_topup` 见 `npt_core.c:454-522` | `npt_core.c:470-538` | `:470`: `void npt_reserve_topup(void) {`；`:538`: `}`（`npt_reserve_busy_skip_count` 在 :540） | 新函数体范围；旧协议历史说明保留。 |

### 2.3 `docs/HANDOFF_NEXT_SESSION.md`（仍 100 行；仅两处过时说明最小更新）

- 该文件是 t19 生成的 ARCH-01b 同步版，尚未在本轮被 README/records 更新任务重写；其中两处 `npt_core.c` 引用在 ARCH-01c 后已陈旧：
  - 踩坑 2（L29）原写“ARCH-01b 后 t20 已把 … 同步到当前源码（npt_core.c 2BB57E0E…/1549 行）：…”的锚点清单 → 改为“**ARCH-01c 后 t25 已把 … 同步到当前源码（npt_core.c 5C5F5B78…/1954 行）**”并列当前行号（`:1133/:1233/:1046/:1315-1327/:1642/:840/:905/:956/:1519-1527/:249/:470-538`）；`npt.h:51/:29` 未漂移；指向 `reports/M4-ARCH-01c-citation-sync.md` §2。
  - 踩坑 7（L34）原称“ARCH-01c 残留未解决… merge 直接 MmFree（`npt_core.c:1215`）…”是 ARCH-01b 时点基线 → 标注为“[ARCH-01b 时点，已被 ARCH-01c 实现取代] 当时的残留基线（保留为历史）”，去掉过时的 `:1215` 现行锚点，注明现行状态见 ARCH-01c 代码/复审/门禁报告。避免本文件与 README/记录口径矛盾；完整的 NEXT 重写留待 t26（实机后收口）进行。
- 说明：t25 任务只点名 `docs/PLAN.md`、`docs/HANDOFF.md` 等；NEXT 属 docs 门禁扫描对象，若不处理其 `npt_core.c:1215` 会成为新的“非空但语义错位”引用（且与同时期 README 内容冲突）。此处为最小勘误，不改其它内容。更新后 NEXT 不再含 `npt_core.c` 数值引用（仅 `npt.h:51`）。

## 3. 范围外观察（未改）

- `plans/architecture-improvement/README.md`（t19 的 ARCH-01b 状态、§1.2 ARCH-01 链接锚点 `#L104/#L269/#L340/#L609/#L1013/#L1088`、M4 执行记录中的 01b 行号/哈希）与 `schema/records.txt`（ARCH-01 仍为 01b 证据）尚未更新到 ARCH-01c 实现/设备层；属 t26 收口任务范围，t25 未改。
- `m2/ARCH-01-npt-ownership.md` 已有 t12 历史基线横幅；历史报告（M4-ARCH-01a/01b-*.md、M4-ARCH-01c-retire-impl.md 等）内旧行号按历史记录保留，不逐一改写。
- `docs/HANDOFF.md` 部署口径块（t19 写的 06:48 ARCH-01b）仍描述已部署 0811C5C2…，与当前真实部署一致（候选 877395DE…尚未部署）；t25 未改 image-hash 行与部署口径块。

## 4. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条 `[INFO]` 既有同名歧义提示（README.md 6 处、build.bat 2 处）非失败 |

- 引用计数相对 t19 末态（124/123/1/27）为 total −1、resolved −1、`[HIST]` 与 fenced 不变：NEXT 踩坑 7 移除了过时的 `npt_core.c:1215` 现行引用（改为“旧版行号”文字），无新增引用；PLAN/HANDOFF 为等量替换。无漂移 FAIL。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `57D4344AA5BA52F96CF6DA75D73324D123D6902757D0A922A74A5651DD1BC77B`，mtime 07:49:06；`docs/HANDOFF.md` 8137 行，SHA-256 `0568858A59D3EF68CF6E1760B93004B3D5F32919CF0E013258DDA6CAF4AD3E50`，mtime 07:49:06；`docs/HANDOFF_NEXT_SESSION.md` 100 行，SHA-256 `85D81091533672122395AB7CF70B8225486B261B2C23EA6310CADE26644A4B1D`，mtime 07:50:32。
- 源码/产物未变：`npt_core.c` `5C5F5B78…`/1954 行（mtime 07:35:52）、`npt.h` `EBECD426…`/187 行（07:21:22）、候选 `bin` `877395DE…`/329,088（07:39:59）、已部署 `C:/yghv_pa.sys` `0811C5C2…`/324,480（06:47:24）；`yghvpa` STOPPED。t25 未执行设备操作、未改源码/检查器/bin/部署、未 commit/push、未改 `.gitignore`。

## 5. 备注与后续

- t24 干净门禁可在本同步之后复跑；若 t22/t24 后续再改 `npt_core.c`/`npt.h` 行数，请重跑 `source_citation_check.ps1` 并对照本报告 §2 语义表复核（当前 ARCH-01b→01c 映射：`:1013→:1133`、`:1088→:1233`、`:926→:1046`、`:1190-1191→:1315-1327`、`:1330→:1642`（CAS 语义）、`:783→:840`、`:1229-1237→:1519-1527`、`:233→:249`、`:454-522→:470-538`；`npt.h:51/:29` 未变）。
- 历史报告/设计文档中旧行号仅对应各自时点，不作为现行引用。
