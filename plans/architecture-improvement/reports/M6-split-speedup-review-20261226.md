# M6 拆分 + 极致提速 独立第二方静态复审

- 日期：2026-12-26（本地）；角色：m6-review（独立第二方静态复审，review-only）。
- 复审范围：只读检查 git diff HEAD（6c022807e06370382afa469e0258fab1cf0e67f6）与 untracked 新文件；复跑既有只读门禁 run_source_checks.ps1、source_citation_check.ps1、docs_check.ps1、tools/verify_artifact.ps1 -DeployCheck。**未修改任何源码、构建脚本、部署件或文档**；只写本报告；未跑 build.bat、未运行 work/device-arch04/run.ps1 / ctlstop.ps1、未加载/卸载驱动、未执行任何改变机器状态的命令。
- 证据类别：静态源码核对 + git diff 核对 + 门禁复跑输出 + %TEMP% 缓存条目直接读取 + PowerShell 5.1/7.4 行为实测。**未编译、未实机、未做运行时验证**（本任务禁跑 build.bat 与驱动脚本）；本报告不判断保留/回退，只给代码与静态证据的复审 verdict。
- 纪律：已加载并遵循 verification-before-completion 与 receiving-code-review 技能；所有结论均附本复审亲自跑出的命令输出行，不使用应该/大概/看起来。

## 1. 结论摘要

- **verdict：NEEDS-REVISION**。M6 拆分本身（保护域三文件、control 域两文件、trace 迁移）经逐符号核对保真良好；但门禁复跑**未复现基线口径**（实测 257/196 且 [FAIL]x4，基线称 264/203 [FAIL]=0），且极致提速引入的三类机制性缺口（增量编译 .h 盲区、缓存键覆盖缺口、缓存写入语义缺陷）会产出假绿，必须修复后再合入。
- 最危险三处（详见 §10）：① build.bat 增量编译只比 .c/.obj 时间戳，.h-only 改动漏编译——旧 .obj 链进新镜像，所有门禁仍然全绿；② 六个结果缓存的键均漏掉被读输入（根 docs/、README.md、check_stats、bin 镜像、HEAD/dirty），实测已产生同一棵树上 standalone docs_check exit=0 与 run_source_checks 二遍 exit=1 的自相矛盾；③ run.ps1/ctlstop.ps1 的 -Parallel 无 PS 版本守卫，powershell 5.1 下探针静默失效（$probeResults=null），排障现场最需要探针时恰是失效时。
- 复审问题 A~G 逐条回答见 §3~§9：A 基本成立（两处 static/extern 不一致为 F-06/F-07）；B 成立（F-01）；C 成立且比交接口径更严重（F-02/F-03/F-04）；D 成立（F-05）；E 成立（P3 已完全回退）；F 成立（HV_MODULES 齐全、正则放宽不过宽）；G 见 §10。

## 2. 门禁复跑结果（本复审亲自执行）

| 门禁 | 命令 | 结果行 | 判定 |
|---|---|---|---|
| run_source_checks.ps1 | `$env:YGHV_CHECK_STATS='D:\yuanguard\work\m5arch04\phase2-channel\verify\check_stats.txt'; powershell -NoProfile -ExecutionPolicy Bypass -File tests/run_source_checks.ps1` | `source hash: 9042cbc364a197e2... (365 files)` / `cache: 52 hit, 0 miss (0 to run)` / `check stats: scripts=52 passes=257 selftests=196` / `[FAIL] README.md claims 264 PASS for 52 scripts, check_stats.txt says 257`（x3）/ `[FAIL] docs/archive/v0.4.3/QUICKSTART.md claims 264 PASS...` / `docs_check: 4 documentation inconsistency(ies)` / `1 source check(s) failed` / **exit=1**（连跑两次一致） | **FAIL**（与基线 [FAIL]=0 矛盾，见 F-02） |
| source_citation_check.ps1 | `powershell -NoProfile -ExecutionPolicy Bypass -File tests/source_citation_check.ps1` | `[PASS] citations: every source citation points at a real, non-blank line` + 6 条 self-test [PASS] / `source_citation self-test: 2 planted citation defects caught, 4 controls silent` / **exit=0** | PASS |
| docs_check.ps1 | `powershell -NoProfile -ExecutionPolicy Bypass -File tests/docs_check.ps1` | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` / **exit=0** | PASS（但与上表 run_source_checks 二遍矛盾，见 F-02/F-03） |
| verify_artifact.ps1 -DeployCheck | `powershell -NoProfile -ExecutionPolicy Bypass -File tools/verify_artifact.ps1 -DeployCheck` | `artifact manifest written: D:\yuanguard\YuanGuardHV\bin\artifact_manifest.json` / `image sha256=36B23BA9FD35675B1EED192A1BAF1FA4720620006D48397D362FFB9D312B5516 size=339840 sig=UnknownError signer=CN=YuanGuardHV Test` / **exit=0** | PASS（deployed == bin == 36B23BA9...；sig=UnknownError 为 Get-AuthenticodeSignature 在本环境的状态，非签名缺失） |

产物溯源（Get-FileHash 亲自计算）：`bin/yuanguard_hv.sys` == `C:\yghv_pa.sys` == SHA-256 `36B23BA9FD35675B1EED192A1BAF1FA4720620006D48397D362FFB9D312B5516` / 339,840 字节，与基线一致。manifest 内 `source_commit=6c022807e06370382afa469e0258fab1cf0e67f6`、`tracked_dirty_count=31`，与当前 git 状态（31 个 tracked 修改文件）一致。

## 3. A 拆分保真逐点核对

### 3.1 逐符号核对结果（全部由 Select-String 逐文件核实）

| 符号 | 定义处 | 声明/调用点 | 判定 |
|---|---|---|---|
| yghv_hook_diag / _mark / _flush | protect_diag.c:12（static）/ :56 / :62（非 static） | protect.c:24-26 extern 声明；protect.c:565、1672 调用 flush；protect_hook.c:17-18 extern，329/523 调 flush，429-492/545-563 调 mark | **mark/flush 一致**；yghv_hook_diag 见 F-06 |
| yghv_protect_config_save / _load | protect_config.c:26 / :83（非 static） | protect.h:206-207；protect.c:528（load）、1716（save）、1793-1794 再声明 | 一致 |
| yghv_reg_read_dword | protect_config.c:61（static） | 仅 protect_config.c:92/96 内部调用，无跨文件引用 | 一致 |
| map/unmap_writable_page、emit_u64/rel32/abs_jmp、decode_modrm | protect_hook.c:34/53/60/63/68/76（全 static） | 仅 protect_hook.c 内部调用（425/509/539/555/572/585、70、411、236-291 等） | 一致，无跨 TU 引用 |
| yghv_protect_validate_hook_target | protect_hook.c:296（非 static） | protect.h:284；selftest.c:341-419 共 10 处调用 | 一致 |
| install/remove_hook(_locked) | protect_hook.c:324/333/518/527 | protect.h:173-174；protect.c:324-325 仅 extern _locked 并于 545/1655 调用；control_protect.c:349/382、main.c:2170/4063/4112/4149/4153/6293、selftest.c 多处调用非 _locked 版 | 一致 |
| yghv_protect_get_hook_stub_va | protect_hook.c:621 | protect.h:177；main.c:6326 | 一致 |
| find/add/remove_page_for_locked、arm_page_locked | protect.c:273/745/848/899（非 static） | protect_hook.c:23-29、protect_config.c:21-23 extern；调用点齐全 | 一致 |
| yghv_protect_disarm_page_locked | protect.c:320 前置声明+979 定义（**static**） | protect_hook.c:25、protect_config.c:24 **extern** 声明 | **不一致，见 F-06** |
| g_hook_stub_pages | protect_hook.c:32（static，8 处使用） | protect.c:1887 残留同名 static 定义（0 引用） | **重复定义残留，见 F-07** |
| yghv_trace_init/trace/trace_u64/trace_close | yghv_trace.c:22/38/53/72（非 static） | debug.h:22-23；main.c:5640 init、5294/5295/5482/5571/6019/6278 close，调用点 100+ 处 | 一致 |
| yghv_ctl_req_t | control_ioctl.h:9-16 typedef | git diff 实证：字段列表与顺序 `buf, in_len, out_len, info, irp, code` 原样，仅位置从 control_device.c 移入头文件 | 一致，buf 复用语义不变 |

### 3.2 所有权不变量

- g_protect 对齐：protect.c:48 `DECLSPEC_ALIGN(4096) yghv_protect_state_t g_protect;` 原地保留，注释块（:31-47 页对齐理由）完整；未移出 protect.c。
- *_bare 状态所有权：yghv_protect_find_page_bare（protect.c:871）、reopen_page_bare（:1021）、heal_page_bare（:1047）、fake_bare（:1369）、on_npf_write_bare（:1397）、arm_page_bare（:1454）、yghv_bp_rearm_bare（:2044）、protect_npt_map_bare（:2264）全部仍在 protect.c，三个新文件 0 处 _bare 定义（仅注释提及）。
- g_trace_file：yghv_trace.c:18 `static HANDLE g_trace_file = NULL;` 单一所有者；行为不变量逐行核实——CRLF 写入（:47-48 `buf[msg_len]='\r'; buf[msg_len+1]='\n'`）、写穿（:52 `ZwFlushBuffersFile`）、close 后置 NULL（:75-78）、init 失败仅 LOG_ERROR（:34-35）；main.c:5026 有一处函数内局部 `extern void yghv_trace(...)` 重声明（M6 之前即存在，非本次拆分引入，无链接影响）。
- yghv_trace_init/close 生命周期由 main.c 独占：全仓引用审计确认调用点仅 main.c（DriverEntry :5640 / DriverUnload :5294-5295 及各回滚路径），main.c:5391 资源台账 `{"trace_open", "main.c", "yghv_trace_init", ..., "yghv_trace_close", ...}` 记账一致。
- main.c 实验块门控：`#ifndef YGHV_EXPERIMENT / #define YGHV_EXPERIMENT 1`（:23-24，默认 1）；`#if YGHV_EXPERIMENT` 五处（:297/:356/:424/:486/:1816-4119）各有配对 `#endif`。默认值 1 与交接口径一致。

### 3.3 控制域迁移与 ABI 不变量

- control_protect.c 22 个 yghv_ctl_op_* 定义（:22-523），control_mem.c 16 个（:70-1401），全部非 static 定义，与 control_device.c 内 NTSTATUS 原型声明一一对应；任务口径 22/16 吻合。
- IOCTL/op 数字不变：git diff HEAD -- control_ioctl.h 除 typedef 插入外仅有两处注释勘误（`0x60..0x8D` → `0x40..0x8D`、计数器说明改为 per-VCPU telemetry slots 口径），63 个 YGHV_CTL_CODE 宏值全部未动；门禁 ioctl_parity 缓存输出 `[PASS] IOCTL parity: C=63 PowerShell=63 Java=63`、op_table_check `[PASS] op table: 89 op define(s) in 11 families, one number each and one handler each`、command_parity `[PASS] Command parity: PowerShell=89 Java=18` 佐证（golden 回复/错误码为运行时不变量，静态可证部分到此，见 §11 局限）。
- 函数签名不变：上表逐一对拍，无签名漂移；唯一变化是 yghv_trace_init/close 由 static 转非 static（yghv_trace.c:8 注释自证），这是跨 TU 链接的必要条件，符合迁移约束（生命周期调用点未改）。
- 行为漂移抽查：protect_diag.c 的 diag_lines 4096 上限、REV-036 mark/flush 延迟模式、protect_config.c 的 9.304 RtlCopyMemory 对齐修复与类型/长度校验均逐行读过，与注释声明一致，未见改动。

## 4. B 增量编译缺口（成立，F-01）

- 证据：build.bat:331-347 `:compile` 段仅 `for %%A in ("%HV_DIR%\%1.c") do set "SRC_TIME=%%~tA"` 对比 `%BIN_DIR%\%~n1.obj` 时间戳，`if "%OBJ_TIME%" GTR "%SRC_TIME%"` 即 `echo %1.c (cached)` + `exit /b 0`。**没有任何 .h 参与时间戳比较**。
- 触发条件：只改 .h 不改 .c——例如本轮的 protect.h / control_ioctl.h / mem_island.h / npt.h / debug.h / svm_defs.h / yghv_hide.h（git status 实证 7 个 .h 在本轮改动列表内）——.obj 时间戳仍新于 .c，模块被打上 (cached) 跳过，旧 .obj 链进新镜像，docs_check/verify_artifact 照常全绿（它们只看最终镜像，不知道镜像里有陈旧对象）。本轮 bin obj 时间戳 15:34:21-24 晚于全部源文件（最新 control_protect.c/control_mem.c 14:02:56），恰好是一次全量编译后的干净状态，掩盖了缺口。
- 最小修法建议（二选一，倾向前者）：① 把时间戳比较扩为 `%1.c` + 其包含目录下的全部 .h（至少 hv/common/*.h 与 hv/ 根下三头文件）与 .obj 的最大值比较，任一 .h 较新即重编；② 提供一键全量开关 `if "%YGHV_FORCE_REBUILD%"=="1"` 时无视缓存直编（或删除 %BIN_DIR%\*.obj），并在 build.bat 注释里写明 .h-only 改动必须走全量。无论哪种，都建议在 (cached) 输出行保留，便于事后审计哪些模块走了缓存。

## 5. C 结果缓存键覆盖（成立，且比交接口径更严重：F-02/F-03/F-04）

### 5.1 run_source_checks 自身（365 文件源 hash 的算法与覆盖）

- 算法（run_source_checks.ps1:420-429）：对 5 个目录递归枚举扩展名 .ps1/.c/.h/.hpp/.cpp/.asm/.S/.bat/.md/.json/.py 的文件，每文件取 `FullName|LastWriteTimeUtc.Ticks|Length` 三元组，排序后拼接做 SHA-256。本复审复现枚举：tests=57 + hv=133 + tools=22 + plans/architecture-improvement=153 = **365 files**，与输出行 `source hash: 9042cbc364a197e2... (365 files)` 吻合。
- **tests\*.ps1 自身在键内**（$PSScriptRoot 递归含 .ps1）——但**粒度是全树统一一个 hash**（:436 缓存文件名 `脚本名.全局srcHash.json`），任一文件变动使 52 个条目全部失效，无 per-script 输入覆盖（保守方向，不是假绿来源）。
- **真缺口**：:422 的 `Join-Path $PSScriptRoot '..\docs'` 解析为 `YuanGuardHV\docs`，Test-Path=False（实测输出 `D:\yuanguard\YuanGuardHV\tests\..\docs => exists=False files=0`）；真实的根 `D:\yuanguard\docs`（Test-Path=True）与根 `D:\yuanguard\README.md`（True）**不在键内**。即 docs_check/source_citation_check 实际读取的文档树不在 run_source_checks 的缓存键覆盖内。另：bin/ 镜像、check_stats.txt 也不在键内。
- P1 缓存放置/失效（:431-455、:518-524）：只缓存 ExitCode=0 的输出（:440），失败不缓存，方向正确。

### 5.2 verify_artifact（键=img+deployed+map 三哈希；HEAD/dirty 不入键——确认）

- 证据：verify_artifact.ps1:28-31 读取 `$head = git rev-parse HEAD` 与 `$dirty = git diff --name-only + diff --cached` 计数；:36 `$verifyKey = @($imgHash, $depPart, $mapPart) -join '|'`——**$head 与 $dirty 不在键内**；:51-60 manifest 写入 `source_commit=$head`、`tracked_dirty_count=$dirty`。
- 后果：HEAD 移动或工作树 dirty 状态变化而镜像/部署件/map 未变时，:39-45 命中缓存直接复用旧 PASS 输出，**不重写 manifest**（写 manifest 的 :61-62 在缓存命中路径之后）——artifact_manifest.json 里的 source_commit/tracked_dirty_count 保持陈旧值，而输出声称校验通过。本轮实测该 manifest（generated_at 16:08:16）记录 6c02280/31 恰好等于当前状态，是缓存未命中或时间窗巧合，不构成机制安全。
- 另注：deployed 部分用 Sha256 入键正确；map 部分用 `LastWriteTimeUtc.Ticks`（:35）而非内容哈希——touch map 不改内容会误失效（保守方向），可接受。
- requiredFix：把 `$head` 与 `$dirty` 计入 $verifyKey（顺序固定），或在缓存命中后仍比对 manifest 内 source_commit/tracked_dirty_count 与实时值、不一致即重写 manifest 再输出。

### 5.3 docs_check（键=tests/ + docs/ + README.md——实为错位，见 F-02）

- 证据：docs_check.ps1:10 键输入目录为 `@($PSScriptRoot, (Join-Path (Split-Path -Parent $PSScriptRoot) 'docs'), (Join-Path (Split-Path -Parent $PSScriptRoot) 'README.md'))` = `YuanGuardHV\tests` + `YuanGuardHV\docs` + `YuanGuardHV\README.md`；实测后两者 Test-Path=False（§5.1 输出行）。而脚本实际读取的是仓库根 `D:\yuanguard\docs`（:74-77 `Join-Path (Split-Path -Parent $PSScriptRoot) '..\docs'` = 根 docs）与根 README.md（:606）。
- **后果（本轮实测发生）**：docs/ 与 README.md 的任何改动都不改变 docsHash，缓存照常命中复放旧 PASS 行——正是 §2 表中 standalone docs_check exit=0 与 run_source_checks 二遍 exit=1（README 声称 264 vs 实测 257）矛盾的机制解释。其它被读输入未入键者：bin/yuanguard_hv.sys 与 C:\yghv_pa.sys（:387-491 镜像哈希核对用）、check_stats.txt（:528-548 计数核对用）、docs/archive/v0.4.3/QUICKSTART.md（:550 在根 docs 下、随 docs 漏入键）。
- **缓存写入语义缺陷（F-04）**：:718-738 的缓存写入发生在 problems==0 之后，但**不区分本次是否 DEFER 跳过了计数检查**（:534-535 跳过时也走到写入），且 YGHV_DOCS_ROOT 自测 fixture 与真实树共用同一缓存键/目录（键不含 $docsRoot）——fixture 自测通过即向真实键写 PASS；:728/:736 写入用 `try{}catch{}` 吞异常，失败无提示。命中入口 :18 仅排除 YGHV_DOCS_ROOT/DEFER/BUILD_IN_PROGRESS 环境，未校验写入上下文。最小修法：写入前要求计数检查已实际执行（$deferImageHash/$deferCounts 均为假），且键含真实 $docsRoot 归一化路径；或干脆 fixture 模式禁写缓存。

### 5.4 其余三个

- source_citation_check（:139-159）：键=docsRoot+repoRoot 全仓递归按 $CITE_EXT 枚举（含 tests/*.ps1 自身）——覆盖较全，但**与 5.1 同病不在此列**：它直接枚举根 docs/与 repo 根（:142 `@($docsRoot, $repoRoot)`，两变量来自真实路径），键覆盖正确。缓存命中提前 exit 0 使自检不复跑——实测 5f19 代输出 8 行含 7 条 self-test [PASS]，9042 代命中只剩 1 条 [PASS]（§7 的 -7 差异来源）；这本身不是假绿（真实自检在 miss 时做过），但复放输出让门禁报告的 selftest 计数随命中/未命中波动。
- run_map_checks（:28-38）：键=map 文件 + 两个检查脚本时间戳/长度；map 与 bin 镜像同源变化，覆盖可接受；被读输入未入键者无（page_layout/string_encryption 均只读 map 与两脚本自身）。
- validate-plan（schema/validate-plan.ps1:13-17）：键=records.txt 单文件三元组——**未含 validate-plan.ps1 自身与 schema/README.md 规则文本**（:2 注释自证规则来自 README 2.1/2.2）。改规则/改脚本后旧 PASS 复放。requiredFix：键加上脚本自身与 README.md 的三元组。

## 6. D PS 版本不对称（成立，F-05）

- run.ps1:26-30 与 ctlstop.ps1:9-13：`@('state','mem-view','mem-engine','mem-bp') | ForEach-Object -Parallel {...} -ThrottleLimit 8`，**无任何 PS 版本守卫**；而 run_source_checks.ps1:457-460 有 `if ($PSVersionTable.PSVersion.Major -ge 7)` 守卫且 5.1 走串行等价循环。
- 实测（powershell 5.1.19041.7291，直接模拟同构代码块）：`ForEach-Object : Parameter set cannot be resolved using the specified named parameters. ... FullyQualifiedErrorId: AmbiguousParameterSet`，随后 `probeResults.Count=1` 为 null 参与计算报 `You cannot call a method on a null-valued expression`，即 **$probeResults=$null**：4 个探针整体失效，输出里只剩一行绑定异常文本（在 2>&1 下会被吞进输出流但无探针结果），`exit=` 不受控。powershell 7.4.6 同机存在，但运维现场若以 powershell.exe -File 直接运行（历史习惯，build.bat 全部用 powershell）即落入此坑。
- 与 run_source_checks 的 5.1 串行守卫相比构成实质风险：门禁脚本兼容 5.1，驱动加载/卸载排障脚本不兼容，恰在最需要探针数据的现场静默丢失四条基线。
- 最小修法建议：照抄 run_source_checks:457-495 的版本守卫结构（7+ 并行 / 5.1 串行 for 循环，输出排序与 exit 归属不变），或在两脚本开头 `#requires -Version 7` 显式拒绝 5.1（宁可报错也不静默丢探针）。

## 7. 其余基线核对（差异解释）

- 基线称 run_source_checks 264 passes / 203 selftests / [FAIL]=0；本复审两次实跑均为 257/196 / [FAIL]x4。逐脚本对比 %TEMP% 缓存三代条目（f259a358 15:23 代 / 5f19afd7 15:33 代 / 9042cbc3 16:50 代）：**唯一差异是 source_citation_check.ps1**——5f19 代（miss，全量自检）8 条 [PASS]（7 self-test），9042 代（hit，复放摘要）1 条 [PASS]（0 self-test），恰差 7 条 PASS 与 7 条 selftest（对比脚本输出行 `source_citation_check.ps1: PASS 5f19=8 9042=1 | selftest 5f19=7 9042=0`；`可计数合计(排除两 docs 脚本): 5f19 PASS=264 selftests=203 | 9042 PASS=257 selftests=196`）。即：**264/203 是缓存 miss 全量自检时代的计数，257/196 是缓存 hit 复放摘要时代的计数**；README/QUICKSTART 固化了 264，而任何命中 cite 缓存的后续运行都会量出 257 触发 docs_check 失败。计数语义（run_source_checks.ps1:541-543）排除 docs_check/docs_check_selftest 后按 `^\[PASS\]` 与 `^\[PASS\].*self-test` 计数，设计上自洽，问题是**缓存复放改变了可计数行数**（F-02 的表现形式之一）。
- 另：`YuanGuardHV\tests\check_stats.txt` 为陈旧旧件（`scripts=52 passes=236 selftests=175`，mtime 01:10），与 ENG-04 stats 迁出 source tree 的决定并存——docs_check 在 YGHV_CHECK_STATS 未设时读 temp 默认（:530-532），不会读到它，但它是键内文件、无害；建议删除以免误导。

## 8. E P3 回退残留（干净）

- build.bat 全文 grep `start /b|start ""|helper`：唯一命中是 :303 的注释行 `rem The parallel form (start /b, call :label helper, generated helper scripts)`（六种失败模式的记录注释完整，:296-311）。docs_check 与 verify_artifact 尾部顺序执行（:315/:322），无 start /b、无生成 helper 脚本、无 exit code 文件分派残留。**P3 并行已完全回退，仅余注释**。

## 9. F HV_MODULES 与正则放宽（成立）

- build.bat:212 HV_MODULES 含 `protect protect_hook protect_config protect_diag control/control_device control/control_protect control/control_mem common/yghv_trace`——六个新模块齐全，旧路径（protect 仍单列，正确——protect.c 保留）无冗余重复；obj 命名 `%~n1.obj` 对 `control/control_protect` 类路径取 basename，无撞名（protect_control/protect_hook/protect_config/protect_diag 与 control_device/control_protect/control_mem basename 两两不同）。
- command_metadata_model.py:275/277：`CTL_OP_FUNC_RX = r"^[ \t]*(?:static[ \t]+)?NTSTATUS[ \t]+(yghv_ctl_op_\w+)[ \t]*\([^;{}]*\)[ \t]*\{"`、`CTRL_FUNC_RX` 同构——放宽仅加 `(?:static[ \t]+)?` 可选段且函数名前缀锁定 `yghv_ctl_op_\w+`/`yghv_control_\w+`、参数段禁含 `;{}`、结尾须 `{`（排除声明/调用行，声明以 `;` 结尾不匹配、调用行不带返回类型且无 `{`）。不过宽：不会放行 `yghv_ctl_op_xxx` 的调用行、条件语句或注释行（`^[ \t]*` 后必须紧跟可选 static + NTSTATUS/类型词）。

## 10. G 最危险处（第二方视角）

1. **build.bat :compile .h 盲区（F-01）**——为什么危险：内核驱动的 ABI/结构体定义在 .h，.h-only 改动被 (cached) 跳过后旧 .obj 进镜像，链接成功、哈希变了、门禁全绿，但镜像里是改前的字段布局/常量——与 protect.c 注释里记载的"15 次 hang"同类：错误被构建系统隐藏而不是暴露。怎么验证：改任一 .h（如 protect.h 加一行注释）后跑 build.bat，观察对应模块仍打印 `(cached)`；对比镜像 SHA 是否变化；用 dumpbin/反汇编确认旧布局。修法见 §4。
2. **缓存键缺口 + 缓存写入语义（F-02/F-03/F-04）**——为什么危险：门禁是本项目唯一防线，缓存复放让同一棵树得出相反结论（standalone docs_check PASS vs run_source_checks 二遍 FAIL，本轮实测），且 264/203 与 257/196 的口径漂移直接由命中/未命中决定；verify_artifact 的 HEAD/dirty 不入键则让 manifest 溯源字段静默陈旧。这类缺陷的形态是"证据本身不可信"，比单点 bug 更难被后续复审发现。怎么验证：清空 %TEMP%\yghv_gates 后全量跑一遍记 264/203，再跑一遍记 257/196，两次对比；改根 docs\ 一字符后跑 docs_check 看是否仍复放旧 PASS；git commit 后不重编跑 verify_artifact 看 manifest 的 tracked_dirty_count 是否更新。
3. **run.ps1/ctlstop.ps1 无版本守卫（F-05）**——为什么危险：驱动加载/卸载排障现场默认 shell 是 powershell 5.1，-Parallel 直接绑定失败、$probeResults=null、四条探针静默消失，现场只留一行 AmbiguousParameterSet——恰在最需要基线数据的时刻丢失观测；与 run_source_checks 有守卫形成不对称，说明机制没被统一。怎么验证：`powershell -NoProfile -File work\device-arch04\run.ps1`（在安全环境）看探针段输出；或本报告 §6 的同构实测。

## 11. 如实局限

- **未编译**：本任务禁跑 build.bat，无法给编译/链接证据；build.bat:207 注释称 HV_MODULES 单列表由编译环与链接行共读，属自证。F-06 的 static/extern 不一致与 F-07 的重复定义残留，其编译器诊断（如 clang-cl 的 -Wunused-function / MSVC C4211 或 LNK2005）无法在只读复审中取得，建议修复后以一次全量构建验证。
- **未实机**：golden 回复、错误码、IOCTL 数字的"不变"仅由静态 parity 门禁输出佐证（ioctl_parity/op_table_check/command_parity/arch04_metadata_check 的缓存 PASS 行），无实机 IOCTL 往返对照；trace 的 CRLF/写穿/close-NULL 为源码逐行核实，未实测写盘。
- **门禁输出部分来自缓存复放**：§2 中 source_citation_check 与 run_source_checks 的 PASS 行含 [cached] 复放内容；本复审已用三代缓存条目直接读取交叉验证关键差异（§7），但未对全部 52 个脚本逐一复跑全量（会违反只读约束之外的耗时预算）。
- **未改任何文件**：除本报告外零写入；bin/artifact_manifest.json 的重写发生在允许的 verify_artifact -DeployCheck 复跑内（项目惯例，任务明示可接受）。
- 本复审未判断 M6 是否应回退/保留/合入——verdict 只针对"静态证据下改动与口径是否一致、机制是否可靠"。

## 12. Findings 汇总

| id | severity | 问题 | 证据 | requiredFix |
|---|---|---|---|---|
| F-01 | high | build.bat :compile 仅比 .c/.obj 时间戳，.h-only 改动漏编译，旧 .obj 链进新镜像 | build.bat:336-343（`SRC_TIME=%%~tA` 仅 %1.c）；本轮 7 个 .h 在改动列表（git status） | 时间戳比较纳入被 include 的 .h（或 YGHV_FORCE_REBUILD=1 全量开关）；(cached) 行保留审计 |
| F-02 | high | run_source_checks/docs_check 的缓存键漏掉真实 docs/ 与 README.md（'..\docs' 解析为不存在的 YuanGuardHV\docs），文档改动不使缓存失效；source_citation_check 命中复放使 selftest 计数漂移（7 条差） | run_source_checks.ps1:422-428 枚举输出 `tests\..\docs => exists=False`；docs_check.ps1:10 同错位；§7 三代缓存对比 `source_citation_check.ps1: PASS 5f19=8 9042=1` | 修正路径为仓库根 docs/ 与 README.md；或改为按各脚本真实读取集合建键 |
| F-03 | high | verify_artifact 缓存键=img+deployed+map 三哈希，不含 HEAD/tracked_dirty；命中即复用旧 manifest 输出，不重写 manifest | verify_artifact.ps1:28-31 读 $head/$dirty 但 :36 $verifyKey 仅三哈希；:51-60 manifest 含 source_commit/tracked_dirty_count | $head/$dirty 计入 verifyKey；或命中后比对 manifest 溯源字段与实时值，不一致即重写 |
| F-04 | medium | docs_check 缓存写入不校验计数检查是否实际执行（DEFER 也写 PASS），fixture/真实树共用缓存键，写入异常被吞 | docs_check.ps1:534-535 DEFER 跳过、:718-738 无条件写缓存、:18 未排除写入上下文、:728/:736 catch{} | 写入前要求 counts 检查已跑（非 DEFER）；fixture 模式禁写；键含真实 docsRoot |
| F-05 | medium | run.ps1/ctlstop.ps1 的 ForEach-Object -Parallel 无 PS 版本守卫，powershell 5.1 下 $probeResults=null、四探针静默失效 | run.ps1:26-30、ctlstop.ps1:9-13；5.1.19041.7291 实测 AmbiguousParameterSet + null；对照 run_source_checks.ps1:457-460 有守卫 | 照抄版本守卫（7+ 并行/5.1 串行）或 #requires -Version 7 |
| F-06 | medium | static/extern 声明不一致：yghv_hook_diag（protect_diag.c:12 static vs protect.c:24 extern）；yghv_protect_disarm_page_locked（protect.c:320/979 static vs protect_hook.c:25、protect_config.c:24 extern） | §3.1 表；Select-String 全仓输出 | 统一可见性（建议 extern，与 mark/flush 同构）；或改声明为 static 并移出跨文件头 |
| F-07 | low | protect.c:1887 残留同名 static g_hook_stub_pages 定义（0 引用），与 protect_hook.c:32 真实状态重复 | 全仓 grep：protect_hook.c 8 处使用 vs protect.c 仅定义行 | 删除 protect.c:1887 残留定义（保留注释说明已迁移） |
| F-08 | low | tests\check_stats.txt 为陈旧旧件（236/175，mtime 01:10），与 ENG-04 stats 迁出 source tree 的决定并存 | 文件实读输出 `scripts=52 passes=236 selftests=175` | 删除或由门禁自动清理 |
| F-09 | info | source_citation_check 命中缓存提前 exit 0，自检不复跑，报告的 selftest 计数随命中/未命中在 7/0 间摆动（同 F-02 的表现） | §7：5f19 代 7 self-test vs 9042 代 0 self-test | 复放时标注 [cached]（已有）并考虑自检独立计数，或缓存含自检结果 |

（END）