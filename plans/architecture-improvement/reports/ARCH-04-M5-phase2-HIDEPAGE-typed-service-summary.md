# ARCH-04 M5 phase-2 — HIDEPAGE typed shared service 试点汇总归档（t5）

- 任务：t5 / integration（汇总归档，attempt `d9a3780c-f86b-40c4-a586-37c39b1bbfe7`，成员 `integrator`）
- 日期：2026-12-26（Asia/Hong_Kong）
- 阶段：ARCH-04 M5 phase-2——HIDEPAGE typed shared service 试点（t73；在 t4 独立复审 PASS 后归档）
- 状态：**源码/离线试点已完成并经独立复审 PASS 后归档；ARCH-04 仍 `absent | unrun`（未构建、未实机），计划计数不变 `ok=9 partial=11 rejected=0 todo=2`。**
- 上游输入：设计 `reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-design.md`（148 行）；实现 `reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-impl.md`（123 行，SHA-256 `32DAB742…D329`）；独立验证 `reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-verify.md`（77 行）；t4 独立复审（reviewer，attempt `4a694cb4-c1c3-466d-8a5b-3e82473dc9d9`）verdict=**PASS**，无阻断 findings，2 条非阻断低严重度观察（门禁强度加固建议）。

## 1. 结论摘要

1. **试点已落地（源码 + 离线）**：隐藏页引擎仍是唯一实现/状态所有者（`yghv_hide.c` 的记录表、零页、计数器、ERESOURCE、IRQL 闸门、生命周期一行未改）；新增无状态 typed facade `yghv_hide_service.h`（60 行）/`yghv_hide_service.c`（64 行），IOCTL `yghv_ctl_op_hidepage` 与 registry `HIDE_PAGE`/`UNHIDE` 只做 wire ↔ typed 转换与各自原有投影，不再直接调用 `yghv_hide_*`/`yghv_xpage_last_stage`。
2. **行为/ABI/错误码/响应布局/鉴权不变量保持**：IOCTL HIDE 6 qword（ok/why/count/zero_page/last_risk/xpage_last_stage，info 48）、UNHIDE 3 qword（ok/why/count，info 24）、STATS 4 qword（installs/restores/failures/live，info 32）、COUNT 1 qword（info 8）；`in_len>=40`、`out_len>=64` 门槛、全部功能分支 `STATUS_SUCCESS` 与 default `STATUS_INVALID_PARAMETER` 均保持。registry HIDE_PAGE `arg0..3=gpa,va,pid,decoy`、UNHIDE 仅 `arg0=gpa`，`out[0]=ok`、`out[1]=why`（仅 2 槽，其余 6 槽 rsp 仍零），`ok ? OK : CALL_FAILED` 映射等价；鉴权与 dispatch 上下文未动。
3. **线序与结构体序差异按字段名处理**：IOCTL wire 结构字段序为 `gpa,va,decoy,pid`，typed 请求序为 `gpa,va,pid,decoy`，适配器逐字段赋值，不按位置对拷；registry 的 `arg0..3` 直传 typed `gpa,va,pid,decoy`。
4. **F1/F2 教训已前置吸收**：本轮未重复 phase-1/ETW 的教训——门禁一开始就读真实 C 源码（service/两适配器/头文件/`build.bat`，去注释按内容锚点），内置 51 条内存变异负自测，并在 TEMP 镜像对 6 个真实文件变异做负控；新门禁 `hide_service_source_check.ps1`（57 行）以普通方式接入 `run_source_checks.ps1` 计入 stats，计数同步为 `scripts=51 passes=235 selftests=174`（tests 检查器 53 = 51 计入 + 2 docs 只判门）。
5. **独立复审 PASS**：t4 逐行对照备份 diff 复核行为保持与 service 边界，在 TEMP 隔离副本独立做 9 个真实文件变异全部 exit 1 被捕获，恢复后基线 exit 0；unittest 45/45 OK。未发现阻断缺陷；仅 2 条非阻断 low 观察（见 §6.3）。
6. **未构建/未部署/未重算镜像 hash**：本轮归档只写文档并刷新只读快照；部署镜像仍为基线 `5FD21463…`/338,304 字节，预期不变。

## 2. 基线与对照结论

| 项 | 基线值 | 来源 |
|---|---|---|
| 部署镜像（计划记录，t70 `BUILD_ID=20261225_193714`） | SHA-256 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` / **338,304 字节** | `plans/architecture-improvement/README.md` t70 记录 |
| `bin/yuanguard_hv.sys` / `C:\yghv_pa.sys` | 两者同为 338,304 B、mtime `2026-12-25 19:41:09`、SHA-256 `5FD21463…93B462`（match） | t3 verifier `emit_current.ps1 -Out work/m5arch04/phase2-hide/verify/CURRENT.md`（采样 2026-12-26 00:15:59 +08:00）；本轮 `emit_current.ps1 -Out docs/CURRENT.md` 只读采集不重算 |
| 服务/启动 | `yghvpa` STOPPED（只读查询，未启停/加载） | 同上 `CURRENT.md` |
| HEAD / branch | `6c022807e06370382afa469e0258fab1cf0e67f6` / `main` | `emit_current.ps1` 只读采集 |
| 构建配置 | `206+coexist+gnpt` | `records.txt`；`build.bat` 仅在 `HV_MODULES` 加一项，默认配置未改 |
| 计划计数 | `TOTAL ids=22 ok=9 partial=11 rejected=0 todo=2` | `validate-plan.ps1` → `PASS records=22` |
| 源级检查计数（试点前，ETW 归档后） | `scripts=50 passes=234 selftests=173` | `ARCH-04-M5-phase2-ETW-typed-service-summary.md` |
| 源级检查计数（试点后） | `scripts=51 passes=235 selftests=174` | t2 impl `src_stats.txt`、t3 verifier `verify/check_stats.txt`、`YuanGuardHV/tests/check_stats.txt` 三处逐字节一致（SHA-256 `83095399…2430`，35 B）；本轮未重跑 runner |

**对照结论**：本试点改动了运行时 C 源（新增 service TU + 两适配器迁移）与 `build.bat` 源清单，但**全程未运行 `build.bat`/clang/签名/部署/加载驱动/设备 IOCTL/registry 实机读写，未运行 `verify_artifact.ps1`，未刷新 `artifact_manifest.json`，未重算镜像/映射 hash**；因此部署镜像与字节数**预期不变**。归档前 `work/m5arch04/phase2-hide/verify/CURRENT.md`（t3 verifier 只读采集）显示 `bin_image` 与 `deployed_copy` 均为 338,304 B、SHA-256 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`、`match with bin`，`yghvpa` STOPPED，与基线一致。本归档只追加文档并刷新只读快照，同样不构建/不修改/不重算镜像 hash。校验含义：`emit_current.ps1` 每次采样会对既有 `bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys` 做只读 `Get-FileHash` 计算 SHA-256 用于对照展示（与 ETW 归档时同一脚本行为），不运行构建器、不写镜像、不刷新 artifact manifest，也不产生新的构建产物哈希。

## 3. 任务链

| 任务 | 角色 | 结果 | 产物 |
|---|---|---|---|
| t1 | 规格（captain 接管，attempt 2） | 实读 hide 引擎 7 个 API 与 IOCTL/registry 两通道现状，给出 typed service 契约、不变量、验证策略与回退点 | `reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-design.md`（148 行，SHA-256 `5C2FDF31…0C2D`） |
| t2 | 实现（impl） | 新增 service 头/实现、离线 parity 模型/unittest、真实 C 源码级门禁并迁移两适配器、接入 runner、同步 metadata 锚点与文档计数 | `yghv_hide_service.h/.c`、`m5/hide_service_model.py`、`m5/test_hide_service_model.py`、`YuanGuardHV/tests/hide_service_source_check.ps1`、`reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-impl.md`（123 行，`32DAB742…D329`） |
| t3 | 独立验证（verifier） | **PASS（仅源码级/离线静态验证）**：`work/m5arch04/phase2-hide/verify/**` 日志/退出码全部 exit 0；隐藏页门禁 0、`--check-source` 0（51 mutations）、hide unittest 45 OK、m5 全套 107 OK、runner exit 0（489 行日志，255 PASS / 0 FAIL，耗时 239,235 ms）、validate-plan 0、docs_check 0（无 SKIP/DEFER）、citation 0、emit_current 0 | `reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-verify.md`（77 行，SHA-256 `7088580A…5643`） |
| t4 | 独立复审（reviewer） | **PASS**，无阻断 findings，2 条非阻断 low 观察；行为保持/内存边界/源码门禁捕获能力/接入计数均独立复核；TEMP 镜像 9/9 真实文件变异 exit 1，恢复基线 exit 0；unittest 45/45 OK；未写工作区 | 复审结论（`agent_teams` t4 output，attempt `4a694cb4-c1c3-466d-8a5b-3e82473dc9d9`） |
| t5 | 归档（integrator，本任务） | 写本 summary；records ARCH-04 追加 archive 说明（不改计数）；README 追加 t73 节；`emit_current.ps1 -Out docs/CURRENT.md` 刷新只读快照；最终重跑 validate-plan/docs_check/source_citation_check 均 exit 0 | 本报告、`records.txt` L141-142、`plans/architecture-improvement/README.md` t73 节、`docs/CURRENT.md`、`work/m5arch04/phase2-hide/archive/**` |

## 4. 改动清单（试点源码与离线产物，行数按字节换行计、SHA-256 为本轮实读）

### 4.1 新增

| 文件 | 行数 | SHA-256 | 作用 |
|---|---:|---|---|
| `YuanGuardHV/hv/common/yghv_hide_service.h` | 60 | `FD588050B40A88DD7927C595F5E046B8CFFFB6E90E97DD485FAFAB0BCE720618` | typed 内部请求/响应 `YGHV_HIDE_SVC_REQ`（op,reserved,gpa,va,pid,decoy）/`YGHV_HIDE_SVC_RSP`（ok,reserved0,why,count,zero_page,last_risk,xpage_last_stage,installs,restores,failures,live）、`YGHV_HIDE_SVC_OP` HIDE=0/UNHIDE=1/STATS=2/COUNT=3、`YGHV_HIDE_SVC_BAD_REQ((int)-1)`、`yghv_hide_svc_exec` 原型；非线格式、不含引擎头、无状态。 |
| `YuanGuardHV/hv/features/yghv_hide_service.c` | 64 | `BB7B5C861FFAACEC93997CB1C8F24D8DBDA4D7650C90FDE991A347F20898A3BC` | 薄无状态 facade：`rsp==NULL` → BAD_REQ；先 `RtlZeroMemory(rsp)`；`req==NULL` → BAD_REQ；if/else 链按 op 分派（不用 switch/case，避免被 `op_table_check.ps1` 误判为 wire op）。HIDE 调 `yghv_hide_page(req->gpa,req->va,req->pid,req->decoy,&why)` 后填 ok/why/count/zero_page/last_risk/xpage_last_stage 返回 ok；UNHIDE 调 `yghv_unhide_page(req->gpa,&why)` 填 ok/why/count 返回 ok；STATS 填 ok=1 与四计数器返回 1；COUNT 填 ok=1、count 返回 1；其余返回 BAD_REQ；无 static/global、无分配、无锁、无鉴权、无 trace。 |
| `plans/architecture-improvement/m5/hide_service_model.py` | 742 | `32CCF4E3D6EBF37BE342536E252E7CC872747F9355E0EC74A58B2ABC7252F7C2` | 手写离线 parity 模型：镜像 hide 引擎公开入口闸门/`_hide_page_locked`/`_unhide_page_locked`/release_for_pid/release_all（含调用轨迹记录）、新 service、旧/新 IOCTL 与 registry 适配器投影及故障注入（非编译执行证据）。 |
| `plans/architecture-improvement/m5/test_hide_service_model.py` | 1898 | `FDFE653720D2A59231F849600B06ABA7CE64D56243ABA28E35B36BAE0B99656F` | 45 条 unittest：42 条 parity（service 契约、IOCTL parity、registry parity、跨通道）+ 3 条 `SourceGateTests`；`--check-source` 真实 C 源码门禁 + 51 个内存变异负自测。 |
| `YuanGuardHV/tests/hide_service_source_check.ps1` | 57 | `82EBA215957CB280EDAFA624F2BD780295026BABEB690770CCE7D1097F54E1F5` | 源码级门禁包装（ASCII/LF、只读、不构建）：调用 `test_hide_service_model.py --check-source`；成功打印一行含 `51 negative self-test mutations hold` 的 `[PASS]`，失败打印诊断并 `exit 1`；由 `run_source_checks.ps1` 正常计入 passes/selftests。 |

### 4.2 修改（t2 试点全程）

| 文件 | 行数 | SHA-256 | 改动 |
|---|---:|---|---|
| `YuanGuardHV/hv/control/control_device.c` | 6058（6020→） | `C9126750B18ED7AFC6FA9562D291680508E5C2D68B3D0E59E84E885C040F2781` | include 改为 `common/yghv_hide_service.h`；`yghv_ctl_op_hidepage`（5241-5338）四 arm 改为经 `yghv_hide_svc_exec`：保留 `in_len<sizeof(in)`（40B）/`out_len<8*sizeof(UINT64)`（64B）与 copy-in；按字段名填 typed req；`rc == BAD_REQ || rc < 0` → `STATUS_INVALID_PARAMETER`、info=0、不写 qword（fail-closed，正常路径不可达）；投影原 o[] 槽位与 info 48/24/32/8；default 不变。 |
| `YuanGuardHV/hv/features/yghv_regchan.c` | 418（402→） | `B070D3FE90C810C9A95758D34A270EF6C51D3213DF10FE0A558FAC937B80F5E7` | include 改为 `common/yghv_hide_service.h`；`HIDE_PAGE`（159-180）/`UNHIDE`（182-195）改为经 service：HIDE `arg0..3→gpa,va,pid,decoy`、UNHIDE 仅 `arg0→gpa`；`out[0]=(uint64_t)(uint32_t)srsp.ok`、`out[1]=srsp.why`（投影仅槽 {0,1}，其余 4 槽保持 0）；`rsp->reason` 仅在 rc 有效且 ok != 0 时 OK，否则 CALL_FAILED（引擎返回域已独立核对为 0/1，正常路径等价于 ok ? OK : CALL_FAILED；BAD_REQ/负 rc/ok==0 fail-closed 到 CALL_FAILED=6，不写 BAD_OP、不增 `g_rc_rejects`）；不新增 registry 命令、无新增鉴权 token。 |
| `YuanGuardHV/build.bat` | 317 | `1719B8E22FDFAD8BF89F515C02024BE613246F89A8C56DD5B25DACF9C5190379` | 仅 `HV_MODULES`（行 204）在 `features/yghv_hide` 后加 `features/yghv_hide_service`；默认 `206+coexist+gnpt` 配置未动（**未执行**）。 |
| `plans/architecture-improvement/m5/command_metadata.json` | 3718 | `D8D4A6CDC61F498D2FD978EA3143CB17E358E4F9AE67F3A850CC4D25E2466141` | 仅同步行号锚点（`*_line` 与 `evidence` 的 `file:line`）：`verify_metadata_sync.py` 报告 107 行锚点值差异、非锚点差异 0；op 数值/kind/mutability/context/auth 未变；`arch04_metadata_check.ps1` exit 0。 |
| `YuanGuardHV/tests/run_source_checks.ps1` | 573（567→） | `D110B74DFE72C6B60D7C16A8A0825D18CFE8B09063D39461A599918138AE8163` | `$scripts` 末尾在 `etw_service_source_check.ps1` 之后加入 `hide_service_source_check.ps1`（无排除名单，计入 PASS 与自检）。 |
| `YuanGuardHV/tests/README.md` | 257（256→） | `0D8F8FBE6E7AA5854A9F6A5EFED2DD413F3AD8C5E95E38D737FEC7E278F841E1` | 新增 `hide_service_source_check.ps1` 表行；底部统计改为 `scripts=51 passes=235 selftests=174`。 |
| `YuanGuardHV/tests/check_stats.txt` | 1 | `83095399490FE0BAA78607C5DF6A9ECF552AB7720E0153BCAAA3A8F586612430` | 由过期值 `47/171/120` 更新为 `scripts=51 passes=235 selftests=174`（无尾换行，与 runner 写法一致；与 `work/m5arch04/phase2-hide/src_stats.txt`、`verify/check_stats.txt` 逐字节一致）。 |
| `README.md`（仓库根） | 584 | `EBB8F696C12BF1A19AD7DEE554F30ABC9984145643DE26CD655BABFF01DEF3ED` | 静态检查行、运行步骤、构建期检查器、测试说明、仓库树同步为 53 检查器 / 51 计入 PASS / 235 PASS / 174 自检。 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182 | `1FD215BDCBF1A893F44C023310DF242595ECC89A7C4D552A866989A7232AD3B4` | 静态检查行同步为 51 个源级脚本 / 235 PASS / 174 自检（`docs/QUICKSTART.md` 当前工作区不存在，旧计数只在归档文件）。 |
| `plans/architecture-improvement/m5/README.md` | 49（43→） | `6BDE41343BCF20B8EAF182B34AFF7E842E67E6E3732EF272AAAF8824C5DC3C13` | 增 `hide_service_model.py`、`test_hide_service_model.py` 行与运行命令；计数说明追加 HIDEPAGE 门禁、51 变异、51/235/174、tests 53 检查器（其中 `50/234/173` 为上一阶段历史陈述）。 |

未改（试点全程，已核对哈希）：`YuanGuardHV/hv/common/yghv_hide.h`（168 行，`67040422D29D344DFCB5AA48540542852010B819AD901BF69599CBB542FBEBBB`）、`YuanGuardHV/hv/features/yghv_hide.c`（754 行，`7520F508EA63E680FF3F2D8D0D7E6437AC3C73507B0829F3C36C999098CF6F28`）与 `backup/manifest.sha256` 及备份副本一致（t3/t4 复核）；`control_ioctl.h`、`yghv_regchan.h`、`yghv_xpage.h`、ETW 相关实现/门禁/模型保持不动。备份位于 `work/m5arch04/phase2-hide/backup/`（12 个改前文件 + `manifest.sha256`）。

## 5. F1/F2 教训处理与不变量核对

### 5.1 F1（门禁必须读真实 C 并有捕获能力）

- `--check-source` 直接读取真实 `yghv_hide_service.h/.c`、`yghv_hide.h/.c`、`yghv_xpage.h`、`control_device.c`、`yghv_regchan.c/.h`、`control_ioctl.h` 与 `build.bat`，剥注释后按函数名/分支/语句序列内容锚点解析（不依赖行号）。
- 校验内容：service 结构字段顺序/枚举值/BAD_REQ/原型/无 static/分配/锁/鉴权/switch；入口先判 NULL rsp、rsp 先零化后填充；四分支填充顺序与字段集合、HIDE 调引擎参数序 `gpa,va,pid,decoy`、各只读访问器恰一次、末尾返回 BAD_REQ。IOCTL：不 include 引擎头、无直调引擎、仍含 `yghv_control_ioctl_authorized`；两道长度闸门与 copy-in、case 顺序、status 形状、info 列表 `[0,6*,3*,4*,sizeof]`；HIDE o[0..5]/UNHIDE o[0..2]/STATS o[0..3]/COUNT o[0] 与字段一一对应且不越权暴露其它字段；四 arm BAD_REQ/负 rc → INVALID_PARAMETER；default 不调 service、不写输出与 info。registry：无直调引擎、无 owner/CR3/SeDebug 鉴权 token；preamble 与 6 个 case 存在；HIDE_PAGE `arg0→gpa,arg1→va,arg2→pid,arg3→decoy`、UNHIDE 只用 arg0；out 仅槽 {0,1}、ok/why 投影、reason 精确映射（含 BAD_REQ/负 rc/ok==0 三条件）、不出现 count/zero_page/last_risk/xpage_last_stage/installs/restores/failures/live/BAD_OP/rejects；default 保持 BAD_OP/rejects/INVALID_PARAMETER。引擎：`yghv_hide_page`/`yghv_unhide_page` 内 NOT_READY→IRQL→ERESOURCE acquire→locked→release→return ok 顺序且各恰一次；init/teardown 资源初始化/删除未动。头文件/构建：`YGHV_HIDE_OP_*`=0..3、IOCTL 0x83D、`yghv_ioctl_hidereq_t` 字段序、`YGHV_HIDE_REASON` 0..14、registry cmd 0..5/reason 0..8/REQ 40B/RSP 56B/magic `0x59474331`、`build.bat` HV_MODULES 含 hide/hide_service/etw/etw_service 且 service 在 engine 之后。
- **负向捕获实测**：内置 `SOURCE_MUTATIONS` 51 条内存变异全部被门禁判出非空 findings（service 13、IOCTL 14、registry 14、引擎 4、wire 常量/构建 6）；TEMP 镜像真实文件负控（`work/m5arch04/phase2-hide/negctl/mutation_probe_results.json`、`mutation_probe.log`，probe exit 0、`ALL_CAUGHT=True`）6/6 被捕获：M1 `control_device.c` HIDE `o[4]/o[5]` 交换、M2 HIDE `info 6*→5*`、M3 `yghv_regchan.c` OK↔CALL_FAILED 反转、M4 `pid/decoy` 按位置对拷、M5 registry 重新直调 `yghv_hide_page`、M6 `yghv_hide.c` 移除 `ExAcquireResourceExclusiveLite`，均 exit 1；基线/恢复后基线 exit 0（工作区 C 未被变异）。t4 另在 TEMP 镜像独立复验 9 个真实文件变异全部 exit 1（IOCTL HIDE o0/o1、info 6→5、o4/o5、UNHIDE o1/o2、registry HIDE out0/out1、registry UNHIDE out、service count/zero_page、registry OK→BAD_OP 降级、hide.c 移除 ExReleaseResourceLite），恢复后 exit 0。

### 5.2 F2（新门禁接入标准 runner 并同步计数）

- `hide_service_source_check.ps1` 以普通脚本加入 `run_source_checks.ps1` `$scripts` 末尾（仅 `docs_check` 及其 selftest 不参与计数）；gate 的 `[PASS]` 行含 `51 negative self-test mutations hold`，同时计入 passes 与 selftests。
- 真实工作区 runner（t2 impl 与 t3 verifier 各自完整运行）exit 0：`scripts=51 passes=235 selftests=174`、`ALL SOURCE CHECKS PASS`；t3 日志 489 行、255 行 `[PASS]`、0 行 `[FAIL]`、52 条 `[RUN]`（51 脚本 + docs 二次 pass），耗时 239,235 ms。
- 文档计数逐处同步（t3 核对、本轮实读）：根 `README.md` 6 处、`docs/archive/v0.4.3/QUICKSTART.md:63`、`YuanGuardHV/tests/README.md:257` 与新增表行、`m5/README.md:49` 均为 51/235/174 与 tests 53 个检查器；`tests/check_stats.txt` 与两处 stats 逐字节一致。
- 说明：本轮归档按 captain 节奏要求**未重跑耗时的 `run_source_checks.ps1`**（约 239 s），沿用 t2/t3 已落盘的 exit 0 统计；其余归档门禁均在写入后重跑。

### 5.3 不变量与 t4 复核结论

- **行为保持**：逐行对照备份 diff，HIDE 6q(o0=ok,o1=why,o2=count,o3=zero_page,o4=last_risk,o5=xpage_last_stage)/UNHIDE 3q/STATS 4q/COUNT 1q、info 48/24/32/8、`in_len>=40`/`out_len>=64` 门槛、`STATUS_SUCCESS` 与 default `INVALID_PARAMETER` 均保持；wire `gpa,va,decoy,pid` 按字段名映射到 typed `gpa,va,pid,decoy`；registry `arg0..3=gpa,va,pid,decoy`、UNHIDE 仅 arg0、`out[0]=ok,out[1]=why` 仅 2 槽、6 槽 rsp 其余仍零，`ok ? OK : CALL_FAILED` 在引擎只返回 0/1 的全部路径上等价；鉴权与 dispatch 上下文未动；`yghv_hide.h/.c` 与备份 sha256 一致。
- **service 边界**：无状态薄 facade（无 static/分配/锁/鉴权/switch），入口先零化 rsp，NULL/未知 op 返回 `BAD_REQ=-1`，适配器对 BAD_REQ/负 rc fail-closed；无隐藏副作用或权限扩大。
- **模型/门禁性质**：离线 parity 模型为手写 Python 行为镜像，源码门禁为去注释文本/结构解析（依赖当前命名与格式），不是编译产物或语义证明；真实 IRQL/池/并发与 registry ACL 未覆盖。

## 6. 门禁与验证证据

### 6.1 t2 实现自测（`work/m5arch04/phase2-hide/logs/**`，退出码取自 `*.exit.txt`）

| 命令 | 退出码 | 输出摘要 |
|---|---:|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/hide_service_source_check.ps1` | 0 | `[PASS] HIDE service source gate: real C projections/info/reason/mapping/fail-closed/lock-IRQL and 51 negative self-test mutations hold` |
| `python -B -X utf8 plans/architecture-improvement/m5/test_hide_service_model.py --check-source` | 0 | `[PASS] HIDE typed service source gate: real C service/adapters projection, info, reason, mapping, fail-closed, engine lock/IRQL and 51 mutations all hold` |
| `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p test_hide_service_model.py` | 0 | `Ran 45 tests` / `OK`（42 parity + 3 SourceGateTests） |
| `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` | 0 | `Ran 107 tests` / `OK`（45 hide + 26 ETW + 36 metadata） |
| `run_source_checks.ps1 -StatsPath work/m5arch04/phase2-hide/src_stats.txt` | 0 | `[RUN] hide_service_source_check.ps1` → `[PASS] … 51 negative self-test mutations hold`；`check stats: scripts=51 passes=235 selftests=174`；docs 二次 PASS；`ALL SOURCE CHECKS PASS`（日志 489 行，PASS 255 / FAIL 0）；`src_stats.txt`=`scripts=51 passes=235 selftests=174` |
| `command_metadata_model.py --check`；`arch04_metadata_check.ps1` | 0 / 0 | 63 families / 221 ops / 6 registry commands 全部 PASS；`[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)` |
| 单点门禁：`op_table_check`、`layer_dep_check`、`tu_export_check`、`ioctl_output_bounds`、`etw_service_source_check`、`eol_check` | 均 0 | op table 89 defines/86 case labels；layer dep 263 includes 无跨层；tu export PASS；output bounds PASS；ETW gate 21 mutations PASS；EOL 0 mixed |
| `validate-plan.ps1` / `docs_check.ps1`（`YGHV_CHECK_STATS=work/.../src_stats.txt` 及 `YuanGuardHV/tests/check_stats.txt`）/ `source_citation_check.ps1` | 0 / 0 / 0 | `PASS records=22`；`[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；`[PASS] citations: every source citation points at a real, non-blank line` + 自检全 PASS |
| `emit_current.ps1 -Out work/m5arch04/phase2-hide/CURRENT.md` | 0 | 只读采集，仅写 work，未覆盖 `docs/CURRENT.md` |
| `python -B -X utf8 work/m5arch04/phase2-hide/mutation_probe.py` | 0 | 基线 0 → M1..M6 全部 exit 1 被捕获 → 末次基线 0；`ALL_CAUGHT=True` |

### 6.2 t3 独立验证（PASS，`work/m5arch04/phase2-hide/verify/**`）

- 退出码（`verify/*.exit.txt`）：`hide_service_source_check`=0、`hide_check_source`=0、`unittest_hide`=0（`Ran 45 tests in 3.583s` / `OK`）、`unittest_m5_full`=0（`Ran 107 tests in 10.227s` / `OK`）、`run_source_checks`=0（`verify/check_stats.txt`=`scripts=51 passes=235 selftests=174`）、`validate_plan`=0（`PASS records=22`）、`docs_check`=0（单行 PASS，无 `[SKIP]`/`[DEFER]`，证明按最新 stats 实际比对）、`source_citation_check`=0（124 citations / 5 docs，123 解析到真实非空行，1 条 `[HIST]`；自检 2 planted defects caught / 4 controls silent）、`emit_current`=0。
- 校验细节：磁盘 `YuanGuardHV/tests/*.ps1` 共 55 个（含 2 个运行器）→ 53 个检查器，排除 2 个 docs 检查器后计入 PASS 的 51 个与 stats 一致；`verify/CURRENT.md` 与 `work/m5arch04/phase2-hide/CURRENT.md` 的镜像/部署副本/服务/计划校验四项逐字一致。结论写入 `reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-verify.md`。

### 6.3 t4 独立复审（verdict=pass）与非阻断观察

- reviewer 逐行对照 `work/m5arch04/phase2-hide/backup/` 备份 diff 复核两通道适配器投影/长度/NTSTATUS/reason 映射/参数按字段名映射/鉴权 token 未动；核对 `yghv_hide.h/.c` sha256 与备份一致（`67040422…BEBBB` / `7520F508…6F28`）；核对 service 无状态与 fail-closed；核对 runner 接入与 `src_stats.txt`/`tests/check_stats.txt` 逐字节一致（51/235/174）、metadata 非锚点 diff 0。
- 独立 TEMP 镜像复验（reviewer 侧）：基线 exit 0；9 个真实文件变异 MA..MI 全部 exit 1 并给出对应 finding（IOCTL HIDE o0/o1 交换、HIDE info 6→5、HIDE o4/o5 交换、UNHIDE o1/o2 交换、registry HIDE out0/out1 交换、registry UNHIDE out 交换、service HIDE count/zero_page 交换、registry OK→BAD_OP 降级、hide.c 移除 ExReleaseResourceLite）；恢复后基线 exit 0；unittest 45/45 OK；reviewer 未写工作区（探针与统计仅在 TEMP）。
- **OBS-A（非阻断，low）**：门禁 `_struct_fields` 不校验字段类型宽度（reviewer 在 TEMP 把 `yghv_hide_service.h` 的 `gpa uint64_t→uint32_t` 可逃逸）；建议后续增加字段类型/宽度断言。
- **OBS-B（非阻断，low）**：适配器校验为有序锚点，允许在锚点后追加额外赋值（reviewer 在 TEMP 插入 `sreq.pid=in.decoy` 仍逃逸；t2 阶段 ETW 的同类 OBS-1 仅针对槽位覆盖写）；属刻意构造的漂移，不影响本次验收；建议后续对每字段/每槽位赋值做唯一性校验并拒绝陌生追加赋值。

### 6.4 归档步骤与本轮最终门禁（t5）

- **改前备份**：`work/m5arch04/phase2-hide/archive/{records.pre.txt,README.pre.md,CURRENT.pre.md,pre_manifest.txt,git_diff_stat_pre.txt}`；三份备份 SHA-256 与改前原件一致：`records.pre.txt` `F8196304D1EC3B04C064C1CF0FF3A7F285329CC870FACBB7CFE3BD5714DCEFBD`（115,165 B，148 行，CRLF）、`README.pre.md` `D87838CEEBB208DA656DE0F8CEC08AAB3F8B29FC92A63E7E61D1A89F590BC45F`（267,560 B，962 行，LF）、`CURRENT.pre.md` `041138D5761DC2076242E05012B4C6EA1F30ED1623795D11DEDAA477FAFE9696`（75,842 B，17 行，`collected_at_local 2026-12-26 00:00:58 +08:00`）。
- **写入**：新增本 summary；`plans/architecture-improvement/schema/records.txt` 仅在 ARCH-04 的 `evidence_ref`/`limitations`/`next_action` 追加 HIDEPAGE archive 说明（`artifact_id=`、`rollback_ref=`、`replacement_id=`、状态 `absent | unrun` 与 TOTAL/GROUP 计数均未变；全文 148 行仅第 141-142 行变化）；`plans/architecture-improvement/README.md` 末尾追加 t73 节（引用本报告；未改既有章节与行号引用）；`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out docs/CURRENT.md` 以只读采集刷新 `docs/CURRENT.md`。
- **归档落盘后哈希（本轮实读，SHA-256 / 字节）**：`records.txt` `1299832B3A240A6A5EA1B2B399288EDAB77EBACFEF361B7B781A936BE491DE93` / 119,271 B（148 行，CRLF 148 不变；相对 records.pre.txt numstat 2 2，仅 L141/L142 变化）；`plans/architecture-improvement/README.md` `1F6CBABD70F6F077037605F4892CFDC5A2572BB230D1B1D19B261E923E7F7036` / 274,657 B（975 行，LF；相对 README.pre.md numstat 13 0，原 962 行前缀逐字节未变）；`docs/CURRENT.md` `34E07B8E61656D431828D69A5AC2D46869924D36A19C3DD7B8A14573F5654B0E` / 78,270 B（17 行，collected_at_local 2026-12-26 00:29:39 +08:00，只读快照；bin_image/deployed_copy 均 338,304 B、5FD21463…93B462、match，yghvpa STOPPED，plan_schema_validation PASS records=22）；`.gitignore` 仍为改前 `BB5F6E8093A0F71BDE97180601C52C31E63A5486D753B391D47AE10D26D2967A`（mtime 2026-12-06 00:20:21，本轮未改）；HEAD `6c022807…`、已跟踪 22 项 `M` 的 `git diff --stat HEAD` 与改前快照逐字一致（本轮未改任何已跟踪文件；`plans/` 与 `work/` 整体未跟踪，`docs/CURRENT.md` 位于 `.gitignore` 的 `/docs/` 规则下）；未 commit/push。本报告定稿 SHA-256 / 字节以 `work/m5arch04/phase2-hide/archive/final_manifest.txt` 为准（自指哈希不写入正文）。
- **最终门禁**：见 §6.5（均在写入并刷新 CURRENT 之后执行；日志/退出码在 `work/m5arch04/phase2-hide/archive/final/`）。
- **收口状态**：`validate-plan.ps1` 输出 `PASS records=22`（`ok=9 partial=11 rejected=0 todo=2`）；ARCH-04 仍 `absent | unrun`；`docs_check.ps1`（`YGHV_CHECK_STATS` 指向最新 stats）exit 0；`source_citation_check.ps1` exit 0；未重跑 `run_source_checks.ps1`（沿用 t2/t3 的 exit 0 与 51/235/174）；未 commit/push、未改 `.gitignore`。

### 6.5 本轮最终门禁输出（t5）

| 命令（写入并刷新 CURRENT 之后执行） | 退出码 | 实际输出摘要 | 日志 |
|---|---:|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out docs/CURRENT.md` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；只读采集（git rev-parse/status、只读校验既有 `bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys`、`sc.exe query yghvpa`、只读调用 validate-plan）；`collected_at_local 2026-12-26 00:29:39 +08:00`、`HEAD 6c022807…`/main、`tracked_dirty (22)`、`bin_image size=338304 bytes, mtime=2026-12-25 19:41:09, sha256=5FD21463…93B462`、`deployed_copy … (match with bin)`、`yghvpa STOPPED`、`historical_gate_stats scripts=51 passes=235 selftests=174`、`plan_schema_validation PASS records=22 (exit 0)`；未构建/未写镜像/未刷新 manifest | `archive/final/emit_current.log`、`emit_current.exit.txt` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22`（TOTAL `ok=9 partial=11 rejected=0 todo=2`；ARCH-04 记录第 2 行仍 `absent | unrun`） | `archive/final/validate_plan.log`、`validate_plan.exit.txt` |
| `$env:YGHV_CHECK_STATS='work/m5arch04/phase2-hide/verify/check_stats.txt'`（未设 DEFER/BUILD_IN_PROGRESS）`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（单行 PASS，无 `[SKIP]`/`[DEFER]`） | `archive/final/docs_check.log`、`docs_check.exit.txt` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `124 citation(s) in 5 document(s); 123 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 `2 planted citation defects caught, 4 controls silent`（仅 `[INFO]` 同名多副本提示） | `archive/final/source_citation_check.log`、`source_citation_check.exit.txt` |

补充核对：`records.txt` 对改前备份 `git diff --no-index --numstat` = `2 2`（仅 L141/L142 各 1 增 1 删；全文 148 行，CRLF 行数 148 不变）；`README.md` 对改前备份 numstat = `13 0`（仅末尾追加 13 行；975 行，原 962 行前缀逐字节未变）；`git diff --stat HEAD` 写入前后逐字一致（已跟踪 22 项 `M` 未动，本轮未改任何已跟踪文件）；`docs/CURRENT.md` 为 ignored 只读快照；HEAD 仍 `6c02280`、未 commit/push、`.gitignore` 哈希与 mtime 未变。

## 7. 剩余待办与局限

1. **未构建/未编译验证**：新 TU 与适配器只经源码门禁、离线模型、独立验证与独立复审；未验证 clang-cl `-Werror` 零告警、链接、真实 IRQL/池/并发（hide 引擎 ERESOURCE/IRQL 为既有实现，本试点未改）或注册表 ACL 实机行为。构建与实机验收须另立任务并取得用户明确授权。
2. **实机未验证**：未部署、未加载/卸载驱动、未做 IOCTL/registry 实机读写；部署镜像仍为基线 `5FD21463…`/338,304 字节，不包含本试点源码改动。ARCH-04 保持 `absent | unrun`，不因本离线试点升级为 partial/present 或 device-current。
3. **OBS-A/OBS-B 后续加固（非阻断 low）**：门禁对 service 结构字段类型/宽度断言；对适配器每字段/槽位赋值唯一性与陌生追加赋值拒绝。
4. **模型/门禁性质**：离线模型为手写 Python 行为镜像，源码门禁为去注释文本/结构解析（依赖当前命名与格式），不是编译产物或语义证明；并发与注册表 ACL 未覆盖。
5. **更大的剩余工作**：M5 phase-2 已完成 ETW（t72）与 HIDEPAGE（t73）两个共享服务试点；APC 等其余 typed service 迁移、每通道鉴权/可执行 op 集合定义、registry 生命周期（注销后清理易失请求/回复）、协议版本/能力位等仍未实施；`records.txt` 中 ARCH-05 仍 todo。
6. **工作区卫生**：`work/m5arch04/phase2-hide/**` 与 `plans/**` 在 git 中整体未跟踪；`docs/CURRENT.md` 位于 `.gitignore` 的 `/docs/` 规则下，只作只读快照刷新。未 commit/push、未改 `.gitignore`。

## 8. 边界与回退

- **本轮归档未做**：未构建、未签名、未部署、未启停服务、未加载/卸载驱动、未做设备操作、未刷新 artifact manifest、未重算镜像/映射 hash、未改 `YuanGuardHV/hv/**` 或 `tests/**` 或 `m5/**`、未重跑 `run_source_checks.ps1`、未 commit/push、未改 `.gitignore`。
- **试点源码回退**（供后续构建轮参考）：改前备份在 `work/m5arch04/phase2-hide/backup/`（12 文件 + `manifest.sha256`）；回退时从备份恢复 `control_device.c`/`yghv_regchan.c`/`build.bat`/`run_source_checks.ps1`/`tests/README.md`/`tests/check_stats.txt`/`README.md`/`docs/archive/v0.4.3/QUICKSTART.md`/`m5/README.md`/`m5/command_metadata.json`，删除 5 个新增文件（`yghv_hide_service.h/.c`、`hide_service_model.py`、`test_hide_service_model.py`、`hide_service_source_check.ps1`），runner/文档计数回到 50/234/173、`tests/check_stats.txt` 回到 `47/171/120`，再重跑 validate-plan/docs_check/source_citation_check/emit_current。`yghv_hide.h/.c` 从未改动无需恢复。线上 ABI/数值从未改变，无需客户端回退。
- **归档回退**：删除本报告与 README t73 节，恢复 `records.txt` 第 141-142 行至 `work/m5arch04/phase2-hide/archive/records.pre.txt`、README 至 `README.pre.md`，`docs/CURRENT.md` 可下次由 `emit_current.ps1` 重新生成（或恢复 `CURRENT.pre.md` 仅作对照）。

## 9. 可供 captain 直用的简短中文结论

> ARCH-04 M5 phase-2 HIDEPAGE typed shared service 试点在 t3 独立验证 PASS、t4 独立复审 PASS 后已归档（t73）。新增无状态 service `yghv_hide_service.h/.c`（60/64 行），IOCTL `yghv_ctl_op_hidepage` 与 registry `HIDE_PAGE`/`UNHIDE` 只经 service 转换并保持原投影（HIDE 6q/UNHIDE 3q/STATS 4q/COUNT 1q、info 48/24/32/8、registry 仅 out[0..1]、OK↔CALL_FAILED 等价、按字段名映射 gpa/va/pid/decoy），引擎 `yghv_hide.h/.c` 与鉴权未动；真实 C 源码门禁 51 内存变异 + TEMP 镜像 6/6 变异 + t4 独立 9/9 变异均捕获，unittest 45（42 parity + 3 SourceGateTests）/套件 107 OK，runner exit 0 统计 `scripts=51 passes=235 selftests=174`（tests 检查器 53）。t4 无阻断 findings，仅 2 条非阻断 low 观察（字段类型宽度不校验；锚点后追加赋值逃逸）列后续加固。`records.txt` ARCH-04 仅追加 archive 说明，状态仍 `absent | unrun`，`validate-plan` PASS `records=22`（`ok=9 partial=11 rejected=0 todo=2`）；README 追加 t73 节；`docs/CURRENT.md` 已用 `emit_current.ps1 -Out docs/CURRENT.md` 刷新，最终 validate-plan/docs_check（最新 stats）/source_citation_check 均 exit 0。基线镜像仍为 `5FD21463…`/338,304 字节（t5 归档只刷新只读快照，未构建/未部署/未重算镜像或映射 hash，预期不变）。未 commit/push、未改 `.gitignore`。剩余：另行授权后进行构建/实机验收，OBS-A/OBS-B 门禁加固，APC 等其余服务与每通道鉴权/生命周期、协议版本等 M5 其余项。

（报告结束）
