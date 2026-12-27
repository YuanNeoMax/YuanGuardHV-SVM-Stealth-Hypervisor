# ARCH-04 M5 — 命令元数据单一来源、静态门禁与 t6 修复报告

- 任务：t2 implementation（attempt 1ec9b66f-2bf6-491d-9f49-6874f6b4fe57）→ t6 repair-round-2（attempt 4b5de354-e225-4092-92ad-5ed9f3c49af7，修复 t4 的 F1–F4）
- 规格依据：`plans/architecture-improvement/reports/ARCH-04-M5-command-metadata-spec.md`（t1）
- 状态：离线实现与验证完成；未改 `YuanGuardHV/hv/**` 运行时 C 行为/ABI/IOCTL 数值，未构建、签名、部署、操作设备、重算镜像 hash、git commit/push。

## 1. 交付物与最终文件指标

| 路径 | 行数 | SHA256 前16位 | 性质 |
|---|---:|---|---|
| `plans/architecture-improvement/m5/command_metadata.json` | 3718 | `243FF9EC49CFACEE` | 机器可读单一来源元数据（本轮未改） |
| `plans/architecture-improvement/m5/command_metadata_model.py` | 1299 | `CE1E17A419D06D2B` | t6 修复：F1/F2/F3 |
| `plans/architecture-improvement/m5/test_command_metadata_model.py` | 353 | `C72FEF7D48C97F90` | t6 修复：27→36 条离线 unittest |
| `plans/architecture-improvement/m5/README.md` | 40 | `BB38D4B6484CB624` | 更新 schema 说明为新计数/新测试数 |
| `YuanGuardHV/tests/arch04_metadata_check.ps1` | 65 | `875F9BDB4EB1E667` | PowerShell 门禁（本轮未改） |
| `YuanGuardHV/tests/run_source_checks.ps1` | 563 | `B9EB2401EDBE2FF4` | t6：恢复 48 脚本原版后把 arch04 纳入正常 `$scripts`/计数（无 uncountedScripts/无排除） |
| `YuanGuardHV/tests/docs_check.ps1` | 699 | `5737F1498B635529` | 已恢复 t2 前原样，与 `work/m5arch04/backup/docs_check.ps1` 同哈希 |
| `README.md` | 584 | `50E02206C015E167` | 同步 tests 检查器计数 50→51 与 stats 48/178/122→49/233/172 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182 | `D0304F5AD8E6CFEC` | 同步 49 源级脚本 / 233 PASS / 172 自检 |
| `YuanGuardHV/tests/README.md` | 253 | `0D862207ECD516AE` | 新增 arch04 门禁说明行；计数以真实运行 stats 为准 |
| `plans/architecture-improvement/reports/ARCH-04-M5-metadata-impl.md` | 本文件 | — | 本报告（t2 原内容已按 t6 修复后事实重写） |

备份：本轮修改的既有文件均先复制到 `work/m5arch04/backup/`（本轮新增 `r2__command_metadata_model.py`、`r2__test_command_metadata_model.py`、`r2__README.md`、`r2__ARCH-04-M5-metadata-impl.md`、`r2__QUICKSTART.md` 等；`backup/docs_check.ps1`、`backup/run_source_checks.ps1` 仍为 t2 前原件）。

证据文件（`work/m5arch04/`）：`r2_arch04_gate.log`、`r2_run_source_checks.log`、`r2_run_source_checks_exit.txt`、`check_stats.txt`、`r2_docs_check.log`、`r2_validate_plan.log`、`r2_source_citation.log`、`r2_emit_current.log`、`r2_CURRENT.md`、`r1_check_stats.txt`。

## 2. 元数据与门禁设计（t2 基线 + t6 补强）

- `command_metadata.json`：`schema=yghv.arch04.command-metadata.v1`，63 个 IOCTL family / **221** 条 op 记录 / 6 个 registry cmd。family 主键、函数号 0x800..0x83E、完整 CTL 码、dispatch case、handler 定义、auth/context 分类均与源一致。
- 覆盖：`SET_TARGET`…`APC` 全部 63 个 `IOCTL_YGHV_*`；含 `EXITMASK` 0/default、`SHARE` 3/default、`PA/SENTRY` fallback、`NPT_RAW_SCAN` 3 行；PROC(17)/INJECT(9)/PT(14)/WIN(4) 外部 op 对照头文件枚举并保留 `verified=false`。registry 6 cmd（PING/ETW_QUERY/ETW_APPLY/HIDE_PAGE/UNHIDE/APC_RUN）逐项核对枚举、值、case 行、callback/response、magic/size。
- 模型在读入时先做 `mask_c_like`：掩码 `//`、`/* */`、字符串/字符字面量内容，并新增 `_mask_false_preprocessor` 对 `#if 0` 等恒假预处理分支按行置空（保留长度/换行）；`#else/#elif` 真实活跃分支保留，`#if defined(...)` 未知宏视为活跃以保留真实 `GET_LASTHIT` 条件 case。
- selector 双向校验：`single` 31、`switch_op` 12、`if_len` 6、`if_len_op` 2、`if_op` 7、`bit_branch` 1、`external_op` 4。

### t6 对 F1–F4 的修复

**F1 — switch_op 族的 if_len 记录**：`_validate_switch_ops` 新增 `top_level_ifs(func)` 中含 `in_len` 的顶层 if 与元数据 `kind=if_len` 的 `branch_line` 双向集合校验，并核对每行等于真实 if 行（同时检测重复 if_len）。当前 7 个族（VIEW/WATCH/TIME/CACHE/GUARD/FRAME/BP）的读统计分支 3356/3137/3293/1810/2593/2827/2943 全部匹配。删除 VIEW 3356、漂移 3356→3357、删除/漂移 BP 2943 均失败（self-test 4 条 + unittest）。

**F2 — 非数值/fallback 记录的源码侧行号**：
- `fallback`：PA 2239（最后一个 `out[0]=0;` fallback）、MEM_COOP 4930 / SELFMAP 1788（首个 `status = STATUS_INVALID_PARAMETER;`）、NPT_RAW_SCAN 4414（`if (op != 0 && op != 1)`）、SENTRY op0 2091（`if (out_len >= YGHV_SENTRY_OUT_QWORDS ...)`）；遗漏、重复、行漂移均报错。
- `implicit_default`：LINK_HIDE 3809 / HANDLER_COST 2363 / GUEST_START 2278 均核对真实 `if (in_len ...)` 读取 op 的所在行，并核对 op==0。
- `else_branch`：NPT_RAW_SCAN op0 4438 核对真实 `} else {` 所在行；`op_range`：LINK_HIDE op1/op2 3813 核对 `if (op >= 1)` 边界行且连续覆盖 1、2；`forwarded_other` 3813 同一真实边界行；遗漏/漂移/额外均报错。
- `bit_branch`：NPT_RAW 四条记录逐项推导源码行并双向核对：`bitmask_read`=4529（跳过 `extern` 原型、取首个 `npt_get_entry` 调用）、`bitmask_clear`=4517（`if(clr)`/`npt_write_entry`/`YGHV_NPT_AD_MASK` 所在清除块的开括号行，即 `wantFlush` 剥离前一行）、`bitmask_reject`=4521、`bitmask_flush`=4574。注：metadata 的 `branch_line` 4517 原即块起始行，F2 以“来源推导锚点必须等于该行”方式校验，未改 metadata；若源码/元数据漂移一行即失败。
- `external_op`：每条记录 `enum` 字段由“有才比”改为必填且逐项等于头文件真实枚举名；缺字段报 `missing enum in metadata: ...`；`external_dispatcher` 与 op 的 `dispatcher` 字段核对 `yghv_{proc,inject,pt,win}_dispatch`。
- 变异用例：built-in self-test 从 13 条增至 **50 条**（新增 F1 4 条；F2 对上述 15 类各做遗漏+漂移共 30 条 + external enum 1 条；F3 2 条）；unittest 从 27 条增至 **36 条**（新增 9 个测试覆盖 F1/F2/F3，全部通过）。

**F3 — 恒假预处理**：`mask_c_like` 尾部调用 `_mask_false_preprocessor`，`_eval_pp_condition` 仅对纯整数常量表达式求值，未知标识符/`defined()` 保持活跃；`#if 0`、`#elif 0`、已知真后的 `#else` 整段按行空格化。自测固定：`#if 0 case 77 / #else case 0` 中 77 被掩码、0 保留；把真实 `case IOCTL_YGHV_VIEW:` 包进 `#if 0/#endif` 后报 `missing dispatch case for IOCTL_YGHV_VIEW`。

**F4 — 计数契约恢复**：`YuanGuardHV/tests/docs_check.ps1` 恢复为 t2 前原件（哈希 `5737F149...` 与备份一致）；`run_source_checks.ps1` 恢复后仅把 `arch04_metadata_check.ps1` 加入正常 `$scripts`，无 uncountedScripts、无排除分支。实跑统计 **scripts=49 passes=233 selftests=172**（原 48/178/122 + 1 个脚本 + 55 条门禁 PASS，其中 50 条 self-test）；README/QUICKSTART/tests README 同步为 51 个 tests 脚本、49 个计入 PASS、2 个 docs 检查器不计入，以及 49/233/172。

## 3. 最终验证命令与实测输出

### 3.1 验收命令

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1
```

实测退出码 **0**；`work/m5arch04/r2_arch04_gate.log`：**55 条 `[PASS]` / 0 `[FAIL]`**，其中结构 4 条、`self-test` 50 条、gate complete 1 条。开头：

```text
[PASS] metadata schema yghv.arch04.command-metadata.v1: 63 IOCTL families, 221 op records, 6 registry commands
[PASS] IOCTL dispatch: 63 header defines <-> 63 metadata families <-> real handler symbols; values match control_ioctl.h
[PASS] IOCTL ops: selector-specific bidirectional branch checks passed for all 63 families
[PASS] registry: 6 YGHV_RC_* enum commands <-> yghv_rc_dispatch cases; key-write-ACL/POST classification consistent
... 50 x [PASS] self-test ...
[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)
```

### 3.2 离线 unittest

```powershell
python -m unittest discover -s plans/architecture-improvement/m5 -p test_command_metadata_model.py -v
```

实测：`Ran 36 tests in 5.456s` / `OK`，退出码 0。

### 3.3 模型直接运行

```powershell
python plans/architecture-improvement/m5/command_metadata_model.py --check --self-test
```

实测退出码 0：4 条 `--check` PASS + 50 条 self-test PASS。

### 3.4 完整源级检查（新门禁计入正常统计）

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/check_stats.txt
```

```text
EXITFILE=0
scripts=49 passes=233 selftests=172  (written to work\m5arch04\check_stats.txt)
ALL SOURCE CHECKS PASS
```

`work/m5arch04/r2_run_source_checks.log`：`[RUN] arch04_metadata_check.ps1` 段有 55 条 `[PASS]`；全日志共 **253 条 `[PASS]` / 0 条 `[FAIL]`**（含 2 个 docs 不计入 stats 的 PASS 行与 arch04 的 55 行）。`r2_run_source_checks_exit.txt` 为 `0`；`check_stats.txt` 为 `scripts=49 passes=233 selftests=172`。

注意：runner 循环内 `docs_check.ps1` 读取的 stats 是“上一轮”的，因此独立运行 `docs_check.ps1` 使用本轮 stats 才得到最终计数判定：

```powershell
$env:YGHV_CHECK_STATS='D:\yuanguard\work\m5arch04\check_stats.txt'
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1
```

实测退出码 0：`[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无计数 SKIP；`work/m5arch04/r2_docs_check.log`）。

### 3.5 其它要求的复跑

```text
powershell -NoProfile -ExecutionPolicy Bypass -File plans\architecture-improvement\schema\validate-plan.ps1
  exit 0: PASS records=22   (work/m5arch04/r2_validate_plan.log)
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tests\source_citation_check.ps1
  exit 0: 124 citations in 5 documents; 123 resolved + 1 [HIST]; every source citation points at a real, non-blank line; 8 PASS; (work/m5arch04/r2_source_citation.log)
powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV\tools\emit_current.ps1 -Out work\m5arch04\r2_CURRENT.md
  exit 0: wrote work\m5arch04\r2_CURRENT.md; bin/deployed SHA256 5FD21463...B462/338304 bytes match; yghvpa STOPPED; HEAD 6c022807; plan PASS records=22; (work/m5arch04/r2_emit_current.log)
```

（`emit_current.ps1` 只读采集，未覆盖 `docs/CURRENT.md`，未改镜像；其 `untracked`/`tracked_dirty` 列表是整个工作树快照，含本任务之外既有改动。）

## 4. 备份、范围与边界说明

- 被改既有文件均已先备份到 `work/m5arch04/backup/`：本轮 `command_metadata_model.py`、`test_command_metadata_model.py`、`m5/README.md`、`ARCH-04-M5-metadata-impl.md`、`README.md`、`QUICKSTART.md`、`tests/README.md` 的 `r2__*` 副本；`docs_check.ps1` 与 `run_source_checks.ps1` 有 t2 前原件备份。
- 恢复项：`YuanGuardHV/tests/docs_check.ps1` 与备份逐字节哈希一致（`5737F1498B635529666B4B84E713839354CB4AD6BB2F74FE0178102ADDEA7B99`）；`git status` 仍显示其 M 是工作树 t2 前已有 ENG-04 改动，非本任务当前修改。`run_source_checks.ps1` 仅在原件基础上加入 4 行注释 + `'arch04_metadata_check.ps1'` 到 `$scripts`（无 uncountedScripts/无排除）。
- 本轮未修改 `plans/architecture-improvement/m5/command_metadata.json`（保持 t2 内容）；未修改 `YuanGuardHV/hv/**` 任何文件；未构建/签名/部署/加载驱动/操作设备；未重新计算或改写镜像 hash；未 git commit/push；未改 `.gitignore`。
- 边界：PROC/INJECT/PT/WIN 子 op 仍仅校验头文件枚举层并保留 `verified=false`；bitmask_clear 的 4517 是该源码清除块起始 `{` 行（真实 A/D 清位在 4538-4542 的 `if (clr)` 块内），模型以来源推导的块起始行做严格等值校验，未改独立 metadata。

（报告结束）
