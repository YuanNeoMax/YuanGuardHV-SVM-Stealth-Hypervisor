# M4 ARCH-02b（t46）docs yghv_hv.cpp 行号引用同步记录（t47 / records-integrator）

- 日期：2026-12-20 12:37–12:41（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t47（attempt 1，attempt_id `d092647c-2674-4121-8aff-59dc08b6fa71`）；fi-impl 的 t46 ARCH-02b 干净默认构建被 `source_citation_check` 拦截，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（L244、L245 的 yghv_hv.cpp 引用）、`docs/HANDOFF.md`（15 行 live yghv_hv.cpp 引用）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `84dc9d5ba1e1cfeb1242514e0d3233eba2e2dd8fe5584954551f87467558dcdb`。

## 1. 当前源码实读（t46 后，t47 只读复核）

- `YuanGuardHV/hv/arch/yghv_hv.cpp`：**9461 行**，SHA-256 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`，mtime 12:35:03（相对 t39 回退后的 9437 行 **+24**：ARCH-02b 改动——line 12 新增 `#include "common/yghv_cr_decode.h"`（+1）、new 401–403 新增 `g_yghv_hvDecodeAssistSupported` 声明（+3）、CR-write 解码段（旧 5540–5603 区域）替换为纯解码核心/适配器接线（净增若干行，含 `decode_cr_write_gpr`、失败 fail-closed `HvRecordFatal`+`KeBugCheckEx(0xE2,0x20603,...)` 不写猜测 CR）、new 8769–8777 在 `SvVirtualizeAllProcessors` 缓存 CPUID 0x8000000A.EDX[7] DecodeAssist 能力（+9）；hunk 集见 `work/m4-arch02b/drift.txt` / `drift.py`）。
- 同一 t46 相位涉及的其它文件（docs 无行号引用漂移需处理）：`YuanGuardHV/hv/common/yghv_cr_decode.h` 129 行 `121C6DFE2B452FC7F6C7D4C0A0A81CE58482901C917C937C89C1CCC0357575E1`（mtime 12:32:36，新增 header-only，未入 HV_MODULES）；`YuanGuardHV/hv/common/svm_defs.h` 293 行 `A1A18194AB004CA834DA83BBF61C879D53A80F068E5567EAFC803B84841324DA`（mtime 12:33:49，+1 行）；docs 中无 `svm_defs.h:NNN`/`yghv_cr_decode.h:NNN` 引用。其它源码与 t42 一致未变：`npt_core.c` 1985/`6C06215C…`、`protect.c` 3028/`C45994F4…`、`yghv_guard.c` 1848/`C8F449AC…`、`mem_island.c` 475/`891C0C96…`、`main.c` 6340/`A607EA3B…`、`npt.h` 187/`EBECD426…`。
- 映射方法：用 `work/m4-arch02b/backup/yghv_hv.cpp.bak`（9437 行，`2C069A6E…`，t39/t42 基线）与当前 `yghv_hv.cpp` 做 SequenceMatcher 行映射（11 个非 equal hunks：insert 12、insert 401–403、replace 5544–5608 区、insert 8769–8777；旧 9437→新 9461，+24），并扫描 PLAN/HANDOFF/NEXT 中全部 `yghv_hv.cpp:NNN` 引用；对每个漂移引用核对 old 行文本 == new 行文本均一致，再逐条实读新目标行（6731、5096、5365、5360、5101、6211、6389、1400、1415、1429、2660、2666、2668、2487、7007、7270、8901、8630、7109、8727、8948、8003、6106）。
- 改动前基线 `source_citation_check`（exit 1）：`121 citations / 117 resolved / 1 [HIST] / 27 fenced`，3 处 FAIL：`HANDOFF.md line 2782 cites yghv_hv.cpp:5092 - BLANK`；`HANDOFF.md line 7568 cites yghv_hv.cpp:8877 - BLANK`；`PLAN.md line 245 cites yghv_hv.cpp:5092 - BLANK`。**fi-impl 提供的 `work/m4-arch02b/drift.txt` 漏列了 HANDOFF:2782（:5092）这一处 SHIFT**（其脚本 `seen` 集合按旧行号去重，5092 已在 PLAN:245 首次出现后被跳过，导致同旧号的多处引用只报告第一处）；本任务独立全量扫描发现并已同步（见 §2、§3 注）。

## 2. `docs/PLAN.md` 改动（仍 588 行；L244、L245 共 3 处替换）

| PLAN 行 | 旧 → 新 | 新行实读 |
|---|---|---|
| 244 | `yghv_hv.cpp:6716` → **`:6731`** | 6731 `* VMRUN and VMMCALL are adjacent bits of the same field, which is how a tree`（旧 6716 同文本）。本行其它引用（`main.c:679`、`main.c:5476`、`main.c:5978`、`protect.c:385-388`、`npt.h:51` 等）未受 t46 影响，保持 t45 后的值未动 |
| 245 | `yghv_hv.cpp:5092` → **`:5096`**；`yghv_hv.cpp:5361` → **`:5365`** | 5096 `*`（旧 5092 同；9.336 注释块）；5365 `g_yghv_hvLastProtectHit = gpa;`（旧 5361 同）。本行“INVLPGA 从未执行…注释承诺的行为从未发生”文字未动 |

- 注：PLAN 的其它引用（`main.c:582`、`npt_core.c:1166`、`npt.h:51`、`main.c:679/5476/5978`、`protect.c:385-388/2253` 等）经映射扫描未受 t46 影响，保持原样。

## 3. `docs/HANDOFF.md` 改动（仍 8141 行；15 行 live 引用、16 处数字替换）

| HANDOFF 行 | 旧 → 新 | 新行实读/说明 |
|---|---|---|
| 2765 | `yghv_hv.cpp:5356` → **`:5360`** | `}`（altPa 块尾；旧 5356 同）。同行 `protect.c:1223` 未动 |
| 2782 | `yghv_hv.cpp:5092` → **`:5096`** | 9.336 注释块内 `*`（旧 5092 同；**原 3 处 FAIL 之一，drift.txt 未列**） |
| 2785 | `yghv_hv.cpp:6716` → **`:6731`** | `* VMRUN and VMMCALL are adjacent bits …`（旧 6716 同） |
| 2793 | `yghv_hv.cpp:5097` → **`:5101`** | `* was the hole: 7.1's hiding depended on the fault handler agreeing`（旧 5097 同） |
| 2821 | `yghv_hv.cpp:5356` → **`:5360`** | 同 2765（该句后裸号 5361/5359 是历史论断文字，非 file:line，未动） |
| 2833 | `yghv_hv.cpp:6716` → **`:6731`** | 同 2785 |
| 3146 | `yghv_hv.cpp:6196` → **`:6211`** | `* The value was always available; nobody had simply saved it.`（旧 6196 同） |
| 7337 | `yghv_hv.cpp:6992` → **`:7007`** | `(LONG64)VpData->GuestVmcb.StateSaveArea.Rip);`（旧 6992 同） |
| 7567 | `yghv_hv.cpp:7255` → **`:7270`** | `* consequence on the next load: the driver entered, logged`（旧 7255 同） |
| 7568 | `yghv_hv.cpp:8877` → **`:8901`** | `InterlockedIncrement(&g_yghv_hvCoresStarted);`（旧 8877 同；**原 3 处 FAIL 之一**） |
| 7569 | `yghv_hv.cpp:8615` → **`:8630`** | `typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);`（旧 8615 同） |
| 7600 | `yghv_hv.cpp:7094` → **`:7109`** | `InterlockedExchange64(&g_yghv_hvCoreVmcbPa[coreIdx],`（旧 7094 同） |
| 7601 | `yghv_hv.cpp:8712` → **`:8727`** | `* data structures it can still reach must be retained, not freed. */`（旧 8712 同） |
| 7662 | `yghv_hv.cpp:8924` → **`:8948`** | `{`（旧 8924 同） |
| 7663 | `yghv_hv.cpp:7988` → **`:8003`** | `_IRQL_requires_same_`（旧 7988 同） |

- 未改的 yghv_hv.cpp 引用：HANDOFF 围栏内历史转录/示意行 `4482`（`:6374`）、`5018`（`:1396`）、`5021`（`:1411`）、`5024`/`5030`（`:1425`）、`5258`（`:2656`）、`5259`（`:2662`）、`5260`（`:2664`）、`5268`（`:2483`）——均为 fenced 引用（t33 起一直未改，豁免）；`[HIST]` L7768（`:6091`）——历史记录行，豁免、按约定原文保留。它们在本次映射表中虽会随旧号落在新文件的其他行（如 4482 若套用会变 6389），但本任务不按“旧→新”机械改写 fenced/HIST 展示（见 §4 说明）。其余所有 live yghv_hv.cpp 引用已为新值；`docs/HANDOFF.md` 其它非 yghv_hv.cpp 引用未动。
- `docs/HANDOFF_NEXT_SESSION.md`：全量扫描无 `yghv_hv.cpp:NNN` 数值引用，t47 未改（仍 t45 后 `7A565BA6…`/112 行）。

## 4. 关于 `docs/HANDOFF.md` 围栏内引用与 `[HIST]`：为何未改（重要）

- t47 的完整映射（例如 `4482 yghv_hv.cpp:6374→6389`、`5018 :1396→1400`、`5258 :2656→2660`、`7768 :6091→6106`）是以“t39/t42 时的 9437 行文件 → 当前 9461 行文件”对数得出的。但经核对，**HANDOFF fenced 块与 `[HIST]` 行里的这些引用并不是 t39/t42 坐标系的值**，而是更早轮次（例如 9.783 等历史记录）留下的展示文字：
  - 例：L5018 的 fenced 行写 `// yghv_hv.cpp:1396` 后面跟 `static PVIRTUAL_PROCESSOR_DATA g_yghv_hvLiveVpd[…]`；但在 t39/t42 的 9437 行文件里第 1396 行是 `static volatile LONG g_yghv_hvExtraMisc1 = 0;`，不是该符号的定义行；L7768 `[HIST]` 行本身文字说明的是“原引用的 `yghv_hv.cpp:6091` 与 `:7920` 在插入断言后移动了（现为 6196 / 7975）”，即这是历史叙述，不是现行引用。
  - 因此这些 fenced/`[HIST]` 行若按本次漂移表“改数字”并不会变成正确引用，反而会篡改历史转录；按 t33 以来的一贯做法（fenced 代码块与 `[HIST]` 行豁免、不改历史原文），本次**保持原样**；`source_citation_check` 亦不检查它们（fenced 27 条已豁免）。
- 所有 **live**（非围栏、非 `[HIST]`）的 yghv_hv.cpp 引用都已更新到当前实读行号（§2/§3），检查器 120 resolved 全部通过。

## 5. 最终门禁（改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `121 citation(s) in 5 document(s); 120 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |

- 改动前 cite：`121/117 + 3 FAIL`（HANDOFF:2782 :5092 BLANK；HANDOFF:7568 :8877 BLANK；PLAN:245 :5092 BLANK）；改动后 `121/120` 全部通过，3 处空行 FAIL 消除，无新增/删除引用，fenced 27、`[HIST]` 1 不变。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `ADADD4C0BE67AFE9A0C160187526A6DD4BB3A1E8FF6BFD1C5FF1E3779F6A63AD`，mtime 12:39:25，无 BOM/LF；`docs/HANDOFF.md` 8141 行，SHA-256 `B87B90A67968FCDD9FE209EAD8867317A63F6B93E775A3EC108F0CA0146CDE7F`，mtime 12:39:25，无 BOM/LF；`docs/HANDOFF_NEXT_SESSION.md` 未改 `7A565BA6…`（112 行）。
- 只读复核（t47 未改源码/bin/部署）：`yghv_hv.cpp` `9AB1A151…`/9461 行（12:35:03）、`yghv_cr_decode.h` `121C6DFE…`/129 行、`svm_defs.h` `A1A18194…`/293 行；`bin/yuanguard_hv.sys` == `C:/yghv_pa.sys` == `84DC9D5B…`/334,208（上一版已部署 ARCH-02a 回退镜像；bin mtime 12:11:07、deployed 11:39:07，均非 t46 产物）；`HANDOFF.md` image-hash L8071 仍 `84dc9d5b…`；`yghvpa` STOPPED。未 commit/push、未执行设备操作。

## 6. 给 t46 / 后续的说明

- t46 干净默认构建前置已解除；若构建或后续改动再改 `yghv_hv.cpp` / 其它源行数，需再同步 docs。`work/m4-arch02b/drift.txt` 的 `seen` 去重漏列了同一旧行的多文档/多位置出现（HANDOFF:2782 的 :5092 与 PLAN:245 的 :5092 同旧号）；后续漂移脚本应按 (文档,行号,旧值) 逐处报告，或直接全量列出。
- 本任务未改 `schema/records.txt`/`README.md`/NEXT/部署口径：ARCH-02b 仍为进行中（t46 实现/静态门禁 PASS 只是其一步）；records/README/NEXT 的 ARCH-02a 事故回退收口（t42/t45）保持原样；是否把 ARCH-02b 写入记录由后续实机/复审/收口任务决定，且须如实区分静态/构建/实机证据。
