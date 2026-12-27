# ARCH-04 M5 phase-2 — ETW typed shared service 试点汇总归档（t4）

- 任务：t4 / integration（汇总归档，attempt `72337190-1d7c-4436-bd11-f483e3541120`，成员 `integrator`）
- 日期：2026-12-25（Asia/Hong_Kong）
- 阶段：ARCH-04 M5 phase-2——ETW typed shared service 试点（F1/F2 修复收尾 + 独立复审 PASS 后归档）
- 状态：**源码/离线试点已完成并经独立复审 PASS 后归档；ARCH-04 仍 `absent | unrun`（未构建、未实机），计划计数不变 `ok=9 partial=11 rejected=0 todo=2`。**
- 上游输入：设计 `reports/ARCH-04-M5-phase2-ETW-typed-service-design.md`；实现/修复收尾 `reports/ARCH-04-M5-phase2-ETW-typed-service-impl.md`（166 行，SHA-256 `67B1EDFE…C53`）；验证 `reports/ARCH-04-M5-phase2-ETW-typed-service-verify.md`（162 行）；t3 独立复审（reviewer，attempt `4e87741b-c84a-404b-ad7e-1a1a9c2fec05`）verdict=**PASS**，证据 `work/m5arch04/phase2-etw/review-r1/`。

## 1. 结论摘要

1. **试点已落地（源码 + 离线）**：ETW 业务保持唯一一份实现（`yghv_etw.c` 及其基线/计数器/last_status/last_reason 全局状态不动）；新增无状态 typed facade `yghv_etw_service.h`（54 行）/`yghv_etw_service.c`（60 行），IOCTL `yghv_ctl_op_etw` 与 registry `yghv_rc_dispatch` 的 ETW_QUERY/ETW_APPLY 只做 wire ↔ typed 转换与各自线上投影，不再直接调用 `yghv_etw_*`。
2. **行为/ABI/鉴权不变量保持**：线格式（IOCTL 请求 24B、输出门槛 64B、info 24/64/32；registry rsp 固定 56B/magic 0x59474331）、qword 顺序、reason 数值与 OK↔CALL_FAILED 映射、mode 原样 `(int)req->arg0` 直传、NTSTATUS、计数/基线副作用、鉴权边界（IOCTL dispatch 级 owner/CR3/SeDebug；registry 仅键 ACL/格式）均未改；`yghv_etw.h/.c`、`control_ioctl.h`、`yghv_regchan.h` 未改。
3. **F1/F2 已闭合**：F1——新增真实 C 源码级门禁（`SourceGateTests` + `--check-source`），读真实 `yghv_etw_service.h/.c`、`control_device.c`、`yghv_regchan.c` 校验投影/映射/常量/mode/fail-closed/无直调引擎/鉴权 token，并内置 21 个内存变异负自测全部被捕获；F2——新增 `etw_service_source_check.ps1`（54 行）并接入 `run_source_checks.ps1`（567 行）`$scripts` 末尾，计数同步为 `scripts=50 passes=234 selftests=173`（tests 检查器 52 = 50 计入 + 2 docs 只判门）。
4. **独立复审 PASS**：t3 复验 F1/F2 闭合、t4 不变量未破坏；规范变异 15/15 全部 exit 1；1 条非阻断低严重度观察 OBS-1（门禁只校验顺序锚点与槽位集合相等，不拒绝规范赋值后的追加覆盖写；不影响 pass，列后续加固）。
5. **未构建/未部署/未重算镜像 hash**：本轮仅文档归档（报告/记录/README 追加/只读 CURRENT 快照）；部署镜像仍为基线 `5FD21463…`/338,304 字节，预期不变。

## 2. 基线与对照结论

| 项 | 基线值 | 来源 |
|---|---|---|
| 部署镜像（计划记录，t70 `BUILD_ID=20261225_193714`） | SHA-256 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` / **338,304 字节** | `plans/architecture-improvement/README.md` t70 记录；t1 交付时 `bin` 与 `C:\yghv_pa.sys` 只读 `Get-FileHash` 一致 |
| 服务/启动 | `yghvpa` STOPPED；boot `2026-12-25 18:48:25`（计划记录，本轮未重取） | t70 记录 |
| HEAD / branch | `6c022807e06370382afa469e0258fab1cf0e67f6` / `main` | `emit_current.ps1` 只读采集 |
| 构建配置 | `206+coexist+gnpt` | `records.txt`；`build.bat` 仅 `HV_MODULES` 加一项，默认配置未改 |
| 计划计数 | `TOTAL ids=22 ok=9 partial=11 rejected=0 todo=2` | `validate-plan.ps1` → `PASS records=22` |
| 源级检查计数（试点前） | `scripts=49 passes=233 selftests=172` | `ARCH-04-M5-phase1-summary.md` / t2 初版记录 |
| 源级检查计数（试点后） | `scripts=50 passes=234 selftests=173` | t1 最终重跑、verifier t2、reviewer t3 及本归档 |

**对照结论**：本试点改动了运行时 C 源（新增 service TU + 两适配器迁移）与 `build.bat` 源清单，但**全程未运行 `build.bat`/clang/签名/部署/加载驱动/设备 IOCTL/registry 实机读写，未运行 `verify_artifact.ps1`，未刷新 `artifact_manifest.json`，未重算镜像/映射 hash**；因此部署镜像与字节数**预期不变**。t2 验证阶段只读 `Get-FileHash` 与 `emit_current.ps1` 采集结果：`bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys` 均为 338,304 B、mtime `2026-12-25 19:41:09`、SHA-256 `5FD21463…93B462`（与基线一致）。本归档只追加文档并刷新只读快照，同样不构建/不重算镜像 hash。

## 3. 任务链

| 任务 | 角色 | 结果 | 产物 |
|---|---|---|---|
| t1 | 规格（spec） | 实读盘点 ETW 引擎/IOCTL/registry 现状，给出 typed service 契约、22 条不变量、迁移映射、回退点与验证策略 | `reports/ARCH-04-M5-phase2-ETW-typed-service-design.md`（431 行） |
| t2 | 实现（impl） | 新增 service 头/实现/离线 parity 模型/unittest 并迁移两适配器、同步 metadata 锚点；首轮复审 F1/F2 → repair-round-2 新增真实 C 源码门禁 + runner 接线 + 计数同步 | `yghv_etw_service.h/.c`、`m5/etw_service_model.py`、`m5/test_etw_service_model.py`、`reports/ARCH-04-M5-phase2-ETW-typed-service-impl.md` |
| t1（续跑） | 实现收尾（impl） | 核对 F1/F2 落地产物与计数；补全 impl 报告 §6.3 为实测记录（111→166 行）；最终重跑门禁、变异探针、runner 负控 | `work/m5arch04/phase2-etw/final/**`、`src_stats.txt` |
| t2（独立验证） | 验证（verifier） | 独立复核 F1/F2 后状态：verdict PASS；gate/--check-source/26/62 unittest/run_source_checks（50/234/173）/validate-plan/docs_check（负对照 pass=233→exit 1）/citation/emit_current 全部 exit 0 | `reports/ARCH-04-M5-phase2-ETW-typed-service-verify.md` §9、`work/m5arch04/phase2-etw/verify/**` |
| t3 | 独立复审（reviewer） | **PASS**，无阻断 findings，1 条非阻断低严重度 OBS-1；F1/F2 闭合、t4 不变量未破坏；独立全量 runner exit 0（232.6 s）；15/15 规范变异捕获 | `work/m5arch04/phase2-etw/review-r1/{run_source_checks.log,run_source_checks.exit.txt,reviewer_stats.txt}`；结论见本报告引用 |
| t4 | 归档（integrator，本任务） | 写本 summary；records ARCH-04 追加 archive 说明（不改计数）；README 追加 t72 记录；`emit_current.ps1 -Out docs/CURRENT.md` 刷新只读快照；最终重跑 validate-plan/docs_check/source_citation_check 均 exit 0 | 本报告、`records.txt` L141-142、`plans/architecture-improvement/README.md` t72 节、`docs/CURRENT.md`、`work/m5arch04/phase2-etw/archive/**` |

## 4. 改动清单（试点源码与离线产物，当前行数/SHA-256 为本轮实读）

### 4.1 新增

| 文件 | 行数 | SHA-256 | 作用 |
|---|---:|---|---|
| `YuanGuardHV/hv/common/yghv_etw_service.h` | 54 | `A8BBB3F1541EA1D7D5534376D0B4515971627682A761A121B0D6C4B746146A05` | typed 内部请求/响应（`YGHV_ETW_SVC_REQ/RSP`）、`SVC_OP` QUERY=0/APPLY=1/STATS=2、内部 `YGHV_ETW_SVC_BAD_REQ(-1)`、`yghv_etw_svc_exec` 原型；非线格式、无状态、无全局。 |
| `YuanGuardHV/hv/features/yghv_etw_service.c` | 60 | `2F24D6E2D6A8BDA622B573B4AF787E2B6D456F6965BDC51FF54CE1CF44F1F9F3` | 薄无状态 facade：`rsp==NULL`/未知 op → BAD_REQ；先清零 rsp；QUERY 调 `yghv_etw_query` 后在 query 之后读 `last_status`；APPLY 将 `(int)req->mode` 原样交 `yghv_etw_apply` 并投影 7 个 state 字段；STATS 读四计数器；无 static/分配/锁/鉴权/日志。 |
| `plans/architecture-improvement/m5/etw_service_model.py` | 520 | `BDD9605D56214E1A0C3685CA69456FAB72BBD2A831EA7AEC7B3441F82119136B` | 手写离线 parity 模型：引擎旧算法、service、旧/新 IOCTL 与 registry 适配器投影、故障注入（非编译执行证据）。 |
| `plans/architecture-improvement/m5/test_etw_service_model.py` | 1389 | `E00FCB9DE1430ECE9C5C7D71F005623FC6D3C97DE8F3DA1EB032AF4A3B0C4A84` | 26 条 unittest：23 条手写 parity（`ServiceContractTests` 8、`IoctlParityTests` 8、`RegistryParityTests` 5、`CrossChannelParityTests` 2）+ 3 条 `SourceGateTests`（真实 C 门禁、21 内存变异、两处具体漂移变异非空 findings）；`--check-source` CLI；初版 782 行/23 条。 |
| `YuanGuardHV/tests/etw_service_source_check.ps1` | 54 | `3B6BE9FA108C68682F1D4857FDC9D21EDFFA84BC7DBB04275AE826FF849E4842` | F2 新增门禁包装：只读调用 `python -B -X utf8 plans/architecture-improvement/m5/test_etw_service_model.py --check-source`；成功一行 `[PASS]`（含 `21 negative self-test mutations hold`），失败打印诊断并 `exit 1`。 |

### 4.2 修改（试点全程）

| 文件 | 行数 | SHA-256 | 改动 |
|---|---:|---|---|
| `YuanGuardHV/hv/features/yghv_regchan.c` | 402 | `12C782C0EAF793768401B737B22A3762099186AD9F418AD2FCFE17F7AD1C3884` | include 改为 `common/yghv_etw_service.h`；`ETW_QUERY`/`ETW_APPLY` 两 arm 改调 service 并保持原投影（QUERY 仅 `out[0..1]`；APPLY 仅 `out[0..5]`；顶层 OK↔CALL_FAILED；BAD_REQ/负 reason → `BAD_OP(4)` + `g_rc_rejects++` + `STATUS_INVALID_PARAMETER`）；mode `(int32_t)(int)req->arg0` 直传；无新增鉴权。 |
| `YuanGuardHV/hv/control/control_device.c` | 6020 | `C18BE213C01812396E2677547F63FD2AA75A09761EDE75DC89198B4D84894279` | include 与 `yghv_ctl_op_etw` 改为 service 调用 + 投影；保留 `in_len<24`/`out_len<64` 门槛与 copy-in；QUERY 3 qword/info 24、CLEAR/RESTORE 8 qword/info 64（mode `(in.op==CLEAR)?0:1`）、STATS 4 qword/info 32（updates→queries→restores→last_reason）；三分支 BAD_REQ/负 reason → `STATUS_INVALID_PARAMETER`、info 0、不写 qword；default 不变；行数不变、后续行号未移位；鉴权仍在 dispatch。 |
| `YuanGuardHV/build.bat` | 317 | `F10D62EC879D2D5C30402A37515874440BFDAA3D6737181D8B30F0B468EF0F35` | 仅 `HV_MODULES` 在 `features/yghv_etw` 后加 `features/yghv_etw_service`；默认配置未动（**未执行**）。 |
| `plans/architecture-improvement/m5/command_metadata.json` | 3718 | `42EC780ACFE91322389A1DE3D2185089AA4FB93EAD107421B5CCED9E981DA711` | 仅同步 ETW/registry 行号锚点；数值/枚举/mutability/context/auth 未变。 |
| `plans/architecture-improvement/m5/README.md` | 43 | `7EEEDA789D0C0235143ECE6E065AC3FCACEEDA3AFDBCD1C481519E272C2BA8F9` | 模型/测试行与运行命令；更新为 26 条（含 SourceGateTests）、21 变异与计数说明。 |
| `YuanGuardHV/tests/run_source_checks.ps1` | 567 | `DD84720D9749F96C8328A3E115949707DF719877B793648966685B6B59695950` | `$scripts` 末尾（arch04 之后）加入 `etw_service_source_check.ps1`，正常计入 PASS/自检。 |
| `YuanGuardHV/tests/README.md` | 256 | `5CEE4251832BF432B96E071155CB6BC5E39E1D59B75FF446797B2516F4BBE3FD` | 新增门禁表行；底部记录 50/234/173。 |
| `README.md`（仓库根） | 584 | `A962824C3EB8FFE415A7ED6E060C8B2EC6FC1CF04CA5264B29D100FE65BE9E66`（t72 追加前实读；追加后内容见 §6.3 与本轮归档哈希） | 静态检查行、运行步骤、构建期检查器、测试说明与仓库树同步为 52 检查器 / 50 计入 / 234 PASS / 173 自检。 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182 | `ED89D481332208EDB5E0517C2BFFA6013C14E59E3D51BF9501265CDB639D8D12` | 静态检查行同步 50 源级脚本 / 234 PASS / 173 自检。注：`docs/QUICKSTART.md` 当前工作区不存在，旧计数只在归档文件。 |

未改（试点全程）：`YuanGuardHV/hv/features/yghv_etw.c`（513 行 `0864F3B7…`）、`YuanGuardHV/hv/common/yghv_etw.h`（125 行 `3F624F44…`）、`YuanGuardHV/hv/common/control_ioctl.h`（1560 行 `D95A52D7…`）、`YuanGuardHV/hv/common/yghv_regchan.h`；`build.bat` 可编译性未验证（未构建）。

## 5. F1/F2 修复（repair-round-2，t1 收尾核对）

### 5.1 F1 闭合：读真实 C 源码的门禁（离线镜像盲区）

- `test_etw_service_model.py` 追加 `SourceGateTests` 与 `--check-source`：直接读真实 `yghv_etw_service.h/.c`、`control_device.c`（`yghv_ctl_op_etw`）、`yghv_regchan.c`（`yghv_rc_dispatch`），剥注释后按函数名/case 标签/语句序列等内容锚点解析，不依赖行号。
- 校验内容：service 的 SVC_OP/BAD_REQ 值、字段顺序、清零先于填充、QUERY 的 `last_status` 在 query 之后读、APPLY mode 原样 cast；IOCTL 的两道长度闸门、QUERY/CLEAR/RESTORE/STATS 的 qword 投影与 info 24/64/32、reason 映射、mode 选择、BAD_REQ fail-closed、default 不变、无直调 `yghv_etw_*`、无 `yghv_etw_state_t`、鉴权 `yghv_control_ioctl_authorized` 仍在；registry 仅暴露 `out[0..1]`/`out[0..5]`、不补齐 `restores/entry_va/last_status`、顶层映射、mode 不校验、BAD_REQ fail-closed、未知 cmd 不变、无追加鉴权 token、无直调引擎。
- 内置负自测：`SOURCE_MUTATIONS` 21 条内存变异（service flags/last_status 交换、STATS 交换、mode cast 去除、rsp 清零移除；IOCTL `o[4]/o[5]`、`o[1]/o[2]`、`o[0]/o[1]` 交换、三条 info 常量、reason→changed、mode 翻转、BAD_REQ 改 SUCCESS、直调 init；registry `out[4]/out[5]`、`out[0]/out[1]` 交换、reason→changed、mode 校验化、顶层映射交换、BAD_REQ 改 CALL_FAILED、直调 init）全部被 `check_etw_sources` 判出非空 findings；锚点缺失亦 FAIL。
- 隔离镜像实测（`work/m5arch04/phase2-etw/final/mutation_probe_results.json`、`mutation_probe.log`）：M1 `control_device.c o[4]/o[5]`、M2 `yghv_regchan.c rsp->out[4]/out[5]`、M3 info 8→7、M4 registry QUERY reason 映射交换、M5 IOCTL `o[3]` 改投 changed、M6 service mode 不再原样 cast、M7 重新直调 `yghv_etw_init()` 共 **7/7 被捕获**（门禁均 exit 1 + `[FAIL]` findings；基线/恢复 exit 0；probe exit 0、`ALL_MUTATIONS_CAUGHT=True`）。镜像 C 已恢复且与真实源哈希一致。

### 5.2 F2 闭合：接入标准源级 runner 与计数同步

- 新增 `etw_service_source_check.ps1`（54 行，ASCII/LF，只读），由 `run_source_checks.ps1` 正常调用并计入 stats；计数由 `49/233/172` → **`50/234/173`**（新脚本一行 `[PASS]` 同时计入 PASS 与自检）。tests 检查器 52 = 50 计入 + 2 docs 只判门。
- 标准 runner 级负控（隔离树 `work/m5arch04/phase2-etw/negative-runner/`，真实工作区 C 未被变异）：`control_device.c o[4]/o[5]` 交换 → `run_source_checks.ps1` exit 1，ETW gate 报 3 findings；`yghv_regchan.c rsp->out[4]/out[5]` 交换 → 同样 exit 1、3 findings（负控 exit 1 是期望的失败判定，不是验证命令失败）。隔离副本内另有与本变异无关的环境性失败（`script_call_check.ps1` 的 `Get-FileHash` 别名解析、首轮缺 `README.md` 的 `docs_check_selftest`），已如实写入 impl 报告 §6.3，不计入真实工作区统计。
- 同步文档：根 `README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md`、`m5/README.md`、impl 报告；真实工作区最终重跑 `run_source_checks.ps1` exit 0、`ALL SOURCE CHECKS PASS`。

## 6. 门禁与验证证据

### 6.1 t1 最终确认（`work/m5arch04/phase2-etw/final/**`，真实退出码取自 `*.exit.txt`）

| 命令 | 退出码 | 输出摘要 |
|---|---:|---|
| `etw_service_source_check.ps1` | 0 | `[PASS] ETW service source gate: real C projections/info/reason/mode/fail-closed and 21 negative self-test mutations hold` |
| `python -B -X utf8 plans/architecture-improvement/m5/test_etw_service_model.py --check-source` | 0 | `[PASS] ETW typed service source gate: real C service/adapters projection, info, reason, mode, fail-closed and 21 mutations all hold` |
| `unittest … -p test_etw_service_model.py -k SourceGateTests -v` | 0 | 3 条 ok；`Ran 3 tests in 1.156s` / `OK` |
| `unittest … -p test_etw_service_model.py` | 0 | `Ran 26 tests in 1.225s` / `OK`（23 parity + 3 SourceGateTests） |
| `unittest discover … -p "test_*.py"` | 0 | `Ran 62 tests in 6.394s` / `OK`（26 ETW + 36 metadata） |
| `run_source_checks.ps1 -StatsPath work/m5arch04/phase2-etw/src_stats.txt` | 0 | `[RUN] etw_service_source_check.ps1` → `[PASS] … 21 negative self-test mutations hold`；`check stats: scripts=50 passes=234 selftests=173`；`ALL SOURCE CHECKS PASS` |
| `validate-plan.ps1` | 0 | `PASS records=22` |
| `docs_check.ps1`（`YGHV_CHECK_STATS=work/m5arch04/phase2-etw/src_stats.txt`） | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` |
| `source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + 自检行全 PASS |
| `emit_current.ps1 -Out work/m5arch04/phase2-etw/final/CURRENT.md` | 0 | 只读采集，仅写 work，未覆盖 `docs/CURRENT.md` |

### 6.2 独立验证与独立复审（t2 verifier / t3 reviewer）

- **t2 独立验证（PASS）**：`work/m5arch04/phase2-etw/verify/r2/**` 与 `verify/check_stats.txt`（`scripts=50 passes=234 selftests=173`）。独立重跑 gate/`--check-source`/unittest 26/62/`run_source_checks.ps1`（exit 0）/`validate-plan`（PASS records=22）/`docs_check`（exit 0；负对照仅 `passes=233` → exit 1、4 处不一致，证明确实读取最新 stats）/`source_citation_check`/`emit_current`（仅写 verify/CURRENT.md）。结论写入 `reports/ARCH-04-M5-phase2-ETW-typed-service-verify.md` §9。
- **t3 独立复审（verdict=pass）**：F1 闭合——门禁读真实 C 并去注释解析；TEMP 镜像 15/15 规范变异全部 exit 1（含 `o[4]↔o[5]`、`out[4]↔out[5]`、info 8→7/4→5/3→2、映射交换、mode 校验化/反转、BAD_REQ 状态/reason 漂移、SVC_OP 枚举漂移、直调 init、QUERY 槽位重排等），恢复后 exit 0 且镜像哈希与工作区一致；F2 闭合——`run_source_checks.ps1` 末尾接入（第 49/50 项），独立全量重跑 exit 0（232.6 s），`scripts=50 passes=234 selftests=173`、`ALL SOURCE CHECKS PASS`、日志 487 行 PASS 254 / FAIL 0，证据 `work/m5arch04/phase2-etw/review-r1/{run_source_checks.log,run_source_checks.exit.txt,reviewer_stats.txt}`；文档计数 50/234/173、52/50/2 一致，旧 49/233/172 无残留；t4 不变量逐行复核通过（运行时 C 哈希与 t2/t4 验证留痕一致；IOCTL `o[0..7]`/info、registry `out[0..5]`/映射/mode/鉴权 `yghv_control_ioctl_authorized` 未变）；未构建/部署/加载驱动/重算镜像 hash。
- **OBS-1（非阻断，low）**：门禁 `_check_seq` 只做顺序锚点与槽位集合相等，不拒绝规范赋值之后追加的覆盖写（TEMP 探针在 `o[4]/rsp->out[4]` 的规范赋值之后再追加一次覆盖写，门禁仍 exit 0）；属刻意构造的重复赋值，不影响 PASS，建议后续对每槽位赋值做唯一性校验。

### 6.3 归档步骤与本轮最终门禁（t4）

- **写入**：新增本 summary；`plans/architecture-improvement/schema/records.txt` 仅在 ARCH-04 的 `evidence_ref`/`limitations`/`next_action` 追加 phase-2 archive 说明（`artifact_id=`、`rollback_ref`、`replacement_id=`、状态 `absent | unrun` 与 TOTAL/GROUP 计数均未变）；`plans/architecture-improvement/README.md` 末尾追加 t72 节（引用本报告；未改既有章节与第 1/3/904 行等既有内容）；`emit_current.ps1 -Out docs/CURRENT.md` 以只读采集刷新快照。
- **归档落盘后哈希（本轮实读，SHA-256 / 字节）**：`records.txt` `F8196304…EFBB` / 115,165 B（148 行，CRLF，仅 L141/L142 相对改前备份变化，三字段解析校验通过）；`plans/architecture-improvement/README.md` `D87838CE…BC45F` / 267,560 B（962 行，LF，追加 t72 节并修正一处措辞后实读）；`docs/CURRENT.md` `89D8D68C…A126E` / 73,874 B（17 行，`collected_at_local 2026-12-25 23:22:54 +08:00`，只读快照）；本报告 134 行，定稿 SHA-256 / 字节以 `work/m5arch04/phase2-etw/archive/final_manifest.txt` 为准（自指哈希不写入正文）。`.gitignore` 仍为改前 `BB5F6E80…D2967A`（mtime 2026-12-06 00:20:21）；已跟踪 22 项 M 的 `git diff --stat HEAD` 与改前快照逐字一致（本轮未改任何已跟踪文件）；HEAD `6c022807…`、未 commit/push。
- **改前备份**：`work/m5arch04/phase2-etw/archive/{README.pre.md, records.pre.txt, CURRENT.pre.md, pre_manifest.txt, git_diff_stat_pre.txt}`（SHA-256 与改前文件逐一匹配）。
- **最终门禁**：见 §6.4（均在写入并刷新 CURRENT 之后执行；日志/退出码在 `work/m5arch04/phase2-etw/archive/`）。
- **收口状态**：`validate-plan.ps1` 输出 `PASS records=22`（`ok=9 partial=11 rejected=0 todo=2`）；ARCH-04 仍 `absent | unrun`；`docs_check.ps1` exit 0；`source_citation_check.ps1` exit 0；未 commit/push、未改 `.gitignore`。

## 7. 剩余待办与局限

1. **未构建/未编译验证**：新 TU 与适配器只经源码门禁、离线模型与独立复审；未验证 clang-cl `-Werror` 零告警、链接、真实 IRQL/池分配/并发（ETW 全局无锁为既有行为，本试点未加锁）或注册表 ACL 实机行为。构建与实机验收须另立任务并取得授权。
2. **实机未验证**：未部署、未加载/卸载驱动、未做 IOCTL/registry 实机读写；部署镜像仍为基线 `5FD21463…`/338,304 字节，不包含本试点源码改动。ARCH-04 保持 `absent | unrun`，不因本离线试点升级为 partial/present 或 device-current。
3. **OBS-1 后续加固**：门禁对每槽位赋值唯一性（拒绝规范赋值后的追加覆盖写）；非阻断。
4. **模型/门禁性质**：离线模型为手写 Python 行为镜像，源码门禁为去注释文本/结构解析（依赖当前命名与格式），不是编译产物或语义证明；并发与注册表 ACL 未覆盖（与设计 §9 一致）。
5. **更大的剩余工作**：M5 phase-2 仅完成 ETW 一个共享服务试点；hide、APC 等 typed service 迁移、每通道鉴权/可执行 op 集合定义、registry 生命周期（注销后清理易失请求/回复）、协议版本/能力位等仍未实施；`records.txt` 中 ARCH-05 仍 todo。
6. **工作区卫生**：`work/m5arch04/phase2-etw/**` 在 git 中整体未跟踪；`docs/CURRENT.md` 位于 `.gitignore` 的 `/docs/` 规则下，只作只读快照刷新。未 commit/push、未改 `.gitignore`。

## 8. 边界与回退

- **本轮归档未做**：未构建、未签名、未部署、未启停服务、未加载/卸载驱动、未做设备操作、未重算镜像/映射 hash、未改 `YuanGuardHV/hv/**` 或 `tests/**` 或 `m5/**`、未 commit/push、未改 `.gitignore`。
- **试点源码回退**（供后续构建轮参考）：改前备份在 `work/m5arch04/phase2-etw/backup/`（含 `manifest.sha256`）与 `backup-round2/`；设计 §7.2 给出 RB-1..RB-4（删除两个 service 新文件并从 `build.bat` `HV_MODULES` 移除 `features/yghv_etw_service`；恢复 `control_device.c`/`yghv_regchan.c`/`command_metadata.json`/文档计数到 R0 副本，并同步回退门禁与计数）。线上 ABI/数值从未改变，无需客户端回退。
- **归档回退**：删除本报告与 README t72 节，恢复 `records.txt` 第 141-142 行至 `archive/records.pre.txt`，`docs/CURRENT.md` 可下次由 `emit_current.ps1` 重新生成。

## 9. 可供 captain 直用的简短中文结论

> ARCH-04 M5 phase-2 ETW typed shared service 试点（F1/F2 修复收尾 + 独立复审 PASS）已归档。新增无状态 service `yghv_etw_service.h/.c`，IOCTL 与 registry 两适配器迁移为 service 调用 + 原投影，引擎/线格式/ABI/鉴权未变；真实 C 源码门禁（21 内存变异）+ 隔离镜像 7/7 变异 + 独立复审 15/15 规范变异均捕获，t3 PASS（1 条低严重度非阻断 OBS-1：槽位追加覆盖写不拒）。门禁统计 `50/234/173`（tests 检查器 52），ETW unittest 26（23 parity + 3 SourceGateTests），套件 62 OK。`records.txt` ARCH-04 仅追加 archive 说明，状态仍 `absent | unrun`，`validate-plan` PASS `records=22`（`ok=9 partial=11 rejected=0 todo=2`）；`docs/CURRENT.md` 已用 `emit_current.ps1 -Out docs/CURRENT.md` 刷新，最终 validate-plan/docs_check/source_citation_check 均 exit 0。基线镜像仍为 `5FD21463…`/338,304 字节（未构建/未部署/未重算镜像 hash，预期不变）。未 commit/push、未改 `.gitignore`。剩余：另行授权后进行构建/实机验收，OBS-1 后续加固，以及 hide/APC、每通道鉴权/生命周期、协议版本等 M5 其余项。

（报告结束）
