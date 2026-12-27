# M4 ARCH-02c 性能测量报告（§6.2：ARCH-02b 基线 vs ARCH-02c 候选，5 轮/镜像）

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：gate-runner（t56 attempt 2，attempt_id `6a3972e5-a829-4f19-b273-9077d32c36b2`；本次为**实机性能测量**，经用户/captain 在 §6.2 与 t56 任务中明确授权；仅做测量与部署/回退操作，未改源码/门禁脚本/docs，未 commit/push）
- 结论：**保留 ARCH-02c 候选 `78A080BF…`（335,744 B）**。先验门限达成：中位 `avg_ticks` 基线 1195.694 → 候选 1108.261（**改善 7.31%**，≥3%）；中位 `exits_per_tsc` 基线 7.8095e-5 → 候选 7.8943e-5（**改善 1.09%**，未退化 >2%）；全部 10 轮正确性观察通过（无新 1001/6008、boot 不变、服务 STOPPED、卸载无残留）。最终部署：`bin == C:/yghv_pa.sys == 78A080BF…/335,744`，`yghvpa` STOPPED。

## 1. 环境与镜像

- 机器：单机 12 逻辑 CPU；未绑核、单进程执行负载（warm 与 timed load 各起一次 `powershell.exe`/`Add-Type`，独立进程内循环）。
- boot（全程未变）：`2026-12-20 11:06:30`（`LastBootUpTime`，测量开始前、两次加载期间、结束时一致）。
- 服务配置：`yghvpa`，`TYPE : 1 KERNEL_DRIVER`，`START_TYPE : 3 DEMAND_START`，`BINARY_PATH_NAME : \??\C:\yghv_pa.sys`，`ERROR_CONTROL : 1`；实测前/后 `STATE : 1 STOPPED`。
- 基线镜像：`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014` / 335,232 B（来源 `work/m4-arch02c/backup/yghv_pa.34038BB4.backup.sys`，先核哈希；= ARCH-02b 已验证镜像）。
- 候选镜像：`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744 B（来源 `logs/m4-arch02c/bin/yuanguard_hv.sys`，先核哈希；= 当前 `bin/yuanguard_hv.sys`；= ARCH-02c t50 构建，t54 仅改注释未重建，故二进制仍为 t50）。
- 备份：`work/perf-02c/yghv_pa.78A080BF.deployed-before-perf.sys`（候选，原部署件，SHA `78A080BF…`）；`work/perf-02c/yuanguard_hv.78A080BF.candidate.sys`（候选源，同 SHA）；基线备份 `work/m4-arch02c/backup/yghv_pa.34038BB4.backup.sys`（未改动）。
- 注：`docs/HANDOFF.md` 的 `image-hash` 行在测量结束时已是 `78a080bf…`（由 captain 在本次测量前/期间按其流程更新）；`verify_artifact.ps1 -DeployCheck` 在结束时 PASS（bin==deployed==78A080BF…）。

## 2. 负载定义（固定，不改源码/hook）

- 负载：既有 CPUID stub `[YghvCpuid]::Query(1, 0)`（`YuanGuardHV/tools/yghv_ctl_tsc.cs:53-120` 的机器码 stub：`push rbx; mov eax,ecx; mov ecx,edx; cpuid; ...; ret`，每次 `cpuid` 触发一次 CPUID VMEXIT，进程在 guest 侧）。
- 计时：同文件 `[YghvTsc]::Read()`（`mfence; rdtsc; shl rdx,32; or rax,rdx; ret`）取 load 前后差值。
- 负载脚本：`work/perf-02c/load.ps1`（新脚本，位于 `work/`，非驱动源码）：`Add-Type` 加载 `yghv_ctl_tsc.cs` 并追加 `PerfLoadHelper.Run(n)`：`t0=YghvTsc.Read(); for(i=0;i<n;i++){ YghvCpuid.Query(1,0); } t1=YghvTsc.Read(); return t1-t0`；`-Warm` 模式只跑循环不计时。
- 每轮流程（`work/perf-02c/measure-round.ps1`）：记录 boot/scm/部署哈希 → `warm` 20,000 次 CPUID 循环 → `yghv_ctl.ps1 handler-cost reset`（驱动返回 reset 前累计值，并清零 `handlerTscTotal/Count` 全 64 槽；out[2]=reset 时 `__rdtsc()`）→ pre `exit-mask`、`exit-codes` → **timed load：N = 200,000 次 `YghvCpuid.Query(1,0)` + `YghvTsc.Read()` 差值** → post `handler-cost`、`exit-mask`、`exit-codes`、`sys-sentry`。
- 原始输出：`work/perf-02c/{base,cand}-r{1..5}.{txt,json}`（txt 为全部命令原文，json 为解析指标）；汇总 `work/perf-02c/summary.json`。
- 说明：首轮尝试（`baseline-r1.txt`、`round.ps1`）因对 `powershell -File yghv_ctl.ps1` 传 `handler-cost reset` 作为一个参数失败（`unknown command: handler-cost reset`），reset 未生效，**该轮数据作废**，已改用 `measure-round.ps1` 以分开的两参数（`handler-cost` + `reset`）重跑 5 轮。`baseline-r1.txt` 与 `round.ps1` 保留作过程记录。

## 3. 每轮原始数据

字段：avg_ticks = post handler-cost `total/samples`；Δexits = post exit-mask total − pre；Δtsc = post handler-cost `out[2]` − reset `out[2]`；exits_per_tsc = Δexits/Δtsc；Δvmmcalls = post/pre exit-mask out[5] 差；per-code Δ = post exit-codes − pre；distinct = exit-mask out[2]（pre/post）；load_tsc = `YghvTsc.Read()` 前后差；wall_ms = 含进程启动的整轮计时。

### 3.1 基线镜像 `34038BB4…`（5 轮，按顺序执行）

| 轮 | avg_ticks | Δexits | Δtsc | exits_per_tsc | Δvmmcalls | distinct | per-code Δ (0x72, 0x81) | load_tsc | wall_ms |
|---|---|---|---|---|---|---|---|---|---|
| base-r1 | 1253.196 | 3,120,284 | 40,561,853,796 | 7.6927e-5 | 8,504 | 2/2 | 203,969 / 8,544 | 1,345,519,547 | 2670 |
| base-r2 | 1179.109 | 2,957,770 | 39,049,478,711 | 7.5744e-5 | 8,033 | 2/2 | 201,823 / 8,061 | 1,081,278,900 | 2433 |
| base-r3 | 1195.694 | 3,089,160 | 38,518,555,536 | 8.0199e-5 | 8,065 | 2/2 | 201,972 / 8,081 | 1,172,838,043 | 2571 |
| base-r4 | 1181.239 | 3,021,203 | 38,508,165,341 | 7.8456e-5 | 8,073 | 2/2 | 201,819 / 8,006 | 1,102,774,932 | 2410 |
| base-r5 | 1229.684 | 3,023,743 | 38,718,651,492 | 7.8095e-5 | 7,980 | 2/2 | 201,819 / 8,040 | 1,293,559,724 | 2598 |

- 每轮原始 handler-cost：reset 前读数（reset_total/reset_samples/reset_tsc）与 post（post_total/post_samples/post_tsc）均落在 `work/perf-02c/base-r*.json`。例 base-r1：reset=`57,768,790,033 / 53,584,820 / 52,899,658,750,964`，post=`3,788,541,304 / 3,023,103 / 52,940,220,604,760`。

### 3.2 候选镜像 `78A080BF…`（5 轮）

| 轮 | avg_ticks | Δexits | Δtsc | exits_per_tsc | Δvmmcalls | distinct | per-code Δ (0x72, 0x81) | load_tsc | wall_ms |
|---|---|---|---|---|---|---|---|---|---|
| cand-r1 | 1103.496 | 3,289,311 | 43,171,557,209 | 7.6192e-5 | 8,967 | 2/2 | 203,839 / 8,843 | 1,140,461,928 | 2656 |
| cand-r2 | 1114.644 | 3,221,840 | 38,829,291,479 | 8.2974e-5 | 8,405 | 2/2 | 203,839 / 8,396 | 1,216,352,716 | 2584 |
| cand-r3 | 1098.064 | 3,086,759 | 39,016,722,741 | 7.9114e-5 | 8,226 | 2/2 | 201,879 / 8,388 | 1,210,194,288 | 2520 |
| cand-r4 | 1108.261 | 3,049,624 | 38,725,578,451 | 7.8750e-5 | 8,048 | 2/2 | 201,819 / 8,014 | 1,259,252,892 | 2605 |
| cand-r5 | 1135.663 | 3,037,813 | 38,480,863,934 | 7.8943e-5 | 8,071 | 2/2 | 201,812 / 8,165 | 1,413,386,749 | 2572 |

- 例 cand-r1：reset=`7,747,572,972 / 8,008,097 / 53,573,481,142,580`，post=`3,884,591,401 / 3,520,258 / 53,616,652,699,789`。

### 3.3 中位数与相对改善（先验门限）

| 指标 | 基线中位 | 候选中位 | 相对基线 | 门限 |
|---|---|---|---|---|
| avg_ticks（total/samples） | 1195.694 | 1108.261 | **改善 7.312%**（(1195.694−1108.261)/1195.694） | ≥3% ✅ |
| exits_per_tsc（Δexits/Δtsc） | 7.8095e-5 | 7.8943e-5 | **改善 1.086%**（未退化 >2%） | 门槛的另一项不得退化>2% ✅ |
| Δexits 中位 | 3,023,743 | 3,086,759 | +2.08% | 观察项 |
| Δtsc 中位 | 38,718,651,492 | 38,829,291,479 | +0.29% | 观察项 |
| Δvmmcalls 中位 | 8,065 | 8,226 | +2.00% | 观察项 |
| load_tsc 中位（YghvTsc 前后差） | 1,172,838,043 | 1,216,352,716 | 候选较慢 3.71%（解释见 §5） | 观察项 |
| wall_ms 中位（含进程启动） | 2571 | 2584 | +0.51% | 观察项 |

- **门限判定：达门限，保留 ARCH-02c 候选 `78A080BF…`**。规则要求「中位 avg_ticks 或相对 exits_per_tsc 至少一项改善 ≥3%，且另一项不退化超过 2%，全部 5 轮无正确性失败」：avg_ticks 改善 7.312% ≥3%；exits_per_tsc +1.086%（未退化）；两镜像各 5 轮全部正确性观察通过（见 §4）。
- 观察到的现象：handler 内 avg_ticks（`s521_tsc0→Exit` 的 total/samples）稳定下降 7.3%，而吞吐 exits_per_tsc 仅 +1.09%、`Δexits` / `Δvmmcalls` 中位反而 +2.0%/+2.1%。这与 §6.2 预期一致：优化的是 handler TSC 累计（原 4 个全局原子 → 每槽局部计数），**入口 `g_yghv_hvExits`/`HvExitCountSlot`/sentry 其余全局原子未改**，存在其余争用瓶颈；另 `YghvTsc.Read()` 端到端耗时（含循环前后进程开销、跨核迁移、中断）噪声大于 handler 内部差值，且 `YghvTsc` 读数未包含 IC/流水影响，仅以 handler-cost 为改善主证据、吞吐为不退化的辅证。

## 4. 正确性观察（E1–E6，全部 10 轮）

1. **服务状态/无新事件**：两次 `sc start`/`sc stop` 均 exit 0；`sc query` 在 RUNNING↔STOPPED 正确；boot 全程 `2026-12-20 11:06:30` 未变；`Get-WinEvent Id=1001,6008`（StartTime=最近 1–2h）为空（无新蓝屏/非正常关机）；`C:/Windows/Minidump` 最新仍为 `2026-12-20 00:33:55`（早于本节测量）。
2. **exit-mask distinct 与 exit-codes 非零集合一致**：每轮 pre/post 均 `distinct=2`，`exit-codes` 非零码均为 `0x72`（驱动内标签 `DR6_WRITE`，实测为 CPUID stub 的 `cpuid` 退出）与 `0x81`（`VMMCALL`），二者是全部轮的完整非零集合；无其它 code。
3. **exit-codes 和 vs total 差异**：每轮 `Δexit-codes sum` ≈ 212k（如 base-r1 `203,969+8,544=212,513`），而 `Δexits` ≈ 3.02M–3.29M（`Δexits` 来自 `exit-mask` out[3]）。差值约 2.9M，来源是本次 5 轮测量期间机器上其它核的**基线/后台 VMEXIT 流**（每次读/写命令、`yghv_ctl.ps1` 进程启动、计时 stub 之外的运行）以及 64 槽按 VPD 指针哈希的槽共享；`exit-codes` 只统计 `0x40..0x8D` 窗口内且每码计数被单次 `InterlockedIncrement64` 限制于各槽，**差值不是由窗口外 exit code 解释**（distinct=2 显示窗口外未出现）。该现象在基线与候选上同量级（Δexits/Δvmmcalls 中位候选仅 +2%），不影响观察一致性；`exit-codes` 非零集合与 distinct 一 致，`summary=2 non-zero code(s) of 78`。
4. **handler-cost total/count 非负且 count≠0**：每轮 post `samples` 约 3.0M–3.5M（`total` 约 3.4–3.9e9 ticks），reset 清零点正常，`avg_ticks` 落在 1098–1253；候选 5 轮均低于基线 5 轮（1098/1103/1108/1115/1136 vs 1179/1181/1196/1230/1253）。
5. **卸载读数与无残留**：基线 `base-unload.progress.log` 的 `hv exits at unload=0x573a1b6`（91,480,502）/`hv vmmcall at unload=0x40c1e`（265,246）；候选 `cand-unload.progress.log` 的 `hv exits at unload=0x323381d`（52,641,821）/`hv vmmcall at unload=0x240ec`（147,692）——两镜像均为**非零、单调计数**（候选本轮被测时段的累计较基线少，因加载周期更短；均为累计单调，比较的是各自卸载时点）。两镜像卸载均 `hv vpd residual before/stopped=0xc → freed=0xc`、`hv vmcb slots cleared=0xc`、`hv live vpd at end of unload=0x0`、`hide live at unload=0`、`dr hits at unload=0`、`npt: reserve pages left=0x200`，一致。
6. **加载/卸载正常**：两次加载 barrier `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0`；`DeviceName=YuanGuardHV_392ad20e`（两镜像一致）；`sys-sentry escapes=0`。`verify_artifact.ps1 -DeployCheck` 在结束时 PASS：`bin == deployed == 78A080BF…`。

## 5. 局限

- **负载非受控**：未绑核、未停其它进程/内核活动；12 逻辑核上后台 VMEXIT（`yghv_ctl.ps1` 每次启动/读命令自身产生）混入 `Δexits`/`Δvmmcalls`，导致 `exit-codes` 窗口和（~212k）远小于 `exit-mask` 的 `Δexits`（~3M）；`avg_ticks` 因 reset 后只统计 `handler-cost` 前后的窗口，受混杂较小但仍含背景退出。
- **噪声**：每镜像仅 5 轮，顺序为基线 5 轮后候选 5 轮（非 ABAB 交错）；CPU 频率（本机标称固定 3.6GHz TSC，但未锁频核验）、其它程序、时间漂移可影响绝对中位数；5 轮内 `exits_per_tsc` 变异（基线 7.57–8.02e-5，候选 7.62–8.30e-5）与 +1.09% 的吞吐差同量级，**吞吐项不能证明收益**，仅确认未退化；主证据是 `avg_ticks` 7.31% 的稳定下降（候选 5/5 低于基线 5/5）。
- **CPUID 退出可能被 guest 自身干扰**：`YghvCpuid` stub 的 `cpuid` 与 `yghv_ctl.ps1` 自身、以及 `sys-sentry` 的 CPUID 视图/策略（`g_CpuidView*`）可能插入额外 VMEXIT；未禁用/隔离其它 CPUID 来源。
- **v1 未改 sentry 全局原子**：按设计 §2.2/§6.2，`yghv_sentry.c` 的 `g_exit_count/total/worst` 与 `exit_start[]` 仍为全局原子；本次优化只覆盖 `g_yghv_hvTele` 槽化的 exit/byeCode/vmmcalls/handlerTsc，入口/其他路径剩余争用可能限制 `exits_per_tsc` 改善；不得将剩余争用归咎于本改动或声称彻底消除。
- **其它**：TSC 差值直接取自 `YghvTsc.Read()`（rdtsc 在 VMEXIT 路径之外），未做 SMI/中断隔离；`handler-cost` 的 `total/samples` 含 instrumentation（2 TSC reads+interlocked add）成本；`sys-sentry` 仅作 `escapes/exit timing` 观察，不单独作门限输入。

## 6. 最终部署状态与回退说明

- **决定：保留 `78A080BF…`（ARCH-02c）**；未触发 §6.2 回退，因此未把 `C:/yghv_pa.sys` / `bin` 回退到 `34038BB4…`。
- 最终状态（测量结束后只读核对）：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` = `C:/yghv_pa.sys` = `78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` / 335,744 B；`sc query yghvpa` = `STATE : 1 STOPPED`；boot = `2026-12-20 11:06:30`（未变）；`Get-WinEvent 1001/6008` = none；`verify_artifact.ps1 -DeployCheck` = `PASS deploy check: bin == deployed == 78A080BF…`（exit 0，manifest 已重写）；`docs/HANDOFF.md` 的 `image-hash` 行已是 `78a080bf…`；`HEAD`=`6c022807…`，无新提交（未 commit/push）。
- 回退件（备查，未使用）：`work/perf-02c/` 保存候选 `yghv_pa.78A080BF.deployed-before-perf.sys`/`yuanguard_hv.78A080BF.candidate.sys`；基线备份 `work/m4-arch02c/backup/yghv_pa.34038BB4.backup.sys` 仍在。
- **未做/边界**：未修改驱动/门禁脚本/docs/.gitignore；未 commit/push；`sc start`/`sc stop` 仅按本任务在测量窗口执行（最终 STOPPED）。原始输出全部在 `work/perf-02c/`，汇总 `summary.json`；`docs/HANDOFF.md` image-hash 同步/记录更新由 captain 按其流程处理。
