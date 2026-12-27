# ARCH-04 M5 phase-2 — ETW typed shared service 实现与两通道适配器迁移

- 任务：t2 / implementation（attempt `3d82f9f3-b8a9-4ef6-ab53-5495128005bb`，成员 `impl`）
- 日期：2026-12-25（Asia/Hong_Kong）
- 状态：**源码实现 + 离线 parity/unittest + 源码级门禁完成；repair-round-2（F1/F2）已收尾并经最终确认重跑，详见 §6**。未构建镜像、未签名、未部署、未加载/卸载驱动、未操作设备、未重算镜像 hash、未 commit/push。
- 设计依据：`plans/architecture-improvement/reports/ARCH-04-M5-phase2-ETW-typed-service-design.md`（t1）；按其 §5.2/§5.3/§5.5 实现，并按 §8.2 新增离线 parity 模型。

## 1. 改动清单

### 1.1 新增

| 文件 | 行数 | SHA-256 | 作用 |
|---|---:|---|---|
| `YuanGuardHV/hv/common/yghv_etw_service.h` | 54 | `A8BBB3F1541EA1D7D5534376D0B4515971627682A761A121B0D6C4B746146A05` | typed 内部请求/响应、SVC_OP 枚举、`YGHV_ETW_SVC_BAD_REQ(-1)`、`yghv_etw_svc_exec` 原型；不含线上结构、不含状态。 |
| `YuanGuardHV/hv/features/yghv_etw_service.c` | 60 | `2F24D6E2D6A8BDA622B573B4AF787E2B6D456F6965BDC51FF54CE1CF44F1F9F3` | 薄无状态 facade：QUERY/APPLY/STATS 调 `yghv_etw_*`，填充 typed rsp；无 static/global、无分配、无锁。 |
| `plans/architecture-improvement/m5/etw_service_model.py` | 520 | `BDD9605D56214E1A0C3685CA69456FAB72BBD2A831EA7AEC7B3441F82119136B` | 离线 parity 模型：镜像引擎旧算法、service、旧/新 IOCTL/registry 适配器投影与故障注入。 |
| `plans/architecture-improvement/m5/test_etw_service_model.py` | 1389 | `E00FCB9DE1430ECE9C5C7D71F005623FC6D3C97DE8F3DA1EB032AF4A3B0C4A84` | 26 条离线 unittest：23 条 parity（service 契约、IOCTL/registry 旧新 parity、失败矩阵、BAD_REQ fail-closed、跨通道共享）+ 3 条 `SourceGateTests` 真实 C 源码级门禁；内附 21 个源码变异负自测（§6）。初版为 782 行 / 23 条，行数与哈希随 repair-round-2 更新。 |
| 本报告 | — | — | 实现与验证记录。 |

### 1.2 修改（均在契约 in-scope 内）

| 文件 | 行数 | SHA-256 | 改动 |
|---|---:|---|---|
| `YuanGuardHV/hv/features/yghv_regchan.c` | 402 | `12C782C0EAF793768401B737B22A3762099186AD9F418AD2FCFE17F7AD1C3884` | include 由 `common/yghv_etw.h` → `common/yghv_etw_service.h`（行 28）；`ETW_QUERY`(122-136)/`ETW_APPLY`(138-157) 两 arm 改调 service 并保持原投影。|
| `YuanGuardHV/hv/control/control_device.c` | 6020 | `C18BE213C01812396E2677547F63FD2AA75A09761EDE75DC89198B4D84894279` | include（行 26）与 `yghv_ctl_op_etw`（5170-5238）改为 typed service 调用+投影；行数与原文件一致（后续 handler/dispatch 行号未移位）。 |
| `YuanGuardHV/build.bat` | 317 | `F10D62EC879D2D5C30402A37515874440BFDAA3D6737181D8B30F0B468EF0F35` | 仅 `HV_MODULES`（行 204）在 `features/yghv_etw` 后加 `features/yghv_etw_service`；默认配置开关未动。 |
| `plans/architecture-improvement/m5/command_metadata.json` | 3718 | `42EC780ACFE91322389A1DE3D2185089AA4FB93EAD107421B5CCED9E981DA711` | 仅同步 ETW/registry 行号锚点（数值、枚举、mutability/context/auth 未变）。 |
| `plans/architecture-improvement/m5/README.md` | 43 | `7EEEDA789D0C0235143ECE6E065AC3FCACEEDA3AFDBCD1C481519E272C2BA8F9` | 初版增加模型行、测试行与运行命令；repair-round-2 把测试描述更新为 26 条（含 SourceGateTests），并在“计数说明”记录新门禁、21 个变异与 `scripts=50 passes=234 selftests=173`。 |

初版未改：`yghv_etw.h`、`yghv_etw.c`、`control_ioctl.h`、`yghv_regchan.h`、`README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md`（当时未新增 tests/*.ps1，源检查计数保持 `scripts=49 passes=233 selftests=172`）。repair-round-2 新增 `tests/etw_service_source_check.ps1` 并接入 runner 后，改动了 `README.md`、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md`、`YuanGuardHV/tests/run_source_checks.ps1`，计数变为 `scripts=50 passes=234 selftests=173`（§6）。仍未改 `yghv_etw.h`、`yghv_etw.c`、`control_ioctl.h`、`yghv_regchan.h`。

### 1.3 关键行号（实际源码）

- IOCTL：`yghv_ctl_op_etw` 5170；`switch (in.op)` 5183；`case YGHV_ETW_OP_QUERY` 5184；`case YGHV_ETW_OP_CLEAR` 5198 / `RESTORE` 5199（共享块 5199-5218）；`case STATS` 5219；`default` 5231；`r->info = info` 5236。
- registry：`yghv_rc_dispatch` 112；`case ETW_QUERY` 122（service 调用 125，投影 131-132）；`case ETW_APPLY` 138（mode 取 `(int32_t)(int)req->arg0` 行 139-140，service 调用 142，投影 148-153）；`HIDE_PAGE` 159，`UNHIDE` 172，`APC_RUN` 181，`default` 192；`yghv_rc_callback` 209。
- metadata：ETW ioctl handler_line 5170 / dispatch_line 5701 / op anchors 5184,5198,5198(selector 5199),5219,default 5231；registry callback 209、ETW_QUERY 122、ETW_APPLY 138、HIDE_PAGE 159、UNHIDE 172、APC_RUN 181、default 192。
- build：`HV_MODULES` 行 204 现含 `features/yghv_etw_service`。

## 2. 实现语义与不变量

1. **单一状态**：基线/计数器/last_status/last_reason/entry_va 仍在 `yghv_etw.c` 的唯一 static 组；service 无状态，两适配器共享同一引擎实例状态，未按通道复制。
2. **service**：`yghv_etw_svc_exec` 先判 `rsp==NULL`→BAD_REQ；零化 rsp；`req==NULL`→BAD_REQ；按 `req->op` 分派（用 if/else 链，避免 `case YGHV_*_OP_*` 被 op_table_check 误当线上 op 标签）：QUERY 读取 `yghv_etw_last_status()` 在 query 之后；APPLY 将 `(int)req->mode` 原样交 `yghv_etw_apply` 并投影 7 个 state 字段；STATS 四计数器；其余 op→BAD_REQ。内部 BAD_REQ 绝不写回线上。
3. **IOCTL**：保留 `in_len<24`、`out_len<64` 两闸门与 copy-in；QUERY/CLEAR/RESTORE/STATS 经 service，`reason == BAD_REQ || srsp.reason < 0` 时置 `STATUS_INVALID_PARAMETER`、info 0、不写 qword；正常投影与旧代码逐 qword 相同（QUERY 3、CLEAR/RESTORE 8、STATS 4），函数内 status 对已知 op 保持 SUCCESS。未知 op 仍 INVALID_PARAMETER/info 0。
4. **registry**：保留 `ETW_QUERY`/`ETW_APPLY` 两 arm 的 SUCCESS 返回与 `OK(0)`↔`CALL_FAILED(6)` 顶层映射、原始 reason 留在 qword、仅暴露 2/6 个 out 槽、`rsp` 固定 56B/magic 不变；`ETW_APPLY` mode 仍 `(int32_t)(int)req->arg0` 直传（不校验范围/枚举）；BAD_REQ/负 reason 走 fail-closed：`rsp->reason=BAD_OP(4)`、`g_rc_rejects++`、返回 `STATUS_INVALID_PARAMETER`（沿用既有 default 形状；正常 wire 输入不可达）。未知 cmd 仍同原 default。
5. **鉴权不动**：IOCTL 仍由 dispatch 级 `yghv_control_ioctl_authorized`（owner/CR3/SeDebug）拦截；registry 仍仅键 ACL/格式/重入/IRQL；service 不做鉴权。
6. **未直接调用引擎**：`rg` 全树 `yghv_etw_(query|apply|stats|last_status|init)` 仅命中 `features/yghv_etw.c`（定义+内部调用）、`features/yghv_etw_service.c`（唯一 service 调用点）及 `common/yghv_etw.h` 原型/注释；两适配器已无直接调用。
7. **构建源列表**：`HV_MODULES` 是 build.bat 唯一源清单；新增 TU 仅在该行加入，默认 206+coexist+gnpt 配置未改。

## 3. 离线 parity 模型与测试

`etw_service_model.py` 是手写行为镜像（非编译执行证明）：`Engine` 逐步复刻 `yghv_etw.c` 的 init/query/update/apply/stats（含 `KeAreAllApcsDisabled` 闸门、分配失败、control 调用后才计数/更新 last_status 且 32 位零扩展、NO_SESSION 判定、baseline 首次保存先于写入、verify 仅查 0x10 位、restores 在 verify 判定前递增、changed_total 仅完整成功后累加）；`service_exec` 镜像新 service；`old/new_ioctl_etw`、`old/new_registry_cmd` 镜像迁移前后适配器投影。

`test_etw_service_model.py` 共 26 条（23 条手写 parity + 3 条 `SourceGateTests`；套件合计 62 条，含既有 36 条 metadata unittest）。手写 parity 23 条覆盖：
- service：BAD_REQ/NULL rsp/NULL req/未知 op（rsp 归零且不触引擎）；QUERY 成功/control 失败/分配失败/NO_SESSION/IRQL/NO_ENTRY；APPLY 成功字段布局与 baseline 生命周期、重复 restore、IRQL/NO_ENTRY/NO_BASELINE/update 失败(调用与分配)/第二 query 失败(失败状态与 NO_SESSION)/clear 与 restore verify 失败；0x10 位宽容度与非 0x10 位变化不改判；mode 原样传递（2/-1/INT_MIN 等均 restore）；STATS 布局与只读。
- IOCTL parity：QUERY 成功；control 失败/NO_SESSION/IRQL/NO_ENTRY 与 registry QUERY 同步对照；分配失败保留上一条 last_status；CLEAR/STATS/RESTORE 序列；apply 失败场景（含 registry APPLY 同场景）逐项比较 `status/info/8 qword/engine snapshot`；buffer 边界矩阵（in_len 0/23/24/25/64 × out_len 0/63/64/65 × op 0..3）；未知 op；BAD_REQ 与负 rsp.reason 的 fail-closed。
- registry parity：ETW_QUERY success/失败（control 失败、分配失败、NO_SESSION、IRQL）；ETW_APPLY mode 0/1/2/0xFFFFFFFF/0x100000000/0x100000001（低 32 位截断语义）与成功/失败（NO_BASELINE、update 失败、verify 失败、第二 query 失败）；输出仅 6 槽/固定 56B 常量；未知 cmd（BAD_OP/rejects/INVALID_PARAMETER）；BAD_REQ/负 reason fail-closed。
- 跨通道：registry QUERY 失败后 `last_status` 在 IOCTL QUERY 的 `o[2]` 可见（IRQL 与分配失败两路径）；同一引擎上 ioctl/registry 混合序列逐项 parity 并核对共享 baseline/updates/queries/restores（最终 baseline=0x2075、updates=4、queries=11、restores=2，stats2 out=[4,11,2,0]）。

限制：模型是手写推断，不证明编译器生成代码/真实 IRQL 行为；并发（无锁竞争）与注册表 ACL 未覆盖，与设计 §9 一致。

`SourceGateTests`（3 条，repair-round-2 新增，§6.1）：`test_real_c_sources_pass_gate`（真实 C 通过门禁）、`test_negative_selftests_catch_c_source_mutations`（21 个内存变异全部被捕获）、`test_real_c_drift_projection_mutation_exits_nonzero`（评审提出的 IOCTL `o[4]/o[5]` 与 registry `out[4]/out[5]` 两处具体漂移变异必须产生非空 findings）。

## 4. 实际执行的命令、输出与退出码

| # | 命令 | 退出码 | 实际输出（摘要） | 日志 |
|---|---|---:|---|---|
| 1 | `python -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` | 0 | `Ran 59 tests in 6.229s` / `OK`（既有 36 + 新增 23） | `work/m5arch04/phase2-etw/unittest.log` |
| 2 | `python -m unittest discover -s plans/architecture-improvement/m5 -p "test_command_metadata_model.py"` | 0 | `Ran 36 tests` / `OK` | — |
| 3 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/arch04_metadata_check.ps1` | 0 | 末行 `[PASS] ARCH-04 M5 command metadata gate complete (model exit 0)` | `work/m5arch04/phase2-etw/arch04_metadata_check.log`、`.exit.txt` |
| 4 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-etw/src_stats.txt` | 0 | `check stats: scripts=49 passes=233 selftests=172`；`ALL SOURCE CHECKS PASS`；日志尾部含 layer dependency PASS、op table PASS、arch04 gate PASS、docs PASS | `work/m5arch04/phase2-etw/run_source_checks.log`、`src_stats.txt`、`run_source_checks.exit.txt` |
| 5 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1`（`YGHV_CHECK_STATS=work/m5arch04/phase2-etw/src_stats.txt`） | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `work/m5arch04/phase2-etw/docs_check.log`、`.exit.txt` |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line` | `work/m5arch04/phase2-etw/source_citation_check.log`、`.exit.txt` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `work/m5arch04/phase2-etw/validate_plan.log`、`.exit.txt` |
| 8 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-etw/CURRENT.md` | 0 | `wrote work/m5arch04/phase2-etw/CURRENT.md`（只读采集；未覆盖 `docs/CURRENT.md`） | `work/m5arch04/phase2-etw/emit_current.log`、`.exit.txt`、`CURRENT.md` |
| 9 | `python -m py_compile plans/architecture-improvement/m5/etw_service_model.py plans/architecture-improvement/m5/test_etw_service_model.py` | 0 | 无输出（成功） | — |

说明：完整 `run_source_checks.ps1` 约需 2 分钟以上，前台单次调用触发 harness 120 秒超时被中断；最终以 `run_in_background` 方式完整重跑（最终日志/统计/`run_source_checks.exit.txt=0` 均为最终源码状态）。第 4 行退出码来自最终运行的 exit 文件（0）。

## 5. 备份、回退与不做的验证

- 改动前备份：`work/m5arch04/phase2-etw/backup/`，含 `YuanGuardHV__hv__control__control_device.c`、`YuanGuardHV__hv__features__yghv_regchan.c`、`YuanGuardHV__build.bat`、`plans__architecture-improvement__m5__command_metadata.json`、`plans__architecture-improvement__m5__README.md`、`README.md`、`docs__archive__v0.4.3__QUICKSTART.md`、`YuanGuardHV__tests__README.md` 及 `manifest.sha256`（原始 SHA-256）。
- 回退：恢复上述被改文件到备份，删除两个新增 service 文件，并从 `build.bat` 行 204 移除 `features/yghv_etw_service`；metadata 锚点随恢复回到原值。
- 未做：构建/签名/部署/加载/卸载驱动/设备操作/重算镜像 hash/改写 manifest/commit/push；未对 `.sys` 做任何写入。
- 未证实：真实编译下的告警/链接（本任务明确不构建）、真实 IRQL/池/注册表并发、键 ACL 实际主体；以源码门禁与离线模型为证，后续如构建/实机需另行授权。

## 6. repair-round-2 修复记录（t6 / 针对 t4 F1/F2）

- 任务：t6 / repair round 2（attempt `6a3ddb7f-b8e2-4ba4-a15a-20403e11c12d`，成员 `impl`）。针对 t4 复审 `needs_revision` 的 F1（离线镜像不读真实 C 源码，C 投影/映射漂移不被捕获）与 F2（新测试未接入 `run_source_checks.ps1`）修复；未改运行时 C 行为、数值、ABI 或鉴权。

### 6.1 F1 闭合：读取真实 C 源码的源码级门禁

- 在 `plans/architecture-improvement/m5/test_etw_service_model.py` 内新增 `SourceGateTests` + `--check-source` CLI：直接读取真实 `YuanGuardHV/hv/features/yghv_etw_service.c`（及 `common/yghv_etw_service.h`）、`hv/control/control_device.c`、`hv/features/yghv_regchan.c`；剥离注释后按**内容锚点**（函数名、case 标签、语句序列）解析，不依赖行号。
- Service 断言：`YGHV_ETW_SVC_REQ/RSP` 字段顺序、SVC_OP 枚举 0/1/2、`YGHV_ETW_SVC_BAD_REQ == ((int)-1)`；service 无 `static`/无分配/无锁/无鉴权/不直接调 `yghv_etw_init`；`RtlZeroMemory(rsp)` 先于任何 `rsp->`；QUERY 填充顺序 `reason→flags→last_status` 且 `last_status` 在 query 之后读取；APPLY 原样 `(int)req->mode` 并填充 `reason→flags_before→flags_after→changed→queries→updates→restores→entry_va`；STATS `reason→updates→queries→restores→last_reason` 并返回 `YGHV_ETW_OK`；末尾 `return YGHV_ETW_SVC_BAD_REQ;`。
- IOCTL 断言（`yghv_ctl_op_etw`）：先 `in_len < sizeof(in)` 与 `out_len < 8*sizeof(UINT64)` 两道 `STATUS_BUFFER_TOO_SMALL` 闸门，再 `RtlCopyMemory`；无直接 `yghv_etw_*` 调用、无 `yghv_etw_state_t`、未 include `yghv_etw.h`、包含 service 头且鉴权仍调用 `yghv_control_ioctl_authorized`；QUERY 投影 `o[0]=flags,o[1]=reason,o[2]=last_status,info=3*sizeof(UINT64)`；CLEAR/RESTORE `o[0..7]=flags_before,flags_after,changed,reason,queries,updates,restores,entry_va,info=8*sizeof(UINT64)`，mode 表达式 `(in.op == YGHV_ETW_OP_CLEAR) ? 0 : 1`；STATS `o[0..3]=updates,queries,restores,last_reason,info=4*sizeof(UINT64)`；三分支均含 `reason == YGHV_ETW_SVC_BAD_REQ || srsp.reason < 0 → STATUS_INVALID_PARAMETER` fail-closed；default 仍 `STATUS_INVALID_PARAMETER` 且不调 service/不写 qword；status 赋值形状为 1×SUCCESS + 4×INVALID_PARAMETER。
- registry 断言（`yghv_rc_dispatch`）：无直接 `yghv_etw_*` 调用、无 `yghv_etw_state_t`、未 include `yghv_etw.h`、无 owner/CR3/SeDebug 鉴权 token（键 ACL 边界不变）；ETW_QUERY 输出槽仅 `{0,1}`：`out[0]=flags,out[1]=reason` 且不暴露 `last_status/restores/entry_va`；ETW_APPLY 输出槽仅 `{0..5}`：`flags_before,flags_after,changed,reason,queries,updates` 且不暴露 `restores/entry_va`，mode 原样 `(int32_t)(int)req->arg0`（不得新增范围校验）；两分支均含 `rc == BAD_REQ || srsp.reason < 0 → rsp->reason=BAD_OP + rejects++ + STATUS_INVALID_PARAMETER`，顶层 `OK↔CALL_FAILED` 映射精确，正常返回 `STATUS_SUCCESS`；default 保持 BAD_OP/rejects/INVALID_PARAMETER。
- 负自测：`SOURCE_MUTATIONS` 对真实源码文本做 21 个内存变异并断言门禁全部非空：service flags/last_status 交换、STATS updates/queries 交换、mode 不再原样 cast、rsp 清零移除；IOCTL o[4]/o[5] 交换、STATS o[1]/o[2] 交换、QUERY o[0]/o[1] 交换、三条 info 常量漂移、reason 投影映射到 changed、mode 翻转、BAD_REQ fail-closed 状态改 SUCCESS、直调 `yghv_etw_init` 重新引入；registry out[4]/out[5] 交换、QUERY out[0]/out[1] 交换、reason 映射到 changed、mode 改为校验式、QUERY 顶层 reason 映射交换、BAD_REQ fail-closed 改 CALL_FAILED、直调 `yghv_etw_init` 重新引入。锚点缺失同样判 FAIL。
- 证据：`python -B -m unittest discover -s plans/architecture-improvement/m5 -p "test_etw_service_model.py"` → `Ran 26 tests / OK`（23 parity + 3 SourceGateTests）；`python -B -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` → `Ran 62 tests / OK`；`python -B plans/architecture-improvement/m5/test_etw_service_model.py --check-source` → `[PASS] ETW typed service source gate: ... 21 mutations all hold` exit 0。评审给出的两处具体变异（control_device.c 的 `o[4]/o[5]` 交换与 yghv_regchan.c 的 `rsp->out[4]/out[5]` 交换）均在负自测中，被 `check_etw_sources` 判出非空 findings。

### 6.2 F2 闭合：接入标准源级 runner 与计数同步

- 新增 `YuanGuardHV/tests/etw_service_source_check.ps1`：ASCII/LF、只读源码，调用 `python -B -X utf8 plans/architecture-improvement/m5/test_etw_service_model.py --check-source`；成功输出一行 `[PASS] ETW service source gate: ... 21 negative self-test mutations hold`，失败打印全部 Python 诊断并 `exit 1`；无 Python 解释器也 FAIL。
- `YuanGuardHV/tests/run_source_checks.ps1` 的 `$scripts` 末尾加入 `etw_service_source_check.ps1`（位于 `arch04_metadata_check.ps1` 之后）。runner 的 PASS/自检计数因此由 `scripts=49 passes=233 selftests=172` 变为 `scripts=50 passes=234 selftests=173`（新脚本一行 `[PASS]` 同时计入 PASS 与自检）。
- 同步计数：`README.md`（静态检查行、运行步骤、构建期检查器、测试说明、仓库树 tests 52 个脚本）、`docs/archive/v0.4.3/QUICKSTART.md`、`YuanGuardHV/tests/README.md`（新增检查器表行与底部统计）、`plans/architecture-improvement/m5/README.md`。未新增/修改运行时 C 或本任务外数值。
- 接线负自测：先在隔离副本把 `control_device.c` 的 `o[4]/o[5]` 或 `yghv_regchan.c` 的 `rsp->out[4]/out[5]` 交换，再运行 `run_source_checks.ps1`（标准全量）会因 `etw_service_source_check.ps1` 报 3 findings 并 exit 1 而整体失败（实测见 §6.3-B 与 `work/m5arch04/phase2-etw/final/neg_runner_*`；镜像内另一项与本变异无关的环境性 `script_call_check.ps1` 失败亦如实记录）；真实工作区 C 文件未被变异，恢复后全量 exit 0。

### 6.3 repair-round-2 最终确认：实际命令、输出与退出码

本轮（t1 / attempt `87632154-ae10-4ae5-bd7c-b7ff65a80a57`，成员 `impl`）只做核对、最终确认重跑与记录补全；未再改运行时 C、门禁逻辑或测试。以下退出码与输出均为本轮实测；日志、`*.exit.txt` 与 `CURRENT.md` 在 `work/m5arch04/phase2-etw/final/`，stats 在 `work/m5arch04/phase2-etw/src_stats.txt`。改前备份在 `work/m5arch04/phase2-etw/backup-round2/`（含 `test_etw_service_model.py`、`run_source_checks.ps1`、`README.md`、`QUICKSTART.md`、`tests/README.md`、m5 `README.md`、本报告及 `manifest.sha256`；`etw_service_source_check.ps1` 为新增文件，无改前副本）。

**改动文件（repair-round-2 全程，行数为当前值）**

| 文件 | 行数 | 改动 |
|---|---:|---|
| `plans/architecture-improvement/m5/test_etw_service_model.py` | 1389 | F1：追加 `SourceGateTests` + `--check-source` 真实 C 源码门禁 + 21 个内存变异负自测（原 782 行 → 1389 行） |
| `YuanGuardHV/tests/etw_service_source_check.ps1` | 54 | F2：新增门禁包装脚本（新增文件） |
| `YuanGuardHV/tests/run_source_checks.ps1` | 567 | F2：`$scripts` 末尾加入 `etw_service_source_check.ps1` 并计入 stats |
| `YuanGuardHV/tests/README.md` | 256 | 新增 `etw_service_source_check.ps1` 表行；底部记录 50/234/173 |
| `README.md` | 584 | 静态检查行、运行步骤、构建期检查器、测试说明与仓库树同步为 52 个检查器 / 50 个计入 PASS / 234 PASS / 173 自检 |
| `docs/archive/v0.4.3/QUICKSTART.md` | 182 | 静态检查行同步 50 个源级脚本 / 234 PASS / 173 自检 |
| `plans/architecture-improvement/m5/README.md` | 43 | 测试行更新为 26 条（含 SourceGateTests）；计数说明记录新门禁、21 个变异与 50/234/173 |
| `plans/architecture-improvement/reports/ARCH-04-M5-phase2-ETW-typed-service-impl.md` | 见文件 | 更正初版计数并补全 §6.3 实测记录 |

范围说明：`docs/QUICKSTART.md` 在当前工作区不存在（`docs/` 只有 `CURRENT.md`、`HANDOFF*.md`、`PLAN.md`、`archive/`），旧计数只存在于 `docs/archive/v0.4.3/QUICKSTART.md`，故只同步该归档文件。`plans/architecture-improvement/schema/records.txt` 未修改（本轮不新增记录）。`docs/CURRENT.md` 未重写：它是 21:23:19 的只读快照，不在本轮 in-scope；`emit_current.ps1 -Out work/m5arch04/phase2-etw/final/CURRENT.md` 只做只读采集并写到 work，不改镜像、不覆盖 `docs/CURRENT.md`。未构建、未签名、未部署、未加载/卸载驱动、未操作设备、未重算镜像 hash、未 commit/push。

**A. 本轮最终确认命令（真实退出码取自 `*.exit.txt`）**

| # | 命令 | 退出码 | 实际输出 | 日志 |
|---|---|---:|---|---|
| 1 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/etw_service_source_check.ps1` | 0 | `[PASS] ETW service source gate: real C projections/info/reason/mode/fail-closed and 21 negative self-test mutations hold` | `final/gate_ps.log`、`final/gate_ps.exit.txt` |
| 2 | `python -B -X utf8 plans/architecture-improvement/m5/test_etw_service_model.py --check-source` | 0 | `[PASS] ETW typed service source gate: real C service/adapters projection, info, reason, mode, fail-closed and 21 mutations all hold` | `final/gate_py_direct.log`、`final/gate_py_direct.exit.txt` |
| 3 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p test_etw_service_model.py -k SourceGateTests -v` | 0 | 3 条 `... ok`（`test_real_c_sources_pass_gate`、`test_negative_selftests_catch_c_source_mutations`、`test_real_c_drift_projection_mutation_exits_nonzero`）；`Ran 3 tests in 1.156s` / `OK` | `final/unittest_check_source.log`、`final/unittest_check_source.exit.txt` |
| 4 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p test_etw_service_model.py` | 0 | `Ran 26 tests in 1.225s` / `OK`（23 parity + 3 SourceGateTests） | `final/unittest_etw.log`、`final/unittest_etw.exit.txt` |
| 5 | `python -B -m unittest discover -s plans/architecture-improvement/m5 -p "test_*.py"` | 0 | `Ran 62 tests in 6.394s` / `OK`（26 ETW + 36 metadata） | `final/unittest_all.log`、`final/unittest_all.exit.txt` |
| 6 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-etw/src_stats.txt` | 0 | `[RUN] etw_service_source_check.ps1` → `[PASS] ETW service source gate: ... 21 negative self-test mutations hold`；`check stats: scripts=50 passes=234 selftests=173  (written to work/m5arch04/phase2-etw/src_stats.txt)`；docs 二次 PASS；`ALL SOURCE CHECKS PASS` | `final/run_source_checks.log`、`final/run_source_checks.exit.txt`；`src_stats.txt` = `scripts=50 passes=234 selftests=173` |
| 7 | `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` | `final/validate_plan.log`、`final/validate_plan.exit.txt` |
| 8 | `$env:YGHV_CHECK_STATS='work/m5arch04/phase2-etw/src_stats.txt'; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree` | `final/docs_check.log`、`final/docs_check.exit.txt` |
| 9 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `[PASS] citations: every source citation points at a real, non-blank line`（另有 self-test PASS 行） | `final/source_citation_check.log`、`final/source_citation_check.exit.txt` |
| 10 | `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tools/emit_current.ps1 -Out work/m5arch04/phase2-etw/final/CURRENT.md` | 0 | `wrote ...`（只读采集；不改镜像，不覆盖 `docs/CURRENT.md`） | `final/emit_current.log`、`final/emit_current.exit.txt`、`final/CURRENT.md` |

repair-round-2 前一轮在限流前也已得到同样的结果（`round2_unittest.log`：`Ran 62 tests in 7.174s / OK`；`round2_run_source_checks.log` 与 `round2_run_source_checks.exit.txt`=0；`src_stats.txt` 同值），本轮为上表重新实测。

**B. F1 变异捕获证据**

1. 门禁内置负自测（纯内存，不写文件）：`SOURCE_MUTATIONS` 21 条对真实源码文本变异，`check_source_mutations()` 要求锚点存在且每条均被 `check_etw_sources()` 判出非空 findings；`--check-source` 与 `SourceGateTests.test_negative_selftests_catch_c_source_mutations` 均 exit 0 说明 21/21 被捕获。
2. 隔离镜像的实际 C 文件变异：`final/mutation_probe.py` 把真实 C 源、两个 Python 文件与门禁脚本复制到 `final/mutation-mirror/`，逐条改写镜像里的 C 文件后运行 `powershell -NoProfile -ExecutionPolicy Bypass -File .../etw_service_source_check.ps1`，每次结束恢复该文件；结果见 `final/mutation_probe_results.json`、`final/mutation_probe.log`（基线 exit 0，全部变异后恢复 exit 0，probe 总 exit 0，`ALL_MUTATIONS_CAUGHT=True`）。

| 变异（镜像内） | 门禁退出码 | `[FAIL]` 输出 | 首条 finding |
|---|---:|---:|---|
| M1 `control_device.c` CLEAR/RESTORE `o[4]/o[5]` 交换 | 1 | 5 行（3 findings + 2 行汇总） | `[FAIL] IOCTL CLEAR/RESTORE projection: missing or out of order: o[4] = srsp.queries;` |
| M2 `yghv_regchan.c` APPLY `rsp->out[4]/out[5]` 交换 | 1 | 5 行（3 findings + 2 行汇总） | `[FAIL] registry ETW_APPLY: missing or out of order: rsp->out[4] = srsp.queries;` |
| M3 `control_device.c` info 常量 8→7 | 1 | 5 行（3 findings + 2 行汇总） | `[FAIL] IOCTL: info length constants drifted: ['0', '3 * sizeof(UINT64)', '7 * sizeof(UINT64)', '4 * sizeof(UINT64)']` |
| M4 `yghv_regchan.c` QUERY 顶层 reason `OK↔CALL_FAILED` 映射交换 | 1 | 3 行（1 finding + 2 行汇总） | `[FAIL] registry ETW_QUERY: missing or out of order: rsp->reason = (srsp.reason == YGHV_ETW_OK) ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED;` |
| M5 `control_device.c` `o[3]` 由 reason 改投 changed | 1 | 4 行（2 findings + 2 行汇总） | `[FAIL] IOCTL CLEAR/RESTORE projection: missing or out of order: o[3] = (UINT64)(uint32_t)srsp.reason;` |
| M6 `service.c` APPLY mode 不再原样 `(int)req->mode` | 1 | 4 行（2 findings + 2 行汇总） | `[FAIL] service.c APPLY: missing or out of order: reason = yghv_etw_apply((int)req->mode, &st);` |
| M7 `control_device.c` 重新直接调用 `yghv_etw_init()` | 1 | 4 行（2 findings + 2 行汇总） | `[FAIL] control_device.c: direct ETW engine call found` |

3. 标准 runner 级负控（隔离树 `work/m5arch04/phase2-etw/negative-runner/`，运行前已核对相关文件与工作区 SHA-256 相同；每次结束恢复并核对与真实源哈希相同，真实工作区 C 文件未被改动）：
   - `control_device.c` 的 `o[4]/o[5]` 交换：`run_source_checks.ps1` exit 1；`[RUN] etw_service_source_check.ps1` 输出 `[FAIL] IOCTL CLEAR/RESTORE projection: missing or out of order: o[4] = srsp.queries;`、`[FAIL] IOCTL CLEAR/RESTORE projection: missing or out of order: o[5] = srsp.updates;`、`[FAIL] negative self-test anchor missing (IOCTL CLEAR/RESTORE o[4]/o[5] swapped) in control_c`、`[FAIL] ETW typed service source gate: 3 finding(s)`、`[FAIL] ETW typed service source gate failed (exit 1)`；该次负控 stats 为 `scripts=50 passes=232 selftests=172`。日志 `final/neg_runner_ctl_o4o5.log`、退出码 `final/neg_runner_ctl_o4o5.exit.txt`（1）、摘要 `final/neg_runner_ctl_o4o5_summary.json`（200.8 s）。
   - `yghv_regchan.c` 的 `rsp->out[4]/out[5]` 交换：runner exit 1；`[FAIL] registry ETW_APPLY: missing or out of order: rsp->out[4] = srsp.queries;`、`[FAIL] registry ETW_APPLY: missing or out of order: rsp->out[5] = srsp.updates;`、`[FAIL] negative self-test anchor missing (registry APPLY out[4]/out[5] swapped) in regchan_c`、`[FAIL] ETW typed service source gate: 3 finding(s)`、`[FAIL] ETW typed service source gate failed (exit 1)`；stats `scripts=50 passes=232 selftests=172`。日志 `final/neg_runner_reg_out4out5.log`、退出码 `final/neg_runner_reg_out4out5.exit.txt`（1）、摘要 `final/neg_runner_reg_out4out5_summary.json`（211.0 s）。
   - 噪声说明：隔离树不是 git 仓库，`script_call_check.ps1` 两次都把 `Get-FileHash`（PowerShell 5.1 别名解析差异）报为未定义调用而失败；首次 control 负控时镜像根尚无 `README.md`，`docs_check_selftest.ps1` 也失败一次（随后把工作区 `README.md` 原样复制进镜像，registry 负控只剩 `script_call_check.ps1` 这一项与 ETW 无关的失败）。这两项属隔离副本的环境性失败，不是本次变异的结果；与 ETW 变异直接相关且稳定复现的是 `etw_service_source_check.ps1` 的 FAIL 与 runner 的 exit 1。负控 stats 232/172 只是少了该门禁的 2 行 PASS/自检计数，不代表正常工作区统计。

**C. 本轮补全/更正的报告文本**

§1.1 的 `test_etw_service_model.py` 行数/哈希由初版 782 / `8501A8C4…` 更正为 1389 / `E00FCB9D…`；§1.2 m5 README 哈希更新为 `7EEEDA78…`；§1.2 末段与 §3 的测试计数由初版 23 / 59 更正为 26 / 62；§6.3 由“待补全”替换为本节实测记录。§6.1/6.2 的 F1/F2 修复描述与当前代码一致，未改。


