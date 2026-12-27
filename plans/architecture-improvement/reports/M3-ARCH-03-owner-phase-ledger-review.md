# M3 ARCH-03 owner/phase 元数据台账 独立只读复审报告

- 日期：2026-12-20（17:22–17:31，Asia/Shanghai）；复审者：arch03-review（独立只读）
- 复审对象：`YuanGuardHV/hv/main.c`（`CF12A485FF52479C6B36C4E05BCFC6BCD460B3B6AAA08DBC2E061102F99D4654`，6490 行 / 282,082 B）、`YuanGuardHV/tests/resource_ledger_check.ps1`（`B85DA5D6…`，243 行）、`YuanGuardHV/tests/run_source_checks.ps1`（`5F4600ED…`，559 行）、`work/m3arch03/resource_ledger_model.py`（`A18550BA…`，285 行）
- 规格/实现记录：`plans/architecture-improvement/reports/M3-ARCH-03-owner-phase-ledger-design.md`（`F67885AA…`，57 行）、`M3-ARCH-03-owner-phase-ledger-impl.md`（`6A965634…`，65 行）
- 基线备份：`work/m3arch03/backup/main.c.t65pre.bak`（`8896A8CF…`，6352 行 / 273,858 B）
- 写盘声明：复审期间**只**写入本报告；未改源码、测试、构建脚本、文档、镜像或服务；所有反例探针均在内存中的字符串副本上执行，未落临时文件；未执行部署、加载、提交或 commit/push。

## 0. 复审结论：`needs_revision`（仅元数据/门禁强度与报告准确性问题；无清理行为回归，无 High/Blocker）

核心目标基本达成：13 项描述表、45 个 phase 调用、15 个 TRUE 站点与 15 个 guarded 回滚分支均真实存在且函数/次序一致；`main.c` 相对备份是**纯新增 +138/-0**，既有清理调用、顺序、条件、FALSE 置位、既有 trace、返回值、错误处理、BOOLEAN 旗标、ABI/IOCTL/ASM/正常路径均未改；独立重跑新门禁 exit 0，离线模型默认与 `--source` 均 `137 pass / 0 fail`；构建 `BUILD_EXIT=0`、镜像 `4CE1EDA2…`/338,816 B，部署件仍 `058F0A7F…`/338,304 B、`yghvpa` Stopped、boot 11:06:30。

但有 1 项 Medium 门禁缺口与 2 项 Low 事实性偏差需要修复/更正（详见 §1）；修复后即可接受。

## 1. Findings（需修复/更正）

### F1 [Medium] 自动构建门禁不检查实际回滚块的相对次序，且纯文本存在性断言可被注释绕过
- 位置：`YuanGuardHV/tests/resource_ledger_check.ps1:139-166,168-203`；`work/m3arch03/resource_ledger_model.py:124-150,195-207`；`YuanGuardHV/tests/run_source_checks.ps1:248-253`
- 事实 A（实际次序缺口）：`resource_ledger_check.ps1` 只校验描述表 `rollback_order` 是 1..13 排列、5 ENTRANCE < 8 DATA 最小 order，以及每个 guarded 分支内 `QUIESCING < fini token(s) < RELEASED`；它**不比较各 guarded 块的源码相对位置**与 `rollback_order`。只有离线 Python 模型的 T7（`resource_ledger_model.py:200-207` 用 QUIESCING 位置严格递增）覆盖源码次序，而该模型没有被 `run_source_checks.ps1` 自动调用。
- 证据 A（内存反例，未改盘）：把 `g_entry_ledger.channel_up` 整块（ENTRANCE order=4，`main.c:5509-5514`）与 `g_entry_ledger.decoy_inited` 整块（DATA order=7，`main.c:5576-5581`）在内存副本中互换 → `Test-Ledger` 仍 **PASS（4 条 pass lines）**；同一内存文本交给模型 T7 审计 → **FAIL 1**（`T7 rollback body normal-path QUIESCING positions strictly increase in rollback_order`，CHANNEL 位置 5000 落在 PROTECT 4542/DECOY 1641 之后）。即自动构建门禁会漏放实际清理次序被破坏的回归，只能靠人工另跑模型发现。
- 事实 B（文本存在性绕过）：门禁对回滚块内调用使用原始 `IndexOf`，对全文件调用统计使用原始 regex（`resource_ledger_check.ps1:143-163,187-203`）；模型审计同样对原文 `find`/`re.findall`（`resource_ledger_model.py:119-140,161-199`）。两者都**不剥离注释/字符串字面量**。
- 证据 B（内存反例）：把 `main.c:5574` 的真实调用 `yghv_res_set_phase(YGHV_RES_PROTECT, YGHV_RES_PHASE_RELEASED);` 原地替换为 `/* yghv_res_set_phase(YGHV_RES_PROTECT, YGHV_RES_PHASE_RELEASED); */` → PS 门禁仍 **PASS（4 条）**；模型 `audit()` 也 **29 pass / 0 fail**（若该项是真实语句，运行期该资源将停在 QUIESCING 而构建仍绿）。对照：把描述表 proc/protect 的 order 5/6 互换（`PROBE_C`）会被 PS 门禁正确 FAIL；自检两项（缺整行 RELEASED、表 order 交换）也均 PASS，说明自检覆盖面未含上述两类反例。
- 影响：两者主要破坏诊断台账/阶段状态的可信度；既有 BOOLEAN 清理守卫仍决定真实释放，故不改变运行时清理行为。但“machine-checked 正式台账”的自动门禁对“实际回滚顺序”和“被注释掉的 phase 语句”都存在假绿，属于门禁强度缺口。
- 所需修复（二选一或并行）：
  1. 在 `resource_ledger_check.ps1` 增加：对函数体内 13 个资源正常路径 guarded 分支（trace/affinity 取后一次）的 QUIESCING/RELEASED 相对位置按 `rollback_order` 严格递增断言；并新增“整块交换 ENTRANCE/DATA 回滚块必须 FAIL”的自检。
  2. 在 token/regex 扫描前剥离 C 注释与字符串/字符字面量（或改为编译后 `.map`/反汇编/编译期 `_Static_assert`/静态 lint 绑定），并新增“RELEASED 调用被注释化必须 FAIL”的自检；同步加强 Python `audit()` 的同类扫描（或明确记录该限制并确保 CI/评审流程必跑模型）。
  3. 在门禁/模型修复前，不应把“门禁验证了 ENTRANCE 先于 DATA 的实际回滚次序”与“phase 调用存在性”表述为已由自动构建门禁完全覆盖。

### F2 [Low] `hv_notify_reg` 的 owner 元数据不实：指向 `arch/yghv_hv.cpp`，但符号只存在于 `main.c`
- 位置：`YuanGuardHV/hv/main.c:5444`（`g_res_desc[0].owner = "arch/yghv_hv.cpp + main.c"`）
- 证据：全 `YuanGuardHV` 源码搜索 `yghv_hv_process_notify`/`PsSetCreateProcessNotifyRoutine`：
  - 回调定义在 `main.c:4258-4259`（`static void yghv_hv_process_notify(...)`）；
  - 调用点为 `main.c:4615`（DriverUnload 内，既有行为）、`main.c:5484`（rollback 注销）、`main.c:6136`（DriverEntry 注册）；
  - `YuanGuardHV/hv/arch/yghv_hv.cpp` 中检索 `yghv_hv_process_notify`、`PsSetCreateProcessNotifyRoutine`、`hv_process`、`process_notify`、`NotifyRoutine` 均无命中。
- 影响：任务要求“以 main.c 当前实读行为准核对字段；如与实际不同以实际为准并在报告中列出”。当前正式元数据表把该资源的 owner 归到无任何相关代码的文件，违背该要求；属元数据准确性缺陷（不影响清理逻辑）。
- 所需修复：将 `g_res_desc[0].owner` 改为实际归属（建议 `"main.c"`，或按真实调用链写 `"main.c (callback yghv_hv_process_notify; protect.c callee)"`），同步 `design.md` 表第 1 行/实现报告中的 owner 来源描述并重跑门禁与构建刷新哈希。

### F3 [Low] 新增“汇总 trace”入口实际不会输出；实现报告的“输出两条”表述不成立
- 位置：`YuanGuardHV/hv/main.c:5633-5653`；`yghv_trace` 早退 `main.c:438`；`yghv_trace_close` `main.c:467-472`；报告 `M3-ARCH-03-owner-phase-ledger-impl.md:19`
- 事实：非 deferred 回滚在 `main.c:5633-5638` 先执行 `yghv_trace_close()`，该函数 `ZwClose` 并把 `g_trace_file = NULL`；随后 `main.c:5639-5644` 释放 affinity；最后 `main.c:5645-5653` 才调用 `yghv_trace_u64("entry ledger: released", released)` 与 `yghv_trace_u64("entry ledger: total resources", 13)`。`yghv_trace_u64` 末尾调用 `yghv_trace`，而 `yghv_trace` 第一行逻辑即 `if (!g_trace_file) return;`，所以这两条汇总**在任何真实路径都不会写入日志**（只做本地 64 字节格式化后返回）。deferred 早退路径本就不进入该块。
- 影响：设计 §2 将汇总 trace 标为“可新增”（非强制），所以不构成核心功能缺失；但实现报告宣称“输出两条 `entry ledger: released=…`/`total resources=0xd`”，实际为不可达的诊断代码，属实现/报告偏差，且留下永不生效的代码。
- 所需修复（建议）：删除这两条无效调用与无用循环，或保留但在注释/实现报告中明确说明“回滚末尾 trace 已关闭，汇总不输出”；若确实需要输出，必须设计不改变既有清理顺序/trace 行的方案（例如在 `yghv_trace_close()` 之前的阶段输出，但要如实说明是 partial 计数而非最终 13，不能宣称与当前相同）。同步修正实现报告第 19 行。

## 2. 非阻塞观察（Info；建议顺手修正，不单独要求返工）

- `Info-1`：`run_source_checks.ps1:248-253` 新加注释写“counted as 4 PASS lines, including one self-test line”，与实际不符：新脚本成功时输出 4 条结构 `[PASS]` + 2 条 `self-test` + 1 条最终 PASS = **7 条 `[PASS]` 行、其中 2 条 self-test**；统计增量 47→48 脚本、171→178 passes、120→122 selftests。实际 `check stats: scripts=48 passes=178 selftests=122` 与文档一致；仅 runner 注释陈旧。
- `Info-2`：Python `audit()` 只存在性检查了 3 条 `_Static_assert`（`resource_ledger_model.py:138`），未检查源码第 4 条 `_Static_assert(sizeof(YGHV_RES_DESC) == 56, …)`（`main.c:5471`）；该断言由编译器真实执行，且 x64 下 6×8+2 字节按 8 对齐=56 正确。模型--source 还检查了 enum 数值 0..12 与 COUNT==13（PS 门禁只查名字数量），两者互补；模型 `audit()` 的“DriverUnload 无回滚/相位调用”检查区间是 `main.c:4488-5364`（`DriverUnload` 到 `DEF-05 / ARCH-03` 注释），该区间本来就在新函数定义之前，所以几乎恒真，仅作弱旁证。
- `Info-3`：`work/m3arch03/run_source_checks_probe.log` 是 docs 同步前的旧探针日志（含 `README.md:173/471 claims 49 for tests/ checker count, disk has 50` 与 `docs_check.ps1 exited 1`）；它不是最终门禁证据，勿与最终 `build_729_final.log` / `final-*.log` 混用。最终构建日志中 docs_check 两遍 PASS（`build_729_final.log:231,309`，另 `229-230/308-309` 的 SKIP 为既有 defer 机制）。
- `Info-4`：`sizeof(YGHV_RES_DESC)==56` 仅适用于 x64（32 位会编译失败），本驱动当前仅 x64 构建；实现报告已披露，维持 x64-only 即可。
- `Info-5`：复审期间（17:22:51–17:27:28）另有并发干净重建在跑（`logs/build_729.log` 被该次 `BUILD_ID=20261220_172251` 覆盖，现已完成）：`BUILD_EXIT=0`、同一镜像哈希 `4CE1EDA2…`/338,816 B、`check stats: scripts=48 passes=178 selftests=122`（`logs/build_729.log:306,310,456,468-470`），与 `work/m3arch03/build_729_final.log` 的 `BUILD_ID=20261220_171431` 结果一致。复审未发起/干预该构建；`bin/yuanguard_hv.sys` mtime 现为 17:27:21、哈希同 `4CE1EDA2…`。

## 3. 逐项核验结论（按任务 1–8）

### 3.1 哈希/差异基线
- 实测 SHA-256/大小/行数全部吻合：`main.c` `CF12A485FF52479C6B36C4E05BCFC6BCD460B3B6AAA08DBC2E061102F99D4654`（282,082 B，6490 行）；备份 `8896A8CFB8CA13BFC6573E0FB9480288C52C9CBE702E1D7B358224455D18E574`（273,858 B，6352 行）；`git diff --no-index --numstat` = **138 新增 / 0 删除**；`resource_ledger_check.ps1` `B85DA5D6…` 243 行；`run_source_checks.ps1` `5F4600ED…` 559 行；`resource_ledger_model.py` `A18550BA…` 285 行；实现报告 `6A965634…` 65 行，均与交接一致。

### 3.2 描述表与回滚实码一致（任务 1）— 通过（除 F2 owner 一字段外）
- `g_res_desc[YGHV_RES_COUNT]` `main.c:5443-5457` 共 13 行。逐行解析：name 13 个唯一；owner/init/quiesce/fini/idempotency 全部非空（quiesce 为 `(none)` 或函数名）；class 仅 `YGHV_RES_CLASS_ENTRANCE`（5 行）/`YGHV_RES_CLASS_DATA`（8 行）；rollback_order 为 1..13 的排列，且与表行序一致。ENTRANCE 的 order=1..5（hv_notify_reg/regchan_started/dev_inited/channel_up/proc_inited），DATA order=6..13，max(ENTRANCE)=5 < min(DATA)=6。
- 与 `yghv_entry_rollback` 实码逐项对照（`main.c:5473-5654`）：
  1. `hv_notify_reg`：`if` 5482；QUIESCING 5483；`(void)PsSetCreateProcessNotifyRoutine(yghv_hv_process_notify, TRUE);` 5484；FALSE 5485；RELEASED 5486。
  2. `regchan_started`：5488；5489；`yghv_regchan_stop();` 5490；FALSE 5491；RELEASED 5492。
  3. `dev_inited`：5494；5495；`yghv_control_device_cleanup(d);` 5496；FALSE 5497；RELEASED 5498。
  4. `channel_up`：5509；5510；`yghv_channel_stop();` 5511；FALSE 5512；RELEASED 5513。
  5. `proc_inited`：5515；5516；`yghv_proc_cleanup();` 5517 + `yghv_proc_thread_notify_off();` 5524；FALSE 5525；RELEASED 5526。
  6. `protect_inited`：5565；5566；`yghv_protect_cleanup();` 5567 + `yghv_bp_unload(&bp_frames, &bp_slots);` 5570 + `yghv_protect_alt_cleanup();` 5572；FALSE 5573；RELEASED 5574。
  7. `decoy_inited`：5576；5577；`yghv_guard_decoy_free();` 5578；FALSE 5579；RELEASED 5580。
  8. `npt_inited`：5591；5592；`npt_cleanup(&g_npt);` 5593；FALSE 5594；RELEASED 5595。
  9. `reserve_inited`：5597；5598；`npt_reserve_release();` 5599；FALSE 5600；RELEASED 5601。
  10. `svm_core_inited`：5603；5604；`svm_core_cleanup();` 5605；FALSE 5606；RELEASED 5607。
  11. `hide_inited`：5621；5626；`yghv_hide_release_all();` 5627 + `yghv_hide_teardown();` 5628；FALSE 5629；RELEASED 5630。
  12. `trace_open`：deferred 早退块 5544-5548；正常块 5633-5637（`yghv_trace_close();`，FALSE 5636，RELEASED 5637）。
  13. `affinity_set`：deferred 早退块 5550-5554；正常块 5639-5643（`KeRevertToUserAffinityThread();`，FALSE 5642，RELEASED 5643）。
- 顺序与表 order 完全一致（1→13；deferred 分支复用 trace/affinity 两资源但保持原早退逻辑）。除 owner（F2）外，init/quiesce/fini/idempotency 字符串与 `main.c`/各 owner 文件实际符号一致（`yghv_regchan_*` 在 features/yghv_regchan.c；`yghv_control_device_*` 在 control/control_device.c；`yghv_channel_*` 在 features/yghv_channel.c；`yghv_proc_*` 在 features/yghv_proc.c；`yghv_protect_*`/`yghv_bp_unload` 在 protect.c/mem/mem_bp.c；`yghv_guard_decoy_*` 在 features/yghv_guard.c；`npt_*`/`svm_core_*` 在 arch/npt_core.c、arch/yghv_core.c；`yghv_hide_*` 在 features/yghv_hide.c；trace/affinity 在 main.c）。

### 3.3 运行期 phase 状态机与“无行为改变”（任务 2、6）— 通过（除 F3 汇总 trace 为死代码）
- DriverEntry 在 `RtlZeroMemory(&g_entry_ledger, …)`（5703）之后，显式循环把 `g_res_phase[0..12]` 置 `YGHV_RES_PHASE_UNACQUIRED=0`（5704-5708）；BSS 本已零初始化，显式重置与设计一致，之后才执行 `KeSetSystemAffinityThread` 等任何获取。
- `g_entry_ledger.X = TRUE` 全树共 **15** 处（新增后文件内 `g_entry_ledger.` 语句已逐一列出），每处都有同条件/紧邻的 ACQUIRED：
  - 5710→5711 affinity；5714→5715 trace；5774→5775 proc（无条件块，`int procOk = yghv_proc_init();` 后沿用原有记位语义）；5802→5803 hide；5811→5812 protect；5842→5843 channel（`if (yghv_channel_init())` 内）；5863→5864 svm_core；5892→5893 npt（**在 `npt_init(&g_npt,0)` 调用之前**记录，与原 `npt_cleanup` 对 zero/partial 安全、失败也走清理的语义一致，不是“成功才算 acquired”的误记）；5906→5907 reserve；6020→6021 decoy；6049→6051 regchan（与 TRUE 同用 `if (rcOk)` 成功条件）；6080→6081 dev（bare-metal smoke 分支）；6127→6128 dev（206C COEXIST 分支）；6139→6141 hv_notify（与 TRUE 同用 `if (NT_SUCCESS(sv))`）；6448→6449 dev（persistent 分支 `if (!sv)`，在 `yghv_control_device_init` 成功之后）。
  - 15 个 TRUE 站点对应 13 个资源（dev 3 处；其余各 1 处）；regchan/hv_notify 均为成功分支；npt 为调用前记位。未获取资源（例如 rcOk==0 的 regchan、NT_SUCCESS 失败的 hv_notify、提前失败未到达的后续资源）不会置 ACQUIRED，rollback 对应 `if` 不成立也不会触发 fini/phase。
- 回滚分支：13 个正常路径 guarded 块 + trace/affinity 两个 deferred 早退块 = **15 个 guarded 分支**，与 `g_entry_ledger` 出现位置/`if` 逐一吻合，无遗漏、无多余。每个分支顺序均为 `QUIESCING → 既有 fini/quiesce 调用（按原顺序） → g_entry_ledger.X = FALSE（原位置） → RELEASED`；未获取分支不写 phase。`yghv_entry_rollback` 仅在 `main.c:6488`（`entry_failed:` → `yghv_entry_rollback(d)`）被调用；`g_entry_ledger`/`g_res_phase` 在正常 `DriverUnload`（4488 起）无引用，正常路径不受影响。
- 全文件 `yghv_res_set_phase` 调用共 **45** 次 = 15 ACQUIRED + 15 QUIESCING + 15 RELEASED；13 个枚举 id 均用到三种 phase，无未知 id；`yghv_res_set_phase` 带 `if (id < YGHV_RES_COUNT)` 范围保护（5462-5466）。
- 反例核对：
  - 未获取资源误 RELEASED：不可达。所有 phase 写入都在对应 `if (g_entry_ledger.X)` 分支内；唯一 `g_res_phase` 全局写是 DriverEntry 的 UNACQUIRED 清零与 rollback 分支；ACQUIRED 站点与 TRUE 同条件/同块。
  - deferred 早退（`liveNow != 0`，main.c:5541-5557）：保持原逻辑，只对已获取的 trace_open/affinity_set 做 QUIESCING→fini→FALSE→RELEASED，然后 `return;`；不进入 §3 的 protect/decoy/npt/reserve/svm_core/hide 释放，不打印汇总，DATA 资源保持 ACQUIRED/flags TRUE。
  - 重复 rollback 幂等：第二次调用时所有 `g_entry_ledger.X` 已为 FALSE，15 个 guarded 分支全跳过，清理调用不重复，phase 保持 RELEASED；仅末尾汇总循环会重算 released=13（但 yghv_trace_u64 因 g_trace_file==NULL 不输出），无清理副作用。
  - 正常 DriverUnload / DriverEntry 成功路径：`DriverUnload` 不触碰 ledger/phase；驱动成功加载后无 rollback，phase 全部保持 ACQUIRED 且无 fini。正常路径所有既有返回值/错误处理/call 次序保持原逻辑。
  - BOOLEAN 旗标仍为唯一回滚守卫，phase 仅为附加诊断；没有用 phase 派生守卫或改动 `YGHV_ENTRY_LEDGER` 结构。
- 除 F3 的汇总调用无输出外，未发现改变任何既有清理调用/顺序/条件/FALSE 位置/既有 trace/返回值/错误处理/BOOLEAN 旗标/ABI/IOCTL/ASM/正常路径行为；diff 为纯新增 +138/-0 是直接证据。

### 3.4 `_Static_assert`（任务 3）— 通过
- `main.c:5468-5471` 四条文件作用域断言：`YGHV_RES_COUNT == 13`、`sizeof(g_res_desc)/sizeof(g_res_desc[0]) == YGHV_RES_COUNT`、`sizeof(g_res_phase) == YGHV_RES_COUNT`、`sizeof(YGHV_RES_DESC) == 56`。
- 结构体 6 个函数指针/字符串指针（6×8=48 B）+2×UINT8（2 B）+尾部对齐到 8 的 6 B = 56 B，x64 正确；`main.c` 无 `#pragma pack`，编译已通过（非仅文本存在）。前三条为 `_Static_assert` 与数组 extent/枚举正确用法，无新增编译风险；32 位会不满足 56（本驱动仅 x64，报告已披露）。

### 3.5 `resource_ledger_check.ps1` 与并入 runner（任务 4、6）— 实现真实结构检查，但存在 F1 两个漏报面
- 独立运行（PowerShell 5.1 兼容的 `powershell -NoProfile -ExecutionPolicy Bypass -File`）正常源：exit 0；stdout 打印 4 条结构 PASS（13 unique/order 1..13/5 前于 8、15 guarded branches、15 acquisition sites、13 ids/3 phases/asserts）+ 2 条 self-test PASS + 最终 `owner/phase metadata ledger is consistent`；与报告一致。
- 脚本真实执行了：enum id 计数、13 行表正则解析+逐字段非空+名字唯一+class/order 集合/排列+ENTRANCE/DATA 最小 order、3 条断言文本存在、`g_res_phase` 定义、`yghv_entry_rollback` 正确花括号定位（含字符串/字符/注释状态机 `Get-BraceBlock`）、每资源 fini/quiesce token 出现、各 guarded 分支 `QUIESCING < fini < RELEASED` 及分支数量（trace/affinity=2，其余=1）、每个 TRUE 后 4 行内对应 ACQUIRED、全文件 45 次 set_phase（15+15+15）、每资源三 phase 覆盖、无未知 id。因此对“正常源是否正确接线”是实质检查而非纯文件存在。
- 但 F1 已证实两处假绿（内存反例）：注释掉真实 RELEASED 调用仍 PASS；互换实际 ROLLBACK 块（ENTRANCE 移到 DATA 之后）仍 PASS。另有既有风格依赖：token 需精确匹配当前调用写法/空白，若后续重构换行/宏化会误报 FAIL（实现报告限制已披露）；原始 regex 也不剥离注释/字符串，可能把注释文本或字符串里同名 token 当调用。
- runner 并入位置正确：`run_source_checks.ps1:247` 为 `unload_resource_check.ps1`，`:248-252` 为注释，`:253` 为 `resource_ledger_check.ps1`，`:254` 为 `docs_check.ps1`；`:511` 统计行格式未改。最终构建 stats 实测 `scripts=48 passes=178 selftests=122`（新脚本贡献 +1 脚本、+7 PASS、+2 selftest：4 结构+2 self-test+1 汇总行；其中 self-test 行按 runner 规则计入 selftests）。`README.md:48/301/403/471/572` 与 `docs/archive/v0.4.3/QUICKSTART.md:63`、`tests/README.md:30` 已同步 48/178/122 与 50 个 tests 脚本；构建内 `docs_check` 两遍 PASS。runner 新注释“4 PASS lines, including one self-test line”陈旧（见 Info-1）。

### 3.6 离线 `resource_ledger_model.py`（任务 5、6）— 137/0 通过；T1–T7 断言合理，T7 可捕获源码块次序反例但不能防注释化
- 独立运行 `python work/m3arch03/resource_ledger_model.py` 与 `--source YuanGuardHV/hv/main.c`：均 exit 0、`RESOURCE_LEDGER_MODEL pass=137 fail=0`。
- T1 初始 13 资源全 UNACQUIRED；T2 单资源 acquire→rollback 仅该资源 RELEASED、fini/quiesce 各 1、其余 UNACQUIRED；T3 逐步失败 i=0..13 仅已获取子集按 rollback_order 释放、未获取保持 UNACQUIRED 且 fini=0；T4 全获取后按 order 1..13 释放且 5 ENTRANCE 全先于 8 DATA；T5 二次 rollback 无二次 fini/quiesce、phase 不变；T6 deferred live!=0 仅 ENTRANCE+trace+affinity 释放、其余 DATA 保持 ACQUIRED 且 fini=0（另测只持 protect/npt/trace 时仅关 trace）；T7 正常路径全 13 ACQUIRED 无 fini + `audit()` 源码检查（表/enum/assert/helper/15 TRUE 邻接 ACQUIRED/15 guarded 分支/45 calls/13 ids 三 phase/正常路径 QUIESCING 按 order 递增/DriverUnload 区域）。断言与设计 T1–T7 对应，合理。
- 局限/反例：它是手写 Python 镜像与文本审计，不是编译后二进制的运行证据（报告已披露）；同 F1，`audit()` 对 `PROBE_A` 注释化 RELEASED 仍 29/0，对 `PROBE_B` 交换实际 ENTRANCE/DATA 块捕获 1 fail（T7）。`audit()` 检查 3 条断言文本未含 56 B 一条（Info-2）；DriverUnload 检查区间偏弱（Info-2）。

### 3.7 构建、门禁、镜像与部署状态（任务 7）— 通过
- 证据文件 `work/m3arch03/build_729_final.log`（SHA-256 `5C7022F3AC62ED1E7223F6FC53CBBEBCF902061FC20A5D3B664961198F51ADAA`，488 行）关键行：`:1` `# BUILD_ID=20261220_171431 started=17:14:31 step=206`；`:220-227` 新门禁全部 PASS 行；`:306` `check stats: scripts=48 passes=178 selftests=122`；`:310` `ALL SOURCE CHECKS PASS`；`:456` `ALL MAP CHECKS PASS`；`:468` `image sha256=4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488 size=338816 sig=UnknownError signer=CN=YuanGuardHV Test`；`:469` `Build SUCCESS`；`:470` `BUILD_EXIT=0`；无 `[FAIL]`（检索计数 0）。日志尾部 git warning 仅为行尾 LF/CRLF 提示，不是失败。
- 并发复核构建（非复审发起）`logs/build_729.log` `BUILD_ID=20261220_172251` 于 17:22:51 启动、17:27:28 前完成：同样 `BUILD_EXIT=0`、`ALL SOURCE CHECKS PASS`/`ALL MAP CHECKS PASS`、同镜像哈希/大小、同 stats 48/178/122（`:306,310,456,468-470`），可作可重复性旁证；复审证据仍以 `work/m3arch03/build_729_final.log` 为准。
- 实际镜像实测：`YuanGuardHV/bin/yuanguard_hv.sys` SHA-256 `4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488`，338,816 B；map `CD7FBA6F3BD5E384C8896EA71992E29721B806840C09220B4046B70DFB56DE55`，257,262 B；`work/m3arch03/artifact_manifest_final.json` 与 `final-hashes.txt` 一致；测试签名 `UnknownError`/`CN=YuanGuardHV Test` 与报告一致。
- 部署侧实测：`C:\yghv_pa.sys` SHA-256 `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`，338,304 B（与基线一致，未被新镜像覆盖）；`sc qc yghvpa` 的 `BINARY_PATH_NAME = \??\C:\yghv_pa.sys`；`Get-Service yghvpa` = **Stopped**；系统启动时间 `2026-12-20 11:06:30`。与“未部署、未 start/stop”的预期一致。
- 其它最终门禁日志（`work/m3arch03/final-*.log`）核对：`island_alloc` 0/88、140 funcs；`island_write` 195 写 API、140 funcs；`island_entry` 140 funcs/57 doors（baseline42,budget60）；`passive_api` 140 island/779 PASSIVE；`exit_rip_contract` 38 cases/13 groups；`eol_check` 216 files；`irql_contract` PASS；`docs_check` 独立运行因缺 `tests/check_stats.txt` 按既有行为 SKIP 计数但其余 PASS（构建内带 counts 两遍 PASS 见上）；`source_citation` 历史日志与新代码相关引用同步由 records 处理，不在本复审写盘范围。

### 3.8 总评（任务 8）

- 判 **`needs_revision`**：核心运行时改造与既有行为保护均通过，未发现清理调用/顺序/条件/返回值/ABI 回归；但 F2（正式 owner 元数据指错文件）、F3（汇总 trace 为死代码且报告称已输出）、F1（自动构建门禁不检查实际回滚块次序且可被注释绕过）需修正/补强后再验收。
- 修复优先级：F1（Medium，补门禁 + 自检）→ F2（Low，改 `g_res_desc[0].owner` 为实际 `main.c` 并同步文档/报告）→ F3（Low，删除或修正无效汇总 trace 与报告表述）→ Info-1 顺手修正 runner 注释。修复会改变 `main.c`/测试脚本哈希，需重跑 `resource_ledger_check.ps1`、`work/m3arch03/resource_ledger_model.py --source`、干净构建并刷新 `final-hashes.txt`/manifest/行号引用；若修改文档计数需同步 records。
- 复审期间未部署新镜像：验收仍应保留“候选 4CE1EDA2…/338,816 B 未上机、已部署 058F0A7F…/338,304 B 未动、yghvpa STOPPED”的边界说明；实机验收（正常加载/卸载 + FI 影子套件）由 captain 另行安排。
