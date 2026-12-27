# M4 ARCH-02a docs 行号引用同步记录（t33 / records-integrator）

- 日期：2026-12-20 09:36–09:56（本地，Asia/Shanghai）
- 角色：records-integrator（仅记录维护；**未** 改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t33（attempt 1，attempt_id `65f15024-0262-4d7e-9810-d66d77742911`）；fi-impl 的 t30 ARCH-02a 干净默认构建被 `source_citation_check` 拦截，本同步为其构建前置。
- 写出范围：`docs/PLAN.md`（L242–245 中漂移的 file:line 与随之失效的最小措辞）、`docs/HANDOFF.md`（27 行 live 引用中的漂移数字）、本报告。未改 `docs/HANDOFF_NEXT_SESSION.md`（见 §5）。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP）**；**validate-plan PASS records=22（exit 0）**。`docs/HANDOFF.md` image-hash 行未改，仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`。

## 1. 当前源码实读（t30 后，以当前文件为准）

- `YuanGuardHV/hv/arch/npt_core.c`：**1985 行**，SHA-256 `6C06215CAFB2C7379735250DA9B2B4812E9D2922C94590B70FBD8C50E563E32B`，mtime 09:13:28（相比旧版 1986 行 −1；删 1 行空行导致后面行号整体 −1）。
- `YuanGuardHV/hv/arch/yghv_hv.cpp`：**9452 行**，SHA-256 `2FF21F79F09935280F85E4B8DAB32D9B4BFD0C36AE2747A5F3E6C795ABF125FA`，mtime 09:20:46；`YuanGuardHV/hv/protect.c`：**3023 行**，SHA-256 `44DDF5117AB79ADCA9A79048200800A4A38FC3F9B6F4EE42AA40D62F638BF4D9`，mtime 09:26:44；`YuanGuardHV/hv/main.c`：**6315 行**，SHA-256 `D707EA4DE0237D8871DB620763F39055C4168DDE9CDB2003D61CC548D408B69B`，mtime 09:38:00（fi-impl 在 09:38 的最终改动：`yghv_ctx_dm_init` probe 改 PASSIVE 用 `MmGetVirtualForPhysical` 取 direct-map alias，比上一版再 +9 行 → main.c 5876→5903、5926→5953；不是早先 docs_drift.txt 的 5894/5944）。
- 其它本次改动文件（仅供参考，没有 docs 引用漂移被本任务修改）：`features/yghv_guard.c` 1861 行 `008369CE…`（mtime 09:15:14）、`mem/mem_island.c` 449 行 `0E7070D4…`（mtime 09:34:04）；`common/npt.h` 187 行未变 `EBECD426…`。
- 改动前门禁基线（t33 开始时，09:37 左右）：`source_citation_check` exit 1，`128 citations / 126 resolved / 1 [HIST] / 28 fenced`，失败行 `[FAIL] PLAN.md line 243 cites npt_core.c:1350 - line 1350 of npt_core.c is BLANK`（新 1349 为 `desired_large = …`，CAS 实际在 1360–1361）；`HANDOFF.md:2900` 的 `protect.c:2523` 当时是非空但语义错位行（实际是新 `h = &g_protect_hooks[hook_id];`），检查器不报但本任务一并校正到 2526（`page_pa = MmGetPhysicalAddress(`，位于 `yghv_protect_remove_hook_locked` 内）。`validate-plan` PASS records=22、`docs_check` PASS（文档完好）。
- 映射方法：对 fi-impl 的 `work/m4-arch02a/docs_drift.txt` / `docs_drift_latest.txt` 的 76 条 PLAN/HANDOFF 引用，以 `work/m4-arch02a/backup/*.bak` 与当前源码做 SequenceMatcher 行映射，并对所有映射行逐条核对“旧行文本 == 新行文本”（58 处发生偏移的引用 0 文本不一致），再对关键目标行（如 `npt_split_2mb_to_4kb`、`npt_merge_4kb_to_2mb`、`desired_large`、CAS、`npt_set_page_perm`、`npt_page_is_large`、`g_fake_mode`、`g_protect_cr3_list`、`yghv_protect_remove_hook_locked` 内 `MmGetPhysicalAddress`、`main.c` 5903/5953、`yghv_hv.cpp` 的区域注释）做直接 `Select-String`/逐行实读确认。注意 fi-impl 附带的 `docs_drift.txt` 是 main.c 上一版（6306 行，5876→5894/5926→5944）；本报告与写入均以最终 6315 行版（5876→5903、5926→5953）为准。

## 2. `docs/PLAN.md` 改动（仍 588 行；L242–245 共 5 行、16 处片段替换）

| PLAN 行 | 旧引用 → 新引用（当前源码实读） | 语义落点 / 说明 |
|---|---|---|
| 242 | `main.c:5876` → **`main.c:5903`** | `goto entry_failed;`（新 5903；main.c 最终 6315 行，+27 后旧 5876 行对应 5903，逐字相同） |
| 242 | `npt_core.c:1167` → **`npt_core.c:1166`** | `int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){` 定义行（旧 1166 现为 `}` 前空行后的上一函数结尾；新定义 1166，后面 1167 是 `npt_entry_t *pd, *pt;`） |
| 242 | `protect.c:2253` → **`protect.c:2256`** | hook 路径 `*rip_rel = 1;`（旧 2253 文本同；在新 protect.c 中仍是该赋值语句所在行/G3 decode 函数内）；`npt.h:51` 未漂移保留 |
| 243 | `npt_merge_4kb_to_2mb`（`npt_core.c:1268`）→ **`:1267`** | 定义行 `int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {` |
| 243 | `npt_identity_map_range` 写 `:1072` → **`:1071`** | `e2[p1].all=pa\|NPT_LARGE_PAGE_FLAGS;`（旧 1072 行文本一致，新版 1071） |
| 243 | merge 写回 `:1350-1362` → **`:1349-1361`**，其中 `:1350` 算 `desired_large` → **`:1349`**、`:1361-1362` 完整 64 位值 CAS → **`:1360-1361`** | 实读新文件：1349 `desired_large = (base & 0x000FFFFFFFE00000ULL) \| refFlags \| NPT_LARGE_PAGE_FLAGS;`；1350 空行；1351–1358 reader_epoch 检查；1360 `if (InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,` + 1361 `(LONG64)desired_large, (LONG64)pde0) != (LONG64)pde0) {`。故正文内 `:1350`/`:1361-1362` 也同步为 `:1349`/`:1360-1361`，保持“算 desired_large / 完整 64 位值 CAS”语义 |
| 243 | `npt_set_page_perm` 现 `:1674` → **`:1673`**，`:1685-1690` → **`:1684-1690`** | 实读：1673 定义 `int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){`；1684 读 `pdeval=InterlockedCompareExchange64(...)`；1685 `if(pdeval & YGHV_NPT_LARGE_BIT){`；1688 算 `nv`；1689–1690 完整 64 位值 CAS 成功 `return STATUS_SUCCESS;`。旧文中 `:1685-1690` 起于 large 判定而非读值，统一改为 `:1684-1690` 覆盖读值→判定→CAS→返回，语义准确 |
| 244 | `yghv_hv.cpp:6716` → **`:6731`**；`main.c:5926` → **`:5953`**；`protect.c:385-388` → **`:406-409`** | 实读：6731 `* VMRUN and VMMCALL are adjacent bits of the same field, …`（旧 6716 文本相同；注意该注释在新文件中位于 Hook 相关配置处，文中“ASID 唯一写入点…恒 1”是历史论断的保留原文，本任务只同步行号）；`main.c:5953` `LOG_ERROR("hv: control device init failed 0x%x", sv);`（206-B 的 YghvHvEntry 失败早退上下文）；`protect.c:406` `static volatile LONG g_fake_alt_active;  /* a core is running on the alt NPT */` … 409（`406-409` 与原 385–388 文本差异仅为 407 之后插入了 `yghv_protect_retire_reclaim` 注释/包装前移；实读 406 为 `g_fake_alt_active` 定义行，409 为注释续行）。`main.c:678`、`main.c:5475` 未漂移 |
| 245 | `yghv_hv.cpp:5092` → **`:5108`**；`yghv_hv.cpp:5361` → **`:5377`**；裸号“INVLPGA 从未执行…注释（5359）”已过时 → 改为“INVLPGA 从未执行，注释承诺的行为从未发生”并去掉裸号 5359 | 实读：新 5108 为 9.336 注释块内的 `*` 行（旧 5092 同一注释块；新块首 5106，5108 为旧 5092 精确对应行）；新 5377 `g_yghv_hvLastProtectHit = gpa;`（旧 5361 文本相同）；实读当前 5365–5367 是 `if (use_invlpga) yghv_protect_fake_invpga_armeds(...)`、5377 在同一 9.285/9.289 INVLPGA 上下文内。说明：当前源码的这段注释/INVLPGA 调用结构已含 ARCH-02a/先前轮次变更（`use_invlpga` 变量），文中 9.739 的“从未执行”属于历史分析，本任务**仅同步行号**、不改写历史论断；裸号 5361/5359 已随 shift 失效，改成不含错位数字的等价描述 |

## 3. `docs/HANDOFF.md` 改动（仍 8139 行；27 行 live 引用、34 处数字替换）

全部只替换 **非围栏（live）** 行中的漂移引用；围栏内历史片段（L2761–2762、L2817–2818、L4482、L5018–5268 等）是历史转录，不改（检查器亦豁免围栏）。逐条：

| HANDOFF 行 | 旧 → 新 | 当前新行实读/说明 |
|---|---|---|
| 2765 | `protect.c:1223` → `protect.c:1226`；`yghv_hv.cpp:5356` → `yghv_hv.cpp:5372` | 实读：新 `protect.c:1226` 是分隔注释行 `/* ------------------------------------------------ */`（旧 1223 同为该分隔注释行——说明这条历史引用在 t30 之前就已不精确，真实 getter `return InterlockedCompareExchange(&g_fake_alt_active,0,0);` 在旧 1355 / 新 **1358**，函数 `yghv_protect_fake_alt_active` 在旧 1354 / 新 1357）；t33 只按 fi-impl 漂移表与行文本映射机械同步数字 1223→1226，不改写历史分析正文。`yghv_hv.cpp:5356`→新 **5372** 为新 `}`（5369–5372 `if (altPa) { NCr3=altPa; VmcbClean=0; }` 块尾，也是旧 5356 的同一 `}`；关于该处守卫的 9.739 历史论断未改） |
| 2782 | `yghv_hv.cpp:5092` → `:5108` | 9.336 注释块（新 5106 起） |
| 2783 | `protect.c:380` → `:401` | `static volatile LONG g_fake_mode;`（新 401） |
| 2785 | `yghv_hv.cpp:6716` → `:6731` | `* VMRUN and VMMCALL are adjacent bits of the same field, …`（新 6731） |
| 2792 | `protect.c:360` → `:382` | `g_protect_cr3_list[i] = (i < g_protect.target_count)` |
| 2793 | `protect.c:332` → `:354`；`yghv_hv.cpp:5097` → `:5113` | 354 `return NULL;`（旧 332 同）；5113 `* was the hole: 7.1's hiding depended on the fault handler agreeing` |
| 2796 | `protect.c:324-327` → `:346-349` | 实读 346 `uint32_t t, i;`、347 `uint64_t page = gpa & ~0xFFFULL;`、348–349 循环头（旧 324–327 逐行对应） |
| 2821 | `yghv_hv.cpp:5356` → `:5372` | 同 2765；该句末裸号“5361/5359”未改（属于历史论断文字，非 file:line 引用；见 §6 备注） |
| 2833 | `yghv_hv.cpp:6716` → `:6731` | 同 2785 |
| 2846 | `protect.c:2425` → `:2428`；`main.c:5876` → `:5903` | 2428 `RtlCopyMemory(wmap + (func_va & (HV_PAGE_SIZE - 1)), patch,`（旧 2425 同）；5903 `goto entry_failed;`（main.c 6315 行版） |
| 2859、2872 | `protect.c:385-388` → `:406-409` | 实读 406 `static volatile LONG g_fake_alt_active;  /* a core is running on the alt NPT */` |
| 2880 | `protect.c:360` → `:382` | 同 2792 |
| 2900 | `protect.c:2523` → `:2526` | `page_pa = MmGetPhysicalAddress(`（新 2526，位于 `yghv_protect_remove_hook_locked` 内；旧 2523 现已变为 `h = &g_protect_hooks[hook_id];` 非空但错位，本任务语义校正）；文中函数名 `yghv_protect_npt_split_4k` 为历史行文保留不动 |
| 2905 | `npt_core.c:1545-1553` → `:1544-1552` | 1544 `int npt_page_is_large(npt_mgr_t*m,uint64_t g){` … 1552 `}`（逐行同旧 1545–1553） |
| 3032 | `npt_core.c:1268` → `:1267` | `int npt_merge_4kb_to_2mb(...)`（新 1267） |
| 3146 | `yghv_hv.cpp:6196` → `:6200` | `* The value was always available; nobody had simply saved it.`（新 6200；旧 6196） |
| 5294 | `protect.c:1958` → `:1961` | 旧 1958 `}` 映射新 1961 `}`（`g_hook_stub_pages` 之后释放段所在函数末尾附近；只同步数字，未改 2438/2501 裸号；当前源码 `g_hook_stub_pages[...] = NULL` 在 2501/2564/2577，行文中“2438/2501”是历史记录，不改写） |
| 6716 | `main.c:5926` → `:5953` | 5953 `LOG_ERROR("hv: control device init failed 0x%x", sv);`；旧 5926 同文本 |
| 7337 | `yghv_hv.cpp:6992` → `:7007` | `(LONG64)VpData->GuestVmcb.StateSaveArea.Rip);`（旧 6992 同；在 `yghv_hv.cpp` 的 GuestRipSet 赋值上下文） |
| 7567 | `yghv_hv.cpp:7255` → `:7270` | `* consequence on the next load: the driver entered, logged`（旧 7255 同） |
| 7568 | `yghv_hv.cpp:8877` → `:8892` | `InterlockedIncrement(&g_yghv_hvCoresStarted);` |
| 7569 | `yghv_hv.cpp:8615` → `:8630` | `typedef NTSTATUS (*PFN_TERMINATE_THREAD)(NTSTATUS);` |
| 7600 | `yghv_hv.cpp:7094` → `:7109` | `InterlockedExchange64(&g_yghv_hvCoreVmcbPa[coreIdx],` |
| 7601 | `yghv_hv.cpp:8712` → `:8727` | `* data structures it can still reach must be retained, not freed. */` |
| 7662 | `yghv_hv.cpp:8924` → `:8939` | `{`（旧 8924 逐字对应新 8939） |
| 7663 | `yghv_hv.cpp:7988` → `:8003` | `_IRQL_requires_same_` |

未漂移、保持原样的 HANDOFF 引用（实读确认）：`npt_core.c:866`（L2836/2838/2879）、`npt_core.c:250`（L5297）、`npt_core.c:471-539`（L7843）、`main.c:733`（L1399）、`main.c:678/5475/583/5577` 等、`npt.h:51/:29`、`protect.c` 以外未变动文件引用；围栏内旧行号转录一律保留（`[HIST]` 1 条 L7768 未改）。

## 4. 最终门禁（全部改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `128 citation(s) in 5 document(s); 127 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条既有 `[INFO]` 同名歧义提示非失败 |

- 改动前 cite 为 `128/126 + 1 FAIL`（PLAN.md:243 → npt_core.c:1350 空行）；改动后 `128/127`，唯一 `[HIST]` 为既有围栏/历史条目，fenced 28 不变，无新增/删除引用，无漂移 FAIL。
- 改后文件最终状态：`docs/PLAN.md` 588 行（ReadAllLines），SHA-256 `2F43EFE05C609A3406ACEE74C53F89B57A7EBE115E6C4E3AA857B6AF29940F3E`，mtime 09:43:59，无 BOM/LF；`docs/HANDOFF.md` 8139 行，SHA-256 `42CE43563BB9EB3F95C6D54F43A80F8D2DF8E6518563DF172ECBCC03DC55801F`，mtime 09:50:45，无 BOM/LF；`docs/HANDOFF_NEXT_SESSION.md` 未改 `EC4E2D9C…CDB55`（97 行）。
- 源码未变（t33 仅只读）：npt_core.c `6C06215C…`/1985、npt.h `EBECD426…`/187、yghv_hv.cpp `2FF21F79…`/9452、protect.c `44DDF511…`/3023、main.c `D707EA4D…`/6315、yghv_guard.c `008369CE…`/1861、mem_island.c `0E7070D4…`/449；`docs/HANDOFF.md` image-hash 行仍 `1e2707915db14b523d74d01da3aa80a2e52953576dd6605fee22c1014e167b8a`（未改，本轮未部署新镜像）；未 commit/push。
- 只读复核时注意到：t33 同步完成、通知 fi-impl 之后，`YuanGuardHV/bin/yuanguard_hv.sys` 于 09:55:47 被 fi-impl 的 t30 默认构建更新（SHA-256 `95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926`，2916 行文本/新构建产物）；`C:/yghv_pa.sys` 仍为已部署 ARCH-01c `1E270791…`/329,088（未部署），HANDOFF image-hash 未改。t33 未改动 bin。最终构建 ID/门禁/实机状态以 t30/t34 报告为准。

## 5. `docs/HANDOFF_NEXT_SESSION.md`（未改，供 t34 处理）

- 该文件仍是 t26 的 ARCH-01c 同步版（97 行）。其中对本次五个文件的引用唯一处为 `protect.c:387-392`（L24 live、L85 在围栏内 `text` 提示词里），指向旧 ARCH-01c `yghv_protect_retire_reclaim` 注释/函数范围（旧行 387–392）。新 protect.c 中 `yghv_protect_retire_reclaim` 已移到约 408–413（旧 387 注释文本映射到新 408；实测新 411 `void yghv_protect_retire_reclaim(void) {` 位于新 408–413 注释/函数）。为什么本任务不改 NEXT：它是 t26 旧版整篇记录（其余大量 ARCH-01c 与 1986 行源码相关叙述——如 npt_core.c 旧 `74E30E3E…`/1986 行锚点、`g_npt_res:250`、`npt_reserve_topup:471-539` 等——都将在 t34 实机后收口中整体重写为 ARCH-02a 同步版）；本次只修 PLAN/HANDOFF 即可解除 t30 构建拦截（source_citation_check 对 NEXT 该处仅 `[PASS]` 因它是围栏/非阻断；L24 live 亦在 387 旧行=新 387 `static NTSTATUS yghv_protect_add_page_for_locked` 声明附近仍非空但语义旧）。**t34 重写 NEXT 时务必以 t30 最终源码行号（尤其 protect.c 408–413 等）与真实构建/实机结果为准**。
- 范围外未改：`README.md`（ARCH-01c 状态/§1.2 旧链接锚点）与 `schema/records.txt`（ARCH-01 仍是 ARCH-01c 证据）——ARCH-02a 记录收口留待 t34（见 §7 预备清单）；历史报告内旧行号保留。

## 6. 备注与后续（给 t30/t34/gates）

- fi-impl 的 `docs_drift.txt`（6306 行 main.c 快照）已落后于最终 main.c 6315 行；本同步以 09:38 之后最终 main.c 的 `docs_drift_latest.txt` 与实读为准：**main.c 的 5903/5953 才是当前正确行号**（不是 5894/5944）。t30 构建若再改源文件行数，请重跑漂移扫描并告知。
- 历史叙述/裸号：PLAN.md L245 的裸号“5361/5359 的 INVLPGA/注释（5359）”已随行号偏移失效；本任务在 L245 将其改为不带裸号的等价描述；HANDOFF L2821 仍含裸号 5361/5359（非 file:line 引用，检查器不管，是历史论断原文，本次保留，t34 若要统一措辞可复核）。HANDOFF L5294 裸号 2438/2501 属历史记录亦未改。
- **t30 之前就存在的历史性陈旧（不是本次漂移引入，t33 未重写正文）**：按「旧备份相应行文本 == 新源码映射行文本」核对时发现，HANDOFF 部分历史论断里的旧行号/裸号即使在 `work/m4-arch02a/backup/*.bak`（t30 之前）也未必命中论断所述代码。已确认例：HANDOFF:2765 `protect.c:1223`（旧/新均落在分隔注释行；实际 `g_fake_alt_active` getter 返回在旧 1355 / 新 **1358**，定义在旧 385 / 新 **406**）；HANDOFF:2792/2880 `protect.c:360`（旧/新文本均映射到 `g_protect_cr3_list[i] = (i < g_protect.target_count)`，位于 `yghv_protect_refresh_cr3_list_locked`，正文却当作 TlbControl/INVLPGA 模式说明的证据）；HANDOFF:2793 `protect.c:332`（旧/新均 `return NULL;`）、`yghv_hv.cpp:5097`（旧/新均注释行）、HANDOFF:2900 `protect.c:2523→2526`（旧/新均为 `page_pa = MmGetPhysicalAddress(`，实际位于 `yghv_protect_remove_hook_locked` 内而非正文所称 `yghv_protect_npt_split_4k`）。本次任务范围是“同步因 ARCH-02a 行号变动漂移的引用”，故这些只按 fi-impl 映射表/行文本同映射更新数字，**不擅自改写 9.x 历史分析正文**；t34 记录 ARCH-02a 时不应把旧 9.739/9.742 历史论断当现行事实，若要校订这些历史段落应单独核对并明确标注。另有 HANDOFF L5294 `protect.c:1958→1961`：旧 1958 / 新 1961 是同一 `}`（在 `g_protect.targets[i].process` 引用段之后），而 `g_hook_stub_pages[...] = NULL` 实际在旧 2498/2561/2574、新 **2501/2564/2577**（正文裸号 2438/2501 未动）。
- 报告文件 `reports/M4-ARCH-02a-citation-sync.md`（本文件）是 t33 产出；t34 实机/构建后应写 `M4-ARCH-02a-*` 收口报告并更新 records/README/NEXT。

## 7. 给 t34（ARCH-02a 收口）的 README / records 预备清单（只预备，未改）

1. **records 顶部 CURRENT values 与 ARCH 行**：`ARCH-02` 是单条记录（`static` 现状），若 t30/t31/t32 复核/门禁/实机全部通过才可升级为 `present | device-current`（否则保持 `static`/或按实际证据级别），重算 `TOTAL/GROUP` 的 ok/partial/todo（当前 `TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`、`GROUP ARCH total=5 ok=1 partial=2 todo=2`；`ARCH-02` 升 ok 后 `GROUP ARCH ok=2 partial=1 todo=2`、TOTAL `ok=9 partial=11 todo=2`，以 validate-plan 实算为准，不预设）。
2. **`ARCH-02` 行的 `build_config`/`artifact_id`**：按 t30 最终 `BUILD_ID` + 新镜像 SHA-256（待构建完成后填写，不在 docs 预填；`artifact_id=build_<BUILD_ID>+<最终镜像哈希>+bin/artifact_manifest.json`）；构建环境（clean-env、默认 206+coexist+gnpt）、构建退出码/Build SUCCESS/`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`、可复现对比（如与 t31 一致）、map hash/size 均以报告实读为证。
3. **`ARCH-02` 行 `source_refs`**：实读更新到 t30 最终源码行号：`npt_core.c`（最终 1985 行/`6C06215C…`，本次引用的 `npt_split_2mb_to_4kb` 1166、`npt_merge_4kb_to_2mb` 1267、`desired_large` 1349/CAS 1360–1361、`identity_map` 写 1071、`npt_set_page_perm` 1673/CAS 1684–1690、`npt_page_is_large` 1544–1552、`g_npt_res` 250、`npt_reserve_topup` 471–539 等）；`yghv_hv.cpp`（9452 行/`2FF21F79…`）；`protect.c`（3023 行/`44DDF511…`）；`main.c`（6315 行/`D707EA4D…`）；`features/yghv_guard.c`（1861/`008369CE…`）；`mem/mem_island.c`（449/`0E7070D4…`）；`npt.h`（187/`EBECD426…`）；以及 `tests/island_entry_check.ps1:30` 预算 57（captain 批准）与任何 t31 修改的证据。
4. **`evidence_ref`**：增 `M4-ARCH-02a-hazard-inventory.md`、`M4-ARCH-02a-context-design.md`、`m4/context_cache_model.py`(+output) 等 t30/t31/t32 报告、t33 `M4-ARCH-02a-citation-sync.md`、t34 自身 `M4-ARCH-02a-records-*.md`，以及门禁/模型/构建归档路径（`work/m4-arch02a/…`、新 `logs/m4-arch02a/…`、新证据目录 `reports/evidence-M4-ARCH-02a-<date>/`）；保留 M2/01a/01b/01c 基础引用不删。
5. **`limitations`**：如实写 ARCH-02a 实机/静态覆盖范围、t30 当前观察（`island_entry 55 doors ≤ budget 60`、净 −2 door、新增被计入口 `yghv_ctx_phys_check`/`yghv_ctx_phys_read` 真实入口无宏隐藏；`island_alloc 0/88,138 funcs`、`island_write 195`、`irql_contract`、`passive_api 138/781`、`eol` PASS；full_callgraph `SvHandleVmExit` 可达数 127→126、hazard 仅剩显式 `KeBugCheckEx/KeRaiseIrqlToDpcLevel/KeLowerIrql/__svm_stgi`（无 `MmGet*`）；离线模型 context/cr_decode/island_range/retire/registry/reserve 全 EXIT0 PASS）、未实机/未跑项（若只有静态或模型，不得写 device-current；若 t32/captain 实机则写实际读数）、模型是否单线程原子步骤抽象、未覆盖弱内存/TLB/硬件 A/D/原始 PT 写者等；以及尚未完成的 F3/M3 F2 residual/ARCH-03 owner-phase。
6. **`next_action`**：ARCH-02a 完成后按 README M4 顺序 → **ARCH-02b 纯解码/适配器**（局部判定接入、`SvHandleVmExit` 可保留显式路由）→ **ARCH-02c 遥测**（每 VCPU 计数/PASSIVE 聚合按测量决定）；并列 F3 `build.bat` 加固、M3 F2 residual VPD/shared 清理、ARCH-03 owner/phase 元数据台账。
7. **`rollback_ref`**：增 ARCH-02a 前 source 备份（`work/m4-arch02a/backup/{npt_core.c,npt.h,protect.c,yghv_pt.c,yghv_guard.c,control_device.c,main.c,yghv_hv.cpp,mem_island.c,mem_island.h}.bak` 等，逐项以真实文件哈希为准）、上一版已部署镜像备份路径（若部署新镜像；t30 时部署仍 `1E270791…`/329,088，`HANDOFF image-hash` 仍 `1e270791…`，**待最终部署后再更新**）；回退部署须同步改回 image-hash。
8. **README**：顶部状态补 ARCH-02a 完成/当前门禁与实机、最近同步时间；§1.2 `ARCH-02` 行更新链接锚点与文字（上下文原语/缓存 PA/有界读取/去 MM 翻译调用；去除旧 `static` 描述）；新增「M4 执行记录（ARCH-02a…）」小节（t30 实现/复审 t31/t32、门禁 t34、模型、局限、回退）；§7 入口改为下一步 ARCH-02b（读 `m2/ARCH-02-vmexit-context.md` 的设计落实与 README M4）。
9. **`docs/HANDOFF.md`**：image-hash 行仅在 t34 最终部署新镜像后由 captain/记录任务改为新哈希（当前未部署勿改）；实读后更新「当前部署口径」块为 ARCH-02a 口径并保留旧口径为历史时点；`docs/HANDOFF_NEXT_SESSION.md` 整体重写为最新同步版（当前 97 行旧 ARCH-01c 内容：`protect.c:387-392`、`npt_core.c 74E30E3E/1986` 等需替换为 ARCH-02a 最终行号、t30 最终 BUILD_ID/镜像、门禁/实机状态、下一步 ARCH-02b、F3/residual/owner-phase 台账、工具速查与开工提示词）。
10. **门禁**：实机/构建完成后依次 `validate-plan.ps1`（PASS records=22 或按新计数）、`docs_check`（`YGHV_CHECK_STATS=D:\yuanguard\logs\m3-gates-t4\check_stats.txt`，PASS 无 SKIP）、`source_citation_check.ps1`（PASS exit0）、`emit_current.ps1`（重生成 `docs/CURRENT.md`）；若 `logs/` 统计文件被轮换导致 docs_check SKIP，按既有约定处理统计路径。
