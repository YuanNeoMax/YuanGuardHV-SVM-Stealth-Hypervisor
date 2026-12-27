# M4 ARCH-01c 实机报告：读者代际回收、merge 延迟释放与 reserve handle 归还（2026-12-20）

- 日期：2026-12-20 08:30–08:33（本地，Asia/Shanghai）
- 角色：captain（lead）在本机执行；用户目标轮次已授权自主验收。
- 证据类别：**实机验证（device-current，本轮实际镜像）**。
- 镜像：`bin\yuanguard_hv.sys` = `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`（329,088 字节，BUILD_ID=20261220_082420，干净重建与 t27 最终构建逐字节一致；最终部署 `C:\yghv_pa.sys`，`verify_artifact.ps1 -DeployCheck` PASS）。
- 前序镜像：ARCH-01b `0811C5C2…`（324,480）测试前备份于 `work\device-arch01c\yghv_pa.0811C5C2.backup.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M4-ARCH-01c-20261220/`（原始日志同时保留在 `work\device-arch01c\`）。
- 实现要点：ARCH-01c 在 01a/01b 之上加入读者代际（`reader_epoch` + 256 个 64 位无锁 reader 槽 `0=free / epoch+1=active`；`npt_get_pt_ref` 稳定双快照+PDE 复查+有界重试4）、merge 成功后不直接 free 而是把 registry 槽转 `RETIRING`（保留 pa/va/reserve handle/retire_epoch 与 GATE）并在 PASSIVE `npt_retire_reclaim` 中等待 `min_active_reader_epoch > retire_epoch` 后 `RETIRING→RECLAIMING` 回收（reserve-origin 走 `npt_reserve_give_back` 代际归还 OK/RETIRED/REJECTED→BROKEN 隔离不 free；alloc-origin PASSIVE `MmFreeContiguousMemory` 恰一次；清槽恢复容量）、叶写者以每槽 `access`（bit63 GATE + 低63 writer count）与 merge 互斥并用 64 位原子叶写；`npt_cleanup` 统一 quiescent drain LEASED+RETIRING；回收调用点 `control_device.c` PASSIVE IOCTL 入口（`npt_reserve_topup()` 后 `npt_retire_reclaim(&g_npt)` + `yghv_protect_retire_reclaim()`）、`yghv_pt.c` PASSIVE merge 后、`protect.c` wrapper；公开签名/拒绝码/原计数保持。

## 1. 实机步骤与读数

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 STOPPED 确认 | `STATE : 1 STOPPED`；备份 0811C5C2…/324,480 | PASS |
| 部署候选镜像 | `C:\yghv_pa.sys` = 1E270791…/329,088（服务 STOPPED） | PASS |
| `sc start yghvpa` | exit 0，`STATE : 4 RUNNING` | PASS |
| 加载日志 | `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b1c000`、`dev: link name = YuanGuardHV_bc4a5a1c`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| 注册表 DeviceName | `YuanGuardHV_bc4a5a1c`（与日志一致） | PASS |
| `yghv_ctl.ps1 state` | exit 0：`state: active=0 pid=0 page_count=0` | PASS |
| `yghv_ctl.ps1 mem-view` | exit 0：`ready=0 main=0xC7B1C000 alt=0xC7DFE000 pages=0 observers=0 to_alt=0 to_main=0 failures=0` | PASS |
| `yghv_ctl.ps1 mem-engine` | exit 0：`selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0...` | PASS |
| `yghv_ctl.ps1 mem-bp` | exit 0：`count=0 hits=0 recorded=0 refusals=0 missed=0`、`by mode: npf=0 int3=0 dr=0` | PASS |
| `sc stop yghvpa` | exit 0，`STATE : 1 STOPPED` | PASS |
| 卸载日志 | `regchan requests=0x0`（其余 handled/replies/reenters/rejects 均 0）；`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`hv invmrun at unload=0x0`、`host rsp mismatch=0`；`npt: reserve pages left=0x200`；`npt: island split refusals=0x0`、refills=0、refill fails=0、skips=0；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`dr hits at unload=0x0`；`mem pte reads/writes/fail/wfail-bp=0`；`hv live vpd at end of unload=0x0` | PASS |
| 卸载后设备/注册表 | 注册表键存在但 `DeviceName` 缺值；`\\.\YuanGuardHV` 打不开（文件不存在） | PASS |
| 系统稳定性 | `LastBootUpTime=2026-12-20 00:33:37` 未变；系统日志 1001/6008 无新事件；最新 Minidump 仍 `2026-12-20 00:33:55`（首测遗留） | PASS |

## 2. 部署与最终状态

- 卸载后按硬规则把 ARCH-01c 镜像作为最终已部署件（STOPPED 下复制 `bin\yuanguard_hv.sys` → `C:\yghv_pa.sys`），并同步 `docs/HANDOFF.md` image-hash 行 `0811c5c2…` → `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`。
- 最终 `verify_artifact.ps1 -DeployCheck`：`PASS deploy check: bin == deployed == 1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`（exit 0），并重写 `bin\artifact_manifest.json`。
- `docs_check.ps1`（YGHV_CHECK_STATS=logs\m3-gates-t4\check_stats.txt）：PASS（43 md / 25 links / 88 records，highest 9.783，archive counts agree，exit 0，无 SKIP）。
- `validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS exit 0。
- 服务 `yghvpa` STOPPED；未 commit/push、未改 `.gitignore`。

## 3. 结论与局限（如实）

- **实机 PASS（正常路径）**：ARCH-01c 镜像正常加载（屏障 12/12/0 waits=1、entry rc=0、`DeviceName=YuanGuardHV_bc4a5a1c` 发布）、控制面 state/mem-view/mem-engine/mem-bp 全部 exit 0、正常卸载 reap 12/0、invmrun 0、VPD freed=12、hide live 0、`npt: reserve pages left=0x200`（512 槽全回收）、设备名移除、无蓝屏/新 1001/6008/新 dump、boot 未变。
- 本轮**正常路径**未在内核中实际触发并发读者/延迟回收/GATE 竞争/句柄归还/有界失败；这些由离线模型 `m4/retire_model.py`（旧 3 残留 violations 10/10/1；新 4 组穷举 0 违规；directed 全 PASS；stress 1500 rounds/2980 ops errors=0）、`m4/registry_model.py`、`m4/reserve_model.py`、t23 两轮复审与静态门禁覆盖。
- 已知限制与边界（t21 设计 §9、t23/t27 报告）：读者槽 256 满/writer gate busy/retire 不安全均 fail-closed（返回 STATUS_RETRY/INSUFFICIENT_RESOURCES/0，部分 `(void)` 调用点失败即该次操作未生效）；merge 延迟释放依赖 PASSIVE reclaim 调用，读者长期不退出则页/槽滞留，256 RETIRING 满时新 split 按 reg_full 拒绝；`BROKEN` quarantine 故意泄漏不自动恢复；`island_entry_check` 预算 55→57 为 captain 明确批准的显式门禁变更（`tests/island_entry_check.ps1:30` 行内注释：+4 个真实 reader/writer 原语入口 `npt_rd_enter_impl`/`npt_rd_exit_impl`/`npt_pt_writer_acquire_impl`/`npt_pt_writer_release_impl`，无宏隐藏，宏已从 npt_core.c 全部删除）；未覆盖弱内存正式证明/TLB shootdown/硬件 A/D 并发/非 API 原始 PT 写者；模型为单线程原子步骤抽象不建模弱内存/TLB。
- F2 理论边界（t27 已加固）：`CLAIM_RESERVE=8` 预留全生命周期 seq 余量；若 commit 因 seq/bad 失败返回 `SP_COMMIT_FAIL` 且 split 返回 `STATUS_RETRY`、PDE 已 small 保留槽/PT 不 free/give_back（受控泄漏，需后续 merge/cleanup），正常生命周期不触发。

## 4. 证据文件（另归档到 `plans/architecture-improvement/reports/evidence-M4-ARCH-01c-20261220/`）

| 文件 | 内容 |
|---|---|
| `arch01c-load.progress.log` | 加载 progress.log |
| `arch01c-unload.progress.log` | 卸载 progress.log |
