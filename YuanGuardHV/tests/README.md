# YuanGuardHV 构建期检查

本目录只读源码与链接产物，**不加载驱动、不触碰任何实机路径**。

## 两个运行器（被 `build.bat` 调用）

| 脚本 | 时机 | 为什么分开 |
|---|---|---|
| `run_source_checks.ps1` | 编译**之前** | 这些检查只读源码 |
| `run_map_checks.ps1` | 链接**之后** | 页布局检查要读 `.map`，必须在链接完成后 |

这个拆分是 9.358 换来的：之前是一个运行器在编译前跑，于是 `page_layout_check.ps1`
读到的是**上一次构建**的 `.map` —— 改了四个 guard 全局的对齐，「没有任何变化」。

## 源级检查（`run_source_checks.ps1`）

| 脚本 | 检查什么 |
|---|---|
| `ioctl_parity.ps1` | C 头文件 ↔ PowerShell / Java / JNI 的 IOCTL 编号与常量一致（当前 **C=56 / PS=56 / Java=56**）|
| `command_parity.ps1` | README ↔ 两个客户端的命令一致（当前 **PS=79 / Java=18**）|
| `safety_checks.ps1` | 安全红线（pause-under-lock 作用域、`STATUS_DEVICE_BUSY`、`0x5AA` 命名）|
| `irql_contract_check.ps1` | IRQL 可达性、岛内读区域、不许有「说谎的 `*_bare`」|
| `exit_rip_contract.ps1` | 38 个 `#VMEXIT` case 的 RIP 契约（见下）|
| `ioctl_buffer_size.ps1` | 客户端缓冲覆盖它读的每个偏移 |
| `count_as_extent.ps1` | 未压缩的表不许用「活计数」当扫描上界（见下）|
| `ioctl_output_bounds.ps1` | 每个写回复缓冲的 handler 先测 `out_len` |
| `client_undefined_vars.ps1` | 客户端读到的每个变量名都被赋过值 |
| **`docs_check.ps1`** | **文档门**：相对链接、索引行数、空记录、最新编号、归档份数（见下）|
| **`stub_stack_contract.ps1`** | **桩不许动 RSP**：`Sv206GuestStub` 体内禁 push/pop/call/ret/lea rsp/[rsp]，且必须仍有 `vmmcall`（见下）|
| **`resource_ledger_check.ps1`** | **ARCH-03 owner/phase 元数据台账**：只读 `hv/main.c`（U-02 起另读 `hv/arch/npt_core.c`，仅用于证明两条 NPT 子资源行点名的函数仍存在），验证 **15 行**正式元数据表 `g_res_desc`（owner/class/顺序/回滚顺序：5 个 ENTRANCE 在 8 个 DATA 之前）、获取与回滚站点的运行时 phase 调用（ACQUIRED / QUIESCING / RELEASED）、编译期 `_Static_assert`。U-02（13→15）新增的两行是 **sub-resource**：ARCH-01a reserve 空闲栈与 ARCH-01c reader-epoch 槽在父资源的 guarded 块内拆卸，因此**没有**自己的回滚步骤与 phase 槽（`g_res_phase[]` 仍按 `YGHV_RES_STEP_COUNT=13`），门禁验证的是链接而非分支——parent 必须是真的 step、phase_owner 必须是该 parent、子资源 id 必须 ≥ `YGHV_RES_STEP_COUNT`（`yghv_res_set_phase()` 因而拒写）、任何 phase 调用都不得点名子资源、行内引用的每个标识符必须在 `npt_core.c` 里仍有定义。自检在内存中植入三组缺陷（缺/注释掉 RELEASED；表顺序互换 + ENTRANCE↔DATA 整块互换；子资源 phase 调用 / 断掉 parent 链接 / 点名的生命周期函数已不存在）并要求各自 FAIL，不改源码 |
| **`arch04_metadata_check.ps1`** | **ARCH-04 M5 命令元数据门禁**：只读 `plans/architecture-improvement/m5/command_metadata.json` 与 `control_ioctl.h`/`control_device.c`/`yghv_regchan.h/.c`，核对 63 个 IOCTL 宏/函数号/handler/selector 分支（含 switch_op 的 if_len、fallback/implicit_default/else_branch/op_range/forwarded_other、bit_branch、外部 enum）与 6 个 registry cmd；掩码注释、字符串与 `#if 0` 恒假分支；30+ 条内存变异自测；不改运行时源码、不构建 |
| **`etw_service_source_check.ps1`** | **ARCH-04 M5 phase-2 ETW typed service 源码级门禁（repair-round-2）**：调用 `test_etw_service_model.py --check-source`，读取真实 `yghv_etw_service.h/.c`、`control_device.c`、`yghv_regchan.c`（去注释、按函数/分支内容锚点解析，不依赖行号），断言 service 字段与 QUERY/APPLY/STATS 填充顺序、IOCTL 投影 o[0..7]/info 24-64-32/BAD_REQ fail-closed/mode 映射、registry ETW_QUERY 2 槽与 ETW_APPLY 6 槽/OK↔CALL_FAILED/mode arg0→int32 直传/BAD_REQ fail-closed、无直接 yghv_etw_* 调用；对真实源码文本做 21 个内存变异负自测（交换 o[4]/o[5]、out[4]/out[5]、改 info/reason/mode/fail-closed/直调等）必须全部被捕获；不改源码、不构建 |
| **`hide_service_source_check.ps1`** | **ARCH-04 M5 phase-2 HIDEPAGE typed service 源码级门禁**：调用 `test_hide_service_model.py --check-source`，读取真实 `yghv_hide_service.h/.c`、`yghv_hide.c/.h`、`yghv_xpage.h`、`control_device.c` 的 `yghv_ctl_op_hidepage`、`yghv_regchan.c` 的 `HIDE_PAGE`/`UNHIDE`、`control_ioctl.h`、`yghv_regchan.h` 与 `build.bat` 的 HV_MODULES（去注释、按函数/分支内容锚点解析，不依赖行号），断言 service 字段与 HIDE/UNHIDE/STATS/COUNT 填充顺序、IOCTL 投影 o[0..5]/o[0..2]/o[0..3]/o[0] 与 info 48/24/32/8 及 8-qword 门槛、registry HIDE_PAGE/UNHIDE 仅 2 槽（ok,why）/只经 service 且按字段名取 arg0..arg3=gpa,va,pid,decoy/OK↔CALL_FAILED 映射/BAD_REQ fail-closed、适配器无直接 `yghv_hide_*` 调用、wire op/cmd/reason 数值不变、引擎 ERESOURCE/IRQL 闸门仍在 `yghv_hide.c`；对真实源码文本做 51 个内存变异负自测（交换 o 槽位与 registry out 槽位、info 常量 6/3/4/1 漂移、映射反转/降级 BAD_OP/丢掉 BAD_REQ 守卫、参数按位置对拷、直调引擎、引擎锁/IRQL 闸门移除、wire 常量与 HV_MODULES 漂移等）必须全部被捕获；不改源码、不构建 |
| **`apc_service_source_check.ps1`** | **ARCH-04 M5 phase-2 APC typed service 源码级门禁**：调用 `test_apc_service_model.py --check-source`，读取真实 `yghv_apc_service.h/.c`、`yghv_apc.h/.c`、`control_device.c` 的 `yghv_ctl_op_apc`、`yghv_regchan.c` 的 `YGHV_RC_APC_RUN`、`control_ioctl.h`、`yghv_regchan.h` 与 `build.bat` 的 HV_MODULES（去注释、按函数/分支内容锚点解析，不依赖行号），断言 service 字段（REQ 32B / RSP 88B）与 RUN_FULL/RUN_SIMPLE/STATS 填充顺序、IOCTL RUN 8 qword `o[0..5]`+`o[6]=o[7]=0`/info 64 与 STATS 4 qword/info 32/BAD_REQ→INVALID_PARAMETER 不写 o、registry RUN_SIMPLE 仅 3 槽（out[0]=1/0, out[1]=tid, out[2]=why）/OK↔CALL_FAILED/`(uint32_t)req->arg0` 低 32 位截断不预检/BAD_REQ fail-closed 不增 rejects、适配器无直接 `yghv_apc_run/run_simple/stats` 调用、`yghv_apc.h/.c` SHA-256 未变且引擎闸门/计数点仍在；对真实源码文本做 134 个内存变异负自测（交换 o 槽位与 registry out 槽位、info 常量漂移、映射反转/降级/丢 BAD_REQ 守卫或负 rc 守卫、pid 高位预检、直接调引擎、参数按位置对拷、引擎闸门/计数点移除、wire 常量与 HV_MODULES 漂移等）必须全部被捕获；不改源码、不构建 |
| **`build_default_check.ps1`** | **U-01 构建配置门禁（常驻自测）**：只读 `build.bat` / `run_source_checks.ps1` / `hv/` 源码 / U-01 审计表，断言四件事：①三个默认（`YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）在变量**未设**时被补上，且补在 CFLAGS 组装**之前**（补在之后的默认永远到不了编译器），并确认日志仍打印 `config:` 行使「默认来的」与「环境来的」可分；②非 206 目标在 `tests\run_source_checks.ps1` 之前被拒（`[ERROR]` 文案 + 点名 `YGHV_LEGACY_OPT_IN` + `exit /b 1`），且拒绝位置晚于 206 判断（否则默认构建也会被拒）；③preflight 的每个跳转目标都落在 FI（故障注入）块之前、FI 块内不出现 `YGHV_LEGACY_OPT_IN`、FI 的两处闸门仍各自 `exit /b 1` —— 即 opt-in 不是绕过 FI 的后门；④U-01 审计表按 `basename:line` 覆盖 `hv/` 下全部 20 个条件编译点，且没有一行的首个 token 指向不存在的点（陈旧行）。自测**每次运行都跑**：先要求未改动的真实文件通过（只会失败不算测过），再分别植入「删一行默认」「删拒绝用的 exit」「删掉某个点的全部审计行」三个缺陷，要求各自**因自己的原因**被抓。不改源码、不构建 |
| **`npt_gen_reclaim_check.ps1`** | **U-02 代际回收契约门禁**：只读 `hv/common/npt.h`、`hv/arch/npt_core.c`、`hv/main.c` 与 `plans/architecture-improvement/m2/npt_reserve_gen_model.py`，断言四组**会静默腐烂的契约**：① `npt.h` 仍**声明** ARCH-01a 句柄的 `uint64_t gen`、`YGHV_NPT_READER_SLOTS 256u`、`reader_slots[]`、`reader_epoch`、`retire_epoch`、`npt_retire_reclaim(npt_mgr_t *m)` 与 `npt_split_4k_safe` 的签名，**并且**仍留着说明它们做什么的那几句散文（`idx/page/gen`、`PASSIVE-only`、`Never call from island/VMEXIT`、`ARCH-01a`/`ARCH-01c` 标记）——只有字段没有规则等于没有规则；② `npt_retire_reclaim` 仍以 reader epoch 为判据：claim **前**采样（`min_active <= s->retire_epoch`）、claim **后**复检（`recheck <= s->retire_epoch`）、复检失败时**原子回滚 claim**（`InterlockedExchange64(&s->ctl, c)`），且 `npt_reserve_give_back` / `MmFreeContiguousMemory` **都不早于**这两道判据——判据存在但排在释放之后等于判据不管事；③ `g_res_desc` 仍有两行 NPT sub-resource（`npt_reserve_pool`→`YGHV_RES_RESERVE`、`npt_reader_slots`→`YGHV_RES_NPT`），两个 id 都 ≥ `YGHV_RES_STEP_COUNT`（`yghv_res_set_phase()` 因而拒写）、任何 phase 调用都不得点名它们、两个父步骤仍各走 ACQUIRED/QUIESCING/RELEASED、行数仍等于 `YGHV_RES_COUNT`（表是按常量定长的，删一行照样编译并通过 `_Static_assert`）；④ U02-a 的离线模型文件仍存在且仍带 `--self-test` 入口与 `RESULT=` 判决（**只校验存在性与入口，不重跑模型**——模型是论证，不是测试）。自测**每次运行都跑**：先要求未改动的真实源码零 findings（否则下面三项什么都不能证明），再分三次在内存里植入「删掉 gen 校验那句话」「把 retire_epoch 判据改成 `if (0)`」「删掉 `npt_reader_slots` 台账行」，每项都必须**由自己的规则**抓到。不改源码、不构建、不加载驱动 |
| **`vmexit_route_meta_check.ps1`** | **U-04 VMEXIT 路由/上下文/分类元数据门禁**：只读 `plans/architecture-improvement/m2/vmexit_route_table.json`、`hv/arch/yghv_hv.cpp` 的 `SvHandleVmExit` switch（掩码注释与字符串后按 switch 深度取 case 标签与 fallthrough 组）、`hv/common/svm_defs.h` 与 `hv/arch/yghv_hv.hpp` 的 `#define VMEXIT_*`（按 yghv_hv.cpp 的包含顺序 svm_defs.h → yghv_hv.hpp 解析，别名链与 `(SVM_EXIT_EXCEPTION_BASE + 1)` 这类表达式展开，后定义覆盖前定义），以及 `tests/exit_rip_contract.ps1` 的三张显式清单（只读脚本文本，不 dot-source）。断言：A1 正向 38 行 → 38 个 case 标签；A2 反向 38 个 case → 38 行；A3 每行 `exit_value` / `exit_value_int` / `exit_value_preprocessed` 等于宏值；A4 `rip_class` 是 INJECT / ADVANCE / HOLD 之一且等于三张清单的分类（4 / 3 / 31）；A5 `handler` 非空时是 `Sv*` 名且在该 case 组体的掩码文本里真实被调用（空 handler 必须有 `inline:` 标注的 `inline_handler`）；A6 switch 仍有 `default:` 致命分支。自测每次运行都跑：未改动输入零 findings 作对照，再在 JSON 文本或 C++ 文本的副本里植入 6 个缺陷（删 switch 标签→A1、删表行→A2、改 exit_value→A3、翻 rip_class→A4、改 handler 名→A5、注释掉 default→A6），每个缺陷都必须由自己的规则抓到且不触发邻条规则（7 自测 PASS + 7 真实树 PASS = 14 PASS / 7 自检）。不改源码、不构建、不加载驱动 |

## `docs_check.ps1` —— 文档是这棵树里唯一没有门的东西

十一个检查器全部读**源码**，没有一个读 `docs\`。于是文档成了唯一无人看管的产物，
而它漂移的方式与任何无门产物一样：

```
9.563 实测，INDEX.md 写下当天就有 5 处过期
  最新编号            9.561   vs  交接文档自称 9.562 / 正文末条 9.559
  archive6-11-08  24 份   vs  25 份
  docs\superpowers\  未登记  vs  2 份，且全树没有第二个入口
  9.559 记录          索引标 18 行  vs  只有标题、正文 0 行
  QUICKSTART          同一份文件里 9.537 与 9.558 两个答案
```

**检查的九件事**（只读，不加载驱动、不改变机器状态）：

| # | 检查 | 判据 |
|---|---|---|
| 1 | 链接完整性 | `docs\` 下每个 `](相对路径)` 必须解析得到 |
| 2 | 索引行数 | 每行的数字 == 该记录从标题到下一个标题的真实跨度；**索引标题自称的条数**也必须对 |
| 3 | 空记录 | `#### 9.x` 标题必须有正文（**0 行**才算缺陷，一句话记录是合法的）|
| 4 | 最新编号 | INDEX.md 的最大编号 == 交接文档里**最高记录标题**的编号（不是全文任意数字）|
| 5 | 归档份数 | INDEX.md 印出的份数 == 磁盘上的份数（`archive/*.md` 那一行**非递归**）|
| 6 | 状态块自洽 | 交接文档末尾「本次会话结束时状态」的编号 == 最高记录号 |
| 7 | 镜像哈希 | INDEX 印的哈希 == `bin/yuanguard_hv.sys` 的真实 SHA-256（无文件则 SKIP）|
| 8 | 检查器数量 | README / QUICKSTART 的「N 脚本 / M PASS」== `tests/check_stats.txt`（**两个数都查**）|
| 9 | 目录树份数 | README 里 `hv/` 与 `tests/` 的份数 == 磁盘 |

> 6–9 是 9.583 加的。加之前 1–5 **全绿**，而文档里还有三处错：
> 一份文件跟自己矛盾（正文 9.582 / 末尾状态块 9.564）、
> 一个哈希停在上一代（`90C6E804` vs 实测 `F9A56562`）、
> 一行在任何时刻都不可能正确（写死的 `HEAD`）。
> **检查器全绿不等于文档对** —— 只等于「检查器看的那几处对」。

> 第 4 条改过一次定义。它原来扫全文任意 `9.xxx` 取最大值，于是第 6 条**一出生就是自证的**：
> 状态块里那个数字参与定义了自己要比较的上界。判据纪律的新形态 ——
> **判据的自变量不能包含被判对象。**

**为什么第 2 条最值钱**：索引的全部价值就是它的数字是真的。读者照「18 行」跳，
是在履行文档给出的一个承诺；如果那个承诺从未被测量，他就落在错误的记录上，
并**以为自己读错了文件**。9.559 就是证据 —— 空壳，而索引给它记了 18 行。

**为什么第 5 条不是学究**：9.500 是同一个形状 —— 四条客户端命令从未工作过，
因为每个检查器都读文件的不同部位，没有一个看那个操作数。
**文档里的数字就是那种值：量过是真的，手打的是小说。**

**自检在 `docs_check_selftest.ps1`，不读 `docs_check` 的代码，而是拿它的产物做实验**：
把 **10 个**真缺陷分别种进 `docs\` 的临时副本（索引行数改 999 / 掏空一条记录 /
断一条链接 / 把最新编号改回 9.500 / `archive/*.md` 那行 +1 / 索引标题的条数 +1 /
把状态块改成落后一条 / 造一个 `.sys` 再写错哈希 / README 的 PASS 数写错 /
README 的 `hv/` 份数写错），**每个都必须被抓到**。
未改动的副本必须 PASS，否则下面十条什么都不能证明。

**还有两条反向对照**，都要求「本该通过」的输入保持沉默：

1. 检查器扫链接前会遮掉代码块与行内代码（讲链接语法的散文不是链接），
   而遮罩是一条致盲的路 —— 往行内代码里塞一个指向不存在文件的链接，
   **要求检查器仍然 PASS**。遮罩若吃掉真实区域，这条对照立刻失败。
2. 造一个 `.sys` 并把**正确**的哈希写进 INDEX，**要求 PASS**。
   只测「写错能抓到」是不够的 —— 一个永远报错的检查器也能通过那种测试。

> **第 8 项曾有个更深的缺陷**：它用 `$PSScriptRoot` 找 `check_stats.txt`，
> 也就是**检查器自己所在目录** = 真实仓库。于是无论 `YGHV_DOCS_ROOT` 指向哪个
> 临时副本，它永远拿真文件比真文档，自检种什么谎都通过 ——
> 变异器因此连续三次报「检查在睡觉」，而**是检查器不可测，不是变异器坏了**。
> **一个无法被指向 fixture 的检查，是一个没人能测的检查。**

## `win32_error_names.ps1` —— 一个错误码名字，值一整轮排查

9.582 记下 `protect-page` 返回「`0x490 ERROR_NOT_READY`」，
据此判断「protect 对 mmf 页有独立限制」，然后试了三条路（`config sync 0`、
换 `mmf-hold` 的页、改顺序）全不通。

```
0x490 = 1168 = ERROR_NOT_FOUND      （ERROR_NOT_READY 是 21 / 0x15）
RtlNtStatusToDosError：0xC0000000..0xC0000FFF 里只有 STATUS_NOT_FOUND (0xC0000225) -> 1168
它在 add_page_for_pid 上唯一来源：protect.c:1099「按 pid 查不到目标槽」
=> 根因是缺 set-target，与 mmf 无关；那条路根本没走到解析 VA
```

**错误码不是标签，它是从某一行 `return` 返回的。** 记下它之前先翻译回那一行。

| 要点 | 做法 |
|---|---|
| 名字表 | 由 OS 现场提供（`Win32Exception`），**不硬编码**——否则检查器会和错的文档达成一致 |
| 三种写法 | `0x490 ERROR_X` / `ERROR_X = 0x15` / `0x490 = 1168 = ERROR_X` |
| `[HIST]` | 标了它的行是**引用**不是声明：记录必须能引用自己纠正过的错误，单独计数上报 |
| 致盲守卫 | `checked == 0` 直接 FAIL。跑起来、打印 PASS、一个值没比过，在日志里和「文档没问题」完全一样 |

自检 5 条：2 个真错误必须被抓 + 3 条对照必须沉默（正确配对、`[HIST]` 引用、
以及把所有配对删光时必须报「this check is blind」）。

> **5 个新变异里有 4 个第一次运行都报「那条检查在睡觉」，而四次都是变异器坏了**：
> 懒惰量词从第一个 `## ` 开始匹配（差了 100 KB）、把子匹配的相对偏移拿去索引原文、
> 替换了块里第一个数字而那块开头故意引用旧值、以及分支写反把**正确**哈希种了进去。
> 这与 `docs_check` 存在的理由**是同一个**，只是抬高了一层：
> 一个够不到目标文本的判据，看起来在工作，实际什么也没测。

> 自检第一次跑就暴露了自检自己的缺陷：父进程用 `*>&1 | Out-String` 收子进程输出，
> 但文件头是 `$ErrorActionPreference = 'Stop'`，**子进程的第一条 stderr 记录就终止了收集**，
> 于是四条正确的 mutation 全被报成「failed but not for the reason」。
> **检查器是对的，是取数的那一侧瞎了。** —— 这与 9.486 记录过的「猜出来的窗口，两个方向都会错」同族。

---

## `stub_stack_contract.ps1` —— 把最贵的一次蓝屏钉成规则

真 guest 唯一剩下的方向是「早退之后 `jmp` 进 `Sv206GuestStub`」。这条路上四次蓝屏，
而最贵的一次（9.444，`0x1E STACKPTR_ERROR`，#GP 在 `KiSwapContext` 里）
不是偏移算错，是**在外来栈上做了上下文切换**。

桩的注释一直写着 "the stub never touches the stack"——
**这句话此前没有任何东西在管。它是承诺，不是规则。**

检查方式：切出 `Sv206GuestStub proc ... endp`，在**去掉注释之后**的代码里扫：

```
禁   push / pop / call / ret / leave / enter
禁   add|sub rsp / mov rsp / lea rsp
禁   任何 [rsp ...] 或 [.. sp] 的栈相对访问
```

另外要求桩体内**仍然有 `vmmcall`** —— 一条停止握手看不见的桩，即使"不碰栈"也没有价值。

**判据边界，写在这里**：

```
证明     : 桩不会破坏它进来时的 RSP
不证明   : 跳到桩之后停止握手一定能应答   <- 这是实机问题，也是四次蓝屏那一段
```

绿色的勾**不能**被读成"真 guest 通了"。

**自检**：往桩里种一条 `push rbx`，要求报 `push moves RSP`——不是"抓到就行"。
第一版自检真的报了 "failed but not for the reason"，原因是用 `-match` 去比一个
`List` 的返回，`.Count` 拿到的是字符串长度 `1`。改成 `@(Test-Stub $tmp)` 后正确。

## `count_as_extent.ps1` —— 为什么它存在，以及它为什么被重写

一个表的计数是**在册数量**，不是**数组范围**。数组从不压缩，所以删中间槽会留下洞：

```
装 3 个:  active = [1,1,1]  count = 3
删中间:   active = [1,0,1]  count = 2
扫描 i<n: 只看槽 0、1 -> 槽 2 活着，但永远找不到
```

后果是静默的：第三个断点停止触发，而 `count=2` 与所有列表自洽。

**9.486 第一版是空过的**：它只在计数读取之后 **5 行内**找循环，而真实距离是 18–19 行，
所以一条都没匹配到，却仍打印 `[WARN] ... may be stale` 并 `[PASS]`。
这与 `exit_rip_contract` 第一版「窗口太窄 → 假失败」是同一类错误的两面：
**猜出来的窗口，两个方向都会错。**

9.498 重写后：
- 用**花括号配对**导出函数体，在函数体内任意位置找循环 —— 不再有窗口；
- 计数从不递减的表（append-only）按构造放行（`g_state_obj_count` 就是这种）；
- 匹配不到任何计数读取时**硬失败**，而不是 WARN + PASS；
- **带自检**：把原始缺陷（19 行的原始距离，不是贴着循环的 1 行）种进 `hv\` 的临时副本，
  **要求必须抓到**，然后清理。贴着循环种缺陷会连坏窗口都能抓到，那等于什么都没证明。

**自检第一次真正跑起来就抓到了第四个扫描**：`yghv_bp_on_dr` 仍用 `g_bp_count` 当上界，
9.485 只修了它当时看的三处。已在 9.498 一并修掉。


## `exit_rip_contract.ps1` —— 为什么它存在

`VMEXIT_VMMCALL` 漏写 `Rip = NRip` 很久没人发现，因为它**没有失败模式**：

- 机器正常启动、运行、卸载干净
- 计数器在动，而且动得又快又稳
- 唯一症状是「改参数没效果」

而「改参数没效果」会被读成「这条指令在这个平台上不做事」——
它导致了三轮全错的实验（`hlt`、`pause`、`hlt+pause`），
每一轮都配了一篇看起来扎实的解释。

**没有枚举，就没有发现的机会。** 所以这个检查把 38 个 case 全部归类：

| 类别 | 断言 | 例子 |
|---|---|---|
| **ADVANCE** | 必须写 `StateSaveArea.Rip = NRip` | CPUID / MSR / RDTSC / 25 个指令型 / VMMCALL |
| **INJECT** | 必须注入事件（可直接或经 handler）| NPF / VMRUN / INTR / NMI |
| **HOLD** | **必须不写 RIP** | `#BP` / `#DB` / SHUTDOWN |

`HOLD` 是三类里唯一断言「不写」的第三种，也是最容易搞错的一类：

- `#BP` / `#DB` 是 **trap**，保存的 RIP 已指向下一条；APM 规定
  exception VMEXIT 的 NRIP = **RIP+1（一个字节）**，所以写 `Rip = NRip`
  会让 guest **从指令中间恢复**。这棵树在 9.254 实测过该后果。
- `SHUTDOWN` 根本不 resume（`S206RecordFatal` + `yghv_fail_degrade`），
  问它「注入吗」「推进吗」都是错的问题。

**新增 case 而未分类时，检查器报 `UNCLASSIFIED` 并失败** ——
这正是 `VMMCALL` 当年那个洞的形状。

### 它还有自检

每次构建都会：把 `VMEXIT_VMMCALL` 的 `Rip = NRip` 从**副本**里删掉 →
用本脚本自己跑那个副本 → **要求必须抓到** → 清理。

复用脚本本身（而非重写一份逻辑）是关键：否则自检测的是复制品，
复制品可以和本体一起漂移。

> 写这个检查器的三版都出过错，每次都是「检查器错了、代码是对的」：
> 第一版把「下一个 case」当 body 结尾 → 25 个假失败；
> 第二版只查 body 字面量 → `VMRUN` 假失败；
> 第三版窗口差 17 行 → `SvHandleMsrAccess` 假失败。
> **一个把好树报成坏的检查器比没有更糟**——它会训练人忽略它。

## 运行

```powershell
# 全部源级检查
powershell -NoProfile -ExecutionPolicy Bypass -File run_source_checks.ps1

# 单项
powershell -NoProfile -ExecutionPolicy Bypass -File exit_rip_contract.ps1
```

`build.bat` 会自动跑这两个运行器；任何一项失败都会中止构建。

`run_source_checks.ps1` 当前清单 56 个脚本 / 309 条 PASS / 225 条自检（`scripts=56 passes=309 selftests=225`；两个 docs 检查器只判门、不计入条数；ARCH-04 M5 phase-2 HIDEPAGE 试点新增 `hide_service_source_check.ps1`、APC 试点新增 `apc_service_source_check.ps1`，外部子 op（PROC/INJECT/PT/WIN）源码级校验 13 条、通道契约（鉴权矩阵/生命周期/协议版本）14 条新自测并入 `arch04_metadata_check.ps1`；U-03 收尾新增 `capability_registry_check.ps1`，四组自测 + 六条终判后实测；U-04 收尾新增 `vmexit_route_meta_check.ps1`，7 条自测（对照 + 6 个植入缺陷）+ 7 条真实树判定，计 14 PASS / 7 自检后实测）。
