# ARCH-04 M5 phase-2 — 外部子 op（PROC/INJECT/PT/WIN）源码级深度校验 实施报告

- 任务：M5 phase-2 第四子项；原 t2 由 impl 成员 429 限流中断，改由 captain 接管完成。
- 状态：实现与门禁完成；未改 hv/** 运行时 C，未构建/签名/部署/加载驱动/操作设备，未重算镜像或映射 hash。
- 基线（计划记录 t70 部署镜像）：5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 / 338,304 字节。

## 1. 目标与结论

把 command_metadata.json 中 PROC/INJECT/PT/WIN 共 44 个 external_op 从「只到头文件 #define 枚举层、verified=false」升级为「读取真实 dispatcher C 源码的调度级证明」。

结论：44/44 全部 proven，family 级与 op 级 verified 升为 true；ops 总数仍 221、family 仍 63、registry 仍 6（计数口径不变）。

| family | 真实 dispatcher | op 数 | 分支形态分布 | 附加事实 |
|---|---|---:|---|---|
| PROC | yghv_proc_dispatch @ yghv_proc.c:2260 | 17 | switch_case 17 | 范围门 r.op > YGHV_PROC_OP_MAX @2284（别名 YGHV_PROC_OP_TOKFIELDS=16） |
| INJECT | yghv_inject_dispatch @ yghv_inject.c:1070 | 9 | switch_case 4、if_eq 2、guarded_switch_case 2、guarded_default 1 | 转发区间 6..11 -> yghv_map_dispatch（YGHV_MAP_OP_*，yghv_map.h:124-129） |
| PT | yghv_pt_dispatch @ yghv_pt.c:686 | 14 | switch_case 14 | 无额外门 |
| WIN | yghv_win_dispatch @ yghv_win.c:250 | 4 | switch_case 4 | 访问形式为 req->op |

## 2. 交付物与改动

| 路径 | 行数 | 字节 | SHA-256（前16） | 性质 |
|---|---:|---:|---|---|
| m5/external_ops.py | 602 | 27,130 | 7E008F7B58727357 | 新增：真实 C 源码级证明模块 |
| m5/command_metadata.json | 3,997 | 117,429 | 0A42D5BE1F8EE787 | 修改：44 op + 4 family 字段刷新 |
| m5/command_metadata_model.py | 1,325 | 66,564 | 6064A27D1D75704E | 修改：放开 external verified、接入证明与自测、诊断输出 |
| m5/README.md | 59 | 11,726 | 6FB9534ADD7D4065 | 修改：external_op 语义上限与计数说明 |
| README.md / docs/archive/v0.4.3/QUICKSTART.md / YuanGuardHV/tests/README.md | — | — | — | 修改：统计同步为 249/188 |

改前原件备份在 work/m5arch04/phase2-extops/backup/（manifest 9 项）。实施后 hv/** 工作树脏文件数仍为 19（均为更早轮次改动，本项未触碰任何运行时 C）。

## 3. 证明规则（external_ops.py）

先 mask_c_like（复用主模型的注释、字符串与恒假预处理屏蔽，保持行长与行号），再在真实 dispatcher 函数体内抽取顶层结构：

- R3 switch：switch(op) 顶层 case CONST / default；case 体以同层下一标签为界；常量经 control_ioctl.h 数值宏解析（含一层别名，如 YGHV_PROC_OP_MAX -> YGHV_PROC_OP_TOKFIELDS）。
- R4 if-eq：if (OP == CONST) 且体内 return 的提前返回分支（INJECT WRITE@1148、STATS@1255）。
- R5 范围门：if (OP >= A && OP <= B)；门内递归 R3/R4，命中标 guarded_switch_case（INJECT CTX@1228 / HIJACK@1232）；门内 switch 的 default 覆盖集合 = 区间减显式 case 集合，恰为 1 时标 guarded_default（INJECT EARLY@1236），大于 1 报 ambiguous guarded default。
- R6 拒绝型范围门：if (OP > MAX) return（PROC@2284），校验常量经别名后等于本族最大 op，否则 stale external range gate。
- R7 覆盖度自检：dispatcher 内所有 op 引用必须归入 case、if-eq、范围门、拒绝门、!= 策略表之一，未归类即 unclassified op reference。
- R8 handler 证据：分支体内能在 hv/**（含头文件 static __inline）解析到定义的项目函数记为 handler_symbols，取最小调用行为 handler_line；一个都没有报 no resolved handler。
- R9-R12 双向匹配：header 数值宏集合、真实分支 op 集合、metadata op 集合三者相等；branch_line / branch_kind / guard_line / handler_symbols / handler_line 逐字段比对；proven 但 verified!=true 报 external op underclaimed；family verified 与实际 proven 集合比对（external family verified drift）。
- R13 转发：INJECT 转发区间与 yghv_map_dispatch 由 forwarded_other 记录并校验 lo/hi/line/dispatcher。

## 4. 负自测（13 条，全部捕获）

| 变异 | 期望错误 | 结果 |
|---|---|---|
| PROC case TERM 被注释 | missing external branch for PROC op 4 | PASS |
| PT case TREE 改成 case MAP（重复值） | duplicate external branch for PT op 2 | PASS |
| INJECT if (req.op == WRITE) 改 if (0) | missing external branch for INJECT op 1 | PASS |
| WIN POST 分支删掉 yghv_win_post 调用 | no resolved handler for WIN op 3 | PASS |
| PT case CR3 用 #if 0 包裹 | missing external branch for PT op 0 | PASS |
| WIN 注入注释伪 case | 无新分支、无错误（防误报） | PASS |
| metadata PROC op0 branch_line +1 | external branch line drift: PROC op 0 | PASS |
| metadata WIN op1 verified=false | external op underclaimed: WIN op 1 | PASS |
| metadata PT family verified=false | external family verified drift: PT | PASS |
| metadata PT 删 dispatcher_source | external dispatcher source missing in metadata: PT | PASS |
| metadata INJECT forwarded_other.hi=10 | external forwarded range drift: INJECT hi | PASS |
| metadata PROC 删 range_gate | stale external range gate: PROC | PASS |
| 原始工作树 + 新元数据 | 0 错误（正向回归） | PASS |

## 5. 真实命令与退出码

| 命令 | 退出码 | 关键输出 |
|---|---:|---|
| python -X utf8 plans/architecture-improvement/m5/external_ops.py | 0 | 44/44 proven by real C source; wrapper chain 4/4 |
| python -X utf8 plans/architecture-improvement/m5/external_ops.py --self-test | 0 | 13 条 external 自测 PASS |
| python -X utf8 plans/architecture-improvement/m5/command_metadata_model.py --check --self-test | 0 | 4 条结构 PASS + [INFO] external ops 44/44 + 63 条自测 PASS |
| python -m unittest discover -s plans/architecture-improvement/m5 -p test_*.py | 0 | Ran 149 tests ... OK |
| powershell -File YuanGuardHV/tests/arch04_metadata_check.ps1 | 0 | 68 条 PASS（其中 63 条 self-test） |
| powershell -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-extops/verify/check_stats.txt（干净 5.1 PSModulePath） | 0 | ALL SOURCE CHECKS PASS；scripts=52 passes=249 selftests=188 |
| plans/architecture-improvement/schema/validate-plan.ps1 | 0 | PASS records=22 |
| docs_check.ps1（YGHV_CHECK_STATS=本轮 stats） | 0 | docs PASS（43 md / 25 links / 88 records） |
| source_citation_check.ps1 | 0 | citations PASS |

## 6. 与既有实现的关系

- ETW / HIDEPAGE / APC 三个 typed service 门禁在同一 runner 中仍 exit 0，未回归。
- 外部子 op 校验不新增检查器脚本，而是并入既有 arch04_metadata_check.ps1（--check 调 external_ops.validate，--self-test 追加 13 条变异），因此脚本数仍 52。
- 诊断行用 [INFO] 而非 [PASS]：runner 以 [PASS] 行计数，若 external 诊断算 PASS 会让文档计数与门禁互相牵动（与 9.608 同类死锁）。

## 7. 局限（如实）

- verified=true 仅表示调度级可证：数值宏唯一、分支可达、行号/形态/handler 与源码一致。不表示子 op 语义、输出布局、可变性、IRQL、鉴权策略已验证；mutability 保持既有标注（PROC/INJECT/WIN 仍 unverified，PT 沿用人工 read-only/mutating）。
- 解析器为文本/结构解析（掩码注释、字符串与可求值恒假预处理），不是编译执行或语义证明；依赖当前源码命名与格式。非常量 #if 条件按活跃处理。
- INJECT op 6..11 只以 forwarded_other 记录区间与目标 dispatcher，未把 yghv_map.c 的 6 个 case 并入 INJECT ops（保持既有 9 条口径）。
- 未构建、未部署、未实机；本项属静态/离线证据层。

## 8. 回退

- 恢复 work/m5arch04/phase2-extops/backup/ 下 metadata、model、m5 README、README、tests README、QUICKSTART；删除 m5/external_ops.py。
- 回退后重跑 command_metadata_model.py --check --self-test、m5 unittest、run_source_checks.ps1、validate-plan、docs_check、source_citation_check，并把文档计数改回 52/236/175。
- 不触碰 hv/**，运行时无需回退。
