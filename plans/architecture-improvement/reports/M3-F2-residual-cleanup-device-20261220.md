# M3 F2 实机报告：失败加载 Exit 残留清理（Variant A rollback-only）实机验收（2026-12-20）

- 日期：2026-12-20 16:10–16:31（本地，Asia/Shanghai）；角色：captain（lead）在本机执行。
- 证据类别：**实机验证（device-current 覆盖）**——候选镜像正常路径 + 新源码 FI-2/FI-3/FI-4 三个失败注入变体实测通过。
- 候选镜像：`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`（338,304 字节；t58 构建 BUILD_ID=20261220_155617，t60 独立干净重建 BUILD_ID=20261220_160324 逐字节一致；map `DEF1C301…`/256,789）。最终部署 `bin == C:\yghv_pa.sys == 058F0A7F…`/338,304（`verify_artifact.ps1 -DeployCheck` PASS，manifest `30444399…` 16:31:17 已刷新）；`docs/HANDOFF.md` image-hash 行 `058f0a7f…`。
- 源码：`yghv_hv.cpp` 9593 行 `4675CFF8…`（+79）、`main.c` 6352 行 `8896A8CF…`（+12）；仅改这两文件；`island_entry 140 funcs/57 doors/60 budget`、`exit_rip_contract` PASS；模型 `F2_RESIDUAL_MODEL` 基础 47/0、`--source` 69/0（t61 修订后）。
- 前序部署备份：`work\device-m3f2\yghv_pa.058F0A7F.after-normal.bak.sys`（058F0A7F…/338,304）、`yghv_pa.78A080BF.before-m3f2.backup.sys`（ARCH-02c 78A080BF…/335,744）；t58pre 源码备份 `work\m3f2\backup\`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M3-F2-20261220/`（m3f2-load/unload.progress.log、fi2/fi3/fi4.progress.log）。

## 1. 正常路径实机验收（候选镜像 058F0A7F…，16:10–16:11）

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 | STOPPED；bin=`058F0A7F…`/338,304，deployed=`78A080BF…`/335,744；boot 11:06:30 | PASS |
| 部署候选 + `sc start` | deployed=`058F0A7F…`；exit 0，`STATE : 4 RUNNING`（2 秒、5 秒仍 RUNNING） | PASS |
| 加载日志 | `entry`、`npt_init ok`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b12000`、`YuanGuardHV_1ab4a063`、`hv coexist dispatch`、`hv notify reg rc=0`、`hv core barrier: created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| F2 清理 trace（正常路径） | `pfail residual|entry rollback: residual` 行计数 **0**（新增清理路径未被误触发） | PASS |
| 注册表/控制面 | `DeviceName=YuanGuardHV_1ab4a063`；state/mem-view/mem-engine/mem-bp 全 exit 0 | PASS |
| `sc stop` + 卸载 | exit 0 → STOPPED；reap 12/0；live core threads left=0；invmrun=0；VPD residual before=stopped=freed=0xc；slots cleared=0xc；reserve pages left=0x200；hide live=0；live vpd at end=0；设备名移除；无新 1001/6008；boot 11:06:30 未变；最新 dump 旧 00:33:55 | PASS |

## 2. FI-2 / FI-3 / FI-4 失败注入实机验收（新源码影子变体，16:27–16:30）

影子构建（`D:\yuanguard_fi3`，`logs/run_fi_shadow_build.ps1`，VARIANT=1 + FI=2/3/4 + CORE=1 + STEP=206 + COEXIST=1 + GNPT=1，真实 bin/deployed 未动）：fi2 `BA9CCB7D…`/338,304（BUILD_ID=20261220_162211_fi2）、fi3 `4170204D…`/338,304、fi4 `58A07F2F…`/338,304，均 Build SUCCESS（exit 0）、real_artifacts_unchanged=True。每个变体测后已恢复基线 `058F0A7F…`；boot 始终 `2026-12-20 11:06:30` 未变；系统 1001/6008 无新事件；无新 Minidump/MEMORY.DMP。

| 场景 | 既有判据（保留） | 新增 F2 判据实测 | 判定 |
|---|---|---|---|
| **FI-2（core-fail）** | `sc start` 失败（31）；barrier created=0xc ready=0xb failed=1 waits=1；pfail asked/stopped=0xc；Exit reap 0xc/0x0；`hv entry rc=0xc0000001`；rollback reap 0/0；live=0 | `pfail residual: vpd before=0xb, vpd freed=0xb, vmcb slots cleared=0xb, msrpm freed=1, shared freed=1, live core threads=0`；`entry rollback: residual vpd freed=0xb, residual slots cleared=0xb`；无 `refused`；无第二次非零 freed | **PASS** |
| **FI-3（barrier-timeout）** | `fi: barrier stall core idx=1` → `barrier timeout released idx=1`；barrier created=0xc ready=0xb failed=0 waits=0x2710；Exit reap 0xc/0x0；`hv entry rc=0xc00000b5`；rollback live=0 | 同上 0xb 全套（vpd before/freed/slots=0xb、msrpm=1、shared=1、live=0；entry rollback residual vpd/slots=0xb）；无蓝屏 | **PASS** |
| **FI-4（stop-ack-shortfall）** | `pfail: cores asked to leave=0xc / reported stopped=0xa / not all stopped, teardown deferred=0x2 / live core threads=0xc`；`hv entry rc=0xc0000001`；rollback reap 0xc/0x0 → live=0 | **rollback 阶段** `pfail residual: vpd before=0xb, vpd freed=0xb, vmcb slots cleared=0xb, msrpm freed=1, shared freed=1, live core threads=0`；`entry rollback: residual vpd freed=0xb, residual slots cleared=0xb`；无 `refused`；无 rollback deferred | **PASS** |

说明：注入核（core index 1）在 `YghvHvCoreThread` 的 `YGHV_FAULT_INJECT_CORE` 分支跳过 `YghvHvVirtualizeC`，不分配/登记 VPD，故 12 线程中仅 11 核有 VPD → 正确读数 `before/freed/slots cleared = 0xb`（`created=0xc` 是线程数）。旧 FI 变体（`D:\yuanguard_fi`）为旧源码不可用，本次用新源码新基目录重建。

## 3. 复审与修订历史（如实）

- **首次独立复审（m3f2-review）verdict = needs_revision**（`M3-F2-residual-cleanup-review.md`，169 行）：**C 代码静态复审通过**（所有权、幂等、live==0 闸门、释放顺序、main.c 调用点、正常路径零影响均成立，无 C 层 double-free/UAF/误释放）。F-01 High：设计/验收预期 0xc 错（应为 0xb）；F-02 Medium：f2_residual_model.py 保真度问题；F-03..F-06 Low/Info 观察。
- **t61 修订（未改 C 源码）**：设计文档改为 0xb 预期（§11 修订记录）；重写 f2_residual_model.py（created 与 vpd/slots 分离、T1 真实迁移、拒绝路径 slots_out=0、T11/T12 源码审计含 main.c 调用点顺序与先清静态再 free）；基础 47/0、--source 69/0；F-03..F-06 写入实现报告 §5 与 `M3-F2-residual-cleanup-review-response.md`。
- **二次核验（m3f2-rereview）verdict = needs_revision（仅模型/文档，不是 C 功能退回）**（`M3-F2-residual-cleanup-rereview.md`，199 行）：
  - F-01 主路径读数（k=0）已确认正确；C 源码原因核实无误；F-02 大部分已修；F-03..F-06 已记录。
  - **F-07 Medium**（F-02 残留）：模型 T7 对 SSVM 预释放 k>0 的 slots oracle 错——C 的 `SvDevirtualizeProcessor` 对 SSVM 核只 `yghv_hv_unregister_vpd` + `SvFreePageAlingedPhysicalMemory`，**不清 `g_yghv_hvCoreVmcbPa[]`**；真实 helper 在 k>0 预释放后 `before=freed=11-k` 但 `slots cleared=11`（`free_residual_vpd` 清所有原先非零槽）。只影响模型的可选 k>0 变体（本次实机 k=0 主路径实测 0xb 套件吻合、不受影响）；修法只改模型/报告（去掉 `_unregister_free_one_vpd` 清槽，T7 断言 `freed=before=11-k`、`slots=11`；k=0 全 0xb 不变）。
  - **F-08 Low**：T11/T12 文本审计切片 fail-open（缺锚点时静默少项但仍 exit 0）；当前源码锚点齐全故当前 69/0 有效，建议加存在性断言缺失即 fail 并注明为文本烟雾审计。
  - **F-09/F-10/F-11 Low/Info**：设计 §6.3/§11 在 k>0 时“before 仍 0xb”措辞错（应 0xb-k）；§3.2 与 main.c 注释仍写“no-op for FI-1”与全 0 trace 冲突；设计 §6.1 测试编号 T1–T11 与实际模型 T1–T12 不对应；模型 `normal_unload:188` 有 `or True` 恒真断言；§0/§4 为设计前基线旧哈希/行号。
- **处置**：C 源码/镜像不动（保持已验证 `058F0A7F…`）；模型/文档修订在 t64 进行（fi-impl），完成后由 captain/records 更新 `rereview` 状态备注。**实机验收主路径（k=0）与 C 行为依据 F-01/F-07 分析及本次 FI-2/FI-3/FI-4 实测 0xb 套件成立**；F-07 只涉及离线模型对“SSVM 预释放 k>0”这一未在实机触发的可选情形之期望，不否定本轮结果。

## 4. 最终状态与回退

- 最终 `bin == C:\yghv_pa.sys == 058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`（338,304 字节，`-DeployCheck` PASS），服务 `yghvpa` STOPPED；`docs/HANDOFF.md` image-hash `058f0a7f…`；`validate-plan PASS records=22`、docs_check/source_citation PASS（t62 复跑）。
- 回退：上一版 ARCH-02c `78A080BF…`/335,744 备份 `work\device-m3f2\yghv_pa.78A080BF.before-m3f2.backup.sys` 与 `work\perf-02c\`；源码回退 `work\m3f2\backup\yghv_hv.cpp.t58pre.bak`（`B7256A35…`/9514）+ `main.c.t58pre.bak`（`A607EA3B…`/6340），回退部署须同步改 HANDOFF image-hash 并重跑 `-DeployCheck`/docs_check/emit_current。

## 5. 证据与局限

- 证据：`evidence-M3-F2-20261220/` 六文件——m3f2-load.progress.log `DC29CAE1…`(2952)、m3f2-unload.progress.log `732F7808…`(5013)、fi2.progress.log `19C0E40A…`(5216)、fi3.progress.log `7181F670…`(4141)、fi4.progress.log `23C04DC6…`(5228)；影子构建摘要 `D:\yuanguard_fi3\m3-fi*\logs\*.summary.json`。
- 局限：实机仅覆盖 k=0 主路径（FI-2/3/4）；SSVM 预释放 k>0、真实 `liveNow!=0` deferred 保留分支、S0 resume 失败路径（`SvPowerCallbackRoutine`，Variant A 不覆盖）未上机；正常卸载的 shared/MSRPM 相邻旧缺口（设计 §2.4 观察）本项未改（正常卸载读数与旧版一致，VPD before=stopped=freed=0xc）；模型为手写 Python 镜像非编译执行；变异/并发不在本轮范围。**
