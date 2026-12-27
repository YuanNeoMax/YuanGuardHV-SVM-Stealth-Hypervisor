# ARCH-04 M5 phase-2 — APC typed shared service 试点汇总归档（t5）

- 任务：t5 / integration（汇总归档，attempt `6bdfb312-c8d6-4c98-81b3-429be1f4c0af`，成员 `integrator`）
- 日期：2026-12-26（Asia/Hong_Kong）
- 阶段：ARCH-04 M5 phase-2——APC typed shared service 试点（t74；在 t4 独立复审 verdict=pass 后归档）
- 状态：**源码/离线试点已完成并经 t4 独立复审 PASS 后归档；ARCH-04 仍 `absent | unrun`（未构建、未实机），计划计数不变 `ok=9 partial=11 rejected=0 todo=2`。**
- 上游输入：设计 `reports/ARCH-04-M5-phase2-APC-typed-service-design.md`（513 行，59,503 B，SHA-256 `498ABD29…922A8`）；实现 `reports/ARCH-04-M5-phase2-APC-typed-service-impl.md`（131 行，26,552 B，SHA-256 `2B61F4C9…AE0D`）；独立复跑证据 `work/m5arch04/phase2-apc/verify/`；t4 独立复审（reviewer，attempt `7753b9ff-1d55-4ee6-88b4-adb11f7d6bac`）verdict=**pass**，5 项验收全部 passed，无 findings。
- 口径说明：本报告只归档已落盘的源码/离线/门禁证据；本轮归档**未改任何源码、未重跑耗时 runner、未构建/未部署/未重算镜像或映射 hash**。`run_source_checks.ps1` 的统计复用 t3 独立复跑写入 `work/m5arch04/phase2-apc/verify/check_stats.txt` 的最新 stats。

## 1. 结论摘要

1. **试点已落地（源码 + 离线）**：APC 引擎仍是唯一实现与状态所有者（`yghv_apc.h`/`yghv_apc.c` 未改，SHA-256 与改前备份一致）；新增无状态 typed facade `yghv_apc_service.h`（59 行）/`yghv_apc_service.c`（63 行）；IOCTL `yghv_ctl_op_apc` 的 RUN/STATS 与 registry `YGHV_RC_APC_RUN` 只做 wire ↔ typed 转换与各自原有投影，不再直接调用 `yghv_apc_run`/`yghv_apc_run_simple`/`yghv_apc_stats`。
2. **三档 typed op 区分两通道不同语义**：`YGHV_APC_SVC_OP_RUN_FULL=0`（IOCTL RUN，全宽 pid/rip，返回完整 reason/tid/rip_after/threads_seen/gui_threads/frozen_skipped 六字段）、`RUN_SIMPLE=1`（registry APC_RUN，`pid32` 低 32 位 + 全宽 rip，返回 simple ok/tid/why）、`STATS=2`（IOCTL STATS 四计数）；`YGHV_APC_SVC_BAD_REQ=((int)-1)`。service 无 static/global、无分配、无锁、无鉴权、无 IRQL 门、无日志；NULL rsp/req、未知 op 返回 BAD_REQ 且不调引擎。
3. **行为/ABI/错误码/响应布局/鉴权不变量保持**：IOCTL RUN 8 qword（o[0]=reason,o[1]=tid_chosen,o[2]=rip_after,o[3]=threads_seen,o[4]=gui_threads,o[5]=frozen_skipped,o[6]=o[7]=0，info 64）、STATS 4 qword（attempts/ok/no_gui/frame_fail，info 32）、`in_len>=24` 先于 `out_len>=64`、已知 op（含引擎拒绝 reason 1..10）`STATUS_SUCCESS`、default `STATUS_INVALID_PARAMETER` 均保持；适配器对 `BAD_REQ`/负 rc fail-closed（IOCTL `STATUS_INVALID_PARAMETER`/info 0/不写 o[]）。registry `pid32=(uint32_t)req->arg0` 低 32 位截断无预检、`rip=req->arg1` 全宽、`arg2/arg3` 忽略；`out[0]=simple 1/0`、`out[1]=tid`、`out[2]=why`、`out[3..5]` 保持 0，`rsp->reason=(srsp.reason!=0)?OK:CALL_FAILED`、dispatcher `STATUS_SUCCESS`、不增 `g_rc_rejects`。鉴权仍由 IOCTL dispatch 的 `yghv_control_ioctl_authorized` 与 registry 键 ACL/回调形状负责，service 不做鉴权。
4. **真实 C 源码级门禁 + 负向捕获**：`python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source` 读取真实 service/引擎/两适配器/头文件/`build.bat`，去注释按内容锚点断言并用 134 条内存变异做负自测；t2 在 TEMP 隔离镜像对 8 个真实文件变异做负控，**8/8 被捕获**（exit 1），基线/恢复后基线 exit 0；t4 在独立 TEMP 镜像复验 6 个关键变异全部 exit 1。
5. **新门禁接入标准 runner 并计入 stats**：`YuanGuardHV/tests/apc_service_source_check.ps1`（56 行）以普通脚本接入 `run_source_checks.ps1`（579 行）`$scripts` 末尾；真实统计由 HIDEPAGE 后的 `51/235/174` 增至 **`scripts=52 passes=236 selftests=175`**（tests 检查器 54 = 52 计入 + 2 docs 只判门）；根 `README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md`、`m5/README.md`、`tests/check_stats.txt` 已同步。
6. **未构建/未部署/未重算镜像 hash**：试点与归档全程未运行 `build.bat`/clang/签名/部署/驱动加载卸载/设备或 registry 实机操作，未运行 `verify_artifact.ps1`，未刷新 artifact manifest，未重算镜像/映射 hash；部署镜像仍为基线 `5FD21463…`/338,304 字节，**预期不变**。

## 2. 基线与对照结论

| 项 | 基线值 | 来源 |
|---|---|---|
| 部署镜像（计划记录，t70 `BUILD_ID=20261225_193714`） | SHA-256 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` / **338,304 字节** | `plans/architecture-improvement/README.md` t70 记录 |
| `bin/yuanguard_hv.sys` / `C:\yghv_pa.sys` | t4 复述：两者 338,304 B、mtime `2026-12-25 19:41:09`、SHA-256 `5FD21463…93B462`（match）；t5 归档 `emit_current.ps1 -Out docs/CURRENT.md` 只读采集复核（见 §6.4） | t4 复审、`docs/CURRENT.md` |
| 服务/启动 | `yghvpa` STOPPED（只读 `sc.exe query`，未启停/加载） | `emit_current.ps1` 只读采集 |
| HEAD / branch | `6c022807e06370382afa469e0258fab1cf0e67f6` / `main` | 归档只读采集（未 commit/push） |
| 构建配置 | `206+coexist+gnpt` | `records.txt`；`build.bat` 仅在 `HV_MODULES` 行 204 加入 `features/yghv_apc_service`，默认配置未改（**未执行**） |
| 计划计数 | `TOTAL ids=22 ok=9 partial=11 rejected=0 todo=2` | `validate-plan.ps1` → `PASS records=22` |
| 源级检查计数（试点前，HIDEPAGE 归档后） | `scripts=51 passes=235 selftests=174` | `ARCH-04-M5-phase2-HIDEPAGE-typed-service-summary.md` |
| 源级检查计数（试点后） | **`scripts=52 passes=236 selftests=175`** | `work/m5arch04/phase2-apc/src_stats.txt`、`work/m5arch04/phase2-apc/verify/check_stats.txt`、`YuanGuardHV/tests/check_stats.txt` 三处逐字节一致（35 B，SHA-256 `772987EEABBAF5133282BF1E895CF4C7E754B10A69115BD5311F066A0EDC1809`）；本轮未重跑 runner |

**对照结论**：本试点改动了运行时 C 源（新增 service TU + 两适配器迁移）、`build.bat` 源清单、metadata 行号锚点与门禁/文档计数，但**未构建/未签名/未部署/未加载驱动/未做设备 IOCTL 或 registry 实机读写，未重算镜像或映射 hash**，部署镜像与字节数**预期不变**。t4 复核时 `bin/yuanguard_hv.sys` 与 `C:\yghv_pa.sys` 仍为 338,304 B、mtime `2026-12-25 19:41:09`、SHA-256 `5FD21463…93B462` 且互相 match；归档时 `emit_current.ps1` 的只读 `Get-FileHash` 采样得到同一结果（§6.4）。`emit_current.ps1` 只读取既有镜像并调用只读 `validate-plan`/`git`/`sc.exe query`，不运行构建器、不写镜像、不刷新 manifest，也不产生新的构建产物哈希。

## 3. 任务链

| 任务 | 角色 | 结果 | 产物 |
|---|---|---|---|
| t1 | 规格（spec） | requirements pass：实读 `yghv_apc.h/.c` 全部 API、reason 0..10、state 六字段、IRQL/锁/引用；逐项记录 IOCTL RUN 8q/STATS 4q 与 registry APC_RUN 3q 差异；给出三档 op、BAD_REQ=-1、无状态 service 契约、24 条不变量、源码门禁+负变异策略与回退点 | `reports/ARCH-04-M5-phase2-APC-typed-service-design.md`（513 行，59,503 B，SHA-256 `498ABD29185B7E575834097D0F15C3356728642727F5E5856B7535C8718922A8`） |
| t2 | 实现（impl） | 新增 service 头/实现、离线 parity 模型/unittest、真实 C 源码级门禁并迁移两适配器、接入 runner、同步 metadata 锚点与文档计数 | `yghv_apc_service.h/.c`、`m5/apc_service_model.py`、`m5/test_apc_service_model.py`、`YuanGuardHV/tests/apc_service_source_check.ps1`、`reports/ARCH-04-M5-phase2-APC-typed-service-impl.md`（131 行，26,552 B，`2B61F4C9…AE0D`）、备份 `work/m5arch04/phase2-apc/backup/` |
| t3 | 独立复跑（verifier，attempt `e3b4ecb7-1463-49ed-9511-24a29f15aaaa`） | **completed，结论：验收通过（PASS）**（报告 mtime 2026-12-26 01:41:42；t5 于 01:41:05 初查时其状态仍为 in_progress、报告尚未落盘，随后落盘并由 t5 于 01:45 实读；t5 未接管该任务、未重跑 runner）：所有关键门禁独立复跑 exit 0——APC 门禁/wrapper/--check-source、unittest 42 与 149 OK、validate-plan/docs_check/source_citation_check/emit_current exit 0；`run_source_checks.ps1` 首次因调用方 PSModulePath 污染使 `script_call_check.ps1` 找不到 `Get-FileHash` 等 cmdlet 而 exit 1（`passes=235`），干净 5.1 环境两次独立完整复跑均 exit 0（C2/C3，各 491 行、`[PASS]` 256 / `[FAIL]` 0 / `[RUN]` 53）、`scripts=52 passes=236 selftests=175`、`ALL SOURCE CHECKS PASS`，最终 stats 写入 `verify/check_stats.txt` | `work/m5arch04/phase2-apc/verify/**`；`reports/ARCH-04-M5-phase2-APC-typed-service-verify.md`（139 行，20,227 B，SHA-256 `0913D0C8BBA49209288C1727D43A45B6E054696E7CF69C4E9FE4324B5C9E1807`） |
| t4 | 独立复审（reviewer，attempt `7753b9ff-1d55-4ee6-88b4-adb11f7d6bac`） | **verdict=pass**，5 项验收全部 passed，无 findings；逐行核对两适配器与备份 diff/哈希，确认 service 无状态与 fail-closed，核验真实门禁与 134 变异自测，独立 TEMP 镜像复验 6 个关键变异全部 exit 1，独立重跑 runner（TEMP stats）exit 0，ETW/HIDEPAGE 门禁与哈希未破坏；未写工作区源码 | t4 output（`agent_teams` t4，completed，verdict=pass） |
| t5 | 归档（integrator，本任务） | 写本 summary；`records.txt` ARCH-04 追加 archive 说明（不改计数）；README 追加 t74 节；`emit_current.ps1 -Out docs/CURRENT.md` 刷新只读快照；最终重跑 validate-plan/docs_check（最新 verify stats）/source_citation_check | 本报告、`schema/records.txt` L141-142、`plans/architecture-improvement/README.md` t74 节、`docs/CURRENT.md`、`work/m5arch04/phase2-apc/archive/**` |

## 4. 改动清单（试点源码与离线产物；行数按字节 LF 计、SHA-256 为 t5 实读）

### 4.1 新增

| 文件 | 行数 | SHA-256 | 作用 |
|---|---:|---|---|
| `YuanGuardHV/hv/common/yghv_apc_service.h` | 59 | `0E73F9E7FD9B2456CAE2CB8A7E715EA63765611F65BC3925F39956C9EB3F1F2A` | typed 内部请求/响应（REQ 32B：`op,reserved,pid32,reserved1,pid,rip`；RSP 88B：`reason,reserved0,why,tid_chosen,rip_after,threads_seen,gui_threads,frozen_skipped,attempts,ok,no_gui,frame_fail`）、`YGHV_APC_SVC_OP_RUN_FULL/RUN_SIMPLE/STATS=0/1/2`、`YGHV_APC_SVC_BAD_REQ((int)-1)`、`yghv_apc_svc_exec` 原型；只 include `<stdint.h>`，非线格式、不含引擎状态。 |
| `YuanGuardHV/hv/features/yghv_apc_service.c` | 63 | `A4CF7E46F8858026CE2AACA1761FA33B44B9F8B0182C3789B74E26C339185B8C` | 薄无状态 facade：`rsp==NULL→BAD_REQ`、先 `RtlZeroMemory(rsp)`、`req==NULL→BAD_REQ`；if/else 链（不用 switch/case，避免被 `op_table_check.ps1` 误判为 wire op）分派：FULL 调 `yghv_apc_run(pid,rip,&st)` 投影六字段+reason 返回 rc；SIMPLE 调 `yghv_apc_run_simple((ULONG)pid32,rip,&tid,&why)` 填 ok/tid/why 返回 ok；STATS 调 `yghv_apc_stats(&att,&okn,&nog,&ff)` 填四计数返回 0；其余返回 BAD_REQ，rsp 全零，不调引擎。无 static/global、无分配、无锁、无鉴权、无 IRQL、无日志。 |
| `plans/architecture-improvement/m5/apc_service_model.py` | 487 | `6B3DC3CE029597E8AAE4B74942751751AD7BF4A2B97B6CF714B5EF99F10257F1` | 手写离线 parity 模型：镜像 APC 引擎（reason 0..10 全矩阵、候选收集/引用/GUI/冻结跳过、owner/frame、suspend/写回读/resume、四计数）、typed service、旧/新 IOCTL/registry 适配器与故障注入 fake service（非编译执行证据）。 |
| `plans/architecture-improvement/m5/test_apc_service_model.py` | 2222 | `E7DDCD3E1A2F91FA1EC733D6D058F3B406F59A0D900A64F1CD0858A454F95614` | 42 条 unittest（16 ServiceContractTests + 12 IoctlParityTests + 10 RegistryParityTests + 4 CrossChannelParityTests + 3 SourceGateTests）；`--check-source` 真实 C 源码门禁 + 134 条内存变异负自测。 |
| `YuanGuardHV/tests/apc_service_source_check.ps1` | 56 | `BC35A782576E1C9914501423549CF020EDA81B4CCB7D089E511A1CA39CD835B2` | 源码级门禁包装（只读、不构建）：调用 `test_apc_service_model.py --check-source`，成功打印含 `negative self-test mutations hold` 的一行 `[PASS]`；由 `run_source_checks.ps1` 正常计入 passes/selftests。 |

### 4.2 修改（t2 试点；括号内为相对改前的行数/字节变化）

| 文件 | 行数 | SHA-256 | 改动 |
|---|---:|---|---|
| `YuanGuardHV/hv/control/control_device.c` | 6078（6058→，+20） | `08BF5FA7A6137D73871AE240E25EF966C30E770D93D44541EB2DF77CFE429F10` | include 改为 `common/yghv_apc_service.h`；`yghv_ctl_op_apc`（5341-5404）RUN/STATS 两 arm 改为经 `yghv_apc_svc_exec`：RUN→`RUN_FULL`（`sreq.pid=(uint64_t)in.a`、`sreq.rip=(uint64_t)in.b`）投影 8 qword（o[6]=o[7]=0）/info 64；STATS→`STATS` 投影四计数/info 32；两 arm 均 `rc == BAD_REQ || rc < 0 → STATUS_INVALID_PARAMETER` 且不写 o[]、info 0；长度门/copy-in/switch/default 不变。 |
| `YuanGuardHV/hv/features/yghv_regchan.c` | 432（418→，+14） | `C6A3577D4F67F05D5AE1787F89E7456B42F3DBA766E0FF41369A119038C381AE` | include 改为 `common/yghv_apc_service.h`；`YGHV_RC_APC_RUN`（197-220）改为 `RUN_SIMPLE`：`sreq.pid32=(uint32_t)req->arg0`、`sreq.rip=req->arg1`，忽略 arg2/arg3；先守卫 BAD_REQ/负 rc（`rsp->reason=CALL_FAILED`、不写 out、不增 rejects、返 `STATUS_SUCCESS`），正常只投影 `out[0]=(uint64_t)(uint32_t)srsp.reason`（simple 1/0）、`out[1]=tid_chosen`、`out[2]=why`，`rsp->reason=(srsp.reason!=0)?OK:CALL_FAILED`；其它 case/default/回调未动。 |
| `YuanGuardHV/build.bat` | 317（+1−1） | `8B91451BA0D97277EC8C2CD91EDE3A2CBADE33FAF64B5F60C721824CD0A7250E` | 仅 `HV_MODULES`（行 204）在 `features/yghv_apc` 后加入 `features/yghv_apc_service`；默认配置未动（未执行）。 |
| `plans/architecture-improvement/m5/command_metadata.json` | 3718 | `7A0F395688780959694FD7369A64C324646064DA076AD4B86BCB313286A10FF3` | 仅同步行号锚点（`*_line` 与 `evidence` 的 `file:line`）；`verify_metadata_sync.py`：`value diffs: 85 non-anchor diffs: 0`，op 数值/kind/mutability/context/auth 均未变。APC family：handler_line 5341、dispatch_line 5767、RUN branch 5354、STATS branch 5381、default 5397；registry APC_RUN 197。 |
| `YuanGuardHV/tests/run_source_checks.ps1` | 579（573→，+6） | `8EAA10E069EFD7864F4E8E9F98117A0DA9DA9F33062E248BA5560FE320707CD3` | `$scripts` 末尾在 `hide_service_source_check.ps1` 之后加入 `apc_service_source_check.ps1`（无排除，计入 passes/selftests）。 |
| `YuanGuardHV/tests/README.md` | 258（257→） | `D4F8009C3F9AD3B5020D352F0249E6A6888E31FD6B01FCA33FC802436F33BCE9` | 新增 `apc_service_source_check.ps1` 表行；底部统计改为 `scripts=52 passes=236 selftests=175`。 |
| `YuanGuardHV/tests/check_stats.txt` | 1 行（无尾换行） | `772987EEABBAF5133282BF1E895CF4C7E754B10A69115BD5311F066A0EDC1809` | 由 `51/235/174` 更新为 `scripts=52 passes=236 selftests=175`，与 runner 实写 stats 逐字节一致。 |
| `README.md`（仓库根） | 584 | `63E2D4AA52CF3C58D51876160E33D79BEA534B1A612737D1BAFE1DFB67E087C7` | 静态检查行、运行步骤、构建期检查器、测试说明、仓库树同步为 54 个检查器 / 52 个计入 PASS / 236 PASS / 175 自检。 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182 | `7F02AE97338D9C8382FAEF476C7F758FC6844F6FCC00F09E7522398A21E8306A` | 静态检查行同步为 52 个源级脚本 / 236 PASS / 175 自检。 |
| `plans/architecture-improvement/m5/README.md` | 54（49→） | `4346557D0BA13C09635E7D0F9987772964118E6A881EB7C996B9ABA0869EB1F2` | 增 `apc_service_model.py`、`test_apc_service_model.py` 行与运行命令；计数说明追加 APC 门禁、134 变异、52/236/175 与 tests 54 个检查器。 |

### 4.3 未改（t5 实读哈希，与改前备份一致）

- `YuanGuardHV/hv/common/yghv_apc.h`：88 行 / 4,193 B / `632A963DCD223CA8705AA0B2982E8D30E9617D66A9289D4AC8118594CD8F1495`；`YuanGuardHV/hv/features/yghv_apc.c`：415 行 / 15,220 B / `13D3FDA020D07D41366BE9163D3C8F17DFED92DCFA380343F14359F35A696253`。两者与 `work/m5arch04/phase2-apc/backup/manifest.sha256` 中改前哈希逐一相等；引擎仍是线程/进程选择、引用、TrapFrame、suspend/resume、reason 0..10 与四计数的唯一所有者。
- `YuanGuardHV/hv/common/control_ioctl.h` 未改（t2/t4 复核）；ETW/HIDEPAGE 的实现、模型、测试、wrapper 与门禁未动（t4 以既有归档/快照哈希逐一核对并直接重跑两门禁 exit 0）。
- 备份：`work/m5arch04/phase2-apc/backup/` 含 12 个改前文件（`yghv_apc.h`、`yghv_apc.c`、`control_device.c`、`yghv_regchan.c`、`build.bat`、`run_source_checks.ps1`、`tests/README.md`、`tests/check_stats.txt`、根 `README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`m5/README.md`、`m5/command_metadata.json`）+ `manifest.sha256`；t4 复核 12 项全部校验通过。
- 备份记录的是改前（HIDEPAGE 试点后）状态哈希，例如 `control_device.c` 改前 `C9126750…2781`、`yghv_regchan.c` 改前 `B070D3FE…F5E7`、`build.bat` 改前 `1719B8E2…0379`、`run_source_checks.ps1` 改前 `D110B74D…8163`、`tests/check_stats.txt` 改前 `83095399…2430`；diff 与 t2 报告一致（t4 逐行复核）。

## 5. 不变量、门禁与负向捕获

### 5.1 真实 C 源码门禁（`test_apc_service_model.py --check-source`，134 条内存变异）

- **service.h**：REQ/RSP 字段类型与顺序、SVC_OP 0/1/2、BAD_REQ 精确 `((int)-1)`、唯一原型含 const、只 include `<stdint.h>`、无 wire token。
- **service.c**：include 集恰为 ntifs/stdint/service.h/apc.h；无 static/switch/case/goto/while/for/__try/分配/锁/Interlocked/IRQL API/鉴权/DbgPrint/Zw/Io/IRP/通道 token；入口顺序 NULL rsp→零化→NULL req；不读 reserved；三 op 链顺序固定；FULL/SIMPLE/STATS 各自调用序列、rsp 字段集合、引擎 API 恰一次、SIMPLE 不读全宽 pid、STATS 不读 pid/rip；返回列表末尾恰为 `return rc; return ok; return YGHV_APC_OK; return YGHV_APC_SVC_BAD_REQ;`。
- **IOCTL**：不 include `yghv_apc.h`、无 `yghv_apc_*` 直接调用（仅 `yghv_apc_svc_exec`）、无 `yghv_apc_state_t`、`yghv_control_ioctl_authorized` 仍在；门序/switch/default/`r->info=info; return status;`；status 形状 1×SUCCESS+3×INVALID；info 列表 `[0, 8*, 4*]`；RUN 字段映射 `sreq.op=RUN_FULL,pid=in.a,rip=in.b`、o[0..7] 精确映射与 info 64；STATS 四计数与 info 32；守卫先于任何 o[] 写；两 arm 各恰一次 service 调用；default 不调 service、不写输出/info。
- **registry**：不 include `yghv_apc.h`、无直接引擎调用、无 `yghv_apc_state_t`；`yghv_apc_svc_exec` 恰一次；dispatcher case 列表固定 6 个（禁新增 cmd）；APC arm 字段映射恰为 `op=RUN_SIMPLE,pid32=(uint32_t)req->arg0,rip=req->arg1`、out 写恰为 `[(0,(uint64_t)(uint32_t)srsp.reason),(1,srsp.tid_chosen),(2,srsp.why)]`、`rsp->reason` 两次写（守卫 CALL_FAILED、三元式重读 srsp.reason）、`if (` 恰 1 处（无高位预检）、arg0/arg1 各读一次、守卫先于 out 写与映射、两出口均 STATUS_SUCCESS、无 BAD_OP/rejects/Interlocked/arg2/arg3/FULL/STATS/state 字段；default 仍 BAD_OP+rejects+INVALID_PARAMETER。
- **引擎未改**：`yghv_apc.h`/`yghv_apc.c` SHA-256 与基线逐一比对；断言 reason 0..10 枚举、state 六字段顺序、三原型，以及 `yghv_apc_collect` 引用/GUI 计数、`yghv_apc_frame` 校验、`yghv_apc_run` 闸门与计数点（attempts×1/ok×1/no_gui×1/frame_fail×2）、deref 循环、`yghv_apc_run_simple`/`yghv_apc_stats` 形状。
- **wire/build**：APC op 0/1、IOCTL 0x83E 控制码、3REQ 布局、REGCHAN enum/magic/REQ/RSP；`HV_MODULES` 含 apc/apc_service 各恰一次且 service 在引擎之后。
- **负自测**：`SOURCE_MUTATIONS` 共 134 条，对真实源码文本做内存变异并断言门禁返回非空 findings；锚点缺失亦判 FAIL。覆盖 service 投影交换/丢字段/布尔化/用错 pid/why 与 reason 混写/STATS 交换/去零化/static/switch/分配/锁/IRQL/鉴权/日志/reserved 校验（34）；IOCTL o 槽位交换/丢弃/重排/o[0] 布尔化/info 漂移 8→7、8→6、4→3、4→8/STATS 计数交换/op 错映/pid32 误用/rip 取错/位置对拷/守卫弱化、丢负 rc、删除或后移/直调引擎/STATS 直调/STATS 守卫弱化、删除/default 改 SUCCESS/长度门弱化/sreq 未清零/include 回退（36）；registry out 槽位交换/错位/多暴露/映射反转、条件反转、读 why、降级 BAD_OP/守卫删除、弱化、改 rc==-1、映射错误、搬移/直调引擎/include 回退/pid 全宽、去 cast、高位预检/位置对拷/rip 取 arg2/读 arg3/未清零/返回 INVALID/新增 case/default 改 CALL_FAILED/返回 SUCCESS（33）；引擎头与源闸门/引用/deref/suspend/回读/resume/计数点/写目标（17）；wire 常量/IOCTL 码/3REQ 重排/magic/BAD_REQ/服务头字段与类型/原型/build token 缺失、重复、乱序（14）。

### 5.2 TEMP 隔离镜像负控（t2 impl，工作区源码未被变异）

`work/m5arch04/phase2-apc/mutation_probe.py` 把真实 C/头/build/门禁/Python 复制到系统 TEMP 镜像，逐个改镜像内真实文件后运行镜像内 `apc_service_source_check.ps1` 并恢复；结果在 `negctl/mutation_probe_results.json`、`negctl_probe.log`，probe exit 0，**baseline 0、final_baseline 0、8/8 caught**：

| 镜像内变异 | 门禁退出码 | 首条 finding |
|---|---:|---|
| M1 `control_device.c` RUN `o[1]`/`o[2]` 交换 | 1 | `[FAIL] IOCTL RUN projection: missing or out of order: o[1] = srsp.tid_chosen;` |
| M2 `control_device.c` RUN `info = 8*` → `7*` | 1 | `[FAIL] IOCTL: info length constants drifted: ['0', '7 * sizeof(UINT64)', '4 * sizeof(UINT64)']` |
| M3 `yghv_regchan.c` `out[0]`/`out[2]` 交换 | 1 | `[FAIL] registry APC_RUN arm: missing or out of order: rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;` |
| M4 `yghv_regchan.c` OK↔CALL_FAILED 反转 | 1 | `[FAIL] registry APC_RUN arm: missing or out of order: ... ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;` |
| M5 `yghv_regchan.c` pid32/rip 按位置对拷 | 1 | `[FAIL] registry APC_RUN arm: missing or out of order: sreq.pid32 = (uint32_t)req->arg0;` |
| M6 `yghv_regchan.c` 直调 `yghv_apc_run_simple` | 1 | `[FAIL] yghv_regchan.c: direct APC engine call(s) found: ['yghv_apc_run_simple']` |
| M7 `control_device.c` 直调 `yghv_apc_run` | 1 | `[FAIL] control_device.c: direct APC engine call(s) found: ['yghv_apc_run']` |
| M8 `yghv_apc_service.c` FULL `tid_chosen`/`rip_after` 交换 | 1 | `[FAIL] service.c RUN_FULL: missing or out of order: rsp->tid_chosen = st.tid_chosen;` |

t4 在独立 TEMP 镜像另做 6 个关键变异全部 exit 1 被捕获：RUN `o[4]`/`o[5]` 交换、RUN info 8→7、registry `out[1]`/`out[2]` 交换、registry `out[0]` 改用 why、`yghv_apc.c` 追加换行、APC STATS info 4→3（唯一锚点探针）；基线与恢复后基线 exit 0，工作区前后哈希不变、镜像已清除（reviewer 侧报告，详见 t4 output）。

### 5.3 不变量与 t4 复核结论

- **行为保持**：t4 逐行核对 `yghv_apc_service.c/.h`、`control_device.c:5341-5404`、`yghv_regchan.c:197-220` 与备份 diff：FULL/SIMPLE/STATS 语义与旧路径一致；IOCTL RUN 8q/info 64、STATS 4q/info 32、已知 op `STATUS_SUCCESS`、引擎拒绝 reason 1..10 不被布尔化；registry pid 低 32 位截断、out[0]=simple 1/0、out[1]=tid、out[2]=why、OK/CALL_FAILED 映射不变；鉴权/回调上下文未改；dispatch 级 `yghv_control_ioctl_authorized`（owner/SeDebug/CR3）仍在。
- **service 边界**：只含栈上局部变量、一次 `RtlZeroMemory(rsp)`、if/else 三分支和对应引擎调用；无 static/global/分配/锁/IRQL/鉴权/日志；NULL rsp/req、未知 op 返回 `BAD_REQ=-1` 且零引擎调用；适配器对 BAD_REQ/负 rc fail-closed；无隐藏副作用或权限扩大。
- **性质说明**：离线 parity 模型为手写 Python 行为镜像（39 条 parity 测试对照 reason 全矩阵、pid 截断、RIP 边界、缓冲门/未知 op、fake service 负 rc、跨通道共享计数等），源码门禁为去注释文本/结构解析（依赖当前命名与格式），二者不是编译产物或语义证明；真实 IRQL/池/并发与 registry ACL 未覆盖。

## 6. 门禁与验证证据

### 6.1 t2 实现自测（`work/m5arch04/phase2-apc/logs/**` 与 `src_stats.txt`、`negctl/**`）

| 命令 | 退出码 | 输出摘要 |
|---|---:|---|
| `python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source` | 0 | `[PASS] APC typed service source gate: real C service/adapters projection, info, reason, mapping, fail-closed, engine unchanged and 134 mutations all hold` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/apc_service_source_check.ps1` | 0 | `[PASS] APC service source gate: real C projections/info/reason/mapping/fail-closed/pid-truncation/engine-unchanged and negative self-test mutations hold` |
| `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p test_apc_service_model.py` | 0 | `Ran 42 tests in 61.163s` / `OK`（39 parity + 3 SourceGateTests） |
| `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` | 0 | `Ran 149 tests in 66.244s` / `OK`（42 APC + 45 HIDEPAGE + 26 ETW + 36 metadata） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-apc/src_stats.txt` | 0 | `[RUN] apc_service_source_check.ps1` → PASS；`check stats: scripts=52 passes=236 selftests=175`；docs 二遍 PASS；`ALL SOURCE CHECKS PASS`（日志 491 行，`[PASS]` 256 行含 2 docs，`[FAIL]` 0）；`src_stats.txt`=`scripts=52 passes=236 selftests=175` |
| `command_metadata_model.py --check`；`arch04_metadata_check.ps1` | 0 / 0 | `63 IOCTL families, 221 op records, 6 registry commands` 全部 PASS；`[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)` |
| `sync_metadata_anchors.py --write`；`verify_metadata_sync.py` | 0 / 0 | `value diffs: 85 non-anchor diffs: 0`；`text lines changed: 85 of 3718`；`other keys changed: none` |
| `validate-plan.ps1` / `docs_check.ps1`（`YGHV_CHECK_STATS=work/.../src_stats.txt` 及 `YuanGuardHV/tests/check_stats.txt`）/ `source_citation_check.ps1` | 0 / 0 / 0 | `PASS records=22`；`[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；`[PASS] citations: every source citation points at a real, non-blank line` + 自检 PASS |
| `emit_current.ps1 -Out work/m5arch04/phase2-apc/CURRENT.md` | 0 | 只读采集，仅写 work，未覆盖 `docs/CURRENT.md` |
| `python -B -X utf8 work/m5arch04/phase2-apc/mutation_probe.py` | 0 | 基线 0 → M1..M8 全部 exit 1 被捕获 → 末次基线 0；`ALL_CAUGHT=True` |

计数说明（t2）：接入新门禁后按前置增量预期 `selftests` 为 174，但真实 runner 输出 `selftests=175`（新门禁的 `[PASS]` 行文本含 `self-test`，按 runner 规则计入自检行）；已按真实输出统一文档与 `tests/check_stats.txt` 为 `scripts=52 passes=236 selftests=175`。

### 6.2 t3 独立复跑证据（`work/m5arch04/phase2-apc/verify/**`；t5 只读引用，未重跑、未修改）

- **退出码**（`verify/*.exit.txt`，t5 实读）：`apc_service_source_check`=0、`check_source_direct`=0、`unittest_apc`=0、`unittest_m5_full`=0、`run_source_checks.cleanenv`=0、`control_run_source_checks_cleanenv`=0、`control_script_call_check_cleanenv`=0、`validate_plan`=0、`docs_check`=0、`source_citation_check`=0、`emit_current`=0；`run_source_checks`（首次）=1。
- **首次 runner 环境性 FAIL 与 clean-env 复跑 PASS**：首次 `run_source_checks.log`（506 行，PASS 254 / FAIL 13）的 FAIL 全部集中在 `script_call_check.ps1`——`Get-FileHash`/`Get-AuthenticodeSignature` 在 `verify_artifact.ps1`、`docs_check_selftest.ps1`、`emit_current.ps1`、`yghv_ctl.ps1`、`yghv_evidence.ps1`、`yghv_probe9640.ps1`、`docs_check.ps1` 中被判为未定义 cmdlet，导致 `passes=235`、exit 1；根因是调用方 PowerShell 7 的 `PSModulePath` 污染 Windows PowerShell 5.1 子进程。清空/重置 `PSModulePath` 后：`script_call_check.ps1` 独立复跑 `[PASS] script calls: every command called in tests/ and tools/ is defined or built in`（exit 0）；`run_source_checks.cleanenv.log` 491 行、`[RUN]` 53、`[PASS]` 256、`[FAIL]` 0，`[RUN] apc_service_source_check.ps1` → `[PASS] APC service source gate: ... negative self-test mutations hold`，`check stats: scripts=52 passes=236 selftests=175`（写入 `work/m5arch04/phase2-apc/verify/check_stats.txt`），docs 二遍 PASS，`ALL SOURCE CHECKS PASS`，exit 0。对照残留文件 `check_stats.first_run_envpolluted.txt`（`passes=235`）与 `diag_script_call_env.txt` 记录了该环境性差异。
- **其他实际输出**：APC 直接门禁 `--check-source` 日志 `[PASS] APC typed service source gate: ... 134 mutations all hold`；unittest `verify/unittest_apc.log` `Ran 42 tests in 58.770s` / `OK`，`verify/unittest_m5_full.log` `Ran 149 tests in 69.031s` / `OK`；`verify/validate_plan.log` `PASS records=22`；`verify/docs_check.log` `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；`verify/source_citation_check.log` 以 `[PASS] citations: every source citation points at a real, non-blank line` 与自检 `2 planted citation defects caught, 4 controls silent` 收尾；`verify/emit_current.log` 只读采集（写入 `verify/CURRENT.md`，`bin_image`/`deployed_copy` 338,304 B、`5FD21463…93B462`、`yghvpa STOPPED`、`PASS records=22 (exit 0)`，`historical_gate_stats scripts=52 passes=236 selftests=175`）。`verify/post_state.txt` 记录归档前工作区文件哈希/行数，其中 `records.txt` 仍为改前 `1299832B…DE93` / 148 行。
- **状态说明（已落盘）**：t5 于 01:41:05 初查时 t3 在共享任务表中仍为 in_progress、其报告尚未落盘，故本 summary 初稿仅引用 `verify/` 已落盘证据；随后 `reports/ARCH-04-M5-phase2-APC-typed-service-verify.md` 落盘（mtime 2026-12-26 01:41:42，139 行，20,227 B，SHA-256 `0913D0C8BBA49209288C1727D43A45B6E054696E7CF69C4E9FE4324B5C9E1807`），t3 任务表状态为 completed，报告结论「**验收通过（PASS）**」，并载明 §3 环境性 FAIL 的根因取证与干净环境两次独立完整复跑（C2/C3）结果、stats 与文档一致性（`verify/check_stats.txt`=`scripts=52 passes=236 selftests=175`，35 B，`772987EE…1809`）及四项验收全部「通过」。t5 实读其首部与结论/验收表后回填本段；t3 报告为 verifier 自述，t5 未代替其验证。

### 6.3 t4 独立复审（verdict=pass，无 findings）

- 复审对象：t2 产物（设计/impl 报告、备份 diff、真实 C 源码门禁、runner 接入、metadata 与文档计数）。
- 复审结论：**pass**，5 项验收全部 passed、无 findings、无阻断观察；核验点：两通道输出布局/长度/NTSTATUS/reason 映射/pid 截断/run_simple 参数语义/鉴权不变；service 无状态/无分配/无锁且引擎 `yghv_apc.h/.c` 未改（哈希与备份/门禁基线一致，12 项备份 manifest 全通过）；源码门禁真实读取 C 源码并有捕获能力（`--check-source` exit 0、134 变异自测；独立 TEMP 镜像 6 个关键变异全部 exit 1）；已接入 runner 计入 stats（独立重跑 exit 0，`scripts=52 passes=236 selftests=175`，docs 二遍 PASS，`ALL SOURCE CHECKS PASS`；metadata `85 value diffs / 0 non-anchor diffs`；unittest 42/42、149/149 OK）；ETW/HIDEPAGE 既有实现、模型、测试、wrapper 与门禁未破坏（哈希与既有归档/快照一致，ETW 21 变异与 HIDE 51 变异门禁直接及经 wrapper 均 exit 0）。
- t4 复审命令的完整列表与证据见 t4 output（`agent_teams`，attempt `7753b9ff-1d55-4ee6-88b4-adb11f7d6bac`）；复审仅只读审查 + TEMP 隔离测试，未改工作区源码、未构建/部署/实机/重算镜像 hash。

### 6.4 归档步骤与本轮最终门禁（t5）

- **改前备份**：`work/m5arch04/phase2-apc/archive/{records.pre.txt,README.pre.md,CURRENT.pre.md,pre_manifest.txt,git_diff_stat_pre.txt}`；三份备份与改前原件一致：`records.pre.txt` `1299832B…DE93`（119,271 B，148 行，CRLF）、`README.pre.md` `1F6CBABD…7036`（274,657 B，975 行，LF）、`CURRENT.pre.md` `34E07B8E…5B0E`（78,270 B，`collected_at_local 2026-12-26 00:29:39 +08:00`）。
- **写入**：新增本 summary；`schema/records.txt` 仅在 ARCH-04 的 `evidence_ref`/`limitations`/`next_action` 追加 APC archive 说明（`artifact_id=`、`rollback_ref=`、`replacement_id=` 与状态 `absent | unrun`、TOTAL/GROUP 计数均未变；全文仍 148 行，仅 L141-142 变化）；`plans/architecture-improvement/README.md` 末尾追加 t74 节（引用本报告；未改既有章节）；`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out docs/CURRENT.md` 以只读采集刷新 `docs/CURRENT.md`。
- **归档落盘后实读**：`records.txt` `9BFB6A8789D97017E6ED810BA4B7F8A35F44522F07E059F843E4B8C62C7B09A7` / 123,739 B（148 行，CRLF 148；相对 records.pre.txt numstat 2/2，仅 L141/L142 变化）；`plans/architecture-improvement/README.md` `4D1C68B1FF8C1296BC0E9803BFBF6B930CA7F4AA0EB8D7888F27C4F0DD4650A2` / 286,601 B（990 行 LF；相对 README.pre.md numstat 15/0，原 975 行前缀逐字节未变）；`docs/CURRENT.md` `D23684016E500EAA748A98EF07EDCCCB60A6F76F25A588E209570367823AC6DD` / 82,898 B（17 行，`collected_at_local 2026-12-26 01:48:14 +08:00`，只读快照；bin_image/deployed_copy 均 338,304 B、mtime 2026-12-25 19:41:09、`5FD21463…93B462`、match；yghvpa STOPPED；historical_gate_stats `scripts=52 passes=236 selftests=175`；plan_schema_validation `PASS records=22 (exit 0)`）；`.gitignore` 仍为改前 `BB5F6E8093A0F71BDE97180601C52C31E63A5486D753B391D47AE10D26D2967A`（mtime 2026-12-06 00:20:21，本轮未改）；HEAD `6c022807…` / main，已跟踪 22 项 `M` 的 `git diff --stat HEAD` 与改前快照逐字一致（本轮未改任何已跟踪文件；`plans/` 与 `work/` 整体未跟踪，`docs/CURRENT.md` 位于 `.gitignore` 的 `/docs/` 规则下）；未 commit/push。
- **未做**：未构建、未签名、未部署、未启停服务、未加载/卸载驱动、未做设备/registry 操作、未刷新 artifact manifest、未重算镜像/映射 hash、未重跑 `run_source_checks.ps1`、未改 `YuanGuardHV/**` 或 `m5/**` 源码/测试/门禁、未 commit/push、未改 `.gitignore`。本报告定稿哈希/字节以 `work/m5arch04/phase2-apc/archive/final_manifest.txt` 为准（自指哈希不写入正文）。

### 6.5 本轮最终门禁输出（t5，写入并刷新 CURRENT 之后执行；日志在 `work/m5arch04/phase2-apc/archive/final/`）

| 命令（在 records/README 定稿并刷新 CURRENT 之后执行） | 退出码 | 实际输出摘要 | 日志 |
|---|---:|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out docs/CURRENT.md` | 0 | `wrote D:\yuanguard\docs\CURRENT.md`；只读采集，`collected_at_local 2026-12-26 01:48:14 +08:00`、HEAD `6c022807…`/main、tracked_dirty 22、untracked 1202、bin_image/deployed_copy 338,304 B / `5FD21463…93B462` / match、`yghvpa STOPPED`、historical_gate_stats `52/236/175`、`PASS records=22 (exit 0)`；未构建/未写镜像/未刷新 manifest | `archive/final/emit_current.log`、`emit_current.exit.txt` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22`（TOTAL `ok=9 partial=11 rejected=0 todo=2`；GROUP ENG 7/1/6/0/0、DEF 10/6/4/0/0、ARCH 5/2/1/0/2；ARCH-04 仍 `absent | unrun`） | `archive/final/validate_plan.log`、`validate_plan.exit.txt` |
| `$env:YGHV_CHECK_STATS='work/m5arch04/phase2-apc/verify/check_stats.txt'`（未设 DEFER/BUILD_IN_PROGRESS）`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（单行 PASS，无 `[FAIL]`） | `archive/final/docs_check.log`、`docs_check.exit.txt` |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `124 citation(s) in 5 document(s); 123 resolved to a real, non-blank line; 1 line(s) marked [HIST], 27 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 `2 planted citation defects caught, 4 controls silent` | `archive/final/source_citation_check.log`、`source_citation_check.exit.txt` |

## 7. 剩余待办与局限

1. **未构建/未编译验证**：新 TU 与适配器只经源码门禁、离线模型与独立复审；未验证 clang-cl `-Werror` 零告警、C 兼容性/链接、真实 IRQL/池/并发或注册表 ACL 实机行为。构建与实机验收须另立任务并取得用户明确授权。
2. **实机未验证**：未部署、未加载/卸载驱动、未做 IOCTL（APC RUN/STATS）或 registry `APC_RUN` 实机读写；部署镜像仍为基线 `5FD21463…`/338,304 字节，不包含本试点源码改动。ARCH-04 保持 `absent | unrun`，不因本离线试点升级为 partial/present 或 device-current。
3. **t3 已收尾**：t3 verifier 已完成（completed），独立验证报告 `reports/ARCH-04-M5-phase2-APC-typed-service-verify.md`（139 行，20,227 B，`0913D0C8…1807`）结论「验收通过（PASS）」；非阻断附带观察：`script_call_check.ps1` 在 5.1 被 pwsh 7 `PSModulePath` 污染时 `Get-Command -Name` 解析失败，可考虑在 runner 或该脚本启动 5.1 时固定 `PSModulePath`（t3 未改任何脚本，本轮归档亦未改）。
4. **模型/门禁性质与强度**：离线模型为手写 Python 行为镜像，源码门禁为去注释文本/结构解析（依赖当前命名与格式），不是编译产物或语义证明；t4 未提出新的非阻断观察；HIDEPAGE t4 的字段类型宽度（OBS-A）与适配器锚点后追加赋值（OBS-B）两条 low 加固建议仍适用于同类门禁，列后续加固。
5. **更大的剩余工作**：M5 phase-2 已完成 ETW（t72）、HIDEPAGE（t73）、APC（t74）三个 typed shared service 试点；其余 typed service 迁移、每通道鉴权/可执行 op 集合定义、registry 生命周期（注销后清理易失请求/回复）、协议版本/能力位等仍未实施；`records.txt` 中 ARCH-05 仍 todo。
6. **工作区卫生**：`work/m5arch04/phase2-apc/**` 与 `plans/**` 在 git 中整体未跟踪；`docs/CURRENT.md` 位于 `.gitignore` 的 `/docs/` 规则下，只作只读快照刷新。未 commit/push、未改 `.gitignore`。

## 8. 边界与回退

- **本轮归档未做**：见 §6.4 末条。
- **试点源码回退**（供后续构建轮参考）：改前备份在 `work/m5arch04/phase2-apc/backup/`（12 文件 + `manifest.sha256`）；回退时从备份恢复 `control_device.c`/`yghv_regchan.c`/`build.bat`/`run_source_checks.ps1`/`tests/README.md`/`tests/check_stats.txt`/`README.md`/`docs/archive/v0.4.3/QUICKSTART.md`/`m5/README.md`/`m5/command_metadata.json`，删除 5 个新增文件（`yghv_apc_service.h`、`yghv_apc_service.c`、`apc_service_model.py`、`test_apc_service_model.py`、`apc_service_source_check.ps1`），runner/文档计数回到 `51/235/174`、`tests/check_stats.txt` 回到 `83095399…2430`（`51/235/174`），再重跑 validate-plan/docs_check/source_citation_check/emit_current。`yghv_apc.h/.c` 从未改动无需恢复。线上 ABI/数值从未改变，无需客户端回退。
- **归档回退**：删除本报告与 README t74 节，恢复 `records.txt` 至 `work/m5arch04/phase2-apc/archive/records.pre.txt`、README 至 `README.pre.md`，`docs/CURRENT.md` 可下次由 `emit_current.ps1` 重新生成（或恢复 `CURRENT.pre.md` 仅作对照）。

## 9. 可供 captain 直用的简短中文结论

> ARCH-04 M5 phase-2 APC typed shared service 试点在 t4 独立复审 verdict=pass（5 项验收全部 passed、无 findings）后已归档（t74）。新增无状态 typed facade `yghv_apc_service.h/.c`（59/63 行），IOCTL `yghv_ctl_op_apc` RUN/STATS 经 `RUN_FULL`/`STATS`、registry `YGHV_RC_APC_RUN` 经 `RUN_SIMPLE`（`pid32=(uint32_t)arg0` 低 32 位、`rip=arg1` 全宽），只做 wire↔typed 转换并保持原投影：IOCTL RUN 8q/info 64（o[6]=o[7]=0）、STATS 4q/info 32、已知 op `STATUS_SUCCESS`、default `INVALID_PARAMETER`、BAD_REQ/负 rc fail-closed；registry `out[0]=simple 1/0`、`out[1]=tid`、`out[2]=why`、`out[3..5]` 零、`(srsp.reason!=0)?OK:CALL_FAILED`、dispatcher `STATUS_SUCCESS`、不增 rejects；鉴权/ABI/布局未变，引擎 `yghv_apc.h/.c` 未改（哈希与备份一致）。真实 C 源码门禁 134 条内存变异自测 + t2 TEMP 镜像 8/8 变异 + t4 独立 TEMP 镜像 6/6 关键变异全部被捕获；unittest 42（39 parity + 3 SourceGateTests）OK，m5 全套 149 OK；`apc_service_source_check.ps1`（56 行）接入 `run_source_checks.ps1`（579 行），真实 stats=`scripts=52 passes=236 selftests=175`（t3 `verify/check_stats.txt`、t2 `src_stats.txt`、`tests/check_stats.txt` 三处一致；t3 clean-env runner exit 0、491 行、PASS 256/FAIL 0；首次 runner 的 `script_call_check` 失败为 PSModulePath 污染的环境性 FAIL）。`records.txt` ARCH-04 仅追加 archive 说明，状态仍 `absent | unrun`；`validate-plan` PASS `records=22`（`ok=9 partial=11 rejected=0 todo=2`）；README 追加 t74 节；`docs/CURRENT.md` 已用 `emit_current.ps1 -Out docs/CURRENT.md` 刷新；最终 validate-plan/docs_check（`YGHV_CHECK_STATS=work/m5arch04/phase2-apc/verify/check_stats.txt`）/source_citation_check 均 exit 0。基线镜像仍为 `5FD21463…`/338,304 字节（归档只做只读采集，未构建/未部署/未重算镜像或映射 hash，预期不变）。未 commit/push、未改 `.gitignore`。剩余：另行授权后进行构建/实机验收、门禁加固（含 t3 附带观察：5.1 子进程固定 PSModulePath）、其余 typed service 与每通道鉴权/生命周期/协议版本等 M5 其余项；t3 已完成 PASS（verify 报告 139 行 `0913D0C8…1807`）。

（报告结束）
