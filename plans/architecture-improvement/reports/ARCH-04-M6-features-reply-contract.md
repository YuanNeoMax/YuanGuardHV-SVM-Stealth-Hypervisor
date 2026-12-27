# ARCH-04 M6 features/ 域迁移回复契约

> 状态：**DRAFT（草案）** —— 本文档只定义基准、不变量与验收方法，供用户过目确认后才动源码。本轮不改任何既有文件、不跑门禁/构建。
> 范围：YuanGuardHV `hv/features/` 域迁移（M6 第三轮，接 protect.c 拆分、control/ 域迁移之后）。
> 基准出处：`plans/architecture-improvement/reports/ARCH-04-M5-device-20261226.md` §4.1/§4.2/§5/§9.7.2（golden 读数采自镜像 AE6F2F6F…/340,864，见该文 :185）。当前部署为 bin == C:\yghv_pa.sys == 36B23BA9FD35675B1EED192A1BAF1FA4720620006D48397D362FFB9D312B5516 / 339,840 字节（二者逐字节一致）；迁移前须在当前镜像上重采一份基线（§4）。

## 1. 目的与范围

features/ 域迁移是纯移动/拆分类改动：函数体、投影、错误码语义都不允许变化，只允许归属文件与链接性变化。契约的唯一目的是给「拆分前后所有对外回复逐项一致」提供可比对的基准。

验收原则（`plans/architecture-improvement/README.md:786`）：**公共符号/ABI、IOCTL/op 数字、golden 回复、错误码不变；相关静/离线/实机证据通过；依赖来自声明和调用图；行数只报告**，不作验收标准（同文 :794 明确取消行数硬阈值）。

在范围内：`hv/features/` 的 ETW / HIDEPAGE / APC / WIN / PROC / INJECT / PT 各域引擎与 typed service，以及 registry 通道（yghv_regchan）的回复投影。
不在范围内：行为改动、新功能、鉴权矩阵/协议版本/registry 生命周期等 M5 遗留项（是否并入见 §6-Q5）、`yghv_hv.cpp`/ASM/VPD 热路径。

## 2. golden 回复基准表

### 2.1 IOCTL 各族线格式

出处：M5 §4.1（`ARCH-04-M5-device-20261226.md:44-61`）与 §9.7.2（同文 :183-188）；投影常量出处 `YuanGuardHV/tests/README.md:32-34`；op 常量出处 `YuanGuardHV/hv/common/control_ioctl.h`。

ETW（IOCTL code 0x83C，control_ioctl.h:1520-1521；op 表 control_ioctl.h:1528-1531）：

| op | 名 | 回复长度 | 字段（qword 序） | 错误路径 |
|---|---|---|---|---|
| 0 | QUERY | 24 B（3q） | o0=flags(实测 0x2065)、o1=reason、o2=last_status | badop=4 → winerr 0x57（STATUS_INVALID_PARAMETER）；短输入 8B/短输出 16B → winerr 0x7A（STATUS_BUFFER_TOO_SMALL） |
| 1 | CLEAR | 64 B（8q） | before、after、changed、reason、queries、updates、restores、entry_va | 同上 |
| 2 | RESTORE | 64 B（8q） | 同 CLEAR（changed=0：会话 bit0x10 本就未置位） | 同上 |
| 3 | STATS | 32 B（4q） | updates、queries、restores、last_reason | — |

HIDEPAGE（IOCTL code 0x83D，control_ioctl.h:1522-1523；op 表 control_ioctl.h:1534-1537；请求 `yghv_ioctl_hidereq_t` 40 B，control_ioctl.h:1566-1573）：

| op | 名 | 回复长度 | 字段（qword 序） | 错误路径 |
|---|---|---|---|---|
| 0 | HIDE | 48 B（6q） | ok、why、count、zero、last_risk、stage | 缺 va/pid → ok=0 why=2 count=0 zero=0 last_risk=0xFFFFFFFF stage=0；badop=4 → 0x57；短输入 32B → 0x7A |
| 1 | UNHIDE | 24 B（3q） | ok、why、count | 不存在 gpa → ok=0 why=4 count=0 |
| 2 | STATS | 32 B（4q） | installs、restores、failures、live | — |
| 3 | COUNT | 8 B（1q） | live | — |

APC（IOCTL code 0x83E，control_ioctl.h:1524-1525；op 表 control_ioctl.h:1540-1541）：

| op | 名 | 回复长度 | 字段（qword 序） | 错误路径 |
|---|---|---|---|---|
| 0 | RUN | 64 B（8q） | reason、tid、rip_after、seen、gui、frozen_skip、o6=0、o7=0 | rip=0/pid=0 → reason=2（BAD_ARG）tid=0 rip_after=0 全零；badop=5 → 0x57；短输入 16B → 0x7A |
| 1 | STATS | 32 B（4q） | attempts、ok、no_gui、frame_fail | — |

WIN（op 表 control_ioctl.h:1494-1497；回复头 8 qword，control_ioctl.h:1492）：

| op | 名 | 回复长度 | 字段 | 错误路径 |
|---|---|---|---|---|
| 0 | SET | 64 B（8q） | ok@o[0]、err@o[1]、affinity@o[2]（回显 hwnd） | 各 op 回显自己的 `YGHV_WIN_E_*` 码 |
| 1 | GET | 64 B（8q） | 同 SET | 同上 |
| 2 | STATS | 64 B（8q） | o0..o5 = sets/gets/refused/verify_fail/no_gui/init_ok，o6=posts、o7=last_affinity（`yghv_win.c:310-315`、`:335-336`） | — |
| 3 | POST | 64 B（8q） | 各自 `YGHV_WIN_E_*` 码、回显 hwnd | NO_EXPORT(2) 为环境级 |
| 9 | badop | 64 B（8q） | — | winerr=87 |

注：M5 §5 曾记录旧现象「WIN 全 op 回复 `[0,4,0,4,0,0,0,0]`」（report:90），已由 §9.3 dispatch 请求快照 + 客户端偏移修复（report:152-156）；契约以修复后读数为准。遗留 verify_fail / NO_EXPORT(2) / init_ok=1 属 win32kfull 环境项（report:169-173），列入 §6-Q6。

### 2.2 registry 通道线格式

出处：M5 §4.2（report:63-75）与 §9.7.2（report:186）；结构体 `YuanGuardHV/hv/common/yghv_regchan.h:79-92`；投影 `YuanGuardHV/hv/features/yghv_regchan.c:112-223`。

- 请求 40 B：magic(4) + op(4) + arg0..arg3（8×4）（yghv_regchan.h:79-86）；值名 `cmd`（yghv_regchan.h:72）。
- 回复恒 56 B：magic(4) + reason(4) + out[6]（yghv_regchan.h:88-92）；值名 `rsp`（yghv_regchan.h:73）。
- magic = 0x59474331（'YGC1'，yghv_regchan.h:76）。BAD_MAGIC / BAD_SIZE（40B 以外）无回复——驱动忽略、不写 rsp（report:75）。
- reason 0..8（yghv_regchan.h:103-113）：0 OK、1 NOT_STARTED、2 BAD_MAGIC、3 BAD_SIZE、4 BAD_OP、5 IRQL、6 CALL_FAILED、7 NO_REPLY、8 REENTRANT。

| cmd | 名 | out[6] 投影 | reason 语义 |
|---|---|---|---|
| 0 | PING | out0=1（protocol version）、out1=6（ops_known = YGHV_RC_APC_RUN+1，yghv_regchan.c:119） | 0 |
| 1 | ETW_QUERY | out0=flags、out1=reason_field | 0 / CALL_FAILED；坏 req → BAD_OP |
| 2 | ETW_APPLY | out0=before、out1=after、out2=changed、out3=reason、out4=queries、out5=updates（yghv_regchan.c:148-153） | 0 / CALL_FAILED；arg0=0 clear、1 restore |
| 3 | HIDE_PAGE | 仅 2 槽：out0=ok、out1=why（yghv_regchan.c:175-176） | OK↔CALL_FAILED（yghv_regchan.c:177-178） |
| 4 | UNHIDE | 仅 2 槽：out0=ok、out1=why | OK↔CALL_FAILED（yghv_regchan.c:192-193） |
| 5 | APC_RUN | 仅 3 槽：out0=simple(1/0)、out1=tid、out2=why（raw engine reason 0..10，yghv_regchan.c:214-216） | reason!=0 → OK，否则 CALL_FAILED（yghv_regchan.c:217-218） |
| 99 | BAD_OP | 全 0 | 4（BAD_OP，report:74） |

回复写入只在 PASSIVE：POST 通知在抬高 IRQL 时以 reason=5（IRQL）拒绝、不写回复（yghv_regchan.c:345-355）。

### 2.3 子 op 基准

出处：M5 §5（report:85-90）；op 常量出处 control_ioctl.h。

- **PROC 17 项（op 0..16）**：SNAPSHOT、QUERY、PROT、SUSPEND（arg0=1 suspend / 0 resume）、TERM、OFFSETS、SIG、THREADS、TOKEN、HIDE、GUARD、GUARD_STATS、DISGUISE、ESCALATE、HIDE_THREAD、NOTIFY、TOKFIELDS。op 表 control_ioctl.h:881-889，常量 control_ioctl.h:920-933（QUERY=1、HIDE=9、GUARD_STATS=11、HIDE_THREAD=14）。回复布局与实测字段以 report:87 为准（SNAPSHOT 120 条目、PROT old/verify/want、SIG selftest_ok、GUARD_STATS events/registration、ESCALATE privileges enabled/total、NOTIFY 事件流、TOKFIELDS oracle RID=12288 + 字段偏移）。
- **INJECT 9 项（op 0..8）**：ALLOC、WRITE、FREE、THREAD、APC（op=4，control_ioctl.h:1101）、STATS（op=5，control_ioctl.h:1102）、CTX、HIJACK、EARLY。APC/CTX/HIJACK/EARLY 当前仅实测到 op 级拒绝（bad size，report:88），成功路径 golden 未采（§6-Q3）。
- **PT 14 项**：STATS（op=4，control_ioctl.h:1204）、CR3、TREE、MAP、PAGES、REV、BITS、SELFMAP、TLBF、CANMERGE、XGRADE、SHADOWDIFF、SPLIT、MERGE。拒绝码语义注释 control_ioctl.h:1347-1411（SPLIT reason 0=split performed / 4=NTSTATUS；MERGE reason 0=merged）。SPLIT/MERGE（mutating）与 SHADOWDIFF armed 场景未实测（report:89）。
- **WIN 4 项**：SET/GET/STATS/POST（control_ioctl.h:1494-1497），见 §2.1。

## 3. 不变量清单

1. **公共符号/ABI 与函数签名不变**：`yghv_proc_dispatch`（`yghv_proc.h:39` / `yghv_proc.c:2260`）、`yghv_inject_dispatch`（`yghv_inject.h:154` / `yghv_inject.c:1070`）、`yghv_pt_dispatch`（`yghv_pt.h:106` / `yghv_pt.c:686`）、`yghv_win_dispatch`（`yghv_win.h:73` / `yghv_win.c:250`）、`yghv_etw_svc_exec`（`yghv_etw_service.h:52` / `yghv_etw_service.c:14`）、`yghv_hide_svc_exec`（`yghv_hide_service.h:58` / `yghv_hide_service.c:19`）、`yghv_apc_svc_exec`（`yghv_apc_service.h:57` / `yghv_apc_service.c:19`）、`yghv_ctl_op_*`（`control_protect.c:22` 起、`control_mem.c:70` 起）逐字不变。
2. **IOCTL/op 数字不变**：device type 0x5947（control_ioctl.h:20）、IOCTL code 0x800..0x83F、族内 op 常量（control_ioctl.h:1528-1541、1494-1497）；registry cmd 0..5、magic 0x59474331、reason 0..8（yghv_regchan.h:76/:95-113）。
3. **golden 回复逐字节不变**（§2）：回复长度、qword 次序、字段语义不变；错误码不变——winerr 0x57/0x7A、`YGHV_WIN_E_*`、registry reason 0..8、NTSTATUS 语义。
4. **buf 复用语义不变**：METHOD_BUFFERED 输入输出共享同一缓冲区（control_ioctl.h:7）；handler 写回复前必须先快照请求——先例：`yghv_win.c` dispatch 先 `RtlCopyMemory(&reqCopy, in, sizeof reqCopy)` 再清零输出、switch 用 reqCopy（M5 §9.3，report:154-155）。迁移后每个 adapter 保持「先拷贝请求、后写回复」顺序，且回复只写 `[0, info)` 范围。
5. **yghv_ctl_req_t typedef 移动先例**：该类型原只定义在 control_device.c，2026-12-26 M6 拆分移入 `control_ioctl.h:5-16` 供 control_protect.c / control_mem.c 复用，**字段列表、buf 复用语义保持不变**（注释明言，control_ioctl.h:5-7）。features/ 迁移沿用同一口径：只许移动声明/定义位置，不许改字段、顺序或语义。
6. **static/非 static 兼容的模型正则先例**：迁移允许链接性变化（先例：control/ 域迁移后 `control_protect.c:22` 的 `NTSTATUS yghv_ctl_op_set_target(...)` 为非 static，而 control_device.c 内同类 op 仍为 static），因此模型/门禁的函数定义锚点必须同时匹配 `static` 与非 `static` 两种写法（现状对照：`plans/architecture-improvement/m5/test_apc_service_model.py:1961` 变异锚点用 `static NTSTATUS yghv_ctl_op_apc(`，与非 static 的 control_protect.c:22 并存）；反向约束不变——typed service 必须无 static、无状态（`test_etw_service_model.py:988`、`test_apc_service_model.py:1184` 对 service.c 的 `\bstatic\b` 断言）。
7. **引擎锁/IRQL 闸门位置与语义不变**：hide 的 ERESOURCE@PASSIVE 与 IRQL 闸留在 `yghv_hide.c`（`g_hide_lock` yghv_hide.c:130、初始化 :236-241、locked 核心 :274/:516、入口 :884 前后分层；门禁断言「引擎 ERESOURCE/IRQL 闸门仍在 yghv_hide.c」tests/README.md:33）；regchan 的 PASSIVE 回写闸与 reason=5 拒绝不变（yghv_regchan.c:345-355）；apc 的拒绝顺序（IRQL、pid 0/4、self、非 user RIP）不变（yghv_apc.c:7）。
8. **trace 生命周期不变**：`yghv_trace` / `yghv_trace_u64` 签名不变、init/close 由 main.c 独占（M5 §9.7.1，report:178-181）；拆分只许调用点随文件移动，不许改语义。
9. **行数只报告不作验收**（plans/README.md:786、:794）。

## 4. 验收方法

流程：**拆分前基准采集 → 拆分 → 同参重采 → 逐字节比对 → 静态门禁全绿**。

1. **基准采集（拆分前）**：在当前部署镜像（36B23BA9…/339,840）上复用 `work/device-arch04/ioctl_channels.ps1`、`registry_channels.ps1`、`win_probe.ps1`、`target_gui.ps1` 与子 op 脚本同参重跑，把每个回复的原始字节（长度 + hex）落盘为 baseline；M5 §4.1/§4.2/§5/§9.7.2 读数作对照表。
2. **拆分**：每片一个责任边界，保留行为基准快照，按片回退（plans/README.md:788）。
3. **同参重采**：拆分后同配置重跑同一脚本组，逐字节比对长度与字段。计数器/地址类动态字段（queries/updates/restores 递增、entry_va、tid、rid、目标 pid）按「字段位置与语义不变」比对，不比对字面值。
4. **错误路径比对**：badop（winerr 0x57）、短输入/短输出（winerr 0x7A）、坏参（HIDE why=2、UNHIDE why=4、APC reason=2）、registry BAD_OP=4 / BAD_MAGIC / BAD_SIZE 无回复、IRQL=5 拒绝路径逐项复测。
5. **静态门禁（全绿且 [FAIL] 计数 = 0）**：`YuanGuardHV/tests/ioctl_parity.ps1`、`ioctl_buffer_size.ps1`、`ioctl_output_bounds.ps1`、`op_table_check.ps1`、`command_parity.ps1` 全部 exit 0；`run_source_checks.ps1` 全绿（基线口径 52 脚本 / 264 PASS / 203 自检，tests/README.md:258）。判定看日志 [FAIL] 计数是否为 0，不只看退出码。
6. **typed service 源码级门禁随锚点更新后重跑全过**：etw 21 变异 / hide 51 变异 / apc 134 变异负自测全部被捕获（tests/README.md:32-34）。
7. **文档门**：`docs_check.ps1` 前置设 `$env:YGHV_CHECK_STATS`（本轮口径 `work\m5arch04\phase2-channel\verify\check_stats.txt`）；捕获输出用 `-File` 子进程或 `Start-Transcript`，Write-Host 不进管道。
8. **引用校验**：`source_citation_check.ps1` 校验本文档 file:line 引用；拆分导致行号漂移时按 M5 §9.7.1 先例做行号同步并留同步记录。

## 5. 待迁移目标清单（features/ 按域分组）

### A. ETW 域
- 文件/函数簇：`yghv_etw.c`（引擎 yghv_etw_query/apply/stats；计数 Interlocked，yghv_etw.c:364-408）+ `yghv_etw_service.c:14`（无状态投影）。
- 契约面：IOCTL 0x83C 三 op 投影（control_device.c:3234/3250/3269）+ registry cmd 1/2（yghv_regchan.c:125/142）。
- 风险：IRQL 闸（yghv_etw.c:353/:426）；reason↔YGHV_ETW_OK 映射（yghv_regchan.c:133-134）；计数单调递增语义。

### B. HIDEPAGE 域（高风险）
- 文件/函数簇：`yghv_hide.c`（locked 核心 yghv_hide_page_locked :274、yghv_unhide_page_locked :516、release_for_pid :607、release_all :636、teardown :709、入口 yghv_hide_page/yghv_unhide_page :884/:884 附近）+ `yghv_hide_service.c:19`。
- 契约面：IOCTL 0x83D 4 op 投影（control_device.c:3313/3337/3354/3369）+ registry cmd 3/4（yghv_regchan.c:174/189）。
- 风险：ERESOURCE `g_hide_lock`@PASSIVE（yghv_hide.c:130；FastMutex 抬 IRQL 教训注释 :91-128）；locked/unlocked 分层；零页与 view 所有权（yghv_view_own_frame）；与 protect.c 的 NPT split/merge 联动（alloc-origin + unhide merge 回收，report:140-144）；`YGHV_HIDE_SPA_MASK` 校验口径（report:149）。门禁断言闸门必须留在 yghv_hide.c（tests/README.md:33）。

### C. APC 域
- 文件/函数簇：`yghv_apc.c`（yghv_apc_run/run_simple/stats；拒绝顺序 yghv_apc.c:7、IRQL reason :236、freeze/resume）+ `yghv_apc_service.c:19`。
- 契约面：IOCTL 0x83E（control_device.c:3410/3435）+ registry cmd 5（yghv_regchan.c:207）。
- 风险：pid 低 32 位截断口径（(uint32_t)req->arg0 不预检，tests/README.md:34）；tid/why 语义（raw engine reason 0..10）；KAPC 生命周期（kernel/rundown 例程递减计数）。

### D. WIN 域
- 文件/函数簇：`yghv_win.c`（yghv_win_dispatch :250、set :142、get :193、post :225、stats :307）。
- 契约面：IOCTL win 4 op（调用点 control_mem.c:590，域迁移后；M5 记录的 control_device.c:1882 为迁移前口径）。
- 风险：PASSIVE dispatch（yghv_win.c:169）；非递归锁注释（:13）；win32kfull 导出解析环境项（report:169-173）；请求快照语义不可回退（report:154-155）；客户端 yghv_ctl.ps1 qword 偏移与驱动布局耦合（report:155）。

### E. PROC 域
- 文件/函数簇：`yghv_proc.c`（yghv_proc_dispatch :2260；notify 回调 :167/:207/:230/:248；snapshot :479、query :664、set_prot :724、suspend :768、term :825、threads :948、token :1071 等）。
- 契约面：IOCTL proc 17 op（control_device.c:3148）。
- 风险：KSPIN_LOCK 通知环（yghv_proc.c:118-142，回调上下文 IRQL 不定）；PASSIVE 全域假设（:25）；快照遍历上界 4096 节点（:433-440）；EPROCESS.ProcessLock push lock 取舍注释（:1141）。

### F. INJECT 域
- 文件/函数簇：`yghv_inject.c`（yghv_inject_dispatch :1070、alloc :162、write :208、free :246、thread :283、apc :353、ctx :614）。
- 契约面：IOCTL inject 9 op（control_device.c:3182）。
- 风险：PASSIVE only（yghv_inject.c:19）；APC kernel/rundown 例程计数（:334-349）；map 域委托（yghv_map_dispatch，yghv_inject.c:1136 / yghv_map.c:1504）；「map op 必须在 memset 前返回」顺序注释（:1100-1113）。

### G. PT 域
- 文件/函数簇：`yghv_pt.c`（yghv_pt_dispatch :686、cr3_of :70、tree :102、map :267、pages :334、reverse :571、stats :1540）。
- 契约面：IOCTL pt 14 op（control_device.c:3471）。
- 风险：PASSIVE-only split/merge/reclaim 门（yghv_pt.c:1097/:1228/:1370-1383）；reverse walk 链深（rev_pt/rev_pd/rev_pdpt/rev_pml4 :397-571）；拒绝码语义（control_ioctl.h:1347-1411）。

### H. registry 通道域（高风险）
- 文件/函数簇：`yghv_regchan.c`（callback :239、dispatch :112、write_response :79、start :371、stop :411、stats :420）+ `yghv_regchan.h`。
- 契约面：40B/56B 线格式、cmd 0..5、reason 0..8、out[6] 投影（§2.2）。
- 风险：CmRegisterCallbackEx POST 于调用者 IRQL，PASSIVE 闸与 reason=5 拒绝（yghv_regchan.c:345-355）；每 CPU 重入深度 Interlocked（:60-69）与 reenters/rejects 计数语义；PRE/POST 信息块生命周期（:233-235/:266）；OK↔CALL_FAILED 映射逐 cmd 不同（:133/:154/:177/:192/:217）。

其余 features/ 文件（yghv_cid/crypto/fail/integrity/obguard/safe/sections/sig/unload_trace/vprobe/tlb/pmem/xpage/guard/port/map/channel/auth/sentry/pe/sync/offsets）不在首批范围；迁移时同样受 §3 不变量约束，另行补契约小节。

## 6. 开放问题（需用户拍板）

- **Q1 迁移顺序/粒度**：三 typed-service 族（ETW/HIDEPAGE/APC）的适配器与引擎是否整体下移 features/，还是先移 dispatch 外壳、引擎留原位？按「每次迁移一个责任边界」（plans/README.md:788）建议每域一片，先 A/B/C（已有 typed service 门禁护航）后 D–H。
- **Q2 golden 比对口径**：动态字段（计数递增、entry_va、tid、rid、pid）按字段语义比对即可，还是要求静态字段逐字节全等？本文档默认前者（§4.3）。
- **Q3 未采基线项**：PT SPLIT/MERGE（mutating）、SHADOWDIFF armed 场景、INJECT APC/CTX/HIJACK/EARLY 成功路径、hide 成功路径读回/写丢弃细节（report:80-89/:134）——迁移前补采 golden，还是标注「未采基线，迁移期仅静态+回归比对」？涉及是否允许实机采集（本轮未跑任何设备操作）。
- **Q4 链接性变化许可**：确认「允许 static↔extern 链接性变化、禁止签名/语义变化」（§3-6），模型正则按 static/非 static 兼容维护。
- **Q5 M5 遗留项归属**：每通道鉴权与可执行 op 集合、registry 生命周期（注销后清理易失请求/回复）、协议版本/能力位（report:132-135 与 M5 阶段记录均列为未实施）——并入本次 features/ 契约，还是维持现状、本契约只锁「现有行为不变」？
- **Q6 环境级遗留项口径**：WIN verify_fail / NO_EXPORT(2) / init_ok=1（report:156/:169-173）作为「已知环境差异」写入契约容忍清单，还是作为待修缺陷单列？建议前者并注明不阻断。
- **Q7 基线镜像**：golden 读数采自 AE6F2F6F…/340,864（report:185），当前部署 36B23BA9…/339,840。迁移前在当前镜像重采基线（推荐），还是沿用 M5 读数加差异说明？
- **Q8 行数报告格式**：迁移记录中是否需要前后行数对照表（只报告不验收）？

---
引用行号以 2026-12-26 当前树为准；拆分后引用失效由 source_citation_check 提示并按先例做行号同步。
