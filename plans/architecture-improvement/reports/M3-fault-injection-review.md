# M3 受控失败注入静态复审报告（t3）

- 日期：2026-12-20（本地）
- 角色：fi-designer（静态复审；未改源码、未构建、未部署、未执行 `sc start/stop`）
- 复审对象：`plans/architecture-improvement/reports/M3-fault-injection-impl.md`、当前工作树 FI 改动、`logs/run_fi_shadow_build.ps1`、默认重建日志 `logs/build_729.log`、四个 FI 影子变体与 NO_DEVICE 影子变体。
- 基线/当前真实镜像：`YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 均为 `D49DA10844BFF79834233E570A47D5E8AF0344F414EF9C1F88717F4E65F2CE84`（320,384 字节）；`yghvpa` = STOPPED（只读查询）。

## 1. 结论

**静态复审结论：通过（PASS）。** 六项验收关注点均满足，未发现阻断性的代码、默认哈希、回滚顺序、幂等性或岛内安全缺陷。发现 2 项非阻断性的记录准确性问题与 2 项加固/卫生建议（§5），都不改变“FI 代码与构建隔离通过”的结论。

本结论仅是**静态代码/构建日志/产物哈希复审**，不是实机验证；FI 变体全部未上机，`deferred retention` 的真 `liveNow != 0` 分支也没有上机证据。

## 2. 复审证据（本轮只读核对）

- 改动前备份 `D:/yghv_fi_backup_t2/` 三文件哈希复核：
  - `build.bat` `60055B08…84ABC9`；`main.c` `8C37401E…7C893C`；`yghv_hv.cpp` `1192F77F…7BD6D865`。
- 当前三源文件哈希与实施报告一致：`build.bat` `8FC1B2B3…01B194C2`；`main.c` `9937C29D…51A9BFDF4`；`yghv_hv.cpp` `2C069A6E…03C68F22`。
- 用 `git diff --no-index` 逐行比较备份与当前三文件：`main.c` 仅新增 `:5977-5985` FI-1 块；`yghv_hv.cpp` 仅新增 `:8416-8459` 校验/hook 与 `:8602-8605` FI-4 计数守卫；`build.bat` 仅新增 `:141-158` 宏门/NO_DEVICE 拒绝与 `:214` HV 定义追加。未发现其他文件被 FI 改动。
- 真实默认构建日志（`logs/build_729.log`）：`BUILD_ID=20261220_024539`、`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`[YuanGuardHV] Build SUCCESS`、`BUILD_EXIT=0`，无 `[FAIL]`；`source_citation_check` PASS（日志 274 行）；`docs_check` PASS（303/451 行）。
- 真实 `bin/artifact_manifest.json`：image SHA-256 `D49DA108…CE84`、size 320,384、deployed `C:/yghv_pa.sys` 同哈希；当前实读一致。
- 二进制标签只读扫描（ASCII literal）：真实 `bin`、`C:/yghv_pa.sys`、NO_DEVICE 影子镜像均 **0** 个 FI 标签；FI-1 仅 `fi: entry mid fail injected`；FI-2 仅 `fi: core fail injected idx`；FI-3 仅 `fi: barrier stall core idx` 与 `fi: barrier timeout released idx`；FI-4 仅 `fi: stop ack shortfall core idx`。
- 影子树 `D:/yuanguard_fi/m3-fi1..fi4`、`m3-nodevice`：三源文件（`build.bat`、`main.c`、`yghv_hv.cpp`）与当前真实树哈希逐一相等；各影子 `logs/*.summary.json` 为 `build_exit=0`、`build_success_line=true`、`fail_lines=[]`、`real_artifacts_unchanged=true`；实际镜像大小/哈希与实施报告 §4 表一致。
- 各影子 `*.build.log` 含 `ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS` 和签名/清单输出；未发现 `[FAIL]`/`[ERROR]` 门禁行。
- `logs/run_fi_shadow_build.ps1` 与仓库外副本 SHA-256 均 `4978EE3C…ACCCD2F`；脚本只对影子 `build.bat` 启动子进程，未调用真实 `logs/run_build729.ps1`，只读真实镜像做前后哈希。

## 3. 验收关注点逐项核对

### 3.1 注入代码全部位于默认关闭宏内；默认零变化 — 通过

- 源引用：
  - `main.c:5977`：`#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT == 1)` 包住 `:5978-5984` 的 FI-1 块，`:5985` `#endif`。
  - `yghv_hv.cpp:8419-8431`：编译期校验整块被 `#if defined(YGHV_FAULT_INJECT) && (YGHV_FAULT_INJECT != 0)` 包住。
  - `yghv_hv.cpp:8432-8458`：FI-2/3/4 hook 整块被 `#if defined(...) && ((==2)||(==3)||(==4))` 包住，原 `ctx->Status = YghvHvVirtualizeC(...)` 保留为 `else`（`:8459`）。
  - `yghv_hv.cpp:8602-8605`：只有 FI-4 时才对目标核跳过 `InterlockedIncrement(&g_yghv_hvCoresExitedAsm)`；其余分支预处理器后即原始 `InterlockedIncrement` 语句。
- `build.bat:148-158` 默认（未设 `YGHV_FAULT_INJECT_VARIANT=1` 或 `YGHV_FAULT_INJECT` 空）时 `YGHV_FI_DEFS` 为空，`:158` 不追加 `CFLAGS`；`:214` 不追加 `YGHV_HV_DEFS`。默认重建镜像哈希与基线逐字节一致（`D49DA108…`，320,384 字节），且默认/部署二进制内 5 个 FI 标签均不存在 —— 默认关闭成立。
- 说明：`build.bat:154-157` 还拒绝了 `YGHV_FAULT_INJECT` 变体与 `YGHV_NO_DEVICE=1` 的组合，符合设计 §3。

### 3.2 回滚顺序/幂等性未被破坏 — 通过

- 备份 vs 当前 diff 中，`yghv_entry_rollback`（当前 `main.c:5395-5525`）与 `entry_failed`（当前 `main.c:6285-6287`）**无任何差异**；`DriverEntry` 的唯一改动是在 `:5977` 多一段受 FI-1 宏保护、默认消失的前置失败分支。
- FI-1 触发点位于 `main.c:5977-5985`，在 206 coexist 块的 control device / hv_notify 登记之后、`:5987` `YghvHvEntry` 调用之前；`:5982-5983` 设置 `sv = STATUS_UNSUCCESSFUL; goto entry_failed;`，进入原始 `:6285 entry_failed → yghv_entry_rollback(d)`。回滚顺序仍为：注销 hv_notify → regchan → 设备/ inj/vprobe → channel → proc cleanup + `yghv_proc_thread_notify_off()` → reap/live 判定 → protect/decoy/pages/frame/NPT/reserve/svm_core/hide → trace/affinity；无新增清理步骤，无重复清理路径。
- 回滚内部 `liveNow != 0` 的 deferred 分支（`main.c:5453-5465`）未被改动，仍只关 trace/恢复 affinity 后返回，保持原保护语义。
- FI-2/3/4 的失败发生在 `YghvHvEntry` → `SvVirtualizeAllProcessors` 失败返回、`YghvHvEntry` 失败退出（`yghv_hv.cpp` 未改 `SvVirtualizeAllProcessors`、reaper、`YghvHvEntry` 清理）；之后仍由 `main.c:5987-5990` 原 `if (sv) goto entry_failed` 进入同一个回滚入口。
- 幂等性：回滚中 reaper 的第二次调用仍靠原 `g_yghv_hvCoreThreads[] == nullptr` 槽位守卫（`yghv_hv.cpp:8654-8707`）；FI-2/3 时 `SvDevirtualizeAllProcessors` 路径若已调过 reaper，则回滚 reap 为 0/0；FI-4 时 Exit 未调 reaper，回滚 reap 才回收全部 12 个已终止线程。回滚代码未改，幂等性不因注入而破坏。

### 3.3 不引入岛内分配/free/等待 — 通过

- `main.c:5977-5985` 位于 `DriverEntry` 的 PASSIVE 初始化路径；只调用既有 trace 与赋值/goto，无新增内存/锁/等待/API。
- `yghv_hv.cpp:8419-8459` 位于 `YghvHvCoreThread` 线程入口，该函数在 PASSIVE 级别运行（随后才调用 virtualization/ASM 入口）；只新增状态赋值、既有 `yghv_trace_u64`、以及 FI-3 在**非岛**线程路径的 `KeDelayExecutionThread`。
- `yghv_hv.cpp:8602-8605` 仅加条件跳过 C 侧计数，无新调用。
- 未改动 `SvHandleVmExit`、`YghvHvLaunchVm`、`SvLV20`/`YghvHvLeaveToHost`（`yghv_hv_x64.asm`）或任何 VMEXIT case；岛内（DISPATCH+GIF=0）无新增分配、释放、阻塞等待、trace 或锁。原 island/irql 静态门禁在默认及四个变体影子构建均 `ALL SOURCE CHECKS PASS`，且源码 diff 未在岛内区域增删 token（默认生成代码逐字节相等）。
- FI-3 的 `KeDelayExecutionThread` 是把 `CREATED` 目标核在屏障前保持在 PASSIVE 等待 stop-pending（设计意图），不属于岛内等待；其余核到达 RUNNING 后才进 VMMCALL/tick 路径。

### 3.4 注入变体只改变被注入的失败步，其余逻辑与原版一致 — 通过

- 源码 diff 仅上述三处 guarded 变更；`SvVirtualizeAllProcessors`（当前 `:8732` 起）、屏障（`:8890-8944`）、停止闸门（`:9000-9043`）、reaper（`:8654-8707`）、`YghvHvEntry`（`:9076` 起）整段与备份逐字一致。
- FI-1：仅提前 `sv=STATUS_UNSUCCESSFUL` 并 goto，未改 `YghvHvEntry` 及其失败路径。
- FI-2：目标核 `ctx->Status=STATUS_UNSUCCESSFUL`、`ctx->State=YGHV_CORE_FAILED`（`InterlockedExchange`），不调用 `YghvHvVirtualizeC`；其他核走原 `else` 调用路径，随后统一执行既有 tail（`8460-8618`：trace、状态分支、跳过 real-guest tick、C 侧计数 +1、`terminateFn` 终止）。
- FI-3：目标核保持 `CREATED`、以 `yghv_hv_vmrun_stop_pending()` 等待 Exit 的 `yghv_hv_vmrun_stop_request()`；解除后置 `STATUS_UNSUCCESSFUL/FAILED`，之后走与 FI-2 相同的既有失败 tail；未改屏障/Exit 代码。
- FI-4：目标核早期 `FAILED`，在 `:8602-8605` 仅对该 `CoreIndex == YGHV_FAULT_INJECT_CORE` 跳过 C 侧 stopped 计数；其他核正常经 ASM `yghv_hv_x64.asm:735` 或 C 路径各计一次。`YghvHvCoreThread` 其余 trace/状态/终止逻辑保持原版。
- 二进制核对：默认/部署/NO_DEVICE 无 FI 标签；四个变体各自只含其场景设计标签（见 §2），且 FI-1/2/4 均 320,384 字节、FI-3 320,896 字节（与实施报告一致）。没有在变体里发现其他场景的标签。

### 3.5 变体构建隔离与真实镜像保护 — 通过

- `logs/run_fi_shadow_build.ps1` 已读核：`:23-57` 仅在仓库外 `D:/yuanguard_fi/m3-<variant>` 复制并核对三源文件哈希；`:59-71` 先清除所有 `YGHV*` 环境变量再按变体设置；`:81-82` 只在影子工程目录调用 `build.bat`；`:33-35` 构建前、`:109-110,140` 构建后只读校验真实 `bin`/`C:/yghv_pa.sys`；未引用真实 `logs/run_build729.ps1`，未向真实 `bin`/`logs` 写产物。
- 本轮只读复核：真实 `bin` 与 `C:/yghv_pa.sys` 仍为 `D49DA108…`、320,384 字节；服务 STOPPED；五个影子 summary `real_artifacts_unchanged=true`；影子产物仅在各自 `D:/yuanguard_fi/m3-*/YuanGuardHV/bin/`。

### 3.6 夹具/构建日志一致性 — 通过（带 1 条记录修正）

- 默认构建日志：`BUILD_ID=20261220_024539`、`BUILD_EXIT=0`、无 `[FAIL]`、`Build SUCCESS`；真实镜像哈希等于 `D49DA108…`；构建后 `artifact_manifest.json` 记录 image `D49DA108…`/320,384、deployed 同哈希。实施报告 §2 所述第二次默认构建成功与日志一致。
- 第一次默认构建（`20261220_023936`）在编译前被 `source_citation_check` 拦截的原因与处理见实施报告 §2 备注；当前 `logs/build_729.log` 是第二次成功构建，不能把第一次尝试当作当前镜像来源。
- 四个 FI 变体与 NO_DEVICE 影子 summary 均 `build_exit=0`、`build_success_line=true`、`fail_lines=[]`；实际 sha/size 与报告 §4 一致。
- 非阻断记录问题 F2（见 §5）：实施报告 §5 对 FI-4 写了 VPD/shared 一次性泄漏，但未指出 **FI-2/FI-3 的失败 Exit 路径同样不会释放残留 VPD/sharedVpData**（原因见 §5 F2），容易让读者误以为 FI-2/3 是“全部资源释放”。这不影响 FI 代码 diff 的正确性，但应在实施报告限制和未来上机判据中如实写明。

## 4. 设计场景与实现的对应关系（静态）

| 场景 | 宏值/目标核 | 实现证据（当前行） | 预期关键分支/判据（设计 §6） | 静态判定 |
|---|---|---|---|---|
| FI-1 | `YGHV_FAULT_INJECT=1` | `main.c:5977-5985`；`entry_failed` `:6285` | 设备/regchan/hv_notify 已登记、YghvHvEntry 前 `sv=0xC0000001` → `yghv_entry_rollback`；reaper 0/0、live=0、无 deferred | 实现与设计一致；上机未做 |
| FI-2 | `2`，默认 CORE 1 | `yghv_hv.cpp:8432-8458`（FI-2 分支 `:8435-8438`；原调用在 `:8459`）；tail `:8460-8474`；`8605` 计数 | 屏障 `failed=1` → `STATUS_UNSUCCESSFUL` → Exit `stopped>=waitFor` 真分支 devirt+reap → `hv entry rc=0xC0000001` → 回滚 | 实现与设计一致；上机未做 |
| FI-3 | `3`，默认 CORE 1 | `yghv_hv.cpp:8439-8450`；`yghv_hv_vmrun_stop_pending` 定义于 `:2736`；屏障超时判断当前 `:8933-8937`，summary `:8941-8944` | 目标核保持 CREATED 等 stop-pending；屏障 `waits=0x2710 → STATUS_IO_TIMEOUT`；stop 后目标核失败退出、stopped>=waitFor、devirt+reap | 实现与设计一致；上机未做；墙钟需预留 |
| FI-4 | `4`，默认 CORE 1 | `yghv_hv.cpp:8451-8454`；跳过计数 `:8602-8605` | 目标核早期 FAILED 且少一次 stopped ack → `stopped=0xb<0xc`，Exit 走 `:9029-9042` 假分支打印 deferred、不 devirt/reap；回滚 reaper 回收 12/0、live=0，无 rollback deferred | 实现与设计一致；上机未做；一次性 VPD/shared 与非目标核残留见 F2 |

补充静态核对：`g_yghv_hvCoresExitedAsm` 的 ASM 递增位于 `yghv_hv_x64.asm:735`，在 `YghvHvLeaveToHost` 调 `PsTerminateSystemThread` 前（`737-739`）；C 侧递增当前 `yghv_hv.cpp:8605`。这与设计 §6.4 对 FI-4 计数差 1 的推导一致。`yghv_hv.cpp:8459` 的原调用作为 `else` 保留；`yghv_hv.cpp:8602-8605` guard 之外的 increment 行为未变。`YghvHvEntry` 失败注销 callback 的代码（`:9145` 之后）未改。

## 5. 发现（均非阻断性）

### F1（Low，文档/历史记录）：`docs/HANDOFF.md` 中插入点之后的 4 处 `yghv_hv.cpp` 行号引用被进一步漂移；`source_citation_check` 的 PASS 只证明非空/非越界

- 位置：`docs/HANDOFF.md:7568` 引用 `yghv_hv.cpp:8831`；`:7569` 引用 `:8569`；`:7601` 引用 `:8666`；`:7662` 引用 `:8878`。
- 事实：本轮在 `yghv_hv.cpp:8416` 后净新增 46 行，以上旧行号整体后移 46 行（当前对应 8877、8615、8712、8924 等）；旧行号当前分别落在注释行/空注释星号/`PVOID tObj = nullptr;`/`}` 上（如 8831 行内容为 `* The context has to outlive...`），并不再指向旧记录描述的对象。旧记录本身多属历史审计（其中部分在改动前已与当时源码语义有漂移）；这是记录/引用维护问题，不影响编译产物。
- 当前 `source_citation_check` 仍 PASS（`logs/build_729.log:274`），因为它只校验文件存在、行号范围和该行非空（源码 `tests/source_citation_check.ps1` 头注释已声明）。
- 建议：由后续记录维护（不在本复审写范围）按硬规则同步 `docs/HANDOFF.md` 这 4 处引用到当前行号，或标注为历史快照；不要为了让门禁通过而改检查器。`main.c` 插入点 `5977` 之后的引用在 docs 中未检出受影响引用。

### F2（Low，记录准确性/预期限制）：`M3-fault-injection-impl.md` 说 FI-4 “跳过 devirt 导致 VPD/shared 一次性泄漏”正确，但 FI-2/FI-3 的失败 Exit 也不释放残留 VPD/sharedVpData，报告未写明

- 源码事实：释放残留 VPD 的 `yghv_hv_free_residual_vpd` 只在 `main.c:5224-5245` 的正常 DriverUnload 路径调用；注销 VPD 注册表的 `yghv_hv_unregister_all_vpd` 只在 `main.c:5292-5296` 正常卸载调用。失败 Exit `yghv_hv.cpp:9024-9027` 即使走 `SvDevirtualizeAllProcessors()` + `yghv_hv_reap_core_threads()`，reaper 只释放 `SV206_CORE_THREAD_CONTEXT` 与线程句柄（`:8676-8691`），不释放 `VIRTUAL_PROCESSOR_DATA`/`sharedVpData`/MSRPM；`SvDevirtualizeAllProcessors` 只有某核回应 `SSVM` 才经 `SvDevirtualizeProcessor` 归还（`:7921-7976`），而本机基线正常卸载日志证明 `SvDevirtualizeAllProcessors` 后仍残留 12 个 VPD，需要后面 residual helper。
- 推论（静态）：FI-2/FI-3 失败加载后仍有 12 个 VPD（约 `12 * 0x9000 = 0x6c000` 字节）及 `sharedVpData`/MSrpm 类分配未释放；FI-4 还额外跳过 devirt，同样保留上述残留；FI-1 未创建核心/VPD，不适用。该行为是 M3 既有失败路径的保守/不完整清理，不是 FI 补丁引入的回归。
- 建议：更新实施报告 §5 / 未来上机判据，明确 FI-2/3/4 不能宣称“全部资源释放”；仅可断言已释放的线程句柄/ctx 与执行过 devirt。若后续要修失败路径残留，另开 M3/ARCH-03 小项，不在 FI 复审内擅自改。

### F3（Low，构建加固建议）：`build.bat` 只拒绝了 FI + NO_DEVICE 组合，未校验 FI-1 依赖的 206/coexist 配置与 `YGHV_FAULT_INJECT=0`

- 位置：`YuanGuardHV/build.bat:148-158` 只检查 `YGHV_FAULT_INJECT_VARIANT=1`、`YGHV_FAULT_INJECT` 非空和 `YGHV_NO_DEVICE=1`。
- `main.c` 的 FI-1 hook（`:5977-5985`）在 `#if YGHV_BAREMETAL_STEP == 206 && defined(YGHV_206B_COEXIST)` 块内；若有人用 `YGHV_FAULT_INJECT=1` 但没有 `YGHV_206B_COEXIST=1`（或 step 不是 206），该 hook 被编译掉，而 `yghv_hv.cpp` 对 FI=1 没有 hook，变体会静默成为普通镜像/走非预期分支。`YGHV_FAULT_INJECT=0` 配合 variant 门也会得到无注入的默认镜像而不是报错。
- 当前规定的影子 runner（`run_fi_shadow_build.ps1:61-70`）始终设置 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`，所以现有四个变体不受影响；这是面向未来手工调用的加固项，不阻断本次实现。
- 建议：在 `build.bat` 的 FI 门中同时要求 `YGHV_FAULT_INJECT` 为 `1..4` 且 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`；否则输出 `[ERROR]` 并 `exit /b 1`。

### O1（Info，非阻断卫生）：影子 `*.build.log` 的 `# STDERR` 尾部含 git 用法报错，但不影响 exit 0/Build SUCCESS

- 位置：`D:/yuanguard_fi/m3-fi1/logs/fi1.build.log:457-719`（其余 FI/NO_DEVICE 同）；`warning: Not a git repository... usage: git diff --no-index`。原因：`run_fi_shadow_build.ps1:38-44` 复制时排除了 `.git`，而某些既有检查在无 git 仓库的影子树内调用 git diff 产生用法输出；`build_exit=0`、`ALL SOURCE/MAP CHECKS PASS`、`Build SUCCESS`、签名与摘要均正常，真实 `bin`/部署镜像哈希前后一致。
- 建议：如需更干净证据，可在影子副本保留只读 `.git`（或后续查清哪个 checker 调 git 并设 `$ErrorActionPreference`/跳过无 git 场景），但不影响本次结论。

## 6. 上机限制（复审边界）

- 上述通过仅证明默认关闭、源码 diff 最小性、静态调用位置、构建隔离、构建产物哈希与标记。未执行任何 `sc start`/`sc stop`/加载/卸载/故障注入。
- FI-1..FI-4 均为已签名候选镜像，尚无任何本轮实机 `progress.log` 证据；`DEF-05`/`ARCH-03` 不应因本复审升级为 `device-current`。
- 真 `liveNow != 0` 的 `deferred retention` 没有上机宏（设计 §7 已说明镜像卸载风险），后续不要将其当作已验证。
- FI-3 10000 次 1ms 延迟的墙钟可能远超 SCM 等待；FI-4 及 FI-2/3 的 VPD/shared 残留按 F2 记录。

## 7. 结论汇总

- 六项静态验收：默认关闭/零变化 **PASS**；默认镜像 `D49DA108…` **PASS**；回滚顺序/幂等性 **PASS**；无岛内新增分配/free/等待 **PASS**；变体仅改变注入失败步 **PASS**；构建隔离/日志一致性 **PASS**（带 F2 记录修正）。
- 阻断性缺陷：**0**。非阻断发现：F1/F2/F3 + O1；建议由记录维护或后续小任务处理，不要求为 FI 代码重做实现。
- 最终建议：**代码与构建静态层面可接受**；进入任何上机验证前仍需用户另行明确确认，并在上机报告中按 F2 如实记录残留限制。