# M4 ARCH-01c 设计规格：读者代际回收、merge 延迟释放与 reserve handle 归还

- 日期：2026-12-20（本地）
- 角色：fi-designer（设计与离线模型；**只读源码，未改驱动**）
- 证据类别：静态源码核对 + 离线模型（Python 3.12.10）；无实现/构建/实机证据
- 输出：本报告；`plans/architecture-improvement/m4/retire_model.py`；`m4/retire_model_output.txt`
- 依据：`plans/architecture-improvement/README.md` M4 节、`m2/ARCH-01-npt-ownership.md §4-§7`、`m2/registry_epoch_model.py`（[new] 候选）、`m4/registry_model.py`（`[01c-residual]`）、`m4/reserve_model.py`、`reports/M4-ARCH-01b-registry-{design,impl,review}.md`、`M4-ARCH-01b-records-t19.md`、当前 `YuanGuardHV/hv/arch/npt_core.c`（1549 行：registry ctl `:609-865`、`npt_get_pt :804-839`、split publish `:959-1011`、merge `:1088-1222`、leaf APIs `:1314-1456`、cleanup `:1458-1513`）、`hv/common/npt.h`。

## 1. 范围与结论摘要

ARCH-01c 在 ARCH-01a（reserve 代际空栈）与 ARCH-01b（registry 原子槽 + PDE 值 CAS 写者串行）之上，解决 t19 记录的四项残留：

| 01b 残留 | 01c 设计关闭方式 |
|---|---|
| reader 已取得 PT VA 后，merge 直接 `MmFreeContiguousMemory` → UAF | 读者代际：无阻塞固定 reader 槽登记 epoch；merge 仅把槽转 `RETIRING` 保留 va/handle，不 free；PASSIVE reclaim 仅在无活跃读者 `epoch <= retire_epoch` 且 access==GATE 时回收 |
| leaf-writer（map/perm/write_entry）修改叶表与 merge 512 叶校验/CAS 竞争导致误合并/丢改 | 每 registry 槽 `access`：merge 独占 `GATE`（仅 count==0 时 CAS）后才校验/CAS；叶写者仅在无 GATE 时 CAS count++ 并持 count 校验后写；互斥、无等待，失败 fail-closed |
| merge/cleanup 不归还捕获的 reserve handle、容量随 merge 缩水一槽；`RETIRING` 过渡槽未延迟清理 | registry 槽本身作为 retirement record（`RETIRING` 保留 pa/va/res/retire_epoch）；PASSIVE `npt_retire_reclaim` 安全后 `npt_reserve_give_back` 代际归还（OK 回栈/RETIRED 交 reserve/PASSIVE reclaim）或对 alloc-origin 直接 `MmFreeContiguousMemory`；槽复位 EMPTY；容量恢复；拒绝句柄 fail-closed 隔离 |
| cleanup 仍直接 free PT/不清 handle | cleanup（停机/quiescent）统一 drain 所有 LEASED/RETIRING 槽：reserve 走 give_back、alloc 直接 free、清槽；reserve release 跳过 TAKEN 仍安全 |

**设计约束**：
- 岛内（GIF=0/VMEXIT）路径 `npt_get_pt`/reader enter/exit、leaf-writer gate acquire/release、`npt_map_page`/`set_page_perm`/`write_entry` 只做固定扫描 + 64 位 `Interlocked*` CAS/Exchange/load/store；**无分配、无释放、无阻塞锁、无 `KeWait*`/睡眠**；reader 槽满/写者门忙/过期一律 fail-closed 返回错误并计数，不等待。
- 释放只在 PASSIVE：`MmFreeContiguousMemory` 只在 reclaim/cleanup/既有 topup/release/2mb split 回滚；`npt_reserve_give_back` 只做原子状态机，不 free，可在 PASSIVE reclaim 调用。
- 接口签名不变：`npt_split_4k_safe`、`npt_split_2mb_to_4kb`、`npt_merge_4kb_to_2mb`、`npt_map_page`、`npt_set_page_perm*`、`npt_translate`、`npt_read_entry`、`npt_write_entry`、`npt_get_entry`、`npt_cleanup`、`npt_pt_reg_stats` 保持不变；新增 `npt_retire_reclaim(npt_mgr_t*)`。原拒绝码保持；并发忙/槽满新增 fail-closed 返回明确映射（§7）。
- 明确不在 01c 范围：弱内存/编译器证明、真实 TLB shootdown/跨核 TLB 失效/硬件 A/D 位并发、非 reader/writer API 的原始 PT/PDE 写者、perf/telemetry（§9）。

## 2. 读者代际/活跃读者协议

### 2.1 数据结构（`npt_mgr_t` 扩展，`npt_core.c` private + `npt.h`）

```c
#define YGHV_NPT_READER_SLOTS   256u          /* 固定 reader 登记槽（全局，无 per-CPU 迁移问题） */
#define YGHV_NPT_EPOCH_MAX      ((1ULL<<63)-1)
#define YGHV_NPT_ACCESS_GATE    (1ULL<<63)    /* slot.access bit63：merge 独占门 */
#define YGHV_NPT_ACCESS_COUNT   (YGHV_NPT_ACCESS_GATE - 1ULL) /* 低63位：活跃叶写者数 */
#define YGHV_NPT_PT_WRITER_MAX  (1ULL<<20)    /* 实际并发写者上限阈值；到顶 fail-closed */
#define YGHV_NPT_WRITE_RETRIES  4u            /* 写者/merge 有界 CAS 重试上限（无自旋等待） */

typedef struct _YGHV_NPT_PT_REG {
    volatile LONG64 ctl;              /* 01b: seq61<<3|state3；01c 增状态 RECLAIMING=5/BROKEN=6 */
    volatile ULONG64 pa;
    npt_entry_t * volatile va;
    volatile LONG res_valid;
    YGHV_NPT_RES_HANDLE res;          /* merge/reclaim 期间保留；EMPTY 时清 */
    volatile ULONG64 retire_epoch;    /* merge 退休时的旧 epoch；仅 RETIRING/BROKEN 有效 */
    volatile LONG64 access;           /* bit63 GATE；低63位活跃叶写者 count；其余状态必须0 */
} npt_pt_reg_t;

typedef struct _YGHV_NPT_READER_COOKIE {
    uint32_t slot;                    /* 0..YGHV_NPT_READER_SLOTS-1；调用方栈上 cookie */
    uint64_t epoch;
} YGHV_NPT_READER_COOKIE;

typedef struct {
    volatile LONG64 reader_epoch;     /* 0 起单调递增；merge 每退休一个 PT 原子+1 */
    volatile LONG64 reader_slots[YGHV_NPT_READER_SLOTS]; /* 0=free；否则 active epoch+1 */
    /* ... 既有 pml4/pdpt/pd/pt_reg/pt_reg_count ... */
} npt_mgr_t;
```
- `reader_slots` 是单 64 位原子字：`0` = 空闲，`e+1` = 活跃读者且其进入时的全局 epoch 为 `e`。CAS `0 → e+1` 一次性完成登记+epoch 发布，无两字段撕裂。
- 容量 `256`/manager 是固定有界槽（非每 CPU，无 CPU 迁移/IRQL 改动风险）；读者进入不阻塞，扫描 256 槽 CAS 一次；槽满 `g_npt_reader_full++` fail-closed。内存增量：每 manager reader 256×8=2KB + 每 registry 槽 `retire_epoch(8)+access(8)` 约 4KB，共约 6KB/manager（`g_npt`/`g_npt_alt` 约 +12KB，可接受）。
- `npt_init`/`cleanup` 的 `RtlZeroMemory` 自动把 epoch=0、slots=0、access=0、retire_epoch=0；无额外 init 逻辑。

### 2.2 进入/离开原语（岛内安全、无等待）

```c
static int npt_reader_enter_epoch(npt_mgr_t *m, uint64_t e_snap, YGHV_NPT_READER_COOKIE *out) {
    uint32_t i;
    if (!m || !out || e_snap >= YGHV_NPT_EPOCH_MAX) { InterlockedIncrement64(&g_npt_reader_epoch_bad); return 0; }
    for (i = 0; i < YGHV_NPT_READER_SLOTS; i++) {
        LONG64 c = InterlockedCompareExchange64(&m->reader_slots[i], 0, 0);
        if (c != 0) continue;
        if (InterlockedCompareExchange64(&m->reader_slots[i], (LONG64)(e_snap + 1), 0) == 0) {
            out->slot = i; out->epoch = e_snap;
            InterlockedIncrement64(&g_npt_reader_active);
            return 1;
        }
    }
    InterlockedIncrement64(&g_npt_reader_full);
    return 0; /* fail-closed：调用方拒绝操作，不等待/不分配 */
}

static void npt_reader_exit(npt_mgr_t *m, const YGHV_NPT_READER_COOKIE *ck) {
    /* 无论线程迁移到哪个 CPU，都清 cookie 记录的原槽 */
    InterlockedExchange64(&m->reader_slots[ck->slot], 0);
    InterlockedDecrement64(&g_npt_reader_active);
}
```
**正确性要点（读者 vs merge 的竞态握手）**：
1. 读者流程：`e_snap = atomic_read(m->reader_epoch)` → CAS 登记 `slot=e_snap+1` → 才调用 `npt_get_pt`/读取 PDE+registry 取得 VA → 使用 → `reader_exit`。**登记必须在取得 VA 之前完成**。
2. merge 流程：先完成 PDE 值 CAS `small→large`（【PDE 已对读者不可见 small】，此后任何新 `get_pt` 都不会返回旧 PT VA）→ `InterlockedIncrement64(&m->reader_epoch)` 得到新 epoch，`retire_epoch = new-1`（旧 epoch）→ 写槽 `retire_epoch` → ctl `READY/LEASED→RETIRING`。
3. 安全性证明分三类：
   - 读者在 merge 递增 epoch 之前已登记：其 `slot.epoch <= retire_epoch`；reclaim 扫描看到活跃槽，不会回收，直到读者 exit。
   - 读者在 merge 递增 epoch 之后登记：其 epoch ≥ new > retire_epoch，不阻塞回收；但 PDE 已 large 且旧 registry 槽将变 RETIRING，无法获得旧 VA；最多读取新 split 的新 PT。
   - 读者在递增前读了旧 epoch `e` 但尚未 CAS 登记（被抢占）：merge 递增/退休/甚至 reclaim 先完成；该读者恢复登记 `slot=e+1` 后，由于 PDE 已 large/旧槽已不在 READY/LEASED，它不会取得旧 VA（最多读取新 PT）；若其在旧槽仍存活期间登记，则按第一类阻塞回收，保守安全。
   - 因此 **reclaim 安全条件：所有活跃 reader 槽中不存在 `slot_epoch <= retire_epoch`**；等价于 `min_active_epoch > retire_epoch`（无活跃读者时视为 +∞）。
4. 读者槽满/旧 epoch 到达上限：不发行，调用者 fail-closed 返回（纯读 API 返回 0/NULL，并按既有 miss/NOT_FOUND 语义或新计数处理）；绝不阻塞/分配。
5. `reader_epoch` 63 位不回绕：`>= EPOCH_MAX` 后拒绝新读者 epoch、不再发布新 retire epoch（fail-closed；实际不可达 2^63 次 merge）。17 位 seq 边界问题按 t17-F2 建议一并在实现时加固。

## 3. 哪些调用者必须进入读者代际

**规则**：凡是 `npt_get_pt` 返回 PT VA 并可能在返回后继续使用该 VA/PT 的函数，必须持有 `YGHV_NPT_READER_COOKIE` 覆盖整个“取 VA→使用→离开”区间；只使用返回值数值（不保留 VA）的纯读也进入以便返回时的页存活；merge 通过 access GATE 独占校验，无需 reader cookie。

| 函数（当前位置） | 角色 | 01c 进入/离开覆盖 |
|---|---|---|
| `npt_get_pt`（`:804-839`） | 内部 lookup | 提供 `npt_get_pt_ref(m,p4,p2,p1,&ref)` 返回 `{va, slot_i, pa, pde_snap}`；自身不登记 reader（由调用者持有）；`npt_get_pt` 仅保留只返回 va 的兼容 wrapper（见 §4 调用者改造） |
| `npt_map_page`（`:1314-1328`） | 叶写者（split+写 leaf） | `npt_reader_enter` 覆盖 split→`get_pt_ref`→`writer_count++`→验证→原子写 leaf→`writer_count--`→`reader_exit`；split vs merge 的 RACE 重试有界（≤4） |
| `npt_set_page_perm`（`:1330-1352`） | 叶写者/PDE flags 写者 | PDE large 分支：64 位 PDE 值 CAS 更新 flags（有界重试，遇 small 转 small 分支）避免覆盖 split；small 分支：reader + writer count + 验证 + 原子 leaf CAS/RMW + exit |
| `npt_write_entry`（`:1388-1400`） | 叶写者 | reader + `get_pt_ref` + writer count + 验证 + `InterlockedExchange64` leaf + exit |
| `npt_set_page_perm_range`（`:1354-1367`） | 循环调用 split+set_perm | 每一页操作内部自带 reader/gate；不额外跨全 range 持有（保持既有非原子 range 语义） |
| `npt_translate`（`:1369-1384`） | 纯读者 | reader_enter→get_pt/leaf 读→reader_exit；页在返回前受 epoch 保护（返回 uint64 数值后不再有指针） |
| `npt_read_entry`（`:1402-1413`） | 纯读者 | 同上 |
| `npt_get_entry`（`:1528+`） | 纯读者（merge 校验也使用） | 同上；merge 自身在 access GATE 下做 512 叶校验时直接持有 `pt` 引用，也可继续调 `npt_get_entry`（其内部 reader 登记/退出嵌套不冲突） |
| `npt_exclude_pa/range/self`（`:1415-1456`） | 通过 split/set_perm 或直接 `npt_get_pt` | `exclude_self` 的 `npt_get_pt` 调用处进入 reader 包围；其余经 `split_2mb`/`set_page_perm` 已覆盖；无绕过 gate 的 leaf 写 |
| `npt_merge_4kb_to_2mb`（`:1088-1222`） | 写者/退休者 | 不登记 reader；持 registry 槽 `access GATE` 独占校验 512 叶（见 §4）；PDE CAS 成功后 epoch++/槽 RETIRING；不 free |
| `npt_split_2mb_to_4kb` / `npt_split_4k_safe` / `npt_split_publish` | PDE split 写者 | 01b 已用 PDE 值 CAS 串行；不操作旧 PT leaf；不 free；不登记 reader；`map_page` 在 split 前已登记 reader 以覆盖 split 后的 PT |
| `npt_cleanup`（`:1458-1513`） | 停机/quiescent teardown | 不需要 reader 槽（核心停/无并发读者）；统一 drain LEASED/RETIRING（§5/§6） |

**外部/保护路径**：`protect.c`、`yghv_guard.c`、`yghv_pt.c` 等凡通过上述公开 NPT API 访问叶表/翻译的路径已自动覆盖；任何直接读 `pd[p1]`/PT leaf 的外部代码不走 `npt_get_pt`（本核内 static），01c 不覆盖/需单独审计（列 §9）。`npt_split_refusal_count`/`npt_pt_reg_stats` 等只读计数不需 reader。

## 4. Leaf-writer vs merge 互斥协议（`access` 共享计数 + 独占 GATE）

### 4.1 为什么 reader epoch 不够
仅 epoch 只保证“读者退出前页不释放”，不能阻止 merge 在 leaf-writer 写完前/后折叠 PDE：merge 先校验 512 叶全 identity（`refFlags/PA` 一致），随后 leaf-writer 把某叶改成 remap/清 present/改权限，merge 的 `small→large` CAS 仍可能成功并丢弃该修改（当前 `npt_core.c:1132-1173` 校验后到 `:1191` CAS 之间无排他；旧协议模型 `old_leaf_writer_vs_merge_lost_write` 复现 10 个违规终态）。因此增加槽级互斥门。

### 4.2 `access` 协议（每次访问槽对象，无锁/无等待）

```c
/* 叶写者 acquire（已 reader_enter 且 get_pt_ref 得到 slot/va/pde_snap） */
static int npt_pt_writer_acquire(npt_mgr_t *m, const npt_pt_ref_t *r) {
    uint32_t tries;
    for (tries = 0; tries < YGHV_NPT_WRITE_RETRIES; tries++) {
        LONG64 a = InterlockedCompareExchange64(&m->pt_reg[r->slot].access, 0, 0);
        if (a & YGHV_NPT_ACCESS_GATE) { InterlockedIncrement64(&g_npt_pt_writer_busy); return 0; }
        if ((uint64_t)(a & YGHV_NPT_ACCESS_COUNT) >= YGHV_NPT_PT_WRITER_MAX) {
            InterlockedIncrement64(&g_npt_pt_writer_full); return 0;
        }
        if (InterlockedCompareExchange64(&m->pt_reg[r->slot].access, a + 1, a) == a) {
            /* 抢到 count++ 后复核槽/代数/PDE，防止 stale 槽被复用 */
            LONG64 c = InterlockedCompareExchange64(&m->pt_reg[r->slot].ctl, 0, 0);
            if ((yghv_reg_state((uint64_t)c) != YGHV_NPT_REG_READY &&
                 yghv_reg_state((uint64_t)c) != YGHV_NPT_REG_LEASED) ||
                m->pt_reg[r->slot].pa != r->pa ||
                READ64(&r->pd->all) != r->pde_snap) { /* PDE 必须仍是同一 small 值 */
                InterlockedAdd64(&m->pt_reg[r->slot].access, -1);
                InterlockedIncrement64(&g_npt_pt_writer_stale);
                return 0;
            }
            return 1;
        }
    }
    InterlockedIncrement64(&g_npt_pt_writer_busy);
    return 0;
}

static void npt_pt_writer_release(npt_mgr_t *m, const npt_pt_ref_t *r) {
    InterlockedAdd64(&m->pt_reg[r->slot].access, -1); /* 此时 GATE 必为 0 */
}
```
- 门与写者互斥原子性：写者 CAS `count++` 要求 bit63=0；merge CAS `access 0→GATE` 要求 count==0 且 bit63=0。两者对同一 `access` 字线性化，只能一方先得。
- 写者保留 count>0 期间，merge 的 GATE CAS 失败（返回忙/不修改），不会校验/折叠/退休；若 merge 已持 GATE，新写者立即失败不写。**不存在校验后被写/丢改的窗口**。
- 多个叶写者允许并发（shared count）；叶写入改为单 64 位原子：`map_page`/`write_entry` 用 `InterlockedExchange64(&pt[p0].all,v)`；`set_page_perm` small 用 CAS 循环 `(old & ~mask)|set` 更新（保持其他位，避免位操作 RMW 丢改）；大页 PDE flag 用 64 位 PDE 值 CAS 循环（与 split/merge 的 PDE CAS 一致），若 PDE 已变 small 则转入小页路径，有界失败返回。
- stale 防护：写者 count++ 后必须复核槽 ctl 仍 READY/LEASED、slot.pa 一致、PDE 仍等于 lookup 时的 small 快照（`pde_snap`）；失败先减 count 再退出，不写任何叶。槽复用/ABA 由 ctl seq 与 PDE 快照双重拒绝。
- `YGHV_NPT_WRITE_RETRIES=4` 仅限制 CAS 重试次数，不 sleep、不自旋等待、不调用等待/分配；耗尽计数 fail-closed。

### 4.3 Merge 侧 GATE 获取/持有/释放

```c
static int npt_merge_gate_acquire(npt_mgr_t *m, uint32_t slot, uint64_t pt_pa,
                                 uint64_t pde0, npt_entry_t **out_va) {
    LONG64 a = InterlockedCompareExchange64(&m->pt_reg[slot].access, 0, 0);
    if (a != 0) { /* 有活跃叶写者或另一 merge 持有 GATE */
        InterlockedIncrement64(&g_npt_pt_writer_busy);
        /* 若 PDE 已 large 则是另一 merge 已赢 -> ALREADY/SUCCESS；否则 BUSY/RETRY */
        return (READ64(&pd[p1].all) & NPT_LARGE_BIT) ? 2 : 0;
    }
    if (InterlockedCompareExchange64(&m->pt_reg[slot].access,
                                     (LONG64)YGHV_NPT_ACCESS_GATE, 0) != 0) return 0;
    /* 持 GATE 后复核槽仍 LEASED/READY、pa/va/PDE 匹配；失败释放 GATE->0 */
    ... 复核失败: InterlockedExchange64(&access, 0); return 0; ...
    *out_va = m->pt_reg[slot].va;
    return 1;
}
```
Merge 顺序（替换 01b `npt_merge_4kb_to_2mb` 尾部直接 free）：
1. 读 PDE small `pde0`；`npt_reg_find_stable` 捕获 `slot_i/pt_pa/va`（01b 稳定槽快照）。
2. `npt_merge_gate_acquire`：仅 `access==0` 才 CAS→`GATE`；忙则 fail-closed（若 PDE 已 large 返回成功/ALREADY，否则 `STATUS_RETRY` + 计数；**不等待**）。持 GATE 后复核槽/PDE 未变。
3. 持 GATE 校验 512 叶（直接读 `va` 指向的 PT；此时无任何叶写者可运行；纯读者只读不影响）：所有 present、非 large、PA 连续 2MB identity、flags 一致、收集 accA/accD；失败先释放 `GATE→0`，返回既有 `STATUS_INVALID_PARAMETER/NOT_FOUND`。
4. 计算 desired_large；PDE CAS `small(pde0)→large(desired)`。CAS 失败：释放 GATE→0，重读 PDE：已 large→返回成功；small 变化→既有有界重试；否则 NOT_FOUND/RETRY。
5. CAS 成功：`InterlockedIncrement64(&m->reader_epoch)`；`retire_epoch = new_epoch - 1`（旧值）；写 `slot.retire_epoch=retire_epoch`；**CAS 槽 ctl READY/LEASED→RETIRING（保留 pa/va/res_valid/res，不清字段，不 free，不 give_back）**；`access` 保留 `GATE`（标记该退休槽无叶写者且由退休记录持有）。
6. 返回 `STATUS_SUCCESS`。后续只由 PASSIVE `npt_retire_reclaim` 回收（§5）。

**两 merge 同 PDE**：仅一方在 PDE CAS 前成功 GAIN GATE；另一方 gate CAS 失败：若 PDE 已 large 返回成功/ALREADY，否则 BUSY/RETRY；PDE CAS 后只有赢家退休槽；绝无双退休/双 free。**merge 后新 split**：旧槽 RETIRING 不可用；新 split 取新 EMPTY 槽建新 PT；reclaim 旧槽时按旧槽 `slot_i/retire_epoch` 精确回收，不误伤新 PT。**split commit 竞争**：split PDE CAS 成功后 commit READY→LEASED 若遇 merge 已把槽转 RETIRING 则失败→`SP_RACE_MERGED`/SUCCESS 不回滚；新合并的 retire 记录保留 res handle 负责归还（§5）。

## 5. Merge 延迟回收与 reserve handle 归还（registry 槽即 retirement record）

### 5.1 槽状态扩展与退休记录

- ctl 低 3 位状态增加 `YGHV_NPT_REG_RECLAIMING = 5`、`YGHV_NPT_REG_BROKEN = 6`（原 0..4 不变；7 保留）。合法迁移：
  `EMPTY → RESERVED → READY → LEASED → RETIRING → RECLAIMING → EMPTY`；`RECLAIMING → BROKEN`（give_back REJECTED 隔离）；失败回滚路径保持 01b。
- **退休记录字段**（`RETIRING` 槽原地保留，无需另建队列）：`pa`（PT 物理地址）、`va`（PT 虚拟地址，最终释放/回收用）、`res_valid`（1=reserve 来源；0=PASSIVE `npt_alloc_table` 来源）、`res`（ARCH-01a `{page,idx,gen,pa}` 拷贝）、`retire_epoch`（merge 递增前的旧全局 epoch）。`access` 在退休后直到 reclaim 完成始终保持 `GATE`（禁止任何叶写者重新进入；stale 写者回调校验 ctl 失败也不会触碰页）。
- 槽在 `RETIRING/RECLAIMING/BROKEN` 期间**不可被 `npt_reg_claim` 认领**、对 `npt_get_pt`/`npt_reg_find_stable` 不可见（只接受 READY/LEASED）；因此 registry 容量边界自动包含待回收 PT：满时新 split 走既有 `g_npt_pt_reg_full` 拒绝，**不会溢出、不会覆盖、不会丢记录**。
- 槽数 `NPT_PT_REG_CAP=256` 即最大待回收/活跃 PT 总数；`pt_reg_count` 仍为高水位 stat，不因 reclaim 降低（至 init/cleanup 清零），与 01b 记录一致。

### 5.2 PASSIVE `npt_retire_reclaim(npt_mgr_t *m)` 精确流程

```c
/* 前置：仅 PASSIVE_LEVEL 调用（停机/IOCTL/topup 旁路/merge 外部入口）；岛内/VMEXIT 不调用。
 * 无锁、无等待：单次扫描固定 256 reader 槽 + 256 registry 槽。 */
int npt_retire_reclaim(npt_mgr_t *m) {
    uint64_t min_active = ULLONG_MAX; uint32_t i; int reclaimed = 0;
    if (!m || !m->pml4_va) return 0;
    for (i = 0; i < YGHV_NPT_READER_SLOTS; i++) {
        LONG64 rs = InterlockedCompareExchange64(&m->reader_slots[i], 0, 0);
        if (rs == 0) continue;
        { uint64_t e = (uint64_t)rs - 1; if (e < min_active) min_active = e; }
    }
    for (i = 0; i < NPT_PT_REG_CAP; i++) {
        npt_pt_reg_t *s = &m->pt_reg[i];
        LONG64 c = InterlockedCompareExchange64(&s->ctl, 0, 0);
        uint64_t seq;
        LONG64 ret;
        npt_entry_t *va; YGHV_NPT_RES_HANDLE h; int rv;
        if (yghv_reg_state((uint64_t)c) != YGHV_NPT_REG_RETIRING) continue;
        /* 1) 只有持 GATE 且无活跃旧读者的退休槽才可回收 */
        if ((uint64_t)InterlockedCompareExchange64(&s->access, 0, 0) != YGHV_NPT_ACCESS_GATE) {
            InterlockedIncrement64(&g_npt_retire_busy); continue;
        }
        if (min_active <= (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&s->retire_epoch, 0, 0)) {
            InterlockedIncrement64(&g_npt_retire_deferred); continue;
        }
        seq = yghv_reg_seq((uint64_t)c);
        if (seq >= YGHV_NPT_REG_SEQ_MAX) { InterlockedIncrement64(&g_npt_reg_seq_bad); continue; }
        /* 2) 独占认领回收（CAS RETIRING->RECLAIMING；多 PASSIVE 调用仅一胜者） */
        ret = InterlockedCompareExchange64(&s->ctl,
                (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RECLAIMING), c);
        if (ret != c) continue;
        va = s->va;
        if (s->res_valid) {
            h = s->res;
            /* 3a) reserve-origin：ARCH-01a 代际归还；绝不在此直接 MmFree */
            rv = (int)npt_reserve_give_back(&h);   /* 内部只 CAS，PASSIVE 安全 */
            if (rv == YGHV_NPT_GB_REJECTED) {
                /* fail-closed 隔离：不清字段、不释放、不复用，保留 BROKEN 诊断 */
                InterlockedExchange64(&s->ctl, (LONG64)yghv_reg_ctl(seq + 2, YGHV_NPT_REG_BROKEN));
                InterlockedIncrement64(&g_npt_retire_giveback_bad);
                continue;
            }
            /* OK：页回 reserve FREE 栈（gen 已增）；RETIRED：页交 reserve retired_pending，
             * 由 PASSIVE npt_reserve_reclaim_retired 最终释放。两者都归 reserve 管理，
             * 本处不再 free；清零槽前确保 res 拷贝已交出。 */
            InterlockedIncrement64(&g_npt_retire_giveback);
            if (rv == YGHV_NPT_GB_RETIRED) InterlockedIncrement64(&g_npt_retire_to_reserve_retired);
        } else {
            /* 3b) PASSIVE-alloc origin（split_2mb_to_4kb）：epoch 安全后直接释放一次 */
            if (va) MmFreeContiguousMemory(va);
            InterlockedIncrement64(&g_npt_retire_alloc_freed);
        }
        /* 4) 清字段/复位 access，槽回 EMPTY 供后续认领（释放/归还按序先于 EMPTY） */
        s->pa = 0; s->va = NULL; s->res_valid = 0; s->res.page = NULL;
        s->res.idx = 0; s->res.gen = 0; s->res.pa = 0;
        s->retire_epoch = 0; s->access = 0;
        InterlockedExchange64(&s->ctl, (LONG64)yghv_reg_ctl(seq + 2, YGHV_NPT_REG_EMPTY));
        InterlockedIncrement64(&g_npt_retire_reclaimed);
        InterlockedDecrement64(&g_npt_retire_pending);
        reclaimed++;
    }
    return reclaimed;
}
```
- **安全性**：`min_active > retire_epoch` 保证没有任何活跃读者可能持有本槽旧 PT；GATE 保证无叶写者活跃/新进（`access` 必须恰为 GATE；如果仍为 0 或其它值说明不变量异常，跳过计数）。回收顺序 `私有字段读取→give_back/free→清字段→access=0→ctl=EMPTY`；因此槽被复用前字段已清，stale reader/writer 的 ctl 快照不会匹配新槽。
- **reserve 容量恢复**：`GB_OK` 把 PT 页退回 reserve 栈并把原 slot 清空，后续 split 可再次 take；每次 merge 不再永久缩水一槽。`GB_RETIRED` 仅出现在归还句柄的 owner/代际异常（如 tag 耗尽），页由 reserve PASSIVE reclaim 清理，不丢 double free；正常 merge/cleanup 路径不会产生。`GB_REJECTED` 表示 registry 保存的 handle 已非当前 TAKEN（不应发生）→ `BROKEN` 隔离：保留字段、GATE、页不释放不复用，`g_npt_retire_giveback_bad++`；驱动 unload 报告残留，绝不 double free/UAF。
- **alloc-origin**：`res_valid=0`（来自 `npt_split_2mb_to_4kb` 的 `npt_alloc_table` PASSIVE 页）经 `MmFreeContiguousMemory(va)` 仅释放一次；无 handle 归还。
- **并发 reclaim**：多 PASSIVE 调用对同一槽 ctl CAS `RETIRING→RECLAIMING` 只有一人赢；输家重新扫描/跳过；赢家独占 giveback/free 与清槽。全程无锁等待/睡眠、256 槽有界。
- **min_active 快照与并发读者**：回收开始时计算一次 min_active；之后新进入读者读取的 epoch 必 ≥ 当前 `reader_epoch`，而任何已退休槽 `retire_epoch < reader_epoch`（merge 先 increment），故新读者 epoch > retire_epoch，不会持有旧 PT VA；即便其读到旧 epoch 后被抢占至退休后才发布 reader 槽，PDE 已 large/旧槽 RETIRING，之后也不会取得旧 VA。已活跃旧读者已在 min_active 中，阻止回收直到全部 exit。因此单次快照足以判定，不需要等待 grace period 循环。

### 5.3 回收调用点（PASSIVE-only，需实施时接线）

| 位置（当前行号） | 改造 |
|---|---|
| `hv/common/npt.h` | 增加 `int npt_retire_reclaim(npt_mgr_t *m);`（公开，PASSIVE precondition 注释）；`npt_pt_reg_t` 字段扩展（§2/§5.1）；不提 IRQL gate |
| `hv/arch/npt_core.c` `npt_merge_4kb_to_2mb`（`:1088-1222`） | 改为 §4.3/§5.2：access GATE→校验→PDE CAS→epoch++→槽 RETIRING；**删除 `:1215` 的直接 `MmFreeContiguousMemory(old_va)` 与 01b invalidate→free 逻辑**；不调用 give_back |
| `hv/arch/npt_core.c` `npt_cleanup`（`:1458-1513`） | §6：PD walk + 槽统一 drain；对 res_valid 走 give_back，不直接 free reserve 页；末尾清 reader/epoch/access |
| `hv/control/control_device.c:5406`（PASSIVE IOCTL 入口，`npt_reserve_topup()` 后） | `npt_retire_reclaim(&g_npt);`（g_npt 已 extern；每个普通 IOCTL PASSIVE 入口做一次有界 256 槽扫描，成本可接受/可另用 pending 计数 quick skip） |
| `hv/features/yghv_pt.c` merge IOCTL（`:1374` APC 检查后、`:1382` 调用 merge 前后） | `npt_retire_reclaim(&g_npt);`；merge 成功返回后下次/同次入口回收；不要从失败/忙忙路径误调用 |
| `hv/protect.c`（`g_npt_alt` static；alt 的 PASSIVE fake/映射入口如 `:1044-1046`、`:1291-1292`、`:1393-1394` 及其批量操作末） | 新增 `void yghv_protect_retire_reclaim(void)` 包装，内部 `if (g_npt_alt_ready) npt_retire_reclaim(&g_npt_alt);`；由 control PASSIVE 入口或 protect 对应 PASSIVE 操作调用（`control_device.c` 可调该包装） |
| `hv/arch/npt_core.c` `npt_reserve_topup`/`npt_reserve_release`（`:454`/`:542`） | **不改签名**：topup 无 m 不能安全 reclaim 多 mgr；改为上述 PASSIVE 入口旁路调用。release 保持幂等（对 FREE/RETIRED free，跳过 TAKEN；01c cleanup 已把 reserve handle 归还，TAKEN 应仅剩 broken/quarantine） |
| 岛内/VMEXIT 路径（`npt_split_4k_safe`、`npt_get_pt`、leaf writers、`npt_map_page`、`npt_set_page_perm*`、`npt_write_entry`、translate 等） | **绝不调用 `npt_retire_reclaim` / `npt_cleanup` / `MmFree*` / `MmGetPhysicalAddress`**；只 reader enter/exit + access CAS + 内存读写（实现后由 static gate/调用图复核） |

- 回收调用要求 PASSIVE；`yghv_pt.c:1374` 已先检查 APC disabled/拒绝非 PASSIVE 并返回 `o[4]=7`，所以 merge 外部入口已有 PASSIVE 检查。control_device 入口为 PASSIVE（:5400 注释），可作为 g_npt 周期回收点。alt 只在 protect PASSIVE 路径使用，由 protect 包装确保。
- 性能备注：256 reader + 256 registry 固定扫描在每次 PASSIVE IOCTL 入口约 O(512) 读，若 IOCTL 高频可先读一个 `volatile LONG retire_pending` 快路径（0 即跳过），或仅在 merge/topup 低频路径调用；不改变正确性。

## 6. `npt_cleanup`（停机/失败回滚末段）明细

1. 前置：M3 停核心线程/reap/屏障后 world-stopped（现有调用顺序 `main.c:5095-5099` 正常卸载与 `:5496-5501` 失败回滚均 `npt_cleanup` 后 `npt_reserve_release`）；无并发读者/写者。
2. 保留 PDPT/PD 走查，释放非叶页（pml4/pdpt/pd）；对每个 small PDE 的 PT：通过 `pt_pa` 查 registry 槽（固定 256 稳定读；world stopped 无并发变化），调用 quiescent 回收原语（等价 `RECLAIM → (res_valid ? give_back : MmFree) → clear EMPTY`），不再像 01b 直接清 `pa/va` 后 `MmFreeContiguousMemory`。若该 PT 对应槽已是 `RETIRING`（合并后未 reclaim）由后续槽 drain 处理；不能重复 free（PDE walk 只碰仍 small 引用且槽非 EMPTY 的 PT）。
3. PD walk 完成后，扫描所有 registry 槽：`RETIRING` → 直接走安全回收（无活跃读者，force min_active=+∞；仍验证 access==GATE）；`LEASED/READY`（异常残留）→ 走同样回收，防泄漏；`RECLAIMING`（不可能在停机时并发）→ 计数异常后按 quiescent 兜底；`BROKEN`（give_back 曾 REJECTED）→ 不 free/不复用，计 `g_npt_retire_quarantine_left++` 供日志。
4. 对 `res_valid` 页：`npt_reserve_give_back(&h)` 返回 OK→页为 reserve FREE（由随后 `npt_reserve_release` 统一 `MmFreeContiguousMemory`）；RETIRED→reserve retired_pending（reclaim_retired/release 处理）；REJECTED→BROKEN 不释放。**禁止 cleanup 再直接 free 已被 give_back 的 reserve 页（否则 double free）**；alloc-origin 才 `MmFreeContiguousMemory(va)`。
5. 清空 reader_slots/`reader_epoch`/各槽 ctl/access/retire_epoch 后，末尾保留 `RtlZeroMemory(m,sizeof(*m))`；`npt_cleanup` 自身释放 PD/PDPT；`npt_reserve_release` 仍幂等并跳过 TAKEN（正常应无普通 TAKEN；broken/quarantine 留待报告，不 double-free）。
6. 失败回滚（M3 FI）：`npt_reserve_release` 顺序不变；若 cleanup 中途失败？现有 cleanup 返回 STATUS_SUCCESS 无条件；保持 void 流程并在异常计数器记录，不新增阻塞/等待。

## 7. 可观测性/接口/拒绝码/计数

- **接口签名不变**：`npt_split_4k_safe`/`npt_split_2mb_to_4kb`/`npt_merge_4kb_to_2mb`/`npt_map_page`/`npt_set_page_perm`/`npt_set_page_perm_range`/`npt_translate`/`npt_read_entry`/`npt_write_entry`/`npt_get_entry`/`npt_cleanup`/`npt_pt_reg_stats` 返回类型/参数不变；`npt.h` 结构体内部扩展（`npt_pt_reg_t` 增 `retire_epoch/access`，`npt_mgr_t` 增 `reader_epoch/reader_slots`）保持 ABI 对用户态无影响（仅 IOCTL 输出字段现有统计）。新增 `int npt_retire_reclaim(npt_mgr_t*)` 与可选诊断 getter。
- **现有拒绝码/计数保留**：`g_npt_split_refusals`、`g_npt_pt_reg_full`、`g_npt_pt_miss`、`g_npt_pde_retry_refusals`、`npt_pt_reg_stats` 高水位/cap/dropped/miss 语义不变。新增 fail-closed 分支计数：
  `g_npt_reader_active`、`g_npt_reader_full`、`g_npt_reader_epoch_bad`、`g_npt_pt_writer_busy`、`g_npt_pt_writer_full`、`g_npt_pt_writer_stale`、`g_npt_retire_pending`、`g_npt_retire_reclaimed`、`g_npt_retire_deferred`、`g_npt_retire_busy`、`g_npt_retire_giveback`、`g_npt_retire_to_reserve_retired`、`g_npt_retire_giveback_bad`、`g_npt_retire_alloc_freed`、`g_npt_retire_quarantine_left`。
- **新失败路径的返回映射（需 t22 records 明确）**：
  - 读者槽满/epoch 用尽：`npt_get_pt` 返回 NULL 并以 `g_npt_pt_miss` 计（既有 lookup miss 语义）；`npt_translate`/`npt_read_entry` 返回 0；`npt_get_entry` 返回 `STATUS_INSUFFICIENT_RESOURCES`（或既有失败状态）；`npt_map_page`/`npt_set_page_perm`/`npt_write_entry` 返回 `STATUS_INSUFFICIENT_RESOURCES`/`STATUS_RETRY` 之一并计数，不静默成功。
  - 叶写者 gate busy（merge 持 GATE 或另一 merge 正在退休）或写者计数满：**有界重试后 fail-closed** 返回 `STATUS_RETRY`（01b 已接受该并发新失败码，若 records 严格限定集合可映射 `STATUS_INSUFFICIENT_RESOURCES`，保留新计数）；`npt_get_pt` 已取得 stale 槽/PDE 变化→返回 `STATUS_NOT_FOUND`/retry，不写叶。
  - merge gate busy：若 PDE 仍 small 返回 `STATUS_RETRY` + `g_npt_pt_writer_busy`；若另一 merge 已把 PDE 变 large 返回 `STATUS_SUCCESS`（幂等 already merged）；现有 `INVALID_PARAMETER/NOT_FOUND/SUCCESS` 语义保持。
  - `npt_map_page` split 成功但随后 writer gate busy/stale：**不能把失败当成功**；设计允许外层有界重试（≤4 次 split→get→gate→validate→write；每次无等待）后返回错误并 `g_npt_pt_writer_busy++`，避免在 merge 刚折叠后写入悬垂 PT。`npt_set_page_perm`/`write_entry` 若 PDE 已 large/无 PT 则按既有 NOT_FOUND 返回。
- **成功/幂等语义保持**：split 目标已达成（ALREADY）仍成功；merge 已 large 仍幂等成功；`npt_exclude_pa` 等调用链不受范围外改变。

## 8. 离线模型 `m4/retire_model.py` 设计与运行结果

### 8.1 模型结构

- 新协议 `RetireSystem(reg_cap, rd_cap, res_n, reject_giveback)`：
  - 槽 `{state, seq, pa, va, ptid, res_valid, res, retire_epoch, access}`，状态 `EMPTY/READY/LEASED/RETIRING/RECLAIMING/BROKEN`；`GATE=1ULL<<63`，低 63 位 writer count。
  - `ResPool` 代际句柄 `RHandle{page,idx,gen,pa}`：take gen++ TAKEN；give_back 校验 TAKEN/page/gen/pa，FREE/gen++ 返回 OK，不匹配 REJECTED。
  - `PT{status live/retired/freed/rolled_back, free_events, remap, version}`；`Region.pde=('L',base)|('S',ptid)`。
  - `reader`：读旧 epoch → **`rd_epoch` yield（模拟读 epoch 后未发布槽被抢占）** → CAS 登记 `slot=epoch+1`（满返回 READER_FULL）→ `rd_enter`→PDE/registry lookup→`rd_got_va`（可被 merge/reclaim 抢占）→ use 检查 `pt.status==freed`→exit。
  - `leaf_writer(rid, remap)`：同 reader enter → lookup slot → `lw_access` yield 后 CAS writer count（见 GATE/满 BUSY）→ `lw_acquired` → 验证槽/PDE/ptid → `lw_write` → 设 `remap/version++`（OK）→ count--→exit。
  - `merge`：`mg_gate` yield 后 CAS access 0→GATE（失败若 PDE large=ALREADY，否则 BUSY）→ `mg_validated` → 验证槽/PDE/pt 且 `not remap`（否则释放 GATE 返回 INVALID）→ `mg_pde_cas` yield → PDE large、旧 epoch++、写 retire_epoch、槽 RETIRING（保留字段和 GATE）、PT status retired；**不 free**。
  - `reclaim`：`rc_start`→每个 RETIRING 槽 `rc_check_i` yield → access==GATE 且 `min_active_reader_epoch > retire_epoch` 才 CAS RECLAIMING；reserve 走 `give_back`（REJECTED→BROKEN quarantine 不 free），alloc 直接 free；清字段/access→EMPTY。
  - `split`：简化 01b 发布（EMPTY 槽 CAS/占位 READY→PDE small→LEASED；满 REFUSED_FULL；reserve 空 REFUSED_RESERVE），用于 merge vs split/reclaim 与容量测试。
  - `cleanup`：quiescent teardown drain LEASED/RETIRING：reserve give_back/alloc free 清理，BROKEN 隔离不动，PDE 标记拆除。
- `check_new(m)` quiescent 不变量：reader slots 全0；槽状态/字段/access 一致（LEASED access0、RETIRING/BROKEN access GATE）；PDE small ↔ 恰好一个 LEASED 槽且 PT live；每个 LEASED 槽被 PDE 引用；RETIRING/BROKEN 各引用一个 PT retired 且 free_events=0；PT live/freed/rolled_back 账本（freed 恰一次、无槽/PDE 悬挂引用）；reserve TAKEN 集合 == live/reserve退休/隔离槽句柄，句柄 gen/page/pa 与 PT 一致；`reader_uaf/lost_write/double_free/unsafe_free/anomalies/reader_miss == 0`。
- 旧协议 `OldSys`：01b 形状（无 reader 槽/epoch、无 access GATE、merge 直接 free、reserve handle 不归还）；生成器 `old_reader`/`old_writer`/`old_merge`。

### 8.2 旧协议反例（必须被抓）

| 场景 | terminals | violations | 证据 |
|---|---:|---:|---|
| `old_reader_vs_merge_direct_free_uaf` | 35 | **10** | reader 取得 VA 后暂停；merge 直接 free PT；reader 恢复 use 见 `status=freed` → UAF（与 01b `[01c-residual]` 一致） |
| `old_leaf_writer_vs_merge_lost_write` | 35 | **10** | merge 校验 pristine 后暂停；writer 写 remap/version++ 成功；merge 恢复 PDE CAS large/free → `lost_write`（修改被折叠丢弃） |
| `old_merge_leaks_reserve_handle` | 1 | **1** | merge 直接 free PT 但 reserve pool 句柄仍 TAKEN → 容量泄漏 |

### 8.3 新协议穷举/定向/随机结果

- 穷举（`explore` 全交错，无截断 `incomplete_depth=0 capped=False`）：

| 场景 | terminals | outcomes | nodes | violations | 说明 |
|---|---:|---:|---:|---:|---|
| `reader_vs_merge_vs_reclaim` | 17,091 | 4 | 55,779 | **0** | 读者持 VA 时 reclaim 返回 RECLAIMED 0；读者退出后可回收 1；含 `rd_epoch` 延迟发布窗口 |
| `leaf_writer_vs_merge_vs_reclaim` | 10,308 | 6 | 33,853 | **0** | writer 成功则 merge INVALID；merge 成功则 writer BUSY/NO_PT；无 lost_write |
| `merge_vs_merge_vs_reclaim` | 4,380 | 12 | 14,039 | **0** | 仅一 merge OK 退休，另一 ALREADY/BUSY；reclaim 恰一次 |
| `merge_vs_split_vs_reclaim` | 1,170 | 4 | 4,406 | **0** | 旧 PT RETIRING 时 split 可新建 PT2；reclaim 按旧槽归还/释放，不影响新 small |

- 定向（`run_directed`）全部 PASS：
  1. queue/capacity full：CAP=1 下 merge 退休后 RETIRING 占满，split `REFUSED_FULL` 有界；reclaim 后 EMPTY/OK。
  2. reserve 容量恢复：res_n=1，merge 退休未归还时 split `REFUSED_RESERVE`；reclaim `give_back OK` 后池 FREE，split 成功且 gen `2→4`（take 2, give_back→3, take→4），**无永久缩水**。
  3. `give_back REJECTED`：注入拒绝→槽 `BROKEN`，PT 仍 retired、free_events=0、handle 仍 TAKEN，quarantine=1；再次 reclaim 不 free 不 double。
  4. reader 槽满（rd_cap=1）：reader1 持槽暂停时 reader2 返回 `READER_FULL`（fail-closed）；reader1 exit 后 reader3 得 VA。
  5. cleanup quiescent：1 个 LEASED alloc + 1 个 RETIRING reserve → 全部 EMPTY，reserve handle give_back、alloc free，每 PT free_events=1。
  6. 活跃读者阻塞回收：reader 取 VA 后 merge RETIRING，reclaim 返回 0 且 `reclaim_blocked_reader≥1`；reader 退出后 reclaim 回收 1、give_back OK、槽 EMPTY。
- 随机压力（seed 20261220）：**rounds=1500 ops=2980 errors=0**；overlap `reader_merge=181, writer_merge=172, merge_reclaim=167, reader_leaf_writer=164, split_merge=89, multi_merge=98`。
  - counters（最终）：`merge_ok=164, reclaimed=164, give_ok=89, alloc_freed=75, epoch_inc=164, retired_pending=0`；`merge_invalid=153, merge_busy=35, merge_already=382`（writer dirty 阻挡合并/两 merge 竞争，符合预期）；`writer_ok=247, writer_busy=34, split_ok=164, split_refused_full=2, rolled_back=6`；`reader_va=316, reader_nopt=384, reader_full/miss/uaf=0`；`lost_write=0, double_free=0, unsafe_free=0, anomalies=0, quarantine=0`。
  - 注意：随机 quiescent 边界 `reclaim_blocked_reader=0`（reclaim 先于/与 merge 未卡在活跃旧读者窗口）；该路径由定向用例 6 与穷举场景显式覆盖。
- 模型局限：小 CAP（穷举 reg_cap=3/rd_cap=4/res_n=4，定向覆盖 1/2）、1 region、单线程 generator 原子步骤调度；不建模弱内存/编译器重排/真实中断嵌套/每核 TLB/hardware A/D 更新/alloc-origin PA reuse/PDE flags 硬件改写；`split` 简化了 01b 全部 retry/commit 细节（已验证于 `registry_model.py`）；模型不证明 IRQL/静态门禁，需实现后实跑。

## 9. 明确不在 ARCH-01c 范围（不得过度声称）

1. **弱内存/编译器形式证明**：协议以 x64 对齐 Interlocked 全栅栏与单线程调度模型为证明基础，不提供形式弱内存证明/TSO 以外架构；模型原子步骤抽象不等价真实内核并发。
2. **TLB/跨核一致性**：NPT PDE 改 small/large 后的跨核 TLB shootdown/INVLPG/刷新策略保持现状（既有行为，不新建）；不宣称已修复 TLB 残留；硬件 NPT walker 的 Accessed/Dirty 位并发更新不在模型/协议覆盖（merge CAS 重读；A/D 累积保持现有逻辑）。
3. **非 reader/writer API 的原始页表修改**：直接写 `pd/pt` 的代码、guest 侧/硬件 walker、其他模块绕过 `npt_map_page/set_perm/write_entry` 的修改不在 01c；需后续审计/ARCH-02。
4. **其他并发语义**：多个 leaf writer 并发写同一叶/同一 range 不保证操作级串行（各自原子 64 位写；`set_page_perm` 原子掩码更新避免丢位；最后写者胜）；`npt_set_page_perm_range` 不整体原子。
5. **归档/遥测/性能**：ARCH-02a–c（上下文原语、纯解码、每 VCPU 遥测）与 ARCH-03 正式 owner/phase 台账；01c 只增加诊断计数，不承诺性能开销已实测（每次 PASSIVE 入口 512 槽扫描可优化快路径）。
6. **故障注入与实机**：本任务只设计/模型，不修改驱动/门禁/记录；后续实现、构建、静态门禁、实机加载/卸载/故障注入需用户明确确认，未做不得标 device-current。
7. **BROKEN quarantine**：give_back REJECTED 的页故意泄漏隔离，不在 01c 自动恢复/释放（需诊断根因/卸载报告）；正常路径不应进入。
8. **cleanup 的新增行为**：仅停机/quiescent 假设；热卸载无并发读者/写者的前提仍是 M3/01b 停核顺序，不宣称可热并发送出。

## 10. 实施修改点（供后续 implementer）与回退

| 文件/区域（当前行号） | 01c 改动 |
|---|---|
| `hv/common/npt.h` | 增加 reader cookie、reader/epoch/access/retire_epoch 字段到 `npt_pt_reg_t`/`npt_mgr_t`（或放 npt_core.c 私有 if manager internal? g_npt visible; npt_mgr_t defined in npt.h -> 字段需在 npt.h；cookie/常量可 npt_core.c）；新增 `int npt_retire_reclaim(npt_mgr_t*)` 声明与 counters getter；函数签名不变 |
| `npt_core.c:609-865` | ctl 状态加 RECLAIMING=5/BROKEN=6；`npt_reg_claim/invalidate` 保留 01b state 机并确保不认领 RETIRING/RECLAIMING/BROKEN；`npt_reg_find_stable` 仅 READY/LEASED；新增 reader enter/exit、gate acquire/release、retire_reclaim、cleanup drain 原语；seq 边界 F2 加固（claim/invalidate/commit/retire 全用 `seq <= SEQ_MAX-2` 检查） |
| `npt_core.c:804-839` | `npt_get_pt` 扩展返回 `npt_pt_ref_t{va,slot,pa,pde_snap}`；调用者持 reader cookie；`npt_get_pt` 对旧调用者保留（内部不登记，需调用者包 reader；实现时审查无遗漏） |
| `npt_core.c:1088-1222` | merge 改 §4.3/§5.2：gate acquire→校验→PDE CAS→epoch++/RETIRING→return；删除 direct `MmFree`(:1215) 与 invalidate/free；既有 leaf 校验/fail_idx/detail/重试逻辑保留；新 gate busy 结果计数 |
| `npt_core.c:1314-1456` | 所有 reader/writer 包装：`map_page`（split+reader+gate+revalidate+原子叶写+有界重试）、`set_page_perm`（large PDE CAS / small gate+原子掩码 CAS）、`translate`/`read_entry`/`get_entry`/`write_entry`/`exclude_self`；保持签名/状态；新增 busy/full 计数 |
| `npt_core.c:1458-1513` | `npt_cleanup` 统一 drain（§6）；reserve 页走 give_back 不清后直接 free；BROKEN 隔离计数；清理 readers/epoch/access；保留末尾 RtlZeroMemory |
| `hv/control/control_device.c:5406`、`hv/features/yghv_pt.c:1374-1399`、`hv/protect.c`（g_npt_alt 包装） | PASSIVE reclaim 接线（§5.3）；不改 topup/release 签名；不把 reclaim 放进 VMEXIT/island |
| 静态门禁/测试 | 实现后实跑 `retire_model.py`（旧 3 反例 violations>0、新全部0）+ `registry_model.py`+`reserve_model.py` 回归；`island_alloc/island_write/irql_contract/passive_api` 必须 PASS（reader gate CAS 无 alloc/free/wait，`npt_retire_reclaim` 不可从 VMEXIT 到达）；`source_citation/docs` 行号同步；构建/实机需用户确认 |

- **回退点**：当前 `npt_core.c` `2BB57E0E…`/`npt.h` `28E65CAA…`（及 t16 备份 `115F880D…`/`E9B0F4…`）+ 当前部署 `0811C5C2…`（由 captain/记录持有）；本设计未改源码，模型 `m4/retire_model.py`/output 为独立资产。实现出问题时撤回 01c 改动、保留 01b 镜像与模型作为诊断基线；不得用旧直接 free 行为作生产回退无说明。
- **主要风险提示**：reader 槽固定 256 满时 fail-closed 可能导致合法并发 NPT 操作失败（需记录/监控 `g_npt_reader_full`，必要时增槽或改 per-CPU 方案，但不得睡眠/岛内分配）；writer gate busy 会有界失败重试（需明确调用者错误处理，尤其 `npt_map_page` 被 `(void)` 忽略的调用点）；每条 PASSIVE IOCTL 的 512 槽扫描性能需实测/快路径；merge 不再直接 free 意味着页延迟至下一次 PASSIVE reclaim（内存峰值/容量恢复时机变化），必须配置回收调用点；`BROKEN`/quarantine 页泄漏是 fail-closed 诊断路径。

## 11. 本轮只读验证

- 只读源码核对：`npt_core.c`（01b registry/merge/cleanup/leaf API）、`m4/registry_model.py`、`m4/reserve_model.py`、`m2/registry_epoch_model.py`（实跑：`[old] violations=4 states=16`、`[new] violations=0 states=25`）、`reports/M4-ARCH-01b-*.md`、t19 records。
- 本轮模型：`PYTHONUTF8=1 python plans/architecture-improvement/m4/retire_model.py` → `EXIT=0`、`RESULT: ALL CHECKS PASSED`（335 行输出归档 `m4/retire_model_output.txt`）。
- **未修改实现/模型以外文件、未构建、未部署、未实机操作、未 commit/push**。
