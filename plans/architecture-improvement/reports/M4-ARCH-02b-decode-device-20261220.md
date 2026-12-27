# M4 ARCH-02b 实机报告：纯 CR-write 解码/适配器（16 GPR 全覆盖，失败不写猜测值）（2026-12-20）

- 日期：2026-12-20 13:12–13:13（本地，Asia/Shanghai）；角色：captain（lead）在本机执行。
- 证据类别：**实机验证（device-current，本轮实际镜像）**。
- 镜像：`bin\yuanguard_hv.sys` = `34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`（335,232 字节；t46 构建 BUILD_ID=20261220_124011，t48 独立干净重建 BUILD_ID=20261220_124752 逐字节一致可复现）；最终部署 `C:\yghv_pa.sys`，`verify_artifact.ps1 -DeployCheck` PASS。
- 前序镜像：ARCH-01c 基线 `84DC9D5B…`（334,208）测试前备份于 `work\device-arch02b\yghv_pa.before-arch02b.bak.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M4-ARCH-02b-20261220/`（原始日志同时保留在 `work\device-arch02b\`）。
- 实现要点：新增 `hv/common/yghv_cr_decode.h`（129 行 header-only static inline 纯函数：`cr_index_from_exit_code` 仅 0x10..0x1F；`decode_cr_write_gpr` Form A `0F 22 /r` 与 Form B `40..4F 0F 22 /r`、`ModRM.reg` 必须等于 ExitCode CR、REX.R=0、REX.B 扩展 r/m 覆盖全 16 GPR、RSP=4 合法；规范硬件回退仅 `DA supported && bit63=1 && bits[62:4]==0 → gpr=bits[3:0] 0..15`；`range_ok` 页内边界校验），旧的不完整 `bits[7:6]/bits[9:8]` 硬件回退删除；`svm_defs.h` 新增 `CPUID_NPT_FEATURE_DECODEASSIST (1<<7)`；`yghv_hv.cpp`（9461 行）在 `SvVirtualizeAllProcessors` 开头（建核线程前）缓存 CPUID 0x8000000A.EDX[7]；CR-write 适配器（约 5520–5672）改为 DA 字节优先（n 1..15 截 min(n,8)；n>15 损坏计数不取字节不自取指）→ n==0 走既有 ARCH-01c 自取指（`yghv_protect_guest_va_to_pa`+`MmGetVirtualForPhysical`，`range_ok` 页内 take 不跨页）→ 纯核心一次解码；`d.ok==0` 时 fail-closed：仅 `HvRecordFatal + KeBugCheckEx(0xE2, 0x20603, exitCode, rip, exitInfo1)`，之前不写 Cr3/Cr4/Padding1/NCr3/TlbControl/Rip、不调 fake-alt、不写 EventInj/Cr2、不用 `yghv_fail_degrade(BAD_CR)`；`d.gpr==4` 读 `StateSaveArea.Rsp`、`d.gpr==0` 读 `StateSaveArea.Rax`、其余 14 个用 `(&VpRegs->R15)[15-gpr]`；CR3/CR4 写入、fake-alt、TlbControl=1、Rip=NRip 等其余顺序与 ABI/asm/VPD 布局不变。

## 1. 实机步骤与读数

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 | `sc query` STOPPED；bin=`34038BB4…`/335,232，deployed=`84DC9D5B…`/334,208；boot=`2026-12-20 11:10:14`；备份 `84DC9D5B…` | PASS |
| 部署候选镜像 | `C:\yghv_pa.sys` = `34038BB4…`/335,232（服务 STOPPED） | PASS |
| `sc start yghvpa` | exit 0，`STATE : 4 RUNNING`（2 秒仍 RUNNING） | PASS |
| 加载日志关键行 | `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b12000`、`dev: link name = YuanGuardHV_f99c1db5`、`hv coexist dispatch`、`hv notify reg rc=0x0`、`hv core barrier: created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| 注册表 DeviceName | `YuanGuardHV_f99c1db5`（与日志一致） | PASS |
| 稳定运行（多秒后） | 再次查询仍 `STATE : 4 RUNNING` | PASS |
| `yghv_ctl.ps1 state` | exit 0：`state: active=0 pid=0 page_count=0` | PASS |
| `yghv_ctl.ps1 mem-view` | exit 0：`ready=0 main=0xC7B12000 alt=0xC7DED000 pages=0 observers=0 to_alt=0 to_main=0 failures=0` | PASS |
| `yghv_ctl.ps1 mem-engine` | exit 0：`selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0...` | PASS |
| `yghv_ctl.ps1 mem-bp` | exit 0：`count=0 hits=0 recorded=0 refusals=0 missed=0`、`by mode: npf=0 int3=0 dr=0` | PASS |
| `sc stop yghvpa` | exit 0，`STATE : 1 STOPPED` | PASS |
| 卸载日志关键行 | `regchan requests=0x0`；`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`hv invmrun at unload=0x0`、`hv host rsp mismatch=0x0`；`npt: reserve pages left=0x200`；`npt: island split refusals=0x0`；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`dr hits at unload=0x0`；`mem pte reads/writes/fail/wfail-bp=0`；`hv live vpd at end of unload=0x0` | PASS |
| 卸载后设备/注册表 | 注册表键存在但 `DeviceName` 缺值；`\\.\YuanGuardHV` 打不开（文件不存在） | PASS |
| 系统稳定性 | `LastBootUpTime=2026-12-20 11:10:14` 未变；系统日志 1001/6008 近 15 分钟无新事件；最新 Minidump 仍 `2026-12-20 00:33:55`（旧首测遗留） | PASS |

## 2. 部署与最终状态

- 复测通过后保持 t48/t46 镜像 `34038BB4…` 为最终已部署件：`bin == C:\yghv_pa.sys == 34038BB41EBD3458F865E9223948412C70865761B3C07C98C2702298FA339014`（335,232 字节，`-DeployCheck` PASS，exit 0），并同步 `docs/HANDOFF.md` image-hash 行为 `34038bb4…`。
- `docs_check.ps1`（YGHV_CHECK_STATS=logs\m3-gates-t4\check_stats.txt）：`PASS docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP，exit 0）。
- `validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS exit 0。
- 服务 `yghvpa` STOPPED；未 commit/push、未改 `.gitignore`。

## 3. 前置复审与门禁（详见各自报告）

- **独立代码复审**（子智能体 arch02b-review）：verdict **PASS**，无 High/Medium 缺陷；Low F1（模型 expected_sentinel 与适配器同构、T14 mutation 为夹具自检、未真跑变异；BAD_BYTES 状态无覆盖）/ Info F2–F4（不可达的 ci.ok==0 走 0x20603 路径、枚举值未用、KeBugCheckEx 后 return 不可达）。报告 `reports/M4-ARCH-02b-decode-review.md`。
- **独立门禁**（t48）：清空 `YGHV*` 干净重建 `BUILD_ID=20261220_124752`、镜像 `34038BB4…`/335,232 与 t46 逐字节一致；`validate-plan PASS records=22`；`docs_check` 无 SKIP；`source_citation` 121/120/1 HIST；`run_map_checks` PASS；`island_alloc`(0/88,139 funcs)/`island_write`(195)/`irql_contract`/`passive_api`(778)/`island_entry` **57 doors / 预算 60 PASS**（无新 door、无宏隐藏）/`eol`/`exit_rip_contract`(38 cases) 全 exit 0；模型 `cr_decode_model_v2` **ARCH02B_CR_DECODE_V2 pass=208 fail=0**、旧 `cr_decode_model` 10/10、`island_range` 11/11、context/retire/registry/reserve 全 PASS。报告 `reports/M4-ARCH-02b-decode-gates.md`。
- 构建读数：t46 `BUILD_ID=20261220_124011`；t48 干净重建 `BUILD_ID=20261220_124752`；镜像 `34038BB4…`/335,232；map `C9A130635F07AAEA871803B66C2E0053A057289200DB3BDBB15CF5C65A2051D3`/254,865 字节。

## 4. 局限（如实）

- 实机仅覆盖正常加载/运行/卸载路径；未在实机人为触发 CR-write 各类 16 GPR 源、DecodeAssist 有无、截断字节、规范硬件回退、失败 bugcheck 0x20603 路径（这些由 `cr_decode_model_v2` 208 用例与静态复审覆盖）。
- 规范硬件字段位域（bit63=1、bits[62:4]=0、GPR=bits[3:0]）依据 AMD APM Table 15-2 与 KVM/Xen 交叉核对（`M4-ARCH-02b-decode-prep.md`），**未在目标机实测原始 ExitInfo1**；若目标 CPU 无 DecodeAssist 且字节自取指也失败，将进入 fail-closed bugcheck（不写猜测值）。
- 自取指仍调用 `MmGetVirtualForPhysical`（ARCH-02a 的有界读路线已回退并搁置）；不声称“GIF=0 热路径零 MM”。
- ARCH-02a 仍为 partial（direct-map base 无可靠来源；ctx bounded 未启用）；ARCH-02c 遥测优化未开始。

## 5. 证据文件（归档 `plans/architecture-improvement/reports/evidence-M4-ARCH-02b-20261220/`）

| 文件 | 内容 |
|---|---|
| `arch02b-load.progress.log` | ARCH-02b `34038BB4…` 正常加载 trace（SHA 63213D05…） |
| `arch02b-unload.progress.log` | ARCH-02b 正常卸载日志（SHA 8E447A3C…） |
