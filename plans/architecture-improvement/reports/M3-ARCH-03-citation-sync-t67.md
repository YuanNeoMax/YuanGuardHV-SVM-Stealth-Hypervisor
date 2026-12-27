# ARCH-03 复审修复构建前置：docs main.c live 引用同步（t68 / records-integrator）

- 日期：2026-12-20 17:38–17:42（本地，Asia/Shanghai）
- 角色：records-integrator（仅文档维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t68（attempt 1，attempt_id `0fd8fdde-1899-4ad8-b5ea-3e50670dd7e6`）；fi-impl t67（ARCH-03 复审修复）把 `hv/main.c` 6490→6481 行（净 −9：`g_res_desc[0].owner` 改 `main.c`；删除 `yghv_entry_rollback` 末尾永不输出的汇总 trace 块 9 行），需同步 4 处 live 引用。

## 1. 独立核对（实读）

- 备份 `work/m3arch03/backup/main.c.t68pre.bak` = t66 版 `6490` 行；当前 `main.c` **6481 行**，SHA-256 `ADBAB81FB802761A382B6E463FA02735B1496586F352BCAD75930F0F96AAAA6E`，281,717 字节，mtime 17:34:24。
- 独立 SequenceMatcher（6490 → 6481）：2 个 hunk——`replace` 旧 5444（1 行替换，1:1）、`delete` 旧 5644–5652（9 行删除，新 5644 起无对应）；与 `work/m3arch03/drift_t67.txt` 一致。删除点之前（旧 ≤5643）的行号 SAME：`584→584`、`679→679`、`4891→4891`、`5039→5039`、`5451→5451`、`5476→5476`、`5538→5538`、`5568→5568`、`5577/5578→5577/5578`、`5589→5589` 均不变；删除点之后整体 −9：`5688→5679`、`6073→6064`、`6124→6115`、`5694→5685`、`5940→5931`。
- 新行文本实读：`main.c:6064` = `goto entry_failed;`；`main.c:6115` = `LOG_ERROR("hv: control device init failed 0x%x", sv);`；`main.c:5538` = `* still owned (not confirmed terminated), do NOT free protect/NPT/VPD/`；`main.c:5568` = `{`；`main.c:5679` = 空行（fenced 历史块文本旧映射，不改）。
- 全量扫描 PLAN/HANDOFF/NEXT 的 `main.c:NNNN`：仅 4 处 live SHIFT（见下）；HANDOFF L2830（```c 块内 `main.c:5688`）映射 5679 为空行，属 fenced 历史转录不改；L2828/2829/3784/6710（fenced）在删除点之前或历史输出，未动；L1399(734)、L2825(679)、L2846(584)、L3227(4891)、L5515(5538)、L6715(5568)、L7669(5039) 为 SAME；HANDOFF_NEXT_SESSION.md 无 `main.c:NNNN` 形式引用（旧树简写锚点留 ARCH-03 记录收口任务刷新）。

## 2. 修改（4 处 live；逐行 count==1 校验）

| 文件:行 | 旧 → 新 | 新行文本 |
|---|---|---|
| `docs/PLAN.md:242` | `main.c:6073` → **`main.c:6064`** | `goto entry_failed;`（同行 `main.c:582` 未动） |
| `docs/PLAN.md:244` | `main.c:6124` → **`main.c:6115`** | `LOG_ERROR("hv: control device init failed 0x%x", sv);`（同行 `main.c:679`、`main.c:5568` 未动） |
| `docs/HANDOFF.md:2846` | `main.c:6073` → **`main.c:6064`** | `goto entry_failed;`（同行 `main.c:584` 未动） |
| `docs/HANDOFF.md:6716` | `main.c:6124` → **`main.c:6115`** | `LOG_ERROR("hv: control device init failed 0x%x", sv);` |

- 未改：`README.md`/`QUICKSTART.md`/`tests/README.md` 计数（仍 48/178/122、tests 50）；`HANDOFF.md:2828/2829/2830/3784/6710` fenced 历史块；`HANDOFF.md` image-hash L8071 仍 `058f0a7f…`；`schema/records.txt`/NEXT 未动（ARCH-03 记录收口留后续）。

## 3. 门禁（改动后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `133 citation(s) in 5 document(s); 132 resolved to a real, non-blank line; 1 line(s) marked [HIST], 31 inside fenced blocks`；`[PASS] citations`；自检 6 项 PASS |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3arch03/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP；stats 17:26:59 = `scripts=48 passes=178 selftests=122`，t66 归档） |

- stats 选择说明：`logs/m3arch03/check_stats.txt`（17:26:59，48/178/122，t66 归档）与 `work/m3arch03/check_stats_probe.txt`（17:08:35，48/178/122）为最新；`logs/m3-gates-t4/check_stats.txt`（47/171/120，03:36）与 `YuanGuardHV/tests/check_stats.txt`（47/171/120，13:17:42）为旧文件，本次未使用、未改写。
- 改后文件：`docs/PLAN.md` 588 行 `CA70E25CBAB83F60408B58DAA03C155C15236235FAF34F6847F0BC554D8F3631`（83,167 字节，17:38:58，LF）；`docs/HANDOFF.md` 8150 元素/ReadAllLines 8149 行 `4FF77D0265D33B2788CCA53B18370DDBC1DD0554CFBA4FEE7CF5E2139A34766A`（497,759 字节，17:38:58，LF 无 BOM；image-hash L8071 未改 `058f0a7f…`）。
- 只读现状：`YuanGuardHV/hv/main.c` 6481 行 `ADBAB81F…`（17:34:24，fi-impl t67 改）；`YuanGuardHV/hv/arch/yghv_hv.cpp` 9593 行 `4675CFF8…`（未变）；`tests/resource_ledger_check.ps1` `A724B9B1…`/393 行/25,043B（17:35:21）；`tests/run_source_checks.ps1` `4ED4F109…`/559 行/35,409B（17:35:48）；`bin/yuanguard_hv.sys` 现为 `4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488`/338,816 字节（17:27:21，t66/t67 候选构建，未部署）；`C:/yghv_pa.sys` 仍 `058F0A7F…`/338,304（16:07:23）；`yghvpa` STOPPED。t68 未改源码/bin/部署，未 commit/push。
