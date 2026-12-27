# M3 F2 残留清理二次复审报告（t62 修订后；最终轻量只读核验）

- 日期：2026-12-20（Asia/Shanghai）
- 角色：`m3f2-rereview2`（独立只读复核；**只写本文件**，未改源码、模型、设计/实现/回应报告、构建产物、备份或服务）
- 上轮复审：`plans/architecture-improvement/reports/M3-F2-residual-cleanup-rereview.md`（199 行，SHA-256 `DC2BA4D31F20066D0C9CF20E1F44279774C8EA24D0515859AC499D9D54081F82`，verdict=`needs_revision`，未决 F-07 Medium、F-08 Low、F-09 Low、F-10 Low、F-11 Info；F-01 主路径已关闭）。
- 方法：核对实读哈希/行数；全文或定点审读修订模型、设计、实现/回应/复审回应；逐段对照当前 C 源码；独立重跑模型两种模式；重放现有变异探针并做不落盘的内存语义/变异探针。

## 结论（verdict）

**`pass`**（F-07..F-11 均已妥善处置；F-01..F-06 保持已关闭；未发现新的 High/Medium 未决问题）。

- **F-07 Medium — 已关闭**：C 的 SSVM devirt 只注销并释放 VPD，不清 `g_yghv_hvCoreVmcbPa[]`；模型已改为同语义。k=0 主路径仍为 `before=freed=slots=0xb`（11）；k>0 为 `before=freed=0xb-k`、`slots cleared=0xb`（11）。
- **F-08 Low — 已关闭（按文本烟雾审计范围）**：审计已剥注释/预处理/`#if 0`，所有切片锚点缺失即 fail；针对缺锚点、注释化调用、删除拒绝 `return 0`、注释化静态清零、`#if 0` 包裹拒绝块的内存探针全部失败。保留两项非阻塞备注（R-1/R-2）。
- **F-09 Low — 已关闭**：设计 §3.3/§6.3/§11 与回应报告统一按 k=0 / k>0 条件表述，并明确不得把 k>0 的 before 写成仍 0xb。
- **F-10 Low — 已关闭**：设计 §3.2、实现报告 §5、复审回应报告均注明 C 侧 “Idempotent; no-op for FI-1” 注释原文保留，内存 no-op 与全 0 trace 判据以 §6.3/§11 为准；实现报告已补 F-10 说明。
- **F-11 Info — 已关闭**：设计已加测试编号对齐 T1–T12 覆盖说明、§0/§4 历史基线标注；模型删除 `or True` 恒真断言并改为真实 assert；报告基线/计数更新。
- **C 源码与镜像未变**：`yghv_hv.cpp` 9593 行 `4675CFF8…`、`main.c` 6352 行 `8896A8CF…`；`bin/yuanguard_hv.sys` == `C:\yghv_pa.sys` == `058F0A7F…` / 338,304 B；`yghvpa` 实时 `STATE: 1 STOPPED`（`WIN32_EXIT_CODE: 0`）。

## 1. 指纹与基线（本复审实读）

| 对象 | 行数/字节 | SHA-256 | 结果 |
|---|---:|---|---|
| `YuanGuardHV/hv/arch/yghv_hv.cpp` | 9,593 行 / 440,035 B | `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA` | 与派单基线一致；未改 |
| `YuanGuardHV/hv/main.c` | 6,352 行 / 273,858 B | `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574` | 与派单基线一致；未改 |
| `work/m3f2/f2_residual_model.py` | 501 行 / 32,848 B | `2752ED59395F72A9961EBDB4A1B9B70B5476198CADCD32C6A3B63D68531875F9` | t62 修订版 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-design.md` | 411 行 / 67,702 B | `D973D74AEF7F1BEF9B5F25EC9CEEF3D98C474311DAE6A71400C024D215A6B0DD` | t62 修订版 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-impl.md` | 74 行 / 19,377 B | `0FBEBC4F599D95B291FFBD65EFCA5532BE710103A9E58F092649547D9DDE2CF1` | t62 更新版 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-review-response.md` | 54 行 / 11,702 B | `5C697F5662C808A50731AC9D693E0896B3108FE2EEA7FD7C59D5E6A807FC4C0B` | t62 更新版 |
| `plans/architecture-improvement/reports/M3-F2-residual-cleanup-rereview-response.md` | 76 行 / 12,623 B | `B077BAE39395E02EA82A693343A0B1BB48E606ADA19A1020F89EEE1371208BA7` | t62 新增版 |
| `YuanGuardHV/bin/yuanguard_hv.sys` | 338,304 B | `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` | 候选镜像；mtime 16:07:23.6 |
| `C:\yghv_pa.sys`（部署件） | 338,304 B | `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D` | 与 bin 同哈希；mtime 16:07:23.6 |
| `work/m3f2/f2_residual_model_output.txt` | 12 行 / 537 B | `C7B30F0821F809617FA7CE8B2465AF6A37941F6A936AE08C13CA9D0DED14E01E` | 基础输出；未变 |
| `work/m3f2/f2_residual_model_source_output.txt` | 12 行 / 537 B | `79D105E596922DE6F8620F4564596EC8BE92CBFEAB2F77B55F9D0B81B2977448` | `--source` 输出；未变 |

- `sc.exe query yghvpa` 返回 `SERVICE_NAME: yghvpa`、`TYPE: 1 KERNEL_DRIVER`、`STATE: 1 STOPPED`、`WIN32_EXIT_CODE: 0`，退出码 0。
- 复审全程只做只读查询与 `python -B` 重跑/内存探针；未执行构建、部署、`sc start/stop`、commit/push。

## 2. F-07（Medium，F-02 残留）：已按 C 行为修复

### 2.1 当前 C 源码核对

- 注入核：`yghv_hv.cpp:8510-8537` 的 `YGHV_FAULT_INJECT` 2/3/4 分支在 `ctx->CoreIndex == YGHV_FAULT_INJECT_CORE` 时只设置失败，`else` 才调用 `YghvHvVirtualizeC`；故 FI-2/3/4 的 `created=12` 进程中注入核不登记 VPD/slot，其余 11 核 = 0xb。
- VPD 注册与槽写在 `SvPrepareForVirtualization` 路径 `:7163-7170`；计数 `yghv_hv_vpd_count` `:2567-2577` 统计 `g_yghv_hvLiveVpd[]` 非空项。
- `SvDevirtualizeProcessor`（`:7994-8050`，SSVM 分支 `:8045-8046`）只执行 `yghv_hv_unregister_vpd(vpData); SvFreePageAlingedPhysicalMemory(vpData);`，**不清 `g_yghv_hvCoreVmcbPa[]`**。
- `SvDevirtualizeAllProcessors`（`:8064-8118`）：`invmrun != 0` 只打 `devirt: shared vpd kept`；否则释放 shared/MSRPM 并在 `:8114-8115` 判等清 `g_yghv_hvFailedSharedVp`。
- `yghv_hv_free_residual_vpd`（`:3395-3422`）：`:3401-3411` 原子取走所有非空 VPD 并计数释放；`:3413-3417` 对所有 64 槽 `InterlockedExchange64(&g_yghv_hvCoreVmcbPa[i], 0)` 计非零槽。因此 SSVM 预释放的 VPD 虽已从 VPD 表消失，其 VMCB PA 槽仍在，helper 最后仍清全部 11 个槽。
- `yghv_hv_release_failed_load_residuals`（`:8814-8867`）：`:8821-8822` 出参先置 0；`:8838` `before` 取 `vpd_count()`；`:8839` 调 `free_residual_vpd`；`:8843-8844` 取走静态共享指针并先清空；`:8845-8855` 先 MSRPM 后 shared；`:8857-8862` 打印 6 行；`:8864-8865` 写出 `slots`、返回 `freed`。
- 失败 Exit（`:9102-9107`）在 `!NT_SUCCESS(status)` 内登记静态共享块；`created==0` else（`:9207-9215`）释放后置 NULL；真实 `live != 0` 在 `:8832-8836` 拒绝返回 0。

### 2.2 修订模型与独立验证

- `work/m3f2/f2_residual_model.py:137-145` 的 `_unregister_free_one_vpd` 已移除 `self.vmcb_slots[...] = 0`，只清 VPD 注册项并记 free（注释明确 C `:8045-8046` 只 unregister+free）；槽仅由 `World.free_vpd()`（`:81-90`）或最终 helper 镜像清零。
- T7（`:427-448`）：对 `k ∈ {0,2,5,11}` 断言 devirt 后 `count_vpd()==11-k` **且 `count_slots()==11`**；helper 后 `freed == 11-k and slots == 11`、`count_slots()==0`，trace 的 `vpd before/vpd freed` 为 `11-k`、`vmcb slots cleared` 为 11、`msrpm/shared freed` 为 0；`invmrun!=0` 预释放 3 时 devirt 后 VPD=8、slots=11、静态保留，helper `freed=8/slots=11/msrpm=1/shared=1`。
- 独立内存探针（import 修订模型，只读调用，未写临时文件）复现：

| 条件 | devirt 后 `(VPD, slots, static保留, msrpm_live, shared_live)` | helper 返回 `(freed, slots)` | trace 尾部 `(before, freed, slots, msrpm, shared, live)` |
|---|---|---|---|
| `invmrun=0, k=0` | `(11, 11, false, 0, 0)` | `(11, 11)` | `(11, 11, 11, 0, 0, 0)` |
| `invmrun=0, k=2` | `(9, 11, false, 0, 0)` | `(9, 11)` | `(9, 9, 11, 0, 0, 0)` |
| `invmrun=0, k=5` | `(6, 11, false, 0, 0)` | `(6, 11)` | `(6, 6, 11, 0, 0, 0)` |
| `invmrun=0, k=11` | `(0, 11, false, 0, 0)` | `(0, 11)` | `(0, 0, 11, 0, 0, 0)` |
| `invmrun=1, k=3` | `(8, 11, true, 1, 1)` | `(8, 11)` | `(8, 8, 11, 1, 1, 0)` |

- 反向灵敏度探针：仅在内存把 `_unregister_free_one_vpd` 换回旧错误实现（提前清槽），`k=2` devirt 后 slots 变 9，helper 返回 `(9,9)`，与正确 oracle 的 `(9,11)` 不符；说明 T7 的新断言能拒绝旧错误。
- k=0 主路径不变：T3 仍断言 live==0 时 freed=slots=11、MSRPM/shared 各 1；T4 顺序 11×VPD→MSRPM→shared；T8 FI-4 假分支 rollback 后 0xb；T9/T10 未被削弱。
- 结论：**F-07 已忠实于 C 修复，k=0 仍全 0xb。**

## 3. F-08（Low）：审计 fail-open 修复与探针

### 3.1 代码核对

- `work/m3f2/f2_residual_model.py:211-253` `_strip_comments_directives`：移除 `//` 行注释、`/* ... */` 块注释、预处理行及 `#if 0` 至匹配 `#endif` 整块（含嵌套），其余返回；`audit_sources`（`:255-349`）对 hv/main 去注释后再做结构断言。
- 明确被执行并 fail-closed 的锚点/结构：helper 起止（`:264-266`）；拒绝花括号块及其必须早于 `before=vpd_count()`/`free_residual_vpd`（`:268-274`）；直接扫描线程数组（`:275`）；取走静态→清静态→MSRPM free→null→shared free 顺序及 `if (s != nullptr)` 守护、静态仅定义一次（`:276-284`）；Exit 的 `g_yghv_hvFailedSharedVp = sharedVpData` 唯一且位于 `Exit:` 后的 `!NT_SUCCESS` 块内、created==0 else free 后清静态（`:287-297`）；devirt 起止锚点（`:300-303`）；kept/free/guard-scoped clear 顺序与 kept 分支无 clear（`:304-316`）；main rollback 起止、原型、零初值、唯一调用、在 `liveNow!=0` early return 后/`svm_core_cleanup` 后/hide 前/trace_close 前、trace 顺序、helper 名仅两处、rollback 唯一调用与 `entry_failed` 唯一调用者（`:318-343`）；DriverUnload 起止锚点存在性及去注释后无 helper/rollback 调用（`:344-349`）。
- 缺锚点不再被 `if` 跳过；注释化或 `#if 0` 去除后锚点消失会记 fail。文本审计边界已明确（模型 docstring `:14-15`、回应报告第 45 行、实现报告 §5 第 64 行）。

### 3.2 独立重跑与现有探针重放

```text
python -B D:\yuanguard\work\m3f2\f2_residual_model.py
  → F2_RESIDUAL_MODEL pass=47 fail=0   EXIT=0
python -B D:\yuanguard\work\m3f2\f2_residual_model.py --source D:\yuanguard\YuanGuardHV\hv\arch\yghv_hv.cpp D:\yuanguard\YuanGuardHV\hv\main.c
  → F2_RESIDUAL_MODEL pass=70 fail=0   EXIT=0
```

当前源码独立 `--source` 得 70/0，其中基础 47 项 + 审计 23 项（相对 t61 的 22 项多 1 项锚点存在性检查）；与保存输出最后一行一致。

重放 `work/m3f2/mutations/` 现有副本（`python -B f2_residual_model.py --source <mut hv> <mut main.c>`；未改任何文件）：

| 探针副本 | 本复审实测 | t62 记录 | 说明 |
|---|---|---|---|
| `p1_helper_end_anchor` | exit 1；`pass=64 fail=6` | 同 | 缺 helper 结束锚点被拒 |
| `p2_devirt_anchor` | exit 1；`pass=67 fail=3` | 同 | devirt 锚点缺失被拒 |
| `p3_driverunload_start_anchor` | exit 1；`pass=68 fail=2` | 同 | DriverUnload 起始锚点缺失被拒 |
| `p4_driverunload_end_anchor` | exit 1；`pass=68 fail=2` | 同 | 结束锚点缺失被拒 |
| `p5_call_commented` | exit 1；`pass=64 fail=6` | 同 | 注释化 helper 调用被拒 |
| `p6_refusal_if0` | exit 1；`pass=68 fail=2` | 同 | `#if 0` 包裹拒绝块被拒 |
| `p7_clear_commented` | **exit 0；`pass=70 fail=0`** | t62 汇总误记为 `p7_clear_commented` exit 1 / 69:1 | 该 hv/main 副本与原始源码同哈希，是未变异的基线副本，非有效变异 |
| `p7b_clear_commented` | **exit 1；`pass=69 fail=1`** | 回应报告第 44 行记 exit1/69:1 | `g_yghv_hvFailedSharedVp = nullptr;` 被注释化，被取走→清空顺序断言拒绝；文件哈希 `3CBD914C…` / 440,041 B |

- 独立内存探针（不落盘；monkeypatch `Path` 提供内存源码文本，计数清零后调用真实 `audit_sources`）：原始源码 `pass=23 fail=0`；删除 helper 结束锚点得 `17/6`；仅注释 main 调用得 `17/6`；仅删拒绝分支 `return 0;` 得 `22/1`；仅注释 helper 静态清零得 `22/1`；`#if 0 … #endif` 包拒绝块得 `21/2`。均符合 fail-closed 预期。
- 结论：**F-08 在声明的文本烟雾审计范围已修复；当前真实源码 70/0 不是错误 oracle 或审计静默跳过造成。**

### 3.3 非阻塞备注（不构成新的 High/Medium，不推翻 pass）

- **R-1（Low，已知文本审计边界）**：`audit_sources` 只识别形如 `#if 0` 的字面条件（正则 `#\s*if\s+0\b`）一类禁用块，不解析任意条件表达式/宏；独立内存探针把拒绝块包进 `#if (0)`、`#if 0L`、`#if !1`、`#if defined(YGHV_NEVER_DEFINED)` 后仍得 `pass=23 fail=0`。它也不能检出锚点文本仍在但语义已变的修改（如条件加 `&& 0`）。这与报告已声明的“手写镜像/文本烟雾审计，不是编译 C 执行证据、不证明不可绕过”一致，故按已知残余限制记录；若未来要求防任意预处理绕过，应对真实翻译单元运行 C 编译/预处理器+结构测试，而不是靠文本 `find`。当前 C 源哈希独立确认未变。
- **R-2（Info，探针证据记账）**：`work/m3f2/t62-audit-mutation-probes.txt:7` 把 `p7_clear_commented` 记为 `exit=1 … pass=69 fail=1`，但现存 `mutations/p7_clear_commented.hv.cpp` 与原始 `yghv_hv.cpp` SHA-256 同为 `4675CFF8…`（main 同为 `8896A8CF…`），重放实际 `70/0 exit0`；真正检出的是 `p7b_clear_commented`（`69/1 exit1`，文件哈希 `3CBD914C34273DCA80B297D4B873CC8DABA916676D3CE510BC4856189C30AEB1`）。回应报告正文已正确写 `p7b`，仅汇总台账第 7 行标签陈旧/错配；属证据索引/记录标注问题，非模型或源码缺陷。本复审只读不改该 work 文件，建议记录维护方后续把台账第 7 行更正为 `p7b_clear_commented` 或移除无效 `p7` 副本。

## 4. F-09 / F-10 / F-11 文档与模型核对

### 4.1 F-09（Low，条件性读数）— 已关闭

- 设计 §3.3 第 241–243 行：FI-2/FI-3 明确 k=0 `before=0xb、freed=0xb、slots=0xb、msrpm=1、shared=1`；k>0 `before=0xb-k、freed=0xb-k、slots cleared=0xb`；SSVM 已 free shared/MSRPM 时 freed 计 0，invmrun!=0 保留时按 helper 实际释放计。FI-4 行明确 0xb VPD 全释放、live 槽 0xc 是线程数。
- 设计 §6.3 第 353–355、360 行：FI-2/FI-3 按 k=0 / k>0 分述，FI-4 k=0 0xb；判定失败处明确 k=0 的 0xb 与 k>0 的 `0xb-k`/slots=0xb，并注明“k>0 时也不能把 before 写成仍 0xb”。
- 设计 §11 第 401、405–407 行同步；`M3-F2-residual-cleanup-rereview-response.md` 第 11–13、21、52–54 行、实现报告第 40、65 行、`M3-F2-residual-cleanup-review-response.md` 顶部与相关条目均改妥；旧 `freed=slots=0xb-k` 措辞仅作为历史或错误警示出现。
- 独立探针与 docs 检索一致，k=0 仍全 0xb，无残留字面冲突（普通 `0xc` 仅保留给正常无注入 12 VPD）。**F-09 已关闭。**

### 4.2 F-10（Low，注释保留说明）— 已关闭

- 设计 §3.2 第 232 行新增“注释保留说明（t62/F-10）”：C 模板注释原文（含 “Idempotent; no-op for FI-1”）在 `main.c:5508-5519` 原样保留、不改 C；其仅指内存语义，FI-1 仍调用 helper 并打印全 0 的 6 行 `pfail residual:` + 2 行 `entry rollback: residual ...` trace，判据以 §6.3/§11 为准。
- 当前 `main.c:5508-5519` 实读原文仍为 `Idempotent; no-op for FI-1 and for failures before YghvHvEntry.`，后接 helper 调用；与说明吻合。设计 §11 第 408 行、实现报告 §5 F-04（第 61 行）及 t62 摘要（第 65 行）、复审回应报告第 14、51 行均有记录。模型 T6（`:416-425`）验证 FI-1 helper 0/0 无 free 且输出全零 trace。**F-10 已关闭（仅文档澄清，按约束不改 C 注释）。**

### 4.3 F-11（Info，编号/旧基线/恒真断言）— 已关闭

- 设计 §0 第 10 行与 §4 第 282 行已把 9514/6340、旧哈希与旧行号标为“设计前基线（历史锚点）”，并指向实现后源码/实现报告；§6.1 第 313–324 行新增 T1–T11→模型 T1–T12 编号对齐与实际模型覆盖清单（含 T7 新语义、T11/T12 为文本烟雾审计的边界）。
- 模型 `World.normal_unload`（`:189-202`）现为 `self.reap()` 后真实 `assert self.live_threads() == 0, 'normal unload must reap all core threads before freeing'`；全文不再有可执行的 `or True`（设计/报告中的出现均为历史修订记录）。
- 实现/回应报告已更新基础 `pass=47 fail=0`、`--source pass=70 fail=0` 与新哈希；保存输出哈希与本复审重跑一致。**F-11 已关闭。**

## 5. 历史 findings 状态总表

| ID | 上轮严重度 | 状态 | 本轮核验 |
|---|---|---|---|
| F-01 | High | 保持已关闭 | 主路径 0xb 设计全篇统一；k=0 模型保持 11/11/11；C 拓扑复核 0xb |
| F-02 | Medium | 已关闭 | F-07/F-08/F-11 收尾完成；created 与 VPD 分离、T1 迁移、拒绝出参、审计均保持 |
| F-03..F-06 | Low/Info | 保持已关闭 | 作为既有设计限制如实记录（单线程 PASSIVE、FI-1 全零 trace、门禁不覆盖 helper、S0 resume 不覆盖）；本轮未发现新 C 缺陷 |
| F-07 | Medium | **已关闭（本轮修复）** | 模型 `_unregister_free_one_vpd` 不清槽；T7/独立探针 before=freed=11-k、slots=11；k=0 全 0xb |
| F-08 | Low | **已关闭（本轮修复，烟雾范围）** | 去注释/预处理/`#if 0`，锚点存在性 fail-closed；现有有效探针＋独立内存探针检出；残余模式级边界见 R-1 |
| F-09 | Low | **已关闭（本轮修复）** | §3.3/§6.3/§11 与回应报告条件式表述正确，禁止 k>0 before 仍 0xb |
| F-10 | Low | **已关闭（本轮修复）** | §3.2/§11/实现与回应报告注明 C 注释原文保留、FI-1 全 0 trace 判据 |
| F-11 | Info | **已关闭（本轮修复）** | §6.1 编号对齐、§0/§4 历史标注、`or True` 删除且真实 assert |

## 6. 未决问题与复审边界

- 未发现新的 High/Medium 未决问题；无需 `needs_revision`。F-07..F-11 均标记 resolved；仅 R-1（Low 已知文本审计界限）、R-2（Info 台账标签）为非阻塞备注，不要求本轮改 C 源码/模型/镜像。
- 未改源码/模型/构建/部署；未重建、未重新运行静态门禁脚本或 docs 检查器（本轮只做轻量只读终验：哈希/行数、源码/模型/文档审读、两种 `python -B` 重跑、现有探针重放、内存探针）。
- 证据边界：模型是手写 Python 镜像，T11/T12 是文本结构烟雾审计，不是编译后 C 执行证据；本复审不重新验证 FI-2/3/4 实机步骤/日志，只确认 t62 模型/文档相对于当前未变 C 源码的保真度与处置完整；实机验收以既有/操作方正式记录为准。
