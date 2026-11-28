# 计划归纳：YuanGuardHV 架构与工程化改造

> 决策记录：docs 采用「一份主 + 一份操作表」。主 = `docs/HANDOFF.md`，操作表 = `docs/PLAN.md`（418 条）。
> 其余文档内容并入或归档。代码质量排最后。

## 阶段 0：基线冻结（半天）

1. `git bundle create ../yuanguard-pre-refactor.bundle --all` + 备份 tag。
2. 记录基线：`ALL SOURCE CHECKS PASS`（42/166/120）、镜像 hash、`pt rev` 两条读数。
3. 建分支 `refactor/arch`，主分支不动。

## 阶段 1：文档收敛（1 天）

| 动作 | 细节 |
|---|---|
| 建 `docs/HANDOFF.md`（≤800 行） | ① 状态块（驱动/镜像/boot/设备名/门禁数字，从 HANDOFF 末尾搬来并前置）② 活跃清单（ISSUES 的 P0/P1 未结案项）③ 路线图指针（当前阶段 + 下一件事 + 链到 PLAN.md）④ 最近记录（9.691–9.695，倒序）|
| `docs/PLAN.md` 保留 | 418 条路线图、分阶段下一步、当前阻塞不动 |
| 切段归档 | `archive/handoff/9.617-9.660.md`、`archive/handoff/9.661-9.690.md`；`archive/v0.4.3/EVIDENCE.md`（上机实测 599 行 + 附录 A/B）；`archive/reference/REFERENCE_CRACKERDRV.md` |
| 删除 | `INDEX.md`（职能消失）、`QUICKSTART.md`（并入状态块）、`ISSUES.md`（并入活跃清单）、`RELEASE_0.4.3.md`（能力面并入 HANDOFF 开头，证据归档）|
| `docs_check.ps1` 改造 | 第 2 项哈希锚点 → HANDOFF 状态块；第 3 项（索引行数）废除；第 10 项改为「HANDOFF 最近记录段 + PLAN 阶段号」双锚；第 11 项改为「记录段数 = 索引段数」|
| 自检保真 | `docs_check_selftest.ps1` 的 13 条 planted defect 必须全部仍能报枪 |
| README 第 430–441 行 | 文档表格从 7 个路径重写为 2 个 + archive 一句 |

验收：`ALL SOURCE CHECKS PASS`、`docs/` 根只剩 2 份 md、每步一个提交。

## 阶段 2：仓库卫生（半天）

1. `.gitignore` 补 `logs/`。
2. `reference/SymbolicAccessKM.lib`（1.1 MB）移出跟踪：`git rm --cached` + 写进 `reference/README.md` 说明获取方式；`backup_stable_70888311.sys` 删除或移入 `thirdparty/`。
3. `git gc --aggressive` 回收松散对象（36 MB → 预计 ~5 MB；**不改写历史**）。
4. 提交历史**不改写**：654 条是英文 conventional、单条单事，够干净；不跑 filter-repo，避免 force push 与副本作废。

## 阶段 3：版本面接上（1 天）

1. CHANGELOG 补 9.605–9.695 段，按「能力面 / 稳定性 / 工具链」三栏压缩，**Breaking** 单独标。
2. 补 tag：`v0.5.0` 作本轮架构改造里程碑（annotated tag + CHANGELOG 小节 + 该 tag 重建的镜像 hash）；中间的 9.605–9.695 若需可回溯，按 `v0.4.17`…递增或直接用 CHANGELOG 小节索引，不补几十个 tag。
3. Release notes 模板固定三块：能力面变化 / 上机取证读数 / 已知限制。
4. README 拆分：对外 `README.md` 只讲反作弊那一半（项目硬规则）；开发者内容进 `docs/HANDOFF.md` 架构节。

## 阶段 4：源码拆分（按风险升序，每个文件一次提交）

| 序 | 目标 | 现状 | 拆法 | 风险 |
|---|---|---|---|---|
| 4.1 | `main.c` | 6,379 | 入口/卸载 → `loader/main.c`；NPT setup → `npt_setup.c`；**self-test 约 4,900 行 → `tests/selftest/`** | 低 |
| 4.2 | `yghv_ctl.ps1` | 7,750 | `Ctl.Core.psm1`（IOCTL 传输 + qword 编解码）+ 每域一个 `.psm1`，主脚本只 dispatch | 中低 |
| 4.3 | `control_device.c` | 4,481 | `dispatch_ioctl` 的每个 case 抽 `static NTSTATUS handle_opNN(...)`，再按域分文件 | 中 |
| 4.4 | `protect.c` / `yghv_proc.c` | 3,132 / 2,997 | arm / NPF / watchdog；walk / token / mem | 中 |
| 4.5 | 目录重排 | — | `arch/ vmexit/(island/) mem/ features/ control/ loader/ common/` | 中 |
| 4.6 | `svm_simplevm206.cpp` | 8,594 | 按 VMEXIT code 分 TU；岛内代码独立目录 | **高** |

纪律（每个拆分提交都必须满足）：
- 一次只动一个文件，提交内**零逻辑改动**；
- `build` 绿 + 42 门禁绿 + map checks 绿；
- **至少一条上机判据**（`pt rev` / `mem-bp` / `inject ctx` 任选），镜像 hash 变化不作验收标准。

## 阶段 5：代码质量（最后做，作为长期基座）

1. 编译器告警：clang-cl `-W4` 建存量基线，`build.bat` 加 `-Werror` 开关 + suppress 清单，每周降一批。
2. `PSScriptAnalyzer` 接入 7,750 行 PowerShell（当前零检查）。
3. 纯计算模块抽用户态静态库（`pe_parser` / `yghv_offsets` / `yghv_crypto` / `yghv_sig` / `mem_pte`），跑真实单元测试。
4. GitHub Actions：Windows runner 上跑「编译 + 42 门禁 + PSScriptAnalyzer + 单元测试」。

## 里程碑与验收

| 阶段 | 完成标志 |
|---|---|
| 1 | `docs/` 根 2 份；docs_check 全绿且自检 13 条全中 |
| 2 | `.git` < 10 MB；无被跟踪的二进制/日志 |
| 3 | tag、CHANGELOG、README 三者与当前代码（9.695）一致 |
| 4 | 单文件最大 ≤ 2,000 行（svm 例外，≤ 3,000）；每次拆分都有上机读数 |
| 5 | CI 每次 push 自动跑；告警基线与单元测试进主干 |

## 待你拍的唯一一件事

版本里程碑挂 `v0.5.0`（架构改造）还是继续 `v0.4.17` 往上堆？其余我按上表自行决策。
