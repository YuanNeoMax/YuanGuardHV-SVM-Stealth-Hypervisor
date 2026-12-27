# M6 features/ 域迁移（B HIDEPAGE、C APC、D WIN、E PROC、F INJECT、G PT）独立复审与实机同参重采报告

- 日期：2026-12-26（采集窗口 23:37–23:42 +08:00）
- 角色：verifier（t10，独立第二方）
- 镜像：bin == C:\yghv_pa.sys == 采前备份 == E8DE39AB25591B446DF05AB0E3EAF9ABC19F8E13E20B12C4EE2B49A3BA698451 / 339,840 B
- 对照基线：work/golden-m6/baseline/66d7（66D7B8D0…EAB4 / 339,840 B）；通道日志对照 work/m6-briefs/golden-after-etw-66d7（同为 66D7 镜像）
- 结论：**静态复审 PASS，全量门禁 [FAIL]=0，实机同参重采全部预期项与基线一致或转好；无阻塞性 findings，建议放行 M6 features 切片收尾。** 3 条低严重度观察项见 §6。

## 1. 结论摘要

| 项 | 结果 | 证据 |
|---|---|---|
| 7 个 adapter 函数体 vs 迁移前原件 | 仅 linkage 变化；WIN 逐字节相等，PROC/INJECT/PT 仅首行去 static，ETW/HIDE/APC 仅首行去 static | §2.1、work/m6-briefs/t10-verify/abc_compare.py、compare_adapters.py |
| dispatcher / IOCTL / op 数字 | control_device.c dispatcher 与迁移前副本逐字符相等（64 case / 62 调用）；7 个 IOCTL 功能号与 op 宏未变 | §2.2 |
| build.bat 模块清单 | 7 个 adapter 各出现 1 次，71 模块无重复；t7 备份→当前仅 HV_MODULES 一行变化 | §2.3 |
| metadata 行号 / 模型 / 负自检 | 117 个行号字段变化均为整数且逐一与源码吻合；arch04 gate 83 PASS / 0 FAIL；external_ops --self-test 13/13；ETW/HIDE/APC 模型单测 26/48/42 tests OK | §2.4、§3 |
| 全量 run_source_checks | ALL SOURCE CHECKS PASS；536 行；[PASS] 284 行；[FAIL]=0；stats scripts=52 passes=264 selftests=203（冷缓存 0 hit / 52 miss） | work/m6-briefs/t10-verify/run_source_checks_t10.log |
| docs_check（带 YGHV_CHECK_STATS） | exit 0；43 md / 25 links / 88 records / index rows agree / highest 9.783 | work/m6-briefs/t10-verify/docs_check.log |
| source_citation_check | exit 0；citations PASS（2 planted defects caught / 4 controls silent） | work/m6-briefs/t10-verify/source_citation_check.log |
| 实机重采（E8DE 镜像，pwsh 7.4.6） | load 3/3；ioctl_channels 18/18；registry_channels 10/10；win_probe 与基线同形；PT 10/10；APC 10/10；INJECT 16 子项 PASS + early 2 FAIL（与基线一致，已知限制）；HIDE 18/18（基线 15 PASS/3 FAIL 的 IOCTL 写者页 unhide 本轮转 PASS）；unload 4/4；final 7/7 | work/m6-briefs/t10-live/ |
| 采后状态 | yghvpa STOPPED；bin==dep==backup==E8DE…8451；boot 2026-12-25 18:48:25 未变；最新 Minidump 2026-12-20 00:33:55 `122026-17734-01.dmp` 未变；System 1001/6008/41/1000 与 Application 1000/1023/1026 自 23:36 起 0 条；无 golden_target 残留；DeviceName=<absent>；`\\.\YuanGuardHV` 打不开 | §5 |

## 2. 静态复审（独立于 t4/t7/t8/t9 自述）

### 2.1 逐函数对比（仅 linkage 变化）

对比方法：Python 按签名定位 `[static] NTSTATUS yghv_ctl_op_*(yghv_ctl_req_t *r) {`，花括号配对抽取整函数；对原件仅把签名首行 `static ` 去掉，其余字符（含注释、缩进、换行）逐字节比较。

| 切片 | handler | adapter（行号） | 迁移前原件（行号） | 原件 linkage | 去 static 后比较 | SHA-256（去 static 后函数体） |
|---|---|---|---|---|---|---|
| A ETW | yghv_ctl_op_etw | yghv_etw_adapter.c:12 | pre-migration control_device.c:5170 | static | **逐字节相等**（2283 字符） | B600F726E3C1A4E4…7B1770 |
| B HIDEPAGE | yghv_ctl_op_hidepage | yghv_hide_adapter.c:12 | 同上:5241 | static | **逐字节相等**（3231 字符） | A002EFAEBFBBC032…509960873 |
| C APC | yghv_ctl_op_apc | yghv_apc_adapter.c:12 | 同上:5341 | static | **逐字节相等**（2284 字符） | C22486E6C1C83958…85D97DE（与 apc-dev t3 报告值一致） |
| D WIN | yghv_ctl_op_win | yghv_win_adapter.c:10 | %TEMP%\t7_integrate_backup control_mem.c:576 | 非 static | **原件即逐字节相等**（635 字符，raw_equal=True） | — |
| E PROC | yghv_ctl_op_proc | yghv_proc_adapter.c:10 | t7 backup control_device.c:3133 | static | **逐字节相等**（1042 字符，body_byte_equal=True） | — |
| F INJECT | yghv_ctl_op_inject | yghv_inject_adapter.c:10 | t7 backup control_device.c:3164 | static | **逐字节相等**（1701 字符，body_byte_equal=True） | — |
| G PT | yghv_ctl_op_pt | yghv_pt_adapter.c:10 | t7 backup control_device.c:3222 | static | **逐字节相等**（842 字符，body_byte_equal=True） | — |

- A/B/C 原件取自 `%TEMP%\yghv_apc_negctl_oy46em6p\YuanGuardHV\hv\control\control_device.c`（apc-dev t3 负自检运行器的镜像树，含 typed-service 版 ETW/HIDE/APC 且尚未迁移）；git HEAD 是 M5 typed-service 改造前旧实现，不能作 A/B/C 对比基准。
- 另独立核对：APC adapter 整函数 SHA-256 与 apc-dev t3 报告完全一致；ETW/HIDE/APC 三个函数的 ops 投影（o[] 字段、info 长度、错误码 STATUS_INVALID_PARAMETER / STATUS_BUFFER_TOO_SMALL）随函数体逐字节不变。
- t7 备份→当前工作树 diff：control_device.c 仅 3 处「删 static 定义 → 原位补 1 行 extern 原型」（+3/−94）；control_mem.c 仅删 WIN 定义（−20）；无其它行改动。

### 2.2 dispatcher、IOCTL/op 数字、extern 声明

- `yghv_control_dispatch_ioctl` 函数体：迁移前副本 vs 当前逐字符相等（11,971 字符；case 64 个、handler 调用 62 处，序列完全一致）。
- 7 个 handler 仍在 dispatcher 各调用 1 次：PROC L3472 / INJECT L3476 / PT L3480 / ETW L3485 / HIDEPAGE L3489 / APC L3493 / WIN L3345，分别对应 `case IOCTL_YGHV_*:` 行 L3471/3475/3479/3484/3488/3492/3344。
- IOCTL 功能号（control_ioctl.h，迁移前后未改）：PROC 0x838、INJECT 0x839、PT 0x83A、WIN 0x83B、ETW 0x83C、HIDEPAGE 0x83D、APC 0x83E（YGHV_METHOD_BUFFERED / ANY_ACCESS）。
- op 宏未变：ETW QUERY/CLEAR/RESTORE/STATS = 0/1/2/3；HIDE HIDE/UNHIDE/STATS/COUNT = 0/1/2/3；APC RUN/STATS = 0/1；与 yghv_{etw,hide,apc}_service.h 枚举逐一对应。
- extern 原型（NTSTATUS yghv_ctl_op_*(yghv_ctl_req_t *r);）：control_device.c L3133 PROC、L3135 INJECT、L3149 ETW、L3150 HIDEPAGE、L3152 APC、L3154 PT、L2933 WIN；adapter 定义均非 static，签名一致，无重复定义。
- adapter include 与原件依赖一致：A/B/C 为 `<ntddk.h>` + `control_ioctl.h` + `common/yghv_*_service.h`；D/E/F/G 为 `<ntddk.h>` + `common/control_ioctl.h` + `common/yghv_{win,proc,inject,pt}.h`。

### 2.3 build.bat 模块清单

- L212 `HV_MODULES` 共 71 个模块，71 个唯一；7 个 adapter 各出现 1 次：etw_adapter[58]（etw_service 后）、hide_adapter[62]、apc_adapter[63]、win_adapter[67]（xpage 后）、proc_adapter[68]、inject_adapter[69]、pt_adapter[70]。每个模块对应 `YuanGuardHV/hv/<module>.c` 均存在。
- t7 备份→当前 build.bat 仅 L212 一行变化；既有自测锚点未动。

### 2.4 metadata 行号、模型与负自检

- `command_metadata.json` t7 备份→当前：3184 个叶子字段中 117 个变化、0 增删；变化字段全部为整数行号（branch_line / default_line / dispatch_line / handler_line / selector_line）。
- 独立脚本按源码逐项核对 7 个迁移 family：
  - handler_line：PROC/INJECT/PT/WIN = 10，ETW/HIDEPAGE/APC = 12，均命中 adapter 内定义行。
  - dispatch_line：WIN 3344、PROC 3471、INJECT 3475、PT 3479、ETW 3484、HIDEPAGE 3488、APC 3492，均命中 control_device.c `case IOCTL_YGHV_*:` 行且下一行为对应 handler 调用。
  - ETW/HIDEPAGE/APC 的 switch_op ops（branch_line / selector_line / default_line）指向 adapter 内真实 case/default 行；WIN/PROC/INJECT/PT 的 external_op 子 op 行号与 evidence 指向的 features/*.c 源码行一致。
- 模型自测与负自检（改后实跑）：
  - `arch04_metadata_check.ps1`：exit 0，83 条 [PASS] / 0 [FAIL]（含 external ops 13 条、channel contract 15 条、switch_op/fallback/if_len 等变异全被捕获）。
  - `external_ops.py --self-test`：exit 0，13/13 PASS。
  - `test_etw_service_model.py` 26 tests OK；`test_hide_service_model.py` 48 tests OK；`test_apc_service_model.py` 42 tests OK（均 exit 0）。
- 观察项：`test_command_metadata_model.py` 直接运行 36 tests 中 20 FAIL（`handler not found`），原因见 §6-O3（陈旧单测未注入多文件 handler 源，不在门禁内）。

## 3. 门禁（全部为本次实跑，非引用历史）

| 门禁 | 结果 | 日志 |
|---|---|---|
| `run_source_checks.ps1 -StatsPath …t10_stats.txt` | exit 0；ALL SOURCE CHECKS PASS；536 行；[PASS] 284；[FAIL] 0；stats=scripts=52 passes=264 selftests=203；冷缓存（0 hit / 52 miss，423 files，source hash 7ff624de9e50871d…）；含 ETW 21 / HIDE 57 / APC 负自检变异全 hold | work/m6-briefs/t10-verify/run_source_checks_t10.log |
| `arch04_metadata_check.ps1` | exit 0 PASS | work/m6-briefs/t10-verify/arch04_metadata_check.log |
| `docs_check.ps1`（YGHV_CHECK_STATS=t10 stats） | exit 0：[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree | work/m6-briefs/t10-verify/docs_check.log |
| `source_citation_check.ps1` | exit 0：[PASS] citations | work/m6-briefs/t10-verify/source_citation_check.log |

门禁内两条 [WARN] 均为 docs_check 缓存不写入（runner 内 image-hash/counts deferred 语义），与 t8/t9 基线相同，不是失败。

## 4. 实机同参重采（E8DE 镜像）

授权与纪律：队长在 t10 派单中确认用户已批准本计划实机窗口；采前核对 bin==dep==E8DE…8451 且 yghvpa STOPPED，先备份 C:\yghv_pa.sys 到 `work/m6-briefs/t10-backup/yghv_pa.sys.E8DE39AB.before-t10.bak`（哈希一致）。全程只加载/停止已部署服务与运行既有工具，未改源码、未改 bin\、未改部署件、未 git 操作。全部输出定向到独立目录 `work/m6-briefs/t10-live/`，未覆盖 baseline/66d7。

| 阶段（pwsh 7.4.6） | 结果 | 与 66D7 基线对比 | 备注 |
|---|---|---|---|
| load（golden_run -Phase load → work/device-arch04/run.ps1） | **3/3 PASS** | legs 序列一致 | barrier created=12/ready=12/failed=0；hv entry rc=0；4 探针 exit 0；DeviceName=YuanGuardHV_0f15e0e3 |
| ioctl_channels.ps1 | **18/18 PASS**，exit 0 | 与 66D7-after-etw 日志逐行对比仅设备名与尾空行不同，其余 18 行 PASS 文本（含 ETW 计数、HIDEPAGE/APC 错误码与返回长度）逐字节一致 | 见 §4.1 |
| registry_channels.ps1 | **10/10 PASS**，exit 0 | 与 66D7-after-etw 日志逐行零差异（仅尾空行） | 见 §4.1 |
| win_probe.ps1 | 6 行无 FAIL，ok/ret/qwords 与基线完全一致 | 仅 3 处 winerr 残留值不同（见 §4.1） | WIN GET/SET/POST/STATS/badop |
| PT（golden_run -Phase pt） | **10/10 PASS** | legs 名称/verdict 序列一致；静态字段一致 | xgrade gpa=0x37DC5F000 SAFE；canmerge NO→split(now_large=0, PT pages=1)→YES→bits leaf=4K `P W U A D NX`→merge(freed=1)→NO；目标 read0=0x5A nonzero=4080 ticks 85 |
| APC（golden_run -Phase apc） | **10/10 PASS** | legs 序列一致；动态 tid/pid/地址/耗时不同 | IOCTL：reason=0 tid=17952 rip_after=0x1170000 命中 hit=true flag=0x59474856 ~121ms；registry：out0=1 out1=12600 why=0 hit=true flag=0x59474856 ~105ms |
| INJECT（golden_run -Phase inject） | exit 1：**16 成功子项 PASS + early 2 FAIL**（pass=1 fail=2 info=16） | legs 与 inject.log 子项名称/verdict 序列与基线**完全一致** | alloc/write_readback/thread/apc/ctx/hijack/free 全 PASS；early(op14) 仍为已知未采到项（E_CTX 22），见 §4.2 |
| HIDE（golden_run -Phase hide） | **18/18 PASS**（pass=18 fail=0），exit 0 | **基线 15 PASS / 3 FAIL → 本轮 18 PASS / 0 FAIL**：`hide_unhide_ok`、`hide_restored_pattern_and_writer`、`hide_target_alive_after_unhide` 由 FAIL 转 PASS；registry 路径与隐藏期读零/写丢弃保持 PASS | 见 §4.3 |
| unload（golden_run -Phase unload → work/device-arch04/ctlstop.ps1） | **4/4 PASS** | legs 序列一致 | STOPPED；unreaped=0；hide live at unload=0；live core threads left=0；DeviceName=<absent>；打开设备失败 |
| final（golden_run -Phase final） | **7/7 PASS** | legs 序列一致（镜像哈希按 E8DE 预期） | verify_artifact.ps1 -DeployCheck PASS；boot/dump/events/backup/SCM 全过 |

### 4.1 通道探针与基线差异（逐行 diff）

- ioctl_channels：唯一文本差异是首行设备名（基线 `YuanGuardHV_ac194f5b`，本轮 `YuanGuardHV_0f15e0e3`，随机）与基线尾部空行；18 条 PASS 文本逐字节一致（ETW QUERY words=[0x2065,0x0,0x0]、CLEAR/RESTORE 计数、HIDEPAGE bad-args/unhide(not-found)、APC rip=0/pid=0 refuse 等）。
- registry_channels：21 行与基线逐字节一致（仅尾空行）。
- win_probe：ok=True/False、ret、qwords 全部一致；3 行 `winerr` 字段不同（STATS 0xCB→0x0、POST 0xCB→0x0、GET hwnd=0 0xCB→0x0）。`winerr` 是探针在成功调用后读取的 `Marshal.GetLastWin32Error()` 残留值（基线为上次失败残留 0xCB，本轮为 0），调用本身 ok/ret/qwords 相同；GET/SET hwnd=0x2180414 两行 winerr=0x578 与 badop 0x57 不变。不构成行为差异。

### 4.2 INJECT early（op14）——已知未采到项，本轮仍 FAIL（非回归）

- 16 个成功子项逐项 PASS：alloc va=0x11E0000；write_readback 回读 `48B800011E0100000000C7005648475931C0C3` 与写入相等；thread_accepted tid=34130、thread_exec_flag flag=56484759（~2.67s）；free OK；apc QUEUED、apc_exec_flag flag=56484759（~2.48s）；ctx_readonly rip 前后相等 0x7FFD2FDADCD4；hijack into_loop/restore_rip/target_alive/free 全 True。
- early：`early_flag_clear` PASS（flag=00000000），`early_insert_resume_ripmoved` FAIL（inserted+resumed+rip-same=False），`early_exec_flag` FAIL（flag 空，samples=2 ms=5362）。与 66D7 基线一致（驱动在 early 路径返回 E_CTX 22，未排队 APC）。单列为未采/已知失败项，不计作 golden，不作为迁移回归。

### 4.3 HIDE 写者页与 registry 恢复（本轮重点变化）

**IOCTL（0x83D）写者页 page_wr（pid=7372, gpa=0x19EB3B000, va=0x1980000）**：

| 观测 | 66D7 基线 | 本轮 E8DE |
|---|---|---|
| xgrade / pre-hide | SAFE；可见写者正常 | SAFE；ticks=16 read0=0x3F wrote0=readback0=0x30 nonzero=4080 |
| hide 返回 | ok=1 reason=0 live=1 | ok=1 reason=0 grade=0(SAFE) live=1；stats installs=1 restores=0 failures=0 live=1 |
| 隐藏期采样 | 10 样本全 zero，wrote0 10 个不同值，readback0 恒 0x00，write_ok=true | **8 个有效样本**全 zero（nonzero_bytes=0、read0/1/2/4095=0x00、all_zero=true），wrote0 8 个不同值 [0x39,0x3B,0x3C,0x3D,0x30,0x33,0x34,0x35]，readback0 恒 0x00，write_ok=true、write_exceptions=0；ticks 16→53；隐藏期 stats live=1 installs=1 failures=0；目标存活 |
| unhide 返回 | **ok=0 reason=4（not found）** | **ok=1 reason=0** |
| unhide 后 stats / count | restores=1 live=0；目标消失，ticks 停在 59 且仍全零 | restores=1 failures=0 live=0；独立查询 `hidepage stats: installs=2 restores=2 failures=0 live=0`、`hidepage count: live=0` |
| 恢复后目标 | 目标进程已不存在（FAIL） | 存活；首样本 read0=0x36 nonzero=4080；4 个样本 read0 0x36→0x3A、wrote0=readback0（0x37…0x3B 持续递增）、read1=0x61 read2=0x68 read4095=0x53、nonzero=4080、write_ok=true、ticks 103→107 |

**registry 路径（cmd op3/op4，第二个 page_wr 目标 pid=16260, gpa=0x3232B7000）**：reply reason=0 out0(ok)=1 out1(why)=0；4 个 reg-hidden 样本全 zero、wrote0 4 个不同值；UNHIDE reply ok=1 why=0；恢复 read0=0x38、wrote0=readback0=0x39、nonzero=4080、write_ok=true、ticks=25。与基线同形（基线 read0=0x3C、wrote0=0x3D、ticks=29，具体值随采样时刻变化）。

**判读（如实、不把差异当 PASS 掩盖）**：
1. 本轮 IOCTL 写者页 unhide 成功恢复且目标存活，三项由基线 FAIL 转为 PASS；这与 t8 ETW 窗口的 `hide_success` 复测（hide ok=1 → unhide ok=1、目标 alive）方向一致，说明基线记录的 `ok=0 reason=4` 未在本轮复现。
2. 基线与本轮都未见驱动异常、崩溃事件或 1001/6008；基线“隐藏期写后目标退出/记录被释放”的原因仍未定论，本轮观察更支持其为基线当时的时序/目标退出相关现象而非迁移引入的回归。但本轮**不能**解释基线失败根因，仅如实记录差异。
3. 本轮隐藏期有效样本为 8/10：2 次采样因 golden_run.ps1:227 以独占读方式读目标正在原子替换的 JSON 而抛出“being used by another process”，采样丢失（见 §6-O1），不是驱动丢数据；8 个样本与 registry 4 个样本均全零、wrote0 各异、readback0 恒零。
4. `hide_count_zero` leg 本轮未写入 result-hide.json：golden_run.ps1:244 的 `Mark` 因 `$cu` 为多行数组无法转 Boolean 抛错（§6-O1）；unhide 后独立执行 `hidepage count` 得 `live=0`、`hidepage stats` 得 `installs=2 restores=2 failures=0 live=0`，事实成立但缺 wrapper leg 记录。
5. 与基线一致，本轮也未见任何 .NET Runtime 0x80131506/1023/1000 事件；t8 报告的“首次 hide 测试 .NET 目标内部错误 0x80131506（ETW 窗口，第二次重试通过）”作为历史观察项保留，本轮无复现（Application 1000/1023/1026 自 23:36 起 0 条）。

### 4.4 t0 补采未采基线项覆盖情况

| t0 未采项 | 本轮状态 |
|---|---|
| INJECT early (op14) 成功路径 | 仍 FAIL（E_CTX 22），未采到；已知限制，leg 与基线一致 |
| HIDE 写者页 IOCTL unhide 恢复 | **本轮 PASS**（ok=1 reason=0、恢复、目标存活），与基线 FAIL 不同，见 §4.3 |
| SHADOWDIFF armed、D/E 逐子 op 成功路径 | 不在 t10 重采清单，沿用 t0 未采口径 |
| 只读页 page_rd 的 IOCTL hide→unhide 隔离（t0 额外补充项） | 本轮未重跑（基线 logs/hide-rd-ioc.txt 已有 PASS 证据；本轮 IOCTL 写者页已直接通过），如实记为未重采 |

## 5. 采后状态与卸载核对

- SCM：`sc.exe query yghvpa` → STATE 1 STOPPED（golden_run final 与独立复核两次确认）。
- 镜像：bin `E8DE39AB…8451` / 339,840 B（mtime 2026-12-26 22:38:22，未变）；C:\yghv_pa.sys 同哈希同大小；t10 采前备份同哈希；verify_artifact.ps1 -DeployCheck 输出 `PASS deploy check: bin == deployed == E8DE39AB25591B446DF05AB0E3EAF9ABC19F8E13E20B12C4EE2B49A3BA698451`。
- 卸载进度日志：`hide live at unload=0`、`hv unload: live core threads left=0`、`threads unreaped=0`、`hv live vpd at end of unload=0`、`hv vmcb slots cleared=0xc`、`npt reserve pages left=0x200`、`dr hits at unload=0`；`HKLM:\SYSTEM\CurrentControlSet\Services\YghvDevice` DeviceName=<absent>；打开 `\\.\YuanGuardHV` 报找不到文件；`HKLM:\Software\YuanGuardHV` 下无 cmd/rsp 残留。
- boot：2026-12-25 18:48:25（采前/采后一致，未重启）。
- 事件：System 1001/6008/41/1000 自 23:36 起 0 条；Application 1000/1023/1026 自 23:36 起 0 条。
- Minidump：最新仍为 2026-12-20 00:33:55 `122026-17734-01.dmp`（采前/采后一致，无新 dump）。
- 进程：无 golden_target 残留（unload 前与 final 后均为 0）。

## 6. Findings / 观察项（均非阻塞）

| id | 严重度 | 对象 | 问题 | 建议 |
|---|---|---|---|---|
| O1 | low | `work/golden-m6/tools/golden_run.ps1`（测试工具，不在交付源码内） | (a) L227 hidden 采样循环用 `Get-Content -Raw` 读目标正在原子替换的 JSON，偶发文件占用异常，本轮丢 2/10 样本；(b) L244 `Mark 'hide_count_zero' ($cu -match 'live=0')` 因 `$cu` 为多行数组无法绑定 `[bool]` 抛错，leg 未落盘。两处均为工具脚本健壮性问题，非驱动行为 | 后续如再用该工具：采样改为带重试的 `[IO.File]::ReadAllText`/`-ErrorAction SilentlyContinue` 并保留上次有效样本；`Mark` 前用 `@($cu) -join "`n"` 或 `[bool](@($cu | Where-Object { $_ -match 'live=0' }).Count -gt 0)` |
| O2 | low | `plans/architecture-improvement/m5/command_metadata.json` | 7 个迁移 family 中 ETW/HIDEPAGE/APC 的 switch_op 子 op `evidence` 文本仍写旧位置（如 `control_device.c:5184`、`control_device.c:5255`、`control_device.c:5354`），与实际行号字段（已指向 adapter 的 26/54/25 等）不一致；arch04 gate 不校验该展示字段，不影响门禁与运行 | 后续刷新 metadata 时把 evidence 同步为 `yghv_*_adapter.c:<line>`，或在生成器中按 handler 文件重算 |
| O3 | low | `plans/architecture-improvement/m5/test_command_metadata_model.py` | 直接 `python test_command_metadata_model.py`：36 tests 中 20 FAIL（`handler not found: yghv_ctl_op_set_target` 等）。原因：该单测 `setUpClass` 仅 `M.load_sources(ROOT)`（四文件），`validate_metadata` 未注入 `M.load_handler_sources(ROOT)` 的多文件 handler 源；而 arch04 gate 的 `--check --self-test` 使用 `load_handler_sources` 注入 control/*.c + features/*_adapter.c，83 PASS / 0 FAIL。该单测不在 run_source_checks 列表内，也不在 t7/t8 验证范围 | 若保留该单测：setUpClass 增加 `cls.handlers = M.load_handler_sources(ROOT)` 并全部 validate 调用传 `handler_sources`；否则标注为已废弃避免误读。不阻塞本次放行 |
| O4 | info | 基线目录 | 任务书指定的 `work/golden-m6/baseline/66d7/logs` 未包含 ioctl_channels/registry_channels/win_probe 三份日志；本报告改用同一 66D7 镜像的 `work/m6-briefs/golden-after-etw-66d7/*` 作对照（win_probe 0xCB 残留值差异即由此发现）。另 t0 的只读页隔离目标 `hiderd.json` 本轮未重采 | 无需回改；归档时可把三份通道日志补入 baseline 索引，或在 README §6 注明来源 |

无 blocker / high / medium finding；无需退回 hide-dev / apc-dev / ext-dev / integrator。

## 7. 残余风险与限制

- 实机窗口只覆盖当前部署镜像 E8DE…8451 一次加载会话；动态字段（pid/tid/va/gpa/hwnd/rip、耗时、采样 ticks）每次运行不同，按语义比对。
- INJECT early 成功路径与基线一样未采到；HIDE IOCTL 写者页 unhide 基线失败本轮未复现，根因仍未定论，本轮 PASS 不能反证基线当时的原因。
- 实机运行改变了 `C:\Windows\yghv_progress.log`、`work/device-arch04/arch04-{load,unload}.progress.log`（脚本自身行为）、HKLM 服务设备名与测试用 `HKLM:\Software\YuanGuardHV` cmd/rsp 值；源码、bin\、部署件与 baseline 均未改。

## 8. 证据索引（均为本次 t10 产出）

- 实机目录：`work/m6-briefs/t10-live/`
  - `load-console.txt`、`pt-console.txt`、`apc-console.txt`、`inject-console.txt`、`hide-console.txt`、`unload-console.txt`、`final-console.txt`
  - `logs/result-{load,pt,apc,inject,hide,unload,final}.json`、`logs/run-*.log`、`logs/ioctl_channels.log`、`logs/registry_channels.log`、`logs/win_probe.log`、`logs/inject.log`、`logs/pre-state.json`、`logs/arch04-{load,unload}.progress.log`、`logs/backup/artifact_manifest.json`
  - `targets/*.json`（pt_page、apc_ioctl_target、apc_registry_target、hide_writer、hide_registry、injA–injE）
- 采前备份：`work/m6-briefs/t10-backup/yghv_pa.sys.E8DE39AB.before-t10.bak`（339,840 B，SHA-256 E8DE…8451）
- 静态复审脚本与输出：`work/m6-briefs/t10-verify/`
  - `abc_compare.py`（A/B/C 去 static 后逐字节对比）、`compare_adapters.py`（全 7 项归一化/逐字节对比）、`dispatch_diff.py`（dispatcher 逐字符与整文件 opcode 分析）、`build_list_check.py`（HV_MODULES 清单与 build.bat diff）、`metadata_diff.py`/`metadata_diff2.py`/`metadata_focus7.py`/`metadata_line_check.py`（metadata 117 字段 diff 与逐项行号核对）
  - `diff_channels.py`、`semantic_compare.py`、`semantic_compare.txt`、`diff_targets.py`（与 66D7 基线比对输出）
  - `run_source_checks_t10.log` / `_stats.txt` / `.err.log`、`arch04_metadata_check.log`、`external_ops_selftest.log`、`docs_check.log`、`source_citation_check.log`、`test_etw_service_model.py.log`、`test_hide_service_model.py.log`、`test_apc_service_model.py.log`、`test_command_metadata_model.py.log`
- 证据摘要：`work/m6-briefs/t10_verify_evidence.txt`
