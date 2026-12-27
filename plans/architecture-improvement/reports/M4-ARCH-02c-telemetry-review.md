# M4 ARCH-02c 独立只读复审：每 VCPU 遥测槽 + PASSIVE 聚合（t52 / telemetry review）

- 日期：2026-12-20（本地）；角色：arch02c-review（独立只读复审）。
- 复审范围：只读检查 `YuanGuardHV/hv/arch/yghv_hv.cpp`、备份 diff、`plans/architecture-improvement/m4/telemetry_model.py`、实现记录、静态门禁/构建日志、link map、已链接镜像 `YuanGuardHV/bin/yuanguard_hv.sys` 的反汇编。**未修改任何源码、构建脚本、部署件或文档**；只写本报告；复审期间产生的 4 个临时反汇编/导出清单文件已在读完后删除，未留在仓库。
- 被审对象：`YuanGuardHV/hv/arch/yghv_hv.cpp` 9514 行，SHA-256 `9ED09BA4E966FBD0487DB87445B9FC1ACCF70CEEA175A11B9D038DB9B0EC10F0`（复审开始/结束两次读取一致）；设计基线备份 `work/m4-arch02c/backup/yghv_hv.cpp.bak` 9461 行，SHA-256 `9AB1A15197729E9A3E406CAACB76DA6027E88D34E2CE3CE26BB0698F6198346E`；`git diff --no-index` 为 97 insertions / 44 deletions，全部落在设计 §5.1 指定区域。
- 证据类别：静态源码核对 + 离线模型复跑 + MSVC 对象/链接镜像反汇编 + 构建/门禁日志核对。**未实机、未部署、未做性能测量**；本报告不判断“保留/回退”，只给代码与静态证据的复审 verdict。

## 1. 结论摘要

- **verdict：PASS**。未发现阻断或中/高等级缺陷；4 个 v1 遥测热点均按设计改为槽内 64-bit 原子自增，读侧正确聚合/清零全部 64 槽，旧热点全局已从源码、对象和镜像中消失，哈希槽冲突只合并计数不丢值，未触碰 VPD/VMCB/asm/IOCTL/客户端，也未超范围改动。
- 非阻断 findings（均为 Low/Info，仅注释漂移或已知取舍，不要求 ARCH-02c 返工）：F1 Low 注释残留；F2 Info 离线模型覆盖面有限（自证/文本审计性质）；F3 Info 读侧非原子快照与 reset 非停止世界的已知诊断语义；F4 Info 仍有未纳入 v1 的热点共享原子（设计已声明，不是遗漏）。详见 §11。
- 关键独立证据：`g_yghv_hvTele` 在链接镜像中位于 `0x1400B2FC0`（64B 对齐），下一符号 `g_yghv_hvStormVp` 位于 `0x1400BDFC0`，间距 `0xB000` = 45,056 字节 = 64×704；已链接镜像中 4 类热写分别编译为 `lock inc [r13]`、`lock inc [rax+rcx-0x200]`、`lock inc [r12+rdx+0xB3238]`（`rdx=ImageBase` → +0xB3238 = 基址+0x278 = 632）、`lock add [r13+0x280]` / `lock inc [r13+0x288]`；读侧为 64 次步长 `0x2C0` 的普通 `mov r64` 循环，reset 为 64 次两个 `xchg qword`；旧全局符号名在对象/镜像/源码（除 `control_ioctl.h` 两处历史注释外）均为 0 命中。

## 2. 基线、差异与构建产物

### 2.1 源码 diff（备份 → 当前）

| 设计锚点 | diff 内容 | 判定 |
|---|---|---|
| `:1107-1183`（旧 `:1110-1148`） | 删除 `g_yghv_hvVmmcalls`/`g_yghv_hvExitByCode`/`HvExitCount`；新增 `YGHV_HV_TELE_*` 宏、`typedef struct DECLSPEC_ALIGN(64) _YGHV_HV_TELE_SLOT`、3 条 `static_assert`、`DECLSPEC_ALIGN(64) static ... g_yghv_hvTele[64]`、`HvTeleSlot`/`HvExitCountSlot`/`HvTeleLoad64`/3 个 Sum helper；`yghv_hv_exit_count_of` 改为跨槽求和 | 符合设计 |
| `:1485-1486` | 在 `#define SVM206_MAX_VPD 64` 后加 `static_assert(YGHV_HV_TELE_SLOTS == SVM206_MAX_VPD)` | 符合设计，数值未改 |
| `:1947-1957`（旧 `:1910-1920`） | `yghv_hv_exit_codes_observed` 改为对 78 个 code 各自 `HvTeleSumCode(i) != 0` 计数；循环上界由 `<= HI-LO` 改为 `< CODES`（两者都是 78 次） | 等价，无差一 |
| `:1984-1986`（旧 `:1947`） | 删除 `extern "C" { volatile LONG64 g_yghv_hvExits = 0; }`，留说明注释 | 符合设计 |
| `:2518-2542`（旧 `:2479-2492`） | 删除 `g_yghv_hvHandlerTscTotal/Count` 定义；`yghv_hv_handler_tsc_read` 逐槽累加 total/count 到局部后写 `*total/*count`；`yghv_hv_handler_tsc_reset` 逐槽两次 `InterlockedExchange64(...,0)` | 符合设计 |
| `:2871-2879`（旧 `:2821-2829`） | `yghv_hv_exits_count`/`yghv_hv_vmmcalls_count` 改为 `(LONG64)HvTele*`；签名不变 | 符合设计 |
| `:4688-4700`（旧 `:4639-4647`） | 新增函数局部 `UINT32 teleSlot = HvTeleSlot(VpData);`；入口计数改 `InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits)` | 位置/顺序不变（仍为首个计数、任何分支前） |
| `:4738`（旧 `:4685`） | `HvExitCount(VpData->...ExitCode)` → `HvExitCountSlot(teleSlot, VpData->...ExitCode)`；`:4748 HvStormWatch(VpData)` 原样 | 符合设计 |
| `:5912-5913`（旧 `:5860`） | `case VMEXIT_VMMCALL` 的 `InterlockedIncrement64(&g_yghv_hvVmmcalls)` → `&g_yghv_hvTele[teleSlot].vmmcalls`；后续 RIP/ExitVm 逻辑未动 | 符合设计 |
| `:6481-6489`（旧 `:6428-6436`） | `Exit:` 有效样本条件 `s521_tsc0 != 0 && d != 0 && d < 100000000ULL` 内改为 `InterlockedExchangeAdd64(&...handlerTscTotal,(LONG64)d)` + `InterlockedIncrement64(&...handlerTscCount)` | 条件/位置/顺序不变 |

diff 中没有其它 hunk；`yghv_hv_x64.asm`、`yghv_hv.hpp`、`control_device.c`、`control_ioctl.h`、`main.c`、`build.bat` 的 mtime 均早于本任务（main.c 11:32、control_device.c 07:26、control_ioctl.h 12-12、yghv_hv.hpp 11-29、asm 12-11、build.bat 12:06），02c 仅改 `yghv_hv.cpp`（另有新增的 `telemetry_model.py` 与报告）。

### 2.2 构建与部署镜像（截至复审时）

- 构建日志 `work/m4-arch02c/build_729_final.log`（SHA-256 `E06B0D02158FD58D9FEC9D1073879B7D26A693789F554F0E0628EE6A733D1684`）：`# BUILD_ID=20261220_134931  started=13:49:31  step=206`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`[YuanGuardHV] Build SUCCESS`、`BUILD_EXIT=0`；无 `[FAIL]`；`yghv_hv.cpp` 无编译警告（仅有头文件既有的 C4005/C4083）。
- 候选镜像 `YuanGuardHV/bin/yuanguard_hv.sys`：SHA-256 **`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`**，**335,744 字节**（基线 335,232，+512 字节；因 45,056B 为零初始化 `.data` BSS，文件只增加代码/对齐相关 512B）；map SHA-256 `0D676FA1997FF8068F40D03E7356761758BCD8DF1982456A06F2FEAD06C28EE1`、254,981 字节。`bin/artifact_manifest.json` 于 `2026-12-20 14:02:23 +08:00` 重写（image mtime 14:00:52，大小/哈希与 13:53:45 的 `work/m4-arch02c/artifact_manifest_final.json` 一致——同一候选哈希，属构建后再次签名/校验写入，不影响身份）；签名 `sig=UnknownError`、signer `CN=YuanGuardHV Test`（测试签名）。复审末次查看（14:16）该 manifest 的 generated_at 已变为 `2026-12-20 14:09:58 +08:00`，image 三元组（335,744 / 78A080BF… / map 0D676F…）未变，仅 `deployed.sha256` 随部署同步更新（见下条）。
- **部署件时间线（复审过程中发生变化）**：复审开始至约 14:03，`C:/yghv_pa.sys` 仍 SHA-256 **`34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`**、335,232 字节（与 `work/m4-arch02c/backup/yghv_pa.34038BB4.backup.sys` 相同，部署的是 ARCH-02b 旧镜像），`sc query yghvpa` → `STATE: STOPPED`。**复审撰写期间（约 14:09）操作方把 `C:/yghv_pa.sys` 同步为候选 `78A080BF…/335,744`**：14:16 复查 `C:/yghv_pa.sys` 与 `bin/yuanguard_hv.sys` 均为 `78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`、335,744 字节、mtime 14:00:52；`bin/artifact_manifest.json` generated_at `2026-12-20 14:09:58 +08:00`，其 `deployed.sha256` 已为 `78A080BF…`；`sc query yghvpa` 仍 `STATE: STOPPED`。同窗口出现 `work/device-arch02c/arch02c-load.progress.log`、`arch02c-unload.progress.log` 及 `yghv_pa.34038BB4.before-arch02c.backup.sys`（14:09:05–14:09:43）——这是操作方/父任务的实机步骤，**不在本只读复审范围**；本复审未执行任何部署/服务动作，仅在此记录时间线与 14:03 前“deployed 仍 34038BB4”的观察。
- 旁注（超范围、未核验）：操作方写入的 `work/device-arch02c/arch02c-load.progress.log` 末行 `hv entry rc=0x0`、`hv core barrier: ready=0xc`；`arch02c-unload.progress.log` 含 `hv exits at unload=0x924014`、`hv vmmcall at unload=0x676b`、`hv invmrun at unload=0x0` 且最后 `hv live vpd at end of unload=0x0`。这是父任务/操作方的实机记录，本复审只转述看到的内容，不对其完整性/正确性作结论。
- `dumpbin /exports`：旧/新镜像均无导出函数（Summary 仅有各 section 大小，`.data` 由 0x63C1C 增至 0x6E9EC），删除旧 `extern "C"` 全局未改变任何导出表项。

## 3. (1) per-VCPU 槽设计符合性

- 常量（`:1120-1123`）：`YGHV_HV_TELE_SLOTS 64u`、`MASK 63u`、`CODES 78u`（`0x8d-0x40+1`）、`PAD 48u`（`704 - 8*(4+78)`）。
- 结构（`:1125-1132`）：`exits` @0、`byCode[78]` @8..631、`vmmcalls` @632、`handlerTscTotal` @640、`handlerTscCount` @648、`pad[48]` @656..703。链接镜像反汇编中偏移实测为 `+0x278`(632)、`+0x280`(640)、`+0x288`(648)、stride `0x2C0`(704)，与注释一致。
- `static_assert`（`:1133-1135`、`:1486`）：`sizeof == 704`、`sizeof % 64 == 0`、`offsetof(byCode) % 8 == 0`、`SLOTS == SVM206_MAX_VPD(64)`，编译通过；原有 13 条静态断言全保留，新增 4 条后共 17 条。
- 内存布局（link map）：`g_yghv_hvTele` RVA `0xB2FC0`（十进制末 6 位 0xfc0 → 64B 对齐，`0xB2FC0 % 64 = 0`），`0x1400B2FC0`；紧邻下一符号 `g_yghv_hvStormVp` RVA `0xBDFC0`，间距 `0xB000` = 45,056 字节 = 64×704，未与任何相邻符号重叠；前一符号 `g_yghv_hvForceDevirtTouched` 结束于 `0xB2FA4`，留有 0x1C 对齐间隙。`.data` 虚拟大小 `0x6E9EC`（RVA `0x50000..0xBE9EC`）完整容纳数组 `[0xB2FC0, 0xBDFC0)`，无越节重叠。
- 槽选择（`:1141-1144`）：`(UINT32)(((UINT64)(UINT_PTR)VpData >> 12) & 63)`；对象反汇编（out-of-line 实例）为 `shr rcx,0Ch; and ecx,3Fh; mov eax,ecx; ret`；在 `SvHandleVmExit` 内联为 `shr r10,0Ch; and r10d,3Fh; imul r12,r10,2C0h`，无 `call`、无分支、无内存写，**未调用 `KeGetCurrentProcessorNumber`**。`yghv_hv.cpp` 中 `KeGetCurrentProcessorNumber(` 实际调用点仍为既有的 7 处（6462/7159/7296/7371/7477/8409/8464，均非遥测新增），仅多一条 `HvTeleSlot` 注释里提到该名。
- VpData 页对齐依据 `:3288` `PAGE_ALIGN` + 非对齐时后移一页，VPD 由 `:7244` 分配；槽号不落 VPD/VMCB/asm，仅函数局部 `teleSlot`。
- 冲突策略：不同 VpData 同槽时共享槽内原子计数并按 64 槽求和，完全按设计（合并、无 owner/overflow 槽、保留自加载起累计）。

## 4. (2) 热路径替换正确性（源码 + 已链接镜像反汇编）

`SvHandleVmExit` 在候选镜像中位于 `0x140040D10`（`SvHandleVmExit` 在 map 中 RVA 0x3FD10），关键指令：

| 计数器 | 旧（备份行） | 新源码行 | 链接镜像 | 判定 |
|---|---|---|---|---|
| 总 exit | `InterlockedIncrement64(&g_yghv_hvExits)` `:4647` | `:4700` `&g_yghv_hvTele[teleSlot].exits` | `0x140040D56: lock inc qword ptr [r13]`（r13 = 基址+slot×0x2C0） | 正确，无条件、入口首条计数，任何 `test/je` 分支前 |
| per-code | `HvExitCount(...)` `:4685` → `InterlockedIncrement64(&g_yghv_hvExitByCode[idx])` | `:4738` → `:1151` `&g_yghv_hvTele[slot].byCode[idx]` | `0x140040D5B..77`: 读 `[rcx+0x6070]`；`lea rax,[rcx-40h]; cmp rax,4Dh; ja skip`；`lea rax,[r12+rcx*8]; lea rcx,[tele+8]; lock inc [rax+rcx-0x200]` → `tele+8+(code-0x40)*8` | 窗口 `0x40..0x8D` 不变，索引/边界正确 |
| vmmcalls | `InterlockedIncrement64(&g_yghv_hvVmmcalls)` `:5860` | `:5913` `&g_yghv_hvTele[teleSlot].vmmcalls` | `0x14004174A: lock inc qword ptr [r12+rdx+0xB3238h]`，此处 `rdx=ImageBase`(0x140000000，来自 0x0FA0 `lea rdx,[ImageBase]` 后跳表直达本案)，`r12=slot×0x2C0`，`ImageBase+0xB3238` = 基址+0x278 = +632 = `vmmcalls` | 正确，仅 VMEXIT_VMMCALL case 内 |
| handler TSC | `InterlockedExchangeAdd64(Total)`+`Increment64(Count)` `:6433-6434` | `:6486-6487` 槽内 total/count | `0x140041EFE: lock add qword ptr [r13+0x280h],rax`；`0x140041F06: lock inc qword ptr [r13+0x288h]`；前置 `rdtsc`、`sub rax,rcx`、`test rcx,rcx; je`、`lea rcx,[rax-1]; cmp rcx,5F5E0FEh; ja` | 条件不变（`d!=0` 即 `rax-1 <= 0x5F5E0FE` ⇔ `d-1 <= 99999998` ⇔ `1 <= d < 100000000`；s521_tsc0≠0 另测），仍只在 `Exit:` 唯一出口 |

- `r13` 在入口由 `lea r13,[r8+0xB2FC0]; add r13,r12` 得到槽基址并溢出到 `[rbp+0x98]`（若干分支 reload）；该栈槽位于调用方 asm 提供的 0x20 字节 homing 区内（`yghv_hv_x64.asm:390 sub rsp,80h`，XMM 保存从 `[rsp+0x20]` 起，callee 的 `[rbp+0x98]` = `caller_rsp+0x18`），未覆盖 XMM 保存区，属正常 ABI 使用。
- s521_tsc0 仍为函数局部（`:4687` 声明，`:4792` 赋值），`Exit:` 块仅在 `:6486` 的 handler-cost 计数位置改动，`NT_ASSERT(...Reserved1 == MAXUINT64)` 与 `return guestContext.ExitVm` 未变。
- **旧全局是否仍被热路径原子自增**：否。全树 grep（`YuanGuardHV/` 下 cpp/asm/hpp/c/h）对 `g_yghv_hvExits\b|g_yghv_hvExitByCode|g_yghv_hvVmmcalls\b|g_yghv_hvHandlerTsc` 仅在 `hv/common/control_ioctl.h:278,554` 两处**注释**命中，无代码/符号引用；当前 `yghv_hv.cpp` 0 命中；对象与镜像 map 无这 4 个符号；`dumpbin /disasm` 无对旧名的任何锁操作；链接成功说明无其它 obj 引用。
- 多核同槽为何可接受：每个事件落在 `VpData` 唯一确定的槽，槽内 `lock inc/add` 是 x86-64 原子的读改写（缓存一致性协议串行化同一 cacheline），两核（乃至两个不同 VpData 碰撞到同槽）并发自增不丢、不重复；仅“槽级 per-VCPU 归因粒度”合并，所有对外总量/分码量仍为精确和。热路径只新增常量次位运算/乘法与一次普通栈溢出，未新增任何新的全局共享原子或 API/分配/锁/等待。
- 溢出/回绕：字段仍为 `volatile LONG64`，与旧全局同宽同符号；单槽要到 2^63 次才回绕（以 1e9 exits/s 计需约 292 年），64 槽 UINT64 求和要到 2^64 才回绕（约 584 年@1e9/s），与旧实现同为“不饱和、回绕”语义，未改变。

## 5. (3) 读侧聚合、reset、返回语义与消费者

| 函数（当前行） | 实现 | 镜像/对象验证 | 判定 |
|---|---|---|---|
| `HvTeleLoad64` `:1156-1159` | `return (UINT64)(*p);` | 对象 `?HvTeleLoad64`: `mov rax,qword ptr [rcx]; ret`（单条 64-bit 载入） | 对齐 8B 的普通 64-bit load 在 x64 单拷贝原子，不拆高低 32 位 |
| `HvTeleSumExits` `:1160-1165` | 64 次 `s += exits` | `0x140042BC0`: `xor eax,eax; lea rcx,[tele]; mov r8d,40h; mov rdx,[rcx]; lea rcx,[rcx+2C0h]; add rax,rdx; sub r8,1; jne` | 全 64 槽，正确 |
| `HvTeleSumCode(idx)` `:1166-1171` | 64 次 `s += byCode[idx]` | 对象 `?HvTeleSumCode`: 基址 `tele+8`、`lea rcx,[rdx+rcx*8]`、步长 0x2C0、计数 0x40 | 索引 0..77 由调用方保证，正确 |
| `HvTeleSumVmmcalls` `:1172-1177` | 64 次 `s += vmmcalls` | 对象：基址 `tele+0x278`、步长 0x2C0、计数 0x40 | 正确 |
| `yghv_hv_exit_count_of` `:1179-1184` | 窗口外 `-1`；窗口内 `(LONG64)HvTeleSumCode(code-LO)` | — | 返回 `LONG64`，语义保持；窗口外不读槽 |
| `yghv_hv_exit_codes_observed` `:1947-1957` | 78 个 idx 各自 `HvTeleSumCode(idx) != 0` 则 `n++` | — | 返回 `LONG`（0..78），distinct 非零 code 语义保持；循环 78 次无差一 |
| `yghv_hv_handler_tsc_read` `:2521-2532` | 逐槽 `t += handlerTscTotal; c += handlerTscCount`，写 `*total/*count` | 链接镜像 `0x140043450`: 基址 `tele+0x288`，内层 `mov r8,[rax-8]`(total) 与 `mov r8,[rax+2C0h-0x2C0h]`(count，即 `[rax-0]` 折回 `[rax+2C0-2C0]`)，计数 0x40 | 全 64 槽、单条 64-bit load；非空指针契约与旧相同（`:2530-2531` 直接解引用）；total/count 跨槽读取顺序与旧“先 total 后 count”一致 |
| `yghv_hv_handler_tsc_reset` `:2534-2542` | 64 槽×2 `InterlockedExchange64(...,0)`，只清 total/count | 链接镜像 `0x1400434A0`: `xor ecx/edx; xchg rcx,[rax-8]; xchg rdx,[rax]; lea rax,[rax+2C0h]; sub r8,1; jne`，初值 `rax=tele+0x288`，计数 0x40 | 清零全部 64 槽的 total 与 count；不触碰 exits/byCode/vmmcalls；`xchg` 带隐式 lock；正确 |
| `yghv_hv_exits_count` `:2871-2874` | `(LONG64)HvTeleSumExits()` | — | 签名/语义不变 |
| `yghv_hv_vmmcalls_count` `:2876-2879` | `(LONG64)HvTeleSumVmmcalls()` | — | 签名/语义不变 |

**消费者核对（均未改，读取即聚合）**：
- `main.c:4893-4900` 卸载前快照 `yghv_trace_u64("hv exits at unload", (UINT64)yghv_hv_exits_count())`、`hv vmmcall at unload` — 仍调同名函数，拿到 64 槽和。
- `control_device.c:2334-2380` `IOCTL_YGHV_HANDLER_COST`(0x835)：`:2367` read、`:2368-2370` 写 out[0]=total/out[1]=count/out[2]=__rdtsc()，`op==1` 时 `:2373` reset；读在 reset 前，返回 pre-reset 值语义不变。
- `control_device.c:2382-2430` `IOCTL_YGHV_EXIT_CODES`(0x834)：`:2419` 对 `0x40..0x8D` 每 code 调 `yghv_hv_exit_count_of`，`out[0]=base`、`out[1]=n`、`info` 长度公式未变。
- `control_device.c:2517-2518` `IOCTL_YGHV_EXITMASK`(0x82A)：`out[2]=(UINT64)(INT64)yghv_hv_exit_codes_observed()`、`out[3]=(UINT64)yghv_hv_exits_count()`、`out[5]=(UINT64)yghv_hv_vmmcalls_count()`（`:2548`）；`:2529` out[4]=applied 未变。
- 线格式/结构体/宏/客户端 `yghv_ctl.ps1` 与 `control_ioctl.h` 均未改；`control_ioctl.h` 中旧符号名仅存在于注释（见 F1）。

## 6. (4) 非预期冲突、差一与范围检查

- 全局符号/宏唯一：`g_yghv_hvTele` 在整个 `YuanGuardHV/` 仅 `yghv_hv.cpp` 定义/使用（无其它文件同名 static），`YGHV_HV_TELE_*` 仅本文件；未与既有 `g_yghv_hvStorm*`/`g_yghv_hvLiveVpd`/`g_inVmrunCount` 等重叠（MAP 地址与间距实测）。
- 循环上界：三个 Sum helper 与 read/reset 均 `i < YGHV_HV_TELE_SLOTS`（0x40 = 64 次，反汇编计数寄存器 `r8d/r11d = 40h`，`sub 1; jne` 结构）；`observed` 为 `i < CODES`（0x4E=78 次）；`reset` 为 `0x40` 次双 `xchg`。无差一。
- `YGHV_HV_TELE_PAD` 编译期算出 48（`sizeof` 断言 704 兜底）；若将来改 LO/HI 导致 pad 负值会在编译期暴露（无符号巨大数组/断言失败）。
- `teleSlot` 为 0..63 由 mask 保证；`HvExitCountSlot` 在 `code - LO` 前先判 `LO <= code <= HI`，反汇编 `cmp rax,4Dh; ja` 对应 78 个合法索引（0..77）。
- 调用方局部栈槽 `[rbp+0x98]` 落在 asm 的 0x20 字节 homing 区（见 §4），未越界；`SvHandleVmExit` 的 callee-saved 寄存器保存/POPAQ/返回路径与 asm 契约不变。
- 未新增/改动 `static_assert` 以外的布局检查；VPD/VMCB/GUEST_REGISTERS 的 13 条原有断言与 asm 偏移文件未改。

## 7. (5) 未覆盖热点与超范围改动

- 设计 §2.2 明确不纳入 v1 的热点全部保持原样：`yghv_sentry.c` 的 exit-latency（`KeGetCurrentProcessorNumber`+`g_exit_count/total/worst`）、TSC 策略共享原子（`g_TscOffset/Mode/InterceptArmed` 等，已链接镜像 `SvHandleVmExit` 内仍可见 `lock cmpxchg [g_TscMode]`/`[g_TscOffset]`、`lock inc [g_Tsc*]` 等）、CPUID 策略、NPF/VR/DENY/#DB 环索引、`g_inVmrunCount` ASM `lock inc/dec`、`HvStormWatch` 的槽/触发计数、BP/INT3/DR 条件计数。复核未发现被误改（diff 仅声明的 hunk；`yghv_hv.cpp` 行号偏移正好 +53）。
- `HvStormWatch` 仍在 `:4748` 调用，原样。
- 超范围改动：无。源码只动 `yghv_hv.cpp`；新增 `plans/architecture-improvement/m4/telemetry_model.py`（模型，符合设计 §6.1.1 的产物安排）与本任务报告；未改 `control_device.c`/`main.c`/`control_ioctl.h`/`yghv_ctl.ps1`/`build.bat`/`.gitignore`；未 commit/push。
- 未声称已消除全部 VMEXIT 争用（实现记录与设计均如实声明），符合 §8.6。

## 8. (6) 离线模型断言可靠性

- 复跑确认：`python plans/architecture-improvement/m4/telemetry_model.py --source YuanGuardHV/hv/arch/yghv_hv.cpp` → `ARCH02C_TELEMETRY pass=30 fail=0`，exit 0（与 `work/m4-arch02c/telemetry_model_output.txt` 一致，文件 SHA-256 `EEDBF040F4C4402EF5C049279175BEE53E81F8A0B65B36347A010F012B7E4037`；模型脚本 SHA-256 `50C6B2704D163A8FA26689FDE5B202848E58070AC2308E6BDE45AA8074F11A18`）；不带 `--source` 时 26/26（4 条 T9 文本审计不执行）。
- 覆盖到的有效点：T1 布局常量算术（704/64/45056）；T2 64 个低页位各落一槽；T3/T7 碰撞合并总计不变；T4 单 VPD 分布/exits/vmmcalls/tsc/observed/reset 只清 TSC；T5 窗口外 code 不计 byCode 仍计 exits、查询返回 -1；T6 6 线程多 VPD（含碰撞）精确总计与快照非递减；T8 observed 计 distinct 非事件；T9 仅 4 条源码文本断言（HvTeleSlot 区间无 KeGetCurrentProcessorNumber、无旧遥测全局定义、热写字符串存在、读使用 HvTeleLoad64）。
- **盲区（不构成阻断，因为另有源码+反汇编+编译期断言佐证）**：
  1. 模型是 Python 再实现（`SLOTS=64/CODES=78/STRIDE` 独立硬编码），不是从 C 源码/对象解析；存在与源码“同构自证”风险——若 C 的布局/循环/索引与 Python 假设不一致，模型不会失败（例如模型不解析 `static_assert`、不校验 C 实际偏移；本次由 map/反汇编独立补证）。
  2. 并发用粗粒度 `threading.Lock` 模拟，读者 `sum_exits` 在 GIL 下近似原子；没有建模 C 的“逐槽普通 volatile 64-bit 载入的跨槽非原子快照”、没有让读者看到部分槽旧/部分槽新、也没有建模 `handlerTscTotal` 与 `handlerTscCount` 两字之间的读取窗口；不能作为内存序/真实并发正确性的证明。
  3. 完全不建模 `yghv_hv_handler_tsc_reset` 与并发 exit 的交错（例如 reset 清 total 后、清 count 前，exit 完成 `add total` 又完成 `inc count`，或 exit 的 add 在 reset 清 total 前、inc 在 reset 清 count 后 → count=1,total=0 的瞬时不一致），也不建模多 IOCTL 并发 read/reset。
  4. 无溢出/回绕/负值测试（Python 大整数不回绕，不模拟 LONG64 2^63 或 UINT64 2^64 边界）；无对齐/撕裂的代码生成测试（依赖源码文本而非反汇编）。
  5. T9 文本检查较脆：`'static __forceinline UINT32 HvTeleSlot'` 切片、精确子串如 `InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits)` 依赖格式；未检查 `handlerTscCount` 热写、未检查读侧 4 个聚合函数是否真的循环 64 槽、未检查 reset 双字段、未检查代码窗口常量未变、未检查 asm/map。
  6. `T1 slots == 64: SLOTS == 64 and SLOTS == 64` 是恒真重复；T2 只验证构造性输入，不证明真实分配的 VpData 页号分布；T6 “all 64 slots used” 由构造输入决定，非统计性质。
- 其他模型回归日志（`work/m4-arch02c/m-*.txt`）仅作旁证，未逐个复跑；本次未发现与 02c 相关的回归迹象。

## 9. (7) 静态门禁与构建日志数据

来源：`work/m4-arch02c/gate-*.ps1.log` 与 `final-*.ps1.log`（内容一致）及 `build_729_final.log` 内嵌门禁输出。

| 门禁 | 结果 | 关键数字 |
|---|---|---|
| `island_alloc_check.ps1` | PASS（exit 0） | `island alloc: no allocation is reachable from a VMEXIT root (0 of 88 allocation call site(s) are inside the island; 140 function(s) in the island set)`；7 条 self-test 全过 |
| `island_write_check.ps1` | PASS | `195 write-API call site(s) inspected, none reachable from a VMEXIT root (140 function(s) in the island set)` |
| `irql_contract_check.ps1` | PASS | `functions parsed: 1035`；`island set: 143 functions reachable from 17 VMEXIT root(s), 11 of them *_bare`；无未配对 hide、无间接调用 |
| `passive_api_check.ps1` | PASS | `11 call site(s) ... none reachable from a VMEXIT root, all reachable from a PASSIVE root (140 function(s) in the island set, 778 from the PASSIVE roots)` |
| `island_entry_check.ps1` | PASS | `140 function(s) reachable from 17 VMEXIT root(s); 57 door(s) in (baseline 42, budget 60)` — 门数未增 |
| `eol_check.ps1` | PASS | `215 text file(s) scanned; 0 mixed; 1 allow-listed`；self-test 过 |
| `exit_rip_contract.ps1` | PASS | `38 case(s) in 13 fallthrough group(s); 38 VMEXIT case(s); 4 inject, 31 advance`；self-test 过 |
| `source_citation_check.ps1` | 初始 FAIL → 最终 PASS | 初始 `citation.log` 报 `HANDOFF.md:7601` 引 `yghv_hv.cpp:8727` 为空行（+53 行漂移）；citation-sync 后 `citation2.log` / `final-source_citation_check.ps1.log`：`122 citation(s) in 5 document(s); 121 resolved; 1 [HIST]; 27 fenced`，`[PASS] citations` |
| `docs_check.ps1` | 构建内 PASS；独立日志仅 SKIP counts | 构建内两次带 counts PASS：`43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`；`final-docs_check.ps1.log` 因 `tests/check_stats.txt` 当时不存在显示 `[SKIP] checker counts unverified`（非 FAIL） |
| 构建内其它 | PASS | `ioctl_parity`（C=63 PS=63 Java=63）、`op_table`（89 op/86 distinct case）、`command_parity`（PS=89 Java=18）、`safety_checks`、`struct layout`、`map-level checks` 等全部 PASS；`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS` |

注：岛内可达函数数由旧日志 `work/f3/actual-neg-fi0.log` 的 139 增至 140（新增 static `__forceinline` helper 之一进入可达图），但 doors 仍 57、预算 60，无新 extern root/新入口，符合设计 §7.1 说明。

## 10. 反例/边界分析（多核同槽、reset 并发、溢出、读侧撕裂、对齐）

1. **多核同槽并发自增**：核 A/B 同时 `lock inc [slot]`（即便 VpData 不同而低 6 位页号相同，或同一 VpData 被两核同时使用）→ x86 原子 RMW 在 cacheline 上互斥完成，两增量都生效；不存在读-改-写丢更新；只是该槽值=两 VpData 之和，无法拆回单 VCPU。设计明确接受。**非缺陷**。
2. **reset 与 exit 并发**：reset 逐槽 `xchg total=0`、`xchg count=0`。可构造：exit 在某槽 i 上已完成 `lock add total`（d 已加入），reset 随后清 total=0、清 count=0，随后 exit 执行 `lock inc count` → 新窗口 count=1、total=0（avg=0）；或 exit 的 `add total` 落在 reset 清 total 之后、`inc count` 落在 reset 清 count 之前 → total 保留、count 被清（count 少 1）。旧实现两个全局 `InterlockedExchange64` 也有同型窗口，新实现窗口按 64 槽放大但性质相同（读侧重置本就是“非停止世界”诊断窗口，不做多字事务）。**已知取舍，已写入设计 §4.1/§4.2 与实现 §1.4**；不要求返工。若未来要求 avg 严格一致，需 seq/停止世界协议（超出 02c v1 范围）。
3. **读侧跨槽撕裂/一致性**：硬件层每个 8B 对齐字段单次 `mov r64` 不撕裂（对象/镜像已证）；但 `HvTeleSumExits` 等 64 次载入之间并发 exit 可使总和为“读取开始到结束之间的某值”——只会滞后，不会超过真实累计（每槽单调不重置），下一轮补齐；`out[2]`（observed，78×64 次载入）与 `out[3]`（exits，64 次载入）为两次独立聚合，可能来自不同瞬间；`handler-cost` 的 total/count 也可能跨窗口。旧实现是两个全局独立原子读，同样非事务快照；新实现窗口更大但语义同类。**已知取舍**。
4. **计数溢出**：每槽 signed LONG64，回绕点 2^63（约 9.22e18）；64 槽 UINT64 和回绕点 2^64。实际速率（历史 ~8e8 total exits、MHz 级瞬时）下不可达；回绕算术模 2^64 与旧全局一致，无饱和/截断差异。负值仅在回绕后出现，同旧语义。**非缺陷**。
5. **64 位对齐与代码生成**：`g_yghv_hvTele` 基址 0x…2FC0（64B 对齐）、结构 stride 704（64 的倍数）、exits@0/byCode@8+vmmcalls@632/total@640/count@648 全为 8 的倍数；已链接镜像中所有载入为目标地址的 `mov r64,[...]` 单条指令；`lock` RMW 亦全为 qword 对齐地址。即使 `VpData` 万一未页对齐，hash 仍只取 `(ptr>>12)&63` 落在 0..63，不越界、不影响总量正确性（仅更易碰撞）。**非缺陷**。
6. **`teleSlot` 局部可被 asm/中断破坏？** 它只是 `SvHandleVmExit` 的普通栈局部（且入口即载入寄存器/溢出到本帧栈槽），不写 VPD/VMCB；guest 不可见；`GIF=0`、`STGI/CLGI` 顺序未动。**非缺陷**。

## 11. Findings 与 verdict

**verdict: pass**（无阻断；以下仅 Low/Info 观察项，不要求 ARCH-02c 修订）。

| ID | 严重度 | 位置 | 问题 | 所需修复 |
|---|---|---|---|---|
| F1 | Low（注释/文档漂移，非语义） | `YuanGuardHV/hv/arch/yghv_hv.cpp:2513-2516`（旧注释仍写 “Two shared accumulators updated once per exit… ~22,700 InterlockedAdd64/s”）；`:1959-1977` 注释仍以已删除全局的“instrument”口径叙述（后有 ARCH-02c 注）；`YuanGuardHV/hv/common/control_ioctl.h:278,554` 注释仍写 `(g_yghv_hvExits)`、`g_yghv_hvExitByCode` | 注释指向已不存在的旧全局，易误导后来读者；代码/ABI/IOCTL 无影响 | 无需在 02c 修复（可选：后续文档同步时把这些注释改为 `g_yghv_hvTele[]` 聚合口径；若改 `control_ioctl.h` 注释需另报并重跑 IOCTL parity/docs） |
| F2 | Info | `plans/architecture-improvement/m4/telemetry_model.py` | 模型是独立 Python 再实现 + 粗锁并发 + 4 条子串式源码审计，存在同构自证与多类盲区（详见 §8：未建模 reset 竞态、跨槽非原子快照、溢出回绕、C 真实布局/对齐、`handlerTscCount` 热写、读循环上界等）；不可作为并发/内存序/布局的证明 | 无需 02c 修复；其结论仅作辅助，已由编译期 `static_assert` + map + 已链接镜像反汇编独立补证。后续若扩展，建议补 reset 竞态模型与从 C/对象抽取布局/循环的断言 |
| F3 | Info（已知取舍，设计已声明） | `yghv_hv.cpp:1156-1177,2521-2542`；`control_device.c:2367-2373` | 读侧 64 槽非原子快照：并发 exit 时 total/byCode/observed/handler TSC total/count 可瞬时滞后或来自不同窗口；reset 逐槽 `xchg` 非停止世界，reset 并发时可出现 total/count 不配对或窗口边界样本归属偏移（旧实现同类，新实现循环 64×） | 无需 02c 修复；设计 §4.1/§8.1-8.2 与实现 §1.4/§6 已如实声明。仅限诊断读数，不得被当作多字事务保证 |
| F4 | Info（设计边界，非遗漏） | `yghv_sentry.c`、`g_Tsc*`、环索引、asm `g_inVmrunCount`、`HvStormWatch` 等 | v1 之外仍有每-exit 共享原子/`KeGetCurrentProcessorNumber`（sentry、TSC 策略块、环、ASM lock inc/dec 等），本次未消除全部 VMEXIT 争用 | 无需 02c 修复；实现记录 §1.5/§6 已声明不得声称全部消除，需按设计 §6.2 另行实机测量决定保留/回退 |

### 复审限制
- 本次为静态/离线复审：本复审未部署、未 `sc start/stop`、未做实测性能；复审期间（约 14:09）操作方已另行将候选 `78A080BF…/335,744` 同步部署到 `C:/yghv_pa.sys` 并留下 `work/device-arch02c/*.progress.log`，其加载/卸载结果与本复审无关且未由本报告核验。是否保留 02c 仍须按设计 §6.2 的固定负载实测（≥3% 改善门限）另行决定，本报告不替代实机验收。
