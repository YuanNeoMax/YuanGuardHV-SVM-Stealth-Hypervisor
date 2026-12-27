# M6 完成判定（2026-12-27 00:44，captain 独立实跑）

## 判定：M6 彻底完成（PASS）

M6「行为不变的拆分」共四轮：main.c（trace/诊断辅助）、protect.c（诊断缓冲/配置持久化/hook 指令）、control/ 域迁移（protect/mem）、features/ 域迁移（A ETW / B HIDEPAGE / C APC / D WIN / E PROC / F INJECT / G PT）+ PowerShell 模块拆分；并已闭环 verifier 提出的 4 个低危观察项（O1–O4）。

## 证据（本轮 captain 亲自实跑，非引用成员自述）

| 项 | 命令/方法 | 结果 |
|---|---|---|
| arch04 元数据门 | `tests/arch04_metadata_check.ps1` | **EXIT=0，83 PASS / 0 FAIL** |
| 引用完整性 | `tests/source_citation_check.ps1` | **EXIT=0，0 FAIL**；every citation points at a real, non-blank line |
| 全量源门禁 | `tests/run_source_checks.ps1` | **EXIT=0，ALL SOURCE CHECKS PASS，52 脚本 / 264 PASS / 203 自检，[FAIL]=0**（424 文件 keyInputsValid=True） |
| 单测（O3） | `test_command_metadata_model.py`，repo 根与 m5/ 双目录 | **两处均 Ran 36 tests / OK / EXIT=0** |
| evidence 全量 | 自写脚本解析全部 op evidence 的 file:line 并逐条验证 | **221 条 file:line 引用，BAD=0**（文件存在、行号在范围、行非空） |
| 镜像身份 | `Get-FileHash` bin vs 部署件 | `E8DE39AB25591B446DF05AB0E3EAF9ABC19F8E13E20B12C4EE2B49A3BA698451` / 339,840，**MATCH=True** |
| 系统状态 | `sc query` / boot / 事件 / Minidump | STOPPED；boot `2026-12-25 18:48:25` 未变；近 1h 无 1001/6008；Minidump 仍 `2026-12-20 00:33:55` |

## 4 个观察项闭环明细

| 项 | 处置 | 独立验收 |
|---|---|---|
| O1 `golden_run.ps1` 采样独占读 + `hide_count_zero` Boolean | 改为 `Get-JsonSample`（5 次重试/100ms，失败降级 SKIP 并计数）+ 标量解析 `liveCount` | 双引擎 `PARSE_OK`；采样点清零；`Mark` 第二实参恒为 bool |
| O2 metadata `evidence` 行号陈旧 | 扩大排查后重写 **177 条**（原判仅 13 条 ABC；实测全库 221 条引用里 177 条指向错误位置）+ 保持 4000 行 CRLF、非 evidence 字段变更 0 | model `--check` EXIT=0；arch04 83/0；citation EXIT=0；**221 file:line BAD=0** |
| O3 陈旧单测 20/36 FAIL | 单测与门禁统一取源口径（注入 `load_handler_sources`）+ 重锚陈旧行号 + 修 `test_removed_handler_definition_caught` 的空操作假绿 | 双目录 36 tests OK；arch04 仍 83/0；8 条负自检仍被捕获 |
| O4 基线日志缺口 | README 新增 §5：缺口三份、成因（`golden_run.ps1` 无 channels 阶段）、替代对照表、镜像一致性、使用约束、改进项 | 21 条路径 `Test-Path` 全 True；`CRLF=0 LF=124`；docs_check EXIT=0；**基线内 E8DE 提及 0 次（未被污染）** |

## 如实记录的限制（不影响判定）

- `hide_count_zero` 是否真写入 `result-hide.json` 需实机复跑确认；t1 任务书禁实机，仅离线夹具证明代码正确。下次实机窗口一并确认。
- `NPT_RAW/bitmask_clear` 唯一一条 evidence 行（`control_device.c:2595`）与模型锚点 `branch_line=2594` 不同：2595 是「把 FLUSH_TLB 从 clr 摘出」的实际操作行（更利于读者核对），`branch_line` 保持 2594 不动。已记录。
- INJECT early(op14) 与 66D7 基线的 HIDE IOCTL 写者页 unhide FAIL 两处「不可当 golden」项，按既有口径不计入、不判失败。

## 附带产生的实际收益

- **修复了 177 条错误的 evidence 定位**（含 M6 上一轮 control/ 迁移遗留的整批旧行号与 87 条越界到 5397 而文件仅 3803 行的引用）——这不是「补观察项」，而是消除了元数据里一批会误导后续工作的错误证据。
- **消除了 O3 中一处潜在假绿**：`test_removed_handler_definition_caught` 原先对已只剩声明的 `control_device.c` 做 `replace`，变异是空操作；现改为对真正持有定义的文件变异并断言 owner。

## 结论

M6 全部四轮拆分与 PowerShell 模块拆分完成，4 个观察项闭环，三连门禁与部署一致性全绿。**M6 收口完成，可进入 U-01。**