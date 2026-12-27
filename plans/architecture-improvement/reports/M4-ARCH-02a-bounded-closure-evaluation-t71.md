# M4 ARCH-02a bounded direct-map：重新设计评估与关闭/搁置决策（t71）

- 日期：2026-12-25（本地 19:46）
- 角色：captain（成员 fi-designer/fi-impl/gate-runner 等 `dsh-opencode-go/deepseek-v4.1-flash` 订阅到期 PERMISSION_DENIED，未再派发成员/子智能体）
- 性质：**只读评估 + 记录决策**；不改任何 C 源码、不构建、不部署、不启停服务；当前部署保持 t70 镜像 `5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462`/338,304、`yghvpa` STOPPED。
- 决策：**ARCH-02a bounded direct-map 通用有界读记为 CLOSED/shelved（关闭/搁置），不从当前树移除；保留代码仅作 diagnostic/legacy 自检用途，默认 fail-closed。** `ARCH-02` 保持 `partial | device-current`（不计入 ok）；不宣称 ARCH-02a 目标达成。

## 1. 背景与已确证事实（不再重复调查）

- ARCH-02a 目标：VMEXIT（GIF=0）热路径用“direct-map base + PA”的普通 load 取代 `MmGetVirtualForPhysical`/`MmGetPhysicalAddress` 等 MM 调用，提供通用有界上下文读。
- 已实机证伪（t39 trace，`work/device-arch02a-fix/arch02a-t39-load.progress.log`）：`yghv_ctx_dm_init` 以两个 `MmGetVirtualForPhysical(PA)` 返回的 VA 页对齐后减 PA 推 base：PA A `0xc7b30000` → VA `0xffffb380bb33b000` → derived `0xffffb37ff380b000`；PA B `0xc7b2f000` → VA `0xffffb380bb33e000` → derived `0xffffb37ff380f000`；相差 `0x4000`，`base_a != base_b` → `init_fail_stage=2`。两个 probe 页（NPT 页表，`MmAllocateContiguousMemory` 分配）不是同一线性 direct-map 别名的锚点。
- 因果链（t39）：init 失败 → 缓存从未发布（`valid=0`）→ ARCH-02a 期间 CR 自取指无 DecodeAssist 时永久失败 → 进入只覆盖部分 GPR 的硬件 `ExitInfo1` 回退 → 错写 CR3/CR4 → guest 复位（两次事故 t30 `95A91050…`、t35 `7653CE83…`，仅 6008 无 dump）。t39 已把热路径回退到 ARCH-01c；ARCH-02b（t46–t49）已补全 16 GPR 纯解码并在 `d.ok==0` 时 fail-closed `KeBugCheckEx(0xE2,0x20603)` 不写猜测值；ARCH-02c 遥测槽完成并性能达标。
- t31 复审 N1（`ctx_dm_init` 重入窗口）已由 t70 关闭：`yghv_ctx_dm_init` 一次性状态门 `IDLE→ARMED→PUBLISHED/FAILED`，重入零写 cache，本机首调失败即锁定 `FAILED`。
- 本机 t70 实机读数（19:41:37–19:42:02）：`ctx dm called=1 / init rc=0 / ready=0 / init failures=1 / fail stage=0x2`；bounded 路径从未执行；正常加载/控制面/卸载 PASS。

## 2. 可选路线逐项评估（基于 `M4-ARCH-02a-directmap-notes.md`、`M4-ARCH-02a-redesign.md` 与本次源码只读核对）

| 路线 | 评估结论 | 理由 |
|---|---|---|
| A. 继续用 `MmGetVirtualForPhysical` 增加探针/换页型推 base | **否决** | 返回的是按 PFN/PTE 反查的某个系统 VA，不保证是线性 direct-map 别名，也可能 NULL/错别名（历史 9.271–9.273、9.299、9.305.2）。实机 t39 已否证两探针；更多“碰巧一致”不构成任何覆盖保证。 |
| B. 硬编码/推导 `KUSER_SHARED_DATA` 或某历史 probe 常量作 base | **否决** | 固定的是 KUSER_SHARED_DATA 的 VA，不证明其页是 direct-map 主别名；历史记录 9.310/9.315 的 PA 值本身不一致（`0x575E000` vs `0x575F000`）；且 9.321 已实测高 PA `0x355C17000` 的 `base+PA` 触发 `0x50`，低地址成功不代表全 RAM 覆盖。 |
| C. 逆向/扫描页表自建 base（未公开 `MiVisibleState`/`MmPteBase` 等内部字段、页表遍历找自映射） | **不采用为产品路径** | 无 WDK 文档化导出、依赖具体 Windows build/启动随机化/内核配置（KVA shadow、5-level paging 等），需要独立内核调试器取证与版本适用范围；属于高风险未验证逆向路线，超出“可靠、可实机验证”的重启条件。 |
| D. 仅缓存自有持久页的已知 VA（per-page cache） | **不解决通用读** | 只对驱动自己持续存活的具体页有效，不能由目标 PA 任意翻译；不满足 ARCH-02a 的通用有界上下文读目标。 |
| E. `MmIsAddressValid` 作为安全证明 | **不能替代 base** | 只说明“不缺页”的可能性，不 pin、不证明是正确 direct-map 目标；仍是一次 MM 调用，不满足“GIF=0 热路径零 Mm*”。 |
| F. 重启/继续投入 bounded 重新设计（先做独立取证与大量实机实验） | **不选（成本/风险高于收益）** | 需要：内核调试器或等效独立映射取证、跨 build 适用性证明、每个 PA 区间的覆盖验证、热路径分步启用与多轮实机回滚测试。ARCH-02b/02c 已消除 CR 错写根因并使遥测不再依赖热路径全局原子；ARCH-02a 剩余价值（性能/架构纯粹性）不足以支撑该风险；弱内存/TLB/硬件并发限制仍未验证。 |
| G. 记录 CLOSED/shelved，保留代码 diagnostic-only，ARCH-02 保持 partial | **采用** | 如实反映现状；代码经 t70 one-shot 门控默认 fail-closed，不接入任何热路径；未来条件成熟可重启。 |

## 3. 决策与保留代码现状

### 3.1 决策
1. **ARCH-02a bounded direct-map 通用读 CLOSED/shelved（2026-12-25，t71）**；不再投入实现；`ARCH-02` 记录保持 `partial | device-current`，不计入 ok；`ARCH-02b`/`ARCH-02c` 已完成结论不变。
2. 保留 `YuanGuardHV/hv/mem/mem_island.c`（514 行 `873C3B81…`，t70 one-shot）与 `common/mem_island.h`（114 行 `5C9EEF25…`）以及调用方 `main.c:5907-5950`（load PASSIVE 诊断）、`control_device.c:4757-4818`（legacy IOCTL 诊断/自检）、`mem_time.c:200-204/272-278`（以 `yghv_island_base()==0` 守卫：不可用时拒绝/保持泄漏不误 free）。
3. 保留理由：① 作为有界读/诊断基础设施与 t31 N1/t70 加固的已验证载体，历史证据引用稳定；② 移除需改 `main.c`（52 处 docs 行号引用）、`control_ioctl.h`、`control_device.c`、`mem_time.c` 及测试预算，收益低；③ 当前默认 fail-closed 且不在热路径。
4. 保留不变量：不得把 bounded 读接入任何 VMEXIT/CR/NPF 热路径；不得以 `yghv_island_init`/`yghv_ctx_dm_init` 从运行时重入来重建缓存（t70 one-shot）；不得恢复 `MmGetVirtualForPhysical` 探针推 base 的注释/文案。

### 3.2 本次只读核对（2026-12-25 19:46，实读当前树）

| 符号/消费者 | 位置 | 用途与门控 |
|---|---|---|
| `yghv_ctx_dm_init` | `mem_island.c:63`（声明 `mem_island.h:51`） | 唯一首次调用清 cache/重建；`main.c:5922` load PASSIVE 诊断调用（`main.c:5907` extern 声明） |
| `yghv_island_init` | `mem_island.c:220-223` | 纯委托；`control_device.c:4776` legacy IOCTL 自检路径，重入由 t70 门控拒绝 |
| `yghv_island_stats_get`/`yghv_island_ready` | `mem_island.c:481`/`47-54` | `main.c:5933/5936` 诊断 trace；`control_device.c:4760-4761` 诊断输出 |
| `yghv_island_read`/`yghv_island_write` | `mem_island.c:417`/`447` | `control_device.c:4810` legacy IOCTL 读探针；全部经 `yghv_ctx_phys_read`/`yghv_ctx_phys_check`，首检 `valid!=1` 即拒绝 |
| `yghv_ctx_phys_read`/`yghv_ctx_guest_va_to_pa`/`yghv_ctx_read_guest_linear` | `mem_island.c:291`/`311`/`381` | 仅在 `mem_island.c` 内部互相调用（`island_range_model.py` 覆盖范围语义） |
| `yghv_island_base()` 消费者 | `mem_time.c:200-204`（untrack 释放回退）、`mem_time.c:272-278`（stage 拷贝） | 先 `if (yghv_island_base())`/`if (!yghv_island_base()) return`；缓存未发布（本机现状）时 untrack 保持泄漏不误 free、stage 返回 0 拒绝 |
| `yghv_hv.cpp` 对 `yghv_ctx_*`/`mem_island` 引用 | 0 处（grep 实读） | 热路径无 bounded 消费者 |

- 保留静态门禁现状（t70 已复跑）：`island_entry_check` 140 函数/57 门/预算 60（基线 42）；`island_alloc_check` 140 函数内 0/88 分配站点可达；`island_write_check` 195 写入站点全在岛外；`irql_contract_check`/`passive_api_check` PASS；`eol_check`/`exit_rip_contract` PASS。

### 3.3 若未来重启 bounded direct-map：必需前提（沿用并强化 §2 gating，均未满足）
1. 先以独立方法（内核调试器查宿主 PTE/`!pte` 或等效可复现取证）证明一个**跨 build/启动可用**的 direct-map base 来源；禁止再用两个 `MmGetVirtualForPhysical` 探针，禁用未公开内部字段除非给出本 build 实机证据与版本适用范围。
2. PASSIVE 自检：≥4 个不同分配类型/物理地址量级的独立锚点（共享页、自有持久池页、连续页、高 PA 页）内容指纹一致 + 自写 nonce 校验；实机 trace 必须看到 `ctx dm init rc=1 / ready=1 / base!=0 / ram_ranges>0 / init failures=0 / init fail stage=0`。
3. 逐区间覆盖验证（低/高 PA），热路径仍保留 `MmIsAddressValid(va/last)` 双检与 fail-closed；先 CR 读再 NPF 读分步单独构建/单独实机确认，失败立即回退。
4. 需用户明确批准重启并重新登记 ARCH-02a 任务；在此之前不得改热路径或恢复相关注释中的“已验证”措辞。

## 4. 风险与局限（如实）

- 本评估为文档/静态证据复核，未做新的内核调试器取证或跨 Windows build 实测；不排除其他 Windows 版本/配置存在可靠的文档化或可验证 base 来源，但当前无证据且不在本项目支持范围内。
- 保留代码在 `PUBLISHED` 理论上可达时的行为仅在离线模型（`ctx_init_oneshot_model.py` T4/T5/T6/T8）验证；本机实况为 `FAILED` 终态，所有 bounded 读拒绝。`mem_time.c` 在 `base!=0` 时直接 `base+spa` 的潜在映射覆盖风险随重设计关闭而继续存在为“未启用代码”风险；当前 `ready=0` 不可达。
- ARCH-02 保持 `partial | device-current`：ARCH-02a 未达成而关闭；`ARCH-02b/02c` 完成结论不受影响；ARCH-03 `present/device-current` 不变；计数 `ok=9 partial=11 rejected=0 todo=2`。
- 本次不改源码/镜像，故无需重建/部署/重跑实机；镜像保持 `5FD21463…`/338,304、manifest `018FA478…` 19:42:10、`yghvpa` STOPPED、boot `18:48:25`。

## 5. 回退/重启路径

- 文档回退：`work/m3n1/backup/records.txt.t70pre.bak` 为 t70 前；t71 仅追加文字，不改变状态哈希/部署事实。
- 重启 bounded：按 §3.3 前提 + 重新登记 ARCH-02a；源码起点为当前 `mem_island.c`（t70 one-shot）与 `main.c:5907-5950` 诊断块（可原样保留先用 PASSIVE 取证）。
