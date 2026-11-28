# YuanGuardHV 主计划表（418 条功能路线图）

> 编制依据：D:/Users/Administrator/Desktop/target.txt（418 条 / 44 大类 + 3 总则）结合 YuanGuardHV 当前实情（9.631，2026-11-15）。
> 对外口径只讲反作弊；「反作弊调试器」内部双面定位见 docs/YUANMOD_HANDOFF_CURRENT.md。本文只写计划，不写入 archive。

## 〇、总则（三条，硬约束，全文遵守）

1. **效果最佳化** —— 不因为复杂就舍弃效果。效果最好的优先实现，效果不好的优先淘汰；不考虑简单与否。
2. **优先本地提交** —— 不推送远端 GitHub；推送 GitHub 必须每次单独得到明确许可。
3. **卡住不放弃** —— 某问题连续 2–3 次重启仍不能解决 → 搜参考资料 / 参考项目 → 实在不行暂标「跳过」但登记待回，等其他解决后再回来。

## 一、实情基线（YuanGuardHV @ 9.631）

- **定位**：AMD-V (SVM/NPT) 隐形 hypervisor。对外 = 客户端完整性保护 / 反作弊内核组件（README、CHANGELOG、GitHub 描述、Release 只讲这一半）；对内 = 反作弊调试器（既能自由修改其他游戏/进程，又能防其他进程修改）。两端共用同一套 NPT 影子页 + 岛内核判。
- **构建**：YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1；镜像 4FFAB43A… 256,384 字节；设备名动态随机 8-hex 后缀（YuanGuardHV_xxxxxxxx）。
- **静态门**：41 源级脚本 / 157 PASS / 112 自检，全绿。
- **已上机能力面**：进程控制 16 op、注入 6 op、页表 5 op、窗口 4 op、CPUID 门铃 8 op、内存引擎（物理映射 / 影子页 IO / NPT 重定向 + 按 PID 六类读写）、驱动基础设施全链。

### 已判死 / 已收回（换路线，不再硬试）

| 项 | 判死原因（实测） | 换成 |
|---|---|---|
| 线程链表摘链隐藏（旧五形态） | 一活 ETHREAD 不能离开进程线程链表，PspExitThread 要 join 兄弟线程，不崩但走不完 | 第六形态 InsertHeadList（9.610–9.616，可逆） |
| 进程隐藏 op9（摘链） | 同上 | 默认拒绝，改走 NtQuerySystemInformation 视图过滤（二 271） |
| 令牌 do_steal 转交 | 0x18：伪造引用换真对象；EX_FAST_REF 的 nibble 不是引用计数 | 只读（9.618 删写路径） |
| mem-bp 的 DR 形态 | dr7 cores=0：SvDrApplyOnCore 在 host 上下文走 CPUID_FAKE_VPD，只在 guest 应答 | NPF / INT3 两形态（六 85/86） |
| 给普通进程写 0x62 冒充 PPL | 字节本身不是权限，签发者身份才是 | 只做「真 PPL 降级」（op2，实测 services.exe 真闸门） |

## 二、418 条功能路线图（按 44 大类逐条）

状态：✅ 已建成并上机 ｜ 🟡 骨架 / 部分 ｜ 🔴 已判死（换路线）｜ ⬜ 计划中（未做）
优先级：P0 效果最佳且顺手 ｜ P1 核心 ｜ P2 增强 ｜ P3 长期专项

### 一、进程控制（1–16）— 14✅ 1🟡 1🔴 · P0

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 1 | 进程快照 | ✅ | op0 SNAPSHOT |
| 2 | 进程查询 | ✅ | op1 QUERY |
| 3 | PP/PPL 保护级别修改 | ✅ | op2；实测真闸门（services.exe Level 0x61 清 0 后 OpenProcess 从 DENIED 变 GRANTED） |
| 4 | 暂停进程 | ✅ | op3 |
| 5 | 恢复进程 | ✅ | op3 |
| 6 | 强制结束进程 | ✅ | op4；flags bit0 清保护字节 / bit1 自动重试 / bit3 first-fail 测试钩子（9.631） |
| 7 | 偏移表诊断 | ✅ | op5；本机 thread_list_head 0x5E0、unique_process_id 0x440 等与公开调试器一致 |
| 8 | 特征码诊断 | ✅ | op6 |
| 9 | 线程枚举 | ✅ | op7；实测 29 线程 |
| 10 | 令牌偷取 | 🟡 | op8 只读 ✅；do_steal 转交已判死（9.618）——只保留读 |
| 11 | 进程隐藏 | 🔴 | op9 默认拒绝；摘链判死 → 走 NPT 视图过滤（二 271） |
| 12 | 句柄降权 | ✅ | op10 GUARD（ObRegisterCallbacks） |
| 13 | 句柄降权诊断 | ✅ | op11 GUARD_STATS（含 stats2） |
| 14 | 伪装进程映像名 | ✅ | op12 |
| 15 | 令牌提权 | ✅ | op13 ESCALATE |
| 16 | 线程隐藏 | ✅ | op14；第六形态 InsertHeadList 真摘链、可逆，上机 hide→18 / unhide→19 / kill 后 alive False |

### 二、注入原语（17–38）— 10✅ 5🟡 7⬜ · P0（23–38 是改得动的核心深度；23–28 于 9.632 落地并上机取证，29–31 于 9.645 落地未上机）

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 17 | 分配内存 | ✅ | inject op0 ALLOC |
| 18 | 写内存 | ✅ | inject op1 WRITE |
| 19 | 释放内存 | ✅ | inject op2 FREE |
| 20 | 创建线程 | 🟡 | inject op3；骨架在，落地执行待上机证 |
| 21 | APC 排队 | 🟡 | inject op4；骨架在 |
| 22 | 注入统计 | ✅ | inject op5 STATS |
| 23 | Section 映射注入 | ✅ | inject op6 `section`；`ZwCreateSection(SEC_IMAGE)` + `ZwMapViewOfSection`，先按首选基址、占用才空地址重试，映射后回读头校验。**只映射不修 IAT、不跑 TLS、不调 DllMain**，所以 op6 成功 ≠ 可运行 |
| 24 | Manual Map 注入 | ✅ | inject op7 `manual`；读文件→按文件布局解析→按目标回读校验三项→重定位→填导入→按节降权。布局失败释放，TLS/entry 失败保留镜像并报 stage 位 |
| 25 | 重定位修复 | ✅ | inject op8 `reloc`；只吃 DIR64 与 ABSOLUTE，PE32 直接拒；delta==0 报「无需重定位」而不是 0 条 |
| 26 | IAT 填充 | ✅ | inject op9 `import`；OriginalFirstThunk 优先，序号导入走低 16 位；缺模块报 `first_missing` 名并 fail closed（不递归映射依赖） |
| 27 | TLS 回调执行 | ✅ | inject op10 `tls`；默认只枚举（地址回到 `Q_TLS_FIRST` 起的槽位），带 `run` 才逐个走桩调用。上机实测 msimg32 报 0 回调，与它 TLS 目录 RVA=0 一致 —— 0 是正确读数 |
| 28 | DllMain 调用 | ✅ | inject op11 `entry`；72 字节 x64 桩设 (hinst, DLL_PROCESS_ATTACH, NULL)，mailbox 地址存**栈帧**而非易失寄存器，RAX 写进 `[mailbox+8]`、done 最后写；驱动侧 5ms 轮询、上限 3s，超时那两页不释放。实测 msimg32 返回 `0x7FFBED146B01` —— 是 DllMain 的真实返回值，不是 1 不等于失败 |
| 29 | Thread Hijack（改 RIP） | 🟡 | inject op13 `hijack`（9.645）：`PsSuspendProcess` 冻结进程 → `PsGetContextThread` → 改 RIP/RSP/RCX → `PsSetContextThread` → **无条件回读校验**（不符报 `E_VERIFY` 25）→ 解冻。**未上机** |
| 30 | Suspend/Resume 改 CONTEXT | 🟡 | inject op12 `ctx`（9.645）：同 29 但不强制写 RIP（`new_rip==0` 只读回）。「挂起线程」在内核里不存在（km 头文件零命中、`ntoskrnl` 无 `*SuspendThread*`），粒度只能到进程 —— 这一条的形状是被这个事实决定的，不是选的。**未上机** |
| 31 | Early Bird APC | 🟡 | inject op14 `early`（9.645）：冻结 → 取上下文 → 排队 APC → 再取上下文比对 **RIP 未移动**（证明它真的停在原地）→ 解冻；`RESUME` 位强制，因为没有 unfreeze op，冻了不解就是永久挂死。**未上机** |
| 32 | Process Hollowing | ⬜ | P1 |
| 33 | Process Doppelgänging | ⬜ | P2 |
| 34 | Process Herpaderping | ⬜ | P2 |
| 35 | 远程 DLL 注入 | ⬜ | P1 |
| 36 | shellcode 注入 | ⬜ | P1 |
| 37 | ETW 抑制（patch EtwEventWrite） | ⬜ | P2 |
| 38 | ETW 抑制（patch NtTraceEvent） | ⬜ | P2 |

### 三、页表分析（39–53）— 6✅ 9⬜ · P1

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 39 | CR3 解码 | ✅ | pt op0；实测 raw 0x385309000 dtb 一致 |
| 40 | 页表树遍历 | ✅ | pt tree |
| 41 | 范围映射 | ✅ | pt map |
| 42 | 页清单 | ✅ | pt pages |
| 43 | 页表统计 | ✅ | pt stats |
| 44 | 物理页反查 VA+进程 | ✅ 9.692 | `mem-pte rev` |
| 45 | PTE 位扫描（NX/COW/Global/Dirty/Accessed/PK） | ⬜ | P1 |
| 46 | PML4 自映射检测 | ⬜ | P1 |
| 47 | 影子页逐字节 diff | ⬜ | P1（内存引擎已用影子页，diff 是增强） |
| 48 | 2MB→4KB 动态 split | ⬜ | P2 |
| 49 | split 产物合并回 2MB | ⬜ | P2 |
| 50 | ASID 分配/回收 | ⬜ | P2 |
| 51 | INVLPGA 按 ASID 精确失效 | ⬜ | P2 |
| 52 | INVLPGA ASID 参数记录 | ⬜ | P3 |
| 53 | INVLPG 单页失效记录 | ⬜ | P3 |

### 四、窗口防截图（54–65）— 3✅ 1🟡 8⬜ · P2

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 54 | 设置 DisplayAffinity | ✅ | win op0 SET |
| 55 | 查询 DisplayAffinity | ✅ | win op1 GET |
| 56 | 防截图统计 | ✅ | win op2 STATS |
| 57 | 窗口消息注入 | 🟡 | win op3 POST；骨架在 |
| 58 | WDA_EXCLUDEFROMCAPTURE | ⬜ | P2 |
| 59 | NtUserSetWindowDisplayAffinity 直接系统调用 | ⬜ | P2 |
| 60 | DWMWA_EXCLUDED_FROM_PEEK | ⬜ | P2 |
| 61 | DWMWA_CLOAK | ⬜ | P3 |
| 62 | DWM thumbnail 排除 | ⬜ | P3 |
| 63 | 逐 HMONITOR 设置 | ⬜ | P3 |
| 64 | GetWindowDC+BitBlt 路径检测 | ⬜ | P2 |
| 65 | PrintWindow 路径检测 | ⬜ | P2 |

### 五、无痕通信（66–81）— 8✅ 8⬜ · P2

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 66 | CPUID 门铃 PING | ✅ | CPUID 门铃 |
| 67 | CPUID 门铃 HEALTH | ✅ |  |
| 68 | CPUID 门铃 READ | ✅ |  |
| 69 | CPUID 门铃 STATS | ✅ |  |
| 70 | CPUID 门铃 MEM_READ | ✅ |  |
| 71 | CPUID 门铃 MEM_WRITE | ✅ |  |
| 72 | CPUID 门铃 PHYS_READ | ✅ |  |
| 73 | CPUID 门铃 PHYS_WRITE | ✅ |  |
| 74 | 共享内存+命名事件信道 | ⬜ | P2 |
| 75 | ALPC 端口信道 | ⬜ | P2 |
| 76 | WNF 状态信道 | ⬜ | P3 |
| 77 | MSR 信道 | ⬜ | P3 |
| 78 | x2APIC ICR 信道 | ⬜ | P3 |
| 79 | PTE 信道 | ⬜ | P3 |
| 80 | 保留端口 IN/OUT 信道 | ⬜ | P3 |
| 81 | 多信道分片+冗余 | ⬜ | P3 |

### 六、内存引擎（82–94）— 10✅ 2🟡 1🔴 · P0

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 82 | 物理地址映射读写 | ✅ | mem 引擎 |
| 83 | 影子页 IO 窗口 | ✅ |  |
| 84 | 页表重定向无痕 | ✅ |  |
| 85 | NPF 异常拦截无痕 | 🟡 | mem-bp npf 形态；**9.665 / 9.669 两轮上机 PASS**（`npf_mode=1`、hits=13、环记录 GPA 相符），待与 INT3 同轮复验一次 |
| 86 | INT3 异常拦截无痕 | 🟡 | mem-bp int3 形态；两轮 FAIL（hits 不涨、refusals=0 ⇒ #BP 没到）。9.670 已改成每核对齐策略位，等部署复测 |
| 87 | DR 异常拦截无痕 | 🔴 | 判死（dr7 cores=0）→ 只走 85/86 |
| 88 | 时间校验 | ✅ |  |
| 89 | 按 PID 读写字节 | ✅ |  |
| 90 | 按 PID 读写整数 | ✅ |  |
| 91 | 按 PID 读写浮点 | ✅ |  |
| 92 | 按 PID 读写双浮点 | ✅ |  |
| 93 | 按 PID 读写字节集 | ✅ |  |
| 94 | 按 PID 读写文本 | ✅ |  |

### 七、驱动基础设施（95–105）— 11✅ · P0（全建成）

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 95 | 原生结构体定义（yghv_nt.h） | ✅ |  |
| 96 | 偏移表+访问器 | ✅ |  |
| 97 | 编译期字符串加密 | ✅ | yghv_str.h + gen_strtab.py |
| 98 | 未导出函数特征码定位 | ✅ | yghv_sig.c |
| 99 | 按名解析任意模块导出 | ✅ | yghv_sig_export_of |
| 100 | 全局系统偏移自动派生 | ✅ | yghv_offsets.c |
| 101 | 全局系统偏移验证 | ✅ |  |
| 102 | 动态设备名（随机 8 位 hex） | ✅ |  |
| 103 | IOCTL 分发（60 case） | ✅ |  |
| 104 | 驱动卸载与痕迹清除 | ✅ | 含 notify_off 注销 |
| 105 | 进程清理 | ✅ |  |

### 八、进程管控（106–116）— 1✅ 3🟡 7⬜ · P1

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 106 | 模块隐藏（InLoad 链表摘除） | ⬜ | P2（注意：摘链类易重蹈线程隐藏坑，走视图过滤优先） |
| 107 | 模块隐藏（InMemory 链表摘除） | ⬜ | P2 |
| 108 | 模块隐藏（InInitialization 链表摘除） | ⬜ | P2 |
| 109 | OB 回调从枚举链表摘除 | ⬜ | P2 |
| 110 | 回调去签名化 | ⬜ | P2 |
| 111 | 句柄操作拦截（ObRegisterCallbacks） | ✅ | op10 GUARD |
| 112 | 句柄权限剥离（PROCESS_VM_READ） | 🟡 | GUARD 机制在，逐权限细化待做 |
| 113 | 句柄权限剥离（PROCESS_VM_WRITE） | 🟡 | 同上 |
| 114 | 句柄权限剥离（PROCESS_TERMINATE） | 🟡 | 同上 |
| 115 | 进程句柄表枚举 | ⬜ | P1 |
| 116 | 未链接进程检测 | ⬜ | P1（反 DKOM，防改动） |

### 九、线程与执行流（117–120）— 1🟡 3⬜ · P2

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 117 | KPRCB 隐藏线程检测 | ⬜ | P2 |
| 118 | PspCidTable 隐藏线程检测 | ⬜ | P2 |
| 119 | 附加线程检测 | ⬜ | P2 |
| 120 | 线程创建回调扫描 DR0–DR3 | 🟡 | op15 事件环 + 线程回调已注册；DR 扫描待做 |

### 十、内核完整性（121–137）— 10✅ 2🟡 5⬜ · P1（防改动核心）


121 SSDT 校验 ⬜（**没有符号**：ntoskrnl.exe 的 3070 个导出里没有 `KeServiceDescriptorTable`/`KeServiceTable`，只能靠签名扫描，单独一步） · 122 Shadow SSDT 校验 ⬜（同上，win32kbase 连导出都不给） · 123 NtGdi 函数指针校验 ⬜ · 124 NtUser 函数指针校验 ⬜ · **125 Wow64SystemServiceCall 校验 ✅ 9.661**（`mem-view integrity sysmsr`：`rdmsr IA32_CSTAR` 拿 32 位兼容入口，判镜像归属 + 前 32 字节 FNV 与基线比 + `E9`/`FF25` 形状；同一次还读 `IA32_STAR`（kernel CS 是否 `0x10`）与 `IA32_SFMASK`（是否仍清 IF/DF/AC）） · 126 KiFastCallEntry 字节校验 🟡 9.656（**没有符号**：这条要名字表；同一节里可以做的是 CPU 自己记录的入口） · **127 KiSystemCall64 字节校验 ✅ 9.656**（`rdmsr IA32_LSTAR` 拿 CPU 此刻真正跳的入口，判镜像归属 + 头 32 字节 FNV 与基线比 + `E9`/`FF25` 形状） · **128 INT 2E 路径校验 ✅ 9.656**（IDT 0x2E 门 handler 归属，和 127 同一次 `syscall` 调用里报） · **129 IDT 关键向量校验 ✅ 9.653**（256 门逐条算 handler，问 `RtlPcToFileHeader` 能不能认领） · **130 IDT 0xE 缺页异常校验 ✅ 9.653**（同一条循环，0xE 单独列） · **131 MajorFunction 派发表校验 🟡 9.653**（已能逐槽判定，但只覆盖**本驱动**的 DriverObject；别的驱动要对象目录遍历） · **132 游戏 .text 段 CRC ✅ 9.657**（`mem-view integrity image <pid> [capture|check]`：任何进程的 EXECUTE 段按 4 KB 页逐页读 + FNV-1a 基线，比对前先核对 pid/image base/SizeOfImage，不一致报「基线属于别的进程」；192 页上界用 `bit 8` 说明截断） · **133 系统模块 .text 完整性 ✅ 9.654**（`mem-view integrity baseline sys` 采 ntoskrnl.exe 的 2048 页 EXECUTE 基线，`selft sys` 复核；先比对 base/size 判基线是否属于当前镜像，换了报 `[0]=3`） · **134 驱动自身 .text 自校验 ✅ 9.653**（EXECUTE 段页 FNV-1a 基线 + 复核，192 页上界置 partial） · **135 测试签名状态检测 ✅ 9.655**（`mem-view integrity ci` 查 `ZwQuerySystemInformation(103)` 的 options，bit1 = 测试签名） · **136 g_CiOptions 校验 🟡 9.655**（**查的是策略不是变量**：ntoskrnl 不导出 `g_CiOptions`（9.653 实测 3070 导出），读到的是它镜像出来的 options 位；同一调用顺带报内核调试器状态） · 137 驱动签名链校验 ⬜

### 十一、回调与监控（138–147）— 4✅ 2🟡 4⬜ · P1

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 138 | 进程创建回调 | ✅ | op15 basic notify（PsSetCreateProcessNotifyRoutine，Ex 被 0xC0000022 拒后回落） |
| 139 | 线程创建回调 | ✅ | PsSetCreateThreadNotifyRoutine（yghv_proc_thread_notify） |
| 140 | 映像加载回调 | ✅ 9.664 | P1（`PsSetLoadImageNotifyRoutine`，只计数不解析名；卸载时先摘再走，0xCE 那条顺序） |
| 141 | 注册表回调 | ⬜ | P2 |
| 142 | ETW-TI 订阅 | ⬜ | P2 |
| 143 | ETW 函数指针篡改检测 | ⬜ | P1（防改动） |
| 144 | PspLoadImageNotifyRoutine 数组校验 | 🟡 9.664 | P1（值搜索，非解析数组：数组没有符号；命中归零才是结论，命中 >0 只算被引用） |
| 145 | PspCreateProcessNotifyRoutine 数组校验 | 🟡 | 9.663 `integrity notify`：数组符号不存在（3070 个导出里没有），改成在 ntoskrnl 可写数据里搜我们的回调地址 —— 命中 0 = 被摘，命中 >0 只算「仍被引用」 |
| 146 | PspCreateThreadNotifyRoutine 数组校验 | 🟡 | 同上，线程回调一起扫（`PsSetCreateThreadNotifyRoutine` 存裸指针，进程那条存低位置 1 的地址） |
| 147 | 回调数组反摘除检测 | ✅ | 9.663：判据是命中数归零，扫描上限 4096 页（`NFY_PARTIAL` 时结论要打折） |

### 十二、文件与网络（148–169）— 22⬜ · P3


全部计划中。MiniFilter 面（148–160）：148 PreOperation 回调 ⬜ · 149 游戏文件写入拦截 ⬜ · 150 反作弊文件写入拦截 ⬜ · 151 驱动文件写入拦截 ⬜ · 152 节区创建拦截 ⬜ · 153 IRP_MJ_CREATE 处理 ⬜ · 154 FILE_OPEN_REPARSE_POINT 处理 ⬜ · 155 重解析点检测 ⬜ · 156 文件锁检测 ⬜ · 157 FltCreateCommunicationPort ⬜ · 158 InstanceSetup 回调 ⬜ · 159 InstanceTeardown 回调 ⬜ · 160 SectionObjectPointer 监控 ⬜。网络面（161–169）：161 WFP ALE_AUTH_CONNECT_V4 ⬜ · 162 WFP STREAM_V4 ⬜ · 163 WFP DATAGRAM_DATA_V4 ⬜ · 164 WFP INBOUND_TRANSPORT_V4 ⬜ · 165 WFP OUTBOUND_TRANSPORT_V4 ⬜ · 166 NDIS 协议驱动注册 ⬜ · 167 TDI 过滤 ⬜ · 168 SIO_RCVALL 检测 ⬜ · 169 出站连接与内存扫描关联 ⬜

### 十三、反调试与反虚拟化（170–180）— 11⬜ · P2


全部计划中。170 KdDebuggerEnabled 轮询 ⬜ · 171 KdPitchDebugger 轮询 ⬜ · 172 CPUID 0x40000000+ 检测 ⬜ · 173 CR4.VMXE 检测 ⬜ · 174 RDMSR 行为检测 ⬜ · 175 EPTP 劫持检测 ⬜ · 176 EPT/NPT 拆分视图检测 ⬜ · 177 TSC_OFFSET 不一致检测 ⬜ · 178 CR4.PKE 异常启用检测 ⬜ · 179 DR0–DR7 硬件断点检测 ⬜ · 180 多核 TSC 同步校验 ⬜

### 十四、SVM VMCB 控制面（181–217）— 37 · 🟡 核心拦截在 Sv206，细粒度控制面 ⬜ · P1


Sv206 VMRUN 循环已配 NPF/缺页/异常等核心拦截（🟡）；下述细粒度控制项为计划中（⬜）：181 intercept_cr_read · 182 intercept_cr_write · 183 intercept_dr_read · 184 intercept_dr_write · 185 intercept_msr · 186 intercept_rdtsc · 187 intercept_rdtscp · 188 intercept_nmi · 189 intercept_smi · 190 intercept_intn · 191 intercept_icebp · 192 intercept_pause · 193 intercept_monitor · 194 intercept_mwait · 195 intercept_xsetbv · 196 intercept_vmload · 197 intercept_vmmsave · 198 intercept_shutdown · 199 intercept_ioio · 200 intercept_hlt · 201 intercept_invlpg · 202 intercept_invlpga · 203 intercept_task_switch · 204 intercept_vmrun · 205 intercept_skinit · 206 intercept_iret · 207 intercept_wbinvd · 208 Pause Filter Count MSR · 209 Pause Filter Threshold MSR · 210 Clean Bits 按字段 · 211 nested_ctl · 212 lbr_ctl · 213 IOIO_PROT 位图 · 214 GIF/STGI/CLGI · 215 SKINIT 拦截 · 216 STGI 拦截 · 217 CLGI 拦截（均 ⬜）

### 十五、MSRPM / IOIO（218–228）— 11 · 🟡/⬜ · P1


218 MSRPM 逐位拦截粒度 ⬜ · 219 EFER 0xC0000080 拦截 ⬜ · 220 FS/GS/KernelGSBase 拦截 ⬜ · 221 TSC 0x10 拦截 ⬜ · 222 合成 MSR 0x40000000+ 返回 #GP ⬜ · 223 保留端口 IN/OUT 拦截 ⬜ · 224 PCI 配置空间 0xCF8/0xCFC 拦截 ⬜ · 225 PAT MSR 0x277 拦截 ⬜ · 226 MTRR MSR 拦截 ⬜ · 227 TSC_ADJUST MSR 0x3B 拦截 ⬜ · 228 x2APIC MSR 0x800–0x8FF 拦截 ⬜

### 十六、CPUID 伪装（229–237）— 9⬜ · P2


229 裸机 CPUID 全叶子缓存 ⬜ · 230 0x40000000–0x400000FF 伪装 ⬜ · 231 0x8000000A SVM features 伪装 ⬜ · 232 0x8000001F SEV/SNP 伪装 ⬜ · 233 0x80000008 NC 位宽伪装 ⬜ · 234 0x1:ECX[31] Hypervisor present 伪装 ⬜ · 235 0x7:EBX[5] Pku 伪装 ⬜ · 236 0x7:ECX[3] PKU 伪装 ⬜ · 237 门铃叶子与伪装矩阵分离 ⬜（注：现有 CPUID 是门铃通信，非伪装，见五）

### 十七、私有 Host 状态（238–251）— 14 · 🟡/⬜ · P1


238 私有 Host CR3 ⬜ · 239 私有 Host IDT ⬜ · 240 私有 Host GDT ⬜ · 241 私有 Host TSS ⬜ · 242 每核独立 host save area 🟡 · 243 NMI 投递到私有 IDT ⬜ · 244 VM-exit 保存 DR0–DR7 ⬜ · 245 VM-exit 保存 CR8 ⬜ · 246 VM-entry 恢复 DR0–DR7 ⬜ · 247 VM-entry 恢复 CR8 ⬜ · 248 DR4/DR5 别名处理 ⬜ · 249 硬件断点匹配合并到 #DB ⬜ · 250 TSC_OFFSET 零漂移维护 ⬜ · 251 RDTSCP TSC_AUX 虚拟化 ⬜

### 十八、NPT 保护（252–265）— 14 · 🟡 NPT 基础在 · P1


NPT 引擎已在（影子页/重定向）。下述防护项计划中（⬜）：252 NPT execute-only ⬜ · 253 NPT read-only ⬜ · 254 NPT 页表页 host 只读 ⬜ · 255 VMCB 页 host 只读 ⬜ · 256 Host save area 页 host 只读 ⬜ · 257 MSRPM 页 host 只读 ⬜ · 258 VMCB 页 NPT non-present ⬜ · 259 MSRPM 页 NPT non-present ⬜ · 260 Host Save Area NPT non-present ⬜ · 261 Hypervisor 代码段 NPT 隐藏 ⬜ · 262 Hypervisor 数据段 NPT 隐藏 ⬜ · 263 Hypervisor BSS NPT 隐藏 ⬜ · 264 Hypervisor 内存区 NPT 全拦截 ⬜ · 265 保留 PE 头以便 NPT 隐藏 ⬜

### 十九、PK 层（266–270）— 5⬜ · P3


266 PK 模拟 Execute-Only 页 ⬜ · 267 PK 保护隐蔽 Hook 点 ⬜ · 268 PK 防内存扫描 ⬜ · 269 PKRU VM-exit/entry 保存恢复 ⬜ · 270 CR4.PKE 影子 ⬜

### 二十、进程/线程隐藏（NPT 视图）（271–279）— 1🟡 8⬜ · P0（**机制前提已实测成立（9.666）**：`tools/yghv_hide_check.ps1` 从用户态量两件事 —— ① 单进程登记自己的 CR3 后读自己的页得 DECOY、已缓存翻译的页重读仍是 DECOY；② 两个进程映射同一物理页，只登记父的 CR3，父读 DECOY、子读 REAL。⇒ per-CR3 视图对 guest 立即可见。**9.635 的「机制前提待证」作废**，作废理由是当年从 host 侧测：驱动自己的代码跑在 host，host 里 CPUID 不产生 #VMEXIT、页访问不经 NPT，所以 9.636/9.639/9.665 三轮 abtest 全是空操作。剩下的距离是「把要藏的数据放到被重映射的那一页上」，不是机制本身）


271 NtQuerySystemInformation 进程视图过滤 🔴（9.666 机制已证但 9.668 证伪了这条用法：重映射枚举者自己的输出缓冲藏不住 —— 写与读共用一个翻译，内核刚写的真数据枚举者立刻就读到了；改判为「系统调用级过滤」或「重映射内核被遍历的源结构（272–274）」，前者归二七 316–327，后者要先证枚举窗口内那片页不被写）· 272 KPRCB 线程列表视图过滤 ⬜ · 273 PspCidTable 视图过滤 ⬜ · 274 TLIST 枚举视图过滤 ⬜ · 275 DKOM 同步 PspCidTable ⬜ · 276 DKOM 同步 UniqueProcessId ⬜ · 277 DKOM 同步句柄表 ⬜ · 278 DKOM 同步 PEB->Ldr ⬜ · 279 摘链操作 NPT 保护 ⬜

### 二一、系统调用与入口（280–285）— 6⬜ · P2


280 NtProtectVirtualMemory RWX 拦截 ⬜ · 281 NtFlushInstructionCache 拦截 ⬜ · 282 NtLockVirtualMemory 拦截 ⬜ · 283 NtUnlockVirtualMemory 拦截 ⬜ · 284 NtAllocateVirtualMemory MEM_TOP_DOWN 拦截 ⬜ · 285 NtFreeVirtualMemory 拦截 ⬜

### 二二、对象管理器（286–290）— 5⬜ · P2


286 ObReferenceObjectByHandle GrantedAccess 拦截 ⬜ · 287 对象目录树枚举 ⬜ · 288 对象类型枚举 ⬜ · 289 SECURITY_DESCRIPTOR 读写 ⬜ · 290 OBJECT_HEADER 篡改检测 ⬜

### 二三、令牌与权限（291–296）— 🟡 令牌读/提权已具 · P1

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 291 | TOKEN->Privileges Present 位读写 | 🟡 | op13 ESCALATE 已能启用特权；Present 位细粒度读写待做 |
| 292 | TOKEN->Privileges Enabled 位读写 | 🟡 | 同上 |
| 293 | TOKEN->IntegrityLevel 设置 | ⬜ | P1 |
| 294 | TOKEN->SessionId 修改 | ⬜ | P2 |
| 295 | 进程令牌特权枚举 | 🟡 | escalate 已报 privileges；独立枚举待做 |
| 296 | TOKEN->TokenType 检测 | ⬜ | P2 |

### 二四、进程保护字段（297–299）— 🟡 · P1

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 297 | EPROCESS->Protection.Level 读写 | ✅ | op2 已做（实测真闸门） |
| 298 | EPROCESS->Protection.Type 读写 | 🟡 | 同字节高位；待细分 |
| 299 | EPROCESS->Protection.Signer 读写 | 🟡 | 同上 |

### 二五、PEB/LDR（300–307）— 🟡 伪装相关 · P2

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 300 | InLoadOrderModuleList 遍历 | ⬜ | P2 |
| 301 | InMemoryOrderModuleList 遍历 | ⬜ | P2 |
| 302 | InInitializationOrderModuleList 遍历 | ⬜ | P2 |
| 303 | ImagePathName 篡改 | 🟡 | op12 disguise 有重叠；待对齐 |
| 304 | CommandLine 篡改 | ⬜ | P2 |
| 305 | PEB->Heap 篡改检测 | ⬜ | P2 |
| 306 | PEB->BeingDebugged 检测 | ⬜ | P2 |
| 307 | PEB->NtGlobalFlag 检测 | ⬜ | P2 |

### 二六、VAD（308–315）— 8⬜ · P2


308 VadRoot 红黑树遍历 ⬜ · 309 VadFlags.Protection 读取 ⬜ · 310 VadFlags.PrivateMemory 读取 ⬜ · 311 FileObject 读取 ⬜ · 312 无 FileObject 私有可执行 VAD 检测 ⬜ · 313 VadSparse 异常检测 ⬜ · 314 VadImageMap 异常检测 ⬜ · 315 有状态 VAD 扫描器 ⬜

### 二七、系统信息查询拦截（316–327）— 12⬜ · P1（反枚举核心）


316 SystemProcessInformation 拦截 ⬜ · 317 SystemModuleInformation 拦截 ⬜ · 318 SystemHandleInformation 拦截 ⬜ · 319 SystemThreadInformation 拦截 ⬜ · 320 ProcessDebugPort 拦截 ⬜ · 321 ProcessDebugObjectHandle 拦截 ⬜ · 322 ProcessDebugFlags 拦截 ⬜ · 323 ProcessMitigationPolicy 查询拦截 ⬜ · 324 ProcessMitigationPolicy 设置拦截 ⬜ · 325 ProcessExecuteFlags 设置拦截 ⬜ · 326 ThreadHideFromDebugger 查询拦截 ⬜ · 327 ThreadHideFromDebugger 设置拦截 ⬜

### 二八、输入设备（328–333）— 6⬜ · P3


328 键盘类过滤驱动 ⬜ · 329 鼠标类过滤驱动 ⬜ · 330 HID 设备过滤 ⬜ · 331 RawInput 输入监控 ⬜ · 332 i8042prt hook 检测 ⬜ · 333 kbdclass hook 检测 ⬜

### 二九、GPU/显示（334–337）— 4⬜ · P3


334 DxgkDdiPresent 拦截 ⬜ · 335 D3DKMTPresent 拦截 ⬜ · 336 显存写入监控 ⬜ · 337 窗口合成路径监控 ⬜

### 三十、USB/设备（338–341）— 4⬜ · P3


338 IoRegisterPlugPlayNotification ⬜ · 339 USB 设备过滤驱动 ⬜ · 340 PCI 设备枚举监控 ⬜ · 341 IoGetDeviceProperty 拦截 ⬜

### 三一、注册表细粒度（342–349）— 8⬜ · P2


342 RegNtPreCreateKeyEx ⬜ · 343 RegNtPreOpenKeyEx ⬜ · 344 RegNtPreDeleteKey ⬜ · 345 RegNtPreSetValueKey ⬜ · 346 RegNtPreDeleteValueKey ⬜ · 347 RegNtPreRenameKey ⬜ · 348 RegNtPreEnumerateKey ⬜ · 349 hive 文件直接操作 ⬜

### 三二、线程池/定时器（350–355）— 6⬜ · P3


350 KeSetTimer 拦截 ⬜ · 351 KeSetTimerEx 拦截 ⬜ · 352 DPC 定时器监控 ⬜ · 353 TpAllocWork 检测 ⬜ · 354 TpPostWork 检测 ⬜ · 355 线程池工作项枚举 ⬜

### 三三、异常与调试（356–359）— 4⬜ · P2


356 KiDispatchException 拦截 ⬜ · 357 异常处理链遍历 ⬜ · 358 DbgkpQueueMessage 拦截 ⬜ · 359 DebugObject 操作 ⬜

### 三四、电源管理（360–363）— 4⬜ · P3


360 PoRegisterPowerSettingCallback ⬜ · 361 休眠回调 ⬜ · 362 唤醒回调 ⬜ · 363 PoSetSystemState 拦截 ⬜

### 三五、缓存与内存类型（364–367）— 4⬜ · P3


364 WBINVD 拦截 ⬜ · 365 INVD 拦截 ⬜ · 366 CLFLUSH 拦截 ⬜ · 367 CLFLUSHOPT 拦截 ⬜

### 三六、加密指令（368–370）— 3⬜ · P3


368 RDRAND 拦截 ⬜ · 369 RDSEED 拦截 ⬜ · 370 AES-NI MSR 拦截 ⬜

### 三七、硬件特性状态（371–380）— 10⬜ · P2


371 XSAVE/XRSTOR 完整保存恢复 ⬜ · 372 AVX-512 状态管理 ⬜ · 373 AMX 状态管理 ⬜ · 374 XCR0 拦截+影子 ⬜ · 375 XGETBV 返回裸机一致值 ⬜ · 376 CET IA32_S_CET 拦截 ⬜ · 377 CET IA32_U_CET 拦截 ⬜ · 378 Shadow Stack 检测 ⬜ · 379 SGX MSR 拦截 ⬜ · 380 SEV 控制 MSR 拦截 ⬜

### 三八、内存取证（381–387）— 7⬜ · P2


381 池标签快速扫描 ⬜ · 382 PTE/PFN 数据库分析 ⬜ · 383 实时线程创建监控 ⬜ · 384 实时内存哈希（Image-backed）⬜ · 385 无 PE 头手动映射区域检测 ⬜ · 386 TOCTOU 缓解（瞬时捕获）⬜ · 387 模块 stomping 检测 ⬜

### 三九、嵌套虚拟化（388–392）— 5⬜ · P3


388 Guest VMRUN 拦截 ⬜ · 389 Guest VMLOAD 拦截 ⬜ · 390 Guest VMSAVE 拦截 ⬜ · 391 L1 之下 Hypervisor 检测 ⬜ · 392 L2 观测 L1 行为 ⬜

### 四十、APIC/中断（393–396）— 4⬜ · P2


393 AVIC 启用 ⬜ · 394 IPI 过滤 ⬜ · 395 IPI 记录（发送者/目标/向量）⬜ · 396 x2APIC MSR 定向拦截 ⬜

### 四一、性能监控（397–401）— 5⬜ · P3


397 PMU 计数器虚拟化 ⬜ · 398 RDPMC 拦截 ⬜ · 399 WRMSR 性能计数器 MSR 拦截 ⬜ · 400 LBR 虚拟化 ⬜ · 401 LBR VM-exit 保存恢复 ⬜

### 四二、DMA/IOMMU（402–408）— 7⬜ · P3


402 IOMMU device table 读取 ⬜ · 403 interrupt remapping table 读取 ⬜ · 404 DMA 允许设备枚举 ⬜ · 405 DMA 目标页重复 NPF ⬜ · 406 PCIe ACS 拓扑枚举 ⬜ · 407 IOMMU fault 日志读取 ⬜ · 408 可疑 DMA 设备关联 ⬜

### 四三、自保护（409–413）— 🟡 · P1

| # | 功能 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| 409 | 驱动↔用户态↔游戏三方心跳 nonce | 🟡 9.662 | P1（防改动）：驱动侧的半个心跳已落地 —— `mem-view integrity selfprot capture/check` 按**指针相等**比对自家 `MajorFunction` 全表、`DriverUnload`、设备对象回指，另标「handler 不被任何镜像认领」；用户态 ↔ 游戏那两跳还没有 nonce |
| 410 | 驱动 .text CRC 发服务端比对 | ⬜ | P1 |
| 411 | VMCB 页 host 只读 | ⬜ | 见十八 255 |
| 412 | Host save area host 只读 | ⬜ | 见十八 256 |
| 413 | NPT 页表页 host 只读 | ⬜ | 见十八 254 |

### 四四、其他（414–418）— 5⬜ · P3


414 MONITOR/MWAIT 地址范围记录 ⬜ · 415 PAUSE 循环计数与阈值告警 ⬜ · 416 进程策略缓解设置 ⬜ · 417 NtCreatePartition ⬜ · 418 NtManagePartition ⬜

## 三、分阶段下一步（按效果优先，遵守总则）

**使命映射**：「改得动其他游戏」= 一/二/三/六（进程·注入·页表·内存引擎）；「防其他进程改」= 十/十一/十八/二十/二七/四三（完整性·回调反摘除·NPT 保护·视图隐藏·反枚举·自保护）。两端共用 NPT。

**近期（P0 —— 补「改得动」的深度，效果最高）**
1. ~~注入深度落地（二 23–28）~~ **✅ 9.632 完成并上机取证（镜像 984FD5E3 / 284,032 字节，设备 YuanGuardHV_394fd5bc）。** op6 base=0x180000000/6 节/entry 精确；op7 base=0x13DC1D30000、relocs 9+1、imports 23+0；op8/op9 独立复现同值；op10 报 0 且与 TLS 目录 RVA=0 一致；op11 返回真实 RAX。**上机过程中修掉六个只有实机能暴露的缺陷**（两处 METHOD_BUFFERED 缓冲被自己清零、NT 对象路径前缀、API Set、跨页读名字、forwarder 被当失败），详见交接文档 9.632。
2. NPT 视图进程/线程隐藏（二十 271–274）：op9/11 摘链判死后，走 NtQuerySystemInformation + KPRCB/TLIST 视图过滤，是「防枚举」的正解。**当前进度**：探针 `mem-view vprobe setup/abtest/obs-on/obs-off/teardown/source` 已全在驱动里（op 9 action 0–6）；9.636 的 abtest 六步全部落在 MAIN 表（`s2` 没读到 decoy），但同一 CR3 手问能选中 ALT —— 未答问题收窄成一句「pick 的输入是不是过期值」，`source` 就是判它的。**9.666 判据收口**：上面那两条旁路测出来的东西全部作废，因为它们跑在 host 里。`tools/yghv_hide_check.ps1` 改由**用户态进程**读自己的页：登记本进程 CR3 ⇒ 读到 DECOY（含已缓存翻译的页）；两个进程映射同一物理页、只登记父的 CR3 ⇒ 父 DECOY、子 REAL。**机制前提成立**。但 9.668 用同一个脚本的 stage 3 把最初想到的用法否掉了：枚举者自己的缓冲页被换掉之后，它自己写进去的数据读回来仍在（写读共享一个翻译），内核写、它读也一样 ⇒ **重映射输出缓冲藏不住任何东西**。271 因此改判：要么走系统调用级过滤（二七 316–327），要么去动内核真正被遍历的源结构（272–274），而后者是内核也会写的页 —— per-CR3 换副本等于让那些写掉进副本，正是 `0x1C7` 的形态，得先证枚举窗口内该页不被写。
3. 内存引擎异常形态上机证（六 85/86）：把 NPF / INT3 两形态做到实测可证（DR 已判死，不再试）。**判据已固化**：`tools/yghv_probe_membp.ps1`（9.647）分两段 —— `[npf]` 子进程每 400 ms 往 MMF 视图写一次（写权限被拿掉才触发），`[int3]` 子进程每 50 ms 调一次自己页上的 `xor eax,eax; ret`（0xCC 要被取指）；两段都用 `mem-pte` 拿 PA 去 arm，判据 = 命中计数 + 环里一条 mode/GPA 相符的记录（INT3 另加 `shadow leaf flips>0`，9.373 之后叶翻转才是证据）。**上机两轮（9.665 / 9.669 镜像）的结论**：`[npf]` PASS 两次（`npf_mode=1`、hits=13、环里 GPA 与 armed 相符）；`[int3]` 两次 FAIL，且 9.669 把影子切换的五条失败路径都打了原因码后读到 `refusals=0 / why=0` ⇒ **一个 #BP 都没到 hypervisor**。根因静态可证：`yghv_s206_bp_int3_apply_all` 自 9.374 起 `return 0;`，而 `mem_bp.c` 从不碰策略位 ⇒ 拦截臂与实际生效的位之间没有连线。9.670 改成每核在自己 VMRUN 前对齐该位（不走核），9.671 又把计分器放进翻位的那三行（`sys-bp-int3` 报 aligns 与 core mask ⇒ 「有几个核真的动手了」不再靠 flag 推断），部署 9.671 后重跑同一手册即可判定。

**当前阻塞（2026-11-22）**：9.637 部署后两次 `sc start` 都秒级整机冻死且无 dump；9.638 把 exit 风暴看门狗默认关闭、`CPUID`/`MSR_PROT`/`VMMCALL`/`IRET` 标为 essential（只计数不清位），9.640 又把异常向量的 `#BP` 补进同一类（mem_bp 的 INT3 策略位）。9.664（315,264 字节 / `0a587023…`）已部署并跑过一轮，第 2 项的前提判据就是在这份镜像上收口的（9.666，改由用户态取证，不再需要新镜像）；**9.669（315,264 字节 / `544cabcd…`）已部署并跑过一轮**：mem-bp 的 NPF 形态 PASS、INT3 形态 FAIL（原因见第 3 项）。**9.671（315,776 字节 / `ddc63e38…`）已部署并跑过一轮**：NPF 段 PASS（13 次命中全在目标页），但 `mem-bp clear 1` 当刻整机 `0x139`（`nt!KiFastFailDispatch`，PROCESS `powershell.exe`，栈里无 yghv 帧）。9.672 修掉其中可证的一块（#DB 重挂前必须问 `yghv_bp_owns_page`，否则会替一个已无人认领的页撤写权限），已构建（315,776 字节 / `a369d5ad…`）；9.673 又修掉兜底放行那一段（`yghv_protect_heal_page_bare`，不再被 `g_protect.active` 挡掉）；9.674 再把 INT3 的三条死亡路径并到一个释放函数（`yghv_bp_release_shadow`，此前只有 `remove` 会交还影子帧与归属名额，漏满 24 个名额后 arm 恒返 -10），已构建（315,776 字节 / `c899ec01…`），**未部署**；9.675 给门禁自己加了门禁（`tests/gate_hygiene_check.ps1`：自检不许「换了个寂寞」的占位符、不许写完 FAIL 还 exit 0）；第 3 项的 INT3 那一半仍只有再部署才判得了。**9.676 把 INT3 那一半个真因找到了**（不是估计：MEMORY.DMP 里 `g_bp_region` slot0 是 `mode=2` 的 INT3 槽、`hits=1`、`g_bp_shadow_switches=0`）：`yghv_bp_shadow_switch` 内部第一步调 `npt_split_2mb_to_4kb`，而页还在 2MB 身份映射下时它会 `MmAllocateContiguousMemory` —— 在 DISPATCH/GIF=0 的 #BP 岛内分配，异常抛出后展开走线程栈，`FAST_FAIL_INCORRECT_STACK`。修法是把拆分挪到 arm 时（PASSIVE，失败返回 -3 可见），岛内改成 `npt_page_is_large` 一问一拒，并加岛内阶段面包屑 `g_bp_island_stage`（崩溃后按 .map 从 dump 读回停在哪一步）。已构建（316,288 字节 / `9b8a8736…`）。**9.677 把同一类事故从「一个调用点」升级成「一条原语规则」**：那次分配还从另外六条岛内路径可达（`yghv_guard_remap_bare` / `_decoy_bare` / `_reopen_bare` / hide 路径、`yghv_protect_arm_page_bare` / `yghv_bp_rearm_bare`、`npt_map_page` 自己），它们只因为 arm 恰好先拆过页而没炸。第一版修法按 APCs-disabled 判上下文，被 `irql_contract_check` 点名否掉（岛内此判据恒真，分不清「没事」与「做不了」）；正解是让岛内根本没有可分配的东西 —— 512 个页表页加载时预分配（`npt_reserve_init`），岛内 split 只从池里取（`npt_reserve_take`），池空即拒绝并计数。新增门禁 `tests/island_alloc_check.ps1`（岛内不许出现 12 个分配 API，豁免为带标记的边），对旧树实测 11 处、现报 0 站点 / 123 岛函数。已构建（317,824 字节 / `370f2e37…`）。**9.678 补上池子的回程**：9.677 的池只有出没有进，用完 512 页后整个会话里每次 split 都被拒，而理由码与「不该拆」一模一样 —— 补页函数 `npt_reserve_topup`（低水位 64）只在 IOCTL 入口被调用（驱动里唯一 PASSIVE 且允许阻塞分配的上下文），自己不判上下文，`island_alloc_check` 证明它不在岛内（82 个分配站点 / 0 个在岛内），卸载时打印补页次数与失败次数。已构建（317,824 字节 / `3ec88da3…`）。**9.679 修掉补页自己的并发**：9.678 的补页没有串行化，两个 IOCTL 同时进来会从同一个空闲下标填同一批槽 —— 后写覆盖前一次分配（泄漏 4 KB 连续页）、两次为同一槽增计数（计数比实际页多 ⇒ `npt_reserve_take` 取到空槽、split 随机被拒，而池看着是满的）。修法是 `InterlockedCompareExchange` 一把 busy 闸（撞上就跳过并计 `refill skips`，不等待），拿到闸后重读空闲数，`refills` 只数真的填过。已构建（317,824 字节 / `b4698a1b…`），**已部署**（11:34 跑 INT3 段时第四次 `0x139`，现场见 9.680）。**9.680 把第四次崩溃的真因读出来了**：`MEMORY.DMP` 里 `g_bp_island_stage = 8` ⇒ 那次没走到翻叶，而是走到「反射 #BP 给 guest」这一支；反射写的 `EventInj` 是 `(1ULL<<31)|(3ULL<<8)|(1ULL<<11)|0x03`，向量 3 与 type 3 都对，但 `bit11`（error code valid）被置上并塞了错误码 3 —— `#BP` 架构上不压错误码，guest 因此多压 8 字节，`RtlDispatchException` 读到坏帧，`KiFastFailDispatch` 报 `0x139` 子码 4（bucket `0x139_MISSING_GSFRAME_STACKPTR_ERROR_nt!KiFastFailDispatch`，PROCESS `powershell.exe`）。同一条里还让 `#BP` 的 GPA 翻译在 live walk 失败时回落到 arm 记下的地址（stage 4 = live walk / 9 = arm gpa / 8 = 都没有），并把这三种情况分别计数成 `mem-bp` 诊断的第 23–25 槽。新增门禁 `eventinj_encoding_check`（带 `bit11` 的写入必须配一个真压错误码的向量：`#DF/#TS/#NP/#SS/#GP/#PF/#AC/#CP/#VC/#SX`，`#BP/#DB/#NMI` 一律不带）。已构建（318,336 字节 / `6781b1a7…`），**未部署**；9.676 / 9.677 / 9.678 / 9.680 一起等一次部署。部署属状态变更，要 operator 明确同意。 **9.680 的部署（operator 已同意）把 INT3 形态第一次立住了**：`mem-bp` 读数 `int3 hits=14 leaf_flips=1 refusals=0 why=0`，环里有一条真实的 `#14 INT3 X cpl=3` 记录，整机存活无 bugcheck —— 9.670（每核 VMRUN 前对齐 `#BP` 位）+ 9.676/9.677（岛内不分配）+ 9.680（反射不多压错误码）三件事合起来才让它成立。剩下的是客户端假阴性：`tools/yghv_probe_membp.ps1:296` 的 PASS 条件要 `$aligns -ge 1`，而 `applied: N core-flip(s)` 只在写分支打印、探针两次都走读分支；`inject alloc` 又把十六进制参数交给 `[uint32]::Parse` 直接抛。**9.681** 把「一次部署取全部判据」写成 `tools/yghv_evidence.ps1`（按顺序跑 view / inject / membp / hb 并落 SUMMARY.md），**9.682** 给它加了 `journey.txt` 与 `-Report`：每一步在**调用子脚本之前**写 START、之后写 END，崩溃后回放能直接说出 `WENT DOWN DURING: <step>` 并 exit 2 —— 四次崩溃里有三次的判据日志死在半路，这次不必再靠重跑猜。**9.683** 定住 `view` 段失败的原因：`yghv_view_add` 首句 `if (!yghv_view_ready()) return 0;` 在计数之前，而 `g_view_up` 只有 VIEW op 0 会置——本轮没有任何东西发过 op 0（`hide_check` 注释明写不初始化、客户端 op 2 也没有打印分支），于是「被拒」既不计也不说；9.666 那次能过只因为同一个 boot 里先跑过 `vprobe setup`。修法是让初始化变成**性质**：`yghv_view_add_ex` 未就绪时自己调 `yghv_view_init` 并计 `lazy_init`，每个「不」回一个 0..7 的原因码（`not_ready/bad_arg/irql/foreign/full/main_fail/alt_fail`），op 2 回 `installed/reason/ready/alt`，客户端与 `hide_check` 都打印它，并新增门禁 `tests/view_reason_check.ps1` 保证「头文件定义、驱动能产生、客户端有文字」三方对齐。9.683 已构建（318,848 字节 / `5e43b65e…`），**未部署**。部署 9.683 后第一件事是 `mem-view split`（看 `reason=0` + `ready=1` + `lazy_init` 增量），再跑 `tools/yghv_evidence.ps1`，`view` 段应在干净 boot 上通过。 **9.684 把「失败被丢掉」这条也修了**：注入的任何操作返回 `STATUS_UNSUCCESSFUL` 时，IOCTL 层把回复长度置 0（METHOD_BUFFERED 长度为 0 就一个字节都不拷回），于是 callee 刚写进 `out[1]` 的错误码连同失败一起消失 —— `inject ctx` 实测四次 `ret=0 out[0..7]` 全 0，与「驱动没收到请求」完全同形。现在整个 `hv/yghv_inject.c` 的结论走数据（`out[0]` ok / `out[1]` 错误码），状态恒 SUCCESS，只有请求本身坏了才失败，新门禁 `tests/inject_status_check.ps1` 对 9.684 之前的源码实测报 14 处。已构建（318,848 字节 / `991c3cefbb0db970…`），**未部署** —— 下一次上机第一件事就是 `inject ctx` 读那个真正的错误码。 **9.685 把那个错误码读到了，并且定住它的原因**：9.684 上机后 `inject ctx 628 7636 0` 回 `NO (22 = E_CTX) rip=0x0 rsp=0x0 bits=0x1` —— 冻结位已置（`PsSuspendProcess` 成功），失败发生在上下文调用里，一次都没读到。原因在 `hv/yghv_inject.c`：`PsGetContextThread(thread, ctx, UserMode)` 的第三参数是 **PreviousMode**，说的是那个 CONTEXT 缓冲区住哪，而这个 CONTEXT 就在内核栈上 —— 传 `UserMode` 等于让内核把一个内核地址当用户内存 probe，调用必然失败；`PsSetContextThread` 同样错。改成 `KernelMode`，并把原始 NTSTATUS / 阶段（1 读 / 2 写 / 3 回读 / 4 Suspend）/ 两个 CONTEXT flags 放进 `out[8..11]`（回复长度跟着调用方要的走，不再固定 8 槽），新门禁 `tests/context_mode_check.ps1` 常驻这条规则（原型里的 `KPROCESSOR_MODE` 不算调用）。同一条里记了 14:17 的第五次非预期关机（`0x139/3`，dxgmms2 的 VAD 链表，PROCESS `csrss.exe`；dump 里我方 `g_view_hot` / `g_bp_region` / `g_bp_island_stage` 全空，`npt_reserve` 512 页一页未取）—— 归因保留，不许当成已定因。 **9.687 把 `inject ctx` 那条死路换掉了**：9.685 读到的错误码（`STATUS_UNSUCCESSFUL`，stage=1）不是参数错，而是 `PsGetContextThread` 自身在目标线程没有陷回内核时拿不到 `KTHREAD::TrapFrame` —— 该 API 排队一个内核 APC 去抓、抓不到就返回失败，所以修参数永远修不好。现在上下文读写直接按偏移 `0x090` 取 `KTHREAD::TrapFrame`（三道守卫：地址在内核半区、`MmIsAddressValid`、`Rip` 必须在用户 VA 内；任一道不过就拒并报出是哪一道，`-api` 才回退旧路），`bits` 16/32/64 与 `inject stats` 的 `out[8..11]` 分别报读/写/拒因，门禁 `tests/trapframe_guard_check.ps1` 常驻（签名与函数体一起判，6 条自检），已构建（319,872 字节 / `af910e41…`）。**9.688 是一份现场记录，不是一次修复**：15:33:46 把 9.687 复制到位、`sc start` 之后 6 秒整机 `0xA`（`IRQL_NOT_LESS_OR_EQUAL`，P1=0 空地址 / P2=2 DISPATCH / P3=1 写，bucket `AV_nt!KiAcquireKobjectLockSafe`，PROCESS `DeepSeek Harness.exe`，栈 `NtTerminateProcess ← PspExitThread ← PspRundownSingleProcess ← ObKillProcess ← ExSweepHandleTable ← ObCloseHandleTableEntry ← IopCloseWaitCompletionPacket ← IopCancelWaitCompletionPacket ← KeDeregisterObjectNotification ← KiAcquireKobjectLockSafe`）—— 那是别人退出时清扫句柄表，碰上一个锁字段为空的内核对象，说明对象头部**早就被写坏**、发现得很晚，与第三次 `0x1C7`（内存压缩 chunk 的 hash 事后对不上）同形。`System Uptime` 只有 `1:16:42`（14:17 起），说明破坏发生在 9.685 那个会话里；9.687 只活了几秒，`inject` 的新代码一次都没执行（日志里没有任何 ioctl）⇒ 既不能记成 9.687 的缺陷，也不能记成已修。八次非预期关机里已有两次属于「迟到的发现」。「停/起」这一次只能解释「为何此刻被发现」，不能证明是它造成的 —— 要分开这两件事只需一次干净启动：当前 boot 里驱动**从未加载**，在这个状态下 `sc start` 一次，不崩即说明与卸载收尾相关、9.687 入口可用，崩则说明与 hypervisor 在跑本身相关、优先级要提到全部能力面之前。部署属状态变更，每次都要 operator 明确同意。 9.689 把这件事的另一半变成机械判据：新增 `tests/teardown_pair_check.ps1`，判「从 DriverUnload 可达的函数闭包（本次实测 80 个函数）里，每个注册都有注销」——notify 类按 `routine+风味` 逐条判（`PsSetCreateProcessNotifyRoutineEx` 注册的回调用 plain 拼法注销只返回 STATUS_INVALID_PARAMETER、回调仍留着），句柄类（ObRegisterCallbacks / IoQueueWorkItem / KeSetTimer）按族判；实测 13 处注册 site、5 个族全部配对，并在副本树上删两行注销证伪（分别红 1 条与 2 条）。未改 C/C++，镜像仍是 9.687 的 `AF910E41…34C4D`；套件 38 脚本 / 133 PASS / 91 自检（门禁常驻）。 **9.690 修的是同一笔账的另一半**：9.689 只判「注册有没有注销」，没人判「运行期从内核拿走的东西卸载时有没有给回」——实测两处都只泄漏不报错：`hv/mem_bp.c` 每个 armed INT3 slot 一个 4KB 影子帧，`yghv_bp_remove` / `yghv_bp_clear_mode` 都释放（9.674），但 DriverUnload 两个都不调，于是每轮 load/arm/unload 留一个「已 own 未 disown」的帧，`YGHV_VIEW_MAX_OWNED` = 24 满后 `yghv_view_own_frame` 直接拒绝、arm 恒返 -10（现象是 mem-bp 忽然 arm 不上）；`hv/protect.c` 的克隆表 `g_npt_alt` 每次加载由 `npt_init` 建，全树没有 `npt_cleanup(&g_npt_alt)`。修法：新增 `yghv_bp_unload`（按 mode 还原 INT3 字节 / NPF 权限 / DR 位，再 `yghv_bp_release_shadow`，首行 `KeAreAllApcsDisabled()` 拒岛内调用）与 `yghv_protect_alt_cleanup`，两者都只在 `inside == 0` 的卸载 else 分支里调用（失败核还在 vmrun 时改叶子是更大的爆炸半径），卸载步骤号 95/96。新门禁 `tests/teardown_ownership_check.ps1`：R1 逐文件（有 `yghv_view_own_frame` 的文件必须有「在卸载闭包里且调 `yghv_view_disown_frame`」的函数 —— 逐文件而非整树，正是为了让 9.690 这种「释放函数存在但卸载不调它」的坏树变红）、R2 逐表名（`npt_init(&X` 必须有 `npt_cleanup(&X`，永久表用 `YGHV-NPT-PERMANENT`），`extern` 声明先涂空（第一版就是被 DriverUnload 自己的 extern 放过坏树的）；10 条自检，副本树删两行调用即红 2 条。**9.690 的卸载路径一段都没执行过**（镜像未部署），它证明的是代码在正确分支里。套件 39 脚本 / 144 PASS / 101 自检。 **9.691（映射类资源）**：`yghv_v98_apic_shadow_apply` 里的 `MmAllocateContiguousMemory` 影子页与两个 `MmMapIoSpace`（APIC 真页、TPR 页）全树无释放，`mem_selfmap` 的 `IoAllocateMdl` + `MmMapLockedPagesSpecifyCache` 只有 `yghv_selfmap_stop()` 会还、而它唯一调用点在 IOCTL 停止分支（DriverUnload 不调）。修法：新增 `yghv_v98_apic_teardown()`（幂等 PASSIVE）与 `yghv_selfmap_stop()` 一起放进 `inside == 0` 的卸载分支、在 `npt_cleanup(&g_npt)` 之后（叶子先消失，影子页才能释放），步骤号 97/98；两个记录页 `g_ut_page` / `g_svp_rec_page` 用 `YGHV-UNLOAD-KEEP` 显式声明保留。新门禁 `tests/unload_resource_check.ps1`：五个家族（contiguous / pool / iospace / mdl / locked mapping）逐函数判「存进模块级变量的分配必须有闭包内可达的释放」，11 条自检、三道盲门，对 HEAD 旧树实测 7 条 FAIL，改后 18 站点全过。套件 40 脚本 / 156 PASS / 112 自检；镜像 320,384 字节 / `15638b19…`（未部署）。 **9.692（路线图 44，物理页反查）**：`mem-pte rev <hex_pa> [max] [full]` 回答「这个物理帧被谁的哪条 VA 指着」—— 9.668 判死 271 的缓冲重映射用法之后，剩下的两条候选和每一次 0x1C7 判读都要先问这个问题，而此前只能临场写 cdb/PowerShell。做法是把「active process list 走一遍取 pid」从 snapshot op 里提出来共用（`yghv_proc_pids`，pid 不可信的节点只计数不写入），再对每个 CR3 逐级整页读 PML4/PDPT/PD/PT（一次 `yghv_pa_read` 一页），4K 精确比较、2M/1G 按区间并报基址与级别；四级各自一块缓冲（pd 递归进 pt 时两块同时在用）；两处预算（32768 张表 / 调用方 `max`）撞满置 `TABLE_FULL`/`HIT_FULL` —— 反查里「没找到」与「还没找完」是相反的结论。默认内核半部只扫一次（本机 `FeatureSettingsOverride=0x3` 让 KVA shadow 不生效、所有进程共享同一批表），`full` 才逐进程重扫 —— 把只在某台机器上成立的前提写成默认值并给它开关，比写成假设更诚实。新门禁 `tests/op_table_check.ps1` 双向判 op 表：同族内 op 号唯一 / 每个 define 被驱动源码引用 / 每个 case 标签还有 define（9.643 把 inject write 移出 switch 用 if 派发，按 case 判会误报三处）；双向证伪都做过（改重复号报 R1、插幽灵 case 报 R3，各自 exit 1）。套件 41 脚本 / 157 PASS / 112 自检；镜像 323,456 字节 / `bcecdd11…`（未部署）。 9.693：反查第一次上机把请求发给了 `mem-pte` 的 `0x815`（`IOCTL_YGHV_PTE_PROBE`）而不是 `pt` 的 `0x83a`（`IOCTL_YGHV_PT`），PTE_PROBE 把请求第一个 dword 读成 pid、把 `va` 字段读成目标 VA，回显被读成「1757184 个进程 / 11960660896 张表」——驱动答得没错，只是答了另一个问题。三处修：命令搬到 `pt rev <hex_pa> [max] [full] [pid]`；PTE_PROBE 入口从 `in_len >=` 改成 `!=` 即拒（形状不对要报错）；反查加 `hint_pid` 与「真正进去扫了几个地址空间」的计数（186 个地址空间 × 四级表 > 32768 张表，撞 `TABLE_FULL` 时零命中不等于没人映射）。镜像 323,456 字节 / `89b2cf7c…`，未部署；rev 的三条判据（命中 1 条且 va 与 `mem-pte` 一致 / 32 字节请求被拒 / 带 pid 提示时首条命中来自该进程）仍待上机。 9.694 上机（9.693 镜像）：`pt rev 0x104C84E50 64 0 19332` 命中 1 条（pid 与提示一致、`base` 与 `mem-pte` 的 PA 同页；反查报页基址不是精确 VA），不带提示的两次都是「1 个地址空间 + 32768 张表」⇒ 本机内核半部自己就吃光预算，`hint_pid` 是可用性的那一半；raw `0x815` 复验 16 字节能答、32 字节 `err=87`。下一步两条路：内核半部表数单独记账，或抬高 `YGHV_PT_REV_MAX_TABLES`（128 MB 整页读，要量耗时）。 **9.695 取了第一条路的一半**：内核半部从「第一个进程的回合里」搬到所有用户半部之后（默认扫最后进过的那个地址空间，`full` 才逐进程重扫），并把「这一遍没跑完」变成一个新状态 `KERNEL_SKIPPED`（bit 4，与 `HIT_FULL`/`TABLE_FULL` 各占一位）—— 两条出口都置位，客户端在「命中 0 且内核半部没扫完」时打印自己的结论，不再让一个可能没看的零冒充定论；`HIT_FULL` 的判定同时从 `n >= max && k < procs` 改成 `n >= max`（命中列在最后一个地址空间装满时旧式子会漏报）。新门禁 `tests/rev_order_check.ps1` 4 条规则 / 8 条自检（顺序、三态声明与生产、置位点在调用之后、两种零结论必须并存），七条变异各自报枪。镜像 323,456 字节 / `628128cb…`（未部署）；套件 42 脚本 / 166 PASS / 120 自检。未证：KVA shadow 打开时一遍内核半部是否够、`full` 的代价、预算抬高后的耗时、`KERNEL_SKIPPED` 与 `HIT_FULL` 同时出现的读法。

**未部署期间做的事（都是静态可证的）**：9.641 部署运行手册（`tools/yghv_probe9640.ps1`，一次部署取回六条判据）；9.642 拦截位清零门禁（机制位被当性能位清掉 → 静态 FAIL）；9.643 修掉注入写丢前 24 字节（`METHOD_BUFFERED` 的 40 字节请求头 vs 64 字节回复清零）+ 载荷门禁；9.670 让 arm 一个 INT3 自动置 #BP 策略位（每核 VMRUN 前对齐，绕开 9.374 禁用的走核）并修掉客户端变量门禁被引号里的 `#` 吞掉 51,446 字符的静默失效（检查面 2,458 → 5,316 处读取）；9.644 让镜像哈希校验真的执行（原来每次套件都打印「已豁免」，而那一遍并不存在）；9.645 注入面 29–31 三条线程原语（ctx / hijack / early）落地 + 客户端接线；9.646 注入面取证手册（`tools/yghv_probe9645.ps1`，一次部署取回 write/ctx/hijack/early 四条，用 `EB FE` 自旋页做可逆的 RIP 重定向）；9.658 部署手册一次取回全部读数（`tools/yghv_probe9640.ps1` 的 evidence 段补 9.649–9.657 十一条 + `-TargetPid`）；9.681 一次部署取完判据（`tools/yghv_evidence.ps1`：三段顺序跑、每行当时落盘、`SUMMARY.md` 汇总 + 门禁 `tests/evidence_script_check.ps1`）；9.682 崩溃后能说出死在哪一步（每步前写 `START`、后写 `END` 到 `journey.txt`，带最新 minidump 指纹；`-Report <目录>` 只读回放并指出未闭合的那一步，退出码 2）；9.657 任何进程的可执行页哈希（`integrity image <pid>`）+ 修掉 op16 第二个参数从来没被读到过的错位（`baseline sys`/`syscall capture` 此前静默按 SELF/只报执行）；9.647 mem-bp 取证手册（`tools/yghv_probe_membp.ps1`，NPF 用「子进程持续写」触发、INT3 用「子进程持续取指」触发，判据是命中计数 + 环记录 + 叶翻转）；9.648 视图豁免门禁（`tests/view_op_exempt_check.ps1`：case 标签 ≥6 的集合必须等于 `if (op != ...)` 的集合，那个名单被忘过四次，每次都是把成功报成拒绝）；9.649 阻塞 API 门禁（`tests/passive_api_check.ps1`：`PsGet/PsSetContextThread`、`PsSuspend/PsResumeProcess` 不许出现在 VMEXIT 可达集、必须能从 PASSIVE 根到达 —— `irql_contract_check` 的镜像方向，9.645 那 9 个调用点今天合规但没有东西保证明天的第 10 个）。前四条不改行为面、都堵住「门禁报绿却没看着」这类事故，9.645 是唯一新增能力面的，9.646/9.647 决定这批能力要被怎么证；9.650 修掉 CPUID 门铃在 exit 里做物理写（MDL + `MmMapLockedPagesSpecifyCache` 在 DISPATCH + GIF=0，9.373 在 `#BP` exit 里量过同一条是 0x139）—— 改成 exit 只排队、PASSIVE 线程排空 + `REPLY` 收集序号，并加 `tests/island_write_check.ps1` 门禁；同一条里还修了三个门禁根集合的大小写不敏感（`-match '^Sv'` 把整个 `svm_*` 家族当成了 VMEXIT 根）；9.651 给 9.650 的排队补上读取路径（`mem-view chan [drain]` 走 VIEW op 14 读 queued / drained / drain_fail / queue_wrap / no_thread —— 此前 `yghv_channel_stats_get()` 全树无调用者，判据指向一个没有窗口的数字）；9.652 承认那条路径本身还没被跑过 —— 门铃的唯一发布者需要用户态原生发 CPUID，本仓库没有，于是队列恒空、`drained` 只能是 0；op 15（`mem-view chan-selftest`）改由驱动自己分配一页，用真发布函数入队、真 drain 落帧、再按物理读回判据，超时（20 ms）宁可泄漏那一页也不留指向已释放帧的排队写；9.653 把「防改」从我们自己的结构转向内核自己：IDT 256 门的 handler 地址、本驱动 MajorFunction 各槽、自身可执行段页哈希，判据只有一个 —— 地址能不能被 `RtlPcToFileHeader` 认领（池 trampoline 没有 PE 头，装不了）。SSDT 那条这次没做：`ntoskrnl.exe` 的 3070 个导出里没有 `KeServiceDescriptorTable`/`KiServiceTable`/`KiSystemCall64`，拿不到符号就只能靠签名扫描，留作单独一步；9.654 把 9.653 的自校验从「我们自己」扩到「任何一个镜像」：`integ_collect_pages`/`integ_hash_pages` 改成吃镜像基址与页上界（原来内部直接读 `g_integ_text.addr[]`，等于把被测对象和测试台绑在一起），内核镜像按加载器链表的 BaseDllName 找 `ntoskrnl.exe`（ntoskrnl 没有任何导出能指回「我是内核镜像」），`mem-view integrity selft sys` 采 2048 页基线；同一条里补了「基线会不会过期」—— `integ_same_image` 先比对当时记的 base/size，换了镜像报 `[0]=3` 而不是打印一个无意义的差异，镜像不在了报 `[0]=4`。；9.655 补上另一半问题——表指向哪里与这台机器允许什么是两件事：`mem-view integrity ci` 查 `ZwQuerySystemInformation(SystemCodeIntegrityInformation=103)` 的 options（bit1 = 测试签名、bit8 = HVCI）并读 `KUSER_SHARED_DATA+0x2A` 的 `KdDebuggerEnabled`（读不到记 0xFF 并在 out[6] 单列一位，绝不打印成「关」），`g_CiOptions` 本身不读——ntoskrnl 不导出它（9.653 实测 3070 导出），读到的是它镜像出来的策略；顺手把「loosened 指标」做成 0–3 的计数而不是判决，因为开发机上测试签名与调试器是合法的。；9.656 补上「CPU 自己在用哪个入口」：`mem-view integrity syscall [capture|check]` 用 `rdmsr IA32_LSTAR`（MSR 0xC0000082）读系统调用入口、判它在不在镜像里、把前 32 字节做 FNV-1a 与基线比，并在同一次调用里报 IDT 0x2E 门的归属——126/127/128 里两条根本不需要符号，因为 CPU 自己记着这个地址；顺带给「读不到」和「读到了但不一样」又分出一位（`SC_LSTARMOVED`：LSTAR 搬家时哈希比对没有意义）；9.657 把页哈希推广到任何进程（`mem-view integrity image <pid> [capture|check]`，只取 EXECUTE 段，192 页上界靠 `bit 8` 说出截断），并抓出 op16 第二个参数从来没被读到过（`baseline sys` 一直在采自己的 .text）；9.658 把 9.649–9.657 的十一条读数一次性写进部署手册；9.659 抓到同一族的第三例 —— op9 的 `vprobe force alt` / `abtest force` / `source <n>` 读的也是恒 0 的那个参数（`force alt` 实际执行 release），改读调用方第一个参数，并加 `tests/shifted_arg_check.ps1` 门禁：凡按 `(uint32_t)a` 形态被 `control_device.c` 调用的派发器，函数体里必须写 ARGUMENT MAPPING 说清哪个字母是什么。9.660 补上风暴看门狗最后一条 CR 分支：prepare arm 的是 `0x0018`（CR3 与 CR4），9.638 只豁免了 CR3，而清掉 CR4 就是 `KiSwapContext` 的 `mov cr4 / mov cr3 / mov cr4` 一半在硬件里跑 —— 与 9.637 同形，守卫清单因此从四条变五条。9.663 接着补上「我们的注册还在不在内核里」：PspCreateProcessNotifyRoutine / PspCreateThreadNotifyRoutine 一个符号都没有（3070 个导出里没有），于是不做数组解析，改成在 ntoskrnl 的可写非执行段里按 8 字节搜我们自己的回调地址（Ex 那条存低位置 1 的地址、线程那条存裸指针，比较前 `& ~1`）—— **命中数归零才是结论**，命中 >0 只算「仍被内核数据引用」，扫到 4096 页上限单独报 `NFY_PARTIAL`，命中为零的证明力要打折。；9.681 把四份手册合成一次部署能跑完的一条链（`tools/yghv_evidence.ps1`：`view` → `inject` → `membp`，危险的 `mem-bp` INT3 腿排最后，每步之后把 `yghv_progress.log` 复制到 `D:\yuanguard\logs\evidence_<时间戳>/`，崩溃时留在盘上的就是已取到的部分 —— 11:34 那次探针输出与驱动日志一起被下次开机清掉，这条就是为了不再重演），并加门禁 `evidence_script_check`（引用的脚本必须存在、只许 `sc.exe query` 不许 start/stop、危险的腿必须最后、每步都要留进度日志）。 9.686 把 Early Bird 的判据从「队列收下了」改成「线程站在那里」——入队成功只是前提，`[early]` 现在要求补充观测里真的读到线程停在 APC 例程上；同一处还把 jmp-$ 例程的写入与 `$loopVa` 的赋值从 hijack 分支里提出来，判据不再被上一阶段的失败连带取消。9.687 读线程上下文这件事，API 一直在替我们排队（`PsGetContextThread` 给目标线程排内核 APC 去抓 `KTHREAD::TrapFrame`，线程不在用户态返回点就返回 `STATUS_UNSUCCESSFUL`）—— 改成直接读写那个帧：默认走 `thread+0x090`，读段/写段/回读段都绕开 API，`[api]` 才回退；三道守卫（内核范围、`MmIsAddressValid`、用户态 RIP）让错误偏移拒绝而不是写坏内存，bits 16/32/64 与 `inject stats` 的 frame_reads/frame_writes/frame_bad/api_reads 报出是哪一条拒绝的，门禁 `tests/trapframe_guard_check.ps1` 常驻；

**中期（P1 —— 补「防改动」第一道 + hypervisor 核心）**
4. 内核完整性（十 121–137）：SSDT / IDT / MajorFunction / .text CRC —— 防其他模块篡改。
5. 回调反摘除 + 数组校验（十一 143–147）：防摘链，与现有进程/线程回调配套。
6. 系统信息查询拦截（二七 316–327）：反调试 / 反枚举。
7. 令牌权限细粒度（二三 291–296）+ 进程保护字段细分（二四 298–299）。
8. NPT 保护 + 自保护心跳（十八 252–265、四三 409–410）：hypervisor 自身防扫描。

**远期（P2/P3 —— hypervisor 深水区 + 专项）**
9. CPUID 伪装（十六）、私有 Host 状态（十七）、SVM VMCB 控制面（十四）、MSRPM（十五）：效果高但复杂 —— 按总则 1 不因复杂舍弃效果，按总则 3 卡住 2–3 次重启就搜参考（REFERENCE_CRACKERDRV.md 已是一份）→ 暂标跳过登记，等其他解决后回来。
10. 文件/网络（十二）、输入/GPU/USB（二八/二九/三十）、注册表（三一）、DMA/IOMMU（四二）、嵌套虚拟化（三九）等专项。

**执行纪律（贯穿）**
- 效果不好的优先淘汰，效果最好的优先做，不看简单与否（总则 1）。
- 卡住 2–3 次重启 → 搜参考项目 → 暂标跳过但登记待回，绝不放弃（总则 3）。
- 优先本地提交；推送 GitHub 每次单独要许可（总则 2）。
- 摘链类改动（模块/回调隐藏）优先走「视图过滤」而非「改链表」，避开线程隐藏踩过的坑。

## 四、当前阻塞 / 待办

- **推送 GitHub（待解）**：git config http.proxy=http://127.0.0.1:7890，但该代理当前未监听；github.com 直连被墙（DNS 57.155.223.240 超时）。需你开启代理（Clash/V2Ray 监听 7890）后我再推。当前 main 领先 origin/main 5 个提交：8763864 / 8b062b4 / f92801c / 121fe84 / 4271b7e。
- **分析驱动内核源码 zip**（C:/Users/Administrator/Downloads/驱动内核源码..zip，m02339 提出、m02340 暂缓）：待你发话再动。
- **.probe/ 已清理**：原 814 文件 / 176M（264 个一次性 ps1、CrackerDrv/SakDriver 参考源码、23 个 .sys 含 4 个驱动备份）已整体删除。原始 `驱动内核源码..zip`（38M）仍在 Downloads，可从它重新解压参考材料；驱动备份的旧镜像可由 git 历史重建。

