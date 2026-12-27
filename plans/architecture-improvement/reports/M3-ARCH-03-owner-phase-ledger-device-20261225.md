# M3 ARCH-03 实机报告：正式 owner/phase 元数据台账（正常路径 + FI-2/FI-3/FI-4 复验）（2026-12-25）

- 日期：2026-12-25 19:12–19:22（Asia/Hong_Kong）；执行：captain（lead）在本机执行（fi-impl/fi-designer 的 dsh-opencode-go 订阅到期 PERMISSION_DENIED，t67 由 captain 接管完成构建与收尾）。
- 证据类别：**实机验证**（正常路径 + 新源码影子 FI-2/FI-3/FI-4 失败注入复验）。
- 镜像：`0FA2281DF03C0DC670E1B1034544AFD5AD4C800BD4B7E56F8EF3F97A845C3972`（338,304 字节；BUILD_ID=20261225_190518，Build SUCCESS；map C03B1F95…/256,789；manifest 4243E09C… 19:09:22）。最终部署 `bin == C:\yghv_pa.sys == 0FA2281D…`/338,304（`verify_artifact.ps1 -DeployCheck` PASS，manifest 刷新 0174FBC6… 19:12:50）；`docs/HANDOFF.md` image-hash 行 `0fa2281d…`。
- 源码：main.c ADBAB81F…/6481 行（+129 相对 t65pre，含 t67 复审修复：hv_notify owner→main.c、删 9 行无效汇总 trace）；tests/resource_ledger_check.ps1 A724B9B1…/393 行；tests/run_source_checks.ps1 4ED4F109…/559 行；yghv_hv.cpp 4675CFF8…/9593 行未变；模型 work/m3arch03/resource_ledger_model.py 4FB3D07B…/RESOURCE_LEDGER_MODEL pass=138 fail=0。
- 前序部署备份：`work\device-arch03\yghv_pa.058F0A7F.before-arch03.backup.sys`（M3 F2 已实机通过件 058F0A7F…/338,304）；当前基线备份 `work\device-arch03\yghv_pa.0FA2281D.baseline.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M3-ARCH-03-20261225/`（arch03-load/unload、fi2/fi3/fi4.progress.log）。

## 1. 正常路径实机验收（19:12，镜像 0FA2281D…）

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 | STOPPED；bin=`0FA2281D…`/338,304，deployed=`058F0A7F…`/338,304；boot 2026-12-25 18:48:25 | PASS |
| 部署候选 + `sc start` | deployed=`0FA2281D…`；exit 0，`STATE : 4 RUNNING`（2 秒、5 秒后仍 RUNNING） | PASS |
| 加载日志 | `entry`、`npt_init ok`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b26000`、`YuanGuardHV_4b211fd3`、`hv coexist dispatch`、`hv notify reg rc=0`、`hv core barrier: created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| 注册表/控制面 | `DeviceName=YuanGuardHV_4b211fd3`；state/mem-view/mem-engine/mem-bp 全 exit 0 | PASS |
| `sc stop` + 卸载 | exit 0 → STOPPED；reap 12/0；live core threads left=0；invmrun=0；VPD residual before=stopped=freed=0xc；slots cleared=0xc；reserve pages left=0x200；hide live=0；live vpd at end=0；设备名移除；无新 1001/6008；boot 18:48:25 未变；最新 dump 旧 12/20 00:33:55 | PASS |

## 2. FI-2 / FI-3 / FI-4 失败注入复验（新源码影子 D:\yuanguard_fi4，19:18–19:21）

影子构建（logs/run_fi_shadow_build.ps1，VARIANT=1 + FI=2/3/4 + CORE=1 + STEP=206 + COEXIST=1 + GNPT=1；真实 bin/deployed 未动）：fi2 `A5EC2AA473D1DCF55F568446F86550BAF991F83AF56BBAD3F5DBA5485819B4A6`/338,304（BUILD_ID=20261225_191324_fi2）、fi3 `DCFF8F813CC02075959953B4F16E8FBF614EECD3D0FCFA9EFBBF8B5C9F282091`/338,304、fi4 `804F1890C18B6FAC6B2EDF076F6DF605685EDBDE4AFCE8D3BC55B6BD34878431`/338,304，均 Build SUCCESS（exit 0）、real_artifacts_unchanged=True。每个变体测后已恢复基线 `0FA2281D…`；boot 始终 2026-12-25 18:48:25 未变；系统 1001/6008 无新事件；无新 Minidump/MEMORY.DMP。

| 场景 | 既有判据读数 | 新增 F2 trace（保留） | 判定 |
|---|---|---|---|
| **FI-2（core-fail）** | `sc start` 31；barrier created=0xc ready=0x8 failed=1 waits=0（注入核先失败，其余核退出时序）；pfail asked/stopped=0xc；Exit reap 0xc/0x0；`hv entry rc=0xc0000001`；rollback reap 0/0 live=0 | `pfail residual: vpd before=0xb, vpd freed=0xb, vmcb slots cleared=0xb, msrpm freed=1, shared freed=1, live core threads=0`；`entry rollback: residual vpd freed=0xb, residual slots cleared=0xb`；无 refused | **PASS** |
| **FI-3（barrier-timeout）** | `fi: barrier stall core idx=1` → `barrier timeout released idx=1`；barrier created=0xc ready=0xb failed=0 waits=0x2710；Exit reap 0xc/0x0；`hv entry rc=0xc00000b5`；rollback live=0 | 同上 0xb 全套（before/freed/slots=0xb、msrpm=1、shared=1、live=0；entry rollback 0xb/0xb） | **PASS** |
| **FI-4（stop-ack-shortfall）** | `pfail: cores asked to leave=0xc / reported stopped=0xb / not all stopped, teardown deferred=0x1 / live core threads=0xc`；`hv entry rc=0xc0000001`；rollback reap 0xc/0x0 → live=0 | rollback 阶段 `pfail residual: vpd before=0xb, vpd freed=0xb, vmcb slots cleared=0xb, msrpm freed=1, shared freed=1, live core threads=0`；`entry rollback: residual vpd freed=0xb, residual slots cleared=0xb`；无 refused、无 rollback deferred | **PASS** |

说明：注入核（core index 1）在 YghvHvCoreThread 的 YGHV_FAULT_INJECT_CORE 分支跳过 YghvHvVirtualizeC，不分配/登记 VPD，故 12 线程中仅 11 核有 VPD → before/freed/slots cleared=0xb（created=0xc 是线程数）。FI-4 的 stopped=0xb/deferred=1 与 12/20 的 stopped=0xa/deferred=2 同属“非全部 stopped、deferred 非零”的既有判据范围（时序差异，rollback 后 live=0、0xb 全套一致）。台账为元数据仪表，不改变清理行为；正常路径与 FI 行为与 F2 验收时一致。

## 3. 复审修复链（t64→t67）

- t64 实施（main.c 6490 行 CF12A485…）→ t65 docs 计数同步（48/178/122、tests 50）→ t66 独立门禁（重建 172251 镜像 4CE1EDA2…/338,816）→ 独立复审 arch03-review **needs_revision**（F1 Medium：门禁未校验实际回滚块次序+注释可绕过；F2 Low：hv_notify owner 不实；F3 Low：汇总 trace 死代码；Info-1..5）→ t67 修复（main.c ADBAB81F…/6481；resource_ledger_check.ps1 A724B9B1…/393：实际 guarded 块按 rollback_order 严格递增、剥 C 注释/字符串、block-swap 与 comment-out 自检；模型 4FB3D07B…/138/0）→ t68 docs 行号同步（PLAN 6073→6064、6124→6115；HANDOFF 2846/6716）→ captain 接管构建 BUILD_ID=20261225_190518（新镜像 0FA2281D…/338,304）→ 报告 `M3-ARCH-03-owner-phase-ledger-review-response.md` → 本实机报告。
- 注：arch03-review 的 F1/F2/F3 与 Info 的逐条修复已写入 review-response；本轮未再启动独立复审子智能体（成员/子智能体 provider 订阅到期），但 captain 独立复跑全部门禁与模型并实机验证。

## 4. 最终状态与回退

- 最终 `bin == C:\yghv_pa.sys == 0FA2281DF03C0DC670E1B1034544AFD5AD4C800BD4B7E56F8EF3F97A845C3972`（338,304 字节，`-DeployCheck` PASS），服务 `yghvpa` STOPPED；`docs/HANDOFF.md` image-hash `0fa2281d…`；`validate-plan PASS records=22`、docs_check/source_citation PASS、emit_current 已刷新（19:12）。
- 回退：上一版 `058F0A7F…`/338,304 备份 `work\device-arch03\yghv_pa.058F0A7F.before-arch03.backup.sys` 与 `work\device-m3f2\yghv_pa.058F0A7F.after-normal.bak.sys`；源码回退 `work\m3arch03\backup\{main.c.t65pre.bak, main.c.t68pre.bak, resource_ledger_check.ps1.t65pre.bak, run_source_checks.ps1.t65pre.bak}`（回退部署须同步 HANDOFF image-hash 与 docs 计数 47/171/120、tests 49，并重跑 -DeployCheck/docs_check/emit_current）。

## 5. 证据与局限

- 证据：`evidence-M3-ARCH-03-20261225/` 五文件——arch03-load.progress.log `BF90B19D…`(2952)、arch03-unload.progress.log `F3D65EF9…`(5013)、fi2.progress.log `B28106E2…`(5216)、fi3.progress.log `258AA149…`(4141)、fi4.progress.log `A4DD26C2…`(5228)；影子摘要 `D:\yuanguard_fi4\m3-fi*\logs\*.summary.json`。
- 局限：实机仅覆盖正常路径与 k=0 主路径 FI-2/3/4；SSVM 预释放 k>0、真实 liveNow!=0 deferred 保留、S0 resume 失败路径未上机；台账为元数据仪表（g_res_phase 无锁仅 PASSIVE 单线程写），不改变清理行为；门禁为文本/结构解析，模型为手写镜像非编译执行证据；独立复审后的二次独立复审未重跑（provider 到期），由 captain 独立门禁/模型/实机复核替代，需如实记录。
