# M3 F2 二次复审修订回应（t62 / fi-impl）

- 日期：2026-12-20（本地）；任务 t62（attempt 2，attempt_id fe255b20-62a2-4bc5-8e22-f0befa43bdb9）。
- 对应复审：`plans/architecture-improvement/reports/M3-F2-residual-cleanup-rereview.md`（199 行，verdict=needs_revision；仅模型/文档，F-01 主路径与 C 行为确认无误）。
- **未改 C 源码/镜像/docs/检查器/构建脚本**：`YuanGuardHV/hv/arch/yghv_hv.cpp` 实读 `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA`/9593 行；`YuanGuardHV/hv/main.c` 实读 `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574`/6352 行；`bin/yuanguard_hv.sys` 与 `C:/yghv_pa.sys` 实读均 `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`/338,304；`yghvpa STOPPED`。本任务只改 `plans/architecture-improvement/reports/M3-F2-*.md`、`work/m3f2/f2_residual_model.py` 及 work 输出/探针。未部署、未 `sc start/stop`、未 commit/push。

## 处置总览

| ID | 严重度 | 复审问题 | 本次处置 | 状态 |
|---|---|---|---|---|
| F-07 | Medium | 模型 T7 在 SSVM 预释放 k>0 时提前清 `vmcb_slots`，slots oracle 错为 11-k | 修 `_unregister_free_one_vpd` 不再清槽（与 C `SvDevirtualizeProcessor` `yghv_hv.cpp:8045-8046` 一致：只注销+free，不清 `g_yghv_hvCoreVmcbPa[]`）；T7 改为 before=freed=11-k、slots=11，invmrun!=0 预释放 3 → devirt 后 11 槽、helper freed=8/slots=11；同步设计 §3.3/§6.3/§11 与实现/回应报告措辞 | 已修订并重跑 |
| F-08 | Low | audit_sources 切片 fail-open、注释/#if 0 绕过 | 重写 `audit_sources`：先剥 `//`/`/* */` 注释、预处理行与 `#if 0` 块；helper 起止锚点、拒绝花括号块、所有权/先清静态、Exit 赋值、devirt 区域锚点、main.c rollback 花括号范围与调用顺序、DriverUnload 起止锚点均存在性断言，缺失/注释化/`#if 0` 即 fail；7 个变异探针均 exit1；明确为文本烟雾审计 | 已修订并探针验证 |
| F-09 | Low | k>0 时设计写 vpd before 仍 0xb | 设计 §3.3/§6.3/§11 改：k=0 时 before=freed=slots=0xb；k>0 时 before=0xb-k、freed=0xb-k、slots cleared=0xb；判定失败句同步 | 已修订 |
| F-10 | Low | 设计 §3.2 与 main.c 注释仍写 no-op for FI-1 | 设计 §3.2 增加“注释保留说明”，§11 t62 条注明 C 注释原文保留（不改 C）；FI-1 实际调用 helper 打印全 0 行是内存 no-op、仍会调用并输出 8 行 trace；实现报告 §5 F-04 补充同说明 | 已澄清（未改 C） |
| F-11 | Info | 设计 §6.1 T1–T11 与模型 T1–T12 不对应；§0/§4 旧基线；normal_unload `or True` | 设计 §6.1 增补编号映射与实际模型 T1–T12 覆盖清单；§0/§4 标注“设计前基线/历史锚点，当前以实读/实现报告为准”；模型 `normal_unload` 删除 `or True`，reap 后真实 assert `live_threads()==0` | 已修订 |

## F-07 模型修复细节（`work/m3f2/f2_residual_model.py`，SHA-256 `2752ED59395F72A9961EBDB4A1B9B70B5476198CADCD32C6A3B63D68531875F9`）

- 备份 t61 模型：`work/m3f2/backup/f2_residual_model.py.t62pre.bak`（`F54CCAC12849FCFDEB68DCA1A8F79B8A6F238596D0CFF94394609B46FF271894`）；更早 t58 备份 `f2_residual_model.py.t58pre.bak`（`8CF27669…`）。
- `_unregister_free_one_vpd(idx)`：只 `self.vpd[idx]=None` 并记录 `('vpd', id)`；**不再** `self.vmcb_slots[v['core']]=0`。原因（与复审/源码一致）：`SvDevirtualizeProcessor` 对 SSVM 应答核只 `yghv_hv_unregister_vpd(vpData); SvFreePageAlingedPhysicalMemory(vpData);`（`yghv_hv.cpp:8045-8046`），不清 `g_yghv_hvCoreVmcbPa[]`；该数组清零点只有注册 `:7167`、`SvVirtualizeProcessor` 自身失败清自己槽 `:7485`、`free_residual_vpd` 清全部非零槽 `:3415`。
- T7 SSVM+invmrun==0 预释放 k=0/2/5/11：devirt 后断言 `count_vpd()==11-k` 且 **`count_slots()==11`**；helper 返回 **freed=11-k、slots=11**，`count_vpd()==0`、`count_slots()==0`；trace 末六行 `vpd before=11-k`、`vpd freed=11-k`、`vmcb slots cleared=11`、`msrpm freed=0`、`shared freed=0`、`live core threads=0`；无 shared double free。
- T7 invmrun!=0 预释放 3：devirt 后 `count_vpd()==8`、**`count_slots()==11`**、shared/static 保留；helper freed=8、**slots=11**、`count_slots()==0`；trace `vpd before=8/freed=8/vmcb slots cleared=11/msrpm=1/shared=1`。
- k=0 主路径不变：T3/T7(k=0)/T8 仍 freed=slots=0xb 全释放。T1/T2/T4/T5/T6/T9/T10 断言未改（仅 T1 normal_unload 断言真实化）。
- `normal_unload`：删除 `assert self.live_threads() == 0 or True`；改为先 `self.reap()`，然后真实断言 `assert self.live_threads() == 0, 'normal unload must reap all core threads before freeing'`。

## F-08 审计 fail-closed 细节（模型内 `_strip_comments_directives` + `audit_sources`）

- 先对 hv/main 源码**剥除** `//` 行注释、`/* ... */` 块注释、预处理行，以及 `#if 0` 到匹配 `#endif` 的整块（支持嵌套 #if）。切片本身由原始代码按花括号/注释锚点定位，再对切片去注释。
- 存在性锚点均直接 `check(...)`，缺失即 fail：
  - helper 起点 `extern "C" ULONG yghv_hv_release_failed_load_residuals` 与终点其后 `_IRQL_requires_max_(APC_LEVEL)`（`h>=0 && h_end>h`）；
  - helper `if (live != 0)` 后的花括号块（`_brace_block` 配对）必须完整存在于 `before = yghv_hv_vpd_count();` / `freed = ...yghv_hv_free_residual_vpd` 之前，块内含 refused trace 与 `return 0;`；
  - helper `s = g_yghv_hvFailedSharedVp;` → `g_yghv_hvFailedSharedVp = nullptr;` → `SvFreeContiguousMemory(s->MsrPermissionsMap);` → `s->MsrPermissionsMap = nullptr;` → `SvFreePageAlingedPhysicalMemory(s);` 严格顺序；`if (s != nullptr)` 守护在 MSRPM free 前；静态指针定义恰一次；
  - `SvVirtualizeAllProcessors` 的 `Exit:` 后 `if (!NT_SUCCESS(status))` 花括号块范围包含唯一 `g_yghv_hvFailedSharedVp = sharedVpData;`；其后 created==0 else 的 `SvFreePageAlingedPhysicalMemory(sharedVpData);` 后清静态；
  - devirt 函数起止锚点（`SvDevirtualizeAllProcessors (` 到下一 `/*!`）存在；区域（原始范围、再剥注释）内 `if (yghv_hv_invmrun_count() != 0)` 花括号块结束 < `else` < `SvFreePageAlingedPhysicalMemory(sharedVpData);` < `if (g_yghv_hvFailedSharedVp == sharedVpData)`，clear 语句位于该 guard 与紧随其后的分号之间（单语句 if 无花括号）；kept 块含 `devirt: shared vpd kept` 且无 clear；
  - main.c `static void yghv_entry_rollback` 花括号范围存在；extern 原型、`UINT64 residualSlots = 0;`、唯一调用 `...(&residualSlots)` 均在 rollback 内且 decl<call；调用位于 `if (liveNow != 0)` 花括号块（含 `return;`）之后、`svm_core_cleanup();` 之后、`if (g_entry_ledger.hide_inited)` 之前、`yghv_trace_close();` 之前；两 trace 在调用后；helper 名在 main.c 仅在 rollback 出现 2 次；`yghv_entry_rollback` 调用恰 1 次且唯一调用匹配 `entry_failed:` label；
  - DriverUnload 起止锚点（`DriverUnload(struct _DRIVER_OBJECT *d)` 到 `DEF-05 / ARCH-03` 注释）必须存在（缺失即 FAIL，不再 `if` 静默跳过）；去注释后的函数体不含 `yghv_entry_rollback`/helper 名。
- **变异探针**（在 `work/m3f2/mutations/` 用临时副本改文本后跑 `--source`，未改真实源码；汇总 `work/m3f2/t62-audit-mutation-probes.txt`）：
  - p1 删除/替换 helper 后段 `_IRQL_requires_max_(APC_LEVEL)` 锚点 → exit1（pass=64 fail=6）；
  - p2 替换 `SvDevirtualizeAllProcessors (` 锚点 → exit1（67/3）；
  - p3 替换 `DriverUnload(struct _DRIVER_OBJECT *d)` 起始锚点 → exit1（68/2）；
  - p4 删除 `DEF-05 / ARCH-03` 结束锚点 → exit1（68/2）；
  - p5 把 main.c 调用行 `ULONG residualVpd = ...(&residualSlots);` 包进 `/* ... */` → exit1（64/6）；
  - p6 把 helper `if (live != 0) {...}` 包进 `#if 0 … #endif` → exit1（68/2）；
  - p7b 把 helper 取走后的 `g_yghv_hvFailedSharedVp = nullptr;` 注释化 → exit1（69/1，take→clear 顺序断言失败）。
- **证据边界**：以上均为文本级烟雾审计；不能证明编译后语义、不能替代编译 C 执行/实机验证；模型整体是手写 Python 镜像。

## 设计文档修订（F-09/F-10/F-11）

- `M3-F2-residual-cleanup-design.md` 新 SHA-256 见下方“哈希”节；改动：
  - §0/§4 增加“设计前基线/历史锚点”说明（原 9514/6340 行、旧哈希均为设计时点，当前实现源以 4675CFF8…/9593、8896A8CF…/6352 为准；t61/t62 未改 C）。
  - §3.2 模板后增加注释保留说明：C 注释原文（含 “Idempotent; no-op for FI-1”）在 t58 实装 `main.c:5508-5519` 原样保留，不改 C；FI-1 内存 no-op（无 free/double-free）但仍调用 helper 打印全 0 的 6 行 `pfail residual:` + 2 行 `entry rollback: residual ...` trace；判据以 §6.3/§11 为准。
  - §3.3 FI-2/FI-3/FI-4 行：k=0 时 before=freed=slots=0xb；k>0 时 before=freed=0xb-k、slots cleared=0xb（SSVM 路径不清 `CoreVmcbPa[]`），msrpm/shared 按是否已被 devirt 释放。
  - §6.1：增补测试编号对齐说明（设计早期 T1–T11 → 实现模型 T1–T12 的映射）与实际模型 T1–T12 覆盖清单（T7 含 k=0/2/5/11→before=freed=11-k、slots=11；invmrun!=0 预释放 3→freed=8/slots=11；T11/T12 为文本烟雾审计）。
  - §6.3：FI-2/FI-3/FI-4 判据区分 k=0（before/freed/slots=0xb）与 k>0（before=freed=0xb-k、slots cleared=0xb、msrpm/shared 按是否已释放）；判定失败句同步并注明 k>0 时不能写 before 仍 0xb（F-09）。
  - §11：t61 记录中 k 条件措辞改正并加 t62/F-09 修正；追加 t62 F-07..F-11 条目。

## 实现报告与回应报告同步

- `M3-F2-residual-cleanup-impl.md`：覆盖清单更新为 t62 版（T7 k 变体 before=freed=11-k、slots cleared=11；invmrun!=0 预释放 3→freed=8/slots=11；T11/T12 描述反映去注释/`#if 0` 与 fail-closed 锚点）；基础/审计模型输出更新为 47/0 与 70/0、新 SHA；F-04 增补 F-10 注释保留说明；§5 增加 t62 修订摘要；证据索引更新。
- `M3-F2-residual-cleanup-review-response.md`：顶部加 t62 后继说明；T7 措辞改为 before=freed=0xb-k、slots cleared=0xb（并注明 t62/F-07 更正）；源码审计 pass 标注 t61 历史 69/0 → t62 修订后 70/0。

## 重跑输出与新哈希

- `work/m3f2/f2_residual_model.py`：`2752ED59395F72A9961EBDB4A1B9B70B5476198CADCD32C6A3B63D68531875F9`（t61 版备份 `t62pre.bak` `F54CCAC1…`）。
- 基础：`python D:\yuanguard\work\m3f2\f2_residual_model.py` → **`F2_RESIDUAL_MODEL pass=47 fail=0`**，EXIT 0；`work/m3f2/f2_residual_model_output.txt` SHA-256 `C7B30F0821F809617FA7CE8B2465AF6A37941F6A936AE08C13CA9D0DED14E01E`。
- 源码审计：`python D:\yuanguard\work\m3f2\f2_residual_model.py --source D:\yuanguard\YuanGuardHV\hv\arch\yghv_hv.cpp D:\yuanguard\YuanGuardHV\hv\main.c` → **`F2_RESIDUAL_MODEL pass=70 fail=0`**，EXIT 0；`work/m3f2/f2_residual_model_source_output.txt` SHA-256 `79D105E596922DE6F8620F4564596EC8BE92CBFEAB2F77B55F9D0B81B2977448`。
- 审计变异探针汇总：`work/m3f2/t62-audit-mutation-probes.txt`（7 项均 exit1，见上）。
- 其它模型回归（重跑 EXIT0）：cr_decode_model_v2 208/0、旧 m2 cr_decode 10/0、island_range 11/0、telemetry_model --source 30/0、context/retire/registry/reserve 全 PASS。

## 门禁与最终文件

- 静态门禁重跑（C 未变，确认数字不变；`work/m3f2/t62-gate-*.ps1.log`）：island_alloc 0/88(140 funcs)、island_write 195、irql_contract、passive_api 140/778、island_entry 140 funcs 57 doors/budget60、eol、exit_rip_contract PASS。
- `source_citation_check` PASS exit0（133 citations/132 resolved/1 HIST/32 fenced）；`docs_check` PASS exit0；`validate-plan.ps1` PASS records=22（日志 `work/m3f2/t62-*.log`）。
- 最终哈希（本轮写后实读）：模型 `2752ED59…`；设计报告/实现报告/回应报告/本文件见交付消息与 `work/m3f2/t62-final-hashes.txt`。C 源/bin/deployed 未变（`4675CFF8…`/`8896A8CF…`、`058F0A7F…`/338,304，`yghvpa STOPPED`）。
- 未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`/docs/tests/检查器/build.bat。
- 限制：模型/审计仍为手写镜像+文本烟雾审计，不是编译 C 执行证据；本轮未重跑实机/未改镜像。F2 的独立复审仍由 captain 安排；实机 FI-2/FI-3/FI-4 结果以 captain/用户正式验收记录为准（本任务未执行任何加载/注入）。
