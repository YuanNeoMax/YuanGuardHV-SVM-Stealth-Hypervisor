# M4 ARCH-02c F1（Low）注释漂移清理报告（t54 / fi-impl）

- 日期：2026-12-20（本地）；任务 t54（attempt 2，attempt_id c821c47d-8cc7-45c8-b608-757e1ce9afef）。
- 依据：ARCH-02c 复审 F1 Low（纯注释漂移，无代码/ABI/IOCTL 影响）。只改注释文本，行数保持完全不变（`yghv_hv.cpp` 9514 行、`control_ioctl.h` 1560 行），未改任何可执行代码/#define/枚举/结构/数字/协议。未部署、未 `sc start/stop`、未 commit/push、未改 `.gitignore`/docs/tests/构建脚本。

## 1. 修改（注释文本，等行替换）

### 1.1 `YuanGuardHV/hv/arch/yghv_hv.cpp`（9514 行不变；SHA-256 `9ED09BA4…` → `B7256A358D12A44EB075FF54898C93AE2D0E0C7BD44893AEAC99F84577F63206`）

- `1959-1983` 的 9.441 总 exit 计数注释块（保持 25 行）：把 `g_yghv_hvVrLog`/旧 stopped counter/resident-counter/单个总计数器口径改为历史说明，并写明当前为 per-VCPU 遥测槽 `g_yghv_hvTele[HvTeleSlot(VpData)].exits`（纯 VpData 指针哈希、碰撞同槽合并；PASSIVE 读者 `HvTeleSum*` 非原子垮 64 槽聚合）。保留 exits==0/exits>0+inVmrun/exits 爬升的判读含义与 9.440/9.441 历史背景。
- `2510-2517` 的 9.521 handler-cost 注释块（保持 8 行）：把 “Two shared accumulators updated once per exit. The contention is real (~22,700 InterlockedAdd64/s)…” 改为 `g_yghv_hvTele[slot].handlerTscTotal/.handlerTscCount` 每采样 exit 更新 + PASSIVE 读者求和；明确 ~22,700 InterlockedAdd64/s 与 0.31us/exit=0.7% 是 **OLD two-global version** 的历史测量数据。
- 两个块的行数逐一对应（25→25、8→8），所有后续代码/注释行号未移动；`git diff --no-index` 对 t54pre 备份确认仅上述注释行变更（无代码 token）。

### 1.2 `YuanGuardHV/hv/common/control_ioctl.h`（1560 行不变；SHA-256 `5A563653…` → `C5AE5CBE4C9A5891DEFE174CC46AE8FFB2D5716D46FD3DBB9B516F24ABAE6EE1`）

- `278`（exitmask 输出说明）：`[3] total exits counted (g_yghv_hvExits)` → `[3] total exits counted (aggregated per-VCPU telemetry slots; yghv_hv_exits_count)`。
- `554-555`（EXIT_CODES 0x834 说明）：`The counters already existed (g_yghv_hvExitByCode over [0x40, 0x8D], reachable via yghv_hv_exit_count_of)...` → `The counters now live in per-VCPU telemetry slots (0x40..0x8D, aggregated over / 64 slots via yghv_hv_exit_count_of). They had no command...`（两行等行替换）。
- 保留原文件 CRLF 行尾（备份 t54pre 为 CRLF=1560；编辑后先转 LF 会破坏行尾，已恢复 `CRLF=1560, bareLF=0`；`git diff --numstat` 针对 HEAD 显示 `3 3`，即仅 3 行注释替换）。
- 全部旧符号 `g_yghv_hvExits`/`g_yghv_hvExitByCode` 在这两个文件里已无残留（`Select-String` 无命中；旧同名仅存在于历史报告/围栏展示，不必改）。

## 2. 备份

- `work/m4-arch02c/backup/yghv_hv.cpp.t54pre.bak`：`9ED09BA4E966FBD0487DB87445B9FC1ACCF70CEEA175A11B9D038DB9B0EC10F0`（9514 行）。
- `work/m4-arch02c/backup/control_ioctl.h.t54pre.bak`：`5A563653B1561C2D711FB9320953BFE41511B9CD1CBB55B55F3ACBFA9099BB16`（1560 行，CRLF）。
- 回退：恢复上述两个 `.t54pre.bak` 即回到 t50 的注释状态（产物哈希不变）。未覆盖既有备份。

## 3. 静态门禁与 IOCTL parity 测试（全部 exit 0）

日志：`work/m4-arch02c/t54-gate-*.ps1.log`。

- `island_alloc_check.ps1` PASS（0/88，140 funcs）；`island_write_check.ps1` PASS（195，140 funcs）；`irql_contract_check.ps1` PASS；`passive_api_check.ps1` PASS（140 island/778 PASSIVE）；`island_entry_check.ps1` PASS（140 funcs，57 doors，baseline 42，budget 60）；`eol_check.ps1` PASS；`exit_rip_contract.ps1` PASS；`source_citation_check.ps1` PASS（128 citations/127 resolved/1 [HIST]/30 fenced，exit0）。
- 检查并运行的 IOCTL/口径 parity 脚本：`ioctl_parity.ps1` PASS（device type=0x5947 METHOD=0 ACCESS=0 across C/PS/Java/JNI）；`command_parity.ps1` PASS（PowerShell=89 Java=18）；`ioctl_buffer_size.ps1` PASS；`ioctl_output_bounds.ps1` PASS；`op_table_check.ps1` PASS（89 op defines/11 families/86 case labels）；`struct_layout_check.ps1` PASS。
- 行数未变（9514/1560），所有 docs `file:line` 引用未漂移，无需交 records 修复；`source_citation_check` PASS。

## 4. 干净默认构建

- 命令：清空 `YGHV*` 后后台执行 `logs/run_build729.ps1`（作业 `pwsh-a92d34c10cd74b94`）。
- 结果：**`BUILD_ID=20261220_145857`**（开始 14:58:57），`BUILD_EXIT=0`，无 `[FAIL]`，`ALL SOURCE CHECKS PASS`、`ALL MAP CHECKS PASS`、`Build SUCCESS`。
- **产物哈希不变**：`D:/yuanguard/YuanGuardHV/bin/yuanguard_hv.sys` SHA-256 **`78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`**，**335,744 字节**（与 ARCH-02c 镜像逐字节相同；注释不改变产物）；map `0D676FA1997FF8068F40D03E7356761758BCD8DF1982456A06F2FEAD06C28EE1`（254,981 字节，与 ARCH-02c 相同）。
- `C:/yghv_pa.sys` 未触碰（任务开始/结束时均为 `78A080BF…`/335,744，ARCH-02c 已部署件）；`yghvpa STOPPED`；未部署、未 `sc start/sc stop`、未 commit/push。
- 证据：`work/m4-arch02c/t54-build_729_final.log`（SHA-256 `AA0AB3BAC15A688CCB647804CE39E493B5E2DF76C2BD2ED0AFDF26E89191F9AE`）、`t54-artifact_manifest_final.json`、`t54-gate-*.ps1.log`。

## 5. 限制

- 纯注释改动，无运行时/实机验证；行号保持未漂移。
- `control_ioctl.h` 中 `277` 的 `[2] distinct exit codes observed so far (of 0x60..0x8D)` 仍含一个历史窗口说明（0x60..0x8D），而当前实现窗口为 0x40..0x8D；F1 只点名 278/554，本次未改该行以保持最小范围（若复审要求可后续单独一行注释修正）。
