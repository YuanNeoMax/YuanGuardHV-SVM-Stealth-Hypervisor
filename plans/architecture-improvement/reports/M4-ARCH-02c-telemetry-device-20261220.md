# M4 ARCH-02c 实机报告：每 VCPU 遥测计数槽 + PASSIVE 聚合（2026-12-20）

- 日期：2026-12-20 14:09–14:10（本地，Asia/Shanghai）；角色：captain（lead）在本机执行。
- 证据类别：**实机验证（device-current，本轮实际镜像）**。
- 镜像：`bin\yuanguard_hv.sys` = `78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`（335,744 字节；t50 构建 BUILD_ID=20261220_134931，t52 独立干净重建 BUILD_ID=20261220_135647 逐字节一致可复现）；最终部署 `C:\yghv_pa.sys`，`verify_artifact.ps1 -DeployCheck` PASS。
- 前序镜像：ARCH-02b `34038BB4…`（335,232）测试前备份于 `work\device-arch02c\yghv_pa.34038BB4.before-arch02c.backup.sys`。
- 证据归档：`plans/architecture-improvement/reports/evidence-M4-ARCH-02c-20261220/`（原始日志同时保留在 `work\device-arch02c\`）。
- 实现要点：仅改 `yghv_hv.cpp`（9461→9514 行，+53，SHA `9ED09BA4…`）；新增 64 槽 × 704B 64B 对齐的 `g_yghv_hvTele[]`（`exits`、`byCode[78]`、`vmmcalls`、`handlerTscTotal`、`handlerTscCount`、pad[48]；`static_assert` 校验大小/对齐；`SLOTS==SVM206_MAX_VPD==64`）；`HvTeleSlot(VpData)=((ptr>>12)&63)` 纯位运算（无调用/无 `KeGetCurrentProcessorNumber`/无分配/不改 VPD/VMCB）；热路径 4 类计数改为槽内原子（`exits`、`HvExitCountSlot`/`byCode`、`VMEXIT_VMMCALL vmmcalls`、Exit `handlerTscTotal/Count`）；旧全局 `g_yghv_hvExits/g_yghv_hvExitByCode/g_yghv_hvVmmcalls/g_yghv_hvHandlerTscTotal/Count` 全部删除（无旧别名/双写）；读侧 PASSIVE `HvTeleLoad64` 普通对齐 64 位 volatile load，`HvTeleSumExits/Code/Vmmcalls` 对 64 槽求和，`exit_codes_observed`/`exit_count_of`/`handler_tsc_read`（reset 逐槽清零）/`exits_count`/`vmmcalls_count` 全部聚合，extern-C 签名与 IOCTL 语义不变；`main.c`/`control_device.c` 未改。未动 sentry/TSC 策略原子/CPUID 策略/环索引/ASM `g_inVmrunCount`/HvStormWatch/INT3·DR 计数/asm/VPD/VMCB。

## 1. 实机步骤与读数

| 步骤 | 读数 | 判定 |
|---|---|---|
| 测试前 | `sc query` STOPPED；bin=`78A080BF…`/335,744，deployed=`34038BB4…`/335,232；boot 实读 `2026-12-20 11:06:30`；备份 `34038BB4…` | PASS |
| 部署候选镜像 | `C:\yghv_pa.sys` = `78A080BF…`/335,744（服务 STOPPED） | PASS |
| `sc start yghvpa` | exit 0，`STATE : 4 RUNNING`（2 秒仍 RUNNING） | PASS |
| 加载日志关键行 | `entry`、`npt_init ok`、`npt: reserve pages=0x200`、`npt set ok`、`regchan started=0x1`、`hv ncr3=0xc7b1b000`、`dev: link name = YuanGuardHV_2c24bccc`、`hv coexist dispatch`、`hv notify reg rc=0x0`、屏障 `created=0xc ready=0xc failed=0x0 waits=0x1`、`hv entry rc=0x0` | PASS |
| 注册表 DeviceName | `YuanGuardHV_2c24bccc`（与日志一致） | PASS |
| 稳定运行（3 秒后） | `STATE : 4 RUNNING` | PASS |
| `yghv_ctl.ps1 state` | exit 0：`state: active=0 pid=0 page_count=0` | PASS |
| `yghv_ctl.ps1 mem-view` | exit 0：`ready=0 main=0xC7B1B000 alt=0xC7DED000 pages=0 observers=0 to_alt=0 to_main=0 failures=0` | PASS |
| `yghv_ctl.ps1 mem-engine` | exit 0：`selection=auto api reads=0 writes=0 fail=0 pte reads=0 writes=0 fail=0 fallbacks=0...` | PASS |
| `yghv_ctl.ps1 mem-bp` | exit 0：`count=0 hits=0 recorded=0 refusals=0 missed=0`、`by mode: npf=0 int3=0 dr=0` | PASS |
| `sc stop yghvpa` | exit 0，`STATE : 1 STOPPED` | PASS |
| 卸载日志关键行 | `regchan requests=0x0`；`hv core reap: threads reaped=0xc unreaped=0x0`；`hv unload: live core threads left=0x0`；`hv invmrun at unload=0x0`、`hv host rsp mismatch=0x0`；`npt: reserve pages left=0x200`；`npt: island split refusals=0x0`；`hv vpd residual before=0xc invmrun=0x0 stopped=0xc freed=0xc slots cleared=0xc reason=0x0`；`hide live at unload=0x0`；`dr hits at unload=0x0`；`mem pte reads/writes/fail/wfail-bp=0`；`hv live vpd at end of unload=0x0` | PASS |
| 卸载后设备/注册表 | 注册表键存在但 `DeviceName` 缺值；`\\.\YuanGuardHV` 打不开（文件不存在） | PASS |
| 系统稳定性 | `LastBootUpTime=2026-12-20 11:06:30` 测试前后未变；系统日志 1001/6008 近 15 分钟无新事件；最新 Minidump 仍 `2026-12-20 00:33:55`（旧首测遗留） | PASS |

## 2. 部署与最终状态

- 复测通过后保持 ARCH-02c 镜像 `78A080BF…` 为最终已部署件：`bin == C:\yghv_pa.sys == 78A080BF4606F2D95A3FD1553060D117FF51F36857BDA27C4D097886F7E9FCF7`（335,744 字节，`-DeployCheck` PASS，exit 0），并同步 `docs/HANDOFF.md` image-hash 行为 `78a080bf…`。
- `docs_check.ps1`（YGHV_CHECK_STATS=logs\m3-gates-t4\check_stats.txt）：`PASS docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP，exit 0）。
- `validate-plan.ps1` PASS records=22；`source_citation_check.ps1` PASS exit 0。
- 服务 `yghvpa` STOPPED；未 commit/push、未改 `.gitignore`。

## 3. 前置门禁与局限（详见各报告）

- **t52 独立门禁**：清空 `YGHV*` 干净重建 `BUILD_ID=20261220_135647`、镜像 `78A080BF…`/335,744 与 t50 `134931` 逐字节一致；`validate-plan PASS records=22`；`docs_check` 无 SKIP；`source_citation` 122/121/1 HIST；`run_map_checks` PASS；`island_alloc`(0/88,140 funcs)/`island_write`(195)/`irql_contract`/`passive_api`(140/778)/`island_entry` **57 doors / 预算 60 PASS**（无新 door）/`eol`/`exit_rip_contract`(38 cases) 全 exit 0；模型 `telemetry_model.py --source` **ARCH02C_TELEMETRY pass=30 fail=0**（T1–T9）、`cr_decode_model_v2` 208/0、旧 m2 10/0、`island_range` 11/0、context/retire/registry/reserve PASS；源码审计 `yghv_hv.cpp` 中旧 5 个全局名均 0 次、`g_yghv_hvTele` 16 次、热写 `InterlockedIncrement64(&g_yghv_hvTele[teleSlot].exits)/.vmmcalls`、`InterlockedExchangeAdd64(&g_yghv_hvTele[teleSlot].handlerTscTotal`、`HvTeleLoad64(&g_yghv_hvTele[i].exits)` 存在；`KeGetCurrentProcessorNumber` 全文 11 次均既有注释/代码调用，不在 telemetry slot helper。报告 `reports/M4-ARCH-02c-telemetry-gates.md`。
- **局限（如实）**：实机仅正常加载/运行/卸载路径与 IOCTL 控制面 exit 0；**未做性能基准测量**（固定负载 handler-cost/exits/TSC 吞吐待测；“按性能测量决定保留”的度量尚未执行，当前仅功能/静态/模型证据）；哈希槽碰撞仅合并计数（正确但热点 VPD 碰撞仍同槽内竞争，64 槽固定）；PASSIVE 聚合为非原子跨槽瞬时快照（单槽字段单调无撕裂、允许滞后/非一致；handler TSC total/count 分槽读可能跨窗口；reset 非停止世界）；`HvTeleLoad64` 依赖 x64 对齐 64-bit load 单拷贝原子（未 dumpbin 反汇编复核）；v1 未消除 sentry/TSC 策略/环索引/ASM `g_inVmrunCount` 等争用，不夸大收益；未做实机并发碰撞/高速计数对比测量。
- ARCH-02a 仍为搁置（bounded direct-map 未启用；ctx_dm_init 实机 stage=2 失败）；ARCH-02b 已完成并实机通过；ARCH-02c 本报告实机正常路径通过。

## 4. 证据文件（归档 `plans/architecture-improvement/reports/evidence-M4-ARCH-02c-20261220/`）

| 文件 | 内容 |
|---|---|
| `arch02c-load.progress.log` | ARCH-02c `78A080BF…` 正常加载 trace（SHA 0FD180AF…） |
| `arch02c-unload.progress.log` | ARCH-02c 正常卸载日志（SHA AEF198E5…） |
