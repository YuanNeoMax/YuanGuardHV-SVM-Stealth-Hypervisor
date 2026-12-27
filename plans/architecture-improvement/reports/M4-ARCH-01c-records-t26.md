# M4 ARCH-01c 记录更新与收口报告（t26 / records-integrator）

- 日期：2026-12-20 08:29–08:40（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 修改源码/bin/部署、未执行 `sc start`/`sc stop`/加载/卸载/故障注入、未 commit/push、未改 `.gitignore`、未改检查器）
- 任务：t26（attempt 1，attempt_id `07b4b344-fbcf-4633-b1ab-1be1b3eb4487`）
- 依据：t21 设计/模型、t22 实现、t23 两轮复审（第一轮 needs_revision F1/F2 → t27 修复 → 第二轮 PASS）、t24 干净环境构建/门禁/模型回归、t25/t28 docs 行号同步、captain 2026-12-20 08:30–08:33 实机验收（`reports/M4-ARCH-01c-retire-device-20261220.md`，证据 `reports/evidence-M4-ARCH-01c-20261220/`）。
- 结论：`ARCH-01` 保持 **`present | device-current`**（同一条记录涵盖 ARCH-01a+01b+01c；本轮把实现/证据/限制更新为 ARCH-01c）；**计数不变**：`TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`、`GROUP ARCH total=5 ok=1 partial=2 rejected=0 todo=2`（ENG/DEF 不变）；`validate-plan.ps1` → `PASS records=22`；`docs_check.ps1`、`source_citation_check.ps1` PASS；`emit_current.ps1` 已重跑（§5）。

> **计数说明（与任务措辞“应 ok=9 partial=11”的差异，以 validate-plan 输出为准）**：ARCH-01 是**单条**规范记录，t12 已将其升为 `present | device-current`（对应 ARCH-01a）；01b、01c 是在同一记录上追加实现/证据，不新增 ID，因此 ok 仍 8、partial 仍 12、todo 仍 2。`validate-plan.ps1` 实际输出 `PASS records=22`。若要拆成 01a/01b/01c 多条记录需 captain 明确决定（会改变 ID 集合/总数），t26 未做。

## 1. 当前事实（t26 只读复核，08:29–08:39）

- `YuanGuardHV/bin/yuanguard_hv.sys` = `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`，329,088 字节，mtime 08:28:11。
- `C:\yghv_pa.sys` 同哈希、329,088 字节，mtime 08:28:11（captain 实机验收后最终部署 ARCH-01c 镜像；`verify_artifact -DeployCheck` PASS）。
- `bin/artifact_manifest.json`：`generated_at=2026-12-20 08:31:45 +08:00`，image `1E270791…`/329,088，map `A994C97A6B6C2D789F38E777E61044C30EB8C146DBCF3EE6824B1E29498A8D71`/251,432，deployed `1E270791…`，`tracked_dirty_count=15`，`build_config=206+coexist+gnpt`，`signature_status=UnknownError`，signer `CN=YuanGuardHV Test`。
- `sc.exe query yghvpa` → `STATE : 1 STOPPED`（只读查询）。
- 源码（未改）：`YuanGuardHV/hv/arch/npt_core.c` **1986 行**，SHA-256 `74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5`，mtime 08:04:20；`npt.h` **187 行**，`EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`；调用点 `control_device.c` `BBC47664…`、`yghv_pt.c` `138BFBCF…`、`protect.c` `C45994F4…`、`main.c` `9937C29D…`；`tests/island_entry_check.ps1:30` 预算 57（captain 批准，baseline 42）。
- 证据：`reports/evidence-M4-ARCH-01c-20261220/arch01c-load.progress.log`（2,384 字节，SHA-256 `2F7E8ADA39D7B3F381D02EE0657AF8D7238E95B39C0DF7F15DD006B8D6E9E7E0`）、`arch01c-unload.progress.log`（4,445 字节，SHA-256 `14CAC65E6A6AFBCFD635E026C892904B9E4EBCDD45ABC128AF4BF93466E17E52`）；与 `work/device-arch01c/` 原始副本哈希相同。
- 备份：`work/device-arch01c/yghv_pa.0811C5C2.backup.sys`（0811C5C2…/324,480，上一版已部署 ARCH-01b）；`work/m4-arch01c/backup/{npt_core.c.bak 2BB57E0E…, npt.h.bak 28E65CAA…, control_device.c.bak 9FBE4685…, yghv_pt.c.bak C015532D…, protect.c.bak 37354F19…, main.c.bak 9937C29D…}`；更早备份见 README。
- `docs/HANDOFF.md` image-hash 行（L8071）实读 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`（captain 08:31:42 更新；t26 **未改该行**、未改回）。HEAD `6c022807…` 无新提交。
- 证据边界：t26 只读复读了归档 progress.log 的关键行（加载/卸载与 device 报告一致）并核对哈希；`sc start/stop` 退出码、注册表/设备检查、`yghv_ctl` 输出与系统事件/boot/Minidump 的逐场景现场观察均由 captain 在 device 报告中记录，t26 未重跑。

## 2. 实机与门禁证据要点（引用；t26 未执行设备操作）

- **实机（captain 08:30–08:33）**：`sc start yghvpa` exit 0 RUNNING；加载 progress：`entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b1c000`、`dev: link name = YuanGuardHV_bc4a5a1c`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_bc4a5a1c`；`yghv_ctl.ps1 state`（active=0 pid=0 page_count=0）/`mem-view`（ready=0 main=0xC7B1C000 alt=0xC7DFE000 pages=0 …）/`mem-engine`/`mem-bp`（count=0 hits=0 …）全部 exit 0；`sc stop` exit 0 STOPPED；卸载 `regchan requests/handled/replies/reenters/rejects=0`、`hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`host rsp mismatch=0`、`npt: reserve pages left=0x200`（512 全回收）、`island split refusals=0`、refills/refill fails/skips=0、`vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`dr hits at unload=0x0`、mem pte reads/writes/fail/wfail-bp=0、`hv live vpd at end of unload=0x0`；`DeviceName` 移除；boot `2026-12-20 00:33:37` 未变、无新 1001/6008、最新 Minidump 仍 `00:33:55`（首测旧事件）。最终 `bin==C:/yghv_pa.sys==1E270791…`，`verify_artifact -DeployCheck` PASS。
- **复审（t23 两轮）**：第一轮 `needs_revision`（F1 High：文件内宏隐藏 4 个 reader/writer 岛入口，grep 只见 53 doors，宏展开实为 57>55；F2 Low seq 余量；核心运行协议未发现阻断缺陷）；t27 删除全部宏、恢复真实直接调用、`tests/island_entry_check.ps1:30` 预算 55→57 经 captain 明确批准（+4 真实入口，baseline 42 未动）、F2 加 `CLAIM_RESERVE=8`/`CLAIM_SEQ_MAX`/`SP_COMMIT_FAIL`；第二轮 **PASS**（F1/F2 关闭）。
- **门禁/模型（t24）**：干净环境 `BUILD_ID=20261220_082420`、`BUILD_EXIT=0`、`Build SUCCESS`、无 `[FAIL]`、SOURCE CHECKS PASS(303)/MAP CHECKS PASS(441)/island_entry PASS(295)；镜像 `1E270791…`/329,088 与 t27 最终 `20261220_081118` 逐字节一致，map `A994C97A…`/251,432；全部门禁 exit 0（validate-plan、docs_check 无 SKIP、source_citation、map、island_alloc 0/88/139、island_write 195/0/139、irql 1022/139/17、passive_api 11/0/775、island_entry 139/17/57 of 57、eol 214 files、verify_artifact 非 deploy）；`retire_model.py` EXIT0 ALL CHECKS PASSED（旧 3 残留 10/10/1；新 4 组穷举 0：17091/10308/4380/1170；directed 全 PASS；stress 1500 rounds/2980 ops/0 errors）；`registry_model.py`、`reserve_model.py` 均 EXIT0 ALL CHECKS PASSED。

## 3. 写入范围与实际改动

| 文件 | 改动 |
|---|---|
| `plans/architecture-improvement/schema/records.txt` | 顶部 CURRENT values 重写（ok=8 partial=12 todo=2 不变；ARCH-01 单条涵盖 01a/01b/01c；01c 摘要/限制）；`ARCH-01` 五行更新：保持 `present | device-current`；`build_config`/`source_refs` 更新到当前 `npt_core.c`（1986 行/`74E30E3E…`）实读行（reserve :104-248/:250/:253/:286/:357/:435/:471-539/:559-589；ctl/状态/CLAIM_RESERVE=8/EPOCH_MAX/ACCESS_GATE :626-640；10 条 _Static_assert :659-668；claim :686-709；commit_leased :738-764；invalidate :766-791；find_stable :819-839；9.381b :866 + get_pt_ref :931-979 + 包装 :982-985；reader enter/exit :887-929；has_room/stats :995-1020；identity map :1022-1080（写 :1072）；split_publish :1104-1165；split_2mb :1167-1199；merge_gate_acquire :1209-1262；merge :1268-1411（PDE CAS :1361-1362）；writer acquire/release :1413-1461；retire_reclaim :1467-1540；page_is_large :1545-1553；split_4k_safe :1576-1630；map_page :1636-1673；set_page_perm :1674-1729（large CAS :1685-1690）；write_entry :1770-1816；exclude_self :1833-1862；cleanup :1864-1954；reserve static_assert :1983-1986；`npt.h:51/:52/:57-62/:71-79/:89-90/:139/:159/:172-183`）；`evidence_ref` 保留 M2/01a/01b 基础并增 M4-ARCH-01c-retire-{design,impl,review,gates,device-20261220}.md、evidence-M4-ARCH-01c-20261220/、m4/retire_model.py、retire_model_output.txt、M4-ARCH-01c-citation-sync{,-f1repair}.md；`artifact_id=build_20261220_082420+1E270791…+bin/artifact_manifest.json`；`limitations` 写入 01c 机制/t27 F1/F2/模型/门禁/实机读数/全部限制（实机仅正常路径；并发读者/延迟回收/GATE 竞争/句柄归还/有界失败未内核触发；fail-closed；merge 延迟释放依赖 PASSIVE 调用；256 RETIRING 满 split 拒绝；BROKEN quarantine 故意隔离；`island_entry_check` 预算 55→57 为 captain 批准、+4 真实入口、宏已删；F2 CLAIM_RESERVE=8/SP_COMMIT_FAIL 受控泄漏；模型不建模弱内存/TLB/硬件 A/D/原始 PT 写者；F3/residual/owner-phase 待办）；`next_action=ARCH-02a 上下文原语（读 m2/ARCH-02-vmexit-context.md 与 README M4）→ ARCH-02b/c` + 后续项；`rollback_ref` 增 `work/device-arch01c/yghv_pa.0811C5C2.backup.sys`、`work/m4-arch01c/backup` 等并保留更早备份与回退须改 image-hash 提醒。TOTAL/GROUP 行原值即符合（ENG 1/6、DEF 6/4、ARCH 1/2/2）。 |
| `plans/architecture-improvement/README.md` | 顶部计划状态：补 ARCH-01c 完成（t21 设计、t22 实现、t23 第一轮 F1/F2→t27 修复→第二轮 PASS、t24 构建门禁、captain 08:30–08:33 实机 PASS、最终部署 1E270791…/329,088；ARCH-02a–c 尚未开始；ok=8 partial=12 todo=2）；最近同步 08:38；§1.2 ARCH-01 行链接更新当前锚点（reserve#L104、take#L286、give_back#L357、registry#L626、split#L1167、merge#L1268、retire_reclaim#L1467）并写明 01a+01b+01c 已完成及剩余/限制；ARCH-01b 记录小节末尾加“时点说明”横幅（原文保留）；新增「M4 执行记录（ARCH-01c…）」L416–471（实现、t23 两轮复审与 t27 F1/F2 修复、t24 模型/构建/门禁、captain 实机读数、局限 1–6、回退与记录）；§7 入口改为下一步 ARCH-02a 上下文原语（读 m2/ARCH-02-vmexit-context.md）。README 565→624 行。 |
| `docs/HANDOFF.md` | **未改 image-hash 行**（保持 captain 的 `1e270791…`）；L8073 原 06:48 ARCH-01b 部署口径块更新为 08:33 ARCH-01c 口径（当前 `bin==C:\yghv_pa.sys==1E270791…`/329,088、`BUILD_ID=20261220_082420`、`-DeployCheck` PASS、STOPPED、boot 00:33:37 未变、上一版 0811C5C2 备份 `work/device-arch01c/yghv_pa.0811C5C2.backup.sys`、更早备份路径、实机报告、限制与 island_entry 预算 57 说明），原 ARCH-01b 口径原文保留为「上一版时点记录（历史，已被上条取代）」；其余未动（t28 的 npt 行号引用仍有效）。8137→8139 行。 |
| `docs/HANDOFF_NEXT_SESSION.md` | 重写为 08:37 同步版（97 行）：当前事实（1E270791 部署/STOPPED/HEAD/源码哈希/records/ARCH-01/03 状态）、M0–M4 完成表（ARCH-01c 详条）、踩坑 10 条（M3 0xCE 旧事件、行号锚点清单与 F1 修复后映射、basename 备份陷阱、部署/image-hash、ARCH-01c 关键机制、F1/F2 教训与预算 57、01c 限制与未实机覆盖、M3 偏差/F2 遗留、旧坑、工程卫生）、待办表（首项 **ARCH-02a 上下文原语**，读 `m2/ARCH-02-vmexit-context.md` 与 README M4；ARCH-02b/c、F3、M3 F2 residual、ARCH-03 owner/phase、可选测试）、硬约束、工具速查、开工提示词。 |
| `plans/architecture-improvement/reports/M4-ARCH-01c-retire-impl.md` | 追加「§8 实机补证回填（t26 引用 device 报告）」：实机读数/最终部署/范围限制不变/t26 更新摘要；§1–§7 原文保留（其中“无实机验证/未部署”为当时时点）。 |
| `plans/architecture-improvement/reports/M4-ARCH-01c-records-t26.md`（新增，本文件） | t26 汇总与门禁记录。 |

未触碰：任何源码（`YuanGuardHV/hv/**`、`build.bat`、`tests/island_entry_check.ps1`）、检查器、`YuanGuardHV/bin/**`、`C:\yghv_pa.sys`、`logs/**`、`work/**`、`reports/evidence-*`、`docs/PLAN.md`（t28 已同步，t26 未改）、`plans/architecture-improvement/m2/*`、`.gitignore`、`.agent-teams/`。未 commit、未 push。

## 4. `records.txt` 计数核对

- `TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`（与 t19 相同）；`GROUP ENG total=7 ok=1 partial=6 rejected=0 todo=0`；`GROUP DEF total=10 ok=6 partial=4 rejected=0 todo=0`；`GROUP ARCH total=5 ok=1 partial=2 rejected=0 todo=2`。
- `ARCH-01 present/device-current` 计入 ok（1 条）；`ARCH-03 partial/device-current` 显示 PART 不计入 ok；`ARCH-02` static PART；`ARCH-04/05` absent todo。未新增/删除记录；任务文字“应 ok=9 partial=11”与单条 ARCH-01 规则不符，按 validate-plan 实算结果写入（见顶部说明）。
- 关键字段：`artifact_id=build_20261220_082420+1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A+bin/artifact_manifest.json`；`next_action` 首项 ARCH-02a。

## 5. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；最终一次 `collected_at_local` 见 §6 |

- 引用计数相对 t28 末态（123 citations/122 resolved/1 `[HIST]`/27 fenced）为 total +5、resolved +5、fenced +1、`[HIST]` 不变：来自重写的 `docs/HANDOFF_NEXT_SESSION.md` 新增的真实有效引用（`island_entry_check.ps1:30`、`control_device.c:5408`、`protect.c:387`、`yghv_pt.c:1386`、`yghv_pt.c:1382`、`build.bat:148` 等；每处均已实读或由 t23/t24 报告确认行非空，检查器全部 resolved），以及一处围栏内文本示例；未新增未解析/越界/空行引用。
- 改后哈希（最终）：`docs/HANDOFF.md` 8139 行 `2AFAF42D50079FE7047AD68BEC3D47B5A7A18E7355B6FBF40B5E2283373645C1`（mtime 08:36:13）；`docs/PLAN.md` 未动 `865284D3…BE18`；`docs/HANDOFF_NEXT_SESSION.md` 97 行 `EC4E2D9C9C4E221CDAFD5A3EB12A2DBC454A18E5D5F1E752F405C26F169CDB55`（08:37:23）；`README.md` 624 行 `277754A9…830D`（08:35:30）；`records.txt` 148 行（mtime 08:34:14）；`M4-ARCH-01c-retire-impl.md` 212 行 `AD61A4DE…1CA4`（08:37:41）。

## 6. 仍存限制与未做事项

- ARCH-01 `device-current` 覆盖 01a/01b/01c 的正常加载/运行/卸载；01c 实机只验证正常路径，并发读者/延迟回收/GATE 竞争/句柄归还/有界失败未内核触发，由 `retire_model.py`（4 组穷举 0 违规、directed 全 PASS、stress 1500/2980/0）、`registry_model.py`、`reserve_model.py`、t23 两轮复审与静态门禁覆盖；模型不建模弱内存/TLB shootdown/硬件 A/D 并发/原始非 API PT 写者。
- fail-closed：reader 槽 256 满/writer busy 或满/epoch 耗尽/retire 不安全 → `STATUS_RETRY`/`STATUS_INSUFFICIENT_RESOURCES`/0（部分 `(void)` 调用点失败即该次操作未生效）；merge 延迟释放依赖 PASSIVE reclaim 调用（PASSIVE IOCTL 入口 / PASSIVE merge 后），读者长期不退出则页/槽滞留 `RETIRING`；256 RETIRING 满时新 split 按 `g_npt_pt_reg_full` 拒绝，reclaim 后恢复；`BROKEN` quarantine 故意隔离不自动恢复；F2 `SP_COMMIT_FAIL` 异常 seq/bad 受控泄漏需后续 merge/cleanup（正常不触发）；`island_entry_check.ps1:30` 预算 55→57 为 captain 批准的显式变更（+4 真实入口，宏已删），再新增岛入口需重新报备。
- 仍待办：ARCH-02a 上下文原语（读 `m2/ARCH-02-vmexit-context.md` 与 README M4）→ ARCH-02b 纯解码/适配器 → ARCH-02c 遥测；F2/F3 相关后续、M3 F2 失败 Exit residual VPD/shared 清理（另开小项）、ARCH-03 正式 owner/phase 元数据台账。
- t26 未改源码/bin/部署、未重跑构建/门禁/verify_artifact（以 t23/t24/captain 报告为准）、未执行设备操作、未 commit/push。`CURRENT.md` 末尾 "No device-current claim" 为采集器固定措辞（只读采集层），不代表 records 的 device-current 结论无据。
- `emit_current.ps1` 最终一次运行（本报告定稿后）：`collected_at_local=2026-12-20 08:39:35 +08:00`（此前 08:38:27 一次）；`HEAD 6c022807…`；`tracked_dirty (15)`；`bin_image=1E270791…/329088`；`deployed_copy=C:\yghv_pa.sys 1E270791… (match with bin)`；`service yghvpa: STOPPED`；`plan_schema_validation: PASS records=22 (exit 0)`。
