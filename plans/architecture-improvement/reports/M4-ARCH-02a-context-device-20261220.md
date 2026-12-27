# M4 ARCH-02a 实机事故复盘与回退修复复测报告（2026-12-20）

- 日期：2026-12-20 10:15–11:44（本地，Asia/Shanghai）；角色：captain（lead）在本机执行。
- 证据类别：**实机验证（本轮实际镜像）**，含两次崩溃事故记录与一次修复后正常路径通过。
- 镜像：最终部署 `84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`（334,208 字节，BUILD_ID=20261220_113508；`verify_artifact.ps1 -DeployCheck` PASS）。
- 回退基线：`1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`（329,088 字节，ARCH-01c）；事故前备份见 `work\device-arch02a-fix\yghv_pa.1E270791.known-good.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M4-ARCH-02a-t39-20261220/`（原始日志同时保留在 `work\device-arch02a\` 与 `work\device-arch02a-fix\`）。

## 1. 事故时间线

| 时间 | 事件 | 结果 |
|---|---|---|
| 10:15 左右 | 部署 t30 原始 ARCH-02a 镜像 `95A91050…`（335,232 字节）并 `sc start` | 机器非正常重启：boot `00:33:37` → `10:18:56`，系统事件仅 6008（“上一次关闭是意外的”），无 1001/Kernel-Power 41、无新 Minidump/MEMORY.DMP；progress.log 停在 `hv core thread returned: idx=0x6`（前有 idx=1 status=0），屏障未汇总。日志归档 `arch02a-crash.progress.log`（SHA `E4F77DAA…`，1,115 字节）。 |
| 10:22 左右 | captain 停止上机并把已部署与 bin 恢复到 ARCH-01c `1E270791…` | `-DeployCheck` PASS、服务 STOPPED、DeviceName 缺失。 |
| 11:09–11:10 | 在 t35 修复（加 `MmIsAddressValid` 双检 + PASSIVE ctx trace，镜像 `7653CE83…`/335,232，BUILD_ID=20261220_110239）后再次部署 `sc start` | **再次非正常重启**：boot `10:18:56` → `11:10:14`，事件 6008（11:10:19 记录），无 1001/新 dump；progress.log 停在 `hv core thread returned: idx=0x8`。归档 `arch02a-fix-crash.progress.log`（SHA `0D7AE414…`，1,462 字节）。**关键新 trace**：`ctx dm called=1, init rc=0, ready=0, base=0, ram ranges=0, max phys=0, init failures=1`。 |
| 11:14 左右 | captain 再次恢复已部署与 bin 至 ARCH-01c `1E270791…` | `-DeployCheck` PASS、服务 STOPPED。 |
| 11:43–11:44 | 部署 t39 回退修复镜像 `84DC9D5B…`/334,208（BUILD_ID=20261220_113508）`sc start` | **正常加载**：RUNNING、屏障 created=12 ready=12 failed=0 waits=1、`hv entry rc=0`、`DeviceName=YuanGuardHV_217cbe2b`；控制面四项 exit 0；`sc stop` 正常 STOPPED，全部卸载计数干净（详见 §3）。 |

## 2. 根因结论（按证据链如实）

1. **第一版假设被推翻**：t35 复测 trace 显示 `yghv_ctx_dm_init` 返回 0（`ctx dm init rc=0`、`ready=0`、`init failures=1`），`g_ctx_dm.valid` 从未发布；`yghv_ctx_phys_check` 第一条校验即 `valid!=1 return 0`，因此 ARCH-02a 的 bounded direct-map 读（含 `MmIsAddressValid`）在两次实机上从未执行，**不是** direct-map plain load / 高 PFN 未映射导致的故障。此前的“direct-map 覆盖漏洞”假设不成立。
2. **直接触发链（代码与现象一致）**：`ctx_dm_init` 失败 → 缓存无效 → `yghv_ctx_fetch_cr_bytes` 在 DecodeAssist 字节为 0 时永远返回 0 → CR3/CR4 write VMEXIT 全部进入硬件 `ExitInfo1` 回退解码。该回退代码（当时 `yghv_hv.cpp:5588-5607`）只处理 `gpr=(e1>>6)&3 → RAX/RCX/RDX/RBX` 与 `bit63` 时 `gpr=8+((e1>>8)&3) → R8–R11`，**缺 RSI/RDI 与 R12–R15（且注释误称覆盖 R8–R15）**；源寄存器为这些时读错 GPR，写出错误的 `newCr` → `StateSaveArea.Cr3/Cr4` 与 `Padding1` 被写错 → guest 立刻三重故障/复位（无 dump，与两次现象吻合）。fi-designer 复核确认了 GUEST_REGISTERS 索引缺失与历史记载（9.250d/e 曾指出硬件字段只覆盖部分源寄存器、依靠自取指补充）。
3. **`ctx_dm_init` 失败的实证（t39 复测 trace）**：`ctx dm init fail stage=0x2`（= `base_a != base_b`），`probe pa a=0xc7b30000 / va a=0xffffb380bb33b000 → derived=0xffffb37ff380b000`，`probe pa b=0xc7b2f000 / va b=0xffffb380bb33e000 → derived=0xffffb37ff380f000`，两者差 `0x4000`。即 `MmGetVirtualForPhysical` 返回的两个 probe VA 并非“direct-map base + PA”的线性别名（至少一个不是；两页 VA 差 0x3000、PA 差 0x1000），所以基于两 probe 推导同一 base 的 `yghv_ctx_dm_init` 假设不成立（这也解释了 `valid=0` 的由来）。

## 3. t39 修复内容与实机读数

修复（详见 `reports/M4-ARCH-02a-context-impl.md` §7/§8）：
- `yghv_hv.cpp` 整体恢复 ARCH-01c 备份（`2C069A6E…`，9437 行）：CR 自取指、`HvReadGuestPt`、`HvDecodeStoreGva`、`vmload` 全部恢复旧实现（CR 自取指走 `yghv_protect_guest_va_to_pa`+`MmGetVirtualForPhysical`；不再依赖不完整的硬件回退）。
- `protect.c` 整体恢复 ARCH-01c 备份（`C45994F4…`，3028 行）：`yghv_pt_read` 与 `yghv_protect_guest_va_to_pa` 旧实现恢复。
- `yghv_guard.c` 整体恢复 ARCH-01c 备份（`C8F449AC…`，1848 行）：旧 lazy `MmGetPhysicalAddress` 实现恢复。
- `npt_core.c` 保留 t30 改动（`6C06215C…`，1985 行：`npt_get_pdpt/npt_get_pd` 删除 MM fallback 只用缓存 VA、identity_map 缓存先于 present 发布）。
- `mem_island.c/.h` 保留 t35 的 `MmIsAddressValid(va/last)` 双检并新增 `init_fail_stage` 1..18 诊断字段与 getter（`891C0C96…`/475 行、`CBB349FF…`/106 行）；`main.c` 移除对已回退 `guard_pa_init` 的调用块并新增 PASSIVE probe/base/init_fail_stage/refusals trace（`A607EA3B…`，6340 行）。

实机复测读数（`arch02a-t39-load.progress.log` / `arch02a-t39-unload.progress.log`）：

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 | `sc query` STOPPED；bin/deployed 均为 `84DC9D5B…`/334,208（部署后） | PASS |
| `sc start yghvpa` | exit 0 → `STATE : 4 RUNNING`（2 秒后仍 RUNNING） | PASS |
| 加载日志关键行 | `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b30000`、`dev: link name = YuanGuardHV_217cbe2b`、`hv coexist dispatch`、`hv notify reg rc=0x0`、`hv core barrier: created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| ctx dm trace（失败诊断） | `ctx dm called=0x1`、`init rc=0x0`、`ready=0x0`、`base=0x0`、`ram ranges=0x0`、`max phys=0x0`、`init failures=0x1`、**`init fail stage=0x2`**、`probe pa a=0xc7b30000`、`probe va a=0xffffb380bb33b000`、`probe pa b=0xc7b2f000`、`probe va b=0xffffb380bb33e000`、`base a derived=0xffffb37ff380b000`、`base b derived=0xffffb37ff380f000`、`ctx refusals=0x0`（`ctx_dm_init` 失败：base_a != base_b；缓存未发布） | 如实记录（诊断） |
| 注册表 DeviceName | `YuanGuardHV_217cbe2b`（与日志一致；加载成功） | PASS |
| `yghv_ctl.ps1 state` | exit 0：`state: active=0 pid=0 page_count=0` | PASS |
| `yghv_ctl.ps1 mem-view` | exit 0：`ready=0 main=0xC7B30000 alt=0xC7DED000 pages=0 observers=0 to_alt=0 to_main=0 failures=0` | PASS |
| `yghv_ctl.ps1 mem-engine` | exit 0：`selection=auto api reads=0 writes=0 fail=0 ...` | PASS |
| `yghv_ctl.ps1 mem-bp` | exit 0：`count=0 hits=0 recorded=0 refusals=0 missed=0`、`by mode: npf=0 int3=0 dr=0` | PASS |
| `sc stop yghvpa` | exit 0 → `STATE : 1 STOPPED` | PASS |
| 卸载日志 | `regchan requests=0x0`；`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`hv invmrun at unload=0x0`、`hv host rsp mismatch=0x0`；`npt: reserve pages left=0x200`；`npt: island split refusals=0x0`；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`dr hits at unload=0x0`；`mem pte reads/writes/fail/wfail-bp=0`；`hv live vpd at end of unload=0x0` | PASS |
| 卸载后 | 注册表键存在但 `DeviceName` 缺值；`\\.\YuanGuardHV` 打不开（文件不存在）；`boot=2026-12-20 11:10:14` 未变；系统日志 1001/6008 无新事件；最新 Minidump 仍 `2026-12-20 00:33:55`（旧首测遗留） | PASS |

## 4. 最终部署状态

- 复测通过后已把 t39 修复镜像 `84DC9D5B…` 复制回 `C:\yghv_pa.sys`，并同步 `docs/HANDOFF.md` image-hash 行为 `84dc9d5ba1e1cfeb1242514e0d3233eba2e2dd8fe5584954551f87467558dcdb`。
- `verify_artifact.ps1 -DeployCheck`：`PASS deploy check: bin == deployed == 84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`（exit 0）。
- `docs_check.ps1`（YGHV_CHECK_STATS=logs\m3-gates-t4\check_stats.txt）PASS（无 SKIP）；`validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS exit 0。
- 服务 `yghvpa` STOPPED；HEAD `6c022807…` 未变；未 commit/push、未改 `.gitignore`。

## 5. 结论、范围与局限（如实）

- **修复结果**：t39 镜像在实机正常加载/运行/卸载（屏障 12/12/0 waits=1、入口 rc=0、四项控制面 exit 0、reap 12/0、invmrun=0、VPD freed=12、hide live=0、reserve left=0x200、设备名移除、无事件/无新 dump/boot 未变）→ **正常路径 PASS**。
- **ARCH-02a 目标未达成（实现回退为 partial）**：t30 的“GIF=0 热路径零 MmGet*”改动在 t39 回退，`yghv_hv.cpp`/`protect.c`/`yghv_guard.c` 恢复 ARCH-01c 旧实现（`full_callgraph_scan` 再次列出旧 hazards，这是有意回退）。保留的 t30 改动只有 `npt_core.c` 的 `npt_get_pdpt/pd` 删除 MmGetVirtualForPhysical fallback + identity_map 缓存先于 present 发布，以及 `mem_island.c/.h` 的有界读/诊断基础设施（当前 `ctx_dm_init` 失败、未启用）。
- **`ctx_dm_init` 失败原因**：stage=2 `base_a != base_b`——`MmGetVirtualForPhysical` 对两块 probe 页返回的 VA 不是同一线性 direct-map base 的别名。后续若要重新启用 bounded direct-map 读，需要先解决 direct-map base 的可靠获取（不能依赖 MmGetVirtualForPhysical 两次 probe 推算同一 base），并在 PASSIVE init 成功看到 `ready=1/base!=0/ranges>0/init_failures=0` 后再启用；否则 bounded 路径不可用。
- **事故/回退历史**：t30 原始 `95A91050…` 与 t35 修复 `7653CE83…` 均因 CR 回退链导致实机异常重启（两次均有事件 6008、无 dump）；已保留两份崩溃 progress.log 与事件作为证据（`arch02a-crash.progress.log`、`arch02a-fix-crash.progress.log`），并记录根因/回退过程。回退前部署件已恢复为 `1E270791…`。
- 未纳入本轮：弱内存/TLB shootdown/硬件 A-D 并发；BROKEN quarantine 自动恢复；ctx bounded 路径实机验证。`island_entry_check` 预算 60 为 captain 为 ARCH-02a 预先批准的显式变更（本轮实际 57 doors ≤ 60；`island_entry_check.ps1:30` 注释保留）。

## 6. 证据文件（归档 `plans/architecture-improvement/reports/evidence-M4-ARCH-02a-t39-20261220/`）

| 文件 | 内容 |
|---|---|
| `arch02a-crash.progress.log` | t30 `95A91050…` 事故 progress.log（SHA E4F77DAA…） |
| `arch02a-events.txt` | 第一次事故后系统事件摘录 |
| `arch02a-fix-crash.progress.log` | t35 `7653CE83…` 事故 progress.log（SHA 0D7AE414…，含 ctx dm trace） |
| `arch02a-fix-events.txt` | 第二次事故后系统事件摘录 |
| `arch02a-t39-load.progress.log` | t39 修复镜像 `84DC9D5B…` 正常加载 trace（含 init fail stage=2 与 probe 派生值） |
| `arch02a-t39-unload.progress.log` | t39 正常卸载日志 |
