# M3 F2 镜像/部署口径记录同步（t62 / records-integrator）

- 日期：2026-12-20 16:20–16:28（本地，Asia/Shanghai）
- 角色：records-integrator（仅文档/记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 触发：fi-impl 在 t61 期间报告 `docs/HANDOFF.md:8071` image-hash 仍为 `78a080bf…` 而当前 bin/`C:/yghv_pa.sys` 已是 `058F0A7F…`/338,304，`docs_check` FAIL 1 处。t62 实读时（16:20:55）**HANDOFF image-hash 行已被更新为 `058f0a7f…`（mtime 16:20:47；推测为 captain），`docs_check` 已 PASS**；t62 仍按实况补齐部署口径块、README、NEXT 记录，并如实反映 F2 复审/实机状态。
- 写出范围：`docs/HANDOFF.md`（部署口径块追加 t62 条；image-hash 行未改）、`plans/architecture-improvement/README.md`、`docs/HANDOFF_NEXT_SESSION.md`、`docs/CURRENT.md`（emit_current 重生成）、本报告。**未改** `schema/records.txt`、`docs/PLAN.md`、任何源码/bin/部署/检查器。

## 1. 当前实读事实（16:20–16:26）

- `YuanGuardHV/bin/yuanguard_hv.sys` == `C:\yghv_pa.sys` == **`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`**，**338,304 字节**，mtime 16:07:23。map `DEF1C30159A620109965889B913A9A6C60D1DDA9AB8F15297C9DDFF17A2ADD0D`/256,789 字节（mtime 16:07:18）。
- 来源：t58 构建（`BUILD_ID=20261220_155617`）与 t60 清空 `YGHV*` 干净重建（`BUILD_ID=20261220_160324`）逐字节一致（见 `reports/M3-F2-residual-cleanup-gates.md`、`M3-F2-residual-cleanup-impl.md`）；较 ARCH-02c `78A080BF…`/335,744 **+2,560 字节**。
- `bin/artifact_manifest.json`（`B1FB1E5487F0FAB2385D8B9402E2C6CB3C6D520D5A50A84CABA9096C92E0D5E1`/1025 字节）：`generated_at=2026-12-20 16:08:54 +08:00`、image=`058F0A7F…`/338,304、map `DEF1C301…`/256,789、`tracked_dirty_count=19`，但 **`deployed` 字段仍为 `78A080BF…`（陈旧：生成于 16:08:54，早于/未随 16:07:23 的部署件刷新；实测 `C:/yghv_pa.sys` 哈希为 `058F0A7F…`）**。t62 未运行 `verify_artifact.ps1 -DeployCheck`（该脚本会重写 manifest；且属 captain/gate-runner 职责），仅如实记录该字段陈旧；若需 `-DeployCheck` PASS 结论请由 captain 执行后更新。
- `sc.exe query yghvpa` → `STATE : 1 STOPPED`；boot 实读 `2026-12-20 11:06:30` 未变；HEAD `6c022807…`；`tracked_dirty (19)`；`docs/HANDOFF.md` image-hash L8071 = `058f0a7f0afd5d4c0fb1e04fc5f71a591c781a3b8c1898a15bf1e4194eb22a4d`（mtime 16:20:47，t62 未改该行）。
- 源码（t58 后，t61 只改报告/模型，未改 C）：`yghv_hv.cpp` **9593 行** `4675CFF8…`（15:51:39）、`main.c` **6352 行** `8896A8CF…`（15:51:47）、`control_ioctl.h` 1560/`C5AE5CBE…`；t58 前备份 `work/m3f2/backup/{yghv_hv.cpp.t58pre.bak B7256A35…/9514, main.c.t58pre.bak A607EA3B…/6340}`；`work/m3f2/f2_residual_model.py`（16:18:06，445 行 `F54CCAC1…`，t61 重写版，基础 47/0、`--source` 69/0）。
- 上一版 ARCH-02c `78A080BF…`/335,744 备份：`work/device-m3f2/yghv_pa.78A080BF.before-m3f2.backup.sys`（mtime 14:00:52）与 `work/m3f2/backup/yghv_pa.78A080BF.backup.sys`（mtime 15:03:10），哈希一致实读。
- F2 报告：`M3-F2-citation-sync.md`（15:58，t59）、`M3-F2-residual-cleanup-gates.md`（16:09，t60）、`M3-F2-residual-cleanup-review.md`（16:13，m3f2-review，**verdict `needs_revision`**）、`M3-F2-residual-cleanup-design.md`（16:16，含 §11 F-01 修订 0xb）、`M3-F2-residual-cleanup-impl.md`（16:20，t58/t61）、`M3-F2-residual-cleanup-review-response.md`（16:21，t61）。**截至 16:28 未见针对 t61 修订的第二次独立复审 PASS 报告**。

## 2. 部署后实机证据（如实范围）

- `work/device-m3f2/`：`run.ps1`（16:10:32；备份旧件、复制 bin → `C:/yghv_pa.sys`、保存日志；t62 仅读取未改）、`m3f2-load.progress.log`（16:10:35，2,952 字节）、`ctlstop.ps1`（16:10:48）、`m3f2-unload.progress.log`（16:11:05，5,013 字节）、`run-fi-variant.ps1`（16:12:16，脚本存在但无对应运行日志）、`yghv_pa.78A080BF.before-m3f2.backup.sys`。已归档 `reports/evidence-M3-F2-20261220/`：`m3f2-load.progress.log` `DC29CAE13C30E6B18AED889E78FB797BD545AAF9DF709F2780B4B36F10FEB08C`、`m3f2-unload.progress.log` `732F7808CAD5D4FBCE6E82510B32F79AC9C89EE784E8C717149824FD157D40A5`。
- 加载日志关键行：`entry`、`npt: reserve pages=0x200`、`npt set ok`、`hv coexist dispatch`、`hv core barrier: created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；卸载日志关键行：`hv core reap: threads reaped=0xc`、`hv invmrun at unload=0x0`、`npt: island split refusals=0x0`、`npt: reserve pages left=0x200`、`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc reason=0x0`、`hide live at unload=0x0`、`hv live vpd at end of unload=0x0`。
- **日志中无 `pfail residual:`、`entry rollback: residual` 等失败 Exit 清理 trace，也无 FI-1..4 故障注入运行日志（`run-fi-variant.ps1` 仅脚本，无输出）**。因此现有实机证据仅覆盖**正常加载/卸载路径**，不能证明 F2 的失败加载 Exit 残留清理（VPD/MSRPM/shared 释放、幂等、live==0 闸门）已在实机生效；该部分仅由离线模型+静态复审/门禁覆盖。

## 3. F2 复审/修订状态（写入文档的如实口径）

- t60 门禁：12 项 exit0、10 模型/审计 EXIT0（当时 `f2_residual_model.py --source` 43/0、基础 36/0），但为 `needs_revision` 前版本；t61 重写模型后基础 47/0、`--source` 69/0（`work/m3f2/f2_residual_model_output.txt`、`f2_residual_model_source_output.txt`）。
- **独立复审 `M3-F2-residual-cleanup-review.md` verdict `needs_revision`**：C 源码 F2 改动本身静态通过（所有权移交/释放顺序/幂等/live==0 闸门/rollback 调用位置/正常路径零影响，无 double-free/UAF/误释放）；但验证契约与模型有实质偏差：**F-01 High**——FI-2/3/4 注入核在 `YghvHvCoreThread` 跳过 `YghvHvVirtualizeC`（`yghv_hv.cpp:8510-8537`），从未分配/登记 VPD，实际 `vpd before/freed/slots` 应为 **0xb（11）** 而非设计原写 0xc（12），`msrpm freed=1`、`shared freed=1`、调用方 `entry rollback: residual vpd freed=0xb`/`residual slots cleared=0xb`（若 devirt SSVM 预先释放 k 个则 0xb−k）；**F-02 Medium**——旧模型把创建线程数当 VPD/slots 数（12/4）掩盖 F-01、T1 自证、T11 仅扫 `yghv_hv.cpp` 未查 `main.c` 调用顺序，须补强；低级别 F-03 Low（非原子指针交接、live 自检直接扫数组、devirt free 后清静态——当前单线程 PASSIVE 安全，未来加固）、F-04..F-06 Info 记录。
- **t61（fi-impl）处置**：只改 `reports/M3-F2-*.md` 与重写 `work/m3f2/f2_residual_model.py`；设计 §11 等把验收预期改为 0xb；**未改 C 源码/镜像**（`yghv_hv.cpp` 仍 `4675CFF8…`/9593、`main.c` 仍 `8896A8CF…`/6352，bin/部署仍 `058F0A7F…`/338,304）；复审修订回应见 `M3-F2-residual-cleanup-review-response.md`。**t61 没有产生新的独立复审 PASS**，且 `needs_revision` 的复审结论在文档中仍应按“修订已提交、待复审确认”表述，不能写成复审通过或 F2 完成。

## 4. 写入内容

- **`docs/HANDOFF.md`**（8147→8149 行，LF 无 BOM，`9E47A1C8…`）：image-hash L8071 **未改**（`058f0a7f…`）；在 t57 补充条（L8074）与 13:13 历史条（L8077）之间插入 **t62 最新部署口径补充**引用块（紧接上两条的“当前部署 78A080BF…”之后，明确“覆盖上两条中‘当前部署 78A080BF…’的表述，上两条保留为该时点历史”）：当前部署 `C:\yghv_pa.sys` == `bin` == `058F0A7F…`/338,304（16:07:23；t58/t60 构建，t60 `BUILD_ID=20261220_160324` 与 t58 `155617` 一致；map `DEF1C301…`/256,789）；image-hash 已为 `058f0a7f…`；manifest `B1FB1E54…` generated 16:08:54，其 `deployed` 字段仍记 `78A080BF…` 属陈旧、以实测为准、-DeployCheck 由 captain/gate-runner 另行执行；STOPPED、boot `11:06:30` 未变、HEAD/tracked_dirty；源码 `yghv_hv.cpp` 9593/`main.c` 6352；**部署后实机证据仅 16:10–16:11 正常加载/卸载**（日志数据与无失败 trace 说明）；F2 记录状态（t58/t60/t61、复审 `needs_revision`、t61 只改文档/模型未改 C、尚无二次复审 PASS、records 未改写/F2 未标完成）；回退备份路径（`work/device-m3f2/`、`work/m3f2/backup/`）与回退后须改回 image-hash 并重跑闸门。
- **`plans/architecture-improvement/README.md`**（860→862 行，`26173D2C…`）：L5 同步 16:23；L3 末尾追加 **M3 F2（t58–t62）** 现状一句（Variant A 已实现/门禁 PASS/复审 `needs_revision`→t61 改文档与模型未改 C 尚无修订后复审 PASS；候选镜像 `058F0A7F…`/338,304 于 16:07:23 成为当前部署；仅正常路径实机日志、未做 FI-2/3/4 失败注入；F2 未记完成、records 未改写）；L860 §7 入口“当前最终部署”由 `78A080BF…` 更新为 `058F0A7F…`/338,304（t58/t60，mtime 16:07:23，t60 重建 `160324` 与 t58 `155617` 一致，map `DEF1C301…`/256,789，image-hash `058f0a7f…`，manifest `deployed` 字段陈旧以实测为准，STOPPED、boot `11:06:30`；上一版 `78A080BF…` 备份路径；F2 状态摘要）；在 M4 执行记录末尾/M5 前新增 **「M3 F2 记录同步（t62，2026-12-20 16:22）」** 条（t58 实现/t60 门禁/t61 修订/复审 `needs_revision`/t61 未改 C/无修订后复审 PASS；部署 `058F0A7F…`；仅正常路径实机日志与无失败 trace；F2 未记完成、records 未改写、未升级 device-current；`ARCH-02` 仍 partial/device-current 且 02c t56 保留 `78A080BF…` 为已验证前版；回退路径）。原文 ARCH-02c 各小节保留为 t57 时点历史。
- **`docs/HANDOFF_NEXT_SESSION.md`**（140 行，`6B7EAFF5…`，16:24 同步版）：仅更新头部同步时间、L3 阅读清单（补 `M3-F2-residual-cleanup-*` 报告）、L10 当前事实（`058F0A7F…`/338,304 为当前 bin/部署、mtime 16:07:23、t58/t60 构建、map `DEF1C301…`/256,789、image-hash `058f0a7f…`、manifest `deployed` 陈旧说明、STOPPED、boot `11:06:30`、`CURRENT.md` 16:21:37、上一版 `78A080BF…` 备份）；L13 原“t58 源码进行中/尚未构建部署”告警**整条替换为“M3 F2 状态（t58–t62，如实勿夸大）”**：源码/门禁/复审 `needs_revision`（F-01 High 0xc→0xb、F-02 Medium 模型保真度）/t61 只改文档与模型未改 C/尚无二次复审 PASS；当前部署后实机仅 16:10–16:11 正常路径日志（barrier 12/12/0 waits=1、entry rc=0、卸载 VPD before=stopped=freed=0xc、live end=0、reserve left=0x200、hide=0、invmrun=0；**无 `pfail residual:`/`entry rollback: residual` trace、无 FI-2/3/4 实测**）；F2 未记完成、records 仍 t57 状态（DEF-05/ARCH-03 的 residual cleanup 仍待办、未升级 device-current）。其它 t57 内容（ARCH-02c 性能/实机、t59 行号等）保持，唯一下一版需在 F2 复审/实机后由后续任务刷新。
- **`docs/CURRENT.md`** 由 `emit_current.ps1` 重生成（17 行，`3DD456F5…`）：`collected_at_local: 2026-12-20 16:26:20 +08:00`、HEAD `6c022807…`、`tracked_dirty (19)`、bin_image `338,304` bytes mtime `16:07:23` sha256 `058F0A7F…`、deployed_copy `058F0A7F…`（match with bin）、服务 STOPPED、records=22 PASS。
- **未改**：`schema/records.txt` 保持 t57 状态（`D1E5789C…`）——t57 写的是 ARCH-02 的 02c 性能达标保留（已核实无误）；F2 相关限制在 DEF-05/ARCH-03 等条目仍为待办（t62 未改，因复审 `needs_revision` 未通过且无 F2 失败注入实机证据；升级/收口留待复审通过后任务）；`docs/PLAN.md` 未动（t59 已同步行号 `E25A2EE0…`）；源码/bin/manifest/部署/检查器未动。

## 5. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `133 citation(s) in 5 document(s); 132 resolved to a real, non-blank line; 1 line(s) marked [HIST], 32 inside fenced blocks`；`[PASS] citations`；自检 6 项全 PASS；既有 `[INFO]` 同名歧义非失败 |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；见上 |

- 改动前基线（16:20:55 实读）：docs_check 已 PASS（image-hash L8071 已被改为 `058f0a7f…`）、source_citation PASS（133/132）、validate-plan PASS records=22；fi-impl 报告中的 docs_check FAIL 是 16:20:47 之前的旧状态。
- 改后文件哈希：`docs/HANDOFF.md` 8149 行 `9E47A1C894A51DD6E10456E3F9C02EBFEDC918515BFC52F9751977FECE72A4C3`（486,407 字节，mtime 16:23:54，LF 无 BOM）；`plans/architecture-improvement/README.md` 862 行 `26173D2CBD4697CE40D183789A3F29E54FE4C70C8C9856C6F4D9319DF7B581EE`（212,558 字节，mtime 16:24:48）；`docs/HANDOFF_NEXT_SESSION.md` 140 行 `6B7EAFF554247BC72B75C2C6A6FC9A43FE7D4085691DF42979832CD9A23657DE`（69,568 字节，mtime 16:25:36）；`docs/CURRENT.md` 17 行 `3DD456F506CD68091E179CE720216847D8AE1A028106EB26490B037C064C22ED`（19,475 字节，mtime 16:26:20）；`schema/records.txt` 未动 `D1E5789C…`（148 行）；`docs/PLAN.md` 未动 `E25A2EE0…`（588 行）。

## 6. 备注与后续

- 给 fi-impl：t61 报告/模型改动本身未触发任何 docs 失败；image-hash 行在 16:20:47 已由 captain 更新为 `058f0a7f…`；t62 已补部署口径块并把 README/NEXT 从“t58 未构建/未部署”更新为“当前部署 `058F0A7F…`/338,304、F2 复审 `needs_revision` 待修订后复审/FI 实测”。
- 给 captain/gate-runner：`bin/artifact_manifest.json` 的 `deployed` 字段仍为 `78A080BF…`（陈旧）；如需要请运行 `verify_artifact.ps1 -DeployCheck`（会重写 manifest）或让 captain 按流程刷新。t62 未执行。
- **F2 记录收口（未做，留待后续）**：records 的 DEF-05/ARCH-03 等 `failed-exit residual VPD/shared cleanup` 待办未改写、F2 未标完成；须待 (1) 针对 t61 修订的独立复审结论（若仍需修订则继续修文档/模型），(2) 若声称实机修复则需另行确认的 FI-2/3/4 失败注入实机验证（当前仅正常路径），再由记录任务按实况更新 records/README/部署口径。切勿把正常路径日志写成 F2 失败路径已验证。
- **回退基线**：上一版已验证 ARCH-02c `78A080BF…`/335,744 备份 `work/device-m3f2/yghv_pa.78A080BF.before-m3f2.backup.sys`（同 `work/m3f2/backup/yghv_pa.78A080BF.backup.sys`）；回退部署后须把 HANDOFF image-hash 改回 `78a080bf…` 并重跑 `verify_artifact -DeployCheck`/`docs_check`/`emit_current`。t57 的 ARCH-02c 性能达标保留结论仍有效（`78A080BF…` 为已验证前版；现部署被 F2 候选镜像取代）。
- 未 commit/push、未改 `.gitignore`、未执行设备操作。
