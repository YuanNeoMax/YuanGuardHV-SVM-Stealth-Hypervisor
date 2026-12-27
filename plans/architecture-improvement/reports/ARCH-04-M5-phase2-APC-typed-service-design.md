# ARCH-04 M5 phase-2 — APC typed shared service 契约设计与现状盘点

- 任务：t1 / requirements（attempt `8a8c0fda-e4b4-4626-8fdf-38aa35d087cd`，成员 `spec`）
- 日期：2026-12-26（Asia/Hong_Kong）
- 状态：**只读盘点 + 契约设计**。本任务只新增本报告；未修改 `YuanGuardHV/hv/**`、构建脚本、测试或元数据；未构建、未签名、未部署、未加载驱动、未操作设备、未重算镜像 hash；未 commit/push。
- 范围：实读 `YuanGuardHV/hv/common/yghv_apc.h`、`YuanGuardHV/hv/features/yghv_apc.c` 全文；`YuanGuardHV/hv/control/control_device.c` 的授权入口、dispatch 与 `yghv_ctl_op_apc`；`YuanGuardHV/hv/features/yghv_regchan.c` 的回调与 `YGHV_RC_APC_RUN`；`YuanGuardHV/hv/common/yghv_regchan.h`、`YuanGuardHV/hv/common/control_ioctl.h` 的 APC 线定义；`YuanGuardHV/build.bat`；并参照已归档 ETW/HIDEPAGE typed service 设计、实现报告与源码门禁说明。
- 证据规则：行号/数值来自本轮 `read`/`grep`/`Get-FileHash`。凡属既有注释的历史判断均不当成实测；未编译、未实机、未跑门禁的内容在 §9 明示。

## 0. 契约结论（可直接交给实现/测试）

1. **唯一引擎仍是 `yghv_apc.c`**：`yghv_apc_run(uint64_t pid, uint64_t rip, yghv_apc_state_t *state)`、`yghv_apc_run_simple(ULONG pid, uint64_t rip, uint64_t *tid, uint64_t *why)`、`yghv_apc_stats(...)` 的算法、状态、计数器、reason 数值、IRQL/引用逻辑都不改。typed service 不复制算法、不新增第二组状态。
2. **两通道不是同一个投影**：IOCTL `RUN` 调 `yghv_apc_run`，返回详细 reason 与 state；registry `APC_RUN` 调 `yghv_apc_run_simple`，`out[0]` 是 **1/0 成功布尔**，`out[2]` 才是详细 reason。二者不可互换。
3. **IOCTL 现状**（`IOCTL_YGHV_APC`，函数号 `0x83E`，完整控制码 `0x594720F8`，`METHOD_BUFFERED`）：统一门槛 `in_len >= 24` 且 `out_len >= 64`；`RUN(0)` 写 8 个 qword：`reason, tid_chosen, rip_after, threads_seen, gui_threads, frozen_skipped, 0, 0`，`info=64`；`STATS(1)` 写 4 个 qword：`attempts, ok, no_gui, frame_fail`，`info=32`；其它 op 为 `STATUS_INVALID_PARAMETER`、`info=0`。已知 op 即使引擎 reason 非 0，传输层也返回 `STATUS_SUCCESS`。
4. **registry 现状**（`YGHV_RC_APC_RUN=5`；`arg0=pid, arg1=RIP`）：`arg0` 先强制转成 `ULONG`（低 32 位，**不预检高位**），`arg1` 原样传 64 位 RIP；只写 `out[0]=simple 返回值 1/0`、`out[1]=tid`、`out[2]=why(详细 reason)`，`out[3..5]=0`；`rsp.reason = (reason != 0) ? OK : CALL_FAILED`；dispatcher 返回 `STATUS_SUCCESS`。registry 没有 APC stats 命令。
5. **建议新增**：`hv/common/yghv_apc_service.h`（纯类型/枚举/宏/单函数原型）与 `hv/features/yghv_apc_service.c`（无状态薄 facade）；`build.bat:204` 的单一 `HV_MODULES` 增加 `features/yghv_apc_service`。
6. **service op**：`YGHV_APC_SVC_OP_RUN_FULL=0`（full RUN，返回 state 全字段与原始 reason）、`YGHV_APC_SVC_OP_RUN_SIMPLE=1`（simple RUN，`pid32` 为 `uint32_t/ULONG` 语义，返回 1/0、tid、why）、`YGHV_APC_SVC_OP_STATS=2`（四计数）；内部错误 `YGHV_APC_SVC_BAD_REQ=((int)-1)`，绝不写入线上输出。
7. **职责边界**：service 只做 typed op → 既有引擎调用 → typed rsp 填充；自身无状态、无锁、无分配、无鉴权、无 IRQL 闸门、无日志/跟踪。适配器只做线校验、字段转换、投影与通道 reason 映射，不再直接调用任何 `yghv_apc_*` 引擎 API。
8. **BAD_REQ fail-closed**：service 对 `rsp==NULL`、`req==NULL`、未知 op 返回 `-1` 且不调用引擎（rsp 可写时已清零）；适配器必须在投影前检查 service 返回值，IOCTL 映射为 `STATUS_INVALID_PARAMETER`、不写 qword、`info=0`；registry 不把 `-1` 或任何输出写入线上，`rsp.reason=YGHV_REGCHAN_CALL_FAILED`、不增加 `g_rc_rejects`、仍返回 `STATUS_SUCCESS`。这些路径正常 wire 输入不可达，只防适配器编码缺陷。
9. **必须保持的通道差异**：IOCTL RUN 8 qword / registry RUN 3 qword；IOCTL pid 走完整 `uint64_t`、registry pid 截断为 32 位且不预检；IOCTL 返回详细 reason、registry `out[0]` 返回布尔且顶层 reason 映射 OK/CALL_FAILED；registry 无 stats；IOCTL 已知 op 全部 `STATUS_SUCCESS`，registry arm 也返回 `STATUS_SUCCESS`。逐项见 §4、§6。
10. **验证方式**：实现后以读取**真实 C 源码**的离线门禁为主（函数体/字段/调用/投影/长度/映射/无直调引擎/HV_MODULES），配合对真实源码文本的内存负变异自测与旧/新适配器 parity 模型；本试点不构建、不实机。见 §8。

### 0.1 实读基线（只读哈希）

| 文件 | 行数 | SHA-256（本轮 `Get-FileHash`，小写） |
|---|---:|---|
| `YuanGuardHV/hv/common/yghv_apc.h` | 88 | `632a963dcd223ca8705aa0b2982e8d30e9617d66a9289d4ac8118594cd8f1495` |
| `YuanGuardHV/hv/features/yghv_apc.c` | 415 | `13d3fda020d07d41366be9163d3c8f17dfed92dcfa380343f14359f35a696253` |
| `YuanGuardHV/hv/control/control_device.c` | 6058 | `c9126750b18ed7afc6fa9562d291680508e5c2d68b3d0e59e84e885c040f2781` |
| `YuanGuardHV/hv/features/yghv_regchan.c` | 418 | `b070d3fe90c810c9a95758d34a270ef6c51d3213df10fe0a558fac937b80f5e7` |
| `YuanGuardHV/hv/common/yghv_regchan.h` | 148 | `ce9b71c613269dd6f2319152620dcf0f5dc7dce8602706e2d82d3e3bfce7b987` |
| `YuanGuardHV/hv/common/control_ioctl.h` | 仅核对 APC/公共线定义 | `d95a52d7b57fd5231de34b474a167220e2d1166ad8bb9222c3761e93d279c511` |
| `YuanGuardHV/build.bat` | 317 | `1719b8e22fdfad8bf89f515c02024be613246f89a8c56dd5b25dacf9c5190379` |

说明：`git rev-parse HEAD` = `6c022807e06370382afa469e0258fab1cf0e67f6`，分支 `main`。扫描前工作树已有未提交改动（前一阶段 ETW/HIDEPAGE/phase1 的产物），例如 `build.bat`、`control_device.c`、`yghv_regchan.c` 均显示 `M`。因此**回滚点不能直接设为 git HEAD**；见 §7。

## 1. 现状：APC 引擎（yghv_apc.h / yghv_apc.c）

### 1.1 对外 API

| API | 声明/定义 | 语义 |
|---|---|---|
| `int yghv_apc_run(uint64_t pid, uint64_t rip, yghv_apc_state_t *state)` | yghv_apc.h:77；yghv_apc.c:217-396 | `state==NULL` 直接返回 `YGHV_APC_BAD_ARG`（不零化、不计 attempts）。否则零化 `*state`、attempts++，选择 GUI 线程、冻结进程、写 TrapFrame.Rip 并回读，返回 0..10 的 `yghv_apc_reason_t`，同时 `state->reason=reason`。 |
| `int yghv_apc_run_simple(ULONG pid, uint64_t rip, uint64_t *tid, uint64_t *why)` | yghv_apc.h:83；yghv_apc.c:398-406 | 栈上 `yghv_apc_state_t st`，调 `yghv_apc_run(pid,rip,&st)`；`tid/why` 非 NULL 时写入 `st.tid_chosen` 与原始 `rc`；返回 `rc==YGHV_APC_OK ? 1 : 0`。`pid` 形参宽度为 `ULONG`。 |
| `void yghv_apc_stats(uint64_t *attempts, uint64_t *ok, uint64_t *no_gui, uint64_t *frame_fail)` | yghv_apc.h:85-86；yghv_apc.c:408-415 | 四个输出指针均可为 NULL；非 NULL 则读取对应静态计数。只读、无锁、无原子快照、无清零。 |

注意：`yghv_apc_run` 实读路径中没有 `KeInsertQueueApc`/APC 排队；实际动作是枚举 GUI 线程、`PsSuspendProcess`、写/回读目标线程 TrapFrame 的 Rip、`PsResumeProcess`。头注释的“APC 是唤醒、XGUARD 复用”等叙述不等同于本函数全部实现，见 §1.2。

### 1.2 `yghv_apc_reason_t` 数值、实际触发与注释偏差

枚举定义在 yghv_apc.h:49-61。以下“实际触发”按 yghv_apc.c 逐分支实读：

| 值 | 名称 | 实际触发（源码行） |
|---:|---|---|
| 0 | `YGHV_APC_OK` | 写后回读 `f->Rip == rip`；`g_apc_ok++`；返回 0（368-375）。 |
| 1 | `YGHV_APC_IRQL` | `KeAreAllApcsDisabled()` 为真（235-238）。它是引擎唯一显式 IRQL/APC 禁用门；不读取具体 Numeric IRQL。 |
| 2 | `YGHV_APC_BAD_ARG` | `state==NULL`（231）；`pid==0` 或 `pid==4`；`rip==0` 或 `rip>0x00007FFFFFFFFFFF`（239-242）。`rip==MAX` 被接受。 |
| 3 | `YGHV_APC_NO_W32_OFFSET` | 实际是线程链表偏移门：`!YGHV_OFF_OK(YGHV_OFF_TLIST)` 或 `thread_list_head==0` 或 `thread_list_entry==0`（256-262）。当前代码已改用导出 `PsGetThreadWin32Thread`，不再检查 Win32Thread 偏移；名称与头注释是历史遗留。 |
| 4 | `YGHV_APC_NO_GUI_THREAD` | 已收集到 `n>0`，但 `state->gui_threads==0`；`g_apc_no_gui++`（284-288）。 |
| 5 | `YGHV_APC_ALL_BUSY` | 遍历收集到的候选，所有 GUI 线程的 `PsGetThreadFreezeCount(t)!=0`，未找到未冻结 GUI 线程（295-307）。 |
| 6 | `YGHV_APC_FRAME_FAIL` | 选中并已持有引用后：`PsGetThreadProcess(chosen)!=proc`（325-329），或 `yghv_apc_frame()` 返回 NULL（330-336）。两路都 `g_apc_frame_fail++`。frame 校验失败含：TrapFrame 指针读取异常、地址 `<0xFFFF800000000000`、`!MmIsAddressValid`、`f->Rip>USER_VA_MAX`（87-122）。 |
| 7 | `YGHV_APC_WRITE_FAIL` | `PsSuspendProcess` 成功后写 `f->Rip` 并回读，恢复后比较 `state->rip_after != rip`（357-371）；写/回读异常将 `rip_after` 置 0。 |
| 8 | `YGHV_APC_GUARD_REFUSED` | 实际仅 `yghv_apc_is_self((ULONG)pid)` 为真：pid 经截到 `ULONG` 后等于 `PsGetCurrentProcessId()`（124-127、243-246）。**实读 yghv_apc.c 全文未见 XGUARD 调用**；头文件顶部的“复用 XGUARD”叙述与实现不符。 |
| 9 | `YGHV_APC_PROC_GONE` | `PsLookupProcessByProcessId` 失败（264-268）；或 collect 返回 `n==0`（无可用线程/全部引用失败等，280-283）；或 collect 抛异常（272-278）。不只代表进程退出。 |
| 10 | `YGHV_APC_SUSPEND_FAIL` | `PsSuspendProcess(proc)` 返回非成功（351-355）；未写 frame，未调用 resume。 |

备注：头文件注释写“`GUARD_REFUSED` = the process guard said no”“`NO_W32_OFFSET` = Win32Thread offset not derivable”，均应以实际源码为准；本次不修改头/引擎，typed service 只透传实际 reason 数值。

### 1.3 `yghv_apc_state_t` 与 full RUN 的输出/副作用

`yghv_apc_state_t`（yghv_apc.h:64-71，六字段均为 `uint64_t`）：

| 字段 | 写入时机/含义 |
|---|---|
| `threads_seen` | collect 对属于目标进程且成功 `ObReferenceObjectByPointer` 的线程计数（156、179-192）。引用失败会撤销计数并跳过。最多收集 64 个候选（`YGHV_APC_MAX_THREADS=64`，69、146）。 |
| `gui_threads` | 已收集候选中 `PsGetThreadWin32Thread(t)!=NULL` 的数量（200-206）。 |
| `frozen_skipped` | 选线程循环中，在选中第一个未冻结 GUI 线程之前遇到的 GUI 且已冻结线程数（295-303）；不是所有 GUI 中的冻结总数。 |
| `tid_chosen` | 选中候选时写 `cand[chosen].tid`（309）。后续 FRAME_FAIL/WRITE_FAIL/SUSPEND_FAIL 可保留非 0。早失败/ALL_BUSY 为 0。 |
| `rip_after` | 冻结期间写 `f->Rip=rip` 后回读的值（357-364）；异常时为 0。 |
| `reason` | 所有非 NULL state 路径在 `out:` 写 `(uint64_t)reason`，与返回值相同（393-395）。 |

返回与副作用链（按源码顺序）：

1. `state==NULL` 直接 `BAD_ARG`，不计 attempts、不触碰任何状态。非 NULL 则 `RtlZeroMemory(state)`，`InterlockedIncrement64(&g_apc_attempts)`（231-233）。因此无论后续成功/拒绝，进入该路径的调用 attempts 都 +1。
2. 依次检查 APCs disabled、pid/rip、自进程、线程链表偏移；这些拒绝尚未 lookup 进程，只增加 attempts（235-262）。
3. `PsLookupProcessByProcessId` 成功返回带引用的 `proc`；失败 PROC_GONE（264-268）。
4. `yghv_apc_collect` 遍历 `g_yghv_off.thread_list_head/entry` 定位的进程线程链表，每个候选核对 `PsGetThreadProcess(t)==proc`，`ObReferenceObjectByPointer(t,0,*PsThreadType,KernelMode)` 成功才接纳并计 `threads_seen`，读取 tid、freeze count、Win32Thread 对象；最多 64 个（137-215）。
5. collect 后 `n==0 → PROC_GONE`；无 GUI → `NO_GUI_THREAD` 且 `g_apc_no_gui++`。选择首个 GUI 且 `frozen==0` 的候选；全冻结 → ALL_BUSY。写 `tid_chosen`（280-309）。
6. 选后再次核对 `PsGetThreadProcess(chosen)==proc`，然后 `yghv_apc_frame` 验证 TrapFrame；任一失败 `g_apc_frame_fail++`、FRAME_FAIL（325-336）。
7. 先 `PsSuspendProcess(proc)`，失败 SUSPEND_FAIL；成功后在 `__try` 内写 `f->Rip=rip` 并立刻回读 `state->rip_after`，异常置 0；随后 `(void)PsResumeProcess(proc)`（351-366）。
8. `rip_after != rip → WRITE_FAIL`；相等则 `g_apc_ok++`、OK（368-375）。
9. `deref:` 正常释放：对 `cand[0..n-1]` 中每个非 NULL thread `ObDereferenceObject`，再 `ObDereferenceObject(proc)`（377-391）。早于 lookup 的 `out:` 不持有引用；lookup 成功后所有返回路径都经 `deref`。

### 1.4 `yghv_apc_run_simple` 与 `yghv_apc_stats`

- `yghv_apc_run_simple`（398-406）只调用一次 `yghv_apc_run`；`tid` 与 `why` 均可为 NULL。成功时返回 1，同时 `*tid=st.tid_chosen`、`*why=0`；失败时返回 0，`*tid` 是 `st.tid_chosen`（可能 0，也可能在选中后失败时为非 0），`*why` 是 1..10 的原始 rc。**不要把 simple 的 1 当作 `YGHV_APC_IRQL`，也不要把 simple 的 0 与 `BAD_REQ(-1)` 混同。**
- `yghv_apc_stats`（408-415）只读 `g_apc_attempts/g_apc_ok/g_apc_no_gui/g_apc_frame_fail`，不调用 run，不加 attempts，不清零。计数由引擎用 `InterlockedIncrement64((volatile LONG64 *)&...)` 更新（233、286、326、333、374）；四个值分别读取，facade 不加锁，因此不承诺四个计数来自同一线性化瞬间。
- 计数点：attempts 在非 NULL state 的入口 +1；ok 只在最终回读相等时 +1；no_gui 只在 `n>0 && gui_threads==0` 时 +1；frame_fail 只在选中后的 owner 复核失败或 frame 校验失败时 +1（每次调用至多一次）。IRQL/BAD_ARG/self/no_w32/proc_gone/all_busy/suspend_fail/write_fail 只体现在 attempts（及对应 reason），不增加 ok/no_gui/frame_fail。

### 1.5 IRQL、锁、内存、引用回收与既有边界

- **无显式锁**：yghv_apc.c 无 spinlock、mutex、ERESOURCE、pushlock、临界区，也不调用 `KeEnterCriticalRegion` 等；仅用 `InterlockedIncrement64` 更新四个计数。并发的列表稳定性依赖对象引用和既有内核语义，不在 facade 中增加同步。
- **IRQL**：唯一显式门是 `KeAreAllApcsDisabled()`（235）；无 `PAGED_CODE`、无显式 PASSIVE 断言、facade 不得升降 IRQL。registry 回调在 dispatch 前另有 `KeAreAllApcsDisabled()` 门（yghv_regchan.c:336-344），IOCTL 无 channel 层同名门，由引擎决定 reason。
- **分配**：引擎用约 64 项栈数组 `YGHV_APC_CAND cand[64]`（80-85、221），无动态池分配/释放（`RtlZeroMemory` 只是清零栈/输出）。service 不分配。
- **引用**：进程引用由 `PsLookupProcessByProcessId` 获得并在 `deref` 释放；每个被接纳线程候选由 `ObReferenceObjectByPointer` 获得引用，正常路径按 `n` 全量 `ObDereferenceObject`（不只 chosen）。service 不持有/释放任何对象。
- **既有边界（只读观察，本试点不改引擎，不在 facade 中修复或掩盖）**：
  1. 头文件若干 reason 注释已与实现漂移（§1.2），调用方应按数值/实际触发理解。
  2. collect 的外层 `__try/__except` 若在已引用部分候选后中途异常，控制流置 `n=0` 并 `goto deref`，已引用候选可能不在 `0..n` 释放范围；这是既有异常路径静态可见风险，未实机验证，typed service 不改变该路径。
  3. `PsResumeProcess(proc)` 的返回值被 `(void)` 忽略（366）；若恢复失败不会改写 reason。既有行为，不新增补救。
  4. `PsSuspendProcess` 成功后，读到异常会在 `__try` 内置 `rip_after=0` 后仍恢复；引擎在恢复后比较回读值。
- 结论：facade 对这些机制“零接触”即为兼容；不得新增锁/计数/重试/校验来“优化”引擎语义。

## 2. 现状：IOCTL 适配器 `yghv_ctl_op_apc`

### 2.1 线定义与入口

- `control_ioctl.h:1506-1511`：`IOCTL_YGHV_APC = YGHV_CTL_CODE(..., 0x83E, METHOD_BUFFERED, FILE_ANY_ACCESS)`；`command_metadata.json` 记录函数号 `0x83E`、完整控制码 `0x594720F8`。
- `control_ioctl.h:1525-1527`：`YGHV_APC_OP_RUN=0`（a=pid, b=user RIP）、`YGHV_APC_OP_STATS=1`。
- `control_ioctl.h:1529-1534`：`yghv_ioctl_3req_t` 为 `{ ULONG op; ULONG _pad; ULONG_PTR a; ULONG_PTR b; }`，x64 上 24 字节；`_pad` 忽略。输出复用同一 `SystemBuffer`，按 `UINT64 o[]` 解释。
- `control_device.c:26-28` 现 include ETW/HIDEPAGE service 头及 `yghv_apc.h`；dispatch `case IOCTL_YGHV_APC` 调 `yghv_ctl_op_apc`（5747-5750）；handler 通过后 dispatch 用 `req.info`、失败强制 `info=0` 并记日志（5775-5793）。
- 鉴权：进入 switch 前统一 `yghv_control_ioctl_authorized(irp)`（5430-5434）；其实现（725-749）核对 requester==设备 owner、`SeSinglePrivilegeCheck(SE_DEBUG_PRIVILEGE)`、owner CR3 相等。APC handler 本身无额外鉴权，typed service 不得复制或弱化这道门。

### 2.2 `yghv_ctl_op_apc`（control_device.c:5341-5384）逐项现状

```c
// 现有形状（节选，行号见正文；不是新实现）
if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;   // in: 24B
if (r->out_len < 8 * sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL; // out: 64B
RtlCopyMemory(&in, buf, sizeof(in));
switch (in.op) {
case YGHV_APC_OP_RUN:
    int reason = yghv_apc_run((uint64_t)in.a, (uint64_t)in.b, &st);
    o[0]=(UINT64)reason; o[1]=st.tid_chosen; o[2]=st.rip_after;
    o[3]=st.threads_seen; o[4]=st.gui_threads; o[5]=st.frozen_skipped;
    o[6]=0; o[7]=0; info=8*sizeof(UINT64); break;
case YGHV_APC_OP_STATS:
    yghv_apc_stats(&att,&ok,&nog,&ff);
    o[0]=att; o[1]=ok; o[2]=nog; o[3]=ff; info=4*sizeof(UINT64); break;
default: status=STATUS_INVALID_PARAMETER;
}
r->info=info; return status;
```

| 项 | 现状（必须保持） |
|---|---|
| 缓冲门槛 | 先 `r->in_len < sizeof(in)`（24），再 `r->out_len < 8*sizeof(UINT64)`（64）；任一不足直接 `STATUS_BUFFER_TOO_SMALL`，不 copy、不调用引擎、`info=0`。STATS 也要求 out_len≥64，即使只写 32 字节。 |
| 输入复制 | `RtlCopyMemory(&in, buf, sizeof(in))` 在写任何输出之前完成；METHOD_BUFFERED 同一缓冲先读后写。`_pad`/多余输入忽略。 |
| `RUN` 入参 | `(uint64_t)in.a` 完整 64 位 pid、`(uint64_t)in.b` 完整 64 位 RIP；不做范围/高位/自进程预检，全交 `yghv_apc_run`。x64 上 `ULONG_PTR` 为 64 位。 |
| `RUN` 出参 | `o[0]=reason(0..10)`；`o[1]=st.tid_chosen`；`o[2]=st.rip_after`；`o[3]=st.threads_seen`；`o[4]=st.gui_threads`；`o[5]=st.frozen_skipped`；`o[6]=0`；`o[7]=0`；`info=64`。 |
| `RUN` 状态 | 始终 `STATUS_SUCCESS`（含 reason 1..10 的所有引擎拒绝）；详情由 `o[0]` 等承载。 |
| `STATS` 出参 | `o[0]=attempts`、`o[1]=ok`、`o[2]=no_gui`、`o[3]=frame_fail`；`info=32`；`STATUS_SUCCESS`；不额外写 o[4..7]。 |
| 未知 `in.op` | `STATUS_INVALID_PARAMETER`，`info=0`，不写 qword，不调用任何引擎 API/服务。 |
| 默认初始化 | handler `info=0`、`status=STATUS_SUCCESS`；仅成功投影分支设置 info 与 qword。 |

## 3. 现状：registry 适配器 `YGHV_RC_APC_RUN`

- 协议（yghv_regchan.h:71-113）：键 `YuanGuardHV` 的 `cmd` 值写 `YGHV_REGCHAN_REQ`（40B：magic 0x59474331、op、arg0..arg3），驱动在 `rsp` 写 `YGHV_REGCHAN_RSP`（56B：magic、reason、out[6]）。`YGHV_RC_APC_RUN=5`；`YGHV_REGCHAN_OK=0`、`BAD_OP=4`、`CALL_FAILED=6`。
- 回调（yghv_regchan.c:225-355）只处理 POST、值名 `cmd`、成功状态、40B/REG_BINARY/magic；`rsp` 每次 `RtlZeroMemory`（292）；dispatch 前 `KeAreAllApcsDisabled()` 拒绝（336-344）；`g_rc_handled++` 后调用 `yghv_rc_dispatch`，再写回复（346-351）。这些 channel 级行为不属于 APC arm，保持不变。
- APC arm（197-206）原文语义：

```c
case YGHV_RC_APC_RUN: {
    uint64_t tid = 0, why = 0;
    int reason = yghv_apc_run_simple((ULONG)req->arg0, req->arg1, &tid, &why);
    rsp->out[0] = (uint64_t)reason;
    rsp->out[1] = tid;
    rsp->out[2] = why;
    rsp->reason = reason ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;
    return STATUS_SUCCESS;
}
```

| 项 | 现状（必须保持） |
|---|---|
| pid | `(ULONG)req->arg0`：只取 `arg0` 低 32 位；高位非零不拒绝、不记录、不预检。`ULONG` 在该 Windows x64 目标为 32 位。 |
| RIP | `req->arg1` 以 `uint64_t` 全宽传引擎；不截断。 |
| 其它参数 | `arg2`、`arg3` 完全忽略；不存在模式/统计选择。 |
| 引擎调用 | 恰好一次 `yghv_apc_run_simple`；不调用 `yghv_apc_run` 或 `yghv_apc_stats`。 |
| `out[0]` | 局部 `int reason` = simple 返回值：成功 **1**，失败 **0**。**不是 0..10 详细码**。 |
| `out[1]` | `tid`，即引擎 `st.tid_chosen`（失败但已选中时也可能非 0，原样投影）。 |
| `out[2]` | `why`，即原始 `rc`：成功 0，失败 1..10。 |
| `out[3..5]` | 不写；因回调先零化 rsp，线上为 0。 |
| 顶层 `rsp.reason` | `reason ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED`：simple 返回 1 → OK(0)，返回 0 → CALL_FAILED(6)。 |
| dispatcher 返回 | 恒 `STATUS_SUCCESS`；回调忽略其返回值并继续写 `rsp`。 |
| 非法 cmd | 留在 dispatcher default（208-212）：`rsp.reason=BAD_OP`、`g_rc_rejects++`、返回 `STATUS_INVALID_PARAMETER`。APC arm 不新增参数校验。 |
| stats | registry 无 `APC_STATS` 命令，不得新增。 |

边界推演（按源码）：`arg0=0x00000001_00000000` 截为 pid 0，交给引擎后为 BAD_ARG；`arg0=0x00000000_00000004` 为 pid 4 → BAD_ARG；高位非零但低 32 位恰为当前进程 id 时会进入引擎 self 检查并可能 GUARD_REFUSED。adapter 不得提前拒绝或在服务里保留高 32 位，否则会改变可观察 `out[2]`/`rsp.reason`。

## 4. 两通道差异总表（typed service 必须保持）

| 维度 | IOCTL (`IOCTL_YGHV_APC`) | registry (`YGHV_RC_APC_RUN=5`) |
|---|---|---|
| 传输/上下文 | device IOCTL，统一 owner/SeDebug/CR3 鉴权后；`PASSIVE_IOCTL` 元数据上下文 | POST 回调，键写 ACL；无 per-op auth；dispatch 前已有 APCs-disabled 门 |
| 线请求 | `yghv_ioctl_3req_t` 24B：`op,_pad,a,b`；`in_len>=24 && out_len>=64` | 固定 `YGHV_REGCHAN_REQ` 40B：`magic,op,arg0..arg3`；回调校验 shape/magic |
| 操作集合 | `RUN(0)`、`STATS(1)`、default | 仅 `APC_RUN(5)`；无 stats |
| 使用的引擎入口 | `yghv_apc_run`（full，`yghv_apc_svc_op=RUN_FULL`） | `yghv_apc_run_simple`（`RUN_SIMPLE`） |
| pid 宽度/转换 | `a` 全宽 `uint64_t` → 引擎 `uint64_t pid`；不截断 | `(ULONG)arg0` → 低 32 位内建截断、无高位预检 → 引擎 `ULONG pid` |
| RIP | `b` 全宽 `uint64_t` | `arg1` 全宽 `uint64_t` |
| 输出长度/槽位 | RUN：8 qword，`info=64`；STATS：4 qword，`info=32` | rsp 固定 56B；APC 有意义 3 qword `out[0..2]`，`out[3..5]=0` |
| 输出含义 | `o[0]`: 原始详细 reason 0..10；`o[1..5]`: state 字段；`o[6..7]`: 0 | `out[0]`: simple 成功布尔 1/0；`out[1]`: tid；`out[2]`: 原始详细 rc；`out[3..5]`: 0 |
| 功能失败语义 | 引擎拒绝仍 `STATUS_SUCCESS`，看 `o[0]` | simple=0 → 顶层 `rsp.reason=CALL_FAILED(6)`；`out[0]=0,out[2]=why`；dispatcher 仍 `STATUS_SUCCESS` |
| 功能成功语义 | reason=0、status SUCCESS、完整 state | simple=1 → `out[0]=1,out[2]=0`、`rsp.reason=OK(0)`、status SUCCESS |
| 未知/非法 op | wire 未知：`INVALID_PARAMETER`, info=0, 无调用 | wire 未知 cmd：`BAD_OP(4)`, rejects++, dispatcher `INVALID_PARAMETER`，回调仍写 rsp |
| 内部 service BAD_REQ/负 rc | fail-closed：`INVALID_PARAMETER`, 不投影, info=0（正常 wire 不可达） | fail-closed：先守卫，`rsp.reason=CALL_FAILED`、不写 out、status SUCCESS、不计 rejects（正常 wire 不可达） |
| 共享状态 | 同一 `g_apc_*` 计数器/同一引擎 | 同上；两通道调用互相反映在 `attempts/ok/no_gui/frame_fail` |

**最容易写错的两处**：(1) registry `out[0]` 要的是 simple 的 1/0，不是 `rsp.why`/原始 reason；(2) `BAD_REQ=-1` 是有符号负数且 service 在 rsp 清零后才返回它；registry 若少了守卫，`reason ? OK : CALL_FAILED` 会把 -1 当真值误判 OK，并可能把 -1 写进输出。必须在投影与映射之前显式检查 service 返回值。

## 5. Typed shared service 契约（建议实现规格）

### 5.1 目标、边界、文件与构建

- **目标**：让 APC 的 IOCTL/registry 适配器只经一个强类型内部契约访问引擎，消除两处直接引擎调用和重复字段转换；线上行为逐字节不变。
- **非目标**：不改 `yghv_apc.h/.c` 的算法、reason 数值、state 布局、计数器、锁/IRQL/引用；不改 `control_ioctl.h` 线结构/常量；不改 `yghv_regchan.h` 协议/枚举；不新增/删除 wire op、IOCTL code、registry cmd；不改鉴权；不构建/部署。
- **新增** `YuanGuardHV/hv/common/yghv_apc_service.h`：仅 `stdint.h` 整数类型、枚举、内部 req/rsp、BAD_REQ 宏、一个原型；不包含 wire struct，不含状态/全局。
- **新增** `YuanGuardHV/hv/features/yghv_apc_service.c`：include `ntifs.h`、`stdint.h`、`common/yghv_apc_service.h`、`common/yghv_apc.h`；只做 op 分派、调用引擎、填充 rsp。纯 C、无告警（build.bat 的 `/Werror` 口径）。
- **build.bat**：`HV_MODULES` 是唯一源清单（204 行；206-207 行同时生成编译目标与 `YGHV_OBJS`，240-245 行统一链接）。在该字符串加入一个 token `features/yghv_apc_service`（建议紧跟 `features/yghv_apc`）。无需第二份链接清单。
- **未来接线（本任务不做）**：`control_device.c:28` 的 `#include "yghv_apc.h"` 替换为 `#include "common/yghv_apc_service.h"`；`yghv_regchan.c:30` 同样替换。适配器不再直接看见/调用引擎；service C 是唯一调用方（引擎文件自身除外）。若某门禁要求保留旧 include，则至少断言适配器无引擎调用，但推荐与 HIDEPAGE 相同：adapter include service 头。

### 5.2 接口草案（契约，不是已写源码）

```c
/* hv/common/yghv_apc_service.h -- 内部 typed 契约，非线上线格式 */
#ifndef YGHV_APC_SERVICE_H
#define YGHV_APC_SERVICE_H

#include <stdint.h>

/* 内部语义操作，不是 YGHV_APC_OP_* 线 op。 */
typedef enum _YGHV_APC_SVC_OP {
    YGHV_APC_SVC_OP_RUN_FULL   = 0, /* 调 yghv_apc_run；返回 state 全字段 + 原始 reason */
    YGHV_APC_SVC_OP_RUN_SIMPLE = 1, /* 调 yghv_apc_run_simple；pid32(ULONG) -> 1/0 + tid + why */
    YGHV_APC_SVC_OP_STATS      = 2  /* 调 yghv_apc_stats；四计数 */
} yghv_apc_svc_op_t;

typedef struct _YGHV_APC_SVC_REQ {
    uint32_t op;        /* yghv_apc_svc_op_t */
    uint32_t reserved;  /* 0；facade 不校验 */
    uint32_t pid32;     /* 仅 RUN_SIMPLE：已截断的低 32 位 pid，ULONG 语义 */
    uint32_t reserved1; /* 0；facade 不校验 */
    uint64_t pid;       /* 仅 RUN_FULL：完整 64 位 pid */
    uint64_t rip;       /* RUN_FULL / RUN_SIMPLE：完整 64 位用户 RIP */
} yghv_apc_svc_req_t;   /* 32 bytes */

typedef struct _YGHV_APC_SVC_RSP {
    int32_t  reason;         /* 有效结果：FULL=原始 rc 0..10；SIMPLE=simple 返回值 0/1；STATS=YGHV_APC_OK(0) */
    int32_t  reserved0;      /* 恒 0 */
    uint64_t why;            /* 仅 RUN_SIMPLE：原始引擎 rc（0..10）；其它 op 为 0 */
    uint64_t tid_chosen;     /* FULL=st.tid_chosen；SIMPLE=simple 的 *tid；STATS=0 */
    uint64_t rip_after;      /* 仅 RUN_FULL */
    uint64_t threads_seen;   /* 仅 RUN_FULL */
    uint64_t gui_threads;    /* 仅 RUN_FULL */
    uint64_t frozen_skipped; /* 仅 RUN_FULL */
    uint64_t attempts;       /* 仅 STATS */
    uint64_t ok;             /* 仅 STATS */
    uint64_t no_gui;         /* 仅 STATS */
    uint64_t frame_fail;     /* 仅 STATS */
} yghv_apc_svc_rsp_t;   /* 88 bytes，8 字节对齐，无隐式填充 */

/* 仅内部畸形请求 fault；绝不序列化到任何通道。 */
#define YGHV_APC_SVC_BAD_REQ ((int)-1)

/* 有效调用返回 rsp->reason（0..10 或 SIMPLE 的 0/1）；畸形返回 -1，rsp 已清零且不调引擎。 */
int yghv_apc_svc_exec(const yghv_apc_svc_req_t *req, yghv_apc_svc_rsp_t *rsp);

#endif /* YGHV_APC_SERVICE_H */
```

布局核对（内部 ABI，供源码门禁/模型断言）：REQ 偏移 `op@0, reserved@4, pid32@8, reserved1@12, pid@16, rip@24`，总 32；RSP 偏移 `reason@0,reserved0@4,why@8,tid_chosen@16,rip_after@24,threads_seen@32,gui_threads@40,frozen_skipped@48,attempts@56,ok@64,no_gui@72,frame_fail@80`，总 88。此布局只在内核内部；线上仍只认 §2/§3。

设计要点：`pid`（64 位）与 `pid32`（32 位）是两个独立字段，从类型上阻止把 registry 的截断语义误用于 IOCTL，或把 IOCTL 的全宽 pid 误传给 simple。`rip` 两 op 共用但语义相同（全宽）。`tid_chosen` 统一承载 state.tid_chosen / simple 的 tid，避免两份值。`why` 仅 simple 使用，防止把 full 的 reason 与 simple 的 why 混淆。

### 5.3 `yghv_apc_svc_exec` 语义（精确填充规则）

入口顺序：

1. `if (rsp == NULL) return YGHV_APC_SVC_BAD_REQ;`（无任何状态变化，也不调用引擎）。
2. `RtlZeroMemory(rsp, sizeof(*rsp));`（失败时 rsp 保持全 0）。
3. `if (req == NULL) return YGHV_APC_SVC_BAD_REQ;`。
4. 用 **if/else 链**比较 `req->op`（不要用 `case YGHV_*_OP_*` / `switch`：`op_table_check.ps1` 把 `case YGHV_*_OP_*` 当 wire op；沿用 ETW/HIDEPAGE facade 的写法）。op 非 0/1/2 → 返回 `YGHV_APC_SVC_BAD_REQ`，rsp 全 0，不调用引擎。reserved/无关字段不校验。

| service op | 引擎调用（恰好一次） | rsp 填充 | 返回 |
|---|---|---|---|
| `RUN_FULL` | `yghv_apc_state_t st; RtlZeroMemory(&st,sizeof(st)); int rc = yghv_apc_run(req->pid, req->rip, &st);` | `reason=rc`；`tid_chosen=st.tid_chosen`；`rip_after=st.rip_after`；`threads_seen=st.threads_seen`；`gui_threads=st.gui_threads`；`frozen_skipped=st.frozen_skipped`；`why=0`、`attempts/ok/no_gui/frame_fail=0`（已预清零） | `rc`（原始 0..10；合法调用不返回负值） |
| `RUN_SIMPLE` | `uint64_t tid=0, why=0; int ok = yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why);` | `reason=ok`（1/0）；`tid_chosen=tid`；`why=why`；其余保持 0 | `ok`（1 成功 / 0 引擎拒绝） |
| `STATS` | `uint64_t att=0, okn=0, nog=0, ff=0; yghv_apc_stats(&att,&okn,&nog,&ff);` | `reason=YGHV_APC_OK`；`attempts=att`；`ok=okn`；`no_gui=nog`；`frame_fail=ff`；其余保持 0 | `YGHV_APC_OK`（0，非错误） |

对齐与语义说明：

- `RUN_FULL` 的 `rsp.reason` 是原始详细 reason；当前引擎对非 NULL state 必写 `state.reason` 并返回同一个 `int`，因此 `rsp.reason == (int32_t)st.reason == rc`。`why` 在 full 中不使用、恒 0；不能把 full 的 rc 当 simple 的 1/0。
- `RUN_SIMPLE` 必须调用 `yghv_apc_run_simple` 本身（不要改成自己调用 `run` 再算布尔，以免改变调用序列/副作用观察）；`rsp.reason` 是 simple 返回值 `ok`；`why` 是原始详细 rc；`tid_chosen` 是 simple 的 tid。成功时 reason=1、why=0；拒绝时 reason=0、why=1..10。
- `STATS` 不调用 `yghv_apc_run`/`run_simple`，不增加 attempts，不清零/快照锁定计数；只透传 `yghv_apc_stats` 读数。返回 0 表示 service 调用有效，不是“统计成功计数”。
- 局部 `st`/`tid`/`why`/计数全部初始化，避免异常/未初始化读；`RtlZeroMemory(&st)` 不改变引擎行为（引擎非 NULL 时本就会零化）。
- 对合法 op，返回值等于 `rsp->reason`；对 NULL rsp/req 或未知 op，返回值 `-1`，但 rsp 的 `reason` 字段为 0（全零）。**因此判断内部失败只能看函数返回值（`rc == BAD_REQ || rc < 0`），不能只看 `rsp.reason`。**
- 无参数钳制：FULL 不检查 pid 高位、不检查 rip 范围；SIMPLE 不检查 pid32、不过滤 0/4；引擎是唯一裁决者。`(ULONG)req->pid32` 保证以 `ULONG` 宽度进 simple；Windows x64 上 `ULONG` 32 位。

### 5.4 分层职责矩阵

| 层 | 负责 | 不负责 |
|---|---|---|
| Typed service `yghv_apc_svc_exec` | 语义 op 分派；调用一次对应引擎 API；填 typed rsp；NULL/未知 op 返回 BAD_REQ | 不解析 wire；不检查 in/out 长度/magic；不鉴权；不做 NTSTATUS↔reason 映射；不分配/加锁/改 IRQL/记日志；不新增/重试/修正引擎结果 |
| IOCTL 适配器 `yghv_ctl_op_apc` | 保留长度门、copy-in、wire op→service op、字段转换、BAD_REQ 守卫、qword/info 投影、原 NTSTATUS 形状、default | 不直接调用 `yghv_apc_run/run_simple/stats`；不读引擎全局/计数器；不计算 reason/state；不增加鉴权/IRQL 逻辑 |
| registry 适配器 APC arm | 构造 RUN_SIMPLE；`arg0` 低 32 位写 pid32、arg1 写 rip；守卫 BAD_REQ/负 rc；只投影 out[0..2]；按 simple 返回值映射顶层 OK/CALL_FAILED；返 STATUS_SUCCESS | 不调用引擎；不做高位预检；不暴露完整 state 或 stats；不新增 cmd；不改 rsp 固定大小/magic；不改回调其它门 |
| 引擎 `yghv_apc.h/.c`（不变） | 唯一算法/状态/计数/frame/线程引用/挂起恢复/reason | 不感知通道、qword 投影、typed service 或 registry 映射 |

### 5.5 迁移映射与建议适配器形状（未来实现按此落地）

**IOCTL（`yghv_ctl_op_apc`）**：保留开头 `in/out/o/info/status`、长度门、copy-in、switch/default 和结尾 `r->info=info; return status;`；只替换两个有效 arm 的函数体：

```c
case YGHV_APC_OP_RUN: {
    yghv_apc_svc_req_t sreq;
    yghv_apc_svc_rsp_t srsp;
    int rc;
    RtlZeroMemory(&sreq, sizeof(sreq));
    sreq.op  = YGHV_APC_SVC_OP_RUN_FULL;
    sreq.pid = (uint64_t)in.a;      /* full wire a, 不截断 */
    sreq.rip = (uint64_t)in.b;
    rc = yghv_apc_svc_exec(&sreq, &srsp);
    if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {
        status = STATUS_INVALID_PARAMETER;  /* info 保持 0，不写 o[] */
        break;
    }
    o[0] = (UINT64)(uint32_t)srsp.reason; /* 原始详细 reason 0..10 */
    o[1] = srsp.tid_chosen;
    o[2] = srsp.rip_after;
    o[3] = srsp.threads_seen;
    o[4] = srsp.gui_threads;
    o[5] = srsp.frozen_skipped;
    o[6] = 0;
    o[7] = 0;
    info = 8 * sizeof(UINT64);
    break;                          /* status 仍 STATUS_SUCCESS */
}
case YGHV_APC_OP_STATS: {
    yghv_apc_svc_req_t sreq;
    yghv_apc_svc_rsp_t srsp;
    int rc;
    RtlZeroMemory(&sreq, sizeof(sreq));
    sreq.op = YGHV_APC_SVC_OP_STATS;
    rc = yghv_apc_svc_exec(&sreq, &srsp);
    if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {
        status = STATUS_INVALID_PARAMETER;
        break;
    }
    o[0] = srsp.attempts;
    o[1] = srsp.ok;
    o[2] = srsp.no_gui;
    o[3] = srsp.frame_fail;
    info = 4 * sizeof(UINT64);
    break;
}
```

投影与旧代码逐项等价：合法时 rc 即旧 `reason`/`ok`；`st` 各字段同名映射；STATS 四计数顺序不变。这里 `(UINT64)(uint32_t)srsp.reason` 在 0..10 与旧 `(UINT64)reason` 同值，且避免负值符号扩展；负值已在守卫前被拒绝。

**registry（`yghv_rc_dispatch` 的 `case YGHV_RC_APC_RUN`）**：

```c
case YGHV_RC_APC_RUN: {
    yghv_apc_svc_req_t sreq;
    yghv_apc_svc_rsp_t srsp;
    int rc;
    RtlZeroMemory(&sreq, sizeof(sreq));
    sreq.op    = YGHV_APC_SVC_OP_RUN_SIMPLE;
    sreq.pid32 = (uint32_t)req->arg0;   /* 保持 (ULONG)arg0：低 32 位，无预检 */
    sreq.rip   = req->arg1;             /* 全 64 位 */
    rc = yghv_apc_svc_exec(&sreq, &srsp);
    if (rc == YGHV_APC_SVC_BAD_REQ || rc < 0) {
        rsp->reason = YGHV_REGCHAN_CALL_FAILED; /* fail-closed；不写 out，保持全 0 */
        return STATUS_SUCCESS;                  /* 正常 wire 不可达；不计 rejects */
    }
    rsp->out[0] = (uint64_t)(uint32_t)srsp.reason; /* simple 1/0 */
    rsp->out[1] = srsp.tid_chosen;
    rsp->out[2] = srsp.why;                       /* 原始详细 rc */
    rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK
                                     : YGHV_REGCHAN_CALL_FAILED;
    return STATUS_SUCCESS;
}
```

说明：`sreq.pid32 = (uint32_t)req->arg0` 与旧 `(ULONG)req->arg0` 同为目标 32 位低段截断；`uint32_t` 字段在 service 内以 `(ULONG)` 传入 simple。`arg2/arg3` 不赋值、不读取。`out[3..5]` 不写，仍由回调的 `RtlZeroMemory(rsp)` 保持 0。顶层映射在守卫之后只看 `srsp.reason != 0`（即 simple 1/0）；正常成功→OK、正常拒绝(0)→CALL_FAILED，BAD_REQ/负 rc 预先被拦下。

**BAD_REQ 映射选择**：对 APC 的 registry 内部 fault 采用 HIDEPAGE 式 `CALL_FAILED + STATUS_SUCCESS`，不采用 ETW 式 `BAD_OP + rejects++ + INVALID_PARAMETER`。理由：APC arm 既有形态恒 `STATUS_SUCCESS`、只把功能结果编码在 `out[]`/`rsp.reason`；内部不可达 fault 不应污染 wire 级 `g_rc_rejects`（该计数表示请求形状/未知 cmd 被拒）。两种都 fail-closed，关键是不得 OK、不得投影 `-1`；实现与门禁须固定为本契约选择。

## 6. 不变量清单（实现/测试逐条勾）

| ID | 不变量 | 依据 |
|---|---|---|
| APC-INV-01 | `IOCTL_YGHV_APC` 码/函数号/方法/访问位不变：函数 `0x83E`、完整码 `0x594720F8`、`METHOD_BUFFERED`、`FILE_ANY_ACCESS`；dispatch case 仍调同一 handler 名。 | control_ioctl.h:1510-1511；control_device.c:5747-5750；metadata |
| APC-INV-02 | IOCTL wire op 值不变：`RUN=0`、`STATS=1`；24B `yghv_ioctl_3req_t` 字段顺序/宽度不变；`_pad` 忽略。 | control_ioctl.h:1525-1534 |
| APC-INV-03 | IOCTL 门槛先 in 后 out：`in_len<24 → STATUS_BUFFER_TOO_SMALL`，否则 `out_len<64 → 同`；失败不 copy、不调 service/引擎、`info=0`；STATS 也需 out_len≥64。 | control_device.c:5348-5351 |
| APC-INV-04 | IOCTL `RUN` 输出恒为 8 qword：`reason,tid_chosen,rip_after,threads_seen,gui_threads,frozen_skipped,0,0`，`info=64`；`reason` 是原始 0..10，不布尔化、不折叠。 | 5354-5368 |
| APC-INV-05 | IOCTL RUN 的引擎拒绝 reason=1..10 全部仍 `STATUS_SUCCESS`、`info=64`、完整投影 state；不得改成 INVALID_PARAMETER 或丢掉 `tid_chosen/rip_after` 等失败时读数。 | 5356-5368、comment 5366-5367 |
| APC-INV-06 | IOCTL `STATS` 输出恒为 `attempts,ok,no_gui,frame_fail`，`info=32`、`STATUS_SUCCESS`；STATS 不调用 run，不增 attempts。 | 5370-5376；yghv_apc.c:408-415 |
| APC-INV-07 | IOCTL 未知 wire op：`STATUS_INVALID_PARAMETER`、`info=0`、不写输出、不调用 service/引擎；`default` 保留。 | 5377-5383；dispatch 5780-5783 |
| APC-INV-08 | IOCTL 全宽入参：`RUN_FULL.pid=(uint64_t)in.a`、`rip=(uint64_t)in.b`；适配器/service 不截高位、不提前检查 pid/RIP；自/0/4/范围等由引擎裁决。 | control_device.c:5356；yghv_apc.c:231-246 |
| APC-INV-09 | registry 协议常量/布局不变：magic `0x59474331`、REQ 40B、RSP 56B、`out[6]`、`YGHV_RC_APC_RUN=5`、OK=0/BAD_OP=4/CALL_FAILED=6；回调 shape/magic/IRQL/reentry/depth 行为不改。 | yghv_regchan.h:71-113；yghv_regchan.c:225-355 |
| APC-INV-10 | registry APC_RUN 的 pid 语义不改：`arg0` 低 32 位进入 `RUN_SIMPLE.pid32`（`(uint32_t)req->arg0`），不检查高 32 位、不因高位拒绝；service 以 `(ULONG)` 传 simple。 | yghv_regchan.c:200；本报告 §3 |
| APC-INV-11 | registry RIP 全宽：`arg1` 原样进 `rip`；`arg2/arg3` 忽略；不新增 registry stats 或其它参数。 | yghv_regchan.c:197-206 |
| APC-INV-12 | registry 投影：`out[0]`=simple 返回 1/0，`out[1]`=tid_chosen，`out[2]`=why(原始 rc)，`out[3..5]=0`；不把详细 reason 放 `out[0]`，不把布尔放 `out[2]`。 | yghv_regchan.c:200-204；回调整包零化 292 |
| APC-INV-13 | registry 顶层 reason：合法 SIMPLE 结果中 `srsp.reason !=0 → OK(0)`，否则 `CALL_FAILED(6)`；dispatcher 恒返回 `STATUS_SUCCESS`；成功时 out=[1,tid,0,...]，拒绝时 out=[0,tid,why,...]。 | yghv_regchan.c:204-205 |
| APC-INV-14 | service API/数值不变式：op 0/1/2；REQ 32B、RSP 88B 字段/偏移如 §5.2；`BAD_REQ=((int)-1)`；合法 FULL 返回 0..10，SIMPLE 返回 0/1，STATS 返回 0；BAD_REQ 永不写线上。 | §5.2-§5.3 |
| APC-INV-15 | service 无状态/无锁/无分配/无鉴权/无 IRQL 改级/无日志；不持有全局或静态变量；不解析 wire；不校验保留字段。引擎仍是唯一状态与锁/IRQL/引用所有者。 | 参照 ETW/HIDEPAGE；yghv_apc.c |
| APC-INV-16 | 引擎 reason 0..10 数值、枚举名、`yghv_apc_state_t` 六字段顺序/宽度、三个函数原型均不变；`yghv_apc.c/h` 零修改（与 §0.1 哈希一致或仅由独立非本试点变更并重新基线）。 | yghv_apc.h:49-86 |
| APC-INV-17 | 引擎调用次数与顺序不变：FULL 恰好一次 `yghv_apc_run`；SIMPLE 恰好一次 `yghv_apc_run_simple`；STATS 恰好一次 `yghv_apc_stats`；service 不额外调用其它引擎访问器；每次 run 的 attempts 副作用仍由引擎一次执行。 | yghv_apc.c:217-415；§5.3 |
| APC-INV-18 | 计数器语义不变且跨通道共享：attempts 每次非 NULL state run 入口 +1；ok 仅最终写读回相等 +1；no_gui 仅 gui_threads==0 +1；frame_fail 仅选中后 owner/frame 失败 +1；STATS 只读、不清零、不锁快照。两通道不另建计数器。 | yghv_apc.c:71-74、233、286、326、333、374、408-415 |
| APC-INV-19 | 引擎对象/资源路径不改：进程 lookup 引用在所有 lookup 成功后路径经 deref；线程候选引用按 n 全量释放；suspend 成功后写前 resume；facade 不获取/释放引用、不改 IRQL/锁。 | yghv_apc.c:264-391 |
| APC-INV-20 | BAD_REQ/负 rc fail-closed：IOCTL 返回 INVALID_PARAMETER、不写 o、info=0；registry 先守卫、rsp.reason=CALL_FAILED、不写 out、不把 -1 写入任何字段、不增 rejects、返 STATUS_SUCCESS。service NULL rsp→BAD_REQ、NULL req/未知 op 已零化 rsp 后 BAD_REQ、不调引擎。 | §5.3-§5.5 |
| APC-INV-21 | 适配器不再直接调用 `yghv_apc_run`/`yghv_apc_run_simple`/`yghv_apc_stats`；全仓调用仅存在于 `yghv_apc.c` 自身与 `yghv_apc_service.c`。适配器也不 include/使用 `yghv_apc_state_t`。 | §5.1、§5.5 |
| APC-INV-22 | 构建：`build.bat` `HV_MODULES` 仅新增一个 `features/yghv_apc_service`；新 TU 纯 C、`-Werror` 零告警、无 C99 指定初始化/VLA/复合字面量；无额外链接手工清单。 | build.bat:86-116、204-207、240-245 |
| APC-INV-23 | 鉴权边界不变：IOCTL 仍由 `yghv_control_ioctl_authorized` 在 handler 前统一 owner/SeDebug/CR3；registry 仍靠键写 ACL+回调 shape/magic；service 不新增/绕过任何通道。 | control_device.c:725-749、5430-5434；yghv_regchan.c:294-344 |
| APC-INV-24 | 文档/元数据锚点：实现改行号后同步 `command_metadata.json` 的 APC handler/dispatch/branch/evidence，以及 tests/README、m5/README、统计数字（以实测为准）；本设计报告不改这些文件。 | 归档 ETW/HIDEPAGE 流程 |

## 7. 建议实施步骤与回退点（本任务只设计，不执行）

### 7.1 未来实现步骤

1. **R0 基线备份**：在改动前把 `control_device.c`、`yghv_regchan.c`、`build.bat`、`command_metadata.json` 及相关 README/统计文件复制到独立备份目录（建议 `work/arch04m5p2-apc/backup/`），记录哈希并确认当前只读门禁基线。**不得用 `git checkout -- .`/`git reset --hard` 回退**：本工作树含前序 M5 未提交成果，HEAD 不是本试点基线。引擎 `yghv_apc.c/h` 也应备份用于 diff 审计，但计划不改。
2. **R1 service 不接线**：新增 `yghv_apc_service.h/.c`；仅在 `build.bat:204` 加 `features/yghv_apc_service`。此步适配器未改，线上行为完全不变；跑新源码门禁/模型/现有 TU、layer、op-table、bounds、IRQL/unload 等静态检查。
3. **R2 切 IOCTL**：按 §5.5 替换 `yghv_ctl_op_apc` 两个 arm；`control_device.c:28` include 切到 service 头。同步 metadata 中 APC handler_line/branch_line/selector_line/evidence 等；跑源码门禁、metadata unittest、arch04 gate、全套 source checks。registry 仍旧直调。
4. **R3 切 registry**：按 §5.5 替换 APC arm；`yghv_regchan.c:30` include 切到 service；同步 metadata registry dispatch_line/evidence。再跑整套离线门禁与 diff 审计（§8）。
5. **收口**：确认 grep 无适配器直调引擎、引擎文件哈希未变、无 wire 头/枚举值变化、HV_MODULES 恰有一项、新 TU 零告警；由独立评审决定是否进入另案的构建/实机（不在本试点范围内）。

### 7.2 回退点

- **RB-1（R1 后）**：删除两个新 service 文件，从 `HV_MODULES` 删除 `features/yghv_apc_service`；适配器未动，回到 R0。
- **RB-2（R2 后）**：只恢复 R0 的 `control_device.c`（覆盖 handler/include 改动），同步还原 metadata 的 IOCTL APC 锚点/文档；保留 R1 新文件（无人调用，行为中性）或按 RB-1 一并删除；registry 未变。
- **RB-3（R3 后）**：恢复 R0 的 `yghv_regchan.c` 与相关 metadata；IOCTL 可保持 R2 或按 RB-2 回退。
- **RB-4（全回退）**：用 R0 备份逐文件恢复 `control_device.c`、`yghv_regchan.c`、`build.bat`（仅撤 service token 也可，但整文件恢复更不易漏）、metadata/文档统计；删除新 service 两个文件。引擎 `yghv_apc.c/h` 未改，无需恢复；无需客户端/部署/数据回退。
- 回退是**源码级**：本轮未构建/部署，不涉及服务启停或镜像文件。回滚后仍必须重跑静态门禁与 metadata 锚点校验，避免行号漂移报错。

## 8. 验证策略（源码门禁 + 负变异；本任务未实施、未运行）

### 8.1 真实 C 源码级门禁（未来实现任务新增；只读文本，不编译不加载）

参照 `plans/architecture-improvement/m5/test_etw_service_model.py` / `test_hide_service_model.py`：用 Python 读取仓库内**真实 C 文件**，先掩码注释/字符串（防止注释中的示例被当代码），再做函数定位、括号匹配、字段顺序/赋值投影、调用次数与禁用 token 检查；失败返回非零并列出 findings。建议 `plans/architecture-improvement/m5/apc_service_model.py`（模型）+ `test_apc_service_model.py`（`--check-source`）+ `YuanGuardHV/tests/apc_service_source_check.ps1`（薄包装），最终名称以实现为准。此轮不创建这些文件。门禁应分以下检查组：

1. **service 头/实现**（`yghv_apc_service.h/.c`）：
   - 头文件：include guard；op 枚举 `RUN_FULL=0, RUN_SIMPLE=1, STATS=2`；REQ 字段顺序/类型 `op,reserved,pid32,reserved1,pid,rip`；RSP 字段顺序/类型 `reason,reserved0,why,tid_chosen,rip_after,threads_seen,gui_threads,frozen_skipped,attempts,ok,no_gui,frame_fail`；`BAD_REQ` 宏精确 `((int)-1)`；唯一原型；不 include wire 头/不含 wire 结构。
   - 函数入口顺序：`rsp==NULL → BAD_REQ`、`RtlZeroMemory(rsp,sizeof(*rsp))`、`req==NULL → BAD_REQ`、if/else op 链、末尾默认 `return BAD_REQ`；rsp 非 NULL 的失败路径 rsp 全零。
   - `RUN_FULL`：调用 `yghv_apc_run(req->pid, req->rip, &st)` 恰一次；从 `st` 投影六字段（reason 取调用返回或 st.reason，其余五字段逐一）；不触碰 `pid32`；不调 stats/simple；返回 rc；`why` 不填。
   - `RUN_SIMPLE`：调用 `yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why)` 恰一次；不读 `req->pid`；`rsp.reason=ok`、`tid_chosen=tid`、`why=why`；返回 ok；不能误把 why/布尔互换。
   - `STATS`：调用 `yghv_apc_stats(&att,&ok,&nog,&ff)` 恰一次；`reason=YGHV_APC_OK`；四计数按 `attempts,ok,no_gui,frame_fail` 投影；不调用 run；返回 OK。
   - 负向：service 内无 `static`/全局变量、无 ExAllocate/RtlAllocate/ExFree、无 spinlock/mutex/ERESOURCE/KeAcquire/Release、无 `KeGetCurrentIrql`/`KeRaiseIrql`/`KeAreAllApcsDisabled`、无 SeSinglePrivilege/owner/CR3 鉴权、无注册表/IRP/IOCTL API、无 trace/LOG；无 `switch/case YGHV_*_OP_*`。
2. **引擎未改/语义锚点**（`yghv_apc.h/.c`）：
   - 哈希与 §0.1 一致（本试点前提）；或至少 enum 0..10、state 字段、三原型逐项一致且 diff 为空。
   - 源码锚点仍在：`KeAreAllApcsDisabled` 门（235）、pid 0/4 与 rip 范围（239）、self 检查（243）、线程链表偏移门（258）、`ObReferenceObjectByPointer`（179）与 `deref` 全量 `ObDereferenceObject`（387-391）、`PsSuspendProcess`/`PsResumeProcess`（351、366）、`f->Rip` 写与回读比较（358-368）、每类计数 ++ 点。门禁只断言“没被本试点改动”；不要求修既有异常路径问题。
3. **IOCTL 适配器**（`control_device.c` 的 `yghv_ctl_op_apc` 函数体）：
   - 长度门为 `r->in_len < sizeof(in)` 与 `r->out_len < 8*sizeof(UINT64)`，顺序/返回 `STATUS_BUFFER_TOO_SMALL` 原样；copy-in 在写输出之前。
   - switch wire op 仍 `YGHV_APC_OP_RUN`(0)/`YGHV_APC_OP_STATS`(1)，default `STATUS_INVALID_PARAMETER`；case 数量/形状不变。
   - RUN arm：`sreq.op=RUN_FULL`、`sreq.pid=(uint64_t)in.a`、`sreq.rip=(uint64_t)in.b`；恰好一次 `yghv_apc_svc_exec`；`rc == BAD_REQ || rc < 0 → INVALID_PARAMETER + break` 且位于任何 o[] 写之前；投影 `o[0]=reason, o[1]=tid_chosen, o[2]=rip_after, o[3]=threads_seen, o[4]=gui_threads, o[5]=frozen_skipped, o[6]=0, o[7]=0`；`info=8*sizeof(UINT64)`；不因 rc 1..10 改 status。
   - STATS arm：恰好一次 service；`op=STATS`；投影 o[0]=attempts,o[1]=ok,o[2]=no_gui,o[3]=frame_fail；`info=4*sizeof(UINT64)`；同样 BAD_REQ 守卫。
   - 适配器函数体中不再出现 `yghv_apc_run(`、`yghv_apc_run_simple(`、`yghv_apc_stats(` 调用/引擎 state 类型；include 为 service 头。
4. **registry 适配器**（`yghv_regchan.c` 的 `case YGHV_RC_APC_RUN`）：
   - `sreq.op=RUN_SIMPLE`；`sreq.pid32 = (uint32_t)req->arg0`（或证明等价的低 32 位表达式）；**无**对 arg0 高位非零的 if/拒绝、无 `req->arg0 > UINT32_MAX` 等预检；`sreq.rip=req->arg1`；不出现 `arg2/arg3`、`sreq.pid`。
   - 恰好一次 `yghv_apc_svc_exec`；BAD_REQ/负 rc 守卫位于任何 `rsp->out` 写和顶层 reason 映射之前；该路径 `rsp->reason=CALL_FAILED`、返 `STATUS_SUCCESS`、无 out 写、无 BAD_OP/rejects 增加。
   - 正常投影只写 out[0]=reason(简单 1/0)、out[1]=tid_chosen、out[2]=why；不写 out[3..5]、不把 stats/full state 字段投影；`rsp->reason = (srsp.reason != 0) ? OK : CALL_FAILED`；`return STATUS_SUCCESS`。
   - dispatcher 其它 case/PING 的 ops known 数/default 不变；APC arm 不出现直接引擎调用；文件 include service 头；无新增 registry stats cmd。
5. **wire/构建/权限守卫**：`control_ioctl.h`/`yghv_regchan.h` 哈希/相关常量不变；`build.bat` `HV_MODULES` 中 `features/yghv_apc_service` 恰好一次、`yghv_apc` 仍在；`control_device.c` 仍先调 `yghv_control_ioctl_authorized` 后进 switch，registry 回调仍保留 shape/magic/APCS-disabled/depth/IRQL 逻辑；`g_rc_rejects` 不在 APC arm 正常/守卫路径增加。
6. **元数据与全量静态检查**：实现后按真实行号更新 metadata 并运行 `test_command_metadata_model.py`、`arch04_metadata_check.ps1`、`arch04` 相关 layer/tu_export/op_table/ioctl bounds/buffer/IRQL/passive/unload 等现有门禁；任何要求新增豁免的冲突视为实现问题，不放宽门禁。

### 8.2 负变异自测（门禁必须内置；对 REAL 源文本的内存副本变异）

策略：加载真实文件全文（不改盘）→ 对每个变异用唯一锚点做字符串替换到副本/内存字典 → 重新跑完整检查 → **必须**产生非空 errors；锚点找不到本身也算 FAIL；未变异真实源码必须零 errors。建议覆盖的变异族（最终条数以实现后实测，不在本报告声称）：

- **service 投影/语义**：FULL 中 `tid_chosen`↔`rip_after`、`threads_seen`↔`gui_threads` 交换；丢 `frozen_skipped`；FULL 把 1/0 布尔当 reason 返回；FULL 用 `pid32` 或忽略 `rip`；SIMPLE 改调 `yghv_apc_run` 而不是 `run_simple`；SIMPLE 把 `req->pid` 当 pid；SIMPLE 的 `why` 写成布尔 ok 或丢 `why`；SIMPLE 的 reason 写原始 rc；STATS 交换 `attempts`/`ok` 或 `no_gui`/`frame_fail`；STATS 返回非 0/调用 run；未知 op 返回 0 或调用引擎；删 `RtlZeroMemory(rsp)`/NULL 检查；把 BAD_REQ 改为 0 或正数；加 static/锁/分配。
- **IOCTL 适配器**：交换 `o[1]`/`o[2]`、`o[3]`/`o[4]`；丢 `o[5]` 或把零写到非 `o[6..7]`；RUN `info` 改 7/6 qword 或 4；STATS 交换任一计数或 `info` 改 8；把引擎 reason!=0 映射为 `INVALID_PARAMETER`（破坏“始终 SUCCESS”）；删/弱化 `rc==BAD_REQ||rc<0` 守卫、仅检查 `rc==BAD_REQ` 漏负值（若门禁能检）；`in_len` 门槛降为 16、`out_len` 降为 32 或删除；default 改 SUCCESS；直接调用 `yghv_apc_run`；RUN 错误地填 `pid32`/截断 pid 或把 full 改成 SIMPLE；STATS 改用 run；在 BAD_REQ 前先写 o[]。
- **registry 适配器**：把 `pid32=(uint32_t)arg0` 改成 `pid=req->arg0` 全 64 位；添加高位非零预检拒绝；交换 `out[0]` 与 `out[2]`；`out[1]` 写 why 或 out[2] 写 tid；映射反转；删 BAD_REQ/负 rc 守卫（-1 会被 `reason != 0` 判 OK 或直接漏到输出）；BAD_REQ 映射成 OK 或把 -1 写 out；投影 out[3] stats/full state；使用 `arg2/arg3`；直接调 `yghv_apc_run_simple`；把 `rsp.reason` 改成 `(why==0)?OK:CALL_FAILED` 但仍允许内部 fault；把 arm 返回改 `STATUS_INVALID_PARAMETER`；新增 APC_STATS case 或改 `known ops` 数。
- **引擎/线/构建**：修改 reason 枚举一个数值或 `yghv_apc_state_t` 字段名/顺序；删引擎 `KeAreAllApcsDisabled` 门、`ObReferenceObjectByPointer`、deref 循环、freeze/resume 或回读比较（门禁应报警）；IOCTL 函数号/APC op 值/registry cmd 值漂移；`build.bat` 删除 `features/yghv_apc_service` 或重复添加；adapter 恢复直接引擎调用/include。

自测还要覆盖“正例不误报”：真实未变异源码零 errors；语义等价的白盒变量重命名不应被过度字符串检查误伤（优先用掩码后结构/字段提取，而非仅匹配整行空格）。变异只在内存/隔离临时副本，绝不写回仓库。

### 8.3 建议的离线 parity 模型用例（实现后配合源码门禁）

纯整数手写镜像旧/新路径，不加载驱动；对每个 case 比较 `(transport status, info/输出长度, 每个线上 qword, rsp.reason, 引擎调用次数, 计数前后)`：

- **full RUN 全 reason 矩阵**：rc=0（成功，tid/rip_after/threads/gui/frozen/ok 自洽）、1 IRQL、2 BAD_ARG、3 NO_W32、4 NO_GUI、5 ALL_BUSY、6 FRAME_FAIL（含 chosen 非 0）、7 WRITE_FAIL（rip_after 可非 0/0）、8 GUARD_REFUSED、9 PROC_GONE、10 SUSPEND_FAIL；每种断言 IOCTL status=SUCCESS、8 qword 原样、info=64；registry 对同样引擎 rc 的 simple 路径：out0=0（除 rc0→1）、out1=tid、out2=rc、rsp.reason=CALL_FAILED（rc0→OK）。
- **IOCTL 边界**：in_len 0/23/24/25 × out_len 0/63/64/65 × op 0/1/其它；门不过时输出缓冲不变、引擎零调用无计数；out_len=64 时 STATS 仍 info=32；未知 op INVALID/info0。
- **registry 边界**：固定 40B/56B/magic；arg0 截断例 `0x0000000100000000→pid0`、`0xFFFFFFFF00000004→pid4`、`0x00000001_0000ABCD→0xABCD`（低位原样）；arg1 高位非零完整传递；arg2/3 垃圾不影响；out[3..5]=0；成功/失败映射。
- **跨通道计数**：registry RUN 后 IOCTL STATS attempts+1，失败类型对应 ok/no_gui/frame_fail 按引擎规则；IOCTL FULL 成功后再 STATS 计数；STATS 本身不增 attempts；多次混合序列共享同一计数。
- **内部 fault 注入**：service fake 返回 BAD_REQ(-1)/其它负值，IOCTL 不写任何 o、INVALID/info0；registry 不写 out、rsp.reason=CALL_FAILED、status SUCCESS、rejects 不增、wire 无 -1。正例 `rc=0/srsp.reason=0` 是合法失败，不能被误当 BAD_REQ。

模型是手写行为镜像，不是编译/运行证明；必须与 §8.1 源码门禁、实现后独立评审/（另案授权的）构建实机证据结合。

### 8.4 命令形态与边界（建议；本轮未执行）

实现后预期运行（名称待 impl 定，路径为建议）：

```powershell
python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/apc_service_source_check.ps1
python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py -v
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath <工作日志路径>
```

若接入 `run_source_checks.ps1`，同步 README/QUICKSTART/tests README/m5 README 的脚本/通过/自测计数（以实测 stats 为准，绝不填预期数）。不运行 build.bat、不签名、不部署/重载驱动、不写注册表、不调用 DeviceIoControl、不重算镜像 hash、不改 artifacts/manifest、不 commit/push。

## 9. 未证实项与限制

1. 全部引擎/通道语义来自静态实读；本任务未编译、未加载、未实机，未复测 NTSTATUS、计数、IRQL、线程冻结/恢复行为。任何历史测量仅在源码注释中出现时未当成本轮证据。
2. `uint32_t` 字段与 Windows x64 `ULONG` 均为 32 位、`(uint32_t)req->arg0` 等价旧 `(ULONG)req->arg0` 的低位截断，是依据目标 ABI/常规 C 转换的静态判断；未在本轮编译验证边界常量。
3. 现有 yghv_apc.h 注释与实现存在偏差（NO_W32_OFFSET/GUARD_REFUSED/顶部 XGUARD 叙述）；报告按实现记实际触发。是否修注释/引擎不在本试点范围。
4. 既有异常路径风险（collect 中途异常可能漏引用释放、resume 失败被忽略等）仅源码静态观察，未实机证明；本试点保持引擎零修改，不将其引入/扩散到 facade。
5. 新源码门禁/模型/负变异套件尚未创建，本报告只给规格；没有本轮 PASS 数字或变异统计可声称。`run_source_checks.ps1` 是否对新 TU/新 include 有额外名单约束，须实现时实跑；不得以本报告替代实测。
6. 当前工作树在本轮前已有大量未提交前序产物；§0.1 哈希是本报告时点。若并行成员修改了这些文件，行号/哈希需重新基线；回退必须用本试点 R0 副本，不能回退到 git HEAD。
7. `command_metadata.json` 的 APC 锚点（当前 handler_line=5341、dispatch_line=5747、branch/selector 5354/5370/5377；registry dispatch_line=197 等）在实现改行后必须同步；本报告不修改该 JSON。

## 10. 交付与下一步

- 本任务唯一交付物：`plans/architecture-improvement/reports/ARCH-04-M5-phase2-APC-typed-service-design.md`。未修改源码/构建/测试/元数据，未 commit。
- 下一步（另行任务）：先按 §5.2 落 service 两文件与 build token（R1），再按 §5.5 先 IOCTL 后 registry 接线，同步新增 §8 的真实源码门禁/负变异/模型并更新元数据锚点；在获得明确构建/实机授权前不越界。
