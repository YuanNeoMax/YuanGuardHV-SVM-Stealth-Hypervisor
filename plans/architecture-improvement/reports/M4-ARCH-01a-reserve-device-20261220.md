# M4 ARCH-01a 实机报告：reserve 代际无锁栈改造（2026-12-20）

- 日期：2026-12-20 05:39–05:44（本地，Asia/Shanghai）
- 角色：captain（lead）在本机执行；用户目标轮次已授权“从 M3 开始，每个阶段自主验收…自己点确认、自己审核审查”。
- 证据类别：**实机验证（device-current，本轮实际镜像）**。
- 镜像：`bin\yuanguard_hv.sys` = `43E7226F7923662F8561D99CCC9850E787CBD03EB288C6D7B1E7E7D0374926AE`（321,920 字节，BUILD_ID=20261220_053119，`verify_artifact.ps1 -DeployCheck` PASS，最终部署到 `C:\yghv_pa.sys`）。
- 前序镜像：M3 基线 `D49DA108…`（320,384）测试前备份于 `work\device-arch01a\yghv_pa.D49DA108.backup.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M4-ARCH-01a-20261220/`（原始日志同时保留在 `work\device-arch01a\`）。
- 架构改动概要：`hv/arch/npt_core.c` reserve 区改为带代际标签的无锁空闲栈（head 64 位：54 位 tag + 10 位槽索引，NIL=0x3FF；槽状态 EMPTY/FREE/TAKEN/RETIRED/RETURNING；take 单次 CAS pop→gen++/TAKEN；give_back 以 8 字节对齐 gen 字 CAS(g→g+1) 原子认领，失败 REJECTED 零写入，仅 win 者 RETURNING→复核→FREE→CAS push，异常/满栈/tag 回绕仅置 RETIRED+pending 位，岛内不 free；reclaim_retired 仅 PASSIVE 在 topup/release 中调用；topup 仅 PASSIVE 对 EMPTY 槽分配并 CAS 压栈；release 仅释放 FREE/RETIRED，TAKEN 交 npt_cleanup，幂等）。merge/`pt_reg` 集成按设计不在本轮（见限制）。

## 1. 实机步骤与读数

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 STOPPED 确认 | `STATE : 1 STOPPED`；备份 D49DA108…/320,384 | PASS |
| 部署候选镜像 | `C:\yghv_pa.sys` = 43E7226F…/321,920（经 bin 复制，服务 STOPPED） | PASS |
| `sc start yghvpa` | exit 0，`STATE : 4 RUNNING` | PASS |
| 加载日志 | `npt_init ok`、`npt: reserve pages=0x200`（512）、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b37000`、`dev: link name = YuanGuardHV_36d2f09e`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| 注册表 DeviceName | `YuanGuardHV_36d2f09e`（与日志一致） | PASS |
| `yghv_ctl.ps1 state` | exit 0：`active=0 pid=0 page_count=0` | PASS |
| `yghv_ctl.ps1 mem-view` | exit 0：`ready=0 main=0xC7B37000 alt=0xC7DFE000 pages=0 observers=0 to_alt=0 to_main=0 failures=0 not_ready=0 lazy_init=0` | PASS |
| `yghv_ctl.ps1 mem-engine` | exit 0：`selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0 pa reads=0...` | PASS |
| `yghv_ctl.ps1 mem-bp` | exit 0：`count=0 hits=0 recorded=0 refusals=0 missed=0`、`by mode: npf=0 int3=0 dr=0`、`shadow leaf flips=0` | PASS |
| `sc stop yghvpa` | exit 0，`STATE : 1 STOPPED` | PASS |
| 卸载日志 | `regchan handled/replies/reenters/rejects=0`；`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`hv invmrun at unload=0x0`、`host rsp mismatch=0`；**`npt: reserve pages left=0x200`（512 全部回收，含被归还的槽）**；`npt: island split refusals=0x0`、refills=0、refill fails=0、skips=0；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`hv live vpd after clear=0x0`、`hv live vpd at end of unload=0x0` | PASS |
| 卸载后设备/注册表 | 注册表键存在但 `DeviceName` 缺值；`\\.\YuanGuardHV` 打不开（文件不存在） | PASS |
| 系统稳定性 | `LastBootUpTime=2026-12-20 00:33:37` 未变；系统日志 1001/6008 无新事件；最新 Minidump 仍 `2026-12-20 00:33:55`（首测遗留） | PASS |

## 2. 部署/恢复与最终状态

- 先按流程测试后恢复 `D49DA108…` 并验证过 `verify_artifact.ps1 -DeployCheck` PASS；随后按硬规则把 ARCH-01a 新镜像作为最终已部署件（STOPPED 下复制 `bin\yuanguard_hv.sys` → `C:\yghv_pa.sys`），同步 `docs/HANDOFF.md` image-hash 行 `d49da108…` → `43e7226f7923662f8561d99ccc9850e787cbd03eb288c6d7b1e7e7d0374926ae`。
- 最终 `verify_artifact.ps1 -DeployCheck`：`PASS deploy check: bin == deployed == 43E7226F…26AE`（exit 0），并重写 `bin\artifact_manifest.json`（deployed 同哈希）。
- `docs_check.ps1`（YGHV_CHECK_STATS=logs\m3-gates-t4\check_stats.txt）：`PASS docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（exit 0，无 SKIP）。
- `validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS exit 0。
- 服务 `yghvpa` STOPPED；HEAD `6c022807…` 未变；未 commit/push、未改 `.gitignore`。

## 3. 结论

- ARCH-01a reserve 改造（代际标签无锁栈）在实机上：默认镜像正常加载（屏障 12/12/0、entry rc=0、注册表 DeviceName 发布）、控制面 state/mem-view/mem-engine/mem-bp 全部 exit 0、正常卸载 reap 12/0、invmrun 0、VPD freed=12、hide live 0、`npt: reserve pages left=0x200`（512 槽全部回收）、设备名移除、无蓝屏/无新 1001/6008/无新 Minidump/boot 不变。**PASS**。
- 局限（如实）：
  - 本轮正常路径未在内核中实际触发池耗尽/补页/并发领取归还/失败回滚（这些由 m4 离线模型 8 组穷举+随机 stress 4747 ops errors=0、F1 回归与静态门禁覆盖；实机仅验证正常加载/运行/卸载）。
  - merge/`pt_reg` 未集成：`npt_merge_4kb_to_2mb` 仍直接 `MmFreeContiguousMemory(pt)`，对应槽保持 TAKEN 不再入池（release 跳过 TAKEN 故无 double-free，但池容量随 merge 缩水）→ 属 ARCH-01b/01c。
  - `npt_reserve_free_count` 是近似 gauge，仅用于 topup 低水位与 trace，不作安全依据；tag/gen 回绕 fail-closed。
  - F3 加固（build.bat FI 组合校验）与 ARCH-03 正式 owner/phase 元数据台账仍未实施。

## 4. 证据文件（另归档到 `plans/architecture-improvement/reports/evidence-M4-ARCH-01a-20261220/`）

| 文件 | 内容 |
|---|---|
| `arch01a-load.progress.log` | 加载 progress.log（entry/npt set ok/regchan/DeviceName/barrier/entry rc） |
| `arch01a-unload.progress.log` | 卸载 progress.log（reap/invmrun/reserve left=0x200/VPD freed=12/hide live=0） |
