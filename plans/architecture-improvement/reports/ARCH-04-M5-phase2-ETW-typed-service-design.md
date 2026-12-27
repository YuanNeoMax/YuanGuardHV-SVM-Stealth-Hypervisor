# ARCH-04 M5 phase-2 — ETW typed shared service 契约设计与现状盘点

- 任务：t1 / requirements（attempt `7fa8cdd7-479e-4837-91d4-4508e4a1eadb`，成员 `spec`）
- 日期：2026-12-25（Asia/Hong_Kong）
- 状态：**只读盘点 + 契约设计**；仅新增本报告。未修改 `YuanGuardHV/hv/**` 或任何源码/构建/元数据；未构建、未签名、未部署、未加载驱动、未操作设备；未 commit/push。
- 范围：实读 `YuanGuardHV/hv/common/yghv_etw.h`、`YuanGuardHV/hv/features/yghv_etw.c`、`YuanGuardHV/hv/control/control_device.c` 的 ETW 段与 dispatch/auth 入口、`YuanGuardHV/hv/features/yghv_regchan.c` 的 ETW_QUERY/ETW_APPLY 段与回调/分发、`YuanGuardHV/hv/common/yghv_regchan.h`、`YuanGuardHV/hv/common/control_ioctl.h` ETW 定义、`YuanGuardHV/build.bat`、`plans/architecture-improvement/m5/command_metadata.json` 的 ETW 记录、相关门禁脚本头部。
- 证据规则：行号/数值来自本轮 read/grep；引用既有注释中的历史测量时注明“注释称/未复测”；未运行、未取证的一律列入 §9。

## 0. 契约结论（可直接交给实现/测试）

1. **ETW 业务只有一份实现**：`yghv_etw.c` 的查询/应用/统计共用同一组模块级全局状态（baseline、四类计数器、last_status、last_reason）；IOCTL 与 registry 只是同一状态的两种投影。试点不得复制算法或拆成两套状态。
2. **IOCTL 现状**（`IOCTL_YGHV_ETW`，函数号 0x83C，完整控制码 0x594720F0，METHOD_BUFFERED）：`in_len>=24` 且 `out_len>=64` 是全部 op 的统一门槛；`QUERY(0)` 写 `out[0]=flags, out[1]=reason, out[2]=last_status`，`info=24`；`CLEAR(1)/RESTORE(2)` 写 8 qword `flags_before, flags_after, changed, reason, queries, updates, restores, entry_va`，`info=64`；`STATS(3)` 写 4 qword `updates, queries, restores, last_reason`，`info=32`；其他 op 返回 `STATUS_INVALID_PARAMETER`、`info=0`。已知 op 即使 feature reason 非 0，transport 仍 `STATUS_SUCCESS`。
3. **registry 现状**（写 `\Registry\Machine\Software\YuanGuardHV\cmd`，`magic=0x59474331`；回复 `rsp` 固定 56B）：`ETW_QUERY(1)` 仅写 `out[0]=flags, out[1]=reason`，`out[2..5]=0`，`rsp.reason = (reason==0 ? REGCHAN_OK : REGCHAN_CALL_FAILED)`；**不暴露 last_status**。`ETW_APPLY(2)` 写 6 qword `flags_before, flags_after, changed, reason, queries, updates`，`rsp.reason` 同上映射；**不暴露 restores、entry_va**。两条 ETW arm 的 dispatcher 返回值均为 `STATUS_SUCCESS`，回调忽略 dispatcher 返回值并写回 rsp。
4. **mode 现状保持不变**：`yghv_etw_apply(int mode, ...)` 只区分 `mode==0`（清系统调用位）/ `mode!=0`（恢复）。IOCTL 只传 0（CLEAR）或 1（RESTORE）；registry 把 `req->arg0` 原样 `(int)req->arg0` 传入，不校验范围：低 32 位为 0 即 clear，任何非零（含负数、2 等）即 restore；`arg1..3` 忽略。typed service 必须继续保留一个 `int`/`int32_t mode`，不得改成只允许 {0,1} 的强枚举校验。
5. **建议试点形状**：保持 `yghv_etw.h/.c` 引擎及其全部数值/错误码不动；新增 `hv/common/yghv_etw_service.h`（纯类型/原型）与 `hv/features/yghv_etw_service.c`（无状态 typed facade，只做语义 op 分派与结果填充）；`control_device.c` 与 `yghv_regchan.c` 的 ETW 段只做 wire 字段 ↔ typed req/rsp 的参数转换与投影，不再直接调用 `yghv_etw_*`。
6. **不变量**：线格式、长度、qword 顺序、NTSTATUS、reason 数值、映射、计数器/基线副作用、鉴权边界、IRQL/分配行为全部保持；service 内部错误码绝不序列化到线上。完整清单见 §6。
7. **验证边界**：本轮及本试点不构建/不部署/不实机；用源码门禁（含 arch04 元数据锚点同步）+ 离线等价模型（旧/新路径逐步对照）。见 §8。

### 0.1 实读基线（只读哈希）

| 文件 | 行数 | SHA-256（本轮 Get-FileHash） |
|---|---:|---|
| `YuanGuardHV/hv/common/yghv_etw.h` | 125 | `3F624F44C06EB18839F78BD5094EA8CFF89700EE2C782994CF89EC37C1C2CD08` |
| `YuanGuardHV/hv/features/yghv_etw.c` | 513 | `0864F3B767FFB2F53826BE6A3F81FA67A6ABE6C9D353FAD4D165ED9DDD78F870` |
| `YuanGuardHV/hv/control/control_device.c` | 6020 | `BBC476644A7E0AC883A7DD8E9A2862407734A8406C23DB95FED84A2467D2D107` |
| `YuanGuardHV/hv/features/yghv_regchan.c` | 389 | `E52A13F304B10FD302B043DBBB939E9A627CE720A78044DB1DF4EF34203AE71B` |
| `YuanGuardHV/hv/common/yghv_regchan.h` | 148 | `CE9B71C613269DD6F2319152620DCF0F5DC7DCE8602706E2D82D3E3BFCE7B987` |
| `YuanGuardHV/hv/common/control_ioctl.h` | —（仅读 ETW 段） | `D95A52D7B57FD5231DE34B474A167220E2D1166AD8BB9222C3761E93D279C511` |
| `YuanGuardHV/build.bat` | 317 | `26AB2B7018B4258D2235D5BF43CCE5F6DF43E09EBD2AA80813CF4AFE29B7FA25` |
| `plans/architecture-improvement/m5/command_metadata.json` | —（仅读 ETW 段） | `243FF9EC49CFACEE0F4EF2F085D0E9A7163F9F279E7FFE1330DADEDC231F573E` |

说明：`git rev-parse HEAD` = `6c022807e06370382afa469e0258fab1cf0e67f6`；扫描时 `git status --short` 对 `build.bat`、`hv/common/control_ioctl.h`、`hv/control/control_device.c` 已显示 `M`（既有工作树状态，非本轮产生）。本报告不改这些文件。

## 1. 现状：ETW 引擎（yghv_etw.h / yghv_etw.c）

### 1.1 对外 API（全部）

| API（声明行） | 定义行 | 语义 | 返回值 |
|---|---:|---|---|
| `int yghv_etw_init(void)` | 256-276 | 解析 `ZwTraceControl` 一次；`g_etw_control!=NULL` 直接返回 1 | 1 成功；0 解析失败（`MmGetSystemRoutineAddress(L"ZwTraceControl")==NULL`，置 `g_etw_entry_va=0`） |
| `int yghv_etw_query(uint64_t *flags_out)` | 345-387 | 一次 `ZwTraceControl(CMD_QUERY=3)`，读回 `EnableFlags` | `yghv_etw_reason_t`；成功或不成功都可能写 `*flags_out`（见下表） |
| `int yghv_etw_apply(int mode, yghv_etw_state_t *state)` | 415-501 | 读基线 → 清位或恢复 → 再读验证；更新全局状态/计数器 | `yghv_etw_reason_t`；`state` 非空时总是回填（除 NULL 早退） |
| `void yghv_etw_stats(uint64_t *updates, uint64_t *queries, uint64_t *restores, uint64_t *last_reason)` | 507-513 | 读四个计数器；各指针可为 NULL | 无 |
| `uint64_t yghv_etw_last_status(void)` | 503-505 | 返回最近一次 trace-control 调用的原始 NTSTATUS | `g_etw_last_status`（uint64 零扩展保存的 32 位值；初始 0） |

- 头文件声明见 `yghv_etw.h:96,99,106,109,123`。`yghv_etw.h` 仅声明这 5 个函数；`yghv_etw_update` 是 `yghv_etw.c:393-413` 的 static 内部函数，不对外。
- 外部调用点（grep 全树）：只有 `control_device.c:5185,5191,5198,5226` 与 `yghv_regchan.c:124,134` 调用上述 API；没有其他模块直接调用，也没有 `yghv_etw_init` 的独立启动调用（惰性 init）。

### 1.2 `yghv_etw_reason_t` 数值与触发（`yghv_etw.h:63-73`）

| 值 | 名称 | 触发（实读代码） | 说明/边界 |
|---:|---|---|---|
| 0 | `YGHV_ETW_OK` | 全流程成功 | — |
| 1 | `YGHV_ETW_IRQL` | `KeAreAllApcsDisabled()` 为真（query 352-353；apply 425-428） | 门禁是 `KeAreAllApcsDisabled()`，不是 `KeGetCurrentIrql()==PASSIVE`；PASSIVE 但 APC 被禁（如 critical region）同样命中。query 不增计数、不改 last_status；apply 已先把 state 清零，仍走 `out:` 回填并写 last_reason=1。 |
| 2 | `YGHV_ETW_NO_ENTRY` | `yghv_etw_init()` 返回 0（query 354-355；apply 429-432） | query 不增计数；apply state 清零后回填 reason=2、计数、entry_va=0、last_reason=2。 |
| 3 | `YGHV_ETW_NO_SESSION` | query：control 调用 `NT_SUCCESS(st)` 但 `EnableFlags==0 && BufferSize==0 && NumberOfBuffers==0`（379-383） | `*flags_out` 已在 372 行赋为 `p->EnableFlags`（条件保证为 0）；queries 已 +1；last_status 已记录本次（通常 0）。 |
| 4 | `YGHV_ETW_QUERY_FAIL` | query：`ExAllocatePoolWithTag` 失败（357-359）**或** `!NT_SUCCESS(st)`（367-369） | 分配失败：不调 control、不增 queries、不改 last_status；调用失败：queries 已 +1、last_status 已是失败状态（低 32 位零扩展）。分配失败时 `*flags_out` 未改。 |
| 5 | `YGHV_ETW_UPDATE_FAIL` | update：池分配失败（399-401）或 `CMD_UPDATE=4` 调用 `!NT_SUCCESS(st)`（406-411） | 分配失败：updates 不增、last_status 不改；调用失败：updates 已 +1、last_status 记录失败状态。 |
| 6 | `YGHV_ETW_VERIFY_FAIL` | 第二次 query 成功后：clear 路径 `(after & 0x10)!=0`（476-478）；restore 路径 `(after & 0x10)!=(baseline & 0x10)`（482-485） | 只验证 SYSTEMCALL 位 0x10，不比较其他位、不比较完整 64 位。VERIFY_FAIL 时 `state.flags_before/flags_after/changed` 已经填入（471-473）；restore 计数器已先 +1（481）；不累加 `changed_total`。 |
| 7 | `YGHV_ETW_NO_BASELINE` | apply：`mode!=0` 且 `!g_etw_have_baseline`（453-458） | 在此之前已做基线 query：成功则 queries +1、last_status 已更新；state flags 三字段保持 0；last_reason=7；restores 不增。 |
| 8 | `YGHV_ETW_BAD_ARG` | query `flags_out==NULL`（350-351）；apply `state==NULL`（421-422） | 仅内部 API 直接误用；走 adapters 不可能发生。apply 此路径不写 state、不改 last_reason/counters。 |

补充：`yghv_etw_last_status` 的保存写法 `InterlockedExchange64(..., (LONG64)(ULONG)st)`（365、408）：32 位 NTSTATUS 先转 `ULONG` 零扩展，再存入 64 位；例如 `0xC000000D` 线上读作 `0x00000000C000000D`。仅有真正调用 `g_etw_control` 后才更新；IRQL/NO_ENTRY/分配失败均不更新。

### 1.3 `yghv_etw_state_t`（`yghv_etw.h:84-93`）与回填规则

字段顺序：`flags_before, flags_after, changed, reason, updates, queries, restores, entry_va`（均 uint64）。`yghv_etw_apply`：

- `state==NULL` → 直接返回 `BAD_ARG`，不触碰任何全局；非空 → 立即 `RtlZeroMemory(state,sizeof)`（421-423）。
- 只有第二次 query 成功后、验证检查前，才写 `flags_before=before`、`flags_after=after`、`changed=before ^ after`（471-473）。因此：IRQL/NO_ENTRY/首 query 失败/NO_BASELINE/update 失败/第二 query 失败 → 三个 flags 字段均为 0；VERIFY_FAIL → 三个字段均已填入真实读数。
- `out:`（493-500）对除 BAD_ARG 外的所有路径执行：`state->reason=reason`；`state->updates=g_etw_updates`；`state->queries=g_etw_queries`；`state->restores=g_etw_restores`；`state->entry_va=g_etw_entry_va`；`g_etw_last_reason=reason`。返回 `reason`。
- `state->reason` 与函数返回值在非空 state 路径相同；adapters 目前用返回值写入线上 reason。
- `g_etw_last_reason` 只由 `apply`（非 BAD_ARG 路径）更新；`query`/`stats` 不更新它，`stats` 只是读。`g_etw_last_status` 由 query/update 的 control 调用更新，`apply` 不单独写它（内部两次 query 可改写）。

### 1.4 `yghv_etw_query` 逐步语义（345-387）

1. `flags_out==NULL` → `BAD_ARG`；`KeAreAllApcsDisabled()` → `IRQL`；`!yghv_etw_init()` → `NO_ENTRY`（以上均无计数、无 last_status 变化）。
2. `ExAllocatePoolWithTag(NonPagedPool, 4096, 'wteY')`；失败 → `QUERY_FAIL`（无计数/状态变化）。
3. `yghv_etw_fill_props(p)`：填 4096 字节请求（`Wnode.BufferSize=4096`、CKCL GUID 16 字节、`ClientContext=3`、`Wnode.Flags=0x20000`、`BufferSize=4`、`Min/MaxBuffers=2`、`LogFileMode=0x40000000`、`ProviderName` 指向静态 `L"Circular Kernel Context Logger"`）。
4. `st = g_etw_control(3, p, 4096, p, 4096, &returned)`：同一缓冲既输入又输出，`returned` 局部忽略；然后 `g_etw_queries++`，`g_etw_last_status=(uint64)(ULONG)st`。
5. `!NT_SUCCESS(st)` → 释放池，返回 `QUERY_FAIL`（`*flags_out` 未改）。
6. `*flags_out = p->EnableFlags`；若 `EnableFlags==0 && BufferSize==0 && NumberOfBuffers==0` → 释放池，返回 `NO_SESSION`（此时写出的 flags 为 0）；否则释放池返回 `OK`。
7. 所有分配成功路径均 `ExFreePoolWithTag(p,'wteY')`；没有分配驻留。`query` 不做 SYSTEMCALL 位验证，也不修改 baseline/restores。

### 1.5 `yghv_etw_apply` 逐步语义（415-501）

常量：`YGHV_ETW_FLAG_SYSTEMCALL=0x00000010`（171）；`wanted_flags` 为 `uint32_t`（445、458），即使 baseline/before 是 64 位，写回和比较只由低 32 位决定（EnableFlags 为 32 位字段）。

1. `state==NULL` → `BAD_ARG` 早退；否则清零 state。
2. 门禁/解析（`KeAreAllApcsDisabled()`→`IRQL`；`!init()`→`NO_ENTRY`）。
3. **第 1 次 query**（基线）→ 失败则以该 reason（实际可能 3 或 4）走 `out:`。
4. 分支：
   - `mode==0`（clear）：`wanted_flags = (uint32_t)before & ~0x10u`；若 `!g_etw_have_baseline`，**先把 `before` 存入 `g_etw_flags_baseline` 并置 `g_etw_have_baseline=1`**（449-452）——发生在写入尝试之前。
   - `mode!=0`（恢复）：若 `!g_etw_have_baseline` → `NO_BASELINE`（7）；否则 `wanted_flags=(uint32_t)g_etw_flags_baseline`（458）。
5. **写**：`yghv_etw_update(wanted_flags)`（393-413）：分配 4096 池 → `fill_props` → `p->EnableFlags=enable_flags` → `g_etw_control(4, p,4096,p,4096,&returned)` → `g_etw_updates++`、`g_etw_last_status` 记录 → 释放 → `OK`/`UPDATE_FAIL`（5）。
6. **第 2 次 query**（after）→ 失败则用其 reason（实际可能 3 或 4；不会是 VERIFY_FAIL）；此时 state flag 三字段仍为 0。
7. 写 `state->flags_before/after/changed`（before ^ after，全 64 位异或）。
8. 验证：`mode==0`：若 `(after & 0x10)!=0` → `VERIFY_FAIL`（6）；`mode!=0`：**先 `g_etw_restores++`**（481），再若 `(after & 0x10)!=(g_etw_flags_baseline & 0x10)` → `VERIFY_FAIL`（6）。
9. 仅当验证通过（即将返回 `OK`）：`g_etw_changed_total += state->changed`（489-490）。随后 reason=0。
10. `out:` 回填并返回（见 §1.3）。

**基线/状态生命周期（必须保持）**：baseline 是“本模块第一次成功基线读取后看到的 flags”，只在 `have_baseline==0` 时由 clear 路径保存一次，之后任何 clear/restore 都不覆盖；`restore` 成功后不清除 baseline，可重复 restore；`changed_total` 是未导出的内部累加（只被写，无读取者，grep 仅 `yghv_etw.c:247,489`）。**即使 clear 的写入失败或后续验证失败，baseline 与 have_baseline 也已经保存/置位**（因为保存先于 update）。

### 1.6 内存、IRQL、并发与副作用

- **分配**：每次 query/update 各自 `ExAllocatePoolWithTag(NonPagedPool, 4096, 'wteY')`，每次返回前释放（含失败路径）。`apply` 一次调用可能分配 1～3 次（基线 query、update、after query）。没有模块级堆指针。
- **IRQL/上下文**：query/apply 入口用 `KeAreAllApcsDisabled()` 拒绝（返回 IRQL）；没有 `PAGED_CODE()`、没有显式 `KeGetCurrentIrql()`。adapters 仅在 IOCTL dispatch（文件注释 5400 行称到达 PASSIVE）或 registry POST 回调（回调 307-315 行先以 `KeAreAllApcsDisabled()` 拒绝 raised IRQL，回复写用 `ZwCreateKey/ZwSetValueKey`）调用。
- **全局状态（全部 static，无锁）**：`g_etw_control`、`g_etw_entry_va`、`g_etw_flags_baseline`、`g_etw_have_baseline`、`g_etw_updates`、`g_etw_queries`、`g_etw_restores`、`g_etw_last_reason`、`g_etw_last_status`、`g_etw_changed_total`（238-247）。计数器用 `InterlockedIncrement64`/`InterlockedExchange64`/`InterlockedExchangeAdd64` 写；`have_baseline`/`baseline` 的读-判-写与 `state->updates/queries/restores/entry_va` 的读取不是原子快照，也无自旋锁。两通道共享同一组变量。
- **两通道交叉可见**：registry 查询会推进共享 queries 并改写 last_status（随后 IOCTL QUERY 的 out[2] 能看到）；IOCTL/registry 的 clear/restore 共享同一 baseline 与计数器。typed service 不得把状态按通道拆开或复制。
- **并发风险现状**：并发 clear/restore 可能竞争 baseline 的首次保存与计数快照；这是既有行为。本轮/试点以保持行为为先，不新增锁、不改变增量点；若未来要加同步，应单独立项并重新验证。
- **yghv_etw.h/.c 注释与代码的已知出入（仅记录，不改）**：init 注释（249-255）称阴性结果会被记住，但代码在解析失败时只置 `g_etw_entry_va=0` 并返回 0，`g_etw_control` 仍为 NULL，下次会再次 `MmGetSystemRoutineAddress`；头文件 124 行/`yghv_etw_last_status` 注释与实现一致。`fill_props` 的布局/签名注释中的历史测量未在本轮复测。

## 2. 现状：IOCTL 适配器（control_device.c）

### 2.1 wire ABI 与分发入口

`control_ioctl.h:1506-1507`：`#define IOCTL_YGHV_ETW YGHV_CTL_CODE(YGHV_IOCTL_DEVICE_TYPE, 0x83C, YGHV_METHOD_BUFFERED, YGHV_FILE_ANY_ACCESS)`；metadata 记录 ctl_code=`0x594720F0`、code=`2108(0x83C)`。

`control_ioctl.h:1513-1517`：`YGHV_ETW_OP_QUERY=0, YGHV_ETW_OP_CLEAR=1, YGHV_ETW_OP_RESTORE=2, YGHV_ETW_OP_STATS=3`。`control_ioctl.h:1529-1534`：请求 `yghv_ioctl_3req_t { ULONG op; ULONG _pad; ULONG_PTR a; ULONG_PTR b; }` = 24 字节（x64）；输出为 qword 数组，与输入共用 METHOD_BUFFERED 的 SystemBuffer。

分发：`control_device.c:5701-5704` `case IOCTL_YGHV_ETW: status = yghv_ctl_op_etw(&req);`。请求上下文 `yghv_ctl_req_t` 在 763-770 定义（`buf, in_len, out_len, info, irp, code`）；dispatch 5417-5426 填充 `buf=irp->AssociatedIrp.SystemBuffer`、`in_len=InputBufferLength`、`out_len=OutputBufferLength`、`info=0`。成功后 `info=req.info`（5737），失败时 `info=0`（5742-5745）并记日志；最后 `yghv_control_complete(irp,status,info)`（5755）。

### 2.2 鉴权现状（handler 之前统一执行）

- `yghv_control_dispatch_ioctl` 在 5392-5396 调用 `yghv_control_ioctl_authorized(irp)`；失败返回 `STATUS_ACCESS_DENIED`、info=0，不进入 ETW handler。
- `yghv_control_ioctl_authorized`（725-749）：`ctx`/`proc` 存在且 `proc==ctx->owner_process`（731-732）；`SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_DEBUG_PRIVILEGE), KernelMode)`（736-746）；`ctx->owner_cr3!=0 && *(uint64_t*)(proc+0x028)==ctx->owner_cr3`（747-748）。三者全过才放行。
- `IOCTL_YGHV_ETW` 的访问位为 `FILE_ANY_ACCESS`，但真正权限由上述 dispatch 级检查决定；ETW 的 4 个 op 之间没有额外逐 op 鉴权（同一入口、同一 owner/CR3/SeDebug 要求）。

### 2.3 `yghv_ctl_op_etw`（5170-5238）输入门槛与输出

函数签名 `static NTSTATUS yghv_ctl_op_etw(yghv_ctl_req_t *r)`；局部 `buf=r->buf`、`in`、`o=(UINT64*)buf`、`info=0`、`status=STATUS_SUCCESS`。

1. `if (r->in_len < sizeof(in)) return STATUS_BUFFER_TOO_SMALL;`（5177）：`sizeof(yghv_ioctl_3req_t)=24`。
2. `if (r->out_len < 8*sizeof(UINT64)) return STATUS_BUFFER_TOO_SMALL;`（5178）：**所有 op 都要求 out_len>=64**，包括只写 24B 的 QUERY、只写 32B 的 STATS。两处早退都不进入 switch、不调用 ETW、不改任何计数器；`r->info` 保持 dispatch 初始化的 0。
3. `RtlCopyMemory(&in,buf,sizeof(in))`（5180）；只使用 `in.op`，`in._pad/in.a/in.b` 对所有 ETW op 均忽略。
4. switch (`in.op`)：见下表；任何已知 op 分支都不改 `status`（保持 `STATUS_SUCCESS`），仅设置 `info`。
5. `default`（5231-5233）：`status=STATUS_INVALID_PARAMETER`，`info` 保持 0，无任何 ETW 调用/副作用。
6. `r->info=info; return status;`（5236-5237）。输出缓冲共享，写入在 copy-in 之后。

| in.op（值） | 实际调用 | 写出的 qword（`o[i]` = `UINT64`） | `info` | 返回 NTSTATUS | 备注 |
|---:|---|---|---:|---|---|
| QUERY (0) | `flags=0; reason=yghv_etw_query(&flags);`（5185）；`o[2]=yghv_etw_last_status()`（5191） | `o[0]=flags`、`o[1]=(UINT64)reason`、`o[2]=last_status`（仅 3 个 qword = 24B） | 24 | `STATUS_SUCCESS`（即使 reason!=0） | 输出在 query 之后读取 last_status；若 query 因分配失败未更新 status，o[2] 保留此前共享值；`flags` 局部初值 0，query 失败不改它。 |
| CLEAR (1) | `reason=yghv_etw_apply(0,&st)`（5198） | `o[0]=st.flags_before, o[1]=st.flags_after, o[2]=st.changed, o[3]=(UINT64)reason, o[4]=st.queries, o[5]=st.updates, o[6]=st.restores, o[7]=st.entry_va`（5200-5206） | 64 | `STATUS_SUCCESS`（即使 reason!=0） | 注意线上第 4 个 qword `o[3]` 用函数返回值 reason；顺序是 queries→updates→restores→entry_va；`info=64`。 |
| RESTORE (2) | `reason=yghv_etw_apply(1,&st)`（5198） | 同上 8 qword（5200-5206） | 64 | `STATUS_SUCCESS`（即使 reason!=0） | 同上。 |
| STATS (3) | `yghv_etw_stats(&u,&q,&rs,&last)`（5226） | `o[0]=updates, o[1]=queries, o[2]=restores, o[3]=last_reason`（5227，仅 4 qword=32B） | 32 | `STATUS_SUCCESS` | 只读计数器；注意顺序 updates 在前。 |
| 其它（default） | 无 | 无写出 | 0 | `STATUS_INVALID_PARAMETER` | dispatch 失败路径最终 info=0；不调用 ETW、不改计数器。 |

要点：`o` 指向共享 SystemBuffer；`r->info` 仅 0/24/32/64 字节之一。即使 `out_len>=64`，QUERY/STATS 也只返回 24/32 字节有效输出（客户端不得读取 info 之外的 qword 作为响应）。错误 path（BUFFER_TOO_SMALL/INVALID_PARAMETER）在 dispatch 5742-5745 被置 `info=0` 且不复制有效回复。总结：**IOCTL QUERY=3 qword；IOCTL CLEAR/RESTORE=8 qword；IOCTL STATS=4 qword；所有 ETW op 最小请求 24B、最小输出缓冲 64B。**

### 2.4 metadata 现状（只读核对）

`command_metadata.json:3409-3481`：family `ETW`、macro `IOCTL_YGHV_ETW`、code 0x83C、ctl_code 0x594720F0、handler `yghv_ctl_op_etw`、handler_line 5170、dispatch_line 5701、selector `switch_op`、context `PASSIVE_IOCTL`、auth `AUTH_IOCTL`（统一）；ops：0 QUERY branch_line 5183（read-only）、1 CLEAR 5195（mutating）、2 RESTORE branch_line 5195/selector_line 5196（mutating）、3 STATS 5224（read-only）、default 5231（no-op）。registry ETW_QUERY/ETW_APPLY 记录在 3639-3665（handler_line 112、dispatch_line/evidence 122、132；context REGCHAN_POST；auth REGISTRY_KEY_WRITE_ACL）。**这些绝对行号是门禁锚点，适配器改写后必须同步更新锚点，但数值/枚举/映射不得变。**

## 3. 现状：registry 适配器（yghv_regchan.h / yghv_regchan.c）

### 3.1 wire 协议与回复长度

- key：`L"\\Registry\\Machine\\Software\\YuanGuardHV"`（`yghv_regchan.h:71`），请求值名 `L"cmd"`、回复值名 `L"rsp"`（72-73）；magic `0x59474331`（'YGC1'，76）。
- `YGHV_REGCHAN_REQ`（79-86）：`uint32_t magic; uint32_t op; uint64_t arg0,arg1,arg2,arg3;` = **40 字节**，无指针。
- `YGHV_REGCHAN_RSP`（88-92）：`uint32_t magic; uint32_t reason; uint64_t out[6];` = **56 字节**，无指针。每次回复固定写完整 56B（`ZwSetValueKey(..., REG_BINARY, &rsp, sizeof(rsp))`，`yghv_regchan.c:96-101`），不是按 op 变长；未用 `out` 槽为 0。
- cmd 枚举（`yghv_regchan.h:94-101`）：PING=0、**ETW_QUERY=1**、**ETW_APPLY=2**、HIDE_PAGE=3、UNHIDE=4、APC_RUN=5。响应顶层 reason 枚举（103-113）：OK=0、NOT_STARTED=1、BAD_MAGIC=2、BAD_SIZE=3、BAD_OP=4、IRQL=5、**CALL_FAILED=6**、NO_REPLY=7、REENTRANT=8。
- 启动：`yghv_regchan_start(driver)` 创建 volatile key（342-352），`CmRegisterCallbackEx(yghv_rc_callback, altitude L"429628", driver, ...)`（354-360）；`yghv_regchan_stop` 注销回调（368-375）；key 不删（header 132）。

### 3.2 回调/分发前置校验与上下文、鉴权

`yghv_rc_callback`（196-326）只在 `RegNtPostSetValueKey`（211-212）处理；随后：
1. `post`/`pre`/`ValueName`/`ValueName->Buffer` 非空；`ValueName->Length == sizeof(YGHV_REGCHAN_REQ)-sizeof(WCHAR)`（=40-2=38，235-237）；`RtlCompareUnicodeString(pre->ValueName,&want( L"cmd" ),TRUE)==0`（239-244）。否则静默返回 `STATUS_SUCCESS`。
2. 每 CPU 重入深度计数（246-252）：`depth>1` → `g_rc_reenters++`，直接返回成功（不写回复、不分发）。
3. `!NT_SUCCESS(post->Status)`（原 registry set 本身失败）→ `g_rc_rejects++`，返回成功（256-260）。
4. `pre->Data==NULL || pre->DataSize!=sizeof(req)(40) || pre->Type!=REG_BINARY` → 只有看起来“像我们的”（DataSize>=4 且前 4 字节 magic==MAGIC）才 `g_rc_rejects++`，返回成功（265-285）。
5. `__try` 复制 40B 到 `req`；异常/`req.magic!=MAGIC` → 返回成功，不增 requests（287-297）。
6. `g_rc_requests++`（299）。`KeAreAllApcsDisabled()` → 设局部 rsp.magic/reason=REGCHAN_IRQL(5)、`g_rc_rejects++`、写 `g_rc_last_reason=5`，返回成功；**注意此路径没有调用 `yghv_rc_write_response`，不产生回复**（307-315）。
7. `g_rc_handled++`；`(void)yghv_rc_dispatch(&req,&rsp)`；`g_rc_last_reason=rsp.reason`；若 `yghv_rc_write_response(&rsp)` 成功 `g_rc_replies++`；返回 `STATUS_SUCCESS`（317-325）。dispatch 返回值被忽略。

`yghv_rc_dispatch`（112-184）：入口先 `rsp->magic=MAGIC; rsp->reason=REGCHAN_OK;`（113-114）；rsp 在回调 263 行已 `RtlZeroMemory`，故未写 `out` 槽为 0。ETW 两条 arm 之外，默认 `rsp->reason=REGCHAN_BAD_OP(4)`、`g_rc_rejects++`、返回 `STATUS_INVALID_PARAMETER`（179-182）——回调仍会把它写进 rsp。**ETW 两 arm 本身没有额外参数校验。**

**鉴权现状**：`yghv_regchan.h`/`.c` 头部注释明言该通道不是授权边界（`yghv_regchan.c:20-23`）；除上述格式/重入/IRQL 检查外，没有 owner/CR3/SeDebug、没有 per-op 权限区分；能写该键 `cmd` 的主体即可发起 QUERY 或 APPLY。`yghv_regchan_start` 的 `ZwCreateKey` 未传显式安全描述符（342-352），实际 DACL/可写主体未在代码中给出（列入 §9 未证实）。metadata 亦标 `auth=REGISTRY_KEY_WRITE_ACL`。

### 3.3 `YGHV_RC_ETW_QUERY`（op=1，122-130）

- 代码：`uint64_t flags=0; int reason=yghv_etw_query(&flags); rsp->out[0]=flags; rsp->out[1]=(uint64_t)reason; rsp->reason=(reason==YGHV_ETW_OK)?YGHV_REGCHAN_OK:YGHV_REGCHAN_CALL_FAILED; return STATUS_SUCCESS;`。
- 参数：`arg0..arg3` 全部忽略。
- 输出：`out[0]=flags`（初值 0，仅 query 成功/NO_SESSION 时写出 0；失败保持 0），`out[1]=raw reason (0..8)`，`out[2..5]=0`；`rsp.magic=MAGIC`，`rsp.reason` 映射 OK(0)↔CALL_FAILED(6)。**线上只有 2 个有意义的 qword；没有 last_status 槽**（与 IOCTL o[2] 的差异是结构性的，不得借 service 补齐）。
- 任何 fact feature reason 非 0 → 顶层 `rsp.reason=6`，但 `out[1]` 仍保留原始 reason；dispatcher 返回 `STATUS_SUCCESS`，回调照常写 rsp。

### 3.4 `YGHV_RC_ETW_APPLY`（op=2，132-144）

- 代码：`yghv_etw_state_t state; int reason=yghv_etw_apply((int)req->arg0,&state); rsp->out[0]=state.flags_before; out[1]=state.flags_after; out[2]=state.changed; out[3]=(uint64_t)reason; out[4]=state.queries; out[5]=state.updates; rsp->reason=(reason==YGHV_ETW_OK)?OK:CALL_FAILED; return STATUS_SUCCESS;`。
- 参数：**`mode` 取 `(int)req->arg0` 直接传入**；`arg1..arg3` 忽略；无 {0,1} 范围检查，无符号/上限检查。uint64→int 在目标工具链（MSVC/clang-cl x64）按低 32 位截断：低 32 位为 0 → clear；低 32 位非 0（含 2、0xFFFFFFFF 等）→ restore。`arg0=0x0000000100000000` 这类高位非零/低位零的值会走 clear（语言/编译器推断，见 §9）。
- 输出：`out[0]=flags_before, out[1]=flags_after, out[2]=changed, out[3]=raw reason, out[4]=queries, out[5]=updates`（**6 qword 全部使用**）；`out` 只有 6 个槽，**restores 与 entry_va 没有输出位置**。`rsp.reason` 同样 OK/CALL_FAILED 映射。
- `state` 为局部未初始化变量，但 `yghv_etw_apply` 在 state 非空时入口即清零，故所有路径回填确定（与 §1.3 一致）；registry 仅投影前 6 个字段。

### 3.5 两条 ETW registry arm 的返回与错误语义

| 情况 | dispatcher 返回（被回调忽略） | rsp.reason | out 里保留的原始信息 |
|---|---:|---:|---|
| `yghv_etw_query/apply` 返回 0 | SUCCESS | 0 (REGCHAN_OK) | out[1] 或 out[3] = 0 |
| 返回 1..8（IRQL/NO_ENTRY/NO_SESSION/QUERY_FAIL/UPDATE_FAIL/VERIFY_FAIL/NO_BASELINE/BAD_ARG） | SUCCESS | 6 (CALL_FAILED) | query: out[1]=原值；apply: out[3]=原值；flags/state 投影按 §1 回填规则 |
| 未知 op（非 1/2 的其它 cmd 或 ETW 未定义） | INVALID_PARAMETER（被忽略） | 4 (REGCHAN_BAD_OP)，rejects++ | out 全 0 |
| 格式/magic/size/type/重入/post 失败 | 回调提前返回 SUCCESS | —（不写 rsp） | — |
| 回调 IRQL 拒绝 | 回调提前返回 SUCCESS | —（不写 rsp） | — |

## 4. 两通道现状差异总表（typed service 必须兼容的既有差异）

| 维度 | IOCTL（`IOCTL_YGHV_ETW`） | registry（cmd `ETW_QUERY`/`ETW_APPLY`） |
|---|---|---|
| 入口/上下文 | device dispatch；auth 后；PASSIVE IOCTL；`yghv_control_ioctl_authorized`（owner/CR3/SeDebug） | POST 回调 → dispatcher；键写权限，无 per-op auth；回调先查 `KeAreAllApcsDisabled()` |
| 请求格式 | `yghv_ioctl_3req_t` 24B，`in.op` + 忽略的 pad/a/b；`in_len>=24 && out_len>=64` | `YGHV_REGCHAN_REQ` 40B，magic/op/arg0..3（callbacks 验 size/type/magic/name）；`ETW_APPLY` 用 arg0 作 int mode，query 忽略全部 args |
| 操作分段 | QUERY/CLEAR/RESTORE/STATS 四个独立 op | ETW_QUERY 对应查询；ETW_APPLY 用 mode 合并 clear(0)/restore(非0)；**无 stats 命令** |
| QUERY 输出 | 3 qword `flags, reason, last_status`，info=24 | 2 个有意义 qword `flags, reason`（`out[2..5]=0`），rsp 固定 56B；无 last_status |
| APPLY 输出 | 8 qword `flags_before, flags_after, changed, reason, queries, updates, restores, entry_va`，info=64 | 6 qword `flags_before, flags_after, changed, reason, queries, updates`；无 restores/entry_va |
| STATS 输出 | 4 qword `updates, queries, restores, last_reason`，info=32 | 无 |
| feature reason 非 0 时的顶层状态 | 仍 `STATUS_SUCCESS`；原因在 qword 中 | dispatcher 返回 SUCCESS（回调忽略）；`rsp.reason=REGCHAN_CALL_FAILED(6)`，原始 reason 在该 arm 的 qword |
| 非法 op | `STATUS_INVALID_PARAMETER`，info=0，无副作用 | `rsp.reason=BAD_OP(4)`、rejects++、dispatcher INVALID_PARAMETER，回调仍写 rsp |
| mode 参数 | 只能 0（CLEAR）或 1（RESTORE） | `(int)req->arg0` 直传，0/非 0 语义；不校验 |
| 最小缓冲/长度 | 输入 24、输出缓冲 64（所有 op）；info=24/64/32 | 请求 40、回复固定 56，全部由回调校验/写入 |
| 共享状态 | 同一组 yghv_etw 全局 baseline/计数/last_* | 同上，两通道交叉可见 |
| 鉴权归属 | **通道层**，不在 ETW 业务 | **通道层（键 ACL）**，不在 ETW 业务 |

## 5. Typed shared service 契约（试点设计）

### 5.1 目标、边界与文件布局

- **目标**：把 ETW 的语义操作收敛为一个 typed service，使 IOCTL/registry 适配器只做参数转换与线上投影；行为、数值、ABI、错误码、长度、布局全部与 §1–§4 相同。
- **非目标**：不改 `yghv_etw.h/.c` 算法/数值/常量/日志；不改 `control_ioctl.h`；不改 `yghv_regchan.h` 的 wire 结构/枚举；不新增 op/channel；不改鉴权；不加锁；不构建/不部署。
- **推荐文件**：
  - 新增 `YuanGuardHV/hv/common/yghv_etw_service.h`：仅纯 C 类型、枚举/宏、一个函数原型；无全局变量。
  - 新增 `YuanGuardHV/hv/features/yghv_etw_service.c`：极薄无状态 facade，只 include `common/yghv_etw_service.h`（并经其拿到 `yghv_etw.h` 的 reason/原型）与调用 `yghv_etw_*`；不直接接触 ZwTraceControl/池/锁/IRP。
  - 修改（未来实现时）仅限：`control_device.c` 的 ETW 段与 include、`yghv_regchan.c` 的 include 与两个 ETW arm；`build.bat` 的 `HV_MODULES` 加一个模块名；`command_metadata.json` 行号锚点。**本轮均未改。**
- **分层核对**：`layer_dep_check.ps1:7-9`：common 是叶，layer 只可 include 自身与 common；service 头放 common、实现放 features、control/features 的适配器 include common 头，均合规，无横向边。
- **构建收集核对（build.bat）**：`build.bat:204` 的单一列表 `HV_MODULES=... features/yghv_etw features/yghv_hide features/yghv_regchan ...`；206 行 `for %%f in (%HV_MODULES%) do call :compile %%f`；`:compile`（309-313）用 `%HV_DIR%%1.c` 编译为 `bin\%~n1.obj`；207 行由同一列表生成 `YGHV_OBJS`，240-245 行统一链接。因此新增实现文件**只需**在 204 行列表加入 `features/yghv_etw_service`；无需改链接清单或其它手工清单。编译参数（89-116）为 clang-cl `/O2 /kernel ... -Werror -Werror=return-type`，新代码必须零告警、仅 C、不用 C++/C99-only 结构。include 路径 86 行同时含 `%HV_DIR%\common` 与 `%HV_DIR%`，所以适配器沿用 `#include "yghv_etw_service.h"` 或 `#include "common/yghv_etw_service.h"` 均可解析。

### 5.2 接口草案（契约，不是已写源码）

```c
/* hv/common/yghv_etw_service.h -- 仅整数类型，无指针字段，非线格式 */
#ifndef YGHV_ETW_SERVICE_H
#define YGHV_ETW_SERVICE_H
#include <stdint.h>
#include "yghv_etw.h"   /* yghv_etw_reason_t / engine API；同目录 common */

typedef enum _YGHV_ETW_SVC_OP {
    YGHV_ETW_SVC_OP_QUERY = 0,  /* read flags + raw status */
    YGHV_ETW_SVC_OP_APPLY = 1,  /* mode 0 clear / non-zero restore */
    YGHV_ETW_SVC_OP_STATS = 2   /* counters only */
} yghv_etw_svc_op_t;

typedef struct _YGHV_ETW_SVC_REQ {
    uint32_t op;    /* yghv_etw_svc_op_t (internal, not wire) */
    int32_t  mode;  /* APPLY only; same int semantics as yghv_etw_apply */
} yghv_etw_svc_req_t;

typedef struct _YGHV_ETW_SVC_RSP {
    int32_t  reason;       /* valid result: yghv_etw_reason_t 0..8 */
    uint32_t reserved;     /* always 0 */
    uint64_t flags;        /* QUERY */
    uint64_t last_status;  /* QUERY: raw status after query */
    uint64_t flags_before; /* APPLY */
    uint64_t flags_after;  /* APPLY */
    uint64_t changed;      /* APPLY */
    uint64_t queries;      /* APPLY / STATS */
    uint64_t updates;      /* APPLY / STATS */
    uint64_t restores;     /* APPLY / STATS */
    uint64_t entry_va;     /* APPLY */
    uint64_t last_reason;  /* STATS */
} yghv_etw_svc_rsp_t;

/* Internal-only fault for malformed service request (bad pointer/op).
 * NEVER serialized to any channel; adapters fail closed if they see it. */
#define YGHV_ETW_SVC_BAD_REQ ((int)-1)

/* req/rsp non-NULL for valid calls. Returns reason (== rsp->reason) or BAD_REQ. */
int yghv_etw_svc_exec(const yghv_etw_svc_req_t *req, yghv_etw_svc_rsp_t *rsp);
#endif /* YGHV_ETW_SERVICE_H */
```

约束：纯 C（无 C++）；`yghv_etw_service.c` 内声明置于块首，用 `RtlZeroMemory`/`RtlCopyMemory` 与 `uint32_t/int32_t/uint64_t`；不使用 C99 指定初始化器、VLA、复合字面量、C++ 引用/重载/模板；不新增面向用户的字符串/日志格式。结构体布局是内核内部约定，**不是**线上布局；线上只认 §2/§3 的现有 struct/qword。

### 5.3 service 语义（填充规则）

`yghv_etw_svc_exec`：
1. 若 `rsp==NULL` → 返回 `YGHV_ETW_SVC_BAD_REQ`（无处写，不改任何状态）。
2. `RtlZeroMemory(rsp,sizeof(*rsp))`；若 `req==NULL` 或 `req->op` 不是三个枚举之一 → 返回 `YGHV_ETW_SVC_BAD_REQ`（rsp 保持全 0，不调用引擎，不写 -1 进 reason）。
3. 按 `req->op`：

| service op | 调用 | rsp 字段填充 | 返回 |
|---|---|---|---|
| `QUERY` | `flags=0; reason=yghv_etw_query(&flags); last=yghv_etw_last_status();` | `rsp.reason=(int32_t)reason; rsp.flags=flags; rsp.last_status=last`；其余保持 0 | `reason` |
| `APPLY` | `yghv_etw_state_t st; RtlZeroMemory(&st,sizeof(st)); reason=yghv_etw_apply((int)req->mode,&st);` | `rsp.reason=(int32_t)reason; rsp.flags_before=st.flags_before; rsp.flags_after=st.flags_after; rsp.changed=st.changed; rsp.queries=st.queries; rsp.updates=st.updates; rsp.restores=st.restores; rsp.entry_va=st.entry_va`；`flags/last_status/last_reason` 保持 0 | `reason` |
| `STATS` | `uint64_t u=0,q=0,rs=0,last=0; yghv_etw_stats(&u,&q,&rs,&last);` | `rsp.reason=YGHV_ETW_OK; rsp.updates=u; rsp.queries=q; rsp.restores=rs; rsp.last_reason=last`；其余 0 | `YGHV_ETW_OK` |

说明：QUERY 读取 `last_status` 必须在 `yghv_etw_query` 返回之后（与 IOCTL handler 5185→5191 相同）；APPLY 的 `mode` 原样转 `int` 交给 `yghv_etw_apply`，service 不把非法 mode 转成错误；`state` 预清零只是为了消除 BAD_ARG/异常路径上的未初始化读，正常路径引擎内部本就会清零，线上无差异。service 不单独做 IRQL/init 检查，完全由引擎决定 reason（保持原顺序与计数副作用）。service 自身无 static/global 变量、无分配、无锁、无临界区、无日志。

### 5.4 适配器与 service 的职责边界

| 层 | 负责 | 不负责 |
|---|---|---|
| IOCTL 适配器 `yghv_ctl_op_etw` | 保留 `in_len<24`/`out_len<64` 检查、copy-in、按 `in.op` 选择 service op/mode（CLEAR→APPLY mode 0；RESTORE→APPLY mode 1；QUERY/STATS→对应）、检查内部 BAD_REQ 并 fail-closed、按 §2 表投影 qword/info、保留 default INVALID_PARAMETER；保持 include/wire/返回 NTSTATUS | 不直接调用任何 `yghv_etw_*`；不读/写 engine 全局；不增/减计数器；不做鉴权/IRQL 判断；不计算 flags/reason |
| registry 适配器 `yghv_rc_dispatch` 的 ETW arms | 保留回调全局校验/深度/IRQL 不变；按 cmd 构造 QUERY 或 APPLY（`mode=(int32_t)(int)req->arg0`）、只投影该通道暴露的字段（QUERY 2 qword、APPLY 6 qword）、保留 `rsp.reason` OK/CALL_FAILED 映射与 `STATUS_SUCCESS`；未知 cmd default 留在 dispatcher | 不直接调用任何 `yghv_etw_*`；不向 registry 补齐 last_status/restores/entry_va/stats；不改变 rsp 56B 固定长度或 magic；不做鉴权/不新增参数范围校验；不增/减计数器 |
| Typed service `yghv_etw_svc_exec` | 语义 op→引擎调用、mode 原样传递、按 §5.3 填 typed rsp、内部 BAD_REQ 防护 | 不解析 wire、不检查 in_len/out_len/magic、不做鉴权、不做 NTSTATUS↔reason 映射、不分配/持久化/加锁/清理、不读控制寄存器/设备 |
| 引擎 `yghv_etw.h/.c`（不变） | 唯一算法/状态所有者：ZwTraceControl 解析与调用、池分配/释放、IRQL 闸门、baseline/计数器/last_status/last_reason、reason 数值、验证逻辑 | 不感知通道、不处理 qword 布局/长度、不处理 registry reason 映射 |

### 5.5 迁移映射（wire → typed req → wire）

| 通道/输入 | `req.op` | `req.mode` | 输出投影（与现状逐项相同） |
|---|---:|---:|---|
| IOCTL `QUERY(0)` | `QUERY` | 0（忽略） | `o[0]=rsp.flags; o[1]=(UINT64)(uint32_t)rsp.reason; o[2]=rsp.last_status; info=24; status=STATUS_SUCCESS` |
| IOCTL `CLEAR(1)` | `APPLY` | 0 | `o[0]=flags_before;o[1]=flags_after;o[2]=changed;o[3]=(UINT64)(uint32_t)rsp.reason;o[4]=queries;o[5]=updates;o[6]=restores;o[7]=entry_va; info=64; status=SUCCESS` |
| IOCTL `RESTORE(2)` | `APPLY` | 1 | 同 CLEAR 的 8 qword 投影（区别只在 mode=1 由引擎处理） |
| IOCTL `STATS(3)` | `STATS` | 0（忽略） | `o[0]=rsp.updates;o[1]=rsp.queries;o[2]=rsp.restores;o[3]=rsp.last_reason; info=32; status=SUCCESS` |
| IOCTL 其它 op | 不调用 service（default） | — | `STATUS_INVALID_PARAMETER`, `info=0`（dispatch 失败清 info） |
| registry `ETW_QUERY(1)` | `QUERY` | 0（忽略） | `out[0]=rsp.flags; out[1]=(uint64_t)(uint32_t)rsp.reason; out[2..5]=0（zeroed）; rsp.reason = (rsp.reason==YGHV_ETW_OK)?REGCHAN_OK:REGCHAN_CALL_FAILED; dispatcher return SUCCESS` |
| registry `ETW_APPLY(2)` | `APPLY` | `(int32_t)(int)req->arg0`（原样直传，含高位截断） | `out[0]=flags_before;out[1]=flags_after;out[2]=changed;out[3]=(uint64_t)(uint32_t)rsp.reason;out[4]=queries;out[5]=updates; rsp.reason 同上映射; dispatcher return SUCCESS`；`arg1..arg3` 忽略 |
| registry 其它 cmd | 不调用 service（dispatcher default） | — | `rsp.reason=REGCHAN_BAD_OP; g_rc_rejects++; return STATUS_INVALID_PARAMETER`（回调仍写 rsp） |

两个适配器在投影前都必须处理 service 内部错误：`rc==YGHV_ETW_SVC_BAD_REQ`（或 rsp.reason<0）时，不得把负数写入 qword/rsp.reason，不得继续投影；IOCTL 返回 `STATUS_INVALID_PARAMETER`（info 保持 0、不写有效回复）；registry 按 `BAD_OP` 拒绝（`rsp.reason=YGHV_REGCHAN_BAD_OP`、`g_rc_rejects++`、dispatcher 返回 `STATUS_INVALID_PARAMETER`，沿用既有 default 的形状）。该路径只可能由适配器编码错误产生，正常 wire 输入不可达；离线模型必须注入验证。

### 5.6 mode 参数现状（特别确认）

- 语义源：`yghv_etw_apply(int mode, ...)` 的 `if (mode == 0) clear else restore`（439/453/475/482）。
- IOCTL：adapter 按 op 固定传 `0`（CLEAR）/`1`（RESTORE）；线上没有独立 mode 字段，不得为 IOCTL 新增。
- registry：`mode = (int)req->arg0` **逐字保持**；不要把参数类型改成无符号、不要先校验范围、不要把 2 等非零值拒绝、不要用 `arg0==1` 判 restore。typed `req.mode` 为 `int32_t`，由 adapter 以 `(int32_t)(int)req->arg0` 填入，service 再 `(int)req->mode` 交给引擎，等价的 32 位截断语义不变。
- 边界例（模型必须覆盖）：arg0=0→clear；arg0=1→restore；arg0=2→restore；arg0=0xFFFFFFFF→restore；arg0=0x00000001_00000000→低32位0→clear（按目标编译器截断推断，见 §9）。

### 5.7 等价的备选实现（不推荐但允许）

若 captain 不愿新增 TU/build 列表项，可把 §5.2 的类型放 `hv/common/yghv_etw_service.h`、函数体直接追加到 `hv/features/yghv_etw.c`（或直接声明在 `yghv_etw.h`）；这样 `build.bat` 不用改，但仍应保持 typed facade 与引擎同一文件内分层、不是两套状态。代价：`yghv_etw.c` 职责混合、文件更长；无论哪种，适配器只做转换、元数据锚点需同步的结论相同。本轮任务不实施任一方案。

## 6. 不变量清单（实现/测试逐条勾）

| ID | 不变量（必须成立） | 依据 |
|---|---|---|
| INV-01 | `IOCTL_YGHV_ETW` 控制码/函数号/方法/访问位不变：0x83C、0x594720F0、METHOD_BUFFERED、FILE_ANY_ACCESS；`IOCTL_YGHV_*` 分发 case 不变 | control_ioctl.h:1506-1507；control_device.c:5701-5704；metadata 3409-3481 |
| INV-02 | IOCTL 请求 24B（op,pad,a,b），ETW 全部忽略 pad/a/b；统一门槛 `in_len>=24` 且 `out_len>=64`；不足返回 BUFFER_TOO_SMALL 且无 ETW 副作用 | control_device.c:5171-5180 |
| INV-03 | IOCTL QUERY：恰 3 qword `flags, reason, last_status`，info=24，transport SUCCESS；last_status 在 query 后读取 | 5183-5193 |
| INV-04 | IOCTL CLEAR/RESTORE：恰 8 qword 顺序 `flags_before, flags_after, changed, reason, queries, updates, restores, entry_va`，info=64，transport SUCCESS（reason 非 0 亦同）；o[3] 是 apply 返回 reason | 5195-5207 |
| INV-05 | IOCTL STATS：恰 4 qword 顺序 `updates, queries, restores, last_reason`，info=32，transport SUCCESS | 5224-5229 |
| INV-06 | IOCTL 其它 op：`STATUS_INVALID_PARAMETER`、info=0、不调用 ETW/不改状态/不写有效回复；buffer 检查先于 op switch | 5177-5180、5231-5233、dispatch 5742-5745 |
| INV-07 | registry 协议结构常量不变：key/val 名、magic 0x59474331、REQ 40B、RSP 56B、out[6]；回调 size/type/name/magic/深度/IRQL 检查不改；rsp 每次完整写 56B | yghv_regchan.h:71-113；yghv_regchan.c:79-105、231-325 |
| INV-08 | registry ETW_QUERY：`out[0]=flags,out[1]=raw reason,out[2..5]=0`；无 last_status | yghv_regchan.c:122-130 |
| INV-09 | registry ETW_APPLY：6 qword `flags_before,flags_after,changed,raw reason,queries,updates`；无 restores/entry_va；`arg1..3` 忽略 | 132-144 |
| INV-10 | registry 顶层 `rsp.reason`：引擎返回 0→REGCHAN_OK(0)，任何非 0→REGCHAN_CALL_FAILED(6)；dispatcher 对 ETW 两 arm 返回 STATUS_SUCCESS（回调仍写回复）；原始 reason 留在 qword | 122-144、317-325 |
| INV-11 | registry 未知 cmd 语义不变：BAD_OP(4)、rejects++、dispatcher INVALID_PARAMETER；ETW 两 arm 不新增参数校验 | 179-182 |
| INV-12 | `mode` 语义与传递不变：IOCTL CLEAR→0、RESTORE→1；registry `(int)req->arg0` 直传；0=clear，任意非 0=restore；不新增范围检查/枚举限制 | yghv_etw.c:439-459；control_device.c:5198；yghv_regchan.c:134 |
| INV-13 | `yghv_etw_reason_t` 名称/数值 0..8 与触发条件不变；不新增/重排线上 reason；service 内部 BAD_REQ(-1) 绝不写线上 | yghv_etw.h:63-73；yghv_etw.c 全表 §1.2 |
| INV-14 | 引擎入口顺序不变：NULL 参数/`KeAreAllApcsDisabled()`/init/分配/control 调用/释放；query 只在真正调用 control 后 queries++ 并写 last_status；update 同理 updates++/last_status | yghv_etw.c:345-413、415-432 |
| INV-15 | baseline 规则不变：仅 `mode==0` 且 `!have_baseline` 时在写之前保存完整 before 并置位；失败也保留；后续不覆盖；restore 不清 baseline、可重复；mode!=0 且无 baseline → NO_BASELINE(7)，此前基线 query 的 queries++/last_status 保留 | 449-458、481-487 |
| INV-16 | verify 只检查 SYSTEMCALL 位 0x10：clear 要求 0；restore 要求等于 baseline 位；不改写其他位；`changed` 始终是完整 xor 读数；success/verify fail 不回退已写入的 flag（没有自动 undo） | 471-490 |
| INV-17 | 计数器/状态点不变：queries 在 query control 调用后 +1；updates 在 update control 调用后 +1；restores 在 restore 的第二次 query 成功后、verify 判断前 +1；`changed_total` 只在最终 OK 时加 changed 且不出现在任何输出；state 在 VERIFY_FAIL 时已带 flags 读数，其余早失败为 0；`last_reason` 只在 apply 非 BAD_ARG 路径更新；`last_status` 只在 control 调用后更新且零扩展 | yghv_etw.c:357-387、393-413、471-513 |
| INV-18 | 两通道共享同一 ETW 全局状态（baseline/计数/last_status/last_reason/entry_va），不按通道隔离、不另建计数器；跨通道副作用（如 registry QUERY 的 last_status 被 IOCTL QUERY 看到）保持 | yghv_etw.c:238-247；两 adapter 调用同 API |
| INV-19 | 内存/IRQL/生命周期不变：每次 query/update 4096B NonPagedPool 'wteY'，全路径释放；service 不新增分配/全局/资源/锁/回调；init 惰性、无独立启动/卸载 hook；registry stop/start 不清 ETW baseline/counters（现状） | yghv_etw.c:256-276、357-385、399-409；main.c:6034-6049、4548-4563 |
| INV-20 | 鉴权边界不变：IOCTL 统一 `yghv_control_ioctl_authorized`（owner/CR3/SeDebug）在 handler 前；registry 仅键 ACL/格式检查，无额外 auth；service 本身不做鉴权，不得成为绕过或新增信任入口 | control_device.c:725-749、5392-5396；yghv_regchan.c:20-23、231-315 |
| INV-21 | 构建：新 TU 若要存在，`HV_MODULES` 是唯一源清单（build.bat:204，循环 206-207 与链接 240-245 同源）；不得漏项造成 LNK2019；新文件零告警（-Werror）、纯 C、不引入 C++/C99-only | build.bat:86-116、204-207、240-245、309-313 |
| INV-22 | 元数据：guard 所需的 ETW/registry ETW 记录数值（op 值、code/ctl、handler/enum 名、mutability、context、auth）不可变；只按最终源码更新行号锚点，并重跑 metadata unittest + arch04 gate | command_metadata.json:3409-3481、3639-3665 |

## 7. 迁移步骤与回退点（下一实现任务用；本轮不执行）

### 7.1 建议步骤（按适配器逐个切换）

1. **R0 基线快照**：记录/备份 `yghv_etw.h/.c`、`control_device.c`、`yghv_regchan.c`、`build.bat`、`command_metadata.json`（可用 `work/arch04m5p2/backup/`；本报告 §0.1 已记录当前哈希），只读确认当前门禁通过。
2. **R1 加 service（不接线）**：新增 `yghv_etw_service.h/.c`；在 `build.bat:204` 的 `HV_MODULES` 加 `features/yghv_etw_service`；两适配器暂不动；跑离线模型与源码门禁，预期行为完全不变（无调用者）。
3. **R2 切 IOCTL**：修改 `yghv_ctl_op_etw` 的四个已知 arm 为 service 调用 + §5.5 投影；检查 include（`yghv_etw.h`→`yghv_etw_service.h` 或同时保留无妨）；同步 `command_metadata.json` 中 ETW handler/op/dispatch（及后续块）行号锚点；跑离线模型 + metadata unittest + `arch04_metadata_check.ps1` + `run_source_checks.ps1` 全过；registry 仍走旧直调。
4. **R3 切 registry**：修改 `yghv_regchan.c` 的 include 与 ETW_QUERY/ETW_APPLY 两 arm；同步 metadata 的 registry dispatch_line/evidence 等锚点；再跑全套离线/源码门禁。
5. **验收关闭**：确认无适配器残留直接 `yghv_etw_*` 调用（grep 仅 service 与引擎自身）；确认 diff 未碰 `yghv_etw.c` 逻辑与线上 struct 定义；由独立复审/后续任务决定是否进入构建/实机（本次目标明确不做）。

### 7.2 回退点

- **RB-1（R1 后）**：删除新 TU 并移除 `HV_MODULES` 的 `features/yghv_etw_service`；系统回到原始源码/镜像。
- **RB-2（R2 后）**：只恢复 `control_device.c` 的 `yghv_ctl_op_etw`（及 include）到 R0 副本，并把 `command_metadata.json` 恢复到 R0 副本；保留 R1 的 service 文件/构建项（无人调用、行为不变）或一并按 RB-1 删除；registry 从未改变。
- **RB-3（R3 后）**：只恢复 `yghv_regchan.c` 的 include/两 arm 到 R0 副本并恢复 metadata；IOCTL 可保持 R2 或按 RB-2 回退。
- **RB-4（全回退）**：RB-2 + RB-3 + RB-1；线上 ABI/数值从未改，无需客户端回退或数据迁移；引擎全局状态本就是运行时内存态，重载驱动即消失（与现状一致）。
- 注意：源码恢复后必须同步恢复/重算 metadata 行号锚点（否则 arch04 gate 会按新行号报 FAIL）；回退不涉及部署/签名/设备操作。

## 8. 验证策略（离线/源码门禁；本环境不构建不实机）

### 8.1 源码门禁（下一实现任务执行；本轮未执行）

1. **元数据门禁**：同步锚点后跑 `python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py` 与 `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1`（phase-1 基线为 36 tests OK、gate 55 PASS/0 FAIL 含 50 自测；本轮不复跑、数字以实测为准）。必须保持 `handler_line/dispatch_line/branch_line/selector_line/evidence` 与实际行一致。
2. **全套源码检查**：`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath <工作日志路径>`；核对以下相关检查不因新文件/新 include/适配器改写失败：`layer_dep_check.ps1`（common 叶/无横向依赖）、`tu_export_check.ps1`（新外部函数在头文件声明）、`ioctl_output_bounds.ps1`（handler 仍先证 out_len 再写 SystemBuffer）、`ioctl_buffer_size.ps1`（client 常数未变）、`ioctl_parity.ps1`/`command_parity.ps1`/`op_table_check.ps1`（IOCTL 数/名字不变）、`passive_api_check.ps1`/`irql_contract_check.ps1`/`island_*`（新调用链不引入 VMEXIT 可达写/分配）、`unload_resource_check.ps1`（service 不新增持久资源/全局）、`eol_check.ps1` 等。任何门禁要求新增豁免/白名单都应视为设计问题，不改门禁口径。
3. **静态 diff 审计**：确认 `yunghv_etw.h/.c`、`control_ioctl.h`、`yghv_regchan.h`、`build.bat` 除 `HV_MODULES` 一项外无改动；grep `yghv_etw_(query|apply|stats|last_status|init)` 仅命中 `features/yghv_etw.c` 与 `features/yghv_etw_service.c`；两个 adapter 无直接调用；`YGHV_ETW_OP_*`/`YGHV_RC_ETW_*`/`YGHV_ETW_OK..BAD_ARG`/`YGHV_REGCHAN_*` 数值未变。

### 8.2 离线等价模型（建议新增 `m5/etw_service_model.py` + unittest；纯整数、不加载驱动）

模型应同时实现：(a) 现状算法——旧 IOCTL/registry adapter 直调引擎 + 引擎状态机；(b) 新路径——typed service + 投影 adapter；(c) 对每个输入/引擎结果比较 `(transport status, info/回复长度, 每个线上 qword, 引擎状态前后)` 完全一致。引擎故障用注入的 fake `g_etw_control`/分配器返回值驱动（成功、NT_SUCCESS 失败状态、NO_SESSION 零缓冲、分配失败、第二次 query 失败、verify 仍置位等）。

**必测状态机/副作用用例（建议编号）**

| 用例 | 场景 | 期望点 |
|---|---|---|
| E-01 | 初始 QUERY 成功，flags=0x2065，st=0 | flags=0x2065, reason=0, queries=1, last_status=0, info=24 |
| E-02 | QUERY control 失败 st=0xC000000D（及其他失败 NTSTATUS） | reason=4, flags 保持调用者初值 0, last_status=0x00000000C000000D（零扩展）, queries+1, transport 仍 SUCCESS |
| E-03 | QUERY 分配失败 | reason=4, flags 不变, queries 不变, last_status 不变 |
| E-04 | QUERY NO_SESSION（control 成功但三字段全 0） | reason=3, flags=0, queries+1, last_status=本次 st（通常0） |
| E-05 | QUERY IRQL / NO_ENTRY | reason=1/2, 无计数/last_status 变化；IOCTL 仍 info=24；registry 顶层 CALL_FAILED、out[2..5]=0 |
| E-06 | CLEAR 成功：before=0x2065，after=0x2055 | 保存 baseline=0x2065；changed=0x10；reason=0；queries=2；updates=1；restores=0；entry_va=共享 VA；last_reason=0；changed_total=0x10 |
| E-07 | CLEAR 后 after 仍含 0x10 | reason=6（VERIFY_FAIL），三个 flags 字段已有真实读数（before=0x2065,after=含0x10,changed），queries=2,updates=1,last_reason=6；changed_total 不累加；baseline 已保存 |
| E-08 | CLEAR 的 update 调用失败 / 分配失败 | 调用失败：updates+1、last_status=失败状态、reason=5、state flags 全 0、queries 已 +1、baseline 已保存；分配失败：updates 不变、last_status 不变、其余同前 |
| E-09 | CLEAR 第二 query 失败（st 失败或 NO_SESSION） | reason=4 或 3，**不是 6**；state flags 全 0；last_status=第二 query 的状态；baseline 已保存；changed_total 未加 |
| E-10 | 未做 CLEAR 直接 RESTORE（无 baseline） | 首 query 成功使 queries+1、last_status 更新；reason=7；state flags 全 0；updates/restores 不变；last_reason=7 |
| E-11 | CLEAR 成功后 RESTORE 成功 | baseline 写入（low32）；after 的 0x10 位等于 baseline 位（0x10）；restores+1；changed = before^after；reason=0；baseline 保持、可再次 RESTORE 再 +1 |
| E-12 | RESTORE 后 0x10 位与 baseline 不符 | reason=6；restores 已 +1；flags 三字段已填真实读数；changed_total 未加 |
| E-13 | RESTORE 中 update 失败 / 第二 query 失败 | reason=5/4(或3)；restores 不增（未到 481）；state flags 对应规则（0） |
| E-14 | 重复 CLEAR：外部在两次间改 flags | 第二次 CLEAR 不覆盖 baseline（have_baseline 已 1）；wanted 基于新 before & ~0x10；其余计数继续累加 |
| E-15 | 非 0x10 位变化的 verify 宽容度 | clear/restore 只判 0x10 位：例如 restore baseline=0x2065，after=0x2075（0x10 仍置位）→ reason=0，但 changed 显示其他位差异；changed_total 累加该 xor；证明未额外收紧 |
| E-16 | 跨通道共享状态序列 | registry QUERY 后 IOCTL QUERY 的 o[2] 等于 registry 查询写入的 last_status；IOCTL CLEAR 建 baseline 后 registry ETW_APPLY(arg0=1) 可恢复；两通道计数互相累加且在双方输出一致 |

**必测投影/边界用例**

- **IOCTL 边界**：in_len=0/23/24/25、out_len=0/63/64/65 的组合（先判 in 再判 out，短即 BUFFER_TOO_SMALL 且引擎零调用）；有效输入但 out_len=63 也拒绝；out_len=64 时 QUERY/STATS 仍只报告 24/32；op=4、0xFFFFFFFF、负数位型均 INVALID_PARAMETER/info=0；验证 QUERY 失败时 o[2] 保留上一条共享 last_status（分配失败不更新）而 o[0] 为 0。
- **registry 边界**：ETW_QUERY 的 out[2..5] 恒 0；ETW_APPLY 的 out[0..5] 与 IOCTL 前 6 个有效字段逐项相同（但全局顺序注意 IOCTL o[4..7] 与 registry out[3..5]）；rsp.magic=0x59474331 且整包 56B；arg1..arg3 任意大值不影响；mode 截断例见 §5.6；未知 cmd 保持 BAD_OP/rejects。
- **内部错误防线**：构造/注入 service 返回 `YGHV_ETW_SVC_BAD_REQ`，断言 IOCTL 不写 qword、返回 INVALID_PARAMETER/info=0；registry 不把 -1 写进 out/rsp.reason，按 BAD_OP fail-closed；正常输入无法触发。
- **模型类型**：这是手写行为镜像，不是编译执行证明；必须同时结合 §8.1 源码门禁与后续独立复审。真实 IRQL/池分配/注册表并发不在离线模型证明范围。

### 8.3 不做的验证（本任务/试点范围）

不构建、不签名、不部署、不加载/卸载驱动、不启停服务、不写注册表、不调用 DeviceIoControl、不重算镜像 hash、不改 artifacts/manifest、不 commit/push。实机对照（若未来需要）应由后续另行授权任务完成，并保留旧镜像/回退副本。

## 9. 未证实项与限制

1. 全部运行时语义来自源码静态阅读；本轮未构建、未运行任何驱动/模型/门禁，实际 NTSTATUS、计数时序、IRQL 行为未在本轮复测。既有注释中的测量值（如 flags=0x2065、0xC000000D 等）仅作为注释/历史背景引用。
2. **registry 键 ACL**：`yghv_regchan_start` 的 `ZwCreateKey` 未显式传安全描述符；实际继承的 DACL、哪些主体可写 `cmd` 无法从已读代码证明；本报告只断言“代码没有 IOCTL 式 owner/CR3/SeDebug 或 per-op 检查，边界依赖键写权限”。
3. **registry 值名校验**：回调要求 `ValueName->Length == sizeof(YGHV_REGCHAN_REQ)-sizeof(WCHAR)`（=38，235-237），随后与 `RtlInitUnicodeString(L"cmd")`（按常规 Length=6）做 `RtlCompareUnicodeString`（239-244）。这两者长度不同，而注释声称已实测可用；本轮未运行 registry 路径，无法判定该长度检查在目标系统上的实际匹配语义。该处为 registry 全局回调既有代码，不属于 ETW arm，本试点契约保持原样、不改不验证其行为。
4. **uint64→int 截断**：`(int)req->arg0` 对高位非零值的低 32 位截断是依据目标编译器（MSVC/clang-cl x64）与 C 实现定义的常规行为推断，未实机验证具体边界值；契约要求“原样传 `(int)req->arg0`”正是为了不改变这一既有语义。
5. **`yghv_etw_init` 阴性缓存**：头文件/实现注释称会记住解析失败，但已读代码没有阴性标志，下次会重试解析（就代码路径而言明确；未实机观察）。
6. 门禁脚本的完整判定细节未逐行读完（只读头部与相关说明）；新 TU/新 include 是否触发某个门禁的额外名单要求，须在实现时实跑 `run_source_checks.ps1` 为准；不得以本报告代替实测结果。
7. 当前工作树在扫描前已有 `build.bat`、`control_ioctl.h`、`control_device.c` 的 `M` 状态；本报告哈希对应这一时点，后续修改/并行工作可能使行号/哈希变化。

## 10. 交付与下一步建议

- 本任务交付物仅本报告：`plans/architecture-improvement/reports/ARCH-04-M5-phase2-ETW-typed-service-design.md`；未改源码/构建/元数据，未 commit。
- 建议下一步（另行任务）：按 §5.2/§5.5 实现 R1（service 文件 + `build.bat` 单行 `HV_MODULES` 项），随后按 §7.1 先 IOCTL 后 registry 切换；每步按 §8 执行离线模型与源码门禁并同步 metadata 锚点。`ARCH-04` 在本任务不发生状态变更；运行时落地/实机证据仍需独立授权与复审。
