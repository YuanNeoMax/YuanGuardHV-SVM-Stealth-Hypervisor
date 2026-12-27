# M4 ARCH-02c（t50）docs yghv_hv.cpp 行号引用同步记录（t51 / records-integrator）

- 日期：2026-12-20 13:47–13:50（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t51（attempt 1，attempt_id `70ad138b-b474-484e-b802-b993389e2a1f`）；fi-impl 的 t50 ARCH-02c 干净默认构建被 `source_citation_check` 拦截，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（L244、L245 的 yghv_hv.cpp 引用）、`docs/HANDOFF.md`（15 行 live yghv_hv.cpp 引用）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `34038bb41ebd3458f865e9223948412c70865761b3c07c98c2702298fa339014`。

## 1. 当前源码实读（t50 后，t51 只读复核）

- `YuanGuardHV/hv/arch/yghv_hv.cpp`：**9514 行**，SHA-256 `9ED09BA4E966FBD0487DB87445B9FC1ACCF70CEEA175A11B9D038DB9B0EC10F0`，mtime 13:45:11（相对 t49/ARCH-02b 的 9461 行 **+53**）。备份 `work/m4-arch02c/backup/yghv_hv.cpp.bak` = 9461 行 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`（t46 ARCH-02b 后状态，实读一致）。
- t50 唯一源改动为 `yghv_hv.cpp`（ARCH-02c 每 VCPU 遥测计数槽 + PASSIVE 聚合）。独立 SequenceMatcher（backup 9461 → 当前 9514）得 23 个非 equal hunk、净 +53；改动集中在：新 1108–1183 遥测槽定义/宏/`YGHV_HV_TELE_SLOT` 64 槽×704B/`g_yghv_hvTele[64]`/`HvTeleSlot` 纯指针位哈希/`HvExitCountSlot`/PASSIVE `HvTeleSum*` 聚合；1486 `static_assert` 槽数==`SVM206_MAX_VPD`；1949–1953/1984–1986/2518–2541/2873–2878/4688–4700/4738/5913/6486–6487 等读侧/热路径计数改接每槽（`g_yghv_hvTele[teleSlot].exits`/`byCode`/`vmmcalls`/`handlerTscTotal`/`handlerTscCount`）。其它源码未变：`yghv_cr_decode.h` 129/`121C6DFE…`、`svm_defs.h` 293/`A1A18194…`、`npt_core.c` 1985/`6C06215C…`、`protect.c` 3028/`C45994F4…`、`yghv_guard.c` 1848/`C8F449AC…`、`mem_island.c` 475/`891C0C96…`、`main.c` 6340/`A607EA3B…`、`npt.h` 187/`EBECD426…`。
- 改动前基线 `source_citation_check`（exit 1）：`122 citations / 120 resolved / 1 [HIST] / 27 fenced`，FAIL 1 处：`HANDOFF.md line 7601 cites yghv_hv.cpp:8727 - line 8727 of yghv_hv.cpp is BLANK`。
- 映射方法：SequenceMatcher 行映射 + 全量扫描 PLAN/HANDOFF/NEXT 全部 `yghv_hv.cpp:NNN` 引用；每个漂移引用核对 old/new 行文本 SAME（全部一致）；PLAN/HANDOFF 因 t50 改动在 1107 行以下/Irql 段/遥测热路径等多段有非 uniform 行偏移，**逐引用用行映射取值而非机械加 53**；结果与 `work/m4-arch02c/drift.txt` 一致（PLAN L244 `+53`；L245 `5096→5149` `+53`、`5365→5418` `+53`；HANDOFF live 15 行数值见 §2/§3）。

## 2. `docs/PLAN.md` 改动（仍 588 行；L244、L245 共 3 处替换）

| PLAN 行 | 旧 → 新 | 新行实读（old=旧行文本） |
|---|---|---|
| 244 | `yghv_hv.cpp:6731` → **`:6784`** | `* VMRUN and VMMCALL are adjacent bits of the same field, which is how a tree`（old 6731 同文本；`+53`）。本行其它引用（`main.c:679`、`main.c:5476`、`main.c:5978`、`protect.c:385-388`、`npt.h:51` 等）未受 t50 影响，保持 t49 后值未动 |
| 245 | `yghv_hv.cpp:5096` → **`:5149`**；`yghv_hv.cpp:5365` → **`:5418`** | 5149 = `*`（9.336 注释块，old 5096 同）；5418 = `g_yghv_hvLastProtectHit = gpa;`（old 5365 同）。本行文字未动 |

## 3. `docs/HANDOFF.md` 改动（仍 8143 行；15 行 live 引用、16 处数字替换）

| HANDOFF 行 | 旧 → 新 | 新行实读（old=旧行文本） |
|---|---|---|
| 2765 | `yghv_hv.cpp:5360` → **`:5413`** | `}`（old 5360 同）；同行 `protect.c:1223` 未动 |
| 2782 | `yghv_hv.cpp:5096` → **`:5149`** | 9.336 注释块 `*`（old 5096 同） |
| 2785 | `yghv_hv.cpp:6731` → **`:6784`** | `* VMRUN and VMMCALL are adjacent bits …`（old 6731 同） |
| 2793 | `yghv_hv.cpp:5101` → **`:5154`** | `* was the hole: 7.1's hiding depended on the fault handler agreeing`（old 5101 同） |
| 2821 | `yghv_hv.cpp:5360` → **`:5413`** | 同 2765（句中裸号 5361/5359 是历史论断文字，非 file:line，未动） |
| 2833 | `yghv_hv.cpp:6731` → **`:6784`** | 同 2785 |
| 3146 | `yghv_hv.cpp:6211` → **`:6264`** | `* The value was always available; nobody had simply saved it.`（old 6211 同） |
| 7337 | `yghv_hv.cpp:7007` → **`:7060`** | `(LONG64)VpData->GuestVmcb.StateSaveArea.Rip);`（old 7007 同） |
| 7567 | `yghv_hv.cpp:7270` → **`:7323`** | `* consequence on the next load: the driver entered, logged`（old 7270 同） |
| 7568 | `yghv_hv.cpp:8901` → **`:8954`** | `InterlockedIncrement(&g_yghv_hvCoresStarted);`（old 8901 同） |
| 7569 | `yghv_hv.cpp:8630` → **`:8683`** | `typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);`（old 8630 同） |
| 7600 | `yghv_hv.cpp:7109` → **`:7162`** | `InterlockedExchange64(&g_yghv_hvCoreVmcbPa[coreIdx],`（old 7109 同） |
| 7601 | `yghv_hv.cpp:8727` → **`:8780`** | `* data structures it can still reach must be retained, not freed. */`（old 8727 同；**原 FAIL 之一**） |
| 7662 | `yghv_hv.cpp:8948` → **`:9001`** | `{`（old 8948 同） |
| 7663 | `yghv_hv.cpp:8003` → **`:8056`** | `_IRQL_requires_same_`（old 8003 同） |

- 未改的 yghv_hv.cpp 引用：HANDOFF 围栏内历史转录 `4482`（`:6374`，映射 6427）、`5018`（`:1396`→1432）、`5021`（`:1411`→1447）、`5024`/`5030`（`:1425`→1461）、`5258`（`:2656`→2706）、`5259`（`:2662`→2712）、`5260`（`:2664`→2714）、`5268`（`:2483`→2522）——均为 fenced 引用（t33 起一直未改，豁免）；`[HIST]` L7768（`:6091`→6144）——历史记录行，豁免、按约定原文保留。这些 fenced/HIST 数值不是当前坐标系（同 t47 结论），不按“旧→新”机械改写历史转录。其余所有 live yghv_hv.cpp 引用已为新值；`docs/HANDOFF.md` 其它非 yghv_hv.cpp 引用未动。
- `docs/HANDOFF_NEXT_SESSION.md`：全量扫描无 `yghv_hv.cpp:NNN` 数值引用，t51 未改（仍 t49 后 `E77D696B…`/111 行）。

## 4. 最终门禁（改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `122 citation(s) in 5 document(s); 121 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；既有 `[INFO]` 同名歧义提示非失败 |

- 改动前 cite：`122/120 + 1 FAIL`（HANDOFF:7601 yghv_hv.cpp:8727 BLANK）；改动后 `122/121` 全部通过，FAIL 消除，无新增/删除引用，fenced 27、`[HIST]` 1 不变。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `4687986A10F567BE2F7D623D5C2C3649D1E753F7DFEE005D1EA4A53F5BEE1307`，mtime 13:48:08，LF 无 BOM；`docs/HANDOFF.md` 8143 行，SHA-256 `8C31B003D303DD669C157237C05B26A839AE56276D90F1E7F599400B9953C445`，mtime 13:48:08，LF 无 BOM；`docs/HANDOFF_NEXT_SESSION.md` 未改 `E77D696B…`（111 行）。
- 只读复核（t51 未改源码/bin/部署）：`yghv_hv.cpp` `9ED09BA4…`/9514 行（13:45:11）、备份 `work/m4-arch02c/backup/yghv_hv.cpp.bak` `9AB1A151…`/9461 行、`work/m4-arch02c/backup/yghv_pa.34038BB4.backup.sys` = `34038BB4…`/335,232；`bin/yuanguard_hv.sys` == `C:/yghv_pa.sys` == `34038BB4…`/335,232（mtime 12:51:39，上一版已部署 ARCH-02b 镜像，非 t50 产物）；`HANDOFF.md` image-hash L8071 仍 `34038bb4…`；`yghvpa` STOPPED。未 commit/push、未执行设备操作。

## 5. 说明与后续

- t50 干净默认构建的前置已解除：三闸门（validate-plan/docs_check/source_citation）全 PASS；已优先消息 fi-impl 与 captain。若构建或后续复审/修复再改 `yghv_hv.cpp`（或其它被 docs 引用的源文件）行数，需再同步。
- t51 **未** 改 `schema/records.txt`/`README.md`/`NEXT`/`docs/HANDOFF.md` 的部署口径：ARCH-02c 仍为进行中（t50 实现 + 静态门禁 PASS 只是其一步，尚无独立复审/干净重建/实机验收记录）；records 里 `ARCH-02` 仍 `partial/device-current`（t49 状态），是否把 02c 写入记录/升级由后续复审、门禁、实机与收口任务决定，须如实区分静态/构建/实机证据。
