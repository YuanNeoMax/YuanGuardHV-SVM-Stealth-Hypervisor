# M4 ARCH-02a 实现复审（t31）

- 日期：2026-12-20（本地）
- 角色：fi-designer（独立复审；只读源码/模型/构建证据，未修改实现、门禁、文档或设备）
- 复审对象：`YuanGuardHV/hv/common/mem_island.h`（`084211D3…`/102 行）、`hv/mem/mem_island.c`（`0E7070D4…`/449 行）、`hv/arch/yghv_hv.cpp`（`2FF21F79…`/9452 行）、`hv/protect.c`（`44DDF511…`/3023 行）、`hv/features/yghv_guard.c`（`008369CE…`/1861 行）、`hv/arch/npt_core.c`（`6C06215C…`/1985 行）、`hv/main.c`（`D707EA4D…`/6315 行）；`hv/common/npt.h` 未变（`EBECD426…`）。
- 对照：`reports/M4-ARCH-02a-context-design.md`（t29）、`M4-ARCH-02a-context-impl.md`（t30）、`M4-ARCH-02a-hazard-inventory.md`、`m4/context_cache_model.py`、`m2/cr_decode_model.py`、`m2/island_range_model.py`、`m4/retire/registry/reserve_model.py`。

## 1. 复审结论

**verdict：`PASS`（通过）。** 未发现阻断性的 MM 翻译残留、有界读取越界/回绕/跨页漏洞、退出语义回归、ABI 变化或岛内分配/阻塞问题。设计目标在最终 t30 源码中落地；核心运行协议与 t29 设计一致。

非阻断限制/后续小项（不阻断本轮通过，详见 §4）：N1 `yghv_ctx_dm_init` 的 one-shot 加固未并入 final（仍可经 legacy control IOCTL 自检重入，存在 fail-closed 重初始化窗口）；N2 guard/protect cache 未 ready 的保守返回/诊断语义需记录；N3 `work/m4-arch02a/doors_after.txt` 是辅助脚本 budget0 诊断输出，不能代替官方门禁结果（官方实跑 55/60 PASS）。

## 2. 逐项核对

| 复审项 | 结果 | 依据/说明 |
|---|---|---|
| 全源调用图：热路径无 MM 翻译 | **通过** | 本轮独立运行 `m2/full_callgraph_scan.py`：`total functions parsed: 1008`、`reachable from SvHandleVmExit: 126`；`hazard API hits in reachable set` 仅 `SvHandleVmExit -> ['KeBugCheckEx','KeLowerIrql','KeRaiseIrqlToDpcLevel','__svm_stgi']`；`non-Sv* reachable callers of MmGetPhysicalAddress/MmGetVirtualForPhysical:` 为空。显式 fatal/IRQL/STGI 保留符合设计。 |
| 有界 direct-map 原语/区间/溢出/回绕/跨页 | **通过** | `mem_island.c:47-178` `yghv_ctx_dm_init`：两 probe 同 base、base 页对齐/canonical 高半区、base+pa 无回绕、probe 在 RAM、RAM ranges<=32/重叠排序合并、字段写完最后 `valid=1`；`:185-230 yghv_ctx_phys_check` 检查 valid/base、len 1..16、pa!=0、pa+len 无 64-bit wrap、align 2 的幂且对齐、end<=max_phys、单一 RAM 区间、缺省页内不跨界、base+pa 与 va+len-1 不回绕且高半区；`:232-249 phys_read` 仅普通 volatile 字节读；`:252-320 guest walker 每项 8B align8 bounded read、校验 present/next 非零/大页公式/GPA 在 RAM；`:322-354 linear read <=16 按 guest 页分段最多2页、每段重新 walk、失败 out_got=0。无 MmGet*/锁/等待/分配。 |
| RAM/direct-map 缓存填充时机/可见性/初始化 | **通过（N1 非阻断）** | `main.c:5772-5788` 在 npt_init/map_ram/reserve_init 后、VMRUN 前 PASSIVE 用两块 NPT 页经 `MmGetVirtualForPhysical` 取得 direct-map alias 作两 probe 调用 `yghv_ctx_dm_init`；失败不发布、hot fail-closed。`valid` 最后发布，base/max_phys 经 Interlocked 写。N1 runtime control IOCTL `yghv_island_init` 可重入重置窗口，详见 §4；正常 load 为 one-shot。 |
| CR-write 自取指/fallback/退出顺序 | **通过** | `yghv_hv.cpp:3922-3958`：`HvReadGuestPt` 改 `yghv_ctx_phys_read(table_pa+index*8,&v,8,8,0)`；`yghv_ctx_fetch_cr_bytes` NumOfBytesFetched>0 保持 DecodeAssist 优先复制 min(8,n)，否则 `yghv_ctx_read_guest_linear(curCr3,rip,buf,8,&got)` 成功 got==8 返回8；失败/curCr3=0 返回0→CR 分支 `inst=NULL`→原 `[REX]0F22/r` 不成立→原 ExitInfo1 硬件 fallback（bit63/RSP源规则保持）。CR 分支 diff 仅替换取指来源；CR3/CR4/Padding1/fake-alt invpga/NCr3/TlbControl/Rip=NRip 序列未改；CR 不写 Cr2/EventInj（`yghv_hv.cpp:5560-5700` 区段核对）。 |
| NPF HvDecodeStoreGva/HvReadGuestPt 事件语义 | **通过** | `yghv_hv.cpp:3922-4075`：删除 4 处 MmGetVirtualForPhysical，probe 改 `yghv_ctx_phys_read(pml4pa,&probe,8,8,0)` 失败返回16/aux=pml4pa；walk 失败诊断/reason11-14/16、control walk pte2/正常 gpa 15B 读取改 bounded `yghv_ctx_phys_read(...,15,1,0)` 失败返回4；成功 ib[0..14] 同源、`*gva=0`/reason!=0 失败语义不变。NPF DENY 分支 diff 未改：`haveGva=(dReason==0)`、`Cr2=haveGva?gva:0`、失败 ec=0x2|0x4（P=0,W=1,U=1）、成功 ec=e1 bit0/1/2、`EventInj=(1<<31)|(3<<8)|(1<<11)|0x0E|(ec<<32)`、gpa/deny ring 写入顺序不变。 |
| vmload 缓存 PA 与 fatal 路径 | **通过** | `yghv_hv.cpp:6243` 从 `VpData->HostStackLayout.GuestVmcbPa` 读取，校验 !=0、页对齐、<2^48；坏值 `HvRecordFatal` + `KeBugCheckEx(0xE2,0x20620,...)` fail-closed，不调用 MmGetPhysicalAddress；满足时 `__svm_vmload(guestVmcbPa)`，后续 `_disable/__svm_stgi/EFER/RFLAGS` 序列保持；VPD 布局/asm 硬编码偏移未改（既有 static_assert 未变，无新增 VPD 成员；缓存由 prepare 写 `HostStackLayout.GuestVmcbPa`，原 `MmGetPhysicalAddress(&GuestVmcb)` 仅在 PASSIVE prepare 保留）。 |
| NPT 查表缓存/fail-closed | **通过** | `npt_core.c:591-604`：`npt_get_pdpt` 仅 p4<512/pml4 present 时返回 `m->pdpt_va[p4]`，无 fallback；`npt_get_pd` 仅 p4==0 返回 `m->pd_va[p2]`，缺失/越界 NULL。`:1050-1070 npt_identity_map_range` 先写 `pdpt_va[p4]=d`/`pd_va[p2]=e2`，后 InterlockedExchange64 发布 present 项；删除备用 MmGetVirtualForPhysical，cache 缺失返回 STATUS_UNSUCCESSFUL fail-closed。`npt_va_to_pa`（:119）保留 PASSIVE-only；全源扫描无可达 hot caller；与 ARCH-01c reader/GATE/registry/cleanup 代码未触碰（diff 仅以上 NPT 段）。 |
| guard/protect PASSIVE PA 缓存与 hot 路径 | **通过（N2 记录）** | `protect.c:268-320`：`yghv_protect_state_page/page_is_npt` 只读 PASSIVE `g_protect_pa_ready`/`g_npt_pa_ready` 缓存，未 ready 计 `g_protect_pa_not_ready` 返回1（保守拒绝）；`yghv_protect_pa_init` 在 `yghv_protect_init`（main:5668 PASSIVE）调用，先算 g_protect span 与 g_npt/g_npt_alt PA；`yghv_pt_read` 删除，`yghv_protect_guest_va_to_pa:523` 委托 ctx walker。`yghv_guard.c:532-623` `state_add/state_pa_init` 仅由 `yghv_guard_pa_init`（PASSIVE，main:5852 在 decoy init 后、VMRUN 前）调用；`state_page/target_page` hot 只读缓存，未 ready 计 `g_guard_pa_not_ready` 返回1；`state_why` 未 ready 返回0（PASSIVE 诊断）；target 三表 lo/hi 缓存不再每次 6 次 MmGetPhysicalAddress。 |
| 岛内无 alloc/free/wait、静态门禁 | **通过** | 本轮独立实跑：`island_alloc_check.ps1` EXIT0 PASS（0/88 allocation sites，138 island funcs）；`island_write_check.ps1` EXIT0 PASS（195 write sites，none reachable，138 island funcs）；`irql_contract_check.ps1` EXIT0 PASS；`passive_api_check.ps1` EXIT0 PASS（11 sites，none VMEXIT，138 island/781 PASSIVE）；`island_entry_check.ps1` EXIT0 PASS 实报 `[island] 138 function(s) reachable from 17 VMEXIT root(s); 55 door(s) in (baseline 42, budget 60)`；`eol_check.ps1` EXIT0 PASS；`source_citation_check.ps1` EXIT0 PASS（128 citations/127 resolved/1 HIST/28 fenced）。 |
| 门禁可见性/新增入口 | **通过（N3 说明）** | `tests/island_entry_check.ps1:30` 为 `$maxEntryEdges = 60`，注释明确 captain 批准 ARCH-02a bounded context-read/cache primitives 可增真实入口；相对 t27 57 实际 55（净降）：新增 `yghv_ctx_phys_check <- yghv_island_write`、`yghv_ctx_phys_read <- yghv_island_read`；旧 `yghv_pt_read`/`protect_guest_va_to_pa` 等旧入口不再出现。全源 grep 无 `YGHV_NPT_READER_*`/ctx 宏或 forceinline 隐藏；所有调用显式直接调用。`work/m4-arch02a/doors_after.txt` 是诊断脚本 `list_doors.py`/`island_dump.ps1` 以 budget0 生成的文本，不是官方门禁；官方实跑 PASS 55/60。 |
| 与 ARCH-01a/b/c 兼容、公开签名 | **通过** | `npt.h` 未改（EBECD426…）；`npt_core.c` t30 diff 仅 `npt_get_pdpt/pd` fallback 删除与 identity_map 发布次序/删除备用翻译（净减1行）；NPT reader/writer/GATE/registry/retire/cleanup 状态机未触碰。公开 NPT/protect/guard API 签名不变；`yghv_hv.cpp` `SvHandleVmExit` 签名/返回 BOOLEAN/asm 调用点不变；RIP/NRIP/EventInj/Cr2 归属见上；VMCB/VPD/汇编偏移无改动。 |

## 3. 模型与构建读数（本轮独立运行/核对）

- 六模型独立重跑全部 EXIT0：
  - `m4/context_cache_model.py` → `RESULT: ALL CHECKS PASSED`（19/19 bounded read、7/7 guest walk、旧反例3/3被抓住、CR/NPF事件矩阵4项、fuzz5000/allowed618/refused4382/violations0/mm_calls0；与 `work/m4-arch02a/model-context_cache_model.py.txt` `51814270…` 一致）。
  - `m2/cr_decode_model.py` → `CR_DECODE_CORPUS pass=10 fail=0`；`m2/island_range_model.py` → `ISLAND_RANGE_CORPUS pass=11 fail=0`（M2 原件未改）。
  - `m4/retire_model.py`、`registry_model.py`、`reserve_model.py` → 均 `RESULT: ALL CHECKS PASSED`（旧反例/新协议/压力读数与 t21–t29 归档一致）。
- 构建日志只读 `work/m4-arch02a/t30-build_729_final.log`（SHA `C22034CC…`）：`BUILD_ID=20261220_095142`(:1)、`ALL SOURCE CHECKS PASS`(:303)、`ALL MAP CHECKS PASS`(:441)、`image sha256=95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`(:453)、`Build SUCCESS`(:454)、`BUILD_EXIT=0`(:455)、无 `[FAIL]`。
- 当前 `YuanGuardHV/bin/yuanguard_hv.sys` 实测 `95A91050…`/335,232 字节；manifest generated 09:55:52、img=95A91050…/335232、deployed=1E270791… 一致；`C:/yghv_pa.sys` 仍 `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`/329,088（未部署）；`yghvpa` STOPPED；HEAD `6c022807…` 未变。
- 实现报告与源哈希核对：`npt_core.c 6C06215C…`、`yghv_hv.cpp 2FF21F79…`、`protect.c 44DDF511…`、`yghv_guard.c 008369CE…`、`mem_island.c 0E7070D4…`、`mem_island.h 084211D3…`、`main.c D707EA4D…` 均与 `M4-ARCH-02a-context-impl.md` §2 一致；`work/m4-arch02a/t30-final-*.log` 与官方门禁当前输出一致。
- 尝试构造的反例：所有来自模型/静态/源核对的反例均落在 fail-closed 分支——len 0/17、PA=0、PA+len 回绕、RAM 低/高/跨区间、未对齐8B PT、跨页、direct-map base 0/低半区/base+pa 溢出/not-ready 全部拒绝；guest walk 表未对齐/表越 RAM/未就绪拒绝；CR/NPF 失败回退保持原事件语义；NPT cache 缺失返回 NULL（无 MM fallback）。未发现可导致越界读/UAF/语义破坏的路径。

## 4. 非阻断限制/后续小项（不得当作已修复）

### N1（Low，非阻断，后续 one-shot 加固未并入 final）：`yghv_ctx_dm_init` 运行时重入窗口

- 事实：`mem_island.c:47-173 yghv_ctx_dm_init` 会先 `valid=0`、base/max_phys=0、nranges=0 清 cache，再重建；它不仅在 main:5786 load PASSIVE 调用，仍被 legacy control IOCTL 自检路径 `control_device.c:4776`（`yghv_island_init`→`yghv_ctx_dm_init`）在运行时调用。captain 已确认 one-shot 加固未并入 final（`mem_island.c` 仍 `0E7070D4…`/449 行，fi-impl 报告未声称已加）。
- 影响：正常 load 为 VMRUN 前 one-shot，成功路径无问题；若 legacy 自检在驱动运行时重入，并发的 VMEXIT ctx 读者可能在 `valid` 重置/字段重建窗口看到部分旧/新字段。当前所有读取均先查 `valid` 再查范围，窗口倾向 fail-closed（CR 走硬件 fallback、NPF fallback、NPT/guard 缓存独立），未发现可证明的 OOB/UAF；`nranges/ranges` 为非原子普通字段，C 数据竞争/并发发布理论风险仍在。**不足以阻断**本轮 PASS（仅 legacy 自检路径触发，正常热路径不调用 init，且 fail-closed）；记录为后续小项：在 init 增加 one-shot/锁外 busy flag，或从可运行时 IOCTL 移除/限制重入。

### N2（Low，非阻断，语义记录）：guard/protect cache 未 ready 保守语义

- `yghv_protect_state_page/page_is_npt`、`yghv_guard_state_page/target_page` 未 ready 时计 `g_protect_pa_not_ready`/`g_guard_pa_not_ready` 并返回 1（保守视为 state/target/NPT 页，拒绝 hide）；`yghv_guard_state_why` 未 ready 返回 0（仅 PASSIVE 诊断，无位认领）。正常 `main.c:5668 yghv_protect_init`（=>protect_pa_init）与 `main.c:5852 yghv_guard_pa_init` 均在 VMRUN（`YghvHvEntry`/main:6005）前 PASSIVE 完成；成功路径 ready=1 行为与原语义一致。若 init 失败，guard hide 保守拒绝/诊断位全0属 fail-closed 降级，需在运行记录/后续验证关注 `g_*_not_ready` 与初始化返回值（`yghv_guard_pa_init` 返回值在 main 被 `(void)` 忽略）。不阻断。

### N3（说明，不是 finding）：`doors_after.txt` 非官方结果

- `work/m4-arch02a/doors_after.txt` 为诊断脚本 `list_doors.py`/`island_dump.ps1` 以 budget0 运行打印门列表，末尾 `[FAIL] ... budget is 0` 不代表官方门禁失败；官方 `tests/island_entry_check.ps1` 实跑 `55 doors in (baseline 42, budget 60)` → `[PASS]`（日志 `t30-final-island_entry_check.ps1.log`）。t31 以官方实跑为准，不要求实现/报告引用该诊断副本作为结果。

## 5. 最终意见

- **verdict：`PASS`（通过）。** 无阻断性 findings；N1/N2 为 Low 非阻断限制/后续小项，N3 为诊断副本说明。
- 已覆盖：热路径 MM 翻译移除（全源 126 可达无 MmGet* hazard，仅显式 fatal/IRQL/STGI）、有界 direct-map/guest walk 边界 fail-closed、CR/NPF/vmload 语义与 ABI 保持、NPT 缓存 fail-closed、guard/protect PASSIVE 预缓存、岛内门禁/分配/IRQL/入口检查、六模型回归、构建镜像读数。
- 未实机验证：`95A91050…`/335,232 仅默认构建已签名候选，未部署/未加载/未做并发或真实 direct-map/RAM 区间数实测；`C:/yghv_pa.sys` 仍 `1E270791…`/329,088；不宣称实机结果。
- 未修改实现、模型、门禁、docs 或设备；仅新增本复审报告。
