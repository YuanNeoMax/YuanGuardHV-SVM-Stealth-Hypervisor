# M4 ARCH-01a 设计规格：reserve 代际标签无锁空闲栈与 PASSIVE 回收

- 日期：2026-12-20（本地）
- 角色：fi-designer（设计/离线模型；**只读源码，未改驱动**）
- 证据类别：静态源码核对 + 离线模型（Python 3.12.10）；无实机构建/设备证据
- 模型与输出：`plans/architecture-improvement/m4/reserve_model.py`、`plans/architecture-improvement/m4/reserve_model_output.txt`；运行：`python plans/architecture-improvement/m4/reserve_model.py`
- 依据：`plans/architecture-improvement/m2/ARCH-01-npt-ownership.md`、`m2/npt_model.py`（旧 checker 回归）、`m2/registry_epoch_model.py`、`YuanGuardHV/hv/arch/npt_core.c` reserve 区（当前 `:92-263`）与 `npt_split_4k_safe`（当前 `:694-728`）、`YuanGuardHV/hv/common/npt.h`、`reports/M3-fault-injection-*.md`、README M4 节。

## 1. 范围与结论摘要

替代旧协议（`g_npt_res_free` 计数 + `g_npt_res_va[]` 数组 + `g_npt_res_busy`）：

- 新协议：**带 54 位全局 head tag 的无锁空闲栈**（单字 `InterlockedCompareExchange64` on head）+ 每槽 `{page,state,gen,next}` + take 句柄 `{page,idx,gen}` + give_back 校验 TAKEN/gen + 代际不匹配/异常页进 `RETIRED` 待 PASSIVE 回收 + `EMPTY` 槽由 topup 独占分配。
- 保持 `npt_split_4k_safe` 签名/路径：`int npt_split_4k_safe(npt_mgr_t*, uint64_t)`；池空/ `take` 失败、注册表拒绝后 split_fill 失败均仍返回 `STATUS_INSUFFICIENT_RESOURCES` 并递增 `g_npt_split_refusals`；`npt_reserve_free_count`、refill/refill_fail/busy_skip 计数保留并定义新语义。
- **岛内路径（GIF=0 / DISPATCH）只做：读 head、CAS head、少量内联元数据/原子读写与计数递增；无锁、无等待、无分配、无释放**。`MmFreeContiguousMemory` 全部仅出现在 `npt_reserve_init/topup/reclaim_retired/release` 的 PASSIVE 路径。
- 旧协议两个反例（topup-vs-take、give-vs-topup）保留在模型回归中；新协议在 CAP 小值穷举/定向/随机交错下 0 违规（§5）。
- **关键设计判定**：双重/过期 give_back 必须**直接拒绝且不改变槽/不 free/不入 RETIRED**（否则会破坏新所有者）；只有“句柄仍与 TAKEN 槽的 page+gen 匹配、但压栈遇到异常/tag 回绕”时 owner 才拥有排他权并把槽置 RETIRED。详见 §3.3/§7。

## 2. 当前旧协议与约束（只读核对）

- `npt_core.c:112-114`：`g_npt_res_va[512]` + `volatile LONG g_npt_res_free`；`init` `:116-126` 顺序分配并 `free=i`；`free_count` `:128-130`。
- `topup` `:175-200`：`g_npt_res_busy` CAS 只序列化 topup；读 `have=free` 后用 `have` 作起始下标顺序写 `g_npt_res_va[i]` 并 `free++`，不与 take/give_back 互斥 → M2 两反例根因。
- `take` `:225-239`：`free--` 得下标 `n`，再取 `g_npt_res_va[n]`；与正在 topup 的写者交错会取到被重写/被计数的槽或 NULL。
- `give_back` `:253-263`：`free++` 得下标，若越界/槽占用则 `free--` 并**直接 `MmFreeContiguousMemory(p)`**；在岛内被 `npt_split_4k_safe:722-725` 调用时违反“岛内不 free”；成功路径也不校验页身份/代际，重复归还可能与新占用交错。
- `npt_split_4k_safe:694-728`：先 registry room（`:712-716`），再 `npt_reserve_take`（`:717-721`），`npt_split_fill` 失败则 `npt_reserve_give_back(pt)`（`:722-725`），两失败分支均 `g_npt_split_refusals++` 并返回 `STATUS_INSUFFICIENT_RESOURCES`。`npt_map_page:734-748` 调用它。
- `npt.h:112-126` 导出 `npt_reserve_free_count/init/release/topup` 与计数 getter；`npt_pt_reg_t` 当前只存 `{pa,va}`（`npt.h:52`），未存 reserve 句柄——集成影响见 §6。
- M2 候选（`m2/ARCH-01-npt-ownership.md §4`）：代际栈、单字 CAS、give_back 失败不岛内 free、topup 只压新分配槽；当时模型是单线程抽象，未证明真正并行 CAS/ABA/tag 边界 → 本规格补齐并给新模型。

## 3. 可实施 C 结构

### 3.1 常量与 64 位 head 编码

```c
#define YGHV_NPT_RESERVE_PAGES   512u   /* 保留旧名，语义=槽位数 */
#define YGHV_NPT_RES_SLOTS       YGHV_NPT_RESERVE_PAGES
#define YGHV_NPT_RES_IDX_BITS    10u
#define YGHV_NPT_RES_IDX_MASK    ((1ULL << YGHV_NPT_RES_IDX_BITS) - 1ULL) /* 0x3FF */
#define YGHV_NPT_RES_NIL         0x3FFu /* 10 位槽索引哨兵；合法槽 0..511 */
#define YGHV_NPT_RES_TAG_BITS    (64u - YGHV_NPT_RES_IDX_BITS) /* 54 */
#define YGHV_NPT_RES_TAG_MAX     ((1ULL << YGHV_NPT_RES_TAG_BITS) - 1ULL)
#define YGHV_NPT_RES_INIT_HEAD   ((1ULL << YGHV_NPT_RES_IDX_BITS) | YGHV_NPT_RES_NIL)
#define YGHV_NPT_RES_LOW         64u    /* 沿用旧低水位，只用于是否启动 topup */

static __forceinline uint64_t yghv_res_head(uint32_t idx, uint64_t tag) {
    return ((tag & YGHV_NPT_RES_TAG_MAX) << YGHV_NPT_RES_IDX_BITS) |
           ((uint64_t)idx & YGHV_NPT_RES_IDX_MASK);
}
static __forceinline uint32_t yghv_res_head_idx(uint64_t h) { return (uint32_t)(h & YGHV_NPT_RES_IDX_MASK); }
static __forceinline uint64_t yghv_res_head_tag(uint64_t h) { return (h >> YGHV_NPT_RES_IDX_BITS) & YGHV_NPT_RES_TAG_MAX; }
```

- **空栈哨兵**：`head = (tag=1 << 10) | NIL(0x3FF)`；初始 tag=1（0 保留）。栈非空时 `idx∈0..511`。任何操作若在索引位置读到 512..0x3FE 视为损坏 fail-closed（返回 NULL/拒绝并计数），不得解引用。
- **tag 单调性**：每次成功的 head CAS（push 或 pop）令 tag = old_tag + 1（模语义，但**从不允许回到 0**，见 §3.5）。因此单字 head 同时编码栈顶 idx 与全栈修改序号；同一 idx 重新回到栈顶必然带不同 tag → CAS 旧快照失败（模型 ABA directed 测试命中 `aba_rejections=1`）。
- **索引/标签宽度**：10 位索引容纳 512 槽 + NIL；54 位 tag 可表示 2^54−1 次栈转换；不使用剩余未用索引值。

### 3.2 槽元数据、句柄、全局状态

```c
typedef enum {
    YGHV_NPT_SLOT_EMPTY     = 0,  /* page==NULL；仅 PASSIVE topup/release 可转出 */
    YGHV_NPT_SLOT_FREE      = 1,  /* page 在栈上（或 push 发布前瞬间，仅 push 线程可达）；可被 pop */
    YGHV_NPT_SLOT_TAKEN     = 2,  /* 句柄持有者唯一拥有；PDE/registry 引用，或 split 回滚尚未归还 */
    YGHV_NPT_SLOT_RETIRED   = 3,  /* page 已放弃给池外但未释放，等 PASSIVE reclaim */
    YGHV_NPT_SLOT_RETURNING = 4,  /* 瞬时内部态：give_back 已排他认领，尚未发布回栈 */
} YGHV_NPT_SLOT_STATE;

typedef struct _YGHV_NPT_RES_SLOT {
    npt_entry_t *page;              /* 仅对应状态非 EMPTY 时非 NULL */
    volatile LONG state;            /* YGHV_NPT_SLOT_STATE；用互锁读写 */
    volatile ULONG64 gen;           /* 每槽单调代际，UINT64，回绕策略见 §3.5 */
    volatile ULONG32 next;          /* 栈链下一槽索引/NIL；仅 push 写者或栈顶 pop 读 */
} YGHV_NPT_RES_SLOT;

typedef struct _YGHV_NPT_RES_HANDLE {
    npt_entry_t *page;              /* == slot.page */
    uint32_t     idx;               /* 0..YGHV_NPT_RES_SLOTS-1 */
    uint64_t     gen;               /* take 返回的 slot.gen（pop 后值） */
} YGHV_NPT_RES_HANDLE;

typedef struct _YGHV_NPT_RESERVE {
    YGHV_NPT_RES_SLOT slots[YGHV_NPT_RES_SLOTS];
    volatile LONG64  head;           /* 单字 CAS；用 InterlockedCompareExchange64 访问 */
    volatile LONG    free_gauge;     /* 栈深 gauge；非精确、非安全依据，见 §4 */
    volatile LONG    topup_busy;     /* PASSIVE topup 单飞 CAS 锁（沿用旧 busy 语义/跳过计数） */
    volatile LONG    reclaim_busy;   /* PASSIVE reclaim 单飞 CAS 锁 */
    volatile LONG64  refills;        /* PASSIVE refill 执行次数 */
    volatile LONG64  refill_fail;    /* PASSIVE 分配页失败次数 */
    volatile LONG64  busy_skips;     /* topup_busy CAS 失败跳过次数 */
    volatile ULONG64 retired_pending[YGHV_NPT_RES_SLOTS / 64]; /* RETIRED 位图，容量 512 */
    volatile LONG64  retired_count;  /* 曾经/当前 RETIRED 事件计数（可观测） */
    volatile LONG64  reclaimed_count;/* PASSIVE reclaim 释放页数 */
    volatile LONG64  give_rejected;  /* 双重/过期/异常句柄拒绝次数（不计 free） */
    volatile LONG64  retired_full;   /* RETIRED 位图满/重复置位异常计数 */
    volatile LONG64  tag_wrap_stops; /* tag 到顶 fail-closed 次数 */
    volatile LONG64  bad_head;       /* 损坏 head/状态异常 fail-closed 次数 */
    volatile LONG64  reclaim_skips;  /* reclaim_busy 冲突跳过次数 */
} YGHV_NPT_RESERVE;

static YGHV_NPT_RESERVE g_npt_res;
```

- 槽索引 `i` 直接对应 `slots[i]`，不再有“计数当数组下标”。`YGHV_NPT_RESERVE_PAGES=512` 与 `SLOTS` 相等；无需另外的页数组。
- `state` 不伪装普通枚举读写：读用 `InterlockedCompareExchange(&s->state,0,0)`（或等价 acquire），迁移用 `InterlockedCompareExchange/Exchange`。
- `gen` 为 64 位，只有当前排他拥有者（pop 胜者 / give_back claim 胜者 / PASSIVE topup/reclaim/release）递增；永不重置为 0（init 从 0→1；reclaim/EMPTY 后继续递增）。
- `next` 只在槽未发布回栈前由 push 所有者写（或 pop 成功取走后由下一任 push 重写）；pop 读栈顶 `next` 时该槽在栈上且无写者。
- `retired_pending` 是 512 位位图（8 个 `ULONG64`），容量等于槽数 512：每个槽同一时刻最多一个 RETIRED 页，故合法 retire 永不超过容量；无分配、无回绕生产下标，岛内只需 `InterlockedOr64`。

### 3.3 状态机与所有权迁移

```text
EMPTY --(topup PASSIVE alloc+exclusive write+CAS publish)--> FREE
FREE  --(take CAS pop wins: gen++, state=TAKEN)------------> TAKEN
TAKEN --(give_back claim RETURNING; gen++; write next; state=FREE; CAS publish)--> FREE
TAKEN --(give_back anomaly/tag-wrap after exclusive claim)--> RETIRED
RETIRED --(PASSIVE reclaim/release: free page, gen++, EMPTY)--> EMPTY
EMPTY --(init PASSIVE alloc, prefill stack)--> FREE
```

- `RETURNING` 是 give_back 的瞬时排他认领态：只有 CAS `TAKEN→RETURNING` 赢家可写 `next/gen/state`；并发第二归还者看到非 TAKEN → 拒绝。
- **RETIRED 的合法入口只有**：give_back 已通过 `idx/page/gen/state==TAKEN` 校验并 CAS 赢得 `RETURNING` 后，发现页面元数据异常或 head tag 已到上限而无法安全发布回栈。**双重/过期/伪造句柄在校验阶段即拒绝，不置 RETIRED、不 free、不写槽**。原因：双重归还的页可能已在 FREE 栈或被新 take 者拥有，若入 RETIRED 会双释放/破坏新所有者。模型以双重归还 0 状态变化验证。
- 旧协议 `give_back` 的“槽占用→free 页”异常不再存在；任何合法 TAKEN 槽最终都可压回（除非 fail-closed 回绕），不依赖 `free` 下标冲突。

### 3.4 精确算法（C 伪代码）

#### `npt_reserve_init(void)` — PASSIVE，仅加载时
```c
void npt_reserve_init(void) {
    uint32_t i, n = 0, prev = YGHV_NPT_RES_NIL;
    RtlZeroMemory(&g_npt_res, sizeof(g_npt_res));
    InterlockedExchange64(&g_npt_res.head, (LONG64)YGHV_NPT_RES_INIT_HEAD);
    for (i = 0; i < YGHV_NPT_RES_SLOTS; i++) {
        npt_entry_t *p = (npt_entry_t *)MmAllocateContiguousMemory(
            HV_PAGE_SIZE, (PHYSICAL_ADDRESS){ .QuadPart = 0xFFFFFFFF });
        if (!p) break;
        RtlZeroMemory(p, HV_PAGE_SIZE);
        g_npt_res.slots[i].page  = p;
        g_npt_res.slots[i].state = YGHV_NPT_SLOT_FREE;
        g_npt_res.slots[i].gen   = 1;
        g_npt_res.slots[i].next  = prev;       /* 0 的 next=NIL, 1 的 next=0 ... */
        prev = i; n++;
    }
    if (n) {
        /* 栈底 0 -> ... -> 栈顶 n-1；head tag=1（YGHV_NPT_RES_INIT_HEAD tag=1） */
        InterlockedExchange64(&g_npt_res.head, (LONG64)yghv_res_head(n - 1, 1));
    }
    InterlockedExchange(&g_npt_res.free_gauge, (LONG)n);
}
```
部分分配失败只保留已分配前缀 `0..n-1`，其余槽保持 EMPTY（零 `page`，state=0），与原 init “分配失败即停”一致。`RtlZeroMemory` 已把 state/gen/next/pending/计数清零；`prev` 为槽下标，不需要指针反查。

#### `take(npt_res_handle_t *out)` — 岛内/任意 IRQL 安全（无锁、无等待、无分配/释放）
```c
static npt_entry_t *npt_reserve_take(YGHV_NPT_RES_HANDLE *out) {
    for (;;) {
        uint64_t old = (uint64_t)InterlockedCompareExchange64(&g_npt_res.head, 0, 0);
        uint32_t idx = yghv_res_head_idx(old);
        uint64_t tag = yghv_res_head_tag(old);
        YGHV_NPT_RES_SLOT *s; uint32_t nxt; uint64_t newh, ng;
        if (idx == YGHV_NPT_RES_NIL) return NULL;
        if (idx >= YGHV_NPT_RES_SLOTS) { InterlockedIncrement64(&g_npt_res.bad_head); return NULL; }
        if (tag >= YGHV_NPT_RES_TAG_MAX) { InterlockedIncrement64(&g_npt_res.tag_wrap_stops); return NULL; }
        s = &g_npt_res.slots[idx];
        if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_FREE) {
            InterlockedIncrement64(&g_npt_res.bad_head); return NULL; /* fail-closed，勿改 head */
        }
        nxt = s->next;
        if (nxt != YGHV_NPT_RES_NIL && nxt >= YGHV_NPT_RES_SLOTS) {
            InterlockedIncrement64(&g_npt_res.bad_head); return NULL;
        }
        newh = yghv_res_head(nxt, tag + 1);
        if ((uint64_t)InterlockedCompareExchange64(&g_npt_res.head,
                (LONG64)newh, (LONG64)old) != old) continue;  /* CAS 失败重读 */
        /* CAS 获胜：此槽已不在栈上，本线程独占；随后置 TAKEN 并 gen++ */
        ng = InterlockedIncrement64(&s->gen);
        InterlockedExchange(&s->state, YGHV_NPT_SLOT_TAKEN);
        InterlockedDecrement(&g_npt_res.free_gauge); /* gauge 可暂负/滞后 */
        out->page = s->page; out->idx = idx; out->gen = ng;
        return out->page;
    }
}
```
- 读 `next` 必须在 CAS 前；若他人在此间改 head，CAS 必因 tag 不同失败（除回绕已禁）。
- 获胜后到置 TAKEN 之前，槽不在栈中且 state 仍 FREE；并发 `give_back` 对此槽的旧句柄会因 state!=TAKEN 被拒，safe。
- 无需更新 head 以外任何共享 list；一次成功 CAS 线性化 pop。

#### `give_back(const npt_res_handle_t *h)` — 岛内/任意 IRQL 安全（只 CAS 与拒绝/退休路径）
```c
typedef enum { YGHV_NPT_GB_OK, YGHV_NPT_GB_REJECTED, YGHV_NPT_GB_RETIRED } YGHV_NPT_GB_RESULT;

static YGHV_NPT_GB_RESULT npt_reserve_give_back(const YGHV_NPT_RES_HANDLE *h) {
    YGHV_NPT_RES_SLOT *s; uint64_t old, tag, newh;
    if (!h || h->idx >= YGHV_NPT_RES_SLOTS || !h->page) {
        InterlockedIncrement64(&g_npt_res.give_rejected); return YGHV_NPT_GB_REJECTED;
    }
    s = &g_npt_res.slots[h->idx];
    /* (a) 校验：必须 TAKEN 且 page/gen 完全匹配；任何不符只拒绝 */
    if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_TAKEN ||
        s->gen != h->gen || s->page != h->page) {
        InterlockedIncrement64(&g_npt_res.give_rejected); return YGHV_NPT_GB_REJECTED;
    }
    /* (b) 排他认领：并发的两个 give_back 只能一个成功 */
    if (InterlockedCompareExchange(&s->state, YGHV_NPT_SLOT_RETURNING,
                                   YGHV_NPT_SLOT_TAKEN) != YGHV_NPT_SLOT_TAKEN) {
        InterlockedIncrement64(&g_npt_res.give_rejected); return YGHV_NPT_GB_REJECTED;
    }
    /* (c) 认领后复核（异常/损坏）：仍是 owner 才可退休 */
    if (s->gen != h->gen || s->page != h->page) goto retire;
    /* (d) 独占写：gen++，state=FREE（未发布前只有本线程可达该槽） */
    InterlockedIncrement64(&s->gen);
    InterlockedExchange(&s->state, YGHV_NPT_SLOT_FREE);
    /* (e) 压栈：在 CAS 成功前独占写 next；失败重读写 next/head */
    for (;;) {
        old = (uint64_t)InterlockedCompareExchange64(&g_npt_res.head, 0, 0);
        tag = yghv_res_head_tag(old);
        if (tag >= YGHV_NPT_RES_TAG_MAX) { /* head 未变，槽未发布 */
            InterlockedIncrement64(&g_npt_res.tag_wrap_stops); goto retire;
        }
        s->next = yghv_res_head_idx(old);
        newh = yghv_res_head(h->idx, tag + 1);
        if ((uint64_t)InterlockedCompareExchange64(&g_npt_res.head,
                (LONG64)newh, (LONG64)old) == old) {
            InterlockedIncrement(&g_npt_res.free_gauge);
            return YGHV_NPT_GB_OK;
        }
    }
retire:
    /* 仅 owner 排他路径可达：置 RETIRED 并置位 pending；不 free、不等待 */
    InterlockedExchange(&s->state, YGHV_NPT_SLOT_RETIRED);
    { uint32_t w = h->idx >> 6, b = h->idx & 63;
      ULONG64 m = 1ULL << b;
      if (InterlockedOr64((volatile LONG64 *)&g_npt_res.retired_pending[w], (LONG64)m) & (LONG64)m) {
          InterlockedIncrement64(&g_npt_res.retired_full); /* 异常重复；保持 RETIRED 等 reclaim */
      }
    }
    InterlockedIncrement64(&g_npt_res.retired_count);
    return YGHV_NPT_GB_RETIRED;
}
```
- **异常路径 `retire` 只能从已赢 `RETURNING` 的 owner 到达**：或 (c) 复核异常，或 (e) tag 回绕。此时槽未在栈上、已从 TAKEN 移出，置 RETIRED 安全。
- 若直接在校验失败处 goto retire 则会把已不属于自己的页退休 → 禁止；模型专门检查 double/stale 返回 0 状态变化。
- `state=FREE` 在发布 CAS 前可见但不被任何栈遍历看见；take 只能经 head 到达。并发 duplicate give_back 见 FREE/ RETURNING 被拒绝；`reclaim` 只扫 RETIRED；`topup` 只扫 EMPTY；release 仅卸载停止后执行。
- 若 `give_back` 返回 RETIRED/REJECTED，`npt_split_4k_safe` 仍按原契约记 refusal 返回 `STATUS_INSUFFICIENT_RESOURCES`；调用方绝不能再自行 `MmFreeContiguousMemory(h->page)`。

#### `npt_reserve_topup(void)` 与 `reclaim_retired()` — PASSIVE only
```c
static void npt_reserve_reclaim_retired(void) {
    uint32_t w;
    if (InterlockedCompareExchange(&g_npt_res.reclaim_busy, 1, 0) != 0) {
        InterlockedIncrement64(&g_npt_res.reclaim_skips); return;
    }
    for (w = 0; w < YGHV_NPT_RES_SLOTS / 64; w++) {
        uint64_t bits = (uint64_t)InterlockedCompareExchange64(
            (volatile LONG64 *)&g_npt_res.retired_pending[w], 0, 0);
        while (bits) {
            unsigned long bitpos;
            (void)_BitScanForward64(&bitpos, bits);  /* MSVC intrinsic；非 GCC builtin */
            uint32_t b = (uint32_t)bitpos;
            uint32_t idx = w * 64 + b;
            YGHV_NPT_RES_SLOT *s = &g_npt_res.slots[idx];
            if (InterlockedCompareExchange(&s->state, 0, 0) == YGHV_NPT_SLOT_RETIRED) {
                npt_entry_t *p = s->page;
                s->page = NULL;
                MmFreeContiguousMemory(p);   /* PASSIVE；free 退休页的唯一位置之一 */
                InterlockedIncrement64(&s->gen);
                InterlockedExchange(&s->state, YGHV_NPT_SLOT_EMPTY);
                InterlockedIncrement64(&g_npt_res.reclaimed_count);
            }
            InterlockedAnd64((volatile LONG64 *)&g_npt_res.retired_pending[w],
                             (LONG64)~(1ULL << b)); /* 陈旧/重复 bit 只清不 free */
            bits &= bits - 1;
        }
    }
    InterlockedExchange(&g_npt_res.reclaim_busy, 0);
}

void npt_reserve_topup(void) {
    LONG have, tag_stopped = 0;
    if (InterlockedCompareExchange(&g_npt_res.topup_busy, 1, 0) != 0) {
        InterlockedIncrement64(&g_npt_res.busy_skips); return;
    }
    /* PASSIVE：先回收 RETIRED（free 页可能立即可复用为 EMPTY） */
    npt_reserve_reclaim_retired();
    have = (LONG)InterlockedCompareExchange(&g_npt_res.free_gauge, 0, 0);
    if (have < 0) have = 0;
    if (have >= YGHV_NPT_RESERVE_PAGES || have >= YGHV_NPT_RES_LOW) {
        InterlockedExchange(&g_npt_res.topup_busy, 0); return;
    }
    for (uint32_t i = 0; i < YGHV_NPT_RES_SLOTS; i++) {
        YGHV_NPT_RES_SLOT *s = &g_npt_res.slots[i];
        npt_entry_t *p; uint64_t old, tag, newh;
        if (InterlockedCompareExchange(&s->state, 0, 0) != YGHV_NPT_SLOT_EMPTY) continue;
        p = (npt_entry_t *)MmAllocateContiguousMemory(HV_PAGE_SIZE,
                (PHYSICAL_ADDRESS){ .QuadPart = 0xFFFFFFFF });
        if (!p) { InterlockedIncrement64(&g_npt_res.refill_fail); break; }
        RtlZeroMemory(p, HV_PAGE_SIZE);
        /* 独占：该 EMPTY 槽只由持 topup_busy 的本线程分配；写 page/gen */
        s->page = p;
        InterlockedIncrement64(&s->gen);
        for (;;) {
            old = (uint64_t)InterlockedCompareExchange64(&g_npt_res.head, 0, 0);
            tag = yghv_res_head_tag(old);
            if (tag >= YGHV_NPT_RES_TAG_MAX) { /* 新页尚未发布：PASSIVE 可释放 */
                s->page = NULL; s->state = YGHV_NPT_SLOT_EMPTY;
                MmFreeContiguousMemory(p); InterlockedIncrement64(&g_npt_res.tag_wrap_stops);
                tag_stopped = 1; break; /* 退出 CAS loop，随后退出外层扫描 */
            }
            s->state = YGHV_NPT_SLOT_FREE;   /* 发布前独占写 */
            s->next  = yghv_res_head_idx(old);
            newh = yghv_res_head(i, tag + 1);
            if ((uint64_t)InterlockedCompareExchange64(&g_npt_res.head,
                    (LONG64)newh, (LONG64)old) == old) {
                InterlockedIncrement(&g_npt_res.free_gauge);
                break;
            }
        }
        if (tag_stopped) break;
    }
    InterlockedIncrement64(&g_npt_res.refills); /* 与旧语义一致：进入 refill 分支一次+1 */
    InterlockedExchange(&g_npt_res.topup_busy, 0);
}
```
- **仅对 `state==EMPTY` 槽分配**：上述扫描每次检查空槽；不读 `free_gauge` 作下标、不覆盖 FREE/TAKEN/RETIRED 槽。`topup_busy` 单飞保证同一时刻一个 topup；并发 take/give 只改 head 及各自槽，不碰 EMPTY 槽；CAS 失败重试仅重写 `next`（槽未发布）。
- 若分配中途 `MmAllocateContiguousMemory` 失败：已发布页保留，停止扫描，`refill_fail++`；`refills` 与旧一样在该轮未提前 return 时+1（低水位分支进入即+1）。
- `tag_max` 时 topup 新页尚未发布，PASSIVE 可直接 `MmFreeContiguousMemory(p)` 并恢复槽 EMPTY；随后 break 退出整个扫描（tag 不会恢复，不必逐槽重试）。
- `npt_reserve_reclaim_retired` 不得在 island 调用；只从 `npt_reserve_topup` 与 `npt_reserve_release` 调用；`reclaim_busy` 保证同一时刻一个 reclaimer（PASSIVE）。topup/release 已单飞时也可复用相应上下文，但保留独立 busy 更易审计。

#### `npt_reserve_release(void)` — PASSIVE，仅在卸载/失败回滚、消费者已停后调用
```c
void npt_reserve_release(void) {
    /* 先回收 RETIRED（同一 PASSIVE 上下文；释放 RETIRED 页） */
    npt_reserve_reclaim_retired();
    for (i = 0; i < YGHV_NPT_RES_SLOTS; i++) {
        YGHV_NPT_RES_SLOT *s = &g_npt_res.slots[i];
        LONG st = InterlockedCompareExchange(&s->state, 0, 0);
        if (st == YGHV_NPT_SLOT_FREE) {
            npt_entry_t *p = s->page;
            s->page = NULL;
            if (p) MmFreeContiguousMemory(p);   /* 只释放 FREE */
            InterlockedExchange(&s->state, YGHV_NPT_SLOT_EMPTY);
            InterlockedIncrement64(&s->gen);
        } else if (st == YGHV_NPT_SLOT_TAKEN) {
            /* 页由 PDE/registry 引用；npt_cleanup 的 PD walk 已/将释放它。
             * 这里不 free、不改 page，避免 double free（旧 release 也只扫 free 区）。 */
        } else if (st == YGHV_NPT_SLOT_RETIRED) {
            /* reclaim 已处理；若因 reclaim 跳过/并发异常仍见 RETIRED，PASSIVE 在此直接释放 */
            npt_entry_t *p = s->page; s->page = NULL;
            if (p) MmFreeContiguousMemory(p);
            InterlockedExchange(&s->state, YGHV_NPT_SLOT_EMPTY);
            InterlockedIncrement64(&s->gen);
        }
        /* EMPTY：无页；RETURNING 在合法停用前置下不应存在（异常则仅计数不 free） */
    }
    /* 清 RETIRED 位图/计数/head/gauge；保留累计观测计数或按实现需要清零 */
    RtlZeroMemory(&g_npt_res.retired_pending, sizeof(g_npt_res.retired_pending));
    InterlockedExchange(&g_npt_res.free_gauge, 0);
    InterlockedExchange64(&g_npt_res.head, (LONG64)YGHV_NPT_RES_INIT_HEAD);
}
```
- **与 `npt_cleanup` 顺序**：实际当前调用顺序是 `npt_cleanup(&g_npt)` 在前，`npt_reserve_release()` 在后（正常卸载 `main.c:5095-5099`；失败回滚 `main.c:5496-5501` 同序）。`npt_cleanup` 的 PD walk 释放 split PT（TAKEN）并把 `pt_reg` 槽 invalid；release 见到 TAKEN 不再 free。即使未来调换顺序，release 跳过 TAKEN、由 cleanup 负责，仍不 double free。
- **重复 release 幂等**：第一次把 FREE/RETIRED 置 EMPTY/free；第二次只见 EMPTY/TAKEN，不再 free。TAKEN 元数据保持原 page 到驱动映像卸载（不 dereference）。
- `release()` 必在消费者/核心线程已停后（现有保护：DriverUnload 先关入口/停核心；失败回滚 `yghv_entry_rollback` 已 reap 且 liveNow==0 才拆）；不在 island 调用。

### 3.5 head tag 回绕与 slot gen 回绕

- **head tag（54 位）**：`tag` 从 1 起，每次成功 head CAS 后 +1；**永不允许发布 tag 0**。当某次 push/pop 读到的当前 `tag >= YGHV_NPT_RES_TAG_MAX` 时：
  - `take`：不解栈、不改 head、返回 NULL（调用方按池空/不足拒绝并 `g_npt_split_refusals++`）；`tag_wrap_stops++`。
  - `give_back`：已通过 owner 校验并赢 `RETURNING` 的槽不能发布回栈（否则需 tag 回绕）；将其置 `RETIRED`、置 pending 位，返回 `GB_RETIRED`，由 PASSIVE 回收。`tag_wrap_stops++`。
  - `topup`：新分配页尚未发布，直接 `MmFreeContiguousMemory(p)`（PASSIVE 合法）、槽恢复 EMPTY，停止本轮扫描；`tag_wrap_stops++`。
  - 结果：回绕点**fail-closed**，池不再接受新 take/push 直到下一次驱动重新 `init`（tag 重置为 1）；不会出现 tag 0 的 ABA 等价窗口，也不会在岛内 free。ABA 需要 head 在两次 CAS 间回到完全相同的 (idx,tag)；tag 单调 54 位保证在 2^54−1 次成功 head 变更内不可能；达到上限后按上面停用而不是回绕。
- 量级：2^54≈1.8×10^16 次成功栈变更；即使 10^7 次/秒也约 57 年连续运行，超出单次启动生命周期；仍明确处理而不依赖“不会发生”。
- **slot gen（64 位）**：init/gen 从 0→1；topup 分配 EMPTY 时 gen++；pop 获胜 TAKEN 时 gen++；give_back 发布 FREE 时 gen++；RETIRED→EMPTY reclaim/release 时 gen++。任何一次所有权代际都不复用（64 位回绕前）。若实现需显式检测 `gen==UINT64_MAX`：fail-closed 拒绝 take/give_back（不递增回绕），计入 `bad_head`；正常寿命不可达。
- 模型用 `tag_max=3` 的定向测试验证：到顶后 take 返回 None、give_back 返回 RETIRED 且未把 tag 置 0、topup abort 并释放新页；定向 ABA 测试验证同 idx 重新压栈时 tag 不同使旧 CAS 失败（`aba_rejections=1`）。

## 4. `free_count` 语义（gauge，不承担安全性）

- `npt_reserve_free_count()` 返回 `g_npt_res.free_gauge` 的原子读（可 clamp 到 0..CAP 做展示；内部比较用未 clamp 原值）。它只是**近似栈深度 gauge**：push 成功 CAS 后 `InterlockedIncrement`，pop 成功 CAS 后 `InterlockedDecrement`，init 设已分配数，release 置 0。
- **并发瞬态**：CAS 线性化点与 gauge 更新不是同一原子操作。例如 push 赢得 head CAS 后线程被抢占未 `++`，此时 pop 可立即弹出该槽并 `--`，于是 gauge 可能短暂比真实深度小 1（甚至为负）；反向 push 完成但尚未 `++` 时读 gauge 可能小 1。任何时刻精确值只由 head 栈遍历 + 槽 state 得出；gauge 不用于越界保护、下标、所有权判定、空栈判定（take 只信 head==NIL）或 release 决策。
- **唯一用途**：`topup` 的低水位启发式（`if have < YGHV_NPT_RES_LOW(64)` 才扫描 EMPTY 槽补页）、诊断 trace（`npt: reserve pages left`）。gauge 偏小可能让 topup 多做一次扫描（安全：只处理 EMPTY，不覆盖）；偏大可能让一次 topup 跳过，下一次调用/低水位恢复再补；不会破坏一页一所有者或计数正确性。
- `topup/reclaim/release` 完成后的稳定态（无并发）gauge 精确等于 `state==FREE` 槽数 = 可达栈深。离线模型在每个 quiescent 点断言 `gauge == FREE slots == reachable depth`，随机/穷举均通过（模型只在稳定点断言，不把瞬态当错误）。
- 保留可观测接口：`npt_reserve_refill_count()`→`refills`；`npt_reserve_refill_fail_count()`→`refill_fail`；`npt_reserve_busy_skip_count()`→`busy_skips`；新增诊断可按需暴露 `retired_count/reclaimed_count/give_rejected/tag_wrap_stops/bad_head`（不改变现有 ABI/符号）。

## 5. 并发要点逐项论证

1. **push 在 CAS 成功前对槽独占写**：`topup` 只选 EMPTY（单 topup 串行 + 无人竞争 EMPTY）；`give_back` 先 CAS `TAKEN→RETURNING` 排他认领，只有赢家写 `next/gen/state`。在 head CAS 成功前该槽不能被 take 访问（head 尚未包含），故 `next`/`page` 写入无数据竞争；CAS 是成功发布屏障。
2. **pop 获胜后置 TAKEN 并 gen++**：take 读 head 快照、校验栈顶 FREE、读 next、以完整 `(idx,tag)` CAS 替换 head 为 `(next,tag+1)`；仅 CAS 赢家把槽从栈摘除，随后独占写 gen++、state=TAKEN，再以该 gen 构造句柄返回。CAS 输家（含同 idx 的旧快照因 tag 变化）重读重试。
3. **give_back 校验 TAKEN + gen 匹配**：要求 idx 合法、page 与槽一致、state==TAKEN、gen==handle.gen；再 CAS `TAKEN→RETURNING` 防并发 double。成功后 gen++（push 也增代际），写 next=旧 head idx，CAS head 发布 `(idx,tag+1)`；成功 gauge++ 返回 OK。
4. **双重/过期/伪造归还拒绝**：任何校验不匹配（含第二次归还：第一次已把槽置 FREE/RETURNING 或 gen 变化；过期 gen：槽被重新 take/topup 后 gen 更大；错误 page/idx/null）**直接返回 REJECTED，不写槽、不 free、不改 pending**。模型 double concurrent 得恰好一 OK 一 REJECTED；过期 gen 后原 handle 被拒且当前 holder 不受影响。
5. **RETIRED 与 reclaim**：仅在 owner 排他认领后异常/tag 回绕时置 RETIRED（状态迁移 + 置 pending 位）；不在 island free。`reclaim_retired` 仅 PASSIVE（topup 开头、release 开头），只处理 `state==RETIRED` 的 pending 位：先摘 page→置 NULL→`MmFreeContiguousMemory`→gen++→state=EMPTY→清 bit。若 bit 对应非 RETIRED 陈旧状态只清 bit 不 free；新 retire 在 reclaim 快照之后发生则 bit 仍在，下一次 topup/release 回收（无丢失）。
6. **topup vs pop/push**：topup 不读 free 计数作下标；只扫描 `state==EMPTY` 的槽，独占写后 CAS 压新 slot。take/pop 只动 head + 其弹出槽的 gen/state；give_back 只动已 TAKEN 的槽；三者对同一槽的合法状态集合互斥（EMPTY vs FREE-head vs TAKEN/RETURNING），因此 topup 不会覆盖并发 pop/push 的槽，反之亦然。CAS head 冲突只会使一方重试/稍后由下一次 topup 补足；无计数漂移导致的“假页/空槽”。
7. **release**：停用后 PASSIVE 遍历槽：只 free FREE/RETIRED；TAKEN 留给 `npt_cleanup`；EMPTY 无页；幂等；清理 pending/head/gauge。
8. **岛内约束**：take/give_back 成功/拒绝路径仅内存 load/store 与 `Interlocked*`（CAS/Or/Exchange/Increment），无自旋等待、无睡眠、无分配、无 `MmFreeContiguousMemory`；take 的 CAS 重试是无等待 lock-free（单线程无饥饿假设下），失败不阻塞其他线程进展。retired 位图置位 `InterlockedOr64` 在岛内安全；真正 free 只在 PASSIVE reclaim/release/topup 失败 abort。

### 5.1 retired 队列/位图容量上限与满时处理

采用 512 位固定位图而非链表/动态数组：容量 = `YGHV_NPT_RES_SLOTS=512`，与槽数一一对应；**任何时刻 RETIRED 槽数 ≤512**。合法 `give_back` 只能把仍为 TAKEN 的唯一槽置 RETIRED，该槽的位不可能已置（已置只可能来自同一槽先前 RETIRED 未被回收，此时 state 非 TAKEN，校验阶段已 REJECTED）。因此合法入队不会溢出；若 `InterlockedOr64` 发现位已置（说明双重退休/元数据损坏），`retired_full++`，仍保持槽 RETIRED、不 free、不丢页，等待 PASSIVE reclaim 按槽状态回收。满状态（512 位全置）意味着全部槽 RETIRED、无 TAKEN 可用于新归还、无 EMPTY 供 topup；下一次 `topup/release` 的 reclaim 清空后恢复，不需阻塞。模型 `retired pending set full(CAP=3)` 覆盖“全退休→take None→topup 全 SKIP→reclaim 全释放”。

## 6. 待修改点与集成（供后续实现；本任务不改源码）

| 位置（当前基线） | 计划改动 | 说明 |
|---|---|---|
| `hv/arch/npt_core.c:92-130` reserve 常量/结构/init/free_count | 替换为 §3 结构、`init` 预填栈、gauge getter | 保留 `npt_reserve_free_count/init/release/topup` 对外签名（`hv/common/npt.h:116-123`） |
| `hv/arch/npt_core.c:152-222` topup/release/count getters | 用 §3 topup/reclaim/release 实现；保留 refills/refill_fail/busy_skips getters | 新增内部 `reclaim_retired`；topup 只在 PASSIVE（`control_device.c:5406` 调用点不变，须确认仅 PASSIVE/非 island）；release 调用点 `main.c:5099`、`:5500` 不变 |
| `hv/arch/npt_core.c:225-263` take/give_back | 换成句柄版 take + 校验/claim/push/retire 的 give_back；删除 give_back 中 `MmFreeContiguousMemory` | 旧 `g_npt_res_va/g_npt_res_free/g_npt_res_busy` 移除或映射到新结构；不要再保留旧计数写法 |
| `hv/arch/npt_core.c:694-728` `npt_split_4k_safe` | 保持函数签名与拒绝码/计数：`npt_res_handle_t h; pt=npt_reserve_take(&h); if(!pt){refusals++; return STATUS_INSUFFICIENT_RESOURCES;} if(!npt_split_fill(...)){ npt_reserve_give_back(&h); refusals++; return STATUS_INSUFFICIENT_RESOURCES;}` | 注册表无 room 分支（`:712-716`）保持原样；成功 split 后 handle 生命周期见下 |
| 测试/门禁 | 在模型上跑 `m4/reserve_model.py`；实现后静态检查 island 可达集不再含 `MmFreeContiguousMemory`（irql/island_alloc/island_write checkers） | 只读设计阶段不改 checker |

### 6.1 集成注意（merge / pt_reg 句柄传递）

- 当前 `npt_pt_reg_t` 只有 `{pa,va}`（`npt.h:52`）。`npt_split_4k_safe` 成功返回后，TAKEN 句柄没有持久保存；`npt_merge_4kb_to_2mb`（`npt_core.c:558-656`）仍直接 `MmFreeContiguousMemory(pt)`（`:654`），cleanup 的 PD walk 也直接 free PT。若只替换 reserve 而不改 merge/cleanup：merge 后槽仍是 TAKEN 但 page 已 free；release 按契约跳过 TAKEN（不会 double free），但该槽永久不可回收（每次 merge 泄漏一个 reserve 槽位，且元数据 page 悬垂不再使用）。**建议同批实现把 `npt_res_handle_t`（或 `idx+gen+page`）存入 `npt_pt_reg_t`**（`npt.h:52` 小扩展），merge 改为校验并 `npt_reserve_give_back`/显式 retire 路径（PASSIVE? merge 可在? 若 merge 在 island 则只能 give_back/retire，不能 free）；cleanup 处理 TAKEN 时标记/释放由 cleanup 负责并同步槽状态，避免悬垂 TAKEN。此属 ARCH-01a 实现集成决策：**最低限度本步必须保留 release 跳过 TAKEN 的安全行为，不得让 merge 后的悬垂 TAKEN 被 release 二次 free**。
- 反过来若 merge 仍直接 free，release 仍安全（skip TAKEN），但池容量会随 merge 缩水；应作为已知限制/后续 ARCH-01c 回收项记录，不能宣称“所有槽可回收”。
- `npt_reserve_topup` 调用点当前 `control_device.c:5406`；实现时确认该上下文是 PASSIVE（原注释 9.678 说明是 IOCTL entry PASSIVE）。不可从 VMEXIT/dispatch 调用 topup/reclaim/release（`island_alloc_check` 会拦住 MmAllocate/Free）。
- 符号导出：`g_npt_res` 内部 static；新计数器若需要 trace 可加 `npt_reserve_*_count` getter 并在 `main.c` reserve trace 打印；不改既有 trace 字段名/ABI。

## 7. 离线模型设计与运行结果

模型文件：`plans/architecture-improvement/m4/reserve_model.py`；运行输出存档：`plans/architecture-improvement/m4/reserve_model_output.txt`（Python 3.12.10，运行 `python plans/architecture-improvement/m4/reserve_model.py`，EXIT 0，约 2.5 s）。

### 7.1 模型结构

- **旧协议回归**：导入未改动的 `m2/npt_model.py` checker，重跑五组交错；要求 `topup vs take` 与 `give vs topup` 仍各抓出 1 个反例，其余 0。
- **新协议模型**：`Pool` 对应 §3：head 用 4-bit 槽索引 + 60-bit tag（模型 CAP≤3；真实 10-bit idx +54-bit tag 形状同构；tag_max 可配小值测试回绕）、每槽 `page/state/gen/next`、`gauge`、`pending` 位图集合、`Handle`。所有 push/pop/give_back/topup/reclaim 用 Python generator 在每个原子步骤 yield 作为调度点；CAS head 校验完整 `(idx,tag)`。
- **不变量（quiescent）**：
  1. 可达栈无环、所有节点 idx 合法且 `state==FREE`、`next` 合法；`set(可达)==set(FREE 槽)`；`gauge==reachable depth==FREE 槽数`；
  2. 一页一所有者：active pages（created−freed）与 FREE/TAKEN/RETIRED 槽的 page 集合完全相等；无重复 page；freed page 不再被任何槽引用；
  3. held handles 与 TAKEN 槽 1:1，page/gen 精确匹配；无重复 handle；
  4. pending 位图集合 == `state==RETIRED` 槽集合，大小≤CAP；无滞留 RETURNING；
  5. 每次 `_free_page` 断言 page 在 created 且未 freed（任何 double free 会立刻抛错）。
- 说明：push 在 CAS 成功前可能把“尚未发布”的槽标为 FREE；模型只在操作全部返回后的稳定点评不变量（与设计“gauge/深度精确仅 stable point”一致），在操作进行中的每步仍保证无双重所有权/无释放他人页/无陈旧接受。

### 7.2 旧协议反例回归（原 checker 输出）

```text
== legacy old-protocol counterexample regression (m2/npt_model.py unchanged checker) ==
[old] topup vs take: terminal outcomes=5 states=94 violations=1
   COUNTEREXAMPLE: ['free(4) != non-empty slots(3)'] final slots= ('A', None, 'new@11-2', 'new@12-3') free= 4
      T1(topup): topup: CAS busy 0->1
      T2(take): take: free-- ->1, n=1
      T1(topup): topup: have=free=1
      T1(topup): topup: i=1
      T1(topup): topup: slots[1]=new; free++ ->2
      T1(topup): topup: next i=2
      T1(topup): topup: slots[2]=new; free++ ->3
      T1(topup): topup: next i=3
      T1(topup): topup: slots[3]=new; free++ ->4
      T1(topup): topup: loop end
      T1(topup): topup: busy=0 (returns)
      T2(take): take: n=1
      T2(take): take: got slots[1]=new@10-1
[old] give vs topup: terminal outcomes=5 states=51 violations=1
   COUNTEREXAMPLE: ['free(4) != non-empty slots(3)'] final slots= ('A', 'B', 'new@20-2', None) free= 4
      T2(topup): topup: CAS busy 0->1
      T2(topup): topup: have=free=2
      T1(give): give: free++ ->3, n=2
      T1(give): give: slots[2]=X
      T2(topup): topup: i=2
      T2(topup): topup: slots[2]=new; free++ ->4
      T2(topup): topup: loop end
      T2(topup): topup: busy=0 (returns)
```
（旧模型五组总结果：topup vs take / give vs topup 各 violations=1；take vs take 2/25/0、topup vs topup 2/39/0、give vs take 4/22/0；与 M2 报告一致。）

### 7.3 新协议穷举/定向/随机结果

```text
== exhaustive small-CAP concurrent interleavings (candidate protocol) ==
[exhaustive] take_vs_take(CAP=1): terminals=42 distinct_results=2 nodes=127 incomplete_depth=0 capped=False violations=0
[exhaustive] take_vs_take(CAP=2): terminals=82 distinct_results=2 nodes=311 incomplete_depth=0 capped=False violations=0
[exhaustive] take_x3_empty(CAP=2): terminals=41454 distinct_results=6 nodes=117787 incomplete_depth=0 capped=False violations=0
[exhaustive] pop_vs_topup(CAP=2): terminals=80 distinct_results=2 nodes=301 incomplete_depth=0 capped=False violations=0
[exhaustive] give_vs_topup(CAP=2): terminals=126 distinct_results=1 nodes=531 incomplete_depth=0 capped=False violations=0
[exhaustive] give_vs_take(CAP=2): terminals=141 distinct_results=2 nodes=536 incomplete_depth=0 capped=False violations=0
[exhaustive] double_give_same_handle(CAP=2): terminals=92 distinct_results=2 nodes=309 incomplete_depth=0 capped=False violations=0
[exhaustive] retire_vs_reclaim(CAP=2): terminals=15 distinct_results=1 nodes=65 incomplete_depth=0 capped=False violations=0
== sequential API contracts, empty pool, retired-full and release ==
[contract] empty->None, unique pages, double/stale/bad handle rejected: PASS
           counters: {"give_ok": 1, "give_rejected": 6, "take_empty": 1, "take_ok": 3}
[contract] topup only EMPTY; skips FREE/TAKEN/RETIRED: PASS
[contract] retired pending set full(CAP=3) then reclaim all: PASS
[contract] release frees FREE+RETIRED, leaves TAKEN for cleanup, idempotent: PASS
== directed head-tag ABA and tag-wrap fail-closed tests ==
[ABA] old-head idx=1 tag=1 vs current idx=1 tag=3; CAS rejected=1, stale handle rejected, final gen=4: PASS
[wrap] tag_max reached: take refused, give_back RETIRED, topup abort+freed, no head tag wrapped to 0: PASS
== random interleaving stress (CAP=3, rounds=2500, seed=20261220) ==
[stress] rounds=2500 ops=4650 errors=0
[stress] counters={"aba_rejections": 1, "anomalies": 0, "give_cas_retry": 35, "give_claims": 968, "give_freed_state": 0, "give_ok": 710, "give_reject_state": 251, "give_rejected": 524, "head_cas_ok": 1938, "reclaim_stale_bits": 0, "reclaimed": 258, "release_freed_free": 0, "release_freed_retired": 0, "release_left_taken": 0, "retired": 258, "tag_wrap_give_retire": 0, "tag_wrap_refusals": 0, "tag_wrap_topup_abort": 0, "take_cas_retry": 129, "take_empty": 1695, "take_ok": 970, "topup_cas_retry": 20, "topup_ok": 258, "topup_skipped": 0}
[stress] overlap_rounds={"double_give": 256, "give_take": 675, "give_topup": 102, "reclaim": 235, "retire": 258, "take_topup": 178}
RESULT: ALL CHECKS PASSED
```

**覆盖映射验收**：
| 要求 | 证据 |
|---|---|
| 一页一所有者 / 无重复槽 | 所有穷举/随机 quiescent `check_invariants`（active pages==槽 page 集、无 dup、freed 不复用）；模型 `_free_page` double-free 断言 |
| 可达栈深==FREE 槽 / 无环 | `check_invariants` 遍历 head 检测环并比对 FREE 集合与 gauge；take_x3 cap2 41454 终态全部 0 违规 |
| 双重 give_back 拒绝 | `double_give_same_handle` 全部终态 [OK,REJECTED]；sequential double 拒绝；stress double_give=256 轮均一 OK 一拒 |
| 过期 gen 拒绝 | sequential take→give→take→旧 handle 拒；directed ABA 后 h2.give 拒；stress give_stale 混合 gen-1/page 错误均 REJECTED |
| 池空返回 NULL | take_vs_take cap1 一胜一 None；take_x3 cap2 两 handle 一 None；sequential 第三次 take None |
| topup vs pop/push 并发 | exhaustive `pop_vs_topup`、`give_vs_topup`、`give_vs_take` 全程交错 0 违规；stress overlap take_topup=178、give_topup=102、give_take=675 |
| head tag 防 ABA | directed：旧快照 head(slot1,tag1) 暂停，slot1 pop 后重 push 使 head(slot1,tag3)，旧 CAS 被 tag 拒绝 `aba_rejections=1`，旧 handle 亦拒；stress 也发生 1 次 tag 拒绝 0 违规 |
| 旧协议两个反例回归 | m2/npt_model.py checker topup-vs-take、give-vs-topup 各 violations=1；见 §7.2 |
| tag 回绕/容量 | directed wrap：tag_max 时 take None/give RETIRED/topup abort，无 tag=0；retired 位图满（CAP=3 全 retired）→ take None/topup 全 SKIP→reclaim 全释放 |

## 8. 边界、限制与回退点

- **模型抽象限制**：模型是单核顺序化原子步骤交错（scheduler 切换），不模拟弱内存重排/真实多核同时执行/编译器优化；C 设计依赖 Windows x64 `Interlocked*` 全屏障语义。真实并发 cache/TLB、IRQL/island 约束由后续实现静态门禁（island_alloc/write、irql_contract/passive_api）与实机审批验证；本任务未修改驱动、未构建、未上机。
- **模型 CAP=1..3 小状态**：穷举分支数有限（最大 41454 终态/117k 节点），随机 stress CAP=3 4650 操作；不等价于任意 CAP/任意线程穷举证明，但与 M2 反例回归共同满足 ARCH-01a 设计门槛；registry/PDE 发布顺序与读者代际回收属 ARCH-01b/01c，不在本模型范围。
- **未实测性能**：CAS 重试、gauge 原子争用、retired 位图扫描（每 PASSIVE topup/release 扫 8×64bit）与旧 busy 计数相比的开销未实机测量；设计确保不进入 hot VMEXIT 岛内（仅 take/give_back 可能在岛内，均无锁 CAS）。
- **Merge/cleanup 集成未完成**（见 §6.1）：若实现只做 reserve 栈而保留 merge direct free，槽永久 TAKEN/池容量缩小但 release 安全；建议同批把 handle 存入 `pt_reg` 让 merge/cleanup 走校验归还/退休。此为后续实现范围，需在实现报告明确是否处理。
- **不引入旧接口破坏**：`npt_reserve_free_count/init/release/topup` 符号/返回类型保留；`npt_reserve_topup` 仍 PASSIVE-only、refill 计数沿用；`npt_split_4k_safe` 签名/拒绝码/refusal 计数保持；`npt.h` 导出不删（新增 getter 可选）。
- **回退点**：设计阶段不改源码；实现阶段仅改 `hv/arch/npt_core.c`（+可选 `hv/common/npt.h` `npt_pt_reg_t` 小扩展）；备份当前工作树 `npt_core.c`/`npt.h` 并保留本设计/模型；若实现触发岛内门禁或实机问题，回到 M3 `D49DA108…` 行为（旧 reserve 协议）只需撤回 `npt_core.c` 改动与 `pt.h` 扩展；模型文件始终留在仓库外/未跟踪? 本目录 plans/m4 未跟踪，不影响默认构建。
- **本轮完成物**：`plans/architecture-improvement/m4/reserve_model.py`、`m4/reserve_model_output.txt`、本报告。未修改任何驱动源码/构建/记录/设备。
