# M4 ARCH-01a 记录更新与门禁复跑报告（t12 / records-integrator）

- 日期：2026-12-20 05:40–05:55（本地，Asia/Shanghai）
- 角色：records-integrator（记录维护；**未** 修改源码/bin/部署、未执行 `sc start`/`sc stop`/加载/卸载/故障注入、未 commit/push、未改 `.gitignore`、未改检查器）
- 任务：t12（attempt 1，attempt_id `67b59d72-313e-4468-b4b8-912f9cb8a233`）
- 依据：t8 设计、t9 首版实现、t10 复审（第一轮 needs_revision → 第二轮 PASS）、t14 F1/F2 修复、t11 干净环境构建/门禁/模型回归、captain 2026-12-20 05:39–05:44 实机验收（`M4-ARCH-01a-reserve-device-20261220.md`，证据 `evidence-M4-ARCH-01a-20261220/`）。
- 结论：`ARCH-01` → **`present | device-current`**（✅ 计入 ok）；`TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`、`GROUP ARCH total=5 ok=1 partial=2 rejected=0 todo=2`（ENG/DEF 组不变）；`validate-plan.ps1` → `PASS records=22`；`docs_check.ps1`、`source_citation_check.ps1` PASS；`emit_current.ps1` 已重跑（见 §5）。

## 1. 当前事实（t12 只读复核，05:40–05:52）

- `YuanGuardHV/bin/yuanguard_hv.sys` = `43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`，321,920 字节，mtime 05:34:49。
- `C:\yghv_pa.sys` = `43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`，321,920 字节，mtime 05:34:49（实机测试后 captain 按硬规则最终部署，替代旧 D49DA108）。
- `bin/artifact_manifest.json`：`generated_at=2026-12-20 05:41:05 +08:00`，image=`43E7226F…`/321,920，map=`28462DFBBD51CA823F4E5D954C465E25B49EFF3A32E5AF57D1DE9FFD161B80F4`/249,267，deployed=`43E7226F…`，`tracked_dirty_count=12`，`build_config=206+coexist+gnpt`。
- `sc.exe query yghvpa`：`STATE : 1 STOPPED`。
- 源码（构建/实机后未变）：`YuanGuardHV/hv/arch/npt_core.c` 1263 行，SHA-256 `115F880D40260DBDED46DB588F79E6363B9CE69E0C3690B10514E6400D03E670`，mtime 05:19:41；`npt.h` 148 行，`E9B0F4F8A8A11FF63EDA80DC2F3B82B3482E0B9E6BF550927AA297C2D21E1BF5`，mtime 04:47:41；`plans/architecture-improvement/m4/reserve_model.py` `4C6F5C544B85F9E4D75D609A8EE4304811CF87FE1593BDA52DF71C52D0CC7FBA`。
- 实机证据：`reports/evidence-M4-ARCH-01a-20261220/arch01a-load.progress.log`（2,384 字节，SHA-256 `7725297EBD6C07F86EC41C6A5FCB90766923BBE9B66CBC8D03F4131A60CCF596`）、`arch01a-unload.progress.log`（4,445 字节，SHA-256 `36B6C6A980A5643F6773132F39C75D909FD1FC3B24D0929A36897FF04490036A`）；原始副本 `work/device-arch01a/`。t12 只读抽查关键行与实机报告一致（见 §2）。
- 回退件：`work/device-arch01a/yghv_pa.D49DA108.backup.sys` = `D49DA108…`/320,384（存在）；`work/m4-arch01a/backup/npt_core.c.bak` `5CDF86CC…402BBA`、`npt.h.bak` `E0BF10D5…86ECCD`；`work/m4-arch01a/f1_backup/npt_core.c.t14pre.bak` `EC026348…8C9B`（1234 行）。
- `docs/HANDOFF.md` 的 `image-hash` 行：实读为 `43e7226f7923662f8561d99ccc9850e787cbd03eb288c6d7b1e7e7d0374926ae`（captain 于 05:41 更新；t12 **未改**该行、未改回旧值）。
- HEAD `6c022807e06370382afa469e0258fab1cf0e67f6` 无新提交；`git status --short`：12 个已修改跟踪文件（M3 期间 10 个 + `YuanGuardHV/hv/arch/npt_core.c`、`YuanGuardHV/hv/common/npt.h`）与既有未跟踪项（`.agent-teams/`、`.release/notes-*`、`tools/emit_current.ps1`、`tools/verify_artifact.ps1`、`plans/`、`work/`）。

## 2. 实机证据要点（引用 `M4-ARCH-01a-reserve-device-20261220.md`；t12 未执行设备操作）

- 时间 2026-12-20 05:39–05:44（captain）。部署 `43E7226F…`/321,920 到 `C:\yghv_pa.sys`；`sc start yghvpa` exit 0 → `STATE : 4 RUNNING`；`sc stop yghvpa` exit 0 → `STATE : 1 STOPPED`。
- 加载日志（t12 实读）：`npt_init ok`、`npt: reserve pages=0x0000000000000200`（512）、`npt set ok`、`regchan started=0x1`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；`dev: link name = YuanGuardHV_36d2f09e`；注册表 `DeviceName` 一致；`yghv_ctl.ps1 state/mem-view/mem-engine/mem-bp` 全部 exit 0。
- 卸载日志（t12 实读）：`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`invmrun at unload=0x0`、`host rsp mismatch=0`；`npt: reserve pages left=0x200`（512 全部回收，含被归还槽）；`npt: island split refusals=0x0`、refills=0、refill fails=0、refill skips=0；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`hv live vpd after clear=0x0`；`hv live vpd at end of unload=0x0`；`DeviceName` 移除。
- `LastBootUpTime=2026-12-20 00:33:37` 未变；无新 1001/6008；最新 Minidump 仍 `2026-12-20 00:33:55`（首测旧事件）。
- 恢复/最终部署：测试后先恢复 `D49DA108…` 并验证 `-DeployCheck` PASS；随后按硬规则把 ARCH-01a 新镜像作为最终已部署件（STOPPED 下复制 `bin` → `C:\yghv_pa.sys`），captain 同步 `docs/HANDOFF.md` image-hash 为 `43e7226f…`；最终 `verify_artifact.ps1 -DeployCheck` → `PASS deploy check: bin == deployed == 43E7226F…26AE`（exit 0，重写 manifest 05:41:05）。t12 复核 `bin==deployed==43E7226F…`、服务 STOPPED。
- 实机范围限制（见 device 报告 §3）：仅正常加载/运行/卸载；未在内核触发池耗尽/补页/并发领取归还/失败回滚（由离线模型与静态门禁覆盖）；merge/`pt_reg` 未集成（TAKEN 槽容量缩水归 ARCH-01b/01c）；`free_gauge` 近似；tag/gen 回绕 fail-closed；F3 与 ARCH-03 owner/phase 台账仍未做。

## 3. 写入范围与实际改动

| 文件 | 改动 |
|---|---|
| `plans/architecture-improvement/schema/records.txt` | 顶部 CURRENT values；`TOTAL`/`GROUP ARCH` 重算；`ARCH-01` 五行更新：`present | device-current`；`build_config`/`source_refs` 改为当前行号（reserve `:92-557`、give_back `:329-396`、`npt_split_4k_safe:993-1031`、`static_assert:1260-1263`、`npt.h:133-144/:51`）；`evidence_ref` 增 M4 设计/实现/复审/门禁/实机报告、`evidence-M4-ARCH-01a-20261220/`、`m4/reserve_model.py`（保留 M2 设计基础）；`artifact_id=build_20261220_053119+43E7226F…+bin/artifact_manifest.json`；limitations 写入实现/复审/F1-F2 修复/模型/构建门禁/实机读数/局限（正常路径 only、merge/pt_reg、gauge、wrap、模型抽象、F3/residual/owner-phase）；next_action 指向 ARCH-01b 然后 ARCH-01c/ARCH-02；rollback_ref 保留基线包并加 `work/m4-arch01a/backup`、`f1_backup`、`work/device-arch01a/yghv_pa.D49DA108.backup.sys` 及回退时改回 image-hash 的提醒。 |
| `plans/architecture-improvement/README.md` | 顶部计划状态/最近同步；§1.2 ARCH-01 行：链接由旧 `#L175/#L328` 改为当前 `[reserve](#L92)、[take](#L259)、[give_back](#L329)、[registry](#L622)、[split](#L797)、[merge](#L857)`，状态列补 ARCH-01a 已完成 + 剩余 01b/01c 限制；M4 节后新增「M4 执行记录（ARCH-01a）」（实现/复审第一轮→t14→第二轮 PASS/模型与 t11 门禁/实机读数/局限/回退与记录）；§7 入口改为 M4 进行中、下一步 ARCH-01b。 |
| `docs/HANDOFF.md` | **未改 image-hash 行**（captain 已改为 `43e7226f…`）；仅在其后补写一条「当前部署口径（2026-12-20 05:44 M4 ARCH-01a 实机验收后；t12 补写）」引用块，说明当前部署 `bin==C:\yghv_pa.sys==43E7226F…`/321,920、BUILD_ID、备份 `D49DA108…` 路径、实机报告与限制，并注明下方旧 9.78x 代码块为历史快照。其余内容未动（npt 引用已于 t13 对齐当前源码，仍有效）。 |
| `docs/HANDOFF_NEXT_SESSION.md` | 重写为 2026-12-20 05:50 同步版（100 行）：当前事实（43E7226F 部署、STOPPED、HEAD、records ok=8/partial=12/todo=2）、M3+M4 完成表、踩坑 12 条（M4 F1 教训、merge/pt_reg 边界、实机范围、部署口径、basename 备份陷阱、行号同步锚点、M3 偏差/F2 等）、待办表（**下一步 ARCH-01b**、ARCH-01c、ARCH-02a–c、F3、M3 F2 residual、ARCH-03 owner/phase、可选测试）、硬约束、工具速查、开工提示词。 |
| `plans/architecture-improvement/reports/M4-ARCH-01a-reserve-impl.md` | 追加「§7 实机补证回填（t12 引用 device 报告）」：设备读数与最终部署/回退，注明 §5/§6.5 的“未上机/未部署”为当时时点状态；§1–§6 原文保留。 |
| `plans/architecture-improvement/m2/ARCH-01-npt-ownership.md` | 顶部加一行「历史基线说明（t12）」：本文件是 M2 设计门槛记录，§1 现状是旧协议（`g_npt_res_free`+`g_npt_res_va[]`）与旧行号，已被 ARCH-01a 替换，不得当作现行实现引用；正文历史原文未改（文件 79→81 行，新 SHA-256 `1AE9B3CB3F941BDD582106B94699714F0F5E803C3A60C57B34A55A246EA96102`）。 |
| `plans/architecture-improvement/reports/M4-ARCH-01a-records-t12.md`（新增，本文件） | t12 汇总与门禁记录。 |

未触碰：任何源码（`YuanGuardHV/hv/**`、`build.bat`）、测试/检查器、`YuanGuardHV/bin/**`、`C:\yghv_pa.sys`、`logs/**`、`work/**`、`reports/evidence-*`、`docs/PLAN.md`、`.gitignore`、`.agent-teams/`。未 commit、未 push。

## 4. `records.txt` 字段与计数核对

### 4.1 计数重算（validate-plan.ps1 Show-State）

| 记录 | implementation | verification | 显示 |
|---|---|---|---|
| ENG-06 | present | device-current | OK |
| DEF-01..06 | present | device-current | OK（6 条） |
| **ARCH-01（本次升级）** | **present** | **device-current** | **OK（新增 1 条）** |
| ARCH-03 | partial | device-current | PART（不计入 ok） |
| ENG-01..05/07、DEF-07..10、ARCH-02 | present/partial | built-current/static | PART |
| ARCH-04/05 | absent | unrun | TODO |

- `GROUP ENG total=7 ok=1 partial=6 rejected=0 todo=0`（不变）；`GROUP DEF total=10 ok=6 partial=4 rejected=0 todo=0`（不变）；`GROUP ARCH total=5 ok=1 partial=2 rejected=0 todo=2`（原 ok=0 partial=3 todo=2）；`TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`（原 ok=7 partial=13 todo=2）。`validate-plan.ps1` → `PASS records=22`（exit 0）。
- 说明：ARCH-02 仍 `present/static`（M4 ARCH-02a–c 未开始）；ARCH-03 仍 `partial/device-current`（PART，不计入 ok）。

### 4.2 ARCH-01 字段摘要

- `implementation | verification`：`present | device-current`。
- `build_config`：206+coexist+gnpt；证书 `CN=YuanGuardHV Test`；干净环境默认构建 `BUILD_ID=20261220_053119`（image 43E7226F/321920，与 t14 `20261220_051954` 逐字节一致）；实机 2026-12-20 05:39–05:44 仅正常加载/运行/卸载；最终部署 `C:/yghv_pa.sys == bin == 43E7226F`。
- `source_refs`：`README.md#L44`（README 架构表行）；`npt_core.c#L92-L557`（reserve 区）、`#L329-L396`（give_back gen-CAS）、`#L993-L1031`（npt_split_4k_safe）、`#L1260-L1263`（static_assert）；`npt.h#L133-L144`、`npt.h#L51`。实读当前行确认：`:92` 为 `/*` 9.677/M4 ARCH-01a 池注释起点，`:557` 为 `npt_reserve_release` 结束 `}`，`npt_split_4k_safe` 定义在 `:993`（不是 t9 时 :972，也非 captain 消息的约 :989——按当前 115F880D 实读为 :993），`:1260-1263` 为四条 static_assert。
- `evidence_ref`：M2 设计基础（`m2/ARCH-01-npt-ownership.md`、`npt_model.py`、`registry_epoch_model.py`、`npt_extended_model.py`、`M2-gate-summary.md`）+ `M4-ARCH-01a-reserve-design.md`、`M4-ARCH-01a-reserve-impl.md`、`M4-ARCH-01a-reserve-review.md`、`M4-ARCH-01a-reserve-gates.md`、`M4-ARCH-01a-reserve-device-20261220.md`、`evidence-M4-ARCH-01a-20261220/`、`m4/reserve_model.py`、`m4/reserve_model_output.txt`。
- `artifact_id`：`build_20261220_053119+43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE+bin/artifact_manifest.json`。
- `limitations`：见 §3 表格与记录全文（保留 F1/F2 历史、最终 gen-CAS、模型结果、t11 门禁、实机读数与全部限制）。
- `next_action`：ARCH-01b registry/PDE 写者所有权（下一步）；随后 ARCH-01c 延迟回收 + merge/cleanup 句柄集成；ARCH-02a–c；F3/residual/owner-phase 后续项。
- `rollback_ref`：`D:\yuanguard_baseline_20261219\`；`work/m4-arch01a/backup/`（`npt_core.c.bak 5CDF86CC…402BBA`、`npt.h.bak E0BF10D5…86ECCD`）；`work/m4-arch01a/f1_backup/npt_core.c.t14pre.bak EC026348…8C9B`；`work/device-arch01a/yghv_pa.D49DA108.backup.sys`（回退部署时同步改回 image-hash 并重跑 docs_check/emit_current）。

## 5. 门禁复跑（均在最终改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检全 PASS；两条 `[INFO]` 同名歧义提示（README.md 6 处、build.bat 2 处）非失败 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；`collected_at_local: 2026-12-20 05:55:05 +08:00`（最终一次；此前 05:53:27 一次）；`HEAD: 6c022807…`；`tracked_dirty (12)`；`bin_image: size=321920 … sha256=43E7226F…26AE`；`deployed_copy: C:\yghv_pa.sys sha256=43E7226F…26AE (match with bin)`；`service yghvpa: STOPPED`；`plan_schema_validation: PASS records=22 (exit 0)`；`untracked (68)` 含 `work/` 归档与两份 memory 报告 |

- 相对 t13 末态（122 citations / 121 resolved / 1 `[HIST]` / 27 fenced）：本次 +1 total、+1 resolved、+1 fenced、`[HIST]` 仍 1。来源为 `docs/HANDOFF_NEXT_SESSION.md` 重写：新文本含已核对的有效引用（如踩坑 2 的 `npt.h:51`、开工提示词中的 `PLAN.md:242`/`HANDOFF.md:2836`/`npt.h:51`/`main.c:5876`/`protect.c:2253`/`build.bat:148`），并有一处围栏内示例 `npt_core.c:92-557`（quoted，不计 checked）；`docs/HANDOFF.md` 新增的部署口径注释块不含新的 `file:NNN` 引用。自检 6 项全 PASS。
- **并发部署期间的观察（如实记录）**：t12 首次基线门禁（约 05:40）时 captain 的实机测试正在恢复/切换部署件——`docs_check` 一度 FAIL：`HANDOFF.md claims image D49DA108…, which matches no artifact (deployed=43E7226F…, yuanguard_hv.sys=43E7226F…)`；随后 captain 把 `C:/yghv_pa.sys` 恢复/更新为 43E7226F 并将 HANDOFF image-hash 行改为 `43e7226f…`，再次运行 `docs_check` 即 PASS（本报告 §5 结果为最终态）。t12 没有为使检查通过而修改 image-hash 行或检查器；最终 `docs_check` PASS 基于 `bin==deployed==43E7226F…` 与 `image-hash: 43e7226f…` 一致。

## 6. 仍存限制与未做事项

- ARCH-01 的 `device-current` 仅对应**正常加载/运行/卸载**（`43E7226F…`/321,920）；内核池耗尽/补页/并发领取归还/失败回滚未实机触发，由离线模型/静态门禁覆盖；模型为单线程原子步骤交错抽象，不等价弱内存/真机多核证明。
- ARCH-01b registry/PDE 写者所有权、ARCH-01c 延迟回收 + merge/cleanup 句柄集成（TAKEN 槽容量缩水、`pt_reg` handle）、ARCH-02a–c 未开始；ARCH-03 正式 owner/phase 元数据台账、F3 `build.bat` 加固、M3 F2 residual VPD/shared 清理仍待办。
- t12 未执行任何设备操作、未改源码/bin/部署、未 commit/push、未改 `.gitignore`。`docs/CURRENT.md` 末尾 "No device-current claim" 是采集器固定措辞（只读采集/静态断言层），不代表 records 的 device-current 结论无据。
- 本次未重跑构建/源检查/map 检查/verify_artifact（未改源码或二进制；t11/captain 结果见各自报告）。
