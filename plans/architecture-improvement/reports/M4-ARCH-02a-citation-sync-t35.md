# M4 ARCH-02a 崩溃修复（t35）main.c 行号引用同步记录（t36 / records-integrator）

- 日期：2026-12-20 10:51–10:56（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t36（attempt 1，attempt_id `da67ed16-7e6e-4024-bee7-ea1baa7b481a`）；fi-impl 的 t35 干净默认构建被 `source_citation_check` 拦截，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（L242、L244 的 main.c 行号）、`docs/HANDOFF.md`（12 行 main.c 行号，其中 4 行为 fenced 代码块示意/历史转录行，见 §2）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`。

## 1. 当前源码实读（t35 后，以当前文件为准）

- `YuanGuardHV/hv/main.c`：**6332 行**，SHA-256 `206363AFF7EDCA2468C3093D71C7D964947E13EC19E1A6D0AB45FF37A5654D4D`，mtime 10:49:52（t35：在 line 19 插入 `#include "common/mem_island.h"` 1 行；在旧 5785–5787 的 `yghv_ctx_dm_init` 探测处改为带 PASSIVE trace 的 19 行 `new 5786–5804`，净 +16；合计 +17：6315→6332）。
- 漂移规律：新第 19 行之后、直到旧 5785 之前的所有旧行号一律 **+1**；旧 5786 及之后（对应新 5805 起）一律 **+17**。核对方式：对 `work/m4-arch02a/backup/main.c.t35pre.bak`（6315 行，t30/t33 时点、已含 t30 改动后的备份）与当前 main.c 做 SequenceMatcher 行映射，并逐条确认旧/新行去除首尾空白后文本一致（所有涉及行）。
- 其它 t30 相关源码未被 t35 改动：npt_core.c 1985 行 `6C06215C…`、yghv_hv.cpp 9452 行 `2FF21F79…`、protect.c 3023 行 `44DDF511…`、yghv_guard.c 1861 行 `008369CE…`、npt.h 187 行 `EBECD426…`（均与 t30/t33 时一致，docs 引用无需再动）。`mem/mem_island.c` t35 已 463 行 `AE57BCF7D516F643D26D60E9433BA2E5F9BE23324052F061B9D9DEAA3FE5C022`（mtime 10:51:45；docs 中无 `mem_island.c/.h:NNN` 形式引用，本次无影响；`mem_island.h` 102 行 `084211D3…` 未变）。
- 改动前基线 `source_citation_check`（exit 1）：`128 citations / 126 resolved / 1 [HIST] / 28 fenced`，唯一拦截 `[FAIL] HANDOFF.md line 2846 cites main.c:583 - line 583 of main.c is BLANK`（新 584 是 `st = npt_split_2mb_to_4kb(&g_npt, test_pa);`）。由于多数旧引用还落在非空但错位的行上，检查器只报 1 处，本任务按全量映射全部校正。

## 2. 改动清单（旧 → 新；新行实读文本）

### 2.1 `docs/PLAN.md`（仍 588 行；2 行 5 处数字）

| PLAN 行 | 旧引用 → 新引用 | 新行实读（main.c `206363AF…`） |
|---|---|---|
| 242 | `main.c:5903` → `main.c:5920`；`main.c:581` → `main.c:582` | 5920 `goto entry_failed;`（旧 5903 同；在 5890 `#if YGHV_BAREMETAL_NO_RESIDENT` 的 non-resident 测试失败早退块内）；582 `}`（旧 581 同；`yghv_r1_npt_unit_test` 返回 END 后的闭合，583 空行、584 为 `st = npt_split_2mb_to_4kb(&g_npt, test_pa);`）。“`main.c:582` 经 `npt_core.c:1166` 的 `npt_split_2mb_to_4kb`、hook 路径 `protect.c:2256`” 三处其它引用不变 |
| 244 | `main.c:678` → `main.c:679`；`main.c:5475` → `main.c:5476`；`main.c:5953` → `main.c:5970` | 679 `if (!v || !g_osGuest.tlb_hygiene)`；5476 `{`；5970 `LOG_ERROR("hv: control device init failed 0x%x", sv);`（各与旧 678/5475/5953 逐字一致）。`yghv_hv.cpp:6731`、`protect.c:406-409`、`npt.h:51` 等未变 |

### 2.2 `docs/HANDOFF.md`（仍 8139 行；12 行 13 处数字替换，其中 L2828–2830 三行在 fenced 代码块内、L3784 在 fenced 代码块内）

| HANDOFF 行 | 旧 → 新 | 新行实读 / 性质 |
|---|---|---|
| 1399 | `main.c:733` → `main.c:734` | 新 734 `diagnosable (e.g. triple-fault / NPF) rather than a hard lock?  gated by`（旧 733 同文本）；live 表格行 |
| 2825 | `main.c:678` → `main.c:679` | `if (!v || !g_osGuest.tlb_hygiene)`；live 正文 |
| 2828 | `main.c:5577` → `main.c:5578` | fenced 代码行 `main.c:5577  #if YGHV_BAREMETAL_STEP >= 1 && YGHV_BAREMETAL_STEP != 206   <- 206 排除`（行内展示用行号，非检查器 file:line 语法）；按 fi-impl 建议同步为 5578；新 5578 实为 `yghv_init_auth_cookie();`——该块行内数字原本就只是示意（映射核对为与旧 5577 同文本的锚点行），本次只随漂移 +1 |
| 2829 | `main.c:5588` → `main.c:5589` | fenced 代码行；旧/新映射行文本均为 `*`（同样为历史示意，+1 同步） |
| 2830 | `main.c:5687` → `main.c:5688` | fenced 代码行；旧/新映射行文本均为 `* is created once, early, and never released.`（示意，+1 同步） |
| 2846 | `main.c:5903` → `main.c:5920`；`main.c:583` → `main.c:584` | live 表格行：5920 `goto entry_failed;`；584 `st = npt_split_2mb_to_4kb(&g_npt, test_pa);`（旧 583→新 584 是本次唯一被检查器拦截的空行 FAIL；`protect.c:2428` 未变） |
| 3227 | `main.c:4890` → `main.c:4891` | `*   hv vmmcall at unload      -> whether the VMMCALL bit ever fired`（旧 4890 同）；live。该行还有裸号 `5892`（见 §4 备注，未改） |
| 3784 | `main.c:5577` → `main.c:5578` | fenced 代码示例行 `#if YGHV_BAREMETAL_STEP >= 1 && YGHV_BAREMETAL_STEP != 206      // main.c:5577`；fi-impl 建议的 fenced 同步，非阻断但一并做了 |
| 5515 | `main.c:5450` → `main.c:5451` | `* still owned (not confirmed terminated), do NOT free protect/NPT/VPD/`（旧 5450 同）；live |
| 6715 | `main.c:5475` → `main.c:5476` | `main.c:5476（206 && !COEXIST，使 core+1 在 206-B 下不编译）和`；live |
| 6716 | `main.c:5953` → `main.c:5970` | `main.c:5970（206-B 的 YghvHvEntry 失败早退 goto entry_failed）。已按当前行号更新。`；live |
| 7669 | `main.c:5038` → `main.c:5039` | live 表格行 `| \`main.c:5039\` | \`frame_release_all()\` 有声明无调用者，卸载残留最多 2MB | 接到 \`bp_unload\` 旁边 |`；新 5039 为 `/*`（旧 5038 同） |

### 2.3 未改的 main.c 引用与 `docs/HANDOFF_NEXT_SESSION.md`

- `HANDOFF.md:6710` 的 `[FAIL] PLAN.md line 97 cites main.c:5577 …` 是历史检查器输出引用，**故意保留 5577 不改**（该条也是 `[HIST]` 行；检查器计入 `[HIST]` 1 条）。
- `HANDOFF_NEXT_SESSION.md` 未改（t26 旧版）：全量扫描确认其中 **0 处** `main.c:NNN` 引用（也无 mem_island 引用），无 t36 相关漂移；整篇仍待 t34 实际实机通过后重写。
- 复扫：`PLAN.md` main.c 引用共 5 处（L242 两处、L244 三处）全部更新；`HANDOFF.md` 共 14 处，除历史输出 L6710 外 13 处全部更新（12 行）。未改任何非 main.c 引用。

## 3. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |

- 改动前 cite 为 `128/126 + 1 FAIL`；改动后 `128/127`，无新增/删除引用，fenced 28 与 `[HIST]` 1 均不变，无漂移 FAIL。
- 改后文件：`docs/PLAN.md` 588 行（ReadAllLines），SHA-256 `3DD51A4F8E507FC5D1A1E51B0DE8556B9BBB92CFE7743CE77C1EB7EF5B6BE431`，mtime 10:54:07，无 BOM/LF；`docs/HANDOFF.md` 8139 行，SHA-256 `56DEF131A226A203491BEB9C426161384E96B4CA681DBC3DE8F05F7CCC685E4E`，mtime 10:54:07，无 BOM/LF；`docs/HANDOFF_NEXT_SESSION.md` 未改 `EC4E2D9C…CDB55`（97 行）。
- 源码/产物（t36 只读，未改）：main.c `206363AF…`/6332（10:49:52）、mem_island.c `AE57BCF7…`/463（10:51:45）、npt_core.c `6C06215C…`/1985、npt.h `EBECD426…`/187、yghv_hv.cpp `2FF21F79…`/9452、protect.c `44DDF511…`/3023、yghv_guard.c `008369CE…`/1861；`docs/HANDOFF.md` image-hash 行仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`（未改）。
- 部署态保持上一版（t35 修复候选尚未部署）：`YuanGuardHV/bin/yuanguard_hv.sys` == `C:/yghv_pa.sys` == `1E270791…`/329,088（mtime 08:28:11，ARCH-01c）；`bin/artifact_manifest.json` `generated_at=2026-12-20 10:22:01 +08:00`（image=deployed=`1E270791…`/329,088，`D9D56C94…`）；`yghvpa` STATE : 1 STOPPED。未 commit/push、未执行设备操作。

## 4. 备注与给后续（t35/实机/收口）

- **HANDOFF L3227 裸号 `5892`**：该句 `main.c:4891（正常卸载路径）和 5892（初始化失败路径）都调这个清理函数` 中的 `5892` 是未带 `main.c:` 前缀的裸行号（检查器不管、非 file:line 语法）。按当前 main.c：`yghv_protect_cleanup()` 调用在看到的新文件行号有 4985、5475 等；旧 5892 在新文件是 `only non-resident paths (r1 NPT API, hook boundary, hook install/remove)`（旧的 `#if YGHV_BAREMETAL_NO_RESIDENT` 注释续行）——说明这个裸号/论断在 t30 之前就已陈旧，不是本次漂移。本次只同步 file:line 数字，未改该历史叙述；t34 收口时若引用该节应避免把它当现行行号。
- **fenced 行内示意数字（L2828–2830、L3784 及 L6710 `[HIST]` 输出）**：L2828–2830/L3784 按 fi-impl 建议随漂移 +1 同步；映射核对显示这些行内展示的代码与「旧行号锚点行」的文本本来就不对应（例如旧 5577 实际是 `yghv_init_auth_cookie();` 而非 `#if`），属于既有历史展示写法问题；L6710 是历史检查器输出原样保留 5577（`[HIST]`）。
- **t34 状态**：t34 已因 captain 的 ARCH-02a 实机在 10:14 崩溃（`work/device-arch02a/arch02a-crash.progress.log`；系统 10:19:01 记 6008 意外关闭，boot 变 2026-12-20 10:18:56；部署已回滚至 `1E270791…`/329,088）且无 device 通过报告/证据而置 failed，records/README/NEXT/impl 均未写。t35 修复（mem_island.c 加 `MmIsAddressValid` 双检查 + main.c PASSIVE `ctx_dm_init` trace）尚未经复审/门禁/实机；**t34 的收口必须等修复后重新实机验收并按真实结果写记录，不得仅凭 t36 的文档同步把 ARCH-02 写成 `device-current`**。当前 `README.md`（`277754A9…`，624 行）与 `schema/records.txt`（`CB609F08…`，148 行）仍为 ARCH-01c 收口态。
- t36 未改检查器/源码/bin/部署/记录 schema，未改 `docs/PLAN.md`、`docs/HANDOFF.md` 以外任何 docs；未 commit/push。
