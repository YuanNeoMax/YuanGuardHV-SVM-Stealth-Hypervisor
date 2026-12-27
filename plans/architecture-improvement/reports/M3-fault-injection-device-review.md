# M3 实机补证报告与证据日志独立复审（t6）

- 日期：2026-12-20（本地）
- 角色：fi-designer（独立复审；只读核对；**未修改**被审报告、记录、源码、日志，未执行任何 `sc start/stop`、设备打开以外的设备操作、部署、加载/卸载、重启或 commit）
- 复审对象：`plans/architecture-improvement/reports/M3-fault-injection-device-20261220.md`（下称“实机报告”）；`plans/architecture-improvement/reports/evidence-M3-20261220/` 下 6 个 progress.log；`work/device-fi/` 原始日志与备份镜像；当前环境只读状态。
- 证据归档一致性：6 个 evidence 副本与 `work/device-fi/` 原始日志逐一 SHA-256 完全一致（见 §5）。

## 1. 复审结论

**实测证据支持五个场景的 PASS 判定；报告存在 1 处必须更正的事实错误与若干证据范围/措辞需修正，均不推翻功能 PASS。**

1. **FI-1/FI-2/FI-3/FI-4/NO_DEVICE 的原始 progress.log 与实机报告引用的关键行、顺序、计数逐项相符**（FI-1 的“必须不出现 `hv ncr3=`”除外，见 C1）；关键分支均可在原始日志中找到直接证据。
2. **FI-2/FI-3/FI-4 的偏差记录属实且未被隐瞒**：三者 `pfail: wait passes used=0x0000000000004e20` 均达到 20000 上限；FI-4 `stopped=0xa`、`deferred=0x2` 与设计预期 `0xb`/`0x1` 不同，实机报告 §1 表与 §2.4 均明确写出“带偏差/偏差记录”。三场景的实质安全性质（停止闸门终检分支、reaper 释放、回滚未驻留）仍成立，故“附偏差记录 PASS”成立；但表述上不应称为“全部设计数值判据严格满足”（见 C3）。
3. **F2 残留与真 `liveNow!=0` 未被过度声称**：实机报告 §4 明确写 F2 残留（FI-2/3/4 失败 Exit 未调用 residual 释放，12 VPD 约 0x6c000 字节为静态推算）、真 `liveNow!=0` 驻留分支无上机验证、仅静态/离线；并把 FI-4 的 `live core threads=0xc` 正确解释为句柄槽计数、最终 `entry rollback: live core threads=0x0`。这些限制记录合格。
4. **需更正项 C1（必须，文档级）**：实机报告 `:43` 写 FI-1“**未出现** `hv entry rc=`、`hv ncr3=`、`hv core barrier:`…”，但原始 `fi1.progress.log:32` 明确为 `hv ncr3=0x00000000c7b3c000`。`hv ncr3` 是 `main.c:5917` 在 FI-1 hook（`main.c:5981`）之前的正常 trace，**应当出现**；报告：43 的 must-not 列表错误，且报告 §2.1 的“关键片段”省略了该行（从 regchan started 直接跳到 dev link name）。同一错误还源起于设计报告 `M3-fault-injection-design.md:149,230` 与确认清单 `M3-device-confirmation-checklist.md:85`（清单片段亦缺 line32）。这是标准/文档错误，不影响 FI-1 实际 PASS（无 `hv entry rc`/barrier/pfail/deferred 的事实仍成立）。
5. **需补充/澄清项 C2（证据出处）**：`work/device-fi/` 只归档了 6 个 progress.log + 1 个备份 sys，没有归档操作员当时的 `sc start/stop` 控制台输出、`sc query`、注册表查询、设备打开、事件/启动时间/Minidump 命令回显。当前环境只读状态可以佐证最终全局状态（boot 未变、只有 00:33 的旧 1001/6008、最新 dump 仍 00:33:55、服务 STOPPED、最终哈希、当前 `DeviceName` 缺失、设备打不开、manifest 于 04:04:25 重写），但**逐场景的 `sc start` exit 31/31/121/31/0、FI-3 04:00:17 起约 157 s、每场景后单独检查的设备/事件状态、FI-1 的具体 10 秒进程创建或设备错误文本**无法从归档文件独立复核，只能作为操作员现场观察记录；见 C2。
6. **工作树与部署复核通过**：当前 `bin/yuanguard_hv.sys == C:/yghv_pa.sys == D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`，均 320,384 字节；`yghvpa` STOPPED；`HEAD=6c022807e06370382afa469e0258fab1cf0e67f6` 未变，无新提交；tracked 工作树改动仍为同一 10 个已修改文件 + 既有未跟踪项（`plans/` 等）。无新增 commit/push。

**综合判定：实测 PASS 成立；报告需按 C1 做文档勘误，并按 C2 限定/补齐未归档观察的出处，按 C3 调整两处推断性措辞。无需因 C1-C3 重新上机。**

## 2. 逐场景原始日志核对表

记号：raw = `plans/architecture-improvement/reports/evidence-M3-20261220/<file>.progress.log`（与 `work/device-fi/` 原始副本哈希一致）。报告行号指 `M3-fault-injection-device-20261220.md`。raw 的 64 位 hex 均为定宽 16 位；报告摘录用 NTSTATUS 短写（如 `0xc0000001`）时与 raw 语义一致但非逐字。

### 2.1 FI-1 entry-mid-fail（`fi1.progress.log`，46 行）

| 报告引用/声称 | 原始日志核对 | 结论 |
|---|---|---|
| 设备/regchan 已登记、dev 名 `YuanGuardHV_9e1d9821`（报告 :33-36） | raw:28 `npt set ok`；29 block entered；30 start status=0；31 started=1；33 dev link label；34 `YuanGuardHV_9e1d9821`；35 coexist dispatch；36 notify rc=0 | 一致 |
| `fi: entry mid fail injected`（报告 :37） | raw:37 完全一致 | 一致 |
| reaper 0/0 → rollback reaped 0/0 live 0（报告 :38-41） | raw:38 reaped=0x0；39 unreaped=0x0；40 rollback core threads reaped=0x0；41 live core threads=0x0 | 一致 |
| 随后既有清理读数（报告 :43） | raw:42 split refusals=0x0；43 reserve pages left=0x200；44-46 refill*=0 | 一致 |
| 无 `hv entry rc=` / `hv core barrier:` / `pfail:` / rollback deferred / `hv vpd residual` / `hide live at unload` | 程序检索这 6 类在 fi1 中均为 0 行 | 一致 |
| **“未出现 `hv ncr3=`”**（报告 :43） | **raw:32 `hv ncr3=0x00000000c7b3c000`**；且 fi2/fi3/fi4/nodevice 同位置 raw:32 也都有 | **报告错误（C1）**；正常预期，非缺陷 |
| 10 秒后+进程创建/退出后仍无 0xCE；DeviceName 值缺失/设备打开失败 | progress.log 不记录这些操作；mtime 显示 fi1 保存 03:58:44、fi2 保存 03:59:29（相隔 45 s），当前 boot/事件/dump 佐证全局无新崩溃；“进程创建/退出、每场景注册表检查、设备错误文本”无归档命令回显 | 无崩溃结论可佐以全局状态与时间差；具体操作未归档（C2） |

**FI-1 判定：PASS 成立**（实现路径、0 线程回收、无 entry/barrier/pfail/deferred 证据充分）；需按 C1 更正 must-not 列表与片段。

### 2.2 FI-2 core-fail（`fi2.progress.log`，104 行）

| 报告引用/声称 | 原始日志核对 | 结论 |
|---|---|---|
| 标记 `fi: core fail injected idx` 37 行 | raw:37 完全一致（64 位 idx=1） | 一致 |
| 目标核 returned idx=1/status=0xc0000001（44/45 行） | raw:44 idx=0x1；raw:45 status=0x00000000c0000001；raw:47-85 有交错的其他核 trace；state k=1 → value=5（raw:61-62） | 一致（报告为短写；raw 64位为 `0x00000000c0000001`） |
| 屏障 created=c ready=6 failed=1 waits=0 | raw:86-89 完全一致 | 一致 |
| asked=stopped=c；wait passes=0x4e20 | raw:90 asked=0xc；91 stopped=0xc；92 wait passes=0x4e20 | 一致；预算打满偏差已记录（原设计 `<4e20` 未满足，见 §3） |
| reap 12/0（93/94）→ entry rc `0xffffffffc0000001`（95）→ 回滚 reap 0xc/0（96/97）→ rollback 0/0 live 0（98/99） | raw:93 reaped=c；94 unreaped=0；95 rc 完全一致；96 reaped=0；97 unreaped=0；98 rollback reaped=0；99 live=0 | 一致 |
| 无 `not all stopped` / `devirt: shared vpd kept` / rollback deferred | 检索三串均 0 行；`pfail:` 仅 90-92 三行 | 一致；Exit 真分支 `stoppedNow>=waitFor` 有 devirt+reap 证据 |

**FI-2 判定：PASS 成立（带时序偏差）**：停止请求后最终 `stoppedNow=0xc == waitFor=0xc`，Exit 真分支调用 devirt+reap（raw:93-94），回滚再次 reaper（raw:96-99）并进入清理（raw:100-104 NPT/reserve 清理行，对应 `protect.c:603-607` 在 `yghv_protect_cleanup` 中）。严格设计阈值 `wait passes used <0x4e20` 未满足，但安全分支正确；报告已记录。

### 2.3 FI-3 barrier-timeout（`fi3.progress.log`，81 行）

| 报告引用/声称 | 原始日志核对 | 结论 |
|---|---|---|
| `fi: barrier stall core idx=0x1`；其余 11 核 status=0x0 | raw:37 标记；raw:38-59 前有 11 个 `hv core thread returned: idx=...` 与 11 个 `status=0x0000000000000000`（脚本计数=11） | 一致 |
| 屏障 created=c ready=b failed=0 waits=0x2710 | raw:60-63 完全一致（wait=10000 十进制） | 一致 |
| released idx=1 在 pfail 之前 | raw:64 `fi: barrier timeout released idx=0x1`；raw:65 idx=1；raw:66 status=0x00000000c0000001；raw:67 `pfail: cores asked to leave` | 一致；严格顺序 released(64) < asked(67) < stopped(68) |
| asked=stopped=c；wait passes=0x4e20；reap 12/0（70/71）；rc `0xffffffffc00000b5`（72） | raw:67 asked=c；68 stopped=c；69 wait passes=0x4e20；70 reaped=c；71 unreaped=0；72 `hv entry rc=0xffffffffc00000b5` | 一致 |
| 回滚 reap 0/0、live=0、无 deferred/unreaped | raw:73-76 均 0/0/0/0；无 not all stopped/deferred/devirt kept | 一致 |
| sc start 04:00:17 发起、约 157s、exit 121 | progress 日志无此文本；mtime fi3.progress.log=04:02:54 与 04:00:17+157s 吻合（04:02:54），本机 System 日志 03:50–04:09 无任何事件可佐证 SCM/退出码；无命令回显归档 | 时间差/mtime 一致但操作输出未归档（C2） |

**FI-3 判定：PASS 成立（带时序偏差）**：屏障确实跑满 `waits=0x2710`，目标核仅在 Exit 置 stop 后释放并失败退出；终检 stopped=asked=c，devirt+reap 完成，entry 返回 `STATUS_IO_TIMEOUT`；同 FI-2，wait budget 打满但安全分支正确且已记录。

### 2.4 FI-4 stop-ack-shortfall（`fi4.progress.log`，104 行）

| 报告引用/声称 | 原始日志核对 | 结论 |
|---|---|---|
| 37 标记 idx=1；目标核 returned idx/status（44/45） | raw:37 标记完全一致；raw:44 idx=1；raw:45 status=0x00000000c0000001 | 一致 |
| 屏障 created=c ready=6 failed=1 waits=0（85-88） | raw:85-88 完全一致；state k=1/value=5 在 raw:60-61 | 一致 |
| asked=c（89）；**stopped=a**（90）；wait passes=4e20（91）；**deferred=2**（92）；live core threads=c（93） | raw:89 asked=0xc；90 stopped=0x000000000000000a；91 wait passes=0x4e20；92 `pfail: not all stopped, teardown deferred=0x0000000000000002`；93 live core threads=0xc | 完全一致 |
| entry rc `0xffffffffc0000001`（94）之前无 reap | raw:94 entry rc；第一次 `hv core reap` 出现在 raw:96 | 一致；Exit 假分支未调用内置 reaper/devirt |
| 迟到返回行（95）：`hv core thread returned: status=0` | raw:95 `hv core thread returned: status=0x0000000000000000`（该行只有 status，无 idx；在整个日志中 normal status=0 共 11 条、idx 共 12 条（含目标核 idx=1）、target failure status 1 条；raw:95 是最后一个 normal status） | 一致（报告省略 16 位零填充；描述“status=0”语义正确） |
| rollback reap 12/0（96/97）→ rollback reaped=c（98）→ live=0（99）；无 rollback deferred | raw:96 reaped=0xc；97 unreaped=0；98 rollback core threads reaped=0xc；99 live=0；全文无 `entry rollback: teardown deferred, core threads still alive` | 一致 |
| 后续 NPT/reserve 清理行表明回滚继续拆数据结构 | raw:100-104 为 protective cleanup 的 npt/reserve trace（与 `protect.c:603-607` 位置一致，进入 `yghv_protect_cleanup`） | 一致 |
| 设计期望 stopped=0xb/deferred=1 vs 实测 0xa/2 | raw 明确 0xa/2；报告 §1 表、§2.4、§4 均记录偏差，未写成 0xb/1 | 偏差记录属实 |
| “某正常核 ASM +1 晚于 20000 预算耗尽”的因果解释 | raw 直接证明：预算=4e20、终检 stopped=a < asked=c、deferred=2、有迟到 normal returned；**ASM 计数逐核若无独立 trace**，“具体某正常核何时 +1”系结合代码的合理解释，非日志直接观测；reaper 96-98 证明随后 12 线程全部终止 | 推断合理但应标明为推断（C3） |

**FI-4 判定：PASS 成立（保守假分支触发，计数偏差已记录）**：`stoppedNow(0xa)<waitFor(0xc)` 时 Exit 走保守假分支（不 devirt/reap/不拆 shared 的证据：raw:92-94 与首次 reap raw:96 在 entry rc 之后）；回滚 reaper 成功确认 12 线程终止、live=0、未进入 deferred retention；残留限制如实记录。

### 2.5 NO_DEVICE=1（`nodevice.progress.log` 63 行 + `nodevice-stop.progress.log` 111 行）

| 报告引用/声称 | 原始日志核对 | 结论 |
|---|---|---|
| 加载：npt set ok → regchan started=1 → coexist → notify rc0 → barrier 12/12/0/1 → rc0；**无 dev link/name** | load raw:28-31、33-34；59-62 created=c ready=c failed=0 waits=1；63 rc=0；全文无 `dev: link name` / `YuanGuardHV_...`（检索计数 0）；load 与 stop 前半（raw:1-63）相同启动序列 | 一致 |
| `sc start` exit0 → RUNNING；`sc stop` exit0 → STOPPED | progress 无退出码/状态；load mtime 04:04:03、stop mtime 04:04:07；当前只读服务 STOPPED；无历史运行态快照 | 停机终态可证；当时 RUNNING/退出码无归档命令回显（C2） |
| 卸载：vpd residual before=c invmrun=0 stopped=c freed=c slots=c reason=0；hide live=0；live vpd after clear=0；dr*=0；mem pte*=0；end=0 | stop raw:88 before=c；89 invmrun=0；90 stopped=c；91 freed=c；92 slots=c；93 reason=0；97 hide live=0；98 after clear=0；99-101 dr=0；107-110 pte*=0；111 end=0；69/70 reap 12/0；79 invmrun=0 | 一致 |
| 卸载后 boot/无事件/无新 dump/DeviceName 缺失 | 当前 boot=2026-12-20 00:33:37；System 1001/6008 仅 00:33:42/55；最新 Minidump 00:33:55；当前注册表键存在但 DeviceName 为空；当前 progress 文件与 nodevice-stop raw 哈希一致 | 一致（历史每个时点无单独归档，但全局状态佐证） |
| 注册表 DeviceName 缺失；`yghv_ctl.ps1 state` exit1 Win32 error 0x2；直接打开失败 | progress 仅证无 dev link；当前只读设备打开报 `Could not find file \\.\YuanGuardHV`；当前注册表 DeviceName 空；`yghv_ctl` exit1/0x2 的原始回显不在归档 | 定性与最终状态一致；具体命令输出未归档（C2） |

**NO_DEVICE 判定：PASS 成立**：加载/卸载 progress 满足全部日志判据（正常 barrier、无设备名、正常回收释放读数、无崩溃状态），符合 NO_DEVICE 契约；控制面不可用与无设备名的现场数值部分未归档，见 C2。

## 3. 偏差、过度声称与判定口径核对

### 3.1 PASS 判定是否成立

| 场景 | 核心安全/清理事实（均有原始日志直接行） | 是否满足实机报告/确认清单的实质通过条件 | 判定 |
|---|---|---|---|
| FI-1 | marker 37 在两处设备/回调/regchan/hv_notify 登记之后；38-41 reaper 0/0、rollback reaped 0/live 0；无 entry rc/barrier/pfail/deferred | 满足（“未出现 hv ncr3”是错误标准，不影响本路径实质） | PASS 成立 |
| FI-2 | failed=1（88）；asked=stopped=c（90/91）；Exit devirt+reap 12/0（93/94）；entry rc 0xC0000001（95）；rollback reap 0/0 live0（96-99） | 实质满足；wait passes 达到 0x4e20 上限而非设计 `<0x4e20`，终检 stopped==asked 且真分支确实执行 | PASS 成立（带时序偏差，报告已记） |
| FI-3 | waits=0x2710（63）；released 64 在 asked/stopped（67/68）之前；stopped=asked=c；devirt+reap 12/0（70/71）；entry rc 0xC00000B5（72）；rollback 0/0 live0（73-76） | 实质满足；同 FI-2 wait budget 达上限；目标核只在 Exit stop 后释放；无 not all stopped/deferred | PASS 成立（带时序偏差，报告已记） |
| FI-4 | failed=1（87）；stopped=a（90）< asked=c（89）；wait 4e20（91）；deferred=2（92）；live slots=c（93）；entry rc 0xC0000001（94）前无 reap；rollback reap 12/0（96/97）、reaped=c（98）live=0（99）；无 rollback deferred | 实质满足 H3 假分支与回滚不驻留；计数偏离设计预期 0xa/2 vs 0xb/1 已如实记录；F2 残留未过度声称 | PASS 成立（带计数偏差，报告已记） |
| NO_DEVICE | load barrier 12/12/0/1、rc0、无 dev link（nodevice:28-63）；stop freed=c/slots=c/reason0、hide live0、vpd after clear0、invmrun0、reap12/0、end0（nodevice-stop:69-111） | load/stop 日志判据全部满足；无蓝屏由全局状态佐证；控制面命令细则未归档 | PASS 成立（带 C2 证据范围说明） |

### 3.2 wait passes 打满（FI-2/3/4）与 FI-4 计数偏差是否过度声称

- **原始事实**：FI-2 raw:92、FI-3 raw:69、FI-4 raw:91 均为 `wait passes used=0x0000000000004e20`（20000 上限）。FI-4 raw:90/92 为 `stopped=0xa`、`deferred=0x2`。
- **实机报告的处理**：§1 汇总表 FI-2/FI-3/FI-4 均标“带时序偏差记录/带偏差记录”；§2.2/§2.3 明写“而非设计期望 <0x4e20”；§2.4 明写“设计预期 0xb/1，实测 0xa/2，不得写成期望值”；§4 再次列为局限。**不存在隐瞒或把偏差写成预期值**。
- **判定口径**：若逐字执行确认清单 §6.2 通过判据②“`wait passes used < 0x4e20`”，FI-2/FI-3 不满足该数值子条件；但安全关键条件是停止闸门以 `stoppedNow >= waitFor` 决定是否拆 devirt/reap，FI-2/3 的 `stoppedNow == waitFor == created`、raw:93/94 与 70/71 的 reaper 12/0 证明真分支正确执行；预算打满只说明停止计数在 20000 次预算内未稳定到全，与“闸门误拆/漏拆”不同。故应继续判 PASS，但报告/记录措辞应为“**实质通过（wait passes 上限偏差已记录）**”，不要写“全部设计数值判据严格满足”。
- **FI-2/3 预算打满的解释**：raw 只能证明循环以 waited==20000 退出（“最后一次 while 条件第二项为假”），以及退出后采样 `stoppedNow=0xc`；无法仅凭日志确定 stopped 计数达到 0xc 恰在哪次迭代。实机报告 :50 的“最后一次检查时 stopped 计数已到 0xc”应改为“**循环因预算上限退出后采样 stoppedNow=0xc，真分支正确执行**”（推断措辞，不影响 PASS）。
- **FI-4 计数偏差解释**：设计 FI-4 目标核跳过自身 C 侧 stopped+1；safe 预期应比 created 少 1，即最终最多 0xb。实测采样 0xa 表示另有 1 个正常核的 ack 在采样时未计入，故 deferred=2；raw:95 的迟到 normal returned status=0 支持存在滞后正常核；但日志没有逐核 ASM `lock inc` 时间戳，报告“某个正常核 ASM 路径 +1 发生在预算之后”是合理解释而非直接观测。可写成“**与一个正常核的停止确认晚于采样一致**；reaper 结果证明全部终止”。这不影响 PASS。

### 3.3 F2 残留与真 liveNow!=0 是否被过度声称

- **F2**：实机报告 §4 :83 写“FI-2/FI-3/FI-4 的失败 Exit 路径均未调用 `yghv_hv_free_residual_vpd` / `yghv_hv_unregister_all_vpd`…VPD/sharedVpData/MSRPM 残留（静态推算 12 个 VPD，约 0x6c000 字节）；不得称全部资源释放”。与源码/日志一致：失败路径日志没有 `hv vpd residual`/`end of unload`（这些只在正常卸载），fi2/3/4 也没有成功 free residual 的读数；12 VPD 和约 0x6c000 字节是静态推算而非仪器测量，报告已标注“静态推算”，**未过度声称**。NO_DEVICE 正常卸载 freed=c 不适用于 FI-2/3/4。
- **真 `liveNow != 0`**：报告 §4 :84 明写无上机宏、仅静态/离线、FI-4 最终 live=0 不进入该分支；与原始日志一致（fi4 无 `entry rollback: teardown deferred, core threads still alive`，99 行 live=0）。**无过度声称**。
- **F3 未实施**：报告 §4 :86 如实记录；不是本轮设备测试结论。ARCH-03 未实现如实记录。

## 4. “共同系统判据”可佐证程度

实机报告 :21 声称“共同系统判据（全部场景满足）：`LastBootUpTime` 保持 00:33:37；系统日志 1001/6008 无新事件；Minidump 最新 00:33:55；每场景结束后服务 STOPPED、注册表 DeviceName 值不存在、`\\.\YuanGuardHV` 打不开（CreateFile error 2）”。逐项：

| 声称 | 本轮只读实测/归档核对 | 可佐证程度 |
|---|---|---|
| `LastBootUpTime` 保持 `2026-12-20 00:33:37` | `Get-CimInstance Win32_OperatingSystem` 当前为 `12/20/2026 00:33:37`（本轮采样 04:08） | 最终状态强佐证测试期内未重启；无法证明每次中间采样时点，但 boot 单调不变可覆盖全局 |
| 系统日志 1001/6008 无新事件 | `Get-WinEvent` 自 00:00 起仅返回 00:33:42(6008)、00:33:55(1001) 两条旧记录；03:50–04:09 无任何 System event | 强佐证测试期（03:58–04:07 日志 mtime）无新 1001/6008；旧事件属 00:33 首测，与报告一致 |
| Minidump 最新仍 `2026-12-20 00:33:55` | `C:/Windows/Minidump` 最新 `122026-17734-01.dmp` 属性 00:33:55；`MEMORY.DMP` mtime 00:33:40 | 强佐证无新 dump |
| 服务 STOPPED | 当前 `Get-Service yghvpa` = Stopped；当前 progress log hash 与 nodevice-stop raw 一致 | 强佐证最终 STOPPED；历史逐场景中间状态无归档快照 |
| 每场景结束后注册表 DeviceName 值不存在 | 当前 `HKLM:/SYSTEM/CurrentControlSet/Services/YghvDevice` 键存在、`DeviceName` 为空；归档 progress 中 fi1-4 的 `dev: link name` 各出现一次（说明加载时曾发布），但逐场景注册表查询无归档回显 | 仅最终状态可证；逐场景中间检查属操作员现场观察 |
| `\\.\YuanGuardHV` 打不开（CreateFile error 2） | 当前只读尝试 `[IO.File]::Open(\\.\YuanGuardHV,...)` 抛 `Could not find file \\.\YuanGuardHV`（托管异常 HRESULT 0x80131501，非直接 Win32Code 原始值）；无归档命令回显 | 当前打不开可证；具体“CreateFile error 2”及逐场景测法无法从归档复核 |
| `sc start` exit 31/31/121/31/0、`sc stop` exit 0、FI-3 04:00:17 起 157 s、NO_DEVICE RUNNING、`yghv_ctl state` exit1 Win32 0x2 | 归档仅 progress; System 03:50–04:09 无事件；无操作命令 transcript。mtime：fi1 03:58:44、fi2 03:59:29、fi3 04:02:54、fi4 04:03:07、nodevice 04:04:03、nodevice-stop 04:04:07；fi3 mtime 与“04:00:17+157s=04:02:54”吻合 | **无法独立复核**；作为操作员现场观察/时间线自洽，建议归档原始输出或标注“未归档现场读数” |
| FI-1 失败返回后 >10 秒且普通进程创建/退出无延迟 0xCE | fi1 mtime 03:58:44 → fi2 mtime 03:59:29 间隔 45 s；全局无新事件/dump；具体进程创建无归档 | 无崩溃结论可佐证；具体进程事件属于现场操作未归档 |

**结论**：全局单调系统判据（boot、旧 1001/6008、旧 dump、最终服务/最终哈希）可由当前环境和归档 corroborate；**逐场景命令退出码、每场景中间状态检查、具体设备错误/控制面错误文本、FI-3 起点与耗时**只能靠实机报告自述，归档中无原始回显，不能声称全部由归档文件独立证实。这不推翻 progress.log 直接证据支撑的 PASS，但应按 C2 修正表述或补档。

## 5. 证据文件与最终工作树/部署只读复核

### 5.1 证据副本哈希（evidence 与 work/device-fi 完全一致）

| 文件 | SHA-256 |
|---|---|
| `fi1.progress.log` | `5C57461B9FBE8A6C96744E5F26C50900FD84E044BE35F795683599BA945E1FE8` |
| `fi2.progress.log` | `6499B20DE7BFE5595FE2CF6DE16EA1B9971282CDF43911A999A8855A877410E4` |
| `fi3.progress.log` | `AF2C33EA0EBC3BDC2F5E7C60BF500D3BD963261A5C9FED40FF27BBEFF4343B1A` |
| `fi4.progress.log` | `A1E6458692369CEEE4F1D6EAE063175E3B43639A68231B05BE9F3E3CC32D1F4B` |
| `nodevice.progress.log` | `982D11E7DF7793E0F28C4829D921F7E438AD846E32F24CFDD30415B81A65741B` |
| `nodevice-stop.progress.log` | `FA05C754328CAA03763D380E17D0B8567E1BDC136CE02DF174978D4568D087E2` |
| `work/device-fi/yghv_pa.D49DA108.backup.sys` | `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`（320,384 字节） |

- evidence 目录还含 6 个 progress 副本（上表逐一与 `work/device-fi/` 同名文件哈希一致）；**未发现**原始命令 transcript/JSON 等其他文件，`work` 树仅列出 `work/device-fi/` 6 logs + 备份 sys。
- 当前 `C:/Windows/yghv_progress.log` SHA-256 = `FA05C754…87E2`，与 `nodevice-stop.progress.log` 相同，mtime 04:04:07；表明最后一次运行留下的是 NO_DEVICE 卸载日志，之后未加载；`bin/artifact_manifest.json` mtime 04:04:25（`generated_at=2026-12-20 04:04:25 +08:00`）在最后日志之后，与实机报告 §3 “恢复后 verify_artifact -DeployCheck 重写 manifest”一致。

### 5.2 最终部署/镜像/服务/git

| 检查 | 本轮只读实测（约 04:08 本地） | 结果 |
|---|---|---|
| `YuanGuardHV/bin/yuanguard_hv.sys` | 320,384 字节；SHA-256 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`；mtime 03:31:40 | 与基线一致 |
| `C:/yghv_pa.sys` | 320,384 字节；SHA-256 `D49DA108…CE84`；mtime 01:49:14 | 与 bin 一致（恢复为默认 D49） |
| 候选镜像 | m3-fi1 `426683AC…99C2CD`/320,384；m3-fi2 `91CEC674…5B3E6B`/320,384；m3-fi3 `323F7DB7…EC8569`/320,896；m3-fi4 `E670BD2D…905AD`/320,384；m3-nodevice `9D5D2A36…927834F`/295,296 | 全部与实机报告表 §1 哈希/大小一致（候选位于影子树，不在部署路径） |
| `artifact_manifest.json` | `source_commit=6c022807…`、`tracked_dirty_count=10`、image D49DA108…/320384、deployed D49DA108…、generated 04:04:25 | 与最终恢复状态一致 |
| 服务 `yghvpa` | `Get-Service` = Stopped | 与报告一致（未执行任何 sc 操作） |
| 无新崩溃 | boot `2026-12-20 00:33:37`；1001/6008 仅 00:33:42/55 旧事件；最新 minidump 00:33:55 | 无新 boot/dump/1001/6008 |
| git | `git log -1` HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`（2026-12-13）；`git status --short`：10 个既有 M 文件 + 既有未跟踪（`.agent-teams/`、`.release/notes-*`、`tools/emit_current.ps1`、`tools/verify_artifact.ps1`、`plans/`） | 无新增提交；设备测试未改源码/tracked 清单；HEAD 未变 |

注：`git status` 未显示 `work/` 日志变化，因为 `work/` 属未跟踪/忽略工作产物；实机报告/证据/记录在未跟踪 `plans/` 内。Git HEAD 与报告前一致。

## 6. 需修正点（C1-C3；不要求重跑上机）

### C1（必须，文档勘误）：FI-1 “未出现 hv ncr3”错误

- 实机报告 `M3-fault-injection-device-20261220.md:43`：删除 must-not 列表中的 `hv ncr3=`；`§2.1` 的 FI-1 有序片段（:29-41）补入 raw:32 `hv ncr3=0x00000000c7b3c000` 于 `regchan started` 后、`dev: link name` 前，并注明它早于 FI-1 hook。
- 同步修正同一上游标准错误：`M3-fault-injection-design.md:149`（“尚无 … 无 `hv ncr3`”应改为已由 206-C 块 `:5917` 打印 `hv ncr3`、`:5930` `hv coexist dispatch`；hook 在 `:5981`）与 `:230` must-not 列表；`M3-device-confirmation-checklist.md:85` 及 §7 FI-1 片段补 raw:32。
- 依据：所有 5 份加载日志（fi1/fi2/fi3/fi4/nodevice）均在 `raw:32` 有 `hv ncr3=…`（值各异），它是 206 coexist 的正常 trace，不是失败迹象；删除后 FI-1 其余 must-not（`hv entry rc=`/`hv core barrier:`/`pfail:`/rollback deferred/卸载专属行）仍全部成立。

### C2（应补/应限定，证据出处）：未归档的操作员读数与证据范围

- 实机报告 §1 :21 “共同系统判据（全部场景满足）”与 §2 中以下内容在 `evidence-M3-20261220/` 与 `work/device-fi/` 中无原始回显：`sc start/stop` exit codes（31/31/121/31/0）、SCM 文本、FI-3 04:00:17 起点/157 s、逐场景 STOPPED/注册表/设备打开检查、FI-1 的 10 s 后进程创建/退出、NO_DEVICE `yghv_ctl.ps1 state` exit1/Win32 0x2 和当时 RUNNING 状态。
- 当前可只读佐证的仅是测试后的全局单调状态/最终状态（§4 表），不是逐场景现场命令输出。建议二选一：① 把操作时的命令/stdout/stderr、注册表查询、事件与 boot 采样结果补存为归档附件；或 ② 在实机报告 §1/§2 对上述行明确标注“现场观察，未归档原始命令输出；归档证据为 6 份 progress.log + 当前终态复核”，不要声称全部可从归档独立证实。
- 这属于证据可追溯性完善，不推翻 progress.log 直接支撑的场景 PASS。

### C3（措辞精度，非阻断）

- 实机报告 :50（及 FI-3 :56 相应表述）：“最后一次检查时 stopped 计数已到 0xc”宜改为“while 以 `waited=20000` 上限退出；退出后采样 `stoppedNow=0xc`，因此真分支正确执行”。同段确认已如实记录 wait passes=0x4e20 偏差，无需改 PASS 结论；建议汇总口径用“实质 PASS（预算上限偏差已记录）”。
- 实机报告 :63 FI-4 因果解释：“某个正常核离开 guest 的 ASM 路径并 +1 发生在 20000 次预算耗尽之后”应注明为**结合代码的合理推断**；原始日志直接证明的是终检 `stopped=0xa`、`deferred=2`、迟到 normal `hv core thread returned: status=0` 位于 entry rc 之后，以及随后 reaper 12/0。无需更改 PASS 判定或计数数值。
- 数值写法建议（可选）：raw 64 位为 `status=0x00000000c0000001`、`hv entry rc=0xffffffffc0000001`；实机报告摘要短写 `0xc0000001` 是 NTSTATUS 语义缩写，不构成事实错误，但可在表头注明 raw 为 64 位符号扩展值。

## 7. 复审最终意见

- **实测 PASS 判定：成立**（FI-1、FI-2 带时序偏差、FI-3 带时序偏差、FI-4 带计数偏差、NO_DEVICE；均为 progress.log 直接证据支持；偏差与 F2/真驻留限制如实记录）。
- **必需修正**：C1 的 FI-1 `hv ncr3` 禁止项错误（实机报告 :43 + 设计 :149/:230 + 清单 :85/片段）；**建议修正**：C2 证据出处限定/补档、C3 推断措辞。
- **不修改**：本复审只新增本报告，未改实机报告、设计/清单/记录、源码、日志、manifest 或设备状态；未执行任何设备操作。
- 待 C1/C2 落实后，可由记录维护者按实机证据更新 DEF-05/ARCH-03 记录；是否升级证据层由 captain/记录流程按实际证据判定，本复审不代改记录。

---

## 8. 第二轮复审结论（attempt 2，2026-12-20 04:16 本地）

- 复审范围：按 captain 重派，复核实机报告、设计与确认清单中 C1/C2/C3 的修订是否满足；本次仅追加本复审报告，不改被审文档/源码/设备。
- 复核时文档 mtime：实机报告 04:14:58、设计报告 04:15:13、确认清单 04:15:14（均晚于首轮复审 04:13:34）；证据副本、源码/部署未变。

| 首轮项 | 第二轮核对（修订后行号） | 结论 |
|---|---|---|
| C1（必须）：FI-1 `hv ncr3` must-not 错误 | 实机报告：§2.1 片段 `:29-42` 已逐行连续加入 `:33 hv ncr3=0x00000000c7b3c000`（位于 regchan started 与 dev link name 之间），与 `fi1.progress.log:28-41` 完全对应；`:44` must-not 已删去 `hv ncr3=` 并写明它是 `main.c:5917` 在 hook 前应出现的正常 trace；设计 `:149` 改为已勘误、`:218` 片段加入 `hv ncr3=0x<hex>`、`:231` must-not 删除 `hv ncr3=` 并附勘误；确认清单 `:74` 片段加入 `hv ncr3=0x<hex>`、`:86` must-not 删除 `hv ncr3=` 并附勘误。全库检索确认以上 must-not 不再含 `hv ncr3`。 | **关闭** |
| C2（证据出处）：区分已归档/现场观察未归档/当前环境佐证 | 实机报告新增 §4.1 `:90-94`：第一条列明归档仅 6 progress.log + backup 且判决关键行可独立复核；第二条列明 sc 退出码、FI-3 起止/157s、逐场景注册表/设备/`yghv_ctl` 0x2、10s 进程活动为现场观察未归档、不得称全部可由归档独立证明；第三条列当前环境只读佐证（boot、旧 1001/6008、新 dump 否、STOPPED、三镜像同哈希、当前 progress hash、DeviceName 缺、manifest 04:04:25、HEAD 6c02280）。本轮重读证据目录/work/device-fi 仍只有原 6 logs+backup（哈希未变），只读环境状态与 §4.1 一致。 | **关闭（采用首轮建议的“明确限定”分支；未补档原始命令回显，但不再过度声称）** |
| C3（措辞精度）：FI-2/3 budget 退出与 FI-4 推断归因 | 实机报告 `:51`（FI-2）、`:57`（FI-3）已改为“while 预算上限退出后采样 stoppedNow=0xc == waitFor，真分支按 stoppedNow>=waitFor 正确执行（设计阈值 <0x4e20 未满足）”；`:64` FI-4 已明确标“解释（推断）”“逐核 ASM +1 无独立 trace，属推断而非日志直接观测”，并保留实测 stopped=0xa/deferred=2/迟到 normal returned/reaper 12/0 的直接事实。 | **关闭**（首轮可选“raw 64 位写法注释”未做，非必需） |

### 8.1 第二轮残留观察（非阻断，不影响 PASS）

- 设计报告仍保留设计时原始严格判据/期望值：§6.2 `:261/:276` 与 §6.3 `:300/:315` 写 `wait passes used < 0x4e20`，§6.4 `:335/:337/:353` 写 `stopped=0xb`/`deferred=0x1`；确认清单 §4.2-4.4（`:107/:118`、`:138/:149`、`:166/:177`）亦保留相同原始阈值。这些是**上机前设计基准**，实机报告已明确标注实测偏差及“安全分支正确、严格阈值未满足”，因此不构成隐藏或过度声称；建议后续阅读设计/清单时对照实机报告偏差表，若要让清单适合再执行/复核，可在这些小节加一行“原始预期；实测偏差见 device report §2.2-2.4”。无需重跑、不阻断本轮 PASS。
- 本轮未发现 C1/C2/C3 修订引入新的日志引用错误：抽检修订后的 FI-1 片段逐行对应 raw:28-41；其余场景引用未动（首轮已逐项核对）。

### 8.2 第二轮环境与证据复核

- evidence 6 个 progress 与 `work/device-fi` 原始副本逐一 SHA-256 仍一致；备份 `yghv_pa.D49DA108.backup.sys` 仍 D49DA108…。
- 当前只读复核：`bin/yuanguard_hv.sys`=`C:/yghv_pa.sys`=`D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`、各 320,384 字节；`Get-Service yghvpa`=Stopped；boot=`2026-12-20 00:33:37`；HEAD=`6c022807e06370382afa469e0258fab1cf0e67f6` 未变；`C:/Windows/yghv_progress.log` 仍与 `nodevice-stop.progress.log` 同哈希。
- 未改源码/设备/被审文档；未执行 `sc` 操作、加载/卸载、部署、重启或 commit。

### 8.3 第二轮最终判定

- **C1：已关闭；C2：已关闭；C3：已关闭。** 首轮 `needs_revision` 的文档勘误与证据范围限定均已落实；唯一残留是设计/清单保留上机前原始严格阈值的阅读提示（非阻断建议）。
- **独立复审最终结论：通过（PASS）。** FI-1/FI-2/FI-3/FI-4/NO_DEVICE 的实测 PASS 判定成立（FI-2/3 带预算上限时序偏差、FI-4 带计数偏差且均已如实记录）；F2 残留与真 `liveNow!=0` 未实测限制记录合格；所有判决关键日志证据可独立复核，证据范围已准确限定。
- 本复审报告未改记录文件；可由记录维护者按实机报告与修订后的说明更新 DEF-05/ARCH-03 记录（是否升级证据层由 captain/记录流程判定）。