# M3 F2（t58）docs 行号引用同步记录（t59 / records-integrator）

- 日期：2026-12-20 15:53–16:00（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录/文档维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t59（attempt 1，attempt_id `5b3c8a53-6752-4dde-8e58-11a42e57c049`）；fi-impl 的 t58（M3 F2 Variant A：失败加载 Exit 残留清理）实现后，`source_citation_check` 因 `yghv_hv.cpp` +79 / `main.c` +12 行号漂移而 FAIL 2 处，本同步为其 citation/干净默认构建前置。
- 写出范围：`docs/PLAN.md`、`docs/HANDOFF.md`、`docs/HANDOFF_NEXT_SESSION.md`（当前树行号刷新 + 进行中告警）、本报告。**未改** `records.txt`/`README.md`/`docs/CURRENT.md`（t58 仍进行中，F2 记录收口留后续任务）。
- 结论：**source_citation_check PASS（exit 0）**（133 citations / 132 resolved / 1 `[HIST]` / 32 fenced；改前 `130 resolved` + 2 FAIL）；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `78a080bf4606f2d95a3fd1553060d117ff51f36857bda27c4d097886f7e9fcf7`。

## 1. 当前源码实读（t58 后，t59 只读复核，15:53–15:58）

- `YuanGuardHV/hv/arch/yghv_hv.cpp`：**9593 行**，SHA-256 `4675CFF8913F99A4428E4FB541A0574FD61F4C4AAF1C99CF6E7CCE6B13ED86FA`，mtime 15:51:39（相对 t57 的 9514 行 `B7256A35…` **+79**）。备份 `work/m3f2/backup/yghv_hv.cpp.t58pre.bak` = 9514 行 `B7256A358D12A44EB075FF54898C93AE2D0E0C7BD44893AEAC99F84577F63206`（实读一致；另有 `work/m3f2/backup/yghv_pa.78A080BF.backup.sys` = `78A080BF…`/335,744）。
- `YuanGuardHV/hv/main.c`：**6352 行**，SHA-256 `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574`，mtime 15:51:47（相对 t57 的 6340 行 `A607EA3B…` **+12**）。备份 `work/m3f2/backup/main.c.t58pre.bak` = 6340 行 `A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477`（实读一致）。
- 独立 SequenceMatcher（t58 前备份 → 当前）：`yghv_hv.cpp` **5 个 insert hunk、净 +79**——新 `1498–1502`（+5，插在旧 1497 后）、`8111–8115`（+5，旧 8105 后）、`8804–8868`（+65，旧 8793 后）、`9105–9107`（+3，旧 9029 后）、`9214`（+1，旧 9135 后）；`main.c` **1 个 insert hunk、净 +12**——新 `5508–5519`（+12，旧 5507 后）。非均匀偏移（前 1497 行不变，随后 +5/+10/+75/+78/+79；main.c 前 5507 行不变后 +12），**逐引用用行映射取值而非机械加减**。
- 其它源码与 t57 一致（t58 未动）：`control_ioctl.h` 1560/`C5AE5CBE…`、`yghv_cr_decode.h` 129/`121C6DFE…`、`svm_defs.h` 293/`A1A18194…`、`npt_core.c` 1985/`6C06215C…`、`protect.c` 3028/`C45994F4…`、`yghv_guard.c` 1848/`C8F449AC…`、`mem_island.c` 475/`891C0C96…`、`npt.h` 187/`EBECD426…`。
- 改动前 `source_citation_check`（exit 1）：`133 citations / 130 resolved / 1 [HIST] / 32 fenced`，2 处 FAIL：`HANDOFF.md line 7568 cites yghv_hv.cpp:8954 - BLANK`；`HANDOFF.md line 8073 cites yghv_hv.cpp:2513 - BLANK`。
- `work/m3f2/drift.txt` 对照：其 yghv_hv.cpp + main.c 映射与本独立映射完全一致；但漏列 `HANDOFF.md:2821 yghv_hv.cpp:5413→5418` 与 `HANDOFF.md:2833 yghv_hv.cpp:6784→6789`（同旧号多处只报一处/去重所致）——全量扫描发现并已同步。

## 2. `docs/PLAN.md` 改动（仍 588 行，`E25A2EE0…`；3 行 5 处替换）

| PLAN 行 | 旧 → 新 | 新行实读（old=旧行文本） |
|---|---|---|
| 242 | `main.c:5928` → **`:5940`** | `goto entry_failed;`（old 5928 同；+12） |
| 244 | `yghv_hv.cpp:6784` → **`:6789`**；`main.c:5978` → **`:5990`** | 6789 = `* VMRUN and VMMCALL are adjacent bits of the same field, which is how a tree`（old 6784 同）；5990 = `LOG_ERROR("hv: control device init failed 0x%x", sv);`（old 5978 同） |
| 245 | `yghv_hv.cpp:5149` → **`:5154`**；`yghv_hv.cpp:5418` → **`:5423`** | 5154 = `*`（9.336 注释块，old 5149 同）；5423 = `g_yghv_hvLastProtectHit = gpa;`（old 5418 同） |

- PLAN 其它引用（`main.c:582/584/679/5476`、`protect.c:385-388`、`npt.h:51` 等）未受 t58 影响，保持原值未动。

## 3. `docs/HANDOFF.md` 改动（仍 8147 行，`459E887B…`；18 行 live 引用：yghv_hv.cpp 16 行 + main.c 2 行）

| HANDOFF 行 | 旧 → 新 | 新行实读/说明 |
|---|---|---|
| 2765 | `yghv_hv.cpp:5413` → **`:5418`** | `}`（old 5413 同）；同行 `protect.c:1223` 未动 |
| 2782 | `yghv_hv.cpp:5149` → **`:5154`** | 9.336 注释块 `*`（old 5149 同；原 FAIL 相关旧值） |
| 2785 | `yghv_hv.cpp:6784` → **`:6789`** | `* VMRUN and VMMCALL are adjacent bits …`（old 6784 同） |
| 2793 | `yghv_hv.cpp:5154` → **`:5159`** | `* was the hole: 7.1's hiding depended on the fault handler agreeing`（old 5154 同） |
| 2821 | `yghv_hv.cpp:5413` → **`:5418`** | 同 2765（**drift.txt 未列，全量扫描发现**）；句中裸号 5361/5359 为历史论断文字非 file:line，未动 |
| 2833 | `yghv_hv.cpp:6784` → **`:6789`** | 同 2785（**drift.txt 未列，全量扫描发现**） |
| 2846 | `main.c:5928` → **`:5940`** | `goto entry_failed;`（old 5928 同）；同行 `main.c:584` 未动 |
| 3146 | `yghv_hv.cpp:6264` → **`:6269`** | `* The value was always available; nobody had simply saved it.`（old 6264 同） |
| 6716 | `main.c:5978` → **`:5990`** | `LOG_ERROR("hv: control device init failed 0x%x", sv);`（old 5978 同） |
| 7337 | `yghv_hv.cpp:7060` → **`:7065`** | `(LONG64)VpData->GuestVmcb.StateSaveArea.Rip);`（old 7060 同） |
| 7567 | `yghv_hv.cpp:7323` → **`:7328`** | `* consequence on the next load: the driver entered, logged`（old 7323 同） |
| 7568 | `yghv_hv.cpp:8954` → **`:9029`** | `InterlockedIncrement(&g_yghv_hvCoresStarted);`（old 8954 同；**原 FAIL 之一**，非均匀 +75） |
| 7569 | `yghv_hv.cpp:8683` → **`:8693`** | `typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);`（old 8683 同；+10） |
| 7600 | `yghv_hv.cpp:7162` → **`:7167`** | `InterlockedExchange64(&g_yghv_hvCoreVmcbPa[coreIdx],`（old 7162 同） |
| 7601 | `yghv_hv.cpp:8780` → **`:8790`** | `* data structures it can still reach must be retained, not freed. */`（old 8780 同） |
| 7662 | `yghv_hv.cpp:9001` → **`:9076`** | `{`（old 9001 同；+75） |
| 7663 | `yghv_hv.cpp:8056` → **`:8061`** | `_IRQL_requires_same_`（old 8056 同） |
| 8073 | `yghv_hv.cpp:2513` → **`:2518`** | 当前部署口径块内“`:2513` 旧注释仍写 Two shared accumulators…”对应 t54 清理后的新起点（old 2513 = `* ARCH-02c: per-VCPU slot counters g_yghv_hvTele[slot].`，新 2518 同文本；**原 FAIL 之一**，+5） |

- **未改的 fenced / `[HIST]` 引用（实读核实为历史转录，按惯例保留原数字）**：`HANDOFF.md:2828`（```c 块内 `main.c:5578`）、`:2829`（块内 `main.c:5589`）、`:2830`（块内 `main.c:5688`）、`:3784`（```c 块内 `// main.c:5578`）、`:6710`（``` 块内 `[FAIL] … main.c:5577 …` 历史门禁输出）——main.c 的 fenced 引用；`HANDOFF.md:4482`（```c 块内 `yghv_hv.cpp:6374`）、`:5258`/`:5259`/`:5260`（``` 块内 `yghv_hv.cpp:2656/2662/2664`）、`:5268`（```c 块内 `hv/arch/yghv_hv.cpp:2483`）——fenced；`:7768`——`[HIST]` 行内 `yghv_hv.cpp:6091`。这些均不是当前行号坐标系（历史转录/展示），不按漂移表机械替换；`source_citation_check` 对它们豁免（fenced 32 条、`[HIST]` 1 条）。
- 其它非 yghv_hv.cpp / main.c 引用未动。

## 4. `docs/HANDOFF_NEXT_SESSION.md` 同步（t57 版的 live / 简写锚点随 t58 漂移）

- t57 的 NEXT 含大量**简写**行号锚点（如 `:2521`、`:4690`、`:5573-5672` 等，不以 `file:NNN` 形式出现，因此不受 `source_citation_check` 约束但语义已漂移）；t59 按 t58 树实读一并刷新：
  - 当前源码行：`yghv_hv.cpp` **9593 行 `4675CFF8…`**（mtime 15:51:39）、`main.c` **6352 行 `8896A8CF…`**（mtime 15:51:47）；备份 `work/m3f2/backup/{yghv_hv.cpp.t58pre.bak B7256A35…/9514, main.c.t58pre.bak A607EA3B…/6340}`。
  - 发生平移的锚点（旧→新）：`1959-1983→1964-1988`、`2510-2517→2515-2522`、`1947-1957→1952-1962`、`2521→2526`、`2534→2539`、`2871→2876`、`2876→2881`、`4690→4695`、`4700→4705`、`4738→4743`、`5913→5918`、`6486-6487→6491-6492`、`5573-5672→5578-5677`、`5653-5654→5658-5659`、`5655-5662→5660-5667`、`5659→5664`、`5660→5665`、`5661→5666`、`5663-5672→5668-5677`、`4680→4685`、`8826-8828→8901-8903`。
  - 未变的锚点：`:1107-1183`、`:1120-1123`、`:1125`、`:1133-1135`、`:1137`、`:1141-1144`、`:1147-1153`、`:1151`、`:1156`、`:1160`、`:1166`、`:1172`、`:1179`、`:1486`、`:12`、`:403`（全部位于前 1497 行内，t58 插入在其后）。
  - 同步了 L12（当前源码行/锚点/“t54 清理注释块”现 `yghv_hv.cpp:1964-1988`、`:2515-2522`，原 `1959-1983/2510-2517` 标注为 t54 时点）、L33（t54 注释块括号注）、L62/L80（F1 复审 findings 现位置）、L120（开工提示词锚点）、L124（t54 F1 说明加“t54 时 :1959-1983、:2510-2517；t58 后实读 :1964-1988、:2515-2522”）。其它内容（部署 `78A080BF…`、t56 性能测量、t55 F1 HAZ、F2 后续等）保持 t57 时点，未声称 F2 完成。
- **新增显式告警 bullet（§一，L13）**：t58（M3 F2 Variant A）源码进行中（15:51:39/15:51:47，尚未构建/部署/实机）；工作树 `yghv_hv.cpp` 9593 行 `4675CFF8…`、`main.c` 6352 行 `8896A8CF…` 是 fi-impl t58 修改；**当前 `bin/yuanguard_hv.sys`/`C:/yghv_pa.sys` 仍是 `78A080BF…`/335,744（t54/t57 ARCH-02c，不含 t58 源码）**；t58 构建/复审/实机未完成前不得声称镜像含 F2 修复、不得部署未验收镜像；t58 前备份见上。
- 最终 NEXT：**140 行（ReadAllLines 口径）**，SHA-256 `859593169BCA3D3E2B3E4586C573763524BA56E530C1E9257FA533B3F58828C7`，68,117 字节，mtime 15:57:27（较原 139 行增加 1 行告警）。

## 5. 最终门禁（改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `133 citation(s) in 5 document(s); 132 resolved to a real, non-blank line; 1 line(s) marked [HIST], 32 inside fenced blocks`；`[PASS] citations`；自检 6 项全 PASS；既有 `[INFO]` 同名歧义非失败 |

- 改动前 `133 citations / 130 resolved + 2 FAIL`（HANDOFF:7568 :8954、HANDOFF:8073 :2513 BLANK）；改动后 `132 resolved` 全通过，2 处 FAIL 消除，引用总数不变（PLAN/HANDOFF 为等量数字替换；NEXT 归零/新增同量 token，总数仍 133），fenced 32、`[HIST]` 1 不变。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `E25A2EE0125CF6DD4F0DF1BF54436F329E90CD635A66588B3858CEBF6FFA8C44`，mtime 15:55:00（LF 无 BOM）；`docs/HANDOFF.md` 8147 行，SHA-256 `459E887B9BFB7AA1281ABF77913D46C30036E4DE1BC4691904186FD4BE2E5D88`，mtime 15:55:00（LF 无 BOM）；`docs/HANDOFF_NEXT_SESSION.md` 140 行 `85959316…`，mtime 15:57:27。`records.txt`（`D1E5789C…`）、`README.md`（`493BFC8D…`）、`docs/CURRENT.md` 未动。
- 只读复核（t59 未改源码/bin/部署）：`yghv_hv.cpp` `4675CFF8…`/9593 行（15:51:39）、`main.c` `8896A8CF…`/6352 行（15:51:47）、`control_ioctl.h` `C5AE5CBE…`/1560、`bin/yuanguard_hv.sys` == `C:/yghv_pa.sys` == `78A080BF…`/335,744（bin mtime 15:03:10、deployed 14:00:52，均为上一版 ARCH-02c 构建，**不含 t58 源码**）；`HANDOFF.md` image-hash L8071 仍 `78a080bf…`；`yghvpa` STOPPED。未 commit/push、未执行设备操作。

## 6. 说明与后续

- t58 的 citation 与干净默认构建前置已解除（三闸门全 PASS）；已优先消息 fi-impl 与 captain。t59 只做 docs 同步；`records.txt`/`README.md`/部署口径仍为 t57 的 ARCH-02c 状态（镜像 `78A080BF…`，t58 未构建/未部署/未复审/未实机）；F2 是否完成、镜像是否更新、是否进入记录收口由后续复审/门禁/实机与记录任务决定，须如实区分 t58 工作树源码（9514→9593、6340→6352）与当前部署镜像（`78A080BF…`/335,744，t54 重建字节同 t50/t52）。若 t58 后续再改 `yghv_hv.cpp`/`main.c` 行数，需再同步。
- 备注：t58 的改动使 `t57` NEXT 及 t57 记录报告中的旧行号成为历史时点；本报告与 t57 报告均为当时实读的存档，不回溯改写。
