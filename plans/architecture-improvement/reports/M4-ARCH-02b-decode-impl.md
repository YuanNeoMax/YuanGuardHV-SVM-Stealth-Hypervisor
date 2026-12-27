# M4 ARCH-02b 实现记录：纯 CR-write 解码核心 + 16 GPR 适配器接入（t46 / fi-impl）

- 日期：2026-12-20（本地）；任务 t46（attempt 2，attempt_id e9ad0dd5-600d-4e12-af71-70727445d121）。
- 依据：`M4-ARCH-02a-redesign.md`、`M4-ARCH-02a-directmap-notes.md`、`M4-ARCH-02b-decode-prep.md`（t46 设计输入）；基线 ARCH-01c 热路径（t39 状态：`yghv_hv.cpp` 2C069A6E…/9437 行，`npt_core.c` 6C06215C…，`protect.c` C45994F4…，`yghv_guard.c` C8F449AC…，`main.c` A607EA3B…，`mem_island.c` 891C0C96…；bin==deployed==`84DC9D5B…`/334,208）。
- 未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`/docs/检查器/构建脚本。

## 1. 实现摘要

### 1.1 新纯解码核心 `YuanGuardHV/hv/common/yghv_cr_decode.h`（129 行，SHA-256 `121C6DFE2B452FC7F6C7D4C0A0A81CE58482901C917C937C89C1CCC0357575E1`）

- header-only、static inline、仅 `<stdint.h>/<stddef.h>`，无全局/分配/锁/等待/翻译或日志调用；未加入 HV_MODULES、未新增 .c/.cpp 翻译单元，build.bat 未改；不新增 `^Sv` 根或岛入口。
- `cr_index_from_exit_code`（`:44`）：仅 `0x10..0x1F` 为 CR 写，返回 `{ok=1,index=0..15}`；读退出 `0x00..0x0F` 及 `0x20/0x90/0x10013` 等拒绝，不再用 `code & 0xF` 误判。
- `decode_cr_write_gpr(bytes,n,exit_code,exit_info1,decode_assists_supported)`（`:55`）：
  - 返回 `yghv_crd_result_t {ok,gpr,via_bytes,status}`；status：`OK_BYTES=0/OK_HW=1/BAD_BYTES=2/BAD_HW=3`。
  - 字节路径：Form A `0F 22 /r`（n>=3，n<=8）或 Form B `40..4F 0F 22 /r`（n>=4）；`ModRM.reg`（bits5:3）必须等于 ExitCode 的 CR 索引；`REX.R=0`；`ModRM.mod` 忽略；`rm=(ModRM&7)|((REX.B)<<3)`，覆盖全部 16 GPR；`rm=4`（B=0）是合法 RSP、B=1 是 R12。
  - 规范硬件 fallback：仅当 `decode_assists_supported!=0` 且 ExitInfo1 `bit63=1`、`bits[62:4]==0`，取 `gpr=bits[3:0]`（0..15）。旧 `bits[7:6]` / `bit63+bits[9:8]` 位段**不再被接受**（其保留位非零会返回 BAD_HW）。
  - 两者皆不可信：`ok=0,status=BAD_HW`，不产生可用 GPR。
- `range_ok(addr,len,win_start,win_size,page_size,allow_cross_page)`（`:105`）：半开区间 `[addr,addr+len)` 必须包含在窗口内；拒绝 len 0/>8、空窗口、page_size 0/非 2 的幂、地址/窗口 64-bit 回绕、越界、未允许时跨页；供自取指页内截短读取做窗口校验。

### 1.2 `hv/common/svm_defs.h`（293 行，SHA-256 `A1A18194AB004CA834DA83BBF61C879D53A80F068E5567EAFC803B84841324DA`）

- 新增 `CPUID_NPT_FEATURE_DECODEASSIST (1 << 7)`（`:46`，CPUID 0x8000000A.EDX[7]）；现有常量未改。

### 1.3 `hv/arch/yghv_hv.cpp`（9461 行，SHA-256 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`）

- `:12` include `common/yghv_cr_decode.h`。
- `:403` 新增 `static volatile UINT8 g_yghv_hvDecodeAssistSupported = 0;`（PASSIVE 写一次，VMEXIT 只读，默认 0 fail-closed）。
- `SvVirtualizeAllProcessors` 在 `SvIsSvmSupported()==FALSE` 检查之后、线程创建之前（`:8770-8775`）执行一次 `__cpuid(cpuinfo, CPUID_SVM_FEATURES)` 并缓存 `cpuinfo[3] & CPUID_NPT_FEATURE_DECODEASSIST`；覆盖两条启动路径（YghvHvEntry 的 SvVirtualizeAllProcessors 调用点）。
- CR-write 适配器块（`case VMEXIT_CR3_WRITE/CR4_WRITE`，当前 `:5520..5672`；去注释后无任何内联 opcode/REX/rm 解码）：
  - `exitCode`、`exitInfo1` 取 VMCB 快照；`ci=cr_index_from_exit_code(exitCode)`；`crIdx=ci.ok?ci.index:(exitCode&0xF)`（防御；switch 正常仅 0x13/0x14）；`rip` 在任何写前保存为 const。
  - 字节取得：`n=NumOfBytesFetched`。`n>0` 时仅在 `n<=15` 复制 `min(n,8)` 字节到 `ib[8]`（`instLen`）；`n>15` 视为损坏计数，不取 DA 字节且**不回退自取指**。`n==0` 且 `curCr3!=0` 时保留原 t39 自取指路径：`yghv_protect_guest_va_to_pa(curCr3,rip)` → `MmGetVirtualForPhysical(pa)`；`va` 非空后用 `range_ok(va64,take,va64-off,0x1000,4096,0)` 校验并以 `take = (off<=0xFF8)?8:(0x1000-off)` 复制页内字节（不跨页盲读；页尾取 3..7 字节交给纯解码器，截断时可由规范硬件字段兜底）。
  - 调用唯一解码核心一次：`d = decode_cr_write_gpr(inst, instLen, exitCode, exitInfo1, g_yghv_hvDecodeAssistSupported)`。适配器不再识别 opcode/REX，不再有任何旧 `bits[7:6]/[9:8]`/`regIdx[4]` 逻辑（源码审计命中 0）。
  - `d.ok==0` 时显式 fail-closed：仅 `HvRecordFatal(exitCode, rip, exitInfo1)` + `KeBugCheckEx(0xE2, 0x20603, exitCode, rip, exitInfo1)` + 防御性 `return guestContext.ExitVm;`；在此之前不写 Cr3/Cr4/Padding1/NCr3/TlbControl/Rip，不调用 fake-alt 副作用，不写 EventInj/Cr2；**不使用 `yghv_fail_degrade(BAD_CR)`**（避免存活丢写/重复退出）。0x20603 在基线中未使用（既有 0x20600/0x20601/0x20602 保留）。
  - `d.ok==1` 时读取源 GPR（全部 16 个）：`d.gpr==4 (RSP)` 读 `VpData->GuestVmcb.StateSaveArea.Rsp`（不读 PUSHAQ 的 -1 占位）；`d.gpr==0 (RAX)` 读 `StateSaveArea.Rax`（避免主机 PUSHAQ 值）；其余 14 个（RCX/RDX/RBX/RBP/RSI/RDI/R8..R15）读 `(&guestContext.VpRegs->R15)[15 - d.gpr]`。
  - 后续行为原序未改：`crIdx==3` → `StateSaveArea.Cr3=newCr`、`HostStackLayout.Padding1=newCr`、fake-alt/NCr3 条件分支与 `TlbControl=1`（当 `yghv_protect_fake_alt_active() && NCr3==yghv_protect_fake_alt_pa()`：`yghv_protect_fake_invpga_armeds(GuestAsid)`、`NCr3=yghv_protect_fake_main_pa()`、`TlbControl=1`）；`crIdx==4` → `StateSaveArea.Cr4=newCr`；其它 index 保留既有 `yghv_sentry_escape`/`HvRecordFatal`/`yghv_fail_degrade(1 BAD_CR)`/`KeBugCheckEx(0xE2,0x20602)` 分支；统一尾 `ControlArea.TlbControl=1; StateSaveArea.Rip=ControlArea.NRip`。CR 路径不写 Cr2/EventInj；ABI/asm/VPD/VMCB/GUEST_REGISTERS 布局未改。

## 2. 备份与最终文件

- 备份 `work/m4-arch02b/backup/`：`yghv_hv.cpp.bak` `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22`（9437 行）；`svm_defs.h.bak` `62371CFDC60B558BE6EC44F16B44422F9241364021ED86F4EB88D33E577107BB`（292 行）；`cr_decode_model.py.m2.bak` `CDF95D74BDB8A946F35A6F85F0ABBD4BC018C9F35D7AC24AC12CB25C5D9B022A`（旧 m2 模型未改）。
- 最终源码：`yghv_hv.cpp` 9AB1A151…（9461 行）；`yghv_cr_decode.h` 121C6DFE…（129 行，新文件）；`svm_defs.h` A1A18194…（293 行）。其余 t39 源文件未动（`npt_core.c` 6C06215C…、`protect.c` C45994F4…、`yghv_guard.c` C8F449AC…、`main.c` A607EA3B…、`mem_island.c` 891C0C96…、`mem_island.h` CBB349FF…、`npt.h` EBECD426…）。

## 3. 离线模型与测试

- 新增 `plans/architecture-improvement/m4/cr_decode_model_v2.py`（SHA-256 `E3C7307B3EF8B2C1AD7DD12D0DBACE5AC9CC7AD2DC161A8FE33BDD6BDF5B9755`），输出 `work/m4-arch02b/cr_decode_model_v2_output.txt`（SHA-256 `827C5BCADE1035C63279A6FF410F43B2E8211229302295CED29679C5B41321CF`）：**`ARCH02B_CR_DECODE_V2 pass=208 fail=0`**，EXIT 0。
  - T1 全 16 GPR × CR3/CR4 字节解码与适配器哨兵取值（32 组）；T2 REX.B/W/REX.R/mismatch 边界；T3 RSP 字节(0F 22 E4/0F 22 DC)合法且适配器读 StateSaveArea.Rsp 非占位，REX.B+rm4=R12；T4 RAX 取 StateSaveArea.Rax（非主机 PUSHAQ 值）；T5 exit_code 写范围/非写拒绝；T6 DecodeAssist 计数（0 自取指、1..7 精确、8..15 截 8、>15 不取字节不自取指）、字节优先于自取指/硬件、DA 字节失败不回退自取指、`decode_assists_supported=0` 行为；T7 NULL/n=0/截断/坏 opcode/n>8 失败，合法硬件可兜底；T8 规范硬件 0..15 全覆盖（含 RSI/RDI/R12–R15），旧 `bit63|(2<<8)` 拒绝；T9 硬件无效（bit63=0、保留位非零、DA 不支持）及非写退出拒绝；T10 字节优先于硬件；T11 失败零状态写（Cr3/Cr4/Padding1/NCr3/Tlb/ Rip/NRip/EventInj/Cr2 哨兵不变、fake-alt 调用 0、fatal=1/abort=0x20603、GPR 未读），CR3/CR4 成功写顺序与 fake-alt 分支顺序；T12 range_ok 边界（len/空窗/page_size/回绕/越界/跨页/64 位溢出拒绝）；T13 页尾自取指 off=FF8 读 8、off=FFD 读 3（3 字节 Form A 可解、4 字节截断走规范硬件）、range_ok 失败无字节不写；T14 状态元组与失败不读 GPR、RSP/RAX 变异哨兵。
- 旧模型回归：`m2/cr_decode_model.py` 仍 **`CR_DECODE_CORPUS pass=10 fail=0`**（历史 10 语料，含其旧位段/RSP 期望；未改，见 §6 说明）；`m2/island_range_model.py` pass=11 fail=0；`m4/context_cache_model.py`、`retire/registry/reserve` 均 EXIT0 PASS。输出 `work/m4-arch02b/old_m2_cr_decode_output.txt`、`m-*.txt`。
- `clang-cl /Werror`/MSVC 编译：`yghv_hv.cpp` 用 MSVC `cl.exe /kernel /O2 /std:c++17` 独立编译 exit0（含最终 `return` 行；`MSVC_FINAL_EXIT=0`）；完整干净构建编译/链接成功。

## 4. 静态门禁与默认构建

- 静态门禁（`work/m4-arch02b/final-*.ps1.log`）全 exit 0：`island_alloc_check` PASS（0/88，139 funcs）；`island_write_check` PASS（195）；`irql_contract_check` PASS；`passive_api_check` PASS（139 island/778 PASSIVE）；`island_entry_check` PASS（139 funcs，**57 doors**，baseline 42，budget 60 — 未新增 door，纯 static inline 头未入图/new root）；`eol_check` PASS；`source_citation_check` PASS（121 citations/120 resolved/1 HIST/27 fenced）；`exit_rip_contract` PASS；`docs_check` PASS（独立运行仅 SKIP counts 文件，构建内两次 pass 带 counts）。
- 干净默认构建（清空 `YGHV*`，后台作业 `pwsh-a3ab78f9e9884176`，`logs/run_build729.ps1`）：**`BUILD_ID=20261220_124011`**（开始 12:40:11），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- 新镜像 `D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` SHA-256 **`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`**，**335,232 字节**（较基线 84DC9D5B…/334,208 +1,024 字节；测试签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`）；map `C9A130635F07AAEA871803B66C2E0053A057289200DB3BDBB15CF5C65A2051D3`（254,865 字节）；manifest 副本 `work/m4-arch02b/artifact_manifest_final.json`；build log 副本 `work/m4-arch02b/build_729_final.log`（SHA-256 `A49C74335BEAB405D98457D4381F2F5CFB770735A59E818D23F1F25FA3FDEFE6`）。
- **部署镜像未触碰**：`C:/yghv_pa.sys` 仍 `84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`/334,208（t39 基线）；`yghvpa STOPPED`。新镜像未部署/未上机；未 `sc start/stop`、未 commit/push。

## 5. docs 行号漂移（已交 records t47 同步）

- 本任务 `yghv_hv.cpp` +24 行（9437→9461）；`svm_defs.h` +1 行无 docs 行号引用；`yghv_cr_decode.h` 为新文件。
- 首次 `source_citation_check` 3 处空行 FAIL：`HANDOFF.md:2782/PLAN.md:245` 的 `yghv_hv.cpp:5092`（新 5096）、`HANDOFF.md:7568` 的 `8877`（新 8901）。完整映射 `work/m4-arch02b/drift.txt`；records t47（`M4-ARCH-02b-citation-sync.md`）已同步 PLAN.md:244 `6716→6731`、PLAN.md:245 `5092→5096`/`5361→5365` 及 HANDOFF 15 处（2765 5356→5360、2782 5092→5096、2785 6716→6731、2793 5097→5101、2821 5356→5360、2833 6716→6731、3146 6196→6211、7337 6992→7007、7567 7255→7270、7568 8877→8901、7569 8615→8630、7600 7094→7109、7601 8712→8727、7662 8924→8948、7663 7988→8003）；围栏/[HIST] 内旧引用按惯例保留。最终 `source_citation_check` PASS（121/120/1 HIST）。未由 t46 改 docs。

## 6. 限制与语义说明

- **旧 m2 语料为什么仍 10/10**：任务要求保留旧 10 语料通过；`m2/cr_decode_model.py` 未改（历史模型，其期望包含旧 `bits[7:6]/[9:8]` 与 `rm==4` 拒绝，且多条向量 ModRM.reg 与 ExitCode CR 不一致），不能作为 02b 规范 oracle；规范新标准以 `m4/cr_decode_model_v2.py`（208/208）和 `yghv_cr_decode.h` 为准，报告明确区分。
- **硬件 fallback 依赖目标 CPU**：`decode_cr_write_gpr` 仅在 `g_yghv_hvDecodeAssistSupported`（CPUID 0x8000000A.EDX[7]）为 1 且 ExitInfo1 bit63=1/bits[62:4]=0 时接受规范硬件字段。该位域来自 AMD APM Table 15-2/KVM/Xen 交叉核对（见 `M4-ARCH-02b-decode-prep.md`），**未在目标机实机采集原始 ExitInfo1 验证**；若目标 CPU 不报告 DecodeAssist，字节路径仍可用，字节失败即 0x20603 bugcheck。绝不能恢复旧部分位段。
- **0x20603 为新增 bugcheck 子码**（0xE2 参数 1 不再是既有 0x20602）：在正常 DecodeAssist 字节或规范硬件可用时不触发；仅在无字节/截断/坏 opcode/CR 不匹配且硬件字段不可信/不支持时 fail-closed。旧 `0x20631` 注释提及的历史子码未沿用（任务/captain 最新输入指定 0x20603；0x20603 在本基线源码未使用）。
- **自取指仍调用 `MmGetVirtualForPhysical`**（t39 受控例外；ARCH-02a 零 MM 目标不因本任务达成）。自取指现在按 `range_ok` 页内截短读取，不跨页盲读；若 `MmGetVirtualForPhysical` 返回 NULL 且 DA 无有效字节，则走规范硬件字段或 0x20603，不再写猜测 CR。
- **DecodeAssist 字节路径窄语法**：只接受 `0F 22 /r` 或 `40..4F 0F 22 /r` 且 ModRM.reg 必须等于 ExitCode CR、REX.R=0；带 66/67/F2/F3/段前缀/LOCK/多前缀/REX.R=1/坏 opcode/截断等字节失败会落到规范硬件 fallback（如可用）或 0x20603；不猜测。`NumOfBytesFetched>15` 视为损坏计数（不取字节、不自取指）。
- **RSP/RAX 源**：RSP 读 `StateSaveArea.Rsp`（PUSHAQ 槽 11 为 -1 占位）；RAX 读 `StateSaveArea.Rax`（PUSHAQ 槽会被主机值覆盖）；这是由 `yghv_hv.hpp` 偏移与 `yghv_hv_x64.asm` PUSHAQ/POPAQ 静态核对得出的映射，未实机执行全部寄存器源。
- **未实机验证**：新镜像 `34038BB4…` 仅是干净构建候选；需用户另行明确确认才可部署验证。未改 `.gitignore`、docs、tests、build.bat、ABI/汇编/VPD 布局；未 `sc start/stop`/commit/push。
- **回退**：恢复 `work/m4-arch02b/backup/yghv_hv.cpp.bak`（2C069A6E…，9437 行）与 `svm_defs.h.bak`（62371CFD…，292 行），删除新增 `hv/common/yghv_cr_decode.h`，即回到 t39/ARCH-01c 基线 `84DC9D5B…`/334,208；m4 v2 模型可保留为离线证据。

## 7. 证据索引

- 备份：`work/m4-arch02b/backup/{yghv_hv.cpp.bak,svm_defs.h.bak,cr_decode_model.py.m2.bak}`。
- 模型：`plans/architecture-improvement/m4/cr_decode_model_v2.py`；输出 `work/m4-arch02b/cr_decode_model_v2_output.txt`（`ARCH02B_CR_DECODE_V2 pass=208 fail=0`）、旧 `old_m2_cr_decode_output.txt`、其它 `m-*.txt`。
- 构建/门禁：`work/m4-arch02b/build_729_final.log`、`artifact_manifest_final.json`、`final-*.ps1.log`、`citation*.log`、`drift.txt`。
- 设计输入：`plans/architecture-improvement/reports/M4-ARCH-02b-decode-prep.md`、`M4-ARCH-02a-redesign.md`、`M4-ARCH-02a-directmap-notes.md`、`M4-ARCH-02b-citation-sync.md`。

## 9. t49 实机后回填（captain 实机验收与记录收口；2026-12-20 13:12–13:13）

- 本文件 §1–§7 为 t46 实现时点原文（当时未部署、未实机验证）。其后：t47 同步 `docs/PLAN.md` L244/L245 与 `docs/HANDOFF.md` 15 行 live `yghv_hv.cpp` 行号（`M4-ARCH-02b-citation-sync.md`；并补齐 `work/m4-arch02b/drift.txt` 因旧行号去重漏列的 `HANDOFF.md:2782` `:5092→:5096`）；t48 清空 `YGHV*` 独立干净重建 `BUILD_ID=20261220_124752`，镜像 **`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`/335,232 字节**与 t46 `BUILD_ID=20261220_124011` 逐字节一致，12 项门禁 exit 0（`island_entry` 57 doors/预算 60 无新 door、`exit_rip_contract` 38 cases PASS、`source_citation` PASS、`docs_check` 无 SKIP 等），7 个离线模型 EXIT0（`cr_decode_model_v2` `ARCH02B_CR_DECODE_V2 pass=208 fail=0`；旧 m2 `cr_decode` 10/10 仅历史回归）；独立复审 arch02b-review verdict **PASS**（无 High/Medium；Low F1 + Info F2–F4，记录不阻断、未改源码）。
- **captain 实机验收 PASS（正常路径；`reports/M4-ARCH-02b-decode-device-20261220.md`，证据 `reports/evidence-M4-ARCH-02b-20261220/`）**：测试前服务 STOPPED、boot `2026-12-20 11:10:14`；旧已部署件 `84DC9D5B…`/334,208 备份 `work/device-arch02b/yghv_pa.before-arch02b.bak.sys`；部署新镜像 `34038BB4…`/335,232 后 `sc start yghvpa` exit0 → `STATE : 4 RUNNING`（2 秒后及多秒后仍 RUNNING）；加载 `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b12000`、`dev: link name = YuanGuardHV_f99c1db5`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0`；注册表 `DeviceName=YuanGuardHV_f99c1db5`；`yghv_ctl state`（active=0 pid=0 page_count=0）、`mem-view`（ready=0 main=0xC7B12000 alt=0xC7DED000 pages=0 observers=0 to_alt=0 to_main=0 failures=0）、`mem-engine`（selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0 …）、`mem-bp`（count=0 hits=0 recorded=0 refusals=0 missed=0；npf=0 int3=0 dr=0）全 exit0；`sc stop yghvpa` exit0 → STOPPED；卸载 `regchan requests=0x0`、`hv core reap: threads reaped=0xc unreaped=0x0`、`live core threads left=0x0`、`invmrun at unload=0x0`、`host rsp mismatch=0x0`、`reserve pages left=0x200`、`island split refusals=0x0`、`vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`、`hide live at unload=0x0`、`dr hits at unload=0x0`、`mem pte reads/writes/fail/wfail-bp=0`、`hv live vpd at end of unload=0x0`；卸载后 `DeviceName` 缺值、`\\.\YuanGuardHV` 打不开；boot `2026-12-20 11:10:14` 未变、无新 1001/6008、最新 Minidump 仍 `2026-12-20 00:33:55` 旧。
- **最终部署与记录**：`bin == C:/yghv_pa.sys == 34038BB4…/335232`，`verify_artifact.ps1 -DeployCheck` PASS；`bin/artifact_manifest.json` `generated_at=2026-12-20 13:13:14 +08:00`、image=deployed=`34038BB4…`/335,232、map `C9A130635F07AAEA871803B66C2E0053A057289200DB3BDBB15CF5C65A2051D3`/254,865、`tracked_dirty_count=18`；`docs/HANDOFF.md` image-hash 由 captain 更新为 `34038bb4…`（t49 部署口径块补写为 13:13 口径，旧 11:44 块保留为历史）；服务 STOPPED。`schema/records.txt`：`ARCH-02` 保持 `partial | device-current`（实现层 ARCH-02b 已完成，ARCH-02a 有界读仍搁置/未达成、ARCH-02c 未开始）；`artifact_id=build_20261220_124752+34038BB4…+bin/artifact_manifest.json`；`evidence_ref` 增 ARCH-02b 全套报告/证据与 `M4-ARCH-02a-redesign.md`/`directmap-notes.md`；`limitations` 追加 02b 设计/失败语义/复审 Low F1 与 Info F2–F4/实机仅正常路径/规范位域未在目标机实测原始 ExitInfo1/自取指仍 `MmGetVirtualForPhysical`/02c 未开始，并保留 ARCH-02a 事故回退限制；`next_action` = ARCH-02c 遥测优化评估 / 以新闸门重启 ARCH-02a 重新设计 / 或记录 ARCH-02a bounded 为关闭，另保留 M3 F2 residual、ARCH-03 owner-phase、t37 F1、t31 N1；计数不变 `TOTAL ids=22 ok=8 partial=12 rejected=0 todo=2`。README 新增「M4 执行记录（ARCH-02b…）」并更新顶部/ARCH-02 行/§7；`docs/HANDOFF_NEXT_SESSION.md` 重写为 13:23 同步版（111 行）。详见 `reports/M4-ARCH-02b-records-t49.md`。
- **限制不变（如实）**：实机仅正常加载/运行/卸载路径，未人为触发 16 GPR 各类 CR 源、DecodeAssist 有无、截断字节、规范硬件回退或 `0x20603` bugcheck 路径（由 v2 模型 208 用例与静态复审覆盖）；规范硬件位域（`bit63=1`、`bits[62:4]=0`、`GPR=bits[3:0]`）仅据 AMD APM Vol2 15.8.1/Table 15-2 与 KVM/Xen 交叉核对，未在目标机实测原始 `ExitInfo1`；自取指仍调 `MmGetVirtualForPhysical`（ARCH-02a 有界读路线已回退并搁置，GIF=0 热路径零 MmGet* 目标未达成）；ARCH-02a 仍 partial（direct-map base 无可靠来源、`ctx_dm_init` stage=2 `base_a != base_b`、bounded 未启用）；ARCH-02c 遥测优化未开始；复审 Low F1/Info F2–F4 未修源码；弱内存/TLB/硬件 A-D 未涉及未验证。
