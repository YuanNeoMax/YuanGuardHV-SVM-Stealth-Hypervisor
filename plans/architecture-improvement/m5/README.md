# ARCH-04 M5 — 命令元数据单一来源（离线）

本目录只承载离线元数据、模型与测试；不修改 `YuanGuardHV/hv/**` 的运行时 C 行为，不构建、不签名、不部署、不重算镜像 hash。

## 文件

| 文件 | 作用 |
|---|---|
| `command_metadata.json` | 单一来源机器可读元数据：63 个 `IOCTL_YGHV_*` family（含 221 条 op/分支记录）与 6 个 registry cmd（`YGHV_RC_*`）。 |
| `command_metadata_model.py` | 离线模型 / 静态校验器：解析 `control_ioctl.h`、`control_device.c`、`yghv_regchan.h/.c`（先掩码注释、字符串与 #if 0 等恒假预处理分支），双向校验元数据；`--self-test` 在内存中做变异自测。 |
| `test_command_metadata_model.py` | 36 条离线 unittest：重复、遗漏、数值漂移、handler 缺失、鉴权/上下文分类冲突、registry、注释/字符串/`#if 0` 干扰，以及 switch if_len / fallback / implicit_default / else_branch / op_range / forwarded_other / bit_branch 的行号双向校验。 |
| `etw_service_model.py` | ARCH-04 M5 phase-2 离线 parity 模型：手写镜像 ETW 引擎、typed shared service 与 IOCTL/registry 旧/新适配器投影；注入 init/IRQL/分配/trace-control 失败，逐项比较 transport status、info/回复布局、qword 与引擎状态。非编译执行证明，不加载驱动。 |
| `hide_service_model.py` | ARCH-04 M5 phase-2 HIDEPAGE 离线 parity 模型：手写镜像 hide 引擎（`yghv_hide.c`：锁就绪/IRQL 闸门、镜像/共享页守卫、可执行性分级、零页/decoy 所有权、记录表、2MB 拆分、主/副表重映射与回读校验、失败回滚与计数器）、typed shared service（`yghv_hide_svc_exec`）与 IOCTL/registry 旧/新适配器投影；每步比较 transport status、info/回复布局、qword 与引擎状态。非编译执行证明，不加载驱动。 |
| `test_etw_service_model.py` | 26 条离线测试：23 条手写 parity unittest（service 契约、IOCTL 旧/新 parity、registry ETW_QUERY/ETW_APPLY parity、跨通道共享状态）+ 3 条真实 C 源码级门禁 SourceGateTests（读取 yghv_etw_service.h/.c、control_device.c、yghv_regchan.c 的 yghv_etw_svc_exec/yghv_ctl_op_etw/yghv_rc_dispatch，断言字段投影顺序、info 常量、reason 映射、mode 传递、BAD_REQ fail-closed、无直接引擎调用，并含 21 个源码变异负自测）；`python test_etw_service_model.py --check-source` 可独立运行。 |
| `test_hide_service_model.py` | 45 条离线测试：42 条手写 parity unittest（service 契约与拒绝矩阵、IOCTL HIDE/UNHIDE/STATS/COUNT 旧/新 parity、registry HIDE_PAGE/UNHIDE parity、跨通道共享状态）+ 3 条真实 C 源码级门禁 SourceGateTests（读取 `yghv_hide_service.h/.c`、`yghv_hide.c`、`yghv_hide.h`、`yghv_xpage.h`、`control_device.c` 的 `yghv_ctl_op_hidepage`、`yghv_regchan.c` 的 `yghv_rc_dispatch` HIDE_PAGE/UNHIDE、`control_ioctl.h`、`yghv_regchan.h` 与 `build.bat` 的 HV_MODULES，断言字段投影顺序、info 常量 6/3/4/1、wire op/cmd/reason 数值、reason 映射、按字段名转换 gpa/va/pid/decoy、BAD_REQ fail-closed、适配器无直接引擎调用、引擎 ERESOURCE/IRQL 闸门仍在 `yghv_hide.c`，并含 51 个源码变异负自测）；`python test_hide_service_model.py --check-source` 可独立运行。 |
| `apc_service_model.py` | ARCH-04 M5 phase-2 APC 离线 parity 模型：手写镜像 APC 引擎（`yghv_apc.c`：APCs-disabled/pid 0/4/RIP 范围/自进程/线程链表偏移/进程 lookup/候选收集与引用/GUI 与冻结跳过/owner 复核/frame 校验/suspend/写回读/resume/计数器/reason 0..10）、typed shared service（`yghv_apc_svc_exec`）与 IOCTL/registry 旧/新适配器投影；每步比较 transport status、info/回复槽位、qword、rsp.reason 映射与引擎调用轨迹/计数。非编译执行证明，不加载驱动。 |
| `external_ops.py` | ARCH-04 M5 phase-2 外部子 op（PROC/INJECT/PT/WIN 共 44 个）的**真实 C 源码级证明**：掩码注释/字符串/恒假预处理后解析四个真实 dispatcher（`yghv_proc_dispatch` / `yghv_inject_dispatch` / `yghv_pt_dispatch` / `yghv_win_dispatch`），抽取 `switch` 顶层 case、`if (op == CONST)` 等式分支、外层范围门 `if (op >= A && op <= B)`（含 guarded-default 推导）与拒绝型范围门 `if (op > MAX)`；分支体内调用的项目函数必须在 `hv/**` 解析到定义。双向校验 header 数值宏 ↔ 真实分支，并逐字段校验 metadata 的 `branch_line`/`branch_kind`/`guard_line`/`handler_symbols`/`handler_line`/`verified`。`--self-test` 在内存副本上做 13 条变异；`--apply` 可按真实源码刷新 metadata 字段。 |
| `test_apc_service_model.py` | 42 条离线测试：39 条手写 parity unittest（service 契约与全 reason 矩阵、IOCTL RUN/STATS 旧/新 parity 与缓冲门矩阵、registry APC_RUN 旧/新 parity 与 pid 截断/arg2-3 忽略/映射、跨通道共享计数与 fail-closed 故障注入）+ 3 条真实 C 源码级门禁 SourceGateTests（读取 `yghv_apc_service.h/.c`、`yghv_apc.h/.c`、`yghv_ctl_op_apc`、`yghv_rc_dispatch` 的 `YGHV_RC_APC_RUN`、wire 头与 `build.bat` HV_MODULES，断言字段/投影/info/映射/pid 截断/BAD_REQ fail-closed/无直接引擎调用/引擎 SHA-256 未变与计数点仍在，并含 134 个源码变异负自测）；`python test_apc_service_model.py --check-source` 可独立运行。 |

## 元数据字段约定

- 顶层：`schema=yghv.arch04.command-metadata.v1`、`channel=command_metadata`、`single_source_of_truth=true`、`source_of_truth`、`ioctl_encoding`、`ioctl_families`、`registry`。
- 每个 IOCTL family：`family`、`macro`、`code`（函数号，与头文件一致）、`ctl_code`、`handler`、`handler_line`、`dispatch_line`、`selector`、`context=PASSIVE_IOCTL`、`auth=AUTH_IOCTL`、`context_detail/auth_detail`、`verified`、`ops`。
- `selector` 取值：`single`、`switch_op`、`if_len`、`if_len_op`、`if_op`、`bit_branch`、`external_op`（PROC/INJECT/PT/WIN 子 op 现由 `external_ops.py` 读取真实 dispatcher 源码证明，44/44 `verified=true`）。
- `external_op` 的 `verified=true` 语义上限：**仅表示调度级可证**——该 op 数值在 `control_ioctl.h` 有唯一数值宏、在对应 dispatcher 有可达真实分支、`branch_line`/`branch_kind`（`switch_case` / `if_eq` / `guarded_switch_case` / `guarded_default`）/`guard_line`/`handler_symbols`/`handler_line` 与源码逐字段一致、分支体至少调用一个在 `hv/**` 有定义的项目函数。它**不**表示子 op 语义、输出布局、可变性、IRQL 或鉴权策略已验证；`mutability` 保持既有标注，不被推导。
- INJECT 的 dispatcher 实际接受 0..14 共 15 个 op，其中 6..11 由 `yghv_map.c` 的 `yghv_map_dispatch` 承接（`YGHV_MAP_OP_*`，`yghv_map.h:124-129`）；metadata 用 `forwarded_other` 记录该区间并由门禁校验，不把 6 条并入 INJECT 的 9 条 `ops`。PROC 的 `range_gate` 记录 `r.op > YGHV_PROC_OP_MAX`（别名解析为 `YGHV_PROC_OP_TOKFIELDS=16`）并由门禁校验不得陈旧。
- 每条 op：`key`、`name`、`op`（数字或 null）、`kind`、`branch_line`、`mutability`、`verified`、`evidence`；switch 记录另有 `selector_line`，合并 default 的记录有 `covers_default/default_line`，外部子 op 有 `enum`。
- registry：`magic=0x59474331`、`request_size=40`、`reply_size=56`、`key/value_name/reply_value_name`、`callback`、`commands`（6 个）、`dispatch_default`；`context=REGCHAN_POST`、`auth=REGISTRY_KEY_WRITE_ACL`。
- 数值约定：`code` 是 CTL_CODE 的 Function 字段（报告中的“数值”）；完整控制码 `ctl_code = (0x5947<<16) | (Function<<2)`。

## 运行

```powershell
# 只读静态门禁 + 内存变异自测（由 YuanGuardHV/tests/arch04_metadata_check.ps1 调用）
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1

# 模型单独运行
python plans/architecture-improvement/m5/command_metadata_model.py --check --self-test

# 离线 unittest
python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py -v
python -m unittest discover -s plans/architecture-improvement/m5 -p test_etw_service_model.py -v
python -m unittest discover -s plans/architecture-improvement/m5 -p test_hide_service_model.py -v
python plans/architecture-improvement/m5/test_hide_service_model.py --check-source
python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source

# 并入源级检查（新门禁由 run_source_checks.ps1 实际执行并计入 stats）
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/check_stats.txt
```

## 计数说明

`run_source_checks.ps1` 把 `arch04_metadata_check.ps1` 与 ARCH-04 M5 phase-2 的 `etw_service_source_check.ps1` 作为普通源级检查器计入 stats 与失败门禁。后者调用 `python -B -X utf8 plans/architecture-improvement/m5/test_etw_service_model.py --check-source`；门禁读取真实 C 源码，含 21 个负自测变异。加入后的实测统计为 `scripts=50 passes=234 selftests=173`（写至 `work/m5arch04/phase2-etw/src_stats.txt` 或 runner 的 `-StatsPath`）；README、QUICKSTART、tests/README 的计数已同步：tests/ 目录 52 个检查器，其中 50 个计入 PASS 条数，2 个 docs 检查器只判门、不计入条数。

ARCH-04 M5 phase-2 HIDEPAGE 试点新增 `YuanGuardHV/tests/hide_service_source_check.ps1`（57 行），同样接入 `run_source_checks.ps1` 并计入 stats：它调用 `python -B -X utf8 plans/architecture-improvement/m5/test_hide_service_model.py --check-source`，读取真实 C 源码，含 51 个负自测变异（o 槽位交换、info 常量漂移、reason 映射反转/降级 BAD_OP/丢掉 BAD_REQ 守卫、按位置对拷参数、直调引擎、引擎锁/IRQL 闸门移除、wire 常量漂移、HV_MODULES 漏模块等）。加入后的实测统计为 `scripts=51 passes=235 selftests=174`（写至 `work/m5arch04/phase2-hide/src_stats.txt` 或 runner 的 `-StatsPath`；同步后 `YuanGuardHV/tests/check_stats.txt` 亦为该值）；README、QUICKSTART、tests/README 的计数同步为 tests/ 目录 53 个检查器（其中 51 个计入 PASS 条数，2 个 docs 检查器只判门、不计入条数）。

ARCH-04 M5 phase-2 APC 试点新增 `YuanGuardHV/tests/apc_service_source_check.ps1`（56 行），同样接入 `run_source_checks.ps1` 并计入 stats：它调用 `python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source`，读取真实 C 源码，含 134 个负自测变异。加入后的实测统计为 `scripts=52 passes=236 selftests=175`（写至 `work/m5arch04/phase2-apc/src_stats.txt` 或 runner 的 `-StatsPath`）。

ARCH-04 M5 phase-2 外部子 op 深度校验并入既有 `arch04_metadata_check.ps1`（不新增检查器脚本）：主模型在 `--check` 时调用 `external_ops.validate`，在 `--self-test` 时追加 `external_ops.run_self_tests` 的 13 条变异（case 被注释、重复 case 值、`if (op==CONST)` 分支被禁用、分支体失去 handler、`#if 0` 禁用真实 case、注释诱饵、`branch_line` 漂移、proven 但未声明 true、family `verified` 漂移、缺 `dispatcher_source`、转发区间漂移、范围门陈旧、基线正向回归）。当前实测统计为 `scripts=52 passes=264 selftests=203`（`work/m5arch04/phase2-extops/verify/check_stats.txt`）；README、QUICKSTART、tests/README 的计数同步为 tests/ 目录 54 个检查器（其中 52 个计入 PASS 条数，2 个 docs 检查器只判门、不计入条数）。
