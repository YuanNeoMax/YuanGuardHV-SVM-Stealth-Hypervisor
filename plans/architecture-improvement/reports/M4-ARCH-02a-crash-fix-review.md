# M4 ARCH-02a 崩溃修复复审（t37，t35 修复）

- 日期：2026-12-20（本地）；角色：fi-designer（独立只读复审，未改实现/门禁/设备）
- 复审对象：`mem_island.c`（`AE57BCF7…`/463 行）、`mem_island.h`（`96BC2778…`/105 行）、`main.c`（`206363AF…`/6332 行）；`npt_core.c 6C06215C…`、`yghv_hv.cpp 2FF21F79…`、`protect.c 44DDF511…`、`yghv_guard.c 008369CE…`、`npt.h` 未动。
- 对照：`reports/M4-ARCH-02a-crash-analysis（事故消息）/M4-ARCH-02a-context-review.md`、`M4-ARCH-02a-context-impl.md` §7 t35、`work/m4-arch02a/t35-*`。

## 1. 复审结论

**verdict：`PASS`（通过）。** 本次修复针对 95A91050 crash 的根因（direct map 不覆盖所有 RAM 帧，而 `ctx_phys_check` 仅做 RAM 范围算术后 plain load）加入 `MmIsAddressValid` 首尾双检，拒绝路径 fail-closed 且无 load/store 副作用；main PASSIVE trace 完整且不改控制流；未改其他 ARCH-02a 协议/ABI。记录 1 项 Low 非阻断后续项（F1：全源 hazard 扫描未纳入 `MmIsAddressValid` 新类别）。

## 2. 逐项核对

| 复审项 | 结果 | 依据 |
|---|---|---|
| 长度/跨页双检覆盖 | **通过** | `mem_island.c:187-243`：先校验 valid/base/len1..16/pa!=0/align/pa+len无wrap/end<=max_phys/allow_cross_page==0 时页内不跨界/单一 RAM 区间/base+pa 无 wrap-canonical；`:240-241` 对 `va=base+pa` 与 `last=va+len-1` 调 `MmIsAddressValid`。len<=16 最多触碰 2 个 4KB 页；同页时首尾同页，跨页（allow_cross_page/线性分段跨页）时 `last` 落在第二页，双检覆盖两页首尾；不可能跨第3页。`allow_cross_page=0` 跨页在 :211 已拒绝。 |
| MmIsAddressValid 可调用性与新 hazard 说明 | **通过（F1 Low 说明）** | WDK `ntddk.h:10261-10266` 声明 `_IRQL_requires_max_(DISPATCH_LEVEL) BOOLEAN MmIsAddressValid(PVOID)`，项目此前无使用（首次）；注释 `mem_island.c:230-238` 明确其为 PTE inspection、无 lock/wait/alloc、非 pin（映射移除竞态属既有 fail-closed/不 pin 限制）。在VMEXIT DISPATCH/GIF=0 调用符合 API IRQL 上限（不是 PASSIVE-only）；但仍属新的 hot MM API 类别，见 F1。 |
| 拒绝无 load/store/副作用/统计 | **通过** | `yghv_ctx_phys_check` 在 :240/241 失败直接 return 0，未写 `*out_va`；`yghv_ctx_phys_read:253-255` 在 load 前 `g_ctx_refusals++` 返回0，不读 src/不写 dst；`yghv_ctx_phys_check` 失败不返回指针，故 `yghv_island_write` 也不写且 legacy wrapper 计 `g_island_refusals`；`MmIsAddressValid` 仅读页表结构、不触碰目标帧/不写数据。guest walker 失败 `g_ctx_walk_failures++` 且 out_gpa 不写。 |
| main.c PASSIVE trace | **通过** | `main.c:5774-5804` 在 npt_init/reserve_init 后、VMRUN 前 PASSIVE block 内：dm_called/dm_rc 局部记录 `yghv_ctx_dm_init`，随后 `yghv_island_stats_get(&is)` 并 `yghv_trace_u64` 打印 called/init rc/ready/base/ram ranges/max phys/init failures；仅插入 trace，未改变 driver 控制流/返回值/失败处理；未从 VMEXIT 调用。`yghv_island_stats_get` 为纯读统计，无锁/分配。 |
| 其他 ARCH-02a 改动保持 | **通过** | 源哈希核对 `npt_core.c`/`yghv_hv.cpp`/`protect.c`/`yghv_guard.c`/`npt.h` 与 t30 最终一致；t35 仅 `mem_island.c`/`.h` 双检与注释、`main.c` trace；`island_entry` 仍 55/60 无新 door。 |
| 静态门禁（本轮独立实跑） | **通过** | `island_alloc_check` EXIT0 PASS（0/88，138 funcs）；`island_write_check` EXIT0 PASS（195，none reachable，138）；`irql_contract` EXIT0 PASS；`passive_api` EXIT0 PASS（11 sites none VMEXIT，138/781）；`island_entry` EXIT0 PASS：`[island] 138 function(s) reachable from 17 VMEXIT root(s); 55 door(s) in (baseline 42, budget 60)`；`eol` EXIT0 PASS；`source_citation` t35-final 日志 PASS（128/127/1 HIST/28 fenced；t35 无新 doc 漂移）。 |
| 六模型回归（本轮独立） | **通过** | `m4/context_cache_model.py` EXIT0 `RESULT: ALL CHECKS PASSED`（19/19、7/7、旧3/3、事件4、fuzz5000/0 violations/mm_calls0）；`m2/cr_decode_model.py` EXIT0 `CR_DECODE_CORPUS pass=10 fail=0`；`m2/island_range_model.py` EXIT0 `ISLAND_RANGE_CORPUS pass=11 fail=0`；`m4/retire_model.py`、`registry_model.py`、`reserve_model.py` 均 EXIT0 `RESULT: ALL CHECKS PASSED`。 |
| 构建/部署读数 | **通过** | `work/m4-arch02a/t35-build_729_final.log`：`BUILD_ID=20261220_105450`(:1)、`ALL SOURCE CHECKS PASS`(:303)、`ALL MAP CHECKS PASS`(:441)、`image sha256=7653CE83B3692BCA0462004269FA4BBA4F38513ABA2921C4A032518C94500D66 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`(:453)、`Build SUCCESS`(:454)、`BUILD_EXIT=0`(:455)、无 `[FAIL]`；当前 bin 实测 `7653CE83…`/335,232；manifest generated 10:59:50 img=`7653CE83…`/335232 dep=`1E270791…`；map SHA `E545B357DA38279722BCB82382185654E091CB9D0EF67688D476643434403A5B`；`C:yghv_pa.sys` 仍 `1E270791…`/329,088（未部署）；服务 STOPPED；HEAD `6c022807…` 未变。 |

## 3. Findings / 非阻断后续项

### F1（Low，非阻断）：全源 hazard 扫描未纳入新 hot API `MmIsAddressValid`

- 事实：`m2/full_callgraph_scan.py` 的 `HAZ` 列表目前只包含 MmGetPhysicalAddress/MmGetVirtualForPhysical/alloc/free/lock/wait/IRQL/STGI 等，不含 `MmIsAddressValid`；`yghv_ctx_phys_check`（经 ctx_phys_read）在 126 可达集内，但扫描输出仍只列 `KeBugCheckEx/KeLowerIrql/KeRaiseIrqlToDpcLevel/__svm_stgi`，因此**当前全源扫描未覆盖此次新增 API 调用**。项目此前无 MmIsAddressValid 先例（首次）。
- 判定：WDK 明确 `_IRQL_requires_max_(DISPATCH_LEVEL)`，作为 PTE 有效性检查可调用；当前修复方向正确且是应急崩溃修复的关键 fail-closed 守卫，不阻断本轮通过。但它属于热路径 MM 查询 API 新类别，应在后续小项中将 `MmIsAddressValid` 加入 hazard 扫描/显式 whitelist（含到达路径/IRQL/无锁依据），或若要求 island 零 Mm API 则仅能保留 init 覆盖收敛并移除 hot 调用；同时更新 `M4-ARCH-02a-context-review.md`/impl 限制，不把“扫描无 hazard”表述为已覆盖该 API。
- 附带限制（上文 t31 N1 仍未并入）：`yghv_ctx_dm_init` 运行时 legacy control IOCTL 可重入窗口仍未 one-shot 加固；与本次双检修复独立，不阻断。

## 4. 最终意见

- **verdict：`PASS`。** F1 为 Low 非阻断、后续扫描/文档加固项；t35 修复已关闭直接导致本次崩溃的未映射 direct-map plain load 路径（含首尾/跨页覆盖），rejected 无副作用且统计正确；trace 仅 PASSIVE；静态/模型/构建读数一致。
- 尚未做修复后的实机加载/CR/NPF 验证：本轮只有静态/模型/构建；实际部署/启动须用户另行明确确认，验证需按事故分析(c)：高 PFN 未映射页 ctx 读返回0→CR 硬件 ExitInfo1/NPF Cr2=0/ec=0x6 fallback、无意外重启/6008/1001/dump，低 PFN/DecodeAssist 成功。
- 未修改实现、门禁或设备；只新增本复审报告。
