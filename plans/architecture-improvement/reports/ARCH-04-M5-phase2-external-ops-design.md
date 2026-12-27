# ARCH-04 M5 phase-2 外部子 op 深度校验设计规格（PROC / INJECT / PT / WIN）

- 任务：t1（requirements）— M5 外部子 op 校验范围盘点与规格
- 产出角色：spec（requirements 成员）
- 日期：2026-12-26
- 状态：设计规格完成；**未修改任何源码、metadata、模型或测试**；未构建/签名/部署/加载驱动/实机操作/重算 hash。
- 方法：只读扫描 `plans/architecture-improvement/m5/command_metadata.json`、`YuanGuardHV/hv/common/control_ioctl.h`、`YuanGuardHV/hv/control/control_device.c`、`YuanGuardHV/hv/features/yghv_{proc,inject,pt,win}.c` 及相关头文件；另用一次性 TEMP 只读探针（屏蔽 C 注释/字符串后做 case/if 分支与 handler 定义抽取）交叉核对。探针不落仓、不属于交付物。

---

## 1. 结论摘要

1. **数量与现状核对通过**：`command_metadata.json` 中 `selector=external_op` 的 family 恰为 4 个：`PROC`(17) / `INJECT`(9) / `PT`(14) / `WIN`(4)，合计 **44 个子 op**；44 条全部 `kind=external_op`、`verified=false`、`branch_line=null`，family 级 `verified=false`；4 个 family 也恰好是全部 `verified=false` 的 family（其余 59 个 family 为 `verified=true`）。221 条 op 记录中未验证的正好是这 44 条。
2. **头文件常量逐一对齐**：`control_ioctl.h` 以 `#define` 宏（不是 C `enum` 类型）给出 44 个 `YGHV_{PROC,INJECT,PT,WIN}_OP_*` 数值常量，与 metadata 的 `op`/`enum` 一一对应；另有 1 个别名 `YGHV_PROC_OP_MAX → YGHV_PROC_OP_TOKFIELDS`（`control_ioctl.h:954`），不是第 45 个 op。
3. **真实分派位置全部定位**：4 个 wrapper 都只做入参长度检查后转发到各自 dispatcher；44 个子 op 在 dispatcher 中均有可达分支 —— 38 个 `switch` `case`、2 个 `if (op == CONST)` 提前返回分支（INJECT WRITE/STATS）、3 个位于外层范围门内的内层 `switch` `case`（INJECT CTX/HIJACK，以及同门内的 EARLY 由内层 `default` 承接）、1 个经外层范围门进入内层 `default` 的分支（INJECT EARLY）。所有分支体内调用的项目自定义 handler 符号都能在 `hv/**` 找到定义。
4. **可提升结论**：在门禁完整实现本规格（含「外层范围门 + 内层 default」规则）的前提下，**44/44 个子 op 都能从 `verified=false` 提升为调度级 `verified=true`**。若实现方选择最小规则（只认 `case` 标签与 `if (op == CONST)` 等式），则 **43 个可提升，`INJECT op 14 (EARLY)` 必须保持 `verified=false`**，直到补上 guarded-default 规则。两种口径下都没有其它必须保持 `false` 的 op。
5. **需要如实标注的缺口**：
   - **G1（元数据范围缺口）**：`yghv_inject_dispatch` 还会把 op `6..11` 转发到 `yghv_map_dispatch`（`yghv_inject.c:1134-1141`，常量在 `yghv_map.h:124-129`，是 `YGHV_MAP_OP_*` 前缀而非 `YGHV_INJECT_OP_*`）。这 6 个 op 是真实可达的 INJECT 子 op，却不在 metadata 的 9 条 INJECT 记录里。新门禁必须显式核对并强制登记转发区间，不能把它当成「header 9 个 ↔ case 9 个」的表面一致。
   - **G2（语义边界）**：`verified=true` 在本门禁中只表示「调度级可证」：枚举值 ↔ 真实分支双向匹配、分支行号与 handler 符号可从真实 C 复核、handler 符号在 `hv/**` 有定义。**不表示**子 op 语义/可变性/所需 IRQL/鉴权策略/输出布局已证。
   - **G3（mutability）**：PROC 17 / INJECT 9 / WIN 4 的 `mutability` 均为 `unverified`；PT 14 条已预填 `read-only`×12、`mutating`×2，但这是在 `verified=false` 状态下的人工标注，新门禁不推导可变性。提升 `verified` 时**不得**顺手把 `mutability` 改成已证，除非另有源码级读写证据。
   - **G4（上下文/鉴权细节）**：family 级 `context_detail`/`auth_detail` 写的是「子 op 策略未读，未证实」。门禁只读 dispatcher/wrapper 的分支结构，不改写这两个字段的断言；若要在报告里细化，只能作为后续独立任务。

---

## 2. 基线核对

### 2.1 metadata 现状（`plans/architecture-improvement/m5/command_metadata.json`）

| family | macro | code / ctl_code | handler（handler_line） | 主 dispatch_line | external_dispatcher | ops 数 | op 值 | op 级 verified | mutability 分布 |
|---|---|---|---|---|---|---|---|---|---|
| PROC | `IOCTL_YGHV_PROC` | 2104 / `0x594720E0` | `yghv_ctl_op_proc` (5086) | 5746 | `yghv_proc_dispatch` | 17 | 0..16 | 全 false | unverified×17 |
| INJECT | `IOCTL_YGHV_INJECT` | 2105 / `0x594720E4` | `yghv_ctl_op_inject` (5117) | 5750 | `yghv_inject_dispatch` | 9 | 0,1,2,3,4,5,12,13,14 | 全 false | unverified×9 |
| PT | `IOCTL_YGHV_PT` | 2106 / `0x594720E8` | `yghv_ctl_op_pt` (5406) | 5754 | `yghv_pt_dispatch` | 14 | 0..13 | 全 false | read-only×12（SPLIT/MERGE 之外）, mutating×2（SPLIT=10, MERGE=12） |
| WIN | `IOCTL_YGHV_WIN` | 2107 / `0x594720EC` | `yghv_ctl_op_win` (1868) | 5619 | `yghv_win_dispatch` | 4 | 0..3 | 全 false | unverified×4 |

- 顶层：`schema=yghv.arch04.command-metadata.v1`、`single_source_of_truth=true`；`ioctl_families` 63 项；op 记录 221 条；`registry.commands` 6 条。
- `source_of_truth` 只列了 `control_ioctl.h`、`control_device.c`、`yghv_regchan.h/.c`，**没有列出** `features/yghv_*.c` 子 dispatcher 源码 —— 本规格建议在该对象中补充 4 个实际行为来源（见 §6.1）。
- 现有模型 `command_metadata_model.py` 对 `external_op` 只做两件事：(a) `_validate_external_ops`（840-870）用 `parse_header` 的数值 `#define` 常量与 metadata 的 `op/enum/dispatcher` 做集合与字段比对，并**硬性要求** `verified is False`（863-864）；(b) 入口 `validate_metadata` 998-999 要求 4 个 family 的 selector 必须是 `external_op`。真实子 dispatcher 的 C 文件完全没有被加载。
- 现有自测 `run_self_tests` 与 `test_command_metadata_model.py` 只覆盖：external op 遗漏（`missing external op in metadata`）、数值漂移、`enum` 字段缺失/错误、`external_dispatcher` 字段漂移。没有任何针对真实子分支的测试。

### 2.2 头文件常量（`YuanGuardHV/hv/common/control_ioctl.h`）

形式为 `#define YGHV_<FAM>_OP_<NAME> <十进制>`，不是 `enum`；解析器必须按数值宏处理，并解析一层符号别名。

| family | 数值宏行号 | 值域 | 备注 |
|---|---|---|---|
| PROC | 905-920（0..15），952（16） | 0..16，连续 | 920 与 952 之间是大段 TOKFIELDS 设计注释；954 为 `#define YGHV_PROC_OP_MAX YGHV_PROC_OP_TOKFIELDS` |
| INJECT | 1083-1088（0..5），1122-1124（12..14） | 0..5, 12..14（缺 6..11） | 6..11 由 `yghv_map.h:124-129` 的 `YGHV_MAP_OP_SECTION=6 … YGHV_MAP_OP_ENTRY=11` 占用并真实转发 |
| PT | 1186-1190（0..4），1226（5），1251（6），1253（7），1265（8），1297（9），1344（10），1383（11），1408（12），1453（13） | 0..13，连续 | 每个定义前有大段契约注释 |
| WIN | 1480-1483 | 0..3，连续 | 1483 带行尾注释 `/* post a message to a window */` |

### 2.3 调用链（主分发 → wrapper → 子 dispatcher）

| family | 主 `switch` arm（control_device.c） | wrapper 定义区间 | 长度门 | 转发调用 | dispatcher 定义区间 |
|---|---|---|---|---|---|
| WIN | `case IOCTL_YGHV_WIN:` 5619-5622 → `yghv_ctl_op_win` 5620 | 1868-1886 | `in_len < sizeof(yghv_ioctl_win_req_t)` 1877-1881 → `STATUS_BUFFER_TOO_SMALL` | 1882 `yghv_win_dispatch(buf, buf, out_len, &winInfo)` | `yghv_win.c:250-305` |
| PROC | `case IOCTL_YGHV_PROC:` 5746-5749 → `yghv_ctl_op_proc` 5747 | 5086-5105（5107-5114 为紧跟的注释块） | 5094-5098 `sizeof(yghv_ioctl_proc_req_t)` | 5101 `yghv_proc_dispatch(buf, in_len, buf, out_len, &procInfo)` | `yghv_proc.c:2260-2910` |
| INJECT | `case IOCTL_YGHV_INJECT:` 5750-5753 → `yghv_ctl_op_inject` 5751 | 5117-5156 | 5125-5129 `sizeof(yghv_ioctl_inject_req_t)` | 5132-5136 计算 payload 起点/长度后 `yghv_inject_dispatch(buf, injPayload, injPayloadLen, buf, out_len, &injInfo)`；5152 `if (NT_SUCCESS(status)) info = injInfo` | `yghv_inject.c:1070-1326` |
| PT | `case IOCTL_YGHV_PT:` 5754-5757 → `yghv_ctl_op_pt` 5755 | 5406-5429 | 5417-5421 `sizeof(yghv_ioctl_pt_req_t)` | 5424 `yghv_pt_dispatch(buf, buf, out_len, &ptInfo)` | `yghv_pt.c:686-1538` |

要点：
- 4 个 wrapper 都是「只校验最小入参长度 → 调 dispatcher → 用 `NT_SUCCESS` 决定是否回填 `info`」。wrapper 内**没有**按 op 的 `switch`/`if` 分派，分支证据必须到 dispatcher 里找。
- INJECT wrapper 传给 dispatcher 的 payload 起点是 `buf + sizeof(yghv_ioctl_inject_req_t)`（5132），这与 dispatcher 里「WRITE 先 stage payload 再清零回复区」「MAP 转发在清零之前」的顺序约定相关（`yghv_inject.c:1086-1110, 1143-1156`），但不影响 op 枚举↔分支匹配。
- `PROC` / `INJECT` / `PT` / `WIN` 的 family 级 `dispatch_line`（5746/5750/5754/5619）与 `handler_line`（5086/5117/5406/1868）经核对与源码一致。

---

## 3. 四个 dispatcher 的真实分派形态

### 3.1 WIN — `yghv_win_dispatch`（`YuanGuardHV/hv/features/yghv_win.c:250-305`）
- 签名：`NTSTATUS yghv_win_dispatch(const void *in, void *out, ULONG out_len, ULONG *info)`（250-251）。
- 257-258 `!in || !out` 与 `out_len < YGHV_WIN_HDR_QWORDS*8` 直接返回；260-261 清零回复并置 `*info = 64`。
- 263 `switch (req->op)`（注意访问形式是 **`req->op`**，不是 `r.op`）；4 个 `case` 264/275/286/290；300-301 `default: return STATUS_INVALID_PARAMETER;`。无范围门、无 `if` 分派。
- 每个 case 调用一个同文件 `static` helper（`yghv_win_set/get/stats/post`，定义分别在 142/193/307/225）；case 内其余语句只写回复槽位。

### 3.2 PROC — `yghv_proc_dispatch`（`YuanGuardHV/hv/features/yghv_proc.c:2260-2910`）
- 签名：`NTSTATUS yghv_proc_dispatch(const void *in, ULONG in_len, void *out, ULONG out_len, ULONG *info)`（2260-2261）。
- 2267-2269：空指针、`in_len < sizeof(yghv_ioctl_proc_req_t)`、`out_len < YGHV_PROC_HDR_QWORDS*8` 拒绝。2276 `RtlCopyMemory(&r, in, sizeof(r))` 先拷出请求（in/out 同一 buffer）。
- **范围门** 2284：`if (r.op > YGHV_PROC_OP_MAX) return STATUS_INVALID_PARAMETER;`。`YGHV_PROC_OP_MAX` 经别名解析为 `YGHV_PROC_OP_TOKFIELDS = 16`，与最高 op 一致。
- **策略豁免表** 2316-2323：`if ((r.pid == 4 || r.pid == 0) && !(r.flags & YGHV_PROC_F_ALLOW_SYSTEM) && r.op != SNAPSHOT && r.op != OFFSETS && r.op != SIG && r.op != GUARD_STATS && r.op != TOKEN && r.op != NOTIFY) return STATUS_ACCESS_DENIED;` —— 这是 pid 0/4 访问策略，**不是分派**。其中出现的 6 个 `YGHV_PROC_OP_*` 名字不得被门禁算作「handler 证据」。
- 2331 `switch (r.op)`；17 个 `case`（2332 … 2818）；2898-2899 `default: return STATUS_INVALID_PARAMETER;`；2902-2907 失败时统一 `g_proc_fails++`、`o[0]=0`、`*info=32`。
- 分支形态分三类：
  - 纯委派：SNAPSHOT / QUERY / PROT / SUSPEND / TERM / THREADS / TOKEN / HIDE / NOTIFY / HIDE_THREAD，以及 OFFSETS（`yghv_offsets_stats`）、SIG（`yghv_sig_stats`）。
  - 条件委派：GUARD（先 `if (!r.arg0)` 报 BAD_ARG，再 `PsLookupProcessByProcessId` 后 `yghv_obguard_enable`；`yghv_obguard_last_status` 只取状态）；GUARD_STATS（`if (r.arg0 == 1)` → `yghv_proc_stats2`，`else` → `yghv_obguard_stats`）；TOKEN（源 pid 为 0/4 且未 opt-in 时在体内提前拒绝，不再调 `yghv_proc_token`）。
  - 体内联实现 + 调公共 helper：DISGUISE（`yghv_proc_image_name` + 直接写 image name）、ESCALATE（`yghv_p_read64` / `yghv_p_write64` 扫描并校验 privilege bitmap 后写 Enabled）、TOKFIELDS（`yghv_p_read64` 扫描返回候选偏移）。
- 注释陷阱：2546 行注释里有一行形如 `* case YGHV_PROC_OP_GUARD_STATS: { ...` 的「历史坏代码」说明文字。**不屏蔽注释的解析器会把 GUARD_STATS 数两次**（或把注释行当分支行）。

### 3.3 INJECT — `yghv_inject_dispatch`（`YuanGuardHV/hv/features/yghv_inject.c:1070-1326`）
这是四族里唯一**不是单一 switch 完成分派**的 dispatcher，顺序敏感：

| 顺序 | 行号 | 条件/标签 | 覆盖 op | 动作 |
|---|---|---|---|---|
| 1 | 1134-1141 | `if (req.op >= YGHV_MAP_OP_SECTION && req.op <= YGHV_MAP_OP_ENTRY)` | 6..11（`YGHV_MAP_OP_*`，非本族前缀） | `yghv_map_dispatch(req.op, …)`（定义 `yghv_map.c:1504`，其内部 `case YGHV_MAP_OP_*` 位于 `yghv_map.c:1574/1578/1582/1586/1590/1594`），`*info = qwords*8`，`return STATUS_SUCCESS` |
| 2 | 1148-1189 | `if (req.op == YGHV_INJECT_OP_WRITE)` | 1 | `yghv_inj_stage`@1154（失败写 `out[1]=err` 后 `return STATUS_SUCCESS`）→ `yghv_inj_write`@1167 → `return STATUS_SUCCESS`（1188） |
| 3 | 1213-1244 | `if (req.op >= YGHV_INJECT_OP_CTX && req.op <= YGHV_INJECT_OP_EARLY)`（外层范围门） | 12..14 | 清零 `qw` 个 qword 后进入 1227 `switch (req.op)`：`case CTX:`@1228 → `yghv_inj_ctx`@1229；`case HIJACK:`@1232 → `yghv_inj_hijack`@1233；`default:`@1236 → `yghv_inj_early`@1237；随后 `return STATUS_SUCCESS`（1243）。**`EARLY` 没有自己的 `case`，只有在外层门限制为 12..14 且 12/13 已匹配的前提下，`default` 才等于 op 14。** |
| 4 | 1255-1272 | `if (req.op == YGHV_INJECT_OP_STATS)` | 5 | `yghv_inj_stats`@1260；`qw >= 12` 时追加 `yghv_inj_frame_stats`@1265 → `return STATUS_SUCCESS`（1271） |
| 5 | 1274-1325 | 先清 64B 头再 `switch (req.op)`（1277） | — | `case ALLOC:`@1278 → `yghv_inj_alloc`@1281；`case FREE:`@1288 → `yghv_inj_free`@1290；`case THREAD:`@1295 → `yghv_inj_thread`@1297；`case APC:`@1304 → `yghv_inj_apc`@1308；`default:`@1316 置 `out[0]=0, out[1]=YGHV_INJ_E_SIZE`，`st = STATUS_INVALID_PARAMETER`；最终 1325 `return st` |

解析要点：
- 两个 `default:`（1236 与 1316）语义相反：1236 是**受外层范围门约束的合法 EARLY 分支**，1316 才是未知 op 拒绝。门禁必须用「外层 `if (op >= A && op <= B)` 区间 − 内层已显式 `case` 集合」推导 `default` 覆盖的 op 集合。
- INJECT **没有**「所有 op 统一先判 `op > MAX`」的门；漏掉 1148/1255 这两个提前 `return` 的 `if` 分支，metadata 的 WRITE/STATS 就会在 switch 中找不到 case 而被误判为缺失。
- 若把第 1 步的 6..11 忽略，`YGHV_INJECT_OP_*` 的 9 个常量仍然恰好对应 9 个直接分支；但「dispatcher 实际接受的 op」是 15 个（`0..14`）。G1 的处理见 §6.4。

### 3.4 PT — `yghv_pt_dispatch`（`YuanGuardHV/hv/features/yghv_pt.c:686-1538`）
- 签名：`NTSTATUS yghv_pt_dispatch(const void *in, void *out, ULONG out_len, ULONG *info)`（686）。
- 692-695 空指针与 32 字节回复下限；699 拷出请求；701-702 清零并 `*info = 32`；703 计数；705 `switch (r.op)`；14 个 `case`；1535-1536 `default: return STATUS_INVALID_PARAMETER;`。
- 分支形态分两类：
  - 薄委派：CR3/TREE/MAP/PAGES（先 `yghv_pt_cr3_of` 再调 `yghv_pt_tree/map/pages` 或直接返回 `c.raw/dtb`）；REV → `yghv_pt_reverse`；BITS → `yghv_pte_walk`；SELFMAP → `yghv_pte_read_entry` 循环；TLBF → `yghv_tlb_stats`；STATS → `yghv_pt_stats` + `npt_pt_reg_stats`。
  - 体内联实现：SHADOWDIFF（`yghv_bp_int3_armed/gpa/orig`、`yghv_bp_shadow_pa_for_va`、`yghv_pa_read` + 两页逐字节比较）；SPLIT（`npt_get_entry`、`yghv_npt_alloc_count`、`npt_pt_reg_stats`、`yghv_protect_npt_split_4k`；含 `KeAreAllApcsDisabled()` PASSIVE 闸门）；CANMERGE（`npt_get_entry` 循环 + `yghv_bp_is_armed`/`yghv_bp_owns_page`/`yghv_guard_is_hidden`/`yghv_view_is_owned` 引用检查）；MERGE（`npt_page_is_large`、`npt_merge_4kb_to_2mb`、`npt_retire_reclaim`、`yghv_npt_alloc_count`；含 PASSIVE 闸门）；XGRADE（`yghv_pt_cr3_of`、`yghv_pt_tree`、`yghv_xpage_image_owner`、`yghv_xpage_grade`、`yghv_xpage_last_stage`）。
- 注意：`case YGHV_PT_OP_XGRADE:`（1408）体内 1438-1439 有 `if (r.pid == 0 || va == 0) return STATUS_SUCCESS;` —— 这是 op 内的参数早退，**不是**另一个 op 的分派，门禁不得把它当分支拆分。

---

## 4. 44 个外部子 op 逐项证据表

列说明：**op** 为数值；**enum** 为头文件常量（定义行见 §2.2）；**分支类型/行号** 指 `yghv_*_dispatch` 内的真实分派位置；**handler 符号** 为分支体内调用的项目自定义函数（`符号@调用行（定义位置）`，首个通常为主 handler；同一分支多个符号表示并列证据，门禁要求至少一个可解析到 `hv/**` 定义）。行号均为当前工作树实测值。

### 4.1 PROC（17）— wrapper `yghv_ctl_op_proc`（control_device.c:5086）→ `yghv_proc_dispatch`（yghv_proc.c:2260）

| op | enum | 分支类型 | 分支行 | handler 符号（调用行 → 定义） | 现 mutability | 现 verified | 源码级结论 |
|---|---|---|---|---|---|---|---|
| 0 | `YGHV_PROC_OP_SNAPSHOT` | switch case | 2332 | `yghv_proc_snapshot`@2333 → yghv_proc.c:479 | unverified | false | 可提升 true |
| 1 | `YGHV_PROC_OP_QUERY` | switch case | 2355 | `yghv_proc_query`@2356 → yghv_proc.c:664 | unverified | false | 可提升 true |
| 2 | `YGHV_PROC_OP_PROT` | switch case | 2367 | `yghv_proc_set_prot`@2368 → yghv_proc.c:724 | unverified | false | 可提升 true |
| 3 | `YGHV_PROC_OP_SUSPEND` | switch case | 2371 | `yghv_proc_suspend`@2372 → yghv_proc.c:768 | unverified | false | 可提升 true |
| 4 | `YGHV_PROC_OP_TERM` | switch case | 2375 | `yghv_proc_term`@2376 → yghv_proc.c:825 | unverified | false | 可提升 true |
| 5 | `YGHV_PROC_OP_OFFSETS` | switch case | 2379 | `yghv_offsets_stats`@2385 → yghv_offsets.c:640（回复内联填充） | unverified | false | 可提升 true |
| 6 | `YGHV_PROC_OP_SIG` | switch case | 2425 | `yghv_sig_stats`@2427 → yghv_sig.c:663（回复内联填充） | unverified | false | 可提升 true |
| 7 | `YGHV_PROC_OP_THREADS` | switch case | 2441 | `yghv_proc_threads`@2442 → yghv_proc.c:948 | unverified | false | 可提升 true |
| 8 | `YGHV_PROC_OP_TOKEN` | switch case | 2464 | `yghv_proc_token`@2483 → yghv_proc.c:1071（体内先有 pid 0/4 拒绝） | unverified | false | 可提升 true |
| 9 | `YGHV_PROC_OP_HIDE` | switch case | 2486 | `yghv_proc_hide`@2487 → yghv_proc.c:1196 | unverified | false | 可提升 true |
| 10 | `YGHV_PROC_OP_GUARD` | switch case | 2502 | `yghv_obguard_enable`@2533 → yghv_obguard.c:103；辅助 `yghv_obguard_last_status`@2535 → yghv_obguard.c:374；`PsLookupProcessByProcessId`@2525 | unverified | false | 可提升 true |
| 11 | `YGHV_PROC_OP_GUARD_STATS` | switch case | 2555 | `yghv_proc_stats2`@2568 → yghv_proc.c:1492（arg0==1）；`yghv_obguard_stats`@2577 → yghv_obguard.c:379（else） | unverified | false | 可提升 true |
| 12 | `YGHV_PROC_OP_DISGUISE` | switch case | 2611 | `yghv_proc_image_name`@2629 → yghv_nt.h:174（`static __inline`）；`PsLookupProcessByProcessId`@2622（体内改名） | unverified | false | 可提升 true |
| 13 | `YGHV_PROC_OP_ESCALATE` | switch case | 2653 | `yghv_p_read64`@2753 → yghv_pmem.c:52；`yghv_p_write64`@2786 → yghv_pmem.c:64；`PsLookupProcessByProcessId`@2737、`PsReferencePrimaryToken`@2739（体内实现） | unverified | false | 可提升 true |
| 14 | `YGHV_PROC_OP_HIDE_THREAD` | switch case | 2589 | `yghv_proc_hide_thread`@2591 → yghv_proc.c:2002 | unverified | false | 可提升 true |
| 15 | `YGHV_PROC_OP_NOTIFY` | switch case | 2491 | `yghv_proc_notify_drain`@2493 → yghv_proc.c:1248 | unverified | false | 可提升 true |
| 16 | `YGHV_PROC_OP_TOKFIELDS` | switch case | 2818 | `yghv_p_read64`@2874 → yghv_pmem.c:52；`PsLookupProcessByProcessId`@2843、`PsReferencePrimaryToken`@2845（体内扫描实现） | unverified | false | 可提升 true |

PROC 补充证据：范围门 2284（`YGHV_PROC_OP_MAX` → `YGHV_PROC_OP_TOKFIELDS`=16，别名定义 954）；`switch (r.op)` 2331；`default` 2898；策略豁免表 2316-2323（非分派）；注释内的伪 case 2546（非分派）。

### 4.2 INJECT（9）— wrapper `yghv_ctl_op_inject`（control_device.c:5117）→ `yghv_inject_dispatch`（yghv_inject.c:1070）

| op | enum | 分支类型 | 分支行 | handler 符号（调用行 → 定义） | 现 mutability | 现 verified | 源码级结论 |
|---|---|---|---|---|---|---|---|
| 0 | `YGHV_INJECT_OP_ALLOC` | switch case（1277 switch） | 1278 | `yghv_inj_alloc`@1281 → yghv_inject.c:162 | unverified | false | 可提升 true |
| 1 | `YGHV_INJECT_OP_WRITE` | `if (req.op == …)` 提前返回 | 1148 | `yghv_inj_stage`@1154 → yghv_inject.c:1041；`yghv_inj_write`@1167 → yghv_inject.c:208 | unverified | false | 可提升 true |
| 2 | `YGHV_INJECT_OP_FREE` | switch case | 1288 | `yghv_inj_free`@1290 → yghv_inject.c:246 | unverified | false | 可提升 true |
| 3 | `YGHV_INJECT_OP_THREAD` | switch case | 1295 | `yghv_inj_thread`@1297 → yghv_inject.c:283 | unverified | false | 可提升 true |
| 4 | `YGHV_INJECT_OP_APC` | switch case | 1304 | `yghv_inj_apc`@1308 → yghv_inject.c:353 | unverified | false | 可提升 true |
| 5 | `YGHV_INJECT_OP_STATS` | `if (req.op == …)` 提前返回 | 1255 | `yghv_inj_stats`@1260 → yghv_inject.c:980；`yghv_inj_frame_stats`@1265 → yghv_inject.c:1001（qw>=12） | unverified | false | 可提升 true |
| 12 | `YGHV_INJECT_OP_CTX` | 外层范围门 1213 + 内层 `switch (req.op)` 1227 的 case | 1228（门 1213） | `yghv_inj_ctx`@1229 → yghv_inject.c:842 | unverified | false | 可提升 true |
| 13 | `YGHV_INJECT_OP_HIJACK` | 同上 | 1232（门 1213） | `yghv_inj_hijack`@1233 → yghv_inject.c:850 | unverified | false | 可提升 true |
| 14 | `YGHV_INJECT_OP_EARLY` | 外层范围门 1213 + 内层 `switch` 的 `default` | 1236（门 1213；`default` 承接） | `yghv_inj_early`@1237 → yghv_inject.c:870 | unverified | false | **条件性**：门禁实现 guarded-default 规则 → 可提升 true；否则保持 false（§5.3 R6） |

INJECT 补充证据（非上述 9 条 metadata 记录，但真实可达）：

| op | 常量（定义） | 分支类型/行 | 动作 |
|---|---|---|---|
| 6 | `YGHV_MAP_OP_SECTION`（yghv_map.h:124） | `if (req.op >= … && req.op <= …)` 1134-1141 | `yghv_map_dispatch`@1136 → yghv_map.c:1504；case `SECTION` yghv_map.c:1574 |
| 7 | `YGHV_MAP_OP_MANUAL`（yghv_map.h:125） | 同上 | case `MANUAL` yghv_map.c:1578 |
| 8 | `YGHV_MAP_OP_RELOC`（yghv_map.h:126） | 同上 | case `RELOC` yghv_map.c:1582 |
| 9 | `YGHV_MAP_OP_IMPORT`（yghv_map.h:127） | 同上 | case `IMPORT` yghv_map.c:1586 |
| 10 | `YGHV_MAP_OP_TLS`（yghv_map.h:128） | 同上 | case `TLS` yghv_map.c:1590 |
| 11 | `YGHV_MAP_OP_ENTRY`（yghv_map.h:129） | 同上 | case `ENTRY` yghv_map.c:1594 |

（INJECT 的 `default` 1316 为未知 op 拒绝；`switch` 1277；两个 `if` 提前返回 1188/1271；外层门返回 1243。）

### 4.3 PT（14）— wrapper `yghv_ctl_op_pt`（control_device.c:5406）→ `yghv_pt_dispatch`（yghv_pt.c:686）

| op | enum | 分支类型 | 分支行 | handler 符号（调用行 → 定义） | 现 mutability | 现 verified | 源码级结论 |
|---|---|---|---|---|---|---|---|
| 0 | `YGHV_PT_OP_CR3` | switch case（705 switch） | 706 | `yghv_pt_cr3_of`@708 → yghv_pt.c:70（回复内联填充） | read-only | false | 可提升 true |
| 1 | `YGHV_PT_OP_TREE` | switch case | 719 | `yghv_pt_cr3_of`@723 → yghv_pt.c:70；`yghv_pt_tree`@727 → yghv_pt.c:102 | read-only | false | 可提升 true |
| 2 | `YGHV_PT_OP_MAP` | switch case | 763 | `yghv_pt_cr3_of`@766 → yghv_pt.c:70；`yghv_pt_map`@770 → yghv_pt.c:267 | read-only | false | 可提升 true |
| 3 | `YGHV_PT_OP_PAGES` | switch case | 790 | `yghv_pt_cr3_of`@796 → yghv_pt.c:70；`yghv_pt_pages`@813 → yghv_pt.c:334 | read-only | false | 可提升 true |
| 4 | `YGHV_PT_OP_STATS` | switch case | 1489 | `yghv_pt_stats`@1513 → yghv_pt.c:1540；`npt_pt_reg_stats`@1514 → npt_core.c:1005 | read-only | false | 可提升 true |
| 5 | `YGHV_PT_OP_REV` | switch case | 825 | `yghv_pt_reverse`@842 → yghv_pt.c:571 | read-only | false | 可提升 true |
| 6 | `YGHV_PT_OP_BITS` | switch case | 856 | `yghv_pt_cr3_of`@885 → yghv_pt.c:70；`yghv_pte_walk`@891 → mem_pte.c:67 | read-only | false | 可提升 true |
| 7 | `YGHV_PT_OP_SELFMAP` | switch case | 927 | `yghv_pt_cr3_of`@952 → yghv_pt.c:70；`yghv_pte_read_entry`@960 → mem_pte.c:49 | read-only | false | 可提升 true |
| 8 | `YGHV_PT_OP_TLBF` | switch case | 978 | `yghv_tlb_stats`@980 → yghv_tlb.c:46 | read-only | false | 可提升 true |
| 9 | `YGHV_PT_OP_SHADOWDIFF` | switch case | 985 | `yghv_bp_int3_armed`@1026 → mem_bp.c:504；`yghv_bp_int3_gpa`@1027 → mem_bp.c:532；`yghv_bp_shadow_pa_for_va`@1028 → mem_bp.c:544；`yghv_bp_int3_orig`@1037 → mem_bp.c:508；`yghv_pa_read`@1050 → mem_pa.c:31 | read-only | false | 可提升 true |
| 10 | `YGHV_PT_OP_SPLIT` | switch case | 1087 | `npt_get_entry`@1136 → npt_core.c:1958；`yghv_npt_alloc_count`@1172 → npt_core.c:91；`npt_pt_reg_stats`@1173 → npt_core.c:1005；`yghv_protect_npt_split_4k`@1174 → protect.c:2725 | mutating | false | 可提升 true（仅调度级；mutability 为既有标注） |
| 11 | `YGHV_PT_OP_CANMERGE` | switch case | 1221 | `npt_get_entry`@1250 → npt_core.c:1958；`yghv_bp_is_armed`@1324 → mem_bp.c:576；`yghv_bp_owns_page`@1325 → mem_bp.c:1621；`yghv_guard_is_hidden`@1326 → yghv_guard.c:751；`yghv_view_is_owned`@1327 → mem_view.c:633 | read-only | false | 可提升 true |
| 12 | `YGHV_PT_OP_MERGE` | switch case | 1342 | `npt_page_is_large`@1367 → npt_core.c:1544；`yghv_npt_alloc_count`@1381 → npt_core.c:91；`npt_merge_4kb_to_2mb`@1382 → npt_core.c:1267；`npt_retire_reclaim`@1386 → npt_core.c:1466 | mutating | false | 可提升 true（仅调度级；mutability 为既有标注） |
| 13 | `YGHV_PT_OP_XGRADE` | switch case | 1408 | `yghv_pt_cr3_of`@1449 → yghv_pt.c:70；`yghv_pt_tree`@1450 → yghv_pt.c:102；`yghv_xpage_image_owner`@1455 → yghv_xpage.c:356；`yghv_xpage_grade`@1457 → yghv_xpage.c:480；`yghv_xpage_last_stage`@1458 → yghv_xpage.c:617 | read-only | false | 可提升 true |

PT 补充证据：`switch (r.op)` 705；`default` 1535；`default` 前无其它 op 引用；1438/1447 的 `if` 是 XGRADE 体内参数逻辑。

### 4.4 WIN（4）— wrapper `yghv_ctl_op_win`（control_device.c:1868）→ `yghv_win_dispatch`（yghv_win.c:250）

| op | enum | 分支类型 | 分支行 | handler 符号（调用行 → 定义） | 现 mutability | 现 verified | 源码级结论 |
|---|---|---|---|---|---|---|---|
| 0 | `YGHV_WIN_OP_SET` | switch case（263 `switch (req->op)`） | 264 | `yghv_win_set`@265 → yghv_win.c:142 | unverified | false | 可提升 true |
| 1 | `YGHV_WIN_OP_GET` | switch case | 275 | `yghv_win_get`@276 → yghv_win.c:193 | unverified | false | 可提升 true |
| 2 | `YGHV_WIN_OP_STATS` | switch case | 286 | `yghv_win_stats`@287 → yghv_win.c:307 | unverified | false | 可提升 true |
| 3 | `YGHV_WIN_OP_POST` | switch case | 290 | `yghv_win_post`@291 → yghv_win.c:225 | unverified | false | 可提升 true |

WIN 补充证据：`default` 300-301。

### 4.5 统计汇总

| family | header 数值常量 | metadata op 记录 | 真实直接分支（含 guarded default） | 转发其它前缀 | 可提升 true（完整门禁） | 必须保持 false（最小门禁） |
|---|---|---|---|---|---|---|
| PROC | 17 | 17 | 17 switch case | 0 | 17 | 0 |
| INJECT | 9 | 9 | 4 case + 2 if-eq + 2 guarded case + 1 guarded default = 9 | 6（MAP_OP 6..11，G1） | 9 | op 14 EARLY |
| PT | 14 | 14 | 14 switch case | 0 | 14 | 0 |
| WIN | 4 | 4 | 4 switch case | 0 | 4 | 0 |
| **合计** | **44** | **44** | **44** | **6（另计）** | **44** | **1（仅 EARLY）** |

---

## 5. 源码级门禁规格（扩展 M5 模型/测试）

目标：把「外部子 op 只到 `#define` 枚举层」升级为「读真实 C 的子 dispatcher，校验 op 常量 ↔ 真实分支双向匹配 + 分支行号 + handler 符号定义存在」，**不接受任何手写 case 镜像、不接受从 metadata 反推源码**。

### 5.1 推荐落点

- **方案 A（推荐，主选）**：扩展 `plans/architecture-improvement/m5/command_metadata_model.py` 与 `test_command_metadata_model.py`，继续由既有 `YuanGuardHV/tests/arch04_metadata_check.ps1` → `python command_metadata_model.py --check --self-test` 驱动。理由：single source of truth 仍是 `command_metadata.json`；`_validate_external_ops` 已有入口；负自测框架 `run_self_tests` 与 unittest 已就位；无需改 `YuanGuardHV/tests/**`（本任务范围外）。
- **方案 B（备选）**：新建 `plans/architecture-improvement/m5/test_external_ops_gate.py`（或 `external_ops_source_check.py`），自带 `--check-source` 与变异负自测，再由新的 PowerShell 检查器接入 `YuanGuardHV/tests/run_source_checks.ps1`。若选 B，必须同步 `run_source_checks.ps1` 的计数与 tests 目录 README 的统计口径（那是另一项在 scope 外的改动，需要任务另行授权）。
- 两方案共用的解析/校验核心必须相同，规格以下不分方案。

### 5.2 数据模型扩展（`command_metadata.json`，建议字段）

顶层：
- `source_of_truth` 增加：`"external_ops_dispatch": ["YuanGuardHV/hv/features/yghv_proc.c", "YuanGuardHV/hv/features/yghv_inject.c", "YuanGuardHV/hv/features/yghv_pt.c", "YuanGuardHV/hv/features/yghv_win.c", "YuanGuardHV/hv/common/yghv_map.h"]`。

family 级（4 个 external_op family）：
- 既有：`external_dispatcher`、`handler`、`handler_line`、`dispatch_line`、`verified`（仅当该 family 所有 op 均源码级可证且 wrapper 链通过时为 true）。
- 新增：`dispatcher_line`（dispatcher 定义行）、`dispatcher_source`（如 `YuanGuardHV/hv/features/yghv_proc.c`）。
- 新增（仅 INJECT）：`forwarded_other` 记录，例如 `{"range": [6,11], "prefix": "YGHV_MAP_OP_", "line": 1134, "dispatcher": "yghv_map_dispatch", "target_source": "YuanGuardHV/hv/features/yghv_map.c"}` —— 目的与 G1 呼应（字段名可调整，但必须机器可校验、来源为真实 C）。

op 级（44 条）：
| 字段 | 变化 | 说明 |
|---|---|---|
| `key` | 不变（`op:N`） | |
| `op` / `enum` | 不变 | 由 header 数值宏双向核对 |
| `kind` | 不变（`external_op`） | 新增分支形态放 `branch_kind`，不破坏既有枚举 |
| `branch_line` | 由 `null` → int | 该 op 的真实分派行：case 行 / if-eq 行 / 对 guarded-default 取 `default` 行（并另存 `guard_line`） |
| `branch_kind` | 新增 | `switch_case` \| `if_eq` \| `guarded_switch_case` \| `guarded_default` |
| `guard_line` | 新增（仅 INJECT 12..14） | 外层范围门行 1213 |
| `handler_symbols` | 新增 | 分支体内调用且能在 `hv/**` 解析到定义的项目函数名列表（至少 1 个；按调用行升序） |
| `handler_line` | 新增 | 主 handler 调用行（`handler_symbols[0]` 的调用行） |
| `mutability` | **不改** | 无源码级读写证据时保持既有值（含 `unverified`） |
| `verified` | `false` → `true` | 仅当源码级解析对本条给出「proven」时允许/要求为 true；否则必须 false |
| `evidence` | 更新 | 指向 `features/yghv_*.c:<branch_line>`（并按需附 `handler 定义位置`） |

`verified` 语义（写入 m5 README 与模型 docstring）：
> 对 `external_op` 记录，`verified=true` 仅表示「调度级验证」：该 op 数值在 `control_ioctl.h` 有唯一数值宏、在对应 dispatcher 有可达的真实分支、分支行号与 metadata 一致、分支体至少调用一个在 `hv/**` 有定义的 handler 符号、wrapper/主分发链存在。它**不**表示语义、输出布局、可变性、IRQL 或鉴权策略已验证。

### 5.3 解析与校验规则（必须全部实现）

**装载**
- R0：`load_sources`（或新增 `load_external_sources`）额外读入 4 个特征源文件 + `common/yghv_map.h`，以 `mask_c_like`（既有的注释/字符串屏蔽 + 恒假预处理屏蔽）处理后使用；保持行长/行号不变。
- R0b：对 header 的解析复用既有 `parse_header`（数值 `#define`），并解析一层符号别名（`YGHV_PROC_OP_MAX` → `YGHV_PROC_OP_TOKFIELDS`）；缺别名目标或循环引用报错。

**定位**
- R1：在对应特征源文件里按签名正则定位 `dispatcher` 定义（`NTSTATUS yghv_proc_dispatch(` 等），用既有 `_find_funcs` 风格的括号配对取得函数区间与行号；找不到 → 错误 `external dispatcher not found`；行号与 family 的 `dispatcher_line` 不符 → `external dispatcher line drift`。
- R2：在 `control_device.c` 定位 wrapper 函数（`handler` 字段）与主分发 arm `case IOCTL_YGHV_<FAM>:`；断言 arm 体内调用 wrapper、wrapper 体内调用 `external_dispatcher`、wrapper 有 `in_len < sizeof(...)` 长度门。任一不成立 → `external wrapper chain broken`。

**分支抽取（核心）**——在 dispatcher 函数体内，访问形式统一归一为 `(r|req|request|ctx)(->|.)op`：
- R3 `switch` 型：定位 `switch (OP)`（OP 允许 `r.op`、`req.op`、`req->op`），括号配对取 switch 体；只取**顶层** `case <CONST>:` / `default:`（嵌套 switch 的标签不得混入外层）。对每个 `case`：常量必须解析为该 family 前缀的数值宏；记录 `(op值, case 行号)`；同一 switch 内重复值 → `duplicate external branch`。若 case 体为空或与下一标签共享（fallthrough 无代码）→ 报错（本树不存在合法空 case）。
- R4 `if`-等式型：定位 dispatcher 顶层（或外层门内）形态 `if (OP == <CONST>) { ... }` 且该 `if` 体包含 `return`；记录 `(op值, if 行号)`，分支体即该 `if` 块。不得把 `if (r.arg0 == …)`、`if (r.pid == 0)` 等非 op 条件算入。仅 `OP == CONST` 或 `CONST == OP` 两种写法；本树实际均为前者。
- R5 外层范围门：形态 `if (OP >= <CONSTA> && OP <= <CONSTB>) { ... }` 或 `if (OP > <CONSTA> && OP < <CONSTB>)`（含 `||` 的排除式不支持，遇到即保守标 unknown）。解析出整数区间 `[lo, hi]`；在门体内：
  - 递归应用 R3/R4；命中的 op 标 `guarded_switch_case`（`guard_line`=门行）。
  - 门体内 `switch` 的 `default:` → 其覆盖 op 集合 = 区间 − 内层显式 `case` 集合。若该集合大小恰为 1，将该 op 标为 `guarded_default`（`branch_line`=default 行，`guard_line`=门行，handler 从 default 体抽取）。集合大小 >1 → 不分配 op，报告 `ambiguous guarded default`；集合为空 → 忽略。
  - 门体含 `return` 且非以上结构 → 报告解析缺口，不猜测。
- R6 独立的「拒绝型范围门」：形态 `if (OP > <CONST>) return …;`（PROC 2284）。校验其 CONST 经别名解析后等于本 family 数值宏的最大值（=16）；否则 `stale external range gate`。该门不产生 op 记录。
- R7 忽略而非报错：`if (OP != CONST)` 串联的策略条件（PROC 2316-2323）、注释/字符串内的任何文本、块内与 op 无关的 `if`。但必须做**覆盖度自检**：dispatcher 函数体内所有形如 `OP` 的 token 都必须被归类到 {case, if-eq, range guard, guarded-default 门, 拒绝型范围门, `!=` 策略表, 非分派比较}，未归类 token 数 > 0 → 报 `unclassified op reference`（防止未来新增第 5 种分派形态被静默漏掉）。

**handler 证据**
- R8：对每个分支体（含 guarded-default 的 default 体）抽取 `标识符(` 调用；过滤 C 关键字与 `sizeof`/`NT_SUCCESS`/类型转换等。对每个候选名在 `hv/**/*.c` 与 `hv/**/*.h` 的屏蔽文本中查找函数定义（`name(...) {`，含 `static __inline`；允许返回类型跨行）；要求**至少 1 个**候选能解析到定义，记为 `handler_symbols`，否则 `external branch has no resolved handler`。
- R8b：从 `handler_symbols` 取调用行号最小者作 `handler_line`；与 metadata 不一致 → `external handler line drift`。`handler_symbols` 集合不一致 → `external handler drift`。
- R8c：只解析「分支体 -> hv 内定义」这一层；**不**递归要求被调函数有非空体或语义正确（`yghv_proc_image_name` 是头文件 inline 一行指针读取，`yghv_proc_stats2` 等也允许）。

**双向匹配与 verified 判定**
- R9（header ↔ metadata）：沿用并保留现有 external 校验：header 数值宏全集 ↔ metadata `op` 集合双向相等；`enum` 名必须等于该数值在 header 的名字；`external_dispatcher` 必须等于 `EXTERNAL_DISPATCHER[fam]`。
- R10（header ↔ dispatcher）：header 数值宏全集 ↔ 解析出的直接分支 op 集合双向相等，报错文案 `missing external branch for <FAM> op N (<ENUM>)` / `unknown external branch in <FAM> op N`。
- R11（metadata ↔ 源码事实）：每条 op 的 `branch_line`、`branch_kind`、`guard_line`（如适用）、`handler_symbols`、`handler_line` 与解析结果逐字段相等；不作「只查有才比」。
- R12（verified 真值）：设 `proven(op)` = op 在解析出的直接分支集合内 且 handler 至少一个解析成功 且 R11 全部一致。规则：`verified=true` 但 `not proven` → `external op verified without source proof`（硬失败）；`proven` 但 `verified=false` → `external op underclaimed`（硬失败，避免「能证却不证」长期挂账；如实施期想分两步，可先只做前者，但完成态必须做后者）。family 级 `verified=true` ⇔ 其全部 op `proven` 且 R2/R6 通过。
- R13（G1 转发）：对 INJECT，解析 `if (req.op >= A && req.op <= B)` 转发门，要求 A/B 常量解析后为 6/11（`YGHV_MAP_OP_SECTION..YGHV_MAP_OP_ENTRY`），门体调用 `yghv_map_dispatch`；在 `yghv_map.c` 的 `yghv_map_dispatch` 内校验 `YGHV_MAP_OP_*` 6 个 case 与 `yghv_map.h:124-129` 数值双向相等；metadata 的 INJECT `forwarded_other` 记录必须与解析结果一致（行号、区间、dispatcher 名）。若未来实现方决定不把 6..11 纳入 metadata，也必须保留「门存在且区间/目标可解析」的断言，并至少在报告/README 声明 INJECT 的 metadata 9 条 ≠ dispatcher 可接受全集；不得让 R10 的「集合相等」把 6..11 误报成 `unknown external branch`（它们前缀不是 `YGHV_INJECT_OP_`，R10 只对 `YGHV_INJECT_OP_*` 集合比较；R7 的覆盖度自检需把转发门分类为允许类别）。
- R14（诊断输出）：`--check` 成功时打印每族一行 `[PASS] external ops: PROC 17/17 switch_case (dispatcher@2260); INJECT 9/9 [if_eq 2, guarded_switch_case 2, guarded_default 1] + forwarded 6..11; PT 14/14; WIN 4/4`。

### 5.4 负自测（变异）清单 — 必须逐条加入 `run_self_tests` 与/或 unittest

每条在**内存副本**上施加变异（不写盘），断言门禁给出指定错误。

| 编号 | 变异（对真实文本/元数据的内存副本） | 期望错误（关键词） |
|---|---|---|
| N1 | 在 `sources` 的 `yghv_proc.c` 文本头部追加 `#define YGHV_PROC_OP_GHOST 17`（或 header 加、dispatcher 不加，需对应来源） | `missing external branch for PROC op 17` |
| N2 | `yghv_proc.c` 的 `case YGHV_PROC_OP_TERM:` 改成 `// case YGHV_PROC_OP_TERM:` | `missing external branch for PROC op 4` |
| N3 | metadata PROC op 0 的 `verified` 改 true，同时源码把 `case YGHV_PROC_OP_SNAPSHOT:` 注释掉 | `external op verified without source proof`（或先触发 N2 的缺失） |
| N4 | `yghv_pt.c` 的 `case YGHV_PT_OP_TREE:` 改成 `case YGHV_PT_OP_MAP:`（重复值） | `duplicate external branch` 或缺失/未知 |
| N5 | `yghv_inject.c` 把 `if (req.op == YGHV_INJECT_OP_WRITE)` 改为 `if (0)` （保留体内 `return STATUS_SUCCESS` 结构可编译），或整块注释 | `missing external branch for INJECT op 1` |
| N6 | `yghv_inject.c` 把 1213 外层门改成 `if (req.op == YGHV_INJECT_OP_CTX || req.op == YGHV_INJECT_OP_HIJACK)` | `guarded default` 不成立 → `missing external branch for INJECT op 14` + `op 14 verified=true` 被拒 |
| N7 | `yghv_inject.c` 内层 switch 的 `default:`（1236）改为 `case YGHV_INJECT_OP_EARLY:`（合法写法） | 门禁应识别为 guarded switch_case 且仍 proven（正向回归，不计错误） |
| N8 | `yghv_win.c` 的 `case YGHV_WIN_OP_POST:` 体内删除 `yghv_win_post(...)` 调用只留 `break;` | `external branch has no resolved handler`（WIN op 3） |
| N9 | `yghv_win.c` 的 `yghv_win_post(req->hwnd, ...)` 改名 `yghv_win_post_typo(...)` | `external branch has no resolved handler` |
| N10 | `yghv_proc.c` 2284 的 `r.op > YGHV_PROC_OP_MAX` 改回 `r.op > YGHV_PROC_OP_NOTIFY`；或 header 把别名改成旧名 | `stale external range gate` |
| N11 | 在 `yghv_pt.c` 的 dispatch 函数内注入注释 `/* case YGHV_PT_OP_FAKE: yghv_pt_fake(); */` | 无新分支；无错误（防误报正向） |
| N12 | 在 `yghv_pt.c` 注入 `#if 0 … case YGHV_PT_OP_CR3: … #endif`（包裹真实 case） | `missing external branch for PT op 0` |
| N13 | header 把 `YGHV_WIN_OP_POST` 值改为 2（重复） | `duplicate external enum value in header: WIN` |
| N14 | metadata 任一 op 的 `branch_line` +1；`branch_kind` 改错；`handler_symbols` 少一个 | `external branch line drift` / `external branch kind drift` / `external handler drift` |
| N15 | metadata 删除 PROC op 16 或加 op 17 | 既有 `missing external op in metadata`（保持） |
| N16 | `control_device.c` 中 `yghv_ctl_op_win` 内把 `yghv_win_dispatch(...)` 调用注释掉；或主 arm `case IOCTL_YGHV_WIN:` 改调别的 wrapper | `external wrapper chain broken` |
| N17 | `yghv_inject.c` 转发门的 `YGHV_MAP_OP_ENTRY` 改成不存在的常量 / `yghv_map.h` 值漂移 | `external forwarded range drift` |
| N18 | dispatcher 内新增一种未识别的 op 引用形式（如 `if (req.op & 0x10)`） | `unclassified op reference` |

正向回归：原始工作树 + 更新后的 metadata 必须 0 错误；并跑 `python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py -v` 与既有 `test_etw/hide/apc_service_model.py --check-source` 不回归。

### 5.5 报告验收（新门禁运行后的期望输出摘要）

```
[PASS] external ops: PROC 17/17 (switch_case 17; dispatcher yghv_proc_dispatch@2260; gate@2284->TOKFIELDS=16 ok)
[PASS] external ops: INJECT 9/9 (if_eq 2; guarded_switch_case 2; guarded_default 1; dispatcher yghv_inject_dispatch@1070; forwarded 6..11 -> yghv_map_dispatch ok)
[PASS] external ops: PT 14/14 (switch_case 14; dispatcher yghv_pt_dispatch@686)
[PASS] external ops: WIN 4/4 (switch_case 4; dispatcher yghv_win_dispatch@250)
[PASS] external ops: 44/44 verified by source; wrapper chain 4/4
```

（此输出是规格中的期望形态，不是本次已运行结果；本次为 requirements，不实施代码。）

---

## 6. 缺口、边界与实施须知

### 6.1 `source_of_truth` 不完整
- 现状只声明 4 个文件；外部子 op 的「dispatch/handler」实际在 `features/yghv_{proc,inject,pt,win}.c` 及 `yghv_map.h`、以及 handler 定义所在的 `yghv_offsets.c`/`yghv_sig.c`/`yghv_obguard.c`/`yghv_nt.h`/`yghv_pmem.c`/`yghv_tlb.c`/`mem_*.c`/`yghv_guard.c`/`yghv_xpage.c`/`npt_core.c`/`protect.c` 等。模型不要求逐一声明 handler 定义文件（按 `hv/**` 全树索引即可），但 `source_of_truth` 应新增 dispatcher 源文件列表。

### 6.2 `verified=true` 的语义上限（写进 README，避免过度宣称）
- 新门禁证明的是「**可到达 + 有实现体**」，不是「实现正确」。
- 对 PROC/INJECT/WIN 的 `mutability=unverified`：保持。对 PT 的 12 个 `read-only`、2 个 `mutating`：是既有标注，门禁不验；如后续要让 mutability 也可证，需要另立任务（例如静态写集分析或人工 review 记录），不在本规格内。
- `context_detail`/`auth_detail` 中「子 op 策略未读，未证实」的表述在本次提升后仍成立（wrapper 级统一 PASSIVE/AUTH_IOCTL 未变；子 op 内部是否有 `KeAreAllApcsDisabled` 闸门等只作事实备注，不改变分类）。
- 已知事实备注（不改字段）：PT SPLIT/MERGE 体内有 `KeAreAllApcsDisabled()` PASSIVE 闸门（1150/1374）；PROC/INJECT/WIN 子 op 内也各有自己的参数/权限拒绝逻辑，这些都属于子 op 语义，不是调度级证据。

### 6.3 解析器健壮性注意点（来自真实源码的陷阱）
1. 注释/字符串里存在伪 `case`（`yghv_proc.c:2546`）、以及头文件大量注释含 `YGHV_*_OP_*` 名称（`grep` 在 `control_ioctl.h` 得 45 条命中，其中 1 条是别名，其余是注释引用）→ 必须先 `mask_c_like` 再抽取。
2. `#if 0`/恒假预处理：4 个 dispatcher 区间内当前**没有**任何 `#if/#ifdef`（实测空集），但门禁仍应沿用模型的预处理屏蔽，以防未来回归。
3. 访问形式：`r.op`（PROC/PT）、`req.op`（INJECT）、`req->op`（WIN）三种都存在；不要只匹配 `r.op`。
4. 同一函数内多个 `switch`（INJECT 1227 与 1277）与多个 `default:`（1236、1316）→ 必须按 switch 作用域分别解析，不能全函数 `default` 平铺。
5. 非分派 op 引用：PROC 2284 的范围门、2316-2323 的 6 个 `!=` 豁免、INJECT 1213 的范围门、1134 的 MAP 转发门、PT 1438/1447 的 `if` 均不是「op 分支」；靠 R7 的覆盖度自检防误算与漏算。
6. `case X: { … }` 与 `case X:` 两种写法都有；case 体以「下一个同层 case/default 标签」为界，注意花括号内的 `break`/`return` 不改变边界。
7. 别名：`YGHV_PROC_OP_MAX` 只用于范围门；不要把它当作数值宏纳入 44 集合（`parse_header` 只收数字 RHS，天然不算；但别名解析需单独做）。
8. `yghv_proc_image_name` 是 `yghv_nt.h:174` 的 `static __inline`，定义索引必须包含头文件，否则 DISGUISE 分支会被误报无 handler（它还有 `PsLookupProcessByProcessId` 等非项目函数，但 `PsLookup...` 不在 `hv/**` 定义，故是否计为 handler 取决于 R8 过滤；至少 `yghv_proc_image_name` 必须被索引到）。

### 6.4 INJECT 6..11（G1）的处理选项
- **推荐**：metadata 给 INJECT 增加 `forwarded_other` 记录并由 R13 校验，`ops` 仍保留 9 条 `YGHV_INJECT_OP_*`（不把 `YGHV_MAP_OP_*` 混进 INJECT op 列表，避免前缀/所有权混乱）；报告与 README 显式写明「INJECT dispatcher 直接接受 0..14 共 15 个 op，其中 6..11 由 yghv_map.c 承接」。
- 备选：把 6..11 以 `forwarded_other` op 记录（`op` 6..11、`enum` 为 `YGHV_MAP_OP_*`、`verified` 按 `yghv_map.c` 分支同理可证）加入 INJECT `ops`。但这会改变既有「INJECT 9 条」的计数口径（221 总记录数、family 内 op 数、README 统计均要同步），且需要修改 `_validate_external_ops` 的前缀集合定义，成本更高。除非明确要求「每个可到达 op 都有记录」，否则选推荐项。
- 无论哪种：不得让 6..11 因「不在 metadata 9 条」而被新门禁判成 `unknown external branch`，也不得假装它们不存在。

### 6.5 其它真实缺口（记录为事实，不阻断 verified 提升）
- **`control_device.c:5081-5083` 的 `STATUS_INVALID_PARAMETER` 尾部**：属于前一个 handler 的尾部，不是 PROC wrapper；不要误定位。
- **wrapper 只保证最小 in_len**：`yghv_ctl_op_win/proc/inject/pt` 只查 `in_len >= sizeof(req)`；`out_len` 下限由各 dispatcher 自己检查（WIN 258、PROC 2269、INJECT 1079、PT 694）。这不影响 op 可达性，但不属于本次 verified 语义。
- **PROC 策略豁免与子 op 语义**：TOKEN 的 pid 0/4 拒绝在体内 2474-2482，GUARD 的 `arg0==0` 拒绝在 2517-2522，ESCALATE 拒绝 pid 0（2736），TOKFIELDS 拒绝 pid 0（2842）；均为体内参数校验，不是分支缺失。
- **INJECT 早期返回的顺序语义**（1134 转发 MAP 在清零前；1148 WRITE 先 stage 再清回复；1213/1255 因其后 `return` 独立于 1277 switch）：新门禁的顺序不敏感也能正确得到 9 条分支，但**不可**将「先 `RtlZeroMemory` 再取分支」作为一般规则套到 INJECT 上；分支抽取只读标签/条件，不重排执行顺序。

---

## 7. 实施清单（给后续 implementation 任务）

1. `plans/architecture-improvement/m5/command_metadata_model.py`：
   - `Sources` 增加 4 个特征源字段（或新增并行结构），`load_sources` 读入；保持 `from_texts` 兼容旧调用（可给新字段默认空串）。
   - 新增 `parse_external_dispatchers(sources, constants) -> dict[family, ExternFacts]`（R1-R8、R13 的解析部分）与 `_validate_external_ops` 升级（R9-R12）；`validate_metadata` 将解析结果传入。
   - `run_self_tests` 增加 N1-N18 对应变异（至少覆盖每类错误各 1 条 + 正向回归）。
2. `plans/architecture-improvement/m5/command_metadata.json`：按 §5.2 更新 4 个 family 的 `dispatcher_line`/`dispatcher_source`/`forwarded_other`(INJECT)，44 条 op 的 `branch_line`/`branch_kind`/`guard_line`/`handler_symbols`/`handler_line`/`verified`/`evidence`，顶层 `source_of_truth` 增补。`mutability` 除既有值外不改（PROC/INJECT/WIN 若未来能证另行处理）。
3. `plans/architecture-improvement/m5/test_command_metadata_model.py`：新增 `test_external_ops_*` 用例（正反各若干；逐条断言错误关键词与行号）。
4. `plans/architecture-improvement/m5/README.md`：更新 external_op 说明（不再是「只到枚举层」）、`verified` 语义上限、INJECT 6..11 转发、`source_of_truth` 说明、测试计数（如报告要求同步）。
5. 如选方案 B：新增独立脚本 + `YuanGuardHV/tests/external_ops_source_check.ps1` 并接入 `run_source_checks.ps1`，同步测试计数（需要另行授权改 `YuanGuardHV/tests/**` 与 README 统计）。
6. 验证命令（实施后执行，不在本规格内）：
   - `python plans/architecture-improvement/m5/command_metadata_model.py --check --self-test`
   - `python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py -v`
   - `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1`
   - 既有 `test_etw/hide/apc_service_model.py --check-source` 不回归。
7. 禁止：修改 `YuanGuardHV/hv/**`；构建/签名/部署/加载驱动；实机/设备操作；重算镜像 hash；把外部子 op 的 verified 改成与源码解析脱钩的人工断言。

---

## 8. 逐子 op 可验证结论（最终口径）

- **完整门禁（本规格 R0-R14 全实现）**：
  - `verified=true` 可得：PROC 17（0..16）、INJECT 9（0,1,2,3,4,5,12,13,14）、PT 14（0..13）、WIN 4（0..3），共 **44**。
  - 仍必须 `verified=false`：**0**（在完整门禁实现前提下）。
  - 仍必须保持 `mutability=unverified`：PROC 17、INJECT 9、WIN 4（PT 的 read-only/mutating 为既有标注，非本门禁所证）。
  - INJECT 6..11：不在 metadata 44 条内（G1），但在报告中记为真实可达的 `YGHV_MAP_OP_*` 转发区间；其是否单列记录按 §6.4 决策。
- **最小门禁（只实现 case + `if (op == CONST)`，不做 guarded-default 推导）**：
  - `verified=true` 可得：43 个（上述 44 减 INJECT op 14）。
  - 仍必须 `verified=false`：**INJECT op 14 (`YGHV_INJECT_OP_EARLY`)**，原因：其可达性依赖 `yghv_inject.c:1213` 的外层范围门 `[YGHV_INJECT_OP_CTX, YGHV_INJECT_OP_EARLY]` 与 1227 内层 switch 的 `default:`（1236-1239）共同限定；仅看 case 标签会把它当作未知 op 的 default 拒绝路径，不能从源码级确证，故保持 false，直到实现 R5 guarded-default 规则。
- **若某子 op 对应的分支体只调用 Windows 内核 API 而在 `hv/**` 无任何项目自定义 callee**：必须保持 `verified=false`（本工作树 44 个均不触发：每个分支体至少命中 1 个 `hv/**` 定义符号，见 §4）。

## 9. 证据索引（关键行号）

| 证据 | 位置 |
|---|---|
| metadata 44 条 external_op（PROC 起于 family 定义，INJECT/PT/WIN 紧随） | `plans/architecture-improvement/m5/command_metadata.json`（grep `external_op` 命中 44 条 `kind` 记录） |
| 现有 external 校验只到枚举 + 强制 false | `plans/architecture-improvement/m5/command_metadata_model.py:840-870`, `998-999` |
| 现有 external 自测 | `plans/architecture-improvement/m5/test_command_metadata_model.py:96-106`, `312-324`；模型 `1245-1246` |
| 既有 op_table_check（粗粒度，未屏蔽注释，R2 按全文引用） | `YuanGuardHV/tests/op_table_check.ps1:20-32, 37-60, 77-93, 125-136` |
| header 数值宏与别名 | `control_ioctl.h:905-920, 952, 954, 1083-1088, 1122-1124, 1186-1190, 1226, 1251, 1253, 1265, 1297, 1344, 1383, 1408, 1453, 1480-1483` |
| 主分发 arm | `control_device.c:5619-5622, 5746-5749, 5750-5753, 5754-5757` |
| wrapper | `control_device.c:1868-1886, 5086-5105, 5117-5156, 5406-5429` |
| PROC dispatcher | `yghv_proc.c:2260-2910`（门 2284、豁免 2316-2323、switch 2331、default 2898、注释伪 case 2546） |
| INJECT dispatcher | `yghv_inject.c:1070-1326`（MAP 转发 1134-1141、WRITE 1148-1189、范围门 1213、内层 switch 1227-1240、STATS 1255-1272、末段 switch 1277-1323、default 1316） |
| MAP op 常量与 case | `yghv_map.h:124-129`；`yghv_map.c:1504, 1574, 1578, 1582, 1586, 1590, 1594` |
| PT dispatcher | `yghv_pt.c:686-1538`（switch 705、cases 706/719/763/790/825/856/927/978/985/1087/1221/1342/1408/1489、default 1535） |
| WIN dispatcher | `yghv_win.c:250-305`（`switch (req->op)` 263、cases 264/275/286/290、default 300） |

---

*本报告为 requirements 交付物，仅写入 `plans/architecture-improvement/reports/ARCH-04-M5-phase2-external-ops-design.md`；未改动任何其它文件。*

---

## 10. 回退点（实施期）

- **基线快照**：实施前记录 `command_metadata.json`、`command_metadata_model.py`、`test_command_metadata_model.py`、`m5/README.md` 的内容 SHA-256 并复制到 `plans/architecture-improvement/m5/` 之外的临时备份（不纳入版本库）；不触碰 `YuanGuardHV/hv/**`，因此运行时代码无需回退。
- **分阶段开关**：建议按 R1-R8（只读解析 + 诊断输出，不改变任何 `verified`）→ R9-R13（校验 + 提升）→ R14/README 两步落地；第一步可独立回退模型文件与测试而 metadata 不变。
- **metadata 回退**：44 条 op 的 `branch_line`/`branch_kind`/`guard_line`/`handler_symbols`/`handler_line`/`verified`/`evidence` 与 family 级 `dispatcher_line`/`dispatcher_source`/`forwarded_other` 均只做字段增补；回退 = 恢复备份 JSON 并重跑 `command_metadata_model.py --check --self-test` 与既有 `test_etw/hide/apc_service_model.py --check-source`。
- **失败判定即回退**：任一新负自测不触发、既有正测回归、或出现 `external op verified without source proof` / `unclassified op reference` 未按预期报错时，不得只改 metadata 迁就；回退到上一通过状态并先修解析器。
- **语义红线**：`verified=true` 只在源码解析判定 `proven` 时写入；若解析器对某 op 无法确证（如未实现 guarded-default 时的 INJECT op 14），**保持 `verified=false`**，不得人工改 true。

