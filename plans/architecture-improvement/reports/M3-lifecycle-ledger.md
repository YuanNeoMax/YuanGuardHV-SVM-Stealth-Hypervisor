# M3 设计与实现记录：生命周期、核心就绪与资源台账（2026-12-19/20）

- 证据类别：**静态断言/代码审查 + 构建通过（编译/门禁）**；实机加载/卸载验证见后续实机记录。
- 修改源码：`hv/main.c`、`hv/arch/yghv_hv.cpp`；不改汇编布局、不改 IOCTL/op 编号。

## 1. DEF-05 统一失败出口（DriverEntry 资源台账）

`main.c` 新增 `YGHV_ENTRY_LEDGER g_entry_ledger` 和 `yghv_entry_rollback(d)`；DriverEntry 每个资源获取成功后记位，所有失败出口改为 `goto entry_failed`。

| 资源 | owner | init | quiesce/fini | 幂等性/守卫 |
|---|---|---|---|---|
| 亲和线程 | main.c | `KeSetSystemAffinityThread(1)` | `KeRevertToUserAffinityThread` | `affinity_set` 位，结尾清零 |
| 跟踪文件 | main.c | `yghv_trace_init` | `yghv_trace_close` | `trace_open` 位 |
| proc/thread/image 回调 | features/yghv_proc.c | `yghv_proc_init` | `yghv_proc_cleanup` | `proc_inited` 位；模块内部自查 `g_proc_notify_ready/g_image_notify_on/g_hidden_threads_lock_ready` |
| hide ERESOURCE | features/yghv_hide.c | `yghv_hide_init` | `yghv_hide_teardown` | `hide_inited` 位；模块内查 `g_hide_lock_ready` |
| registry 回调 | features/yghv_regchan.c | `yghv_regchan_start`（返回 1 记位） | `yghv_regchan_stop` | `regchan_started` 位；模块内查 `g_rc_started` |
| protect/alt NPT | protect.c | `yghv_protect_init`（成功记位） | `yghv_protect_cleanup` + `yghv_protect_alt_cleanup` | `protect_inited` 位；alt 内有 `g_npt_alt_ready` |
| 通道 drain worker | features/yghv_channel.c | `yghv_channel_init`（返回 1 记位） | `yghv_channel_stop` | `channel_up` 位；模块内查 `g_ch_up` |
| SVM 核心对象 | arch/yghv_core.c | `svm_core_init`（成功记位） | `svm_core_cleanup` | `svm_core_inited` 位 |
| NPT 表 | arch/npt_core.c | `npt_init`（调用前记位，cleanup 对 zero/partial 安全） | `npt_cleanup(&g_npt)` | `npt_inited` 位 |
| NPT 预留池 | arch/npt_core.c | `npt_reserve_init` | `npt_reserve_release` | `reserve_inited` 位 |
| guard decoy 帧 | features/yghv_guard.c | `yghv_guard_decoy_init` | `yghv_guard_decoy_free` | `decoy_inited` 位；free 判空 |
| 控制设备 | control/control_device.c | `yghv_control_device_init`（成功记位） | `yghv_control_device_cleanup` | `dev_inited` 位；模块内 `g_yghv_dev_inited`（DEF-04，与 YGHV_NO_DEVICE 共用） |
| 进程退出 watchdog 回调 | arch/yghv_hv.cpp / main.c | `PsSetCreateProcessNotifyRoutine(yghv_hv_process_notify,FALSE)` 成功记位 | `PsSetCreateProcessNotifyRoutine(..., TRUE)` | `hv_notify_reg` 位，仅成功注册才注销 |

回滚顺序（逆序）：注销进程回调 → registry 回调 → 控制设备 → channel worker → proc 回调 → 回收核心线程 → protect/alt → decoy → guest/resident 页 → NPT 表 → 预留池 → SVM 核 → hide ERESOURCE → trace 文件 → 恢复亲和。
注意 NPT 表清理在预留池释放前、SVM 核清理在 NPT 之后；protect 清理在设备/回调关闭之后。

## 2. DEF-06 核心生命周期状态与启动屏障（`yghv_hv.cpp`）

- 每核状态数组 `g_yghv_hvCoreState[SVM206_MAX_THREADS]`：`YGHV_CORE_ABSENT=0 / CREATED=1 / PREPARED=2 / RUNNING=3 / EXITED=4 / FAILED=5`；每次 `SvVirtualizeAllProcessors` 开始清空线程句柄/ctx/状态。
- 线程创建前写 `CREATED` 并保存 `g_yghv_hvCoreCtx[i]=ctx`；`SvVirtualizeProcessor` 在 `SvPrepareForVirtualization` 之后写 `PREPARED`，在启动守卫通过、调用 `YghvHvLaunchVm` 之前写 `RUNNING`；失败走 Exit 时写 `FAILED`；线程的 C 返回后按 Status 写 `EXITED/FAILED`（被 ASM 直接终止的核保持 RUNNING，卸载时以线程对象等待确认）。
- 启动屏障：线程创建循环结束后，以 1 ms `KeDelayExecutionThread` 轮询，直到全部 `created` 个核 `RUNNING`（成功）或任一 `FAILED/EXITED`（失败）或 10000 次超时（失败 `STATUS_IO_TIMEOUT`）；updated counters 打到 trace：`hv core barrier: created/ready/failed/waits`。
- 修复中途失败计数：循环内 `KeGetProcessorNumberFromIndex`/分配/创建失败前设置 `numOfProcessorsCompleted = created`，使 Exit 分支知道需要停止/回收已创建的核心。
- `yghv_hv_reap_core_threads()`：对每个记录：`ObReferenceObjectByHandle`→`KeWaitForSingleObject`（1s 上限）→成功则 `ZwClose` + `ExFreePoolWithTag(ctx)` + 状态置 `EXITED`；超时/失败保留句柄和 ctx（泄漏优先于释放后使用），打印 `hv core reap: threads reaped/unreaped`。调用点：① `SvVirtualizeAllProcessors` 的失败 Exit 在 `SvDevirtualizeAllProcessors()` 之后；② DriverUnload 的停止计数等待之后。

## 3. ARCH-03 卸载顺序与命令入口（`main.c` DriverUnload）

- 卸载开头：`yghv_regchan_stop`（注销 registry 回调、排空在途）→ `yghv_control_device_cleanup`（设备+符号链接+remove lock；守卫 `g_yghv_dev_inited`，YGHV_NO_DEVICE 下 no-op）→ `yghv_inj_cleanup` → `yghv_proc_cleanup` → `yghv_channel_stop`。
- 原 DriverUnload 在 `protect_cleanup/npt_cleanup/svm_core_cleanup` 之后才调用 `yghv_regchan_stop`（5280 附近）；将其移到入口段，并删除原重复块与中段重复的 `yghv_control_device_cleanup`。
- 停止核心等待后调用 `yghv_hv_reap_core_threads()`。

## 4. 验收对照

| 计划项 | 本轮状态 |
|---|---|
| DEF-05 统一失败出口，逐项只撤已成功步骤 | 代码完成；`goto entry_failed` 覆盖所有默认/非默认分支（除 206-A 早退），待实机构建验证 |
| DEF-06 状态机 + 启动屏障 + ctx/handle 回收 | 代码完成，待构建+实机加载验证 |
| ARCH-03 资源台账 | entry ledger 记录 owner/init/fini/幂等性；卸载入口顺序重排 |
| 通道顺序：registry/CPUID 依赖就绪后启动 | 本处仅完成卸载“先封闭入口”；启动侧 regchan 仍在设备前注册，待后续重排 |
| NO_DEVICE 集成 | `yghv_control_device_cleanup` 的 `g_yghv_dev_inited` 守卫被台账/回滚共同使用（当前 NO_DEVICE 实机走通） |

## 5. 局限

- 本轮构建结果与实机加载/卸载读数见下节追加。
- 启动顺序（regchan 依赖就绪后发布）未移动，留待 M3 后续或 M5。
- 旧 `YghvHvEntry` 的失败 Exit 路径依赖 DEF-06 的停止等待+devirtualize+reap；若某核未退出，Stop-Wait 为有界，reap 1s 超时后保留资源，不强制释放。

## 6. 2026-12-20 00:33 实机首测：失败与根因（0xCE）

- M3 镜像 `C705D5A2…` 加载时 `hv entry rc=0xffffffffc0000001`（STATUS_UNSUCCESSFUL），progress log：`hv core barrier: created=0xc ready=0x0 failed=0x4 waits=0x0`；随后回滚，系统在 00:33:13 蓝屏 0xCE，dump `C:\Windows\MEMORY.DMP` + `C:\Windows\Minidump\122026-17734-01.dmp`。
- kd `!analyze -v`：`DRIVER_UNLOADED_WITHOUT_CANCELLING_PENDING_OPERATIONS (ce)`，栈 `nt!PspCallThreadNotifyRoutines+0x199 → <Unloaded_yghv_pa.sys>+0x27470`；map 查 0x27470 = `yghv_proc_thread_notify`。根因：回滚只调用 `yghv_proc_cleanup()`（注销 process notify + obguard），漏调 `yghv_proc_thread_notify_off()`（负责 `PsRemoveLoadImageNotifyRoutine` / `PsRemoveCreateThreadNotifyRoutine`）。正常 DriverUnload 在另一处（main.c:4631）显式调用它，因此正常卸载不受影响。
- 屏障 failed=4 根因（已核实）：`yghv_hv_real_guest_mode()` 默认返回 1（9.577 起 registry 未设即 RealGuestMode=ON 真实 guest 模式）。在该模式下每个核 VMRUN 后 guest 从 `SvVirtualizeProcessor` 的“第二遍”分支成功返回 STATUS_SUCCESS 到 `YghvHvCoreThread`——这是核心已成功虚拟化并继续在 guest 中运行，不是退出。我新增的状态代码把“成功返回”一律记为 EXITED，屏障因此把已跑起来的核判为失败。修复：`YghvHvCoreThread` 在 NT_SUCCESS 后若 `yghv_hv_real_guest_mode()` 为真则标 `RUNNING`（保持），仅 stub 模式或失败才标 EXITED/FAILED；同时状态移入每核 `ctx->State`，线程入口登记 `g_yghv_hvCoreActiveCtx[pcpu]=ctx`（按当前处理器解析），避免 processor number 与 loop index 的潜在混用。