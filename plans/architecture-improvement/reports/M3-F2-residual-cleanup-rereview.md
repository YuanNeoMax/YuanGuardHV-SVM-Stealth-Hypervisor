# M3 F2 轻量二次只读复审（t61 修订后）

- 日期：2026-12-20（Asia/Shanghai）
- 角色：`m3f2-rereview`（独立只读；**只写本文件**；未改源码/模型/设计/实现报告/构建/部署，未执行构建或 `sc start/stop`）
- 前次复审：`plans/architecture-improvement/reports/M3-F2-residual-cleanup-review.md`（131 行，SHA-256 `90705BCC7178644D2A6FF0DF435F4ED9B48F83D24BB09DFD14EFEDD2E513ECBE`，verdict=`needs_revision`，F-01 High / F-02 Medium / F-03..F-06 低或信息）
- 复审方法：全文审读修订后的设计与模型；只读核对 C 源码、备份差异、哈希与服务状态；`python -B` 独立重跑两种模型调用；用**内存中**源码/模型变异探针验证审计与 T7 语义（未落盘任何临时文件）。
- 并发提示：收尾验证期间检测到**外部并发流程**替换部署件并启动服务、并产生 FI-2 实机日志（见 §7 带时间戳附录）；非本复审动作。本复审只执行只读查询，相关事实按时间戳记入 §7。

## 结论（verdict）

**`needs_revision`**。

- **F-01 的主路径读数已正确修复**：设计 §1.5/§2.4/§3.3/§6.1/§6.3/判定失败/可选幂等/§11 对 FI-2/3/4 的 `vpd before=0xb`、`vpd freed=0xb`、`vmcb slots cleared=0xb`、`msrpm freed=0x1`、`shared freed=0x1`、`live core threads=0x0` 及 `entry rollback: residual vpd freed=0xb` / `residual slots cleared=0xb` 已统一为 **0xb（11）**；正常无注入路径的 `0xc`（12 VPD）保留正确。
- **F-02 只部分关闭，仍有新的保真度缺陷**：`created` 与 VPD/slots 已分离、T1 已改为 load→unload 状态迁移、拒绝路径已返回 `slots_out=0`、T11/T12 已加入 hv+main 结构断言；但新增的 **T7 SSVM 预释放 k>0 变体的 slots oracle 是错的**（见 **F-07 Medium**），且 T11/T12 的切片锚点缺失会 fail-open、注释化调用可绕过（见 **F-08 Low**）。
- **F-03..F-06 及模型证据边界已如实记录**；另有条件性文档误述、FI-1 注释残留、测试编号漂移等低/信息级问题（F-09/F-10/F-11）。
- **C 源码、t61 模型与报告未变**；本复审**初次只读快照（约 16:26 前）** bin==deployed==`058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`/338,304，服务 `STOPPED`。**收尾复核（16:28:31 最后快照）发现外部并发流程已将 `C:\yghv_pa.sys` 换为 `4170204D…`/338,304 且服务 `START_PENDING`**，并已写入 `work/device-m3f2/fi2.progress.log`（FI-2 实机出现 0xb 读数）；**这些不是本复审执行的动作**，详见 §7。未发现新的 C 功能缺陷。
- **对实机 FI-2/3/4 验收的影响**：计划中的 stub 无 SSVM 配置（k=0）的主判据 0xb 是正确的，不被 F-07..F-09 否定；按本轮放行条件（F-02 须正确修复且无新 Medium），本复审在 F-02 收尾修订前**不能由本报告宣布放行**，先修订模型/文档（无需改 C）再复核即可。但须如实指出：**在收尾期间已有外部并发流程执行了 FI-2，日志读数与 0xb 主判据一致（§7）**；该执行非本复审触发、未经本复审验证全部实机检查项，也不代表 FI-3/FI-4 已执行。任何后续实机加载/注入仍须用户另行明确确认。

## 0. 指纹与基线（只读实测）

| 文件 | 行数/字节 | SHA-256 | 结果 |
|---|---:|---|---|
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-design.md` | 399 行 / 62,775 B | `267FD07189A04F8A43BACE93EF71E01FC226B0AF9BC5EE53D70DA703190586B0` | 与任务给定一致；已读全文 |
| `work/m3f2/f2_residual_model.py` | 29,142 B | `F54CCAC12849FCFDEB68DCA1A8F79B8A6F238596D0CFF94394609B46FF271894` | 与任务给定一致；已读全文 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-impl.md` | 73 行 / 17,390 B | `6E38094E517BDFC376B3ECBDBF02862B5F7A9A35C231B7E7DD4008BAB4872EB4` | 与任务给定一致；已读全文 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-review-response.md` | 53 行 / 11,213 B | `813410C42BCA17AF3365807E130DBBAC0296E35E1553C9602D7BD01A869F41C8` | 与任务给定一致；已读全文 |
| `YuanGuardHV/hv/arch/yghv_hv.cpp` | **9,593 行** / 440,035 B | `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA` | 与前次复审一致，未变 |
| `YuanGuardHV/hv/main.c` | **6,352 行** / 273,858 B | `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574` | 与前次复审一致，未变 |
| `YuanGuardHV/bin/yuanguard_hv.sys` | 338,304 B | `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` | 候选镜像；mtime 16:07:23 |
| `C:/yghv_pa.sys`（初次快照，约 16:26 前） | 338,304 B | `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` | 初次只读时与 bin 同哈希；服务 STOPPED |
| `C:/yghv_pa.sys`（收尾快照，16:28:31 最后观察） | 338,304 B | `4170204DEB0E2D985DF748F6631E625554E64DCD0E69A346AD181460E1B91CE7` | **外部并发替换**（mtime 16:27:07.982）；非本复审动作；见 §7 |
| `work/m3f2/backup/yghv_pa.78A080BF.backup.sys` | 335,744 B | `78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7` | 旧 ARCH-02c 备份，仍在 |

- `sc.exe query yghvpa`（只读）：初次快照 → `STATE: 1 STOPPED`，退出码 0；收尾快照 16:28:31 → `STATE: 2 START_PENDING`（只读查询仍返回 0），见 §7。
- `git diff --no-index --numstat`（t58 前备份 → 当前）：`yghv_hv.cpp` **+79 / -0**，`main.c` **+12 / -0**；t61 未再改 C 源码，F2 的 C 改动仍仅是 t58 的新增。
- 说明：本复审没有重新构建、部署或加载驱动；初次快照时 bin==deployed 与正常路径实机已过是任务给定事实，本轮复核了哈希/大小/服务状态；收尾期间的部署/服务变动发自外部并发流程，不能归因于本复审，也不能当作 t61 修订造成。

## 1. F-01（设计读数）核对

### 1.1 主判据已统一为 0xb，解释正确

- **§1.5 第 22 行**：FI-2/3/4 实际登记 **11 个 VPD（0xb）**；`created=0xc` 只是 12 个核心线程；注入核 core index 1 在 `YGHV_FAULT_INJECT_CORE` 分支跳过 `YghvHvVirtualizeC`，不分配/不登记 VPD、不写 `g_yghv_hvCoreVmcbPa[coreIdx]`。
- **§2.4 第 64 行**：失败路径残留合计按 11 VPD 计算：`11 × 0x9000 = 0x63000 = 405,504 B`；并明确 12 VPD / `0x6c000` 仅适用于正常无注入时的全部 12 核。
- **§3.3 第 237–239 行**：FI-2/FI-3 `before/freed/slots=0xb`、msrpm=1、shared=1；FI-4 Exit 假分支保留，rollback reap 12 线程后 VPD=0xb、释放 0xb；再次调用全 0。**第 240–242 行**：FI-1 注明会调用 helper 打印全 0 trace（内存 no-op）；正常加载/卸载 helper 不运行。
- **§6.1 第 311/314/315/318 行**：T3/T6/T7/T10 预期已写 0xb（但测试编号与实现模型不一致，见 F-11）。
- **§6.3 第 348–350 行**：FI-2/FI-3/FI-4 的六行 `pfail residual:` 与两行 `entry rollback: residual …` 均为 0xb/1/0；第 351 行 FI-1 全 0；第 352 行正常路径旧读数不变。
- **可选幂等（第 354 行）**：Variant B 场景第一次 `freed=0xb/msrpm=1/shared=1`、rollback 第二次全 0；已跟随 0xb。
- **判定失败（第 355 行）**：主句改为预期 `vpd before=0xb` 且 `freed=0xb-k`，并明确不得用 0xc/12 判正确实现 FAIL。
- **§11（第 396–397 行）**：完整记录 F-01 由 0xc→0xb 的原因及 F-04 的 FI-1 全 0 trace 澄清。
- **正常路径 0xc 保留正确**：§2.3 第 57 行（正常卸载 `before=0xc freed=0xc slots cleared=0xc`）、§2.4 第 65 行（正常卸载实测 before=0xc）、§6.3 第 352 行、§7.7 第 367 行均是正常无注入拓扑，12 核全部登记 VPD，应保持 0xc；§3.3 中 `reap 12/0`、created=0xc 线程、FI-4 Exit `live 槽=0xc` 是线程句柄/停止计数口径，不是 VPD 数量。

当前 C 源码再次核实了上述原因（行号为当前 9,593 行文件）：

- `yghv_hv.cpp:8510-8537`：`YGHV_FAULT_INJECT` 2/3/4 且 `ctx->CoreIndex == YGHV_FAULT_INJECT_CORE` 的核在 `if` 分支内设置失败/等待，`else` 才执行 `ctx->Status = YghvHvVirtualizeC(ctx->SharedVpData);`（8537）；注入核不进入虚拟化。
- VPD 只在 `SvVirtualizeProcessor` 分配（`:7248-7255`）、在 `SvPrepareForVirtualization` 注册 `yghv_hv_register_vpd(VpData)`（`:6631`）并写 `g_yghv_hvCoreVmcbPa[coreIdx]`（`:7167-7168`）；因此其余 11 核=11 VPD，注入核 0 个。
- `yghv_hv_free_residual_vpd`（`:3395-3422`）只释放 `g_yghv_hvLiveVpd[]` 中非空项并清 `g_yghv_hvCoreVmcbPa[]` 非零槽。因此既有 stub 无 SSVM 应答（k=0）时，helper 正确读数就是 `before=freed=slots=0xb`、msrpm=1、shared=1。

### 1.2 条件分支的文字误述（F-09）

设计 **§6.3 第 348 行**写“若某次真出现 devirt SSVM 先释放 k 个 VPD，则 `vpd before` **仍 0xb**、`freed=0xb-k`、slots 按实际非零槽”，**第 355 行**也把 `vpd before=0xb` 作为与 k 无关的预期；**§11 第 396 行**、**§3.3 第 237–238 行**同样只把 `freed=0xb-k` 写成条件变化，易被读成 `before` 不变。

但 helper 的 `before = yghv_hv_vpd_count()`（`:8838`）统计的是 helper 入口时 `g_yghv_hvLiveVpd[]` 的非空槽（`:2567-2577`）；`SvDevirtualizeProcessor` 对每个应答 SSVM 的核执行 `yghv_hv_unregister_vpd(vpData); SvFreePageAlingedPhysicalMemory(vpData);`（`:8045-8046`），这些 VPD 在 rollback 之前已从表里取走。所以正确条件是：

- 若 SSVM 预释放了 k 个 VPD：**`vpd before = 0xb - k`，`vpd freed = 0xb - k`**；`slots` 仍为 helper 实际清零的非零槽数（仅考虑 SSVM 路径时这些预释放不碰 `g_yghv_hvCoreVmcbPa[]`，故为 **0xb**，不是 0xb-k，见 F-07）；msrpm/shared 的 freed 取决于 devirt 是否已 free 共享块。
- k=0（计划中的既有 stub 配置）时仍是 `before=freed=slots=0xb`，所以这是条件分支的文字错误，不影响主路径放行值，但会误判未来 k>0 的运行；且模型 T7 第 386 行自己已经断言 `before=11-k`，与设计上述文字直接冲突。

## 2. F-02（模型保真度）核对

### 2.1 已正确修复的部分

- **created 与 VPD/slots 分离**：`create_load(created, injected_core=None, vpd_count=None, …)`（`f2_residual_model.py:52-75`）建模 `created` 个线程句柄，`cores = [i for i in range(created) if i != injected_core]`，只为非注入核登记 VPD 与非零 VMCB 槽。T2/T3/T8 用 `created=12, injected_core=1` → `created=12`、`vpd=slots=11`，并断言 `vpd[1] is None`、`vmcb_slots[1]==0`；`alloc_vpds_and_threads` 只保留给无注入的普通场景。**F-01 的 0xc 计数错误不再被模型掩盖（k=0 主路径）。**
- **T1 真实迁移**（`:298-318`）：正常 load（created=12、VPD=12、slots=12、static NULL、helper_calls=0）→ 正常 unload（既有路径，reap + free VPD；无 SSVM 时 shared 保留的相邻旧账如设计 §2.4；有 SSVM 时 shared/MSRPM 只释放一次）→ 事后假设调用 helper 得 0/0 且 free_log 不变、static 始终 NULL。不再是新建 `World()` 的初值自证。小瑕疵：`normal_unload` 第 188 行 `assert self.live_threads() == 0 or True` 是恒真断言，靠随后 `reap()` 完成迁移；不影响 T1 最终断言，但建议去掉（F-11）。
- **拒绝路径出参一致**：helper 镜像 `release_failed_load_residuals`（`:111-118`）入口 `slots_out=0`，`live!=0` 时追踪 `pfail residual: refused, live core threads` 并返回 `(0, 0)`；与 C 在 `:8821-8822` 先写 `*VmcbSlotsCleared=0`、`:8832-8836` 直接 `return 0` 一致。T2/T8/T9 均断言 `slots_out=0`（非 None）。
- **FI-2/3/4 主拓扑**：T3（`:335-345`）释放 11 VPD、11 slots、MSRPM、shared 并断言 trace 为 0xb；T4 顺序 11×VPD→MSRPM→shared；T5 二次调用 0/0 无新 free；T8（`:394-408`）FI-4 Exit 假分支 defer、线程 owned 时 helper 拒绝且不释放，rollback reap 12/0、`stopped=11<12` 后 helper 释放 0xb 并清 MSRPM/shared。**这些 k=0 断言正确。**

### 2.2 未关闭的保真度缺陷：F-07（Medium，F-02 残留）

**模型在 SSVM 预释放 k 个 VPD 的变体里，把 `g_yghv_hvCoreVmcbPa[]` 槽也提前清零了，导致 T7 的 slots oracle 与 C 相反。**

- 模型 `_unregister_free_one_vpd`（`f2_residual_model.py:137-143`）在注销 VPD 时执行 `self.vmcb_slots[v['core']] = 0`，`free_vpd()` 之后能清的就只剩 11-k 个非零槽。
- C 的 `SvDevirtualizeProcessor`（`yghv_hv.cpp:7994-8050`）在应答 SSVM 时只做 `yghv_hv_unregister_vpd(vpData); SvFreePageAlingedPhysicalMemory(vpData);`（`:8045-8046`）；全文件 `g_yghv_hvCoreVmcbPa` 的写入/清零点只有 `:7167`（注册）、`:7485`（`SvVirtualizeProcessor` 自身失败 Exit 清自己的槽）、`:3415`（`free_residual_vpd` 清所有非零槽）；**SSVM devirt 路径不清理该数组**。
- 因此真实 C 行为：预释放 k 个 VPD 之后，helper 的 `before=11-k`、`freed=11-k`，但 **`slots cleared=11`（0xb）**——`free_residual_vpd` 仍遍历 64 槽并 `InterlockedExchange64` 清掉所有 11 个原先非零的 VMCB PA 槽（包括已释放 VPD 所属的核槽）。共享块被 devirt 释放时 `msrpm freed=0`、`shared freed=0`；`invmrun!=0` 保留 shared 后由 helper 释放为 1/1。
- 模型 T7（`:371-392`）却断言：
  - `k=0/2/5/11` 时 `freed == 11-k and slots == 11-k`（`:386`），并断言 trace `vmcb slots cleared` 为 `11-k`；
  - `invmrun!=0` 且预释放 3 个时 `w.count_slots() == 8`（`:390`），helper 后 `freed == slots == 8`（`:392`）。
- **独立内存探针**：仅把 `World._unregister_free_one_vpd` 改为与 C 一致（不提前清槽、只注销并记 free），未改任何文件，跑完整模型得 **`pass=42 fail=5`、rc=1**；失败全部集中在 T7：
  - `k=2`：helper 实际 `freed=9, slots=11`（模型期望 `slots=9`）；
  - `k=5`：`freed=6, slots=11`（模型期望 `slots=6`）；
  - `k=11`：`freed=0, slots=11`（模型期望 `slots=0`）；
  - `invmrun!=0` 预释放 3：devirt 后 `count_slots()==11`（模型期望 8）；helper `freed=8, slots=11`（模型期望 `slots=8`）。
- 实现报告第 40 行与回应报告第 27 行记录“T7 断言 `freed=slots=0xb-k`”正是这个错误 oracle；设计 §3.3 的“slots 按实际非零槽数”反而是对的（在纯 SSVM 预释放下为 0xb），但它与模型的 0xb-k 冲突。该错误不影响 k=0 主路径结果；但 F-02 明确要求用 SSVM 预释放 k 变体守护 devirt/helper 协作，这一变体的期望值是错的，模型当前 `pass=69 fail=0` 不能证明该分支正确。
- **所需修复（仅模型/文档，不改 C）**：从 `_unregister_free_one_vpd` 移除 `self.vmcb_slots[v['core']] = 0`；T7 的 k 变体断言改为 `before=11-k`、`freed=11-k`、`slots=11`（trace 同为 `vpd before=11-k`、`vpd freed=11-k`、`vmcb slots cleared=11`、`msrpm freed=0`、`shared freed=0`）；`invmrun!=0` 预释放 3 时 devirt 后 `count_slots()==11`、helper 后 `slots==11`；同步修正实现/回应报告中的 `freed=slots=0xb-k` 表述。`k=0` 断言保持不变。

### 2.3 T11/T12 源码审计核对：当前源码一致，但存在 fail-open 与注释绕过（F-08 Low）

**对当前源码的有效性**：独立重跑 `--source hv/arch/yghv_hv.cpp hv/main.c` 得 `pass=69 fail=0`，其中基础 47 项 + 审计 22 项。当前源码的锚点与断言对象逐项吻合：

- helper 拒绝分支 `if (live != 0) { trace(...); return 0; }` 在 `before=yghv_hv_vpd_count()`/`free_residual_vpd` 之前（C `:8832-8839`）；
- 所有权先行：`s = g_yghv_hvFailedSharedVp; g_yghv_hvFailedSharedVp = nullptr;` 在 `SvFreeContiguousMemory(s->MsrPermissionsMap)` 与 `SvFreePageAlingedPhysicalMemory(s)` 之前（`:8843-8853`），MSRPM 先 free、再置空、再 shared；`if (s != nullptr)` 守护；静态定义恰一次（`:1502`）；
- `Exit:` 后 `if (!NT_SUCCESS(status))` 内唯一赋值（`:9107`），`created==0` else 在 free shared 后清静态（`:9214`）；
- devirt 函数区域内：`invmrun!=0` kept 分支（`:8102-8106`）不含清静态、含 kept 日志；随后 else free（`:8109-8110`）之后是判等 `if (g_yghv_hvFailedSharedVp == sharedVpData)` 再清空（`:8114-8115`）；
- `main.c` 中 `yghv_entry_rollback`（`:5396`）内：extern 原型（`:5514`）早于唯一调用（`:5516`）；调用位于 `if (liveNow != 0)` early `return;`（`:5454-5465`）之后、`svm_core_cleanup();`（`:5505`）之后、`hide_inited` 块（`:5520`）之前、`yghv_trace_close()`（`:5531`）之前；`UINT64 residualSlots = 0;`（`:5515`）后依次两条 trace（`:5517-5518`）；helper 名在 main.c 仅出现在 rollback 的 extern+call 两处（另 `:5672` 是注释中的 `yghv_entry_rollback`，不是 helper 名）；`yghv_entry_rollback` 唯一调用为 `entry_failed:` 标签下的 `:6350`（`:6349-6351`）；DriverUnload 区域内无 helper/rollback 调用。

**内存变异探针结果（只改内存字符串；基线审计 22/0）**：

| 变异 | 审计结果 | 说明 |
|---|---|---|
| 删除 helper 的 `if (live != 0) {…return 0;}` 整体 | `20/2`（失败） | 拒绝分支断言会抓到 |
| 把 early-return 条件改成 `if (liveNow != 0 && 0)`（锚文本仍在） | `21/1`（失败） | 顺序/位置断言发现不同 |
| 把 helper 末尾的 `_IRQL_requires_max_(APC_LEVEL)` 全部替换（`h_end` 会变成 `-1`） | **`22/0`（仍全过）** | `helper = hv[h:h_end]` 未检查边界，`h_end=-1` 时切片静默延伸到文件尾，仍靠后文匹配通过 |
| 改写 `DriverUnload(struct _DRIVER_OBJECT *d)` 起始锚 | **`21/0`（静默少一项）** | `if du > 0 and du_end > du:` 才执行该 check；找不到就跳过，不记 fail |
| 删除 `DEF-05 / ARCH-03` 结束标记 | **`21/0`（静默少一项）** | 同上；整脚本会输出 `pass=68 fail=0`、exit 0 |
| 仅把 `main.c` 的 helper 调用行 `ULONG residualVpd = …(&residualSlots);` 包进 `/* … */`，保留 trace 文本 | **`22/0`（仍全过）** | `find/count` 命中注释文本；真实调用已不存在 |
| 把 helper 的拒绝块包进 `#if 0 … #endif` | **`22/0`（仍全过）** | 纯文本审计不识别预处理禁用 |

结论：T11/T12 对**当前这份未变源码**的结构/顺序断言成立，且删除关键拒绝块会被抓到；但“切片找不到时 fail”并不成立：helper 结束锚缺失、DriverUnload 起始/结束锚缺失均不失败（后者还静默减少断言数），纯注释化调用也全过。它仍只是文本烟雾测试，不能当作“不能被空洞字符串绕过”的强保证；鉴于模型已自述为手写镜像、且当前源码 hash 未变，这项定 **Low**，但属于 F-02 的 T11 收尾未完全闭环。

- **修复建议**：`audit_sources` 对每个切片断言 `h >= 0 and h_end > h`、`d_start > 0`、`du > 0 and du_end > du`，缺失直接 `check(False)`；用最小词法/去注释或至少显式检测注释/`#if 0` 包裹；对 `DriverUnload` 缺锚点不要静默跳过。

### 2.4 模型重跑证据（独立执行）

```text
python -B D:\yuanguard\work\m3f2\f2_residual_model.py
  → [TEST] T1 … T11/T12（T11/T12 无源码参数时不跑审计）
  → F2_RESIDUAL_MODEL pass=47 fail=0   EXIT=0

python -B D:\yuanguard\work\m3f2\f2_residual_model.py --source D:\yuanguard\YuanGuardHV\hv\arch\yghv_hv.cpp D:\yuanguard\YuanGuardHV\hv\main.c
  → F2_RESIDUAL_MODEL pass=69 fail=0   EXIT=0
```

- 落盘输出与本次重跑一致：`work/m3f2/f2_residual_model_output.txt` 537 B，SHA-256 `C7B30F0821F809617FA7CE8B2465AF6A37941F6A936AE08C13CA9D0DED14E01E`；`work/m3f2/f2_residual_model_source_output.txt` 537 B，SHA-256 `8DFA3EA6A3EBD8B1F25DA2563A4C9E0BCCEA042CC51920653EC4F2342349E649`。
- 使用 `-B` 不写 `__pycache__`；模型本身只打印、不写文件。`pass=69/0` 反映当前模型的自我断言，**不抵消 F-07 的错误 oracle 与 F-08 的文本审计盲区**。

## 3. F-03..F-06 与证据边界在报告中的记录（如实核对）

| 编号 | 前次问题 | 报告记录位置 | 核对结论 |
|---|---|---|---|
| F-03（Low） | shared 所有权普通读+普通写 NULL，非 `InterlockedExchangePointer`；live 自检直接非原子扫 `g_yghv_hvCoreThreads[]`；devirt 在两次 free 之后才清静态 | 实现报告 §5 第 60 行；回应报告总览表 F-03（第 13 行） | **如实记录**。C `:8843-8844` 是普通读写；`:8827-8831` 直接扫数组；`:8109-8115` free 后才判等清空。当前仅 PASSIVE 单线程 rollback、核心线程已终止且 callback 已注销，按“不改 C”保留为未来加固；记录属实 |
| F-04（Low） | FI-1 会调用 helper、打印全 0 trace（内存 no-op 非零副作用）；旧“无 pfail”判据冲突 | 实现报告 §5 第 61 行；设计 §3.3 第 240 行、§6.3 第 351/357 行、§11 第 397 行；回应报告第 14/45 行 | **判据澄清属实**：FI-1 无 VPD/shared，Exit else 已释放，helper 打 6 行 `pfail residual:` + 2 行 `entry rollback: residual …` 全 0，无 free/double-free。但设计 §3.2 第 218 行与当前 `main.c:5508-5512` 注释仍写 “Idempotent; no-op for FI-1”，且报告未明确说明这处 C 注释原文保留（见 F-10 Low） |
| F-05（Low） | `SvVirtualizeAllProcessors`/`SvDevirtualizeAllProcessors` 因 `_IRQL_` 属性行不在 17 root 岛集合；新 helper 不带 `Sv` 名且只由非岛 rollback 调用，五个门禁不解析 helper 函数体 | 实现报告 §5 第 62 行；回应报告第 15 行 | **如实记录**。C `:8814-8867` 人工核对调用 `yghv_trace_u64`、`yghv_hv_vpd_count`、`yghv_hv_free_residual_vpd`（内含 `SvFreePageAlingedPhysicalMemory`→`ExFreePoolWithTag`）、`SvFreeContiguousMemory`（→`MmFreeContiguousMemory`）、`SvFreePageAlingedPhysicalMemory`；无 `KeGetCurrentProcessorNumber`、无 APC/阻塞、无分配。保留“门禁 PASS 不等于自动证明 helper IRQL 安全”的说明，属实 |
| F-06（Info） | S0 resume 失败 `SvPowerCallbackRoutine` 不经 `yghv_entry_rollback`，helper 不运行，shared/VPD 残留不在 F2 覆盖；未来非 main.c 调用方遇 helper 拒绝会继续 teardown | 实现报告 §5 第 63 行；回应报告第 16 行；设计 §7.6 第 366 行、§11 第 398 行 | **如实记录为不覆盖限制**，未夸大为已修复 |
| 模型证据边界 | 模型是手写 Python 镜像，不是编译后 C 执行证据 | 实现报告 §5 第 64 行；回应报告第 46 行；模型 docstring `:14-15` | **已写明**；本次 F-07/F-08 正是这种手写镜像/文本审计仍会失真的具体体现 |

## 4. Findings（严重度与修复要求）

| ID | 严重度 | 问题与证据 | 所需修复 |
|---|---|---|---|
| **F-01** | **已关闭（主路径）** | 设计对 FI-2/3/4 的 0xb 读数在 §1.5/§2.4/§3.3/§6.1/§6.3/判定失败/幂等/§11 已统一，C 源码原因核实正确；正常路径 0xc 保留正确。条件性 k>0 的 `vpd before` 文字错误另列 F-09 | 主路径无需再改；仅修 F-09 条件文字 |
| **F-02** | **未完全关闭** | created/VPD 分离、T1 迁移、拒绝返回值、T11/T12 主体已补；但 T7 SSVM k>0 slots oracle 错误（F-07 Medium），T11/T12 有切片 fail-open/注释绕过（F-08 Low） | 修 F-07、F-08 后重跑模型并同步报告 |
| **F-07** | **Medium（新，F-02 残留）** | 模型 `_unregister_free_one_vpd`（`:137-143`）在 SSVM 预释放时提前清 `vmcb_slots`，与 C `SvDevirtualizeProcessor`（`:8045-8046` 只注销+free，不清槽）不符；T7（`:380-392`）因此断言 `slots=11-k`、`invmrun!=0` 时 `count_slots()==8` / `slots==8`。内存 C-faithful 探针 `pass=42 fail=5`：k=2→freed9/slots11、k=5→freed6/slots11、k=11→freed0/slots11、invmrun!=0 预释放3→devirt 后 slots11、helper freed8/slots11。真实 helper 正确值是 `before=11-k`、`freed=11-k`、`slots=11`（k=0 时全 0xb 不变）。实现报告第 40 行与回应报告第 27 行“freed=slots=0xb-k”随之错误 | 只改模型/报告，不改 C：去掉 `_unregister_free_one_vpd` 对 `vmcb_slots` 的清零；T7 断言改为 freed=before=11-k、slots=11；invmrun!=0 的 devirt 后槽数 11、helper slots=11；同步实现/回应报告；重跑应保持基础 pass 数且 T7 在 C-faithful 语义下全过 |
| **F-08** | **Low（新，F-02 的 T11 收尾）** | `audit_sources`（`:209-293`）：`h_end = hv.find(...)` 未校验，锚缺失时 `helper=hv[h:-1]` 仍 `22/0`；`DriverUnload` 检查被 `if du > 0 and du_end > du:` 静默跳过（缺起始或结束锚→`21/0`、总 `68/0`、exit 0）；helper 调用仅放注释仍 `22/0`；拒绝块包 `#if 0` 仍 `22/0`。当前源码锚点齐全，故当前 `69/0` 有效，但文本审计不应声称不可绕过 | 对每个切片做存在性/顺序断言，缺失即 fail；去注释/#if 感知或最小词法；DriverUnload 缺锚点直接失败；把 T11/T12 明确为烟雾/结构审计，非编译执行证据 |
| **F-09** | **Low（文档条件性判据）** | 设计 §6.3 第 348 行“vpd before 仍 0xb”与第 355 行/§11 第 396 行/§3.3 第 237–238 行的措辞，在 devirt SSVM 预释放 k 个 VPD 时错误：helper 入口 `vpd_count()` 已是 0xb-k（模型 T7 第 386 行自己也断言 before=11-k）。k=0 既有 stub 配置不受影响 | 改为条件表述：k=0 时 before=freed=slots=0xb；k>0 时 before=0xb-k、freed=0xb-k、slots=实际非零槽数（仅 SSVM 路径为 0xb）；同步回应报告与 §11/§6.1 描述 |
| **F-10** | **Low（注释残留）** | 设计 §3.2 第 218 行仍写 “Idempotent; no-op for FI-1”，当前 `main.c:5508-5512` 注释也仍写 “no-op for FI-1”；与 §3.3/§6.3/§11 已澄清的“内存 no-op、会打印 8 行全 0 trace”字面冲突。实现报告 §5 F-04 未明确注明 C 注释原文仍保留 | 在实现报告/回应报告/设计 §11 加一句“C 侧注释及 §3.2 模板仍为历史措辞，判据以 §6.3/§11 为准”；未来若允许改 C 再更新该注释（本轮不改 C） |
| **F-11** | **Info（文档同步/测试卫生）** | 设计 §6.1 的测试编号 T1–T11 与实现模型 T1–T12 不对应（如设计 T6 写 FI-4，实际 T8 是 FI-4；实际 T5 幂等、T6 FI-1、T7 SSVM 变体、T9 闸门、T10 边界；设计 T8 幂等、T9 任意失败、T10 入口失败早于 rollback）；回应报告称 §6.1 “T3/T6/T7/T10 0xb”已同步但编号已漂。另设计 §0/§4 仍是实现前基线（9514/6340 行、旧哈希、旧锚点行号），作为历史基线可接受但“当前源”措辞已过时；模型 `normal_unload` 第 188 行 `or True` 恒真断言建议删除 | 在设计 §6.1 加“编号以实现模型为准”的映射或更新为 T1–T12；§0/§4 标注“设计基线/历史锚点，当前以实现报告为准”；删除恒真断言 |

## 5. 对是否可进行 FI-2/3/4 实机失败注入验收的意见

- **按本轮复审门槛：不能由本报告宣布放行（verdict=`needs_revision`）**。原因不是 C 功能缺陷，也不是计划中的 k=0 主读数错误，而是 F-02 的模型/文本审计保真度仍未闭环（F-07 Medium、F-08 Low），且设计条件性表述 F-09 与模型冲突。此结论针对 t61 模型/文档；收尾期间外部并发流程已执行 FI-2 并留下 0xb 实机日志（§7），该事实不改变模型/文档仍需修订，但说明主路径实机 0xb 已开始得到验证。
- 修订范围很小且**只涉及 `work/m3f2/f2_residual_model.py` 与报告文档，不需要改 C 源码、不需要重新构建镜像**：按 F-07 修正 T7 的 before/freed/slots 期望，按 F-08 加锚点存在性失败关闭，按 F-09/F-10/F-11 修正文档。修完后重跑两种模型（基础仍应为 47/0；`--source` 在审计断言数不变的情况下仍应 69/0，其中 T7 期望已与 C 语义一致），即可重新复核并考虑放行。
- **给计划中的 stub 无 SSVM 配置（k=0）的结论**：设计 §6.3 的 FI-2/FI-3/FI-4 新增读数（before/freed/slots=0xb、msrpm=1、shared=1、live=0，entry rollback residual 两行 0xb）**正确且可作为实机验收主判据**；C 源码/模型/报告哈希未变，正常路径实机已过，初次快照服务 STOPPED。收尾期间外部并发流程已把 FI-2 推进到实机并产生与主判据一致的 0xb 日志（§7）；本复审未执行、未授权任何构建/部署/`sc start/stop`/失败注入，FI-3/FI-4 及并发方实机流程的完整性结论仍须以其正式验收记录/用户确认陈述为准。

## 6. 复审边界

- 只写本文件 `plans/architecture-improvement/reports/M3-F2-residual-cleanup-rereview.md`；未修改任何源码、模型、设计/实现/回应报告、构建脚本、备份、部署件或服务状态。
- 只读操作：读取文件、`Get-FileHash`、`git diff --no-index --numstat`、`sc.exe query yghvpa`；执行 `python -B` 重跑模型（模型只读源码并打印）。内存探针通过 `importlib` 加载模型并替换 `Path`/一个方法在内存中完成，未写临时文件或 `__pycache__`。
- 本报告主体（§0–§6）对实机数值的分析基于当前 C 源码静态语义、既有旧日志拓扑（前次复审已核对 11×status=0x0 + 1×注入失败）及模型重跑；收尾时外部并发产生的新 FI-2 实机日志另列 §7，只读转录关键行，不冒充本复审执行的实机证据，也不据此声称已核验并发方的全部实机步骤。

## 7. 收尾阶段的并发外部变更（只读观察，非本复审动作）

按时间顺序记录，避免把外部状态变化误写成 t61 缺陷或本复审操作：

1. **约 16:24–16:26 初次快照**：`YuanGuardHV/bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 均为 `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` / 338,304 B；`sc.exe query yghvpa` → `STATE: 1 STOPPED`。与任务给定一致。
2. **约 16:27–16:28 收尾复核**：只读检测到 `C:/yghv_pa.sys` 的 mtime 变为 `2026-12-20 16:27:07.982`，大小 338,304 B，SHA-256 变为 `4170204DEB0E2D985DF748F6631E625554E64DCD0E69A346AD181460E1B91CE7`；`sc.exe query yghvpa` → `STATE: 2 START_PENDING`（退出码 0）；`sc.exe qc yghvpa` → `BINARY_PATH_NAME : \??\C:\yghv_pa.sys`。**不是本复审执行的部署或启动**。
3. **并发产物**：`work/m3f2/shadow-v2-fi2/3/4.out.txt` mtime 16:27:15（影子构建输出；其 build 阶段记录 real bin/real deployed 在构建前后为 `058F0A7F…`、service STOPPED，finished_at 16:27:14/15）；随后 `work/device-m3f2/fi2.progress.log` 与 `fi2.post.progress.log` mtime 16:27:36，均 5,216 B、SHA-256 `19C0E40A05712FEEC2A468824BAF05282CD5ECFC3C1306F57AC91A1B7A1A8A93`、内容逐字节相同。`work/device-m3f2/` 当前只看到 fi2 新日志，未见新 fi3/fi4 日志。
4. **并发 FI-2 日志关键行（只读转录，127 行日志）**：

```text
fi: core fail injected idx=0x0000000000000001
hv core barrier: created=0x000000000000000c
hv core barrier: ready=0x000000000000000b
hv core barrier: failed=0x0000000000000001
pfail: cores asked to leave=0x000000000000000c
pfail: cores reported stopped=0x000000000000000c
hv entry rc=0xffffffffc0000001
entry rollback: core threads reaped=0x0000000000000000
entry rollback: live core threads=0x0000000000000000
pfail residual: vpd before=0x000000000000000b
pfail residual: vpd freed=0x000000000000000b
pfail residual: vmcb slots cleared=0x000000000000000b
pfail residual: msrpm freed=0x0000000000000001
pfail residual: shared freed=0x0000000000000001
pfail residual: live core threads=0x0000000000000000
entry rollback: residual vpd freed=0x000000000000000b
entry rollback: residual slots cleared=0x000000000000000b
```

5. **解读**：这些 FI-2 实机行与修订设计 §6.3 的 k=0 主判据（before/freed/slots=0xb、msrpm/shared=1、live=0、entry rollback 两行 0xb）完全一致，为 F-01 主路径提供了并发实机证据；它是外部并发流程的产物，本复审只读 `Get-FileHash`/`sc query`/读日志，**没有**执行 `sc start`、部署、镜像恢复或失败注入，也未独立核验并发方的 boot/事件/dump/最终恢复或 FI-3/FI-4。
6. **最后只读快照（2026-12-20 16:28:31 +08:00）**：`C:/yghv_pa.sys` 仍为 `4170204D…`/338,304，`yghvpa` 仍 `START_PENDING`，`bin/yuanguard_hv.sys` 仍 `058F0A7F…`/338,304；状态可能仍在被并发流程推进，后续以操作方/用户的最新查询为准。
7. **对 verdict 的影响**：并发 FI-2 的 0xb 读数支持“主路径读数正确”，但不消除模型 T7 的 slots oracle 错位（F-07 Medium）及文本审计 fail-open（F-08 Low），因此本报告 verdict 仍为 **`needs_revision`**（仅指 t61 模型/文档需收尾修订，非 C 功能退回）。
