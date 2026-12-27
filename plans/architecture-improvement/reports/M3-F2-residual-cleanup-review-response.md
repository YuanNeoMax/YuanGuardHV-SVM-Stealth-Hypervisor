# M3 F2 复审修订回应（t61 / fi-impl）

- 日期：2026-12-20（本地）；任务 t61（attempt 2，attempt_id 0d8dc952-e9d7-4819-adfc-77fe27ea9f89）。
- **后继修订（t62）**：二次复审 `M3-F2-residual-cleanup-rereview.md` 指出 F-07..F-11；本文件为 t61 历史记录，其中 `freed=slots=0xb-k` 措辞与 pass=69 等已被 t62 修订取代——**以 `M3-F2-residual-cleanup-rereview-response.md`、修订后的模型（`2752ED59…`，基础 47/0、`--source` 70/0）及设计/实现报告为准**。
- 对应复审：`plans/architecture-improvement/reports/M3-F2-residual-cleanup-review.md`（m3f2-review，169 行，verdict=needs_revision；C 源码静态复审通过）。
- **未改 C 源码/镜像**：`YuanGuardHV/hv/arch/yghv_hv.cpp` 仍 `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA`/9593 行；`YuanGuardHV/hv/main.c` 仍 `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574`/6352 行；`bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 实读均 `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`/338,304；`yghvpa STOPPED`。本任务只改 `plans/architecture-improvement/reports/M3-F2-*.md`、`work/m3f2/f2_residual_model.py` 及其输出/备份。未部署、未 `sc start/stop`、未 commit/push。

## 处置总览

| ID | 严重度 | 复审结论 | 本次处置 | 状态 |
|---|---|---|---|---|
| F-01 | High | 设计预期 0xc 错误（注入核无 VPD，实际 11=0xb） | 修订设计 §1.5、§2.4、§3.3、§6.1、§6.3 及判定失败判据为 0xb / 0xb-k，新增 §11 修订记录；实现报告同步数量澄清 | 已修订（文档/验收判据） |
| F-02 | Medium | 模型保真度：线程数=VPD 数、T1 自证、T11 弱、拒绝路径 None | 重写 `work/m3f2/f2_residual_model.py`：created 与 VPD/slots 分离（FI-2/3/4=created 12、vpd/slots 11）、T1 真实 load→unload→post helper、拒绝返回 slots_out=0、T11/T12 hv+main 结构/顺序断言；重跑基础 47/0、`--source` 69/0；实现报告更新 | 已修订并重跑 |
| F-03 | Low | 普通读写 NULL / live 自检直接扫数组 / devirt free 后清静态（当前单线程 PASSIVE 安全，未来加固） | 按复审“不改 C 源码”，仅写入实现报告 §5 限制；建议未来改 `InterlockedExchangePointer`/先判等清静态再 free、live 自检注明单线程前提 | 记录（未改 C） |
| F-04 | Low | FI-1 会调用 helper 并打印全 0 trace（内存 no-op） | 实现报告 §5 澄清旧判据；设计 §3.3/§6.3/§11 标注 FI-1 预期全 0 `pfail residual:` + `entry rollback: residual ...`；判据改为“无旧 `pfail:` 非零 deferred 行、无 refused、无非零 residual freed” | 文档澄清（未改 C） |
| F-05 | Low | helper 不在 17 root 岛门禁覆盖范围；人工核对仅 PASSIVE 安全调用 | 实现报告 §5 写明门禁不解析 helper 函数体，保留人工核对清单（仅 trace_u64/vpd_count/free_residual_vpd→ExFreePoolWithTag/SvFreeContiguousMemory→MmFreeContiguousMemory/ SvFreePageAlingedPhysicalMemory；无 KeGetCurrentProcessorNumber/APC/分配） | 记录（未改 C/门禁） |
| F-06 | Info | S0 resume 失败不经 rollback 不覆盖；未来非 main.c 调用方拒绝时可能继续 teardown | 实现报告 §5 保留限制；设计 §7.6/§11 声明；本次不改 C | 记录 |

## F-01 具体修订（设计文档）

- 原因（`yghv_hv.cpp:8510-8537`）：FI-2/3/4 的注入核 core index 1 在 `YghvHvCoreThread` 的 `if (ctx->CoreIndex == YGHV_FAULT_INJECT_CORE)` 分支直接失败/等待，**跳过 `YghvHvVirtualizeC(ctx->SharedVpData)`**（该调用在 `:8537`，分支 `:8511-8536` 之后不执行）→ 从未进入 `SvVirtualizeProcessor`/`SvPrepareForVirtualization`，不分配 VPD（分配在 `:7248-7255`，当前行 `:7249` 实读）、不登记 `g_yghv_hvLiveVpd[]`（`yghv_hv_register_vpd` 调用 `:6631`）、不写 `g_yghv_hvCoreVmcbPa[coreIdx]`（`:7167`）。创建的 12 个线程中只有其余 **11 核**登记 VPD/slots。既有 `work/device-fi/fi2|fi3|fi4.progress.log` 有 11×`status=0x0` + 1×`status=0xc0000001` 佐证。
- 修订后预期（既有 stub 无 SSVM 应答，k=0）：`pfail residual: vpd before=0xb`、`vpd freed=0xb`、`vmcb slots cleared=0xb`、`msrpm freed=0x1`、`shared freed=0x1`、`live core threads=0x0`；`entry rollback: residual vpd freed=0xb`、`entry rollback: residual slots cleared=0xb`。若 devirt 的 SSVM 分支预先释放 k 个 VPD，则 freed=0xb-k、slots=实际非零槽数。判定失败改为“未出现预期 vpd before=0xb 且 freed=0xb-k”，明确不得用 0xc/12 判正确实现 FAIL。
- 同步位置：设计 §1.5（覆盖范围/数量原因）、§2.4（残留合计 11 VPD=0x63000=405,504B；12 VPD/0x6c000 仅正常无注入）、§3.3 场景表（FI-2/3/4 行 VPD=0xb、freed/slots=0xb，FI-1 行注明会调用 helper 打印全 0）、§6.1 模型预期（T3/T6/T7/T10 0xb）、§6.3 验收表与判定失败/幂等行、新增 §11 修订记录。设计行号锚点/源码不改，报告内对 `yghv_hv.cpp:8510-8537` 等引用保持可解析，未改 docs 不触发 docs_check。

## F-02 模型修订（`work/m3f2/f2_residual_model.py`，SHA-256 `F54CCAC12849FCFDEB68DCA1A8F79B8A6F238596D0CFF94394609B46FF271894`）

- 备份旧模型：`work/m3f2/backup/f2_residual_model.py.t58pre.bak`（`8CF27669407E0354F5F98D5A32648CF5695042DB1FE3162D802F065965C3953E`）。
- **线程/VPD 分离**：`create_load(created, injected_core=None, vpd_count=None, ...)` 建模 created 个线程句柄，注入核不登记 VPD/不写 VMCB 槽；FI-2/3/4 场景用 `create_load(created=12, injected_core=1)` → VPD/slots=11（0xb）。T3 断言 freed=11/slots=11 且 trace `vpd before=0xb`/`vpd freed=0xb`/`vmcb slots cleared=0xb`、注入核 core1 `vpd[1] is None`/slot1==0；T7 FI-2/3 断言 freed=0xb，并加 SSVM 预释放 k=0/2/5/11 变体（**t62/F-07 更正**：SSVM 只注销/释放 VPD，不清 `CoreVmcbPa[]`）→ helper before=freed=0xb-k、**slots cleared 仍=0xb**、无 shared double free、trace msrpm/shared freed=0；invmrun!=0 变体（预释放 3）断言 devirt 保留 shared/静态且 11 槽仍非零、helper 释放 8 VPD、**slots cleared=0xb** + MSRPM + shared；T8 FI-4 断言 reap 后释放 0xb（stopped 最终=11<waitFor=12）。
- **T1 真实迁移**：正常加载（created=12 无注入 → 12 VPD/12 slots，static NULL、helper_calls=0）→ 正常卸载（DriverUnload 既有路径，不调用 helper，static 始终 NULL、VPD 既有路径释放）→ 事后假设调用 helper：freed=0/slots=0、free_log 不变（静态 NULL 无残留）；另含 normal unload SSVM 分支 shared/MSRPM 只释放一次、static NULL；FI-1 created==0 failure Exit 释放 shared/MSRPM 并清静态。
- **拒绝路径出参一致**：`live != 0` 时 helper 返回 `(0, 0)`（对应 C 入口把 `*VmcbSlotsCleared=0` 并 `return 0`），T2/T8/T9 断言 freed=0 且 slots_out=0（不是 None）。
- **T11/T12 `--source` 审计（hv + main）**：
  - helper：`if (live != 0)` 分支块内必须同时有 `pfail residual: refused, live core threads` 与 `return 0;`；位于 `before = yghv_hv_vpd_count();` 与 `freed = ...yghv_hv_free_residual_vpd` 之前；扫描 `g_yghv_hvCoreThreads[]` 的循环/判定存在。
  - 所有权/顺序：`s = g_yghv_hvFailedSharedVp;` 之后必须先找到 `g_yghv_hvFailedSharedVp = nullptr;`，再 `SvFreeContiguousMemory(s->MsrPermissionsMap);` → `s->MsrPermissionsMap = nullptr;` → `SvFreePageAlingedPhysicalMemory(s);`；`if (s != nullptr)` 在 MSRPM free 之前。
  - 静态指针定义恰为一次 `static PSHARED_VIRTUAL_PROCESSOR_DATA g_yghv_hvFailedSharedVp = nullptr;`；`g_yghv_hvFailedSharedVp = sharedVpData;` 全文恰 1 处且位置在 SvVirtualizeAllProcessors 的 `Exit:` 后 `if (!NT_SUCCESS(status))` 内；其后 created==0 else 的 `SvFreePageAlingedPhysicalMemory(sharedVpData);` 之后存在静态清空。
  - devirt 结构：在 `SvDevirtualizeAllProcessors` 函数区域内（至下一个 `/*!` 注释前），必须满足 `if (yghv_hv_invmrun_count() != 0)` < `SvFreePageAlingedPhysicalMemory(sharedVpData);` < `if (g_yghv_hvFailedSharedVp == sharedVpData)` < 紧随块内的 `g_yghv_hvFailedSharedVp = nullptr;`；并检查 equality 判等文本在 free 与 clear 之间，且 kept 分支（invmrun 到 free 之间）不含清静态。
  - main.c：函数体回滚切片（`static void yghv_entry_rollback` 至 `NTSTATUS DriverEntry` 前）内，extern 原型声明早于调用；调用恰 1 次；`if (liveNow != 0)` 的 early `return;` 早于调用；`svm_core_cleanup();` 早于调用；调用早于 `if (g_entry_ledger.hide_inited)` 与 `yghv_trace_close();`；`UINT64 residualSlots = 0;` 存在且调用后依次有 `entry rollback: residual vpd freed`、`entry rollback: residual slots cleared` trace；main.c helper 名称只出现于 rollback（extern+call=2 次）；`yghv_entry_rollback` 调用恰 1 处且匹配 `entry_failed:
 yghv_entry_rollback(d);
 return sv;`；DriverUnload 函数体（至 `DEF-05 / ARCH-03` 注释前）无 `yghv_entry_rollback`/helper 名称。
- 重跑（绝对路径，本轮实跑）：
  - 基础：`python D:\yuanguard\work\m3f2\f2_residual_model.py` → **`F2_RESIDUAL_MODEL pass=47 fail=0`**，EXIT 0（`work/m3f2/f2_residual_model_output.txt`，SHA-256 `C7B30F0821F809617FA7CE8B2465AF6A37941F6A936AE08C13CA9D0DED14E01E`）。
  - 源码审计（t61 版）：`--source …yghv_hv.cpp …main.c` → pass=69 fail=0（历史输出 `8DFA3EA6…`）。**t62 修订后重跑为 `F2_RESIDUAL_MODEL pass=70 fail=0`**（`work/m3f2/f2_residual_model_source_output.txt`，SHA-256 `79D105E596922DE6F8620F4564596EC8BE92CBFEAB2F77B55F9D0B81B2977448`）。
- 其余模型回归 EXIT0（`work/m3f2/t61-m-*.txt`）：cr_decode_model_v2 208/0、m2 cr_decode 10/0、island_range 11/0、telemetry_model --source 30/0、context/retire/registry/reserve PASS。

## F-03..F-06 文档处置

- F-03/F-04/F-05/F-06 已写入 `plans/architecture-improvement/reports/M3-F2-residual-cleanup-impl.md` §5 限制（按复审意见不改 C 源码）；F-04/F-06 同时写入设计 §11 修订记录。
- 说明：`f2_residual_model.py` 为手写 Python 镜像，不等同编译 C 执行证据；它用于契约回归与文档预期自检，新镜像 `058F0A7F…` 仍未经实机 FI 验证。

## 门禁与证据边界

- 静态门禁重跑全 exit0（`work/m3f2/t61-gate-*.ps1.log`）：island_alloc 0/88(140 funcs)、island_write 195、irql_contract、passive_api 140/778、island_entry 140 funcs 57 doors/budget60、eol、exit_rip_contract PASS（源码未变，确认数字不变）。
- `source_citation_check`：PASS，133 citations/132 resolved/1 [HIST]/32 fenced（exit0；`work/m3f2/t61-citation.log`）。`validate-plan.ps1`：PASS records=22（`work/m3f2/t61-validate-plan.log`）。
- `docs_check.ps1` 独立运行：初次 FAIL 1 处 `HANDOFF.md claims image 78A080BF… which matches no artifact (deployed=058F0A7F…, yuanguard_hv.sys=058F0A7F…)`——这是 t58 F2 候选 `058F0A7F…`/338,304 成为当前 bin/deployed 后 docs image-hash 仍停在 ARCH-02c `78a080bf…` 的记录口径漂移，**不是本任务报告/模型改动**；已通知 records-integrator/captain（t61 期间无 docs 写权限）。**同步确认**：captain 已将 `docs/HANDOFF.md:8071` image-hash 更新为 `058f0a7f…`（当前 bin==deployed==`058F0A7F…`/338,304）；本任务重跑 `docs_check.ps1` 得 PASS exit0（`work/m3f2/t61-docs_check2.log`），`source_citation_check` PASS exit0、`validate-plan.ps1` PASS records=22。未由 t61 改 docs。
- 未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`/docs/tests/检查器/build.bat。
