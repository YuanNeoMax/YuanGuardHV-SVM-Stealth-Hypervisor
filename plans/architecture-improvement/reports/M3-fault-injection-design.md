# M3 受控失败注入设计规格（DEF-05 / H2 / H3）

- 日期：2026-12-20（本地）
- 角色：fi-designer（design-only；本文件是**设计规格**，未改源码、未构建、未部署、未执行 `sc start/stop`）
- 基线（只读实测）：HEAD `6c022807e06370382afa469e0258fab1cf0e67f6`；`YuanGuardHV/bin/yuanguard_hv.sys` 与已部署 `C:/yghv_pa.sys` 均为 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`（320,384 字节）；服务 `yghvpa` = STOPPED；boot = 2026-12-20 00:33:37；最近 30 分钟无 1001/6008。
- 依据：`docs/HANDOFF_NEXT_SESSION.md`、`plans/architecture-improvement/README.md`（M3 执行记录）、`reports/M3-device-20261220.md`、`reports/M3-lifecycle-ledger.md`，以及本轮只读核对的 `YuanGuardHV/hv/main.c`、`YuanGuardHV/hv/arch/yghv_hv.cpp`、`YuanGuardHV/hv/arch/yghv_hv_x64.asm`、`YuanGuardHV/build.bat`。

## 1. 范围与结论摘要

目标：用**编译期宏**在受控构建中注入失败，验证：

1. **DEF-05 统一回滚**：`DriverEntry` 失败只走 `entry_failed → yghv_entry_rollback`，按台账逆序撤销已成功步骤；
2. **H2 失败核路径**：虚拟化失败/未就绪的核不会进入 real-guest 无限 tick 循环，能退出并让停止计数达标；
3. **H3 停止闸门**：`SvVirtualizeAllProcessors` 的 Exit 仅在 `stoppedNow >= waitFor` 时才 devirtualize + reap；否则不拆毁；回滚侧仅在 `liveNow == 0` 时继续拆数据结构，否则 `deferred retention`。

设计提供 4 个**可上机候选**场景（上机前必须另行取得用户明确确认）：

| 场景宏值 | 名称 | 注入点 | 主要验证 |
|---|---|---|---|
| `YGHV_FAULT_INJECT=1` | FI-1 entry-mid-fail | `main.c`，206 coexist 块内 `YghvHvEntry(d,r)` 调用前 | 设备/进程回调/regchan 等已登记但尚未创建核心线程时的统一回滚 |
| `YGHV_FAULT_INJECT=2` | FI-2 core-fail | `YghvHvCoreThread`，目标核调用 `YghvHvVirtualizeC` 前 | 屏障快速失败 → 其余核停止 → 停止闸门真分支 → devirt+reap → 回滚（H2 + 部分 H3） |
| `YGHV_FAULT_INJECT=3` | FI-3 barrier-timeout | `YghvHvCoreThread`，目标核在置 RUNNING 前等待 stop-pending | 屏障 10000 次轮询超时（`STATUS_IO_TIMEOUT`）→ 同上的停止/回收/回滚（屏障超时路径） |
| `YGHV_FAULT_INJECT=4` | FI-4 stop-ack-shortfall | 目标核早期失败且**跳过** C 侧 stopped 计数 +1 | `stoppedNow < waitFor` 停止闸门**假分支**（不 devirt、不 reap，打印 deferred）；随后回滚 reaper 证明全部线程已终止 → 实际不驻留、继续完整回滚 |

**真 `liveNow != 0` 的 `deferred retention` 分支不作为可上机验收项**：`DriverEntry` 失败返回后 OS 会卸载映像，仍存活的核心线程一旦恢复执行驱动代码就会导致卸载后执行（0xD1/0xCE 类）。本规格不提供让 live 核心留存仍能无蓝屏收场的上机宏；该分支只做静态/离线核对（见 §7）。

本任务只写本报告；源码宏、变体构建、上机验证交由后续经确认的实施任务。任何实机加载/卸载/故障注入必须由用户另行明确确认，本团队不执行 `sc start`/`sc stop`/部署。

## 2. 只读核对的代码事实（改动锚点）

### 2.1 DriverEntry 与统一回滚（`YuanGuardHV/hv/main.c`）

- `DriverEntry`：`main.c:5527`；默认配置为 `YGHV_BAREMETAL_STEP=206` + `YGHV_206B_COEXIST`。
- 台账清零/亲和/跟踪：`main.c:5574-5579`；`proc` 在 `5638`；`hide` 在 `5665`；`protect` 在 `5673`；`channel` 在 `5703`；`svm_core` 在 `5723`；`npt` 在 `5751`；`reserve` 在 `5764`；`decoy` 在 `5826`；`regchan` 在 `5848-5861`（`npt set ok` 之后）；`control device` 在 `5924-5929`；`PsSetCreateProcessNotifyRoutine` 在 `5937-5940`。
- 206 coexist 块从 `main.c:5900` 开始；`YghvHvEntry` 调用在 `main.c:5978`，失败在 `5980-5982` `goto entry_failed`。
- `entry_failed`：`main.c:6276-6278` → `yghv_entry_rollback(d); return sv;`。
- `yghv_entry_rollback`：`main.c:5395-5525`。顺序：注销 `hv_notify_reg` → `yghv_regchan_stop` → `yghv_control_device_cleanup` → `yghv_inj_cleanup`/`yghv_vprobe_unload` → `yghv_channel_stop` → `yghv_proc_cleanup` + **`yghv_proc_thread_notify_off()`**（历史 0xCE 的修复点）→ reaper → live 判定。
- **deferred retention 分支**：`main.c:5453-5465`。`liveNow != 0` 时只打印 `entry rollback: teardown deferred, core threads still alive`、关 trace、恢复 affinity、`return`；**不**撤销 protect/decoy/pages/NPT/reserve/svm_core/hide 等。

### 2.2 核心线程、屏障、停止闸门与 reaper（`YuanGuardHV/hv/arch/yghv_hv.cpp`、`yghv_hv_x64.asm`）

- 每核状态：`yghv_hv.cpp:63-83`（`CREATED=1/PREPARED=2/RUNNING=3/EXITED=4/FAILED=5`）；`g_yghv_hvCoreThreads/ctx/ActiveCtx`。
- `YghvHvCoreThread`：`yghv_hv.cpp:8389-8583`；设置 affinity 并登记 active ctx 在 `8394-8399`；调用 `YghvHvVirtualizeC` 在 `8416`；根据返回记状态在 `8417-8431`；real-guest 存活 tick 循环在 `8465-8557`；**C 侧 stopped 计数 +1 在 `8559`**；终止线程在 `8568-8573`。
- `SvVirtualizeProcessor`：`yghv_hv.cpp:7138`；`PREPARED` 在 `7287`；`RUNNING` 在 `7348`；首个 `YghvHvLaunchVm` 在 `7349`；失败 `FAILED` 在 `7361`。
- reaper：`yghv_hv_reap_core_threads` `yghv_hv.cpp:8608-8661`；**只有 `ws == STATUS_SUCCESS` 才关闭句柄并释放 ctx**（超时保留）；`yghv_hv_live_core_threads` `8667-8678` **统计的是仍持有的线程句柄槽，不是线程实际存活数**（重要读数陷阱，见 FI-4）。
- `SvVirtualizeAllProcessors`：`yghv_hv.cpp:8686-9017`；启动屏障 `8848-8901`，失败核 `failed!=0` 时先打印 `hv core barrier: state k/value`；超时条件 `waits >= 10000` → `STATUS_IO_TIMEOUT` 在 `8887-8890`；屏障 trace 在 `8895-8898`。
- 停止闸门（Exit）：`yghv_hv.cpp:8949-8998`：`waitFor = numOfProcessorsCompleted`（停止请求前为 `created`）；循环 `stopped_count < waitFor && waited < 20000`，每轮 kick；随后 `stoppedNow = yghv_hv_vmrun_stopped_count()`，**`stoppedNow >= waitFor` 才 `SvDevirtualizeAllProcessors(); yghv_hv_reap_core_threads();`**；否则打印 `pfail: not all stopped, teardown deferred` 与 `pfail: live core threads`，跳过二者。
- `stopped_count` 实际读取 `g_yghv_hvCoresExitedAsm`（`yghv_hv.cpp:2794-2813`）；ASM 退出路径在其 `yghv_hv_x64.asm:735` 执行 `lock inc dword ptr [g_yghv_hvCoresExitedAsm]`（thread terminate 前）；C 侧失败/非 real-guest 路径在 `yghv_hv.cpp:8559` 递增。**两条路径每个核恰好一次**。
- `YghvHvEntry`：`yghv_hv.cpp:9030-9119`；`SvVirtualizeAllProcessors()` 在 `9097`；失败时 `ExUnregisterCallback(callbackRegistration)` 在 `9109-9117`，成功才保存 `g_PowerCallbackRegistration`。

### 2.3 构建（`YuanGuardHV/build.bat`）

- `BIN_DIR=%PROJECT_DIR%bin`（`build.bat:4-6`），产物固定为 `bin/yuanguard_hv.sys` + `.map`，无输出目录参数。
- `CFLAGS`：`build.bat:89-117`；可选宏 `build.bat:118-139`（其中 `YGHV_206B_COEXIST` 在 `133`、`YGHV_206B_GNPT` 在 `134`、`YGHV_NO_DEVICE` 在 `137`）。
- `YGHV_HV_DEFS`：`build.bat:192-195`，`yghv_hv.cpp` 由 **MSVC cl.exe 单独编译**，只读 `YGHV_HV_DEFS`；其余 `.c` 由 clang-cl 读 `CFLAGS`。→ 任何注入宏必须**同时**传给两者。
- `/Brepro`：`build.bat:143-151`；签名在门禁之后：`:218-234`；最终 `Build SUCCESS`：`:268`。
- 默认包装 `logs/run_build729.ps1` 设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`；其输出路径和日志路径硬编码为真实 `D:/yuanguard/...`，**变体构建不得调用它**。

## 3. 编译宏与默认关闭

| 名称 | 类型/默认 | 取值 | 作用 |
|---|---|---|---|
| `YGHV_FAULT_INJECT_VARIANT` | `build.bat` 环境开关；默认未设置 | 仅 `1` 视为启用；其它/空 = 关闭 | 防止环境里遗留 `YGHV_FAULT_INJECT` 污染默认构建；**不**传给编译器 |
| `YGHV_FAULT_INJECT` | C 宏；默认**未定义** | `VARIANT=1` 时只允许 `1..4`；其它 → `#error` | 选择注入场景；未定义/0 时所有注入代码被预处理器移除 |
| `YGHV_FAULT_INJECT_CORE` | C 宏；变体默认由 build.bat 置 `1` | `1..63`（`SVM206_MAX_THREADS-1`），且运行时应 `<= created-1`；本机 12 核取 `1` | 被注入的目标逻辑核索引（`ctx->CoreIndex`），避开核 0 |

**默认关闭规则**：
1. 默认构建不设 `YGHV_FAULT_INJECT_VARIANT`、`YGHV_FAULT_INJECT*`；`build.bat` 仅在 `YGHV_FAULT_INJECT_VARIANT=1` 且 `YGHV_FAULT_INJECT` 非空时构造 `YGHV_FI_DEFS`，否则为空。
2. 源码所有注入片段包在 `#if defined(YGHV_FAULT_INJECT) && (...)` 中；默认预处理后**不产生任何新 token/调用/字符串**。
3. 默认输出必须与 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84` **SHA-256 完全相等且 320,384 字节**；若不等，停止并回退 FI 宏改动，不得把新哈希写入文档当基线。
4. 变体不得与 `YGHV_NO_DEVICE=1` 或其它实验宏组合（FI-1 要求设备已创建；组合会破坏场景先决条件）。

### 3.1 `build.bat` 建议片段（位置：`:139` 之后；`:194` 之后追加）

```bat
rem --- M3 fault-injection variant plumbing (default empty) ---
set "YGHV_FI_DEFS="
if not "%YGHV_FAULT_INJECT_VARIANT%"=="1" goto :fi_defs_done
if "%YGHV_FAULT_INJECT%"=="" goto :fi_defs_done
if "%YGHV_FAULT_INJECT_CORE%"=="" set "YGHV_FAULT_INJECT_CORE=1"
set "YGHV_FI_DEFS=/DYGHV_FAULT_INJECT=%YGHV_FAULT_INJECT% /DYGHV_FAULT_INJECT_CORE=%YGHV_FAULT_INJECT_CORE%"
:fi_defs_done
set "CFLAGS=%CFLAGS% %YGHV_FI_DEFS%"
```

在 `YGHV_HV_DEFS` 构造之后（`build.bat:194` 之后）追加：

```bat
set "YGHV_HV_DEFS=%YGHV_HV_DEFS% %YGHV_FI_DEFS%"
```

注意：用 `goto` 而非括号块内赋值后立刻展开 `%VAR%`，避免 cmd 解析期展开拿到空值；`setlocal enabledelayedexpansion` 已在 `build.bat:2`。

### 3.2 编译期取值校验（`yghv_hv.cpp`，放在 `:76` 附近 `SVM206_MAX_THREADS` 已定义之后）

```c
#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT != 0)
#  if (YGHV_FAULT_INJECT < 1) || (YGHV_FAULT_INJECT > 4)
#    error "YGHV_FAULT_INJECT must be 1..4 (or undefined)"
#  endif
#  if (YGHV_FAULT_INJECT >= 2)
#    if !defined(YGHV_FAULT_INJECT_CORE)
#      error "YGHV_FAULT_INJECT_CORE required for scenarios 2..4"
#    endif
#    if (YGHV_FAULT_INJECT_CORE < 1) || (YGHV_FAULT_INJECT_CORE >= SVM206_MAX_THREADS)
#      error "YGHV_FAULT_INJECT_CORE out of range"
#    endif
#  endif
#endif
```

## 4. 注入变体构建隔离

硬约束：不得覆盖或改写真实 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`（及其 `.map`/obj/manifest）、真实 `logs/build_729*.log`，**绝不触碰 `C:/yghv_pa.sys`**。

1. **影子树**：从真实 `D:/yuanguard` 复制到仓库外独立目录，例如 `D:/yuanguard_fi/m3-fi1/`。复制整个工作树（含 `YuanGuardHV`、`docs`、`plans`、`.release` 等），排除 `.git`、`.agent-teams`、`logs`、`work`、`YuanGuardHV/bin`；保持相对目录结构，使相对链接/文档检查/构建脚本自洽。每个场景独立一份（或构建后保留产物再清除源码副本，报告记录哈希）。
2. **在影子树内启用宏**：只在影子树构建的子进程环境设置：
```powershell
$env:YGHV_BAREMETAL_STEP='206'; $env:YGHV_206B_COEXIST='1'; $env:YGHV_206B_GNPT='1'
$env:YGHV_FAULT_INJECT_VARIANT='1'; $env:YGHV_FAULT_INJECT='1'; $env:YGHV_FAULT_INJECT_CORE='1'
# 在影子树 YuanGuardHV 目录运行影子自己的 build.bat；重定向到影子树的日志
```
   实际执行时必须确认 `build.bat` 的 `PROJECT_DIR` 解析到影子树（例如 `cmd /c "cd /d D:/yuanguard_fi/m3-fi1/YuanGuardHV && build.bat"`），**不得**从影子树调用真实 `logs/run_build729.ps1`。
3. **产物只落影子 `bin/`**：检查影子 `YuanGuardHV/bin/yuanguard_hv.sys` 的 SHA-256 与构建日志 `Build SUCCESS`、签名成功、manifest 均存在。变体哈希应不同于 `D49DA108…`；记录变体哈希/大小/时间/BUILD_ID。
4. **每次变体构建前后**只读复核真实 `bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 仍为 `D49DA108…`，服务仍 STOPPED；任何变化立即停止并视为隔离失败。
5. **绝不部署变体**：本设计不包含复制到 `C:/yghv_pa.sys`。未来若用户另行批准上机，也只允许在一次性/已快照环境中、按单独确认的备份→临时替换→sc start→取证→恢复 `D49DA108…` 流程执行；该流程不属于本任务，且须保证恢复后哈希回到 `D49DA108…`。
6. **不能调用真实 `run_build729.ps1` 作为变体 runner**：变体 runner 可复制该脚本到影子 `logs/` 并把其中的 `D:/yuanguard` 路径改影子路径，或直接在影子目录调用 `cmd /c build.bat > 影子日志`；不得把 runner 放回真实 `logs/` 混用。

## 5. 注入点实现规格

行号为**本轮基线**行号；插入后会下移，后续引用以符号/函数为准。

### 5.1 FI-1：`main.c`，206 coexist 块内、`YghvHvEntry` 调用前（基线 `main.c:5976-5978`）

```c
#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT == 1)
        {
            /* FI-1: device, proc notify, regchan and hv_notify are registered,
             * no core thread exists yet. Fail through the one rollback exit. */
            yghv_trace("fi: entry mid fail injected");
            sv = STATUS_UNSUCCESSFUL;
            goto entry_failed;
        }
#endif
```

- 放置点：`main.c:5976` 的 `#endif`（`YGHV_LOADER_STEALTH` 块结束）之后、`main.c:5978` `sv = YghvHvEntry(d, r);` 之前。
- 此时已发生：`npt set ok` → regchan 注册成功并置 `regchan_started` → control device 创建成功（打印 `dev: link name...` 与随机名）→ `hv coexist dispatch` → `PsSetCreateProcessNotifyRoutine`（`hv notify reg rc`）。
- 尚无 `YghvHvEntry`、无核心线程、无 `hv core barrier`（`hv ncr3=0x…` 是 `main.c:5917` 在 hook 前的正常 trace，会出现；原稿“无 hv ncr3”有误，已勘误）。

### 5.2 FI-2 / FI-3 / FI-4：`yghv_hv.cpp` `YghvHvCoreThread`（基线 `:8416` 前后）

在既有 `ctx->Status = YghvHvVirtualizeC(ctx->SharedVpData);` 前插入条件包裹，保持原调用为 `else` 分支：

```c
#if defined(YGHV_FAULT_INJECT) && ((YGHV_FAULT_INJECT == 2) || (YGHV_FAULT_INJECT == 3) || (YGHV_FAULT_INJECT == 4))
    if (ctx->CoreIndex == YGHV_FAULT_INJECT_CORE)
    {
#if YGHV_FAULT_INJECT == 2
        ctx->Status = STATUS_UNSUCCESSFUL;
        InterlockedExchange(&ctx->State, YGHV_CORE_FAILED);
        yghv_trace_u64("fi: core fail injected idx", (UINT64)ctx->CoreIndex);
#elif YGHV_FAULT_INJECT == 3
        {
            LARGE_INTEGER fiDelay;

            yghv_trace_u64("fi: barrier stall core idx", (UINT64)ctx->CoreIndex);
            fiDelay.QuadPart = -10000;             /* 1 ms relative */
            while (yghv_hv_vmrun_stop_pending() == 0)
                KeDelayExecutionThread(KernelMode, FALSE, &fiDelay);
            yghv_trace_u64("fi: barrier timeout released idx", (UINT64)ctx->CoreIndex);
            ctx->Status = STATUS_UNSUCCESSFUL;
            InterlockedExchange(&ctx->State, YGHV_CORE_FAILED);
        }
#elif YGHV_FAULT_INJECT == 4
        ctx->Status = STATUS_UNSUCCESSFUL;
        InterlockedExchange(&ctx->State, YGHV_CORE_FAILED);
        yghv_trace_u64("fi: stop ack shortfall core idx", (UINT64)ctx->CoreIndex);
#endif
    }
    else
#endif
    ctx->Status = YghvHvVirtualizeC(ctx->SharedVpData);
```

- FI-2/FI-4：目标核不调用 `YghvHvVirtualizeC`；`Status=STATUS_UNSUCCESSFUL`（LONG，负值），后续按既有 `8419-8431` 走非成功分支，跳过 real-guest tick 循环，按既有路径到 `8559`（FI-4 见下）并 `terminateFn(STATUS_SUCCESS)`。
- FI-3：目标核保持 `CREATED` 状态等待 `yghv_hv_vmrun_stop_pending()` 非零（该函数定义在 `yghv_hv.cpp:2736`，同 TU 可见）；屏障 10000 次轮询超时后 Exit 调用 `yghv_hv_vmrun_stop_request()` 置位并 kick，目标核才继续：置失败状态、走非成功尾部、`8559` 正常 +1 后终止。等待循环用 `KeDelayExecutionThread(KernelMode, FALSE, &fiDelay)`（PASSIVE），不改变正常路径。

FI-4 还需在基线 `yghv_hv.cpp:8559` 处包裹 C 侧计数：

```c
#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT == 4)
    if (ctx->CoreIndex != YGHV_FAULT_INJECT_CORE)
#endif
        InterlockedIncrement(&g_yghv_hvCoresExitedAsm);   /* 9.555 */
```

- 为什么 FI-4 目标核必须在**未进入 VMRUN** 时失败：成功进入 real-guest 的核由 ASM `yghv_hv_x64.asm:735` 递增 stopped 计数，C 侧 `8559` 到不了；只有从 `YghvHvCoreThread` 早期失败走 C 路径才能只漏掉目标核的 ack，同时线程本身仍正常 `PsTerminateSystemThread` 终止，不留活跃代码执行。
- 不改 `yghv_hv_x64.asm`、不改状态枚举、不改 `SvVirtualizeAllProcessors` 正常逻辑，也不新增全局状态。

## 6. 场景预期读数与判据

所有上机场景的共同先决条件（仅在用户另行明确确认后才可执行）：
- 使用影子树构建并签名成功的变体；记录其 SHA-256；真实 `bin` 与 `C:/yghv_pa.sys` 仍为 `D49DA108…`；
- 服务起始 STOPPED；记录 boot 时间、最近 1001/6008、最新 Minidump 列表；
- 取证以 `C:/Windows/yghv_progress.log`（每次 `yghv_trace_init` 以 `FILE_OVERWRITE_IF` 重建）为主；`sc start`/系统事件/注册表 `DeviceName`/`C:/yghv_pa.sys` 哈希为辅助；
- 若出现蓝屏、0xCE/D1 等 1001/6008、boot 改变、设备/注册表残留、或预期外 `RUNNING`，立即判 **FAIL** 并停止后续场景，先分析转储/日志；
- 日志值均为 `label=0x` + 16 位十六进制（`yghv_trace_u64` 输出），下表按 12 核（`created=0xc`）给期望值，其它核数按实际 `created` 换算。

### 6.1 FI-1：entry-mid-fail（宏值 1）

**预期关键日志（有序子序列）**：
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
（清理函数自身可能还有现有 trace 行，允许夹杂；上列是必须按序出现的判据。）

**必须不出现**：`hv entry rc=`、`hv core barrier:`、`pfail:`、`entry rollback: teardown deferred, core threads still alive`、正常卸载才有的 `hv vpd residual`/`hide live at unload`/`hv live vpd at end of unload`。（勘误：`hv ncr3=0x…` 是 `main.c:5917` 在 FI-1 hook 之前的正常 trace，**应当出现**；原稿误列为 must-not。）

**通过判据（全部满足）**：
1. 上列有序日志命中，`regchan started=0x1` 与设备名在 FI marker 之前；
2. 加载请求以失败结束、服务最终 STOPPED（不是 RUNNING）；`sc start` 具体 Win32 错误码由 SCM 映射，不强制固定值，以日志 `goto entry_failed` 路径与状态为准；
3. 回滚后 `HKLM/SYSTEM/CurrentControlSet/Services/YghvDevice/DeviceName` 值不存在，用户态 `YuanGuardHV` 设备符号链接打不开；服务未加载；
4. 无蓝屏、无新 1001/6008、boot 不变、无新 Minidump；失败返回后持续 ≥10 秒（期间产生普通进程创建/退出）仍无 0xCE，证明 proc/thread/image notify 与 regchan 回调已注销；
5. 真实 `bin` 与 `C:/yghv_pa.sys` 仍为 `D49DA108…`。

**失败判据**：任一必需日志缺失/乱序；出现 `hv entry rc`（说明没在 YghvHvEntry 前截停）；`live core threads` 非零；出现 deferred 行；设备/注册表残留；任何蓝屏/1001/6008/boot 变化/新 dump。

**覆盖点**：`hv_notify_reg` 注销、`regchan_stop`、设备清理（含 remove lock/符号链接/DeviceName 撤销）、inj/vprobe cleanup、channel stop、proc cleanup + `proc_thread_notify_off`、protect/alt cleanup、bp/share/decoy/frame、NPT/reserve/svm_core/hide release+teardown、trace close、affinity revert；reaper 0/0 和 `liveNow=0` 直接进入全拆毁。

### 6.2 FI-2：core-fail（宏值 2，默认目标核 1）

**预期关键日志（有序子序列；其它核的 `hv core thread returned` 可交错，不作固定条数要求）**：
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
说明：`hv entry rc` 的负 NTSTATUS 经 `(uint64_t)(NTSTATUS)sv` 符号扩展为 `0xffffffffc0000001`；`hv core thread returned: status` 经 `(UINT64)(ULONG)` 为 `0x00000000c0000001`。

**必须不出现**：`pfail: not all stopped, teardown deferred`、`devirt: shared vpd kept, cores in vmrun`、`entry rollback: teardown deferred, core threads still alive`、`hv core barrier: failed=` 非 1（或注入失败时 `hv entry rc=0x0`）、reap 非零 unreaped。

**通过判据（全部满足）**：
1. `fi: core fail injected idx=0x1` 出现；屏障 `failed=1` 且 `ready<created`；`hv entry rc=0xffffffffc0000001`；
2. `pfail: cores reported stopped == cores asked to leave == created(0xc)`；`wait passes used < 0x4e20`；无 `not all stopped`；`hv core reap: threads reaped=0xc, unreaped=0` 在 `hv entry rc` 之前出现；
3. 回滚 reaper 第二次 0/0，`entry rollback: live core threads=0x0`，无 deferred，设备/注册表/服务/系统事件/hash 判据同 §6.1；
4. 目标核必须终止而非继续 tick：若 H2 回退（失败核误入 real-guest tick 循环），停止计数无法到创建数，会看到 `pfail: not all stopped` 或超时/蓝屏——判 FAIL；
5. 若 `stoppedNow >= waitFor` 分支被错误实现/误跳过，`hv core reap` 缺失或出现 `not all stopped`——判 FAIL。

**覆盖点**：H2 失败核退出；屏障失败路径；Exit 停止请求+kick；停止闸门真分支的 devirt+reap；`YghvHvEntry` 注销 power callback；DriverEntry `hv entry rc` 失败 → `entry_failed` → `yghv_entry_rollback`（有核心线程被创建并回收后的完整回滚）。

### 6.3 FI-3：barrier-timeout（宏值 3，默认目标核 1）

**预期关键日志（严格顺序）**：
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
说明：屏障在轮询 10000 次后打印 `waits=0x2710`，返回 `STATUS_IO_TIMEOUT`，Exit 才调用 `yghv_hv_vmrun_stop_request()`；目标核等待到 stop-pending 非零后打印 `released idx`、走失败尾部（`hv core thread returned: idx=0x1` / `status=0x00000000c0000001`）、在 `8559` 递增 stopped 后终止。**`pfail:` 三行是在 Exit 的 wait 循环结束后才打印**（`yghv_hv.cpp:8973-8977`），所以 `released idx` 必须早于 `pfail: cores asked to leave`；其它正常核的日志条数不固定。

**必须不出现**：`pfail: not all stopped`、`entry rollback: teardown deferred`、`unreaped` 非零、`hv entry rc=0x0/0xc0000001`（应为 `STATUS_IO_TIMEOUT`）。

**通过判据（全部满足）**：
1. `fi: barrier stall core idx=0x1` 出现；屏障 `created=0xc`、`ready=0xb`、`failed=0x0`、`waits=0x2710`（10000 十进制）；
2. Exit 后 `released idx` 出现（证明只能由 stop 请求解除等待）；`pfail: cores reported stopped=0xc==asked`，`wait passes used<0x4e20`；devirt+reap 发生且 `reaped=0xc/unreaped=0`；`hv entry rc=0xffffffffc00000b5`；
3. 其余回滚/设备/事件/hash 判据同 §6.1；
4. 若屏障提前失败（`failed` 非 0 或 `waits` 非 `0x2710`）说明目标核错误地置了 FAILED/EXITED 或核心数不足，本次不算 FI-3 通过；若等待永不返回/服务卡死 → FAIL，按崩溃/挂起记录。

**时间说明**：屏障 10000 次 `KeDelayExecutionThread(1ms)` 的实际墙钟取决于定时器粒度（本环境曾测 timer floor 约 16ms，可能数十秒至上百秒）；`waits=0x2710` 是计数不是秒数。`sc start` 可能先返回 SCM 超时（如 1053），**不能**据此判失败或立刻 `sc stop`/重启；应由获授权执行者等到 progress log 出现 `hv entry rc` 与 `entry rollback: live core threads=0x0`/服务 STOPPED 再取证。测试确认时需给足时间预算。

**覆盖点**：屏障超时码路径；H2 对非 RUNNING 但存活的目标核在 stop 后退出；Exit 真分支；完整回滚。

### 6.4 FI-4：stop-ack-shortfall（宏值 4，默认目标核 1）——安全触发 `stoppedNow < waitFor` 闸门

**预期关键日志（有序子序列）**：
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
**读数解释（必须写进报告，不得误读）**：
- `pfail: live core threads=0xc` 是 `yghv_hv_live_core_threads()` 的**句柄槽计数**；Exit 假分支未调用 reaper，12 个句柄都仍在，并不代表 12 个线程仍在运行。实际目标核已终止（只少一次 ack），其余 11 核已通过 stop 路径离开并各自 +1（ASM 路径）。
- `pfail: not all stopped, teardown deferred=1` 是 Exit 内部的保守分支；它跳过 `SvDevirtualizeAllProcessors()`/内置 reaper，因此 `hv core reap` 首次出现是在 `hv entry rc` 之后的 rollback reaper。
- rollback reaper 成功回收全部 12 个已终止线程：`live core threads=0x0`，所以 **rollback 不进入 `teardown deferred` 驻留分支，继续完整拆毁**。

**必须不出现**：`entry rollback: teardown deferred, core threads still alive`；`entry rollback: live core threads` 非零；`hv entry rc=0x0`；reap unreaped 非零；蓝屏/事件/boot 变化。允许并预期一次性资源泄漏：Exit 假分支未调用 `SvDevirtualizeAllProcessors` 与内置 reaper，`SvVirtualizeAllProcessors` 自身分配的 VPD/sharedVpData/MSRPM 不在此路径释放（`devirt: shared vpd kept` 也不会打印，因为 devirt 未调用）；这是失败加载下用一次性泄漏换安全的保守结果，记录在报告限制中，不要求后续恢复。

**通过判据（全部满足）**：
1. `fi: stop ack shortfall core idx=0x1` 出现；屏障 `failed=1`；`pfail: cores reported stopped=0xb`（`created-1`），`wait passes used=0x4e20`（20000），`pfail: not all stopped, teardown deferred=0x1` 与 `pfail: live core threads=0xc` 按序出现；
2. `hv entry rc=0xffffffffc0000001` 之前**没有** `hv core reap`（证明 Exit 没走 devirt/reap）；之后 rollback 出现 `hv core reap: threads reaped=0xc, unreaped=0`、`entry rollback: core threads reaped=0xc`、`live core threads=0x0`，且**没有** rollback deferred 行；
3. 设备/注册表/服务/系统事件/真实镜像哈希判据同 §6.1；devirt 被跳过导致的 VPD/shared 数据一次性驻留只能作为已知限制记录，不得误报成已释放。

**覆盖点**：H3 Exit 假分支（短于 `waitFor` 时不 devirt、不 reap、不拆 shared）；rollback reaper 的幂等/收尾；`liveNow==0` 时回滚仍完成全拆。注意 FI-4 并不验证“仍有活跃线程时”的驻留分支（见 §7）。

## 7. deferred retention 判定矩阵

| 场景 | Exit `stoppedNow` vs `waitFor` | Exit 动作 | rollback 首次 reap 后 `liveNow` | rollback 终态 | 判定 |
|---|---|---|---|---|---|
| FI-1 | 未进入 Exit（无核心线程） | 无 | 0 | 全量拆毁；`entry rollback: core threads reaped=0x0, live core threads=0x0` | **不驻留** |
| FI-2 | `stopped==created` | `SvDevirtualizeAllProcessors` + reap(0xc/0) | 0（句柄已空，reap 0/0） | 全量拆毁 | **不驻留** |
| FI-3 | `stopped==created` | `SvDevirtualizeAllProcessors` + reap(0xc/0) | 0 | 全量拆毁 | **不驻留** |
| FI-4 | `stopped=created-1 < waitFor` | **只打印 deferred，不 devirt、不 reap** | 0（回滚 reap 回收全部 12 已终止线程） | 跨过 deferred 分支，继续全量拆毁；仅跳过 devirt 的 VPD/shared 一次性泄漏 | **最终不驻留** |
| 真 `liveNow != 0`（无上机宏） | 任意产生存活线程 | 仅静态/离线核对 | `liveNow>0` | 命中 `main.c:5453-5465`：打印 `entry rollback: teardown deferred, core threads still alive`，关 trace、恢复 affinity、return；protect/NPT/decoy/pages/hide/svm_core/ledger 保持不清 | **deferred retention（仅静态/离线，不作上机验收）** |

**关于真 `liveNow != 0` 的硬事实**：`DriverEntry` 返回失败后 Windows 会卸载该驱动映像；只要仍有核线程存活并可能恢复执行驱动 `.text`，即使不释放任何池也仍可能在之后触发 0xD1/0xCE。`deferred retention` 代码的意义是避免“立即在自己的池上空转 UAF”，不是让失败加载可以安全卸载。因此：
- 不提供 `YGHV_FAULT_INJECT=5` 之类上机宏去故意制造活核留存；
- 仅通过源码静态断言/离线模型核对：`main.c:5453-5465` 在 `liveNow != 0` 时确实在 teardown 前返回、不清 ledger；`yghv_hv.cpp:8978-8996` 在 `stoppedNow < waitFor` 时确实不调用 devirt/reap；
- 任何“deferred retention 已实机通过”的表述在本轮都不成立；最多是 FI-4 证明闸门假分支打印与“rollback 确认无活线程后继续拆毁”的联动。

## 8. 需改文件/行与回退点

| 文件 | 基线行 | 改动 | 风险/说明 |
|---|---|---|---|
| `YuanGuardHV/build.bat` | `:139` 后、`:194` 后（`CFLAGS`/`YGHV_HV_DEFS` 区域） | 加 §3.1 的 `YGHV_FI_DEFS` 仅在 `YGHV_FAULT_INJECT_VARIANT=1` 时生效；分别拼入 clang-cl `CFLAGS` 与 MSVC `YGHV_HV_DEFS` | 漏任一侧会导致宏只在部分 TU 生效；默认不设时输出必须不变；新增 batch 标签 `:fi_defs_done` 需唯一 |
| `YuanGuardHV/hv/main.c` | `:5976` 之后、`:5978` 之前 | 加 FI-1 `#if` 块（§5.1） | 仅 `YGHV_FAULT_INJECT==1` 编入；默认无 token；插入行会下移后续行号 |
| `YuanGuardHV/hv/arch/yghv_hv.cpp` | `:76` 附近（校验）、`:8416` 前（FI-2/3/4 hook）、`:8559`（FI-4 skip increment） | 加 §3.2 校验、§5.2 hook 与 FI-4 计数守卫 | 仅 `YGHV_FAULT_INJECT` 定义且 2..4 时编入 hook；默认无变化；FI-3 用已有 `KeDelayExecutionThread`/`yghv_hv_vmrun_stop_pending`，不改汇编 |
| `YuanGuardHV/tests/run_source_checks.ps1` 等门禁 | 无需修改 | 运行既有静态/文档/map 门禁 | 插入代码若触发源码检查（IRQL/调用/文本检查器扫原始源文件），在实现阶段按 checker 报告处理，不得弱化门禁 |
| 报告/记录 | `plans/architecture-improvement/reports/M3-fault-injection-design.md`（本文件） | 设计规格；实施后另写实机/构建报告并更新 `schema/records.txt` 等（由后续任务按证据层级决定） | **本任务不把 DEF-05/ARCH-03 改标 device-current**；无上机证据前最多保持 built-current/static |

**回退点**：
- 改源码前先把 `build.bat`、`main.c`、`yghv_hv.cpp` 原样备份到仓库外/未跟踪备份目录（记录 SHA-256）；
- 二进制基线：真实 `bin/yuanguard_hv.sys`、`bin/yuanguard_hv.map`、`artifact_manifest.json`、`C:/yghv_pa.sys` 均为 `D49DA108…`（部署副本同哈希）；本轮不覆盖 `C:/yghv_pa.sys`；若任何变体构建意外改了真实 `bin`，立即从备份恢复并用 `verify_artifact.ps1 -DeployCheck` 确认回到 `D49DA108…`；
- 源码回退 = 只撤回上述 3 个文件的新增 FI 片段（按备份逐文件 diff/恢复），**不要** `git checkout`/回滚其它 10 个既有修改文件或未跟踪文件；不改 `.gitignore`、不 commit/push；
- 变体源码/产物全部在 `D:/yuanguard_fi/...` 影子树，删除/保留不影响真实树；若默认重建哈希不是 `D49DA108…`，必须回退 FI 改动而不是更新文档哈希；
- 插入行号后：检查 `docs_check`/`source_citation_check`；若文档中的 `file:line` 引用因插入行下移而命中空白/越界，按硬规则同步更新受影响的 `docs/HANDOFF.md`/`docs/PLAN.md` 引用（属于后续实施任务，需保持其它内容不动；本报告不改 docs）。

## 9. 实施后验证顺序（建议给后续任务）

1. **备份/只读基线复核**：3 个源文件备份哈希；真实 bin/deployed 哈希仍 `D49DA108…`；服务 STOPPED；记录 boot/事件/dump。
2. **落地 §3/§5 宏与 hook**（真实源树，仅这 3 文件；全部默认关闭）。
3. **默认构建守卫**：用干净环境（未设 `YGHV_FAULT_INJECT*`/`YGHV_FAULT_INJECT_VARIANT`）跑真实 `logs/run_build729.ps1` 或等价默认配置构建；断言 `BUILD_EXIT=0`、`Build SUCCESS`、`bin/yuanguard_hv.sys` SHA-256 仍 `D49DA108…` 且大小 320,384；`verify_artifact.ps1 -DeployCheck` PASS；`validate-plan.ps1`/文档门禁 PASS；真实 `bin` 与 `C:/yghv_pa.sys` 未变。若不等：回退 FI 源码并报告原因，不进入变体构建。
4. **闭树静态检查**：`grep`/预处理器检查默认 `YGHV_FAULT_INJECT` 未定义时无 FI 字符串；确认 `-DYGHV_FAULT_INJECT` 同时进 clang-cl 与 cl.exe 命令（可在变体构建日志回显 `YGHV_FI_DEFS`）。
5. **影子树分别构建 4 个变体**：每个变体独立影子目录，`build.bat` 成功 + 签名/清单成功；记录变体 SHA-256/大小/BUILD_ID；每轮后复核真实 `bin`/`C:/yghv_pa.sys` 仍 `D49DA108…`。
6. **离线/静态判据**：核对 §6 预期 trace 字面量都在变体中、默认二进制不含；核对 §7 矩阵与源码分支一致；确认无上机计划外的活核留存分支。
7. **上机（可选，必须用户另行明确确认）**：逐场景单独确认/记录；按 §6 执行并保存 progress.log、事件、设备状态、哈希证据；任何 FAIL 停止后续；成功后恢复/保持 `C:/yghv_pa.sys` 基线并更新报告/记录（仅在真实证据层允许时）。本设计任务不执行此步。

## 10. 已知风险/限制（交给 captain 与实施者）

- **FI-3 墙钟时间**：10000 次 1ms 延迟不等于 10 秒；可能超过 `sc start` SCM 等待并返回超时错误，需以 progress.log/最终 STOPPED 取证，不能凭 SCM 超时判 PASS/FAIL 或提前 kill/重启。
- **FI-4 资源一次性泄漏**：跳过 devirt+内置 reap 后 VPD/sharedVpData/MSRPM 不释放；这是失败加载的安全保守结果，报告必须如实记为限制，不能写成“全部资源释放”。
- **`live_core_threads` 语义**：`pfail: live core threads=0xc` 是句柄槽而非活线程；判定必须结合随后 `entry rollback: live core threads=0x0` 与 reaper 计数。
- **真 `liveNow!=0` 分支不可安全上机**：仅在静态/离线核对；不要把 FI-4（最终 live=0）当作已实测 deferred retention。
- **默认字节一致性未在本设计任务构建**：当前只读实测基线为 `D49DA108…`；实施后第一步必须重构建逐字节比对，不符即回退。
- **文档行号漂移**：插入 hook 会移动 `main.c`/`yghv_hv.cpp` 行号；后续实施要跑文档引用检查并按需要同步（本报告不修改 docs，也不改其它无关修改）。
- **本设计未执行任何实机操作**：没有 `sc start`/`sc stop`/部署；服务保持 STOPPED，已部署镜像保持 `D49DA108…`。
