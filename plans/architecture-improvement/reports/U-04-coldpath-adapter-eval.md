# U-04b PASSIVE / 冷路径函数指针适配器评估（只读报告）

- 任务：t2 / attempt 1（cold-dev）；写域仅本报告 + `work/u04/`；**未修改任何源码、未构建、未加载驱动**。
- 规划依据：`plans/architecture-improvement/README.md` U-04（847–852 行）：热路径全面插件化暂不做；函数指针至多用于 PASSIVE/冷路径适配器；重新评估需四项同时成立——**显式入口表、上下文标注、静态可验证目标、性能数据**。
- 结论先行：**暂不做任何冷路径适配器，保留现状（显式 switch / 直接调用 / 类型化服务函数）。** 四项门槛当前均不满足，且实测表明给现有冷路径加函数指针会让现有门禁失去可达性证明（详见 §3、§4）。

## 1. 评估口径（先定义，再判）

- **PASSIVE/冷路径候选**：只从 IOCTL/注册表/加载-卸载等 PASSIVE 入口到达、**不在 VMEXIT 可达集（island）内**的函数族；每条给出 `file:line` 与 IRQL 约束证据。
- 本文的“显式入口表”指：一张**显式命名、静态可读**的入口/路由清单（switch 的 case 表、类型化服务分发、或函数指针表）；仅有账本/计数器不算。
- 统计口径均来自本机只读实跑：`YuanGuardHV/tests/*.ps1` 原样运行，另有三个只读探针脚本（见 §6）在内存副本上模拟间接化。

## 2. 候选清单（源码事实 + IRQL 约束证据）

基线：`island_entry_check.ps1` 实测 **143 functions / 17 Sv* roots / 57 doors（baseline 42，budget 60）**；`irql_contract_check.ps1` 解析 1045 个函数、island 146、17 个 VMEXIT 根、14 个 `*_bare`；`passive_api_check.ps1` 11 个 PASSIVE-only API 调用点、island 143、PASSIVE 闭包 786。`Yghv.CScan` 口径解析 1020 个函数定义，island 143，PASSIVE 闭包 786（与门禁一致）。

| # | 候选 | 入口 / 分派现状（file:line） | IRQL / 上下文证据 | 直接调用者（探针） |
|---|---|---|---|---|
| C1 | **NPT reserve topup / retired 回收** | `npt_reserve_topup` 定义 `npt_core.c:471`；调用 `npt_reserve_reclaim_retired`（定义 `npt_core.c:435`）；释放 `npt_core.c:457`、分配 `npt_core.c:491` | 头文件契约 `npt.h:167`“PASSIVE only: single-flight…allocates only EMPTY slots”；`npt_core.c:470` 注释 PASSIVE only；IOCTL 入口注释 `control_device.c:3183`（IOCTL 到 PASSIVE） | 唯一调用点 `control_device.c:3189`（IOCTL 分发函数 `yghv_control_dispatch_ioctl` 起始 `control_device.c:3157`）；`npt_reserve_release` 另经 `main.c:5036`、`main.c:5595` 卸载/回滚 |
| C2 | **NPT retire_reclaim（主 + alt）** | `npt_retire_reclaim` 定义 `npt_core.c:1479`；alt 包装 `protect.c:342`（定义）→ `protect.c:343` 调 `&g_npt_alt`；合并后调用 `protect.c:2258`；PT 路径 `yghv_pt.c:1386` | 契约 `npt.h:151-157`“Never call from island/VMEXIT or at DISPATCH…PASSIVE_LEVEL”；`npt_core.c:1450-1452`；函数内 `MmFreeContiguousMemory` 在 `npt_core.c:1555` | `control_device.c:3196`（主）、`control_device.c:3197`（alt）、`yghv_protect_npt_try_merge_2mb`（定义 `protect.c:2245`，自身 `KeAreAllApcsDisabled` 门控 `protect.c:2251`，被 `yghv_pt_dispatch` / `yghv_unhide_page_locked` 等调用）、`yghv_pt.c:1386` |
| C3 | **NPT reserve release / init（生命周期）** | `npt_reserve_release` 定义 `npt_core.c:559`；内部 `npt_core.c:561` 调 reclaim；`npt_reserve_init` 仅加载时 | `npt.h:166`“init/release PASSIVE only (load / post-cleanup unload+rollback)”；`npt_core.c:554-558` 卸载/失败回滚、消费者停止后 | `main.c:5036`（卸载）、`main.c:5595`（入口回滚 `yghv_entry_rollback`） |
| C4 | **ETW 共享服务** | `yghv_etw_svc_exec` 定义 `yghv_etw_service.c:14`；内部 if/else 选择器 `yghv_etw_service.c:29/36/49` → `yghv_etw_query`/`yghv_etw_apply`/`yghv_etw_stats` | 服务自身不做 IRQL 门控；引擎门控 `yghv_etw.c:352`（query）、`yghv_etw.c:425`（apply）`KeAreAllApcsDisabled()`；引擎内 `ExAllocatePoolWithTag`（query） | IOCTL 适配器 `yghv_etw_adapter.c:12`（`yghv_ctl_op_etw`）在 `yghv_etw_adapter.c:29/45/64` 调用；注册表通道 `yghv_regchan.c:154/171`；IOCTL 分发 `control_device.c:3484-3485` |
| C5 | **HIDE 共享服务** | `yghv_hide_svc_exec` 定义 `yghv_hide_service.c:19`；选择器 `yghv_hide_service.c:32/42/49/58` → `yghv_hide_page`（`yghv_hide_service.c:34`）/`yghv_unhide_page`/stats/count | 引擎门控 `yghv_hide.c:747`（`yghv_hide_page`，定义 `yghv_hide.c:736`）、`yghv_hide.c:893`（`yghv_unhide_page`，定义 `yghv_hide.c:884`）`KeAreAllApcsDisabled()` 后 `ExAcquireResourceExclusiveLite`（`yghv_hide.c:897`）；服务文件头 `yghv_hide_service.c:4-11` 自述“owns no state…the IRQL gate stays in yghv_hide.c” | IOCTL 适配器 `yghv_hide_adapter.c:12`（`yghv_ctl_op_hidepage`）在 `yghv_hide_adapter.c:37/61/78/93` 调用；注册表 `yghv_regchan.c:203/218`；IOCTL 分发 `control_device.c:3488-3489` |
| C6 | **APC 共享服务** | `yghv_apc_svc_exec` 定义 `yghv_apc_service.c:19`；选择器 `yghv_apc_service.c:32/44/52` → `yghv_apc_run` / `yghv_apc_run_simple`（`yghv_apc_service.c:47`）/stats | 服务头 `yghv_apc_service.c:4-11`“does not gate IRQL…algorithm…stay in yghv_apc.c”；引擎门控 `yghv_apc.c:235`（`yghv_apc_run`，定义 `yghv_apc.c:217`）`KeAreAllApcsDisabled()`；`yghv_apc_run_simple`（定义 `yghv_apc.c:398`）直接调 `yghv_apc_run`（`yghv_apc.c:401`） | IOCTL 适配器 `yghv_apc_adapter.c:12`（`yghv_ctl_op_apc`）在 `yghv_apc_adapter.c:34/59` 调用；注册表 `yghv_regchan.c:236`；IOCTL 分发 `control_device.c:3492-3493` |
| C7 | **注册表通道 dispatch** | `yghv_rc_callback`（定义 `yghv_regchan.c:268`）→ `yghv_rc_dispatch`（定义 `yghv_regchan.c:113`，显式 `switch (req->op)` 于 `yghv_regchan.c:117`，case `151/167/188/211/226`） | 回调内显式门控 `yghv_regchan.c:379` `if (KeAreAllApcsDisabled())` 返回 `YGHV_REGCHAN_IRQL`；注释 `yghv_regchan.c:373-378` 说明 POST 可在 raised IRQL；`yghv_regchan.c:109-111` | **没有直接调用者**：经 `CmRegisterCallbackEx(yghv_rc_callback, …)`（`yghv_regchan.c:429`）注册，由内核回调；`yghv_rc_dispatch` 仅由 `yghv_rc_callback` 在 `yghv_regchan.c:390` 调用 |
| C8 | **IOCTL op 分发本身** | `yghv_control_dispatch_ioctl` 定义 `control_device.c:3157`；`switch (code)` 起始 `control_device.c:3215`；ETW/HIDE/APC 分支 `control_device.c:3484-3495`；调用前顶池/回收 `control_device.c:3189/3196/3197` | 注释 `control_device.c:3180-3188`“An IOCTL arrives at PASSIVE_LEVEL…”；`passive_api_check` 以 `yghv_control_dispatch_` 为 PASSIVE 根（`passive_api_check.ps1:69`） | 入口 `DriverEntry` 注册；`yghv_ctl_op_*` 各自被 switch 直接调用 |
| C9 | **既有函数指针先例（不是新候选）**：mem_engine ops 表 | `g_yghv_engine_api` / `g_yghv_engine_pte`（`mem_engine.c:169`、`mem_engine.c:361`），调用点 `mem_engine.c:435/444/455/463` | `pte_write` 内 `KeAreAllApcsDisabled()` 门控 `mem_engine.c:264` | 表成员 `api_read/api_write/pte_read/pte_write` 在 CScan 口径 **inIsland=False、inPassive=False**（函数指针调用不被闭包跟踪）；调用者 `yghv_mem_read`/`yghv_mem_write` 在 PASSIVE 闭包（经 `yghv_ctl_op_mem_write` 等） |
| C10 | **既有运行期解析指针（反例）**：ETW `ZwTraceControl` | `YGHV_ETW_CONTROL_FN g_etw_control`（`yghv_etw.c:235-238`）；解析 `MmGetSystemRoutineAddress`（`yghv_etw.c:265`）→ 赋值（`yghv_etw.c:272`）；调用 `yghv_etw.c:363` | 调用点前有 `KeAreAllApcsDisabled()` 门控（`yghv_etw.c:352` 在 query；apply 在 `425`） | 非 `g_xxx.member(` 形态：`irql_contract_check` 的指针表与间接调用解析均不可见（见 §3 门槛 3） |

补充（边界说明）：
- `island_entry_check` 的 17 个 `Sv*` 根包含 `SvDriverUnload`、`SvDevirtualizeProcessor`、`SvPowerCallbackRoutine` 等非退出热路径根，这是门禁既有口径；本报告不改口径。
- C1–C3 的“islandReachFromIt”仅指共享叶原语（`yghv_res_head*`、`yghv_reg_ctl/seq/state`、`npt_reserve_give_back`）也被 island 直接调用；C1–C3 自身 `inIsland=False`。
- C4–C6 的 `*_svc_exec` 不在 island；`yghv_hide_svc_exec` 经 `yghv_hide_page`/`yghv_unhide_page` 间接可达 26 个 island 成员（这些成员是共享的 NPT/guard 叶原语，另有直接入口）。
- C7 的 `yghv_rc_callback`/`yghv_rc_dispatch` 在 CScan 的 PASSIVE 闭包中为 **False**：根正则只认直接调用，系统回调注册（函数地址取用）不构成调用边。

## 3. 四项门槛逐条判定

判定表（✅=成立，⚠=部分/有缺口，❌=不成立；“现状”=不改源码时的门禁能力，“若间接化”=把该族调用改为经函数指针后的实测/源码事实）。

| 门槛 | C1 NPT topup | C2 NPT retire_reclaim | C3 NPT release/init | C4 ETW svc | C5 HIDE svc | C6 APC svc | C7 regchan dispatch |
|---|---|---|---|---|---|---|---|
| **① 显式入口表**（可静态读的命名路由） | ⚠ 直接调用 + `g_res_desc` 账本行 `main.c:5449`；无入口表 | ⚠ 直接调用；`g_res_desc` 行 `main.c:5451`；无入口表 | ⚠ 两个显式调用点（`main.c:5036/5595`）；无表 | ✅ `yghv_etw_svc_exec` 的 if/else 选择器（`yghv_etw_service.c:29/36/49`）；上层 IOCTL switch `control_device.c:3484` 与 regchan switch `yghv_regchan.c:151/167` | ✅ `yghv_hide_svc_exec` 选择器（`yghv_hide_service.c:32/42/49/58`）；IOCTL switch `control_device.c:3488`；regchan `yghv_regchan.c:188/211` | ✅ `yghv_apc_svc_exec` 选择器（`yghv_apc_service.c:32/44/52`）；IOCTL switch `control_device.c:3492`；regchan `yghv_regchan.c:226` | ✅ `yghv_rc_dispatch` 显式 `switch`（`yghv_regchan.c:117`）；但入口本身是内核回调（`yghv_regchan.c:429`），不在任何显式表内 |
| **② 上下文（GIF/IRQL/栈）已标注或可被门禁验证** | ✅ 契约注释 `npt.h:167`、`npt_core.c:470`；调用点注释 `control_device.c:3183`；`passive_api_check` 判 PASSIVE 可达；但无机器可读标注（仅 `_IRQL_requires_min_` 用于 `yghv_hv.cpp:427` 等 8 处，NPT 未用） | ✅ 契约 `npt.h:151-157`、`npt_core.c:1450-1452`；调用点自身 `KeAreAllApcsDisabled`（`protect.c:2251`、`yghv_pt.c:1374`）；`npt_gen_reclaim_check` 常驻校验 `PASSIVE-only` 文字与签名 | ✅ `npt.h:166`；卸载/回滚点；`npt_gen_reclaim_check` 校验台账行 | ⚠ 服务自述不 gate（`yghv_etw_service.c:4-11`）；引擎 gate `yghv_etw.c:352/425` 仅注释 + 运行期分支；`etw_service_source_check` 只验投影/不验 IRQL | ⚠ 服务自述不 gate（`yghv_hide_service.c:4-11`）；引擎 gate `yghv_hide.c:747/893`；`hide_service_source_check` 只验 lock-IRQL 文本/结构 | ⚠ 服务自述不 gate（`yghv_apc_service.c:4-11`）；引擎 gate `yghv_apc.c:235`；`context_mode_check` 全文验证 2 个 `Ps*ContextThread` 调用均传 `KernelMode`（非可达性） | ✅ 显式门控 `yghv_regchan.c:379`；但**门禁看不到**：`yghv_rc_callback` 不在 PASSIVE 闭包，回调注册是取函数地址 |
| **③ 改成间接调用后，静态可达集 / 禁止 API 门禁仍可验证** | ❌ `npt_reserve_topup` 间接化：PASSIVE 闭包 786→785（自身掉出，`indirection_sim.txt`）；`passive_api_check` 会报“reachable from no PASSIVE root”；`island_alloc/island_write` 不解析指针 | ❌ `npt_retire_reclaim` 间接化：PASSIVE 闭包 786→785；`npt_gen_reclaim_check` 只按函数名/签名/文字检查，不能证明间接调用目标就是被检函数 | ❌ `npt_reserve_release` 间接化：PASSIVE 闭包 786→785 | ❌ `yghv_etw_svc_exec` 间接化：PASSIVE 闭包 786→**778**（丢 8 个函数：`yghv_etw_*` 全部）；`irql_contract_check` 间接规则不覆盖非 `g_` 命名/表形态 | ❌ `yghv_hide_svc_exec` 间接化：PASSIVE 闭包 786→**775**（丢 11 个，含 `yghv_hide_page`/`yghv_unhide_page`/`yghv_xpage_va_section_backed` 等）；若表成员被改到无直接调用，island 侧同样失去追踪 | ❌ `yghv_apc_svc_exec` 间接化：PASSIVE 闭包 786→**780**（丢 6 个：`yghv_apc_collect/is_self/run/run_simple/stats` + svc）；`context_mode_check` 仅全文扫描、与可达性无关 | ❌ 已是回调形态：`yghv_rc_callback`/`yghv_rc_dispatch` 对 `passive_api_check` 的 PASSIVE 闭包不可见（探针 inPassive=False）；`irql_contract_check` 的间接规则只查 island 内 `g_w+ ->/\. member(`，对此类注册回调无规则 |
| **④ 性能数据**（该路径实测开销/收益） | ❌ 无 | ❌ 无 | ❌ 无 | ❌ 无 | ❌ 无 | ❌ 无 | ❌ 无 |
| **四项是否全成立** | **否**（缺 ④，①⚠，③❌） | **否** | **否** | **否**（缺 ④，③❌，②⚠） | **否** | **否** | **否** |

### 3.1 门槛 ③ 的源码事实与实测（核心依据）

门禁实现方式（读源码）：
- `island_entry_check.ps1:26-27` 自述“WHAT IT CANNOT SEE: a call through a function pointer”；`:36-62` 按正则抽函数体并沿 `\b(\w+)\s*\(` 建直接调用图；`:33-34` 入口预算是 60/基线 42。
- `irql_contract_check.ps1:28-45` 用直接调用闭包定义 island；`:226-252` 的间接规则只对 **island 函数内** `g_\w+ ->/\. member(` 形态解析指针表（`:382` 正则），并对 `KeAreAllApcsDisabled()` 门控判 FAIL（`:432-438`）；`:443-449` 只 `Write-Host [FAIL]` 并拼 `$badMsg`，**不 throw、不 exit 1**（`:460-461` 仅对 positional 表 throw；实测合成用例 C 打印 `[irql] FAIL: Direct (island) calls g_eng.read()…` 而 `exit=0` 且末行 `[PASS]`）。
- `island_alloc_check.ps1:36-41` 自述不解析函数指针；`:43-56` 是 12 个分配 API 白名单；`:272-273` 要求 island ≥60、全树分配点 ≥3。`island_write_check.ps1:31-35` 同样自述对函数指针不可见；`:37-46` 为 8 个写 API 白名单。
- `passive_api_check.ps1:40-43` 自述“A call made through a function pointer…is invisible”；`:45-50` 四个 PASSIVE-only API 白名单；`:69` PASSIVE 根为 `DriverEntry|DriverUnload|SvDriverUnload|yghv_control_dispatch_*|yghv_ctl_op_*`；`:79-85` 对 island 命中与“无 PASSIVE 根可达”双向报错。
- `npt_gen_reclaim_check.ps1:33-51` 四组静态契约：`npt.h` 声明 + 文字、`npt_core.c` 中 `npt_retire_reclaim` 的判定链（采样→复检→原子回滚，不得提前释放）、`main.c` 台账行、离线模型存在性；`:60-61` 明确“anchors are tokens, signatures or sentences”。
- `layer_dep_check.ps1` 只验证目录层 include 方向（`common/` 为叶、`control/` 可跨层）；`op_table_check.ps1:62-93` 验证 op 编号/引用/case 标签，不涉及分派形态；`context_mode_check.ps1:67-91` 全文匹配 `Ps(Get|Set)ContextThread` 第三参数，与可达性无关。

实测一：真实树门禁（只读，全部 exit 0）：
- `island_entry_check`：143 functions / 17 roots / 57 doors（baseline 42，budget 60）。
- `irql_contract_check`：解析 1045 函数；island 146 / 17 roots / 14 `*_bare`；指针表 2（`g_yghv_engine_pte -> pte_read, pte_write`、`g_yghv_engine_api -> api_read, api_write`，均为 named initialiser）；**indirect call sites resolved: 0**；`indirect calls on island paths: none (checked, not assumed)`。
- `island_alloc_check`：island 内 0/90 个分配点（`island_alloc_check.ps1` PASS）。`island_write_check`：检查 195 个写 API 调用点，island 内 0。`passive_api_check`：11 个调用点，0 个 island 可达，全部 PASSIVE 可达（island 143，PASSIVE 786）。
- 服务/结构门禁：`etw_service_source_check`（21 个负向自测）、`hide_service_source_check`（57 个）、`apc_service_source_check`、`capability_registry_check`、`op_table_check`（89 op define / 11 families / 86 distinct case）、`npt_gen_reclaim_check`（4 组静态契约）、`layer_dep_check`（303 include）、`context_mode_check`（2 个 context 调用均 `KernelMode`）均 PASS。

实测二：合成用例（把 `YuanGuardHV/tests/` 下 5 个门禁原样复制到 `work/u04/synth/<case>/tests/`，对合成 `hv/` 树运行；门禁脚本未改一字）：

| 合成用例 | 岛内调用形态 | irql_contract | island_write | island_alloc | passive_api | island_entry |
|---|---|---|---|---|---|---|
| A 对照 | 岛内只调纯 helper | PASS (0) | PASS (0) | PASS (0) | PASS (0) | PASS (0) |
| B 运行期指针 | 岛内 → `g_cold_fn()`（经 `MmGetSystemRoutineAddress` 同类运行期赋值）→ `cold_real` 内 `MmFreeContiguousMemory`+`PsSuspendProcess`+`ExAllocatePoolWithTag` | PASS (0) | PASS (0) | PASS (0) | FAIL (1，仅因 `cold_real` 无 PASSIVE 根) | PASS (0) |
| B2 同上但 `cold_real` 也由 `DriverEntry` 直接调用 | 同 B，岛内仍只经 `g_cold_fn()` | **PASS (0)** | **PASS (0)** | **PASS (0)** | **PASS (0)** | **PASS (0)** |
| C 命名表 `g_eng.read()` | 岛内 → `g_eng.read()` → `eng_read`（`KeAreAllApcsDisabled` 门控 + `MmAllocateContiguousMemory`） | 打印 `[irql] FAIL: Direct (island) calls g_eng.read(), which dispatches to eng_read (PASSIVE-gated)` 但 **exit=0、末行 PASS** | PASS (0) | PASS (0) | PASS (0) | PASS (0) |
| D 参数指针 `t->read()` | 岛内 → `t->read()` → `eng_read`（同上） | PASS（`indirect call sites resolved: 0`，`pointer tables: 1` 但无 `g_` 调用点） | PASS (0) | PASS (0) | PASS (0) | PASS (0) |

读法：B2 证明**经运行期解析的函数指针从 island 调到释放/阻塞/分配 API 时，现有五个门禁全部 PASS**；C 证明命名表只被 `irql_contract` 看到一部分，且该规则命中也不改变退出码；D 证明经参数传递的指针表完全不可见。B 的 passive_api FAIL 只反映 `cold_real` 在合成树里没有 PASSIVE 根可达（`cold_ptr_init` 里的 `g_cold_fn = cold_real` 是赋值不是调用，且 `passive.c` 的默认 `DriverEntry` 遮蔽了 `cold_ptr.c` 的同名定义），不是岛内方向保护生效；B2 让 `cold_real` 同时被 `DriverEntry` 直接调用后，5 个门禁全绿。

实测三：真实树“若改间接”闭包损失（`indirection_sim_probe.ps1`，内存替换调用点，保留定义名）：

| 被间接化的目标 | 重定向调用点数 | island 143→ | PASSIVE 786→ | 丢失的 PASSIVE 节点（摘要） |
|---|---|---|---|---|
| `npt_reserve_topup` | 1 | 143 | 785 | 自身 |
| `npt_reserve_reclaim_retired` | 3 | 143 | 785 | 自身 |
| `npt_reserve_release` | 2 | 143 | 785 | 自身 |
| `npt_retire_reclaim` | 6 | 143 | 785 | 自身 |
| `yghv_protect_retire_reclaim` | 2 | 143 | 785 | 自身 |
| `yghv_etw_svc_exec` | 5 | 143 | **778** | `yghv_etw_svc_exec`、`yghv_etw_query`、`yghv_etw_apply`、`yghv_etw_init`、`yghv_etw_stats`、`yghv_etw_last_status`、`yghv_etw_fill_props`、`yghv_etw_update` |
| `yghv_hide_svc_exec` | 6 | 143 | **775** | `yghv_hide_svc_exec`、`yghv_hide_page`、`yghv_hide_page_locked`、`yghv_unhide_page`、`yghv_hide_count`、`yghv_hide_zero_page`、`yghv_hide_zero_page_get`、`yghv_hide_free_slot`、`yghv_hide_last_risk`、`yghv_protect_npt_split_4k_alt`、`yghv_xpage_va_section_backed` |
| `yghv_apc_svc_exec` | 3 | 143 | **780** | `yghv_apc_svc_exec`、`yghv_apc_run`、`yghv_apc_run_simple`、`yghv_apc_collect`、`yghv_apc_is_self`、`yghv_apc_stats` |
| `yghv_ctl_op_*` 全部（假设改 IOCTL 函数指针表） | 106 | 143 | 786 | 0（但根名仍匹配 `yghv_ctl_op_`；若换名/内联则根集失配，闭包会缩到 389 或更小） |

注意：模拟只改调用点、不改根名，所以 `yghv_ctl_op_*` 全间接化后 PASSIVE 闭包数字不变——这本身说明门禁的 PASSIVE 根靠**名字正则**而非真实分派；一旦函数指针表把 handler 变成匿名表项，`passive_api_check` 的 `^(…|yghv_ctl_op_)` 根集就不再覆盖它们。真实风险已在历史记录中发生过：`plans/architecture-improvement/README.md:439` 记载 t22 首版用文件内宏间接调用 4 个 `*_impl`，`island_entry_check.ps1` 正则数不到直接调用而少报 doors（53 对展开 57），被定为 High 门禁完整性缺陷，t27 回退为直接调用；`:817` 也明确“不把函数指针插件重写 VMEXIT 热路径”。

### 3.2 门槛 ④ 性能数据

- 全仓未找到任何冷路径（NPT topup/reclaim、ETW/hide/APC 服务、regchan dispatch）的适配器开销/收益实测；U-04 规划本身把性能数据列为重评前提（`README.md:852`）。
- 现有可复用测量设施：VMEXIT 内 TSC 计数器 `handler_cost`（`control_mem.c:1022`，读/复位 `yghv_hv_handler_tsc_read/reset`，见 `control_mem.c:1037-1038/1055-1062`）；架构计划记录的热路径基线为固定 CPUID stub 负载每轮 200,000 次、5 轮/镜像的中位 `avg_ticks`（ARCH-02c 遥测改动 1195.694→1108.261，属热路径遥测而非冷路径适配器）。该设施只覆盖 VMEXIT 内耗时，不覆盖 IOCTL 顶池/回收、ETW/hide/APC 冷路径的端到端开销。

## 4. 结论

**建议：现在就做某冷路径的适配器——不做；保留现状。** 对 C1–C8 均不引入函数指针表/注册机制，也不把现有 `yghv_etw_svc_exec`/`yghv_hide_svc_exec`/`yghv_apc_svc_exec` 改成表驱动；`SvHandleVmExit` 保持 `switch (VpData->GuestVmcb.ControlArea.ExitCode)`（`yghv_hv.cpp:5041`）不动。

理由与证据：
1. **四门槛无一候选全过**：① 只有 C4–C7 已有显式 switch/选择器；② 多数上下文靠注释与引擎内运行期 `KeAreAllApcsDisabled()` 分支，非机器可读标注，C7 的门禁甚至看不到入口；③ 间接化实测让 PASSIVE 闭包缩水（C4 −8、C5 −11、C6 −6、C1–C3 自身掉出），`irql_contract_check` 对命名表命中仍 exit 0、对运行期解析/参数表完全无感（合成 B2 全绿、C/D 失守）；④ 零性能数据。
2. **收益不成立**：现有服务已是“薄、无状态、可读”的直接函数（`yghv_etw_service.c:4-8`、`yghv_hide_service.c:4-11`、`yghv_apc_service.c:4-12`），IOCTL 与注册表两条通道已共用同一 `*_svc_exec`；再改成函数指针只增加间接层与门禁盲区，不减少重复。
3. **风险不对称**：历史上同类“让调用对门禁不可见”的改动（宏间接）已被判 High 并回退（`README.md:439`）；本报告合成用例 B2/C/D 表明函数指针版本会让 `MmFreeContiguousMemory`/`MmAllocateContiguousMemory`/`PsSuspendProcess` 级调用落在五个门禁的盲区里。
4. **`irql_contract_check` 现有间接规则本身有可观测缺口**：`:443-449` 命中不 throw/不 exit 1（合成 C 实测 exit=0 且末行 PASS），且规则只覆盖 island 函数内 `g_\w+ ->/\. member(`；这属于门禁健壮性问题，建议另立任务修（不在本只读任务写域内）。

## 5. 重新评估的触发条件与可执行度量方法

### 5.1 触发条件（全部满足才启动重评；任一不满足维持现状）

- **T1 维护痛点可量化**：同一冷路径家族出现 ≥3 个调用点需要相同的选择/前置逻辑，或新增一个 op 需要同步修改 ≥3 处手写位置且近 3 次变更中有 ≥1 次漏改/不一致（以 git 记录与门禁失败记录为证）；或新增同类冷路径 op ≥2 个/月持续 2 个月。
- **T2 显式入口表就位**：候选路径已有一张命名、静态可读的入口表（或已有显式 switch + 类型化请求/响应结构体），表中每项给出稳定的符号名与请求/响应类型，不依赖匿名宏/运行期拼接。
- **T3 上下文可机器验证**：为该表每个入口提供机器可读上下文标注（IRQL 上限、GIF 期望、是否可阻塞/分配、栈假设），并已有/同步落地门禁能对“表项 → 目标函数体（含间接目标）”验证禁止 API 与 IRQL 门控；验证方式见 5.2。
- **T4 基线性能数据在手**：目标冷路径在当前直接调用形态下有可复现的基线（延迟、每 op 开销、TSC/指令数、分配计数），且预计收益或风险降低可量化（例如单次 IOCTL 入口 topup 的额外开销、注册表回调路径的响应时延）。

### 5.2 可执行的度量方法（复评时按此采集）

1. **静态可达性对照**：保留一份直接调用基线；对候选做“仅改目标族为间接”的补丁后，重跑 `island_entry_check.ps1`、`irql_contract_check.ps1`、`island_alloc_check.ps1`、`island_write_check.ps1`、`passive_api_check.ps1`、`layer_dep_check.ps1`、`npt_gen_reclaim_check.ps1`，要求闭包差集为空或逐项有解释；另用合成负向用例（类似 `work/u04/synth_gate_probe.ps1` 的 B2/C/D）证明间接目标中的禁止 API 能被门禁抓到。
2. **门禁健壮性前置修复**：`irql_contract_check.ps1:443-449` 的 `$badIndirect` 分支需改为非零退出；间接规则需扩展为“可解析指针表/运行期赋值/参数表”三类并覆盖 PASSIVE 根闭包。这两项完成前，任何间接化改动都不具备可验证性。
3. **性能基线**：用现有 `handler_cost`（`control_mem.c:1022`）记录 VMEXIT 内 `avg_ticks` 作回归护栏；对冷路径本身在 IOCTL/注册表通道加前后对照采样（同一操作码、同负载、多轮取中位；记录总耗时、调用次数、每次调用周期数、分配/回收计数、`busy_skips`/`deferred` 等计数器），至少覆盖：`npt_reserve_topup`（每 IOCTL 入口一次的固定扫描）、`npt_retire_reclaim`（256+256 槽扫描）、ETW/hide/APC 各 op 的端到端时延。采样工具与原始数据随报告归档到 `work/u04/`。
4. **正确性回归**：任何间接化候选须附等价性证据（ABI/回复长度/错误码/计数器不变）与独立复审；按规划结论，热路径（`SvHandleVmExit` 及其可达集）始终不插件化，本评估不构成对热路径的改动许可。

## 6. 复现命令与产物

- 门禁（只读）：`pwsh -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/<gate>.ps1`；本次 14 个门禁输出存于 `work/u04/gate_outputs/`（`island_entry_check.txt`、`irql_contract_check.txt`、`passive_api_check.txt`、`island_alloc_check.txt`、`island_write_check.txt`、`layer_dep_check.txt`、`npt_gen_reclaim_check.txt`、`etw_service_source_check.txt`、`hide_service_source_check.txt`、`apc_service_source_check.txt`、`context_mode_check.txt`、`capability_registry_check.txt`、`op_table_check.txt`、`source_citation_check.txt`），全部 exit 0。
- `pwsh -NoProfile -ExecutionPolicy Bypass -File work/u04/island_closure_probe.ps1` → `work/u04/gate_outputs/closure_probe.txt`（CScan 闭包 + 候选 inIsland/inPassive + 函数体 API 命中 + 57 doors）。
- `pwsh -NoProfile -ExecutionPolicy Bypass -File work/u04/indirection_sim_probe.ps1` → `work/u04/gate_outputs/indirection_sim.txt`（真实树内存模拟间接化后的闭包差集）。
- `pwsh -NoProfile -ExecutionPolicy Bypass -File work/u04/synth_gate_probe.ps1` → `work/u04/gate_outputs/synth_gate_probe.txt`（5 个未改动门禁对 A/B/B2/C/D 合成树运行；合成树位于 `work/u04/synth/`）。
- 本报告正文中的 `file:line` 引用已用仓库内唯一 basename 定位（源码树内同名文件仅存在于历史 `work/m5arch04/` 快照，不属于门禁扫描的 `docs/`）。

## 7. 局限（如实）

- 静态正则门禁的闭包是文本近似：宏、条件编译、原型重载、函数指针、跨文件重复定义均可能影响结果；本文用它说明“门禁能看到什么”，不把它当作安全性充分证据。
- 合成用例只验证门禁行为，不代表驱动可编译/可运行；B/B2 的 `NTSTATUS` 等类型在合成树中仅作占位。
- `indirection_sim_probe.ps1` 只替换真实源码副本中的调用点，保留定义名；它不模拟编译期优化/内联，也不模拟运行时真实指针赋值目标。
- 本任务未执行构建、未加载/卸载驱动、未改任何源码或门禁。