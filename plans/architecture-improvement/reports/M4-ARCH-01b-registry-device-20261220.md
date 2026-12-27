# M4 ARCH-01b 实机报告：registry 槽所有权、PDE 发布顺序与同 PDE 写者串行（2026-12-20）

- 日期：2026-12-20 06:45–06:48（本地，Asia/Shanghai）
- 角色：captain（lead）在本机执行；用户目标轮次已授权自主验收。
- 证据类别：**实机验证（device-current，本轮实际镜像）**。
- 镜像：`bin\yuanguard_hv.sys` = `0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`（324,480 字节，BUILD_ID=20261220_062943；最终部署到 `C:\yghv_pa.sys`，`verify_artifact.ps1 -DeployCheck` PASS）。
- 前序镜像：ARCH-01a `43E7226F…`（321,920）测试前备份于 `work\device-arch01b\yghv_pa.43E7226F.backup.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M4-ARCH-01b-20261220/`（原始日志同时保留在 `work\device-arch01b\`）。
- 架构改动概要：`npt_pt_reg_t` 换为 `{ctl=(seq61<<3)|state3, pa, va, res_valid, res}` 的原子状态机（EMPTY/RESERVED/READY/LEASED/RETIRING）；split 发布顺序改为 填私有 PT→registry READY→PDE 64 位值 CAS large→small→commit LEASED；失败先 invalidate registry 再 `npt_reserve_give_back(&h)`（ARCH-01a 代际）；同 PDE 写者以 PDE 值 CAS 串行（split only large→small、merge only small→large；失败方重读/有界重试≤4/目标已达成则成功）；merge 保留 PASSIVE 直接 `MmFreeContiguousMemory(pt)`（01c 范围）并把 reserve handle 存入 registry 槽；ARCH-01a 小扩展：reserve slot/handle 预存 `pa`（PASSIVE 分配时 `MmGetPhysicalAddress` 记录，岛内 4k_safe 只用 `h.pa`）。

## 1. 实机步骤与读数

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 STOPPED 确认 | `STATE : 1 STOPPED`；备份 43E7226F…/321,920 | PASS |
| 部署候选镜像 | `C:\yghv_pa.sys` = 0811C5C2…/324,480（服务 STOPPED） | PASS |
| `sc start yghvpa` | exit 0，`STATE : 4 RUNNING` | PASS |
| 加载日志 | `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b2f000`、`dev: link name = YuanGuardHV_a433a1c5`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x2`、`hv entry rc=0x0` | PASS |
| 注册表 DeviceName | `YuanGuardHV_a433a1c5`（与日志一致） | PASS |
| `yghv_ctl.ps1 state` | exit 0：`state: active=0 pid=0 page_count=0` | PASS |
| `yghv_ctl.ps1 mem-view` | exit 0：`ready=0 main=0xC7B2F000 alt=0xC7DFE000 pages=0 observers=0 to_alt=0 to_main=0 failures=0` | PASS |
| `yghv_ctl.ps1 mem-engine` | exit 0：`selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0...` | PASS |
| `yghv_ctl.ps1 mem-bp` | exit 0：`count=0 hits=0 recorded=0 refusals=0 missed=0`、`by mode: npf=0 int3=0 dr=0` | PASS |
| `sc stop yghvpa` | exit 0，`STATE : 1 STOPPED` | PASS |
| 卸载日志 | `regchan requests/handled/replies/reenters/rejects=0`；`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`hv invmrun at unload=0x0`、`host rsp mismatch=0`；`npt: reserve pages left=0x200`；`npt: island split refusals=0x0`、refills=0、refill fails=0、skips=0；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`dr hits at unload=0x0`；`mem pte reads/writes/fail/wfail-bp=0`；`hv live vpd at end of unload=0x0` | PASS |
| 卸载后设备/注册表 | 注册表键存在但 `DeviceName` 缺值；`\\.\YuanGuardHV` 打不开（文件不存在） | PASS |
| 系统稳定性 | `LastBootUpTime=2026-12-20 00:33:37` 未变；系统日志 1001/6008 无新事件；最新 Minidump 仍 `2026-12-20 00:33:55`（首测遗留） | PASS |

## 2. 部署与最终状态

- 卸载后按硬规则把 ARCH-01b 镜像作为最终已部署件（STOPPED 下复制 `bin\yuanguard_hv.sys` → `C:\yghv_pa.sys`），并同步 `docs/HANDOFF.md` image-hash 行 `43e7226f…` → `0811c5c2359983f69ee76acff1533407e01c7e1e2eda7a7380346f8621ca99a4`。
- 最终 `verify_artifact.ps1 -DeployCheck`：`PASS deploy check: bin == deployed == 0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`（exit 0），并重写 `bin\artifact_manifest.json`。
- `docs_check.ps1`（YGHV_CHECK_STATS=logs\m3-gates-t4\check_stats.txt）：PASS（43 md / 25 links / 88 records，highest 9.783，archive counts agree，exit 0，无 SKIP）。
- `validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS exit 0。
- 服务 `yghvpa` STOPPED；未 commit/push、未改 `.gitignore`。

## 3. 结论与局限

- **实机 PASS（正常路径）**：ARCH-01b 镜像正常加载（屏障 12/12/0 waits=2、entry rc=0、`DeviceName=YuanGuardHV_a433a1c5` 发布）、控制面 state/mem-view/mem-engine/mem-bp 全部 exit 0、正常卸载 reap 12/0、invmrun 0、VPD freed=12、hide live 0、`npt: reserve pages left=0x200`、设备名移除、无蓝屏/新 1001/6008/新 dump、boot 不变。
- 局限（如实）：
  - 实机仅覆盖正常加载/运行/卸载路径；并发竞态（两线程 registry claim、两 split 同 PDE、split vs merge、两 merge 同 PDE、有界重试耗尽）由离线模型 `m4/registry_model.py`（旧 4 反例 36/60/8260/2400 violations；新 7 组穷举 0；stress 1500 rounds/2987 ops errors=0）与静态复审覆盖，未在内核中实际触发。
  - ARCH-01c 残留仍存在、未宣称解决：reader 已取得 VA 后 merge 直接 `MmFreeContiguousMemory` 的 UAF 窗口（模型已复现）、leaf-writer vs merge 校验竞争、merge/cleanup 不归还 reserve handle（槽保持 TAKEN、容量随 merge 缩水）、retiring 过渡槽的延迟清理。
  - 复审 Low 发现：F1 `STATUS_RETRY` 为仅 merge 并发重试耗尽新增的失败码（唯一 caller `yghv_pt.c` `!NT_SUCCESS→失败 reason6`，无 ABI 变化；记录中明确接受）；F2 seq 边界 off-by-one 需约 2^61 次迁移（理论，不构成可触发 UAF，列为后续加固）。
  - 模型为单线程原子步骤抽象，不建模弱内存/TLB/leaf writer。

## 4. 证据文件（同时归档到 `plans/architecture-improvement/reports/evidence-M4-ARCH-01b-20261220/`）

| 文件 | 内容 |
|---|---|
| `arch01b-load.progress.log` | 加载 progress.log |
| `arch01b-unload.progress.log` | 卸载 progress.log |
