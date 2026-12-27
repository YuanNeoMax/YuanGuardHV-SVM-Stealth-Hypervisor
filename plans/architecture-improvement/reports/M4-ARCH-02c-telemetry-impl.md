# M4 ARCH-02c 实现记录：每 VCPU 遥测计数槽 + PASSIVE 聚合（t50 / fi-impl）

- 日期：2026-12-20（本地）；任务 t50（attempt 2，attempt_id 0ba80a58-d529-48d3-9e4f-707ea2ea0c8a）。
- 依据：`reports/M4-ARCH-02c-telemetry-design.md`（297 行）；基线 ARCH-02b 已部署件 `34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`/335,232、`yghv_hv.cpp` 9461 行 `9AB1A151…`。未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`/docs/检查器/build.bat。

## 1. 改动（仅 `YuanGuardHV/hv/arch/yghv_hv.cpp`，9461→9514 行，SHA-256 `9ED09BA4E966FBD0487DB87445B9FC1ACCF70CEEA175A11B9D038DB9B0EC10F0`）

### 1.1 每 VCPU 遥测槽（`:1107-1183`）

- 常量：`YGHV_HV_TELE_SLOTS 64u`、`YGHV_HV_TELE_MASK 63u`、`YGHV_HV_TELE_CODES 78u`（`0x40..0x8D` 不变）、`YGHV_HV_TELE_PAD 48u`。
- `typedef struct DECLSPEC_ALIGN(64) _YGHV_HV_TELE_SLOT { volatile LONG64 exits; volatile LONG64 byCode[78]; volatile LONG64 vmmcalls; volatile LONG64 handlerTscTotal; volatile LONG64 handlerTscCount; UINT8 pad[48]; } YGHV_HV_TELE_SLOT;`；`static_assert` 固定 `sizeof==704`、64B 对齐、`byCode` 8B 对齐；`DECLSPEC_ALIGN(64) static YGHV_HV_TELE_SLOT g_yghv_hvTele[64];`（BSS 45,056 字节）。
- `HvTeleSlot(VpData) = (UINT32)(((UINT64)(UINT_PTR)VpData >> 12) & 63)`：纯指针位运算、`static __forceinline`、无调用/分支/写；**不调用 KeGetCurrentProcessorNumber**。VpData 由 `SvAllocatePageAlingedPhysicalMemory` 4KB 对齐（设计核对）；不同 VpData 同槽即合并计数（槽内仍用 64-bit 原子自增），64 槽永久参与求和（保留“自加载起累计”语义，不按存活 VPD 过滤）。
- `HvExitCountSlot(slot, code)`：保持 `0x40..0x8D` 窗口判断；槽内 `InterlockedIncrement64(&g_yghv_hvTele[slot].byCode[code-0x40])`。原 `HvExitCount`/旧 `g_yghv_hvExitByCode` 删除。
- 旧 `g_yghv_hvVmmcalls`、`g_yghv_hvExits`、`g_yghv_hvHandlerTscTotal/Count` 全局定义全部删除（注释说明移入槽；树内无外部生产者/读者，仅 control_ioctl.h 注释提及旧名，未改注释/IOCTL）。

### 1.2 热路径写入替换（顺序/条件不变）

- `SvHandleVmExit` 局部新增 `UINT32 teleSlot = HvTeleSlot(VpData);`（`:4690`，VpData 是既有入参，不落 VPD/VMCB）。
- 总 exit 计数 `:4700`：`InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits)`（仍为进入 handler 的首个计数动作、任何分支前）。
- per-code `:4738`：`HvExitCountSlot(teleSlot, VpData->GuestVmcb.ControlArea.ExitCode)`；`HvStormWatch` 等后续调用未改。
- VMEXIT_VMMCALL `:5913`：`InterlockedIncrement64(&g_yghv_hvTele[teleSlot].vmmcalls)`；RIP/NRip/VmrunShouldExit/ExitVm 顺序未改。
- Exit: handler TSC `:6486-6487`：有效样本条件（`s521_tsc0!=0 && d!=0 && d<100000000`）内 `InterlockedExchangeAdd64(&g_yghv_hvTele[teleSlot].handlerTscTotal,(LONG64)d)` 与 `InterlockedIncrement64(&g_yghv_hvTele[teleSlot].handlerTscCount)`；`s521_tsc0`/条件/位置未改。

### 1.3 PASSIVE 读侧聚合（签名与返回值语义不变）

- `HvTeleLoad64(p)`（`:1156`）：`return (UINT64)(*p);` 普通 8B 对齐 volatile 64-bit load（x64 单次原子 load，无 lock）。
- `HvTeleSumExits`（`:1160`）/`HvTeleSumCode(idx)`（`:1166`）/`HvTeleSumVmmcalls`（`:1172`）：固定 64 槽求和。
- `yghv_hv_exit_codes_observed`（`:1947`）：对 78 个 code 各自跨 64 槽求和，非零才计 1（返回观察到的不同 code 数）。
- `yghv_hv_exit_count_of(code)`（`:1181` 附近）：范围外返回 -1；范围内返回 `HvTeleSumCode` 的 `LONG64` 和。
- `yghv_hv_handler_tsc_read`（`:2521`）：逐槽累加 total/count 后写 `*total/*count`（保持原非空指针解引用契约）；`yghv_hv_handler_tsc_reset`（`:2534`）：逐槽 `InterlockedExchange64` 清零 total/count（同旧“非停止世界”语义，活动 exit 仍可并发累加）。
- `yghv_hv_exits_count`（`:2871`）→ `(LONG64)HvTeleSumExits()`；`yghv_hv_vmmcalls_count`（`:2876`）→ `(LONG64)HvTeleSumVmmcalls()`。所有 extern "C" 签名不变。
- `main.c` 卸载快照与 `control_device.c` IOCTL（0x82A exitmask out[2]/out[3]/out[5]、0x834 EXIT_CODES、0x835 HANDLER_COST）均通过上述既有函数读取，无需改动即得到 64 槽聚合；IOCTL 线格式/客户端输出不变。**未改 main.c/control_device.c/control_ioctl.h/tools。**
- `static_assert(YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD)` 在 `#define SVM206_MAX_VPD 64` 后（`:1486`），SVM206_MAX_VPD 数值未改。

### 1.4 读取一致性与允许的滞后（设计取舍）

- 每槽字段为单一单调递增 64 位字，writer 使用带 lock 的 64-bit RMW；reader 用普通对齐 64-bit load（无撕裂，但跨 64 槽**非原子瞬时快照**）。读取循环期间仍在运行的 exit 可能已被部分槽计入而未被另一些计入：聚合值允许瞬时略滞后/非一致，下一轮补齐；单线程连续调用单调不减（每槽字段单调），偏差上限约读取循环期间的并发 exit 数。系统不提供多字事务语义（与旧多全局独立读同类）。
- handler TSC 的 total 与 count 分槽读取可能跨越样本窗口（旧两个全局分离读也有同类问题）；reset 逐槽清零不是停止世界快照。

### 1.5 明确未改动项

- 未动 `yghv_hv_x64.asm`、`yghv_hv.hpp`、VPD/VMCB/GUEST_REGISTERS 布局与任何 `static_assert` 偏移、`SvHandleVmExit` 签名/退出顺序/返回语义、`exit_rip_contract` 行为。
- 未纳入 v1 的热点保持原样：`yghv_sentry.c` exit-latency（`KeGetCurrentProcessorNumber`、`g_exit_*` 全局原子）、TSC 策略共享原子（`g_TscOffset/Mode/InterceptArmed`）、CPUID 策略、NPF/VR/DENY/#DB 环索引、`g_inVmrunCount` ASM lock inc/dec、`HvStormWatch` 槽/全局触发计数、Policy/INT3/DR 条件计数。**不能声称已消除所有 VMEXIT 争用。**

## 2. 备份与回退

- 备份 `work/m4-arch02c/backup/`：`yghv_hv.cpp.bak` SHA-256 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`（9461 行，ARCH-02b 基线）；`yghv_pa.34038BB4.backup.sys` `34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`（335,232 字节，上一版 bin 副本）。
- 回退：恢复 `yghv_hv.cpp.bak` 即回到 ARCH-02b 基线 `34038BB4…`/335,232；`work/m4-arch02c/` 证据可保留。未覆盖任何历史备份。

## 3. 离线模型

- 新增 `plans/architecture-improvement/m4/telemetry_model.py`（SHA-256 `50C6B2704D163A8FA26689FDE5B202848E58070AC2308E6BDE45AA8074F11A18`），运行 `python m4/telemetry_model.py --source hv/arch/yghv_hv.cpp`：输出 `work/m4-arch02c/telemetry_model_output.txt`（SHA-256 `EEDBF040F4C4402EF5C049279175BEE53E81F8A0B65B36347A010F012B7E4037`）：**`ARCH02C_TELEMETRY pass=30 fail=0`**，EXIT0。
  - 覆盖：布局（stride 704 = 8 + 78*8 + 8+8+8+48、64 槽、45,056B 总大小）；`slot=(vp>>12)&63` 范围与 64 个低页位各落一槽；碰撞（差 64 页同槽）合并计数；单 VPD 的 exits/byCode/vmmcalls/handlerTscTotal+Count/observed/tsc reset；越界 code（0/0x3F/0x8E/0x100/0x400）不计入 byCode 但仍计 exits；6 线程并发多 VPD（含碰撞）精确计数校验 exits 9000、vmmcalls、逐 code、TSC total/count；64 槽均被使用；读线程快照单调不减且 ≤ 最终值；8 个同槽 VPD 汇总正确；observed 计不同 code 数非事件数；源码审计断言无旧遥测全局定义、热写为 `g_yghv_hvTele[teleSlot]`、HvTeleSlot 内无 KeGetCurrentProcessorNumber、读使用 HvTeleLoad64。
- 其它模型回归（`work/m4-arch02c/m-*.txt`）全 EXIT0：`cr_decode_model_v2`（ARCH02B_CR_DECODE_V2 pass=208 fail=0）、旧 `m2/cr_decode_model` pass=10 fail=0、`island_range` pass=11 fail=0、`context_cache`/`retire`/`registry`/`reserve` 均 `RESULT: ALL CHECKS PASSED`。

## 4. 静态门禁与干净构建

- 静态门禁（`work/m4-arch02c/final-*.ps1.log`）全 exit0：`island_alloc_check` PASS（0/88，140 island funcs）；`island_write_check` PASS（195，140 funcs）；`irql_contract_check` PASS；`passive_api_check` PASS（140 island/778 PASSIVE）；`island_entry_check` PASS（140 funcs，**57 doors**，baseline42，budget60 — door 数不变，无新入口）；`eol_check` PASS；`exit_rip_contract` PASS；`source_citation_check` PASS（122 citations/121 resolved/1 [HIST]/27 fenced）；`docs_check` PASS（独立运行仅 SKIP counts；构建内两次 pass 带 counts）。
  - 说明：island 可达函数数 139→140（新增的 `HvTeleSlot`/`HvExitCountSlot`/`HvTeleLoad64` 等 static __forceinline 之一因被岛内调用进入图），但 doors 仍 57、未改变预算；无新 extern root。
- 默认干净构建（清空 `YGHV*`，后台作业 `pwsh-468afda010cf473e`，`logs/run_build729.ps1`）：**`BUILD_ID=20261220_134931`**（开始 13:49:31），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- 新镜像 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`**，**335,744 字节**（较 ARCH-02b 基线 335,232 +512 字节；测试签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`）；map `0D676FA1997FF8068F40D03E7356761758BCD8DF1982456A06F2FEAD06C28EE1`（254,981 字节）；manifest 副本 `work/m4-arch02c/artifact_manifest_final.json`；build log 副本 `work/m4-arch02c/build_729_final.log`（SHA-256 `E06B0D02158FD58D9FEC9D1073879B7D26A693789F554F0E0628EE6A733D1684`）。
- **部署镜像未触碰**：`C:/yghv_pa.sys` 仍 `34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`/335,232（ARCH-02b）；`yghvpa STOPPED`；未部署、未上机、未 `sc start/stop`、未 commit/push。
- docs 漂移：`yghv_hv.cpp` +53 行（9461→9514），首次 citation 1 处空行 FAIL（`HANDOFF.md:7601` 引 8727→新 8780）。已交完整映射给 records；t51（`M4-ARCH-02c-citation-sync.md`）同步 PLAN.md:244/245 与 HANDOFF live 16 处，fenced/[HIST] 历史引用按惯例保留；最终 citation PASS（122/121/1 HIST）。未由 t50 改 docs。

## 5. 度量方案（后续实机/复审用，未在本任务执行）

- 编译产物：`g_yghv_hvTele` 应在 `.map`/`dumpbin` 中为 64×704B 对齐数据；可用 `dumpbin /symbols` 或 map 核对大小与对齐（本任务已通过编译期 static_assert，未另跑 dumpbin）。
- 上机前需用户明确确认；若获准部署本候选 78A080BF…，建议：`yghv_ctl` 的 `pt exitmask`/`exit-codes`/`handler-cost` 读数与旧镜像在相同工作负载下的趋势对比；确认 `exits` 总计单调、`exit_codes_observed ≤ 78`、`vmmcalls` 与 `exitcount(0x81)` 一致、handler tsc count 与 exits 比例合理；性能对比用外部队列/计数前后 sampled cycles 或已有 sentry/exit 指标交叉验证（避免仅凭单次瞬时读数断言）。
- 注意 v1 只去掉了 4 个遥测热点（exits/byCode/vmmcalls/handlerTsc）的全局共享原子；sentry（KeGetCurrentProcessorNumber + g_exit_*）、TSC 策略原子、环索引、inVmrun ASM lock 等仍在，RDTSC/TSC 策略块可能主导争用，实测收益需与这些区分。

## 6. 限制

- 无实机验证：新镜像 78A080BF… 仅构建候选；未做 dumpbin 布局独立复核（仅编译期 static_assert + 模型）；未测真实多核争用/性能收益。
- 哈希槽冲突仅合并计数（正确性不失，但热点 VPD 若低 6 位碰撞会出现槽内竞争；64 槽固定，无 first-seen 分配/容量扩展）。
- PASSIVE 聚合为非原子跨槽快照（允许滞后/非一致瞬时值；每槽单调）；handler TSC total/count 分槽读可能跨样本窗口；reset 非停止世界。未引入 seq/version 或 32 位计数（设计拒绝）。
- `HvTeleLoad64` 依赖 x64 8B 对齐普通 64-bit load 单拷贝原子（模型仅审计源码，未反汇编）；结构体/字段对齐有 static_assert 冻结。
- 未改 `yghv_sentry.c`/TSC 策略/ASM `g_inVmrunCount`/环索引等；不能宣称消除全部 VMEXIT 共享原子争用。
- 旧全局符号 `g_yghv_hvExits` 等已删除；若树外脚本/调试器按符号读取旧全局将失效（树内 public `yghv_hv_*` API 与 IOCTL 输出不变）。

## 7. 证据索引

- 源码：`YuanGuardHV/hv/arch/yghv_hv.cpp`（9ED09BA4…，9514 行）。
- 备份：`work/m4-arch02c/backup/{yghv_hv.cpp.bak, yghv_pa.34038BB4.backup.sys}`。
- 模型：`plans/architecture-improvement/m4/telemetry_model.py`；输出 `work/m4-arch02c/telemetry_model_output.txt`（`ARCH02C_TELEMETRY pass=30 fail=0`）。
- 构建/门禁：`work/m4-arch02c/build_729_final.log`、`artifact_manifest_final.json`、`final-*.ps1.log`、`citation*.log`、`drift.txt`、`telemetry_model_output.txt`。
- 设计/同步：`reports/M4-ARCH-02c-telemetry-design.md`、`M4-ARCH-02c-citation-sync.md`。

## 8. t53 实机后回填（captain 实机验收、独立复审落盘与记录收口；2026-12-20 14:09–14:25）

- 本文件 §1–§7 为 t50 实现时点原文（当时未部署、未实机验证、未复审）。其后：t51 同步 `docs/PLAN.md` L244/245 与 `docs/HANDOFF.md` 15 行 live 行号（`M4-ARCH-02c-citation-sync.md`；`HANDOFF.md:7601` 原 `:8727` 空行修正为 `:8780`）；t52 清空 `YGHV*` 独立干净重建 `BUILD_ID=20261220_135647`，镜像 **`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`/335,744 字节**与 t50 `BUILD_ID=20261220_134931` 逐字节一致，12 项门禁 exit0（`island_entry` 140 funcs/57 doors/budget60 无新 door、`exit_rip_contract` 38 cases、`run_map_checks`、`source_citation` 122/121/1 HIST/27 fenced、`docs_check` 无 SKIP 等），8 模型 EXIT0（`telemetry_model --source` 30/0、不带 `--source` 26/26；`cr_decode_model_v2` 208/0、旧 m2 10/0、`island_range` 11/0、context/retire/registry/reserve PASS），源码审计旧 5 全局各 0 次/`g_yghv_hvTele` 16 次/`KeGetCurrentProcessorNumber` 11 次均既有注释或 core·percpu 调用不在 slot helper；map `0D676FA1…`/254,981。
- **captain 实机验收 PASS（正常路径；`reports/M4-ARCH-02c-telemetry-device-20261220.md`，14:11 落盘；证据 `reports/evidence-M4-ARCH-02c-20261220/`）**：测试前 STOPPED、bin=`78A080BF…`/335,744、deployed 旧 `34038BB4…`/335,232、**boot 实读 `2026-12-20 11:06:30`**（旧文档 `11:10:14` 已过时，测试前后未变）；旧件备份 `work/device-arch02c/yghv_pa.34038BB4.before-arch02c.backup.sys`；部署新镜像后 `sc start yghvpa` exit0 → `STATE : 4 RUNNING`（2 秒后仍 RUNNING）；加载 `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b1b000`、`dev: link name = YuanGuardHV_2c24bccc`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_2c24bccc`；3 秒后仍 RUNNING；`yghv_ctl state`（active=0 pid=0 page_count=0）、`mem-view`（ready=0 main=0xC7B1B000 alt=0xC7DED000 pages=0 observers=0 to_alt=0 to_main=0 failures=0）、`mem-engine`（selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0 …）、`mem-bp`（count=0 hits=0 recorded=0 refusals=0 missed=0；by mode npf=0 int3=0 dr=0）全 exit0；`sc stop yghvpa` exit0 → STOPPED；卸载 `regchan requests=0x0`、`hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`host rsp mismatch=0x0`、`reserve pages left=0x200`、`island split refusals=0x0`、`vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`dr hits at unload=0x0`、`mem pte reads/writes/fail/wfail-bp=0`、`hv live vpd at end of unload=0x0`；卸载后 `DeviceName` 缺值、`\\.\YuanGuardHV` 打不开；boot `11:06:30` 未变、近 15 分钟无新 1001/6008、最新 Minidump 仍 `2026-12-20 00:33:55` 旧。
- **最终部署与记录**：`bin == C:/yghv_pa.sys == 78A080BF…/335744`，`verify_artifact.ps1 -DeployCheck` PASS；`bin/artifact_manifest.json` `generated_at=2026-12-20 14:09:58 +08:00`、image=deployed=`78A080BF…`/335,744、map `0D676FA1…`/254,981、`tracked_dirty_count=18`；`docs/HANDOFF.md` image-hash 由 captain 更新为 `78a080bf…`（t53 部署口径块补写为 14:10 口径，旧 13:13 块保留为历史）；服务 STOPPED。`schema/records.txt`：`ARCH-02` 保持 `partial | device-current`（实现层 02b/02c 已完成，ARCH-02a 仍搁置/未达成）；`artifact_id=build_20261220_135647+78A080BF…+bin/artifact_manifest.json`；`source_refs` 更新到当前 9514 行实读锚点（遥测 `:1107-1183`/`:1120-1123`/`:1125-1137`/`:1141`/`:1147`/`:1156`/`:1160-1176`/`:1179`/`:1486`/`:1947-1957`/`:2521`/`:2534`/`:2871`/`:2876`/`:4690`/`:4700`/`:4738`/`:5913`/`:6486-6487`；ARCH-02b 锚点平移 `SvHandleVmExit :4680`、CR-write `:5573-5672`、decode call `:5653-5654`、fail-closed `:5655-5662`（`:5659/:5660/:5661`）、GPR 读取 `:5663-5672`、CPUID `:8826-8828`）；`evidence_ref` 增 ARCH-02c 全套（design/impl/gates/citation-sync/device + **review** + evidence 两 progress.log 哈希 + `m4/telemetry_model.py` 188 行 `50C6B270…`）；`limitations` 追加 02c 设计/限制/复审 PASS + F1 Low/F2–F4 Info 并保留 02b/02a 历史限制；`next_action` 重写为 02b/02c DONE + 可选 (A) 02c 性能测量 / (B) 重启 ARCH-02a redesign / (C) 记录 02a bounded 关闭 + 剩余待办。计数不变 `TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`。README 新增「M4 执行记录（ARCH-02c…）」并更新顶部/ARCH-02 行/§7、写入复审 PASS + F1–F4；`docs/HANDOFF_NEXT_SESSION.md` 重写为 14:24 同步版（119 行）。详见 `reports/M4-ARCH-02c-records-t53.md`。
- **独立复审（arch02c-review，`M4-ARCH-02c-telemetry-review.md`，159 行，31,324 字节，SHA-256 `769D93FBB327A6A9E7E876D4C7AAB0605F5150453A1CD9A8A84998A3BD59F940`，14:18 落盘）verdict PASS**：静态源码核对 + 离线模型复跑 + MSVC 对象/已链接镜像 `78A080BF…` 反汇编；无阻断或中/高等级缺陷。独立核实：`g_yghv_hvTele` 在链接镜像 `0x1400B2FC0`（64B 对齐），下一符号 `g_yghv_hvStormVp` `0x1400BDFC0`，间距 `0xB000` = 45,056 = 64×704；4 类热写编译为 `lock inc [r13]`（exits）、`lock inc [rax+rcx-0x200]`（byCode）、`lock inc [r12+rdx+0xB3238]`（vmmcalls，基址+0x278=632）、`lock add [r13+0x280]`/`lock inc [r13+0x288]`（handler Tsc total/count）；读侧 64 次步长 `0x2C0` 普通 `mov r64` 循环；reset 64 次两个 `xchg qword`；`HvTeleLoad64` 对象为单条 `mov rax,qword ptr [rcx]; ret`；`HvTeleSlot` 仅 shr+and+imul、无调用；6 读侧 API 签名语义不变、observed 循环 78 次无差一；4 条 `static_assert` 齐备；旧全局名在对象/镜像/源码（除 `control_ioctl.h` 两处历史注释外）0 命中。**非阻断 findings**：**F1 Low** 注释/旧符号名漂移（`yghv_hv.cpp:2513-2516` 旧注释仍写 “Two shared accumulators updated once per exit… ~22,700 InterlockedAdd64/s”；`yghv_hv.cpp:1959-1977` 历史 instrument 注释仍以已删全局口径叙述（后有 ARCH-02c 注）；`hv/common/control_ioctl.h:278,554` 注释仍写 `(g_yghv_hvExits)`、`g_yghv_hvExitByCode`——纯注释无代码/ABI/IOCTL 影响，不在 02c 返工，作后续注释同步小项，若改 `control_ioctl.h` 注释须另报并重跑 IOCTL parity/docs）；**F2 Info** `telemetry_model.py` 为独立 Python 再实现+粗锁并发+4 条子串式源码审计，有同构自证/盲区（未建模 reset 竞态、跨槽非原子快照、溢出回绕、真实 C 布局/对齐、`handlerTscCount` 热写、读循环上界；T1 `slots==64` 恒真等），结论仅辅助，已由编译期 `static_assert`+map+已链接镜像反汇编独立补证；**F3 Info** 读侧 64 槽非原子快照可瞬时滞后/来自不同窗口、handler Tsc total/count 可跨样本窗口、reset 非停止世界且并发时可 total/count 不配对或窗口边界样本归属偏移（旧两全局实现同类，新实现 64 次循环放大窗口）——仅诊断读数、不得当多字事务保证，设计已声明取舍；**F4 Info** v1 之外仍有每-exit 共享原子/`KeGetCurrentProcessorNumber`（`yghv_sentry.c`、`g_Tsc*` 策略、环索引、ASM `g_inVmrunCount`、`HvStormWatch` 等）——设计边界非遗漏、不得声称全部消除。复审限制：静态/离线复审，未部署、未 `sc start/stop`、未做实测性能；**verdict PASS 仅代码/静态证据，不替代实机验收、不决定保留 02c**。
- **限制不变（如实）**：实机仅正常加载/运行/卸载 + IOCTL 控制面 exit0，无显式工作负载触发 guest exits 验证遥测数值；**未做性能基准测量**——设计 §6.2 “按性能测量决定保留/回退”的实机固定负载门限（复审报告记为 ≥3% 改善门限）尚未执行，不声称性能收益；哈希槽碰撞合并计数但同槽仍竞争（64 槽固定）；PASSIVE 聚合为非原子跨槽瞬时快照（单槽字段单调 64 位无撕裂、允许滞后/非一致）、handler TSC total/count 分槽跨窗口、reset 逐槽 xchg 非停止世界（64 槽放大竞态窗口）；`HvTeleLoad64` 依赖对齐 64 位单拷贝原子（复审已反汇编确认单条 `mov r64`/qword lock，未另跑 dumpbin 工具）；v1 未消除 sentry/TSC 策略/环索引/ASM `g_inVmrunCount` 等争用；旧 5 全局删除使树外按旧符号读取失效（树内 API/IOCTL 不变）；ARCH-02a 仍 partial/搁置（`ctx_dm_init` stage=2 `base_a != base_b`、valid=0、bounded 未启用；GIF=0 零 MmGet* 未达成）；ARCH-02 仍 `partial/device-current`（PART 不计 ok）；弱内存/TLB/硬件 A-D 未涉及未验证。

## 9. t57 性能测量与 F1/HAZ 小项回填（2026-12-20 14:40–15:30）

- §8 末条“未做性能基准测量 / §6.2 门限尚未执行”为 t53 时点。其后 t56 已按授权完成实机性能测量（`reports/M4-ARCH-02c-telemetry-perf.md`，15:21；原始数据 `work/perf-02c/`）：基线 ARCH-02b `34038BB4…`/335,232 vs 候选 ARCH-02c `78A080BF…`/335,744，固定 CPUID stub 负载 `YghvCpuid.Query(1,0)` 每镜像 5 轮、每轮 200,000 次（warm 20,000）；中位 `avg_ticks` 1195.694 → 1108.261（改善 **7.312% ≥3%**）、中位 `exits_per_tsc` 7.8095e-5 → 7.8943e-5（+1.086%，未退化 >2%）、两镜像共 10 轮无正确性失败（distinct=2、exit-codes 非零集合 {0x72,0x81}、屏障 12/12/0 waits=1、entry rc=0、卸载 VPD freed=0xc/live end=0/reserve left=0x200/hide·dr=0、无新 1001/6008、boot `11:06:30` 未变）。**门限达成 → 保留 ARCH-02c `78A080BF…`/335,744，不回退 `34038BB4…`**；最终 `bin==C:/yghv_pa.sys==78A080BF…`/335,744，STOPPED，`-DeployCheck` PASS。
- 测量局限（如实）：负载非受控（未绑核、其它进程/内核活动未停）、每镜像仅 5 轮且顺序为基线 5 轮后候选 5 轮（非 ABAB 交错）、噪声/未锁频核验；`exits_per_tsc` +1.086% 与轮间波动同量级，吞吐仅证明未退化、不能证明收益，主证据是 `avg_ticks` 7.312% 稳定下降（候选 5/5 低于基线 5/5）；CPUID 退出可能受 guest 自身/其它 CPUID 源干扰；`handler-cost` 含 instrumentation；v1 未改 sentry/TSC 策略/环索引/ASM `g_inVmrunCount`/HvStormWatch 等争用；exit-mask Δexits（~3M）远大于 exit-codes 窗口和（~212k）来自背景 VMEXIT 与 64 槽哈希共享；未做 SMI/中断隔离；首轮因参数错误作废的 `baseline-r1.txt`/`round.ps1` 不参与统计。
- t54 F1 Low 注释清理完成（`reports/M4-ARCH-02c-F1-comments.md`）：仅注释等行替换、行数不变；`yghv_hv.cpp` `9ED09BA4…` → **`B7256A358D12A44EB075FF54898C93AE2D0E0C7BD44893AEAC99F84577F63206`**/9514 行（§1 的 `:1107-1183` 等代码行号不变；`:1959-1983` 与 `:2510-2517` 注释更新为 per-VCPU 遥测槽口径）；`control_ioctl.h` `5A563653…` → **`C5AE5CBE4C9A5891DEFE174CC46AE8FFB2D5716D46FD3DBB9B516F24ABAE6EE1`**/1560 行 CRLF（`:278`、`:554-555` 注释更新）；旧符号两文件 0 残留；`control_ioctl.h:277` 旧窗口措辞 `0x60..0x8D`（当前 `0x40..0x8D`）超出 F1 范围未改，可作后续一行注释修正；干净重建 `BUILD_ID=20261220_145857` 镜像仍逐字节 `78A080BF…`/335,744、map `0D676FA1…`/254,981，IOCTL/command parity 等全 PASS。
- t55 t37 F1 HAZ 完成（`reports/M4-scan-HAZ-MmIsAddressValid.md`）：`plans/architecture-improvement/m2/full_callgraph_scan.py` `7FB4B6E4…`/3,154 B → **`3DC956E902FF13F3FE4E3E2D06D83482736B587F059A4040BA457D4F3E8C46AB`**/3,173 B/82 行，HAZ 列表追加 `'MmIsAddressValid'`（line 59，仅一行）；扫描 1010 函数/128 reachable，`MmIsAddressValid` **不在可达集**（`yghv_ctx_phys_check` `mem_island.c:197`，调用 `:250/:251`，在 `SvHandleVmExit` 可达集外，bounded 已回退）；真实 `MmGet*` hazards 仍列 ARCH-01c 热路径（有意回退），`yghv_hv.cpp` 中 `yghv_ctx_*` 代码调用 0（仅注释）；扫描器正则近似、HAZ 前缀匹配、不验证 IRQL，不可当安全证明。
- t57 记录收口：`schema/records.txt` `ARCH-02` 仍 `partial | device-current`（02a 搁置；02b/02c 完成；02c 性能测量已做且达标保留）；`evidence_ref` 增 perf/F1/HAZ 报告与 `work/perf-02c` 摘要；`limitations` 将 t53“未做性能测量”更新为 t56 已做达标并保留（含测量局限），F1 Low 标 t54 完成、t37 F1 HAZ 标 t55 完成，F2 Info 仍后续可选；`next_action` 中选项 A 已关闭（保留 02c），剩余 (B) ARCH-02a bounded 重新设计/记录关闭评估、(C) M3 F2 residual、ARCH-03 owner/phase、F2 后续、t31 N1、ARCH-04/05；计数不变 `TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`。README 顶部/ARCH-02 行/ARCH-02c 小节/§7 与 `docs/HANDOFF.md` 部署口径块（追加 t57 补充；image-hash 未改仍 `78a080bf…`）已更新；`docs/HANDOFF_NEXT_SESSION.md` 重写为 15:29 同步版（139 行）。详见 `reports/M4-ARCH-02c-records-t57.md`。
