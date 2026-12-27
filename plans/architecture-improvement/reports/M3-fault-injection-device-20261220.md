# M3 补证实机报告：受控失败注入（FI-1..FI-4）与 YGHV_NO_DEVICE=1

- 日期：2026-12-20 03:58–04:10（本地，Asia/Shanghai）
- 角色：captain（lead）在本机执行；用户目标轮次已授权“从 M3 开始，每个阶段自主验收…自己点确认、自己审核审查”。
- 证据类别：**实机验证（device-current，本轮实际镜像）**：逐个部署候选镜像到 `C:\yghv_pa.sys`、`sc start`/`sc stop`、读取 `C:\Windows\yghv_progress.log`、注册表 `DeviceName`、设备打开、系统事件 1001/6008、`LastBootUpTime`、Minidump 列表。
- 起始基线：`bin\yuanguard_hv.sys` 与 `C:\yghv_pa.sys` 均 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`（320,384 字节），服务 `yghvpa` = STOPPED，boot=`2026-12-20 00:33:37`，最新 Minidump=`2026-12-20 00:33:55`（首测 0xCE 遗留）。
- 测试前备份：`work\device-fi\yghv_pa.D49DA108.backup.sys`（SHA-256 同 D49DA108…）。
- 证据归档：`plans/architecture-improvement/reports/evidence-M3-20261220/` 与原始 `work\device-fi\`。
- 判据依据：`reports/M3-device-confirmation-checklist.md`、`reports/M3-fault-injection-design.md` §6/§7。

## 1. 结果汇总

| 场景 | 候选镜像 SHA-256 | `sc start` | 终态 | 关键读数 | 判定 |
|---|---|---|---|---|---|
| FI-1 entry-mid-fail | `426683AC…99C2CD`（320,384） | exit 31（设备不工作） | STOPPED | `fi: entry mid fail injected` → reaper 0/0 → rollback reaped 0/0 live 0；无 `hv entry rc`/`barrier`/`pfail`；10 秒后 + 进程创建/退出后仍无 0xCE | **PASS** |
| FI-2 core-fail | `91CEC674…5B3E6B`（320,384） | exit 31 | STOPPED | barrier created=c ready=6 failed=1 waits=0；`pfail: cores asked=stopped=c`；wait passes used=0x4e20；reap 12/0 → `hv entry rc=0xc0000001` → rollback reaped 0/0 live 0；无 deferred | **PASS（带时序偏差记录）** |
| FI-3 barrier-timeout | `323F7DB7…EC8569`（320,896） | exit 121（信号量超时，约 157 s） | STOPPED | barrier created=c ready=b failed=0 **waits=0x2710**；`fi: barrier timeout released idx=1` 在 pfail 之前；asked=stopped=c；reap 12/0；`hv entry rc=0xc00000b5`（STATUS_IO_TIMEOUT）；rollback 0/0 live 0 | **PASS（带时序偏差记录）** |
| FI-4 stop-ack-shortfall | `E670BD2D…905AD`（320,384） | exit 31 | STOPPED | barrier failed=1；asked=c，**stopped=a**，wait passes used=0x4e20，`pfail: not all stopped, teardown deferred=0x2`，`pfail: live core threads=0xc`；`hv entry rc=0xc0000001` 之前无 `hv core reap`；之后 rollback reap 12/0 → `entry rollback: core threads reaped=0xc` → `live core threads=0x0`；无 rollback deferred | **PASS（保守假分支触发；计数与设计期望有偏差，见 §2.4）** |
| NO_DEVICE=1 | `9D5D2A36…927834F`（295,296） | exit 0 → RUNNING | STOPPED（`sc stop` exit 0） | barrier created=c ready=c failed=0 waits=1；`hv entry rc=0x0`；注册表无 `DeviceName`；`yghv_ctl.ps1 state` exit 1 Win32 error 0x2；无 `dev: link name`；卸载 `vpd residual freed=0xc`、`hide live=0x0`、`hv live vpd at end=0x0` | **PASS** |

共同系统判据（全部场景满足）：`LastBootUpTime` 保持 `2026-12-20 00:33:37`；系统日志 1001/6008 无新事件；Minidump 最新仍为 `2026-12-20 00:33:55`；每场景结束后服务 STOPPED、注册表 `DeviceName` 值不存在（FI-1..FI-4 回滚已撤销）、`\\.\YuanGuardHV` 打不开（CreateFile error 2）。

## 2. 各场景实测详情

### 2.1 FI-1 entry-mid-fail（`426683AC…`）

`sc.exe start yghvpa` → exit 31（`[SC] StartService FAILED 31: A device attached to the system is not functioning`），服务 STOPPED（SERVICE_EXIT_CODE 0）。`C:\Windows\yghv_progress.log` 关键有序片段（`work\device-fi\fi1.progress.log`）：
```text
npt set ok
regchan block entered
regchan start status=0x0000000000000000
regchan started=0x0000000000000001
hv ncr3=0x00000000c7b3c000
dev: link name (user-visible part) =
YuanGuardHV_9e1d9821
hv coexist dispatch
hv notify reg rc=0x0000000000000000
fi: entry mid fail injected
hv core reap: threads reaped=0x0000000000000000
hv core reap: threads unreaped=0x0000000000000000
entry rollback: core threads reaped=0x0000000000000000
entry rollback: live core threads=0x0000000000000000
```
`hv ncr3=0x00000000c7b3c000` 是 `main.c:5917` 在 FI-1 hook 之前的正常 trace，**应当出现**（设计/清单旧稿把它误列为 must-not，已勘误）。随后 `npt: island split refusals=0x0`、`npt: reserve pages left=0x200` 等既有清理读数；**未出现** `hv entry rc=`、`hv core barrier:`、`pfail:`、`entry rollback: teardown deferred`、`hv vpd residual`/`hide live at unload`。回滚后注册表键存在但 `DeviceName` 值缺失，设备打开报 `Could not find file '\\.\YuanGuardHV'`。失败返回后已超过 10 秒（后续 FI-2 部署前再次核对）且期间产生普通进程创建/退出，boot/事件/dump 未变 → proc/thread/image notify 与 regchan 回调注销后无延迟 0xCE。

### 2.2 FI-2 core-fail（`91CEC674…`）

`sc start` → exit 31，服务 STOPPED。`work\device-fi\fi2.progress.log` 关键行：`fi: core fail injected idx=0x1`（37 行）；目标核 `hv core thread returned: idx=1` / `status=0xc0000001`（44/45 行）；屏障 `state k=1 value=0x5`（FAILED）；`created=0xc ready=0x6 failed=1 waits=0`；`pfail: cores asked to leave=0xc`、`cores reported stopped=0xc`、`wait passes used=0x4e20`；`hv core reap: threads reaped=0xc`、`unreaped=0`（93/94 行）→ `hv entry rc=0xffffffffc0000001`（95 行）→ 回滚内置 reaper `0xc/0`（96/97 行）→ `entry rollback: core threads reaped=0x0`、`live core threads=0x0`（98/99 行）。无 `not all stopped`、无 `devirt: shared vpd kept`、无 rollback deferred。

- 结论：失败核按 H2 退出（未进入 real-guest tick），屏障快速失败；Exit 停止闸门真分支（`stoppedNow(0xc) >= waitFor(0xc)`）执行 `SvDevirtualizeAllProcessors()` + `yghv_hv_reap_core_threads()`，随后 DriverEntry 失败经 `entry_failed` 统一回滚并再次 reaper 得 0/0、live=0。
- 时序偏差（如实记录）：`wait passes used=0x4e20`（20000 次上限）而非设计期望的 `<0x4e20`；while 预算上限退出后采样的 `stoppedNow=0xc` 已等于 `waitFor=0xc`，真分支按 `stoppedNow >= waitFor` 被正确执行（设计阈值 `<0x4e20` 未满足，安全分支结论不变）。

### 2.3 FI-3 barrier-timeout（`323F7DB7…`）

`sc start` 在 04:00:17 发起，约 157 秒后返回 exit 121（`The semaphore timeout period has expired`），服务最终 STOPPED。`work\device-fi\fi3.progress.log` 关键行：`fi: barrier stall core idx=0x1`；其余 11 核 `status=0x0`；屏障 `created=0xc ready=0xb failed=0 waits=0x2710`（10000 次）；随后 `fi: barrier timeout released idx=0x1`；目标核 `hv core thread returned: idx=1` / `status=0xc0000001`；`pfail: cores asked=0xc`；`cores reported stopped=0xc`；`wait passes used=0x4e20`；reap `0xc/0`；`hv entry rc=0xffffffffc00000b5`（STATUS_IO_TIMEOUT）；回滚 reaper `0/0`、`entry rollback: live core threads=0x0`。`released idx` 出现在 `pfail:` 之前，证明只能由 Exit 的 stop 请求解除目标核等待。无 `not all stopped`、无 deferred、无 unreaped。

- 时序偏差：同 FI-2，`wait passes used=0x4e20` 达上限；while 预算上限退出后采样 `stoppedNow=0xc == waitFor`，真分支按 `stoppedNow >= waitFor` 正确执行（严格 `<0x4e20` 阈值未满足）。
- 墙钟：`waits=0x2710` 计数耗时约 157 s（含 1 ms `KeDelayExecutionThread` 的实际定时器粒度与 SCM 交互）；SCM 返回 121 超时不代表失败，以日志与最终状态取证。

### 2.4 FI-4 stop-ack-shortfall（`E670BD2D…`）

`sc start` → exit 31，服务 STOPPED。`work\device-fi\fi4.progress.log` 关键行：37 `fi: stop ack shortfall core idx=0x1`；屏障 `created=0xc ready=0x6 failed=1 waits=0`；89 `pfail: cores asked to leave=0xc`；90 **`cores reported stopped=0xa`**；91 `wait passes used=0x4e20`；92 **`pfail: not all stopped, teardown deferred=0x2`**；93 `pfail: live core threads=0xc`；94 `hv entry rc=0xffffffffc0000001`；95 一条迟到的 `hv core thread returned: status=0x0000000000000000`；96/97 `hv core reap: threads reaped=0xc`、`unreaped=0`；98 `entry rollback: core threads reaped=0xc`；99 `entry rollback: live core threads=0x0`；之后的 NPT/reserve 清理行表明回滚继续完成数据结构拆毁。

- **与设计期望的偏差（如实记录）**：设计预期 `stopped=0xb`、`deferred=1`；实测 `stopped=0xa`、`deferred=2`，且 `hv entry rc` 之后还有一条迟到返回行。解释（推断）：Exit 停止等待循环有界，从日志看终检 stopped=0xa、deferred=2 且之后有迟到 normal returned 行；结合代码推断某个正常核离开 guest 的 ASM 路径对其 stopped 计数 +1 发生在 20000 次预算耗尽之后（逐核 ASM +1 无独立 trace，属推断而非日志直接观测）；`stoppedNow(0xa) < waitFor(0xc)` 时 Exit 走保守假分支（不 devirt、不 reap、不拆 shared），随后 `yghv_entry_rollback` 的 reaper 成功回收全部 12 个已终止线程（reaped=0xc/unreaped=0），`liveNow==0` 使回滚不进入 deferred-retention 驻留分支并继续完整清理设备/回调/NPT/reserve 等。判定 H3 假分支与 rollback 联动 **PASS**；读数不得写成设计期望的 0xb/1。
- `pfail: live core threads=0xc` 是 `yghv_hv_live_core_threads()` 的**句柄槽计数**（Exit 假分支未调用内置 reaper），不是 12 个活线程；最终 `entry rollback: live core threads=0x0` 证实无活线程残留。
- 已知一次性残留：Exit 假分支跳过 `SvDevirtualizeAllProcessors()` 与内置 reaper，本次 `SvVirtualizeAllProcessors` 自身分配的 VPD/sharedVpData/MSRPM 未释放（`devirt: shared vpd kept` 未打印属预期，因为 devirt 未被调用）；这是失败加载下的保守安全取舍，不要求后续恢复，**不得记为“全部资源释放”**。

### 2.5 NO_DEVICE=1（`9D5D2A36…`，295,296 字节）

部署后 `sc.exe start yghvpa` → exit 0，`sc query` 显示 `STATE : 4 RUNNING`。`work\device-fi\nodevice.progress.log` 关键行：`npt set ok` → `regchan block entered` / `regchan started=0x1` → `hv coexist dispatch` → `hv notify reg rc=0x0` → 屏障 `created=0xc ready=0xc failed=0 waits=0x1` → `hv entry rc=0x0`；**无** `dev: link name (user-visible part)` 与 `Dev` 名称行，也**无**编译期/运行期 NO_DEVICE 标签之外的异常。注册表 `HKLM\SYSTEM\CurrentControlSet\Services\YghvDevice` 键存在但 `DeviceName` 值缺失；`yghv_ctl.ps1 state` exit 1：`CreateFile \\.\YuanGuardHV failed, Win32 error 0x00000002`；直接打开设备同样失败（文件不存在）。

`sc.exe stop yghvpa` → exit 0，服务 STOPPED。`work\device-fi\nodevice-stop.progress.log` 关键卸载读数：`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`hv live vpd after clear=0x0`、`dr hits/injected/stale=0`、`mem pte*=0`、`hv live vpd at end of unload=0x0`。卸载后 boot 仍 `2026-12-20 00:33:37`、无 1001/6008、无新 Minidump、`DeviceName` 仍缺失。

结论：M3 化后的 `YGHV_NO_DEVICE=1` 构建可正常加载/RUNNING/卸载，DEF-04 `g_yghv_dev_inited` 守卫与统一台账在 NO_DEVICE 配置下无蓝屏、无残留设备名；控制面按契约不可用。

## 3. 恢复与最终状态

- 从 `work\device-fi\yghv_pa.D49DA108.backup.sys` 复制回 `C:\yghv_pa.sys`，SHA-256=`D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`（320,384 字节），与 `YuanGuardHV\bin\yuanguard_hv.sys` 一致。
- `YuanGuardHV\tools\verify_artifact.ps1 -DeployCheck` → `PASS deploy check: bin == deployed == D49DA108…CE84`，exit 0（同时重写 `bin\artifact_manifest.json`）。
- 服务 `yghvpa` = STOPPED；boot=`2026-12-20 00:33:37`；系统日志 1001/6008 近 45 分钟无事件；最新 Minidump 仍 `2026-12-20 00:33:55`。

## 4. 局限（如实）

- F2 残留：FI-2/FI-3/FI-4 的失败 Exit 路径均未调用 `yghv_hv_free_residual_vpd` / `yghv_hv_unregister_all_vpd`，线程句柄/ctx 已回收并执行了相应停止步骤，但 VPD/sharedVpData/MSRPM 残留（静态推算 12 个 VPD，约 0x6c000 字节）；不得称全部资源释放。
- 真 `liveNow != 0` 的 `entry rollback: teardown deferred, core threads still alive` 驻留分支仍无上机宏（映像卸载后活线程恢复执行驱动代码有 0xD1/0xCE 风险），仅静态/离线核对；FI-4 最终 `live core threads=0x0` 不进入该分支。
- FI-2/FI-3/FI-4 实测 `wait passes used=0x4e20`（预算上限）；FI-4 的 stopped/deferred 计数与设计期望的偏差已按实测记录。
- F3 加固项（`build.bat` 拒绝 `FI=0` 或缺少 206/coexist 的 FI-1 组合）仍未实施。
- ARCH-03 正式 owner/phase 元数据台账仍未实现（本轮仅补证现有布尔台账的回滚与 NO_DEVICE 路径）。

## 4.1 证据范围说明（C2）

- **已归档可独立复核**：6 份 `progress.log`（drivers 的 trace 主证据）与测试前备份 `yghv_pa.D49DA108.backup.sys`；归档副本位于 `plans/architecture-improvement/reports/evidence-M3-20261220/`，与 `work/device-fi/` 原始副本哈希逐一一致。判决所依赖的关键日志行、顺序与计数均可从这些日志直接复核。
- **现场观察（命令回显未归档）**：各场景 `sc start`/`sc stop` 退出码（31/31/121/31/0）、FI-3 起止时刻（04:00:17 起约 157 s）、逐场景注册表 `DeviceName`/设备打开/`yghv_ctl state` 错误 0x2、FI-1 后 10 s 进程创建/退出活动以及逐场景事件与启动时间查询输出——这些是操作员（captain）在本轮实际执行时的控制台观察，未保存原始命令回显，不得声称全部可由归档文件独立证明。
- **可由当前环境只读状态佐证**：`LastBootUpTime=2026-12-20 00:33:37` 未变；系统日志仅 00:33 旧 1001/6008、无新事件；最新 Minidump 仍 00:33:55；服务 STOPPED；恢复后 `bin==C:\yghv_pa.sys==backup==D49DA108…`（320,384）；当前 progress.log 哈希等于 `nodevice-stop.progress.log`；当前注册表键存在而 `DeviceName` 缺值、设备打不开；`artifact_manifest.json` 于 04:04:25 重写；HEAD `6c02280` 无新提交。

## 5. 证据文件（同时归档到 `plans/architecture-improvement/reports/evidence-M3-20261220/`）

| 文件 | 内容 |
|---|---|
| `fi1.progress.log` | FI-1 加载 progress.log |
| `fi2.progress.log` | FI-2 加载 progress.log |
| `fi3.progress.log` | FI-3 加载（屏障超时→回滚）progress.log |
| `fi4.progress.log` | FI-4 加载（Exit 假分支→回滚）progress.log |
| `nodevice.progress.log` | NO_DEVICE 加载 progress.log |
| `nodevice-stop.progress.log` | NO_DEVICE 卸载 progress.log |
| `yghv_pa.D49DA108.backup.sys` | 测试前备份（恢复源） |
