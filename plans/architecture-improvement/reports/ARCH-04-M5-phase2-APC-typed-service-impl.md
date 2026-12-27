# ARCH-04 M5 phase-2 — APC typed shared service 实现与两通道适配器迁移

- 任务：t2 / implementation（attempt `fff139c2-16c5-4b22-a07e-22f618aeceba`，成员 `impl`）
- 日期：2026-12-26（Asia/Hong_Kong）
- 状态：**源码实现 + 离线 parity/unittest + 真实 C 源码级门禁 + 标准 runner 接入完成**。未构建镜像、未签名、未部署、未加载/卸载驱动、未操作设备、未重算镜像 hash、未 commit/push。
- 设计依据：`plans/architecture-improvement/reports/ARCH-04-M5-phase2-APC-typed-service-design.md`（t1）。
- 证据口径：以下命令退出码、输出、行数、SHA-256 均为本轮实测；日志在 `work/m5arch04/phase2-apc/logs/`，负控在 `work/m5arch04/phase2-apc/negctl/`，统计在 `work/m5arch04/phase2-apc/src_stats.txt`。

## 1. 改动清单

### 1.1 新增

| 文件 | 行数 | SHA-256 | 作用 |
|---|---:|---|---|
| `YuanGuardHV/hv/common/yghv_apc_service.h` | 59 | `0E73F9E7FD9B2456CAE2CB8A7E715EA63765611F65BC3925F39956C9EB3F1F2A` | typed 内部请求/响应（REQ 32B、RSP 88B）、`YGHV_APC_SVC_OP_RUN_FULL/RUN_SIMPLE/STATS = 0/1/2`、`YGHV_APC_SVC_BAD_REQ ((int)-1)`、`yghv_apc_svc_exec` 原型；只 include `<stdint.h>`，不含 wire 结构、不含状态。 |
| `YuanGuardHV/hv/features/yghv_apc_service.c` | 63 | `A4CF7E46F8858026CE2AACA1761FA33B44B9F8B0182C3789B74E26C339185B8C` | 薄无状态 facade：if/else 分派 FULL/SIMPLE/STATS 到 `yghv_apc_run`/`yghv_apc_run_simple((ULONG)pid32,…)`/`yghv_apc_stats`，填充 typed rsp；无 static/global、无分配、无锁、无鉴权、无 IRQL 闸门、无日志、无 switch。 |
| `plans/architecture-improvement/m5/apc_service_model.py` | 487 | `6B3DC3CE029597E8AAE4B74942751751AD7BF4A2B97B6CF714B5EF99F10257F1` | 离线 parity 模型：镜像 APC 引擎（reason 0..10 全矩阵、候选收集/引用/GUI/冻结跳过、owner/frame、suspend/写回读/resume、四计数）、typed service、旧/新 IOCTL/registry 适配器、故障注入 fake service。 |
| `plans/architecture-improvement/m5/test_apc_service_model.py` | 2222 | `E7DDCD3E1A2F91FA1EC733D6D058F3B406F59A0D900A64F1CD0858A454F95614` | 42 条离线 unittest（39 条 parity + 3 条 `SourceGateTests`）；内附 `--check-source` 真实 C 源码门禁 + 134 个内存变异负自测。 |
| `YuanGuardHV/tests/apc_service_source_check.ps1` | 56 | `BC35A782576E1C9914501423549CF020EDA81B4CCB7D089E511A1CA39CD835B2` | 源码级门禁包装脚本（只读、不构建）；由 `run_source_checks.ps1` 正常调用并计入 stats。 |

### 1.2 修改（均在契约 in-scope 内）

| 文件 | 行数（前→后） | SHA-256（后） | 改动 |
|---|---:|---|---|
| `YuanGuardHV/hv/control/control_device.c` | 6058→6078（净 +20） | `08BF5FA7A6137D73871AE240E25EF966C30E770D93D44541EB2DF77CFE429F10` | include 改为 `common/yghv_apc_service.h`；`yghv_ctl_op_apc`（5341-5404）两个 arm 改为经 `yghv_apc_svc_exec`：RUN→`RUN_FULL`（`sreq.pid=(uint64_t)in.a`、`sreq.rip=(uint64_t)in.b`）投影 8 qword（o[6]=o[7]=0）/info 64；STATS→`STATS` 投影 4 计数/info 32；两 arm 均 `rc == BAD_REQ || rc < 0 → STATUS_INVALID_PARAMETER` 且不写 o[]、info 0；default 不变。 |
| `YuanGuardHV/hv/features/yghv_regchan.c` | 418→432（净 +14） | `C6A3577D4F67F05D5AE1787F89E7456B42F3DBA766E0FF41369A119038C381AE` | include 改为 `common/yghv_apc_service.h`；`YGHV_RC_APC_RUN`（197-220）改为 `RUN_SIMPLE`：`sreq.pid32=(uint32_t)req->arg0`（低 32 位截断、无预检）、`sreq.rip=req->arg1`（全 64 位）、arg2/arg3 忽略；先守卫 BAD_REQ/负 rc（`rsp->reason=CALL_FAILED`、不写 out、不增 rejects、返 STATUS_SUCCESS）；正常只投影 out[0]=simple 1/0、out[1]=tid、out[2]=why，`rsp->reason = (srsp.reason != 0) ? OK : CALL_FAILED`。其它 case/default/callback 未动。 |
| `YuanGuardHV/build.bat` | 317→317（+1−1） | `8B91451BA0D97277EC8C2CD91EDE3A2CBADE33FAF64B5F60C721824CD0A7250E` | 仅 `HV_MODULES`（行 204）在 `features/yghv_apc` 后加 `features/yghv_apc_service`；默认配置未动。 |
| `plans/architecture-improvement/m5/command_metadata.json` | 3718→3718（85 行锚点值变化） | `7A0F395688780959694FD7369A64C324646064DA076AD4B86BCB313286A10FF3` | 仅同步行号锚点（`*_line` 与 `evidence` 的 `file:line`）；`verify_metadata_sync.py` 实测 `value diffs: 85 non-anchor diffs: 0`，op 数值/kind/mutability/context/auth 均未变。APC family：handler_line 5341、dispatch_line 5767、RUN branch 5354、STATS branch 5381、default 5397；registry APC_RUN dispatch_line 197。 |
| `YuanGuardHV/tests/run_source_checks.ps1` | 573→579（+6） | `8EAA10E069EFD7864F4E8E9F98117A0DA9DA9F33062E248BA5560FE320707CD3` | `$scripts` 末尾在 `hide_service_source_check.ps1` 之后加入 `apc_service_source_check.ps1`（无排除，计入 passes/selftests）。 |
| `YuanGuardHV/tests/README.md` | 257→258 | `D4F8009C3F9AD3B5020D352F0249E6A6888E31FD6B01FCA33FC802436F33BCE9` | 新增 `apc_service_source_check.ps1` 表行；底部统计改为 `scripts=52 passes=236 selftests=175`。 |
| `YuanGuardHV/tests/check_stats.txt` | 1→1 | `772987EEABBAF5133282BF1E895CF4C7E754B10A69115BD5311F066A0EDC1809` | 更新为 runner 实测值 `scripts=52 passes=236 selftests=175`（无尾换行，与 runner 写法一致）。 |
| `README.md` | 584→584 | `63E2D4AA52CF3C58D51876160E33D79BEA534B1A612737D1BAFE1DFB67E087C7` | 静态检查行、运行步骤、构建期检查器、测试说明、仓库树 tests 计数同步：54 个检查器 / 52 个计入 PASS / 236 PASS / 175 自检；头文件数（51）与门禁 191 PASS 不在本次口径内未动。 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182→182 | `7F02AE97338D9C8382FAEF476C7F758FC6844F6FCC00F09E7522398A21E8306A` | 静态检查行同步为 52 个源级脚本 / 236 条 PASS / 175 条自检。 |
| `plans/architecture-improvement/m5/README.md` | 49→54 | `4346557D0BA13C09635E7D0F9987772964118E6A881EB7C996B9ABA0869EB1F2` | 增 `apc_service_model.py`、`test_apc_service_model.py` 行与运行命令；计数说明追加 APC 门禁、134 个变异、52/236/175 与 tests 54 个检查器。 |
| 本报告 | — | — | 实现与验证记录。 |

未改：`YuanGuardHV/hv/common/yghv_apc.h`（`632A963D…495`）、`YuanGuardHV/hv/features/yghv_apc.c`（`13D3FDA0…253`）与备份字节一致；`control_ioctl.h`、`yghv_regchan.h` 未改；ETW/HIDEPAGE 及其门禁/模型未动；`docs/CURRENT.md` 未覆盖，`emit_current.ps1` 只写到 `work/m5arch04/phase2-apc/CURRENT.md`。

### 1.3 关键行号（实际源码）

- 新增 service：`yghv_apc_svc_exec` 定义 `yghv_apc_service.c:19`，if/else 分支 32/43/52 行；`YGHV_APC_SVC_BAD_REQ` 宏 `yghv_apc_service.h:53`。
- IOCTL：`yghv_ctl_op_apc` 5341；`case YGHV_APC_OP_RUN` 5354（service 调用 5363、守卫 5364、投影 5368-5376）；`case YGHV_APC_OP_STATS` 5381（service 调用 5388、守卫 5389）；`default` 5397；dispatch 调用 `status = yghv_ctl_op_apc(&req);` 5768（case 5767）。
- registry：`yghv_rc_dispatch` 112；`case YGHV_RC_APC_RUN` 197、service 调用 207、守卫 208、投影 214-216、映射 217-218；`default` 222；`yghv_rc_callback` 239。
- build：`HV_MODULES` 行 204 含 `features/yghv_apc features/yghv_apc_service features/yghv_xpage`。

## 2. 实现语义与不变量

1. **单一所有者**：线程枚举/选择、进程 lookup、引用获取与释放、TrapFrame 校验、`PsSuspendProcess`/`PsResumeProcess`、Rip 写与回读、reason 0..10、四个计数全部仍在 `yghv_apc.c`，未改一行。
2. **service**：先 `rsp==NULL → BAD_REQ`；`RtlZeroMemory(rsp,sizeof(*rsp))`；`req==NULL → BAD_REQ`；按 `req->op` 用 if/else 链（避免 `case YGHV_*_OP_*` 被 `op_table_check.ps1` 当 wire op）分派；不校验 reserved/保留字段。
   - `RUN_FULL`：`yghv_apc_run(req->pid, req->rip, &st)` 恰一次（`st` 先零化），rsp 填 `reason=rc, tid_chosen, rip_after, threads_seen, gui_threads, frozen_skipped`，返回 rc；`why` 与四个计数保持 0；不读 `pid32`。
   - `RUN_SIMPLE`：`yghv_apc_run_simple((ULONG)req->pid32, req->rip, &tid, &why)` 恰一次；rsp 填 `reason=ok(1/0), tid_chosen=tid, why=why`，返回 ok；不读全宽 `pid`。
   - `STATS`：`yghv_apc_stats(&att,&okn,&nog,&ff)` 恰一次；rsp 填 `reason=YGHV_APC_OK, attempts, ok, no_gui, frame_fail`，返回 0；不调用 run，不增 attempts。
   - 其余 op：返回 `YGHV_APC_SVC_BAD_REQ(-1)`，rsp 全零，不调引擎。
3. **IOCTL**：保留 `in_len<sizeof(in)`（24）与 `out_len<8*sizeof(UINT64)`（64）两道 `STATUS_BUFFER_TOO_SMALL` 门、copy-in、switch 形状与 default。RUN 传全宽 `in.a`/`in.b`，不截断/不预检；service 返回 rc 非负即按原 qword 投影，引擎拒绝 reason 1..10 仍 `STATUS_SUCCESS`、`info=64`；`rc==BAD_REQ||rc<0` → `STATUS_INVALID_PARAMETER`、不写 o[]、info 0（正常 wire 不可达）。STATS 只写 o[0..3]，`info=32`（缓冲仍要求 out_len≥64）；未知 op `STATUS_INVALID_PARAMETER`、info 0、不调用 service。
4. **registry**：`sreq.pid32=(uint32_t)req->arg0` 与旧 `(ULONG)req->arg0` 同为低 32 位截断，无高位预检；`arg1` 原样全 64 位；`arg2/arg3` 不读；`out[3..5]` 不写（回调预零化保持 0）。先守卫 service rc（`BAD_REQ` 或任意负值）→ `rsp->reason=CALL_FAILED(6)`、`out` 全零、返 `STATUS_SUCCESS`、不增 `g_rc_rejects`、不写 `BAD_OP`；守卫之后才投影 out[0]=1/0、out[1]=tid、out[2]=why 并映射顶层 OK/CALL_FAILED。未新增 registry 命令/case。
5. **鉴权/上下文不变**：IOCTL 仍由 dispatch 级 `yghv_control_ioctl_authorized` 统一 owner/CR3/SeDebug；registry 仍靠键写 ACL + 回调 shape/magic/reentry/IRQL；service 不做鉴权。
6. **无直接引擎调用**：两适配器不再 include `yghv_apc.h`，不再出现 `yghv_apc_run/run_simple/stats` 或 `yghv_apc_state_t`；`yghv_apc_service.c` 是唯一调用方。
7. **数值/ABI 不变**：IOCTL 函数号 0x83E/完整码 0x594720F8、`YGHV_APC_OP_RUN=0`/`STATS=1`、`yghv_ioctl_3req_t`（op,_pad,a,b）24B；registry magic 0x59474331、REQ 40B/RSP 56B、`YGHV_RC_APC_RUN=5`、OK=0/BAD_OP=4/CALL_FAILED=6；APC reason 0..10、`yghv_apc_state_t` 六字段与三引擎原型均由门禁读真实头文件断言。
8. **构建源列表**：`HV_MODULES` 是 build.bat 唯一源清单；仅加入一个 `features/yghv_apc_service`（引擎之后），无第二份手工链接清单。

## 3. 离线 parity 模型与 42 条测试

`apc_service_model.py` 为手写行为镜像（非编译执行证明，不加载驱动）：`Engine` 按 `yghv_apc.c` 源码顺序复刻 APCs-disabled → pid 0/4 与 RIP 范围 → self 低 32 位比较 → 线程链表偏移 → lookup → collect（引用成功才计 threads_seen、GUI 计数、容量 64）→ n==0 → no_gui → 首个未冻结 GUI 选择（frozen_skipped 只计选中前）→ tid_chosen → owner 复核/frame → suspend → 写回读（ok / exc / 指定值）→ resume 忽略返回值 → 回读比较 → ok 计数，并在每次运行入口 attempts+1；`yghv_apc_run_simple` 只调一次内部 run 并返回 (1/0, tid, why)；`yghv_apc_stats` 只读。`svc_exec` 镜像零化、NULL/未知 op、三分支调用与字段填充；`ioctl_apc_old/new` 与 `registry_apc_old/new` 镜像迁移前后适配器（含 24/64 长度门、qword 投影、rsp 预零化、OK/CALL_FAILED 映射、rejects）并可注入 fake service。

`test_apc_service_model.py` 共 42 条：
- **ServiceContractTests（16）**：NULL rsp、NULL req、未知 op（7 值）零化且零引擎调用、复用 rsp 清零、FULL 21 场景×六字段/返回/计数/调用轨迹、冻结跳过只计选中前、SIMPLE 18 场景×ok/why/tid/调用轨迹与 `(ULONG)pid32` 宽度、SIMPLE 忽略全宽 pid 与 FULL 忽略 pid32、STATS 只读投影（5/3/1/1）、零计数 STATS 返回 0 非 BAD_REQ、重复 STATS 不变、常量与 32/88 布局镜像。
- **IoctlParityTests（12）**：FULL 全 reason 矩阵旧/新逐字段 parity（status SUCCESS、info 64、8 qword、o[6]=o[7]=0、引擎轨迹/计数一致、service 恰一次）；reason 1..10 不布尔化；全宽 pid 不截断（低 32 位=当前 pid 得 GUARD_REFUSED 8、纯高位 pid 不误判 BAD_ARG）；RIP 边界 `0x7FFFFFFFFFFF` 接受、`0x800000000000`/全 1 为 BAD_ARG 且仍 SUCCESS/64；`_pad` 忽略；STATS info 32、o[4..7] 保持 poison、历史计数正确；空引擎 STATS；6×5×6 缓冲门/未知 op 矩阵（门失败/未知 op 时 out 原样、service 0 调用、引擎 0 调用）；未知 op 7 值；RUN/STATS 的 fake service 返回 -1/-2/-5/INT_MIN/BAD_REQ fail-closed（INVALID/info0/out 原样）；正例 rc=0 且 srsp.reason=0 与 rc=6 仍 SUCCESS/64 并正确投影。
- **RegistryParityTests（10）**：全 reason 矩阵旧/新 parity（out0=1/0、out1=tid、out2=raw reason、out3..5=0、OK/CALL_FAILED、rejects 0、STATUS_SUCCESS）；reason 0..10 下 out0/out2 不互换；pid 截断例 `0x0000000100000000→0`、`0xFFFFFFFF00000004→4`、`0x000000010000ABCD→0xABCD`、`0xFFFFFFFF00000011→0x11` 等旧/新一致；高位非零且低 32 位=当前 pid 到达引擎 self 检查得 why 8；RIP 全宽边界与 arg2/arg3 垃圾不影响；out[1]=tid 不是 rip；BAD_REQ/负 rc fail-closed（即使 srsp 被污染成 reason=1 也不得 OK）；rc=0/srsp.reason=0 是正常拒绝并投影；rc=1/srsp.reason=1 映射 OK；污染 srsp 的其它字段不外泄。
- **CrossChannelParityTests（4）**：跨通道混合序列（registry/IOCTL 交替成功与 BAD_ARG）旧/新 full trace 相等，最终计数 (5,2,0,0)；no_gui 与 frame_fail 跨通道共享计数并在 STATS 可见；IRQL 翻转两通道一致；5 次 STATS 不增 attempts。

实测：`python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p test_apc_service_model.py` → `Ran 42 tests in 61.163s` / `OK`（exit 0）；全套 `-p "test_*.py"` → `Ran 149 tests in 66.244s` / `OK`（42 APC + 45 HIDEPAGE + 26 ETW + 36 metadata，exit 0）。

## 4. 真实 C 源码级门禁与负向变异

`python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source`（由 `YuanGuardHV/tests/apc_service_source_check.ps1` 调用）读取真实 `yghv_apc_service.h/.c`、`yghv_apc.h/.c`、`control_device.c`、`yghv_regchan.c`、`control_ioctl.h`、`yghv_regchan.h`、`build.bat`，并扫描 `YuanGuardHV/hv/**/*.c` 确认除引擎与 service 外无 `yghv_apc_run/run_simple/stats` 直接调用；去注释后按函数/分支内容锚点解析（不依赖行号）。断言：
- **service.h**：REQ 字段/类型/顺序 `op,reserved,pid32,reserved1,pid,rip`；RSP `reason,reserved0,why,tid_chosen,rip_after,threads_seen,gui_threads,frozen_skipped,attempts,ok,no_gui,frame_fail`；SVC_OP 0/1/2；BAD_REQ 精确 `((int)-1)`；唯一原型含 const；只 include `<stdint.h>`；无 wire token。
- **service.c**：include 集恰为 ntifs/stdint/service.h/apc.h；无 static/switch/case/goto/while/for/__try/分配/锁/Interlocked/IRQL API/鉴权/DbgPrint/Zw/Io/IRP/通道 token；入口顺序 NULL rsp→零化→NULL req；不读 reserved；三 op 链顺序固定；FULL/SIMPLE/STATS 各自调用序列、rsp 字段集合、引擎 API 恰一次、SIMPLE 不读全宽 pid、STATS 不读 pid/rip；返回列表末尾恰为 `return rc; return ok; return YGHV_APC_OK; return YGHV_APC_SVC_BAD_REQ;`。
- **IOCTL**：不 include `yghv_apc.h`、无 `yghv_apc_*` 直接调用（仅 `yghv_apc_svc_exec`）、无 `yghv_apc_state_t`、`yghv_control_ioctl_authorized` 仍在；门序/switch/default/`r->info=info; return status;`；status 形状 1×SUCCESS+3×INVALID；info 列表 `[0, 8*, 4*]`；RUN 字段映射 `sreq.op=RUN_FULL,pid=in.a,rip=in.b`、o[0..7] 精确映射与 info 8；STATS 映射四计数与 info 4；守卫先于任何 o[] 写；两 arm 各恰一次 service 调用且无多余条件；default 不调 service、不写输出。
- **registry**：不 include `yghv_apc.h`、无直接引擎调用、无 `yghv_apc_state_t`；`yghv_apc_svc_exec` 恰一次；dispatcher case 列表固定 6 个（禁新增 cmd）；preamble/default 形状；APC arm 字段映射恰为 `op=RUN_SIMPLE,pid32=(uint32_t)req->arg0,rip=req->arg1`、out 写恰为 `[(0,(uint64_t)(uint32_t)srsp.reason),(1,srsp.tid_chosen),(2,srsp.why)]`、`rsp->reason` 两次写（守卫 CALL_FAILED、三元式重读 srsp.reason）、`if (` 恰 1 处（无高位预检）、arg0/arg1 各读一次、守卫先于 out 写与映射、两出口均 STATUS_SUCCESS、无 BAD_OP/rejects/Interlocked/arg2/arg3/FULL/STATS/state 字段；default 仍 BAD_OP+rejects+INVALID。
- **引擎未改**：`yghv_apc.h`/`yghv_apc.c` SHA-256 与本轮基线逐一比对；另按结构断言 reason 0..10 枚举、state 六字段顺序、三原型，以及 `yghv_apc_collect` 引用/GUI 计数、`yghv_apc_frame` 校验、`yghv_apc_run` 闸门与计数点（attempts×1/ok×1/no_gui×1/frame_fail×2）、deref 循环、`yghv_apc_run_simple`/`yghv_apc_stats` 形状。
- **wire/build**：APC op 0/1、IOCTL 0x83E 控制码、3REQ 布局、REGCHAN enum/magic/REQ/RSP；`HV_MODULES` 含 apc/apc_service 各恰一次且 service 在引擎之后。

**负自测**：`SOURCE_MUTATIONS` 共 134 条，对真实源码文本做内存变异并断言门禁返回非空 findings；锚点缺失亦判 FAIL。覆盖 service 投影交换/丢字段/布尔化/用错 pid/why 与 reason 混写/STATS 交换/去零化/static/switch/分配/锁/IRQL/鉴权/日志/reserved 校验（34）；IOCTL o 槽位交换/丢弃/重排/o[0] 布尔化/info 漂移 8→7、8→6、4→3、4→8/STATS 计数交换/op 错映/pid32 误用/rip 取错/位置对拷/守卫弱化、丢负 rc、删除或后移/直调引擎/STATS 直调/STATS 守卫弱化、删除/default 改 SUCCESS/长度门弱化/sreq 未清零/include 回退（36）；registry out 槽位交换/错位/多暴露/映射反转、条件反转、读 why、降级 BAD_OP/守卫删除、弱化、改 rc==-1、映射错误、搬移/直调引擎/include 回退/pid 全宽、去 cast、高位预检/位置对拷/rip 取 arg2/读 arg3/未清零/返回 INVALID/新增 case/default 改 CALL_FAILED/返回 SUCCESS（33）；引擎头与源闸门/引用/deref/suspend/回读/resume/计数点/写目标（17）；wire 常量/IOCTL 码/3REQ 重排/magic/BAD_REQ/服务头字段与类型/原型/build token 缺失、重复、乱序（14）。

## 5. TEMP 隔离副本负控（只读工作区源码）

`work/m5arch04/phase2-apc/mutation_probe.py` 把真实 C/头/build/门禁/Python 复制到系统 TEMP 镜像 `C:\Users\Administrator\AppData\Local\Temp\yghv_apc_negctl_oy46em6p`，基线门禁 exit 0；逐个改镜像内真实文件后运行镜像内 `apc_service_source_check.ps1` 并恢复；结果在 `work/m5arch04/phase2-apc/negctl/mutation_probe_results.json` / `mutation_probe.log`，probe exit 0，`ALL_CAUGHT=True`（baseline 0、final_baseline 0、8/8 caught）：

| 镜像内变异 | 门禁退出码 | 首条 finding |
|---|---:|---|
| M1 `control_device.c` RUN `o[1]`/`o[2]` 交换 | 1 | `[FAIL] IOCTL RUN projection: missing or out of order: o[1] = srsp.tid_chosen;` |
| M2 `control_device.c` RUN `info = 8*` → `7*` | 1 | `[FAIL] IOCTL: info length constants drifted: ['0', '7 * sizeof(UINT64)', '4 * sizeof(UINT64)']` |
| M3 `yghv_regchan.c` `out[0]`/`out[2]` 交换 | 1 | `[FAIL] registry APC_RUN arm: missing or out of order: rsp->out[0] = (uint64_t)(uint32_t)srsp.reason;` |
| M4 `yghv_regchan.c` OK↔CALL_FAILED 反转 | 1 | `[FAIL] registry APC_RUN arm: missing or out of order: rsp->reason = (srsp.reason != 0) ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;` |
| M5 `yghv_regchan.c` pid32/rip 按位置对拷 | 1 | `[FAIL] registry APC_RUN arm: missing or out of order: sreq.pid32 = (uint32_t)req->arg0;` |
| M6 `yghv_regchan.c` 直调 `yghv_apc_run_simple` | 1 | `[FAIL] yghv_regchan.c: direct APC engine call(s) found: ['yghv_apc_run_simple']` |
| M7 `control_device.c` 直调 `yghv_apc_run` | 1 | `[FAIL] control_device.c: direct APC engine call(s) found: ['yghv_apc_run']` |
| M8 `yghv_apc_service.c` FULL `tid_chosen`/`rip_after` 交换 | 1 | `[FAIL] service.c RUN_FULL: missing or out of order: rsp->tid_chosen = st.tid_chosen;` |

（末次基线恢复后 exit 0；工作区 `yghv_apc.c`、`control_device.c`、`yghv_regchan.c`、`yghv_apc_service.c` 未被变异。）

## 6. 实际执行的命令、输出与退出码

日志均在 `work/m5arch04/phase2-apc/logs/`（`*.log`、`*.exit.txt`），stats 在 `work/m5arch04/phase2-apc/src_stats.txt`。

| # | 命令 | 退出码 | 实际输出（摘要） | 证据 |
|---|---|---:|---|---|
| 1 | `python -B -X utf8 plans/architecture-improvement/m5/test_apc_service_model.py --check-source` | 0 | `[PASS] APC typed service source gate: real C service/adapters projection, info, reason, mapping, fail-closed, engine unchanged and 134 mutations all hold` | 控制台 |
| 2 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/apc_service_source_check.ps1` | 0 | `[PASS] APC service source gate: real C projections/info/reason/mapping/fail-closed/pid-truncation/engine-unchanged and negative self-test mutations hold` | `logs/apc_gate_ps.log`、`logs/apc_gate_ps.exit.txt` |
| 3 | `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p test_apc_service_model.py` | 0 | `Ran 42 tests in 61.163s` / `OK`（39 parity + 3 SourceGateTests） | 控制台 |
| 4 | `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` | 0 | `Ran 149 tests in 66.244s` / `OK`（42 APC + 45 HIDEPAGE + 26 ETW + 36 metadata） | `logs/unittest_m5_full.log`、`.exit.txt` |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-apc/src_stats.txt` | 0 | `[RUN] apc_service_source_check.ps1` → PASS；`check stats: scripts=52 passes=236 selftests=175  (written to work/m5arch04/phase2-apc/src_stats.txt)`；docs 二遍 PASS；`ALL SOURCE CHECKS PASS`（日志 491 行，`[PASS]` 行 256（含 2 个不计入条数的 docs），`[FAIL]` 0 行） | `logs/run_source_checks.log`、`logs/run_source_checks.exit.txt`、`src_stats.txt` |
| 6 | `python -B -X utf8 plans/architecture-improvement/m5/command_metadata_model.py --check`；`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1` | 0 / 0 | `63 IOCTL families, 221 op records, 6 registry commands` 全部 PASS；`[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)` | 控制台 |
| 7 | `python -B -X utf8 work/m5arch04/phase2-apc/sync_metadata_anchors.py --write`；`python -B -X utf8 work/m5arch04/phase2-apc/verify_metadata_sync.py` | 0 / 0 | `value diffs: 85 non-anchor diffs: 0`；`text lines changed: 85 of 3718`；`other keys changed: none` | 控制台 |
| 8 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `logs/validate_plan.log`、`.exit.txt` |
| 9 | `$env:YGHV_CHECK_STATS='work/m5arch04/phase2-apc/src_stats.txt'; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `logs/docs_check.log`、`logs/docs_check.exit.txt` |
| 10 | `$env:YGHV_CHECK_STATS='YuanGuardHV/tests/check_stats.txt'; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | 同上 PASS（工作区 `tests/check_stats.txt` 已同步为 `scripts=52 passes=236 selftests=175`） | `logs/docs_check_checkstats.log` |
| 11 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + self-test PASS | `logs/source_citation_check.log`、`.exit.txt` |
| 12 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-apc/CURRENT.md` | 0 | 写出 `work/m5arch04/phase2-apc/CURRENT.md`（只读采集；未覆盖 `docs/CURRENT.md`，未改镜像） | `logs/emit_current.log`、`.exit.txt`、`CURRENT.md` |
| 13 | `python -B -X utf8 work/m5arch04/phase2-apc/mutation_probe.py` | 0 | 基线 0 → M1..M8 全部 exit 1 被捕获 → 末次基线 0；`ALL_CAUGHT=True` | `negctl/mutation_probe_results.json`、`negctl/mutation_probe.log` |

计数说明：接入新门禁后初始按前置增量预期 `selftests` 为 174，但真实 runner 输出 `selftests=175`（新门禁的 `[PASS]` 行文本含 `self-test`，按 runner 规则计入自检行）；已按真实输出把 README、QUICKSTART、tests/README、m5/README 与 `tests/check_stats.txt` 统一为 `scripts=52 passes=236 selftests=175`，并在最新 stats 上重跑 docs_check 为 exit 0。

## 7. 备份、回退与未做的事

- 改动前备份：`work/m5arch04/phase2-apc/backup/`（12 个文件：`yghv_apc.h`、`yghv_apc.c`、`control_device.c`、`yghv_regchan.c`、`build.bat`、`run_source_checks.ps1`、`tests/README.md`、`tests/check_stats.txt`、`README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`m5/README.md`、`m5/command_metadata.json`，以及 `manifest.sha256`）。
- 回退：从备份恢复上述被改文件（文件名 `路径/斜杠→__`）；删除 5 个新增文件（`yghv_apc_service.h/.c`、`apc_service_model.py`、`test_apc_service_model.py`、`apc_service_source_check.ps1`；本报告与 `work/` 证据可保留）；runner/文档计数回到 51/235/174，`tests/check_stats.txt` 回到 51/235/174；之后重跑 `validate-plan`/`docs_check`/`source_citation_check`/`emit_current`。
- 未做（按任务边界）：构建/编译/链接/签名/部署/驱动加载卸载/设备 IOCTL 或 registry 操作/重算镜像 hash/改写 manifest/commit/push/改 `.gitignore`；未改 ETW/HIDEPAGE 既有实现与门禁；未改 `yghv_apc.h`、`yghv_apc.c`、`control_ioctl.h`、`yghv_regchan.h`。
- 未证实：真实编译的告警/链接（本任务明确不构建）、`/Werror` 下的 C 兼容性、真实 IRQL/并发/注册表 ACL；C 语义以真实源码门禁 + 离线模型为证，编译与实机验证需另行授权。
- 范围说明：`docs/QUICKSTART.md` 不存在，旧计数只在归档 `docs/archive/v0.4.3/QUICKSTART.md`；`docs/CURRENT.md` 与 `plans/architecture-improvement/README.md` 不在 t2 in-scope，未改。
- 本轮未执行 commit/push；工作区中其他既有未提交改动不属于本任务。
