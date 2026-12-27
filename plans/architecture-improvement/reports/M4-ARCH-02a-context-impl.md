# M4 ARCH-02a 实现记录：GIF=0 上下文原语与有界 direct-map 读取（t30 / fi-impl）

- 日期：2026-12-20（本地）；任务 t30（attempt 1，attempt_id d49fff01-7a80-4b92-87fa-29da77799635）。
- 依据：`plans/architecture-improvement/reports/M4-ARCH-02a-context-design.md`（t29，269 行）、`m4/context_cache_model.py`；本实现按设计落地，未部署、未 `sc start/sc stop`、未 commit/push、未改 `.gitignore`。
- 基线：`npt_core.c` 74E30E3E…（1986 行）、`npt.h` EBECD426…、`yghv_hv.cpp` 2C069A6E…、`protect.c` C45994F4…、`yghv_guard.c` C8F449AC…、`mem_island.c` 95D3E8A0…、`mem_island.h` 1604712C…、`main.c` 9937C29D…；均备份在 `work/m4-arch02a/backup/*.bak`（SHA-256 见 §2）。

## 1. 实现摘要（最终文件状态）

### 1.1 `hv/common/mem_island.h` / `hv/mem/mem_island.c`

- 新增固定上限 `YGHV_CTX_MAX_READ 16u`、`YGHV_CTX_MAX_RAM_RANGES 32u` 与 `yghv_ctx_dm_cache_t {valid, base, max_phys, nranges, ranges[32], generation}`（`mem_island.h:26-37`）。
- `yghv_ctx_dm_init`（`mem_island.c:47`，PASSIVE-only）：先 `valid=0` 清字段；要求两个 `(VA,PA)` probe 页对齐得到同一 base、base 页对齐且在 canonical 高半区 `0xFFFF800000000000..`、base+PA 无回绕、probe VA==base+PA；调用 `MmGetPhysicalMemoryRanges()` 枚举 RAM 区间（<=32，溢出/超 cap/空列表 fail-closed；排序合并相邻区间；probe 页必须落在 RAM 区间；`max_phys` 计算无回绕），全部字段写完后再 `InterlockedExchange(&valid,1)`；失败保持 valid=0 并计 `g_ctx_init_failures`，释放 `MmGetPhysicalMemoryRanges` 返回的池。`yghv_island_init` 保留为兼容包装并委托 `yghv_ctx_dm_init`；`yghv_ctx_dm_ready`/`yghv_island_ready`/`yghv_island_base` 只读缓存（base 未 ready 返回 0）。
- `yghv_ctx_phys_check`（`mem_island.c:185`，内部边界检查）与 `yghv_ctx_phys_read`（`:232`，导出）：校验 valid/base、len 1..16、PA!=0、64-bit `pa+len` 不回绕、align 是 2 的幂且 PA 对齐、必须完整落在单一 RAM `[lo,hi)` 且 `end<=max_phys`、`allow_cross_page==0` 时 `(pa&0xFFF)+len<=4096`、base+pa 与 va+len-1 不回绕且保持 canonical 高半区；通过后以普通 `volatile` 字节循环读取（无函数调用/锁/等待/分配/MmGet*），成功 `g_ctx_reads++`，失败 `g_ctx_refusals++` 返回 0。所有热调用者都传 `allow_cross_page=0`；该参数仅为显式分段调用者保留，不改变页内规则。
- `yghv_ctx_guest_va_to_pa`（`:252`）：4 级 guest 页表每项用 `yghv_ctx_phys_read(table_pa + index*8, &e, 8, 8, 0)`；校验 `cr3&mask` 非零、present、下一级表 PA 对齐/在 RAM；保留 1GB `(pdpte & 0x000FFFFFC0000000)|(va&0x3FFFFFFF)`、2MB `(pde & 0x000FFFFFFFE00000)|(va&0x1FFFFF)`、4KB `(pte&PT_ADDR_MASK)|(va&0xFFF)` 公式；输出 GPA 检查无回绕并落在 RAM 区间；任何失败返回 0、`*out_gpa` 不写，`g_ctx_walk_failures++`。
- `yghv_ctx_read_guest_linear`（`:322`）：len 1..16；按当前 guest 虚拟页分段（每段 `part=min(rem,4096-(gpa&0xFFF))`，最多 2 个 guest 页，每段重新 walk，段内 `yghv_ctx_phys_read(..., allow_cross_page=0)`），剩余 VA 加法检查 64-bit 回绕；任一页 walk/读失败返回 0（不返回部分数据为成功），成功 `*out_got=len` 返回 1。
- 旧 `yghv_island_read`/`yghv_island_write`（`:358`/`:388`）保留 host/PASSIVE 自检 API 与统计字段：内部改用同一 `yghv_ctx_phys_read`/`yghv_ctx_phys_check` 边界检查，并按 <=16 字节、页内分段处理任意长度；`yghv_island_write` 仅保留旧 host 自检语义，绝不由岛内/VMEXIT 调用。`yghv_island_stats_get` 保留旧字段并追加 ram_ranges/max_phys/generation/ctx_reads/ctx_refusals/walk_failures/init_failures。

### 1.2 `hv/arch/yghv_hv.cpp`

- 顶部（C linkage 区）新增 `extern "C" yghv_ctx_phys_read/yghv_ctx_read_guest_linear` 声明（未在 C++ TU 直接 include `mem_island.h`，避免其 ntddk/ntifs 与 `yghv_hv.hpp` 的包含顺序冲突；`mem_island.h` 同时加了 `extern "C"` 保护以支持其他 C++ 使用者）。
- `HvReadGuestPt`（`:3922`）：改 `UINT64 v; if(!table_pa||index>=512)return 0; if(!yghv_ctx_phys_read(table_pa+(index<<3),&v,8,8,0))return 0; return v;`；删除 `MmGetVirtualForPhysical`。
- `yghv_ctx_fetch_cr_bytes`（`:3937`）：`NumOfBytesFetched>0` 时原样复制 `min(8,n)` 个 DecodeAssist 字节并返回（不调用 walker/direct map）；否则 `curCr3!=0` 时 `yghv_ctx_read_guest_linear(curCr3,rip,buf,8,&got)`，成功 `got==8` 返回 8；任何失败/curCr3==0 返回 0（caller `inst=NULL`），走原硬件 `ExitInfo1` fallback。
- `HvDecodeStoreGva`（`:3960`）：删除全部 `MmGetVirtualForPhysical`（旧 `:3926/:3978/:4025/:4032`）。`curCr3==0`/`rip&0xFFF>0xFF0` 原保护不变；`gpa=yghv_protect_guest_va_to_pa`（现 bounded walker）；失败诊断路径的 PML4 探针改为 `yghv_ctx_phys_read(pml4pa,&probe,8,8,0)` 失败返回 16（`auxOut=pml4pa`），后续逐级非 present reason 11/12/13/14 判定/hardware 1GB/2MB/4KB 分支保留；旧 control-walk 分支的 `:4025` 改 `yghv_ctx_phys_read(pte2,ib,15,1,0)` 失败返回 4；正常路径 `:4032` 改 `yghv_ctx_phys_read(gpa,ib,15,1,0)` 失败返回 4。成功时 `ib[0..14]` 与旧逻辑同源；`*gva=0` / reason!=0 失败语义不变。
- CR3/CR4 write 分支（`SvHandleVmExit`，自取指块）：改为 `{ UINT32 n = yghv_ctx_fetch_cr_bytes(VpData, curCr3, rip, ib, 8); if(n>0) inst=ib; }`；后续 `[REX] 0F 22 /r` 解码、RSP 源拒绝、`guestContext.VpRegs` 索引、`ExitInfo1` 硬件 fallback（bit63 扩展寄存器映射）完全保持；CR3/CR4/Padding1/fake-alt/TlbControl/Rip=NRip 顺序与分支未改；本分支不写 Cr2/EventInj（保持）。
- vmload 收尾（`:6243`）：改 `UINT64 guestVmcbPa = VpData->HostStackLayout.GuestVmcbPa;` 校验非零、页对齐、`<1ULL<<48`；不满足时 `HvRecordFatal(...)` + `KeBugCheckEx(0xE2,0x20620,guestVmcbPa,0,0)` fail-closed，**不调用 `MmGetPhysicalAddress`**；满足时 `__svm_vmload(guestVmcbPa)`；后续 `_disable()/__svm_stgi()/EFER/RFLAGS` 序列不变。该缓存字段由 prepare `:7087`（原 `:7072`）写入，源值来自 PASSIVE `:6586` 的验证；VPD 布局/asm 偏移不变。

### 1.3 `hv/protect.c`

- `yghv_protect_state_page`（`:279`）：删除函数内 lazy `MmGetPhysicalAddress`；改读 PASSIVE 预发布 `g_protect_pa_ready/g_protect_pa_lo/g_protect_pa_hi`；未 ready 时 `InterlockedIncrement64(&g_protect_pa_not_ready)` 并返回 1（保守视为保护状态页，不虚假放行）。
- 新增 `static void yghv_protect_pa_init(void)`（`:290`，PASSIVE，由 `yghv_protect_init` `:560` 在 `yghv_protect_fake_init()` 后、`ExInitializeFastMutex`/`RtlZeroMemory(g_protect)` 前调用）：解析 `&g_protect` span 与 `&g_npt`/`g_npt_alt` 的物理页缓存，溢出/零失败保持 not-ready；全局缓存变量位于函数前。`g_npt_alt` 声明已前移到文件顶部（`:11`）以便 init 引用。
- `yghv_protect_page_is_npt`（`:3012`）：只读 `g_npt_pa_ready` 与两个 PA 缓存；未 ready 计 `g_protect_pa_not_ready` 返回 1；无 lazy 解析。
- `yghv_protect_guest_va_to_pa`（`:523`）：保留原签名/返回 0 失败语义与大页公式（已集中在 `yghv_ctx_guest_va_to_pa`），改为委托 bounded guest walker；原 `static yghv_pt_read` 因不再有调用者而删除（避免 `tu_export_check` 的 only-inside-file 静态未用告警；其功能由 `yghv_ctx_guest_va_to_pa` 覆盖）。
- 冷/PASSIVE 的 `MmGetPhysicalAddress` 点保留（`yghv_protect_pa_init` 本身 `:294/:304/:305`，`resolve_va_for :546/:563`，`:1302/:1404` fake/arm，`:2351/:2353/:2534` hook 等），它们不在 `SvHandleVmExit` 可达集（§3 扫描证明）；未新增岛内写/分配。

### 1.4 `hv/features/yghv_guard.c`

- 新增 `static volatile LONG64 g_guard_pa_not_ready`、`yghv_guard_target_cache_t g_guard_target_cache[3]`（bp/frame/view 的 `lo/hi/ready`）与 `g_guard_target_ready`。
- `yghv_guard_state_add` / `yghv_guard_state_pa_init`（`:532/:539`）保持 PASSIVE init 用途与 `MmGetPhysicalAddress`，但不再由 hot 调用；新增 `static void yghv_guard_target_pa_init`（`:586`）在 PASSIVE 解析三张表 VA 的 `[lo,hi]`（溢出/空检测，全部完成后发布 ready）；新增 `int yghv_guard_pa_init(void)`（`:616`，PASSIVE-only，检查 `KeAreAllApcsDisabled()`，初始化 state PA + target PA cache，返回两个 ready 的与）。
- `yghv_guard_state_page`（`:626`）：删除 `yghv_guard_state_pa_init()` 懒调用；`g_state_pa_ready!=1` 时 `g_guard_pa_not_ready++` 返回 1（保守视为 guard state，拒绝 hide）；否则按已缓存 `g_state_objs[]` 比较 + `yghv_protect_page_is_npt/state_page`（均为纯缓存查询）。
- `yghv_guard_state_why`（`:663` 附近）：删除 lazy init；未 ready 返回 0（PASSIVE 诊断位不认领）；其余 bitmask 判定/`protect_state_page`/`page_is_npt` 调用不变。
- `yghv_guard_target_page`（`:716`）：完全删除每次 6 次 `MmGetPhysicalAddress`；未 ready（总或单表）计 `g_guard_pa_not_ready++` 返回 1；否则对固定 3 个缓存 `[lo,hi]` 做页比较；保留 9.364 “PA vs PA、once per table” 语义。
- `yghv_guard_add_va:181`、`yghv_guard_decoy_init:1276`、`yghv_guard_hide_core:1410` 等 PASSIVE 冷点保留（不在 `SvHandleVmExit` 可达集；见 §3）。

### 1.5 `hv/arch/npt_core.c`

- `npt_get_pdpt`（`:591`）/`npt_get_pd`（`:598`）：删除两处 `MmGetVirtualForPhysical` fallback；`p4>=512/p2>=512` 拒绝；只返回 `m->pdpt_va[p4]` / `p4==0 ? m->pd_va[p2] : NULL`；缓存缺失返回 NULL fail-closed。
- `npt_identity_map_range`（`:1022`）：新分配 pdpt/pd 时先写 `m->pdpt_va[p4]=d` / `m->pd_va[p2]=e2`（及 `p4>=512`/`p4!=0` 防越界），后以 `InterlockedExchange64` 发布 `pml4_va[p4].all` / `d[p2].all` 的 present 项；删除 `:1058/:1069` 的 `MmGetVirtualForPhysical` fallback，缓存缺失返回 `STATUS_UNSUCCESSFUL` fail-closed。
- `npt_va_to_pa`（`:119`）未改：仍仅 PASSIVE init/identity_map/split_2mb 使用，`SvHandleVmExit` 可达集无调用者；`npt.h` 未改（EBECD426…）。ARCH-01a/b/c reader/writer/GATE/registry/cleanup 逻辑未触碰。

### 1.6 `hv/main.c` 初始化接线

- 在 `npt_init`/`yghv_npt_map_ram`/`npt_reserve_init` 后（`main.c:5773-5789`）新增 PASSIVE 块：取 `g_npt.pml4_pa`/`g_npt.pml4_va[0]` 的 PFN PA 作两个 probe PA，用 `MmGetVirtualForPhysical(pa_a/pa_b)` 在 **PASSIVE init** 取得其 direct-map alias VA（仅此处冷路径使用；失败不发布），调用 `yghv_ctx_dm_init(dm_va_a, pa_a, dm_va_b, pa_b)`；失败的返回值忽略但 cache 保持 invalid，hot 路径 fail-closed。
- 在 guard decoy 初始化之后（`main.c:5851-5852`）调用 `yghv_guard_pa_init()`；`yghv_protect_pa_init` 由既有 `yghv_protect_init`（`main.c:5668` 调用）内部执行；这些都在 `YghvHvEntry`/VMRUN 启动前（`main.c:6005`）。
- 说明：`main.c` probe 的 `MmGetVirtualForPhysical` 是 PASSIVE init 冷点（不在 island/VMEXIT 可达集）；设计说“现有 MmGetVirtualForPhysical 不能做热路径”，此处仅用于在 PASSIVE 发现 direct-map alias 以构造 base 验证，之后的岛内读取全部走纯范围校验+plain load，不再调用任何 MM 翻译。

## 2. 备份与最终哈希

备份目录 `work/m4-arch02a/backup/`（修改前 SHA-256）：`yghv_hv.cpp.bak` 2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22；`npt_core.c.bak` 74E30E3E0A1366C848C4345109B8EE0800822EAA22B1D5D2A0D5FB801F5F58A5；`npt.h.bak` EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B；`protect.c.bak` C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C；`yghv_guard.c.bak` C8F449AC8827F2FB1D2F83368066FC30947B7A592C841121DE2510B24026818E；`mem_island.c.bak` 95D3E8A09724EE8065525EB42F0D9A32FE3976CA21BBC9CC773B8EBD7C3D321C；`mem_island.h.bak` 1604712CC4A64F24BF20A5A261C41854F6371CAC777D86389AB4721C3F08F402；`main.c.bak` 9937C29D7B777ABD7A36AE63AC7A09E2E413A35101D1C79A332FAFD51A9BFDF4；`control_device.c.bak` BBC476644A7E0AC883A7DD8E9A2862407734A8406C23DB95FED84A2467D2D107。

最终工作文件：`yghv_hv.cpp` `2FF21F79F09935280F85E4B8DAB32D9B4BFD0C36AE2747A5F3E6C795ABF125FA`（9452 行）；`npt_core.c` `6C06215CAFB2C7379735250DA9B2B4812E9D2922C94590B70FBD8C50E563E32B`（1985 行）；`npt.h` 未变 `EBECD4268DFCEE29193C7B0ED30542E6923FA74A501A0B0EC3F2E83A9C85FE0B`；`protect.c` `44DDF5117AB79ADCA9A79048200800A4A38FC3F9B6F4EE42AA40D62F638BF4D9`（3023 行）；`yghv_guard.c` `008369CE2BA0BE824D1E6EA8541455BC563E3208DE60F8053430395A669E45B5`（1861 行）；`mem_island.c` `0E7070D46D43F792D218211DA1D86E841B30DB2B34A3366A07B0D6C9E828FBDB`（449 行）；`mem_island.h` `084211D3234DFE29B268A82A613C1F7CB15A2F71DE169218746A6A35EA1A592F`（102 行）；`main.c` `D707EA4DE0237D8871DB620763F39055C4168DDE9CDB2003D61CC548D408B69B`（6315 行）。未改 `tests/`、docs、构建脚本、`control_device.c`、`yghv_pt.c`。

## 3. 验证证据

- **离线模型全部 EXIT 0**：`m4/context_cache_model.py` → `RESULT: ALL CHECKS PASSED`（输出 `work/m4-arch02a/model-context_cache_model.py.txt`，SHA-256 `518142700723BB2BBF78BA7075D7561C48D3008F4B3BF343CE6E795D25BEA275`；19/19 read corpus、7/7 guest walk、3/3 old counterexamples caught、CR/NPF event pass、fuzz 5000 rounds/0 violations/mm_calls=0）；`m2/cr_decode_model.py` → `CR_DECODE_CORPUS pass=10 fail=0`；`m2/island_range_model.py` → `ISLAND_RANGE_CORPUS pass=11 fail=0`；`m4/retire_model.py`、`registry_model.py`、`reserve_model.py` → 均 `RESULT: ALL CHECKS PASSED`（输出哈希见 `work/m4-arch02a/model-*.txt`：cr `8814E5EA…`、island_range `CF611F33…`、retire `997F3375…`、registry `B74E0925…`、reserve `05063F9C…`）。模型文件未改。
- **编译**：`clang-cl /Werror` 独立编译 `mem_island.c`、`protect.c`、`npt_core.c`、`yghv_guard.c`、`main.c` 均 exit0；`yghv_hv.cpp` 由 **MSVC `cl.exe` `/kernel /O2 /std:c++17`**（build.bat 的实际编译器）独立编译 exit0（clang-cl 因既有 `intrin.h`/`ntifs.h` 与内核头顺序冲突报错，不是本次改动；build.bat 本来用 MSVC 编 `yghv_hv.cpp`）。完整默认构建编译/链接成功。
- **全源调用图**（`python m2/full_callgraph_scan.py`，去注释静态近似）：`total functions parsed: 1008`、`reachable from SvHandleVmExit: 126`；hazard 命中仅 `SvHandleVmExit -> ['KeBugCheckEx','KeLowerIrql','KeRaiseIrqlToDpcLevel','__svm_stgi']`（显式 fatal/退出协议保留）；`non-Sv* reachable callers of MmGetPhysicalAddress/MmGetVirtualForPhysical:` 为空。输出 `work/m4-arch02a/final_full_callgraph.txt`。说明：`entry_api_scan.py` 不剥注释，会把 `SvHandleCpuid` 旧注释里的 `MmGetPhysicalAddress` 误报；以 full scan + 源码实读为准。
- **静态门禁最终全部 exit 0**（日志 `work/m4-arch02a/t30-final-*.log`）：`island_alloc_check` PASS（0/88 allocation sites，138 island funcs）；`island_write_check` PASS（195 write sites，138 island funcs）；`irql_contract_check` PASS；`passive_api_check` PASS（11 PASSIVE API sites none reachable from VMEXIT，138 island/781 PASSIVE）；`island_entry_check` PASS（138 island funcs，**55 doors**，baseline 42，budget 60）；`eol_check` PASS；`source_citation_check` PASS（128 citations / 127 resolved / 1 [HIST] / 28 fenced）。
- **门禁 door 变化（如实报告）**：t27 为 57 doors；本次为 **55 doors（预算 60，未修改检查器/预算；captain 已预先批准 57→60，实际未用到新增额度）**。新增被计入口（2 个）：`yghv_ctx_phys_check <- yghv_island_write`、`yghv_ctx_phys_read <- yghv_island_read`；无宏或 `__forceinline` 隐藏，所有调用点为显式直接调用。当前完整 doors 列表见 `work/m4-arch02a/doors_after.txt`（诊断副本 `island_dump.ps1` 只读运行，仅改输出预算以便打印清单；正式门禁 PASS）。注：完整扫描脚本 `work/m4-arch02a/list_doors.py` 的解析与官方 `island_entry_check.ps1` 略有差异，报告 door 数均以官方脚本输出 55 为准。
- **默认构建**：
  - 首次尝试 `BUILD_ID=20261220_092133` 在编译前被 `source_citation_check` 拦下（`HANDOFF.md:2900`、`PLAN.md:243` 引用因精简/改动漂移为空行）；已交精确清单给 captain/records，t33 完成 docs 行号同步（`work/m4-arch02a/docs_drift_latest.txt`；t33 报告 `M4-ARCH-02a-citation-sync.md`）后 citation PASS，未由本任务改 docs/检查器。
  - 最终成功构建（干净环境清空 `YGHV*`，`logs/run_build729.ps1` 后台作业 `pwsh-c5af3b8cef5b4026`）：**`BUILD_ID=20261220_095142`**（开始 09:51:42），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
  - **最终镜像** `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926`**，**335,232 字节**（较 t27 `1E270791…`/329,088 增加 6,144 字节；测试签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`）；map SHA-256 `D61170F7AF25CC66F1B15B0CAE4FD25C313E79C46F4EBB3D13ABC7BFFA22D0F0`（253,064 字节）；`artifact_manifest.json` 同步（副本 `work/m4-arch02a/t30-artifact_manifest_final.json`）。
  - **部署镜像未触碰**：`C:/yghv_pa.sys` 仍为基线 `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`（329,088 字节，t27 候选）；`yghvpa` `STOPPED`。未部署、未 `sc start`/`sc stop`、未 commit/push、未改 `.gitignore`。
- 证据归档 `work/m4-arch02a/`：`t30-build_729_final.log`（SHA-256 `C22034CC82A891CC5E776510ECA2116C8E54AA845A88B3C0C497D0D98A1C8225`）、`t30-build_729_final.raw.log`、`t30-build_key_lines.txt`、`t30-artifact_manifest_final.json`、`model-*.txt`、`t30-final-*.log`、`gate-*.ps1.log`、`backup/*.bak`、`docs_drift_latest.txt`、`final_full_callgraph.txt`。

### 3.1 新行号 / docs 同步清单（t33 已同步；供 t31/t34 复核）

最终文件行数/哈希见 §2；t33 已按最新清单更新 `docs/PLAN.md:242-245` 与 `docs/HANDOFF.md` 27 处 live 引用（`source_citation_check` PASS，128/127/1 HIST）。主要最终锚点：

| 文档项 | 最终位置 | 语义 |
|---|---|---|
| `PLAN.md:242` | `npt_core.c:1166` | `npt_split_2mb_to_4kb` 定义 |
| `PLAN.md:242` | `protect.c:2256`、`main.c:5903` | hook 路径 / NPT test split 调用 |
| `PLAN.md:243` | `npt_core.c:1267` / `:1071` / `:1349-1361` / `:1673` | merge / identity map 写 / desired_large+CAS（`:1360-1361` CAS）/ set_page_perm（large CAS `:1684-1690`） |
| `PLAN.md:244` | `yghv_hv.cpp:6731`、`main.c:5953`、`protect.c:406-409` | ASID 注释 / control init 失败 / fake_alt_active |
| `PLAN.md:245` | `yghv_hv.cpp:5108`、`:5377` | INVLPGA 两处（注释/行号按 t33 清单） |
| `HANDOFF.md` | `npt_core.c:866`、`:250`、`:471-539`（未漂移）；`:1544-1552`、`:1267`（漂移已改） | 9.381b 注释 / g_npt_res / reserve topup / page_is_large / merge |
| `HANDOFF.md` | `protect.c:2526`、`:1961`；`main.c:5953`；`yghv_hv.cpp:7007` 等（t33 更新） | MmGetPhysicalAddress(page_pa) / hook stub / control init 失败 / vmcb 源 |

完整 old→new 映射：`work/m4-arch02a/docs_drift.py` / `docs_drift_latest.txt`（相对备份 76 处引用，56 处 shifted；最终源码以 t33 同步后哈希为准）；t33 报告 `plans/architecture-improvement/reports/M4-ARCH-02a-citation-sync.md`。`HANDOFF_NEXT_SESSION.md` 的 fenced 旧 `protect.c:387-392` 不阻断 citation，按 t33 说明留 t34 更新。

## 4. 行为/语义保持与退化路径

- **保留**：`SvHandleVmExit` 签名/返回 BOOLEAN/asm ABI；VPD/VMCB/GUEST_CONTEXT 布局与 static_assert（含 `HostStackLayout.GuestVmcbPa` VPD+0x5FD0）；`__svm_vmload(guestVmcbPa)`→`_disable()`→`__svm_stgi()`→EFER/RFLAGS 顺序；CR-write 的 DecodeAssist 优先、`[REX] 0F 22 /r`、RSP 源拒绝、`ExitInfo1` 硬件 fallback、CR3/CR4/Padding1/fake-alt/NCr3/TlbControl/Rip=NRip 顺序，且 CR 路径不写 Cr2/EventInj；NPF DENY 的 `haveGva=(dReason==0)`、`Cr2=haveGva?gva:0`、`ec=ExitInfo1 bits P/W/U` 或失败 `ec=0x2|0x4`、`EventInj=(1<<31)|(3<<8)|(1<<11)|0x0E|(ec<<32)` 原构造、`g_yghv_hvLastProtectHit=gpa` 与 deny ring 4-slot 写入顺序（未改 NPF 分支）；其他 NPF ALLOW EventInj 未改；NPT reader/writer/GATE/registry/cleanup（ARCH-01a/b/c）未改语义。
- **退化路径（fail-closed，不猜地址/不回退 MM）**：direct-map cache 未发布/边界失败时 `yghv_ctx_phys_read` 返回 0：CR-write 自取指 n=0 → 原有 `ExitInfo1` 硬件 gpr fallback（guest CR 模拟继续，除非硬件字段本身非法才走原 fatal）；NPF `HvDecodeStoreGva` 路径 PT 读/指令读失败 → reason 11-14/16/4 等非零 → 原 `haveGva=0/Cr2=0/ec=0x6` fallback；`SvHandleExceptionBp/Db` 的 `yghv_protect_guest_va_to_pa` 返回 0 → 调用者原有 gpa=0/arm-time 兜底逻辑（未改）；NPT `npt_get_pdpt/pd` 缓存缺失返回 NULL → 既有 NOT_FOUND/0/miss 路径；guard/protect PA cache 未 ready：`state_page/page_is_npt/target_page/protect_state_page` 保守返回 1 并计 `g_guard_pa_not_ready`/`g_protect_pa_not_ready`（拒绝 hide，不影响正常已 ready 路径）；`state_why` 未 ready 返回 0；`yghv_guard_pa_init`/`protect_pa_init` 失败在 load 期间由 `g_entry_ledger`/trace 既有路径继续（未引入新的 DriverEntry 失败码；若需要更严格可随后续任务调整）。
- **计数器**：`mem_island.c` 新增 `g_ctx_reads/g_ctx_refusals/g_ctx_walk_failures/g_ctx_init_failures`（`yghv_island_stats` 输出新字段，旧字段保留）；`protect.c` `g_protect_pa_not_ready`；`yghv_guard.c` `g_guard_pa_not_ready`；均为 static 诊断计数（无新 IOCTL 输出）。`g_island_reads/writes/refusals/probes` 语义保留（legacy read/write 成功计数；ctx 读计数另计）。
- **不在本次范围**：真实硬件直接映射覆盖率/内存加密/隔离帧验证、弱内存/并发形式证明、TLB shootdown、硬件 A/D 位并发、其他非可达的 MmGet* 冷点（prepare/init/IOCTL/selftest）、性能实测。

## 5. 限制与已知未决

1. **无实机**：只做静态/模型/编译/默认构建；新镜像 `95A91050…` 未部署，`C:/yghv_pa.sys` 仍 `1E270791…`（329,088 字节），`yghvpa STOPPED`。
2. **direct-map 初始化依赖**：`yghv_ctx_dm_init` 依赖两个 PASSIVE direct-map alias probe（main.c 用 `MmGetVirtualForPhysical` 取 `g_npt` PML4/PDPT 页的 alias）与 `MmGetPhysicalMemoryRanges()` 的 RAM 列表；若 probe 失败/返回 NULL、RAM 区间超过 32、probe 页不在 RAM、或 base+max_phys 回绕，cache 保持 invalid，所有热 direct-map 读 fail-closed（见 §4 退化）。实际 Windows direct-map 是否覆盖目标 GPA（如 NPT identity 范围中的全部 RAM）需实机确认。
3. **RAM 上限**：固定 `YGHV_CTX_MAX_RAM_RANGES=32`；`MmGetPhysicalMemoryRanges` 返回区间超过 32（含未合并前）时不发布（`g_ctx_init_failures++`）。当前测试机 RAM 区间数未知，需实机验证 `yghv_island_stats` 的 ram_ranges/init_failures。
4. **CR 取指跨页**：`yghv_ctx_read_guest_linear` 支持最多跨 2 个 guest 页的 8 字节读取；若第二页表遍历/直接映射读失败，整次返回 0 并走硬件 `ExitInfo1` fallback（不返回部分字节）；这与旧 `MmGetVirtualForPhysical` 可能跨物理页读取不同，属于设计的 fail-closed 差异。`HvDecodeStoreGva` 15 字节路径沿用 `rip&0xFFF>0xFF0` 拒绝页边界（原语义），`ctx_phys_read(...,15)` 要求单页内。
5. **`yghv_guard_pa_init()` 在 `yghv_guard_decoy_init()` 后调用**：若 decoy 分配失败，`g_guard_target_pa_init` 仍能缓存 bp/frame/view 表 PA，state_page 的 decoy 相关只读缓存来自 `g_guard_state_pa_init`（`g_decoy_pa` 可能为 0，与原逻辑一致）；返回 0 不改变 DriverEntry 流程。`protect_pa_init` 在 `RtlZeroMemory(g_protect)` 前计算 `&g_protect` span，地址/大小稳定。
6. **`yghv_guard_state_why` 未 ready 返回 0**（PASSIVE 诊断），而 `state_page/target_page/protect_state_page/page_is_npt` 未 ready 返回 1（保守拒绝）。正常 load 初始化完成后（guard_pa_init/protect_pa_init）ready=1；若初始化失败 these conservative returns 可能使 hide 一律拒绝/状态诊断全 0，需记录为 fail-closed。
7. **`yghv_island_read/write` legacy**：仍非岛内（`yghv_island_read` 只在 control PASSIVE 使用；`yghv_island_write` 仅 host/PASSIVE 自检）；二者通过 `yghv_ctx_phys_check/read` 的同一 RAM/边界规则分块（<=16B/页内）。`yghv_island_write` 不是安全边界用于岛内写；未新增任何岛内写。`yghv_island_read`/`yghv_ctx_phys_check` 成为 island function 后，`island_write_check` 仍 PASS（195 write sites none reachable），因为它们只做普通 volatile 写（回填调用者 dst）而非 Mm/MDL 写 API。
8. **未改 `npt.h` / `npt_core` reader 状态机**：npt_core.c 净减 1 行（`npt_get_pdpt/pd` fallback 删除 + `identity_map_range` 发布次序调整），所有 NPT 热路径现无 `MmGetVirtualForPhysical`；`npt_va_to_pa` 仍为 PASSIVE cold（`SvHandleVmExit` 可达集无 caller，full scan 证明），未移除。
9. **诊断/性能**：reader enter 256 槽扫描、reclaim 512 槽扫描仍按 ARCH-01c；本次 `ctx_phys_read` 逐字节 volatile 读（<=16B）+ RAM 线性扫描（<=32 区间）未实测延迟；`MmGetPhysicalMemoryRanges` 仅在 load PASSIVE 调用。

## 6. 交付文件索引

- 源码：`YuanGuardHV/hv/common/mem_island.h`、`hv/mem/mem_island.c`、`hv/protect.c`、`hv/features/yghv_guard.c`、`hv/arch/yghv_hv.cpp`、`hv/arch/npt_core.c`、`hv/main.c`；`hv/common/npt.h` 未改。
- 备份/证据：`work/m4-arch02a/backup/*.bak`；`work/m4-arch02a/t30-build_729_final.log` + `t30-build_key_lines.txt` + `t30-artifact_manifest_final.json`；`work/m4-arch02a/model-*.txt`；`work/m4-arch02a/t30-final-*.log`；`work/m4-arch02a/final_full_callgraph.txt`；`work/m4-arch02a/docs_drift_latest.txt`；`work/m4-arch02a/doors_after.txt`。
- 本报告：`plans/architecture-improvement/reports/M4-ARCH-02a-context-impl.md`。

## 7. t35 实机事故与修复（ARCH-02a 镜像 95A91050… 部署后重启）

- 日期：2026-12-20（本地）；任务 t35（attempt 1，attempt_id dbd6f285-006b-4e37-84be-fc0cd621fc69）。
- 事故证据（captain 保全，`work/device-arch02a/`）：镜像 `95A910502E6D5D05FB7BE5E7DC988B2F0A7B361B1BD679B726DCAC806465C926` 约 10:15 部署后非正常重启；`arch02a-crash.progress.log` 末三行 `hv core thread returned: idx=1`、`status=0`、`idx=0x6`；`arch02a-events.txt` 显示 6008 于 10:14:46 意外关闭；无 1001/新 dump。captain 已恢复 bin 与 `C:/yghv_pa.sys` 到 ARCH-01c `1E270791…`/329,088。
- t35 当时的根因假设（后来被 t39 实机 trace 否定）：`mem_pa.c` 9.321 实测 direct map 不覆盖所有 RAM 帧（高帧 base+PA 触发 0x50），t30 的 `yghv_ctx_phys_check` 仅校验 RAM 区间未校验映射；因此在 `mem_island.c:231-242` 增加 `MmIsAddressValid(va)` 与 `MmIsAddressValid(last)` 双检查（WDK `_IRQL_requires_max_(DISPATCH_LEVEL)`，纯 PTE 检查，DISPATCH/GIF=0 可调用）。**注意：该假设已被 t39 的 `ctx dm init rc=0/ready=0/base=0` 证据推翻，见 §8。**
- t35 在 `main.c` 增加 PASSIVE trace（`ctx dm called/init rc/ready/base/ram ranges/max phys/init failures`）并 include `common/mem_island.h`；其余 ARCH-02a 改动保持。
- t35 备份：`work/m4-arch02a/backup/mem_island.c.t35pre.bak`（0E7070D4…，449 行）、`main.c.t35pre.bak`（D707EA4D…，6315 行）、报告 `t35pre.bak`。
- t35 验证/构建：六模型全 EXIT0；`clang-cl /Werror` mem_island/main exit0；静态门禁全 exit0（island_entry 55 doors/budget60）；t36 同步 main.c +17 行漂移后 `BUILD_ID=20261220_105450`，`BUILD_EXIT=0`，镜像 `7653CE83B3692BCA0462004269FA4BBA4F38513ABA2921C4A032518C94500D66`/335,232 字节，map `E545B357…`；部署镜像 `C:/yghv_pa.sys` 仍 `1E270791…`/329,088，`yghvpa STOPPED`。t35 未部署/未 commit。
- t35 最终文件哈希：`mem_island.c` AE57BCF7…（463 行）、`mem_island.h` 96BC2778…（105 行）、`main.c` 206363AF…（6332 行）；其余 t30 文件未变。


## 8. t39 二次崩溃复盘与修复（ARCH-02a 镜像 7653CE83… 实机重启）

- 日期：2026-12-20（本地）；任务 t39（attempt 1，attempt_id 7494fa43-f9ec-4f67-b3c3-4d7aeb452340）。
- **实机 trace（captain 保全）**：第二次实机镜像 `7653CE83…` 约 11:10 重启（boot 11:10:14、6008；`work/device-arch02a-fix/arch02a-fix-crash.progress.log`）；新 trace 给出：`ctx dm called=1`、`ctx dm init rc=0`、`ctx dm ready=0`、`ctx dm base=0`、`ctx dm ram ranges=0`、`ctx dm init failures=1`。即 `yghv_ctx_dm_init` 失败、缓存 valid=0，**所有 `yghv_ctx_phys_check` 在 valid!=1 时提前返回 0；崩溃与 direct-map plain load/MmIsAddressValid 覆盖无关，t35 的 direct-map 假设被排除**。
- **新根因链**：缓存无效 → `yghv_ctx_fetch_cr_bytes` 在 DecodeAssist 为 0 时永远返回 0 → 每次 CR3/CR4 写都落到硬件 `ExitInfo1` 回退；t30 回退实现只解码 `gpr=(e1>>6)&3` 的 RAX/RCX/RDX/RBX 与 bit63 时 `8+((e1>>8)&3)` 的部分 R8–R11，当源寄存器为 RSI/RDI/R12–R15 等会读错寄存器 → 写入错误 CR3/CR4 → guest 立即三重故障/复位（无 dump），与两次重启现象吻合。ARCH-01c 旧路径走自取指 + `yghv_protect_guest_va_to_pa`（旧 `yghv_pt_read` 经 `MmGetVirtualForPhysical`）是已实机可用实现。
- **修复（回到 ARCH-01c 可用热路径）**：
  - `hv/arch/yghv_hv.cpp`：整体回退到 `work/m4-arch02a/backup/yghv_hv.cpp.bak`（SHA-256 `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`，9437 行）。t30 对该文件的全部改动已回退：mem_island extern、bounded `HvReadGuestPt`/`HvDecodeStoreGva`、`yghv_ctx_fetch_cr_bytes`、CR-write 自取指替换、vmload 缓存 PA 替换；CR 自取指恢复旧 `yghv_protect_guest_va_to_pa + MmGetVirtualForPhysical` 路径，ctx 无效时不再落入不完整硬件回退。
  - `hv/protect.c`：整体回退到 `backup/protect.c.bak`（`C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C`，3028 行）：恢复 `yghv_pt_read`（`MmGetVirtualForPhysical`）与 `yghv_protect_guest_va_to_pa` 旧实现；t30 的 `yghv_protect_pa_init`/state_page/page_is_npt PASSIVE cache 改动一并回退（恢复旧 lazy 缓存，保守求稳）。
  - `hv/features/yghv_guard.c`：整体回退到 `backup/yghv_guard.c.bak`（`C8F449AC8827F2FB1D2F83368066FC30947B7A592C841121DE2510B24026818E`，1848 行）：恢复旧 `state_page/target_page` lazy `MmGetPhysicalAddress` 实现（t30 的 target PA cache 一并回退，保守求稳）。
  - `hv/main.c`：移除已不存在的 `yghv_guard_pa_init()` 调用（首次重建 `BUILD_ID=20261220_112858` 因此报 LNK2019 `yghv_guard_pa_init`，函数在回退后的 guard.c 中不存在）；最终 6340 行。`yghv_protect_pa_init` 也随 protect.c 回退而移除。
  - `hv/arch/npt_core.c`：**保留** t30 的 NPT 改动（`6C06215CAFB2C7379735250DA9B2B4812E9D2922C94590B70FBD8C50E563E32B`，1985 行：npt_get_pdpt/pd 只用缓存 VA 无 MmGet fallback、identity_map 先缓存后 present 发布）。未发现它与两次崩溃相关；静态门禁全过。
  - `hv/mem/mem_island.c` / `.h`：保留 t35 的 `MmIsAddressValid(va/last)` 覆盖检查；新增 t39 诊断：`g_ctx_init_fail_stage`（1..18，每个失败检查点，成功重置 0；getter 进 `yghv_island_stats_t.init_fail_stage`、reset 清 0），保留 legacy host API；因热路径已回退，目前仅作为未来诊断缓存，无热调用者。
  - 说明：t30 的“GIF=0 热路径零 MmGet*”目标在本次回退后**不再成立**（full_callgraph 再次列出旧 hazards，见 §8.2）；该项需后续新设计（先查明 init 失败、提供可用替代后再移除旧路径），本报告不声称 ARCH-02a 已达成无 MM 热路径。
- **init_fail_stage 编号表**（`mem_island.c`）：1=probe 参数有 0；2=`base_a != base_b`；3=base 非页对齐；4=base 不在 canonical 高半区 (<0xFFFF800000000000)；5=pa_a_page+base 溢出；6=pa_b_page+base 溢出；7=probe VA A != base+PA A；8=probe VA B != base+PA B；9=`MmGetPhysicalMemoryRanges()` 返回 NULL；10=range BaseAddress 负/bytes<=0；11=range 溢出；12=读到零区间（n==0）；13=超过 32 区间未终止；14=合并时 m 超上限；15=合并后 n==0 或 >32；16=`tmp[i].hi + base` 会回绕；17=probe 页未落在 RAM 区间/found_a/b 失败或 max_phys==0；18=max_phys+base 会回绕。
- **main.c 扩展 trace（PASSIVE，仅在 init 调用后）**：新增 `ctx dm init fail stage`、`ctx dm probe pa a`、`ctx dm probe va a`、`ctx dm probe pa b`、`ctx dm probe va b`、`ctx dm base a derived`、`ctx dm base b derived`、`ctx dm ctx refusals`；base derived 用 `(va&~FFF)-(pa&~FFF)` 在 main 内计算，可直接看出两 probe 是否给出同一 base / `MmGetVirtualForPhysical` 返回的 alias 是否线性。

### 8.1 t39 备份、最终文件与构建

- 新备份（不覆盖旧 .bak）：`work/m4-arch02a/backup/{yghv_hv.cpp,protect.c,yghv_guard.c,npt_core.c,mem_island.c,mem_island.h,main.c,M4-ARCH-02a-context-impl.md}.t39pre.bak`（t35 状态：yghv_hv.cpp.t39pre.bak 2FF21F79…、protect.c.t39pre.bak 44DDF511…、yghv_guard.c.t39pre.bak 008369CE…、npt_core.c.t39pre.bak 6C06215C…、mem_island.c.t39pre.bak AE57BCF7…、main.c.t39pre.bak 206363AF…）。
- 最终源码：`yghv_hv.cpp` 2C069A6E…(9437)、`protect.c` C45994F4…(3028)、`yghv_guard.c` C8F449AC…(1848)、`npt_core.c` 6C06215C…(1985)、`mem_island.c` `891C0C968B6CDEAF43A6035FBB3D64AD9FD7CC28B202D5D0458838E121E60B58`(475)、`mem_island.h` `CBB349FFB15DFD0BF980C0D39302441CCE766E533A8460D5916FC1FDF319C57C`(106)、`main.c` `A607EA3B67866D454B9876E570BB58A843B082FB3F490E53BA5A83B393AC3477`(6340)。
- 六模型全 EXIT 0：`context_cache_model` `RESULT: ALL CHECKS PASSED`（19/19 + 7/7 + 3/3 + fuzz5000）；`cr_decode` 10/0；`island_range` 11/0；`retire/registry/reserve` 全 PASS（输出 `work/m4-arch02a/t39-model-*.txt`）。
- 静态门禁全 exit 0（`work/m4-arch02a/t39-final-*.log`）：`island_alloc_check` PASS（0/88，139 funcs）；`island_write_check` PASS（195）；`irql_contract_check` PASS；`passive_api_check` PASS（139 island/778 PASSIVE）；`island_entry_check` PASS（139 funcs，**57 doors**，baseline 42，budget 60；回退后比 t30/t35 的 55 多 2，仍在已批准 60 内）；`eol_check` PASS；`source_citation_check` PASS（128 citations / 127 resolved / 1 [HIST] / 28 fenced）。
- 全源调用图（`work/m4-arch02a/t39-full_callgraph.txt`，回退后）：`total functions parsed: 1005`、`reachable from SvHandleVmExit: 127`；hazard 再次包含 `HvDecodeStoreGva/HvReadGuestPt -> MmGetVirtualForPhysical`、`SvHandleVmExit -> MmGetPhysicalAddress/MmGetVirtualForPhysical`、`yghv_pt_read -> MmGetVirtualForPhysical`、`yghv_protect_state_page/page_is_npt -> MmGetPhysicalAddress`、`yghv_guard_state_add/state_pa_init/target_page -> MmGetPhysicalAddress`（与 ARCH-01c 相同，属本次有意回退；不是新引入）。
- **最终干净构建**（后台作业 `pwsh-f9db258fdec04945`，`logs/run_build729.ps1`，清空 `YGHV*`）：**`BUILD_ID=20261220_113508`**（开始 11:35:08），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。镜像 SHA-256 **`84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`**，**334,208 字节**（测试签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`）；map `5E1F3C53D52C262FF74B3DB3AB2514D9F7A4A8329CBB9D4DC46882338FBAFD60`（253,652 字节）；manifest 副本 `work/m4-arch02a/t39-artifact_manifest_final.json`；build log 副本 `t39-build_729_final.log`（SHA-256 `C781236EAFBB01524457DBE029C13EE1AAEA9055B000708CCAD5FE6FB1A7D4FB`）。
- 首次重建 `BUILD_ID=20261220_112858` 在链接时失败：`main.obj : error LNK2019: unresolved external symbol yghv_guard_pa_init`（回退 guard.c 后函数不存在，main.c 仍留 t30 调用）；删除该调用后 main.c 6344→6340，记录/重建后最终 113508 成功。未把失败构建作为交付。
- **部署镜像未触碰**：`C:/yghv_pa.sys` 仍 `1E2707915DB14B523D74D01DA3AA80A2E52953576DD6605FEE22C1014E167B8A`/329,088（ARCH-01c 恢复镜像）；`yghvpa STOPPED`；未部署/未上机/未 sc start|stop/未 commit/push/未改 `.gitignore`/docs/tests/构建脚本。
- **docs 漂移交 records**：回退 `protect.c`/`yghv_hv.cpp`/`yghv_guard.c` 回到 ARCH-01c 行号，t40 已按 `work/m4-arch02a/t39-drift.txt` 同步 PLAN/HANDOFF；`main.c` 因 +12（trace）再 −4（删 guard 调用）净 +8，t40 二次修正 4 处：PLAN.md:242 & HANDOFF.md:2846 `main.c:5928`、PLAN.md:244 & HANDOFF.md:6716 `main.c:5978`；最终 `source_citation_check` PASS。未由 t39 改 docs。

### 8.2 t39 限制/后续

- 本次是**回退恢复可用性**，不是 ARCH-02a 无 MM 热路径的完成：`SvHandleVmExit`（CR 自取指）、`HvDecodeStoreGva/HvReadGuestPt`、`yghv_pt_read`、guard/protect 热路径再次使用旧 `MmGetVirtualForPhysical/MmGetPhysicalAddress`（ARCH-01c 实机工作路径）；后续若继续 ARCH-02a，必须先查明 `ctx_dm_init` 失败原因（用新增 `init_fail_stage`/probe trace）并设计不依赖不完整 CR 硬件回退的切换方式。
- `ctx_dm_init` 失败原因尚待下一轮实机 trace 判读（极可能 `base_a != base_b`，即 `MmGetVirtualForPhysical` 返回的并非线性 direct-map alias；也可能是 RAM 区间校验失败等，stage 编号会区分）。本轮只诊断不修 init。
- `mem_island.c` 的 t35 `MmIsAddressValid` 保留但当前无热调用者；`yghv_ctx_phys_read/guest_va_to_pa` 等新 API 保留在代码/模型中，未再被热路径使用（除 control legacy 自检）；需要后续清理或重新接线。
- `npt_core.c` 保留的缓存改动在静态门禁/构建通过；两次实机崩溃均未指向 NPT 路径。若后续要更保守，可在备份 `npt_core.c.bak`（t27 版）与 `npt_core.c.t39pre.bak`（当前同内容）间回退，但会重新引入 NPT 查表 MmGetVirtualForPhysical。
- 未实机验证新镜像 `84DC9D5B…`；需用户明确确认后才可部署验证。

## 9. t42 实机后回填（captain 事故复盘与 t39 复测，2026-12-20 11:45；记录更新）

- 本文件 §1–§8 为实现/修复时点原文（§8 中“未实机验证新镜像 84DC9D5B… / ctx_dm_init 失败原因尚待下一轮实机 trace 判读”等为 t39 时点状态）。其后 captain 完成两次事故复盘与 t39 复测，报告 `reports/M4-ARCH-02a-context-device-20261220.md`（11:45），证据 `reports/evidence-M4-ARCH-02a-t39-20261220/`（`arch02a-crash.progress.log` 1115B `E4F77DAA…`、`arch02a-events.txt`、`arch02a-fix-crash.progress.log` 1462B `0D7AE414…`、`arch02a-fix-events.txt`、`arch02a-t39-load.progress.log` 2952B `3D260210…`、`arch02a-t39-unload.progress.log` 5013B `7330B7A1…`；原始日志 `work/device-arch02a/`、`work/device-arch02a-fix/`）。
- **实机结论（如实）**：t30 原始镜像 `95A91050…`/335,232 于 ~10:14、t35 修复镜像 `7653CE83…`/335,232（`BUILD_ID=20261220_110239`）于 ~11:09–11:10 两次部署后均非正常重启（系统事件仅 6008，无 1001、无 dump；两次事故均不能 100% 钉死 fault RIP）。t39 实机 trace 证明 `ctx_dm_init` 失败原因就是 `init_fail_stage=2`（`base_a != base_b`：`probe pa a=0xc7b30000 / va a=0xffffb380bb33b000 → derived 0xffffb37ff380b000`，`probe pa b=0xc7b2f000 / va b=0xffffb380bb33e000 → derived 0xffffb37ff380f000`，差 0x4000；`MmGetVirtualForPhysical` 返回的两个 probe VA 不是同一线性 direct-map base 的别名），**§8.2 的“极可能 base_a != base_b”已被实机 trace 证实**；t35 “direct-map 覆盖漏洞/高 PFN 未映射”假设被推翻（`ctx dm called=1, init rc=0, ready=0, base=0, ram ranges=0, max phys=0, init failures=1`，缓存 valid=0，`yghv_ctx_phys_check` 立即返回 0，bounded 读含 `MmIsAddressValid` 在两次实机从未执行）。根因链：init 失败→缓存无效→CR-write 自取指永远失败→全部 CR3/CR4 写入落入不完整硬件 `ExitInfo1` 回退（只解码 RAX/RCX/RDX/RBX 与部分 R8–R11，缺 RSI/RDI/R12–R15）→ 写错 CR3/CR4 → guest 复位。
- **t39 修复实机复测 PASS（正常路径）**：修复后镜像 `84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`/334,208（`BUILD_ID=20261220_113508`，干净默认构建 `BUILD_EXIT=0`、`Build SUCCESS`、`ALL SOURCE/MAP CHECKS PASS`，map `5E1F3C53…`/253,652）于 11:43–11:44 部署 `C:\yghv_pa.sys` 后：`sc start` exit0 达 RUNNING；加载 `npt_init ok`、`reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b30000`、`DeviceName=YuanGuardHV_217cbe2b`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；`yghv_ctl` state/mem-view/mem-engine/mem-bp 全部 exit0；`sc stop` exit0 STOPPED；卸载 reap 12/0、live core threads left=0、invmrun=0、host rsp mismatch=0、`reserve pages left=0x200`、split refusals=0、VPD freed=0xc slots cleared=0xc reason=0、hide live=0、dr hits=0、mem pte*=0、live vpd end=0、DeviceName 移除；boot `2026-12-20 11:10:14` 未变、无新 1001/6008、最新 Minidump 仍 `00:33:55` 旧事件。ctx trace 仍如实为失败诊断：`init fail stage=0x2`、base/ram ranges/max phys=0、init failures=1、ctx refusals=0（缓存未发布、bounded 路径未启用）。最终 `bin==C:/yghv_pa.sys==84DC9D5B…`，`verify_artifact.ps1 -DeployCheck` PASS，manifest `generated_at=2026-12-20 11:44:51 +08:00`，`docs/HANDOFF.md` image-hash 为 `84dc9d5b…`，服务 STOPPED。
- **状态与限制不变**：`ARCH-02` 定为 `partial | device-current`（t42；显示 PART 不计入 ok）——`implementation=partial`（t30/t35 热路径已回退到 ARCH-01c 可用实现，仅保留 `npt_core.c` cached-VA-only 查表 + identity_map cache-before-present，及 `mem_island.c/.h` 有界/诊断基础设施）；`verification=device-current` 只对应 t39 镜像正常加载/运行/卸载通过。ARCH-02a 的 GIF=0 热路径零 MmGet* 目标未达成（`full_callgraph` 再次列出旧 hazards，有意回退）；bounded 路径未启用（init 失败）；两次事故无 dump；弱内存/TLB/硬件 A-D 未涉及。t39 最终源码：npt_core.c `6C06215C…`/1985、yghv_hv.cpp `2C069A6E…`/9437、protect.c `C45994F4…`/3028、yghv_guard.c `C8F449AC…`/1848、mem_island.c `891C0C96…`/475、mem_island.h `CBB349FF…`/106、main.c `A607EA3B…`/6340、npt.h `EBECD426…`/187。
- 记录（t42）：`schema/records.txt`（ARCH-02 → partial/device-current，artifact_id=build_20261220_113508+84DC9D5B…+bin/artifact_manifest.json；TOTAL 计数不变 `ok=8 partial=12 rejected=0 todo=2`——改前 present/static 也显示 PART，预期 `partial=13` 会合计 23≠22，以 validate-plan 为准）、README 新增「M4 执行记录（ARCH-02a 事故与回退…）」并在顶部/§1.2/§7 更新、`docs/HANDOFF.md` 部署口径块更新（image-hash 行由 captain 更新为 `84dc9d5b…`，t42 未改该行，旧口径保留为历史）、`docs/HANDOFF_NEXT_SESSION.md` 重写为 11:57 同步版（109 行）。详见 `reports/M4-ARCH-02a-records-t42.md`。
- **下一步**：ARCH-02a 重新设计/重构——先可靠获取 direct-map base（不要用两个 `MmGetVirtualForPhysical` probe 推同一 base），保持 ARCH-01c 可用热路径，直到 PASSIVE 实机看到 `ready=1/base!=0/ram_ranges>0/init_failures=0/init_fail_stage=0` 后才启用 bounded 读，且不让 CR3/CR4 写依赖不完整硬件 `ExitInfo1` 回退；之后才评估 ARCH-02b/02c；任何新实机测试须另行明确确认。
