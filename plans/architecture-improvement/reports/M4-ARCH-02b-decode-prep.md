# M4 ARCH-02b 预研报告：纯 CR-write 解码核心与适配器接入

- 日期：2026-12-20（本地，Asia/Shanghai）
- 角色：decode-prep（预研/设计；只读源码，未改驱动、构建、门禁或部署）
- 证据类别：静态源码核对 + 公开架构规范/实现交叉核对；本报告未编译、未运行模型、未实机验证
- 唯一写入：本文件 plans/architecture-improvement/reports/M4-ARCH-02b-decode-prep.md
- 设计依据：plans/architecture-improvement/README.md M4 节（284–307 行）；m2/ARCH-02-vmexit-context.md；m2/prototype/cr_decode_pure.h；m2/prototype/cr_decode_pure_check.c；m2/cr_decode_model.py；reports/M4-ARCH-02a-context-device-20261220.md；当前 YuanGuardHV/hv/arch/yghv_hv.cpp 的 CR-write 处理块（5516–5656 行）
- 基线指纹（只读计算）：
  - YuanGuardHV/hv/arch/yghv_hv.cpp：9437 行，SHA-256 2C069A6E26D0413AD23C66F58E951BAB2A6304E884664D0995702A7103C68F22（与 02a 报告记录的 ARCH-01c 回退副本一致）
  - YuanGuardHV/hv/protect.c：3028 行，SHA-256 C45994F4211035B85C868A0CFA18EA84E9EE066A7526CD9C044A6EC03FB2C35C
  - YuanGuardHV/hv/mem/mem_island.c：475 行，SHA-256 891C0C968B6CDEAF43A6035FBB3D64AD9FD7CC28B202D5D0458838E121E60B58
  - 现存原型/模型：m2/prototype/cr_decode_pure.h（03F96137…）、cr_decode_pure_check.c（2B5371CA…）、m2/cr_decode_model.py（CDF95D74…）、m2/island_range_model.py（9705265A…）
  - 当前部署基线：t39 修复镜像 84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB，334,208 字节；ARCH-02 为 partial/device-current；ctx_dm_init 失败（stage=2，base_a != base_b），bounded direct-map 读未启用

## 1. 结论摘要

1. 现有 m2 纯原型只能作为字节规则的起点，不能直接作为 ARCH-02b 的规范核心。它把 ExitInfo1 的比特 [7:6] 当作 GPR 低位、bit63 时用 bits[9:8] 拼成 8..11，并拒绝 rm==4；这与 AMD APM Vol2 15.8.1 / Table 15-2 的 “MOV-to-CR：bit63=1、bits[3:0]=GPR 编号、bits[62:4]=0” 不符。RSP（GPR 4）是合法源寄存器，不是非法编码。
2. 建议新增唯一规范核心 YuanGuardHV/hv/common/yghv_cr_decode.h（header-only、static inline、无全局/分配/锁/翻译调用），提供三个纯函数：cr_index_from_exit_code、decode_cr_write_gpr、range_ok。SvHandleVmExit 保留显式 CR3/CR4 路由；CR-write 块内只负责“取字节、调用纯核心一次、按结果读 GPR、写 VMCB”，不再保留任何内联 opcode/REX/ExitInfo1 解码。
3. 16 个 GPR 的映射不能简单地对 RSP 用 (&GuestRegisters->R15)[15-gpr]：PUSHAQ 向 GUEST_REGISTERS.Rsp（槽 11，偏移 0x58）压入的是常数 -1 占位（asm 60–77 行），真实 guest RSP 在 VpData->GuestVmcb.StateSaveArea.Rsp。RAX 也在 #VMEXIT 时被主机值覆盖，真实 guest RAX 在 StateSaveArea.Rax；现有 4946 行把后者同步到 GuestRegisters->Rax，但适配器最好对 RAX/RSP 都直接读 StateSaveArea，其余 14 个从 PUSHAQ 块读取。
4. 失败语义必须是 fail-closed：字节解码失败时，仅在启用 DecodeAssist 且 ExitInfo1 的 bit63=1、bits[62:4]=0 时，用 bits[3:0] 得到完整 16 GPR；否则没有可信的 newCr，必须记录 HvRecordFatal 并 KeBugCheckEx(0xE2, 0x20603, ExitCode, rip, ExitInfo1)，绝不写猜测值，也不进入 TlbControl/Rip 更新。不能复用 yghv_fail_degrade(BAD_CR) 的“可存活”返回，因为那会丢写或造成重复退出。
5. 成功路径顺序与 ABI 不变：解码成功并取得 newCr 后，先走既有 CR3（写 StateSaveArea.Cr3、Padding1、fake-alt/NCr3）或 CR4（写 StateSaveArea.Cr4）分支，再设 ControlArea.TlbControl=1，最后 StateSaveArea.Rip=ControlArea.NRip。EventInj、Cr2、VPD/VMCB/GUEST_REGISTERS 布局、汇编硬编码偏移、SvHandleVmExit 签名和显式 switch 均不改。
6. 范围边界：02b 只修解码核心与失败语义，不解决 ARCH-02a 的 GIF=0 下 MM 翻译调用问题。当前自取指仍走 t39 的 yghv_protect_guest_va_to_pa + MmGetVirtualForPhysical；不启用 ctx_dm 缓存，不把旧自取指路径删除，也不声明 ARCH-02 实机目标已完成。

## 2. 现状与关键事实

### 2.1 当前 CR-write 处理流程（静态，基线 yghv_hv.cpp）

- 5516–5519 行：显式 case VMEXIT_CR3_WRITE / VMEXIT_CR4_WRITE。
- 5538–5550 行：取 crIdx = ExitCode & 0xF、newCr=0、rip=StateSaveArea.Rip、curCr3=HostStackLayout.Padding1、ib[8] 清零。
- 5552–5569 行：n=NumOfBytesFetched；n>0 时从 GuestInstructionBytes 复制最多 8 字节，否则 curCr3!=0 时调用 yghv_protect_guest_va_to_pa(curCr3, rip) → MmGetVirtualForPhysical(pa) → 盲读 8 字节 volatile 字节。
- 5571–5580 行：内联识别 0F 22 /r 或 40..4F 0F 22 /r，只用 REX.B；rm==4 被当作非法；无 ModRM.reg（CR 编号）一致性检查。
- 5582–5583 行：从 (&guestContext.VpRegs->R15)[15-rm] 取 newCr。
- 5584–5604 行：失败时走旧的 ExitInfo1 位段：bits[7:6] 取 0..3，bit63 时用 bits[9:8] 得 8..11；没有失败状态，任何异常编码最终仍产出一个 newCr。
- 5605–5652 行：crIdx==3 写 Cr3、Padding1 及 fake-alt/NCr3 条件分支；crIdx==4 写 Cr4；其它进入既有 yghv_sentry_escape(YGHV_ESC_CR_VALUE)/HvRecordFatal/yghv_fail_degrade(1)/0x20602 路径。
- 5653–5655 行：无条件 ControlArea.TlbControl=1，然后 StateSaveArea.Rip=ControlArea.NRip。

当前注释仍声称“Any failure = bugcheck with state, NEVER a garbage CR3”，但实现实际是可回退到不完整硬件字段并写 newCr；这正是 t30/t35 在自取指失败后写错 CR3/CR4、guest 立即复位的触发链（见 M4-ARCH-02a-context-device-20261220.md §2）。t39 正常是因为旧自取指路径恢复了，而不是因为旧硬件回退正确。

### 2.2 GUEST_REGISTERS / PUSHAQ 的硬事实

- 结构 GUEST_REGISTERS（yghv_hv.cpp 757–775 行）从低地址到高地址为 R15, R14, R13, R12, R11, R10, R9, R8, Rdi, Rsi, Rbp, Rsp, Rbx, Rdx, Rcx, Rax；即槽号 = 15 - GPR 编号（GPR 编号按 x86 编码 0=RAX…15=R15）。
- yghv_hv_x64.asm 60–77 行 PUSHAQ 依次 push rax, rcx, rdx, rbx, -1(dummy for rsp), rbp, rsi, rdi, r8..r15；栈顶（GuestRegisters 指针）指向最后压入的 R15。POPAQ 84–101 行在槽 11 pop 到 rbx 丢弃占位。故 GUEST_REGISTERS.Rsp == 0xFFFFFFFFFFFFFFFF，不是 guest RSP。
- yghv_hv_x64.asm 379–380 行把 rdx=GuestRegisters、rcx=VpData 传入 SvHandleVmExit；硬编码栈/偏移约束见 365–377 行及 yghv_hv.cpp 632–665 行 static_assert。任何对这些结构的增删改成员、包装宏或汇编偏移改动都不在本设计允许范围。
- SvHandleVmExit 4737–4738 行设置 guestContext.VpRegs = GuestRegisters；4943–4946 行明确说明 #VMEXIT 用主机 RAX 覆盖 guest RAX，随后执行 GuestRegisters->Rax = VpData->GuestVmcb.StateSaveArea.Rax。4953 行同样用 StateSaveArea.Rsp 初始化 TrapFrame.Rsp。VMCB_STATE_SAVE_AREA（yghv_hv.hpp 273–283 行）中 Cr4 +0x148、Cr3 +0x150、Rip +0x178、Rsp +0x1d8、Rax +0x1f8。
- 结论：读取源 GPR 时，RAX 用 StateSaveArea.Rax 或已同步的 GuestRegisters->Rax 均可，但为了避免依赖 4946 行同步顺序，推荐读取 StateSaveArea.Rax；RSP 必须读取 StateSaveArea.Rsp，绝不能读 GUEST_REGISTERS.Rsp。其余 14 个寄存器从 (&GuestRegisters->R15)[15-gpr] 读取。

### 2.3 架构规范与跨实现核对（重要结论）

- AMD64 APM Vol2 15.8.1 / Table 15-2（经公开中文译页核对，官方 PDF 链接见 §8）：MOV CRx/DRx 拦截的 EXITINFO1 在 DecodeAssist 下，bits[3:0] 为 GPR 编号，bits[62:4] 为 0，bit63 表示该指令是 MOV CRx；MOV-to-CR 总是设 bit63 并提供 GPR 编号（CR0 的 LMSW/CLTS 特例不在本块范围）。译页同时给出 CPUID Fn8000_000A_EDX[DecodeAssists] 指示支持此功能。
- Linux KVM 当前 arch/x86/kvm/svm/svm.c 的 cr_interception：检查 cpu_feature_enabled(X86_FEATURE_DECODEASSISTS) 且 exit_info_1 的 CR_VALID=(1ULL<<63) 非零后，用 reg = exit_info_1 & SVM_EXITINFO_REG_MASK（arch/x86/include/asm/svm.h 定义 0x0F），再 kvm_register_read(vcpu, reg)；不是 bits[7:6]，也没有 [9:8] 扩展。
- Xen 2023 提交 a5087069（x86/svm: Provide EXITINFO decodes for MOV CR intercepts）：vmcb->ei.mov_cr.gpr 位段为 gpr:4、:59、mov_insn:1，即 bits[3:0] 与 bit63；旧代码 vmcb->exitinfo1 & 0xf，并在 cpu_has_svm_decode && (exitinfo1 & (1ULL<<63)) 时才直接走 decode，否则回退指令仿真。这同时支持“CPUID DecodeAssist 能力 + bit63 有效位”双条件。
- CPUID 0x8000000A.EDX[7] = DecodeAssists（Linux tools/arch/x86/kcpuid/cpuid.csv）。当前驱动没有检测/缓存这个能力位；本设计要求新增只读一次性探测。
- RSP 合法性：Intel MOV CR 参考（shell-storm 镜像）与 AMD MOV CR 指令说明均为 reg32/reg64，r/m 字段指定通用寄存器；列出的 #UD 条件不包含 RSP，0F 22 /r 且 ModRM.r/m=100、ModRM.mod=11 即 MOV CRn, RSP。AMD APM 的 GPR 编号 0..15 也把 4 编为 RSP。旧代码 rm==4 拒绝及原型 39 行 rsp_bad 是历史防御性假设，不是架构规则，02b 必须改正，否则无法覆盖 RSP 源。
- 旧注释的 bits[7:6]/bits[9:8] 未在公开 AMD APM 表、KVM、Xen 中找到对应；本报告不把它当作有效备用编码。若目标机 CPUID 不报告 DecodeAssist 或实测 ExitInfo1 不符合规范，只能走字节成功路径；字节失败即按 §4.4 fail-closed，不得恢复猜测位段。

### 2.4 现有原型/模型的差距（不能在接入时照搬）

- m2/prototype/cr_decode_pure.h 的 yghv_crd_reg_from_exit_info1（18–23 行）仍是 bits[7:6]/bit63+bits[9:8]；yghv_crd_decode（31–38 行）只认 bytes[0]==0x0F 或 REX 0x40..0x4F，但不校验 ModRM.reg 是否等于 exit_code 的 CR 索引，也不区分“硬件有效 fallback”和“无解”；39 行拒绝 rm==4；结果只有 OK 与 HW_FALLBACK，永远不失败。
- m2/prototype/cr_decode_pure_check.c 的 c 断言把 RSP 拒解码后回退 RBX，是在编码旧 bug；新模型/新自测必须重写该期望，不能为了保持旧 selftest 通过而保留 RSP 拒绝。
- m2/cr_decode_model.py 的 10 条语料也镜像旧错误：RSP 期望 fallback；硬件 fallback 期望 bits[7:6]/bits[9:8]；且多条字节向量的 ModRM.reg 与 exit_code 指定的 CR 不一致（详见 §6.2）。因此旧模型 10/10 只能作为历史回归，不可作为 02b 正确性 oracle。
- m2/island_range_model.py 的 range_ok：va &= MASK 会静默截断超 64 位输入；win_start+win_size 的窗口溢出未被拒绝；allow_cross_page=True 直接 ok 但调用方并未真正分页；未校验 page_size 为 2 的幂。新纯 range_ok 需按 §3.2 收紧，并把 allow_cross_page 仅定义为“调用方显式分页读”的前置许可。

## 3. 纯解码核心合同（唯一权威实现）

### 3.1 文件位置与编译属性

- 建议新增纯头文件 YuanGuardHV/hv/common/yghv_cr_decode.h；不加入新的 .c/.cpp 翻译单元，不改 build.bat 的 HV_MODULES。现有 /I hv 与 /I hv/common 已使 yghv_hv.cpp 能包含 common/yghv_cr_decode.h；common/ 是 layer_dep_check 的叶子层，只能包含自身（stdint.h/stddef.h），本头文件不包含 ntddk.h、svm_defs.h 或任何项目内部头，保持 C 与 C++17 都可独立编译。
- 所有函数 static inline；无全局变量、无锁、无分配、无等待、无翻译/MM API、无日志调用。函数只吃 exit snapshot 的值和传入的字节/窗口参数。static inline 不导出符号，不形成 island 新入口（让纯逻辑只存在于此头文件，避免在 yghv_hv.cpp 内再复制一份）。

### 3.2 接口与参考实现（代码为设计合同，尚未写入源码）

    #ifndef YGHV_CR_DECODE_H
    #define YGHV_CR_DECODE_H
    #include <stdint.h>
    #include <stddef.h>

    typedef enum {
        YGHV_CRD_OK_BYTES = 0,   /* bytes decoded; gpr valid */
        YGHV_CRD_OK_HW    = 1,   /* architectural ExitInfo1 decoded; gpr valid */
        YGHV_CRD_BAD_BYTES = 2,
        YGHV_CRD_BAD_HW    = 3
    } yghv_crd_status_t;

    typedef struct {
        uint8_t ok;       /* 1 iff gpr is valid */
        uint8_t gpr;      /* 0..15: RAX..R15 in x86 encoding order */
        uint8_t via_bytes;/* 1 iff gpr came from instruction bytes */
        uint8_t status;   /* diagnostic yghv_crd_status_t */
    } yghv_crd_result_t;

    typedef struct {
        uint8_t ok;
        uint8_t index;    /* CR number 0..15; valid iff ok */
    } yghv_cri_result_t;

    typedef struct {
        uint8_t ok;
        uint8_t reason;   /* 0 ok; 1 length; 2 empty window; 3 page_size; 4 addr wrap;
                             5 window wrap; 6 outside; 7 cross-page */
    } yghv_range_result_t;

    static inline yghv_cri_result_t cr_index_from_exit_code(uint64_t exit_code)
    {
        yghv_cri_result_t r = {0u, 0u};
        /* APM: CR writes are 0x10..0x1F. Reads 0x00..0x0F are NOT writes. */
        if (exit_code >= 0x10ULL && exit_code <= 0x1FULL) {
            r.ok = 1u;
            r.index = (uint8_t)(exit_code & 0xFULL);
        }
        return r;
    }

    static inline yghv_crd_result_t decode_cr_write_gpr(
        const uint8_t *bytes, uint8_t n, uint64_t exit_code,
        uint64_t exit_info1, uint8_t decode_assists_supported)
    {
        yghv_crd_result_t r = {0u, 0u, 0u, (uint8_t)YGHV_CRD_BAD_BYTES};
        yghv_cri_result_t ci = cr_index_from_exit_code(exit_code);
        const uint8_t *modrm = NULL;
        uint8_t rex = 0u;

        /* Form A: 0F 22 /r - no REX. Form B: 40..4F 0F 22 /r.
           n is the exact number of valid bytes in the local buffer (<= 8). */
        if (ci.ok && bytes != NULL && n >= 3u && n <= 8u) {
            if (bytes[0] == 0x0F && bytes[1] == 0x22) {
                modrm = &bytes[2];
            } else if (n >= 4u && (bytes[0] & 0xF0u) == 0x40u &&
                       bytes[1] == 0x0F && bytes[2] == 0x22) {
                rex = bytes[0];
                modrm = &bytes[3];
            }
        }
        /* MOV CRn, r64: ModRM.reg (bits 5:3) must name the CR from ExitCode;
           ModRM.mod is ignored by hardware. REX.R must be 0 for CR3/CR4.
           REX.B extends r/m: rm=4 with B=0 is RSP (legal), B=1 is R12. */
        if (modrm != NULL && (rex & 0x04u) == 0u &&
            (uint8_t)((modrm[0] >> 3) & 7u) == ci.index) {
            r.ok = 1u;
            r.gpr = (uint8_t)((modrm[0] & 7u) | ((rex & 1u) << 3));
            r.via_bytes = 1u;
            r.status = (uint8_t)YGHV_CRD_OK_BYTES;
            return r;
        }

        /* Fallback only when the hardware contract is actually present and valid:
           CPUID 0x8000000A.EDX[7] (cached read-only) and bit63=1 (MOV CRx),
           bits[62:4]=0 reserved, bits[3:0]=full 4-bit GPR number. */
        if (ci.ok && decode_assists_supported != 0u &&
            (exit_info1 & (1ULL << 63)) != 0ULL &&
            (exit_info1 & 0x7FFFFFFFFFFFFFF0ULL) == 0ULL) {
            r.ok = 1u;
            r.gpr = (uint8_t)(exit_info1 & 0xFULL);
            r.via_bytes = 0u;
            r.status = (uint8_t)YGHV_CRD_OK_HW;
            return r;
        }
        r.status = (uint8_t)YGHV_CRD_BAD_HW;
        return r;
    }

    /* Half-open [addr, addr+len) contained in [win_start, win_start+win_size),
       with representable last-byte coordinates (fail closed at 64-bit wrap). */
    static inline yghv_range_result_t range_ok(
        uint64_t addr, uint32_t len, uint64_t win_start, uint64_t win_size,
        uint32_t page_size, uint8_t allow_cross_page)
    {
        const uint64_t u64max = ~(uint64_t)0;
        yghv_range_result_t r = {0u, 0u};
        uint64_t last, win_last;
        if (len == 0u || len > 8u) { r.reason = 1u; return r; }
        if (win_size == 0ULL) { r.reason = 2u; return r; }
        if (page_size == 0u || (page_size & (page_size - 1u)) != 0u) {
            r.reason = 3u; return r;
        }
        if (addr > u64max - (uint64_t)(len - 1u)) { r.reason = 4u; return r; }
        last = addr + (uint64_t)(len - 1u);
        if (win_start > u64max - (win_size - 1ULL)) { r.reason = 5u; return r; }
        win_last = win_start + (win_size - 1ULL);
        if (addr < win_start || last > win_last) { r.reason = 6u; return r; }
        if (allow_cross_page == 0u &&
            ((addr & (uint64_t)(page_size - 1u)) + (uint64_t)len) > (uint64_t)page_size) {
            r.reason = 7u; return r;
        }
        r.ok = 1u;
        return r;
    }
    #endif

### 3.3 返回值语义与编码判定

- 成功条件只有一个：ok==1 且 gpr 在 0..15。via_bytes==1 表示字节来源；via_bytes==0 且 ok==1 表示规范硬件字段来源；二者互斥。ok==0 时 gpr 即使为 0 也没有意义，适配器禁止读取任何 GPR。
- 字节语法有意保持窄而严格：恰好 0F 22 /r（n>=3）或 40..4F 0F 22 /r（n>=4），n<=8；ModRM.reg 必须等于 ExitCode 的 CR 索引（3/4）；REX.R=0；仅 REX.B 参与 r/m 扩展。允许 REX.W/REX.X 这些不改变 r/m 的合法位；ModRM.mod 按硬件忽略（不强制 11）。带 66/67/F2/F3/段前缀、LOCK、REX.R=1 或多前缀等超出该窄语法的字节串一律“字节失败”，交给规范硬件 fallback，绝不在适配器里补猜。
- REX.B=0 时 r/m=0..7 -> RAX..RDI（其中 r/m=4 是 RSP，合法）；REX.B=1 时 r/m=0..7 -> R8..R15（r/m=4 -> R12，不是 RSP）。n 是实际复制到本地缓冲的字节数，不是 VMCB 的 NumOfBytesFetched 原值（后者可到 15）。
- 硬件 fallback 必须同时满足：ExitCode 为写范围、CPUID DecodeAssist 已缓存为 1、ExitInfo1 的 bit63=1、bits[62:4] 全 0；此时 gpr = ExitInfo1 & 0xF（完整 0..15）。bit63=0、保留位非零、CPUID 不支持或 ExitCode 非写范围均返回 ok==0。旧位段（例如 bit63 OR (2<<8)）不是合法输入：其 bits[62:4] 非零会被拒绝，不会解码成 RAX 或 R10。
- 失败状态 status 目前只作诊断区分；若实现想进一步区分“DA 截断/坏 opcode/坏 CR 索引/硬件非法”，可加独立 reason 字段，但不得改变 ok/gpr/via_bytes 语义。

## 4. CR-write 适配器接入精确方案

### 4.1 运行时 DecodeAssist 能力缓存

- 在 YuanGuardHV/hv/common/svm_defs.h 43–47 行附近新增：
      #define CPUID_SVM_FEATURE_DECODEASSIST (1u << 7)
  （或用现有 CPUID_AMD_NPT 叶子常量 0x8000000A 直接在 yghv_hv.cpp 本地定义；不要改 svm_defs.h 的现有值。）
- 在 yghv_hv.cpp 定义文件作用域标量（只写一次、之后只读；建议放在 SvHandleVmExit 定义之前、HvRecordFatal 附近）：
      static UINT8 g_yghv_hvDecodeAssistSupported = 0;
- 在 SvVirtualizeAllProcessors（8732 起，8747–8752 行 SvIsSvmSupported 检查之后、创建任何核心线程之前）执行一次：
      int cpu[4];
      __cpuidex(cpu, 0x8000000A, 0);
      g_yghv_hvDecodeAssistSupported =
          (UINT8)(((UINT32)cpu[3] >> CPUID_SVM_FEATURE_DECODEASSIST) & 1u);
  这样 YghvHvEntry:9143 和 9424 两条启动路径都覆盖；线程创建提供同步，VMEXIT 热路径只读该标量，不加锁、不调用 CPUID、不改 VPD 布局。默认 0 是 fail-closed 初始值。

### 4.2 字节来源取得（适配器唯一允许的“不纯”部分）

输入优先级固定为：DecodeAssist 字节（NumOfBytesFetched>0 且计数有效）优先；否则当前自取指路径；字节路径不可用或解码失败后由纯函数决定硬件 fallback；适配器不解析 opcode/位段。

| NumOfBytesFetched n | 适配器动作 | 传给 decode_cr_write_gpr 的 bytes/n |
|---|---|---|
| 0 | 不读 DA；若 curCr3!=0 尝试当前自取指；否则无字节 | 自取指成功时 (ib,take)；否则 (NULL,0) |
| 1..7 | 从 GuestInstructionBytes[0..n-1] 复制 n 字节；不调用自取指 | (ib,n) |
| 8..15 | 只复制前 8 字节，instLen=8；尾部不读；不调用自取指 | (ib,8) |
| >15 | 字段越界（VMCB 只定义 15 字节），视为字节快照不可信；不调用自取指 | (NULL,0) |

补充规则：

- 一旦 DA 提供了有效计数的字节，即使纯解码器返回字节失败（截断、bad opcode、ModRM.reg 不匹配等），也不再回退自取指；直接尝试规范硬件 fallback。来源混合会掩盖快照损坏，且规范硬件字段是独立的第二来源。
- 自取指保留 t39 原路径：gpa = yghv_protect_guest_va_to_pa(curCr3, rip)；gpa!=0 时 pa.QuadPart=gpa，va=MmGetVirtualForPhysical(pa)。这段仍处于 GIF=0 且包含 MmGet*（ARCH-02a 未解决，见 §1 范围边界）；02b 不改 yghv_protect_guest_va_to_pa/MmGetVirtualForPhysical 的调用方式，也不启用 ctx_dm。
- 在 va 非空后，用纯 range_ok 做页内窗口校验，且不再盲读跨越未校验页的 8 字节：令 va64=(uint64_t)(ULONG_PTR)va，off=(uint32_t)(va64 & 0xFFF)，take = (off <= 0xFF8) ? 8 : (0x1000 - off)。调用 range_ok(va64, take, va64 - off, 0x1000, 4096, 0)。仅当 ok 且 take<=sizeof(ib) 时，从 (volatile UINT8*)va 复制 take 字节到 ib，inst=ib，instLen=take。页尾 take<8 时，恰好落在本页内的完整指令仍可解（例如 off=0xFFD 的 3 字节形式）；需要跨页的指令得到截断字节并走硬件 fallback；绝不跨页读未验证映射。若实现阶段认为连 take 截短也不应进入 02b，可把页尾拒绝留给 02a，但不得恢复盲读跨页；本报告推荐上述页内截短。
- ib 必须保持零初始化；传给纯函数的 n 是实际复制字节数 instLen（0..8），不是原始 NumOfBytesFetched。DA 源复制前验证 n<=15，避免越过 GuestInstructionBytes[15]（yghv_hv.hpp 191–192 行）。

### 4.3 纯函数调用与 16 GPR 读取映射

适配器只在取得字节后调用一次：

    yghv_crd_result_t d = decode_cr_write_gpr(
        inst, instLen,
        VpData->GuestVmcb.ControlArea.ExitCode,
        VpData->GuestVmcb.ControlArea.ExitInfo1,
        g_yghv_hvDecodeAssistSupported);

适配器在 CR block 开始处还必须用 cr_index_from_exit_code(ExitCode) 取得有效 ci，并把 rip = VpData->GuestVmcb.StateSaveArea.Rip 保存为局部 const（失败分支和 HvRecordFatal/KeBugCheckEx 需要它）；crIdx 不再由适配器手写 ExitCode & 0xF 得到。当前 case 标签保证 ExitCode 只能为 0x13/0x14；ci.ok==0 只是防御分支，走既有 unexpected-CR 路径（5629–5652），不进入新解码失败路径。

只有 d.ok==1 才计算 newCr。gpr 编号、GUEST_REGISTERS 槽位与读取源如下（槽号均为 15-gpr，偏移为结构内字节偏移）：

| gpr | 寄存器 | GUEST_REGISTERS 字段 | 槽号 15-gpr | 偏移 | 适配器实际读取源 |
|---|---|---|---|---|---|
| 0 | RAX | Rax | 15 | 0x78 | VpData->GuestVmcb.StateSaveArea.Rax（硬件 guest RAX；4946 行也同步到槽 15，但直接读源避免依赖顺序） |
| 1 | RCX | Rcx | 14 | 0x70 | (&GuestRegisters->R15)[14] |
| 2 | RDX | Rdx | 13 | 0x68 | (&GuestRegisters->R15)[13] |
| 3 | RBX | Rbx | 12 | 0x60 | (&GuestRegisters->R15)[12] |
| 4 | RSP | Rsp | 11 | 0x58 | VpData->GuestVmcb.StateSaveArea.Rsp（PUSHAQ 此槽为 -1 占位，禁止使用） |
| 5 | RBP | Rbp | 10 | 0x50 | (&GuestRegisters->R15)[10] |
| 6 | RSI | Rsi | 9 | 0x48 | (&GuestRegisters->R15)[9] |
| 7 | RDI | Rdi | 8 | 0x40 | (&GuestRegisters->R15)[8] |
| 8 | R8 | R8 | 7 | 0x38 | (&GuestRegisters->R15)[7] |
| 9 | R9 | R9 | 6 | 0x30 | (&GuestRegisters->R15)[6] |
| 10 | R10 | R10 | 5 | 0x28 | (&GuestRegisters->R15)[5] |
| 11 | R11 | R11 | 4 | 0x20 | (&GuestRegisters->R15)[4] |
| 12 | R12 | R12 | 3 | 0x18 | (&GuestRegisters->R15)[3] |
| 13 | R13 | R13 | 2 | 0x10 | (&GuestRegisters->R15)[2] |
| 14 | R14 | R14 | 1 | 0x08 | (&GuestRegisters->R15)[1] |
| 15 | R15 | R15 | 0 | 0x00 | (&GuestRegisters->R15)[0] |

说明：(&GuestRegisters->R15)[15-gpr] 只是结构布局；实际实现不要把它写成对 RSP/RAX 的无条件索引。建议在适配器内用如下等价表达式（放在既有 CR 块局部）：

    UINT64 newCr;
    if (d.gpr == 4u) {
        newCr = VpData->GuestVmcb.StateSaveArea.Rsp;
    } else if (d.gpr == 0u) {
        newCr = VpData->GuestVmcb.StateSaveArea.Rax;
    } else {
        newCr = (&guestContext.VpRegs->R15)[15 - d.gpr];
    }

这样 RSI/RDI/R12–R15 等全部由同一个 15-gpr 索引覆盖，不再有旧代码 regIdx[4]={15,14,13,12} 与 8+gpr 的分裂；RSP/RAX 由硬件保存区的准确源覆盖。若实现者希望 RAX 从已同步的 GuestRegisters->Rax 读，也可行，但前提是保持 4946 行在其之前；本设计统一读 StateSaveArea 更易审计。

### 4.4 失败语义与 bugcheck 策略（关键决策）

推荐失败语义（全部满足才算失败）：

- 字节来源无效（无字节、截断、坏 opcode、ModRM.reg 不匹配、REX.R=1、n>8 等）；且
- 规范硬件 fallback 无效（CPUID DecodeAssist 未缓存为支持、bit63=0、bits[62:4] 非零、ExitCode 非写范围等）。

此时：

1. 不计算/不写入 newCr；不对 StateSaveArea.Cr3、StateSaveArea.Cr4、HostStackLayout.Padding1、ControlArea.NCr3、ControlArea.TlbControl、StateSaveArea.Rip 执行任何写操作；不调用 yghv_protect_fake_invpga_armeds 等 fake-alt 副作用；不触碰 EventInj/Cr2。
2. 仅调用既有诊断 HvRecordFatal(VpData->GuestVmcb.ControlArea.ExitCode, rip, VpData->GuestVmcb.ControlArea.ExitInfo1)，随后立即：
      KeBugCheckEx(0xE2, 0x20603,
                   VpData->GuestVmcb.ControlArea.ExitCode,
                   rip,
                   VpData->GuestVmcb.ControlArea.ExitInfo1);
   0x20603 在本基线源码中未被使用（0x20600/0x20601/0x20602 已有，检查无冲突）；它把“不可信 CR 源→拒绝模拟”与既有 0x20602（unexpected CR index）分开，便于 dump 归因。KeBugCheckEx 为既有 fatal 路径已使用的 API，不新增危险 API 类别；HvRecordFatal 为纯内存写，island-safe。
3. 失败分支必须在 5605 行之前终止（noreturn bugcheck），不得落入 5653–5655 的 TlbControl=1 / Rip=NRip。不能在“跳过写”后继续让 guest 执行下一条指令：那会使 guest 丢掉一次 CR 写且状态分裂；也不能不推进 RIP 继续复用同一拦截（死循环/退出风暴）。
4. 不调用 yghv_fail_degrade(1 /* BAD_CR */, ...)：yghv_fail.c 87–93/121–125 行将 BAD_CR 标为可存活且返回 1，其语义是“one store is dropped, old value stands”；这既不是不写猜测值，也不是安全恢复 CR 写。若复用该路径并继续，调用方仍需决定是否推进 RIP/TlbControl，任选都会产生丢写或重复退出；而且会污染 BAD_CR 计数。保持 yghv_fail.c 与 YGHV_FAIL_* 枚举不变，不新增 reason。
5. 既有 unexpected CR index 分支（crIdx 非 3/4，当前 switch 正常不可达）原样保留：仍走 yghv_sentry_escape(YGHV_ESC_CR_VALUE,...)/HvRecordFatal/yghv_fail_degrade(1,...)/必要时 KeBugCheckEx(0xE2,0x20602,...)。本设计的 0x20603 只用于“有效 CR3/CR4 写但源 GPR 不可信”。不把新失败塞进旧 else 分支，以免改变 0x20602 语义或触发可存活丢弃。

论证“保持旧 fallback”不可行：旧 fallback 不是规范 fallback，且 t30/t35 的实机事故已经证明它会选错 GPR。若保留旧 fallback 作为第三层，等于继续允许写猜测 newCr，违反本项要求；因此 02b 的 fallback 只指 §3.3 的规范硬件字段。若未来在目标机发现规范条件不成立，应按 fail-closed 处理并补齐字节/读取路径，而不是恢复旧位段。

### 4.5 成功路径顺序与 ABI 不变量

成功路径严格保持以下顺序（仅替换解码/选 GPR 部分，后续原语句不改）：

1. 读 ExitCode、rip、curCr3、NumOfBytesFetched/bytes、ExitInfo1 快照（局部变量/复制到 ib；不改 VMCB）；取得有效 ci 并调用 decode_cr_write_gpr。
2. d.ok 后按 §4.3 读源 GPR 得 newCr（只读 StateSaveArea/GuestRegisters）。
3. ci.index==3：StateSaveArea.Cr3 = newCr；HostStackLayout.Padding1 = newCr；若 yghv_protect_fake_alt_active() && ControlArea.NCr3 == yghv_protect_fake_alt_pa()：yghv_protect_fake_invpga_armeds(GuestAsid)，ControlArea.NCr3 = yghv_protect_fake_main_pa()，ControlArea.TlbControl = 1（与原位置一致）。
4. ci.index==4：StateSaveArea.Cr4 = newCr。
5. ControlArea.TlbControl = 1。
6. StateSaveArea.Rip = ControlArea.NRip。
7. break 出 switch。

不变量：

- SvHandleVmExit(VpData, GuestRegisters) 签名、返回 BOOLEAN、guestContext.VpRegs 指向 GuestRegisters、switch case 标签均不变；纯头文件 static inline 不新增导出符号。
- 不改 yghv_hv_x64.asm 的 PUSHAQ/POPAQ、0FD0h/5FD0h/6110h/KTRAP_FRAME_SIZE 190h 等硬编码偏移；不改 GUEST_REGISTERS/GUEST_CONTEXT/VIRTUAL_PROCESSOR_DATA/VMCB_CONTROL_AREA/VMCB_STATE_SAVE_AREA 任何成员、大小、对齐或现有 static_assert。
- EventInj 与 Cr2 不被 CR 路径写；本设计不新增 EventInj/Cr2/NCr3 写入条件；不改变 __svm_stgi/IRQL/vmload/退出恢复顺序；不改变 NPF 路径的 HvDecodeStoreGva 等逻辑。
- 新增适配器辅助函数如需要，建议用文件内 static 的 yghv_hv_* 名称；不要新增以 Sv 开头的函数（island_entry_check 以 ^Sv 收集 VMEXIT 根，新 Sv 名称会被误当根并可能扩大闭包/预算），不要用宏或 forceinline 隐藏函数体。

### 4.6 适配器参考骨架（插入 5538–5656 的替换形态，非本次实改）

    /* inside case VMEXIT_CR3_WRITE / VMEXIT_CR4_WRITE */
    {
        const UINT64 exitCode = VpData->GuestVmcb.ControlArea.ExitCode;
        yghv_cri_result_t ci = cr_index_from_exit_code(exitCode);
        const UINT64 rip = VpData->GuestVmcb.StateSaveArea.Rip;
        const UINT64 curCr3 = VpData->HostStackLayout.Padding1;
        UINT8 ib[8] = {0};
        UINT8 instLen = 0;
        const uint8_t *inst = NULL;
        UINT8 n = VpData->GuestVmcb.ControlArea.NumOfBytesFetched;
        yghv_crd_result_t d;

        if (!ci.ok) {
            /* defensive only: current switch labels make this unreachable.
               route to the existing unexpected-CR diagnostic/fatal path;
               this is NOT the source-decode failure path (e.g. reuse
               crIdx = exitCode & 0xF, newCr = 0, then existing else body). */
        }

        if (n > 0u) {
            if (n <= 15u) { /* VMCB GuestInstructionBytes is 15 bytes */
                instLen = (UINT8)((n < 8u) ? n : 8u);
                for (UINT8 q = 0; q < instLen; q++)
                    ib[q] = VpData->GuestVmcb.ControlArea.GuestInstructionBytes[q];
                inst = ib;
            } /* else: corrupted count -> no bytes, no self-fetch */
        } else if (curCr3 != 0ULL) {
            UINT64 gpa = yghv_protect_guest_va_to_pa(curCr3, rip);
            if (gpa != 0ULL) {
                PHYSICAL_ADDRESS pa;
                pa.QuadPart = (LONGLONG)gpa;
                PVOID va = MmGetVirtualForPhysical(pa);
                if (va != NULL) {
                    UINT64 va64 = (UINT64)(ULONG_PTR)va;
                    UINT32 off = (UINT32)(va64 & 0xFFFULL);
                    UINT32 take = (off <= (0x1000u - 8u)) ? 8u : (0x1000u - off);
                    yghv_range_result_t rg =
                        range_ok(va64, take, va64 - off, 0x1000ULL, 4096u, 0u);
                    if (take > 0u && take <= sizeof(ib) && rg.ok) {
                        for (UINT32 q = 0; q < take; q++)
                            ib[q] = ((volatile UINT8 *)va)[q];
                        inst = ib;
                        instLen = (UINT8)take;
                    }
                }
            }
        }

        d = decode_cr_write_gpr(inst, instLen, exitCode,
                                VpData->GuestVmcb.ControlArea.ExitInfo1,
                                g_yghv_hvDecodeAssistSupported);
        if (!d.ok) {
            /* no trusted source: do not touch Cr3/Cr4/Padding1/NCr3/TlbControl/Rip */
            HvRecordFatal(exitCode, rip,
                          VpData->GuestVmcb.ControlArea.ExitInfo1);
            KeBugCheckEx(0xE2, 0x20603, exitCode, rip,
                         VpData->GuestVmcb.ControlArea.ExitInfo1);
        }

        {
            UINT64 newCr = (d.gpr == 4u)
                ? VpData->GuestVmcb.StateSaveArea.Rsp
                : ((d.gpr == 0u)
                    ? VpData->GuestVmcb.StateSaveArea.Rax
                    : (&guestContext.VpRegs->R15)[15 - d.gpr]);

            if (ci.index == 3u) {
                /* exact existing 5606-5624 body: Cr3, Padding1, fake-alt/NCr3 */
            } else if (ci.index == 4u) {
                /* exact existing 5626-5628 body: Cr4 */
            } else {
                /* unreachable for ci.ok writes other than 3/4 in this block;
                   preserve existing unexpected-CR body if desired */
            }
        }
        VpData->GuestVmcb.ControlArea.TlbControl = 1;
        VpData->GuestVmcb.StateSaveArea.Rip =
            VpData->GuestVmcb.ControlArea.NRip;
    }

## 5. 精确修改锚点与不修改面

### 5.1 需要修改/新增

| 文件 | 锚点 | 修改内容 |
|---|---|---|
| YuanGuardHV/hv/common/yghv_cr_decode.h（新增） | 新文件 | 放置 §3.2 三个纯函数和类型；header-only；不加入 HV_MODULES、不新增 .c/.cpp |
| YuanGuardHV/hv/common/svm_defs.h | 43–47 行（SVM CPUID 特性位附近） | 新增 CPUID_SVM_FEATURE_DECODEASSIST (1u<<7)，或保留在 yghv_hv.cpp 局部定义 |
| YuanGuardHV/hv/arch/yghv_hv.cpp | 11–19 行 include 区 | 增加 include "common/yghv_cr_decode.h"；不改变现有 include 顺序/依赖层 |
| 同上 | SvHandleVmExit 定义之前（约 4622 行前，HvRecordFatal 395–405 附近） | 新增 static UINT8 g_yghv_hvDecodeAssistSupported = 0（文件作用域，只写一次） |
| 同上 | SvVirtualizeAllProcessors 8732 起；8747–8752 SvIsSvmSupported 检查后、线程创建前 | __cpuidex(cpu, 0x8000000A, 0) 并缓存 EDX bit7；覆盖 9143/9424 两条调用 |
| 同上 | CR block 5538–5550 | 保留 locals ib[8]/rip/curCr3；crIdx 改为 ci=cr_index_from_exit_code(exitCode)；保留 n 读取但按 §4.2 验证 |
| 同上 | 5552–5569（字节取得） | DA 计数 1..15 复制 min(n,8)，0 才自取指，>15 不取字节不回退自取指；自取指保留 yghv_protect_guest_va_to_pa + MmGetVirtualForPhysical，加入 range_ok 页内 take 读取 |
| 同上 | 5571–5580（内联字节解码） | 整体删除；适配器不得再出现 inst[0]==0x0F/0x22、REX.B 位运算、rm==4 拒绝 |
| 同上 | 5581–5583（GPR 索引） | 改为 d.ok 检查 + §4.3 的 RAX/RSP 特例 + 其余 15-gpr 索引 |
| 同上 | 5584–5604（旧硬件位段） | 整体删除；硬件 fallback 只在纯函数 §3.2 中实现一次 |
| 同上 | 5605 前 | 插入 d.ok==false 的终端失败分支（HvRecordFatal + KeBugCheckEx 0x20603）；不得落入后续写 |
| 同上 | 5605–5629、5629–5652 | CR3/CR4 写入、Padding1、fake-alt/NCr3、既有 unexpected-CR 分支保持原顺序和语句不变 |
| 同上 | 5653–5655 | TlbControl=1、Rip=NRip 保持仅在成功/既有路径后顺序执行 |
| plans/architecture-improvement/m4/cr_decode_model.py（建议新增） | 新文件 | v2 模型/适配器状态机；旧 m2/cr_decode_model.py 保留历史，不改期望去伪装绿灯 |
| plans/architecture-improvement/m4/prototype/cr_decode_pure_check_v2.c（建议新增） | 新文件 | v2 C 独立编译/自测夹具；不加入驱动构建 |
| YuanGuardHV/tests/cr_decode_gate_check.ps1（建议新增，名称可调整） | 新文件+注册到 run_source_checks.ps1 | 唯一解码核心/旧位段/失败不写/锚点静态门禁及自测（见 §6.3） |

### 5.2 明确不必修改

- YuanGuardHV/hv/arch/yghv_hv_x64.asm（PUSHAQ/POPAQ/栈布局/硬编码偏移）；GUEST_REGISTERS、GUEST_CONTEXT、VIRTUAL_PROCESSOR_DATA、VMCB_CONTROL_AREA、VMCB_STATE_SAVE_AREA 结构定义及现有 static_assert。
- SvHandleVmExit 签名/BOOLEAN 返回/switch case 标签/guestContext 初始化（4626–4630、4737–4738、4946、5516–5519）；退出恢复/IRQL/GIF/STGI/vmload；NPF 及其 EventInj/Cr2 处理；RDTSC/CPUID/MSR 等其它 case。
- 5605–5629 的 CR3/CR4 语义主体及 fake-alt/NCr3 条件、5653–5655 的 TlbControl/Rip；既有 unexpected-CR 5629–5652 的 sentry/fatal/degrade/0x20602 语义与 yghv_fail.c 策略。
- YuanGuardHV/hv/protect.c（yghv_protect_guest_va_to_pa/yghv_pt_read 保持 t39）、mem/mem_island.c/.h（ctx_dm 仍失败/未启用）、arch/npt_core.c、features/yghv_guard.c、main.c、build.bat、既有门禁脚本/门禁预算；本次预研也不改这些。
- m2/prototype/cr_decode_pure.h/check.c、m2/cr_decode_model.py、m2/island_range_model.py 作为历史证据冻结（不建议把旧原型直接 include 进驱动，或为了新语义覆盖旧文件）。
- 任何新 IOCTL/结构字段/日志字符串/遥测数组：02c 再做；02b 只用既有 HvRecordFatal 与 bugcheck 参数。

## 6. 静态门禁与模型测试清单（均为待执行计划，本报告未运行）

### 6.1 新模型必测项（建议 m4/cr_decode_model.py，全部自动断言并打印 PASS/FAIL 汇总）

| 编号 | 测试内容与期望 |
|---|---|
| T1 16 GPR/两 CR 全覆盖 | 对 cr∈{3,4}、gpr∈0..15 生成规范字节：modrm=0xC0 OR (cr<<3) OR (gpr&7)；gpr<8 不加 REX，gpr>=8 用 REX=0x41。共 32 条：decode_cr_write_gpr 返回 ok=1、via_bytes=1、gpr 精确、status=OK_BYTES；适配器按 §4.3 从含 16 个不同哨兵的 guest 状态中选出的 64 位值与目标 gpr 哨兵逐一相等。 |
| T2 REX.B / REX.W / 编码边界 | 41 0F 22 D8→CR3 R8；41 0F 22 DC→CR3 R12；41 0F 22 E4→CR4 R12；49 0F 22 D8→CR3 R8（REX.W 不改变源）；0F 22 DC→CR3 RSP；0F 22 E4→CR4 RSP；44 0F 22 D8（REX.R=1）字节失败并走规范硬件；41 0F 22 F8（reg=7）与退出码 0x13 不匹配→字节失败。 |
| T3 RSP 源与占位隔离 | 对 CR3/CR4,RSP 的字节形式期待 OK_BYTES/gpr=4；适配器模型把 GUEST_REGISTERS.Rsp 槽设为 0xFFFFFFFFFFFFFFFF、StateSaveArea.Rsp 设为独特哨兵，断言 newCr 等于 StateSaveArea.Rsp 且不等于占位；REX.B=1 rm=4 必须是 R12，不是 RSP。测试必须能捕获“删掉 RSP 特例”的变异。 |
| T4 RAX 来源 | 模型模拟 PUSHAQ 保存的主机 RAX 垃圾值、4946 行同步和 StateSaveArea.Rax 独特哨兵；断言 RAX 源 newCr 为 guest RAX（读 StateSaveArea.Rax 或已同步槽均可），不能被主机值污染。 |
| T5 cr_index_from_exit_code | 0x10..0x1F 全 16 个映射 0..15（0x13→3、0x14→4、0x1F→15）；0x00..0x0F（尤其 0x03）拒绝；0x20、0x90、0x10013（高位非零）等拒绝；不得用 code & 0xF 把读退出误判为写。 |
| T6 DecodeAssist 有无/优先级 | “有无”包括字节计数有无与硬件能力有无：DA 有效字节优先于自取指（注入自取指毒值/失败，断言仍用 DA）；DA n=0 才走自取指；DA n=1..7 精确传 n；DA n=8..15 只传 8；DA n>15 不读 DA 且不自取指；DA 字节无效时不回退自取指而直接查硬件字段；自取指失败（gpa=0 或 va=0）传无字节；“硬件能力无”另用 decode_assists_supported=0 验证：字节失败时 ok=0，字节有效时仍可成功。 |
| T7 截断/NULL/长度 | bytes=NULL,n=0；NULL,n=8；n=1（仅 0F）、n=2（0F 22）、n=3（41 0F 22 缺 ModRM）、n=9；都不得产生 ok=1 字节结果；有合法硬件字段时分别得到对应 OK_HW，否则 ok=0；有效 3 字节 Form A 与 4 字节 Form B 边界必须 OK。 |
| T8 硬件 fallback 全覆盖 | CPUID DecodeAssist=1 时，对 gpr 0..15 构造 ExitInfo1=(1ULL<<63) OR gpr，逐一得到 OK_HW、via_bytes=0、gpr 精确（覆盖 RSI=6、RDI=7、R12=12、R13=13、R14=14、R15=15）；特别断言旧编码 bit63 OR (2<<8) 因保留位非零而 ok=0。 |
| T9 硬件无效/旧位段负例 | bit63=0（如 e1=(3<<6)）→ok=0；bit63=1 但保留位任一置位（如 e1=(1<<63) OR (2<<8)、(1<<63) OR (9<<8)）→ok=0；decode_assists_supported=0 时即使 bit63+gpr 合法也 ok=0；非写范围 0x00..0x0F、0x20、0x90、0x10013（尤其读退出 0x03）均不产生字节或硬件成功。注意 0x1F 是写 CR15 的合法写退出，cr_index_from_exit_code 应返回 ok=1/index=15；但它不在当前 switch 的 0x13/0x14 路由内。 |
| T10 字节优先于硬件 | 字节有效解出 GPR A，同时 ExitInfo1 合法地指向 B，返回 A/OK_BYTES；DA 有效字节优先于自取指字节，返回 DA 结果。 |
| T11 失败不写/顺序 | 用带哨兵的状态机模拟 VMCB/GUEST_REGISTERS：失败（无效字节+无效硬件或CPUID=0）后断言 Cr3、Cr4、Padding1、NCr3、TlbControl、Rip、NRip、EventInj、Cr2 均与原值完全相同，且 fake-alt invalidation 调用次数为 0，fatal/abort 恰好一次；成功时断言状态变更及写顺序（GPR 读取→Cr3/Padding1/fake-alt 或 Cr4→TlbControl→Rip=NRip）。 |
| T12 range_ok 边界 | 覆盖 len=0/9、addr 回绕、窗口 win_start+win_size 回绕、空窗口、addr 在窗口前/后、末字节恰在窗口端点、页内边界 off=0xFFC len=4 OK、off=0xFFD len=4 页内拒绝、allow_cross_page=1 且窗口覆盖才 ok、page_size=0/非 2 的幂拒绝；Python v2 对 >64 位输入显式拒绝而非 & MASK。 |
| T13 页尾自取指 | 自取指适配器模型：va 页内偏移<=0xFF8 读 8 字节；0xFFD 读 3 字节，3 字节 Form A 可解、4 字节 Form B 截断→硬件 fallback；页尾永不读下一页；range_ok 失败时无字节。 |
| T14 状态诊断 | 断言 OK_BYTES/OK_HW/BAD_* 与 ok/via_bytes 一致；失败结果 gpr 不应被适配器读取（即使 gpr 解码为0）；变异测试确认去掉 d.ok 检查会失败。 |

### 6.2 旧 m2 语料逐条校正表（防止把历史绿灯当新规范）

| 原序号 | 原向量/输入 | 问题 | 新规范处理/修正向量 |
|---|---|---|---|
| 1 | 0F 22 D8, n=3, ExitCode=0x13 | CR3/RAX 合法 | 保留；期望 OK_BYTES RAX |
| 2 | 41 0F 22 C8, n=4, ExitCode=0x13 | ModRM 0xC8 的 reg=1（CR1），与 CR3 不符 | 改 41 0F 22 D8 才为 CR3,R8；期望 OK_BYTES R8 |
| 3 | 0F 22 E3, n=3, ExitCode=0x14 | CR4/RBX 合法 | 保留；期望 OK_BYTES RBX |
| 4 | 0F 22 E4, n=3, ExitCode=0x14, e1=(3<<6) | 向量本身合法（CR4,RSP），旧期望错误 | 期望改为 OK_BYTES gpr=4 RSP；值取 StateSaveArea.Rsp |
| 5 | 41 0F 22 F8, n=4, ExitCode=0x13 | ModRM 0xF8 的 reg=7（CR7），且退出码 CR3 | 改 41 0F 22 D8 测 CR3,R8；另配不同合法 e1 证明字节优先 |
| 6 | n=0, e1=(1<<6), ExitCode=0x13 | bit63=0 且旧 bits[7:6] 非规范 | 旧期望 RCX 作废；合法硬件测试用 e1=(1ULL<<63) OR 1 → OK_HW RCX |
| 7 | bytes=[0F,22], n=2, e1=(2<<6) | 截断；旧硬件格式非规范 | 期望 ok=0（除非另给合法硬件）；合法硬件 RDX 用 e1=(1ULL<<63) OR 2 |
| 8 | bytes=[0F,20,D8], n=3, e1=0 | 读 CR opcode 错误；旧期望 RAX 是猜测 | 期望 ok=0（除非另给合法硬件）；合法硬件 RAX 用 e1=(1ULL<<63) OR 0 且字节先失败 |
| 9 | 41 0F 22 E4, n=4, ExitCode=0x13 | ModRM reg=4（CR4）与 CR3 不符；旧期望 R12 | CR3,R12 用 41 0F 22 DC；若保留 41 0F 22 E4 则 ExitCode 应为 0x14（CR4,R12） |
| 10 | bytes=[0F,22], n=2, e1=(1<<63) OR (2<<8) | 截断；旧 e1 保留位非零（含 [9:8]），规范非法 | 期望 ok=0；合法硬件 R10 用 e1=(1ULL<<63) OR 10 |

旧 m2/cr_decode_model.py 10/10 是历史镜像绿灯；建议不在旧文件上改期望，而新增 m4 v2 模型作为门禁 oracle。两模型运行时应分别打印历史/规范标签，避免把旧 10/10 误报为 02b 通过。

### 6.3 静态门禁清单与建议新增检查

1. 独立编译门：新头文件用 clang-cl /nologo /c /TC /W4 /WX（host 检查）以及 MSVC cl /std:c++17 /W4 /WX 做语法/警告检查；不依赖 WDK 类型；新 check_v2 的预期输出为明确的 CR_DECODE_V2 pass=N fail=0。
2. 唯一解码核心门：建议新增 YuanGuardHV/tests/cr_decode_gate_check.ps1（带自测 planted mutants，并注册到 run_source_checks.ps1；新增脚本会使 docs 统计数变化，实施时同步维护）。规则：
   - 在 yghv_hv.cpp 的 CR block（case VMEXIT_CR3_WRITE 到 case VMEXIT_EXCEPTION_BP，去注释后）必须出现对 cr_index_from_exit_code 和 decode_cr_write_gpr 的调用及 failure branch；不得出现旧的 inst[0]==0x0F、inst[1]==0x22、bits[7:6]（>>6/>>8 取 e1）、rm==4 拒绝、regIdx[4] 或内联 GPR 读取回退。
   - CR block 只允许在 decode 调用与适配器失败/状态判断外出现 GPR 读取；不允许在 yghv_hv.cpp 内复制纯解码逻辑。旧 m2/prototype/cr_decode_pure.h 不得被 hv/** 包含。
   - 适配器必须含 RSP 特例（d.gpr==4 或等价）且读取 GuestVmcb.StateSaveArea.Rsp；自取指读取不得在 range_ok 失败后仍盲读 8 字节；DA 计数必须检查 <=15。
   - 失败分支可提取为文件内 static 的 yghv_hv_cr_decode_fail 辅助函数（DECLSPEC_NORETURN，或调用点后立即 return/不可达），但不得在 KeBugCheckEx 后让控制流落入任何 VMCB 写；RIP 取值必须在任何修改之前保存到局部 rip。
   - 变异自测：把旧 bits[7:6]/[9:8] 规则、删除 REX.B、恢复 rm==4 拒绝、删除 RSP 特例、失败分支落入 TlbControl/Rip、RAX 读主机 PUSHAQ 值、去掉 d.ok 检查分别植入临时副本，gate 必须报 FAIL；干净副本必须 PASS。
3. 现有源码门禁全部运行（只列清单，本报告未执行）：YuanGuardHV/tests/run_source_checks.ps1 及其中的 irql_contract_check.ps1、island_write_check.ps1、island_alloc_check.ps1、island_entry_check.ps1（基线预算 60；当前记录 57 doors，本设计不新增门，期望仍 <=60）、exit_rip_contract.ps1（CR-write 仍须 Rip=NRip）、eventinj_encoding_check.ps1（EventInj 不受影响）、struct_layout_check.ps1、trapframe_guard_check.ps1、layer_dep_check.ps1（新头文件位于 common 叶层）、tu_export_check.ps1（static inline/static 不新增导出）、kernel_offset_check.ps1、docs_check.ps1、source_citation_check.ps1（如 docs 同步）。
4. ABI/差异门：diff 必须显示 yghv_hv_x64.asm、GUEST_REGISTERS/GUEST_CONTEXT/VMCB/VPD 结构定义无改动；除 §5.1 列表外无驱动文件改动；build.bat 源码列表未加入新 .c/.cpp；运行 run_map_checks.ps1（需未来真实构建后）确认 map/布局门禁。
5. 重新扫描门：full_callgraph_scan.py 不新增禁忌 API；已知的 CR 自取指 MmGetVirtualForPhysical 仍是 ARCH-02a hazard（02b 不声称消除）；不允许为了过扫描而删除 t39 self-fetch 或绕过预算。
6. 手工 diff 审计门：5605–5629/5629–5652/5653–5655 语句除必要局部替换外逐行等价；EventInj/Cr2 零写入；失败分支在首个 guest 状态写之前终止。

### 6.4 未来执行命令（计划；本报告没有运行）

    clang-cl /nologo /c /TC /W4 /WX plans/architecture-improvement/m4/prototype/cr_decode_pure_check_v2.c /Fo:%TEMP%\yghv_crd_v2.obj
    python plans/architecture-improvement/m4/cr_decode_model.py
    python plans/architecture-improvement/m2/island_range_model.py
    powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/cr_decode_gate_check.ps1
    powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1
    (未来干净构建后) powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_map_checks.ps1

本报告只确认静态源码/公开资料事实；M2 报告中的旧 10/10 与 11/11 是既往记录，本次未重跑，不能当作新模型通过证据。

## 7. 风险、分步实施与回退

### 7.1 风险表

| 风险 | 级别 | 缓解/结论 |
|---|---|---|
| 直接启用 RSP 但继续读 PUSHAQ 的 Rsp 槽（-1） | 高（会写全 1 的 CR3/CR4） | §4.3 强制从 StateSaveArea.Rsp 读；模型 T3 变异测试；实现 review 专门核对槽 11 含义。 |
| RAX 读 PUSHAQ 主机值 | 高 | 适配器统一从 StateSaveArea.Rax（或确认 4946 已同步）；T4 哨兵测试；不得把读源提前到 4946 之前。 |
| 硬件字段规范理解错误/目标 CPU 无 DecodeAssist | 高 | 用 APM/KVM/Xen 多源核对；新增 CPUID EDX[7] 缓存；只接受 bit63+保留零+bits[3:0]；失败 bugcheck 0x20603，不猜测；上机前先只读核验 CPUID/ExitInfo1 轨迹。 |
| 旧部分硬件 fallback 被保留成第三层 | 高（t30/t35 重演） | 代码中删除 bits[7:6]/[9:8]；静态门禁检旧模式；模型负例强制 bit63=0/旧 e1 返回 ok=0；失败不写任何 guest 状态。 |
| DecodeAssist 字节在 CR 退出上通常 n=0，或字段/计数异常 | 中 | 按 n=0 走当前自取指；n>15 视为损坏回退硬件；DA 有效时只信严格语法并校验 ModRM.reg；不自造位段。 |
| range_ok 被误当成映射验证/页边界盲读 | 高 | 纯函数只做算术/窗口/页内边界；映射存在性仍由 t39 MmGetVirtualForPhysical 及 02a 有界读负责；自取指页尾按 take 截短、不跨页盲读；02a 未解决不宣称。 |
| 新失败分支误落入 TlbControl/Rip 或复用 degrade | 高 | 失败分支 noreturn bugcheck 放在 5605 之前；模型 T11 哨兵；静态门禁确认 0x20603 在首个状态写前且无 yghv_fail_degrade 调用。 |
| 旧模型/旧 selftest 变红或继续绿灯造成误导 | 中 | 保留 m2 历史原件；新增 v2 模型/check 作为门禁；明确旧 10/10 含错误期望；在提交/审查记录中列明。 |
| 新静态检查器/头文件改动 ^Sv 根或门禁预算 | 中 | 纯函数 static inline 头文件；适配器辅助用 yghv_hv_* static，不新增 Sv*；运行 island_entry/alloc/write 等全部门禁，不通过提高预算绕过。 |
| M4 验收“旧危险路径删除或不可达”被误报 | 中 | 02b 只删除旧解码/错误回退；t39 自取指 MmGet* 仍存在并标明属 02a；不把 02b 写成 ARCH-02 全目标完成。 |

### 7.2 分步实施与回退点

- 步骤 0（本预研已完成）：只读核对并写本报告；保存基线哈希（§头）；源树/部署/构建/门禁零改动。回退点 R0：当前源快照即 02a 报告记录的 ARCH-01c 热路径（yghv_hv.cpp 2C069A6E…，protect.c C45994F4…，mem_island.c 891C0C96…）；部署继续保留 t39 84DC9D5B…/334,208，不进行任何服务/驱动操作。
- 步骤 1（离线纯核心）：新增 yghv_cr_decode.h + m4 模型 + v2 check，不接驱动；跑 T1–T14、C/C++ 编译检查、新旧模型分离对照。回退 R1：删除/回退新头文件与离线夹具即可，设备零风险。
- 步骤 2（适配器集成，不上机）：加入 CPUID 缓存、include、CR block 替换、失败分支、静态检查器；运行编译与全套 source gates、diff 审计。若编译或静态门禁失败，回退到 R1/R0 对应文件，不带病放宽门禁。回退 R2：仅撤销 yghv_hv.cpp 的 include/缓存/CR block 改动及新测试脚本，恢复 2C069A6E… 基线；无 ABI 变更，回退面局部。
- 步骤 3（未来实机验证，需 lead/captain 明确批准，本任务不做）：先在 PASSIVE/只读诊断核验目标机 CPUID 0x8000000A.EDX[7] 与 CR 退出 ExitInfo1/字节计数，再按既有实机纪律做正常加载/运行/卸载与 CR-heavy（上下文切换）路径；观察无新 0x20603、无新 1001/6008、invmrun=0、hide/VPD/卸载计数干净。若出现 0x20603，按 dump 保存 ExitCode/rip/ExitInfo1，不恢复旧位段；立即回退 R0 镜像 84DC9D5B…/334,208 和基线源文件，再分析。
- 步骤 4（后续解耦）：待 ARCH-02a 重新设计后来验证通过 bounded/PA 读，再将适配器字节来源替换为有界读取；pure header、GPR 映射和失败语义不变。此步骤不属于 02b。

## 8. 证据与引用

### 8.1 本地只读证据（本次核对）

- plans/architecture-improvement/README.md：M4 目标/实施顺序/验收/回退（284–307 行）；当前状态记录（t39 回退与 84DC9D5B…，ARCH-02 partial/device-current）。
- plans/architecture-improvement/m2/ARCH-02-vmexit-context.md：§3 纯函数候选、§4 旧语料、§9.1 原型/§9.2 hazard 分类。
- plans/architecture-improvement/m2/prototype/cr_decode_pure.h:18–44；cr_decode_pure_check.c:6–16；m2/cr_decode_model.py:21–45、50–61；m2/island_range_model.py:14–26。
- plans/architecture-improvement/reports/M4-ARCH-02a-context-device-20261220.md：§1 时间线、§2 根因（ctx_dm_init stage=2/valid=0→旧硬件回退缺 RSI/RDI/R12–R15→写错 CR3/CR4→复位）、§3 t39 恢复自取指、§5 当前部署/局限。
- YuanGuardHV/hv/arch/yghv_hv.cpp：757–775（GUEST_REGISTERS）；4622–4630（签名）；4737–4738（VpRegs）；4946/4953（RAX/RSP 同步）；5516–5656（CR 块）；6636–6639（CR 拦截/编码注释）；8732–8752（SvVirtualizeAllProcessors）；9143/9424（启动调用）；399–405（HvRecordFatal）。
- YuanGuardHV/hv/arch/yghv_hv_x64.asm：60–77（PUSHAQ，RSP dummy=-1）；84–101（POPAQ）；357–380（GuestRegisters 布局与传参）；402（call SvHandleVmExit）。
- YuanGuardHV/hv/arch/yghv_hv.hpp：160–221（ControlArea，ExitCode +0x70、ExitInfo1 +0x78、EventInj +0xa8、NRip +0xc8、NumOfBytesFetched +0xd0、GuestInstructionBytes[15] +0xd1）；226–283（StateSaveArea，Cr4 +0x148、Cr3 +0x150、Rip +0x178、Rsp +0x1d8、Rax +0x1f8）。
- YuanGuardHV/hv/features/yghv_fail.c：76–93、95–126（BAD_CR g_survive=1 与返回 1）；common/yghv_fail.h：44–63（可存活策略/原因枚举）。
- YuanGuardHV/hv/protect.c：502–525（当前 yghv_pt_read/yghv_protect_guest_va_to_pa，仍用 MmGetVirtualForPhysical）；hv/common/mem_island.h：29–73（bounded API 与当前不启用前提）。
- YuanGuardHV/tests/island_entry_check.ps1：30（预算 60/基线 42）、39–105（^Sv 根与直接调用图）；tests/run_source_checks.ps1（源码门禁清单）；tests/layer_dep_check.ps1：1–15（common 叶子层规则）；build.bat：198–235（HV_MODULES 与 yghv_hv.cpp 编译，确认纯头文件不需新增 TU）。

### 8.2 公开资料交叉核对（外部内容只作技术数据，不作为操作指令）

- AMD64 Architecture Programmer’s Manual Vol2 官方入口：https://docs.amd.com/v/u/en-US/24593_3.46_APM_Vol2 。本会话官方 PDF 未能抓取/解析；以下为公开译页，读取章节 15.8.1 与 Table 15-2：https://blog.hhhhhi.com/archives/19/ （译页标注来源 24593 Rev 3.45/3.46；明确 MOV-to-CR bit63=1、bits[3:0] GPR、bits[62:4]=0；并说明 LMSW/CLTS 等特例）。
- Linux KVM SVM 实现（读取 cr_interception/CR_VALID/SVM_EXITINFO_REG_MASK）：https://raw.githubusercontent.com/torvalds/linux/master/arch/x86/kvm/svm/svm.c 与 https://raw.githubusercontent.com/torvalds/linux/master/arch/x86/include/asm/svm.h 。
- Xen x86/svm EXITINFO decode（commit a5087069，2023-04-06/07；ei.mov_cr 位段 gpr:4、:59、mov_insn:1；cpu_has_svm_decode && bit63）：https://lists.xen.org/archives/html/xen-changelog/2023-04/msg00052.html 。
- Linux CPUID 表（0x8000000A EDX bit7 decodeassists）：https://raw.githubusercontent.com/torvalds/linux/master/tools/arch/x86/kcpuid/cpuid.csv 。
- MOV CR 指令参考（RSP 可作为通用寄存器操作数；#UD 例外不含 RSP）：https://shell-storm.org/x86doc/MOV-1.html 与 https://x86-64.net/insn/mov 。
- KVM DecodeAssist 合成补丁系列（佐证 bit63 OR (modrm_rm & 0xf) 与移位方式，仅作交叉核对）：https://lore.landau.one/lkml/2b30c180a7ec1fb22033cc1b89debc36c9f569d0.1789721173.git.zhang_wei@open-hieco.net/raw 。
