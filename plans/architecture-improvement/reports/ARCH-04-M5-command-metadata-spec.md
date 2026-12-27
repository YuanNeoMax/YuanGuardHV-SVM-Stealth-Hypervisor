# ARCH-04 M5 — 命令元数据清单与契约规格

- 任务：t1 / requirements / attempt 8353af2c-55f2-45a7-885f-818fe4469e39
- 状态：只读规格报告；未修改任何源码，未构建、未部署、未操作设备。
- 实读基线（2026-12-25）：YuanGuardHV/hv/control/control_device.c（6021 行）、YuanGuardHV/hv/common/control_ioctl.h（1561 行）、YuanGuardHV/hv/features/yghv_regchan.c（390 行）、YuanGuardHV/hv/common/yghv_regchan.h（149 行）。
- 证据规则：本文所有行号/数值均来自本轮 read 或 grep 的实读输出；未读文件/函数不写成事实，统一标注“未证实/头文件注释，未读实现”。

## 1. 契约结论（给下游静态门禁与离线模型）

1. 设备控制面走单一入口 yghv_control_dispatch_ioctl（control_device.c:5374-5756），按 DeviceIoControl.IoControlCode 分发；主 switch 在 5432-5716，default 返回 STATUS_INVALID_DEVICE_REQUEST（5713-5715）。
2. control_ioctl.h 共定义 63 个 IOCTL_YGHV_* 控制码（函数号 0x800..0x83E，连续覆盖；见 §4），全部为 YGHV_IOCTL_DEVICE_TYPE=0x5947、METHOD_BUFFERED、FILE_ANY_ACCESS；主 switch 覆盖全部 63 个名字（其中 MEM_READ/MEM_WRITE 共用一个 case 体，5432-5433/5523-5527）。
3. IOCTL_YGHV_GET_LASTHIT 的 case 仅在 #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206) 时编译（5473-5478）；默认构建是否启用该宏未证实。
4. 进入主 switch 之前统一执行 yghv_control_ioctl_authorized（5392-5396）；失败返回 STATUS_ACCESS_DENIED。其判据仅有三项：请求进程等于创建句柄时的 owner_process、当前线程令牌具备 SE_DEBUG_PRIVILEGE、请求进程 CR3 等于记录的 owner_cr3 且非 0（725-749）。
5. 在 control_device.c 已读 handler 中，额外逐命令鉴权只有：ADD_PAGE/REMOVE_PAGE 以调用者 CR3 解析目标（796-804、818-826）；INSTALL_HOOK 在调用者不是保护目标 CR3 时会以调用者 pid 重新 set_target（1073-1079）；REMOVE_HOOK 要求调用者 CR3 等于保护目标 CR3，否则 ACCESS_DENIED（1127-1131）。其余 handler 未在 control_device.c 读到逐 op 鉴权；被调下层（protect.c、yghv_proc.c 等）未读，未证实。
6. 所有 IOCTL handler 位于 IOCTL dispatch 的 PASSIVE 上下文（5400 注释：“An IOCTL arrives at PASSIVE_LEVEL”）；control_device.c 全文件 grep GIF/gif 无命中，未发现 handler 在 GIF=0 或 VMEXIT 热路径中运行的证据。部分 handler 自己写明 PASSIVE-only。下层函数是否也被 VMEXIT/岛代码共享调用未读，标“未证实”。
7. 除 63 个 IOCTL 外，另有 registry 命令通道（yghv_regchan.h/.c）：写 \Registry\Machine\Software\YuanGuardHV\cmd（40B YGHV_REGCHAN_REQ），驱动在 POST 回调里执行 6 个命令并把 56B YGHV_REGCHAN_RSP 写回 rsp；无 SeDebug/owner/CR3 检查，鉴权边界仅为该键的写 ACL（详见 §5）。
8. 当前元数据不是单一来源：IOCTL 数值在 control_ioctl.h；分发 switch 在 control_device.c；子 op 一部分在 control_ioctl.h/YGHV_PROC_OP_*，一部分只在 handler 内以数字硬编码（如 PA、SENTRY、VIEW、GUARD、EXITMASK）；registry cmd 枚举是 yghv_regchan.h 中另一套独立编号。下游若建立单一来源，必须同时保留“IOCTL 码 -> family handler”与“family 内 op -> 子分支”两层关系。

## 2. 公共约定与统一鉴权

### 2.1 IOCTL 编码与缓冲

- YGHV_CTL_CODE(DeviceType, Function, Method, Access) = ((DeviceType)<<16) | ((Access)<<14) | ((Function)<<2) | (Method)（control_ioctl.h:10-11）。
- YGHV_IOCTL_DEVICE_TYPE=0x5947、YGHV_METHOD_BUFFERED=0、YGHV_FILE_ANY_ACCESS=0（control_ioctl.h:6-8）。因此给定函数号 F 的完整 CTL 码为 0x59470000 | (F << 2)。例如 0x800 -> 0x59472000，0x83E -> 0x594720F8。本文“数值”列写函数号 F（与宏第二个参数一致）。
- 所有 IOCTL 都在 npt_reserve_topup() 和 retire_reclaim 之后分发（5406-5415）；buf = irp->AssociatedIrp.SystemBuffer 为输入/输出共用缓冲（5417-5427、759-761 注释）。
- 返回长度：handler 通过 r->info 写回复长度，dispatch 在 5737 读取；失败时 info 被清 0（5742-5745）。成功时把 (code>>2)&0xFFF 登记到 sentry surface（5739-5740）。
- 进入前 remove-lock acquire，返回前 release（5387-5389、5754）；device init 把 IRP_MJ_DEVICE_CONTROL 接到该 dispatch（5896）。

### 2.2 AUTH_IOCTL（全表“统一”所指）

- create（656-683）：记录 ctx->owner_process = IoGetRequestorProcess(irp)（658、677），ctx->owner_cr3 = *(uint64_t *)(proc+0x028)（678），ObReferenceObject(proc)（679），挂到 FsContext（680）。
- yghv_control_ioctl_authorized（725-749）：
  - ctx 或请求进程为空，或请求进程 != ctx->owner_process -> FALSE（731-732）；
  - SeSinglePrivilegeCheck(RtlConvertLongToLuid(SE_DEBUG_PRIVILEGE), KernelMode) 失败 -> FALSE（736-746）；
  - 请求进程 CR3 重新取自 +0x028，要求 ctx->owner_cr3 != 0 && cr3 == ctx->owner_cr3（747-748）。
- dispatch 调用（5392-5396）：不通过即 LOG_ERROR 并返回 STATUS_ACCESS_DENIED。
- 注意：OPEN/CLOSE 等 create 路径只有 acquire/owner ctx，不检查 SeDebug（648-654、656-683）。本文范围只覆盖 IOCTL/registry 命令，不把 open 当命令。

### 2.3 上下文列

- PASSIVE(IOCTL)：由 dispatch 5400 注释及 METHOD_BUFFERED 分发给出；热路径/GIF=0 未见于此文件（grep GIF 0 命中、grep PASSIVE 21 命中）。
- “PASSIVE-only(注释)”：handler 注释明确要求，但 handler 内不一定有运行时 IRQL 断言（未读下层）。
- 下层函数是否在热路径/GIF=0 被调用：未读，不判断；“未证实”不表示安全。

### 2.4 表字段约定

- family = 控制码去掉 IOCTL_YGHV_ 前缀。
- 数值 = 函数号 F（十进制/十六进制见 IOCTL 定义表 §4）；子 op 行另给 op 值。
- 输入/输出：只描述 control_device.c handler 在该分支实际读取/写回的字段与长度门槛；结构体完整定义行在 §4/§6 列出。
- 可变：以 handler 实际调用/写回为据；“下层未读”只影响下层是否还有副作用，不把只读猜测写成事实。
- handler 符号与行号：函数定义起始行；子 op 另列 switch/case 或分支判断所在行（如 @1179/1191 表示函数在 1179、该分支在 1191）。

## 3. IOCTL family/op 清单（A：单命令或 handler 内不按 op 字段分派的 family）

注：本表 31 行。多分支/带 op 字段的 family 见 §4；外部 dispatcher（PROC/INJECT/PT/WIN）见 §4.5。

| family (code) | op / 分支 | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| SET_TARGET | — | 0x800 | in_len>=4B: yghv_ioctl_set_target_t {ULONG pid}（头文件709-711） | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_set_target(pid)（775） | 统一 | yghv_ctl_op_set_target@772 |
| ADD_PAGE | — | 0x801 | in_len>=8B: yghv_ioctl_va_t {ULONG_PTR target_va}（713-715） | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_add_page_for(caller_cr3, va)（804） | 统一 + handler 取调用者 CR3（796-798） | yghv_ctl_op_add_page@787 |
| REMOVE_PAGE | — | 0x802 | in_len>=8B: yghv_ioctl_va_t | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_remove_page_for(caller_cr3, va)（826） | 统一 + handler 取调用者 CR3（818-820） | yghv_ctl_op_remove_page@809 |
| START_PROTECT | — | 0x803 | 无 in | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_start()（839） | 统一 | yghv_ctl_op_start_protect@831 |
| STOP_PROTECT | — | 0x804 | 无 in | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_stop()（852） | 统一 | yghv_ctl_op_stop_protect@844 |
| GET_STATE | — | 0x805 | 无 in | out_len>=12B: yghv_ioctl_state_t {active,pid,page_count}；info=12（865-877） | PASSIVE(IOCTL) | 只读：仅写输出并调用 yghv_protect_get_state（872-876） | 统一 | yghv_ctl_op_get_state@857 |
| GET_TARGET | — | 0x806 | 无 in | out>=sizeof(yghv_protect_target_info_t)（结构在 protect.h，本次未读，大小未证实）；info=sizeof(*out)（779-784） | PASSIVE(IOCTL) | 只读：yghv_protect_get_target 写 out（781-783） | 统一 | yghv_ctl_op_get_target@778 |
| GET_PAGES | — | 0x807 | in_len与out_len均需>=YGHV_PROTECT_PAGES_INFO_V1_BYTES（宏值在 protect.h 未读，未证实）；out=yghv_protect_pages_info_t | out_len>=sizeof(*out): info=sizeof；否则 info=V1_BYTES；count 上限被 clamp（899-921） | PASSIVE(IOCTL) | 只读查询（909-921 仅写回复；get_pages_info 下层未读） | 统一 | yghv_ctl_op_get_pages@881 |
| GET_HOOKS | — | 0x808 | in_len与out_len均>=sizeof(yghv_protect_hooks_info_t) | out=yghv_protect_hooks_info_t；info=sizeof(*out)；count clamp 到 YGHV_PROTECT_MAX_HOOKS（935-945） | PASSIVE(IOCTL) | 只读查询（942-943） | 统一 | yghv_ctl_op_get_hooks@926 |
| CLEAR | — | 0x809 | 无 in | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_clear()（1003） | 统一 | yghv_ctl_op_clear@995 |
| SET_CONFIG | — | 0x80A | in_len>=sizeof(yghv_protect_config_t) | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_set_config(in)（1016-1022） | 统一 | yghv_ctl_op_set_config@1008 |
| GET_CONFIG | — | 0x80B | 无 in | out_len>=sizeof(yghv_protect_config_t)；info=sizeof(*out)（1035-1042） | PASSIVE(IOCTL) | 只读：yghv_protect_get_config(out)（1041-1042） | 统一 | yghv_ctl_op_get_config@1027 |
| INSTALL_HOOK | — | 0x80C | in_len>=sizeof(yghv_protect_install_hook_info_t)；hook_id<YGHV_PROTECT_MAX_HOOKS；name[64] 必须 NUL 终止；func_va 为0时按 name 解析（1063-1093） | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_install_hook(hook_id, va)（1099） | 统一 + 若 caller_cr3 非保护目标则 yghv_protect_set_target(请求者 pid)（1073-1079） | yghv_ctl_op_install_hook@1047 |
| REMOVE_HOOK | — | 0x80D | in_len>=sizeof(yghv_protect_remove_hook_info_t)；hook_id<MAX（1117-1125） | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_remove_hook(hook_id)（1132） | 统一 + !yghv_protect_is_target_cr3(caller_cr3) -> STATUS_ACCESS_DENIED（1127-1131） | yghv_ctl_op_remove_hook@1104 |
| GET_TARGETS | — | 0x80E | in_len与out_len均>=sizeof(yghv_protect_targets_info_t) | out=yghv_protect_targets_info_t；info=sizeof；count clamp 到 MAX_TARGETS（958-965） | PASSIVE(IOCTL) | 只读查询（965-966） | 统一 | yghv_ctl_op_get_targets@948 |
| GET_LASTHIT | — | 0x80F（条件编译） | 无 in | out_len>=8B: UINT64 last hit；info=8（984-991） | PASSIVE(IOCTL)；仅 YGHV_BAREMETAL_STEP==206 编译（5473-5478） | 只读：yghv_hv_last_hit()（989） | 统一（dispatch 5392 对该 case 同样生效） | yghv_ctl_op_get_lasthit@971（dispatch case @5474） |
| ADD_PAGE_FOR_PID | — | 0x810 | in_len>=sizeof(yghv_ioctl_va_pid_t)=16B {ULONG pid; pad; ULONG_PTR target_va}（719-722） | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_add_page_for_pid(pid, target_va)（1155） | 统一（按 pid 解析目标，不经 caller CR3；1145-1148 注释） | yghv_ctl_op_add_page_for_pid@1137 |
| REMOVE_PAGE_FOR_PID | — | 0x811 | in_len>=sizeof(yghv_ioctl_va_pid_t)=16B | 无 out（info=0） | PASSIVE(IOCTL) | 可变：yghv_protect_remove_page_for_pid(pid, target_va)（1174） | 统一 | yghv_ctl_op_remove_page_for_pid@1160 |
| MEM_READ | — | 0x816 | in_len>=sizeof(yghv_ioctl_mem_req_t)=40B {pid,type,va,count,engine,flags,_pad[2]}（794-802）；按 type/count 计算载荷 want，0<want<=4096（1393-1406） | out_len>=64B: 8-qword 头 [status,engine_used,bytes,type,count,data_off=64,ntstatus,0] + 最多 done 字节数据（1434-1459）；payload 紧随 64B；info=64+done | PASSIVE(IOCTL) | 读目标进程内存（1444）；但 req_engine!=0 且<=YGHV_ENGINE_PTE_SELFMAP 时调用 yghv_mem_engine_set 改全局引擎选择（1430-1432）——有副作用 | 统一 | yghv_ctl_op_mem_write@1362（read 分支 1434；与 MEM_WRITE 共用函数） |
| MEM_WRITE | — | 0x817 | in_len>=64+want=40B 头+载荷（1462-1468）；want<=4096 | out_len>=64B: 8-qword 头（同上字段，无 payload）；info=64（1469-1479） | PASSIVE(IOCTL) | 写目标进程内存（1469）；同样可能改全局引擎选择（1430-1432） | 统一 | yghv_ctl_op_mem_write@1362（write 分支 1460） |
| MEM_BENCH | — | 0x82B | in_len>=sizeof(yghv_ioctl_bench_req_t)=160B（680-689）；pat_len 1..64、range_start<range_end（1585-1594） | out_len>=88B: 11 qwords [a_cycles,a_reads,a_bytes,a_hits,b_cycles,b_reads,b_bytes,b_hits,pages_visited,speedup_x100,walk_cr3]；info=88（1613-1634） | PASSIVE-only（注释1560-1562：分配页缓冲与 MmCopyVirtualMemory） | 只读测量：yghv_mem_bench(proc, range, pat, msk, pat_len, budget, &bres)（1603-1604）；仅写回复（下层统计副作用未读） | 统一 | yghv_ctl_op_mem_bench@1549 |
| MEM_SCAN | — | 0x819 | in_len>=sizeof(yghv_ioctl_scan_req_t)=168B（841-851）；pat_len 1..64（1669-1673） | out_len>=40B: out[0]=status(1), out[1]=found, out[2]=pages_read, out[3]=pages_skipped, out[4]=bytes_scanned，随后 found 个 hit VA；info=(5+found)*8（1702-1723）；found 受 out_len 与 req_max 限制（1678-1686） | PASSIVE(IOCTL) | 只读扫描（yghv_mem_scan 1705-1707；分配非分页池存 hits）；仅写回复（目标内存只读；下层未读） | 统一 | yghv_ctl_op_mem_scan@1642 |
| MEM_SCAN_REV | — | 0x81C | in_len>=sizeof(yghv_ioctl_scan_rev_t)=32B {pid,max_results,target_pa,range_start,range_end}（123-129、4834） | out_len>=24B: 头 3 qwords [status,count,pages_visited] + found 个 VA；info=(3+found)*8（4849-4881） | PASSIVE(IOCTL) | 只读逆向扫描（yghv_mem_scan_reverse 4871-4873）；写回复与临时池 | 统一 | yghv_ctl_op_mem_scan_rev@4825 |
| NPT_REMAP | — | 0x81E | in_len>=sizeof(yghv_ioctl_npt_remap_t)=24B {gpa,spa,mode,_pad}（690-695）；mode==1 才取 alt，否则 0（4730-4731） | out_len>=24B: out[0]=ok, out[1]=previous spa, out[2]=spa；info=24（4732-4735） | PASSIVE(IOCTL) | 可变：yghv_protect_npt_remap(gpa,spa,alt,&prev) 重写 NPT 表项（4730-4731） | 统一 | yghv_ctl_op_npt_remap@4704 |
| NPT_VIEW | — | 0x82C | in_len>=8B: ULONG_PTR pa；out_len>=56B（4601-4604） | out 7 qwords: [present,perm(read/write/exec),frame,large-page,host-visible,state code,frame!=pa aligned flag]；info=56（4633-4694）；npt_get_entry 不可达时 out[0..4]=0, out[5]=0x11, info=56（4613-4621） | PASSIVE(IOCTL) | 只读：npt_get_entry + yghv_pa_read 探测 host-visible（4687-4691） | 统一 | yghv_ctl_op_npt_view@4586 |
| FAIL | — | 0x825 | 无 in | out_len>=64B: 8 qwords [total,degraded,fatal,last_reason,last_a,last_b,last_c,0]；info=64（2797-2810） | PASSIVE(IOCTL) | 只读：yghv_fail_stats_get（2800） | 统一 | yghv_ctl_op_fail@2788 |
| SECTIONS | — | 0x82F | 无 in | out_len>=40B: 头5 qwords [parsed,pflags,nsec,size,iat_unplaced] + 每节7 qwords [name[16] 拆 e0/e1, va, size, executable, writable, has_iat]；info=40+nsec*56，超 out_len 截断（4191-4249） | PASSIVE(IOCTL) | 只读：解析自身 PE 节（yghv_sections_report 4182）；仅写回复 | 统一 | yghv_ctl_op_sections@4155 |
| SECTION_HIDE | — | 0x830 | out_len>=32B；in_len>=16B 时取 first qword 的低32位为 idx（3984-3987） | out 4 qwords [ok,pages_hidden,refusal_code,idx_echo]；info=32。拒绝码实读：0x21 未解析（4016-4018）、0x29 IAT unplaced（4040-4042）、0x22 idx越界（4048-4050）、0x23 executable（4056-4058）、0x28 has_iat（4079-4081）；add_va 失败 0x26/0x27，size为0 0x25（4144-4148）；成功 out[0]=1（4144） | PASSIVE(IOCTL) | 可变：逐页 yghv_guard_add_va(base+start, chunk, name, 1) 隐藏自身节（4107-4133） | 统一 | yghv_ctl_op_section_hide@3941 |
| PA_TO_SECTION | — | 0x831 | out_len>=48B；in_len>=8B: ULONG_PTR pa（4292-4298，低12位屏蔽） | out 头6 qwords [parsed,pflags,nsec,base_pa,base_pa+size,found idx 或 0xFFFFFFFF] + 每节5 qwords [pa_lo,pa_hi,rva,size,flags(exec bit0/write bit1/iat bit2)]；info=48+nsec*40，超 out_len 截断（4322-4361） | PASSIVE(IOCTL) | 只读：yghv_sections_report 与 MmGetPhysicalAddress（4300-4318） | 统一 | yghv_ctl_op_pa_to_section@4255 |
| EXIT_CODES | — | 0x834 | 无 in | out_len>=16B: out[0]=base 0x40, out[1]=n，随后每个 code [0x40..0x8D] 一个计数；n=min(78, cap)，cap=(out_len/8)-2；info=(2+n)*8（2404-2427） | PASSIVE(IOCTL) | 只读：yghv_hv_exit_count_of 读取各退出码计数（2417-2420） | 统一 | yghv_ctl_op_exit_codes@2382 |
| VIRT_COUNTS | — | 0x836 | 无 in | out_len>=32B: 4 qwords [entries,early,secondPass,disagrees]；info=32（2310-2328） | PASSIVE(IOCTL) | 只读：yghv_hv_virtualize_counts（2322） | 统一 | yghv_ctl_op_virt_counts@2295 |


## 4. IOCTL family/op 清单（B：handler 内按 op 字段或长度分派的 family）

说明：op 值列给出十进制(十六进制)。对于 handler 不读 op 而按 in_len/out_len/标志位分支的 family，op 列写“分支”，不虚构 op 数值。仅 §4.5 的外部 dispatcher 子 op 来自头文件注释，明确标注未读实现。

### 4.1 SET_FAKE_MODE / SET_FAKE_TLB / SET_SYNC / PTE_PROBE / MEM_ENGINE / SELFMAP / MEM_COOP / ISLAND

| family (code) | op / 分支 | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| SET_FAKE_MODE 0x812 | 读诊断（分支） | —（in_len==0 && out_len>=40） | 无 in | 5×u64 诊断（yghv_protect_fake_diag 写入，1191-1194）；info=40 | PASSIVE(IOCTL) | 只读诊断 | 统一 | yghv_ctl_op_set_fake_mode@1179（分支1191） |
| SET_FAKE_MODE 0x812 | 设置（分支） | —（in_len>=4） | yghv_ioctl_fake_mode_t {ULONG enable} 4B（725-727） | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_protect_fake_mode_set(enable?1:0)（1198-1201） | 统一 | yghv_ctl_op_set_fake_mode@1179（分支1198） |
| SET_FAKE_TLB 0x813 | 读诊断（分支） | —（in_len==0 && out_len>=16） | 无 in | 2 qwords [mode, times_consulted]；info=16（1221-1225） | PASSIVE(IOCTL) | 只读 | 统一 | yghv_ctl_op_set_fake_tlb@1210（分支1221） |
| SET_FAKE_TLB 0x813 | 设置（分支） | —（in_len>=4） | ULONG mode（4B，头注释列 0..4，见 control_ioctl.h:52-79） | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_protect_fake_tlb_set((int)in[0])（1229-1232） | 统一 | yghv_ctl_op_set_fake_tlb@1210（分支1229） |
| SET_SYNC 0x814 | 读诊断（分支） | —（in_len==0 && out_len>=64） | 无 in | 6 qwords {mode,polls,hits,interval_ms,running,pages}（头文件83-85，1252-1255）；info=64 | PASSIVE(IOCTL) | 只读 | 统一 | yghv_ctl_op_set_sync@1241（分支1252） |
| SET_SYNC 0x814 | 设置（分支） | —（in_len>=8） | {ULONG enable, ULONG interval_ms} 8B | 无 out；info=0 | PASSIVE(IOCTL) | 可变：protect_sync_set_interval(in[1]); protect_sync_mode_set(in[0]?1:0)（1259-1264） | 统一 | yghv_ctl_op_set_sync@1241（分支1259） |
| PTE_PROBE 0x815 | 重置统计（分支） | —（in_len==0） | 无 in | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_pte_stats_reset()（1289-1291） | 统一 | yghv_ctl_op_pte_probe@1273（分支1289） |
| PTE_PROBE 0x815 | 页表翻译探测（分支） | —（in_len==sizeof(yghv_ioctl_pte_probe_t)==16 && out_len>=128） | {ULONG pid; ULONG _pad; ULONG_PTR va}（764-768） | 16 qwords（status,cr3,va,pa,page_base,page_size,kind,levels,attrs,stats×7）；info=128（1309-1353） | PASSIVE(IOCTL) | 只读：PsLookupProcessByProcessId 取 CR3 后 yghv_pte_walk（1320-1327） | 统一 | yghv_ctl_op_pte_probe@1273（分支1304/1309） |
| MEM_ENGINE 0x818 | 读统计（分支） | —（in_len==0 && out_len>=152） | 无 in | 19 qwords（engine, api/read/write/fail, pte..., fallbacks, auto choices, pa counters, pte_wfail×3）；info=152（1501-1523） | PASSIVE(IOCTL) | 只读：yghv_mem_stats_get + yghv_pa_stats_get（1506-1522） | 统一 | yghv_ctl_op_mem_engine@1491（分支1501） |
| MEM_ENGINE 0x818 | 设置引擎选择（分支） | —（in_len>=4 && in_len<40） | ULONG sel；sel>YGHV_ENGINE_PTE_SELFMAP 时钳为 YGHV_ENGINE_AUTO（1528-1531） | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_mem_engine_set(sel)（1532） | 统一 | yghv_ctl_op_mem_engine@1491（分支1528） |
| MEM_ENGINE 0x818 | 重置统计（分支） | —（in_len==0 且上面读统计未走，即 out_len<152） | 无 in | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_mem_stats_reset() + yghv_pa_stats_reset()（1537-1540） | 统一 | yghv_ctl_op_mem_engine@1491（分支1537） |
| SELFMAP 0x81A | 读统计（分支） | —（in_len==0 && out_len>=88） | 无 in | 11 qwords [ready,window_va,inits,retargets,reads,writes,failures,tlb_flushes,engine,0,0]；info=88（1748-1766） | PASSIVE(IOCTL) | 只读：yghv_selfmap_stats_get（1751-1763） | 统一 | yghv_ctl_op_selfmap@1734（分支1748） |
| SELFMAP 0x81A | init | 1（0x1） | in_len>=4: ULONG op==1 | 无 out；info=0 | PASSIVE-only（注释1746） | 可变：yghv_selfmap_init()；失败 STATUS_UNSUCCESSFUL（1770-1772） | 统一 | yghv_ctl_op_selfmap@1734（分支1770） |
| SELFMAP 0x81A | stop | 0（0x0） | in_len>=4: ULONG op==0 | 无 out；info=0 | PASSIVE-only（注释1746） | 可变：yghv_selfmap_stop()（1776-1778） | 统一 | yghv_ctl_op_selfmap@1734（分支1776） |
| SELFMAP 0x81A | reset stats | 2（0x2） | in_len>=4: ULONG op==2 | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_selfmap_stats_reset()（1782-1784） | 统一 | yghv_ctl_op_selfmap@1734（分支1782） |
| SELFMAP 0x81A | 其它 op | — | in_len>=4 且 op 不在 {0,1,2} | 无；返回 STATUS_INVALID_PARAMETER（1788-1790） | PASSIVE(IOCTL) | 否（无副作用） | 统一 | yghv_ctl_op_selfmap@1734（1788） |
| MEM_COOP 0x81B | 读统计（分支） | —（in_len==0 && out_len>=40） | 无 in | 5 qwords [notifies,guarded_hits,unguarded,rollbacks_avoided,0]；info=40（4908-4920） | PASSIVE(IOCTL) | 只读：yghv_coop_stats_get（4911-4917） | 统一 | yghv_ctl_op_mem_coop@4897（分支4908） |
| MEM_COOP 0x81B | reset stats | 2（0x2） | in_len>=4: ULONG op==2 | 无 out；info=0 | PASSIVE(IOCTL) | 可变：yghv_coop_stats_reset()（4924-4926） | 统一 | yghv_ctl_op_mem_coop@4897（分支4924） |
| MEM_COOP 0x81B | 其它 op | — | in_len>=4 且 op!=2（含 op 0/1） | 无；STATUS_INVALID_PARAMETER（4930-4932）；in_len 1..3 同样 INVALID_PARAMETER（4934-4936） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_mem_coop@4897（4930） |
| ISLAND 0x81D | 读统计（分支） | —（in_len==0 && out_len>=64） | 无 in | 8 qwords [ready,base,reads,writes,refusals,probes,0,0]；info=64（4757-4772） | PASSIVE(IOCTL) | 只读：yghv_island_stats_get（4760-4769） | 统一 | yghv_ctl_op_island@4745（分支4757） |
| ISLAND 0x81D | init 两个探针（分支） | —（in_len>=32） | 4×u64 {va_a,pa_a,va_b,pa_b}（头文件131-134，in[0..3]） | 无 out；info=0；成功 SUCCESS 否则 STATUS_UNSUCCESSFUL（4774-4780） | PASSIVE(IOCTL) | 可变：yghv_island_init(in[0..3])（4776-4778） | 统一 | yghv_ctl_op_island@4745（分支4774） |
| ISLAND 0x81D | island read probe（分支） | —（16<=in_len<32 && out_len>=32） | 2×u64 {pa,len}（in[0],in[1]） | out[0]=ok, out[1]=n（n=min(len,32)，len为0时n=8，再钳到out_len-16）；数据在偏移16；info=16+(ok?n:0)（4782-4818） | PASSIVE(IOCTL) | 只读：yghv_island_read 读物理内存探针（4810-4815） | 统一 | yghv_ctl_op_island@4745（分支4782） |

### 4.2 VIEW / WATCH / TIME / CACHE / BP / FRAME / GUARD

| family (code) | op / 分支 | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| VIEW 0x81F | 读诊断（分支） | —（in_len==0 && out_len>=64） | 无 in | 8 qwords [ready,main_pa,alt_pa,pages,observers,switches_to_alt,switches_to_main,failures]；out_len>=80 时追加 not_ready,lazy_init 且 info=80，否则 info=64（3356-3389） | PASSIVE(IOCTL) | 只读：yghv_view_stats_get（3358-3386） | 统一 | yghv_ctl_op_view@3345（分支3356） |
| VIEW 0x81F | 0 init | 0（0x0） | in_len>=sizeof(yghv_ioctl_view_t)=32B（实际结构 op,pad,a,b,c，146-152；注释写40B与结构不符）；out_len>=64B | out[0]=ok(统一覆盖)；info=64（3418、3766-3770） | PASSIVE(IOCTL) | 可变：yghv_view_init()（3418） | 统一 | yghv_ctl_op_view@3345（case 3418） |
| VIEW 0x81F | 1 stop | 1（0x1） | 同上（in>=32,out>=64） | out[0]=1；info=64（3419） | PASSIVE(IOCTL) | 可变：yghv_view_stop()（3419） | 统一 | yghv_ctl_op_view@3345（case 3419） |
| VIEW 0x81F | 2 split/add_ex(a,b,c) | 2（0x2） | a,b,c=in[1..3]；in>=32,out>=64 | out[0]=installed, out[1]=why, out[2]=ready, out[3]=alt_pa；info=64；提前 return（3431-3461） | PASSIVE(IOCTL) | 可变：yghv_view_add_ex(a,b,c,&why)（3433-3437） | 统一 | yghv_ctl_op_view@3345（case 3431） |
| VIEW 0x81F | 3 remove(a) | 3（0x3） | a=in[1]；in>=32,out>=64 | out[0]=ok；info=64（3462、3766-3770） | PASSIVE(IOCTL) | 可变：yghv_view_remove(a)（3462） | 统一 | yghv_ctl_op_view@3345（case 3462） |
| VIEW 0x81F | 4 add_observer(a) | 4（0x4） | a=in[1]；in>=32,out>=64 | out[0]=ok；info=64（3463） | PASSIVE(IOCTL) | 可变：yghv_view_add_observer(a)（3463） | 统一 | yghv_ctl_op_view@3345（case 3463） |
| VIEW 0x81F | 5 remove_observer(a) | 5（0x5） | a=in[1]；in>=32,out>=64 | out[0]=ok；info=64（3464） | PASSIVE(IOCTL) | 可变：yghv_view_remove_observer(a)（3464） | 统一 | yghv_ctl_op_view@3345（case 3464） |
| VIEW 0x81F | 6 pick(cr3) | 6（0x6） | a=in[1]；in>=32,out>=64 | out[0]=yghv_view_pick_ncr3(a)；op 6 在豁免列表中，不被统一 ok 覆盖；info=64（3465、3753-3770） | PASSIVE(IOCTL) | 按名称为查询/选择；下层未读，副作用未证实 | 统一 | yghv_ctl_op_view@3345（case 3465） |
| VIEW 0x81F | 7 diff(gpa) | 7（0x7） | a=in[1] 作为 gpa；in>=32,out>=64 | out[0]=ok, out[1]=gpa, out[2]=main frame, out[3]=alt frame, out[4]=main present, out[5]=alt present, out[6]=frames differ, out[7]=owning slot/-1；info=64 提前 return（3483-3490） | PASSIVE(IOCTL) | 只读：yghv_view_diff(a,out)（3484-3485） | 统一 | yghv_ctl_op_view@3345（case 3483） |
| VIEW 0x81F | 8 CID 探测 | 8（0x8） | a=in[1]: 0=按b上限 sweep；非0=单 pid；b=in[2]上限；in>=32,out>=64 | a==0: out[0]=n,out[1]=probed,out[2]=denied,out[3]=missing,out[4]=max_pid,out[5]=0；a!=0: out[0]=resolved,out[1]=1,out[2]=0,out[3]=missing,out[4]=a,out[5]=NTSTATUS；info=64 return（3508-3546） | PASSIVE(IOCTL) | 只读探测：yghv_cid_sweep / yghv_cid_pid_resolvable（3524-3542） | 统一 | yghv_ctl_op_view@3345（case 3508） |
| VIEW 0x81F | 9 vprobe | 9（0x9） | a=action,b,c 备用；in>=32,out>=64 | yghv_vprobe_op((uint32)a,b,c,out) 填 8 qwords；info=64 return（3557-3565） | PASSIVE(IOCTL) | 可变性未证实：action 语义在 common/yghv_vprobe.h，本次未读 | 统一 | yghv_ctl_op_view@3345（case 3557） |
| VIEW 0x81F | 10 frame 归属 | 10（0xA） | a=sub(0 own /1 disown /2 allow_foreign), b=in[2]；in>=32,out>=64 | out[0]=ok,out[1]=owned_count,out[2]=foreign_allowed,out[3]=refusals；info=32 return（3583-3604） | PASSIVE(IOCTL) | 可变：yghv_view_own_frame / disown_frame / allow_foreign（3588-3596） | 统一 | yghv_ctl_op_view@3345（case 3583） |
| VIEW 0x81F | 11 observer_at | 11（0xB） | a=in[1] slot 0..7；in>=32,out>=64 | out[0]=cr3,out[1]=pid,out[2]=dead,out[3]=owned_count；info=32 return（3614-3624） | PASSIVE(IOCTL) | 只读：yghv_view_observer_at（3615-3620） | 统一 | yghv_ctl_op_view@3345（case 3614） |
| VIEW 0x81F | 12 storm stats | 12（0xC） | 无额外参数；in>=32,out>=64 | out 8 qwords [firings,disarmed cores,last exit code,last RIP,streak,core,same-RIP best streak,...]；info=64 return（3637-3644） | PASSIVE(IOCTL) | 只读：yghv_hv_storm_stats（3638-3639）；读的是热路径记录器，handler 本身在 IOCTL 上下文 | 统一 | yghv_ctl_op_view@3345（case 3637） |
| VIEW 0x81F | 13 storm 看门狗 arm/disarm | 13（0xD） | a=in[1]: 1 arm / 2 disarm / 其它仅报告；in>=32,out>=64 | out[0]=armed,out[1]=essential storms seen,out[2]=firings；info=24 return（3655-3666） | PASSIVE(IOCTL) | a==1或2 时可变：yghv_hv_storm_arm(1/0)（3658-3661）；其它只读 | 统一 | yghv_ctl_op_view@3345（case 3655） |
| VIEW 0x81F | 14 channel stats/drain | 14（0xE） | a=in[1]: 1=先排空队列；in>=32,out>=64 | out 8 qwords [queued,drained,drain_fail,queue_wrap,no_thread,calls,fault,last_seq]；info=64 return（3687-3705） | PASSIVE(IOCTL) | a==1 时可变：yghv_channel_drain() 排空写队列（3689-3690）；否则只读统计 | 统一 | yghv_ctl_op_view@3345（case 3687） |
| VIEW 0x81F | 15 channel selftest | 15（0xF） | in>=32,out>=64 | yghv_channel_selftest(out) 填 8 qwords；info=64 return（3723-3729） | PASSIVE(IOCTL) | 可变：自测会在驱动帧上发布/排空；注释称可能泄漏页（3717-3718） | 统一 | yghv_ctl_op_view@3345（case 3723） |
| VIEW 0x81F | 16 integrity_op | 16（0x10） | a=action(0 status/1 idt/2 major/3 selft/4 baseline), b,c；in>=32,out>=64 | yghv_integrity_op(a,b,c,out) 填 8 qwords；info=64 return（3744-3748） | PASSIVE(IOCTL) | 可变性未证实：按 action 读状态/IDT/MajorFunction/自检/基线，实现在 yghv_integrity.c，本次未读 | 统一 | yghv_ctl_op_view@3345（case 3744） |
| VIEW 0x81F | default（未列 op） | — | in>=32 且 out>=64 且 op 不在 0..16 | out[0]=0（ok=0 统一覆盖）；info=64；STATUS_SUCCESS（3751、3766-3772） | PASSIVE(IOCTL) | 否（无副作用） | 统一 | yghv_ctl_op_view@3345（default 3751） |
| WATCH 0x820 | 读统计（分支） | —（in_len==0 && out_len>=48） | 无 in | 6 qwords [pages,total_hits,recorded,dropped,seq,0]；info=48（3137-3151） | PASSIVE(IOCTL) | 只读：yghv_watch_stats_get（3140-3147） | 统一 | yghv_ctl_op_watch@3126（分支3137） |
| WATCH 0x820 | 0 add | 0（0x0） | in>=32: a=gpa, b=kinds | out[0]=ok；info=8（3161、3270-3273） | PASSIVE(IOCTL) | 可变：yghv_watch_add(a,b)（3161） | 统一 | yghv_ctl_op_watch@3126（case 3161） |
| WATCH 0x820 | 1 remove | 1（0x1） | in>=32: a=gpa | out[0]=ok；info=8（3162） | PASSIVE(IOCTL) | 可变：yghv_watch_remove(a)（3162） | 统一 | yghv_ctl_op_watch@3126（case 3162） |
| WATCH 0x820 | 2 drain | 2（0x2） | in>=32: a=max events；out_len>16 | out[0]=got,out[1]=0，随后每个事件 4 qwords [cr3,rip,gpa,kind/(cpl<<8)]；info=16+got*32；提前 return（3163-3204） | PASSIVE(IOCTL) | 可变：yghv_watch_drain 消费环（3178-3199） | 统一 | yghv_ctl_op_watch@3126（case 3163） |
| WATCH 0x820 | 3 stats reset | 3（0x3） | in>=32 | out[0]=1；info=8（3205、3270-3273） | PASSIVE(IOCTL) | 可变：yghv_watch_stats_reset()（3205） | 统一 | yghv_ctl_op_watch@3126（case 3205） |
| WATCH 0x820 | 4 snapshot | 4（0x4） | in>=32: a=max events；out_len>16 | out[0]=copied,out[1]=depth_before_copy，随后每事件 4 qwords；info=16+got*32；非破坏，提前 return（3206-3266） | PASSIVE(IOCTL) | 只读快照：yghv_watch_depth + yghv_watch_snapshot（3237-3264） | 统一 | yghv_ctl_op_watch@3126（case 3206） |
| WATCH 0x820 | default | — | in>=32 且 op 不在 0..4 | out[0]=0；info=8；STATUS_SUCCESS（3268-3276） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_watch@3126（default 3268） |
| TIME 0x821 | 读统计（分支） | —（in_len==0 && out_len>=48） | 无 in | 6 qwords [1,0,pages,snapshots,switches,failures]；info=48（3293-3307） | PASSIVE(IOCTL) | 只读：yghv_time_stats_get（3295-3303） | 统一 | yghv_ctl_op_time@3283（分支3293） |
| TIME 0x821 | 0 track | 0（0x0） | in>=32: a=gpa | out[0]=ok,out[1]=cur(-1),out[2..5]=stats；info=48（3318、3325-3338） | PASSIVE(IOCTL) | 可变：yghv_time_track(a)（3318） | 统一 | yghv_ctl_op_time@3283（case 3318） |
| TIME 0x821 | 1 untrack | 1（0x1） | in>=32: a=gpa | out 同上；info=48（3319、3325-3338） | PASSIVE(IOCTL) | 可变：yghv_time_untrack(a)（3319） | 统一 | yghv_ctl_op_time@3283（case 3319） |
| TIME 0x821 | 2 snapshot | 2（0x2） | in>=32: a=gpa | out[0]=ok(cur>=0), out[1]=cur；info=48（3320、3325-3338） | PASSIVE(IOCTL) | 可变：yghv_time_snapshot(a) 生成快照（3320） | 统一 | yghv_ctl_op_time@3283（case 3320） |
| TIME 0x821 | 3 goto | 3（0x3） | in>=32: a=gpa, b=version | out[0]=ok, out[1]=cur(-1)；info=48（3321、3325-3338） | PASSIVE(IOCTL) | 可变：yghv_time_goto(a,(uint32)b)（3321） | 统一 | yghv_ctl_op_time@3283（case 3321） |
| TIME 0x821 | 4 current | 4（0x4） | in>=32: a=gpa | out[0]=ok(cur>=0), out[1]=cur；info=48（3322、3325-3338） | PASSIVE(IOCTL) | 只读：yghv_time_current(a)（3322） | 统一 | yghv_ctl_op_time@3283（case 3322） |
| TIME 0x821 | default | — | in>=32 且 op 不在 0..4 | out[0]=0, out[1]=-1, out[2..5]=stats；info=48；STATUS_SUCCESS（3323-3338） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_time@3283（default 3323） |
| CACHE 0x822 | 读统计（分支） | —（in_len==0 && out_len>=48） | 无 in | 6 qwords [1,0,tracked,sets,resets,failures]；info=48（1810-1823） | PASSIVE(IOCTL) | 只读：yghv_cache_stats_get（1813-1820） | 统一 | yghv_ctl_op_cache@1797（分支1810） |
| CACHE 0x822 | 0 set | 0（0x0） | in>=32: in[0]=op, in[1]=a, in[2]=b | out[0]=ok；info=8（1834、1855-1861） | PASSIVE(IOCTL) | 可变：yghv_cache_set(a,(uint32)b)（1834） | 统一 | yghv_ctl_op_cache@1797（case 1834） |
| CACHE 0x822 | 1 set_alt | 1（0x1） | in>=32: a=in[1], b=in[2] | out[0]=ok；info=8（1835） | PASSIVE(IOCTL) | 可变：yghv_cache_set_alt(a,(uint32)b)（1835） | 统一 | yghv_ctl_op_cache@1797（case 1835） |
| CACHE 0x822 | 2 reset | 2（0x2） | in>=32: a=in[1] | out[0]=ok；info=8（1836） | PASSIVE(IOCTL) | 可变：yghv_cache_reset(a)（1836） | 统一 | yghv_ctl_op_cache@1797（case 1836） |
| CACHE 0x822 | 3 verify | 3（0x3） | in>=32: a=in[1] | out[0]=ok,out[1]=pwt,out[2]=pcd,out[3]=raw；info=32 提前 return（1837-1852） | PASSIVE(IOCTL) | 只读：yghv_cache_verify(a,&pwt,&pcd,&raw)（1843-1848） | 统一 | yghv_ctl_op_cache@1797（case 1837） |
| CACHE 0x822 | default | — | in>=32 且 op 不在 0..3 | ok=0 → out[0]=0；info=8；STATUS_SUCCESS（1853-1861） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_cache@1797（default 1853） |

| family (code) | op / 分支 | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| BP 0x823 | 读统计（分支） | —（in_len==0 && out_len>=128） | 无 in | out[0..15]: 1,0,count,hits,recorded,refusals,npf,int3,dr,missed,g_dbg_args[0..3],shadow_switches,fail_shadow；out_len>21 qwords 追加 dr7_apply_stats out[16..21]；out_len>24 qwords 追加 translate_stats out[22..24]；info=min(25*8,out_len)（2943-3036） | PASSIVE(IOCTL) | 只读统计：yghv_bp_stats_get + dr7/translate 统计（2945-3034） | 统一 | yghv_ctl_op_bp@2930（分支2943） |
| BP 0x823 | 0 add_ex | 0（0x0） | in>=32: a=in[1]=gpa, b=in[2], c=in[3]; in>=48 时 in[4]=arg?, in[5]=mode（0→YGHV_BP_MODE_NPF）；in<48 时这些为 0 | out[0]=ok；info=8（3047-3064） | PASSIVE(IOCTL) | 可变：yghv_bp_add_ex(a, in[4]或0, b, c, mode) 安装断点（3053-3059） | 统一 | yghv_ctl_op_bp@2930（case 3047-3064） |
| BP 0x823 | 1 remove | 1（0x1） | in>=32: a=in[1], b=in[2] | out[0]=ok?1:0；info=8（3065-3070） | PASSIVE(IOCTL) | 可变：yghv_bp_remove(a,b)（3066） | 统一 | yghv_ctl_op_bp@2930（case 3065） |
| BP 0x823 | 2 drain | 2（0x2） | in>=32: a=in[1]=max；out_len>=8 | maxq=(out_len-8)/8，a 限制；分配临时池；out[0]=got，随后 got 个 qword 事件；info=8+got*8；out_len<8 时直接 return（info=0, status=SUCCESS）（3081-3109） | PASSIVE(IOCTL) | 可变：yghv_bp_drain 取走事件（3094-3102） | 统一 | yghv_ctl_op_bp@2930（case 3081） |
| BP 0x823 | 3 clear_mode | 3（0x3） | in>=32: a=in[1]=mode | out[0]=ncleared>0?ncleared:0；info=8（3071-3080） | PASSIVE(IOCTL) | 可变：yghv_bp_clear_mode((uint32)a)（3075） | 统一 | yghv_ctl_op_bp@2930（case 3071） |
| BP 0x823 | default | — | in>=32 且 op 不在 0..3 | out[0]=0；info=8；STATUS_SUCCESS（3111-3119） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_bp@2930（default 3111） |
| FRAME 0x824 | 读统计（分支） | —（in_len==0 && out_len>=64） | 无 in | 8 qwords [1,0,active,reserved,released,bytes,failures,0]；info=64（2827-2842） | PASSIVE(IOCTL) | 只读：yghv_frame_stats_get（2829-2838） | 统一 | yghv_ctl_op_frame@2818（分支2827） |
| FRAME 0x824 | 0 reserve | 0（0x0） | in>=32: a=in[1]=gpa, b=in[2]=len | out[0]=slot 或 -1（(UINT64)(INT64)rc）；info=8（2853-2858） | PASSIVE(IOCTL) | 可变：yghv_frame_reserve(a,(uint32)b)（2854） | 统一 | yghv_ctl_op_frame@2818（case 2853） |
| FRAME 0x824 | 1 release | 1（0x1） | in>=32: a=in[1]=slot | out[0]=rc?1:0；info=8（2859-2864） | PASSIVE(IOCTL) | 可变：yghv_frame_release((int)a)（2860） | 统一 | yghv_ctl_op_frame@2818（case 2859） |
| FRAME 0x824 | 2 read | 2（0x2） | in>=32: a=in[1]=slot, b=in[2]=offset；out_len>8 | out_len<=8 时 out[0]=0 info=8 STATUS_BUFFER_TOO_SMALL 提前 return（2883-2889）；否则 want=out_len-8 上限4096，got=yghv_frame_read(slot,out+1,want,offset)；out[0]=got；info=8+got（2890-2898） | PASSIVE(IOCTL) | 只读：yghv_frame_read 读帧数据（2893-2896） | 统一 | yghv_ctl_op_frame@2818（case 2865） |
| FRAME 0x824 | 3 list | 3（0x3） | in>=32 | out[0]=n；随后每个条目 4 qwords [gpa,seq,len,captured]（最多8项）；info=8+n*32（2900-2913） | PASSIVE(IOCTL) | 只读：yghv_frame_list（2903-2911） | 统一 | yghv_ctl_op_frame@2818（case 2900） |
| FRAME 0x824 | default | — | in>=32 且 op 不在 0..3 | out[0]=0；info=8；STATUS_SUCCESS（2915-2919） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_frame@2818（default 2915） |
| GUARD 0x826 | 读统计（分支） | —（in_len==0 && out_len>=64） | 无 in | 8 qwords [guarded,hidden,verified,changed,probes,hide_fail,hash_fail,crypto_selftest_cached]；out_len>=88 追加 [state_attempts,state_stored,state_refused] info=88，否则 info=64（2593-2626） | PASSIVE(IOCTL) | 只读：yghv_guard_stats_get + yghv_crypto_selftest_cached（2595-2623） | 统一 | yghv_ctl_op_guard@2583（分支2593） |
| GUARD 0x826 | 0 add | 0（0x0） | in>=32: a=in[1]=gpa, b=in[2]=hide, c=in[3]=hash；in_len>=64 时 tag 从 in[4..] 逐字节取（最多 YGHV_GUARD_TAG_LEN-1，遇0止）（2638-2646） | out[0]=yghv_guard_add(a,tag,b,c)；info=8（2647-2651） | PASSIVE(IOCTL) | 可变：yghv_guard_add 注册守护页（2647-2648） | 统一 | yghv_ctl_op_guard@2583（case 2637） |
| GUARD 0x826 | 1 remove | 1（0x1） | in>=32: a=in[1]=gpa | out[0]=yghv_guard_remove(a)?1:0；info=8（2653-2657） | PASSIVE(IOCTL) | 可变：yghv_guard_remove(a)（2654） | 统一 | yghv_ctl_op_guard@2583（case 2653） |
| GUARD 0x826 | 2 verify all | 2（0x2） | in>=32 | out[0]=yghv_guard_verify_all()；info=8（2658-2662） | PASSIVE(IOCTL) | 可变（运行验证并更新状态/计数）：yghv_guard_verify_all（2659-2660） | 统一 | yghv_ctl_op_guard@2583（case 2658） |
| GUARD 0x826 | 3 list | 3（0x3） | in>=32 | out[0]=n；每项 10 qwords [gpa,checks,changes,hidden,(hash_off<<32)/hash_len,digest 32B=4 qwords,tag 8B]（最多8项）；info=8+n*80（2663-2682） | PASSIVE(IOCTL) | 只读：yghv_guard_list（2666-2679） | 统一 | yghv_ctl_op_guard@2583（case 2663） |
| GUARD 0x826 | 4 arm core | 4（0x4） | in>=32 | out[0]=yghv_guard_arm_core()（pages guarded）；info=8（2684-2688） | PASSIVE(IOCTL) | 可变：yghv_guard_arm_core（2685） | 统一 | yghv_ctl_op_guard@2583（case 2684） |
| GUARD 0x826 | 5 uncovered | 5（0x5） | in>=32: a=in[1], b=in[2] | yghv_guard_uncovered(a,(uint32)b,out+1,capacity)；out[0]=n；info=8+min(n+1,capacity)*8，钳到 out_len（2693-2705） | PASSIVE(IOCTL) | 只读查询：yghv_guard_uncovered（2694-2704） | 统一 | yghv_ctl_op_guard@2583（case 2689） |
| GUARD 0x826 | 6 hide core | 6（0x6） | in>=32 | out[0]=yghv_guard_hide_core()；info=8（2708-2717） | PASSIVE(IOCTL) | 可变：yghv_guard_hide_core（2712） | 统一 | yghv_ctl_op_guard@2583（case 2708） |
| GUARD 0x826 | 7 状态诊断 | 7（0x7） | in>=32: a=in[1]=gpa | out[0]=state_why(a),out[1]=target_page_probe(a),out[2]=find_probe(a),out[3]=hidden_probe(a),out[4]=hide_mode(a)；info=40（2737-2749） | PASSIVE(IOCTL) | 只读诊断（5 个查询函数；下层未读） | 统一 | yghv_ctl_op_guard@2583（case 2718） |
| GUARD 0x826 | 8 隐藏不一致统计 | 8（0x8） | in>=32 | out[0]=yghv_guard_hidden_mismatch(), out[1]=yghv_guard_armed_count()；info=16（2765-2771） | PASSIVE(IOCTL) | 只读（2 个计数查询） | 统一 | yghv_ctl_op_guard@2583（case 2751） |
| GUARD 0x826 | default | — | in>=32 且 op 不在 0..8 | out[0]=0；info=8；STATUS_SUCCESS（2773-2777） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_guard@2583（default 2773） |
| PA 0x827 | 0 read | 0（0x0） | in>=32: in[1]=pa, in[2]=len(low32), in[3]=off(low32)；len=0或>256→256；out_len<=8 时 out[0]=0 info=8 STATUS_BUFFER_TOO_SMALL 返回（2180-2204） | want=len，再钳到 out_len-8；out[0]=want（成功）或0（失败）；数据紧随 8B；info=8+want 或8；失败 STATUS_UNSUCCESSFUL（2205-2217） | PASSIVE(IOCTL)（注释2125：pa_write 用 MDL） | 只读物理内存：yghv_pa_read(pa+off,out+1,want)（2207-2215） | 统一 | yghv_ctl_op_pa@2117（分支2180） |
| PA 0x827 | 1 write u64 | 1（0x1） | in>=32: in[1]=pa, in[2]=u64 value | out[0]=yghv_pa_write(pa,&v,8)?1:0；info=8；STATUS_SUCCESS（2219-2226） | PASSIVE(IOCTL) | 可变：yghv_pa_write 8字节到物理地址（2221） | 统一 | yghv_ctl_op_pa@2117（分支2219） |
| PA 0x827 | 2 write bytes | 2（0x2） | in>=32: in[1]=pa, in[2]=len(low32)；要求 0<len<=4096 且 in_len>=24+len | in[3] 起共 len 字节；yghv_pa_write(pa,(uint8*)&in[3],len)；out[0]=ok；info=8；STATUS_SUCCESS（2227-2238） | PASSIVE(IOCTL) | 可变：yghv_pa_write len 字节（2227-2233） | 统一 | yghv_ctl_op_pa@2117（分支2227） |
| PA 0x827 | 5 物理范围诊断 | 5（0x5） | in>=32: in[1]=pa（此分支未用） | out[0]=yghv_npt_alloc_count(), out[1]=lo, out[2]=hi（yghv_npt_pa_range）；info=24（2143-2153） | PASSIVE(IOCTL) | 只读：读取 NPT 池范围与分配计数 | 统一 | yghv_ctl_op_pa@2117（分支2143） |
| PA 0x827 | 6 is_our_page | 6（0x6） | in>=32: in[1]=pa | out[0]=yghv_npt_is_our_page(pa)?1:0；info=8（2173-2179） | PASSIVE(IOCTL) | 只读：yghv_npt_is_our_page（2174-2176） | 统一 | yghv_ctl_op_pa@2117（分支2173） |
| PA 0x827 | 7 unload-trace 页 | 7（0x7） | in>=32 | out[0]=yghv_ut_page_pa(), out[1]=yghv_ut_last_step(), out[2]=yghv_ut_last_value()；info=24（2163-2171） | PASSIVE(IOCTL) | 只读：读取 3 个诊断值（注释71-75） | 统一 | yghv_ctl_op_pa@2117（分支2163） |
| PA 0x827 | 其它 op（3,4,>=8） | — | in>=32 且 op 不在 {0,1,2,5,6,7} | out[0]=0；info=8；STATUS_SUCCESS（2239-2243） | PASSIVE(IOCTL) | 否（静默 no-op） | 统一 | yghv_ctl_op_pa@2117（fallback 2239） |

| family (code) | op / 分支 | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| SENTRY 0x828 | 0（或未识别的 op / 条件不满足时的 fallback）读逃逸统计 | 0（0x0） | in<32 时 op=0；in>=32 时取 in[0]；out_len>=112 | out[0..5]=escapes[6], out[6]=escapes_total,out[7]=last_kind,out[8]=last_detail,out[9]=last_a,out[10]=last_b,out[11]=exits,out[12]=worst_cycles,out[13]=total_cycles；info=112（2091-2110）；out_len<112 → STATUS_BUFFER_TOO_SMALL（2112） | PASSIVE(IOCTL) | 只读：yghv_sentry_escape_stats_get + yghv_sentry_timing_get（2095-2106） | 统一 | yghv_ctl_op_sentry@1888（fallback 2091） |
| SENTRY 0x828 | 1 surface 列表 | 1（0x1） | op==1（无需 in_len>=32；in<32 时 op=0 不会进入） | out[0]=n（最多 YGHV_SENTRY_MAX_SURFACE）；每项 3 qwords：name[16] 写到 e[0..1]，e[2]=is_ioctl/(count<<8)；info=8+n*24 再钳到 out_len（1903-1918） | PASSIVE(IOCTL) | 只读：yghv_sentry_surface_list（1904-1911） | 统一 | yghv_ctl_op_sentry@1888（分支1903） |
| SENTRY 0x828 | 2 reset | 2（0x2） | in>=32: in[0]==2 | out[0]=1；info=8（1920-1925） | PASSIVE(IOCTL) | 可变：yghv_sentry_reset()（1921） | 统一 | yghv_ctl_op_sentry@1888（分支1920） |
| SENTRY 0x828 | 3 CPUID view stats | 3（0x3） | out_len>=24 | out 3 qwords（level/set次数/altered次数，头注释1933-1934）；info=24（1941-1950） | PASSIVE(IOCTL) | 只读：yghv_hv_cpuid_view_stats（1942-1947） | 统一 | yghv_ctl_op_sentry@1888（分支1941） |
| SENTRY 0x828 | 4 CPUID view set | 4（0x4） | in_len>=32: in[1]=level | out[0]=(INT64)yghv_hv_cpuid_view_set((uint32)level)；info=8（1952-1958） | PASSIVE(IOCTL) | 可变：yghv_hv_cpuid_view_set 设置 CPUID 视图策略（1954） | 统一 | yghv_ctl_op_sentry@1888（分支1952） |
| SENTRY 0x828 | 5 TSC stats | 5（0x5） | out_len>=136 | yghv_hv_tsc_stats(st[17])；out[0..16]=st[0..16]；info=136（1975-1987）；out[0]=offset,out[1]=mode(0正常/1冻结)等见注释1963-1967 | PASSIVE(IOCTL) | 只读：yghv_hv_tsc_stats（1976-1984） | 统一 | yghv_ctl_op_sentry@1888（分支1975） |
| SENTRY 0x828 | 6 TSC offset set | 6（0x6） | in_len>=32: in[1]=offset | out[0]=(INT64)yghv_hv_tsc_offset_set(v)；info=8（1989-1995） | PASSIVE(IOCTL) | 可变：设置 guest TSC 偏移（1991） | 统一 | yghv_ctl_op_sentry@1888（分支1989） |
| SENTRY 0x828 | 7 TSC freeze | 7（0x7） | in_len>=32: in[1]=on, in[2]=cr3, in[3]=maxms | out[0]=(INT64)yghv_hv_tsc_freeze(on?1:0, cr3, (uint32)maxms)；info=8（2075-2088） | PASSIVE(IOCTL) | 可变：yghv_hv_tsc_freeze 启停 guest 时钟冻结（2084-2086） | 统一 | yghv_ctl_op_sentry@1888（分支2075） |
| SENTRY 0x828 | 8 TSC probe | 8（0x8） | out_len>=24 | yghv_hv_tsc_probe(pr[3])；out[0..2]=pr；info=24（2063-2072） | PASSIVE(IOCTL) | 只读探测：yghv_hv_tsc_probe（2068-2070） | 统一 | yghv_ctl_op_sentry@1888（分支2063） |
| SENTRY 0x828 | 9 #BP intercept get | 9（0x9） | out_len>=8；out_len>=32 时追加对齐统计 | out[0]=yghv_hv_bp_int3_intercept_get()；out_len>=32: out[2]=aligns,out[3]=mask,info=32；否则 info=8（2002-2025） | PASSIVE(IOCTL) | 只读：intercept_get + align_stats（2003-2021） | 统一 | yghv_ctl_op_sentry@1888（分支2002） |
| SENTRY 0x828 | 10 #BP intercept set | 10（0xA） | in_len>=32: in[1] 非0→on=1，否则0 | out[0]=ok?1:0, out[1]=get(), out[2..3]=aligns/mask；info=32（2027-2061） | PASSIVE(IOCTL) | 可变：yghv_hv_bp_int3_intercept(on)（2028-2043） | 统一 | yghv_ctl_op_sentry@1888（分支2027） |
| AUTH 0x829 | 0 stats | 0（0x0） | in>=32 时 op=in[0]；in<32 时 op=0 | out_len>=80: 10 qwords [mode,key_len,accepted,rejected,would_reject,bad_seq,no_tag,last_seq,selftest,0]；info=80（4964-4984）；out_len<80 → STATUS_BUFFER_TOO_SMALL | PASSIVE(IOCTL) | 只读：yghv_auth_stats_get（4966-4977） | 统一 | yghv_ctl_op_auth@4939（分支4964） |
| AUTH 0x829 | 1 set key | 1（0x1） | in_len>=32: in[1]=klen, key bytes at in[4..]；要求 klen<=YGHV_AUTH_KEY_MAX 且 in_len>=32+klen（4988-4992） | out[0]=ok；info=8；STATUS_SUCCESS（4994-4996） | PASSIVE(IOCTL) | 可变：yghv_auth_set_key(kbytes或NULL,klen) 设置认证 key（4992-4993） | 统一 | yghv_ctl_op_auth@4939（分支4988） |
| AUTH 0x829 | 2 set mode | 2（0x2） | in_len>=32: in[1]=mode（头注释：0 off/1 monitor/2 enforce，231-236） | out[0]=(yghv_auth_set_mode(mode)?1:0)；info=8（5001-5006） | PASSIVE(IOCTL) | 可变：yghv_auth_set_mode 设置认证模式（5003） | 统一 | yghv_ctl_op_auth@4939（分支5001） |
| AUTH 0x829 | 3 reset stats | 3（0x3） | in_len>=32（此分支不检查 in_len 本身但 op 只有 in>=32 才被读出） | out[0]=1；info=8（5010-5015） | PASSIVE(IOCTL) | 可变：yghv_auth_reset_stats（5011） | 统一 | yghv_ctl_op_auth@4939（分支5010） |
| AUTH 0x829 | 4 sign | 4（0x4） | in_len>=32: in[1]=seq, in[2]=args_len, in[3]=code_arg, args 在 in[4..]；out_len>=40 | out_len<40 → out[0]=0 info=8 STATUS_BUFFER_TOO_SMALL（5050-5055）；alen_raw>0xFFFF → out[0]=0 info=8 SUCCESS（5057-5062）；alen>0 且 in_len<32+alen → 同上（5065-5070）；否则 yghv_auth_sign(seq,code_arg,args,alen,tag)，out[0]=1，tag 32B 写 out[1..4]；info=40（5072-5076） | PASSIVE(IOCTL) | 签名为计算输出；是否更新内部统计未读，未证实；不改外部状态按签名本意 | 统一 | yghv_ctl_op_auth@4939（分支5019） |
| EXITMASK 0x82A | 0 / default（op 不在 1..6）readback | 0（0x0） | in_len<16 时 op=0；in>=16 取 in[0..2]（op,m1,m2）；out_len>=88 | out[0..1]=armed m1/m2, out[2]=observed exit codes, out[3]=exits_count, out[4]=applied(-1 表示未改), out[5]=vmmcalls_count；若 yghv_hv_guest_state 成功且 out_len>=88 则 out[6..10]=guest state 且 info=88，否则 info=48；out_len<88 → STATUS_BUFFER_TOO_SMALL（2466-2472、2511-2579） | PASSIVE(IOCTL) | 只读回读（applied=-1；op 0 或 >6 不会调用 apply，见 2507-2509 实际不可达） | 统一 | yghv_ctl_op_exitmask@2432（分支2511） |
| EXITMASK 0x82A | 1 set explicit mask | 1（0x1） | in>=16: in[1]=m1, in[2]=m2 | yghv_hv_set_extra_intercepts(m1,m2) 后立即 r->info=info(=0); return STATUS_SUCCESS；不回读、不调用 apply（2474-2477） | PASSIVE(IOCTL) | 可变：设置静态 extra intercepts（2475）；但本次调用未 apply 到 VMCB | 统一 | yghv_ctl_op_exitmask@2432（case 2474） |
| EXITMASK 0x82A | 2 clear back | 2（0x2） | in>=16（m1/m2 未用） | yghv_hv_set_extra_intercepts(0,0) 后立即 return；info=0（2478-2481） | PASSIVE(IOCTL) | 可变：清零静态 extra intercepts（2479）；未 apply | 统一 | yghv_ctl_op_exitmask@2432（case 2478） |
| EXITMASK 0x82A | 3 quiet preset | 3（0x3） | in>=16 | yghv_hv_set_extra_intercepts(preset_quiet_m1(), preset_quiet_m2()) 后立即 return；info=0（2482-2486）；头注释：HLT+PAUSE（284） | PASSIVE(IOCTL) | 可变：设置静态 extra intercepts；未 apply | 统一 | yghv_ctl_op_exitmask@2432（case 2482） |
| EXITMASK 0x82A | 4 full preset | 4（0x4） | in>=16 | yghv_hv_set_extra_intercepts(preset_full_m1(), preset_full_m2()) 后立即 return；info=0（2487-2491） | PASSIVE(IOCTL) | 可变：设置静态 extra intercepts；未 apply | 统一 | yghv_ctl_op_exitmask@2432（case 2487） |
| EXITMASK 0x82A | 5 events preset | 5（0x5） | in>=16 | yghv_hv_set_extra_intercepts(preset_events_m1(), preset_events_m2()) 后立即 return；info=0（2492-2496）；注释 EXPERIMENTAL | PASSIVE(IOCTL) | 可变：设置静态 extra intercepts；未 apply | 统一 | yghv_ctl_op_exitmask@2432（case 2492） |
| EXITMASK 0x82A | 6 host-insn preset | 6（0x6） | in>=16 | yghv_hv_set_extra_intercepts(preset_host_m1(), preset_host_m2()) 后立即 return；info=0（2497-2501）；注释：traps own VMSAVE/STGI | PASSIVE(IOCTL) | 可变：设置静态 extra intercepts；未 apply | 统一 | yghv_ctl_op_exitmask@2432（case 2497） |
| SHARE 0x82D | 0 init | 0（0x0） | in_len>=32: op=in[0]==0；in_len<32 时 op 默认 0，同样进入本 case | yghv_share_init()；立即 return，info=0，STATUS_SUCCESS（3867-3870）；case 后的统计代码不可达 | PASSIVE(IOCTL) | 可变：yghv_share_init() 建共享窗口（3868） | 统一 | yghv_ctl_op_share@3839（case 3867） |
| SHARE 0x82D | 1 consume | 1（0x1） | in>=32: op=in[0]==1 | case 1 贯穿到 case 3 的 return：无任何操作，info=0，STATUS_SUCCESS（3883-3887）；case 后读统计代码不可达 | PASSIVE(IOCTL) | 否（no-op） | 统一 | yghv_ctl_op_share@3839（case 3883） |
| SHARE 0x82D | 2 publish | 2（0x2） | in>=32: op=in[0]==2, a=in[1], b=in[2] | args[0]=a,args[1]=b,args[2]=0,args[3]=0；yghv_share_host_write(a,args,3,NULL,0,&seq)；立即 return，info=0（3871-3882） | PASSIVE(IOCTL) | 可变：yghv_share_host_write 发布一条消息（3879） | 统一 | yghv_ctl_op_share@3839（case 3871） |
| SHARE 0x82D | 3 reset 及 default（op>=4） | 3（0x3） | in>=32: op=in[0]==3 或其它值 | case 3/default 直接 return info=0，无任何操作（3884-3887）；未调用 reset（3894-3896 不可达） | PASSIVE(IOCTL) | 否（no-op） | 统一 | yghv_ctl_op_share@3839（case 3884/default 3885） |
| LINK_HIDE 0x82E | 0 读回（无输入或 op==0） | 0（0x0） | in_len>=4 时 op=first ULONG；否则 op=0 | out_len>=32: out[0]=link_present, out[1]=g_yghv_device非空, out[2]=rc(0), out[3]=change count；info=32（3809-3836）；out_len<32 → STATUS_BUFFER_TOO_SMALL | PASSIVE(IOCTL) | 只读（op==0 不调用 yghv_link_hide_op） | 统一 | yghv_ctl_op_link_hide@3780（分支3809-3836） |
| LINK_HIDE 0x82E | 1 摘链 | 1（0x1） | in>=4: op=1 | rc=yghv_link_hide_op(1)；out 4 qwords（同左，out[2]=rc）；info=32（3813-3830）；头注释 op1=IoDeleteSymbolicLink（388-390） | PASSIVE(IOCTL) | 可变：摘除符号链接（3814-3815）；设备对象仍在（注释392-394） | 统一 | yghv_ctl_op_link_hide@3780（转发3813-3815） |
| LINK_HIDE 0x82E | 2 恢复 | 2（0x2） | in>=4: op=2 | rc=yghv_link_hide_op(2)；out 4 qwords；info=32（3813-3830）；头注释 op2=IoCreateSymbolicLink（390） | PASSIVE(IOCTL) | 可变：恢复符号链接（3814-3815） | 统一 | yghv_ctl_op_link_hide@3780（转发3813-3815） |
| LINK_HIDE 0x82E | >=3 其它 op（含无 out 情况） | — | in>=4: op>=3 | rc=yghv_link_hide_op(op) 转发；实现未读，语义未证实；out_len>=32 才写 4 qwords（3813-3835） | PASSIVE(IOCTL) | 未证实（转发到 yghv_link_hide_op，实现未读） | 统一 | yghv_ctl_op_link_hide@3780（转发3813-3815） |
| NPT_RAW_SCAN 0x833 | 0 只读扫描 | 0（0x0） | in_len>=24: in[0]=start(低12位清零), in[1]=want, in[2]=op；out_len>=16 | cap=(out_len/8)-2；对 i<want 且 n<cap：npt_get_entry(&g_npt, start+(i<<12), &entry)；out[2+n]=entry（失败为0）；out[0]=n,out[1]=want；info=(2+n)*8（4394-4447） | PASSIVE-only（注释539，walks tables） | 只读：npt_get_entry（4427-4440）；分配无 | 统一 | yghv_ctl_op_npt_raw_scan@4367（分支4405-4447） |
| NPT_RAW_SCAN 0x833 | 1 清除 A/D（批量） | 1（0x1） | in_len>=24: in[2]=op==1 | 同左遍历；out[2+n]=entry BEFORE clear；若 npt_get_entry 成功写回 entry & ~YGHV_NPT_AD_MASK（4434-4437）；out[0]=n,out[1]=want；info=(2+n)*8 | PASSIVE-only（注释539） | 可变：npt_write_entry 清 A/D 位（4434-4437）；输出叫 BEFORE | 统一 | yghv_ctl_op_npt_raw_scan@4367（分支4434-4437） |
| NPT_RAW_SCAN 0x833 | 其它 op | — | in_len>=24 且 op 不在 {0,1} | out[0]=0,out[1]=want；info=16；STATUS_SUCCESS（4414-4420） | PASSIVE-only（注释539） | 否（no-op） | 统一 | yghv_ctl_op_npt_raw_scan@4367（分支4414） |

| family (code) | op / 分支 | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| NPT_RAW 0x832 | 读（clr==0 / in_len<16） | —（clr为0） | out_len>=32；in_len>=8: in[0]=pa（&~0xFFF）；in_len>=16 时 in[1]=clr | npt_get_entry(&g_npt,pa,&before)；失败 → out[0..3]=0；info=32 SUCCESS（4529-4535）；成功 out[0]=1,out[1]=before,out[2]=before,out[3]=0；info=32（4537-4552） | PASSIVE-only（头注释493；walks tables） | 只读：npt_get_entry（4529） | 统一 | yghv_ctl_op_npt_raw@4453（4529-4552） |
| NPT_RAW 0x832 | 清 A/D（clr 含 bit5/bit6） | —（clr&~(AD_MASK/FLUSH)==0 且 clr!=0） | 同上；clr=in[1] 去 bit63 后的掩码 | out[0]=1；out[1]=before；out[2]=after（成功=before&~clr，写失败=before）；out[3]=实际清除的位；info=32（4537-4552）；npt_write_entry 拒绝大页时 after=before（4544） | PASSIVE-only（头注释493） | 可变：npt_write_entry 改 NPT leaf 的 A/D 位（4538-4546） | 统一 | yghv_ctl_op_npt_raw@4453（分支4517-4552） |
| NPT_RAW 0x832 | 清 A/D + 同调用 flush TLB | —（clr bit63 置位） | in[1] bit63=YGHV_NPT_FLUSH_TLB（513） | wantFlush=clr&bit63；clr&=~bit63；执行 A/D 逻辑后若有 wantFlush：yghv_hv_flush_npt_tlb()，out[3]/=FLUSH/(flushed&0xFFFF)<<32；info=32（4517-4520、4574-4579） | PASSIVE-only（头注释502-513） | 可变：请求 TLB flush（不 remap 表项）（4574-4578） | 统一 | yghv_ctl_op_npt_raw@4453（分支4574） |
| NPT_RAW 0x832 | 拒绝的 clr 掩码（A/D、FLUSH 之外的位） | — | in_len>=16: clr 含 YGHV_NPT_AD_MASK 和 bit63 之外的位 | out[0]=0（预置）；out[1]=clr（被拒掩码回显）；out[2..3]=0；info=32；STATUS_SUCCESS（4509、4521-4527） | PASSIVE-only（头注释493） | 否（拒绝，不改表项） | 统一 | yghv_ctl_op_npt_raw@4453（分支4521） |
| HANDLER_COST 0x835 | 0 读 / 其它 | 0（0x0） | in_len>=8 时 in[0]=op；否则 op=0；out_len>=24 | yghv_hv_handler_tsc_read(&total,&count)；out[0]=total,out[1]=count,out[2]=__rdtsc()；info=24（2349-2378） | PASSIVE(IOCTL)（头注释595） | 只读（不 reset） | 统一 | yghv_ctl_op_handler_cost@2334（分支2363-2377） |
| HANDLER_COST 0x835 | 1 读后 reset | 1（0x1） | in_len>=8: in[0]=1 | 同上读值后调用 yghv_hv_handler_tsc_reset()；out 3 qwords；info=24（2372-2376） | PASSIVE(IOCTL)（头注释595） | 可变：重置 handler TSC 累计（2373） | 统一 | yghv_ctl_op_handler_cost@2334（分支2372） |
| GUEST_START 0x837 | 0 读 / 其它 | 0（0x0） | out_len>=48；in_len>=8 时 in[0]=op，否则 op=0 | yghv_hv_guest_start_record(...) → out[0..5]=ripSet,rspSet,firstExitRip,realMode,writers,exitTaken；info=48（2266-2292） | PASSIVE(IOCTL) | 只读（op!=1 不调用 reset） | 统一 | yghv_ctl_op_guest_start@2250（分支2278-2289） |
| GUEST_START 0x837 | 1 读后 reset | 1（0x1） | out_len>=48；in_len>=8: in[0]=1 | 先填充 out[0..5]，再 yghv_hv_guest_start_reset()；info=48（2280-2289） | PASSIVE(IOCTL) | 可变：重置 guest start 记录（2286） | 统一 | yghv_ctl_op_guest_start@2250（分支2286） |
| ETW 0x83C | 0 QUERY | 0（0x0） | in_len>=24 (yghv_ioctl_3req_t {op,pad,a,b})；out_len>=64（5177-5180） | yghv_etw_query(&flags)；out[0]=flags,out[1]=reason,out[2]=yghv_etw_last_status()；info=24（5183-5193） | PASSIVE(IOCTL) | 只读：查询 tracing session flags（5185-5191） | 统一 | yghv_ctl_op_etw@5170（case 5183） |
| ETW 0x83C | 1 CLEAR | 1（0x1） | in_len>=24；out_len>=64 | yghv_etw_apply(0,&st)；out[0..7]=flags_before,flags_after,changed,reason,queries,updates,restores,entry_va；info=64（5195-5207） | PASSIVE(IOCTL) | 可变：yghv_etw_apply 清除系统调用标志（5198） | 统一 | yghv_ctl_op_etw@5170（case 5195-5222） |
| ETW 0x83C | 2 RESTORE | 2（0x2） | in_len>=24；out_len>=64 | yghv_etw_apply(1,&st)；out 8 qwords 同上；info=64（5195-5207） | PASSIVE(IOCTL) | 可变：yghv_etw_apply 恢复保存的基线（5198） | 统一 | yghv_ctl_op_etw@5170（case 5195-5222） |
| ETW 0x83C | 3 STATS | 3（0x3） | in_len>=24；out_len>=64 | yghv_etw_stats(&u,&q,&rs,&last)；out[0..3]=u,q,rs,last；info=32（5224-5229） | PASSIVE(IOCTL) | 只读：yghv_etw_stats（5226-5228） | 统一 | yghv_ctl_op_etw@5170（case 5224） |
| ETW 0x83C | 其它 | — | op 不在 {0,1,2,3} | STATUS_INVALID_PARAMETER；info=0（5231-5233） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_etw@5170（default 5231） |
| HIDEPAGE 0x83D | 0 HIDE | 0（0x0） | in_len>=40 (yghv_ioctl_hidereq_t {op,pad,gpa,va,decoy,pid})；out_len>=64（5248-5251） | yghv_hide_page(gpa,va,pid,decoy,&why)；out[0]=ok,out[1]=why,out[2]=yghv_hide_count(),out[3]=yghv_hide_zero_page(),out[4]=yghv_hide_last_risk(),out[5]=yghv_xpage_last_stage()；info=48（5254-5271） | PASSIVE(IOCTL) | 可变：yghv_hide_page 在两个 NPT 表隐藏页（5256-5263）；va/pid 缺失时按头注释 grader 拒绝（1549-1550） | 统一 | yghv_ctl_op_hidepage@5241（case 5254） |
| HIDEPAGE 0x83D | 1 UNHIDE | 1（0x1） | in_len>=40；out_len>=64；用 in.gpa | yghv_unhide_page(gpa,&why)；out[0]=ok,out[1]=why,out[2]=yghv_hide_count()；info=24（5273-5280） | PASSIVE(IOCTL) | 可变：yghv_unhide_page 恢复隐藏页（5275-5277） | 统一 | yghv_ctl_op_hidepage@5241（case 5273） |
| HIDEPAGE 0x83D | 2 STATS | 2（0x2） | in_len>=40；out_len>=64 | yghv_hide_stats(&ins,&res,&fail,&live)；out[0..3]=ins,res,fail,live；info=32（5282-5287） | PASSIVE(IOCTL) | 只读：yghv_hide_stats（5284-5286） | 统一 | yghv_ctl_op_hidepage@5241（case 5282） |
| HIDEPAGE 0x83D | 3 COUNT | 3（0x3） | in_len>=40；out_len>=64 | out[0]=yghv_hide_count()；info=8（5289-5291） | PASSIVE(IOCTL) | 只读：yghv_hide_count（5290） | 统一 | yghv_ctl_op_hidepage@5241（case 5289） |
| HIDEPAGE 0x83D | 其它 | — | op 不在 {0,1,2,3} | STATUS_INVALID_PARAMETER（5293-5295） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_hidepage@5241（default 5293） |
| APC 0x83E | 0 RUN | 0（0x0） | in_len>=24 (yghv_ioctl_3req_t: a=pid, b=RIP)；out_len>=64（5310-5313） | yghv_apc_run(in.a,in.b,&st)；out[0]=reason,out[1]=tid_chosen,out[2]=rip_after,out[3]=threads_seen,out[4]=gui_threads,out[5]=frozen_skipped,out[6..7]=0；info=64（5316-5330） | PASSIVE(IOCTL) | 可变：yghv_apc_run 在目标线程排 APC（5318-5323） | 统一 | yghv_ctl_op_apc@5303（case 5316） |
| APC 0x83E | 1 STATS | 1（0x1） | in_len>=24；out_len>=64 | yghv_apc_stats(&att,&ok,&nog,&ff)；out[0..3]=att,ok,nog,ff；info=32（5332-5337） | PASSIVE(IOCTL) | 只读：yghv_apc_stats（5334-5336） | 统一 | yghv_ctl_op_apc@5303（case 5332） |
| APC 0x83E | 其它 | — | op 不在 {0,1} | STATUS_INVALID_PARAMETER（5339-5341） | PASSIVE(IOCTL) | 否 | 统一 | yghv_ctl_op_apc@5303（default 5339） |

### 4.5 外部 dispatcher family（PROC / INJECT / PT / WIN）——子 op 仅登记头文件声明，实现未读

以下 4 个 family 的 IOCTL 码在主 dispatch 中可见，但子 op 分派进入各自模块：yghv_proc_dispatch（5101）、yghv_inject_dispatch（5135-5136）、yghv_pt_dispatch（5366）、yghv_win_dispatch（1882）。本次只读了四个目标文件，未读这些模块的实现；因此“输入/输出”仅在头文件写明时照录并标注“头文件描述，未读实现”；子 op 的逐项鉴权（owner/CR3/SeDebug 之外）与可变性一律标“未证实”。公共事实：handler 入口只有 AUTH_IOCTL（§2.2）；上下文为 PASSIVE(IOCTL)；输入/输出缓冲分别过 in_len/out_len（PROC/INJECT/PT 有最小值检查）。

| family (handler) | op | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 0（0x0）SNAPSHOT | —（op字段） | pid ignored; arg0=max entries（头文件描述，未读实现） | entry list（每项4 qwords，YGHV_PROC_ENTRY_QWORDS=4）；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：快照读取） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 1（0x1）QUERY | —（op字段） | pid=target（头文件描述） | one entry + name；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：查询） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 2（0x2）PROT | —（op字段） | pid=target; arg0=new level byte | old byte, new byte；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：改保护等级） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 3（0x3）SUSPEND | —（op字段） | pid=target; arg0=1 suspend / 0 resume | 未在头文件写明；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：挂起/恢复） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 4（0x4）TERM | —（op字段） | pid=target; arg1=exit status; flags bit0=YGHV_PROC_TERM_CLEAR_PROT(0x1), bit1=YGHV_PROC_TERM_FORCE(0x2); 1000-1027 | 未在头文件写明（注释1006-1008提及报告两次结果）；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：终止进程） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 5（0x5）OFFSETS | —（op字段） | 无参数（头文件描述） | 4 qwords；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：读 offsets） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 6（0x6）SIG | —（op字段） | 无参数（头文件描述） | 7 qwords；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：读 sig） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 7（0x7）THREADS | —（op字段） | pid=target; arg0=max entries | thread list（每项2 qwords，YGHV_PROC_TENTRY_QWORDS=2）；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：线程枚举） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 8（0x8）TOKEN | —（op字段） | pid=source; arg1=destination | token address；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：token 替换/复制） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 9（0x9）HIDE | —（op字段） | pid=target; arg0=1 hide / 0 unhide | 头文件注释878：REFUSED, see .c（实现未读）；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件注释称被拒绝） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 10（0xa）GUARD | —（op字段） | 头文件仅定义 YGHV_PROC_OP_GUARD=10（915），未给参数/返回说明 | 未读实现，未证实；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未读实现，未证实 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 11（0xb）GUARD_STATS | —（op字段） | 头文件仅定义 YGHV_PROC_OP_GUARD_STATS=11（916） | 未读实现，未证实；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未读实现，未证实 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 12（0xc）DISGUISE | —（op字段） | 头文件仅定义 YGHV_PROC_OP_DISGUISE=12（917） | 未读实现，未证实；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未读实现，未证实 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 13（0xd）ESCALATE | —（op字段） | 头文件仅定义 YGHV_PROC_OP_ESCALATE=13（918） | 未读实现，未证实；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未读实现，未证实 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 14（0xe）HIDE_THREAD | —（op字段） | 头文件仅定义 YGHV_PROC_OP_HIDE_THREAD=14（919） | 未读实现，未证实；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未读实现，未证实 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 15（0xf）NOTIFY | —（op字段） | pid ignored; arg0=max entries | create/exit ring；注释9.620：32 records×4 qwords，YGHV_PROC_NOTIFY_QWORDS=4（1030-1037）；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件语义：读事件环） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |
| PROC 0x838 (yghv_ctl_op_proc@5086 → yghv_proc_dispatch@5101) | 16（0x10）TOKFIELDS | —（op字段） | arg0 low32=expected integrity INDEX, high32=expected SessionId; arg1=expected TokenType(1/2)（945-950、994-996、952） | 8 qwords：ok/base offset/integrity/session/type/reason（头文件948、998）；返回长度由 dispatch 的 procInfo 给出（5100-5102），未读实现未证实 | PASSIVE(IOCTL)（子 op 内上下文未读，未证实） | 未证实（头文件注释975-977：只读；未读实现） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_proc@5086；yghv_proc_dispatch@5101 |

| family (handler) | op | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 0（0x0）ALLOC | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | pid, va(in=preferred/out=granted), arg0=size, flags=protect | 8-qword 回复头 [ok,status或count,va或tid,bytes,4..7 reserved]；8-qword 头见1074-1076；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：分配） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 1（0x1）WRITE | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | pid, va, arg0=length; payload 紧跟 header（头文件1068） | 同上通用 8-qword 头；payload 上限 YGHV_INJECT_MAX_PAYLOAD=4000（1081）；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：写入） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 2（0x2）FREE | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | pid, va, arg0=size | 8-qword 头；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：释放） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 3（0x3）THREAD | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | pid, arg0=start VA, arg1=argument, flags bit0=YGHV_INJECT_F_SUSPEND(0x1)（1070、1090） | 8-qword 头；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：创建线程） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 4（0x4）APC | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | pid, arg0=routine VA, arg1=argument, flags=thread id | 8-qword 头；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：排 APC） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 5（0x5）STATS | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | 无参数（头文件1072） | 8 qwords（头文件1072）；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：统计） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 12（0xc）CTX | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | overlay yghv_ioctl_inj_xthread_req_t 40B: op,pid,tid,flags,rip,arg,rsp（1102-1124、1143-1151） | 8-qword 头；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：上下文切换） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 13（0xd）HIJACK | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | 同 overlay；tid, flags, rip, arg, rsp | 8-qword 头；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：线程劫持） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |
| INJECT 0x839 (yghv_ctl_op_inject@5117 → yghv_inject_dispatch@5135) | 14（0xe）EARLY | —（op字段；结构 yghv_ioctl_inject_req_t 40B，1092-1100；payload在40B后，5132-5134） | 同 overlay；flags 可用 YGHV_INJ_XT_NO_FREEZE(0x1)、RESUME(0x2)、VIA_API(0x4)（1126-1141） | 8-qword 头；info 由 injInfo 给出（5131-5152），未读实现未证实 | PASSIVE(IOCTL)（子 op 未读，未证实） | 未证实（头文件语义：APC 提前/恢复） | 统一；子 op 策略未读，未证实 | yghv_ctl_op_inject@5117；yghv_inject_dispatch@5135 |

| family (handler) | op | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 0（0x0）CR3 | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | pid | raw, dtb, pcid, noflush；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 1（0x1）TREE | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | pid, va | all four entries + their table PAs；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 2（0x2）MAP | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | pid, va(start), end | counts, page sizes, first gap；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 3（0x3）PAGES | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | pid, va(start), end, max | mapped page rows；每行4 qwords: va,pa,size,flags<<32/pad；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 4（0x4）STATS | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | 无参数 | 8 counters（基础），有空间时11 qwords（追加 pt_reg slot count/NPT_PT_REG_CAP/refused，1223-1225）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 5（0x5）REV | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | r.va=target PA, max, flags;头注释：不取 pid，flags bit0 要求重扫 kernel half（1173-1177） | 4-qword rows: pid,va,pa,level/writable；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 6（0x6）BITS | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | 未在头文件给请求字段细节 | 12 qwords（1249、1251）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 7（0x7）SELFMAP | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | 未在头文件给请求字段细节 | 头文件仅说明“does this CR3 have a self-referencing PML4 entry”（1252-1253）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 8（0x8）TLBF | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | 未在头文件给请求字段细节 | 8 qwords（1263-1265）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 9（0x9）SHADOWDIFF | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | r.va=armed GVA, r.max=最多报告差异数(0=summary only, cap 32)（1286-1287） | 8+2*max qwords（1289-1295）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 10（0xa）SPLIT | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | r.va=GPA to split（1328） | 8 qwords（1330-1342）；头注释说明 PASSIVE-only（1318-1321）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | 头注释：PASSIVE-only（1318-1321）；入口 PASSIVE(IOCTL) | 可变（头文件语义：2MB→4KB split，分配页表；未读实现）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 11（0xb）CANMERGE | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | r.va=任意 GPA in 2MB region（1367） | 8 qwords；头注释：never writes（1363）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 12（0xc）MERGE | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | r.va=任意 GPA in 2MB region（1391） | 8 qwords（1393-1404）；头注释：无 TLB flush（1406）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 可变（头文件语义：合并512 leaf 为2MB；未读实现）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |
| PT 0x83A (yghv_ctl_op_pt@5348 → yghv_pt_dispatch@5366) | 13（0xd）XGRADE | —（op字段；yghv_ioctl_pt_req_t 32B，1457-1464） | pid, va=要评分的VA, end=要评分的GPA或0按pid翻译, max=保留0（1426-1431） | 10 qwords（1433-1444）；info 由 ptInfo 给出（5364-5367）；头文件描述，未读实现 | PASSIVE(IOCTL)（子 op 未读，未证实） | 只读（头文件语义：1410-1455 声明 XGRADE 只评分不写表）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_pt@5348；yghv_pt_dispatch@5366 |

| family (handler) | op | 值 | 输入 | 输出 | 上下文 | 可变 | 鉴权 | handler 符号@行 |
|---|---|---|---|---|---|---|---|---|
| WIN 0x83B (yghv_ctl_op_win@1868 → yghv_win_dispatch@1882) | 0（0x0）SET | —（op字段；in_len>=sizeof(yghv_ioctl_win_req_t)=40B，1485-1493、1877） | 未读实现（头文件无字段语义）（请求结构 op,affinity,hwnd,flags,_pad,arg0,arg1） | 未读实现，未证实；info 由 winInfo 给出（1876-1883） | PASSIVE(IOCTL)；头注释要求调用线程拥有 GUI 状态（1466-1473） | 未证实；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_win@1868；yghv_win_dispatch@1882 |
| WIN 0x83B (yghv_ctl_op_win@1868 → yghv_win_dispatch@1882) | 1（0x1）GET | —（op字段；in_len>=sizeof(yghv_ioctl_win_req_t)=40B，1485-1493、1877） | 未读实现（请求结构 op,affinity,hwnd,flags,_pad,arg0,arg1） | 未读实现，未证实；info 由 winInfo 给出（1876-1883） | PASSIVE(IOCTL)；头注释要求调用线程拥有 GUI 状态（1466-1473） | 未证实；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_win@1868；yghv_win_dispatch@1882 |
| WIN 0x83B (yghv_ctl_op_win@1868 → yghv_win_dispatch@1882) | 2（0x2）STATS | —（op字段；in_len>=sizeof(yghv_ioctl_win_req_t)=40B，1485-1493、1877） | 未读实现（请求结构 op,affinity,hwnd,flags,_pad,arg0,arg1） | 未读实现，未证实；info 由 winInfo 给出（1876-1883） | PASSIVE(IOCTL)；头注释要求调用线程拥有 GUI 状态（1466-1473） | 未证实；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_win@1868；yghv_win_dispatch@1882 |
| WIN 0x83B (yghv_ctl_op_win@1868 → yghv_win_dispatch@1882) | 3（0x3）POST | —（op字段；in_len>=sizeof(yghv_ioctl_win_req_t)=40B，1485-1493、1877） | 未读实现；头注释仅说“post a message to a window”（1483）（请求结构 op,affinity,hwnd,flags,_pad,arg0,arg1） | 未读实现，未证实；info 由 winInfo 给出（1876-1883） | PASSIVE(IOCTL)；头注释要求调用线程拥有 GUI 状态（1466-1473） | 未证实（头文件语义：向窗口发消息）；未读实现 | 统一；子 op 策略未读，未证实 | yghv_ctl_op_win@1868；yghv_win_dispatch@1882 |

## 5. registry 通道（yghv_regchan.c / yghv_regchan.h）

### 5.1 现状与协议（全部实读）

- 通道定位：没有 device object/符号链接/IRP；调用者写注册表值，驱动在注册表 POST 回调里执行并写回另一个值（yghv_regchan.h:13-15、41-51；yghv_regchan.c:1-24）。
- 键与值：YGHV_REGCHAN_KEY = \Registry\Machine\Software\YuanGuardHV；YGHV_REGCHAN_VAL_REQ = cmd；YGHV_REGCHAN_VAL_RSP = rsp；magic = 0x59474331（头文件71-76）。
- 请求 YGHV_REGCHAN_REQ（40B）：uint32 magic; uint32 op; uint64 arg0..arg3（头文件79-86）。响应 YGHV_REGCHAN_RSP（56B）：uint32 magic; uint32 reason; uint64 out[6]（头文件88-92）。头文件声明协议只含整数、不含指针（头文件23-39），实现只做 RtlCopyMemory(req/rsp)（yghv_regchan.c:262-292）。
- 启动 yghv_regchan_start(driver)（.c:328-366）：已启动直接返回1（334-335）；ZwCreateKey(KEY_SET_VALUE|KEY_QUERY_VALUE|KEY_CREATE_SUB_KEY, REG_OPTION_VOLATILE)（347-349）；创建失败返回0（350-351）；CmRegisterCallbackEx(yghv_rc_callback, altitude L"429628", driver, NULL, &g_rc_cookie, NULL)（354-358）；g_rc_last_status=NTSTATUS（359）；失败返回0（361-362）；成功 g_rc_started=1（364）。
- 停止 yghv_regchan_stop（.c:368-375）：CmUnRegisterCallback 若 cookie 非0（371-372），清 cookie 和 started；不删除键或值（头文件132 明确 “the key stays; its values are the reply channel”）；键为 VOLATILE，重启后消失（.c:337-341）。
- 统计导出 yghv_regchan_stats（.c:377-385）导出 requests/handled/replies/reenters/rejects；yghv_regchan_last_status（387-389）返回注册 NTSTATUS。主流程调用点由 grep 命中 main.c:6038（start）、main.c:4555（stats）、main.c:4556/5490（stop）；main.c 不在本次四文件读取范围，上下文未读。
- 回调 yghv_rc_callback（.c:196-326）只处理 RegNtPostSetValueKey（211-212）；要求 post/pre 非空（214-233）；值名长度等于 sizeof(L"cmd")-sizeof(WCHAR) 且与 cmd 忽略大小写比较相等（235-244）；每 CPU 深度计数（60-70、246）深度>1 时 g_rc_reenters++ 并直接返回 SUCCESS，不写回复（248-252）；post->Status 失败 → rejects++ 返回（256-260）；数据必须非空、DataSize==sizeof(req)==40、Type==REG_BINARY（265-285），否则只有前4字节 magic 匹配才 rejects++（273-282）并返回；__try copy（287-292）；magic!=YGHV_REGCHAN_MAGIC → 直接返回 SUCCESS，不计数（294-297）；magic 匹配 → requests++（299）；KeAreAllApcsDisabled() 为真 → rsp.reason=IRQL、rejects++、last_reason=IRQL、返回 SUCCESS，不写回复（307-315）；handled++（317）；(void)yghv_rc_dispatch(&req,&rsp)（318）；last_reason=rsp.reason（319）；if (yghv_rc_write_response(&rsp)) replies++（321-322）；depth--（324）；return STATUS_SUCCESS（325）。
- 响应写入 yghv_rc_write_response（.c:79-105）：ZwCreateKey(YGHV_REGCHAN_KEY, KEY_SET_VALUE, REG_OPTION_VOLATILE)（91-92）；ZwSetValueKey(rsp, REG_BINARY, sizeof(*rsp))（99-100）；失败返回0（93-94、104）。

### 5.2 registry cmd 枚举与可执行 op 集（yghv_rc_dispatch，yghv_regchan.c:112-184）

鉴权列说明：回调入口没有 SeSinglePrivilegeCheck/PID/CR3/owner_process 检查（.c:196-326 全读无此调用）；唯一约束是“能写对应键值”的注册表 ACL（头文件20-24、29-30 自称 “It is not an authorization boundary”）。表中“键写ACL（仅）”即指此。

| cmd | 值 | arg 字段 | out[0..5] / 行为 | 可变 | 鉴权要求（实读） | handler 符号@行 | 回复写入 |
|---|---|---|---|---|---|---|---|
| PING | 0（0x0） | 无 arg | out[0]=1（protocol version）；out[1]=YGHV_RC_APC_RUN+1=6（ops known）；reason=OK；返回 STATUS_SUCCESS（117-120） | 只读 | 键写ACL（仅）（.c无额外鉴权） | yghv_rc_dispatch@112（case 117） | yghv_rc_callback→write_response@321→yghv_rc_write_response@79 |
| ETW_QUERY | 1（0x1） | 无 arg | yghv_etw_query(&flags)；out[0]=flags；out[1]=reason；rsp.reason = (reason==YGHV_ETW_OK)?OK:CALL_FAILED；out[2..5] 保持 0（123-130） | 只读（调用 query；下层未读） | 键写ACL（仅） | yghv_rc_dispatch@112（case 122） | 同上 |
| ETW_APPLY | 2（0x2） | arg0=0 clear / 1 restore（头文件97）；按 (int)arg0 传给 yghv_etw_apply | yghv_etw_apply((int)arg0,&state)；out[0]=flags_before,out[1]=flags_after,out[2]=changed,out[3]=reason,out[4]=queries,out[5]=updates；rsp.reason=OK 或 CALL_FAILED（132-144） | 可变（调用 apply；下层实现未读） | 键写ACL（仅） | yghv_rc_dispatch@112（case 132） | 同上 |
| HIDE_PAGE | 3（0x3） | arg0=gpa,arg1=va,arg2=pid,arg3=decoy（头文件98、148-150） | yghv_hide_page(arg0,arg1,arg2,arg3,&why)；out[0]=reason,out[1]=why；rsp.reason=(reason?OK:CALL_FAILED)（151-156）；out[2..5]=0 | 可变（隐藏页；下层实现未读） | 键写ACL（仅） | yghv_rc_dispatch@112（case 146） | 同上 |
| UNHIDE | 4（0x4） | arg0=gpa（头文件99） | yghv_unhide_page(arg0,&why)；out[0]=reason,out[1]=why；rsp.reason=(reason?OK:CALL_FAILED)（161-165） | 可变（下层实现未读） | 键写ACL（仅） | yghv_rc_dispatch@112（case 159） | 同上 |
| APC_RUN | 5（0x5） | arg0=pid,arg1=RIP to run（头文件100） | yghv_apc_run_simple((ULONG)arg0,arg1,&tid,&why)；out[0]=reason,out[1]=tid（which thread queued）,out[2]=why；rsp.reason=(reason?OK:CALL_FAILED)（171-176） | 可变（下层实现未读） | 键写ACL（仅） | yghv_rc_dispatch@112（case 168） | 同上 |
| 其它 op | 不在 0..5 | 按 req->op 进 switch default | rsp->reason=BAD_OP；g_rc_rejects++；dispatch 返回 STATUS_INVALID_PARAMETER；回调忽略该返回值 (void)（179-183、318），仍经 321 写 rsp（reason=BAD_OP） | 无副作用（拒绝码 4） | 键写ACL（仅） | yghv_rc_dispatch@112（default 179） | 同上 |

枚举值摘要（yghv_regchan.h:94-101）：PING=0、ETW_QUERY=1、ETW_APPLY=2、HIDE_PAGE=3、UNHIDE=4、APC_RUN=5；共 6 个 cmd（PING 的 out[1] 也返回 6）。

reason 枚举（头文件103-113）：OK=0、NOT_STARTED=1、BAD_MAGIC=2、BAD_SIZE=3、BAD_OP=4、IRQL=5、CALL_FAILED=6、NO_REPLY=7、REENTRANT=8。实现中实读到的赋值只有：OK（113-114 初值、128/142/155/164/175 条件）、CALL_FAILED（128/142/155/164/175）、BAD_OP（180）、IRQL（309、312）。对全 YuanGuardHV/hv 做 grep：NOT_STARTED/BAD_MAGIC/BAD_SIZE/NO_REPLY/REENTRANT 只出现在 yghv_regchan.h 的定义行，未在任何实现文件中被赋值（grep 结果只含头文件105-112 行）——这些 reason 码当前是死枚举。

### 5.3 registry 通道现状缺口（每条带实读证据）

| 编号 | 缺口 | 证据（行号） |
|---|---|---|
| R1 | 无独立调用者鉴权：仅“谁可写注册表”决定；无 SE_DEBUG、owner_process、CR3、SID 检查。头文件自己写明“不是授权边界”。 | yghv_regchan.h:18-24、29-30；yghv_regchan.c:196-326 全文无相关调用 |
| R2 | 回调不校验键对象/路径：只比较值名 cmd（长度8字节、忽略大小写），不比较 post->Object 或注册表键路径；在已读代码里，任何键下名为 cmd、40B、REG_BINARY、magic 匹配的值都会进入 dispatch。 | yghv_regchan.c:235-244、265-299（无 Object/Key path 比较） |
| R3 | 只暴露 6 个 cmd，且是 ETW/HIDE/APC 的窄子集；没有 reset/stats 读取命令（统计仅 yghv_regchan_stats 导出），没有 PROC/INJECT/PT/VIEW/WATCH/TIME 等 registry 对应物。 | yghv_regchan.h:94-101；yghv_regchan.c:116-183；377-385 |
| R4 | 未实现 reason 码：NOT_STARTED、BAD_MAGIC、BAD_SIZE、NO_REPLY、REENTRANT 只定义不赋值；重入路径只 g_rc_reenters++ 后返回 SUCCESS，不写 rsp；magic 不匹配直接返回且不计数。 | yghv_regchan.h:103-113；yghv_regchan.c:248-252、273-282、294-297；全 hv grep 仅头文件命中 |
| R5 | 大小/类型错误不计入 rejects 除非 magic 匹配：pre->Data 为空或 DataSize!=40 或 Type!=REG_BINARY 时，只有前 4 字节 magic 匹配才 rejects++；不匹配就静默忽略，没有 BAD_SIZE 回复。 | yghv_regchan.c:265-285 |
| R6 | IRQL 受限时：构造 rsp.reason=IRQL、rejects++、last_reason=IRQL 后直接 return，不写 rsp；客户端可能读到旧的/缺失的回复；handled 不递增。 | yghv_regchan.c:301-315；317-322 |
| R7 | rsp 写失败被吞：yghv_rc_write_response 失败只少一次 replies++（if 判断），不记录 NO_REPLY，不重试，不返回错误给调用者；dispatch 返回值也被 (void) 忽略。 | yghv_regchan.c:79-105、318-322 |
| R8 | bad op 仍写回复且回调返回 SUCCESS：dispatch 返 STATUS_INVALID_PARAMETER，但回调返回 STATUS_SUCCESS 并写 rsp.reason=BAD_OP；调用者的注册表写本身不会被判失败。 | yghv_regchan.c:179-183、318-325 |
| R9 | 参数基本不校验：ETW_APPLY 的 arg0 直接 (int) 传入；HIDE_PAGE/UNHIDE/APC_RUN 的参数直接传入被调函数；regchan.c 本身无范围检查（被调函数内部未读，未证实）。 | yghv_regchan.c:134、151-152、161、171 |
| R10 | 启动/停止生命周期：start 失败只返回 0，无日志；若 ZwCreateKey 成功而 CmRegisterCallbackEx 失败，键已创建但无回调；stop 不删除键值（仅注销回调），rsp 值可残留；g_rc_started 在失败时不置位。 | yghv_regchan.c:328-366、368-375 |
| R11 | 键未显式设置安全描述符：ZwCreateKey 的参数只有访问掩码/OBJECT_ATTRIBUTES，本文件未见 SD 参数或 ACL 设置；实际 DACL 由系统默认决定，未验证。 | yghv_regchan.c:342-349；91-92 |
| R12 | 无状态/无认证：请求无 seq/签名/tag/会话；唯一校验是 magic+size+type+值名；可重放同一 40B 请求。 | yghv_regchan.c:262-299；头文件79-92 |
| R13 | 回复信道共享：所有 op 写同一个 rsp 值，无请求-响应配对；并发调用者可能互相覆盖回复；只按 CPU 深度拒绝嵌套，不按调用者隔离。 | yghv_regchan.h:72-73；yghv_regchan.c:44、246-252、321-322 |

## 6. IOCTL 定义行与 dispatch 实读映射（机器可读主键）

生成方式：本轮从 control_ioctl.h 文本中提取每个 IOCTL_YGHV_* 的 #define 与 YGHV_CTL_CODE 的第二个参数，再在 control_device.c:5432-5716 内查同名 case。共 63 个名字；无缺失 case（MEM_READ/MEM_WRITE 共用一个 case 体，case 分别位于其各自行）。完整 CTL 码 = 0x59470000 + (F<<2)。

| family | 函数号 F | 完整 CTL 码 | 定义行 | dispatch case 行 |
|---|---|---|---|---|
| SET_TARGET | 0x800 | 0x59472000 | control_ioctl.h:13 | control_device.c:5433 |
| ADD_PAGE | 0x801 | 0x59472004 | control_ioctl.h:15 | control_device.c:5437 |
| REMOVE_PAGE | 0x802 | 0x59472008 | control_ioctl.h:17 | control_device.c:5441 |
| START_PROTECT | 0x803 | 0x5947200C | control_ioctl.h:19 | control_device.c:5445 |
| STOP_PROTECT | 0x804 | 0x59472010 | control_ioctl.h:21 | control_device.c:5449 |
| GET_STATE | 0x805 | 0x59472014 | control_ioctl.h:23 | control_device.c:5453 |
| GET_TARGET | 0x806 | 0x59472018 | control_ioctl.h:25 | control_device.c:5457 |
| GET_PAGES | 0x807 | 0x5947201C | control_ioctl.h:27 | control_device.c:5461 |
| GET_HOOKS | 0x808 | 0x59472020 | control_ioctl.h:29 | control_device.c:5465 |
| CLEAR | 0x809 | 0x59472024 | control_ioctl.h:31 | control_device.c:5479 |
| SET_CONFIG | 0x80A | 0x59472028 | control_ioctl.h:33 | control_device.c:5483 |
| GET_CONFIG | 0x80B | 0x5947202C | control_ioctl.h:35 | control_device.c:5487 |
| INSTALL_HOOK | 0x80C | 0x59472030 | control_ioctl.h:37 | control_device.c:5491 |
| REMOVE_HOOK | 0x80D | 0x59472034 | control_ioctl.h:39 | control_device.c:5495 |
| GET_TARGETS | 0x80E | 0x59472038 | control_ioctl.h:41 | control_device.c:5469 |
| GET_LASTHIT | 0x80F | 0x5947203C | control_ioctl.h:43 | control_device.c:5474 |
| ADD_PAGE_FOR_PID | 0x810 | 0x59472040 | control_ioctl.h:45 | control_device.c:5499 |
| REMOVE_PAGE_FOR_PID | 0x811 | 0x59472044 | control_ioctl.h:47 | control_device.c:5503 |
| SET_FAKE_MODE | 0x812 | 0x59472048 | control_ioctl.h:49 | control_device.c:5507 |
| SET_FAKE_TLB | 0x813 | 0x5947204C | control_ioctl.h:80 | control_device.c:5511 |
| SET_SYNC | 0x814 | 0x59472050 | control_ioctl.h:86 | control_device.c:5515 |
| PTE_PROBE | 0x815 | 0x59472054 | control_ioctl.h:92 | control_device.c:5519 |
| MEM_READ | 0x816 | 0x59472058 | control_ioctl.h:96 | control_device.c:5523 |
| MEM_WRITE | 0x817 | 0x5947205C | control_ioctl.h:98 | control_device.c:5524 |
| MEM_ENGINE | 0x818 | 0x59472060 | control_ioctl.h:101 | control_device.c:5528 |
| MEM_SCAN | 0x819 | 0x59472064 | control_ioctl.h:104 | control_device.c:5536 |
| SELFMAP | 0x81A | 0x59472068 | control_ioctl.h:109 | control_device.c:5540 |
| MEM_COOP | 0x81B | 0x5947206C | control_ioctl.h:114 | control_device.c:5666 |
| MEM_SCAN_REV | 0x81C | 0x59472070 | control_ioctl.h:121 | control_device.c:5662 |
| ISLAND | 0x81D | 0x59472074 | control_ioctl.h:135 | control_device.c:5658 |
| NPT_REMAP | 0x81E | 0x59472078 | control_ioctl.h:264 | control_device.c:5654 |
| VIEW | 0x81F | 0x5947207C | control_ioctl.h:143 | control_device.c:5618 |
| WATCH | 0x820 | 0x59472080 | control_ioctl.h:168 | control_device.c:5610 |
| TIME | 0x821 | 0x59472084 | control_ioctl.h:175 | control_device.c:5614 |
| CACHE | 0x822 | 0x59472088 | control_ioctl.h:182 | control_device.c:5544 |
| BP | 0x823 | 0x5947208C | control_ioctl.h:257 | control_device.c:5606 |
| FRAME | 0x824 | 0x59472090 | control_ioctl.h:254 | control_device.c:5602 |
| FAIL | 0x825 | 0x59472094 | control_ioctl.h:251 | control_device.c:5598 |
| GUARD | 0x826 | 0x59472098 | control_ioctl.h:248 | control_device.c:5594 |
| PA | 0x827 | 0x5947209C | control_ioctl.h:246 | control_device.c:5570 |
| SENTRY | 0x828 | 0x594720A0 | control_ioctl.h:227 | control_device.c:5566 |
| AUTH | 0x829 | 0x594720A4 | control_ioctl.h:243 | control_device.c:5670 |
| EXITMASK | 0x82A | 0x594720A8 | control_ioctl.h:292 | control_device.c:5590 |
| MEM_BENCH | 0x82B | 0x594720AC | control_ioctl.h:322 | control_device.c:5532 |
| NPT_VIEW | 0x82C | 0x594720B0 | control_ioctl.h:349 | control_device.c:5650 |
| SHARE | 0x82D | 0x594720B4 | control_ioctl.h:378 | control_device.c:5626 |
| LINK_HIDE | 0x82E | 0x594720B8 | control_ioctl.h:399 | control_device.c:5622 |
| SECTIONS | 0x82F | 0x594720BC | control_ioctl.h:422 | control_device.c:5634 |
| SECTION_HIDE | 0x830 | 0x594720C0 | control_ioctl.h:677 | control_device.c:5630 |
| PA_TO_SECTION | 0x831 | 0x594720C4 | control_ioctl.h:457 | control_device.c:5638 |
| NPT_RAW | 0x832 | 0x594720C8 | control_ioctl.h:495 | control_device.c:5646 |
| NPT_RAW_SCAN | 0x833 | 0x594720CC | control_ioctl.h:541 | control_device.c:5642 |
| EXIT_CODES | 0x834 | 0x594720D0 | control_ioctl.h:563 | control_device.c:5586 |
| HANDLER_COST | 0x835 | 0x594720D4 | control_ioctl.h:597 | control_device.c:5582 |
| VIRT_COUNTS | 0x836 | 0x594720D8 | control_ioctl.h:621 | control_device.c:5578 |
| GUEST_START | 0x837 | 0x594720DC | control_ioctl.h:644 | control_device.c:5574 |
| PROC | 0x838 | 0x594720E0 | control_ioctl.h:894 | control_device.c:5688 |
| INJECT | 0x839 | 0x594720E4 | control_ioctl.h:1077 | control_device.c:5692 |
| PT | 0x83A | 0x594720E8 | control_ioctl.h:1179 | control_device.c:5696 |
| WIN | 0x83B | 0x594720EC | control_ioctl.h:1475 | control_device.c:5553 |
| ETW | 0x83C | 0x594720F0 | control_ioctl.h:1506 | control_device.c:5701 |
| HIDEPAGE | 0x83D | 0x594720F4 | control_ioctl.h:1508 | control_device.c:5705 |
| APC | 0x83E | 0x594720F8 | control_ioctl.h:1510 | control_device.c:5709 |

## 7. switch(op)/分支 实读证据与覆盖核对

本轮对 control_device.c 执行 grep 正则 switch\s*\( 得 13 处命中（行号即 switch 所在行）：
- 1833：yghv_ctl_op_cache（1797起）-> op 0..3
- 2473：yghv_ctl_op_exitmask（2432起）-> op 1..6 显式 case；0 与 default break 到 readback
- 2636：yghv_ctl_op_guard（2583起）-> op 0..8，default
- 2852：yghv_ctl_op_frame（2818起）-> op 0..3，default
- 3047：yghv_ctl_op_bp（2930起）-> op 0,1,2,3，default（case 顺序 0,1,3,2）
- 3160：yghv_ctl_op_watch（3126起）-> op 0..4，default
- 3317：yghv_ctl_op_time（3283起）-> op 0..4，default
- 3417：yghv_ctl_op_view（3345起）-> op 0..16，default
- 3866：yghv_ctl_op_share（3839起）-> op 0,2,1,3/default 四个出口全部提前 return
- 5182：yghv_ctl_op_etw（5170起）-> ETW_OP QUERY 0 / CLEAR 1 / RESTORE 2 / STATS 3，default INVALID_PARAMETER
- 5253：yghv_ctl_op_hidepage（5241起）-> HIDE_OP HIDE 0 / UNHIDE 1 / STATS 2 / COUNT 3，default INVALID_PARAMETER
- 5315：yghv_ctl_op_apc（5303起）-> APC_OP RUN 0 / STATS 1，default INVALID_PARAMETER
- 5432：yghv_control_dispatch_ioctl（5374起）-> 63 个 IOCTL 码的 case（含 5473-5478 条件编译 GET_LASTHIT）；default 5713-5715 返回 STATUS_INVALID_DEVICE_REQUEST

不是 switch(op) 但按 op/长度/子字段分派的实读位置：
- 长度分支：set_fake_mode 1191/1198；set_fake_tlb 1221/1229；set_sync 1252/1259；pte_probe 1289/1304；mem_engine 1501/1528/1537；selfmap 1748/1768-1790（if 链 op 1/0/2）；mem_coop 4908/4922-4930；island 4757/4774/4782。
- if 链/位判定：sentry 1900-2114（op 1..10，默认统计）；pa 2129-2243（op 0,1,2,5,6,7，默认 no-op）；auth 4961-5081（op 0..4）；npt_raw_scan 4406-4447（in[2] op 0/1/其它）；npt_raw 4505-4579（clr 位判定）；link_hide 3809-3815（op>=1）；handler_cost 2372（op==1）；guest_start 2286（op==1）；section_hide 无 op 字段，按输入 idx 与节属性分支。

### 7.1 已读代码中的行为注意点（不得在元数据中抹平）

1. EXITMASK 的 op 1..6 分支在 2474-2501 提前 return（info=0），因此 2507-2508 的 yghv_hv_apply_extra_intercepts() 与 2511-2578 的 readback 对 op 1..6 不可达；readback 仅对 op 0、default（>6）或 in_len<16 生效。op 1..6 返回 STATUS_SUCCESS、info=0。
2. SHARE 的 switch 在 3866-3888 每个分支都提前 return；3889-3936 的统计读取/op1 consume/op3 reset 代码整段不可达。op 1 与 op 3 实际为 no-op 且 info=0。
3. VIEW 的统一覆盖条件（3766-3769）为 op != 6 && op != 7 && ... && op != 16，即 op 6..16 都豁免：op 0..5 的 out[0] 被 ok?1:0 覆盖；op 6 的 out[0]=yghv_view_pick_ncr3(a) 保留（ok=1，但不再写 out[0]）；op 7..16 各自填 out[0]。
4. VIEW op 2 与 op 7 自行设置 info=64 并 return（3458-3460、3488-3490）；op 8..16 各自设置 info 并 return。VIEW 的 in_len 门槛是 sizeof(yghv_ioctl_view_t)，结构实读为 32B（146-152），尽管同处注释写 40-byte input。
5. PA 的 op 0/1/2 实读用 in[1]=pa、in[2]=len或value、in[3]=off（2130、2181-2182、2220、2228、2230）；op 5/6/7 见 2143-2178。未定义 op 3/4/>=8 落入 2239-2243 的 out[0]=0/STATUS_SUCCESS。
6. MEM_SCAN_REV 与 handler 一致（out[0]=1/out[1]=found/out[2]=visited，4874-4876）；无进程时 out[0..2]=0/SUCCESS（4860-4865）。
7. GET_PAGES 用 YGHV_PROTECT_PAGES_INFO_V1_BYTES 作为最小长度，在 out_len>=sizeof(*out) 时返回完整结构（900-921）；常量值在 protect.h，未读，未证实。
8. MEM_READ/MEM_WRITE 共用请求头；engine==0 表示保留当前选择，只有非0且 <=YGHV_ENGINE_PTE_SELFMAP 才调用 yghv_mem_engine_set（1419-1432）。
9. NPT_RAW：允许的 clr 位是 A/D（bit5/6），bit63=FLUSH_TLB；其它位被拒并回显 out[1]（4517-4527）；npt_get_entry 失败仍 STATUS_SUCCESS 且 out 全0（4529-4535）。
10. NPT_RAW_SCAN：cap=(out_len/8)-2（out_len>=16 保证非负，4399-4410）；不合法 op 返回 SUCCESS 且 out[0]=0/out[1]=want（4414-4420），不是错误。
11. REGISTRY：见 §5；回调总是返回 STATUS_SUCCESS，dispatch 的 STATUS_INVALID_PARAMETER 被忽略（318），回复靠 rsp.reason 表达。

## 8. 未证实项与排除范围（必须显式保留）

- 本次只实读四个文件；以下未读，不能作为已证实事实：YuanGuardHV/hv 下除 control_device.c、control_ioctl.h、yghv_regchan.c、yghv_regchan.h 以外的源码（protect.c、yghv_proc.c、yghv_inject.c、yghv_pt.c、yghv_win.c、yghv_etw.c、yghv_hide.c、yghv_apc.c、yghv_guard.c、yghv_sentry.c、yghv_auth.c、mem_*、npt_* 等）。
- 所有“handler 调用下层函数后是否还修改别的状态/统计、是否要求额外 IRQL、是否在热路径/GIF=0 被共享调用”均未证实；表中只记录 control_device.c 可见的调用与分支，并在“可变”列对下层语义明确标注。
- 结构体大小：仅写可由本次已读头文件字段推得的值（set_target=4、va_t=8、va_pid_t=16、state_t=12、mem_req=40、pte_probe=16、scan_req=168、bench_req=160、scan_rev=32、npt_remap=24、view=32、proc=56、inject=40、inj_xthread=40、win=40、pt=32、hidereq=40、3req=24、regchan req=40、rsp=56）。对 protect.h 等外部结构或宏（yghv_protect_target_info_t、pages_info、hooks_info、targets_info、config、install/remove_hook_info、YGHV_PROTECT_PAGES_INFO_V1_BYTES、YGHV_AUTH_KEY_MAX、YGHV_AUTH_TAG 的值、YGHV_SENTRY_MAX_SURFACE、YGHV_ENGINE_*、YGHV_T_* 等）未读，只写“未证实”，未编造数值。
- GET_LASTHIT：默认构建是否定义 YGHV_BAREMETAL_STEP==206 未读构建脚本，未证实；若未定义则 case 不存在，落到 default INVALID_DEVICE_REQUEST（5713-5715）。
- PROC/INJECT/PT/WIN 子 op 表全部为头文件声明；其输入/输出细节、权限策略、可变性、回复长度均未证实；PROC op 10..14 只有宏定义无说明；PROC op 9（HIDE）头注释写 REFUSED，实现未读。
- 实际键 DACL（普通用户能否写 HKLM\Software\YuanGuardHV）未验证；仅记录 ZwCreateKey 参数不含显式安全描述符。
- main.c 中 yghv_regchan_start/stats/stop 调用行来自全 hv grep（4549-4556、6038-6043），未读上下文；不能据此声称调用时机/编译开关/卸载报告格式已证实。
- 未检查构建脚本、CI、客户端（tools/yghv_ctl.ps1、JNI 等）；未运行任何二进制，未加载驱动，未执行设备或 registry 命令。

## 9. 机器可读契约字段（建议的元数据记录 Schema）

下游单一来源应至少产出如下每条 family/op 一条记录；字段名与 §3/§4 表头一一对应：

    {
      "channel": "ioctl" | "registry",
      "family": "VIEW",
      "code": "0x81F",
      "op": 2 | null,
      "op_name": "split/add_ex",
      "input": { "min_len": 32, "struct": "yghv_ioctl_view_t", "fields": ["op","pad","a","b","c"] } | "未证实",
      "output": { "info_bytes": 64, "layout": "out[0..3]" } | "未证实",
      "context": ["PASSIVE","IOCTL"],
      "mutability": "read-only" | "mutating" | "no-op" | "unverified",
      "mutability_evidence": "yghv_ctl_op_view case 2 -> yghv_view_add_ex@3433",
      "auth": ["AUTH_IOCTL"] | ["AUTH_IOCTL","extra:..."] | ["registry-key-write-ACL"],
      "handler": "yghv_ctl_op_view", "handler_line": 3345, "branch_line": 3431,
      "evidence_lines": ["control_device.c:3417","control_device.c:3431-3461"],
      "verified": true | false
    }

说明：code 是函数号 F，完整 CTL 码 = 0x59470000 | (F<<2)；对 registry 记录 code 为 cmd 枚举值/名称，op 可为 null。verified=false 表示未读实现或仅头文件声明；未证实项不得默认 true。

校验约束（规格，不是本次实现的代码）：
- 覆盖性：control_ioctl.h 每个 IOCTL_YGHV_* 宏必须恰有一条 family 记录；switch(code) 的每个 case label 必须映射到同名 family；MEM_READ/MEM_WRITE 允许共享 handler 但各自保留记录。
- 子 op 覆盖性：每个 handler 内 switch(op) 的每个 case 标签及 default，以及每个 if 链的 op/分支，都必须至少对应一条子 op 记录；default no-op 不得丢弃。
- 来源性：数值、行号必须带 evidence_lines；PROC/INJECT/PT/WIN 在实现未读前 verified=false。
- registry：每个 YGHV_RC_* 值各一条记录；auth 固定为仅 key 写 ACL、无 SeSinglePrivilegeCheck/owner/CR3 检查；reason 码记录实际赋值点，未赋值者为 dead enum（定义存在不等于已实现）。

## 10. 本轮实读证据索引（grep/read）

| 证据 | 位置 | 说明 |
|---|---|---|
| 主 dispatch | control_device.c:5374-5756（switch 5432-5716） | 全量 read；63 码覆盖核对 |
| 统一鉴权 | control_device.c:725-749 | yghv_control_ioctl_authorized 全文 |
| 鉴权调用点 | control_device.c:5392-5396 | 调 authorized，失败 ACCESS_DENIED |
| owner ctx 创建 | control_device.c:656-683 | owner_process/owner_cr3/FsContext |
| 设备入口 | control_device.c:5891-5900 | IRP_MJ_DEVICE_CONTROL=dispatch；DO_BUFFERED_IO |
| 头文件宏 | control_ioctl.h:6-11 | DEVICE_TYPE/METHOD/ACCESS/CTL_CODE 公式 |
| IOCTL 定义 | control_ioctl.h 各 #define（行号见 §6） | 63 个；解析结果 63，无 UNPARSED、无 MISSING case |
| op 枚举 | control_ioctl.h:905-954(PROC)、1083-1088/1122-1124(INJECT)、1186-1190/1226/1251/1253/1265/1297/1344/1383/1408/1453(PT)、1480-1483(WIN)、1514-1517(ETW)、1520-1523(HIDE)、1526-1527(APC) | 头文件声明；外部实现未读 |
| switch 列表 | grep switch\( 于 control_device.c -> 1833,2473,2636,2852,3047,3160,3317,3417,3866,5182,5253,5315,5432 | 共13处 |
| case 标签列表 | grep 行首 case/default 于 control_device.c | 与 handler 表对照 |
| PASSIVE/IRQL/GIF 文本 | grep 于 control_device.c -> 21 行（全为注释中的 PASSIVE；GIF 0 命中） | 上下文结论基础 |
| registry 头 | yghv_regchan.h:1-149 全文 | 键/值/magic/结构/枚举/API |
| registry 实现 | yghv_regchan.c:1-390 全文 | dispatch 112-184；callback 196-326；start/stop 328-375；stats 377-389 |
| registry 枚举使用 | grep YGHV_REGCHAN_ 于 YuanGuardHV/hv -> 头文件定义 + .c 的 OK/CALL_FAILED/BAD_OP/IRQL | 确认其余 reason 未赋值 |
| registry 调用点（旁证） | grep yghv_regchan_(start/stop/stats/last_status) -> main.c:4549-4556、6038-6043 | 仅 grep，main.c 上下文未读 |

（报告结束）
