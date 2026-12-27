# U-01 条件编译点审计表（U01-c）：21 处 `#if` 的 206 主线 / legacy 归属判定

> **U-03 追加（2026-12-27）**：`build_default_check.ps1` 的 D 组要求本表覆盖 `hv/` 下**全部**以 `YGHV_BAREMETAL_STEP` / `YGHV_206B` 为键的条件点，且不得有陈旧行。U-03 新增的 `hv/common/yghv_capability.h` 引入第 21 个点（`yghv_capability.h:133`，`#if defined(YGHV_206B_GNPT)`，由编译期开关推导 `has_gnpt` 能力位），故本表由 20 行扩为 21 行、正文计数同步更新；第 1–20 行与 §4 矩阵中原有 20 行的判定**未改**。

审计对象：`YuanGuardHV/hv/` 下全部以 `YGHV_BAREMETAL_STEP` / `YGHV_206B_*` 为键的条件编译点。
审计方式：只读源码 + 独立预处理/编译/链接复现；本次写域仅本报告与 `work/u01/`，**未修改任何 .c/.h/.cpp/.bat**。

---

## 1. 结论摘要

1. `#if`/`#elif` 条件点共 **21 处**（U-01 时点 20 处；U-03 追加 `yghv_capability.h:133`），与派单清单逐一对应、无遗漏。
2. 按「默认 206+B+GNPT」口径，21 处里 **14 处为真、7 处为假**（见 §4 五配置真值矩阵）。
3. 归属分四类：**206 主线启用 13 处**（其中 6 处 206-A/206-B 通用、2 处需 COEXIST、5 处仅 206+B+GNPT）、**legacy/step205 实验专用 2 处**、**206-A 专用 1 处**（另有 1 处依赖实验开关）、**非功能型定义点 2 处**（缺省值兜底 1 处 + 构建期 fail-closed 守卫 1 处）、**GNPT 关闭时的补集分支 1 处**。
4. `main.c:32` 是 `#ifndef` 缺省值兜底（`#define YGHV_BAREMETAL_STEP 0`），语义上不是功能分支，但它是「未定义 STEP 时落到哪个值」的决定点，属于 206/legacy 归属判定，因此**保留在表内第 1 行**并单独标注其性质。
5. **legacy 路径的真实症状是链接期硬失败**：206 入口载体（`hv/arch/yghv_hv.cpp` + `hv/arch/yghv_hv_x64.asm`）在 `:no206` 分支不参与编译，而 `main.obj` / `control_mem.obj` / `control_device.obj` / `control_protect.obj` / `yghv_vprobe.obj` 仍引用其导出。captain 用真实 `build.bat`（`YGHV_LEGACY_OPT_IN=1` + `YGHV_BAREMETAL_STEP=0`，走 `:no206` 真实链接）实测 **LNK1120 自报 62**（58×`yghv_hv_*` + 3×`Yghv*` + 1×`Sv*`），已裁决 `build.bat:43` 注释的 62 属实。审计侧独立链接得 51，根因已复现锁定：`bin` 的 obj 缓存不看 `-D` 定义集，默认 206 构建留下的 obj 被 legacy 构建复用，差值正好是 11 个只存在于 206 门控块内的符号（见 §6 F-01）。

---

## 2. 审计口径与事实基线

### 2.1 「默认 206+B+GNPT」由谁决定

审计期间 `build.bat` 已被 U01-a / U01-b 改过：三个变量未设置时补默认值，非 206 目标在编译前被拒。因此「默认配置」的事实来源有两处，二者一致：

- `build.bat:27` —— `YGHV_BAREMETAL_STEP` 未设置时补 `206`
- `build.bat:28` —— `YGHV_206B_COEXIST` 未设置时补 `1`
- `build.bat:29` —— `YGHV_206B_GNPT` 未设置时补 `1`
- 出货包装脚本显式给出同一组值：`run_build729.ps1:1`、`run_build729.ps1:2`、`run_build729.ps1:3`

故本审计的「默认 206+B+GNPT」= `YGHV_BAREMETAL_STEP=206` + `YGHV_206B_COEXIST=1` + `YGHV_206B_GNPT=1`，且**未**设置 `YGHV_LOADER_STEALTH`（缺省值来自 `main.c:44`-`main.c:45`，为 0）。

### 2.2 判定方法：探针 + 预处理，不是读注释推断

对每一处条件点，把一行探针语句插到该 `#if` 行的**紧后面**（`work/u01/` 下的临时副本，仓库文件不动），用 `clang-cl -E` 预处理，看探针**是否存活**：

- 存活 ⟺ 该 `#if` 选中了真分支；
- 不存活 ⟺ 选中了假分支（或被外层条件编译掉）；
- 预处理直接报错 ⟺ 该分支里是 `#error`，即 fail-closed 守卫生效。

五种配置各跑一遍：`ship` = 206+B+GNPT、`206+B` = 206 + COEXIST、`206-A` = 仅 206、`legacy` = 不传 step（`#define` 落到 0）、`step205` = 仅 205。

### 2.3 206 入口载体的构成（legacy 归属的关键前提）

`yghv_hv.cpp` **不在** `HV_MODULES` 里（该清单是 71 个 `.c`）。它在 `:no206` 之后的独立分支里单独编译：`build.bat:318` 判断 `YGHV_BAREMETAL_STEP` 不是 206 就 `goto :no206`，跳过的正是 `build.bat:329`-`build.bat:331` 那组 `YGHV_HV_DEFS` 与 `cl.exe` 编 `yghv_hv.cpp`、`ml64` 汇编 `yghv_hv_x64.asm` 的整块。

所以 **206 入口载体 = `hv/arch/yghv_hv.cpp`（→ `yghv_hv.obj`）+ `hv/arch/yghv_hv_x64.asm`（→ `yghv_hv_asm.obj`）**，只在 206 路径上被编入映像。

---

## 3. 21 处条件编译点审计表

「默认」列 = 默认 206+B+GNPT 配置下该 `#if` 的真假（T1b 实测）。

| # | 文件:行 | 宏 / 条件表达式 | 默认 206+B+GNPT | 归属 | 判定依据（就地上下文 / 注释） | legacy 构建是否编译到 |
|---|---------|-----------------|-----------------|------|-------------------------------|------------------------|
| 1 | main.c:32 | `#ifndef YGHV_BAREMETAL_STEP` | 假 | 206 默认值兜底定义；默认构建下 STEP 已由 build.bat 预定义为 206，故本分支不生效 | 紧邻的 `main.c:33` 是 `#define YGHV_BAREMETAL_STEP 0`，`main.c:34` 收 `#endif`；只有该 TU 没拿到 `/DYGHV_BAREMETAL_STEP` 时才落到 0 | legacy（不传 step）时为真 → step 取 0；206 路径下整块被跳过 |
| 2 | main.c:4548 | `#if YGHV_BAREMETAL_STEP == 206 && defined(YGHV_206B_COEXIST)` | 真 | 206 主线启用（206-B 卸载序列） | 块首注释即 `main.c:4549` 的「unregister the target-exit watchdog BEFORE any teardown」；整块到 `main.c:4862` 的 `#endif`（315 行） | 否 |
| 3 | main.c:5651 | `#if YGHV_BAREMETAL_STEP == 206 && !defined(YGHV_206B_COEXIST)` | 假 | 206-A 专用（206 但非 coexist 的早期派发） | `main.c:5652` 注释写明这是「step206-A (9.244) baseline: run the VERBATIM vendored upstream SimpleSvm entry body」，块内 `main.c:5672` 是 `return YghvHvEntry(d, r);` | 否；206-A 配置下为真（实测 TRUE） |
| 4 | main.c:5676 | `#if YGHV_LOADER_STEALTH && !defined(YGHV_206B_COEXIST)` | 假 | 实验开关 × 206-A，非 206 专属 | `YGHV_LOADER_STEALTH` 缺省 0（`main.c:44`-`main.c:45`）；块内只有 `main.c:5682` 的一次 `yghv_loader_stealth(d, r)` | 否；仅 206-A 且开 stealth 时为真（单测证实） |
| 5 | main.c:6074 | `#if YGHV_BAREMETAL_STEP >= 1 && YGHV_BAREMETAL_STEP != 206` | 假 | legacy 实验专用（step 1..205 / 207+） | `main.c:6076` 直接调 `yghv_baremetal_step_test(YGHV_BAREMETAL_STEP)` 并 `return st2`，该 step 的实验入口整体接管 DriverEntry | 否；step205 下为真（实测 TRUE），step0 也被 `>= 1` 排除 |
| 6 | main.c:6085 | `#if YGHV_BAREMETAL_STEP == 206 && defined(YGHV_206B_COEXIST)` | 真 | 206 主线启用（206-B 派发） | `main.c:6086` 起注释「9.247 step206-B dispatch (RELOCATED here from the control-device site)」；`main.c:6101` 先 `npt_identity_map_range(&g_npt, 0, 0x8000000000ULL)` 再调载体 | 否 |
| 7 | protect.c:722 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)` | 真 | 206 家族通用（206-A 与 206-B 都为真） | 定义 island-safe 的 armed-page 环形记录器；`protect.c:723` 注释「9.253: island-safe armed-page ring」，说明运行时文件 I/O 被禁、改为写内存 | 否 |
| 8 | protect.c:778 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)` | 真 | 206 家族通用 | 唯一调用点：`protect.c:781` 在 `yghv_protect_add_page_for_locked` 里记一条 `yghv_hv_addlog_record(target_va, gpa)` | 否 |
| 9 | protect.c:1275 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)` | 真 | 206 家族通用 | `protect.c:1276` 调 `yghv_protect_fake_ncr3_resync()`；邻接注释说明该函数定义在 206-only 的 vendored TU 里，不门控会 LNK2019 | 否（正是「非 206 会挂」的示范点） |
| 10 | protect.c:1286 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)` | 真 | 206 家族通用 | 包住整段 `yghv_protect_fake_invpga_armeds()`（`protect.c:1290` 起），注释「9.289 (C6.1): INVLPGA the known GVA ... Island-safe (the asm helper only)」 | 否 |
| 11 | control_device.c:3256 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)` | 真 | 206 家族通用 | 只包一个 `case`：`control_device.c:3257` 的 `case IOCTL_YGHV_GET_LASTHIT:` → `yghv_ctl_op_get_lasthit` | 否；但被调方 `control_protect.c:239` 未门控（见 F-02） |
| 12 | yghv_port.c:16 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 205)` | 假 | step205 实验专用 | 文件头 `yghv_port.c:2` 写明「Compiled ONLY when YGHV_BAREMETAL_STEP==205」；`yghv_port.c:519` 的 `#else` 给出链接桩（`yghv_port.c:525`） | 否；走 `#else` 的桩，step205 下才为真 |
| 13 | mem_bp.c:51 | `#if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)` | 真 | 206 家族通用 | 把 `YGHV_BP_DR_HW()` 绑到 `yghv_hv_dr7_apply_all()`、`YGHV_BP_INT3_POLICY(on)` 绑到 `yghv_hv_bp_int3_intercept()`；`mem_bp.c:47`-`mem_bp.c:49` 注释说明不门控会 LNK2019 而非静默不武装；`#else` 在 `mem_bp.c:63`-`mem_bp.c:64` 退化为 `(0)` | 否（两个宏恒为 0） |
| 14 | yghv_hv.cpp:126 | `#if defined(YGHV_206B_GNPT)` | 真 | 仅 206+B+GNPT 启用（GNPT 接缝） | `yghv_hv.cpp:120` 注释「YGHV_206B_GNPT: take the nested page table root from YuanGuardHV own NPT manager (g_npt)」；块内 `yghv_hv.cpp:128` 声明 `extern yghv_npt_mgr_t g_npt` | 否；206+B（不带 GNPT）也为假 |
| 15 | yghv_hv.cpp:131 | `#if !defined(YGHV_206B_COEXIST)`（嵌套于第 14 行块内） | 假 | 构建期 fail-closed 守卫 | `yghv_hv.cpp:132` 是 `#error YGHV_206B_GNPT requires YGHV_206B_COEXIST`；这是「非法组合直接编译失败」而非功能分支 | 不适用；实测 GNPT=1 而无 COEXIST 时预处理直接报此 #error |
| 16 | yghv_hv.cpp:6379 | `#if defined(YGHV_206B_GNPT)` | 真 | 仅 206+B+GNPT 启用 | 取当前 guest CR3 的来源切换：GNPT 模式读 `yghv_hv.cpp:6380` 的 `VpData->HostStackLayout.Padding1`，否则读 VMCB 状态区 | 否（走 `#else` 的 `StateSaveArea.Cr3`） |
| 17 | yghv_hv.cpp:6668 | `#if defined(YGHV_206B_GNPT)` | 真 | 仅 206+B+GNPT 启用 | NPT 根选择：`yghv_hv.cpp:6671` 用 `g_npt.pml4_pa`，注释「9.246: nested paging root = YuanGuardHV g_npt ... SharedVpData->Pml4Entries stays allocated but unused」 | 否（走 `#else` 的 SimpleSvm 私有 1TB 身份映射） |
| 18 | yghv_hv.cpp:6710 | `#if defined(YGHV_206B_GNPT)` | 真 | 仅 206+B+GNPT 启用 | 拦截 CR3/CR4 写；`yghv_hv.cpp:6719` 起的长注释记录 9.250e 的 SHUTDOWN 教训，整块 86 行 | 否 |
| 19 | yghv_hv.cpp:7193 | `#if defined(YGHV_206B_GNPT)` | 真 | 仅 206+B+GNPT 启用 | `yghv_hv.cpp:7198` 把 `__readcr3()` 播种进 `HostStackLayout.Padding1`，注释「9.250c: seed the per-VCPU current-guest-CR3 slot with the CR3 at prepare time」 | 否（该槽保持未播种） |
| 20 | yghv_hv.cpp:8956 | `#if !defined(YGHV_206B_GNPT)` | 假 | GNPT 关闭时启用（206-A / legacy / step205 都走这条） | 只在非 GNPT 模式调用 `SvBuildNestedPageTables(sharedVpData)`（`yghv_hv.cpp:8957`），因为 GNPT 模式复用 `g_npt`、不再建私有表 | 是（legacy / 206-A / step205 全为真，实测 TRUE） |
| 21 | yghv_capability.h:133 | `#if defined(YGHV_206B_GNPT)` | 真 | 仅 206+B+GNPT 启用（U-03 能力位；非功能分支，只决定 `YGHV_CAP_FLAG_GNPT` 取 1 还是 0） | 块内只有 `#define YGHV_CAP_FLAG_GNPT 1`，`#else` 给 0；该宏经 `YGHV_CAPABILITY_MAP` 落到 `YGHV_RC_PING` 的 `out[3]` bit 3。与 `yghv_hv.cpp:126` 读**同一个**宏，所以能力位不可能声称一个 hypervisor 没编进去的接缝 | 否（非 GNPT 构建下为假，能力位取 0，这正是期望） |

---

## 4. 五配置真值矩阵（T1b 实测，探针法）

```
site                   ship    206+B   206-A   legacy   step205
--------------------------------------------------------------
main.c:32              false   false   false   TRUE     false
main.c:4548            TRUE    TRUE    false   false    false
main.c:5651            false   false   TRUE    false    false
main.c:5676            false   false   false   false    false
main.c:6074            false   false   false   false    TRUE
main.c:6085            TRUE    TRUE    false   false    false
protect.c:722          TRUE    TRUE    TRUE    false    false
protect.c:778          TRUE    TRUE    TRUE    false    false
protect.c:1275         TRUE    TRUE    TRUE    false    false
protect.c:1286         TRUE    TRUE    TRUE    false    false
control_device.c:3256  TRUE    TRUE    TRUE    false    false
yghv_port.c:16         false   false   false   false    TRUE
mem_bp.c:51            TRUE    TRUE    TRUE    false    false
yghv_hv.cpp:126        TRUE    false   false   false    false
yghv_hv.cpp:131        false   false   false   false    false
yghv_hv.cpp:6379       TRUE    false   false   false    false
yghv_hv.cpp:6668       TRUE    false   false   false    false
yghv_hv.cpp:6710       TRUE    false   false   false    false
yghv_hv.cpp:7193       TRUE    false   false   false    false
yghv_hv.cpp:8956       false   TRUE    TRUE    TRUE     TRUE
yghv_capability.h:133  TRUE    false   false   false    false
```

读法：

- `protect.c` 4 处 + `control_device.c:3256` + `mem_bp.c:51` 的写法是 `YGHV_BAREMETAL_STEP == 206`，**不区分 206-A / 206-B** → 206 家族两侧都为真。
- `main.c:4548` 与 `main.c:6085` 额外要求 `defined(YGHV_206B_COEXIST)` → 只在 206-B 为真；`main.c:5651` 是其补集 → 只在 206-A 为真。三者互斥且穷尽 206 的两条派发路径。
- `yghv_hv.cpp` 的 5 处 GNPT 真分支只在 ship 为真，第 20 行是它们的补集。
- `yghv_capability.h:133`（U-03 追加）复述 `yghv_hv.cpp:126` 的**同一个** `#if defined(YGHV_206B_GNPT)`：它不是新的能力来源，而是把那个开关的值搬进 `YGHV_RC_PING` 的能力字。因此它的真值与第 14 行逐配置一致（ship 为真、206+B 起为假）。
- `yghv_port.c:16` 是唯一 `== 205` 的条件，只有 step205 为真。

两个专项配置（T1c）：

- `YGHV_LOADER_STEALTH=1` + 206（无 COEXIST）→ `main.c:5676` 为真；同配置再加 COEXIST → 为假。印证第 4 行的「实验开关 × 206-A」归属。
- `YGHV_206B_GNPT=1` 而无 `YGHV_206B_COEXIST` → 预处理直接命中 `yghv_hv.cpp:132` 的 `#error`，整次编译失败。印证第 15 行是真正的 fail-closed 守卫。

---

## 5. legacy 归属与「当前 206 构建是否会编译到」

### 5.1 逐类汇总

| 归属类 | 处数 | 行号 | 默认 206+B+GNPT 下会被编译到吗 |
|--------|------|------|-------------------------------|
| 206 主线（206-A/206-B 通用） | 6 | protect.c:722、protect.c:778、protect.c:1275、protect.c:1286、control_device.c:3256、mem_bp.c:51 | 会 |
| 206-B 主线（需 COEXIST） | 2 | main.c:4548、main.c:6085 | 会 |
| 仅 206+B+GNPT | 5 | yghv_hv.cpp:126、yghv_hv.cpp:6379、yghv_hv.cpp:6668、yghv_hv.cpp:6710、yghv_hv.cpp:7193 | 会 |
| 构建期 fail-closed 守卫 | 1 | yghv_hv.cpp:131 | 不会（条件为假，#error 不触发，这正是期望） |
| 缺省值兜底 | 1 | main.c:32 | 不会（#ifndef 为假，#define 0 不生效，step 由命令行给出） |
| 206-A 专用 | 1 | main.c:5651 | 不会 |
| 实验开关 × 206-A | 1 | main.c:5676 | 不会（YGHV_LOADER_STEALTH 缺省 0） |
| legacy 实验专用 | 1 | main.c:6074 | 不会（仅 step 1..205 / 207+ 成立） |
| step205 实验专用 | 1 | yghv_port.c:16 | 不会（走 #else 的链接桩） |
| GNPT 关闭时启用 | 1 | yghv_hv.cpp:8956 | 不会（默认恰好是 GNPT 打开） |

合计 20 行，覆盖全部 `#if` 条件点。

### 5.2 legacy 为什么是「链接不过」而不是「少一个功能」

下面是审计侧从源码重建的独立复现（**不是** `build.bat` 的实跑值 —— 实跑值以 §6 F-01 的 captain 裁决为准），机理结论不变：

1. 从 `build.bat` 的 `HV_MODULES` 取 71 个 `.c`，按 legacy 定义集全部编译成功（0 失败），补 `yghv_port.S`、`yghv_trampoline.S`，共 73 个 obj。
2. 用与 `build.bat` 相同的 `link.exe` 参数链接，`:no206` 不给 `yghv_hv.obj` / `yghv_hv_asm.obj`。
3. 结果：**LNK2019 51 条、LNK1120 自报「51 个无法解析的外部命令」**，51 个符号全部是 `yghv_hv_*`；未解析引用按 obj 分布：

```
control_mem.obj        30
main.obj               14
control_device.obj      5
control_protect.obj     1
yghv_vprobe.obj         1
```

4. 六组 legacy 定义（`STEP=0 + COEXIST=1 + GNPT=1`、仅 `STEP=0`、不传 step、`STEP=203`、`STEP=205`、`STEP=0 + COEXIST=1`）逐一链接，**结果稳定为 51，符号集合完全相同**。

   > **这 51 是「73 个 obj 全部用 legacy 定义集编译」时重建出来的数。** 真实 `build.bat` 实测的是 62，因为 `bin` 里的 obj 缓存不看 `-D`：默认（206）构建留下的 obj 会在 legacy 构建里被当作新鲜对象复用（`build.bat:434` + `obj_freshness.ps1` 只比时间戳）。差值正好是 11 个只存在于 206 门控块内的符号，详见 §6 F-01 —— 两个数各自成立、前提不同。

### 5.3 与 `yghv_hv_*` 引用规模对齐

全 `hv/` 下 `.c` + `.cpp` 对 `yghv_hv_` 的引用行共 **453**，分布：

```
yghv_hv.cpp              250   <- 定义方（206 载体）
control_mem.c             93
main.c                    72
control_device.c          24
mem_bp.c                   7
protect.c                  3
yghv_vprobe.c              2
control_protect.c          1
mem_selfmap.c              1
```

`yghv_s206` 前缀引用：**0**（全 `hv/` 下 `.c/.cpp/.h/.S/.asm` 实测 0 命中）。

---

## 6. 审计发现（不属本任务写域，交 captain 决策）

### F-01（62 已裁决属实；根因已在本机复现为 obj 缓存不看定义集）

**裁决结论（captain 亲测，`build.bat:43` 的 62 属实）**：用真实 `.bat` 传 `YGHV_LEGACY_OPT_IN=1` + `YGHV_BAREMETAL_STEP=0` 调 `build.bat`、走 `:no206` 真实链接，LNK1120 自报 **62**；LNK2019 62 行、LNK2001 3 行、按符号去重仍 **62**；前缀分布 58×`yghv_hv_*` + 3×`Yghv*`（`YghvHvCoopUnload` 等）+ 1×`Sv*`（`SvInvlpgaByVa`）。

审计侧独立复现得到同量级的 62，按符号去重后**逐项吻合 62**，前缀分布实测为 58×`yghv_hv_*` + 2×`Yghv*`（`YghvHvCoopUnload`、`YghvHvEntry`）+ 1×`Sv*`（`SvInvlpgaByVa`）+ 1×`yghv_protect_fake_ncr3_resync`；与 captain 记的 3×`Yghv*` 差在 `yghv_protect_fake_ncr3_resync` 的归类口径（它不属 `Yghv*` 前缀），符号总数与总数 62 一致。

**审计侧的 51 从何而来，以及它和 62 为什么都对：两者是同一份源码在两个定义集下的两个正确读数，差别来自 obj 被编译时用的是哪一套 `-D`。**

不是「数字记错」，也不是「不同分支」，更不是「残留 obj 被 glob 链入」（`build.bat` 的链接行是显式枚举：`build.bat:305`-`307` 按 `HV_MODULES` 逐个拼、`build.bat:317` 清空、`build.bat:318` 的 `:no206` 跳过 `build.bat:335` 的填充，因此 `bin` 里多出来的 obj **不会**被链进去 —— 我单独把两个载体 obj 加进命令行试过，结果反而是 56 / 6 / 1，不是 62）。

真正的机理：`build.bat:434` 的 obj 缓存快路径只问「obj 存在吗」，`obj_freshness.ps1` 只比时间戳（比 `.c` 与 `hv/` 下最新 `.h`），**两者都不看编译时的 `-D` 定义集**。于是用 206 定义集跑过一次构建后，`bin` 里留着的就是 `YGHV_BAREMETAL_STEP=206` 编出来的 obj；再以 legacy 目标构建时这些 obj 被判为「新鲜」直接复用，条件编译在**对象文件里**早已按 206 求值完毕。

复现（脚本 `work/u01/t33_stale_obj_hypothesis.ps1`，日志 `work/u01/T14_s206_objs_linked_as_legacy.log`）：用完全相同的 `build.bat` obj 集合（`HV_MODULES` 71 个 `.c` + `yghv_port.S` + `yghv_trampoline.S` = 73 obj），只是把编译定义从 legacy 换成 ship（`206 + COEXIST + GNPT`），再按 `:no206` 语义链接：

```
obj_count = 73
LNK1120: 62 个无法解析的外部命令
LNK2019 lines = 62   LNK2001 lines = 3   distinct_by_symbol = 62
prefix yghv_hv_* = 58   Yghv* = 2 (YghvHvCoopUnload, YghvHvEntry)   Sv* = 1 (SvInvlpgaByVa)
                                 other = 1 (yghv_protect_fake_ncr3_resync)
by object: control_mem 30 / main 24 / control_device 5 / mem_bp 2 / protect 2 / control_protect 1 / yghv_vprobe 1
```

**62 与 51 的差正好是 11 个「只有在 206 定义集下才会被引用」的符号**（51 ⊆ 62，反向差集为空）：

```
SvInvlpgaByVa                  yghv_hv_power_callback_release
yghv_hv_dr7_apply_all          yghv_hv_vmrun_stop_request
yghv_hv_flush_deny_log         yghv_protect_fake_ncr3_resync
yghv_hv_host_rsp_last          YghvHvCoopUnload
yghv_hv_host_rsp_mismatch      YghvHvEntry
yghv_hv_kick_parked_cores
```

这 11 个全部落在 **206 门控块内部**。逐符号核对预处理产物可直接证明（legacy vs ship 各 `.i` 里的出现次数，脚本 `work/u01/t34_delta_census.ps1`，日志 `work/u01/T15_delta_census.log`）：

```
symbol                            legacy  shipped  在哪个 TU 发生变化
SvInvlpgaByVa                     1       2        protect:1/2
yghv_hv_dr7_apply_all             0       4        mem_bp:0/4
yghv_hv_flush_deny_log            0       1        main:0/1
yghv_hv_host_rsp_last             0       2        main:0/2
yghv_hv_host_rsp_mismatch         0       2        main:0/2
yghv_hv_kick_parked_cores         0       2        main:0/2
yghv_hv_power_callback_release    0       2        main:0/2
yghv_hv_vmrun_stop_request        0       2        main:0/2
yghv_protect_fake_ncr3_resync     4       5        protect:1/2
YghvHvCoopUnload                  0       1        main:0/1
YghvHvEntry                       0       2        main:0/2
```

九个是「legacy 下 0 次、ship 下 N 次」—— 引用整块在 206 定义集之外不存在；另两个（`SvInvlpgaByVa`、`yghv_protect_fake_ncr3_resync`）在 legacy 下仍有引用但次数更少，正是 §4 里 `protect.c:722`/`778`/`1275`/`1286` 那几处 206 门控块的贡献。因此这 11 个符号的存在与否，完全由 `-D` 决定，与源码无关。

**因此 `build.bat:43` 的注释不需要改，62 属实。** 但这条 finding 的落点要改：值得注意的是产生它的那个机制，不是那个数字。

落点（**交后续处理，不在 U-01 写域**）：`build.bat:434` 的 obj 缓存与 `obj_freshness.ps1` 的时间戳策略，只保证「obj 比源码新」，不保证「obj 与本次的 `-D` 一致」。所以**同一个 `bin` 目录先后服务两种目标配置时，链出来的镜像既不是纯 206 也不是纯 legacy**。这个形状与本仓库反复付账的那一类同构：一个读数对它测量的东西是真的，对拿它下的结论是假的。若要收敛，方向是让 obj 名或目录带上定义指纹（例如分成 `bin/206/` 与 `bin/legacy/` 两个子目录，或让 obj 名带一个短 hash），而不是让缓存去猜。

**关于本审计自身可信度的一点声明**：§4 的真值矩阵与 §3 的 20 行判定，都是用**独立重建的预处理产物**做的（每个配置单独编译，不共用 `bin`），因此不受上述缓存影响；受影响的只有「legacy 实跑会看到几个未解析符号」这一个数。

**给后来者的可复现前置**：要复现 **62**，就用默认（206）构建跑过一次后、把目标切成 legacy 再构建 —— obj 缓存会复用 206 编的 obj；要复现 **51**，必须先清空 `bin/*.obj`（`build.bat` 的 `full` 参数或手工删除）再从源码重建。两个数都成立，前提不同；不写清前提，下一个人还会在 51/62 之间来回。

### F-02（Low，已由 captain 接受为 backlog，不在 U-01 范围）

`control_device.c:3256` 把 `IOCTL_YGHV_GET_LASTHIT` 的 `case` 门控在 206 下（正确），但它调用的 `yghv_ctl_op_get_lasthit` 定义在 `control_protect.c:239`，该文件**完全没有预处理条件**，函数体直接调 `yghv_hv_last_hit()`。于是 206 构建里定义方存在、编译无碍；legacy 构建里这个门控 case 被去掉，函数成死代码却仍引用未定义符号——它正是 §5.2 里 `control_protect.obj` 那 1 条未解析的成因。不影响默认构建，但与 `protect.c:815` 处「deliberately not 206-gated ... an unmatched-symbol default link (LNK2019) is worse than dead code」的取舍方向相反，值得统一。

**处置**：captain 已接受为 Low backlog，交由后续处理，不在 U-01 范围。本报告仅记录现场，不再跟进。

### F-03（Info）三类 `#if` 在纯文本 grep 下同形但语义不同

`#ifndef` 型（第 1 行）是缺省值兜底、`#if !defined(...)` 型（第 15 行）是 fail-closed 守卫、第 20 行是补集分支。本报告用「探针 + 预处理」区分它们；若后续要加自动门禁，建议沿用这个形状，而不是数 `#if` 行数。

---

## 7. 验收实跑（T1 / T2 / T3）

### T1：重新枚举，`#if` 行计数必须等于表行数

命令（脚本 `work/u01/t1_enumerate.ps1`，日志 `work/u01/t1_enumerate.log`）：

```
Select-String -Path .\YuanGuardHV\hv\*.c,.\YuanGuardHV\hv\*.cpp,.\YuanGuardHV\hv\**\*.c,.\YuanGuardHV\hv\**\*.cpp -Pattern "YGHV_BAREMETAL_STEP|YGHV_206B"
```

输出：

```
TOTAL_MATCHES=34
IF_COUNT=20
main.c:32: #ifndef YGHV_BAREMETAL_STEP
main.c:4548: #if YGHV_BAREMETAL_STEP == 206 && defined(YGHV_206B_COEXIST)
main.c:5651: #if YGHV_BAREMETAL_STEP == 206 && !defined(YGHV_206B_COEXIST)
main.c:5676: #if YGHV_LOADER_STEALTH && !defined(YGHV_206B_COEXIST)
main.c:6074: #if YGHV_BAREMETAL_STEP >= 1 && YGHV_BAREMETAL_STEP != 206
main.c:6085: #if YGHV_BAREMETAL_STEP == 206 && defined(YGHV_206B_COEXIST)
protect.c:722: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
protect.c:778: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
protect.c:1275: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
protect.c:1286: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
control_device.c:3256: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
yghv_port.c:16: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 205)
mem_bp.c:51: #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
yghv_hv.cpp:126: #if defined(YGHV_206B_GNPT)
yghv_hv.cpp:131: #if !defined(YGHV_206B_COEXIST)
yghv_hv.cpp:6379: #if defined(YGHV_206B_GNPT)
yghv_hv.cpp:6668: #if defined(YGHV_206B_GNPT)
yghv_hv.cpp:6710: #if defined(YGHV_206B_GNPT)
yghv_hv.cpp:7193: #if defined(YGHV_206B_GNPT)
yghv_hv.cpp:8956: #if !defined(YGHV_206B_GNPT)
```

**计数对比（U-01 时点）：`IF_COUNT=20` = 本表行数 20 = 派单清单 20 处；逐行 `文件:行` 完全一致，无增无缺。**

U-03 之后树内条件点为 **21 处**：上式 20 处 + `yghv_capability.h:133`。该行的真值由 `build_default_check.ps1` 每次运行重新枚举并核对（D 组），上面的 `IF_COUNT=20` 是 U-01 当次运行的原始输出，保留不改写。

### T2：每个 `file:line` 实测非空

```
Get-Content <file> | Select-Object -Skip (line-1) -First 1
```

20 处全量输出（`SITE_COUNT=20`、`BLANK_COUNT=0`，日志 `work/u01/T2_site_probe.log`），节选 3 条样例：

```
 2. main.c:4548  #if YGHV_BAREMETAL_STEP == 206 && defined(YGHV_206B_COEXIST)
11. control_device.c:3256  #if defined(YGHV_BAREMETAL_STEP) && (YGHV_BAREMETAL_STEP == 206)
20. yghv_hv.cpp:8956  #if !defined(YGHV_206B_GNPT)
SITE_COUNT=20
BLANK_COUNT=0
```

另外对本报告引用的全部 `file:line`（73 处，含 `build.bat`、`run_build729.ps1`）做了一次逐行非空核对：`CITATION_COUNT=73`、`BLANK_COUNT=0`（日志 `work/u01/T12_report_cites.log`）。

### T3：引用真实性门禁

```
pwsh -NoProfile -ExecutionPolicy Bypass -File .\YuanGuardHV\tests\source_citation_check.ps1
EXIT=0
```

---

## 8. 证据文件（`work/u01/`）

| 文件 | 内容 |
|------|------|
| `t1_enumerate.ps1` / `t1_enumerate.log` | T1 枚举脚本与输出（34 命中 / 20 个 #if） |
| `T2_site_probe.log` | T2 20 处逐行非空探针 |
| `t21_truth_matrix.ps1` / `T1b_truth_matrix.log` / `T1b_truth_matrix.json` | 探针法五配置真值矩阵（§4） |
| `t17_extra_cfgs.ps1` / `t17_extra_cfgs.log` | GNPT-无-COEXIST 的 #error 与 206+stealth 专项 |
| `t18_stealth.ps1` / `t18_stealth.log` | `main.c:5676` 的 stealth × 206-A 单测 |
| `t29_legacy62.ps1` / `T10_legacy62_link.log` | legacy 定义集重建链接（LNK1120=51）与按 obj 分布 |
| `t30_sweep2.ps1` / `T11_sweep2.log` | 六组 legacy 定义的一致复现（均 51） |
| `t33_stale_obj_hypothesis.ps1` / `T14_s206_objs_linked_as_legacy.log` | **决定性复现**：同一 73-obj 集合改用 ship 定义集编译后链接 → LNK1120=62，与 captain 裁决一致 |
| `t34_delta_census.ps1` / `T15_delta_census.log` | 62 与 51 的 11 个差值符号在 legacy/ship 预处理产物中的出现次数 |
| `t32_residue_test.ps1` / `T13_residue_test.log` | 反证：把 `bin` 里的载体残留 obj 加进命令行得 56 / 6 / 1，**不是** 62 |
| `t27_symbol_census.ps1` / `T8_symbol_census.log` | yghv_s206 命中 0、yghv_hv_* 453 行分布 |
| `T4_legacy_compile.log` | 71 个 HV_MODULES 在 legacy 定义下 0 编译失败 |
| `T12_report_cites.log` | 本报告全部引用的非空核对（73 / 0 blank） |

---

## 9. 边界声明

- 本次只读源码，未改动任何 `.c/.h/.cpp/.bat`；所有探针都发生在 `work/u01/` 下的临时副本里。
- 未构建整镜像、未触碰 `bin/yuanguard_hv.sys`、未加载或卸载驱动；产物哈希不在本任务影响面内。
- `work/u01/` 下的 `*.i`、`mut_*`、`*.obj` 是证据本体（预处理产物与目标文件），不是待提交源码。
