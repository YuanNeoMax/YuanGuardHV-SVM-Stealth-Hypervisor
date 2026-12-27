# M4 ARCH-02a（t39 追加）main.c 5928/5978 引用再同步记录（t41 / records-integrator）

- 日期：2026-12-20 11:34–11:37（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t41（attempt 1，attempt_id `a8902daf-3a77-4b2b-834d-80faea8e55c2`）；t39 首次干净链接发现 main.c 仍调用已回退 guard.c 中不存在的 `yghv_guard_pa_init`，fi-impl 删除该 t30 4 行块（main.c **6344→6340 行**，−4 位于 ~5880），t40 刚同步的 main.c:5932/5982 变成非空但语义错位，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（L242、L244 的 main.c 数字各 1 处）、`docs/HANDOFF.md`（L2846、L6716 的 main.c 数字各 1 处）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`。

## 1. 当前源码实读（t39 删 4 行后；t41 只读复核）

- `YuanGuardHV/hv/main.c`：**6340 行**，SHA-256 `A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477`，mtime 11:32:53（相对 t40 的 6344 行 −4，删除位于 ~5880 的 t30 `yghv_guard_pa_init` 调用块；该调用在已回退的 guard.c 中不存在）。
- 其余源码与 t40 相同（未再变）：protect.c `C45994F4…`/3028、yghv_hv.cpp `2C069A6E…`/9437、yghv_guard.c `C8F449AC…`/1848、npt_core.c `6C06215C…`/1985、npt.h `EBECD426…`/187、mem_island.c `891C0C96…`/475、mem_island.h `CBB349FF…`/106。
- `source_citation_check` 改动前状态（exit 0）：`128 citations / 127 resolved / 1 [HIST] / 28 fenced`——由于旧的 `main.c:5932`/`5982` 在新文件中仍是非空行，检查器**不会**报错，但内容已错位（属语义漂移，必须人工核对）。

## 2. 错位确认与写入（当前 main.c 目标行实读）

| 文档位置 | 旧（t40 值，实际指向） | 新（正确目标，当前实读） |
|---|---|---|
| `docs/PLAN.md:242` | `main.c:5932` → 实为 5932 `LOG_ERROR("bare-metal smoke: control device init failed 0x%x", sv);`（错位：该行不是原引用的 `goto entry_failed;`） | **`main.c:5928`** → 5928 `goto entry_failed;`（5926 `if (sv) {`、5927 `LOG_ERROR("bare-metal smoke: non-resident tests failed 0x%x", sv);`、5928 `goto entry_failed;`、5929 `}`；5928 与 t33/t36/t40 所引的 `goto entry_failed;` 逐字相同，是 bare-metal non-resident 测试失败早退点） |
| `docs/HANDOFF.md:2846` | `main.c:5932`（同上错位） | **`main.c:5928`** → `goto entry_failed;`（同 5928） |
| `docs/PLAN.md:244` | `main.c:5982` → 实为 5982 `yghv_trace("hv coexist dispatch");`（错位：不是 `LOG_ERROR…`） | **`main.c:5978`** → 5978 `LOG_ERROR("hv: control device init failed 0x%x", sv);`（5976 `sv = yghv_control_device_init(d);`、5977 `if (sv) {`、5978 LOG_ERROR、5979 `goto entry_failed;`、5980 `}`、5981 `g_entry_ledger.dev_inited = TRUE;`、5982 trace；5978 与旧 5970 逐字相同） |
| `docs/HANDOFF.md:6716` | `main.c:5982`（同上错位） | **`main.c:5978`** → `LOG_ERROR("hv: control device init failed 0x%x", sv);`（同 5978） |

- 其它 main.c 引用核对（全部当前实读）：`main.c:584` `st = npt_split_2mb_to_4kb(&g_npt, test_pa);`、`main.c:582` `}`、`main.c:679` `if (!v || !g_osGuest.tlb_hygiene)`、`main.c:734`、`main.c:4891`、`main.c:5451`、`main.c:5476`、`main.c:5039`、`main.c:5578/5589/5688`（fenced 示意，t36 值）均 `<5879` 不受本次 −4 影响、未改；`HANDOFF.md:6710` 的 `[HIST]` 历史检查器输出 `main.c:5577` 未改。改后全量扫描：PLAN main.c 引用 = 5928, 582（L242）、679, 5476, 5978（L244）；HANDOFF = 734（L1399）、679（L2825）、5578/5589/5688（L2828–2830 fenced）、5928,584（L2846）、4891（L3227）、5578（L3784 fenced）、5451（L5515）、5577（L6710 HIST）、5476（L6715）、5978（L6716）、5039（L7669）；`HANDOFF_NEXT_SESSION.md` 无 main.c 引用（未改）。

## 3. 最终门禁（改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |

- 本次为等量数字修正（4 处），引用计数保持 `128/127`、`[HIST]` 1、fenced 28 不变，无新增/删除引用。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `0ACC25CFEE8C29C70B54E069E2E84FC0D09D6AF83BFD3FE97E4FF5A8BF3A754`，mtime 11:34:45；`docs/HANDOFF.md` 8139 行，SHA-256 `A1F88EAEAC66C27C0B0512125EBB2D9524DDEA2A3B563A2821AA4AFBEC6764C6`，mtime 11:34:45；`docs/HANDOFF_NEXT_SESSION.md` 未改 `EC4E2D9C…`（97 行）。
- 源码/产物（t41 只读，未改）：main.c `A607EA3B…`/6340（11:32:53）、mem_island.c `891C0C96…`/475、protect.c `C45994F4…`/3028、yghv_hv.cpp `2C069A6E…`/9437、npt_core.c `6C06215C…`/1985；`C:/yghv_pa.sys` 仍 `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`/329,088（mtime 08:28:11，上一版回退态），`yghvpa` STOPPED；`docs/HANDOFF.md` image-hash 行仍 `1e270791…`（未改）。
- 只读观察（fi-impl 的干净构建进行中）：t41 第一次复核（11:34:52 左右）时 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` 不存在（bin 目录 11:32:39 仅剩 obj/map 空文件等构建中间物，manifest 仍为 11:21:50 的旧版）；t41 未触碰 bin/源/部署，任何构建/部署状态以 fi-impl 的 t39 报告与 captain 最终署名为准。

## 4. 备注

- t39 的 `main.c` 曾删除 t30 的 `yghv_guard_pa_init` 调用（因 guard.c 已回退到 ARCH-01c backup 无此函数），使 main.c 6344→6340；t40 写入的 `main.c:5932/5982` 是基于未删 4 行时的坐标，故再 −4 为 `5928/5978`。
- t34 仍未收口（实机通过前 records/README/NEXT 保持 ARCH-01c 态）；后续当实机通过并写 device 报告后再重派 t34；不得因 docs 同步而写 `device-current`。
