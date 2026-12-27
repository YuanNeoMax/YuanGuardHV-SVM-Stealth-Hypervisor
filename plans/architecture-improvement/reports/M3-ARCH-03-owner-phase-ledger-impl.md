# M3 ARCH-03 实现记录：正式 owner/phase/init/quiesce/fini/idempotency 资源元数据台账（t64 / fi-impl）

- 日期：2026-12-20（本地）；任务 t64（attempt 2，attempt_id 4f52e536-4016-4a3f-9b12-13a98dccdcaf）。
- 依据：`plans/architecture-improvement/reports/M3-ARCH-03-owner-phase-ledger-design.md`（设计规格；captain）。基线：`main.c` 6352 行 `8896A8CF…`、`yghv_hv.cpp` 9593 行 `4675CFF8…`、bin==deployed==`058F0A7F…`/338,304、`yghvpa STOPPED`。
- 未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`；未改 `yghv_hv.cpp`、build.bat F3 校验、其它模块、docs（docs 计数由 records t65 同步）。

## 1. 改动

### 1.1 `YuanGuardHV/hv/main.c`（6352 → 6490 行，+138/-0，纯新增；SHA-256 `CF12A485FF52479C6B36C4E05BCFC6BCD460B3B6AAA08DBC2E061102F99D4654`）

- **枚举/结构/描述表/phase 数组**（`YGHV_ENTRY_LEDGER` 之后、`yghv_entry_rollback` 之前）：
  - `enum YGHV_RES_ID`（`:5403`）：`YGHV_RES_HV_NOTIFY_REG=0`、`REGCHAN=1`、`DEV=2`、`CHANNEL=3`、`PROC=4`、`PROTECT=5`、`DECOY=6`、`NPT=7`、`RESERVE=8`、`SVM_CORE=9`、`HIDE=10`、`TRACE=11`、`AFFINITY=12`、`YGHV_RES_COUNT=13`；`enum YGHV_RES_CLASS { ENTRANCE=1, DATA=2 }`；`enum YGHV_RES_PHASE { UNACQUIRED=0, ACQUIRED=1, QUIESCING=2, RELEASED=3 }`。
  - `typedef struct _YGHV_RES_DESC { const char *name,*owner,*init,*quiesce,*fini,*idempotency; UINT8 res_class, rollback_order; }` + `static const YGHV_RES_DESC g_res_desc[YGHV_RES_COUNT]`（`:5443`，13 行按设计 §1 表）：ENTRANCE 5 项（hv_notify_reg=1、regchan_started=2、dev_inited=3、channel_up=4、proc_inited=5），DATA 8 项（protect_inited=6、decoy_inited=7、npt_inited=8、reserve_inited=9、svm_core_inited=10、hide_inited=11、trace_open=12、affinity_set=13）。owner/init/quiesce/fini/idempotency 均按 main.c 实读函数名/行为填写（quiesce 无的写 `(none)`；proc/protect 为多调用 `+` 文本；fini 等为当前调用名）。**t67/F2 更正**：`hv_notify_reg` 的 owner 由 `arch/yghv_hv.cpp + main.c` 改为 **`main.c`**（`yghv_hv_process_notify` 定义/调用仅 main.c；t64 原值有误）。
  - `static UINT8 g_res_phase[YGHV_RES_COUNT];`（`:5460`，BSS 全 0=UNACQUIRED）；`static void yghv_res_set_phase(UINT32 id, UINT8 phase)`（`:5462`，`if (id < YGHV_RES_COUNT) g_res_phase[id] = phase;`）。无锁：仅 PASSIVE 单线程 DriverEntry / rollback 访问（注释已写明）。
  - 编译期断言：`_Static_assert(YGHV_RES_COUNT == 13, …)`、`sizeof(g_res_desc)/sizeof(g_res_desc[0]) == YGHV_RES_COUNT`、`sizeof(g_res_phase) == YGHV_RES_COUNT`、`sizeof(YGHV_RES_DESC) == 56`（6 指针 + 2 UINT8，8 字节对齐；x64 构建通过）。
  - `YGHV_ENTRY_LEDGER` 结构体/字段/布局与既有 BOOLEAN 旗标保持不变。
- **获取点接入（ACQUIRED）**：DriverEntry 在 `RtlZeroMemory(&g_entry_ledger,…)` 后显式把 13 个 `g_res_phase` 初始化为 UNACQUIRED；每个 `g_entry_ledger.X = TRUE;` **之后紧邻**加对应 `yghv_res_set_phase(YGHV_RES_X, YGHV_RES_PHASE_ACQUIRED);`（共 15 处 TRUE 站点：13 个资源；dev_inited 3 处（bare-metal smoke `:6080`、COEXIST `:6126`、persistent `:6446`），trace_open/affinity_set 各含 deferred 早退块与正常结尾的 2 处 RELEASED/QUIESCING 配对；`hv_notify_reg` 仅 `NT_SUCCESS(sv)` 时；`regchan_started` 仅 `rcOk` 时；`npt_inited` 保持调用前记位并紧跟 ACQUIRED；未获取资源保持 UNACQUIRED）。
- **回滚接入（QUIESCING → fini(s) → RELEASED）**：`yghv_entry_rollback` 每个 `if (g_entry_ledger.X)` 块内，在 fini 调用前加 `yghv_res_set_phase(YGHV_RES_X, YGHV_RES_PHASE_QUIESCING)`，fini 完成且 `g_entry_ledger.X = FALSE;` 之后加 `...RELEASED`；共 15 个 guarded 分支（13 资源；trace_open/affinity_set 各 2 处：deferred 早退块 + 正常结尾），deferred 早退分支保持原逻辑（只追加 trace/affinity 的 phase 置位，仍 `return;` 不打印汇总、不释放数据资源）。未加锁、未改变任何清理调用/顺序/条件/置 FALSE 位置/既有 trace 行。
- **~~汇总 trace~~（t67/F3：已删除，不输出）**：t64 原在非 deferred 回滚末尾、`yghv_trace_close()` 之后加入统计 `g_res_phase==RELEASED` 并调用 `yghv_trace_u64("entry ledger: released", …)` / `("entry ledger: total resources", …)` 的块；复审指出 `yghv_trace_close()` 已把 `g_trace_file=NULL`，`yghv_trace` 首行 `if (!g_trace_file) return;`，故这两条永不输出、是死代码。**t67 已删除该 9 行块（for 循环与两条调用），实现中不再存在、不输出任何汇总 trace；所有既有 trace/顺序/清理行为未变。**
- 未改 `yghv_entry_rollback` 的声明/签名、其它函数、DEF-05/DEF-06 行为、F2 helper、`yghv_hv.cpp`、ASM、IOCTL、ABI、build.bat。

### 1.2 新增门禁 `YuanGuardHV/tests/resource_ledger_check.ps1`（243 行，SHA-256 `B85DA5D64B2F24896955CE05DF7BEC9F0FA5340635829D642C8F6546D3ABC544`）

- PowerShell 5.1 兼容；只读 `YuanGuardHV/hv/main.c`；文本/花括号解析（带字符串/字符/注释状态的 `Get-BraceBlock`）。
- 断言：`YGHV_RES_ID` enum 恰 13 个（0..12）、`YGHV_RES_COUNT==13`；`g_res_desc` 恰 13 行可解析，name/owner/init/quiesce/fini/idempotency 非空、name 唯一、class∈{ENTRANCE,DATA}、`rollback_order` 是 1..13 排列、5 ENTRANCE/8 DATA 且 ENTRANCE 最大 order < DATA 最小 order；`yghv_entry_rollback` 花括号函数体内每个资源的 fini/quiesce 调用 token 存在（含 proc 两个调用、protect 三个调用、hide 两个、hv_notify PsSet…TRUE、affinity KeRevert…），每个 `if (g_entry_ledger.X)` 分支计数与预期一致（13 资源共 15 分支），每个分支内 `QUIESCING < fini token(s) < RELEASED`；每个 `g_entry_ledger.X = TRUE;` 后 4 行内存在对应 `ACQUIRED`，TRUE 站点数=15；共有 45 次 `yghv_res_set_phase` 调用（15 ACQUIRED + 15 QUIESCING + 15 RELEASED），13 个 id 均用到三种 phase、无未知 id；3 个 `_Static_assert` 文本存在、`g_res_phase` 定义存在。
- **自检（planted defect，均在内存中改字符串，不改源码树/不写临时 main.c）**：删除 `YGHV_RES_PROTECT` 的 RELEASED 行 → 必须 FAIL；交换 proc(ENTRANCE,5)/protect(DATA,6) 的 rollback_order（保持 1..13 排列）→ 必须 FAIL。实测两项均被捕获并 PASS 输出；正常源上脚本 exit0，输出 4 条结构 `[PASS]` + 2 条 `[PASS] … self-test` + 最终 `[PASS] resource ledger: owner/phase metadata ledger is consistent`。
- `run_source_checks.ps1`（SHA-256 `5F4600ED03D89EA00D9245D6C16BA17DA42DDB42DCE67E0EBAA7193647A30469`）：在 `unload_resource_check.ps1` 之后、`docs_check.ps1` 之前加入 `'resource_ledger_check.ps1'`（+7/-1 行含注释）。构建实测统计：**`scripts=48 passes=178 selftests=122`**（原 47/171/120：+1 脚本、+7 PASS、+2 selftests）。新脚本 stdout 共 7 条以 `[PASS]` 开头：4 条结构读数行 + 2 条 `self-test` 行 + 1 条最终 `owner/phase metadata ledger is consistent`；其中含 `self-test` 的 2 条计入 selftests（与 runner 统计口径一致；详见 `work/m3arch03/run_source_checks_probe.log` 与构建日志 `check stats:` 行）。
- records t65 已同步 docs 计数：README.md L48/L173/L301/L403/L471/L572 → 48 脚本/178 PASS/122 自检、tests 50 个脚本；QUICKSTART.md:63 → 48/178/122；tests/README.md 新增 `resource_ledger_check.ps1` 行。runner 内 docs_check 两遍 PASS。

## 2. 离线模型 `work/m3arch03/resource_ledger_model.py`（SHA-256 `A18550BAD76AB122A45FC293C2991C9608A2B5985C421B5AD75F8978AEEE413A`）

- 运行 `python D:\yuanguard\work\m3arch03\resource_ledger_model.py --source D:\yuanguard\YuanGuardHV\hv\main.c` → **`RESOURCE_LEDGER_MODEL pass=137 fail=0`**，EXIT0；输出 `work/m3arch03/resource_ledger_model_output.txt`（SHA-256 `940634F754C03A22C866B0F6EA7007BE19BC04ADAA2BEEF4819AE66B43A5D92D`）。
- 覆盖：T1 初始 13 资源全 UNACQUIRED（枚举值 0/1/2/3）；T2 对每个资源单独 acquire→rollback 迁移仅该资源 RELEASED、fini/quiesce 各 1、其余保持 UNACQUIRED；T3 逐步失败 i=0..13（按 DriverEntry 获取次序取前 i 个）仅已获取释放、顺序为 rollback_order 子集、未获取保持 UNACQUIRED 且 fini=0；T4 全获取后回滚按 rollback_order 1..13，5 ENTRANCE 全部先于 8 DATA；T5 二次回滚无第二次 fini/quiesce、phase 不变；T6 deferred live!=0：仅 ENTRANCE + trace_open + affinity_set 被关闭（QUIESCING/RELEASED/fini=1），其余 DATA（protect/decoy/npt/reserve/svm_core/hide）保持 ACQUIRED 且 fini=0；另验证只持有 protect/npt/trace 时 deferred 只关 trace；T7 正常路径全 13 ACQUIRED 且无 fini；`--source` 审计 main.c：enum 13 ids、descriptor 13 unique/字段/order 与模型一致、ENTRANCE<DATA、3 个编译断言、g_res_phase、set_phase 范围检查、15 TRUE 站点邻近 ACQUIRED、15 guarded 分支 QUIESCING < fini(s) < RELEASED、45 次 set_phase 三 phase 各 15、13 id 三 phase 全覆盖、正常路径回滚 QUIESCING 位置按 rollback_order 严格递增（trace/affinity 取最后一次即正常路径，deferred 早退出现合法）、DriverUnload 区域无 helper/ledger 相位调用。
- 其它模型回归全 EXIT0（输出 `work/m3arch03/m-*.txt`）：`cr_decode_model_v2` 208/0、旧 `cr_decode_model` 10/0、`island_range_model` 11/0、`telemetry_model --source yghv_hv.cpp` 30/0、`f2_residual_model` 基础 47/0 + `--source yghv_hv.cpp main.c` 70/0、`context/retire/registry/reserve` 全 `RESULT: ALL CHECKS PASSED`。

## 3. 静态门禁与干净构建

- 静态门禁全 exit0（`work/m3arch03/final-*.ps1.log`）：`resource_ledger_check` PASS（4 结构 + 2 self-test + 最终 PASS）；`island_alloc` PASS（0/88，140 funcs）；`island_write` PASS（195，140 funcs）；`irql_contract` PASS；`passive_api` PASS（140 island / **779** PASSIVE — 较基线 778 +1，因 main.c 新增的 yghv_res_set_phase 等从 PASSIVE 根可达；非岛）；`island_entry` PASS（140 funcs，**57 doors**，baseline42，budget60，与基线相同）；`eol_check` PASS；`exit_rip_contract` PASS（38 cases/13 groups）；`source_citation_check` PASS（133 citations/132 resolved/1 [HIST]/31 fenced；records t65 已同步 main.c 行号引用 PLAN.md L242 5940→6073、L244 5476→5568/5990→6124；HANDOFF L2846 5940→6073、L5515 5451→5538、L6715 5476→5568、L6716 5990→6124；fenced 历史引用保留）；`docs_check` PASS（独立运行因无 tests/check_stats.txt 报 counts SKIP，其余 PASS；构建内 runner 两遍带 counts PASS）。
- 默认干净构建（清空 `YGHV*`，后台作业 `pwsh-3a9e4cf9178b4971`，`logs/run_build729.ps1`）：**`BUILD_ID=20261220_171431`**（开始 17:14:31），`BUILD_EXIT=0`，无 `[FAIL]`，`check stats: scripts=48 passes=178 selftests=122`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- 新镜像 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`4CE1EDA28E760A8AD9B4DAD639F7DAF5FEE0319145C24B0254B241069BBC7488`**，**338,816 字节**（较 ARCH-02c/M3 F2 基线 `058F0A7F…`/338,304 +512 字节；测试签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`）；map `CD7FBA6F3BD5E384C8896EA71992E29721B806840C09220B4046B70DFB56DE55`（257,262 字节）；manifest 副本 `work/m3arch03/artifact_manifest_final.json`；build log 副本 `work/m3arch03/build_729_final.log`（SHA-256 `5C7022F3AC62ED1E7223F6FC53CBBEBCF902061FC20A5D3B664961198F51ADAA`）。
- **部署镜像未触碰**：`C:/yghv_pa.sys` 仍 `058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D`/338,304（M3 F2 已实机通过件）；`yghvpa STOPPED`。新镜像仅构建候选，未部署/未上机；未 `sc start/stop`、未 commit/push。
- docs 行号漂移：`main.c` 6352→6490（+138），完整映射 `work/m3arch03/drift.txt`；records t65 已同步清单见上（PLAN 3 处、HANDOFF 4 处 live；fenced 历史引用保留）。未由 t64 改 docs。

## 4. 限制

- **未实机验证**：新镜像 `4CE1EDA2…`/338,816 仅干净构建候选；本任务未部署/未加载/未做 FI 注入。正常加载/卸载及 FI 影子套件需用户另行确认后由 captain 安排。
- **仅元数据仪表，不改变清理行为**：BOOLEAN 旗标仍是唯一回滚守卫；`g_res_phase` 为附加诊断状态（只在 PASSIVE 单线程 DriverEntry/rollback 写，无锁、无中断/原子保护——设计明确不加锁；若未来有并发读需另设计）。释放后 phase 置 RELEASED 不自动阻止未来再次获取（当前 DriverEntry 只运行一次）；幂等性仍靠既有 BOOLEAN 置 FALSE（模型 T5 验证）。
- **phase 设置顺序**：deferred 早退分支对 trace/affinity 也设置 QUIESCING/RELEASED（保留原逻辑仅加元数据）并 `return;`；**t67 已删除末尾无效汇总 trace 块（trace_close 之后 `g_trace_file==NULL`，永不输出），不再有 released 统计循环/两条调用，也不打印任何汇总 trace**；g_res_phase 只是诊断状态，不参与释放判断。
- **门禁为文本/结构解析**：`resource_ledger_check.ps1` 依赖 main.c 当前命名/格式（`if (g_entry_ledger.X) {`、`yghv_res_set_phase(ID, PHASE);`、描述表 N 行格式、5/8 分布、15 TRUE 站点）；若未来重命名/宏化/换写法需同步更新门禁；planted-defect 自检在内存中修改字符串（不落盘）验证两类缺陷可被捕获。
- `_Static_assert(sizeof(YGHV_RES_DESC) == 56, …)` 假定 64 位指针/对齐（当前 x64 WDK 构建通过）；32 位构建不适用（本驱动仅 x64）。
- records 已同步文档计数 48/178/122 与 `tests/` 50 脚本；独立 `docs_check.ps1` 仍按既有行为在缺少 `tests/check_stats.txt` 时 SKIP 计数（构建 runner 内计数生效并两张 pass）。`work/m3arch03/check_stats_probe.txt` 是 t64 探测用临时统计，不是正式产物。
- 本任务未改 `ARCH-03` 在记录中的状态（是否升为 present 由 records 按证据重评）；未改 `yghv_hv.cpp`、ABI、IOCTL、ASM、build.bat。

## 5. 回退

- 备份 `work/m3arch03/backup/`：`main.c.t65pre.bak`（`8896A8CF…`，6352 行）、`run_source_checks.ps1.t65pre.bak`（`7C80981F…`）、`yghv_pa.058F0A7F.backup.sys`（`058F0A7F…`/338,304）。
- 回退：恢复 `main.c.t65pre.bak` 与 `run_source_checks.ps1.t65pre.bak`、删除 `YuanGuardHV/tests/resource_ledger_check.ps1`；重建应回到 `058F0A7F…`/338,304（docs 计数 48/178/122 需由 records 随回退同步回 47/171/120、tests 49 等；本任务未改 docs）。`work/m3arch03/` 模型/证据可保留。
- 部署镜像未触碰；若未来部署此候选后需回退，按既有 `work/device-m3f2` 备份流程恢复 `058F0A7F…` 并跑 `verify_artifact -DeployCheck`/`docs_check`/`emit_current`。

## 6. 证据索引

- 源码：`YuanGuardHV/hv/main.c`（t67 后 `ADBAB81F…`，6481 行；t64 版 CF12A485…/6490 已备份为 `main.c.t68pre.bak`）；门禁：`YuanGuardHV/tests/resource_ledger_check.ps1`（t67 后 `A724B9B1…`，393 行；t64 版 B85DA5D6… 已备份）、`YuanGuardHV/tests/run_source_checks.ps1`（t67 后 `4ED4F109…`，559 行；t64 版 5F4600ED… 已备份）。
- 模型：`work/m3arch03/resource_ledger_model.py`（t67 后 `4FB3D07BE651A5D5CA2BE3F16AE3102BB6BA95A5FB83C900DD99E514FC28C3DB`）；输出 `resource_ledger_model_output.txt`（`FC9CC81895B6E126189D644FD38A162AD9F6D07FAF95F7B00566D62921E14B9C`，`RESOURCE_LEDGER_MODEL pass=138 fail=0`）；回归 `m-*.txt`。
- 构建/门禁：`work/m3arch03/build_729_final.log`、`artifact_manifest_final.json`、`final-*.ps1.log`、`t67-*.log`、`citation*.log`、`drift.txt`；**`run_source_checks_probe.log` / `check_stats_probe.txt` 是 docs 同步前的旧探针，仅历史记录，不作最终证据**；t67 最终证据以 `t67-*` 与新一轮干净构建的 `build_729_final.log` 为准。
- 备份：`work/m3arch03/backup/{main.c.t65pre.bak, run_source_checks.ps1.t65pre.bak, yghv_pa.058F0A7F.backup.sys}`。
