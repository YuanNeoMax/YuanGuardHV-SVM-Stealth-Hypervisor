# M7（可选）：客户端 Rust 全量重构（R2）规划

> **状态：可选路线，暂搁置（2026-12-26 起）。** 本文档是规划存档，不排入当前主线。
> 触发条件见 §8 D6。与 docs/PLAN.md 主操作表解耦，不计入 418 条操作表。
> 依据：2026-12-26 客户端脚本 Rust 化可行性/风险/收益分析 + 三组只读实测。

## 0. 目标与三条不变量

把 PS 客户端（`tools/yghv_ctl.ps1` 7,802 行 + `core.ps1` 359 行 + 4 个 `.cs` 互操作 + 10 个探针脚本）重构为 Rust 客户端。验收以三不变量为准（README M6 同源原则）：

1. **IOCTL/op 数字不变**：63 个 IOCTL code、op 常量、错误码逐个对齐 `hv/common/control_ioctl.h`。
2. **golden 回复逐字节不变**：M5 报告 §9.7.2 基准（ETW/HIDEPAGE/APC/WIN 各族线格式、registry 56B 回复、PROC 17/INJECT 9/PT 14/WIN 4 子 op 布局）。
3. **输出行文本契约不变**：run.ps1/ctlstop.ps1 以 `Select-String` 消费的每一行（`hv core barrier: created…`、`invmrun at unload…` 等）逐字符一致——输出文本是接口，不是给人看的。

## 1. 范围（2026-12-26 实测清单）

| 组件 | 实测 | 去向 |
|---|---|---|
| `tools/yghv_ctl.ps1` | 7,802 行 / 105 子命令 / 462,838 B | → `yghv-ctl.exe` 子命令 |
| `tools/core.ps1` | 359 行（CreateFile/DeviceIoControl 收发 + 回复长度校验） | → crate `yghv-ioctl` |
| `yghv_ctl_native/mmf/tsc/mem.cs` 4 件 | ~28 KB P/Invoke + 偏移读取（含内联 Add-Type C#，yghv_ctl.ps1:5861 起） | → `repr(C)` 结构体 + `offset_of!` 编译期断言 |
| 10 个探针/证据脚本（yghv_probe*.ps1、yghv_evidence.ps1 等） | 20 处 `-File yghv_ctl.ps1` 子进程调用（实测：probe_exec:57、probe_membp:45、probe9640:43、probe9645:43、inject_dll_shellcode:40、run.ps1:28、ctlstop.ps1:11 等） | 决策点 D2：保留 PS 外壳调 exe（推荐）或同批 Rust 化 |
| `yghv_client/YghvCtl.java` + `native/yghv_ctl_jni.c` | 757 + 224 行，第二客户端 | 决策点 D1：R2 范围外（推荐，保住 C/Rust/Java 三语对账）或同批 |

## 2. 架构

```text
yghv-ctl/                     (cargo workspace)
├── yghv-ioctl/     收发核心：设备打开、DeviceIoControl、回复长度校验（core.ps1 等价物）
├── yghv-proto/     repr(C) 结构体 + op/错误码枚举 + offset_of! 断言（.cs 等价物）
│                   └── build.rs 生成 manifest.json（op 表、IOCTL code、OutputLength、子命令名）
└── yghv-ctl/       105 子命令分发 + 输出格式化（与 PS 逐行对拍）
```

关键设计：**manifest.json 由 `yghv-proto/build.rs` 从同一份 Rust 定义生成**（单一事实来源），门禁改读它——这是 42 处文本解析耦合的解法（§3）。

## 3. 门禁迁移矩阵（最大风险面：10 脚本 / 42 处命中，实测）

| 脚本 | 实测耦合形态 | 迁移方式 |
|---|---|---|
| `ioctl_buffer_size` | 正则抠 `Invoke-YghvIoctl -Code ([YghvCtlNative]::IoCtl(0x…)) … -OutputLength N`（L169） | 改读 manifest 的 `(code, output_length)` 表 ↔ C 头 `#define` 双向对账 |
| `command_parity` | 正则抠 `^yghv_ctl\.ps1\s+([a-z0-9-]+)` 命令表（L44） | manifest 的 command 表 ↔ Java 对账 |
| `client_undefined_vars` | PS 变量赋值/读取数据流 | Rust 编译器接管，**可退役**（退役要在门禁清单记账） |
| `struct_layout_check` | C 结构体 vs PS 分配 | 改对账 C ↔ manifest（`offset_of!` 断言值） |
| `ioctl_parity`（10 处命中）、`view_reason_check`、`view_op_exempt_check`、`service_name_check`、`rev_order_check`、`passive_api_check` | 各自文本锚点 | 逐个改为「C 头 ↔ manifest ↔ Java」三语对账，锚点写进 checker 注释留档 |

**过渡期双跑**：新旧 checker 并行绿一段时间才摘旧的（9.724 教训——任何文档/检查改动后整套重跑，以日志 `[FAIL]` 计数为准，不看退出码）。planted-defect 负自检按新形态重建，每个 checker 保留「变异能被抓住」自测。

**已知基线口径问题（M6 复审 F-02/F-09 关联）**：README 固化的 264/203 是 cache-miss 代口径（source_citation miss 全量自检 8 PASS/7 selftest；hit 复放只计 1 PASS/0 selftest，差 7）。R2 P3 切换 checker 时必须同时定「miss 全量 / hit 复放」双口径记账，否则切换前后计数不可比。

## 4. 分阶段实施（每阶段有退出判据，不过不进下一阶段）

| 阶段 | 内容 | 退出判据 |
|---|---|---|
| **P0 契约冻结** | 采集 105 子命令全量输出快照 + IOCTL 线格式 + registry 回复（golden 基准全量版）；写新旧对拍 harness | 基准快照入库；harness 能对同一镜像双跑并 diff |
| **P1 收发核心** | `yghv-ioctl` + `yghv-proto`（结构体/枚举/断言/manifest 生成） | 对拍：新收发层与 core.ps1 对同批 IOCTL 回复逐字节相同；`offset_of!` 断言全过 |
| **P2 命令面迁移** | 105 子命令按族分批（查询→mem→protect→inject/proc→pt→win…），每批落地即对拍 | 每批：输出行 diff=0、golden 回复逐字节同；整批完成前旧 PS 始终可用 |
| **P3 门禁切换** | 42 处 checker 迁移 + 负自检重建 + 双跑 + 双口径记账 | 新旧 checker 双绿；run_source_checks `[FAIL]=0` |
| **P4 探针/证据** | 按 D2：PS 外壳 `-File yghv_ctl.ps1` → `yghv-ctl.exe`（参数同构） | run.ps1/ctlstop.ps1/证据脚本读数与基线一致 |
| **P5 工具链** | cargo 进 build.bat、`rust-toolchain.toml` 锁版本、离线 vendor（D5）、与 /Brepro 同源同像纪律对齐 | 干净环境可复现构建；构建时间回退 <20% |
| **P6 实机切换** | 实机 golden 对拍 → 切默认客户端 → 回退窗口（旧 PS 客户端保留） | run.ps1+ctlstop.ps1 全链路读数逐项=基线；-DeployCheck/boot/1001/6008/Minidump 核对通过 |

## 5. 风险台账

| # | 风险 | 触发形态 | 缓释 | 验证 |
|---|---|---|---|---|
| R-1 | 门禁失守（42 处文本解析读不到新源） | checker 静默通过或全红 | manifest 单一来源 + 双跑过渡 + 负自检重建 | P3 判据 |
| R-2 | 输出行漂移 | Select-String 契约断、实机脚本误判 | 输出格式化集中一处，逐字符对拍 | P0 harness diff=0 |
| R-3 | 偏移/打包语义漂移 | win 分支式全 op BAD_ARG 重演 | repr(C)+offset_of! 编译期断言（结构性根治） | P1 断言 + 实机 win 族 |
| R-4 | 工具链供应链 | 干净机器构建失败 | rust-toolchain.toml 锁版本 + cargo vendor 离线化 | P5 干净环境构建 |
| R-5 | 并存期 parity 面扩大 | PS/Rust 双实现漂移 | 旧 PS 冻结只修 P0 级 bug；对拍 harness 常驻 | P2 每批对拍 |
| R-6 | 负自检资产失效 | checker 失去「能抓住变异」的证明 | 每 checker 重建 planted-defect 自检 | P3 自测输出 |
| R-7 | 工期失控 | 105 子命令低估 | 按族分批、每批可停可续 | 里程碑计数 |

## 6. 工作量估算与收益对照

- 等价物 ~13K 行 PS/C# → Rust 预计 8–12K 行 + 门禁迁移 2–3K 行。
- **合计约 30–45 人日**：P0 2–3 / P1 3–5 / P2 10–15 / P3 5–7 / P4 3–5 / P5 2–3 / P6 3–5。与 M5+M6 同量级或更大。
- 收益：偏移/打包类 bug 编译期根治（repr(C) + offset_of!）；环境脆弱类整类消失（PS 5.1/7 双路径、PSModulePath、Add-Type 位数、GBK、Write-Host 管道——本树坑表约一半在此）；探针提速（免 powershell 进程 + Add-Type）；单二进制分发。内核侧零改动（纯用户态）。
- **替代路线对照**：R3（仅互操作层 Rust 化为 `yghv-ioctl.dll`，PS 表层不动）性价比最优、门禁零改动；R2 的额外收益集中在命令面类型安全与单二进制，代价是 §3 整套门禁迁移。若 R2 启动后工期失控，可降级为 R3 终态。

## 7. 验证总则（无论走哪条路线）

同一组探针在旧/新路径上对同一镜像跑：golden 回复逐字节比对 + `yghv_ctl` 输出行 diff 为空 + 全套门禁 `[FAIL]=0` + 实机 run.ps1/ctlstop.ps1 读数与基线一致。

## 8. 决策点（启动前必须逐项拍板）

- **D1** Java 客户端/JNI 是否同批 Rust 化（推荐：不化，保住三语对账）
- **D2** 探针脚本：保留 PS 外壳调 exe（推荐）还是全 Rust 化
- **D3** 旧 PS 客户端保留多久（推荐：P6 后留一个完整发布周期再删）
- **D4** manifest 生成时机（推荐：build.rs 构建期生成，杜绝运行期漂移）
- **D5** Rust 工具链：离线 vendor（推荐，供应链可控）vs 构建机网络安装
- **D6** 启动时机（推荐：M6 收口全部落地 + 复审 findings 修复 + 完整实机验证通过、门禁基线双口径记账之后再开 P0）

## 9. 搁置记录

- 2026-12-26：规划完成，用户裁定「计入 plan 作为可选项，放到一边，处理眼前的」。本路线转入搁置；恢复条件 = 用户明确指令启动，且 D1–D6 全部拍板。搁置期间不为其改动任何代码/资源。
