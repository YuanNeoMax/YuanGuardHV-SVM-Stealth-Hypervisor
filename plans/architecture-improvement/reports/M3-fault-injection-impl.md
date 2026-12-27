# M3 受控失败注入实施与构建记录（t2 / fi-impl）

- 日期：2026-12-20（本地）
- 角色：fi-impl（仅实现、隔离构建、静态核对；未执行 `sc start` / `sc stop` / 部署 / 复制到 C:\yghv_pa.sys）
- 设计依据：`plans/architecture-improvement/reports/M3-fault-injection-design.md`
- 基线/最终真实镜像：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 均为 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`，320,384 字节；服务 `yghvpa` 最终 STOPPED。

## 1. 实现改动（全部位于默认关闭的编译期宏内）

### 1.1 `YuanGuardHV/build.bat`

- `:141-158`：新增 `YGHV_FI_DEFS` 环境门。仅当 `YGHV_FAULT_INJECT_VARIANT=1` 且 `YGHV_FAULT_INJECT` 非空时构造 `/DYGHV_FAULT_INJECT=<n> /DYGHV_FAULT_INJECT_CORE=<k>`（CORE 省略时默认 1）；否则 `YGHV_FI_DEFS` 为空。另加拒绝与 `YGHV_NO_DEVICE=1` 组合的门禁（打印 `[ERROR] YGHV_FAULT_INJECT variant cannot be combined with YGHV_NO_DEVICE=1` 并退出 1）。
- `:158`：仅在 `YGHV_FI_DEFS` 非空时追加进 clang-cl 的 `CFLAGS`。
- `:214`：仅在 `YGHV_FI_DEFS` 非空时追加进 MSVC 的 `YGHV_HV_DEFS`（`yghv_hv.cpp` 由 cl.exe 单独编译，必须两路都传）。
- 默认未设置这些环境变量时，两处追加均不执行，编译命令行与改动前等价。

### 1.2 `YuanGuardHV/hv/main.c`（FI-1）

- `main.c:5977-5985`：在 `YGHV_BAREMETAL_STEP==206 && YGHV_206B_COEXIST` 块内、`YghvHvEntry(d,r)` 调用之前插入 `#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT == 1)` 块：打印 `fi: entry mid fail injected`，`sv = STATUS_UNSUCCESSFUL; goto entry_failed;`。
- 此时设备、进程通知、regchan、hv_notify 均已登记，尚无核心线程；失败走统一的 `entry_failed -> yghv_entry_rollback(d)`。

### 1.3 `YuanGuardHV/hv/arch/yghv_hv.cpp`（编译期校验 + FI-2/3/4）

- `yghv_hv.cpp:8419-8431`：`YghvHvCoreThread` 内、hook 之前做编译期取值校验（`YGHV_FAULT_INJECT` 非 0 时必须 1..4；2..4 时 `YGHV_FAULT_INJECT_CORE` 必须在 1..63）。校验放在 hook 所在位置，使新增行数避开 `docs/HANDOFF.md` 引用的 `yghv_hv.cpp:6992`（见 §3 第一次默认构建失败）。
- `yghv_hv.cpp:8432-8456`：在 `ctx->Status = YghvHvVirtualizeC(ctx->SharedVpData);` 前插入目标核（`ctx->CoreIndex == YGHV_FAULT_INJECT_CORE`）分支，原调用保留在 `else` 分支：
  - `FI-2`：`Status=STATUS_UNSUCCESSFUL`，`State=FAILED`，打印 `fi: core fail injected idx`。
  - `FI-3`：打印 `fi: barrier stall core idx`，保持 `CREATED`，以 `KeDelayExecutionThread(-10000)` 循环等待 `yghv_hv_vmrun_stop_pending()!=0`；解除后打印 `fi: barrier timeout released idx` 并置 `FAILED`。
  - `FI-4`：`Status=STATUS_UNSUCCESSFUL`，`State=FAILED`，打印 `fi: stop ack shortfall core idx`。
- `yghv_hv.cpp:8602-8604`：仅 FI-4 时目标核跳过 C 侧 `InterlockedIncrement(&g_yghv_hvCoresExitedAsm)`；其他核与其他场景保持原计数路径。
- 未改 `yghv_hv_x64.asm`、状态枚举、`SvVirtualizeAllProcessors` 或任何正常路径逻辑；未新增全局状态；没有提供真 `liveNow!=0` `deferred retention` 的上机宏。

### 1.4 包装脚本

- `logs/run_fi_shadow_build.ps1`（新文件，SHA-256 `4978EE3CEDF0ED9095481930A3E3F05C75273B6689F0F72135CC2B0B0ACCCD2F`；与仓库外 `D:/yuanguard_fi/run_fi_shadow_build.ps1` 相同）：只负责复制工作树到 `D:/yuanguard_fi/m3-<variant>/`、在影子树运行影子自己的 `build.bat`、把日志/摘要留在影子树并只读核对真实 `bin` 与 `C:/yghv_pa.sys` 哈希。**从不调用真实 `logs/run_build729.ps1`，也不写入真实 `bin` 或 `logs`。**

### 1.5 源码备份与哈希

- 改动前备份：`D:/yghv_fi_backup_t2/`（`build.bat` `60055B087820CB1A90381DA3917D3224B5D0950F2911144AF7DF117E9844ABC9`；`main.c` `8C37401E3AD53084BAB16BCD4F6572E1CD3382F34311EB1A968F57A3471C893C`；`yghv_hv.cpp` `1192F77F81A7BDAFF4811D4A084F1D749B9F58869FF9976FF5640EA34BD6D865`）。
- 改动后工作文件：`build.bat` `8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`；`main.c` `9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4`；`yghv_hv.cpp` `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`。
- 未 `git commit` / `git push`；未改 `.gitignore`；其它 7 个既有工作树修改文件未触碰。

## 2. 默认构建（真实树，干净环境，`logs/run_build729.ps1`）

- 命令（后台作业 `pwsh-833bd3df4c114fe4`）：清除 `YGHV_FAULT_INJECT_VARIANT` / `YGHV_FAULT_INJECT` / `YGHV_FAULT_INJECT_CORE` 后执行 `D:/yuanguard/logs/run_build729.ps1`。
- 结果：`BUILD_ID=20261220_024539`（UTC 本地 02:45:39 开始），`BUILD_EXIT=0`；日志无 `[FAIL]`；`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`；`verify_artifact.ps1 -DeployCheck` 返回 0，`PASS deploy check: bin == deployed == D49DA108...`。
- 重建镜像：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` SHA-256 **`D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`**、320,384 字节 —— 与基线逐字节相等。
- 构建后只读复核：`C:/yghv_pa.sys` 仍为该哈希、320,384 字节；`sc.exe query yghvpa` 为 STOPPED。
- 备注（首次默认构建失败及处理）：第一次默认尝试（`BUILD_ID=20261220_023936`）在编译前被 `source_citation_check.ps1` 以 `HANDOFF.md line 7337 cites yghv_hv.cpp:6992 - line 6992 ... is BLANK` 拦下；将该尝试中放在 `yghv_hv.cpp:76` 的编译期校验块移到 `YghvHvCoreThread` 内 hook 旁（只改源码位置，未改任何检查器或文档），插入行数不再覆盖 6992，随后 `source_citation_check.ps1` 直接 PASS、第二次默认构建成功。第一次失败未产生新镜像（bin 仍为 D49DA108…）。

## 3. 默认关闭静态核对

- 预处理器（临时输出在 `D:/yuanguard_fi/preproc_check/`，不是构建产物）：`clang-cl /E main.c` 与 `cl /E yghv_hv.cpp` 在默认（未定义 FI 宏、206+coexist+gnpt）下输出中 `YGHV_FAULT_INJECT`、5 个 `fi: ...` 标签、`fiDelay` 出现次数均为 **0**。
- `cl /E` 负向编译期校验：`YGHV_FAULT_INJECT=5` → C1189 `must be 1..4`；`=2` 无 CORE → C1189 `required for scenarios 2..4`；`CORE=0` 与 `CORE=64` → C1189 `out of range`。
- 真实默认镜像内 5 个 FI 标签全不存在；四个注入变体镜像各自只包含设计规格对应的标签（见 §4）。

## 4. 注入变体与 NO_DEVICE 影子构建

均在仓库外影子树 `D:/yuanguard_fi/m3-<variant>/`，复制自含 FI 钩子的当前工作树（排除 `.git`、`.agent-teams`、`logs`、`YuanGuardHV/bin`），由影子自己的 `build.bat` 构建；每个影子树的 `build.bat`/`main.c`/`yghv_hv.cpp` 与真实工作树哈希一致；产物、日志与摘要只留在影子树。每轮构建前后只读核对真实 `bin` 与 `C:/yghv_pa.sys` 均为 `D49DA108…`（`real_artifacts_unchanged=true`），服务查询均为 STOPPED。未执行任何上机加载/卸载。

| 变体 | 环境宏 | BUILD_ID | 产物 SHA-256 | 字节 | 日志/摘要位置 |
|---|---|---|---|---|---|
| FI-1 entry-mid-fail | `VARIANT=1 FAULT_INJECT=1 CORE=1` | `20261220_025249_fi1` | `426683AC35E6C1740FB96A6998AECE62D3FE5735EB7071B8328045A06A99C2CD` | 320,384 | `D:/yuanguard_fi/m3-fi1/logs/fi1.{build.log,summary.json}` |
| FI-2 core-fail | `VARIANT=1 FAULT_INJECT=2 CORE=1` | `20261220_025705_fi2` | `91CEC674E1FF1D2151D1EC2AE058E69F8943EC80F8B7493A396CEA45295B3E6B` | 320,384 | `D:/yuanguard_fi/m3-fi2/logs/fi2.{build.log,summary.json}` |
| FI-3 barrier-timeout | `VARIANT=1 FAULT_INJECT=3 CORE=1` | `20261220_025809_fi3` | `323F7DB734A98779847268EB017BD7CBDA1A2CD7C1EC50DE46C61C2B20EC8569` | 320,896 | `D:/yuanguard_fi/m3-fi3/logs/fi3.{build.log,summary.json}` |
| FI-4 stop-ack-shortfall | `VARIANT=1 FAULT_INJECT=4 CORE=1` | `20261220_025809_fi4` | `E670BD2DA61265A6A812C14286B7898974DBD962928817FDCB21739E7C7905AD` | 320,384 | `D:/yuanguard_fi/m3-fi4/logs/fi4.{build.log,summary.json}` |
| NO_DEVICE 重建 | `YGHV_NO_DEVICE=1`（无 FI 宏） | `20261220_025809_nodevice` | `9D5D2A3602BC05C696370A1274908D3AF2B77044AD667CF30DC01D11A927834F` | 295,296 | `D:/yuanguard_fi/m3-nodevice/logs/nodevice.{build.log,summary.json}` |

每个变体日志均有 `ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`，`build_exit=0`、`fail_lines=[]`；镜像均由 `yuanguard_test.cer` 测试签名（`sig=UnknownError`，测试证书链状态）。镜像内标签核对：FI-1 仅 `fi: entry mid fail injected`；FI-2 仅 `fi: core fail injected idx`；FI-3 含 `fi: barrier stall core idx` 与 `fi: barrier timeout released idx`；FI-4 仅 `fi: stop ack shortfall core idx`；NO_DEVICE 无任何 FI 标签。

说明：本次 NO_DEVICE 重建产物哈希为 `9D5D…`、295,296 字节，与 M1 记录的旧 NO_DEVICE 镜像 `17BA8916…`（290,688 字节）不同，原因是当前工作树包含 M3 后续改动；这是构建产物记录，**不是**实机加载/卸载数据。

## 5. 限制与未做事项

- **没有任何上机证据**：未执行 `sc start` / `sc stop` / 部署 / 复制到 `C:/yghv_pa.sys`；未改 `records.txt`、DEF-05/ARCH-03 证据等级或 `docs/HANDOFF.md` 的 image-hash。上面的变体只是已签名、已隔离构建的候选镜像。
- FI-4 预期行为（来自设计规格，未上机复核）：`stoppedNow=created-1 < waitFor` 时 Exit 的假分支只打印 `pfail: not all stopped, teardown deferred` 与 `pfail: live core threads`（句柄槽计数，不是活线程数），跳过 `SvDevirtualizeAllProcessors` 与内置 reaper；由此 **VPD/shared 数据（sharedVpData/MSRPM 等）是一次性泄漏**，不得记为“全部资源释放”；随后 rollback reaper 证明线程已终止、`live core threads=0x0` 并继续全拆（不进入驻留分支；这里的“全拆”只指走完回滚的数据结构清理，不代表失败 Exit 已释放全部资源，见下条 F2 补充）。
- **复审 F2 补充（t3 静态复审记录更正，t5 落实）**：残留限制不只适用于 FI-4。按当前源码，释放残留 VPD 的 `yghv_hv_free_residual_vpd` 只在正常卸载路径 `main.c:5245` 调用，注销 VPD 注册表的 `yghv_hv_unregister_all_vpd` 只在正常卸载路径 `main.c:5294` 调用；**FI-2/FI-3/FI-4 的失败 Exit 路径都没有调用这两个函数**。即使走 `SvDevirtualizeAllProcessors()` + `yghv_hv_reap_core_threads()`（FI-2/FI-3），reaper 也只回收 `SV206_CORE_THREAD_CONTEXT` 与线程句柄，不释放 `VIRTUAL_PROCESSOR_DATA`/`sharedVpData`/MSRPM；FI-4 还额外跳过 devirt。静态推算 FI-2/FI-3/FI-4 失败加载后仍残留 12 个 VPD（约 `12 * 0x9000 = 0x6c000` 字节）及 `sharedVpData`/MSRPM 类分配（FI-1 未创建核心/VPD，不适用）。因此 FI-2/FI-3/FI-4 只能断言线程句柄/ctx 被回收（FI-2/FI-3 另执行过 devirt），**不得称“全部资源释放”**；这是 M3 既有失败路径的保守/不完整清理，不是 FI 补丁引入的回归，后续上机判据与报告须按此如实记录（依据：`reports/M3-fault-injection-review.md` §5 F2）。
- 真 `liveNow!=0` 的 `deferred retention` 分支未提供上机宏，只保留为静态/离线核对；FI-3 墙钟可能远超 10s（防止后续误判），这些都不是本任务构建可证明的结论。
- 构建后与此相关的真实文件状态：`bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 仍为 `D49DA108…` / 320,384 字节；`yghvpa` STOPPED；`logs/build_729.log` 保留第二次默认构建记录；`logs/run_fi_shadow_build.ps1` 为新增包装脚本（被 `logs/` 忽略规则覆盖，未改 `.gitignore`）。

## 6. 实机补证回填（t7 引用 device 报告，2026-12-20 03:58–04:10）

- 本文件 §1–§5 是构建/静态阶段记录；其后的真实实机结果见 `M3-fault-injection-device-20261220.md`（下称 device 报告）与独立复审 `M3-fault-injection-device-review.md`（t6 两轮复审，最终 PASS，C1/C2/C3 已关闭）。以下只回填与 §4/§5 预期相关、已被实测修正或确认的读数；不修改上文原记录。
- **FI-1**：实机 PASS。`fi: entry mid fail injected`(fi1 raw:37) 之后 reaper 0/0、rollback reaped 0/0、live 0，无 `hv entry rc`/barrier/pfail/deferred，无蓝屏。`hv ncr3=…`(raw:32) 是 hook 前正常 trace（C1 勘误，应出现）。
- **FI-2 / FI-3 / FI-4 的 `wait passes used` 实测均为 `0x0000000000004e20`（20000，预算上限）**，不是 §4 引用的设计期望 `<0x4e20`。FI-2/FI-3：`while` 因预算上限退出后采样 `stoppedNow=0xc == waitFor=0xc`，Exit 真分支按 `stoppedNow >= waitFor` 执行 devirt+reap 12/0（FI-2 raw:93-94，`hv entry rc=0xffffffffc0000001`；FI-3 raw:70-71，`hv entry rc=0xffffffffc00000b5`）；回滚 reaper 再得 0/0、live=0，无 deferred。判定为**实质 PASS（预算上限时序偏差已记录）**，不得写成全部设计数值判据严格满足。
- **FI-4 实测计数与 §4.4/§5 引用的设计期望不同**：屏障 `failed=1`；`pfail: cores asked=0xc`、**`cores reported stopped=0xa`**、`wait passes used=0x4e20`、**`teardown deferred=0x2`**、`live core threads=0xc`（句柄槽计数）；`hv entry rc=0xffffffffc0000001`(raw:94) 之前无 reap；raw:95 有一条迟到 normal `hv core thread returned: status=0x0000000000000000`；回滚 reap 12/0、`entry rollback: core threads reaped=0xc`、`live core threads=0x0`、无 rollback deferred。设计期望 `stopped=0xb`/`deferred=0x1` 只是上机前预期，**不得写成实测值**；“某正常核 ASM +1 晚于预算/采样”是结合代码的推断（无逐核 trace）。H3 假分支与回滚联动仍判 PASS。
- **F2 残留**：实机日志与 device 报告 §4 确认 FI-2/FI-3/FI-4 失败 Exit 未释放 VPD/sharedVpData/MSRPM（仅线程句柄/ctx 回收；FI-2/FI-3 另执行过 devirt），不得称全部资源释放；NO_DEVICE 正常卸载的 `freed=0xc` 不适用。
- **NO_DEVICE=1**（ARCH-03 证据，非本文件 FI 范围）：候选 `9D5D2A36…`/295,296 字节实机 PASS（RUNNING → STOPPED、`hv entry rc=0x0`、卸载 `freed=0xc`/`live vpd at end=0`、无 `DeviceName`）。归档 `nodevice.progress.log` 未见清单预期的 `control device: NOT CREATED (YGHV_NO_DEVICE build)` 行；运行期生效以无设备发布/无设备名/PS error 0x2/干净卸载判定。
- 限制与证据范围同 device 报告 §4/§4.1：真 `liveNow!=0` 驻留分支未上机；仅单目标核 CORE=1；F3 待办；归档为 6 份 progress.log + 备份，`sc` 退出码/157s/逐场景注册表与设备检查/10s 进程活动为操作员现场观察未归档。
