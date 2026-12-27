# M3 ARCH-03 设计规格：正式 owner/phase 资源元数据台账（machine-checked）

- 日期：2026-12-20；作者：captain（lead）。基线：bin==deployed==058F0A7F…/338,304（M3 F2 Variant A 已实机通过）；main.c 6352 行 8896A8CF…；yghv_hv.cpp 9593 行 4675CFF8…；yghvpa STOPPED；boot 11:06:30。
- 现状（README:189，records ARCH-03）：g_entry_ledger（main.c:5378-5394）仅为 13 个 BOOLEAN 槽位；yghv_entry_rollback（:5396-5538）逆序释放 13 类资源并以旗标置 FALSE 作幂等守卫。**缺**机器可检的 owner/phase/init/quiesce/fini/idempotency 元数据与对应门禁。
- 目标：给 13 类入口资源建立**正式元数据台账**（声明式描述表 + 运行期 phase 状态），并以**编译期断言 + 静态门禁（并入 run_source_checks）+ 离线穷举模型**验证：
  1. 每个资源都有非空唯一 name、owner、init、quiesce、fini、idempotency 描述；
  2. **命令入口最后发布、最先封闭**：声明 class（ENTRANCE vs DATA）与 rollback 次序，门禁验证所有 ENTRANCE 资源在 rollback 中先于 DATA 资源释放；
  3. 运行期每个资源按 UNACQUIRED(0) → ACQUIRED(1) → QUIESCING(2) → RELEASED(3) 迁移；acquire 点只记 ACQUIRED，rollback 内先置 QUIESCING、调用既有 fini 后再置 RELEASED；未获取资源保持 UNACQUIRED，不触发 fini；重复回滚幂等（已 RELEASED 不再调 fini、不重复减计数）；
  4. **不改变既有清理行为/顺序/返回值/ABI/日志既有行**；保留现有 BOOLEAN 旗标作为回滚分支守卫（或等价地由 phase 派生，但必须保证所有既有 if (g_entry_ledger.X) 行为与原代码逐字等价）。

## 1. 资源清单（13 项，按当前 rollback 次序从先到后）与元数据字段

描述表 g_res_desc[YGHV_RES_COUNT]（在 main.c 内，紧邻 YGHV_ENTRY_LEDGER；类型 YGHV_RES_DESC，全静态 const 字符串与枚举，BSS 零初始化运行期 phase 数组 g_res_phase[YGHV_RES_COUNT]）：

| 枚举 id | name | owner（发起/释放归属） | init（获取点） | quiesce | fini（释放调用） | idempotency/guard | class | rollback_order |
|---|---|---|---|---|---|---|---|---|
| YGHV_RES_HV_NOTIFY_REG=0 | hv_notify_reg | main.c（t67/F2 更正：yghv_hv_process_notify 定义/调用仅 main.c；arch/yghv_hv.cpp 无此符号） | PsSetCreateProcessNotifyRoutine(yghv_hv_process_notify,FALSE) | (none) | PsSetCreateProcessNotifyRoutine(yghv_hv_process_notify,TRUE) | hv_notify_reg 位（仅成功注册才注销），回滚置 FALSE | ENTRANCE | 1 |
| YGHV_RES_REGCHAN=1 | regchan_started | features/yghv_regchan.c | yghv_regchan_start（返回 1 记位） | yghv_regchan_stop（排空在途） | 同 yghv_regchan_stop | regchan_started 位；模块内 g_rc_started | ENTRANCE | 2 |
| YGHV_RES_DEV=2 | dev_inited | control/control_device.c | yghv_control_device_init（成功记位） | none | yghv_control_device_cleanup(d) | dev_inited 位；模块内 g_yghv_dev_inited（DEF-04，NO_DEVICE 共用） | ENTRANCE | 3 |
| YGHV_RES_CHANNEL=3 | channel_up | features/yghv_channel.c | yghv_channel_init（返回 1 记位） | yghv_channel_stop | 同 yghv_channel_stop | channel_up 位；模块内 g_ch_up | ENTRANCE | 4 |
| YGHV_RES_PROC=4 | proc_inited | features/yghv_proc.c + main.c | yghv_proc_init | yghv_proc_cleanup + yghv_proc_thread_notify_off（两调用均在 rollback 同块） | 同 | proc_inited 位；模块内 g_proc_notify_ready/g_image_notify_on/g_hidden_threads_lock_ready | ENTRANCE | 5 |
| YGHV_RES_PROTECT=5 | protect_inited | protect.c | yghv_protect_init（成功记位） | yghv_protect_cleanup + yghv_bp_unload + yghv_protect_alt_cleanup | 同 | protect_inited 位；alt 内 g_npt_alt_ready | DATA | 6 |
| YGHV_RES_DECOY=6 | decoy_inited | features/yghv_guard.c | yghv_guard_decoy_init | none | yghv_guard_decoy_free | decoy_inited 位；free 判空 | DATA | 7 |
| YGHV_RES_NPT=7 | npt_inited | arch/npt_core.c | npt_init（调用前记位；cleanup 对 zero/partial 安全） | npt_cleanup(&g_npt) | 同 | npt_inited 位 | DATA | 8 |
| YGHV_RES_RESERVE=8 | reserve_inited | arch/npt_core.c | npt_reserve_init | none | npt_reserve_release | reserve_inited 位 | DATA | 9 |
| YGHV_RES_SVM_CORE=9 | svm_core_inited | arch/yghv_core.c | svm_core_init（成功记位） | svm_core_cleanup | 同 | svm_core_inited 位 | DATA | 10 |
| YGHV_RES_HIDE=10 | hide_inited | features/yghv_hide.c + main.c | yghv_hide_init | yghv_hide_release_all | yghv_hide_teardown | hide_inited 位；模块内 g_hide_lock_ready | DATA | 11 |
| YGHV_RES_TRACE=11 | trace_open | main.c | yghv_trace_init | none | yghv_trace_close | trace_open 位 | DATA | 12 |
| YGHV_RES_AFFINITY=12 | affinity_set | main.c | KeSetSystemAffinityThread(1) | none | KeRevertToUserAffinityThread | affinity_set 位 | DATA | 13 |

（实现时以 main.c 当前实读行为准核对函数名与次序；如发现字段与实际不同，以实际为准并在报告中列出。）

## 2. 枚举/结构/状态与接入点（main.c）

- 新增 enum YGHV_RES_ID（13 项 + YGHV_RES_COUNT=13）；enum YGHV_RES_CLASS { YGHV_RES_CLASS_ENTRANCE=1, YGHV_RES_CLASS_DATA=2 }；enum YGHV_RES_PHASE { YGHV_RES_PHASE_UNACQUIRED=0, YGHV_RES_PHASE_ACQUIRED=1, YGHV_RES_PHASE_QUIESCING=2, YGHV_RES_PHASE_RELEASED=3 }。
- typedef struct { const char *name; const char *owner; const char *init; const char *quiesce; const char *fini; const char *idempotency; UINT8 res_class; UINT8 rollback_order; } YGHV_RES_DESC; 与 static const YGHV_RES_DESC g_res_desc[YGHV_RES_COUNT] = {...}（13 行，按上表）。
- static UINT8 g_res_phase[YGHV_RES_COUNT];（BSS 全 0=UNACQUIRED；运行期仅在 PASSIVE 的 DriverEntry/rollback 单线程访问；不加锁——注释说明）。
- 小助手：static void yghv_res_set_phase(UINT32 id, UINT8 phase)（范围检查 id<COUNT 后写入）；可另设 static UINT32 yghv_res_released_count(void) 用于回滚结束 trace。
- **接入**：在每个资源现有 g_entry_ledger.X = TRUE; 之后加对应 yghv_res_set_phase(YGHV_RES_X, YGHV_RES_PHASE_ACQUIRED);（共 13 类、按 main.c 当前实有赋值点——注意 dev_inited 有 default 与 NO_DEVICE 两处、hv_notify_reg 两处按实读；npt_inited 为调用前记位——保留顺序）。在 yghv_entry_rollback 每个 if (g_entry_ledger.X) 块内、调用 fini 之前置 QUIESCING，fini 调用完成后 g_entry_ledger.X=FALSE 之后置 RELEASED；未获取分支不置 phase。**不改变**任何清理调用、顺序、条件、置 FALSE 的位置与既有 trace 行。rollback 结束（非 deferred 返回前）可新增一条汇总 trace：entry ledger: released=%u of %u（released 统计 phase==RELEASED 的数量；deferred early-return 路径不打印或打印 released 部分，保持原 deferred trace 不动）。**（t67 复审 F3：该汇总为可选；t64 实装放在 trace_close 之后会因 g_trace_file==NULL 永不输出，t67 已直接删除该无效汇总块，不改任何既有 trace/顺序/清理行为。）**
- **编译期断言**（main.c 支持 _Static_assert 与 FIELD_OFFSET，参考 :1826 与 npt_core.c:659-668）：_Static_assert(YGHV_RES_COUNT == 13, ...)、_Static_assert(sizeof(g_res_desc)/sizeof(g_res_desc[0]) == YGHV_RES_COUNT, ...)、sizeof(YGHV_RES_DESC) 或 FIELD_OFFSET 对齐断言、_Static_assert(sizeof(g_res_phase)==YGHV_RES_COUNT, ...)。
- 保持既有 YGHV_ENTRY_LEDGER 结构体与字段名/布局不变（避免牵动其它引用/门禁）。

## 3. 门禁与验收（必须新增）

1. **静态门禁**：新增 YuanGuardHV/tests/resource_ledger_check.ps1（PowerShell 5.1 兼容），并入 YuanGuardHV/tests/run_source_checks.ps1 的脚本清单使其随构建自动运行：
   - 从 main.c 解析 g_res_desc 13 行的字段（文本/结构解析，失败即 FAIL）：13 个 id 唯一；name 唯一非空；owner/init/quiesce/fini/idempotency 非空（quiesce 可为 "(none)" 或函数名）；res_class∈{ENTRANCE,DATA}；rollback_order 是 1..13 的排列；ENTRANCE(5 项: hv_notify_reg,regchan,dev,channel,proc) 的 rollback_order 均小于 DATA(8 项) 的最小值（命令入口最后发布、最先封闭）。
   - 文本断言：yghv_entry_rollback 函数体（取起止花括号正确定位）中，对 13 个资源每个都出现其 fini（及非空 quiesce）函数名/调用；每个 if (g_entry_ledger.X) 分支内出现对应的 yghv_res_set_phase(...QUIESCING) 与 ...RELEASED（数量与分支一致）；每个 g_entry_ledger.X = TRUE 后的邻近行存在对应 ACQUIRED；每个 id 在源码中至少出现一次 ACQUIRED/QUIESCING/RELEASED 三种 phase 常量。允许按实现写法对齐（若用宏/助手函数则断言需相应适配并说明）。
   - 自检（planted defect）：脚本对拷到临时目录的一份 main.c 删掉某资源的 RELEASED 行、或交换 rollback_order 使 ENTRANCE 后于 DATA，必须非零退出/FAIL；把结果输出到 stdout。
   - 在 run_source_checks.ps1 中加一行调用并保持既有脚本统计格式（避免破坏 docs_check counts）；**不要改动 build.bat 的 F3 校验逻辑**；若必须改 build.bat 行号须通知 records 同步 docs 引用。
2. **离线模型**：work/m3arch03/resource_ledger_model.py（Python，独立建模同 13 资源表/class/order/phase 状态机）：T1 初始全 UNACQUIRED；T2 单一资源 acquire→release 阶段迁移；T3 逐步失败（第 i 个 acquire 失败，i=0..13）：仅已获取资源被 release，未获取保持 UNACQUIRED，最终所有已获取为 RELEASED；T4 回滚时 ENTRANCE 先于 DATA；T5 二次回滚幂等（无二次 fini、无计数变化）；T6 deferred：live!=0 时数据资源保持 ACQUIRED 不释放；T7 正常路径与源码审计关键锚点。输出 RESOURCE_LEDGER_MODEL pass=N fail=0。
3. **静态门禁**：island_alloc/island_write/irql_contract/passive_api/island_entry（应仍 140 funcs/57 doors/60 budget，main.c 新代码不在岛内）/eol/exit_rip_contract/source_citation（main.c 行号漂移需列映射交 records sync）；既有模型回归 cr_decode_model_v2 208/0、telemetry 30/0、f2_residual_model 基础 47/0、--source 70/0、island_range 11/0、context/retire/registry/reserve PASS；干净环境后台 logs/run_build729.ps1 BUILD_EXIT=0、Build SUCCESS、ALL SOURCE/MAP PASS，记录新 BUILD_ID/镜像 SHA-256/大小/无[FAIL]。
4. **实机验收（captain 安排）**：正常加载/卸载 + 新源码影子 FI-2/FI-3/FI-4（复验既有 0xb 套件不变）；镜像需新的干净构建。
5. **回退**：改前备份 work/m3arch03/backup/（main.c.t65pre.bak 与改动文件、测试脚本）；旧镜像 058F0A7F…/338,304 备份 work/device-m3f2/yghv_pa.058F0A7F.after-normal.bak.sys；源码回退即恢复备份；部署回退须同步 HANDOFF image-hash 并重跑 -DeployCheck/docs_check/emit_current。

## 4. 不做项
- 不改任何 release 调用/顺序/条件/返回值/错误处理；不删现有 BOOLEAN 旗标；不改 DEF-05/DEF-06 行为；不改 yghv_entry_rollback 的 deferred 早退逻辑；不改 F2 helper；不改 build.bat 的 FI 校验；不加锁/中断/新 IOCTL/新 ABI（元数据只在 PASSIVE 单线程读写，静态 const 表）。
- 不声称把 ARCH-03 提升为 present：ARCH-03 仍 partial/device-current 直到 records 按证据重评（是否计 ok 由 validate-plan 实算为准；不得手改计数）。
