# U-03-c 多通道共享服务审计：ETW / HIDE / APC 三族在 IOCTL / registry / CPUID 各通道的一致性

> 状态：**只读审计，不改任何源码**。本文只登记事实、结论与最小修复建议，是否修由 captain 裁定。
> 审计人：svc-audit（任务 t3 / w3）；日期 2026-12-27；基线镜像 34F4EFFF556BEEAC1D070A0AD10CE10D7CFCEEEB1490CD7BC66BD2ABA14017AD / 340,352 字节。
> 引用口径：本文所有 `file.ext:行号` 由 `work/u03/verify_audit_citations.ps1` 逐条复算（要求目标行存在、非空、且含锚点字符串），复算结果见 §9。

## 0. 为什么这份审计不是「再读一遍代码」

规划把这条风险写成了两句话（`plans/architecture-improvement/README.md:843`）：

> 共享服务不能把 IOCTL 的 owner/CR3 鉴权误用到 registry，反之亦然；生成客户端常量和迁移适配器有工程成本。

这句话可以被两种方式读错，而两种错法都安静：

1. **「已经共享了」** —— 三个 `*_svc_exec` 确实被两条通道调用；如果到此为止，就会漏掉「同一次业务失败在两条通道上返回两个不同的结论」这件事（§4）。
2. **「鉴权已经统一了」** —— 三条 `*_service.c` 里没有任何鉴权代码，看上去像「漏了」；实际上鉴权是被**故意**留在适配器层的，而两条通道的鉴权强度差了一个数量级（§3）。

所以下面每一条结论都配两样东西：一句可判定的话，和能把它推翻的行号。

## 1. 通道定义与本次覆盖面

| 通道 | 实体 | 入口 | 上下文 | 能否承载三族 |
|---|---|---|---|---|
| IOCTL | `\Device\YuanGuardHV_<8chars>` + `\DosDevices\` 链接 | `control_device.c:3157` `yghv_control_dispatch_ioctl` | PASSIVE(IOCTL)，METHOD_BUFFERED | **是**：`IOCTL_YGHV_ETW` 0x83C / `IOCTL_YGHV_HIDEPAGE` 0x83D / `IOCTL_YGHV_APC` 0x83E（`control_ioctl.h:1520-1525`；分派 `control_device.c:3484-3495`） |
| registry | `\Registry\Machine\Software\YuanGuardHV` 值 `cmd` / `rsp` | `yghv_regchan.c:268` `yghv_rc_callback`（`RegNtPostSetValueKey`） | REGCHAN_POST，PASSIVE 才回写 | **是**：cmd 1..5（`yghv_regchan.h:95-100`） |
| CPUID / doorbell | CPUID leaf 0x40000000+ 与共享帧魔数 0x59474856 | `yghv_channel.c:350` 的 `switch (op)`；leaf 侧 `yghv_hv.cpp:3657` / `:3727` | VMEXIT 岛内 | **否**：op 集只有 PING/HEALTH/READ/STATS/MEM_READ/MEM_WRITE/PHYS_READ/PHYS_WRITE/REPLY（`yghv_channel.h:114-147`），leaf 只服务 `CPUID_FAKE_VPD` 与 `CPUID_UNLOAD_SIMPLE_SVM` |

**覆盖面结论（先说清楚）**：所谓「多通道一致」在三族业务上实际只有 **IOCTL + registry 两条**；CPUID/doorbell 通道对三族是 **0 覆盖**。后文 C1–C5 的「一致 / 不一致」都指这两条，涉及 CPUID 的项一律记「未覆盖」。

## 2. 三态结论表

图例：**已一致** = 两通道语义等价；**不一致** = 两通道对同一件事给出不同结论或不同字段集；**未覆盖** = 该通道没有这个能力。

| # | 审计项 | IOCTL | registry | CPUID | 判定 |
|---|---|---|---|---|---|
| C1-a | ETW 业务实现 | `yghv_etw_svc_exec`（`yghv_etw_adapter.c:29/45/64`） | `yghv_etw_svc_exec`（`yghv_regchan.c:154/171`） | 未覆盖 | **一致** |
| C1-b | HIDE 业务实现 | `yghv_hide_svc_exec`（`yghv_hide_adapter.c:37/61/78/93`） | `yghv_hide_svc_exec`（`yghv_regchan.c:203/218`） | 未覆盖 | **一致**（仅 HIDE/UNHIDE 两侧都有；STATS/COUNT 见 C3-g） |
| C1-c | APC 业务实现 | `yghv_apc_svc_exec` RUN_FULL（`yghv_apc_adapter.c:34`） | `yghv_apc_svc_exec` RUN_SIMPLE（`yghv_regchan.c:236`） | 未覆盖 | **一致但不同 op**：同一引擎，两个服务选择器（§2.1） |
| C2-a | 鉴权位置 | 适配器层统一门 `yghv_control_ioctl_authorized`（`control_device.c:3175`） | 无代码级鉴权，仅键写 ACL（`yghv_regchan.c:20` 明示） | 无 | **未误用**（服务层无鉴权代码），但**存在实质边界差**（§4） |
| C2-b | 服务层是否夹带鉴权 | 否 | 否 | 否 | **一致** |
| C3-a | ETW QUERY 回复 | 3 qword：flags/reason/last_status（`yghv_etw_adapter.c:34-36`） | 2 槽：flags/reason（`yghv_regchan.c:160-161`） | — | **不一致**：丢 `last_status` |
| C3-b | ETW APPLY 回复 | 8 qword（`yghv_etw_adapter.c:50-57`） | 6 槽（`yghv_regchan.c:177-182`） | — | **不一致**：丢 `restores`/`entry_va` |
| C3-c | HIDE 回复 | 6 qword：ok/why/count/zero/last_risk/stage（`yghv_hide_adapter.c:42-49`） | 2 槽：ok/why（`yghv_regchan.c:204-205`） | — | **不一致**：丢 4 个字段 |
| C3-d | UNHIDE 回复 | 3 qword：ok/why/count（`yghv_hide_adapter.c:66-69`） | 2 槽：ok/why（`yghv_regchan.c:219-220`） | — | **不一致**：丢 `count` |
| C3-e | APC RUN 回复语义 | `o[0]`=raw reason 0..10，`o[1]`=tid，`o[2]`=rip_after…（`yghv_apc_adapter.c:39-47`） | `out[0]`=1/0，`out[1]`=tid，`out[2]`=why（`yghv_regchan.c:243-245`） | — | **不一致**：`out[0]` 在两通道含义不同 |
| C3-f | HIDE 参数线序 | wire `gpa,va,decoy,pid`（`control_ioctl.h:1569-1572`） | `arg0..3 = gpa,va,pid,decoy`（`yghv_regchan.c:199-202`） | — | **不一致**：`decoy`/`pid` 序位互换 |
| C3-g | 三族的 STATS 类 op | ETW_STATS / HIDE_STATS / HIDE_COUNT / APC_STATS 均有 | **无**（cmd 只有 0..5） | — | **未覆盖** |
| C4-a | 坏 op 表达 | `STATUS_INVALID_PARAMETER`（`yghv_etw_adapter.c:74`、`yghv_hide_adapter.c:103`、`yghv_apc_adapter.c:69`） | `rsp.reason=YGHV_REGCHAN_BAD_OP`（`yghv_regchan.c:252`） | `YGHV_CH_STATUS_BADOP`（`yghv_channel.c:518`） | **部分一致**：都点名「坏 op」，但承载物不同 |
| C4-b | 业务失败的表达 | `STATUS_SUCCESS` + `o[...]` 业务码（`yghv_hide_adapter.c:50` 注释明令） | `reason=YGHV_REGCHAN_CALL_FAILED`（`yghv_regchan.c:206/221/246`） | — | **不一致**：同一失败两个结论 |
| C4-c | 短缓冲/坏尺寸 | `STATUS_BUFFER_TOO_SMALL`（`yghv_etw_adapter.c:19-20` 等） | 静默忽略，不回复（`yghv_regchan.c:337-357`） | — | **不一致**（结构必然） |
| C4-d | 通道能否把错误码传回调用者 | 能（IRP status） | **不能**：`(void)yghv_rc_dispatch(...)`（`yghv_regchan.c:390`），NTSTATUS 被丢弃 | 能（`ch_ack`） | **不一致** |
| C5-a | 发现方式 | 随机后缀 + `Services\YghvDevice` 值 `DeviceName`（`control_device.c:95-96`、`:352`、`:411`） | **固定**键 `Software\YuanGuardHV`（`yghv_regchan.h:71`） | 固定魔数 0x59474856（`yghv_channel.h:110`） | **不一致** |
| C5-b | 名字是否可静态枚举 | 否（每次启动不同，`control_device.c:326-335`） | **是**（`YuanGuardHV` 字面量） | 是（固定魔数） | **不一致** |

三态分布（18 行判定，不含本图例行）：

| 判定 | 条数 | 项 |
|---|---|---|
| **已一致** | 4 | C1-a、C1-b、C1-c（同一引擎、两个服务选择器）、C2-b |
| **不一致** | 11 | C3-a..C3-f（6）、C4-b、C4-c、C4-d、C5-a、C5-b |
| **部分一致** | 1 | C4-a（都点名「坏 op」，承载物不同） |
| **未覆盖** | 1 | C3-g（三族的 STATS 类 op 在 registry 上不存在） |
| 单独判定 | 1 | C2-a（鉴权**没有误用**，但强度不同 → §4 / F-01） |

读法：**业务层（C1）全绿，投影层（C3/C4/C5）几乎全红**。这不是「共享服务没做好」，而是「共享只做到了 `*_svc_exec`，没有做到投影契约」——这正是 §11 的结论，也是 F-02～F-05 的来源。

### 2.1 一个必须解释的例外：APC 在两通道用了两个服务选择器

IOCTL 走 `YGHV_APC_SVC_OP_RUN_FULL`（`yghv_apc_adapter.c:31`），registry 走 `YGHV_APC_SVC_OP_RUN_SIMPLE`（`yghv_regchan.c:233`）。**这不是两份业务**：`yghv_apc_run_simple` 就是 `yghv_apc_run` 的薄包装（`yghv_apc.c:401` 的 `int rc = yghv_apc_run(pid, rip, &st);`），参数校验、线程选择、frame 写入、freeze/resume 全在同一份 `yghv_apc_run` 里（含 self 保护见 `yghv_apc.c:243`）。

真正的差异是**投影**：`RUN_SIMPLE` 把 raw reason 折叠成 1/0 并把 raw reason 挪到 `out[2]`。这条折叠与 registry 的 6 槽容量无关（APC 只需 3 槽），它是历史选择——但后果是：**同一个 `out[0]` 位置，IOCTL 客户端读到的 0..10 与 registry 客户端读到的 1/0 含义不同**。任何「按槽位号移植客户端」的做法在 APC 上会静默读错。这是 C3-e 的实质。

## 3. C1：同一业务是否走同一个 `*_svc_exec`

### 3.1 结论

**是，三族都只有一份业务实现，两条通道都调同一个入口。** 证据是穷举式的：全树对三个 `*_svc_exec` 的调用点共 13 处，全部落在两个适配器文件与 `yghv_regchan.c` 里，没有任何一处直接调引擎。

「直接调引擎」的反证：`yghv_etw_query/apply/stats` 只被 `yghv_etw_service.c:31/39/51` 调用；`yghv_hide_page/unhide_page/hide_stats/hide_count` 只被 `yghv_hide_service.c:34/37/44/51/60` 调用（另有 `main.c:5214` 的卸载读数，那是生命周期不是通道）；`yghv_apc_run/run_simple/stats` 只被 `yghv_apc_service.c:36/47/54` 调用。

### 3.2 为什么「共享」是真的共享，而不是三个文件长得像

三条 `*_service.c` 有一个共同的、可判定的性质：**它们没有 static 状态、不持锁、不做通道检查**。

- `yghv_etw_service.c:14` 的整个函数体是「清零 rsp → 按 op 调引擎 → 填 rsp」，无 static（`yghv_etw_service.c:2-9` 自述）。
- `yghv_hide_service.c:19` 同样，且 `yghv_hide_service.c:8-11` 明确写「ERESOURCE、IRQL 闸、记录/计数/零页生命周期留在 `yghv_hide.c`」。
- `yghv_apc_service.c:19` 同样，`yghv_apc_service.c:7-8` 明确写「registry 的 reason 映射与 IOCTL 的鉴权门留在适配器」。

这三句自述与代码一致——**这正是 C2「没有误用鉴权」的正面证据**：服务层没有可被误用的鉴权位，因为它在设计上就不持有任何鉴权状态。

### 3.3 每个引擎的「唯一 owner」仍然成立

| 引擎 | owner | 服务层是否改写语义 |
|---|---|---|
| `yghv_etw.c` | trace-control 状态（`yghv_etw.c:345/415/507`） | 否，只转发 |
| `yghv_hide.c` | 隐藏记录表 / 零页 / ERESOURCE / IRQL 闸（`yghv_hide.c:140/720`） | 否，只转发 |
| `yghv_apc.c` | 线程选择 / frame 写 / reason / 计数 / freeze-resume（`yghv_apc.c:217/398/408`） | 否，只转发 |

## 4. C2：鉴权——「没有误用」与「差了一个数量级」，是两件事

### 4.1 直接回答规划点名的风险：**没有误用**

规划担心的两种误用都没有发生，可以逐条否证：

1. **IOCTL 的 owner/CR3 鉴权没有被搬进 registry。** `yghv_regchan.c` 全文对 `IoGetRequestorProcess`、`SeSinglePrivilegeCheck`、`owner_cr3`、`owner_process`、`SeAccessCheck` 的匹配数为 **0**（`work/u03/verify_audit_citations.ps1` 的 `AuthAbsence` 组断言）。
2. **registry 的键写语义没有被搬进 IOCTL。** IOCTL 门 `yghv_control_ioctl_authorized`（`control_device.c:725`）只做三件事：owner 进程相等（`:731`）、SeDebug 特权（`:742`）、CR3 相等（`:748`）；没有任何注册表相关判据。
3. **鉴权没有被下沉到共享服务层。** 见 §3.2：服务层无状态、无锁、无检查。若有人后来把 `yghv_control_ioctl_authorized` 挪进 `yghv_hide_svc_exec`，registry 通道会在 PASSIVE 里对一个不存在的 requestor 进程做判断——那才是规划说的「误用」。目前没有。

### 4.2 但两条通道的鉴权强度不同，而且这是设计使然

| 判据 | IOCTL | registry |
|---|---|---|
| 调用者身份 | 句柄属主进程必须等于请求进程（`control_device.c:731`） | 无（写键即可） |
| 特权 | `SeSinglePrivilegeCheck(SeDebugPrivilege)`（`control_device.c:742`） | 无 |
| 地址空间绑定 | CR3 必须与开句柄时相同（`control_device.c:748`） | 无 |
| 实际门槛 | 「能开设备 + 是同一个提权调试客户端」 | 「能写 `HKLM\Software\YuanGuardHV` 的值」 |

`yghv_regchan.c:20` 把这件事写得很直白：

> It is not an authorization boundary. Anyone who can write this key can send commands -- that is what a channel IS.

`command_metadata.json` 也如实登记了这一点：63 个 IOCTL 写 `AUTH_IOCTL`，registry 6 条写 `REGISTRY_KEY_WRITE_ACL`（`command_metadata.json:3904` 与各 cmd 条目 `:3916/3930/3944/3958/3972/3986`）。**台账没有撒谎。**

### 4.3 这仍然是一条要登记的边界差（F-01）

四个族的 **mutating** op——`ETW_APPLY`、`HIDE_PAGE`、`UNHIDE`、`APC_RUN`——在 IOCTL 上要求「提权 + SeDebug + 同 CR3」，在 registry 上只要求「能写键」。也就是说：**同一份业务，registry 是一条更弱的门**。这不是代码缺陷（注释与台账都承认），但它是 U-03 必须写进文档口径的一句话，否则下一个人会从两个方向误判：

- 误判 A：「三族已共享服务，所以鉴权也统一了」——把 registry 当成和 IOCTL 同等可信；
- 误判 B：「registry 没有 owner/CR3 检查，是个漏洞」——去给它补 IOCTL 的检查，而在 POST 通知里既拿不到 requestor 进程（键写已经完成），也无法做 CR3 绑定，补出来的东西只会是假防御。

## 5. C3：回复长度与字段布局

### 5.1 两个通道的「长度」不是同一种东西

- IOCTL：每个分支自己写 `r->info`（例：`yghv_hide_adapter.c:49` 的 `info = 6 * sizeof(UINT64);`），I/O 管理器按 status 决定是否把它带回用户态。长度是**每次调用的返回值**。
- registry：回复**恒为** `sizeof(YGHV_REGCHAN_RSP)` = 56 字节（magic+reason+`out[6]`，`yghv_regchan.h:88-92`；写入点 `yghv_regchan.c:100-101`）。长度是**结构体的常量**，`out[]` 里哪些槽有意义只能由 op 表决定。

这个差别本身不可避免。问题是它的一个后果被忽略了：**`out[6]` 的 6 个槽成了跨通道字段集的上界**，而 ETW APPLY 需要 8 个字段。

### 5.2 逐项字段账（这是本节的结论）

| 业务 | IOCTL 字段集 | registry 能装下的 | 净损失 |
|---|---|---|---|
| ETW QUERY | flags, reason, last_status | flags, reason | `last_status` |
| ETW APPLY | before, after, changed, reason, queries, updates, restores, entry_va | 前 6 个 | `restores`, `entry_va` |
| HIDE | ok, why, count, zero, last_risk, stage | ok, why | `count`, `zero_page`, `last_risk`, `xpage_last_stage` |
| UNHIDE | ok, why, count | ok, why | `count` |
| APC RUN | reason, tid, rip_after, threads_seen, gui_threads, frozen_skipped | 1/0, tid, why | `rip_after`, `threads_seen`, `gui_threads`, `frozen_skipped`（且 `out[0]` 语义被改） |

注意 HIDE 的损失不是容量所致：registry 只用了 `out[0..1]`，`out[2..5]` 是空闲的。也就是说 **HIDE 的 4 个字段是白白丢掉的**——容量够，只是没人填。这一条比 ETW APPLY 的容量上限更值得先修，因为它不需要动协议版本、不需要新增槽位。

### 5.3 线序（比字段丢失更危险的一条）

HIDE 的四参数在两条线上**序位不同**：

- IOCTL wire：`{op, _pad, gpa, va, decoy, pid}`（`control_ioctl.h:1566-1573`，语义注释 `:1558-1561`）；适配器**按名字**赋值（`yghv_hide_adapter.c:33-36`），并在 `:32` 留了一句警告：`By FIELD NAME: wire is gpa,va,decoy,pid; the typed request is gpa,va,pid,decoy.`
- registry wire：`arg0..arg3 = gpa, va, pid, decoy`（`yghv_regchan.c:199-202`）。

两侧最终都填对了（都按名字赋进 `yghv_hide_svc_req_t`），所以**当前没有 bug**。但任何「把 registry 客户端的 arg2/arg3 直接搬到 IOCTL」的移植会静默把 `pid` 当 `decoy`、把 `decoy` 当 `pid` 传下去——而 `decoy=0` 的语义是「用我自己的零页」，`pid=0` 的语义是「未提供」（`control_ioctl.h:1558-1561`），交换后会得到一次「被拒绝但原因看起来正常」的调用。这条已经被代码注释记录，但**没有进任何单一事实来源**，因而不会被任何门禁拦住。

## 6. C4：错误码映射

### 6.1 两条通道对「失败」有两个正交的约定

| 情形 | IOCTL | registry |
|---|---|---|
| 坏 op | `STATUS_INVALID_PARAMETER`（`yghv_etw_adapter.c:74`、`yghv_hide_adapter.c:103`、`yghv_apc_adapter.c:69`）+ `info=0` | `rsp.reason = YGHV_REGCHAN_BAD_OP`（`yghv_regchan.c:252`），**照样回写 rsp** |
| 请求形态错 | `STATUS_BUFFER_TOO_SMALL`（`yghv_etw_adapter.c:19-20`；`yghv_hide_adapter.c:19-20`；`yghv_apc_adapter.c:19-20`） | 静默忽略、不写 rsp，仅当首 4 字节是 magic 时计一次 rejects（`yghv_regchan.c:337-357`） |
| 业务拒绝（例如 `ok=0`、`reason!=OK`） | **`STATUS_SUCCESS`** + 业务码留在 `o[]`（`yghv_hide_adapter.c:50-51` 注释：`the transport status must not carry the feature's answer`；`yghv_apc_adapter.c:48-49` 同义） | `rsp.reason = YGHV_REGCHAN_CALL_FAILED`（`yghv_regchan.c:206-207`、`:192-193`、`:217-218`） |

前两行是不同的承载物，可以接受。**第三行是真不一致**：同一个「hide 拒绝了」，IOCTL 客户端看到 `STATUS_SUCCESS` 且必须去读 `o[0]`；registry 客户端看到 `reason=6`。两个客户端不能共用一句「调用成功了吗」的判断，而这恰恰是 U-03 想从单一元数据里生成的东西。

### 6.2 registry 的 NTSTATUS 是一条死路

`yghv_rc_dispatch` 返回 NTSTATUS（`yghv_regchan.c:113` 的签名，各分支 `return STATUS_SUCCESS / STATUS_INVALID_PARAMETER`），但唯一调用点把它丢掉了：

`yghv_regchan.c:390` —— `(void)yghv_rc_dispatch(&req, &rsp);   /* the reply carries the outcome */`

注释是对的：POST 通知发生在写操作**已经完成之后**，回调的返回值无法改变那次写的结果，所以 registry 通道对调用者**没有任何错误面**，唯一信息是驱动自己回写的 `rsp`。这解释了两件事：

1. `yghv_regchan.c:254` 的 `return STATUS_INVALID_PARAMETER;` 在功能上等于 `return STATUS_SUCCESS;`——它不影响任何可观察行为；
2. 客户端只能靠 `rsp.reason` 判成败，而这正是 `CALL_FAILED(6)` 被塞进业务语义的原因（没有别的字段可用）。

### 6.3 两处恒假守卫（登记为 low，不是缺陷）

`srsp.reason` 的类型是 `int32_t`，取值来自 `yghv_etw_reason_t`（0..8，`yghv_etw.h:63-73`），因此 `srsp.reason < 0` 恒假：

- `yghv_etw_adapter.c:30`、`:46`、`:65`；
- `yghv_regchan.c:155`、`:143`。

同理 `rc < 0`（`rc` 是 `yghv_hide_svc_exec` 的返回值，HIDE/UNHIDE 时是 0/1）在 `yghv_hide_adapter.c:38`、`:62`、`yghv_regchan.c:206`、`:192` 恒假。

唯一「活」的守卫是 `BAD_REQ`（-1），而两个通道都只传合法的服务选择器，因此 `BAD_REQ` 同样**不可达**。这不是 bug——fail-closed 的形状保留着是对的——但它意味着：这三族的「内部故障」路径从未被任何通道触发过，属于「看起来有防御、实际没有输入能走到」。

## 7. C5：设备发现

### 7.1 两条通道对「被发现」的态度相反

设备通道为了躲静态签名，**故意**放弃了固定名字。`control_device.c:326-335` 把理由写成了历史：

> A fixed \Device\YuanGuardHV is a signature that PCHunter / WinObjEx64 / driverquery can match on. Generating a random suffix at load time means every boot produces a different name, so a static signature list never matches.

实现：`yghv_init_device_names`（`control_device.c:342`）从 tick 派生 8 字符后缀（`:352-364`），并把用户可见名字发布到 `\Registry\Machine\System\CurrentControlSet\Services\YghvDevice` 值 `DeviceName`（常量 `control_device.c:95-96`、写入 `:411`、清理删除 `:433`）。客户端从同一处读（`yghv_ctl.ps1:437`、`yghv_client/native/yghv_ctl_jni.c:6-7`）。

registry 通道则**用固定名字**：`\Registry\Machine\Software\YuanGuardHV`（`yghv_regchan.h:71`），值名 `cmd`/`rsp` 固定（`:72-73`）。

### 7.2 这不是「忘了」，是权衡——但没有写下来

registry 通道的存在理由本身就是「不要设备对象」（`yghv_regchan.h:6-15`：设备 + 符号链接是最容易被枚举的东西）。它把「可枚举的设备对象」换成了「可枚举的注册表键」。**换掉的只是枚举方式，不是可枚举性**；而 9.600 花力气拆掉的静态名字，在这里以另一个名字回来了。

CPUID 通道同理：固定魔数 0x59474856（`yghv_channel.h:110`）。

结论：**C5 不一致，且这是一个口径问题而不是 bug**——需要 U-03 文档明确写出「哪条通道是可枚举的、代价是什么」，否则「动态发现」这个 M1 成果会被读者误当成全通道性质。

## 8. Findings（等 captain 裁定，本任务不改码）

| ID | 严重度 | 问题 | 位置 | 最小修复建议 |
|---|---|---|---|---|
| **F-01** | medium | 三族 mutating op 在 registry 上是更弱的门：无 owner/CR3/SeDebug，仅键写 ACL。设计与台账均已承认，但**未写进任何文档口径**。 | `control_device.c:725-749` vs `yghv_regchan.c`（无） | 只补文档：在 U-03 文档口径 + `capability_registry_check` 的矩阵里显式记「registry = REGISTRY_KEY_WRITE_ACL，不是鉴权边界」。**不要**往 registry 补 IOCTL 的检查（POST 通知里拿不到 requestor 进程，补出来的是假防御）。 |
| **F-02** | medium | HIDE 在 registry 上只填 2 槽，但 `out[2..5]` 空闲——`count`/`zero_page`/`last_risk`/`xpage_last_stage` 是**无代价丢失**（不是容量上限）。 | `yghv_regchan.c:204-205`；对照 `yghv_hide_adapter.c:42-49` | 在 `YGHV_RC_HIDE_PAGE` 里补 `out[2]=count`、`out[3]=zero_page`、`out[4]=last_risk`、`out[5]=xpage_last_stage`（4 槽正好填满 6，**不新增槽位、不改结构体、不改 v1 尺寸**）。追加式，符合规划「保持既有数值、追加式」。 |
| **F-03** | low | `out[6]` 容量使 ETW APPLY 的 `restores`/`entry_va` 在 registry 上**永久不可达**（需 8 槽，只有 6）。 | `yghv_regchan.h:91`；`yghv_regchan.c:177-182` | 不改 `out[6]`。登记为**已知容量上限**，走追加式：未来新增 `YGHV_RC_ETW_STATS`（cmd 6）+ 第二回复值名 `rsp2`，而不是加宽 `out[]`。与 t1/t2 的能力位相邻，交接 captain 决定是否进 U-03 范围。 |
| **F-04** | medium | 同一业务失败在两条通道结论不同：IOCTL=`STATUS_SUCCESS`+`o[]` 业务码；registry=`reason=CALL_FAILED`。客户端无法共用一句成败判断。 | `yghv_hide_adapter.c:50-51` vs `yghv_regchan.c:206-207/192-193/217-218` | 不改行为（会破既有客户端）。在 command 元数据里为每个 op 登记 `failure_signal: transport_status \| payload_code`，让生成的客户端常量知道该看哪里。 |
| **F-05** | low | HIDE 四参数在两条线上序位不同（`decoy`/`pid` 互换），只由一句代码注释守着。 | `yghv_hide_adapter.c:32`；`control_ioctl.h:1566-1573`；`yghv_regchan.c:199-202` | 在 `command_metadata.json` 的 HIDE_PAGE 条目追加 `args: ["gpa","va","pid","decoy"]`（名称表），drift 检测即可拦住「按序位移植」。 |
| **F-06** | low | `srsp.reason < 0` / `rc < 0` 是恒假守卫；`BAD_REQ` 在两通道都不可达。防御形状在、输入走不到。 | `yghv_etw_adapter.c:30/46/65`；`yghv_regchan.c:155/143`；`yghv_hide_adapter.c:38/62`；`yghv_regchan.c:206/192` | 不改。登记为「未被覆盖的失败路径」，供 `capability_registry_check` 的「未覆盖」栏使用。 |
| **F-07** | medium | **CPUID/doorbell 对三族 0 覆盖**，但「多通道」这个词容易被读成三条通道都覆盖。 | `yghv_channel.h:114-147`；`yghv_hv.cpp:3657/3727` | 在能力矩阵里显式登记「通道 × 族 = 2/3」（IOCTL、registry 有；CPUID 无），并注明这不是缺陷而是有意的最小面。 |

## 9. 证据复算

本文的每一条 `file:line` 由 `work/u03/verify_audit_citations.ps1` 机械复算。判据与 `YuanGuardHV/tests/source_citation_check.ps1:16-27` 同源（存在、在范围内、非空），并**额外**要求该行含一个锚点字符串——因为本审计引用的是「这一行说了什么」，不是「这一行存在」。

三组断言，各自独立可失败：

| 组 | 断言 | 覆盖面 |
|---|---|---|
| `Citations` | 每条登记引用可解析、行号在范围内、该行非空、且含锚点 | 172 条精选（覆盖文中每一个 argument） |
| `AuthAbsence` | `yghv_regchan.c` 对 `IoGetRequestorProcess`/`SeSinglePrivilegeCheck`/`owner_cr3`/`owner_process`/`SeAccessCheck` 的匹配数必须为 **0** | C2「没有误用」的正面证据 |
| `ReportCoverage` | 从报告**正文里**把每一条 `file.ext:NNN` 抠出来，逐条要求解析到真实非空行 | 92 条去重引用——**报告自身**而不是精选表 |
| `SelfTest` | 5 条植入缺陷（不存在文件 / 越界行号 / 空行 / 错锚点 / 植入鉴权 token）必须各由自己的规则抓到 | 证明上面三组不是「只会说 PASS」 |

### 9.1 它当场抓到的漂移（这段比结论更有价值）

第一次运行抓到 **43 条**引用漂移，全部集中在 `yghv_regchan.c`：审计开始时该文件 432 行，审计进行中 t1/t2 落地了 PING 能力位（`yghv_regchan.c:118-148`），文件涨到 **461 行**，`yghv_rc_dispatch` 及其后全部下移 29 行。连**空行**都抓到一条（旧 `:225` 变成空行）。

这件事本身就是 C1 结论的一个现场例证：**三份共享服务没动，动的是一层的投影**——审计对象没有漂移，漂移的是描述审计对象的行号。已按锚点全部重新定位，报告与脚本同步。

> 注意一个**盲区**并如实记下：`source_citation_check.ps1` 只扫 `docs/*.md`（扁平）与仓库根 `README.md`（`source_citation_check.ps1:90-92`），**不扫 `plans/`**。因此本报告的引用不受那道门保护，只能靠 `work/u03/` 的自带脚本。这不是本任务的缺陷，但它是 U-03「文档口径」交付时必须知道的一件事：**写在 `plans/` 里的行号没有门禁**。

> `ReportCoverage` 的索引**排除** `work/`、`logs/`、`archive/`：它们是同名文件的历史副本，若把它们纳入索引，一条在活树上已经不再成立的引用会被某个陈旧副本「恰好满足」——那是一种比失败更坏的通过。排除后仍有 1 条经由歧义 basename 解析（`source_citation_check.ps1` 本身也在 `tests/` 与别处重名），已计入 INFO。

### 9.2 验收命令与结果

```
pwsh -NoProfile -ExecutionPolicy Bypass -File work/u03/verify_audit_citations.ps1 -SelfTest
[CHECK] citations
[INFO] citations checked = 172
[CHECK] auth absence in yghv_regchan.c
[PASS] regchan: 0 IOCTL authorization tokens (C2 holds)
[CHECK] report citations resolve
[PASS] report: 92 distinct citations resolved (1 via an ambiguous basename)
[SELFTEST] 5/5 negative assertions caught
[PASS] verify_audit_citations: 172 citations + auth absence
exit 0
```

```
pwsh -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1
[PASS] citations: every source citation points at a real, non-blank line
[PASS] source_citation self-test: 2 planted citation defects caught, 4 controls silent
[CANONCOUNT] pass=8 selftest=7 [cached:miss]
exit 0
```

（`source_citation_check.ps1` 的 PASS 与 **本报告无关**——它不扫 `plans/`；列在这里是为了证明本任务没有把既有门禁弄坏。）

> 注意一个**盲区**并如实记下：`source_citation_check.ps1` 只扫 `docs/*.md`（扁平）与仓库根 `README.md`（`source_citation_check.ps1:90-92`），**不扫 `plans/`**。因此本报告的引用不受那道门保护，只能靠 `work/u03/` 的自带脚本。这不是本任务的缺陷，但它是 U-03「文档口径」交付时必须知道的一件事：**写在 `plans/` 里的行号没有门禁**。

## 10. 未覆盖与下一步

1. **CPUID/doorbell 通道**：本次只确认「三族不在其 op 集内」，未审计它自身的鉴权（`yghv_channel.c:343` 的 `yghv_auth_check` 与设备通道共享 key 与序列号）。若后续要把三族扩展到该通道，需单独立项——它是 VMEXIT 岛内路径，与 PASSIVE 适配器不是同一类约束。
2. **PING 能力位（审计期间已由 t1/t2 落地）**：本审计开始时 `YGHV_RC_PING` 只回 `out[0]=1`（协议版本）与 `out[1]=YGHV_RC_APC_RUN+1`（ops 数），无能力位。审计进行中 t1/t2 已把 v1.1 能力位追加在 `out[2..5]`（`yghv_regchan.c:143-148`，位图来自 `yghv_capability.h:79-105`），且 `out[0]/out[1]` 原义未动。**本报告的行号已按落地后的树复算**（`work/u03/verify_audit_citations.ps1` exit 0）。这件事对本审计的结论没有影响：能力位回答的是「编译进来的族有哪些」，不回答「哪个调用者能用」——`yghv_capability.h:46-49` 自己也写明了「op 位是编译产物，不是调用者权限」，这正是 §4 的 F-01。
3. **实机复验**：本次全部为源码级静态审计，未上机。F-02 若被采纳，可用 `work/golden-m6/tools/golden_run.ps1 -Phase hide` 的既有断言扩展 `out[2..5]` 回读做前后对比。

## 11. 一句话结论

**三族业务确实只有一份实现，两条通道确实调同一个 `*_svc_exec`，规划担心的 owner/CR3 鉴权误用没有发生**；真正的不一致不在「业务」层，而在三处**投影层**：registry 的 6 槽装不下 ETW APPLY 的 8 字段（F-03）、HIDE 有 4 个字段白丢（F-02）、以及两条通道对「失败」用两个正交约定（F-04）。这些都不是共享服务设计错了，而是共享到 `*_svc_exec` 就停了、没有再往前一步共享**投影契约**。
## 12. 交给 captain 的裁定清单

本任务**未改任何代码**。以下按「改动量 / 风险 / 是否破客户端」排序，供裁定：

| 优先级 | Finding | 改动量 | 是否破既有客户端 | 建议 |
|---|---|---|---|---|
| 1 | **F-02** | 4 行（`yghv_regchan.c:204-205` 后补 `out[2..5]`） | 否（追加空闲槽） | 建议采纳。用满已有的 `out[6]`，不需要协议版本变更 |
| 2 | **F-01** | 纯文档 + 能力矩阵一行 | 否 | 建议采纳。这是规划点名风险的**正面答复**，不写下来等于没做 |
| 3 | **F-07** | 纯文档（能力矩阵 2/3） | 否 | 建议采纳，与 F-01 同一处矩阵 |
| 4 | **F-05** | 元数据加 `args` 名称表 | 否 | 建议采纳，drift 检测需要它才能拦「按序位移植」 |
| 5 | **F-04** | 元数据加 `failure_signal` | 否 | 建议采纳，是「生成客户端常量」的前置 |
| 6 | **F-03** | 无（登记） | — | 建议**只登记**，不进本轮。加宽 `out[]` 会破 v1 尺寸 |
| 7 | **F-06** | 无（登记） | — | 建议**只登记**，`capability_registry_check` 的「未覆盖」栏需要它 |

**不建议做的事**（三条都是我勘察时确认过会出错的）：

1. **不要**给 registry 补 IOCTL 的 owner/CR3 检查。`RegNtPostSetValueKey` 触发时键写已经完成，回调里既拿不到请求者进程（`IoGetRequestorProcess` 对注册表回调不适用），也无法做 CR3 绑定。补出来的只会是「看起来有检查」的假防御。
2. **不要**加宽 `YGHV_REGCHAN_RSP.out[6]`。它是 56 字节常量布局（`yghv_regchan.h:88-92`），加宽会同时改掉 v1 尺寸与所有既有客户端的读取偏移；`yghv_capability.h:20-24` 已经把「不许字面量、不许原地加宽」写成了规则。
3. **不要**把 `RUN_SIMPLE` 改成 `RUN_FULL`。它破的是 registry 客户端的 `out[0]`（1/0 → 0..10）。若确需 raw reason，`out[2]` 已经带着它（`yghv_regchan.c:245`），加字段而不是改语义。

