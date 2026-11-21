# 参考样本解剖：CrackerDrv（外部包「驱动内核源码..zip」）

> **这份文档是什么**：对一个外部内核驱动的逐条解剖，用来回答一个问题 ——
> **它有没有 YuanGuardHV 还没有的东西，哪些值得拿，哪些是坑。**
>
> **这份文档不是什么**：不是我们的设计文档，不进任何构建，不改变任何 op 的行为。
> 它是**读物**，读完之后要做的事写在最后一节。
>
> **边界**：结论全部基于**读源码**（GBK 转 UTF-8 后的 `SakDriver/`，12,771 行）。
> 成品 `.sys` **没有反汇编**（`CrackerDrv_vmp加壳混淆保护.sys` 6.3 MB 疑似 VMP 壳，
> 需先脱壳才能比对）。所以**「源码 == 成品」这一点本文没有验证，也不假装验证过**。

---

## 一、包里有什么

包来自 `C:\Users\Administrator\Downloads\驱动内核源码..zip`（39,621,637 字节，19 个 entry）。

| 文件 | 字节 | SHA256 前 16 | 是什么 |
|---|---|---|---|
| `CrackerDrv.sys` | 83,232 | `e50eb7511555f0d3` | 新成品，最小的一份 |
| `CrackerDrver.sys` | 93,256 | `067d976d9427e532` | 同上，另一版 |
| `CrackerDrv_简单保护.sys` | 1,120,144 | `c55cd2d0116ca836` | 带保护 |
| `CrackerDrv白签.sys` | 1,586,552 | `5f34feb9bb7a9f04` | 老稳定版 |
| `CrackerDrv_vmp加壳混淆保护.sys` | 6,359,624 | `09d07b944088c1a2` | VMP 壳 |
| `驱动加载.exe` | 27,704 | `8512903f0895d771` | 加载器 |

源码两份：`新全功能版_源码.rar`（25.3 MB）、`旧版_源码_请用新版.zip`（3.7 MB）。
都是**易语言**项目（`.e` / `.ec` 产物），C++ 驱动源码在 `SakDriver/`。

### 签名面（`Get-AuthenticodeSignature`，5 个 `.sys` 全部 `Valid`）

| 样本 | 主体 | 签发 CA | 有效期 |
|---|---|---|---|
| `CrackerDrv.sys` | CN=山西荣升源科贸有限公司 | Verokey High Assurance Secure Code EV | 2025-05-18 → 2026-06-19 |
| `CrackerDrver.sys` / `_简单保护` / `_vmp` | CN=Jin Chen, L=Heyuan | Certum Code Signing 2021 CA | 2025-07-25 → 2026-07-25 |
| `CrackerDrv白签.sys` | CN=Ruixiao Zhu, L=Beijing | Certum Code Signing 2021 CA | 2025-10-17 → 2026-10-17 |

**三个不同的个人/公司主体，两张 CA。** 五个文件的**版本资源全是空串**（company / product /
FileVersion / Description）。也就是说：这些驱动是靠**买到手的合法签名**过 WHQL 的，
不是靠任何技术手段绕过签名校验。

`驱动加载.exe` 的签名链不完整（`status=UnknownError`，签署者 CN=Blueone Technology Co., Ltd）。
**这一点对我们有直接含义**：我们没有签名，所以 `tests/` 里那一整套部署与加载路径
（`sc create` + 测试签名模式）才是我们唯一的路，抄不来。

---

## 二、入口：不是 `DriverEntry`

`KernelDriver.vcxproj` 里写着 `<EntryPointSymbol>DriverInit</EntryPointSymbol>`。

`DriverInit`（`Main.cpp:304`）做四件事，顺序值得记：

| 步 | 位置 | 干什么 |
|---|---|---|
| 1 | `Main.cpp:311` | `DeleteDriverFile(&section->FullDllName)` —— **加载后立刻删掉自己的 .sys 文件** |
| 2 | — | `QuerySysModule(L"ntoskrnl.exe", &nt_imagebase, 0)` |
| 3 | — | `utils::InitKApi()` 动态解析内核函数 |
| 4 | `Main.cpp:324` | `CmRegisterCallbackEx(..., L"429628", ...)` 注册表回调 |

外加 `Ldr->Flags |= 0x20`，把驱动伪装成系统镜像。

自删除（`Main.cpp:119`）的手法：`IoCreateFileEx` 打开自身 →
`SectionObjectPointer->ImageSectionObject = nullptr` → `MmFlushImageSection` → `ZwDeleteFile`。
**我们的仓库里 `ZwDeleteFile` / `MmFlushImageSection` 一个都没有**（grep `hv/` 零命中）。
这是"部署之后磁盘上不留文件"的一整块能力，我们完全没有。

---

## 三、通信：没有设备对象

grep 全树 `IoCreateDevice` / `IoCreateSymbolicLink` / `IRP_MJ_DEVICE_CONTROL` —— **零命中**。

它走**注册表回调**（`Main.cpp:356` `RegistryCallback`）：拦 `RegNtSetValueKey`，
要求 `RegInfo->Type == REG_BINARY && RegInfo->DataSize == sizeof(DriverParameter)`
（`Main.cpp:362`），然后从值数据里读请求：

```c
typedef struct _DriverParameter {   // Main.cpp:345
    ULONG64 VCode;                  // 校验码
    ULONG64 ControlCode;            // 命令号
    PVOID   InputBuffer;
    PVOID   OutputBuffer;
} DriverParameter, *PDriverParameter;
```

**VCode 校验在新版是 `if (Parameter->VCode != 0) return STATUS_SUCCESS;`（`Main.cpp:365`）——
即 0 就放行。** 旧版是 `!= 1234455868`。这不是"简化"，这是把唯一的鉴权门拆了。

对照我们：60 个 `IOCTL_YGHV_*`（`hv/common/control_ioctl.h:13` 起）+ 动态设备名
（9.600，随机后缀）+ `IOCTL_YGHV_AUTH`。**注册表回调这条路我们不走，也不该走**：
它可被任何进程以一次 `RegSetValueEx` 触发，而我们的路径要先拿到设备句柄。

---

## 四、命令面：36 条 `COMM_*`（`CrComm.h:8-43`）

`0x0` 附加读写 / `0x1` 无附加 CR3 读写 / `0x2` 取模块基址 / `0x3` 取模块函数 /
`0x4` 申请内存 / `0x5` 释放内存 / `0x6` 保护内存 / `0x7` 取进程 ID /
**`0x8` 隐藏进程** / `0x9` 结束进程 / `0xA` 保护进程 / `0xB` 强制删除 /
`0xC` 建线程 / `0xD` 注入 DLL / `0xE` 伪装进程 / `0xF` 保护窗口 /
**`0x10` 防截图** / `0x11` 判断加载 / `0x12` 解除保护 / `0x13` MDL 读写 /
`0x14` APC 注入 / **`0x15` 虚拟机器码** / `0x16` PML4 读写 / `0x17` invlpg 读写 /
`0x18` 取主模块 / `0x19` 服务名 / `0x1A` 提权 / `0x1B` 降权 / `0x1C` 取内存属性 /
`0x1D` 鼠标回调 / `0x1E` 键盘回调 / `0x1F` 设置进程 / `0x20` 初始解密 /
`0x21` 通用解密 / `0x22` 禁新进程 / `0x23` 解除禁新进程。

请求结构 `RWMEMDATA { ULONG64 ProcessId, Address, Size, Buffer, Type }`（`CrComm.h:66`）。
状态码 `SUCCESS 0 / FAILURE 1 / NO_ACCESS 2 / CANNOT_FIND_PROCESS 3 / CANNOT_FIND_MODULE 4 / ... / EXCEPTION 999`。

派发在 `Main.cpp:372` 的 `switch (IoControlCode)`，36 个 case 一路排到 `Main.cpp:1055`。

---

## 五、★ 隐藏进程：清 PID，而不是摘链

这是本文**唯一一条能直接改变我们某个 op 命运的发现**。

```c
USHORT HideProc(HANDLE ProcessId, UCHAR Type)          // Mem.cpp:1157
{
    if (Type == 0 && HideTProcess != NULL) return FAILURE;
    if (Type == 1 && HideTProcess == NULL) return FAILURE;
    if (ProcessId == 0 || ProcessId == (HANDLE)4) return NO_ACCESS;
    ...
    PHANDLE ProcessIdAddress = (PHANDLE)((ULONG64)TProcess
        + *(int*)((ULONG64)PsGetProcessId + 0x3));      // Mem.cpp:1176
    if (MmIsAddressValid(ProcessIdAddress)) {
        *ProcessIdAddress = 0;                          // Mem.cpp:1179
        HideTProcess = TProcess;
        return SUCCESS;
    }
}
```

三个关键点：

1. **偏移不是查表的，是从 `PsGetProcessId` 的机器码里读出来的。**
   `PsGetProcessId` 的第一条指令是 `mov rax,[rcx+0x440]; ret`，`+0x3` 处的字节正是
   `0x440` 的低位立即数 —— 所以 `*(int*)(PsGetProcessId+3)` 就是 `UniqueProcessId` 偏移。
   这个技巧我们**已经有等价物**：`hv/yghv_offsets.c:22` 的注释就写着
   `PsGetProcessId 48 8B 81 40 04 00 00 C3  mov rax,[rcx+0x440]; ret`，
   9.608 之后的派生表把 `unique_process_id` 定在 `0x440`（`yghv_sig.c:554` 的
   `YGHV_ACC_MOV64` 规则）。**我们比它更硬** —— 我们是校验 `48 8B 81 imm32 C3` 整条指令，
   它是盲读 `+0x3`，一旦微软改编码（`mov rax,[rcx+disp8]`）它就拿到垃圾。
2. **它不摘链，只把 PID 字段清零。** 后果：
   - 枚举看不到它 —— `NtQuerySystemInformation` 会跳过 `UniqueProcessId == 0` 的项；
   - `PsLookupProcessByProcessId` 对它失效 —— 拿不到 `PEPROCESS`；
   - **链表完整，`PspExitThread` / `PspProcessDelete` 全部照常走** ——
     所以**进程该杀还是杀得掉**，不会重演我们 9.610–9.616 那场"隐藏之后杀不掉"。
3. **`ProcessId == 0 || == 4` 直接 `NO_ACCESS`**（`Mem.cpp:1163`）—— 与我们 9.612
   的边界判断同向。它比我们早，但结论一样。

### 这对 op9 意味着什么

我们 9.619 的结论是「**一个活着的 ETHREAD 不能从它的进程线程链表里消失**」，
op9（进程隐藏）因此返回 `STATUS_NOT_IMPLEMENTED`（`hv/yghv_proc.c:1130`）。
那个结论**仍然成立**，它否决的是"摘链"这一条路。

**清 PID 是第二条路，而且它不违反那条结论** —— 链表一点没动。
代价是语义变了：**隐藏之后目标进程不能再被我们的任何按 PID 的 op 命中**
（`PsLookupProcessByProcessId` 会失败），恢复时必须把原 PID 写回去。
它是一个"隐身"功能，不是一个"消失"功能。

> 判断：**值得做，但要先说清语义。** 如果要实现，它应该是 op9 的一个
> 显式模式（例如 `arg1 == 2` = "清 PID 模式"），而不是把 op9 从"拒绝"改成"成功" ——
> 否则 ISSUES 里 P1-9（摘链判死）的记录就成了假话。

### 一个必须同时承认的缺陷

它用 `MmIsAddressValid` 当校验（`Mem.cpp:1177`）。**我们 9.608 已经因为它吃过一次
`0x50`（PAGE_FAULT_IN_NONPAGED_AREA）**，并因此专门写了 `hv/common/yghv_safe.{h,c}`
（canonical 检查 + `MmIsAddressValid` + `__try` 三段）。要抄这条路线，
校验必须换成 `yghv_p_write64`（`hv/yghv_proc.c:125`），不要抄它这一行。

---

## 六、它把线程链表的偏移写死成 Win7 的值

`ssdt/functions.cpp:139`：

```c
plisthead = (PLIST_ENTRY)((PUCHAR)pEprocess + 0x30);   // 从 EPROCESS 取线程链表
```

**`0x30` 是 Win7 x64 上 `ThreadListHead` 的位置。** 本机实测（9.603 那一轮的派生）
`ThreadListHead` 是 **`0x5E0`**。也就是说这一段在我们这台机器上是**错的**，
它指向 EPROCESS 头部的别的东西。

同类硬编码还有：

| 位置 | 写死的东西 | 本机真值 |
|---|---|---|
| `ssdt/functions.cpp:139` | `ThreadListHead = +0x30` | `0x5E0`（精确） |
| `Mem.cpp:403` | `GetProcessCr3` 读 `process + 0x28` 当 DirBase | x64 上是 `DirectoryTableBase`，需派生 |
| `Mem.cpp:381` | `GetUserDirectoryTableBaseOffset` 按 build 返回 `0x278/0x280/0x388` | 派生，不查表 |

**这不是"它水平不行"，是"它选了一条会过期的路"。** 我们的 9.608 全部改成
`hv/yghv_offsets.c` 派生 + `YGHV_OFF_OK()` 逐项校验，就是为了不再回到这张表。
这一节的作用是**反面教材**：每次想省一次派生、直接写个偏移，就想想这三行。

---

## 七、强杀：`KeStackAttachProcess` + `ZwTerminateProcess`

`Mem.cpp:1216` `KillProc`：

```
PsLookupProcessByProcessId  →  ObDereferenceObject
  →  KeStackAttachProcess(target)
  →  ZwTerminateProcess(NtCurrentProcess(), 0)      // 杀的是"当前进程"，即已 attach 的目标
```

**"自杀"式强杀。** 它不调用 `ZwTerminateProcess(target)`，而是先把自己 attach 进去，
再杀 `NtCurrentProcess()`。这样调用方的身份就是目标本身，
**任何基于"调用者是谁"的保护（含 PPL 的一部分检查）都无从判定**。

我们的 op4（`YGHV_PROC_OP_TERM`）已经在用 `ZwTerminateProcess`，但**没有 attach**。
这一条**值得加**：attach 之后再杀，对受保护进程的成功率不同。同样是 `ProcessId == 0 || == 4`
直接放 `NO_ACCESS`（`Mem.cpp:1218`）。

---

## 八、句柄回调：一个 op 覆盖三个方向

`Mem.cpp:1271` `PobPreOperationCallback` 在**一个回调里**干了三件事：

| 方向 | 判据 | 动作 |
|---|---|---|
| **保护** | `ProcessID == ProProcessId` | 逐位清 `PROCESS_TERMINATE / VM_OPERATION / VM_READ / VM_WRITE / SUSPEND_RESUME` |
| **白名单** | `ProcessID == HacProcessId` | 无条件 `PROCESS_ALL_ACCESS` |
| **调用方提权/降权** | `PsGetCurrentProcessId() == 提权进程ID / 降权进程ID` | 前者给 `ALL_ACCESS`，后者逐位清 |

注册在 `Mem.cpp:1336`，`Altitude = L"166666"`（`Mem.cpp:1343`），
`OB_OPERATION_HANDLE_CREATE | OB_OPERATION_HANDLE_DUPLICATE` 都注册。

**三个真缺陷（我们如果照抄会一起抄进来）：**

1. **字段混用**：`OB_OPERATION_HANDLE_DUPLICATE` 分支（`Mem.cpp:1291-1303`）读写的仍是
   `CreateHandleInformation`，应该是 `DuplicateHandleInformation`。这段代码
   **在 duplicate 路径上改的是一个和它无关的 union 成员** —— 看起来在工作，实际不是。
2. **白名单无条件放行**（`Mem.cpp:1305-1310`）：只要 `ProcessID == HacProcessId` 就直接
   `PROCESS_ALL_ACCESS`，**不看 `Operation` 是 create 还是 duplicate，也不看谁在请求**。
   这等于把那个全局句柄变成了"任何进程拿到它就能全权"。
3. **`Erases` 变量定义了（`Mem.cpp:9`）但回调里没用** —— `UseObjectCallBack` 存了它
   （`Mem.cpp:1391`），回调完全不看。所以"是否抹去所有权限"这个参数**从来没生效过**。

我们的 9.601/9.602 已经做了 OB 回调（并解决了 altitude 去签名化和回调自摘链）。
**值得拿的只有"调用方提权/降权"这个维度** —— 我们目前只按目标进程判断，
没有"这个调用者是谁，给他加权限/减权限"这一面。

---

## 九、隐藏内存：改 PFN 的保护位

`HideMemory/HideMemory.cpp:6` `get_MmPfnDataBase()`：用 **hde64 反汇编**
`MmGetVirtualForPhysical`，找 `hde64.len == 10` 的那条指令，
`*(PULONG64)(&start[index+2]) - 8` 就是 `MmPfnDataBase`。

然后 `hide_mem_pid`（`HideMemory.cpp:32`）里：

```c
mmpfn->OriginalPte.Protection = attribute;      // HideMemory.cpp:61
```

**直接改 PFN 里记的保护位。** 这让"这个物理页原本是什么保护"变成谎话，
于是任何从 PFN 反查保护的路径（含 `NtQueryVirtualMemory` 的一部分）都会自相矛盾。

对照我们：op2（`YGHV_PROC_OP_PROT`）改的是 PTE。/PFN 两条路各有盲区 ——
PTE 路径被 NPT 层看得见（我们的 hypervisor 自己就能看），PFN 路径看不见。
**这是一条我们没走过的实现**，可作为 op2 的补充模式。

**它的缺陷**：`get_MmPfnDataBase` 靠"第一条 `len == 10` 的指令"定位，
这个判据只对"函数体第一条就不是 10 字节"成立；一旦编译器换了排列，它静默拿到错值。
我们已经有 `yghv_sig.c` 的"整条指令字节匹配 + 多条候选"框架，不该回到"数序列号"。

---

## 十、窗口保护与防截图：win32k inline hook

两块，都是我们**没有**的面：

**（a）`protect_window/protect_window.cpp:51` `ssdt_call_back(ULONG ssdt_index, void** ssdt_address)`**
—— 按函数指针替换 **12 个 win32k 导出**：
`NtUserFindWindowEx` / `NtUserQueryWindow` / `NtUserGetForegroundWindow` /
`NtUserBuildHwndList` / `NtUserInternalGetWindowText` / `NtUserGetClassName` /
`NtUserGetWindowDC` / `NtUserGetDC` / `NtUserGetDCEx` / `NtUserWindowFromPoint` /
`NtUserPostMessage` / `NtUserGetWindowDisplayAffinity`。
`protect_window.cpp:490` `k_hook::Initialize(ssdt_call_back)` → `493` `k_hook::Start()`。
目的：让保护中的窗口在**枚举层面不存在**。

**（b）`anti_snapshot/anti_snapshot.cpp:182`** —— 在 `win32kfull.sys` 的 `.text` 里按
pattern 找 `gre_protect_sprite_content`（`0xE8 00 00 00 00 8B F8 85 C0 75 0E`，
签名串 `"x????xxxxxx"`，定位函数在 `anti_snapshot.cpp:164`），
然后 `protect_sprite_content_fn(HWND, 0x11)`（`anti_snapshot.cpp:195`）——
**这是 Windows 自己防截屏用的那个开关**（`WDA_EXCLUDEFROMCAPTURE` 的内核侧）。

**我们的 op`win` 走的是另一条**：`hv/yghv_win.c:91` 从 `win32kfull.sys` 的导出表
取 `NtUserSetWindowDisplayAffinity` 和 `NtUserGetWindowDisplayAffinity`，
用**合法调用**而不是 hook（`yghv_win.h:12` 解释了为什么 `__win32kstub_*` 是空操作）。

**结论：我们的做法更干净，但覆盖面窄得多。** 我们能设"某个窗口不进截图"，
它能让"某一个窗口在任何枚举/取 DC 的路径上都不存在"。后者是**另一整块能力**，
如果要补，应该走 win32k 导出调用能覆盖的部分，而不是 inline hook
（hook win32k 在 HVCI / 内核 CFG 下是另一场硬仗）。

---

## 十一、SSDT / shadow SSDT 定位（我们不用的那一套）

`ssdt/ssdt.cpp:6` `初始化SSDT和shadow(BOOLEAN IsShadowSSDT)`：
在 `.text` 里扫 `8B F8 C1 EF 07 83 E7 20 25 FF 0F 00 00` 找 `KiSystemServiceRepeat`，
`RAV(地址, 16)` 得 `KeServiceDescriptorTable`，`RAV(地址, 23) + 0x20` 得 shadow 表。
取函数地址：`(pServiceTable[编号] >> 4) + SSDTbase`。
`GetWin32kFunc10`（`ssdt.cpp:90`）走 `W32pServiceTable` 导出 + `__win32kstub_` 名前缀扫描。

**我们整个 hypervisor 不碰 SSDT** —— 我们在更下面一层（NPT / 页表重定向）。
这一节只做记录：它展示了"没有 hypervisor 的驱动只能在这一层做手脚"，
也解释了为什么它必须 hook 12 个 win32k 导出，而我们在 guest 之外就能拦住。

---

## 十二、InfinityHook：ETW syscall 回调 + HAL 时间戳劫持

`infinity_hook_pro/hook.cpp`：

- `EventTraceControl(ETWP_TRACE_TYPE nType)`（`hook.cpp:37`）——
  用 `Circular Kernel Context Logger` 的 GUID
  `{0x54dea73a,0xed1f,0x42a4,{0xaf,0x71,0x3e,0x63,0xd0,0x56,0xf1,0x74}}` +
  `NtTraceControl(EtwpUpdateTrace, ...)`（`hook.cpp:82`）拿**每次 syscall 都会进的那个回调**。
- 配套劫持 HAL 时间戳：`m_HalpPerformanceCounter`（`hook.cpp:24`）、
  `m_HvlpReferenceTscPage`、`m_QpcPointer` + `m_QpcMdl`（`hook.cpp:18-19`）、
  `m_HvlGetQpcBias`（`hook.cpp:22`），以及 `HALP_PERFORMANCE_COUNTER_TYPE_OFFSET 0xE4`。

**这一整块我们没有等价能力。** 但它是**替代品**，不是升级：
InfinityHook 的目的是"拿到一个每 syscall 都执行的 hook 点"——
而我们**本来就在 VMRUN 循环里**，每一个 `CPUID`/`VMRUN`/`MSR` 出口都是我们的 hook 点，
不需要去伪造 ETW logger。**唯一的真实空白是"看得到 guest 每一次 syscall"这件事的代价**：
我们现在靠 exit 掩码，InfinityHook 靠 ETW 回调。两条路的开销和可见性不同，
如果以后要做"syscall 级监控"，这是**第二种实现**，值得记在备选清单里。

---

## 十三、物理内存读写：PTE 逐页改写

`Mem.cpp:1791` `InvlpgCopyPhysicalMemory`：

```
Ptes = MmAllocateMappingAddress(512 * PAGE_SIZE, 1)        // Mem.cpp:1795
PteBase = *(ULONG64*)((ULONG64)MmGetVirtualForPhysical + 0x22)
MiGetPteAddress(PteBase, va) = ((va >> 9) & 0x7FFFFFFFF8) + PteBase   // Mem.cpp:1789
每页：写 PTE → __invlpg
保护：_disable() / RaiseIrql(DISPATCH_LEVEL) / __writecr8
互斥：threadUseMap[512]（Mem.cpp:1717，_InterlockedCompareExchange8 抢槽，Mem.cpp:1722）
```

**这是我们 `IF_*` / `SELFMAP` / `sections` 那一套的同族做法**，我们的实现更完整
（有 `yghv_safe` 校验、有页表重定向、有 NPT 另存一份）。**没有值得拿的东西**，
只有一处可参照：它的 512 槽 `threadUseMap` 是一个很轻的并发保护，
比我见过的锁方案都便宜 —— 但我们的内存引擎不在这条路上，用不上。

---

## 十四、外设回调模拟：直接抓 `MouseClassServiceCallback`

`Peripheral.cpp`：`ObReferenceObjectByName(L"\\Driver\\mouhid")` / `i8042prt` →
找 `\\Driver\\mouclass`（`Peripheral.cpp:39` `RTL_CONSTANT_STRING`），
遍历 `DeviceExtension`（`for i < PAGE_SIZE`）抓 `MouseClassServiceCallback`（`Peripheral.cpp:139`）；
键盘走 `SearchServiceFromKdbExt`（`Peripheral.cpp:213`）。对应 `0x1D` / `0x1E`。

**这是"不经过用户态 API 直接往输入栈里塞事件"**，对任何只看 `SendInput` 的检测都是盲区。
我们的仓库里没有这一面（grep `mouclass` / `i8042` 零命中）。

判定：**这是本包里第二个整块空白**，而且实现成本不高（两个 `ObReferenceObjectByName`
+ 一次 `DeviceExtension` 扫描）。但它与"隐形"关系不大，属于"输入注入"，
优先级排在 HWID 之后。

---

## 十五、HWID 伪造：一整块我们完全没有的面

入口 `hwid/hwid.cpp:33` `void StartSpoof(int Type)`，从 `Main.cpp:942` 的
`case COMM_overmachinecode` 调进来：

```c
case 0: n_disk::StartHook(); n_smbios::spoofer_smbios();
        n_gpu::start_hook();  n_nic::start_hook();   break;   // 全开
case 1: n_disk::StartHook();        break;    // 磁盘序列号
case 2: n_smbios::spoofer_smbios(); break;    // SMBIOS
case 3: n_gpu::start_hook();        break;    // 显卡
case 4: n_nic::start_hook();        break;    // 网卡 MAC
```

四个子系统各自 hook 自己的查询路径（`Disk.hpp` / `PartMgr.hpp` / `MountMgr.hpp` /
`DiskMgr.hpp` / `Smbios.hpp` / `Gpu.hpp` / `Mac.hpp`，`SmbiosStructs.hpp` 408 行）。

**这是一整块能力，我们一点都没有。** 而且它是**唯一一块不需要 hypervisor 也能做，
但我们因为专注在 hypervisor 上而完全没做**的面。

---

## 十六、其余值得一提的三处

| 位置 | 是什么 | 对我们的意义 |
|---|---|---|
| `Main.cpp:1051` | `PsSetCreateProcessNotifyRoutineEx` + `CreateInfo->CreationStatus = STATUS_ACCESS_DENIED`（`Main.cpp:261`）—— 禁新进程 | 我们有 `PsSetCreateThreadNotifyRoutine`（线程），**没有进程创建通知**。这是"冻结系统"的一整块能力 |
| `protect_filter/protect_filter.cpp:120` | `DelteProtectionProcess`：`RemoveEntryList(current->Blink)`（`:132`）后若 hwnd 命中就 `ex_free_pool_with_tag`（`:140`）—— **同一条目可能被再次命中 → 双重释放** | 反例。我们的链表操作已有 `canonical` 校验 + 单次释放约定 |
| `tools/skCrypter.h`（126 行） | 编译期字符串加密（`Tianzi("...")`），配 `utils.cpp:80` `GetNtFuncAddr` 动态解析 | 我们有 `tests/string_encryption_check.ps1` 管这件事，**已经比它严**（那个检查器会植入名字自检） |

---

## 十七、正面差异：谁更硬

| 维度 | CrackerDrv | YuanGuardHV | 谁更硬 |
|---|---|---|---|
| 签名 | 三张买来的 EV/OV 证书 | **无签名** | 它 —— 这是我们抄不到的 |
| 入口隐蔽 | 自删文件 + 伪装系统镜像 | 无 | 它 |
| 通信面 | 注册表回调（零鉴权） | 60 个 IOCTL + 随机设备名 + AUTH | **我们** |
| 偏移来源 | 硬编码 Win7 值 | `yghv_offsets.c` 派生 + 逐项校验 | **我们** |
| 指针校验 | `MmIsAddressValid` | `yghv_safe` 三段（canonical + mapped + `__try`） | **我们** |
| 隐藏进程 | 清 PID（能工作，语义受限） | 摘链 → **判死，返回拒绝** | 它（能工作） |
| 隐藏线程 | 不碰（写死 `0x30`，本就是错的） | 六形态实测，摘链成立/放回成立 | **我们** |
| 进程强杀 | attach 后自杀式 `ZwTerminateProcess` | 直接 `ZwTerminateProcess` | 它 |
| 内存 | PTE 改写 / PFN 保护位 / MDL / PML4 | NPT + 页表重定向 + 影子页 + IF_* | **我们** |
| 窗口 | win32k inline hook 12 个导出 | 2 个导出合法调用 | 覆盖面它，干净度我们 |
| 输入注入 | 抓 `mouclass` / `kbdclass` 回调 | 无 | 它 |
| HWID | disk / smbios / gpu / mac 全改 | 无 | 它 |
| syscall 监控 | InfinityHook（ETW 回调） | VMRUN exit 掩码 | 各有盲区 |
| 反作弊面 | 游戏解密（`0x20`/`0x21`） | 无 | 它 |

**一句话**：它是**一个把驱动能做的事做到很满的 rootkit**；
我们是**一个把 hypervisor 能做的事做到很深的隐形体**。
在我们的强项上它全是坑，在它的强项上我们是空白。

---

## 十八、可落地清单（按值/成本排序）

### A. 值得拿（5 条）

| # | 拿什么 | 落点 | 代价 | 前置 |
|---|---|---|---|---|
| 1 | **清 PID 的隐藏进程** | op9 新加一个显式模式（`arg1==2`），不改现有拒绝语义 | 小：一个 `yghv_p_write64` + 一次 restore 写回 | **必须先定语义**：隐藏后按 PID 的 op 全部命中不到它 |
| 2 | **attach 后自杀式强杀** | op4 `yghv_proc.c` 的 TERM 路径加 `KeStackAttachProcess` | 很小 | 无 |
| 3 | **进程创建通知** | `PsSetCreateProcessNotifyRoutineEx` + `CreationStatus = STATUS_ACCESS_DENIED` | 小 | 要配 `yghv_proc_thread_notify_off` 同款的卸载注销（9.608 的 `0xCE` 教训） |
| 4 | **HWID 伪造** | 新 op 面（disk / smbios / gpu / mac） | **大**：四个子系统的查询路径都要 hook，且每家厂商的路径不同 | 独立立项，不与隐形主线混 |
| 5 | **PFN 保护位改写** | op2 的补充模式 | 中：要认真做 `MmPfnDataBase` 派生（不能抄"数第一条 10 字节指令"） | 无 |

### B. 不要拿（6 条）

1. **硬编码偏移**（`functions.cpp:139` 的 `0x30`、`Mem.cpp:403` 的 `0x28`、`Mem.cpp:381` 的 build 表）—— 9.608 之后我们不再回到这张表。
2. **`MmIsAddressValid` 当校验**（`Mem.cpp:1177`）—— 9.608 已经因为它吃过 `0x50`。
3. **`CreateHandleInformation` / `DuplicateHandleInformation` 混用**（`Mem.cpp:1291-1303`）。
4. **白名单无条件 `ALL_ACCESS`**（`Mem.cpp:1305-1310`）。
5. **`DelteProtectionProcess` 的双重释放**（`protect_filter.cpp:120-140`）。
6. （附加）**注册表回调通信 + `VCode != 0` 即放行**（`Main.cpp:365`）—— 它把鉴权门整个拆了。

### C. 不做，但记录

- **SSDT / shadow SSDT hook**：我们在更下面一层，不需要。
- **InfinityHook**：我们已有 VMRUN 出口，ETW 回调是"没有 hypervisor 的人"的替代品。
- **win32k inline hook 12 个导出**：HVCI / 内核 CFG 下代价过高；要用就只补导出调用能覆盖的部分。
- **PTE 逐页改写**：我们已有更完整的实现。

---

## 十九、本文没有做的事

- **没有反汇编任何 `.sys`。** 所以"成品与源码一致"未经证实；
  `CrackerDrv_vmp加壳混淆保护.sys` 6.3 MB 需先脱壳。
- **没有运行任何样本。** 全部结论来自静态阅读。
- **没有把任何代码合入 `YuanGuardHV/`。** 本文不进构建。
- **没有动归档**：`docs/archive/v0.4.2/YUANMOD_HANDOFF_CURRENT.md` 冻结在 9.616（102 条），
  它是已归档的历史，不为一份参考资料改写。

> 临时解包产物在 `D:\yuanguard\.probe\`（`extnew_utf8/SakDriver/` 是可读版本），
> 该目录未跟踪，清理时本文引用会全部失效 —— 这也是本文把关键代码**抄进正文**的原因。
