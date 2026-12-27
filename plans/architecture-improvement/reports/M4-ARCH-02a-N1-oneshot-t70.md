# M4 ARCH-02a N1 收口（t70）：yghv_ctx_dm_init one-shot 加固 — 实现、门禁与实机验收

- 日期：2026-12-25（本地），执行：captain（fi-impl/fi-designer/gate-runner 等成员 `dsh-opencode-go/deepseek-v4.1-flash` 订阅到期 PERMISSION_DENIED，由 captain 直接执行并独立复核）
- 任务：t31 独立复审 `M4-ARCH-02a-context-review.md` §4 N1（Low，非阻断，后续 one-shot 加固未并入 final）
- 结论：**N1 已加固并实机正常路径 PASS**；`ARCH-02` 保持 `partial | device-current`（bounded direct-map 重新设计仍未做，本次仅关闭重入窗口风险）

## 1. 问题（t31 N1 原文要点）

- `mem_island.c` 的 `yghv_ctx_dm_init` 每次进入都：`InterlockedExchange64(&g_ctx_dm.valid,0)` → 清 `base/max_phys=0`、`nranges=0`、清 `ranges[]` → `generation++` → 探针/枚举/合并 → 发布字段 → `valid=1`。
- 调用点不止 `main.c` load PASSIVE（`main.c:5922`，legacy `main.c` 声明 `:5907`），运行时 legacy control IOCTL 自检路径 `control_device.c:4776`（`yghv_island_init(in[0..3])` → `yghv_ctx_dm_init`）仍可再次进入。
- 若此时缓存已发布且有并发 VMEXIT 读者，读者可能在 `valid` 被清/字段重建窗口看到部分旧/新字段；`nranges/ranges` 为非原子普通字段，C 数据竞争/并发发布理论风险成立（实际读者先查 `valid` 再查范围，倾向 fail-closed；未发现可证明 OOB/UAF）。

## 2. 设计与实现（t70）

### 2.1 文件与哈希

| 文件 | 改前 | 改后 |
|---|---|---|
| `YuanGuardHV/hv/mem/mem_island.c` | 475 行 `891C0C96…` | **514 行 `873C3B8113F9CFEDD56A7760323018585980DE2E0B7959EB4AFC0E659737CD55`**（20,151 B） |
| `YuanGuardHV/hv/common/mem_island.h` | 106 行 `CBB349FF…` | **114 行 `5C9EEF25E97C8E66A42F960E83CA2BEC879E27EF39EAFB99CE59AC43870E498A`**（5,436 B） |
| `YuanGuardHV/hv/main.c` | 6481 行 `ADBAB81F…` | 未改 |
| `YuanGuardHV/hv/arch/yghv_hv.cpp` | 9593 行 `4675CFF8…` | 未改 |
| `YuanGuardHV/hv/common/control_ioctl.h` | 1560 行 `D95A52D7…` | 未改（不改 IOCTL 编号/线格式） |

备份：`work/m3n1/backup/{mem_island.c.t70pre.bak, mem_island.h.t70pre.bak}`。

### 2.2 一次性状态机

- 新增静态：`static volatile LONG64 g_ctx_dm_init_state;`（loader 清零 BSS，每次镜像加载仅一次机会）、`static volatile LONG64 g_ctx_init_reentries;`。
- 宏：`YGHV_CTX_INIT_IDLE 0`、`ARMED 1`、`PUBLISHED 2`、`FAILED 3`。
- `yghv_ctx_dm_init` 入口第一件事（先于任何 cache 写）：`prior = InterlockedCompareExchange64(&g_ctx_dm_init_state, ARMED, IDLE)`。若 `prior != IDLE`：`InterlockedIncrement64(&g_ctx_init_reentries)`；若 `prior == PUBLISHED && yghv_ctx_dm_ready()` 返回 1（幂等成功），否则返回 0（ARMED 并发进行中或 FAILED 之后均 fail-closed）；**该分支不写任何 cache 字段**。
- 首个胜者继续执行原逻辑：清 `valid/base/max_phys/nranges/ranges`、`generation++`、`g_island_probes=2`、stage=0 → 探针/`MmGetPhysicalMemoryRanges` 枚举/排序合并/校验（stage 1..18 与 `init_fail_stage` 语义不变）→ 发布 base/max_phys/nranges/ranges → `valid=1` → `g_ctx_dm_init_state=PUBLISHED` → 返回 1。
- 失败路径 `failed:`：`valid=0`、`nranges=0`、`base=0`、`max_phys=0` → `g_ctx_dm_init_state=FAILED` → `g_ctx_init_failures++` → 返回 0。
- `yghv_island_init` 仍只是委托 `yghv_ctx_dm_init`（legacy IOCTL 返回语义不变：成功 1→STATUS_SUCCESS；首调失败或之后任何重入→0→STATUS_UNSUCCESSFUL）。
- `yghv_island_stats_t` 新增 `uint64_t init_reentries`（`out->init_reentries` 由 `stats_get` 用 `InterlockedCompareExchange64(&g_ctx_init_reentries,0,0)` 读取）；`yghv_island_stats_reset` 清计数 `init_reentries/init_failures/init_fail_stage` 但**有意不重置 `g_ctx_dm_init_state`**（诊断计数复位不是重建已发布缓存的许可）。
- 头文件契约注释更新：`ONE-SHOT`，明确重入不写 `valid/base/max_phys/nranges/ranges` 及返回规则；legacy 入口注释继承 one-shot。

### 2.3 效果

- 首调成功（PUBLISHED）：之后任意多次重入（含运行时 legacy IOCTL）零写 cache，返回 1 幂等；`generation` 不变。
- 首调失败（FAILED，本机实况）：`valid=0/base=0/nranges=0` 终态锁定；之后运行时重入只 `init_reentries++` 返回 0，不再清空/重建，也不重复累计 `init_failures`。
- 并发首调：64 线程模型中仅 1 个 CAS 胜者执行清/建，63 个只计数（PUBLISHED 后返回 1，ARMED 窗口内返回 0）。

## 3. 离线模型

- 新文件：`plans/architecture-improvement/m4/ctx_init_oneshot_model.py`（Python 3，纯状态机 + `--source/--header` 源码抽取断言）。
- 基础：`CTX_INIT_ONESHOT_MODEL base pass=34 fail=0`。用例：T1 首调失败→0/FAILED/stage/failures；T2 FAILED 后重入→0 且零写、failure 不增、reentries=1；T3 `stats_reset` 清计数不清状态；T4 首调成功→1/PUBLISHED/ready、1000 次重入均 1 且零写、generation/base 不变；T5 PUBLISHED 但 ready=0→重入 0 零写；T6/T7 ARMED 窗口并发重入→0 零写（成功/失败两条首调路径）；T8 64 线程并发首调均见 1、仅一次发布、reentries=63；T9 64 线程失败路径均见 0、failures=1、reentries=63、generation 只增一次；T10 200 组随机操作序列终态与 cache 不变量。
- 源码抽取：`--source D:\yuanguard\YuanGuardHV\hv\mem\mem_island.c --header D:\yuanguard\YuanGuardHV\hv\common\mem_island.h` → `source pass=26 fail=0`，总 `TOTAL pass=60 fail=0`（exit 0）。断言含：四个宏值、state/reentries 为 `static volatile LONG64`、CAS 位于 `valid=0` 之前且 `ARMED` 全文件仅出现于定义+CAS 期望值、重入分支位于 CAS 与首个 reset 之间且包含 `InterlockedIncrement64(&g_ctx_init_reentries)` 与 `prior == PUBLISHED && yghv_ctx_dm_ready()` 返回 1、重入分支无任何 cache 写、`valid=1` 先于 `PUBLISHED` 存储、`FAILED` 在 `valid/base/max_phys` 清理后且 `failures++` 在终态后、状态写入恰为 PUBLISHED 与 FAILED 两处、去注释后 `g_ctx_dm_init_state` 恰 4 处引用、`stats_get` 公开 `init_reentries`、`stats_reset` 清 `g_ctx_init_reentries` 且不出现 `g_ctx_dm`/状态、头文件含 `init_reentries` 字段与 `ONE-SHOT`/`never writes` 契约、legacy 入口纯委托。

## 4. 静态门禁

| 门禁 | 结果 |
|---|---|
| `YuanGuardHV/tests/source_citation_check.ps1` | PASS（124 citations / 5 documents；未改 `main.c`，无漂移） |
| `YuanGuardHV/tests/docs_check.ps1`（`YGHV_CHECK_STATS` 指向最新 stats 48/178/122） | PASS（43 md / 25 links / 88 records） |
| `plans/architecture-improvement/schema/validate-plan.ps1` | PASS records=22 |
| `island_alloc_check.ps1` | PASS（140 funcs, 0 of 88 alloc sites inside island） |
| `island_write_check.ps1` | PASS（195 write sites, none reachable, 140 funcs） |
| `island_entry_check.ps1` | PASS（140 funcs, 17 roots, 57 doors in baseline 42 / budget 60） |
| `irql_contract_check.ps1` | PASS |
| `passive_api_check.ps1` | PASS（140 island funcs, 11 call sites none reachable） |
| `exit_rip_contract.ps1` | PASS（38 cases） |
| `eol_check.ps1` | PASS（216 text files, 0 mixed） |
| `stub_stack_contract.ps1` | PASS |
| 模型回归 `island_range_model.py` | `ISLAND_RANGE_CORPUS pass=11 fail=0` |
| 模型回归 `context_cache/retire/registry/reserve` | 全部 `ALL CHECKS PASSED` |
| `ctx_init_oneshot_model.py`（基础 / `--source`） | 34/0、26/0，总 60/0 |

> 说明：以上为改后、构建前跑的一轮（`mem_island.c` 新哈希下源码抽取已通过）；构建日志自身的一轮 `run_source_checks` 为 `scripts=48 passes=178 selftests=122`，resource_ledger_check PASS。

## 5. 干净重建（captain）

- 命令：`powershell -NoProfile -ExecutionPolicy Bypass -File D:\yuanguard\logs\run_build729.ps1`（后台作业，`YGHV*` 环境清空；脚本内 `YGHV_BAREMETAL_STEP=206`、`YGHV_206B_COEXIST=1`、`YGHV_206B_GNPT=1`）。
- `BUILD_ID=20261225_193714`，`BUILD_EXIT=0`，`[YuanGuardHV] Build SUCCESS`，`ALL SOURCE CHECKS PASS`，`ALL MAP CHECKS PASS`。
- `check stats: scripts=48 passes=178 selftests=122`（与 t67/t69 相同；未新增函数，island 可达集 140/57 不变）。
- 镜像 **`5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`，338,304 字节**，mtime 19:41:09，测试签名 `CN=YuanGuardHV Test`/`sig=UnknownError`。
- map `799F250ED50B8172BDD9CDAED11C8E4106B6FEC97C9E4C861655417F3134C650`，256,959 字节，mtime 19:41:04。
- 归档：`work/m3n1/{yuanguard_hv.5FD21463.bin.sys, yuanguard_hv.5FD21463.map, artifact_manifest.5FD21463.json, check_stats_t70.txt, build_729_t70.log, build_729_t70.raw.log, build_729_keylines.txt}`；改前 bin 备份 `work/m3n1/backup/yuanguard_hv.0FA2281D.bin-pre-t70.sys`（== 当时部署 0FA2281D…/338,304）。

## 6. 实机验收（正常路径，2026-12-25 19:41:37–19:42:02）

脚本：`work/device-m3n1/run.ps1`（部署+启动+加载日志）、`work/device-m3n1/ctlstop.ps1`（控制面 4 条 + 停止 + 卸载日志 + 设备/事件/dump 检查）；日志 `work/device-m3n1/t70-load.progress.log`、`work/device-m3n1/t70-unload.progress.log`。

### 6.1 部署前

- `yghvpa` STOPPED；`bin` = `5FD21463…`/338,304；`C:\yghv_pa.sys` = `0FA2281D…`/338,304（旧 ARCH-03 镜像）；`boot_before=2026-12-25 18:48:25`。
- 旧部署件已备份 `work/device-m3n1/yghv_pa.0FA2281D.before-t70.backup.sys`（`0FA2281DF03C0DC670E1B1034544AFD5AD4C800BD4B7E56F8EF3F97A845C3972`/338,304）；脚本确认 STOPPED 后复制新镜像，`deployed == bin == 5FD21463…`。

### 6.2 加载与运行（19:41:37–19:41:40）

- `sc start yghvpa` exit 0 → `STATE: 4 RUNNING`；2 秒后仍 RUNNING。
- 加载关键行（`t70-load.progress.log`）：
  - L10 `entry`；L17 `ctx dm called=0x1`；L18 `ctx dm init rc=0x0`；L19 `ctx dm ready=0x0`；L23 `ctx dm init failures=0x1`；L24 `ctx dm init fail stage=0x2` —— 首调一次性进入并失败于 stage 2（`base_a != base_b`，与 t39 相同的本机 direct-map 探针限制），缓存 `valid=0` fail-closed 未发布；状态机锁定 `FAILED`，此后运行时 legacy IOCTL 重入只会 `init_reentries++` 返回 0，不再触碰 cache。
  - L43 `npt set ok`；L46 `regchan started=0x1`；L47 `hv ncr3=0xc7b21000`；L49 `YuanGuardHV_44b1f9f3`；L50 `hv coexist dispatch`；L51 `hv notify reg rc=0x0`。
  - L70 `hv core barrier: created=0xc`；L76 `ready=0xc`；L77 `failed=0x0`；L78 `waits=0x1`；L79 `hv entry rc=0x0000000000000000`。
  - `HKLM\SYSTEM\CurrentControlSet\Services\YghvDevice\DeviceName = YuanGuardHV_44b1f9f3`。

### 6.3 控制面与卸载（19:41:5x–19:42:02）

- `yghv_ctl.ps1 state` exit 0（`state: active=0 pid=0 page_count=0`）；`mem-view` exit 0（`ready=0 main=0xC7B21000 alt=0xC7DFD000 pages=0 observers=0 ... failures=0`）；`mem-engine` exit 0（`selection=auto api: reads=0 writes=0 fail=0`）；`mem-bp` exit 0（`count=0 hits=0 recorded=0 refusals=0 missed=0`）。`mem-view`/`mem-engine`/`mem-bp` 与历史一致显示 0/未启用态（本机未启用对应功能），命令均成功返回。
- `sc stop yghvpa` exit 0 → `STATE: 1 STOPPED`；卸载关键行（`t70-unload.progress.log`）：L16 `npt: reserve pages=0x200`；L85 `regchan requests=0`；L90 `hv core reap: threads reaped=0xc`；L91 `unreaped=0x0`；L93 `live core threads left=0x0`；L100 `invmrun at unload=0`；L101 `host rsp mismatch=0`；L103 `npt: island split refusals=0`；L104 `reserve pages left=0x200`；L109 `VPD residual before=0xc`；L110 `invmrun=0`；L111 `stopped=0xc`；L112 `freed=0xc`；L113 `vmcb slots cleared=0xc`；L114 `reason=0x0`；L118 `hide live at unload=0`；L120 `dr hits at unload=0`；L132 `live vpd at end of unload=0`。
- 卸载后：`YghvDevice` 键存在、`DeviceName=<absent>`；`\\.\YuanGuardHV` `open_failed`（设备已移除）；`boot=2026-12-25 18:48:25` 未变；`events=none`（无新 1001/6008）；`latest_dump=2026-12-20 00:33:55`（旧，无新 dump）。

### 6.4 最终状态核对

- `bin == C:\yghv_pa.sys == 5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462` / 338,304 字节；服务 STOPPED。
- `verify_artifact.ps1 -DeployCheck` PASS：`bin == deployed == 5FD21463…`；manifest 刷新 `018FA4786E9D8A382CF33B140A1FF38495896F86C279FCD445800A367370F15B` / 1,025 B / `2026-12-25 19:42:10 +08:00`，`generated_at=2026-12-25 19:42:10 +08:00`、`tracked_dirty_count=21`、image/deployed=`5FD21463…`/338,304、map `799F250E…`/256,959、`source_commit=6c022807…`。
- `docs/HANDOFF.md` image-hash 行（L8071）`5fd21463743dc9df4c31dfde55f4460790fb9d13aee58fedb1c037a6eb93b462`；新增 t70 当前部署块，上一条 19:22 块标为历史。

## 7. 局限（如实）

1. 实机只做了正常加载/控制面/卸载路径；本机 `ctx_dm_init` 首调仍失败于 stage=2，故 `PUBLISHED` 幂等重入与成功发布后重入零写只在离线模型（T4/T5/T6/T8）中验证，实机未出现该终态。
2. 并发/数据竞争消失的论证来自原子 CAS 状态门 + 模型 + 静态抽取，未做实机并发压测（legacy IOCTL 运行时重入与 VMEXIT 并发读者同时发生的情形未在硬件上构造）。
3. `init_reentries` 只进入 `yghv_island_stats_t`；legacy IOCTL 的 8-qword 线格式未改（`out[6]/out[7]` 仍 0），`main.c` 加载 trace 未增行（避免 52 处 docs 行号引用漂移），因此实机本次日志未直接打印 reentries 值；首次加载 `init_reentries` 必为 0（重入尚未发生），其非零行为由模型覆盖。
4. 未做新的独立复审/独立门禁（成员与子智能体 provider 订阅到期）；由 captain 自行完成实现、模型、门禁、构建与实机并留存日志供复核。
5. 本次不触及 bounded direct-map 重新设计（ARCH-02a 仍未达成，ARCH-02 保持 `partial | device-current`）；`ARCH-04/05` 等仍 absent/unrun。

## 8. 回退

- 源码：`work/m3n1/backup/mem_island.c.t70pre.bak`（`891C0C96…`/475）、`mem_island.h.t70pre.bak`（`CBB349FF…`/106）；文档 `work/m3n1/backup/{records.txt.t70pre.bak, README.md.t70pre.bak, HANDOFF.md.t70pre.bak}`。
- 部署：`work/device-m3n1/yghv_pa.0FA2281D.before-t70.backup.sys`（`0FA2281D…`/338,304，ARCH-03 镜像）；回退步骤：`sc stop yghvpa` 确认 STOPPED → 复制回退件到 `C:\yghv_pa.sys` 与 `bin/yuanguard_hv.sys` → 恢复源码备份 → 同步 `docs/HANDOFF.md` image-hash 回 `0fa2281d…` → 重跑 `verify_artifact.ps1 -DeployCheck`、`docs_check`、`emit_current`。
