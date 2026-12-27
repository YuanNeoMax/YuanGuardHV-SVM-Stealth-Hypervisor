# M4 ARCH-01b 记录更新与门禁复跑报告（t19 / records-integrator）

- 日期：2026-12-20 06:50–07:00（本地，Asia/Shanghai）
- 角色：records-integrator（记录维护；**未** 修改源码/bin/部署、未执行 `sc start`/`sc stop`/加载/卸载/故障注入、未 commit/push、未改 `.gitignore`、未改检查器）
- 任务：t19（attempt 1，attempt_id `95421ed4-0b20-4eb1-af6a-5df2392116e1`）
- 依据：t15 设计/模型、t16 实现、t17 复审 PASS（2 Low：F1/F2）、t20 docs 行号同步、t18 干净环境构建/门禁/模型回归、captain 2026-12-20 06:45–06:48 实机验收（`M4-ARCH-01b-registry-device-20261220.md`，证据 `evidence-M4-ARCH-01b-20261220/`）。
- 结论：`ARCH-01` 保持 **`present | device-current`**（实现/证据更新为 ARCH-01a+01b）；**计数不变**：`TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`、`GROUP ARCH total=5 ok=1 partial=2 rejected=0 todo=2`（ENG/DEF 不变）；`validate-plan.ps1` → `PASS records=22`；`docs_check.ps1`、`source_citation_check.ps1` PASS；`emit_current.ps1` 已重跑（§5）。

> **计数说明（与任务措辞“应 ok=9 partial=11”的差异，以 validate-plan 输出为准）**：ARCH-01 是**单条**规范记录（`id=ARCH-01`），t12 已将其升为 `present | device-current`（对应 ARCH-01a 实机）。本次 ARCH-01b 是在同一条 ARCH-01 记录上补充实现/证据（verification 仍 `device-current`，implementation 仍 `present`），不新增记录，故 ok 仍 8、partial 仍 12、todo 仍 2。`validate-plan.ps1` 实际输出 `PASS records=22`；将 ARCH-01 拆成 01a/01b 两条会改变 ID 集合与总计（22→23），需要 captain 明确决定，t19 未做。

## 1. 当前事实（t19 只读复核，06:50–07:00）

- `YuanGuardHV/bin/yuanguard_hv.sys` = `0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`，324,480 字节，mtime 06:47:24。
- `C:\yghv_pa.sys` 同哈希、324,480 字节，mtime 06:47:24（captain 实机验收后最终部署 ARCH-01b 镜像）。
- `bin/artifact_manifest.json`：`generated_at=2026-12-20 06:48:48 +08:00`，image `0811C5C2…`/324,480，map `422D61DE3D3C09083CBB93F8C596F4D3C8EB086DC8D03410BB2EB4BA832DE1AD`/249,931，deployed `0811C5C2…`，`tracked_dirty_count=12`，`build_config=206+coexist+gnpt`。
- `sc.exe query yghvpa` → `STATE : 1 STOPPED`（只读查询）。
- 源码：`YuanGuardHV/hv/arch/npt_core.c` **1549 行**，SHA-256 `2BB57E0EFF0D1CFEBB2AEBA60C6AFAF67766726072F5367466A6F415A104859A`，mtime 06:29:35；`npt.h` **172 行**，SHA-256 `28E65CAA3C4D9C962D987F1A4BE94F820392E594BD0A7000DB9F5BAB81E2DEF9`，mtime 06:24:13。
- 证据：`reports/evidence-M4-ARCH-01b-20261220/arch01b-load.progress.log`（2,384 字节，SHA-256 `958C971B9DA249BD711D32CEF99DBFECA5DF35E89E27F455BFADCE89A5614583`）、`arch01b-unload.progress.log`（4,445 字节，SHA-256 `87ED461A099353ADFD094432DD153343702A1AA9D4E5A3A1BF870EBF237865B8`）；原始副本 `work/device-arch01b/`。
- 备份：`work/device-arch01b/yghv_pa.43E7226F.backup.sys`（43E7226F…/321,920）；`work/device-arch01a/yghv_pa.D49DA108.backup.sys`（D49DA108…/320,384）；`work/m4-arch01b/backup/npt_core.c.bak`（`115F880D…`/55,134，ARCH-01a 最终源码）、`npt.h.bak`（`E9B0F4F8…`/8,029）；`work/m4-arch01a/backup/npt_core.c.bak`（`5CDF86CC…`/40,421）、`npt.h.bak`（`E0BF10D5…`/6,802）；`work/m4-arch01a/f1_backup/npt_core.c.t14pre.bak`（`EC026348…`）。
- `docs/HANDOFF.md` image-hash 行（L8071）实读 `0811c5c2359983f69ee76acff1533407e01c7e1e2eda7a7380346f8621ca99a4`（captain 06:48:45 更新；t19 **未改该行**、未改回）。
- HEAD `6c022807e06370382afa469e0258fab1cf0e67f6` 无新提交；tracked dirty 12 个既有已修改文件。

## 2. 实机与构建证据要点（引用；t19 未执行设备操作）

- **构建（t18）**：干净环境 `BUILD_ID=20261220_064314`、`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、`ALL SOURCE CHECKS PASS`（303）/`ALL MAP CHECKS PASS`（441）；镜像 `0811C5C2…`/324,480 与 t16 最终构建 `BUILD_ID=20261220_062943` 逐字节一致；map `422D61DE…`/249,931；全部门禁 exit 0（validate-plan、docs_check 无 SKIP、source_citation、map、island_alloc 0/88/135、island_write 195/0/135、irql_contract 1013/135/17、passive_api 11/0/767、verify_artifact 非 -DeployCheck）。
- **离线模型**：`registry_model.py` EXIT 0 `RESULT: ALL CHECKS PASSED`（120 行；旧 4 反例 violations 36/60/8260/2400；新 7 组穷举全 0；`[01c-residual]` 仍复现；stress rounds=1500 ops=2987 errors=0）；`reserve_model.py` EXIT 0 `ALL CHECKS PASSED`（173 行；旧 2 反例各 1；8 组 0；F1 `legacy_state_only` 复现 UAF vs `gen_cas` 0；stress 2500/4747/0）。
- **复审（t17）**：**PASS**，2 Low——F1 merge 重试耗尽/invalidate 失败新增 `STATUS_RETRY`（唯一 caller `yghv_pt.c:1382-1399` 对 `!NT_SUCCESS` 按失败上报，无 ABI 变化；记录明确接受，如需严格失败码集合可改回 `STATUS_INSUFFICIENT_RESOURCES` 作为后续小修）；F2 `seq==SEQ_MAX-1` 放行导致 READY seq 截断回绕到 0（需约 `2^61` 次迁移，理论不可达，无现实 UAF；后续加固建议 `seq > SEQ_MAX-2` 拒绝 + 模型窄位宽回归）。
- **实机（captain 06:45–06:48）**：部署 `0811C5C2…`/324,480；`sc start` exit 0 `STATE : 4 RUNNING`；加载 progress `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b2f000`、`dev: link name = YuanGuardHV_a433a1c5`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x2`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_a433a1c5` 一致；`yghv_ctl.ps1 state`（active=0 pid=0 page_count=0）、`mem-view`（main=0xC7B2F000 alt=0xC7DFE000 …）、`mem-engine`、`mem-bp`（count=0 hits=0 …）全部 exit 0；`sc stop` exit 0 `STATE : 1 STOPPED`；卸载 `regchan handled/replies/reenters/rejects=0`、`hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`host rsp mismatch=0`、`npt: reserve pages left=0x200`（512 全回收）、`island split refusals=0`、refills/refill fails/skips=0、`vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`dr hits at unload=0x0`、mem pte reads/writes/fail/wfail-bp=0、`hv live vpd at end of unload=0x0`；`DeviceName` 移除、`\\.\YuanGuardHV` 打不开；boot `2026-12-20 00:33:37` 未变、无新 1001/6008、最新 Minidump 仍 `2026-12-20 00:33:55`。
- 最终部署：卸载后按硬规则把 ARCH-01b 镜像作为最终已部署件，captain 同步 HANDOFF image-hash → `0811c5c2…`；`verify_artifact.ps1 -DeployCheck` PASS `bin == deployed == 0811C5C2…CA99A4`；`docs_check`/`validate-plan`/`source_citation_check` PASS。

## 3. 写入范围与实际改动

| 文件 | 改动 |
|---|---|
| `plans/architecture-improvement/schema/records.txt` | 顶部 CURRENT values 重写（仍 ok=8 partial=12 todo=2；device-current 列表 ENG-06/DEF-01..06/ARCH-01/ARCH-03，M4 01a+01b 摘要）；`ARCH-01` 五行更新：保持 `present | device-current`；`build_config`/`source_refs` 更新到当前 npt_core.c（1549 行/2BB57E0E…）实读行（reserve :104-229、g_npt_res :233、give_back :340-407、topup :454-522、release :542-572、get_pdpt/pd :574-604、ctl 常量/static_assert :609-630、claim :648-683、commit :686-695、invalidate :704-751、find_stable :754-780、9.381b+npt_get_pt :783-839、reg_has_room/stats :849-865、identity map :876-934、publish :959-1011、split_2mb :1013-1045、merge :1088-1222、page_is_large :1229-1237、split_4k_safe :1260-1308、set_page_perm :1330-1352、cleanup :1458-1525、static_assert :1546-1549；npt.h :51、:56-61、:70-76、:85、:134、:157-168）；`evidence_ref` 保留 M2/01a 基础并增 M4-ARCH-01b design/impl/review/gates/device-20261220、evidence-M4-ARCH-01b-20261220/、m4/registry_model.py、registry_model_output.txt、M4-ARCH-01b-citation-sync.md；`artifact_id=build_20261220_064314+0811C5C2…+bin/artifact_manifest.json`；`limitations` 写 01b 实现/复审 PASS+2 Low/模型/门禁/实机读数/全部限制（正常路径 only、竞态未内核触发、ARCH-01c 四项残留未解决、模型抽象、F2/F3/residual/owner-phase）；`next_action` 指向 ARCH-01c 延迟回收/merge handle 集成（读 m2/registry_epoch_model.py、m4/registry_model.py [01c-residual]、M4-ARCH-01b 报告）→ARCH-02a–c，并列 F2/F3/residual/owner-phase 后续；`rollback_ref` 加 `work/m4-arch01b/backup`（115F880D…/55134、E9B0F4F8…/8029）、`work/device-arch01b/yghv_pa.43E7226F.backup.sys`、更早备份与回退需改 image-hash 提醒。汇总行未变（TOTAL/GROUP 原值即符合）。 |
| `plans/architecture-improvement/README.md` | 顶部计划状态：补充 ARCH-01b 完成（t15 设计/模型、t16 实现、t17 PASS+2 Low、t18 构建门禁、captain 06:45–06:48 实机 PASS、最终部署 0811C5C2…/324,480；ARCH-01c/02a–c 尚未开始；ok=8 partial=12 todo=2）；最近同步 06:57；§1.2 ARCH-01 行链接更新至当前行号（reserve#L104、take#L269、give_back#L340、registry#L609、split#L1013、merge#L1088）且状态列写 01a+01b 已完成及 01c 剩余；ARCH-01a 记录小节末尾加“时点说明”横幅（原文保留）；新增「M4 执行记录（ARCH-01b…）」（实现、t17 复审 F1/F2、t18 模型/构建/门禁、captain 实机读数、局限 1–4、回退与记录）；§7 入口改为下一步 ARCH-01c。 |
| `docs/HANDOFF.md` | **未改 image-hash 行**（保持 captain 的 `0811c5c2…`）；把原「当前部署口径（05:44 ARCH-01a）」引用块更新为 ARCH-01b 口径（当前 `bin==C:\yghv_pa.sys==0811C5C2…`/324,480、`BUILD_ID=20261220_064314`、`-DeployCheck` PASS、STOPPED、boot 00:33:37、上一版 43E7226F 备份路径、更早 D49DA108 备份路径、ARCH-01c 残留未解决），并把原 t12 ARCH-01a 口径原样保留为「上一版时点记录（历史，已被取代）」；其余未动（t20 的 npt 行号引用仍有效）。文件 8135→8137 行。 |
| `docs/HANDOFF_NEXT_SESSION.md` | 重写为 06:59 同步版（100 行内容）：当前事实（0811C5C2 部署/STOPPED/HEAD/npt 源码哈希/records ok=8 partial=12 todo=2/ARCH-01/03 状态）、M0–M4（含 ARCH-01b 详条）完成表、踩坑 12 条（行号锚点清单、basename 备份陷阱、部署/image-hash 口径、ARCH-01b 关键机制、F1/F2 Low、ARCH-01c 四项未解残留、实机范围/模型边界、C++ npt.h 第一次失败坑、M3 偏差/F2、旧墙钟/NO_DEVICE 坑、工程规则）、待办表（首项 **ARCH-01c**，其次 ARCH-02a–c、F1/F2/F3、M3 F2 residual、ARCH-03 owner/phase、可选测试）、硬约束、工具速查、开工提示词。 |
| `plans/architecture-improvement/reports/M4-ARCH-01b-registry-impl.md` | 追加「§7 实机补证回填（t19 引用 device 报告）」：实机读数/最终部署/限制（ARCH-01c 残留未解决、F1/F2 Low、模型抽象）、t20/t19 后续；§1–§6 原文保留。 |
| `plans/architecture-improvement/reports/M4-ARCH-01b-records-t19.md`（新增，本文件） | t19 汇总与门禁记录。 |

未触碰：任何源码（`YuanGuardHV/hv/**`、`build.bat`）、检查器、`YuanGuardHV/bin/**`、`C:\yghv_pa.sys`、`logs/**`、`work/**`、`reports/evidence-*`、`docs/PLAN.md`（t20 已同步，t19 未改）、`plans/architecture-improvement/m2/ARCH-01-npt-ownership.md`（t12 已有历史基线说明，保留）、`.gitignore`、`.agent-teams/`。未 commit、未 push。

## 4. `records.txt` 计数核对

- `TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`（与 t12 相同）；`GROUP ENG total=7 ok=1 partial=6 rejected=0 todo=0`；`GROUP DEF total=10 ok=6 partial=4 rejected=0 todo=0`；`GROUP ARCH total=5 ok=1 partial=2 rejected=0 todo=2`。
- `ARCH-01 present/device-current` 计入 ok（1 条）；`ARCH-03 partial/device-current` 显示 PART 不计入 ok；`ARCH-02` static PART；`ARCH-04/05` absent todo。t19 未新增/删除记录；任务文字中“应 ok=9 partial=11”与单条 ARCH-01 规则不符，已按 validate-plan 实算结果写入（见顶部说明）。
- 关键字段：`artifact_id=build_20261220_064314+0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4+bin/artifact_manifest.json`；`limitations` 明确 F1/F2 Low、实机正常路径 only、ARCH-01c 四项残留未解决、不得称 01c 已解决；`next_action` 首项 ARCH-01c。

## 5. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `124 citation(s) in 5 document(s); 123 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条 `[INFO]` 既有同名歧义提示（README.md 6 处、build.bat 2 处）非失败 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；`collected_at_local: 2026-12-20 07:00:53 +08:00`；`HEAD: 6c022807…`；`tracked_dirty (12)`；`bin_image: size=324480 bytes … sha256=0811C5C2…CA99A4`；`deployed_copy: C:\yghv_pa.sys sha256=0811C5C2…CA99A4 (match with bin)`；`service yghvpa: STOPPED`；`plan_schema_validation: PASS records=22 (exit 0)` |

- 引用计数相对 t20 末态（123/122/1/28 fenced）为 total +1、resolved +1、fenced −1、`[HIST]` 不变：NEXT 重写后受检引用为 `PLAN.md:242`、`HANDOFF.md:2836`、`npt.h:51`、`yghv_pt.c:1382`×2、`npt_core.c:1215`、`build.bat:148`（共 7 条；新增 `yghv_pt.c:1382`、`npt_core.c:1215` 均为非空真实行，其余沿用），并移除了上一版 NEXT 的一处围栏示例（由 1 条 fenced 变 0，`HANDOFF.md` 自身围栏仍 27）；`docs/HANDOFF.md` 更新后的部署口径块未引入新的 `file:NNN` 数值引用。无漂移 FAIL。
- 改后文件哈希：`docs/HANDOFF.md` `F1B4FCABA83926E8D113A9CE247DEF427CA9B6089F914A0EE141E1A7B92C4D9D`（8137 行，mtime 06:57:57）；`docs/PLAN.md` 未动 `CF66F0B0…AC0919`；`docs/HANDOFF_NEXT_SESSION.md` `7F740BC1…666D`（100 行内容，06:59:25）；`README.md` `36188D47…890A`（565 行，06:57:18）；`records.txt` `365C953B…F350`（mtime 06:55:31）；`M4-ARCH-01b-registry-impl.md` `AB6D6328…F384`（06:59:36）。
- `CURRENT.md` 最终由 `emit_current.ps1` 重生成（`collected_at_local` 见 §6 记录；bin_image/deployed_copy 均 `0811C5C2…`/324,480 match，服务 STOPPED，HEAD 6c022807…，`plan_schema_validation: PASS records=22`）。

## 6. 仍存限制与未做事项

- ARCH-01 `device-current` 仅覆盖 01a/01b 的正常加载/运行/卸载路径（01a 镜像 43E7226F…、01b 镜像 0811C5C2…）；并发竞态/池耗尽/补页/失败回滚未内核触发，由离线模型与静态复审覆盖；模型是单线程原子步骤抽象，不建模弱内存/TLB/leaf writer。
- **ARCH-01c 四项残留未解决**：reader-held-VA vs merge 直接 `MmFreeContiguousMemory` 的 UAF 窗口（`[01c-residual]` 复现）；leaf-writer vs merge 校验竞争；merge/cleanup 不归还捕获的 reserve handle（槽保持 TAKEN，容量每次缩水一槽）；`RETIRING` 过渡槽延迟清理未实现。
- 复审 Low：F1 `STATUS_RETRY` 口径记录已接受（如要求严格失败码集合，改回 `STATUS_INSUFFICIENT_RESOURCES` 留后续小修）；F2 seq 边界 off-by-one 理论项列后续加固。
- 其它待办：ARCH-02a–c、F3 `build.bat` 加固、M3 F2 失败 Exit residual VPD/shared 清理、ARCH-03 正式 owner/phase 元数据台账。
- t19 未执行设备操作、未改源码/bin/部署、未重跑构建/静态/map/verify_artifact（以 t16/t17/t18/captain 报告为准）；未 commit/push、未改 `.gitignore`。`docs/CURRENT.md` 末尾 "No device-current claim" 为采集器固定措辞（只读采集层），不代表 records 的 device-current 结论无据。
