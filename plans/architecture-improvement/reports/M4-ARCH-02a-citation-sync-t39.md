# M4 ARCH-02a（t39 热路径回退后）docs 引用同步记录（t40 / records-integrator）

- 日期：2026-12-20 11:25–11:29（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t40（attempt 1，attempt_id `cb66bd38-9bb2-42f8-851f-22e9cc37db07`）；fi-impl 的 t39 干净默认构建被 `source_citation_check` 拦截，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（L242/L244/L245 的 protect.c / yghv_hv.cpp / main.c 行号）、`docs/HANDOFF.md`（25 行 live 引用中的 protect.c / yghv_hv.cpp / main.c 行号）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`。

## 1. 当前源码实读（t39 回退后，t40 只读复核）

- `YuanGuardHV/hv/protect.c`：**3028 行**，SHA-256 `C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C`，mtime 07:26:46（回退到 ARCH-01c backup `work/m4-arch02a/backup/protect.c.bak`；相对 t39pre 的 3023 行 t30 版，行号整体回退）。
- `YuanGuardHV/hv/arch/yghv_hv.cpp`：**9437 行**，SHA-256 `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`，mtime 02:45:11（回退到 ARCH-01c backup）。
- `YuanGuardHV/hv/features/yghv_guard.c`：**1848 行**，SHA-256 `C8F449AC8827F2FB1D2F83368066FC30947B7A592C841121DE2510B24026818E`，mtime 00:05:21（回退到 ARCH-01c backup；docs 无该文件引用，无需改）。
- `YuanGuardHV/hv/arch/npt_core.c`：**1985 行**，`6C06215CAFB2C7379735250DA9B2B4812E9D2922C94590B70FBD8C50E563E32B`，未变；`npt.h` 187 行 `EBECD426…` 未变。
- `YuanGuardHV/hv/main.c`：**6344 行**，`D00B27E11AC2E3BA568FA5D99FF160114AAD269554BE29AD98FFD7AD99781B99`，mtime 11:23:30（t39 相对 t39pre 的 6332 行 +12：trace 增加 init_fail_stage、probe pa/va a/b、base a/b derived、ctx refusals；新增行在 5920 之前，所以 ≥约 5905 的引用 +12，之前引用不变：5903→? 不涉及；受影响的 docs 引用只有 main.c 5920→5932、5970→5982）。
- `mem_island.c` 475 行 `891C0C96…`（11:23:11）、`mem_island.h` 106 行 `CBB349FF…`（11:23:11）：docs 中对这两个文件无 `file:line` 形式引用，无漂移需处理。
- 核对方法：`work/m4-arch02a/t39-drift.txt` 的 t39pre→new 映射（脚本 `t39-drift.py`）之外，本任务独立用 `work/m4-arch02a/backup/{protect.c,yghv_hv.cpp,main.c,yghv_guard.c,npt_core.c}.t39pre.bak` 与当前源码做 SequenceMatcher 并扫描 PLAN/HANDOFF/NEXT 全部引用；对每个漂移 token 核对“old(t39pre) 行文本 == new(t39 当前) 行文本”均为 **SAME**，再对当前目标行逐条实读。
- 改动前基线 `source_citation_check`（exit 1）：`128 citations / 124 resolved / 1 [HIST] / 28 fenced`，3 处 FAIL：`HANDOFF.md:2796 cites protect.c:346 - BLANK`；`HANDOFF.md:7567 cites yghv_hv.cpp:7270 - BLANK`；`HANDOFF.md:7569 cites yghv_hv.cpp:8630 - BLANK`。其余许多引用落在非空但错位行（检查器不报），本任务按全量映射全部校正。

## 2. `docs/PLAN.md` 改动（仍 588 行；L242/L244/L245 共 7 处替换）

| PLAN 行 | 旧引用 → 新引用（当前源码） | 新行实读/说明 |
|---|---|---|
| 242 | `protect.c:2256` → `protect.c:2253`；`main.c:5920` → `main.c:5932` | 2253 `*rip_rel = 1;`（HOOK 路径 G3 解码处，旧 2256 同文本）；5932 `goto entry_failed;`（旧 5920 同；Bare-metal smoke 失败早退块，新 5921 为 `}`）。本行其他引用 `main.c:582`、`npt_core.c:1166`、`npt.h:51` 未变；`protect.c:2253` 与 `protect.c:2256` 都在当前文件（2253 是 `*rip_rel = 1;`，2256 是 `return (int)(after+imm);`） |
| 244 | `protect.c:406-409` → `protect.c:385-388`；`yghv_hv.cpp:6731` → `yghv_hv.cpp:6716`；`main.c:5970` → `main.c:5982` | 385 `static volatile LONG g_fake_alt_active;  /* a core is running on the alt NPT */`（385-388 块与旧 406-409 逐行同文）；6716 `* VMRUN and VMMCALL are adjacent bits of the same field, which is how a tree`（旧 6731 同）；5982 `LOG_ERROR("hv: control device init failed 0x%x", sv);`（旧 5970 同；206-B YghvHvEntry 失败早退上下文）。本行 `main.c:679`、`main.c:5476` 未变（t36 已改，t39 未触及） |
| 245 | `yghv_hv.cpp:5108` → `yghv_hv.cpp:5092`；`yghv_hv.cpp:5377` → `yghv_hv.cpp:5361` | 5092 为 9.336 注释块中的 `*` 行（旧 5108 同）；5361 `g_yghv_hvLastProtectHit = gpa;`（旧 5377 同）。新 5377 现为 `UINT64 ec;`（另一函数局部），5361 才是原引用块内行 |

## 3. `docs/HANDOFF.md` 改动（仍 8139 行；25 行 live 引用、30 处数字替换）

全部只改 **live** 行；fenced 历史转录与 `[HIST]` 行未动（见 §4）。逐条：

| HANDOFF 行 | 旧 → 新 | 新行实读/说明 |
|---|---|---|
| 2765 | `protect.c:1226` → `protect.c:1223`；`yghv_hv.cpp:5372` → `yghv_hv.cpp:5356` | 1223 为新 protect.c 中 getter 区域的分隔注释 `/* ---- */`（旧 1226 同文本；历史正文把它当 getter 行本身，t33 已注明该引用在 t30 前就不精确，本次只回退数字）；5356 `}`（altPa 块尾，旧 5372 同） |
| 2782 | `yghv_hv.cpp:5108` → `:5092` | 9.336 注释块内 `*` |
| 2783 | `protect.c:401` → `:380` | `static volatile LONG g_fake_mode;` |
| 2785 | `yghv_hv.cpp:6731` → `:6716` | `* VMRUN and VMMCALL are adjacent bits …` |
| 2792 | `protect.c:382` → `:360` | `g_protect_cr3_list[i] = (i < g_protect.target_count)` |
| 2793 | `protect.c:354` → `:332`；`yghv_hv.cpp:5113` → `:5097` | 332 `return NULL;`（旧 354 同）；5097 `* was the hole: 7.1's hiding depended on the fault handler agreeing`（旧 5113 同） |
| 2796 | `protect.c:346-349` → `:324-327` | 324 `uint32_t t, i;` 至 327 `for (i = 0; i < g_protect.targets[t].page_count; i++) {`（旧 346-349 逐行同文本；本次三处 FAIL 之一） |
| 2821 | `yghv_hv.cpp:5372` → `:5356` | 同 2765 |
| 2833 | `yghv_hv.cpp:6731` → `:6716` | 同 2785 |
| 2846 | `protect.c:2428` → `:2425`；`main.c:5920` → `:5932` | 2425 `RtlCopyMemory(wmap + (func_va & (HV_PAGE_SIZE - 1)), patch,`（旧 2428 同）；5932 `goto entry_failed;`（旧 5920 同） |
| 2859、2872 | `protect.c:406-409` → `:385-388` | `static volatile LONG g_fake_alt_active;  /* a core is running on the alt NPT */` 段 |
| 2880 | `protect.c:382` → `:360` | 同 2792 |
| 2900 | `protect.c:2526` → `:2523` | 2523 `page_pa = MmGetPhysicalAddress(`（旧 2526 同；仍位于 `yghv_protect_remove_hook_locked` 内，历史正文所称 `yghv_protect_npt_split_4k` 为既有不精确，t33 已注明） |
| 3146 | `yghv_hv.cpp:6200` → `:6196` | `* The value was always available; nobody had simply saved it.`（旧 6200 同） |
| 5294 | `protect.c:1961` → `:1958` | 旧 1961→新 1958，均为 `}`（`g_protect.targets[i].process` 引用段之后、函数收尾附近） |
| 6716 | `main.c:5970` → `:5982` | `LOG_ERROR("hv: control device init failed 0x%x", sv);`（旧 5970 同） |
| 7337 | `yghv_hv.cpp:7007` → `:6992` | `(LONG64)VpData->GuestVmcb.StateSaveArea.Rip);`（旧 7007 同） |
| 7567 | `yghv_hv.cpp:7270` → `:7255` | `* consequence on the next load: the driver entered, logged`（旧 7270 同；本次三处 FAIL 之一，旧 7270 为 BLANK） |
| 7568 | `yghv_hv.cpp:8892` → `:8877` | `InterlockedIncrement(&g_yghv_hvCoresStarted);`（旧 8892 同） |
| 7569 | `yghv_hv.cpp:8630` → `:8615` | `typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);`（旧 8630 同；本次三处 FAIL 之一，旧 8630 为 BLANK） |
| 7600 | `yghv_hv.cpp:7109` → `:7094` | `InterlockedExchange64(&g_yghv_hvCoreVmcbPa[coreIdx],`（旧 7109 同） |
| 7601 | `yghv_hv.cpp:8727` → `:8712` | `* data structures it can still reach must be retained, not freed. */`（旧 8727 同） |
| 7662 | `yghv_hv.cpp:8939` → `:8924` | `{`（旧 8939 同） |
| 7663 | `yghv_hv.cpp:8003` → `:7988` | `_IRQL_requires_same_`（旧 8003 同） |

未改的 HANDOFF live 引用（实读/映射确认未漂移）：`main.c:679`（L2825，t36 值，t39 未触及）、`main.c:584`（L2846）、`main.c:4891`（L3227）、`main.c:5451`（L5515）、`main.c:5476`（L6715）、`main.c:5039`（L7669）、`main.c:734`（L1399）、`npt_core.c:866`（L2836/2838/2879）、`npt_core.c:1544-1552`（L2905）、`npt_core.c:1267`（L3032）、`npt_core.c:250`（L5297）、`npt_core.c:471-539`（L7843）、`npt.h:29`（L4924）等；未变文件引用全部保留。

## 4. 未改的 fenced / `[HIST]` / NEXT（并核实不属于本次漂移或不可按 t30 映射机械改）

- **`docs/HANDOFF_NEXT_SESSION.md`（未改，97 行 `EC4E2D9C…`）**：本文件是 t26（ARCH-01c 时点）版本；其 L24（live）与 L85（fenced）引用的 `protect.c:387-392` 指向 `yghv_protect_retire_reclaim` 注释+函数。**t39 将 protect.c 回退到 ARCH-01c backup（C45994F4…/3028 行），实读当前 protect.c 387–392 正好是** `/* ARCH-01c: PASSIVE-only retirement reclaim…` 注释（387–389）+ `void yghv_protect_retire_reclaim(void) {`（390）+ `if (g_npt_alt_ready) (void)npt_retire_reclaim(&g_npt_alt);`（391）+ `}`（392）。因此在当前真实源码里 `protect.c:387-392` 又**完全正确**，不应应用“t39pre→新”的 387→365 机械映射（那会把原本 ARCH-01c 坐标的引用改错）。本任务未改 NEXT。全量扫描确认 NEXT 中无 protect.c/yghv_hv.cpp/main.c 的其他数值引用需要处理（其 `protect.c:387-392` 已在正确坐标）。整篇仍待 t34 在实机通过后重写。
- **HANDOFF fenced 引用**：`HANDOFF.md` 的 L2761/L2762/L2817/L2818（`protect.c:311`/`:1223`）、L4482（`yghv_hv.cpp:6374`）、L5018/5021/5024/5030（`yghv_hv.cpp:1396/1411/1425/1425`）、L5258/5259/5260/5268（`yghv_hv.cpp:2656/2662/2664/2483`）都是 ``` 代码块内的历史转录，t33 起一直未改；且它们在 t30 之前的旧文件里就与所引行文本不匹配（例如旧 protect.c 311 实为 `* stores KPROCESS.DirectoryTableBase = PFN only…` 而非代码块里示意的 `g_fake_alt_active` 定义；真实定义在当前 385 / 旧 406，t30 前在 385 的更早处），属于历史展示残留。它们不参与 checker（28 fenced 豁免），本次**保持原样不改**。t36 后 fenced 的 main.c 示意数（L2828–2830、L3784 现为 5578/5589/5688/5578）也保持 t36 状态、未受 t39 影响（t39 的 +12 插入在 5920 之前，5578–5688 这些行号前后文本未动）。
- **`[HIST]` L7768**：`HANDOFF.md:7768` 是 `[HIST]` 标记的历史记录行，内含 `yghv_hv.cpp:6091`；按约定 `[HIST]` 原文保留不改。t39 后的映射显示旧 6091 的文本现位于新 6087，但该行只是历史陈述，不属本次改正范围；检查器 `[HIST]` 1 条仍豁免。
- **L6710**：`[FAIL] PLAN.md line 97 cites main.c:5577` 为既有历史检查器输出（围栏/说明），保留 5577 不变。
- 其它改动文件：`docs/HANDOFF.md` 无 yghv_guard.c / mem_island.c/.h 引用（全量扫描 0 条），故 t39 对这些文件的改动无 docs 引用影响。

## 5. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |

- 改动前 cite：`128/124 + 3 FAIL`（HANDOFF.md:2796 `protect.c:346` BLANK；:7567 `yghv_hv.cpp:7270` BLANK；:7569 `yghv_hv.cpp:8630` BLANK）；改动后 `128/127` 全部通过，3 处空行 FAIL 消除、无新增引用/删除引用，fenced 28、`[HIST]` 1 不变。
- 改后文件：`docs/PLAN.md` 588 行，SHA-256 `22B1C70C8E00997B16CE791797CCD8B1AB1DED542C1B59EA7397E91DB3A1DB90`，mtime 11:27:24，LF 无 BOM；`docs/HANDOFF.md` 8139 行，SHA-256 `FE498090CD50C8F482413C9B0AC8F20EBBA2FD6E969BB2A99393C31626B4D1AA`，mtime 11:27:24，LF 无 BOM；`docs/HANDOFF_NEXT_SESSION.md` 未改 `EC4E2D9C…CDB55`。
- 源码/产物（t40 只读，未改）：protect.c `C45994F4…`/3028、yghv_hv.cpp `2C069A6E…`/9437、yghv_guard.c `C8F449AC…`/1848、npt_core.c `6C06215C…`/1985、npt.h `EBECD426…`/187、main.c `D00B27E1…`/6344、mem_island.c `891C0C96…`/475、mem_island.h `CBB349FF…`/106；`bin/yuanguard_hv.sys` == `C:/yghv_pa.sys` == `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`/329,088（mtime 08:28:11，ARCH-01c 回退态）；`bin/artifact_manifest.json` `generated_at=2026-12-20 11:21:50 +08:00`，image=deployed=`1E270791…`/329,088；`HANDOFF.md` image-hash L8071 仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`（未改）；`yghvpa` STATE : 1 STOPPED。未 commit/push、未执行设备操作。

## 6. 给 t39 / 后续收口（t34）的说明

- **t39 构建前置已解除**：三闸门 exit 0；fi-impl 可重跑干净默认构建。若 t39 之后再改 protect.c/yghv_hv.cpp/main.c/yghv_guard.c 行数，docs 需再次同步（当前最新真相：protect.c 3028 行、yghv_hv.cpp 9437 行、main.c 6344 行、yghv_guard.c 1848 行、npt_core.c 1985 行；docs 中的 live 行号已对齐本报告 §2–§3）。
- **t34 仍未收口**：t34 因 ARCH-02a 两次实机未通过（10:14 崩溃已回退；t35 修复后又有 t39 二次崩溃修复进行中）已置 failed；records/README/NEXT 仍是 ARCH-01c 态。待实机（正常加载/运行/卸载）真正通过、captain 写出 device 报告与证据后再重派 t34；不得仅凭 docs 同步把 ARCH-02 写 `device-current`。ARCH-02a 的回退/修复历史（t30 初版、t35、t39 回退热路径到 ARCH-01c + 保留 npt_core 缓存与 mem_island 诊断）应在最终报告与 records limitations 中如实记录。
- 既有历史性不精确（t33 已记录、本次仅回退数字未重写正文）：HANDOFF:2765 的 `protect.c:1223` 实为分隔注释行（真实 `g_fake_alt_active` 定义在当前 protect.c:385、getter 返回在 :1355）；HANDOFF:2900 `protect.c:2523` 位于 `yghv_protect_remove_hook_locked` 而非正文所称 `yghv_protect_npt_split_4k`；L3227 裸号 `5892` 与现文件不符等。
