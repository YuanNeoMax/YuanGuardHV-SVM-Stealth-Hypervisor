# U-02 FINDING F-1（Medium，协议硬化项）：`npt_retire_reclaim` 缺少 claim 后复检

> **captain 最终裁决（2026-12-27，逐行核实后修订）**：本项**不是**当前可触发的 UAF。
> 离线模型证明的是「协议层缺少 claim 后复检」这一**结构性弱点**，但在**真实源码路径下该窗口不可达**，理由见下节「为何真实驱动不可达」。
> 因此 t5 的定位是**防御性硬化**（成本极低、语义更稳），而非修复一个线上缺陷。不要把本项写成「修复了 UAF」。

## 为何真实驱动不可达（两处独立论证，结论一致）

**论证一（captain 核实源码）**：全部 8 处 reader 调用点都是严格 `rd_enter → get_pt_ref → 立即使用 → rd_exit`（`npt_core.c:1651-1667 / 1700-1720 / 1751-1762 / 1782-1791 / 1804-1812 / 1851-1855 / 1966-1974`）。`npt_get_pt_ref` 在 `:945-946` 先读 PDE，**PDE 已 large 直接 `return 0`**；`:964` 在找到 slot 后再核一次 PDE，变了就 `continue` 重试。→ 新 reader 拿不到已塌 large 的旧 PT VA。

**论证二（npt-audit 的 U02-b 审计，独立得出）**：PDE 塌 large（`:1360`）→ 抬 `reader_epoch`（`:1374`）→ 才置 RETIRING（`:1391`）；回收门槛 `min_active > retire_epoch`（`:1491`）。旧 epoch reader 挡住回收；新 epoch reader 因 PDE 已 large 拿不到旧 VA（`:946`）。槽复用靠 gen CAS（`:376`），新 take 再 gen++（`:327`）。

**模型证明的那条轨迹**（reader 在 `min_active` 采样之后、release 之前进入并使用 VA）**只有在 reader 可以绕过 PDE 检查时才成立**——而当前源码里它绕不过。

> 2026-12-27，由 npt-proof 的 U02-a 离线模型在证明 P2 过程中发现；captain 已逐行核实源码成立。

## 缺陷（源码逐行）

`YuanGuardHV/hv/arch/npt_core.c` `npt_retire_reclaim()`：

| 行 | 行为 | 问题 |
|---|---|---|
| 1467 | `uint64_t min_active = ~0ull;` | 一次性快照 |
| 1471-1477 | 扫描 256 个 `reader_slots` 求 `min_active` | **采样点** |
| 1478 | 进入 `pt_reg` 扫描循环 | — |
| 1486 | `yghv_reg_state(c) != RETIRING` → continue | — |
| 1487 | `access != GATE` → busy, continue | 只挡 leaf writer |
| **1491** | `if (min_active <= s->retire_epoch) { deferred; continue; }` | **用陈旧 `min_active` 判定** |
| **1501-1503** | CAS `ctl` → `RECLAIMING` | **claim 成功** |
| 1504-1531 | `give_back` 或 `MmFreeContiguousMemory(va)`，清空槽字段 | **直接释放，无任何复检** |

## 可达轨迹（模型已完整复现）

```
T0  reader.lookup_pt        ← PDE 仍 small，读者拿到 PT VA 并准备使用
T1  merge.pde_to_large      ← PD 项变 large
T1  merge.epoch_advance     ← reader_epoch++
T1  merge.publish_retiring  ← 槽置 RETIRING，retire_epoch = 旧 epoch
T2  reclaim.quiescent       ← 用**采样时刻**的 min_active 判定「静默」
T2  reclaim.claim           ← CAS 成功
T2  reclaim.release_page    ← 释放 PT 页，而 T0 的读者仍在用
```

**关键点**：
1. `merge` 第 1-3 步（L1245-1254）只检查 `access==GATE`（挡 leaf writer），**不检查是否有活跃读者**——读者与 merge 之间无互斥。
2. `min_active` 的采样发生在 claim **之前**；claim 与释放之间没有窗口复检。
3. **P1 的 gen 校验此时保护不了**：gen 只防页面重复入栈（ABA），防不住「仍在使用该页的读者」。

## 后果

读者持有已释放（或已回收到 reserve 池并被别处复用）的 PT 页 VA → **UAF**。这是内核态，可导致任意内存破坏或蓝屏。

## 修法（未实施，待评估）

**方案 A（npt-proof 建议）**：把静默采样挪到 claim 之后——claim 成功后再采样一次 `min_active`，若不再静默则**回滚 claim**（`ctl` 退回 `RETIRING`）或跳过本槽。

**方案 B**：claim 前对目标槽做二次 `min_active` 快照，与第一次取「较大者」；claim 后再核一次。

**方案 C（更彻底）**：让 `merge` 在改 PDT 前登记「读者可能持有该 PT」的标记，reclaim 见到标记即 defer，直到读者全部退出。

captain 倾向 **A**：改动最小、只动 `npt_retire_reclaim` 一个函数、可被离线模型直接验证（模型的 `reclaim.revalidate` 步就是为它预留的）。

## 为什么模型会锁死源码形状

npt-proof 的 `check_reclaim_shape()` 已把当前源码形状写成断言（`reader_slots[` 在函数体内仅 1 次、sample@1471 < claim@1501）。**谁补上复检，模型自检会失败并强制更新该断言** —— 这意味着 proof 不会静默过期：修复后必须同步更新模型，否则门禁红。

## 状态

- **High，需修复**；不在 U-02 的「证明/台账/门禁」范围内，属独立小 patch。
- 修复后必须：整套 `run_source_checks` 重跑 + `source_citation_check` + 构建 + 产物哈希核对 + 实机卸载读数（reserve pages left=0x200 不变）。
- 修复任务已派发（见 U-02 团队新增切片 U02-e）。