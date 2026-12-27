# M4 F3 加固报告：build.bat 拒绝非法故障注入变体/缺失 206+coexist 依赖（t44）

- 日期：2026-12-20（本地）；任务 t44（attempt 2，attempt_id ff27af78-9cd4-4f17-8a36-c4c687058e66）；角色 fi-impl。
- 背景：t3 复审 F3 指出 `build.bat` 的 FI plumbing 只在 `YGHV_FAULT_INJECT_VARIANT=1` 且 `YGHV_FAULT_INJECT` 非空时构造 `YGHV_FI_DEFS`；`YGHV_FAULT_INJECT=0`/非法值会静默不注入，且 FI-1 hook 依赖 `YGHV_BAREMETAL_STEP=206` + `YGHV_206B_COEXIST=1`，缺失时会静默退化为普通镜像。

## 1. 修改

- 文件：`YuanGuardHV/build.bat`（唯一源码改动）。
- 备份：`work/f3/build.bat.bak`（修改前 SHA-256 `8FC1B2B3B3571C0F30754BB0FC621771ECE3951080C75C06BDAA42D701B194C2`，299 行）。
- 修改后：`build.bat` 317 行，SHA-256 `26AB2B7018B4258D2235D5BF43CCE5F6DF43E09EBD2AA80813CF4AFE29B7FA25`。
- 变更点（当前行号）：FI plumbing 块在 `build.bat:141-176`。
  - `:152` 保留总门：仅 `if not "%YGHV_FAULT_INJECT_VARIANT%"=="1" goto :fi_defs_done`；**VARIANT 未设/非 1 时完全走默认路径**，`YGHV_FI_DEFS` 保持空，不改变后续 CFLAGS/YGHV_HV_DEFS。
  - `:153-160`：VARIANT=1 时要求 `YGHV_FAULT_INJECT` 精确为 `1`/`2`/`3`/`4`（逐值 `if ...=="1"` 比较）；空、`0`、`5`、`abc` 等其它值 → `echo [ERROR] YGHV_FAULT_INJECT_VARIANT=1 requires YGHV_FAULT_INJECT to be 1, 2, 3 or 4 (got ...); refusing silent non-injected build` + `exit /b 1`。
  - `:161-164`：要求 `YGHV_BAREMETAL_STEP=206`；205/未设等 → `echo [ERROR] ... requires YGHV_BAREMETAL_STEP=206 [got ...]; FI hooks would be compiled out` + `exit /b 1`。
  - `:165-168`：要求 `YGHV_206B_COEXIST=1`；0/未设等 → `echo [ERROR] ... requires YGHV_206B_COEXIST=1 [got ...]; FI-1 hook is only built in coexist` + `exit /b 1`。
  - `:169-170`：校验通过后才设默认 `YGHV_FAULT_INJECT_CORE=1` 并构造 `YGHV_FI_DEFS=/DYGHV_FAULT_INJECT=<v> /DYGHV_FAULT_INJECT_CORE=<core>`；仍同时进 CFLAGS（clang-cl）与 `YGHV_HV_DEFS`（cl.exe）。
  - `:172-176`：保留原 `YGHV_NO_DEVICE=1` 组合拒绝逻辑，再把 `YGHV_FI_DEFS` 追加进 CFLAGS。
- 注：为兼容 cmd 括号块内 echo，依赖错误消息用 `[got ...]` 方括号而非圆括号；不影响退出码/语义。

## 2. 负向/正向测试

- 从 `build.bat` 原样抽取 FI 块（line 141-176）到 `work/f3/fi_gate_extracted.bat`，以各环境变量组合逐例调用（`work/f3/fi_gate_tests.txt`）：

| 用例 | 环境 | 期望 | 实测 |
|---|---|---|---|
| variant_unset_default | 无 | 默认放行 | EXIT=0, FI_DEFS=[](空) |
| variant_unset_fi0 | FI=0 但 VARIANT 未设 | 默认放行（零影响） | EXIT=0, FI_DEFS=[](空) |
| variant_unset_fi5 | FI=5 但 VARIANT 未设 | 默认放行 | EXIT=0, FI_DEFS=[](空) |
| variant1_fi_empty | VARIANT=1, FI 空, STEP=206, COEXIST=1 | 拒绝 | EXIT=1, `[ERROR] ... requires YGHV_FAULT_INJECT to be 1, 2, 3 or 4 (got "")` |
| variant1_fi_0 | VARIANT=1, FI=0, STEP=206, COEXIST=1 | 拒绝 | EXIT=1, 同上 (got "0") |
| variant1_fi_5 | VARIANT=1, FI=5 | 拒绝 | EXIT=1, 同上 (got "5") |
| variant1_fi_abc | VARIANT=1, FI=abc | 拒绝 | EXIT=1, 同上 (got "abc") |
| variant1_fi1_step205 | VARIANT=1, FI=1, STEP=205, COEXIST=1 | 拒绝 | EXIT=1, `[ERROR] ... requires YGHV_BAREMETAL_STEP=206 [got "205"]` |
| variant1_fi1_step_unset | VARIANT=1, FI=1, STEP 未设 | 拒绝 | EXIT=1, 同上 (got "") |
| variant1_fi1_coexist0 | VARIANT=1, FI=1, STEP=206, COEXIST=0 | 拒绝 | EXIT=1, `[ERROR] ... requires YGHV_206B_COEXIST=1 [got "0"]` |
| variant1_fi1_no_device | 上述+NO_DEVICE=1 | 拒绝（原逻辑） | EXIT=1, `[ERROR] YGHV_FAULT_INJECT variant cannot be combined with YGHV_NO_DEVICE=1` |
| variant1_fi1_ok | VARIANT=1, FI=1, STEP=206, COEXIST=1 | 通过并注入 | EXIT=0, `FI_DEFS=[/DYGHV_FAULT_INJECT=1 /DYGHV_FAULT_INJECT_CORE=1]` |
| variant1_fi4_ok_core7 | VARIANT=1, FI=4, CORE=7, STEP=206, COEXIST=1 | 通过并保留 CORE | EXIT=0, `FI_DEFS=[/DYGHV_FAULT_INJECT=4 /DYGHV_FAULT_INJECT_CORE=7]`, FI_CORE=7 |

- **真实 `build.bat` 负向测试**：设 `YGHV_FAULT_INJECT_VARIANT=1`、`YGHV_FAULT_INJECT=0`、`YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`，运行 `cmd /c D:\yuanguard\YuanGuardHV\build.bat`（日志 `work/f3/actual-neg-fi0.log`，未走 `run_build729.ps1` 以免覆盖正式日志）：`NEG_EXIT=1`，在静态检查通过后、任何编译命令之前输出 `[ERROR] YGHV_FAULT_INJECT_VARIANT=1 requires YGHV_FAULT_INJECT to be 1, 2, 3 or 4 (got "0"); refusing silent non-injected build` 并退出；真实 `bin/yuanguard_hv.sys` 未被改动（仍 `84DC9D5B…`/334,208，mtime 12:11:07）。
- 说明（时间顺序）：F3 校验块位于既有 CFLAGS 构造处（静态检查之后、编译/链接/签名之前），因此真实 build.bat 的负向路径会先跑约 2-3 分钟只读静态检查，再在编译前 `[ERROR] exit /b 1`；不会编译、不会链接、不写 bin/manifest/签名。断言逻辑本身可脱离前置检查立即验证（上表）。未在真实树运行任何合法 FI 变体构建，未产出变体镜像。

## 3. 默认干净构建验证

- 命令：清空全部 `YGHV*` 环境变量后后台执行 `D:\yuanguard\logs\run_build729.ps1`（作业 `pwsh-427d73b99ad34bad`）。
- 结果：**`BUILD_ID=20261220_120714`**（开始 12:07:14），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- 产物：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` SHA-256 **`84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`**，**334,208 字节**（与 t39/当前部署基线逐字节相同；build.bat 改动不影响默认产物）；map SHA-256 `5E1F3C53D52C262FF74B3DB3AB2514D9F7A4A8329CBB9D4DC46882338FBAFD60`（253,652 字节）。
- 部署状态：`C:/yghv_pa.sys` 仍为 `84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`/334,208（本任务未触碰/未部署）；`yghvpa STOPPED`；未 commit/push、未改 `.gitignore`。
- 证据：`work/f3/build_729_f3.log`（SHA-256 `4F037489B4AD4620520EBB49AD491284A3676AAF8985B38CD2B5738A0193EAC9`）、`build_729_f3.raw.log`、`artifact_manifest_f3.json`、`fi_gate_tests.txt`、`fi_gate_extracted.bat`、`actual-neg-fi0.log`。

## 4. 静态门禁

- `island_alloc_check.ps1` exit0：0/88 allocation sites inside island（139 island funcs）。
- `island_write_check.ps1` exit0：195 write sites none reachable。
- `irql_contract_check.ps1` exit0 PASS。
- `passive_api_check.ps1` exit0：139 island / 778 PASSIVE。
- `island_entry_check.ps1` exit0：139 island funcs，**57 doors**（baseline 42，budget 60）PASS。
- `eol_check.ps1` exit0 PASS。
- `source_citation_check.ps1` exit0 PASS：118 citations / 117 resolved / 1 `[HIST]` / 27 fenced。
- `docs_check.ps1` 独立运行 exit0（PASS，但报 `[SKIP] no tests/check_stats.txt`——独立运行缺少测试计数产物；构建内 runner 的 docs_check 两次 pass 已带 counts，构建日志为准）。
- 日志：`work/f3/gate-*.ps1.log`。

## 5. docs 引用影响

- `rg 'build\.bat:[0-9]+' docs`：仅 `docs/HANDOFF_NEXT_SESSION.md:59` 使用 `build.bat:148`（描述 F3 待办/旧缺口）；修改后第 148 行仍是注释（`rem hold; otherwise fail before compiling...`），非空，`source_citation_check` PASS。
- 语义提示（非阻断、无需本次修改 docs）：`build.bat:148` 原指 FI plumbing 附近；加固后 FI 校验逻辑位于 `build.bat:152-168`，F3 待办行若由 records 更新可把引用改到 `build.bat:152-168` 或标记完成；`work/f3/F3-report.md` 为同内容副本；无行号空行漂移需 t45 修复。报告类旧引用（M3-fault-injection-design/review/records 等）是历史文本，未改。

## 6. 限制

- 校验在既有 FI 块处（静态检查后、编译前），不是文件第一条语句；若要求连只读静态检查都不跑，需要把校验前移到文件顶部（会增加重复/行号漂移，本次未做）。
- `YGHV_FAULT_INJECT_CORE` 未限定范围（默认 1 不变；任务只要求 FI 值 1..4 与 206/coexist 依赖）。
- 未跑任何合法 FI 变体构建/上机；本次只验证负向拒绝与默认产物不变。
