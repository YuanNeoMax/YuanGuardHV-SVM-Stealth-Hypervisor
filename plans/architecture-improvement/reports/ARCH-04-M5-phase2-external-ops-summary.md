# ARCH-04 M5 phase-2 — 外部子 op（PROC/INJECT/PT/WIN）源码级深度校验 归档汇总

- 归档时间：2026-12-26（本地 Asia/Hong_Kong）
- 任务：ARCH-04 M5 phase-2 第四子项。原 t2 由 impl 成员在 429 限流处中断，改由 captain 直接接管完成实现、验证与归档。
- 结论：44 个外部子 op 全部由「头文件枚举层 + verified=false」升级为真实 dispatcher C 源码的调度级证明（44/44 verified=true）。ARCH-04 仍 absent | unrun，计划计数不变 ok=9 partial=11 rejected=0 todo=2。

## 1. 所用基线（取自计划记录最新报告 t70，不重算 hash）

| 项 | 值 | 来源 |
|---|---|---|
| 部署镜像 | SHA-256 5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 / 338,304 字节 | plans/architecture-improvement/README.md 的 t70 记录 |
| 部署状态（计划记录） | bin == C:\yghv_pa.sys == 5FD21463…，yghvpa STOPPED，boot 2026-12-25 18:48:25 | 同上 |
| 计划计数 | ok=9 partial=11 rejected=0 todo=2（22 条） | schema/records.txt |
| 源级统计（本项前） | scripts=52 passes=236 selftests=175 | 上一轮 APC 试点归档 |

## 2. 对照结果

- 本项只改 plans/architecture-improvement/m5/**、三份文档统计与 records / plan README 记录，未改 YuanGuardHV/hv/** 任何文件（工作树 hv/** 脏文件数实现前后均为 19 项，全部来自更早轮次）。
- 未构建、未签名、未部署、未加载驱动、未操作设备、未重算镜像或映射 hash、未刷新 artifact manifest。镜像与字节数预期不变，仍为基线 5FD21463… / 338,304 字节；本项为静态/离线证据层，不据此升级 ARCH-04 的 verification。

## 3. 交付物

| 路径 | 行数 | 字节 | SHA-256（前16） | 性质 |
|---|---:|---:|---|---|
| plans/architecture-improvement/m5/external_ops.py | 602 | 27,130 | 7E008F7B58727357 | 新增：真实 C 源码级证明模块 |
| plans/architecture-improvement/m5/command_metadata.json | 3,997 | 117,429 | 0A42D5BE1F8EE787 | 修改：44 op + 4 family 字段刷新 |
| plans/architecture-improvement/m5/command_metadata_model.py | 1,325 | 66,564 | 6064A27D1D75704E | 修改：放开 external verified、接入证明与 13 条自测、[INFO] 诊断 |
| plans/architecture-improvement/m5/README.md | 59 | 11,726 | 6FB9534ADD7D4065 | 修改：external_op 语义上限与计数说明 |
| README.md / docs/archive/v0.4.3/QUICKSTART.md / YuanGuardHV/tests/README.md | — | — | — | 修改：统计同步 52/249/188 |
| plans/architecture-improvement/reports/ARCH-04-M5-phase2-external-ops-impl.md | 94 | — | — | 新增：实施报告 |
| 本文件 | — | — | — | 新增：归档汇总 |

改前原件备份在 work/m5arch04/phase2-extops/backup/（9 项 manifest）。

## 4. 证明规则（external_ops.py）

先用主模型的 mask_c_like 掩码注释、字符串与恒假预处理（保持行长/行号），再在真实 dispatcher 函数体内抽取顶层结构：

- switch：switch(op) 顶层 case CONST / default；case 体以同层下一标签为界；常量经 control_ioctl.h 数值宏解析（含一层别名，如 YGHV_PROC_OP_MAX → YGHV_PROC_OP_TOKFIELDS）。
- if-eq：if (OP == CONST) 且体内 return 的提前返回分支（INJECT WRITE@1148、STATS@1255）。
- 范围门：if (OP >= A && OP <= B)；门内递归 switch / if-eq，命中标 guarded_switch_case（INJECT CTX@1228、HIJACK@1232）；门内 default 覆盖集合 = 区间减显式 case 集合，恰为 1 时标 guarded_default（INJECT EARLY@1236），大于 1 报 ambiguous guarded default。
- 拒绝型范围门：if (OP > MAX) return（PROC@2284），要求常量经别名后等于本族最大 op，否则 stale external range gate。
- 覆盖度自检：dispatcher 内所有 op 引用必须归入 case、if-eq、范围门、拒绝门、!= 策略表之一，未归类即 unclassified op reference。
- handler 证据：分支体内能在 hv/**（含头文件 static __inline）解析到定义的项目函数记为 handler_symbols，最小调用行为 handler_line；一个都没有报 no resolved handler。
- 双向匹配：header 数值宏集合 = 真实分支 op 集合 = metadata op 集合；branch_line / branch_kind / guard_line / handler_symbols / handler_line 逐字段比对；proven 但 verified != true 报 external op underclaimed；family verified 与实际 proven 集合比对（external family verified drift）。
- 转发：INJECT 6..11 → yghv_map_dispatch 由 forwarded_other（lo / hi / line / dispatcher）记录并校验。

## 5. 结果（真实 C 源码）

| family | dispatcher | op 数 | 分支形态 | 附加事实 |
|---|---|---:|---|---|
| PROC | yghv_proc_dispatch @ yghv_proc.c:2260 | 17 | switch_case 17 | 范围门 YGHV_PROC_OP_MAX=16 @2284；注释内伪 case@2546 已被掩码 |
| INJECT | yghv_inject_dispatch @ yghv_inject.c:1070 | 9 | switch_case 4、if_eq 2、guarded_switch_case 2、guarded_default 1 | 转发 6..11 → yghv_map_dispatch；两个 default（1236 合法 / 1316 拒绝）按作用域区分 |
| PT | yghv_pt_dispatch @ yghv_pt.c:686 | 14 | switch_case 14 | 与 op 无关的体内 if（1438/1447）未被误算 |
| WIN | yghv_win_dispatch @ yghv_win.c:250 | 4 | switch_case 4 | 访问形式为 req->op |

ops 总数仍 221、family 仍 63、registry 仍 6；计数口径未变。

## 6. 负自测（13 条，全部捕获）

case 被注释、重复 case 值、if (op==CONST) 分支被禁用、分支体失去 handler、#if 0 禁用真实 case、注释诱饵不新增分支、branch_line 漂移、proven 但未声明 true、family verified 漂移、缺 dispatcher_source、转发区间漂移、范围门陈旧、基线正向回归。

## 7. 验证命令与退出码

| 命令 | 退出码 | 关键输出 |
|---|---:|---|
| python -X utf8 plans/architecture-improvement/m5/external_ops.py | 0 | 44/44 proven by real C source; wrapper chain 4/4 |
| python -X utf8 plans/architecture-improvement/m5/external_ops.py --self-test | 0 | 13 条 external 自测 PASS |
| python -X utf8 plans/architecture-improvement/m5/command_metadata_model.py --check --self-test | 0 | 4 条结构 PASS + [INFO] external 44/44 + 63 条自测 PASS |
| python -m unittest discover -s plans/architecture-improvement/m5 -p test_*.py | 0 | Ran 149 tests ... OK |
| powershell -File YuanGuardHV/tests/arch04_metadata_check.ps1 | 0 | 68 条 PASS（含 63 self-test） |
| powershell -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-extops/verify/check_stats.txt（干净 5.1 PSModulePath） | 0 | ALL SOURCE CHECKS PASS；scripts=52 passes=249 selftests=188 |
| plans/architecture-improvement/schema/validate-plan.ps1 | 0 | PASS records=22 |
| YuanGuardHV/tests/docs_check.ps1（YGHV_CHECK_STATS=本轮 stats） | 0 | docs PASS（43 md / 25 links / 88 records） |
| YuanGuardHV/tests/source_citation_check.ps1 | 0 | citations PASS |

ETW / HIDEPAGE / APC 三个 typed service 门禁在同一 runner 内仍 exit 0，未回归。

## 8. 不变量

- 未改 IOCTL family/op 数值、registry cmd 枚举、ABI、结构体布局、鉴权与上下文语义。
- 未改任何 YuanGuardHV/hv/** 运行时 C；未改 build.bat；未新增/删除检查器脚本（脚本数仍 52）。
- mutability 未被推导改动（PROC/INJECT/WIN 仍 unverified，PT 沿用人工 read-only / mutating）。

## 9. 局限（如实）

- verified=true 仅表示调度级可证：数值宏唯一、分支可达、行号/形态/handler 与源码一致。不表示子 op 语义、输出布局、可变性、IRQL 或鉴权策略已验证。
- 解析为文本/结构解析（掩码注释、字符串与可求值恒假预处理），不是编译执行或语义证明；依赖当前源码命名与格式，非常量 #if 按活跃处理。
- INJECT 6..11 只以 forwarded_other 记录区间与目标 dispatcher，未把 yghv_map.c 的 6 个 case 并入 INJECT 的 9 条 ops。
- 未构建/未部署/未实机；ARCH-04 仍 absent | unrun，不得据此升为 partial / present 或 device-current。
- 本项未做独立第二方复审（provider 限流），由 captain 自跑模型、13 条变异、unittest、runner 与文档门禁替代。

## 10. 回退

- 恢复 work/m5arch04/phase2-extops/backup/ 下的 command_metadata.json、command_metadata_model.py、m5/README.md、README.md、YuanGuardHV/tests/README.md、docs/archive/v0.4.3/QUICKSTART.md、schema/records.txt、plans/architecture-improvement/README.md；删除 m5/external_ops.py 与本报告。
- 回退后重跑 command_metadata_model.py --check --self-test、m5 unittest、run_source_checks.ps1、validate-plan、docs_check、source_citation_check，并把文档计数改回 52/236/175。
- 未触碰 hv/**，运行时无需回退；部署镜像与回退件保持 t70 基线 5FD21463… / 338,304 字节。

## 11. 剩余待办

1. ARCH-04 其余 M5 项：每通道鉴权与可执行 op 集合、registry 通道生命周期（注销后清理易失请求/回复）、协议版本/能力位。
2. 构建/签名/部署/实机验收需用户另行明确授权；在此之前 ARCH-04 保持 absent | unrun。
3. ARCH-05（M6）模块拆分与旧主线隔离，依赖 ARCH-04 接口冻结。
4. 挂起项不变：ARCH-02a bounded shelved；M3 F2 的 k>0 / deferred 分支未上机；启动侧通道顺序未逐项重测；旧 docs/PLAN.md 未做功能路线图。
