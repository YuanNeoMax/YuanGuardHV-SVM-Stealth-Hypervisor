# ARCH-04 M5 phase-2 — HIDEPAGE typed shared service 实现与两通道适配器迁移

- 任务：t2 / implementation（attempt `13321855-6fb9-4fbe-930a-4845eea9dc9f`，成员 `impl`）
- 日期：2026-12-25 / 2026-12-26（Asia/Hong_Kong）
- 状态：**源码实现 + 离线 parity/unittest + 真实 C 源码级门禁 + 标准 runner 接入完成**。未构建镜像、未签名、未部署、未加载/卸载驱动、未操作设备、未重算镜像 hash、未 commit/push。
- 设计依据：`plans/architecture-improvement/reports/ARCH-04-M5-phase2-HIDEPAGE-typed-service-design.md`（t1）。

## 1. 改动清单

### 1.1 新增

| 文件 | 行数 | SHA-256 | 作用 |
|---|---:|---|---|
| `YuanGuardHV/hv/common/yghv_hide_service.h` | 60 | `FD588050B40A88DD7927C595F5E046B8CFFFB6E90E97DD485FAFAB0BCE720618` | typed 内部请求/响应、`YGHV_HIDE_SVC_OP` 枚举、`YGHV_HIDE_SVC_BAD_REQ((int)-1)`、`yghv_hide_svc_exec` 原型；不含线上结构、不含状态。 |
| `YuanGuardHV/hv/features/yghv_hide_service.c` | 64 | `BB7B5C861FFAACEC93997CB1C8F24D8DBDA4D7650C90FDE991A347F20898A3BC` | 薄无状态 facade：HIDE/UNHIDE/STATS/COUNT 调 `yghv_hide_*`/`yghv_xpage_last_stage`，填充 typed rsp；无 static/global、无分配、无锁、无鉴权、无 switch。 |
| `plans/architecture-improvement/m5/hide_service_model.py` | 742 | `32CCF4E3D6EBF37BE342536E252E7CC872747F9355E0EC74A58B2ABC7252F7C2` | 离线 parity 模型：镜像 hide 引擎（yghv_hide.c）、service、旧/新 IOCTL/registry 适配器投影与故障注入。 |
| `plans/architecture-improvement/m5/test_hide_service_model.py` | 1898 | `FDFE653720D2A59231F849600B06ABA7CE64D56243ABA28E35B36BAE0B99656F` | 45 条离线 unittest（42 条 parity + 3 条 `SourceGateTests`）；内附 `--check-source` 真实 C 源码级门禁 + 51 个内存变异负自测。 |
| `YuanGuardHV/tests/hide_service_source_check.ps1` | 57 | `82EBA215957CB280EDAFA624F2BD780295026BABEB690770CCE7D1097F54E1F5` | 源码级门禁包装脚本（ASCII/LF、只读、不构建）；由 `run_source_checks.ps1` 正常调用并计入 stats。 |

### 1.2 修改（均在契约 in-scope 内）

| 文件 | 行数（前→后） | 增删 | SHA-256（后） | 改动 |
|---|---:|---:|---|---|
| `YuanGuardHV/hv/control/control_device.c` | 6020→6058 | +63 −25 | `C9126750B18ED7AFC6FA9562D291680508E5C2D68B3D0E59E84E885C040F2781` | 行 27 include 改为 `common/yghv_hide_service.h`；`yghv_ctl_op_hidepage`（5241-5338）四个 arm 改为经 `yghv_hide_svc_exec`：构造 typed req（按字段名 gpa/va/pid/decoy）、`rc == BAD_REQ || rc < 0` fail-closed、投影原 o[] 槽位与 info。 |
| `YuanGuardHV/hv/features/yghv_regchan.c` | 402→418 | +29 −13 | `B070D3FE90C810C9A95758D34A270EF6C51D3213DF10FE0A558FAC937B80F5E7` | 行 29 include 改为 `common/yghv_hide_service.h`；`HIDE_PAGE`（159-180）/`UNHIDE`（182-195）改为经 service：arg0..arg3 按字段名 gpa/va/pid/decoy、out[0]=ok、out[1]=why、`rsp->reason` 仅在 rc 有效且 ok != 0 时 OK，否则 CALL_FAILED；不新增 registry 命令。 |
| `YuanGuardHV/build.bat` | 317→317 | +1 −1 | `1719B8E22FDFAD8BF89F515C02024BE613246F89A8C56DD5B25DACF9C5190379` | 仅 `HV_MODULES`（行 204）在 `features/yghv_hide` 后加 `features/yghv_hide_service`；默认配置未动。 |
| `plans/architecture-improvement/m5/command_metadata.json` | 3718→3718 | 107 行数值 | `D8D4A6CDC61F498D2FD978EA3143CB17E358E4F9AE67F3A850CC4D25E2466141` | 仅同步行号锚点（`*_line` 与 `evidence` 的 `file:line`）：脚本校验 107 处值差异全部是锚点、非锚点 0；op 数值/kind/mutability/context/auth 均未变。 |
| `YuanGuardHV/tests/run_source_checks.ps1` | 567→573 | +7 −1 | `D110B74DFE72C6B60D7C16A8A0825D18CFE8B09063D39461A599918138AE8163` | `$scripts` 末尾在 `etw_service_source_check.ps1` 之后加入 `hide_service_source_check.ps1`（无排除，计入 passes/selftests）。 |
| `YuanGuardHV/tests/README.md` | 256→257 | +2 −1 | `0D8F8FBE6E7AA5854A9F6A5EFED2DD413F3AD8C5E95E38D737FEC7E278F841E1` | 新增 `hide_service_source_check.ps1` 表行；底部统计改为 `scripts=51 passes=235 selftests=174`。 |
| `YuanGuardHV/tests/check_stats.txt` | 1→1 | +1 −1 | `83095399490FE0BAA78607C5DF6A9ECF552AB7720E0153BCAAA3A8F586612430` | 由过期值 `47/171/120` 更新为最新 `scripts=51 passes=235 selftests=174`（无尾换行，与 runner 写法一致）。 |
| `README.md` | 584→584 | +6 −6 | `EBB8F696C12BF1A19AD7DEE554F30ABC9984145643DE26CD655BABFF01DEF3ED` | 静态检查行、运行步骤、构建期检查器、测试说明、仓库树 tests 计数同步：53 个检查器 / 51 个计入 PASS / 235 PASS / 174 自检。 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182→182 | +1 −1 | `1FD215BDCBF1A893F44C023310DF242595ECC89A7C4D552A866989A7232AD3B4` | 静态检查行同步为 51 个源级脚本 / 235 PASS / 174 自检。 |
| `plans/architecture-improvement/m5/README.md` | 43→49 | +6 −0 | `6BDE41343BCF20B8EAF182B34AFF7E842E67E6E3732EF272AAAF8824C5DC3C13` | 增 `hide_service_model.py`、`test_hide_service_model.py` 行与运行命令；计数说明追加 HIDEPAGE 门禁、51 个变异、51/235/174 与 tests 53 个检查器。 |
| 本报告 | — | — | — | 实现与验证记录。 |

未改：`YuanGuardHV/hv/common/yghv_hide.h`（`67040422…BEBBB`，与备份一致）、`YuanGuardHV/hv/features/yghv_hide.c`（`7520F508…6F28`，与备份一致）、`control_ioctl.h`、`yghv_regchan.h`、`yghv_xpage.h`、ETW 相关实现/门禁/模型。`docs/CURRENT.md` 未覆盖；`emit_current.ps1` 只写到 `work/m5arch04/phase2-hide/CURRENT.md`。

### 1.3 关键行号（实际源码）

- IOCTL：`yghv_ctl_op_hidepage` 5241；`case YGHV_HIDE_OP_HIDE` 5255、`UNHIDE` 5283、`STATS` 5301、`COUNT` 5316、`default` 5331；dispatch 调用 5744（APC handler 5341，其后各 family 相应 +38）。
- registry：`yghv_rc_dispatch` 112；`case YGHV_RC_HIDE_PAGE` 159、`UNHIDE` 182、`APC_RUN` 197、`default` 208；`yghv_rc_callback` 225。
- build：`HV_MODULES` 行 204 现含 `features/yghv_hide` 后紧跟 `features/yghv_hide_service`。
- 新增 service：`yghv_hide_svc_exec` 定义 `yghv_hide_service.c:19`，四分支 32/42/49/58 行。

## 2. 实现语义与不变量

1. **单一所有者**：隐藏记录表、零页、计数器、ERESOURCE、IRQL 闸门、镜像/共享页守卫、grade、主/副表重映射与回读校验、失败回滚、`release_for_pid`/`release_all`/`init`/`teardown` 全部仍在 `yghv_hide.c`，未改一行；service 只做薄 facade。
2. **service**：`yghv_hide_svc_exec` 先判 `rsp==NULL`→BAD_REQ；零化 rsp；`req==NULL`→BAD_REQ；按 `req->op` 用 if/else 链（避免 `case YGHV_*_OP_*` 被 `op_table_check.ps1` 误判为 wire op）分派。HIDE 调 `yghv_hide_page(req->gpa, req->va, req->pid, req->decoy, &why)` 后依次填 `ok, why, count, zero_page, last_risk, xpage_last_stage` 并返回 `ok`；UNHIDE 调 `yghv_unhide_page(req->gpa, &why)` 填 `ok, why, count` 返回 `ok`；STATS 调 `yghv_hide_stats(&ins,&res,&fail,&live)` 填 `ok=1` 与四计数器返回 1；COUNT 填 `ok=1`、`count=yghv_hide_count()` 返回 1；其余 op/非法参数返回 `-1`，rsp 保持零化。service 无 static/global、无分配、无锁、无鉴权、无 trace、无 switch。
3. **IOCTL**：保留 `in_len < sizeof(in)`（40B）与 `out_len < 8*sizeof(UINT64)`（64B）两道 `STATUS_BUFFER_TOO_SMALL` 闸门与 `RtlCopyMemory`；按字段名填充 typed req（wire 结构为 gpa,va,decoy,pid，typed 请求为 gpa,va,pid,decoy）。四个 arm 均 `rc == YGHV_HIDE_SVC_BAD_REQ || rc < 0` → `STATUS_INVALID_PARAMETER`、info 0、不写 qword、不调用引擎（fail-closed；正常请求下不可达）。正常投影与旧代码逐 qword 相同：HIDE `o[0..5]=ok,why,count,zero_page,last_risk,xpage_last_stage` info 48；UNHIDE `o[0..2]=ok,why,count` info 24；STATS `o[0..3]=installs,restores,failures,live` info 32；COUNT `o[0]=count` info 8；全部 STATUS_SUCCESS；未知 op 仍 INVALID_PARAMETER + info 0 + 不写输出。
4. **registry**：`rsp->magic`/`rsp->reason` 初始化、PING/ETW/APC/default 分支未动；HIDE_PAGE/UNHIDE 均返回 STATUS_SUCCESS；`out[0]=(uint64_t)(uint32_t)srsp.ok`、`out[1]=srsp.why`，其余 4 槽保持 0（仍 2 qword 投影）；`rsp->reason = (rc == BAD_REQ || rc < 0 || srsp.ok == 0) ? CALL_FAILED : OK`，正常等价于 `ok ? OK : CALL_FAILED`，但 BAD_REQ/负 rc 与 ok==0 一律 fail-closed 到 CALL_FAILED(6) 且不写 BAD_OP、不增 `g_rc_rejects`。HIDE_PAGE 按字段名取 `arg0→gpa, arg1→va, arg2→pid, arg3→decoy`；UNHIDE 只取 `arg0→gpa`。registry 的共享 service 虽填满整个 HIDE rsp（含 4 个只读访问器 count/zero_page/last_risk/xpage_last_stage 的读取），但适配器只投影 ok/why，线上不变。
5. **鉴权与上下文**：IOCTL 仍由 dispatch 级 `yghv_control_ioctl_authorized`（owner/CR3/SeDebug）拦截，本 handler 未增删；registry 仍仅键 ACL/格式/重入/IRQL，未增 owner/CR3/SeDebug 检查；service 不做鉴权。
6. **未直接调用引擎**：两适配器已无任何 `yghv_hide_page/unhide_page/count/zero_page/stats/last_risk/init/release_all/teardown/release_for_pid` 或 `yghv_xpage_last_stage` 调用，也不再 include `yghv_hide.h`；`yghv_hide_service.c` 是唯一调用点，`yghv_hide.c` 内为定义与内部调用。
7. **数值/ABI 不变**：IOCTL family code 0x83D、`YGHV_HIDE_OP_*` 0/1/2/3、`yghv_ioctl_hidereq_t` 字段顺序与 40B、registry 6 个 cmd 枚举（HIDE_PAGE=3、UNHIDE=4）、reason 枚举（OK=0/CALL_FAILED=6/BAD_OP=4）、magic 0x59474331、请求 40B/回复 56B、`YGHV_HIDE_REASON` 0..14 均由门禁读真实头文件断言；`command_metadata.json` 只改行锚点。
8. **构建源列表**：`HV_MODULES` 是 build.bat 唯一源清单；新增 TU 仅在该行加入，默认 206+coexist+gnpt 配置未改。

## 3. 离线 parity 模型与测试

`hide_service_model.py` 是手写行为镜像（非编译执行证明）：`Engine` 逐步复刻 `yghv_hide.c` 的公开入口闸门（NOT_READY→IRQL→image_owner→section_backed→ERESOURCE 获取）、`_hide_page_locked` / `_unhide_page_locked`（页对齐、pid 0/4 拒绝、幂等、零页获取/分配失败、decoy 所有权、记录表满、grade 0/5/4→原因 10/14/12、拆分、记录原 entry、主/副表重映射、alt 失败回滚主表、回读校验失败回滚两表、UNHIDE 按原 flags/spa 恢复、restores/failures/installs/count/last_risk 更新）与 release_for_pid/release_all；并记录调用轨迹（公开 API 调用顺序与参数、重映射/回读/grade 等）以便逐项比对。`service_exec` 镜像新 service；`old/new_ioctl_hidepage`、`old/new_registry_hide` 镜像迁移前后适配器投影。

`test_hide_service_model.py` 共 45 条（42 条 parity + 3 条 `SourceGateTests`；m5 全套 107 条 = 45 hide + 26 ETW + 36 metadata）。42 条 parity 覆盖：
- service：BAD_REQ/NULL rsp/NULL req/未知 op（rsp 归零、引擎状态与调用不变）；HIDE 成功字段与调用顺序 `yghv_hide_page→count→zero_page→last_risk→xpage_last_stage`、幂等（不重分级/不重装）、23 种拒绝场景（ready/IRQL/gpa 0 与首页/pid 0 与 4/image_inside/section_backed/grade 1/2/3/5/4/分配失败/SPA=0/view 失败/decoy 未拥有/decoy 对齐为 0/记录表满/拆分失败/主表失败/副表失败+主表回滚/回读失败+两表回滚）、grade 留在 last_risk、分配失败时 last_risk 仍为 0xFFFFFFFF、已拥有 decoy 使用 decoy 但 zero_page 仍投影自有零页、alt/verify 回滚轨迹、UNHIDE 成功/字段清空/未隐藏·NOT_READY·IRQL·主/副表失败·回读失败、非对齐 gpa、原 entry/flags 保留、STATS/COUNT 字段与计数、复用 rsp 不残留旧字段、reserved 忽略、生命周期仍在引擎。
- IOCTL parity：HIDE/UNHIDE/STATS/COUNT 成功输出与 info 48/24/32/8、HIDE 线序≠结构体序（decoy 0xD00000 与 pid 0x44 互换即被引擎拒绝）、23 种 HIDE 拒绝与 7 种 UNHIDE 拒绝、grade/stage 投影、原 entry 恢复、混合序列（幂等、两页、STATS/COUNT、失败不改状态）、缓冲区边界矩阵（in_len 0/39/40/41/64 × out_len 0/63/64/65 × op 0..3，门不过时 out 原样且引擎零调用）、未知 op（4/0xFFFFFFFF/0x80000000/100）、BAD_REQ 与负 rc（-1/-2）fail-closed 且 poisoned rsp 不漏写。
- registry parity：HIDE_PAGE 成功（ok=1,why=0,out 其余 0,reason OK,rejects 0）与参数按名、幂等、UNHIDE 只用 arg0（arg1..3 垃圾值不影响）、23 种 HIDE 拒绝与 7 种 UNHIDE 拒绝均 `out=[0,why,0,0,0,0]`/CALL_FAILED/STATUS_SUCCESS/rejects 0、固定 6 槽/56B/40B/magic、未知 cmd(6/99/0xFFFFFFFF)→BAD_OP/INVALID/rejects 1、BAD_REQ/负 rc/ok==0 的 fail-closed 矩阵（含 rc=1,ok=1→OK 的对照）、混合序列。
- 跨通道：registry HIDE 后 IOCTL HIDE 的 count 可见、IOCTL STATS/COUNT 反映共享状态、registry UNHIDE 后再 UNHIDE→NOT_FOUND、同页跨通道 unhide 再 hide、release_for_pid/release_all 后另一通道即时可见。

说明：共享 service 使 registry 的 HIDE/UNHIDE 也调用 `yghv_hide_count/zero_page/last_risk/xpage_last_stage`（均为只读访问器）；registry 与跨通道 parity 断言状态与所有变更型调用（`yghv_hide_page`/`yghv_unhide_page`）一致，并单独断言 registry 忽略其投影。IOCTL parity 断言完整调用轨迹与状态完全一致。

限制：模型是手写推断，不证明编译器生成代码/真实 IRQL/并发；以源码门禁与离线模型为证，编译与实机需另行授权。

## 4. 真实 C 源码级门禁与负向变异

`python -B -X utf8 plans/architecture-improvement/m5/test_hide_service_model.py --check-source`（由 `YuanGuardHV/tests/hide_service_source_check.ps1` 调用）读取真实 `yghv_hide_service.h/.c`、`yghv_hide.h/.c`、`yghv_xpage.h`、`control_device.c`、`yghv_regchan.c/.h`、`control_ioctl.h` 与 `build.bat`；去注释后按函数/分支内容锚点解析（不依赖行号）。断言：
- service 结构字段顺序（REQ: op,reserved,gpa,va,pid,decoy；RSP: ok,reserved0,why,count,zero_page,last_risk,xpage_last_stage,installs,restores,failures,live）、SVC_OP 0..3、BAD_REQ 为 `((int)-1)`、原型、不 include 引擎头；无 static/分配/锁/鉴权/switch；NULL rsp 先返回、rsp 在零化后才写；四分支填充顺序与字段集合、HIDE 调引擎参数顺序 `req->gpa, req->va, req->pid, req->decoy`、各引擎读调用恰好一次、COUNT/STATS 只读各自字段、末尾 `return YGHV_HIDE_SVC_BAD_REQ;`。
- IOCTL：不 include `yghv_hide.h`、无直接引擎/`yghv_xpage_last_stage` 调用、仍含 `yghv_control_ioctl_authorized`；两道长度闸门与 copy-in、switch case 顺序、status 形状（1×SUCCESS + 5×INVALID_PARAMETER）、info 列表 `[0, 6*, 3*, 4*, sizeof]`；HIDE 投影 o[0..5] 与字段一一对应、UNHIDE o[0..2] 且不暴露零页/grade/stage/计数器/decoy/va/pid、STATS o[0..3] 且不暴露 ok/why/count/grade、COUNT o[0] 且不暴露其它字段；四 arm 的 BAD_REQ/负 rc→INVALID_PARAMETER；default 不调用 service、不写输出与 info。
- registry：不 include `yghv_hide.h`、无直接引擎调用、无 owner/CR3/SeDebug 鉴权 token；preamble 顺序与 6 个 case 存在；HIDE_PAGE：`arg0→gpa, arg1→va, arg2→pid, arg3→decoy`、out 仅槽 {0,1}、ok/why 投影、reason 精确三元式（含 BAD_REQ/负 rc/ok==0 三条件）、不出现 count/zero_page/last_risk/xpage_last_stage/installs/restores/failures/live/BAD_OP/rejects；UNHIDE：只用 arg0→gpa、out 仅槽 {0,1}、同映射式、不出现 arg1..3/va/pid/decoy/禁止字段；default 保持 BAD_OP/rejects/INVALID_PARAMETER。
- 引擎闸门（`yghv_hide.c`）：`yghv_hide_page` 内 NOT_READY→IRQL→ERESOURCE acquire→`yghv_hide_page_locked`→release→return ok 顺序且各恰好一次；`yghv_unhide_page` 同理；`yghv_hide_init` 仍 `ExInitializeResourceLite`；`yghv_hide_teardown` 仍先清 ready 再 `ExDeleteResourceLite`。
- 头文件/构建：`YGHV_HIDE_OP_*`=0/1/2/3、IOCTL 0x83D 控制码、`yghv_ioctl_hidereq_t` 字段序 op,_pad,gpa,va,decoy,pid；`YGHV_HIDE_REASON` 0..14 与 6 个引擎原型；`yghv_xpage_last_stage` 原型；`YGHV_REGCHAN_CMD` 0..5、`YGHV_REGCHAN_REASON` 0..8、REQ（magic,op,arg0..3）/RSP（magic,reason,out[6]）布局、magic 0x59474331u；`build.bat` HV_MODULES 含 hide/hide_service/etw/etw_service 且 service 在 engine 之后。

**负自测**：`SOURCE_MUTATIONS` 共 51 条，对真实源码文本做内存变异并断言门禁返回非空 findings；锚点缺失亦判 FAIL。覆盖：service 投影交换/丢字段/ok 不取 verdict/why 常量/STATS 交换/COUNT 失败/去零化/fallthrough 成功/NULL 分支/静态状态（13）；IOCTL o[0]↔o[1]、o[2]↔o[3]、o[4]↔o[5]、info 6→5/3→4/4→3/1→2、decoy/pid 位置对拷、op 映射错、STATS 交换、BAD_REQ 状态弱化/守卫删除、直调 `yghv_hide_page`、default 改 SUCCESS、长度闸门弱化（14）；registry out 交换、arg 映射交换、OK/CALL_FAILED 反转、降级 BAD_OP、丢 BAD_REQ/负 rc 守卫、多暴露 count/zero_page、未零化 sreq、直调引擎、UNHIDE arg1、UNHIDE out[1] 取 count、UNHIDE 映射反转/丢守卫、default 改 CALL_FAILED（14）；引擎 IRQL 闸门移除、ERESOURCE acquire 移除、UNHIDE IRQL 移除、teardown 不删资源（4）；wire 常量 HIDE_OP_STATS/RC_HIDE_PAGE/HIDE_EXEC_RISK 漂移、BAD_REQ 改 0、HV_MODULES 漏模块（6）。

**TEMP 副本负控（实际文件，工作区 C 只读）**：`work/m5arch04/phase2-hide/mutation_probe.py` 把真实 C/头/门禁/Python 复制到系统 TEMP 镜像 `C:\Users\Administrator\AppData\Local\Temp\yghv_hide_negctl_gzfhfpo3`，基线门禁 exit 0；逐个改镜像内真实文件后运行 `hide_service_source_check.ps1` 并恢复，结果 `work/m5arch04/phase2-hide/negctl/mutation_probe_results.json` / `.log`，probe exit 0 `ALL_CAUGHT=True`：

| 镜像内变异 | 门禁退出码 | 首条 finding |
|---|---:|---|
| M1 `control_device.c` HIDE `o[4]/o[5]` 交换 | 1 | `[FAIL] IOCTL HIDE projection: missing or out of order: o[4] = srsp.last_risk;` |
| M2 `control_device.c` HIDE `info = 6*` → `5*` | 1 | `[FAIL] IOCTL: info length constants drifted: ['0', '5 * sizeof(UINT64)', '3 * sizeof(UINT64)', '4 * sizeof(UINT64)', 'sizeof(UINT64)']` |
| M3 `yghv_regchan.c` HIDE_PAGE OK↔CALL_FAILED 反转 | 1 | `[FAIL] registry HIDE_PAGE: missing or out of order: ? YGHV_REGCHAN_CALL_FAILED : YGHV_REGCHAN_OK;` |
| M4 `control_device.c` pid/decoy 按位置对拷 | 1 | `[FAIL] IOCTL HIDE projection: missing or out of order: sreq.pid = (uint64_t)in.pid;` |
| M5 `yghv_regchan.c` 重新直接调用 `yghv_hide_page` | 1 | `[FAIL] yghv_regchan.c: direct hide engine call found` |
| M6 `yghv_hide.c` 移除 ERESOURCE acquire | 1 | `[FAIL] yghv_hide.c hide_page gates: missing or out of order: ExAcquireResourceExclusiveLite(&g_hide_lock, TRUE);` |

（末次基线恢复后 exit 0；工作区 `yghv_hide.c`/`control_device.c`/`yghv_regchan.c` 未被变异。）

## 5. 实际执行的命令、输出与退出码

日志均在 `work/m5arch04/phase2-hide/logs/`（`*.log`、`*.exit.txt`），stats 在 `work/m5arch04/phase2-hide/src_stats.txt`，负控在 `work/m5arch04/phase2-hide/negctl/`。

| # | 命令 | 退出码 | 实际输出（摘要） | 日志 |
|---|---|---:|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/hide_service_source_check.ps1` | 0 | `[PASS] HIDE service source gate: real C projections/info/reason/mapping/fail-closed/lock-IRQL and 51 negative self-test mutations hold` | `logs/hide_gate_ps.log` |
| 2 | `python -B -X utf8 plans/architecture-improvement/m5/test_hide_service_model.py --check-source` | 0 | `[PASS] HIDE typed service source gate: real C service/adapters projection, info, reason, mapping, fail-closed, engine lock/IRQL and 51 mutations all hold` | — |
| 3 | `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p test_hide_service_model.py` | 0 | `Ran 45 tests in 3.456s` / `OK`（42 parity + 3 SourceGateTests） | — |
| 4 | `python -B -X utf8 -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` | 0 | `Ran 107 tests in 10.148s` / `OK`（45 hide + 26 ETW + 36 metadata） | — |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-hide/src_stats.txt` | 0 | `[RUN] hide_service_source_check.ps1` → `[PASS] HIDE service source gate: ... 51 negative self-test mutations hold`；`check stats: scripts=51 passes=235 selftests=174`；docs 二次 PASS；`ALL SOURCE CHECKS PASS`（日志 489 行，PASS 255 / FAIL 0） | `logs/run_source_checks.log`、`logs/run_source_checks.exit.txt`；`src_stats.txt`=`scripts=51 passes=235 selftests=174` |
| 6 | `python -B -X utf8 plans/architecture-improvement/m5/command_metadata_model.py --check`；`powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1` | 0 / 0 | 63 families/221 ops/6 registry commands 全部 PASS；`[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)` | — |
| 7 | 单点门禁：`op_table_check.ps1`、`layer_dep_check.ps1`、`tu_export_check.ps1`、`ioctl_output_bounds.ps1`、`etw_service_source_check.ps1`、`eol_check.ps1` | 均 0 | op table 89 defines/86 case labels；layer dep 263 includes 无跨层；tu export PASS；output bounds PASS；ETW gate 21 mutations PASS；EOL 0 mixed | — |
| 8 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `logs/validate_plan.log` |
| 9 | `$env:YGHV_CHECK_STATS='work/m5arch04/phase2-hide/src_stats.txt'; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `logs/docs_check.log` |
| 10 | `$env:YGHV_CHECK_STATS='YuanGuardHV/tests/check_stats.txt'; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | 同上 PASS（工作区 `tests/check_stats.txt` 已同步为新值；不设环境变量时 docs_check 默认读 TEMP 统计路径并打印 SKIP） | — |
| 11 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` + self-test PASS | `logs/source_citation_check.log` |
| 12 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-hide/CURRENT.md` | 0 | 写出 `work/m5arch04/phase2-hide/CURRENT.md`（只读采集；未覆盖 `docs/CURRENT.md`，未改镜像） | `logs/emit_current.log`、`CURRENT.md` |
| 13 | `python -B -X utf8 work/m5arch04/phase2-hide/mutation_probe.py` | 0 | 基线 0 → M1..M6 全部 exit 1 被捕获 → 末次基线 0；`ALL_CAUGHT=True` | `negctl/mutation_probe_results.json`、`negctl/mutation_probe.log` |
| 14 | `python -B -X utf8 work/m5arch04/phase2-hide/sync_metadata_anchors.py`（dry-run/`--write`）及 `verify_metadata_sync.py` | 0 | 107 行锚点值改动；非锚点差异 0 | `logs/diff_stats.log` |

## 6. 备份、回退与未做的事

- 改动前备份：`work/m5arch04/phase2-hide/backup/`（12 个文件：`yghv_hide.h`、`yghv_hide.c`、`control_device.c`、`yghv_regchan.c`、`build.bat`、`run_source_checks.ps1`、`tests/README.md`、`tests/check_stats.txt`、`README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`m5/README.md`、`m5/command_metadata.json`，以及 `manifest.sha256`）。
- 回退：从备份恢复上述被改文件（文件名 `路径/斜杠→__`）；删除 5 个新增文件（`yghv_hide_service.h/.c`、`hide_service_model.py`、`test_hide_service_model.py`、`hide_service_source_check.ps1`；本报告与 work/ 证据可保留）；runner/文档计数随恢复回到 50/234/173，`tests/check_stats.txt` 回到 47/171/120；之后重跑 `validate-plan`/`docs_check`/`source_citation_check`/`emit_current`。
- 未做（按任务边界）：构建/编译/链接/签名/部署/驱动加载卸载/设备 IOCTL 或 registry 操作/重算镜像 hash/改写 manifest/commit/push/改 `.gitignore`；未改 ETW 既有实现与门禁；未改 `yghv_hide.h`、`yghv_hide.c`、`control_ioctl.h`、`yghv_regchan.h`、`yghv_xpage.h`。
- 未证实：真实编译的告警/链接（本任务明确不构建）、`-Werror` 下的 C 兼容性、真实 IRQL/并发/注册表 ACL；C 语义以真实源码门禁 + 离线模型为证，编译与实机验证需另行授权。
- 范围说明：`docs/QUICKSTART.md` 不存在，旧计数只在归档 `docs/archive/v0.4.3/QUICKSTART.md`；`docs/CURRENT.md` 与 `plans/architecture-improvement/README.md` 不在 t2 in-scope，未改。
- 本轮未执行 commit/push；工作区中其他既有未提交改动不属于本任务。

