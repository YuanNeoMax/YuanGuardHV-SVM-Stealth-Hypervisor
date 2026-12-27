# M4 ARCH-02b 独立只读代码复审（CR-write 解码核心 + 16 GPR 适配器）

- 日期：2026-12-20（Asia/Shanghai）
- 角色：独立 reviewer（只读源码/构建产物；仅写入本报告）
- 复审对象：`YuanGuardHV/hv/common/yghv_cr_decode.h`、`YuanGuardHV/hv/arch/yghv_hv.cpp`、`YuanGuardHV/hv/common/svm_defs.h`、`plans/architecture-improvement/m4/cr_decode_model_v2.py`
- 依据：`M4-ARCH-02b-decode-impl.md`、`M4-ARCH-02b-decode-prep.md`、`M4-ARCH-02a-context-device-20261220.md`、`M4-ARCH-02a-redesign.md`、AMD APM Vol2 15.8.1 / Table 15-2 规范（经 prep 交叉核对）

## 0. 结论（verdict）

**PASS（通过）**。核心解码、16 GPR 映射、canonical 硬件 fallback、页内自取指截短、失败 fail-closed 与成功路径既有语义均与规范/实现记录一致；未发现阻断性或高危缺陷。源码形态与构建证据完全吻合：`yghv_hv.cpp` 9461 行 / `9AB1A151…`、`yghv_cr_decode.h` 129 行 / `121C6DFE…`、`svm_defs.h` 293 行 / `A1A18194…`；`BUILD_ID=20261220_124011`，镜像 `34038BB4…`、335,232 字节。模型 v2 实际复跑 `ARCH02B_CR_DECODE_V2 pass=208 fail=0`（exit 0）。

非阻断观察见 §3（测试 oracle 局限、不可达分支行为差异、死枚举状态、防御性 return），不影响本次 verdict。

## 1. 只读核验证据

### 1.1 源码指纹与差异

| 文件 | 行数 | SHA-256（本地只读计算） | 与实现报告一致 |
|---|---:|---|---|
| `YuanGuardHV/hv/arch/yghv_hv.cpp` | 9461 | `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E` | 是 |
| `YuanGuardHV/hv/common/yghv_cr_decode.h` | 129 | `121C6DFE2B452FC7F6C7D4C0A0A81CE58482901C917C937C89C1CCC0357575E1` | 是 |
| `YuanGuardHV/hv/common/svm_defs.h` | 293 | `A1A18194AB004CA834DA83BBF61C879D53A80F068E5567EAFC803B84841324DA` | 是 |
| `plans/architecture-improvement/m4/cr_decode_model_v2.py` | 390 | `E3C7307B3EF8B2C1AD7DD12D0DBACE5AC9CC7AD2DC161A8FE33BDD6BDF5B9755` | 是 |
| `work/m4-arch02b/backup/yghv_hv.cpp.bak` | 9437 | `2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22` | 是（ARCH-01c 基线） |
| `work/m4-arch02b/backup/svm_defs.h.bak` | — | `62371CFDC60B558BE6EC44F16B44422F9241364021ED86F4EB88D33E577107BB` | 是 |

`git diff --no-index backup/yghv_hv.cpp.bak yghv_hv.cpp` 仅显示实现报告列出的四类差异：`:12` include、`:401-403` 全局能力位、`:5520-5672` CR 适配器块、`:8769-8776` CPUID 探针；`svm_defs.h` 仅 `:46` 新增 `CPUID_NPT_FEATURE_DECODEASSIST`。`yghv_hv.hpp` 与 `yghv_hv_x64.asm` 相对 git 无 diff（`git diff --name-only` 未列出二者）；`yghv_hv.cpp` 的 `GUEST_REGISTERS` 与 asm 未改。

### 1.2 构建与产物

- `work/m4-arch02b/build_729_final.log`：首行 `# BUILD_ID=20261220_124011  started=12:40:11  step=206`；含 `ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`、`BUILD_EXIT=0`；末尾 `image sha256=34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014 size=335232 sig=UnknownError signer=CN=YuanGuardHV Test`。
- `work/m4-arch02b/artifact_manifest_final.json`：image sha256 `34038BB4…`、size 335232；map sha256 `C9A13063…`、size 254865；`deployed` 仍为 `84DC9D5B…`（基线未部署）。
- 本地只读实测：`YuanGuardHV/bin/yuanguard_hv.sys` 当前大小 335,232、SHA-256 `34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`；`bin/yuanguard_hv.map` 254,865、`C9A130635F07AAEA871803B66C2E0053A057289200DB3BDBB15CF5C65A2051D3`；`C:/yghv_pa.sys` 仍为 334,208 / `84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`。均与报告一致，无构建证据不符项。
- 说明：bin 当前 mtime（12:51:39）晚于 build log 副本（12:44:02），但大小与 SHA-256 和 log/manifest 完全一致，属于文件时间戳差异而非产物不符。
- 静态门禁日志：`final-island_entry_check.ps1.log` 为 `139 function(s) reachable from 17 VMEXIT root(s); 57 door(s) (baseline 42, budget 60)`；`work/m4-arch01c/t27-build_729_final.log` 已是 139/57，故本次未新增 door；`final-island_alloc_check`（0/88，139 funcs）、`final-island_write_check`（195）、`final-irql_contract_check`、`final-passive_api_check`、`final-exit_rip_contract` 均 PASS。

### 1.3 模型复跑

- 执行 `python plans/architecture-improvement/m4/cr_decode_model_v2.py`：标准输出 `ARCH02B_CR_DECODE_V2 pass=208 fail=0`，进程 exit 0；与 `work/m4-arch02b/cr_decode_model_v2_output.txt` 一致。
- 旧 `work/m4-arch02b/old_m2_cr_decode_output.txt` 显示 `CR_DECODE_CORPUS pass=10 fail=0`，其语料仍包含历史错误期望（RSP 回退 RBX、旧位段等），报告 §6 已明确不将其作为 02b oracle；属如实披露的历史回归，不是本次绿灯依据。

## 2. 逐项源码核对

### 2.1 16 GPR 字节解码（`yghv_cr_decode.h:55-101`）

- Form A：`:66-68` 仅识别 `bytes[0]==0x0F && bytes[1]==0x22`（`n>=3` 且 `n<=8`），`modrm=&bytes[2]`，`rex=0`。
- Form B：`:69-73` 仅识别 `40..4F 0F 22 /r`（`n>=4`），`rex=bytes[0]`，`modrm=&bytes[3]`；`(bytes[0] & 0xF0) == 0x40` 精确覆盖 REX 0x40..0x4F，排除 legacy 前缀和其它 opcode。
- `ModRM.mod` 不参与判断（按 AMD MOV CR 语义忽略）；`ModRM.reg=(modrm>>3)&7` 必须等于 `ci.index`（`:78-79`），因此 ExitCode=0x13 只接受 reg=3、0x14 只接受 reg=4；`REX.R`（`rex & 0x04`）必须为 0（`:78`），REX.R=1 的字节串故意走字节失败分支，不误用于 CR3/CR4。
- `gpr=(modrm & 7) | ((rex & 1) << 3)`（`:81`）：REX.B=0 得 0..7（含 rm=4=RSP 合法）；REX.B=1 得 8..15（rm=4=R12，不当作 RSP）。REX.W/REX.X 不影响 r/m 或 reg 的 CR 编号，按规范接受。
- `n` 为实际传入字节数（<=8）；截断的 `n<3`、`n=3/4` 的 Form B 缺字节、`n=9`、`NULL` 均不会产生 `OK_BYTES`。
- 逐项核对 16 GPR × CR3/CR4 的编码：`0F 22 D8`(CR3,RAX)、`DC`(RSP)、`DD`(RBP)、`DE`(RSI)、`DF`(RDI)、`D9`(RCX)、`DA`(RDX)、`DB`(RBX)；`41 0F 22 D8..DF`(CR3,R8..R15，其中 `DC`=R12)；CR4 对应 `E0..E7` 及 `41 0F 22 E0..E7`，`E4` 在无 REX.B 时是 RSP、有 REX.B 时是 R12。`gpr` 与 `ModRM.reg` 均正确。

### 2.2 硬件 fallback（`yghv_cr_decode.h:87-100`）

- 仅当 `ci.ok && decode_assists_supported != 0`（`:90`，对应 CPUID 0x8000000A.EDX[7] 缓存）且 `(exit_info1 & (1ULL<<63)) != 0`（`:91`）且 `(exit_info1 & 0x7FFFFFFFFFFFFFF0ULL)==0`（`:92`，即 bits[62:4] 全 0）时成功；`gpr = exit_info1 & 0xF`（`:94`）覆盖完整 0..15。
- 掩码 `0x7FFFFFFFFFFFFFF0` 精确覆盖 bits[4..62]；bit63 单独检查；低 4 位自由，因此 `1ULL<<63`（RAX）、`|4`（RSP）、`|6`（RSI）、`|7`（RDI）、`|12..15`（R12..R15）全部合法。
- bit63=0、bits[62:4] 任一置位（包括旧 `bits[7:6]`/`bits[9:8]` 形式）、`decode_assists_supported=0`、非写 ExitCode（如 0x03 读 CR3、0x20、0x90、0x10013）均返回 `ok=0,status=BAD_HW`；旧部分位段已不存在。
- 能力位探针：`yghv_hv.cpp:8771-8776` 在 `SvIsSvmSupported()==FALSE` 检查（`:8762-8767`）之后、`PsCreateSystemThread`（`:8878`）之前执行一次 `__cpuid(cpuinfo, CPUID_SVM_FEATURES)` 并以 EDX[7] 置位缓存到 `g_yghv_hvDecodeAssistSupported`（`:403` 默认 0）；`CPUID_SVM_FEATURES` 在 `:825` 定义为 `0x8000000a`；`svm_defs.h:46` 定义 `(1 << 7)`。覆盖 `SvVirtualizeAllProcessors` 的两个调用点（`:9167` 首次启动、`:9448` S0 恢复回调），且都在任何核心线程存在前写、热路径只读，无竞态。

### 2.3 源 GPR 取值映射（`yghv_hv.cpp:5610-5619`）

- `GUEST_REGISTERS`（`:761-779`）低地址到高地址：R15,R14,R13,R12,R11,R10,R9,R8,Rdi,Rsi,Rbp,Rsp,Rbx,Rdx,Rcx,Rax；与 `yghv_hv_x64.asm:60-77` PUSHAQ 的 push 顺序（rax,rcx,rdx,rbx,-1,rbp,rsi,rdi,r8..r15）及 `:360-380` 的栈布局注释一致；`:84-101` POPAQ 对称恢复。
- 因而槽号 `15-gpr` 全部正确：RCX→14(`Rcx`)、RDX→13、RBX→12、RBP→10、RSI→9、RDI→8、R8→7…R15→0。逐一验证无遗漏、无错位。
- RSP（gpr=4）：读取 `VpData->GuestVmcb.StateSaveArea.Rsp`（`:5612`），不读 PUSHAQ 的 `-1` 占位（asm `:65` `push -1`）；`yghv_hv.hpp:281` 注释偏移 `+0x1d8`，与 AMD VMCB StateSaveArea.RSP 一致。
- RAX（gpr=0）：读取 `VpData->GuestVmcb.StateSaveArea.Rax`（`:5615`）；`yghv_hv.hpp:283` 注释 `+0x1f8`；`:4950` 亦已把 guest RAX 从 SSA 同步到 `GuestRegisters->Rax`，适配器直接读 SSA 不依赖同步顺序。RSP 在 SSA `:281`，`:4957` 也仅将其用于 TrapFrame 调试，不改变 guest RSP 源。
- `gpr` 仅在 `d.ok==1` 后使用；0..15 全覆盖，无越界索引。

### 2.4 失败路径 fail-closed（`yghv_hv.cpp:5600-5609`）

- `d = decode_cr_write_gpr(inst, instLen, exitCode, exitInfo1, g_yghv_hvDecodeAssistSupported)` 后立即 `if (!d.ok)`：先 `HvRecordFatal(exitCode, rip, exitInfo1)`（`:5606`，仅写静态 `g_yghv_hvFatal[4]`，定义 `:400-409`），再 `KeBugCheckEx(0xE2, 0x20603, exitCode, rip, exitInfo1)`（`:5607`），最后 `return guestContext.ExitVm`（`:5608`）。
- 在失败分支之前到该点，源码仅读取 `ExitCode/ExitInfo1/Padding1/Rip/NumOfBytesFetched/GuestInstructionBytes`、写局部 `ib/instLen/inst/ci/crIdx/newCr/rip/curCr3`，以及 n==0 时调用翻译读取；没有对 `StateSaveArea.Cr3/Cr4`、`HostStackLayout.Padding1`、`ControlArea.NCr3/TlbControl`、`StateSaveArea.Rip`、`EventInj`、`Cr2` 的任何写。`StateSaveArea` 的读如 `Rax/Rsp/Rip` 只读；`GuestRegisters` 未写。未调用 `yghv_protect_fake_invpga_armeds` 等 fake-alt 副作用；未调用 `yghv_fail_degrade`（`BAD_CR` 的可存活丢写路径不经过）。
- `rip` 在任何写之前以 `const UINT64` 快照（`:5551`），`exitCode/exitInfo1` 亦为快照（`:5546-5547`），与报告一致；`KeBugCheckEx` 子码 `0x20603` 在本基线源码中唯一（同文件既有 0x20600/0x20601/0x20602 保留，0x20603 仅 `:5607`）。
- 防御性 `return guestContext.ExitVm`：位置在 CR block 内、`SvHandleVmExit` 函数体内（epilogue 在 `:6416-6439`），语法与返回类型合法；`KeBugCheckEx` 为终结路径，该 return 实际不可达，作用是避免控制流在静态上跌落到 CR3/CR4/Padding1/TlbControl/Rip 写。即便在异常 stub 下返回，返回值是 FALSE（即不声明 ExitVm），只会让 guest 重试同一条未模拟的 CR 写并再次触发 VMEXIT/同一 fail-closed，而不会以猜测值继续执行；语义上可接受。非阻断说明见 §3。

### 2.5 字节来源、页内自取指与 range_ok（`yghv_hv.cpp:5558-5594`、`yghv_cr_decode.h:105-128`）

- DA（`n>0`）：`:5563` 仅当 `n<=15` 才从 `GuestInstructionBytes[]` 复制；`instLen=(n<8)?n:8`（`:5564`），循环复制 `instLen` 字节（`:5565-5566`）。字段位于 `yghv_hv.hpp:191-192`：`NumOfBytesFetched` + `GuestInstructionBytes[15]`。n=1..7 传精确 n；n=8..15 传 8（只读前 8 字节，尾部不读）；`n>15` 不取 DA 字节、不进入 else 自取指（由 `if/else if` 结构保证），`inst=NULL, instLen=0` 交给解码器尝试 canonical 硬件 fallback，否则 fail-closed。
- n==0：`:5570-5593` 保留原 t39 路径 `yghv_protect_guest_va_to_pa(curCr3, rip)` → `MmGetVirtualForPhysical(pa)`（仅在 `curCr3!=0` 且 gpa/va 非零时继续）。`yghv_protect_guest_va_to_pa` 的 PTE 返回 `(pte & addr_mask) | (va & 0xFFF)`（`protect.c:510-525`），即 GPA/PA 保留 RIP 的页内偏移，故用 `va64 & 0xFFF` 得页内偏移；`MmGetVirtualForPhysical` 返回该物理页的虚拟别名并保留页内偏移。
- 页尾公式：`va64=(UINT64)(ULONG_PTR)va`，`off=(UINT32)(va64 & 0xFFF)`（0..0xFFF），`take=(off <= 0xFF8) ? 8u : (0x1000u - off)`（`:5581-5583`）。边界核验：off=0x0..0xFF8 时 `off+8<=0x1000`，take=8；off=0xFF9..0xFFF 时 take=7..1，`off+take==0x1000` 恰好到页尾；off=0xFF8（tie）走 8 字节完整页内读，off=0xFF9 走 7 字节，无 off-by-one。
- `range_ok(va64, take, va64 - off, 0x1000ULL, 4096u, 0u)`（`:5584-5585`）参数顺序与定义 `range_ok(addr,len,win_start,win_size,page_size,allow_cross_page)` 一致：窗口为 `[va64-off, va64-off+0x1000)`，即该页；`off = va64 & 0xFFF` 故 `va64-off` 是清除低 12 位，`va64 >= off` 恒成立，不存在减法下溢/回绕；窗口上端 `win_start+0xFFF` 不溢出（`range_ok` 亦显式拒绝 `win_start > u64max-(win_size-1)`）。对上述 take，`addr>=win_start`、`last=addr+take-1 <= va64+take-1 <= win_start+0xFFF`、`(addr & 0xFFF)+take <= 0x1000`，故 `rg.ok` 在合法 VA 上必为真；即使地址接近 `ULONG_PTR` 顶端，`range_ok` 的回绕检查也会拒绝。
- `take>0 && take<=sizeof(ib) && rg.ok` 后才用 `volatile UINT8*` 复制 take 字节，`inst=ib; instLen=take`（`:5586-5590`）；最多 8 字节，绝不跨页读取。页尾 off=0xFFD take=3：3 字节 Form A 可解；4 字节 Form B 只得 3 字节，被解码器判字节失败，由 canonical 硬件 fallback 或 0x20603 处理；off=0xFFF 得 1 字节同理失败。n==0 路径同时仍保留 t39 的 `yghv_protect_guest_va_to_pa`+`MmGetVirtualForPhysical` 调用（02b 不声称解决 02a 的 GIF=0 下 MM 问题）。

### 2.6 cr_index_from_exit_code 与既有 else 分支（`yghv_cr_decode.h:44-53`、`yghv_hv.cpp:5546-5549,5640-5667`）

- `cr_index_from_exit_code` 仅 `0x10 <= exit_code <= 0x1F` 返回 `ok=1,index=exit_code&0xF`（0..15）；`0x00..0x0F` 读退出、`0x20/0x90/0x10013/0x1F0` 等全部拒绝；不再以 `code & 0xF` 单独判断写。`yghv_hv.hpp:357-372` 的 CR 写退出码定义与 `svm_defs.h:162-177` 一致（CR3=0x13、CR4=0x14）。
- 适配器 `crIdx = ci.ok ? ci.index : (exitCode & 0xF)`（`:5549`）：可达的 switch 标签仅 `VMEXIT_CR3_WRITE=0x13` / `VMEXIT_CR4_WRITE=0x14`（`:5520-5521`），对应 `ci.ok=1, crIdx=3/4`。CR3 分支写 `StateSaveArea.Cr3`、`HostStackLayout.Padding1`，并在 fake-alt 条件（`yghv_protect_fake_alt_active() && NCr3==fake_alt_pa()`）下调用 `yghv_protect_fake_invpga_armeds(GuestAsid)`、置 `NCr3=fake_main_pa()`、`TlbControl=1`（`:5620-5639`）；CR4 分支仅写 `StateSaveArea.Cr4`（`:5640-5643`）；其它 `crIdx` 保留原 `yghv_sentry_escape(YGHV_ESC_CR_VALUE,crIdx,rip,newCr)` / `HvRecordFatal` / `yghv_fail_degrade(1, ExitCode, rip, newCr)` / 0x20602 分支（`:5644-5667`），语句与顺序未改。
- 说明：若 `ci.ok==0`（仅 VMCB ExitCode 被破坏/绕过 switch 才可能发生，正常不可达），新代码会先 `d.ok==0` 进入 0x20603 fail-closed，而不会走到旧 else 的 0x20602 诊断分支；这是比旧路径更保守的 fail-closed，对可达的 CR3/CR4 路径及 `0x10..0x1F` 的 `crIdx` 映射无行为影响。见 §3 F2。

### 2.7 其余行为、ABI/布局与纯头文件属性

- CR3/CR4 字段写入、fake-alt 条件及顺序、`TlbControl=1`、`Rip=NRip` 尾写（`:5668-5670`）与基线相同；CR 路径不写 `EventInj`/`Cr2`（`EventInj` 位于 `yghv_hv.hpp:186`、`Cr2` 位于 `:292`，本块无赋值）。
- `SvHandleVmExit` 签名、`GUEST_CONTEXT`、`GUEST_REGISTERS`、`VIRTUAL_PROCESSOR_DATA`、`VMCB_CONTROL_AREA`/`VMCB_STATE_SAVE_AREA` 布局、`yghv_hv_x64.asm`、`build.bat` 的 HV_MODULES（本次负责人未改；`build.bat` 现有 git diff 均为更早的 F3/ENG 改动，mtime 12:06 早于本次 02b 文件）均未因 02b 改变。
- `yghv_cr_decode.h` 仅包含 `<stdint.h>`、`<stddef.h>`；导出符号只有三个 `static inline` 纯函数与三个小结构/枚举，无全局变量、无分配/MM/锁/等待/日志调用；两个新编译符号 `decode_cr_write_gpr`、`range_ok` 在 map 中为内部对象符号（非导出 API），调用图仍归并到既有 `SvHandleVmExit` root，island entry 57 未增（同 t27 的 57/57），未被宏或 `forceinline` 隐藏。
- `SVM_DEFS` 中新增常量未改动任何既有常量/宏值（diff 仅 `:46` 一行）。

### 2.8 模型 v2（`plans/architecture-improvement/m4/cr_decode_model_v2.py`）

- §1.3 实跑 208/0 与报告一致。核心 `decode_cr_write_gpr`（`:30-51`）逐条对应头文件：Form A/B、ModRM.reg 与 CR 一致、REX.R 拒绝、REX.B 扩展、RSP=4 合法、canonical 硬件字段 bit63/bits[62:4]/bits[3:0]；`range_ok`（`:53-66`）与头文件边界（含 64 位回绕、空窗、页大小、页内跨页）一致。
- 适配器状态机（`:68-157`）覆盖：DA 优先与 n>15 不取字节不自取指、n=0 自取指、页尾 take、失败无状态写且 `fatal=1/abort=0x20603`、`gpr_reads==0`、成功写入顺序与 fake-alt 双 TlbControl 记录、CR3/CR4 分支、EventInj/Cr2 哨兵保持。T1–T14 对 16 GPR×CR3/CR4、RSP/RAX 特例、旧位段拒绝、非写 ExitCode、`da_supported=0`、页尾截断均有覆盖，未发现错误期望或与 C 源码不一致的断言。
- 可靠性局限（非阻断）：T1 的 `expected_sentinel`（`:161-164`）与适配器实现对同一 `15-gpr` 公式/数据源假设互相印证，Python 无法独立证明硬件 `GUEST_REGISTERS` 布局；布局正确性来自 §2.3 的 asm/struct 静态核对。T14 的 “mutation self-checks”（`:376-381`）只是断言测试夹具中占位/哨兵不同，并未真正运行删除 RSP 特例或 `d.ok` 守卫的变异体；当前断言仍能捕获这些移除（T3/T11/T14 会失败），但“mutation”表述偏强。详细见 §3 F1。

### 2.9 可构造反例尝试（结论：未找到可导致生产误写的反例）

- `n` 计数边界：n=0→自取指；1..7→精确长度（不足 3/4 字节被拒）；8..15→截 8；n=16..255→无字节、无自取指、仅 canonical 硬件或 0x20603。合法 MOV CR 最长 4 字节，n 截 8 不会截断合法指令；`instLen` 传的是复制字节数而非原始 n，符合接口。
- REX 形式：`40..4F` 中 REX.R=1 均被拒（不会误把 CR3 字节串当 CR11/CRx）；REX.X/REX.W 不影响 rm/reg，正确忽略；REX.B+rm=4 得 R12 而非 RSP；重复 REX、66/67/F2/F3/段前缀/LOCK 均不被 Form A/B 接受，最多走 canonical 硬件 fallback，不会产生猜测写。
- RSP 源：字节 `0F 22 DC/E4` 得 gpr=4，适配器读 SSA.Rsp；从不在 else 分支以 `[15-4]` 读取 PUSHAQ 的 `-1` 占位；RAX 源读 SSA.Rax 而非主机 PUSHAQ 值。
- `da_supported=0`：合法字节仍成功；字节失败且无硬件能力 → `ok=0` → 0x20603，不写任何 guest CR/控制字段。
- 硬件非法规字段：bit63=0、bits[62:4] 任意置位（含 `(1<<63)|(2<<8)`、`(1<<63)|16`、`(1<<63)|(1<<5)`）→ BAD_HW；仅 bit63=1 且 bits[62:4]=0 才取低 4 位。
- 页尾自取指：off=0xFF8 take=8，off=0xFF9 take=7，off=0xFFD take=3，off=0xFFF take=1；`va64-off` 不会下溢，窗口计算无溢出；跨页字节从不读取，截断的 Form B 只可走 canonical 硬件或 fail-closed。
- 非写/越界 ExitCode：`0x00..0x0F` 与 `>0x1F` 全部被 `cr_index_from_exit_code` 拒绝；`0x10..0x1F` 返回正确 crIdx；可达 switch 仅 0x13/0x14，其它 index 的 else 保留；旧 `bits[7:6]/[9:8]` 路径无残留。
- 综合：除 §3 的非阻断项外，未构造出可使可信路径写错 CR 或失败路径误推进 RIP 的反例。

## 3. Findings / 非阻断观察

| ID | 严重度 | 位置 | 观察 | 所需修复（如需） |
|---|---|---|---|---|
| F1 | Low（测试证据局限，非产品缺陷） | `m4/cr_decode_model_v2.py:161-164,376-381` 及报告 §3 | 208 用例实际通过，核心规则与 C 头文件一致；但 Python `expected_sentinel` 与适配器共享 `15-gpr`/SSA 假设，属同构 oracle；T14 所谓 mutation self-checks 只是断言夹具哨兵不同，未实际运行删除 RSP 特例/`d.ok` 守卫的变异体，也未覆盖 BAD_BYTES 状态或 `off=0xFF9..0xFFF` 全部 take 值。 | 当前不阻断合入；后续可在独立 C 夹具/真实向量上做差分测试，并把 mutation self-check 改成对副本注入故障后断言测试失败（非本案必须）。 |
| F2 | Info（不可达防御分支语义差异） | `yghv_hv.cpp:5549,5602-5609` vs prep §4.3/§4.4 | 正常 switch 只路由 0x13/0x14，故 `ci.ok==0` 不可达；若人为破坏 ExitCode 使 `ci.ok==0`，实现走 0x20603 fail-closed，而非 prep 所述既有 else 的 0x20602 诊断路径。对可达写路径与 `crIdx 0x10..0x1F` 映射无影响；fail-closed 更保守。 | 无需修复；如要严格贴合 prep 文档，可显式把 `!ci.ok` 导到既有 unexpected-CR 诊断，或把该差异记入实现记录。 |
| F3 | Info（诊断死值） | `yghv_cr_decode.h:19-24,59,99-100` | `YGHV_CRD_BAD_BYTES=2` 被初始化为默认状态，但失败出口总把 status 改写为 `BAD_HW=3`；实际不会返回 BAD_BYTES，旧 `m2` 的 BAD_BYTES 分支无法在 v2 观察到。不影响 `ok/gpr/via_bytes` 语义。 | 无需修复；可删除该枚举或把“字节失败且无硬件”的状态细分，仅影响诊断，不阻断。 |
| F4 | Info（防御性 return） | `yghv_hv.cpp:5608` | `KeBugCheckEx` 后 `return guestContext.ExitVm` 不可达；若在测试 stub 下返回，返回 FALSE（不退出 VM）会让 guest 重试同一条未被模拟的 CR 写并再次 fatal，而不是继续写猜测值；无安全违背。 | 无需修复；不要改为在失败后写 CR/RIP 或返回成功。 |

未发现 High / Medium 代码缺陷；无源码改动项。

## 4. 局限

- 本次为静态源码/模型/构建产物复审，未部署、未加载/卸载驱动、未在目标机执行 CPUID/VMEXIT 实测；APM Table 15-2 的位段按 prep 的官方/交叉实现核对结论使用（该报告已如实标注未实机采集 ExitInfo1）。
- Python 模型是头文件逻辑的同构移植而非 C 编译产物执行；硬件 `GUEST_REGISTERS` 槽位正确性由 §2.3 对 `yghv_hv.cpp:761-779` 与 `yghv_hv_x64.asm:60-77,360-380` 的只读静态核对确认。

## 5. 最终 verdict

**pass** —— 满足 ARCH-02b 合同（16 GPR 完整解码、规范硬件 fallback、RSP/RAX 正确源、fail-closed 0x20603、页尾不跨页、crIdx 兼容、其余语义/ABI 不变）；构建证据一致（`BUILD_ID=20261220_124011`，`34038BB4…`/335,232）；模型 v2 `208 pass / 0 fail`。上述 F1–F4 均为非阻断观察，不需源码修订。
