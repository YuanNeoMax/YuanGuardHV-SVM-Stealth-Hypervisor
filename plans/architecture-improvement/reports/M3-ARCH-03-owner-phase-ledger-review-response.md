# M3 ARCH-03 owner/phase 台账：复审（needs_revision）响应与 t67 收尾记录

- 日期：2026-12-25（最终干净构建）；源码修复完成于 2026-12-20 17:34–17:36（fi-impl），构建/收尾由 captain 接管完成（fi-impl/fi-designer 的 dsh-opencode-go 订阅到期 PERMISSION_DENIED）。
- 对应复审报告：plans/architecture-improvement/reports/M3-ARCH-03-owner-phase-ledger-review.md（SHA 5DD7735E…，verdict needs_revision：Medium×1 + Low×2，无 High/Blocker）。
- 最终构建：BUILD_ID=20261225_190518（logs/run_build729.ps1，清空 YGHV*），BUILD_EXIT=0，[YuanGuardHV] Build SUCCESS，ALL SOURCE CHECKS PASS，ALL MAP CHECKS PASS，check stats scripts=48 passes=178 selftests=122。
- 最终候选镜像：**0FA2281DF03C0DC670E1B1034544AFD5AD4C800BD4B7E56F8EF3F97A845C3972 / 338,304 字节**（manifest generated_at 2026-12-25 19:09:22 +08:00，tracked_dirty_count=21）；map C03B1F9590B5ED11D701A6300578F42B18E5EB74B0E02B9AB393038F7087FA26 / 256,789 字节。
- 部署件未触碰：C:/yghv_pa.sys 仍 058F0A7F0AFD5D4C0FB1E04FC5F71A591C781A3B8C1898A15BF1E4194EB22A4D / 338,304（M3 F2 已实机通过件）；yghvpa STOPPED；未部署、未 sc start/stop、未 commit/push。

## 1. Findings 逐条处置

### F1 [Medium] 门禁不校验实际回滚块次序，且文本存在性可被注释绕过 —— 已修复
- resource_ledger_check.ps1（393 行，SHA A724B9B101EF78E6BEFD8051A091FDF9A07C50E97ACC486639A2CA9C939A090B）：
  - 新增**实际回滚块相对次序**检查：在 yghv_entry_rollback 函数体内定位各 guarded 块的源码位置，正常释放路径必须按 rollback_order 严格递增（5 ENTRANCE 全部先于 8 DATA）。门禁输出第 2 条现为：rollback phases QUIESCING->RELEASED cover 15 guarded branches; real normal-path block order matches rollback_order。
  - 所有 token/IndexOf/regex 检查前先**剥离 C 注释（// 与 /* */）与字符串字面量**；把 RELEASED 调用注释掉不再能通过。
  - 自检（内存字符串，不改源码树）新增：删除 RELEASED 行、注释 RELEASED 调用、表次序交换、**channel_up(ENTRANCE) ↔ decoy_inited(DATA) 整块交换** 均被捕获（门禁输出：[PASS] self-test: deleted RELEASED line and commented-out RELEASED call were both caught；[PASS] self-test: table order swap and channel_up<->decoy_inited rollback block swap were both caught）。
- resource_ledger_model.py（18,018 字节，SHA 4FB3D07BE651A5D5CA2BE3F16AE3102BB6BA95A5FB83C900DD99E514FC28C3DB）同步：audit() 剥注释检查、增加 sizeof(YGHV_RES_DESC)==56 文本断言；--source 输出 **RESOURCE_LEDGER_MODEL pass=138 fail=0**。

### F2 [Low] g_res_desc[0].owner 不实 —— 已修复
- main.c 中 hv_notify_reg 的 owner 由 "arch/yghv_hv.cpp + main.c" 改为 "main.c"（yghv_hv_process_notify 定义/调用仅在 main.c）；设计报告与实现报告相关表述已同步。

### F3 [Low] 非 deferred 末尾汇总 trace 永不输出 —— 已修复
- 删除 yghv_entry_rollback 末尾（yghv_trace_close() 之后）的两条汇总 trace 调用及 9 行代码块（main.c 6490→6481 行，净 -9）；不打印任何汇总 trace，不改变其它既有 trace/清理顺序/行为。实现报告 §4 已更正（不再声称输出两条）。

### Info（非阻塞，已顺手处理/说明）
- Info-1：run_source_checks.ps1 注释已改为 7 条 [PASS]（4 结构 + 2 self-test + 1 最终）；计数仍 48/178/122。
- Info-2：模型 audit() 已含 sizeof(YGHV_RES_DESC)==56 断言文本。
- Info-3：work/m3arch03/run_source_checks_probe.log / check_stats_probe.txt 为 docs 同步前旧探针，不作最终证据；最终证据为 build_729_final.log 与 t67-captain-gates.log。
- Info-4：sizeof(YGHV_RES_DESC)==56 为 x64-only（本驱动仅 x64 构建），已在实现报告披露。
- Info-5：复审期间并发重建 BUILD_ID=20261220_172251 与 t64 一致；t67 最终构建为 20261225_190518（新镜像 0FA2281D…）。

## 2. 变更文件与哈希

| 文件 | 最终 SHA-256 | 行/字节 |
|---|---|---|
| YuanGuardHV/hv/main.c | ADBAB81FB802761A382B6E463FA02735B1496586F352BCAD75930F0F96AAAA6E | 6481 行 / 281,717 B |
| YuanGuardHV/tests/resource_ledger_check.ps1 | A724B9B101EF78E6BEFD8051A091FDF9A07C50E97ACC486639A2CA9C939A090B | 393 行 / 25,043 B |
| YuanGuardHV/tests/run_source_checks.ps1 | 4ED4F109FC345302C7D84133D1075C3BC83F03A242E4E34987ABC6A91359DAC3 | 559 行 / 35,409 B |
| work/m3arch03/resource_ledger_model.py | 4FB3D07BE651A5D5CA2BE3F16AE3102BB6BA95A5FB83C900DD99E514FC28C3DB | 18,018 B |
| plans/architecture-improvement/reports/M3-ARCH-03-owner-phase-ledger-design.md | 14A6D1C36178C4FCC04E63DD375FB29AFB26843CF628AF55FA20A5967D451534 | 11,398 B |
| plans/architecture-improvement/reports/M3-ARCH-03-owner-phase-ledger-impl.md | 052DB4E2F60E3B6E0D001BA434FC3481AA015CB1647073E75BCB2B23926A5B9A | 16,094 B |
| bin/yuanguard_hv.sys | 0FA2281DF03C0DC670E1B1034544AFD5AD4C800BD4B7E56F8EF3F97A845C3972 | 338,304 B |
| bin/yuanguard_hv.map | C03B1F9590B5ED11D701A6300578F42B18E5EB74B0E02B9AB393038F7087FA26 | 256,789 B |
| bin/artifact_manifest.json | 4243E09C8CEED082A4BBE345CB49F22DB6C66EDDA7FF2269C2839711CC85DF59 | 19:09:22 |

## 3. 构建与独立门禁（captain，2026-12-25）

- 干净构建 logs/run_build729.ps1（清空 YGHV*，服务 STOPPED）：BUILD_ID=20261225_190518，BUILD_EXIT=0，Build SUCCESS，check stats 48/178/122，resource_ledger_check 7 条 PASS（build log 220-227）。
- 构建内：source_citation PASS、docs_check 两遍 PASS（43 md/25 links/88 records）、signed OK。
- 独立复跑（work/m3arch03/t67-captain-gates.log）：
  - resource_ledger_check.ps1：7 条 PASS，exit 0。
  - island_entry_check.ps1：140 function(s) reachable from 17 roots；57 door(s)（baseline 42, budget 60）PASS，exit 0。
  - exit_rip_contract.ps1：38 case(s)/13 groups PASS，exit 0。
  - source_citation_check.ps1：PASS（133 citations/132 resolved/1 HIST/31 fenced）。
  - docs_check.ps1：PASS（43 md/25 links/88 records），exit 0。
  - validate-plan.ps1：PASS records=22，exit 0。
  - 模型：cr_decode_model_v2 208/0；telemetry_model --source 30/0；f2_residual_model --source 70/0；resource_ledger_model --source 138/0。
- 归档：work/m3arch03/{build_729_final.log, build_729_final.raw.log, artifact_manifest_final.json, yuanguard_hv_final.map, check_stats_final.txt, t67-captain-gates.log, final-hashes.txt}。

## 4. 限制（如实）
- 本轮为只读复审修复的构建/门禁收尾；新镜像 0FA2281D… 尚未实机验证（正常加载/卸载与 FI-2/FI-3/FI-4 影子复验由 captain 随后安排）。
- 台账仍为元数据仪表：不改变清理行为/顺序/返回值/ABI/IOCTL；g_res_phase 无锁仅 PASSIVE 单线程写；门禁为文本/结构解析（依赖当前命名/格式），模型为手写 Python 镜像+文本审计，非编译后执行证据。
- ARCH-03 在 records 中的状态由后续记录任务按证据重评（本报告不改 records）。

## 5. 回退
- 源码回退：work/m3arch03/backup/{main.c.t65pre.bak, main.c.t68pre.bak, resource_ledger_check.ps1.t65pre.bak, run_source_checks.ps1.t65pre.bak}。
- 部署回退：work/device-m3f2/yghv_pa.058F0A7F.after-normal.bak.sys（058F0A7F…/338,304，当前部署件）。
