# M3 补证实机确认清单：受控失败注入变体与 YGHV_NO_DEVICE=1（已执行；原判据保留作历史）

## 执行状态（t7 标注，2026-12-20）

- **已由 captain（lead）于 2026-12-20 执行完毕**（任务窗口 04:00–04:10；实机报告记录时间 03:58–04:10，FI-3 自 04:00:17 起约 157 s）。执行后已恢复 `C:\yghv_pa.sys` = `D49DA108…`/320,384 字节、与 `YuanGuardHV\bin\yuanguard_hv.sys` 一致，服务 `yghvpa` STOPPED；boot `2026-12-20 00:33:37` 未变，无新 1001/6008、无新 Minidump。
- **结果：五场景全部 PASS**（独立复审 t6 两轮后 PASS，C1/C2/C3 已关闭）：

| 场景 | 实机候选 | 结果 | 关键偏差/说明 |
|---|---|---|---|
| FI-1 entry-mid-fail | `426683AC…99C2CD` | **PASS** | 统一回滚 reaper 0/0、live 0；无 `hv entry rc`/barrier/pfail/deferred；10 s 后 + 进程活动仍无 0xCE（现场观察）。`hv ncr3=…` 为 hook 前正常 trace，应出现（C1 已勘误，§4.1 已含）。 |
| FI-2 core-fail | `91CEC674…5B3E6B` | **PASS（带时序偏差）** | 屏障 failed=1；`asked=stopped=0xc`；`wait passes used=0x4e20` 达预算上限（原判据 `<0x4e20` 未满足）；预算退出后采样 `stoppedNow=0xc==waitFor`，真分支 devirt+reap 12/0；`hv entry rc=0xc0000001`；回滚 0/0、live 0。 |
| FI-3 barrier-timeout | `323F7DB7…EC8569` | **PASS（带时序偏差）** | 屏障 `created=0xc ready=0xb failed=0 waits=0x2710`；`released idx=1` 早于 pfail；`wait passes used=0x4e20` 达上限（原判据 `<0x4e20` 未满足）；`hv entry rc=0xc00000b5`（STATUS_IO_TIMEOUT）；回滚 0/0、live 0；`sc start` 约 157 s 后 exit 121（现场观察，非失败）。 |
| FI-4 stop-ack-shortfall | `E670BD2D…905AD` | **PASS（保守假分支；带计数偏差）** | 实测 `stopped=0xa`、`teardown deferred=0x2`（原期望 `0xb`/`0x1`）；`wait passes used=0x4e20`；`live core threads=0xc` 是句柄槽计数；`hv entry rc=0xc0000001` 前无 reap，之后一条迟到 normal returned，回滚 reap 12/0、live 0；F2 残留 VPD/shared/MSRPM 不释放。 |
| NO_DEVICE=1 | `9D5D2A36…927834F`（295,296） | **PASS** | exit 0 RUNNING → exit 0 STOPPED；屏障 12/12/0/1；`hv entry rc=0x0`；无 `dev: link name`/无 `DeviceName`；PS `state` exit 1 error 0x2（现场观察）；卸载 `freed=0xc`、`hide live=0`、`live vpd at end=0`。归档 progress.log 未出现原 §4.5 预期的运行期 `control device: NOT CREATED (YGHV_NO_DEVICE build)` 行（0 处），生效以无设备发布等读数为准。 |

- 实测详情、偏差口径与证据范围见 `M3-fault-injection-device-20261220.md`（§2.2–2.4 偏差、§4.1 证据范围）与 `M3-fault-injection-device-review.md`（§8）；规范记录已更新为 DEF-05 `present/device-current`、ARCH-03 `partial/device-current`。
- 下列日期/角色/§1–§8 原文为 t5（实机前）模板，**判据保留作历史/复核参考**；其中“等待确认/未上机/仍 built-current”等时点表述已被本执行状态取代。§4.2–4.4 中 `<0x4e20`、`0xb`/`0x1` 等为**上机前原始设计预期**，实测偏差以顶部表和 device 报告为准。任何后续新增/重复上机测试仍需用户另行明确确认。

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：records-integrator（t5，仅整理记录与清单；**没有执行** `sc start` / `sc stop` / 复制部署 / 加载 / 卸载 / 故障注入 / 重启）
- 状态（t5 原文，已被顶部「执行状态」取代）：原为待用户确认的确认清单与读数判据；现记录为**已执行**，实测结果见顶部表与 `M3-fault-injection-device-20261220.md`。
- 依据：`M3-fault-injection-design.md`（§6 场景读数与判据、§7 判定矩阵、§10 限制）、`M3-fault-injection-impl.md`（含 t5 落实的 F2 补充）、`M3-fault-injection-review.md`（§5 F1/F2/F3/O1）、`M3-fault-injection-gates.md`、`M1-leftovers-20261219.md` §4（旧 NO_DEVICE 实机读数）、`M3-device-20261220.md`（正常路径实机读数）。

> 规则：实机加载、卸载、故障注入、部署必须由用户另行明确确认。团队本轮只交付候选镜像、判据与本清单。任何一项未获明确确认前不得执行。

## 1. 候选镜像与回退点（本轮只读复核）

### 1.1 候选镜像（均为已签名、未上机的候选件）

| 场景 | 宏 | 候选镜像路径 | SHA-256 | 字节 | BUILD_ID | 当前证据层 |
|---|---|---|---|---|---|---|
| FI-1 entry-mid-fail | `YGHV_FAULT_INJECT_VARIANT=1`、`YGHV_FAULT_INJECT=1`、`YGHV_FAULT_INJECT_CORE=1` | `D:\yuanguard_fi\m3-fi1\YuanGuardHV\bin\yuanguard_hv.sys` | `426683AC35E6C1740FB96A6998AECE62D3FE5735EB7071B8328045A06A99C2CD` | 320,384 | `20261220_025249_fi1` | 隔离构建/静态标签核对；未上机 |
| FI-2 core-fail | `=2`、CORE=1 | `D:\yuanguard_fi\m3-fi2\YuanGuardHV\bin\yuanguard_hv.sys` | `91CEC674E1FF1D2151D1EC2AE058E69F8943EC80F8B7493A396CEA45295B3E6B` | 320,384 | `20261220_025705_fi2` | 同上 |
| FI-3 barrier-timeout | `=3`、CORE=1 | `D:\yuanguard_fi\m3-fi3\YuanGuardHV\bin\yuanguard_hv.sys` | `323F7DB734A98779847268EB017BD7CBDA1A2CD7C1EC50DE46C61C2B20EC8569` | 320,896 | `20261220_025809_fi3` | 同上 |
| FI-4 stop-ack-shortfall | `=4`、CORE=1 | `D:\yuanguard_fi\m3-fi4\YuanGuardHV\bin\yuanguard_hv.sys` | `E670BD2DA61265A6A812C14286B7898974DBD962928817FDCB21739E7C7905AD` | 320,384 | `20261220_025809_fi4` | 同上 |
| NO_DEVICE 重建 | `YGHV_NO_DEVICE=1`（无任何 FI 宏） | 真实树重建归档 `D:\yuanguard\logs\m3-gates-t4\no-device\bin\yuanguard_hv.sys`（影子副本 `D:\yuanguard_fi\m3-nodevice\YuanGuardHV\bin\yuanguard_hv.sys` 同哈希） | `9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F` | 295,296 | `20261220_032335`（真实树 `logs/run_build729.ps1`；t2 影子 `20261220_025809_nodevice` 哈希相同） | 真实树重建+产物门禁；未上机 |

- 签名均为测试证书 `CN=YuanGuardHV Test`；门禁记录的 `sig=UnknownError` 是测试证书链状态，按既有脚本设计只记录不判失败；不代表已加载验证。
- NO_DEVICE 归档的 `artifact_manifest.json` 记录 `build_config=206+coexist+gnpt`；归档内另有 map/manifest 等全量产物（`logs/m3-gates-t4/no-device/bin/`）。
- 只读复核（t4 报告 + t5 再次只读实测）：各影子 `logs/*.summary.json` 的 `build_exit=0`、`build_success_line=true`、`fail_lines=[]`、`real_artifacts_unchanged=true`、镜像哈希/大小与上表一致；归档 NO_DEVICE 镜像哈希 9D5D2A36…/295,296 已由 t5 再次只读核对。

### 1.2 回退点

| 用途 | 文件 | SHA-256 | 字节 | 说明 |
|---|---|---|---|---|
| 当前默认镜像（测试后首选恢复目标） | `D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys` | `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84` | 320,384 | 含 M3 修复（DEF-05/06/ARCH-03 改动）。t5 只读实测仍为该哈希；t4 已把它重建回同一字节。 |
| 当前已部署件（t5 只读实测，STOPPED） | `C:\yghv_pa.sys` | `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84` | 320,384 | 与 `bin`、`bin/artifact_manifest.json` 的 `deployed` 一致；上机测试会临时替换此文件，测试后必须恢复。 |
| 冻结基线包（M3 之前，最后手段） | `D:\yuanguard_baseline_20261219\artifacts\yghv_pa.deployed.sys`（另有同哈希 `artifacts\yuanguard_hv.bin.sys`） | `9296DB9D9C9817503D65B8053AA3364951A944F4F9E16BFB63BAEFD3536F2D6E` | 314,752 | 旧签名镜像，`SHA256SUMS.txt` 可核；**不含 M3 修复**，只作最后手段的冻结基线，不等同于 D49DA108。 |

- 恢复目标首选 **D49DA108…**（320,384 字节）：来源可为测试前对 `C:\yghv_pa.sys` 的备份，或始终未被变体构建触碰的 `D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`。
- `D:\yuanguard_baseline_20261219\` 另含源码 tar、旧 docs、config、SHA256SUMS：整包是 M3 之前的冻结基线；其中 `source\yuanguard-src-6c02280.tar.gz` 不含本轮 FI 改动。

## 2. 请用户确认的事项（执行前模板，已由 captain 按用户轮次授权实际执行；保留作历史）

请在下一条消息中明确列出批准的场景与时间窗口。一次可以只批准其中一项。（t7 注：以下勾选项与 §1「未上机」字样均为上机前原文。）

- [ ] 允许在维护窗口内对**本机**执行实机加载/卸载（`sc start yghvpa` / `sc stop yghvpa`）与临时替换 `C:\yghv_pa.sys`。
- [ ] 批准 **FI-1** entry-mid-fail（`426683AC…`）——预期加载失败、走统一回滚、服务最终 STOPPED。
- [ ] 批准 **FI-2** core-fail（`91CEC674…`）——预期屏障 failed=1、停止闸门真分支、回滚。
- [ ] 批准 **FI-3** barrier-timeout（`323F7DB7…`）——已知墙钟可能远超 10 秒、`sc start` 可能先报 SCM 超时；须给足等待时间，不得据此提前 `sc stop`/重启。
- [ ] 批准 **FI-4** stop-ack-shortfall（`E670BD2D…`）——已知会触发 Exit 假分支，残留 VPD/sharedVpData/MSRPM 一次性泄漏（不释放），只回收线程句柄/ctx。
- [ ] 批准 **NO_DEVICE=1** 重建件（`9D5D2A36…`，295,296 字节）——预期 RUNNING 后无设备名/无 `dev: link name`、`state` 按契约报 CreateFile error 0x2，再干净 STOPPED。
- [ ] 同意测试后按 §6 恢复 `C:\yghv_pa.sys` 为 `D49DA108…`/320,384 并复核服务 STOPPED、`verify_artifact.ps1 -DeployCheck` PASS。
- [ ] 知悉：若出现蓝屏/0xD1/0xCE/事件 1001/6008/boot 变化/新转储，立即停止后续场景并保留证据（测试环境应允许一次非计划重启，请先保存工作）。

## 3. 共同前置、步骤与取证（每个场景都做）

仅在用户明确确认后才由获授权执行者操作。以下命令式描述仅供确认范围；t5 未执行其中任何写操作/服务控制。

1. **只读基线**：记录 `Get-FileHash -Algorithm SHA256 C:\yghv_pa.sys`、`YuanGuardHV\bin\yuanguard_hv.sys` 均为 `D49DA108…`/320,384；`sc.exe query yghvpa` 为 `STOPPED`；记录 `LastBootUpTime`、系统日志 1001/6008 近况、`C:\Windows\Minidump` 最新条目。
2. **备份**：把 `C:\yghv_pa.sys`（D49DA108…）复制到测试者自定备份位置并核哈希；确认 `YuanGuardHV\bin\yuanguard_hv.sys` 与 `bin\artifact_manifest.json` 仍为 D49DA108…（变体候选都在仓库外影子目录或归档目录，不覆盖真实 `bin`）。
3. **部署候选（单独确认后）**：确认服务已 STOPPED（RUNNING 时复制会静默失败）→ 复制选定候选到 `C:\yghv_pa.sys` → 核对部署件哈希等于 §1.1 表内该场景哈希。
4. **记录起始点**：归档当前 `C:\Windows\yghv_progress.log`（若存在），随后每次加载 `yghv_trace_init` 会以 `FILE_OVERWRITE_IF` 重建该日志，加载后应复制留存为本场景证据再进入下一场景。
5. **执行加载/卸载**：`sc start yghvpa`；按 §4 读取 `C:\Windows\yghv_progress.log`、`sc query yghvpa`、注册表 `HKLM\SYSTEM\CurrentControlSet\Services\YghvDevice\DeviceName`、系统事件/启动时间/转储。失败注入场景不要求固定 Win32 错误码（由 SCM 映射）；以日志路径与最终状态为准。
6. **收尾复核**：无蓝屏/无新 1001/6008/boot 不变/无新 Minidump；部署件哈希仍等于本场景候选哈希（未被意外替换）。
7. **恢复**：每个场景结束（或全部批准场景结束）按 §6 恢复 `D49DA108…`。

**全局日志格式**：数值为 `label=0x` + 16 位十六进制（`yghv_trace_u64`）；下表期望值按本机 12 逻辑核 `created=0xc` 给出，若执行机核数不同，按实际 `created` 等比换算（`waitFor=created`，目标核默认索引 1）。下表的“必须不出现”同样按实际 `created` 判断。

## 4. 各场景读数判据

### 4.1 FI-1 entry-mid-fail（`YGHV_FAULT_INJECT=1`；候选 `426683AC…`）

预期关键日志（有序子序列；清理函数自身 trace 可夹杂）：
```text
npt set ok
regchan block entered
regchan start status=0x0000000000000000
regchan started=0x0000000000000001
hv ncr3=0x<hex>
dev: link name (user-visible part) =
YuanGuardHV_<8hex>
hv coexist dispatch
hv notify reg rc=0x0000000000000000
fi: entry mid fail injected
hv core reap: threads reaped=0x0000000000000000
hv core reap: threads unreaped=0x0000000000000000
entry rollback: core threads reaped=0x0000000000000000
entry rollback: live core threads=0x0000000000000000
```
- 注入点在设备/进程通知/regchan/hv_notify 登记之后、`YghvHvEntry` 之前；不创建核心线程、不产生 VPD。
- **必须不出现**：`hv entry rc=`、`hv core barrier:`、`pfail:`、`entry rollback: teardown deferred, core threads still alive`，以及正常卸载才有的 `hv vpd residual`/`hide live at unload`/`hv live vpd at end of unload`。（勘误：`hv ncr3=0x…` 是 `main.c:5917` 在 FI-1 hook 前的正常 trace，应当出现。）
- **通过判据（全部满足）**：① 上述有序日志命中，`regchan started=0x1` 与设备名出现在 FI marker 之前；② 加载请求以失败结束、服务最终 `STOPPED`（不是 RUNNING；`sc start` 的 Win32 错误码不强制固定值）；③ 回滚后注册表 `DeviceName` 值不存在，用户态 `\\.\YuanGuardHV` 打不开（如 CreateFile error 2），服务未加载；④ 无蓝屏、无新 1001/6008、boot 不变、无新 Minidump；失败返回后持续 ≥10 秒（期间产生普通进程创建/退出）仍无 0xCE；⑤ 部署件/真实 `bin` 基线哈希（恢复后）不变。
- **失败判据**：任一必需日志缺失/乱序；出现 `hv entry rc`；`live core threads` 非零；出现 rollback deferred 行；设备/注册表残留；任何蓝屏/1001/6008/boot 变化/新 dump。

### 4.2 FI-2 core-fail（`YGHV_FAULT_INJECT=2`，CORE=1；候选 `91CEC674…`）

预期关键日志（有序子序列；其它核的 `hv core thread returned` 可交错，不作固定条数要求）：
```text
hv coexist dispatch
hv notify reg rc=0x0000000000000000
fi: core fail injected idx=0x0000000000000001
hv core thread returned: idx=0x0000000000000001
hv core thread returned: status=0x00000000c0000001
hv core barrier: state k=<k>
hv core barrier: state value=<value>    (k=0..created-1；其中一个应为 0x5=FAILED)
hv core barrier: created=0x000000000000000c
hv core barrier: ready=0x00000000000000?? (< created)
hv core barrier: failed=0x0000000000000001
hv core barrier: waits=0x00000000000000?? (未到 0x2710)
pfail: cores asked to leave=0x000000000000000c
pfail: cores reported stopped=0x000000000000000c
pfail: wait passes used=0x000000000000???? (< 0x4e20)
hv core reap: threads reaped=0x000000000000000c
hv core reap: threads unreaped=0x0000000000000000
hv entry rc=0xffffffffc0000001
hv core reap: threads reaped=0x0000000000000000
hv core reap: threads unreaped=0x0000000000000000
entry rollback: core threads reaped=0x0000000000000000
entry rollback: live core threads=0x0000000000000000
```
- 说明：`hv entry rc` 的负 NTSTATUS 经符号扩展为 `0xffffffffc0000001`；`hv core thread returned: status` 为 `0x00000000c0000001`。
- **必须不出现**：`pfail: not all stopped, teardown deferred`、`devirt: shared vpd kept, cores in vmrun`、`entry rollback: teardown deferred, core threads still alive`、`hv core barrier: failed=` 非 1 或 `hv entry rc=0x0`、reap `unreaped` 非零。
- **通过判据（全部满足）**：① `fi: core fail injected idx=0x1` 出现；屏障 `failed=1` 且 `ready<created`；`hv entry rc=0xffffffffc0000001`；② `pfail: cores reported stopped == cores asked to leave == created(0xc)`；`wait passes used < 0x4e20`；无 `not all stopped`；`hv core reap: threads reaped=0xc, unreaped=0` 在 `hv entry rc` 之前出现；③ 回滚 reaper 第二次 `0/0`，`entry rollback: live core threads=0x0`，无 rollback deferred；④ 失败核没有进入 real-guest 无限 tick 循环（若出现 `not all stopped`、超时或蓝屏判 FAIL）；⑤ 设备/注册表/服务/事件/哈希判据同 §4.1。
- **已知资源限制**：失败 Exit 即使执行了 devirt+reap，也没有调用 `yghv_hv_free_residual_vpd` / `yghv_hv_unregister_all_vpd`；线程句柄与 ctx 被回收，但 VPD/sharedVpData/MSRPM 残留（静态推算 12 个 VPD，约 `0x6c000` 字节）。**不得记为“全部资源释放”**。

### 4.3 FI-3 barrier-timeout（`YGHV_FAULT_INJECT=3`，CORE=1；候选 `323F7DB7…`）

预期关键日志（严格顺序）：
```text
hv coexist dispatch
hv notify reg rc=0x0000000000000000
fi: barrier stall core idx=0x0000000000000001
... 其它正常核的 hv core thread returned: status=0x0000000000000000 ...
hv core barrier: created=0x000000000000000c
hv core barrier: ready=0x000000000000000b
hv core barrier: failed=0x0000000000000000
hv core barrier: waits=0x0000000000002710
fi: barrier timeout released idx=0x0000000000000001
hv core thread returned: idx=0x0000000000000001
hv core thread returned: status=0x00000000c0000001
pfail: cores asked to leave=0x000000000000000c
pfail: cores reported stopped=0x000000000000000c
pfail: wait passes used=0x000000000000???? (< 0x4e20)
hv core reap: threads reaped=0x000000000000000c
hv core reap: threads unreaped=0x0000000000000000
hv entry rc=0xffffffffc00000b5
hv core reap: threads reaped=0x0000000000000000
hv core reap: threads unreaped=0x0000000000000000
entry rollback: core threads reaped=0x0000000000000000
entry rollback: live core threads=0x0000000000000000
```
- 说明：目标核保持 `CREATED` 等待 stop-pending；屏障轮询 10000 次后打印 `waits=0x2710` 并返回 `STATUS_IO_TIMEOUT`（`0xC00000B5`，符号扩展 `0xffffffffc00000b5`）；Exit 调用 stop request 后目标核才打印 `released idx`、走失败尾部并正常 +1 后终止。`pfail:` 三行在 Exit 的 wait 循环结束后打印，所以 `released idx` 必须早于 `pfail: cores asked to leave`。
- **必须不出现**：`pfail: not all stopped`、`entry rollback: teardown deferred`、`unreaped` 非零、`hv entry rc=0x0` 或 `0xffffffffc0000001`（应为 `STATUS_IO_TIMEOUT`）。
- **通过判据（全部满足）**：① `fi: barrier stall core idx=0x1` 出现；屏障 `created=0xc`、`ready=0xb`、`failed=0x0`、`waits=0x2710`；② `released idx` 出现（只能由 stop 请求解除等待）；`cores reported stopped=0xc==asked`；`wait passes used<0x4e20`；devirt+reap 发生且 `reaped=0xc/unreaped=0`；`hv entry rc=0xffffffffc00000b5`；③ 其余回滚/设备/事件/哈希判据同 §4.1；④ 若屏障提前失败（`failed` 非 0 或 `waits` 非 `0x2710`）本次不算通过；若等待永不返回/服务卡死 → 记 FAIL/挂起并停止后续。
- **墙钟警告**：`waits=0x2710` 是计数不是秒数；10000 次 1ms `KeDelayExecutionThread` 的墙钟取决于定时器粒度（本环境曾测 timer floor 约 16ms，可能数十秒至上百秒）。`sc start` 可能先返回 SCM 超时（如 1053），**不能据此判失败或立刻 `sc stop`/重启**；须等到 progress log 出现 `hv entry rc` 与 `entry rollback: live core threads=0x0` 且服务 STOPPED 再取证，并预留充足时间预算。
- **已知资源限制**：同 FI-2，失败 Exit 不调用 residual VPD 释放/注销，VPD/sharedVpData/MSRPM 残留；不得称全部资源释放。

### 4.4 FI-4 stop-ack-shortfall（`YGHV_FAULT_INJECT=4`，CORE=1；候选 `E670BD2D…`）

预期关键日志（有序子序列）：
```text
hv coexist dispatch
hv notify reg rc=0x0000000000000000
fi: stop ack shortfall core idx=0x0000000000000001
hv core barrier: created=0x000000000000000c
hv core barrier: ready=0x00000000000000?? (< created)
hv core barrier: failed=0x0000000000000001
hv core barrier: waits=0x00000000000000??
pfail: cores asked to leave=0x000000000000000c
pfail: cores reported stopped=0x000000000000000b
pfail: wait passes used=0x0000000000004e20
pfail: not all stopped, teardown deferred=0x0000000000000001
pfail: live core threads=0x000000000000000c
hv entry rc=0xffffffffc0000001
hv core reap: threads reaped=0x000000000000000c
hv core reap: threads unreaped=0x0000000000000000
entry rollback: core threads reaped=0x000000000000000c
entry rollback: live core threads=0x0000000000000000
```
- **读数解释（不得误读）**：`pfail: live core threads=0xc` 是 `yghv_hv_live_core_threads()` 的**句柄槽计数**（Exit 假分支未调用 reaper，12 个句柄仍在），不是 12 个活线程；实际目标核已终止（只少一次 ack），其余 11 核已通过 stop 路径离开并各 +1。`pfail: not all stopped, teardown deferred=1` 是 Exit 内部保守分支，它跳过 `SvDevirtualizeAllProcessors()` 与内置 reaper，因此 `hv core reap` 首次出现应在 `hv entry rc` **之后**（rollback reaper 回收全部 12 个已终止线程）。`entry rollback: live core threads=0x0` 表示 rollback 不进入驻留分支，继续完成回滚的数据结构清理。
- **必须不出现**：`entry rollback: teardown deferred, core threads still alive`；`entry rollback: live core threads` 非零；`hv entry rc=0x0`；reap `unreaped` 非零；蓝屏/事件/boot 变化。`devirt: shared vpd kept` 不会打印（devirt 未被调用），不要把它当必需行。
- **通过判据（全部满足）**：① `fi: stop ack shortfall core idx=0x1` 出现；屏障 `failed=1`；`pfail: cores reported stopped=0xb`（`created-1`）、`wait passes used=0x4e20`（20000）、`pfail: not all stopped, teardown deferred=0x1`、`pfail: live core threads=0xc` 按序出现；② `hv entry rc=0xffffffffc0000001` 之前**没有** `hv core reap`；之后 rollback 出现 `hv core reap: threads reaped=0xc, unreaped=0`、`entry rollback: core threads reaped=0xc`、`entry rollback: live core threads=0x0`，且无 rollback deferred 行；③ 设备/注册表/服务/事件/哈希判据同 §4.1。
- **已知一次性泄漏（必须记录，不得写成已释放）**：Exit 假分支未调 devirt/reap，`SvVirtualizeAllProcessors` 分配的 VPD/sharedVpData/MSRPM 不在此路径释放；回滚也只回收线程句柄/ctx，未调用 `yghv_hv_free_residual_vpd` / `yghv_hv_unregister_all_vpd`。这是失败加载下用一次性泄漏换安全的保守结果。
- **覆盖边界**：FI-4 只验证 Exit 的 `stoppedNow < waitFor` 假分支与“回滚确认无活线程后继续拆毁”的联动，**不验证**“仍有活跃线程时”的 `deferred retention` 分支。

### 4.5 NO_DEVICE=1 重建件（候选 `9D5D2A36…`，295,296 字节，BUILD_ID `20261220_032335`）

这是 M3 改动后经真实树 `logs/run_build729.ps1` 重建的 NO_DEVICE 镜像（不是 M1 的旧 `17BA8916…`）。它**从未上机**；下列运行期读数来自设计/旧 NO_DEVICE 报告与正常路径预期，须以本轮实测为准。

- 预期关键读数：
  - `sc start yghvpa` → RUNNING（M3 正常 HV 启动路径）。
  - `C:\Windows\yghv_progress.log` 应出现运行期 `control device: NOT CREATED (YGHV_NO_DEVICE build)`（源码 `control_device.c:5778` 的 `LOG_INFO`；这是运行期日志，**不在构建日志里**——t4 已在归档镜像 ASCII 标签确认 1 处、构建日志 0 处）。
  - 出现 `hv entry rc=0x0`；正常路径预期还应有健康屏障（本机 12 核：`hv core barrier: created=0xc ready=0xc failed=0x0 waits=0x1`，来自 D49DA108 正常路径实机读数；NO_DEVICE 本轮未实测该行）。
  - **不得出现** `dev: link name`（设备未创建）。
  - 注册表 `HKLM\SYSTEM\CurrentControlSet\Services\YghvDevice\DeviceName` 值应为 **absent**。
  - 用户态 `YuanGuardHV\tools\yghv_ctl.ps1 state` 应失败：`CreateFile \\.\YuanGuardHV failed, Win32 error 0x2`（无设备，符合 NO_DEVICE 契约；M1 旧 NO_DEVICE 实测为 error 0x2）。
  - `sc stop yghvpa` → `STOPPED`（exit 0，不挂起）。DEF-04 的 `g_yghv_dev_inited` 守卫使未初始化 remove lock/cleanup 为 no-op；M3 台账下仍应干净卸载。
  - `LastBootUpTime` 不变；无新 1001/6008；无新 Minidump；无蓝屏。
- **通过判据（全部满足）**：① 加载后 RUNNING，出现运行期 NO_DEVICE 标签与 `hv entry rc=0x0`，无 `dev: link name`；② `DeviceName` 值 absent，PS `state` 按契约报 error 0x2；③ `sc stop` 后 STOPPED、无挂起；④ 无新 1001/6008/boot 变化/新 dump；⑤ 测试期间部署件哈希为 `9D5D2A36…`，恢复后回到 D49DA108…。
- **失败判据**：出现 `dev: link name` 或 `DeviceName` 值存在（说明 NO_DEVICE 未生效）；`sc start` 失败/蓝屏/挂起；`sc stop` 挂起或蓝屏；任何 1001/6008/boot 变化/新 dump。
- **说明**：NO_DEVICE 构建时已通过产物门禁（`ALL SOURCE/MAP CHECKS PASS`、`Build SUCCESS`、`BUILD_EXIT=0`、无 `[FAIL]`），但这不等于运行期通过；本项上机只补运行期证据。

## 5. 停止条件与失败处理（任何场景适用）

- 出现以下任一情况立即判该场景 **FAIL** 并停止后续场景：蓝屏或 0xCE/0xD1 等 bugcheck、事件 1001/6008、`LastBootUpTime` 变化、新 Minidump、服务意外 RUNNING 或卡死、必需日志缺失/乱序、出现 §4 列出的禁止行、`entry rollback: teardown deferred, core threads still alive`、恢复后哈希不是 D49DA108…。
- 失败后保留 `C:\Windows\yghv_progress.log` 副本、dump、事件证据；不要继续下一场景；先按 §6 恢复到 D49DA108… 并核对；再分析原因。
- 真 `liveNow != 0` 的 `deferred retention` 分支**没有上机宏**（`DriverEntry` 返回失败后镜像会被卸载，仍存活的核心线程恢复执行驱动代码有 0xD1/0xCE 风险）；不得尝试构造活核留存，只能静态/离线核对。FI-4 最终 `liveNow=0`，不构成对驻留分支的实机验证。
- FI-2/FI-3/FI-4 每次失败加载都会残留一次性 VPD/shared/MSRPM 非分页池（静态推算；无法在失败加载路径回收）。**建议**（非设计强制，需用户确认）：在这类场景之间做一次受控重启以清空残留，重启后重新建立 boot/事件/dump 基线再跑下一场景；若连续测试不重启，应在报告中记录累积残留。

## 6. 测试后恢复到 D49DA108（首选）

1. 确认服务 `sc.exe query yghvpa` 为 `STOPPED`（若仍在 RUNNING 且已确认场景已完成/失败已判定，才允许按失败处理流程 `sc stop`）。
2. 首选恢复源：测试前备份的 D49DA108… `C:\yghv_pa.sys` 副本，或 `D:\yuanguard\YuanGuardHV\bin\yuanguard_hv.sys`（t5 只读实测仍为 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`/320,384）。复制回 `C:\yghv_pa.sys`。
3. 核对 `Get-FileHash -Algorithm SHA256 C:\yghv_pa.sys` == `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`、大小 320,384；`sc.exe query yghvpa` 为 `STOPPED`。
4. 运行 `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tools\verify_artifact.ps1 -DeployCheck` → 预期 `PASS deploy check: bin == deployed == D49DA108…CE84`（该脚本会重写 `bin\artifact_manifest.json`，不复制/部署）。
5. 若用户要求整机回到 M3 之前的冻结基线：`D:\yuanguard_baseline_20261219\artifacts\yghv_pa.deployed.sys` = `9296DB9D9C9817503D65B8053AA3364951A944F4F9E16BFB63BAEFD3536F2D6E`/314,752 字节（`SHA256SUMS.txt` 可核）。它不含 M3 修复，是最后手段；选择它后已部署镜像不再是 D49DA108，须按规则同步 `docs/HANDOFF.md` 的 image-hash 行并重跑 `emit_current.ps1` 等，且 DEF-06 的 device-current 结论只对应 D49DA108 而非旧镜像。

## 7. 上机后需要补的记录（本轮未做，因为没有上机数据）

- 新写一份实机报告（如 `reports/M3-fault-injection-device-YYYYMMDD.md`），逐场景记录：实际执行时间、部署件哈希、完整 progress.log 关键行、`sc start/stop` 输出、注册表、事件/启动时间/转储、恢复复核结果。
- 仅当某场景真实取得通过读数后，才把对应证据写入 `schema/records.txt`：例如 FI-1 通过可补强 DEF-05 失败回滚；FI-2/FI-3 通过可补强 H2/H3 真分支；FI-4 通过只补强 H3 假分支+回滚收尾（不得写成 deferred retention 已验证）；NO_DEVICE 通过才可把 ARCH-03 的 NO_DEVICE 集成标为已实测，但 ARCH-03 因缺正式 owner/phase 元数据仍为 `partial`。
- 任何设备实测都须如实写 F2 残留限制；`run_fi_shadow_build.ps1` 的 F3 加固（build.bat 校验 FI-1 依赖 206/coexist 与 FI=0 拒绝）仍是待办，不在本轮改动。

## 8. 本清单没有做的事

- 没有 `sc start`、`sc stop`、复制/覆盖 `C:\yghv_pa.sys`、加载/卸载、故障注入、重启；没有修改任何源码、`build.bat`、构建产物、部署件或测试文件。
- 本清单中的期望读数来自设计规格、静态复审、历史 M1 NO_DEVICE/正常路径实机报告与构建日志，**不是本轮实机证据**。
