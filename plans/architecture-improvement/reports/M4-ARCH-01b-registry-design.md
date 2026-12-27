# M4 ARCH-01b 设计规格：registry 槽所有权、PDE 发布顺序与同 PDE 写者串行

- 日期：2026-12-20（本地）
- 角色：fi-designer（设计/离线模型；**只读源码，未改驱动**）
- 证据类别：静态源码核对 + 离线模型（Python 3.12.10）；无实现/构建/实机证据
- 输出：本报告；`plans/architecture-improvement/m4/registry_model.py`；`m4/registry_model_output.txt`
- 依据：`plans/architecture-improvement/README.md` M4 节（ARCH-01b/01c 顺序）、`m2/ARCH-01-npt-ownership.md §4-§7`、`m2/registry_epoch_model.py`、`m4/reserve_model.py`、`reports/M4-ARCH-01a-reserve-{design,impl,review}.md`、当前 `YuanGuardHV/hv/arch/npt_core.c:92-557`（ARCH-01a reserve）、`:574-690`（registry）、`:756-1035`（split/merge）、`:1181-1228`（cleanup）、`hv/common/npt.h`。

## 1. 范围与结论摘要

**ARCH-01b 目标（本轮设计不改驱动）**：

1. registry 槽并发安全：以 64 位控制字 `(seq<<3)|state` 的原子 CAS 认领空槽、私有写 `{pa,va,handle}`、原子发布 `READY`，消除线性扫描+`pt_reg_count++` 的覆盖/丢失；`npt_get_pt` 以稳定槽快照+PDE 复查实现 fail-closed 查找。
2. 发布顺序：`take/alloc handle → 填私有 PT → registry 槽占位并发布 READY → 最后以 PDE 64 位值 CAS 写 small 发布 → READY→LEASED`；失败回滚顺序：`恢复/保持 saved PDE → registry READY→RETIRING→EMPTY（清字段）→ give_back handle（ARCH-01a 代际校验；PASSIVE alloc 页直接释放）`。
3. 同 PDE/2MB 区域写者串行：不引入会自旋/阻塞的 per-region 锁；**用 PDE 当前 64 位值的 CAS 作为线性化写者闸门**。split 仅在 large 上做 `large(value)→small(pt)` CAS；merge 仅在 small 上做 `small(pt)→large(value)` CAS；CAS 失败方重读 PDE，目标已达成则成功返回自身清理，值变化则**有界重试**，耗尽则回滚并拒绝计数。失败方从不覆盖赢家的 PT/registry/释放赢家的页。
4. merge 边界：01b **保留** `npt_merge_4kb_to_2mb` 的直接 `MmFreeContiguousMemory(pt)` 时机（仍 PASSIVE、非岛内），但同 PDE CAS 串行化 merge-vs-merge/split-vs-merge，并在 PDE 变 large 后使 registry 失效；同时把 reserve 句柄（index/gen/page 与 origin）存入 registry 槽，供 ARCH-01c 接管 deferred retire/free。剩余 reader/lookup-returned-VA 与 merge free 的 UAF 窗口、leaf-writer vs merge 校验竞争明确列为 **ARCH-01c**（§8），不在 01b 宣称解决。
5. 接口/拒绝码/计数不变：`npt_split_4k_safe`、`npt_split_2mb_to_4kb`、`npt_merge_4kb_to_2mb`、`npt_map_page`、`npt_cleanup`、`npt_pt_reg_stats` 等签名不变；`STATUS_INSUFFICIENT_RESOURCES`/`STATUS_NOT_FOUND`/`STATUS_INVALID_PARAMETER`/`STATUS_SUCCESS` 语义保持；`g_npt_split_refusals`、`g_npt_pt_reg_full`、`g_npt_pt_miss` 继续可观测，新增诊断计数不替换旧计数。
6. 岛内约束：`npt_split_4k_safe` 路径（经 reserve）只做内存 load/store 与 `Interlocked*`（64 位 CAS/Exchange），无分配、无 free、无阻塞/等待、无新 MM 翻译调用；`npt_get_pt` 读者同（固定扫描 CAP + 有界重试）。`npt_split_2mb_to_4kb`、`npt_reserve_topup/reclaim/release`、旧 merge 的 `MmFreeContiguousMemory` 保持 PASSIVE-only（现有调用点/静态门禁）。

**模型结论（§9）**：旧协议 4 类反例全部被 checker 抓住；新协议 7 组小状态穷举交错 0 violations、随机 1500 轮/2987 ops errors=0；并定向展示 01c 残留（reader 已取得 VA 后 merge 直接 free → dangling），与范围声明一致。

## 2. 当前源码缺陷（只读核对，行号为当前工作树）

### 2.1 registry 槽位并发（`npt_core.c:574-690`、`npt.h:52-61`）

- `npt_pt_reg_t { uint64_t pa; npt_entry_t *va; } pt_reg[256]; uint32_t pt_reg_count;`：`pa=0 && va==NULL` 表示空槽。
- `npt_reg_pt`（`:642-654`）先线性扫描 `[0,pt_reg_count)` 找空槽，然后普通写 `pa`、再写 `va`；无可复用槽时用 `pt_reg_count` 作下标追加并 `pt_reg_count++`——**扫描/比较/写入/计数全非原子**。两个线程可同时选中同一空槽/同一追加下标，后写者覆盖先写者（先成功登记丢失），或 `count++` 丢失；`npt_get_pt` 线性扫描时也可能读到半写 `(pa,va)` 对。
- `npt_reg_has_room`（`:677-682`）先查后分配存在 TOCTOU（注释已承认）；`npt_reg_pt` 失败才真正报 0。失败计数 `g_npt_pt_reg_full` 在 `:665`；`npt_pt_reg_stats`（`:684-690`）返回 `pt_reg_count` 高水位/256/dropped/miss。
- `npt_get_pt`（`:574-600`）：先取 PDE，再按 PDE pfn<<12 得 `pt_pa`，线性扫描 `pt_reg_count` 找 `pa` 返回 `va`；找不到递增 `g_npt_pt_miss` 返回 NULL（无 `MmGetVirtualForPhysical` 回退）。

### 2.2 发布顺序（`npt_core.c:767-825`、`:843-851`）

- `npt_split_fill`（`:767-795`）：读 `saved=pd[p1].all` → 用 saved 填 512 个 PT 叶 → **先普通写 `pd[p1].all = pt_pa|NPT_4K_PAGE_FLAGS`**（`:785`）→ 再 `npt_reg_pt(m, pd[p1].pfn<<12, pt)`（`:786`）。失败时恢复 `pd[p1].all=saved`（`:791`）。
- 安全假设 `:787-790` 写“guest 未观察中间态，因为编辑期间无退出交错”——仅覆盖单线程/无并发；并发核/其他 PASSIVE/IOCTL 线程可看到 PDE 已 small 但 registry 尚未登记，使 `npt_get_pt` 返回 NULL（`g_npt_pt_miss++`），或并行 split/merge 直接覆盖。
- `npt_split_2mb_to_4kb`（`:797-826`）：`npt_reg_has_room` 预检 → `npt_alloc_table()` 分配 → 调 `npt_split_fill`；失败由 `:821-824` free PT。`npt_split_4k_safe`（`:993-1031`）：预检 → `npt_reserve_take(&h)` → 调同一 `npt_split_fill`；失败 `(void)npt_reserve_give_back(&h)` 并 `g_npt_split_refusals++`。两条 split 入口共用“先 PDE 后注册”路径。

### 2.3 同 PDE 写者无串行（`:857-955` 与两条 split）

- 两个 `npt_split_4k_safe` 同区域并发：都先读 `pd[p1].large_page==1`，各自从 reserve 取 PT/填表，随后各自普通写 `pd[p1].all`——后者覆盖前者，前者 PT 仍登记在 registry/PDE 不再引用（孤儿/容量泄损）。
- `npt_split_2mb_to_4kb` 与 `npt_split_4k_safe` 同区域并发同样互踩；`npt_merge_4kb_to_2mb` 与 split 同区域并发：merge 在 small 上校验叶/取 PT，split 只在 large 上动作，但 merge 普通写 large、split 普通写 small 可交错丢失；两个 merge 可同时捕获同一 PT/槽并各自 `pd[p1].all=large`、清槽、`MmFreeContiguousMemory(pt)` → 双释放。
- `npt_merge_4kb_to_2mb`（`:857-955`）：读 PDE small → 校验 512 leaf → `pt_pa`→按 registry 查 `pt` → 普通写 PDE large（`:946`）→ 清 `pt_reg[slot].pa/va`（`:950-951`）→ 直接 `MmFreeContiguousMemory(pt)`（`:953`）。该函数未改（只读）；01b 设计需给它加同 PDE CAS 并改用 registry 原子失效。

### 2.4 与 ARCH-01a 的接口事实

- `npt_reserve_take(YGHV_NPT_RES_HANDLE*)` / `npt_reserve_give_back(const HANDLE*)` 在 `npt_core.c:259-396`；handle 定义 `:200-204` 只有 `{page,idx,gen}`，**不含物理地址**。
- `npt_split_4k_safe` 当前在写 PDE 后依靠 `pd[p1].pfn<<12` 得到 PT PA 再登记；改成“注册先行”时必须在 PDE 发布前知道 PT PA。岛内路径不能新引入 `MmGetPhysicalAddress(pt)` 这类可能触碰 MM 的翻译调用（ARCH-02/岛内约束）；设计须使用 PASSIVE 预存 PA（§5.1）。
- `npt_merge_4kb_to_2mb` / `npt_cleanup` 仍直接 free PT（01a 已记为 ARCH-01c/后续 handle 集成）；01b 把 reserve handle 存入 registry 槽为 01c 铺路。

## 3. 新数据结构与 64 位控制字

### 3.1 状态/控制字

```c
#define YGHV_NPT_REG_STATE_BITS   3u
#define YGHV_NPT_REG_STATE_MASK   0x7ULL
#define YGHV_NPT_REG_SEQ_MAX      ((1ULL << (64u - YGHV_NPT_REG_STATE_BITS)) - 1ULL) /* 61位 */

typedef enum {
    YGHV_NPT_REG_EMPTY    = 0,  /* 空槽，可被 CAS 认领 */
    YGHV_NPT_REG_RESERVED = 1,  /* 已原子认领；owner 私有写 pa/va/handle，对读者不可见 */
    YGHV_NPT_REG_READY    = 2,  /* 字段已发布；可由 lookup 返回（PDE 写入前无读者通过 PDE 看到） */
    YGHV_NPT_REG_LEASED   = 3,  /* PDE CAS 已发布 small；槽/页归该 2MB 区域所有 */
    YGHV_NPT_REG_RETIRING = 4,  /* 失效过渡：owner 取走字段并清除；对读者不可见，不参与 lookup */
} YGHV_NPT_REG_STATE;

static __forceinline uint64_t yghv_reg_ctl(uint64_t seq, uint32_t state) {
    return (seq << YGHV_NPT_REG_STATE_BITS) | ((uint64_t)state & YGHV_NPT_REG_STATE_MASK);
}
static __forceinline uint32_t yghv_reg_state(uint64_t c) { return (uint32_t)(c & YGHV_NPT_REG_STATE_MASK); }
static __forceinline uint64_t yghv_reg_seq(uint64_t c)   { return c >> YGHV_NPT_REG_STATE_BITS; }

/* 把 ARCH-01a handle 类型提升到 npt.h，或在此平铺字段；下面用 handle 字段表达。 */
typedef struct _YGHV_NPT_PT_REG {
    volatile LONG64 ctl;            /* 必须 8 字节对齐；所有状态迁移用 Interlocked*64 */
    volatile ULONG64 pa;            /* PT 物理地址（4KB 对齐） */
    npt_entry_t * volatile va;      /* PT 虚拟地址（已缓存映射，非 MmGetVirtualForPhysical） */
    volatile LONG res_valid;        /* 1=来自 ARCH-01a reserve；0=PASSIVE npt_alloc_table */
    YGHV_NPT_RES_HANDLE res;        /* res_valid==1 时的 {page,idx,gen}；01c merge/cleanup 用 */
} YGHV_NPT_PT_REG_T;

typedef struct {
    ...
    npt_pt_reg_t pt_reg[NPT_PT_REG_CAP];  /* CAP 仍为 256 */
    volatile LONG pt_reg_count;           /* 现在为高水位原子快照（stats count_out） */
} npt_mgr_t;
_Static_assert(sizeof(((YGHV_NPT_PT_REG_T *)0)->ctl) == 8, "reg ctl must be 8 bytes");
_Static_assert(FIELD_OFFSET(YGHV_NPT_PT_REG_T, ctl) % 8 == 0, "reg ctl must be 8-byte aligned");
```

- 控制字低 3 位状态、高 61 位单调序列号 `seq`；**每次状态迁移 seq+1**。合法序列状态：`EMPTY→RESERVED→READY→LEASED→RETIRING→EMPTY`；失败回滚 `READY→RETIRING→EMPTY`（同样经 RETIRING，先清字段再置 EMPTY，避免字段清理竞争）。
- 字段 `{pa,va,res}` 仅在 `RESERVED` 期间由唯一 owner 写；对读者只在 `READY`/`LEASED` 且 `ctl` 两次快照一致时读取。`RESERVED/RETIRING/EMPTY` 均不参与 lookup。
- `seq` 61 位（约 2.3e18 次状态迁移）不回绕：若 `seq == SEQ_MAX`，claim 拒绝并 `g_npt_reg_seq_bad++`，已有槽在失效后不得回 EMPTY 重用（置 RETIRING 保留或标死，记录计数），不发布错误控制字。实际寿命不可达。
- `pt_reg_count` 保留为 stats 高水位快照：claim 成功后按 `max(old,idx+1)` 原子 CAS 更新（序列在 READY 发布前完成）；所有正确性扫描用固定 `0..NPT_PT_REG_CAP-1`，不依赖 `pt_reg_count` 是否瞬时准确。`npt_pt_reg_stats count_out` 语义仍为高水位（复用槽不增加，新 idx 可能增加）。
- 内存成本：每槽由 16B 增至约 56B（256 槽约 14KB/manager；`g_npt`/`g_npt_alt` 各一份），比原 `pt_reg` 增加约 10KB/manager，可接受；如有严格静态大小检查，可在报告中更新 map/size 预期。

### 3.2 registry 原语（全部 static，除现有公开函数外不改接口）

```c
/* 1) 认领空槽：原子 CAS EMPTY->RESERVED；字段私有写；READY 发布。 */
static int npt_reg_claim(npt_mgr_t *m, uint64_t pa, npt_entry_t *va,
                         const YGHV_NPT_RES_HANDLE *h, int has_handle,
                         uint32_t *out_idx, uint64_t *out_ready_ctl) {
    uint32_t i;
    for (i = 0; i < NPT_PT_REG_CAP; i++) {
        LONG64 c = InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        uint64_t seq; LONG64 rdy;
        if (yghv_reg_state((uint64_t)c) != YGHV_NPT_REG_EMPTY) continue;
        seq = yghv_reg_seq((uint64_t)c);
        if (seq >= YGHV_NPT_REG_SEQ_MAX) { InterlockedIncrement64(&g_npt_reg_seq_bad); continue; }
        rdy = (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RESERVED);
        if (InterlockedCompareExchange64(&m->pt_reg[i].ctl, rdy, c) != c) continue;
        /* winner only: private field writes BEFORE publish */
        m->pt_reg[i].pa = pa;
        m->pt_reg[i].va = va;
        m->pt_reg[i].res_valid = has_handle ? 1 : 0;
        if (has_handle) m->pt_reg[i].res = *h; else { /* zero res */ }
        npt_reg_note_highwater(m, i); /* CAS max pt_reg_count 到 i+1 */
        rdy = (LONG64)yghv_reg_ctl(seq + 2, YGHV_NPT_REG_READY);
        InterlockedExchange64(&m->pt_reg[i].ctl, rdy); /* publish READY */
        *out_idx = i; *out_ready_ctl = (uint64_t)rdy;
        return 1;
    }
    InterlockedIncrement64(&g_npt_pt_reg_full); /* 唯一权威满计数点 */
    return 0;
}

/* 2) READY->LEASED：仅在 PDE CAS 已成功发布 small 后调用。 */
static int npt_reg_commit_leased(npt_mgr_t *m, uint32_t i, uint64_t ready_ctl) {
    uint64_t seq = yghv_reg_seq(ready_ctl); LONG64 want = (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_LEASED);
    return InterlockedCompareExchange64(&m->pt_reg[i].ctl, want, (LONG64)ready_ctl) == (LONG64)ready_ctl;
}

/* 3) 回滚/失效：READY 或 LEASED -> RETIRING，取走字段，清字段，->EMPTY。
 *    只有赢得 RETIRING CAS 的线程才可清字段/free/capture handle。 */
static int npt_reg_invalidate(npt_mgr_t *m, uint32_t i, uint64_t expect_pa,
                              npt_entry_t **out_va, YGHV_NPT_RES_HANDLE *out_h, int *out_has_h) {
    for (;;) {
        LONG64 c = InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        uint32_t st = yghv_reg_state((uint64_t)c); uint64_t seq = yghv_reg_seq((uint64_t)c);
        LONG64 ret;
        if (st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) return 0;
        ret = InterlockedCompareExchange64(&m->pt_reg[i].ctl,
                (LONG64)yghv_reg_ctl(seq + 1, YGHV_NPT_REG_RETIRING), c);
        if (ret != c) continue; /* state changed: re-evaluate, do not write fields */
        break;
    }
    if (m->pt_reg[i].pa != expect_pa) { /* mismatch：仍独占 RETIRING；按异常保留/计数，不清他人页 */
        InterlockedIncrement64(&g_npt_reg_anomaly); return 0; /* slot stays RETIRING fail-closed */
    }
    *out_va = m->pt_reg[i].va; *out_has_h = m->pt_reg[i].res_valid; if (*out_has_h) *out_h = m->pt_reg[i].res;
    /* clear fields while RETIRING (readers skip it) */
    m->pt_reg[i].pa = 0; m->pt_reg[i].va = NULL; m->pt_reg[i].res_valid = 0; /* zero res */
    {
        LONG64 c = InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
        InterlockedCompareExchange64(&m->pt_reg[i].ctl,
            (LONG64)yghv_reg_ctl(yghv_reg_seq((uint64_t)c) + 1, YGHV_NPT_REG_EMPTY), c);
    }
    return 1;
}
```
- 说明：`npt_reg_invalidate` 同时用于 split 回滚（PREDICATE：PDE 未发布，无读者可见）和 merge 失效；`expect_pa` 防止误清复用槽。若 PA 不符，保持 RETIRING fail-closed（不释放、不重用，计数），避免破坏其他写者。
- `npt_reg_has_room` 改为只读快照：存在 `EMPTY` 槽返回 1，否则 0；仍是 hint，权威拒绝在 `npt_reg_claim`。调用方的预检失败仍按原逻辑 `g_npt_pt_reg_full++`（保持旧可观测语义）；真正并发抢满时由 `npt_reg_claim` 计一次。
- `npt_reg_claim` 中每个 EMPTY 槽在 yield/抢占后 CAS 失败即重新扫描；无锁等待/无睡眠。

### 3.3 读者查找 `npt_get_pt`（PDE PA → registry 稳定快照 → PDE 复查）

```c
#define YGHV_NPT_GETPT_RETRIES 4u
static npt_entry_t *npt_get_pt(npt_mgr_t *m, uint32_t p4, uint32_t p2, uint32_t p1) {
    uint32_t attempt;
    for (attempt = 0; attempt < YGHV_NPT_GETPT_RETRIES; attempt++) {
        npt_entry_t *pd = npt_get_pd(m, p4, p2);
        uint64_t pde1, pt_pa; uint32_t i; int found = 0; npt_entry_t *va = NULL; int inconsistent = 0;
        if (!pd) return NULL;
        pde1 = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
        if (!(pde1 & 1ULL) || (pde1 & (1ULL << 7))) return NULL;   /* absent/large: no PT */
        pt_pa = (pde1 & 0x000FFFFFFFFFF000ULL);
        for (i = 0; i < NPT_PT_REG_CAP; i++) {
            uint64_t c1 = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
            uint32_t st = yghv_reg_state(c1); uint64_t pa; npt_entry_t *v; uint64_t c2;
            if (st != YGHV_NPT_REG_READY && st != YGHV_NPT_REG_LEASED) continue;
            pa = m->pt_reg[i].pa; v = m->pt_reg[i].va;
            c2 = (uint64_t)InterlockedCompareExchange64(&m->pt_reg[i].ctl, 0, 0);
            if (c1 != c2) { inconsistent = 1; break; } /* 槽被并发失效/改动：重来 */
            if (pa == pt_pa && v != NULL) { found = 1; va = v; break; }
        }
        if (inconsistent) continue;
        if ((uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0) != pde1)
            continue; /* PDE 在扫描期间变了：重读重试 */
        if (found) return va;
        InterlockedIncrement64(&g_npt_pt_miss);
        return NULL; /* PDE 未变且无 READY/LEASED 匹配：真实 miss，fail-closed */
    }
    InterlockedIncrement64(&g_npt_pt_miss);
    return NULL;
}
```
- 读者只接受 `READY/LEASED` 且 `ctl` 两次读相同；若槽失效（`RETIRING/EMPTY`）在读取对期间发生，`c1!=c2` 或 PDE 变化（merge 先写 large 再失效），重试或返回无 PT，绝不会把半写/已清字段当有效 VA。
- 发布顺序保证：split 先使槽 READY 再 CAS PDE small；故 PDE small 可被读者观察到时 registry 必已有匹配 READY/LEASED。merge 先 CAS PDE large 再失效槽；故 `RETIRING/EMPTY` 槽不会对应仍 small 的稳定 PDE。模型定向/穷举验证 reader `MISS`=0。
- `npt_get_pt` 重试上限 4（无等待；仅重读）。超出上限或稳定 miss：`g_npt_pt_miss++` 返回 NULL（现有 API 失败码由调用方维持：如 `STATUS_NOT_FOUND`/`npt_get_entry` 等原逻辑不变）。
- 重要：返回 `va` 不代表页在 merge 并发下永久存活，见 §8 的 01c 范围；01b 只保证查找一致性与不返回撕裂/未发布 PT。

### 3.4 registry 句柄/PA 来源（ARCH-01a 小扩展需求）

- `npt_split_4k_safe` 在岛内（GIF=0）无法安全调用 `MmGetPhysicalAddress(pt)` 为新登记的 `pa` 取地址（原代码靠写 PDE 后 `pd[p1].pfn<<12`，与新发布顺序冲突）。**实现 ARCH-01b 时同批给 ARCH-01a 槽/handle 增加预计算 PA**：在 PASSIVE `npt_reserve_init`/`npt_reserve_topup` 分配页时记录 `s->pa = MmGetPhysicalAddress(p).QuadPart`，`npt_reserve_take` 填充 handle 的 `pa` 字段（或新增 `npt_reserve_handle_pa()`）；`give_back` 可在 page/gen 之外校验该 `pa`，语义不变。`npt_split_4k_safe` 用 `h.pa` 作为 registry `pa` 与 PDE small 值，不在岛内做 VA→PA 翻译。
- `npt_split_2mb_to_4kb` 是 PASSIVE（`npt_alloc_table` 分配页），可在 `npt_va_to_pa(pt)` 取 PA；其 registry slot `res_valid=0`、`res` 清零，01c 可按 origin 走 alloc-free 而非 reserve 代际归还。
- 该扩展不改变 `npt_reserve_take/give_back` 的岛内纯 CAS 性质；模型用 `origin="reserve"` PT 的 `pa/va/handle` 等价表达。

## 4. Split 发布协议（两条 split 共用）

### 4.1 `npt_split_publish` 精确算法

```c
typedef enum { YGHV_NPT_SP_PUBLISHED = 0, YGHV_NPT_SP_RACE_MERGED,
               YGHV_NPT_SP_ALREADY, YGHV_NPT_SP_NOT_FOUND,
               YGHV_NPT_SP_REG_FULL, YGHV_NPT_SP_RETRY } YGHV_NPT_SP_RESULT;
#define YGHV_NPT_WRITE_RETRIES 4u

/* pt is private to caller; pt_pa/pt_va known; h valid iff has_handle. */
static YGHV_NPT_SP_RESULT npt_split_publish(npt_mgr_t *m, npt_entry_t *pd, uint32_t p1,
                                            npt_entry_t *pt, uint64_t pt_pa, npt_entry_t *pt_va,
                                            const YGHV_NPT_RES_HANDLE *h, int has_handle) {
    uint32_t attempt;
    for (attempt = 0; attempt < YGHV_NPT_WRITE_RETRIES; attempt++) {
        uint64_t saved = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
        uint64_t base_pa, common, desired; uint32_t i, slot; uint64_t ready_ctl; LONG64 prev;
        if (!(saved & 1ULL)) return YGHV_NPT_SP_NOT_FOUND;
        if (!(saved & (1ULL << 7))) return YGHV_NPT_SP_ALREADY;  /* already small */
        base_pa = NPT_PFN_2MB(saved) << 21;
        common = saved & ((1ULL<<0)|(1ULL<<1)|(1ULL<<2)|(1ULL<<3)|
                          (1ULL<<4)|(1ULL<<5)|(1ULL<<6)|(1ULL<<8)|(1ULL<<63));
        for (i = 0; i < 512; i++) pt[i].all = (base_pa + ((uint64_t)i << 12)) | common;
        /* 1) registry READY BEFORE PDE publish */
        if (!npt_reg_claim(m, pt_pa, pt_va, h, has_handle, &slot, &ready_ctl))
            return YGHV_NPT_SP_REG_FULL;
        /* 2) PDE value CAS: large(saved) -> small(pt_pa) is the only writer gate */
        desired = pt_pa | NPT_4K_PAGE_FLAGS;   /* 保持旧 split 的 desired entry 构造 */
        prev = InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,
                                             (LONG64)desired, (LONG64)saved);
        if (prev == (LONG64)saved) {
            /* 3) PDE published; commit registry READY->LEASED (readers accept both).
             * If merge already collapsed this region and invalidated our slot, commit
             * fails; merge captured handle/pt and owns cleanup — do NOT rollback. */
            if (!npt_reg_commit_leased(m, slot, ready_ctl)) {
                InterlockedIncrement64(&g_npt_reg_commit_lost);
                return YGHV_NPT_SP_RACE_MERGED; /* split linearized before merge: SUCCESS */
            }
            return YGHV_NPT_SP_PUBLISHED;
        }
        /* CAS failed: our PT was never referenced by PDE. Roll back registry first,
         * then caller returns handle/free. */
        (void)npt_reg_invalidate(m, slot, pt_pa, &dummy_va, &dummy_h, &dummy_has);
        /* now read what won */
        {
            uint64_t now = (uint64_t)InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all, 0, 0);
            if (!(now & 1ULL)) return YGHV_NPT_SP_NOT_FOUND;
            if (!(now & (1ULL << 7))) return YGHV_NPT_SP_ALREADY; /* another split won */
            /* still large but value changed (e.g. split+merge cycle): bounded retry */
        }
    }
    return YGHV_NPT_SP_RETRY; /* caller rolls back handle/pt; count writer_retry_refusals */
}
```
- **独占槽写**：`pt` 填充在 `npt_reg_claim` 前且私有（未连 PDE、未 READY），其他线程无法通过 PDE/registry 得到它；`npt_reg_claim` 字段写入只在赢得 `EMPTY→RESERVED` CAS 后。
- **发布顺序读者安全**：PDE 写 small 之前 PT 已填好 + registry READY；读者只会在看到 small 后去查 registry，必能匹配。PDE CAS 后到 `READY→LEASED` 之间读者接受 READY，窗口安全。
- **CAS 失败回滚顺序**：`npt_reg_invalidate(READY→RETIRING→清字段→EMPTY)` 先于调用方 `give_back`/free，确保 registry 不再指向将被归还的页；`now` 若为 small（另一 split 赢）则回滚并返回 ALREADY；若 large 变化则有界重试（重新填 PT 同一页并重新 claim），耗尽返回 RETRY。
- **split-vs-merge 线性化特例**：若我们 PDE CAS 成功后、`npt_reg_commit_leased` 前 merge 赢 `small→large` 并失效槽，`commit` CAS 失败 → 返回 `SP_RACE_MERGED` 视作 STATUS_SUCCESS，**不得**把已交给 merge 的 handle/页再 `give_back`/free。模型 `split_safe_vs_merge(from_large)` 覆盖该交错（0 violations）。
- **CAS 失败后 `npt_reg_invalidate` 对 READY 槽**若遇异常 PA 不符则其 RETIRING 不 EMPTY（fail-closed 不重用）；正常由本 owner 失效。

### 4.2 两个入口保持签名/拒绝码

```c
int npt_split_2mb_to_4kb(npt_mgr_t *m, uint64_t g) {
    ... initial null/pd/present/large checks 原样 ...
    if (!npt_reg_has_room(m)) { InterlockedIncrement64(&g_npt_pt_reg_full); return STATUS_INSUFFICIENT_RESOURCES; }
    pt = npt_alloc_table(); if (!pt) return STATUS_INSUFFICIENT_RESOURCES;
    pt_pa = npt_va_to_pa(pt);   /* PASSIVE 合法 */
    r = npt_split_publish(m, pd, p1, pt, pt_pa, pt, NULL, 0);
    if (r == SP_PUBLISHED || r == SP_RACE_MERGED || r == SP_ALREADY) return STATUS_SUCCESS;
    MmFreeContiguousMemory(pt); /* PASSIVE：未发布私有页回滚（ALREADY/FAIL 都释放） */
    if (r == SP_NOT_FOUND) return STATUS_NOT_FOUND;
    if (r == SP_RETRY) InterlockedIncrement64(&g_npt_pde_retry_refusals);
    return STATUS_INSUFFICIENT_RESOURCES; /* REG_FULL 已在 claim 计数；RETRY 已有新计数 */
}

int npt_split_4k_safe(npt_mgr_t *m, uint64_t g) {
    ... initial checks 原样 ...
    if (!npt_reg_has_room(m)) { InterlockedIncrement64(&g_npt_pt_reg_full); g_npt_split_refusals++; return STATUS_INSUFFICIENT_RESOURCES; }
    h.page=NULL; h.idx=0; h.gen=0; h.pa=0;
    pt = npt_reserve_take(&h);
    if (!pt) { g_npt_split_refusals++; return STATUS_INSUFFICIENT_RESOURCES; }
    r = npt_split_publish(m, pd, p1, pt, h.pa, pt, &h, 1);
    if (r == SP_PUBLISHED || r == SP_RACE_MERGED) return STATUS_SUCCESS; /* 句柄归区域/merge */
    /* 未发布：归还句柄仍由本调用者所有，必须走 ARCH-01a 代际校验。 */
    (void)npt_reserve_give_back(&h);   /* OK 回栈 / RETIRED 交 PASSIVE reclaim / REJECTED 计账；绝不在岛内 free */
    if (r == SP_ALREADY) return STATUS_SUCCESS; /* 另一 split 已达成目标 */
    if (r == SP_RETRY) InterlockedIncrement64(&g_npt_pde_retry_refusals);
    g_npt_split_refusals++;
    return (r == SP_NOT_FOUND) ? STATUS_NOT_FOUND : STATUS_INSUFFICIENT_RESOURCES;
}
```
- 签名/返回类型/int 语义不变；`npt_split_4k_safe` 仍只返回原集合的 status（INVALID_PARAMETER/NOT_FOUND/SUCCESS/INSUFFICIENT_RESOURCES）；新增拒绝（RETRY）映射到既有 `STATUS_INSUFFICIENT_RESOURCES` 并递增旧 `g_npt_split_refusals`，另加新计数。
- 成功但未发布（ALREADY）必须先 `give_back` 归还本调用的 handle，再返回 SUCCESS；`SP_PUBLISHED/SP_RACE_MERGED` 绝不能再 give_back。
- `g_npt_pt_reg_full`：预检 false 的 caller 仍 `++`（原语义）；并发绕过预检由 `npt_reg_claim` 在无 EMPTY 槽时 `++` 并返回 0，调用方回滚 handle/pt 返回 INSUFFICIENT；一次调用最多一次权威计满（预检失败不 claim）。

## 5. 同 PDE/2MB 区域写者串行（PDE 值 CAS 状态机）

- **写者集合**：`npt_split_2mb_to_4kb`、`npt_split_4k_safe`（经 `npt_split_publish`）与 `npt_merge_4kb_to_2mb` 都只通过 `InterlockedCompareExchange64(&pd[p1].all, desired, expected)` 改变 `pd[p1]` 的 large/small 形态。没有额外 per-region 锁/自旋/睡眠/分配。
- **split 闸门**：只有 CAS 期望的 `saved` 仍 large 时才能发布 small；若另一 split 已发布 small 则 CAS 失败→回滚自己的 READY 槽与 PT→返回 ALREADY（已达成）；不会覆盖胜者 PT/PDE。
- **merge 闸门**：只有 CAS 期望的 `pde0`（small 完整64位值）仍是当前 PDE 时才发布 large；两 merge 同时校验/捕获同一 PT：仅一方 CAS 成功并失效槽/free；另一方 CAS 失败，重读 PDE 若已 large 返回 ALREADY/SUCCESS，**绝不**再次清槽/ free（避免双 free）。
- **merge-vs-split**：split 只从 large 写 small，merge 只从 small 写 large，方向互斥；交错由 PDE 值 CAS 线性化。可能顺序：split → merge → new split；merge 先成功后 split 重读新 large 再 split；merge 校验期间 split 看到 small 返回 ALREADY。模型 `split_safe_vs_merge(from_small/from_large)`、`stress split_merge=429` 覆盖。
- **失败重试**：CAS 失败后重读当前 PDE：目标已达成（split 见 small / merge 见 large）则清理自身资源并返回成功/ALREADY；值改变而未达目标（如 split+merge 循环/另一 merge 换了 small PT）则有界重试 `YGHV_NPT_WRITE_RETRIES=4`；耗尽：split 回滚 handle/PT 并按上节返回 INSUFFICIENT（4k_safe 计 refusal）；merge 返回失败（设计建议 `STATUS_RETRY` 或既有 `STATUS_INSUFFICIENT_RESOURCES` 之一并在记录中固定，保留 `fail_idx/detail` 原语义；新增 `g_npt_pde_retry_refusals`）。无无限自旋/等待。
- **PDE CAS 的 ABA 说明**：PDE 值是完整映射状态（large 条目含 base/flags；small 条目含 PT PA/flags）。若在快照与 CAS 间发生 `large L → small S1 → large L`，split 的旧快照 L CAS 可成功，但因为当前 PDE 确为 L，这等价于在 merge 之后执行新的 split，发布的 PT1 由自己的预留页/READY 槽构成且 `saved` 叶内容=L，无毁坏；若 `small S1 → large → small S2`，merge 的旧快照 S1 CAS 必失败（S2≠S1），重试重新校验 S2。模型穷举包含 split/merge 循环交错，0 violations。
- **仍然不是写者串行的路径（01c）**：除了 `pd[p1].all` 的形态写者外，`npt_map_page`（`:1037-1051`）、`npt_set_page_perm`（`:1053-1075`）、`npt_write_entry`（`:1111-1123`）、hook/guard 直接 PT leaf 写者都不获取 PDE 写者 token/epoch；它们与 merge 的 512-leaf 校验/清散可竞争（merge 校验后 leaf 被改写再被折叠丢失，或 PT 在 root 码使用中被 free）。这些属于 ARCH-01c reader/writer epoch 与延迟回收范围（§8），01b 不声称解决。

## 6. Merge 与 cleanup 边界（01b 做串行与失效，不改 free 时机）

### 6.1 `npt_merge_4kb_to_2mb`（签名/参数不变）

```c
int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {
    ... initial 参数/PDE present 检查原样 ...
    for (attempt = 0; attempt < YGHV_NPT_WRITE_RETRIES; attempt++) {
        uint64_t pde0 = READ64(&pd[p1].all);   /* small 完整值快照 */
        if (pde0 & (1ULL << 7)) return STATUS_SUCCESS;   /* already large */
        if (!(pde0 & 1ULL)) return STATUS_NOT_FOUND;
        pt_pa = pde0 & 0x000FFFFFFFFFF000ULL;
        /* validate 512 leaves via existing loop (uses npt_get_entry -> new npt_get_pt) */
        ... validation / accA/accD / fail_idx/detail 原样 ...
        /* stable registry lookup READY or LEASED by pt_pa (ctl 两次快照一致); */
        entry = npt_reg_find_stable(m, pt_pa, &slot_i, &va, &ctl_snap);
        if (!entry) {
            /* F-build: miss is not final if another writer changed PDE */
            pde2 = READ64(&pd[p1].all);
            if (pde2 != pde0) { if (large(pde2)) return STATUS_SUCCESS; continue; }
            InterlockedIncrement64(&g_npt_pt_miss); return STATUS_NOT_FOUND;
        }
        /* CAS PDE small(pde0) -> large(computed from leaves). Only one merge wins. */
        desired_large = (base & mask) | refFlags | NPT_LARGE_PAGE_FLAGS;
        if (InterlockedCompareExchange64(&pd[p1].all, desired_large, pde0) != pde0) {
            now = READ64(&pd[p1].all);
            if (now & (1ULL << 7)) return STATUS_SUCCESS;  /* another merge won */
            if (now & 1ULL) { attempt++; continue; }       /* small changed: revalidate/retry */
            return STATUS_NOT_FOUND;
        }
        /* PDE now large: new readers stop looking up this PT. Invalidate registry
         * slot by CAS READY/LEASED -> RETIRING, capture va/handle, clear fields,
         * -> EMPTY BEFORE any free. Only CAS winner owns invalidation/free. */
        if (!npt_reg_invalidate(m, slot_i, pt_pa, &old_va, &h, &has_h)) {
            /* cannot happen for set; fail-closed: do NOT free unknown page */
            return STATUS_RETRY;
        }
        /* 01b: keep direct free (PASSIVE-only, existing behavior). Merged
         * reserve-origin handle is recorded/leaked (slot stays TAKEN) for 01c. */
        MmFreeContiguousMemory(old_va);   /* 01c replaces with deferred retire/give_back */
        return STATUS_SUCCESS;
    }
    InterlockedIncrement64(&g_npt_pde_retry_refusals);
    return STATUS_RETRY;   /* 或 STATUS_INSUFFICIENT_RESOURCES；实现时二选一并更新文档 */
}
```
- **顺序**：同 PDE CAS 成功（PDE 已 large）→ `npt_reg_invalidate` 成功（槽 RETIRING→清字段→EMPTY）→ `MmFreeContiguousMemory(old_va)`。两 merge 同时：只有 PDE CAS 赢家继续 invalidate/free；输家 CAS 失败读 PDE large 返回 SUCCESS/ALREADY，**不**清槽不 free。
- **registry miss 重查 PDE**：模型首跑发现若 merge 的 registry 扫描发生在另一 merge 已折叠+失效之后，直接返回 NOT_FOUND 会把已经成功的并发 merge 报成失败；设计改为 miss 后重读 PDE，若已 large→返回成功，若换成另一 small→重试，只有 PDE 仍是同一 small 快照才 `g_npt_pt_miss++` 返回 NOT_FOUND（模型 `merge_vs_merge` 0 violations 验证）。
- **旧 merge 读取叶表/virtual PT 与并发 leaf writer**：同 §5 列为 01c；01b 只在 `pd[p1].all` 形态写者之间串行。
- **返回值**：原有 `STATUS_SUCCESS`（含已经是 large 的幂等）、`STATUS_INVALID_PARAMETER`（leaf 条件/fail_idx/detail）、`STATUS_NOT_FOUND` 语义保持；新增 `STATUS_RETRY`（有界重试用尽）或实现固定为 `STATUS_INSUFFICIENT_RESOURCES`；不改变成功/已合并判定。

### 6.2 `npt_cleanup`（PASSIVE 卸载/回滚末段）

- 现有 `npt_cleanup`（`:1181-1228`）按 `m->pd_va[j]` 逐 PD 走 `present && !large_page` 项，查 `pt_reg` 得 PT VA 后 `MmFreeContiguousMemory(pt)` 并清 `pa/va`（`:1200-1214`）。停机阶段无并发读者/写者（核心已停，M3 顺序），01b 改为对每个找到的 entry 使用同一 `npt_reg_invalidate(m, slot_i, pt_pa,...)` 取 `va/handle` 后 free/capture；不再直接写 `pa=0,va=NULL`。
- 01b 仍保持“cleanup 直接 free PT、不在这里归还 reserve handle”的现状（调用顺序 main.c `npt_cleanup`→`npt_reserve_release`，TAKEN 跳过安全）；若 01c 增加 retired/deferred 队列，cleanup 将把 `res_valid` 的 `res` 交给该队列、`alloc` origin 页直接 free。
- `npt_cleanup` 末尾 `RtlZeroMemory(m,sizeof(*m))` 仍清空整个 registry ctl/seq（重新 init 归零）。

### 6.3 `npt_pt_reg_stats` / 计数语义

- `count_out`：返回 `pt_reg_count` 高水位（原子读；新槽 idx 才可能增大；槽失效/复用不减小，直到 init/cleanup 归零）与原文档一致；`cap_out=NPT_PT_REG_CAP(256)`；`dropped_out=g_npt_pt_reg_full`；`miss_out=g_npt_pt_miss`。
- 既有计数：`g_npt_pt_reg_full` 每次权威认领失败（预检失败 caller 或 claim 失败）++；`g_npt_pt_miss` 真实稳定 lookup miss/重试耗尽或 merge 稳定 miss ++；`g_npt_split_refusals` 保持 `npt_split_4k_safe` 各拒绝路径（预检满/take 空/registry 回滚/有界重试耗尽/NOT_FOUND）++，成功（含 ALREADY 回滚归还）不 ++。
- 新增诊断计数（建议 `volatile LONG64`，可加 getter/trace，不替换旧字段）：`g_npt_reg_claims`、`g_npt_reg_aborts`、`g_npt_reg_commit_lost`（split-vs-merge 正常竞态）、`g_npt_pde_retry_refusals`、`g_npt_reg_seq_bad`、`g_npt_reg_anomaly`。
- **接口不变清单**：`npt_split_4k_safe`/`npt_split_refusal_count`/`npt_split_2mb_to_4kb`/`npt_merge_4kb_to_2mb`/`npt_map_page`/`npt_set_page_perm*`/`npt_get_entry`/`npt_read_entry`/`npt_write_entry`/`npt_translate`/`npt_cleanup`/`npt_pt_reg_stats`/`npt_page_is_large` 函数原型均不改；仅 `npt_pt_reg_t`/`npt_mgr_t.pt_reg_count` 内部布局扩展，`npt_reserve` 私有结构/handle 增加 PA 字段（§3.4）。用户态可见 NPT stats 输出字段/IOCTL 未变。

## 7. 岛内/IRQL 与兼容性检查

- `npt_split_4k_safe`（岛内可达）→ `npt_split_publish`：只使用 `InterlockedCompareExchange64`/`InterlockedExchange64`/`InterlockedIncrement64` 与普通保存恢复；**无 `MmAllocate*`/`MmFree*`/`KeWait*`/`KeDelay*`/`Ex*Lock`/自旋等待/睡眠**。PDE CAS 失败不自旋等他人，而是最多 4 次有界重读重试后回滚拒绝（`STATUS_INSUFFICIENT_RESOURCES`+refusal++）。`npt_reserve_take`/`give_back` 保持纯原子；fill PT 为私有内存写。
- `npt_get_pt`（可被岛内/exit 调用）仅固定扫描 256 槽 + 最多 4 次 PDE/registry 重读；无新分配/free/等待/MM 翻译。
- `npt_reserve_handle_pa`/PA 预存：`MmGetPhysicalAddress` 只在 PASSIVE `npt_reserve_init/topup` 分配时调用；岛内仅读 `h.pa`。`npt_split_2mb_to_4kb` 的 `npt_va_to_pa(pt)` 保持 PASSIVE-only（其原本就调用 `npt_alloc_table`/`MmAllocateContiguousMemory`，现有 `island_alloc_check` 仍应判定不可达）；`npt_merge_4kb_to_2mb` 的 `MmFreeContiguousMemory` 仍 PASSIVE-only 既有约束。
- 静态门禁预期：`island_alloc_check`/`island_write_check`/`irql_contract_check`/`passive_api_check` 应把新增对 `npt_reg_*` 的 `Interlocked*` 视为允许（非 alloc/write API；需实现后实跑确认）。不得在岛内调用 `npt_reg_invalidate` 中的 free——该原语本身无 free（只清槽/取 handle）；free 只在 merge/cleanup/topup/release PASSIVE 处。
- 与 `M3` 失败注入/回滚无关改动：不改变 main.c 清理顺序；M4 ARCH-01a reserve 接口小扩展向后兼容。

## 8. 本轮边界（01c 明确不做）

以下风险在 01b 完成后**仍存在**，必须由 ARCH-01c 解决，报告/记录不得写成 01b 已消除：

1. **Reader-returned-VA vs merge free（UAF）**：`npt_get_pt` 返回 VA 后，调用方可能立即使用该页表；并发 merge 折叠 PDE、失效 registry 并（01b 仍）`MmFreeContiguousMemory(pt)`。01b 只让新查找不再返回失效槽；已返回 VA 的读者没有 epoch 保护。模型 `[01c-residual]` 定向复现：reader 得 `VA_RP0` 后 merge OK 直接 free，`PT.status=freed`，该 VA 变悬垂。01c 需读者代际/epoch 登记 + 延迟回收（merge/cleanup 不直接 free，PT 页等 epoch 安全后由 PASSIVE 释放）。
2. **Leaf writer vs merge 校验**：`npt_map_page`/`npt_set_page_perm*`/`npt_write_entry`/hook leaf 修改不获取 PDE 形态写者串行；merge 校验 512 leaf 后若 leaf 被改写，merge 的折叠可丢掉修改/清散不一致。01c 需区域级读者/写者 epoch 或等价 seqlock/protocol 保护 leaf 写者与 merge。
3. **merge/cleanup free 时机与 reserve 句柄回收**：01b 保留直接 free（§6.1）并把 `res_valid/handle` 存入 registry，但 merge 仍不把 reserve handle `give_back`（槽保持 TAKEN/容量每 merge 缩水一槽，继承 ARCH-01a 已知限制）。01c 接管：merge/cleanup 捕获 registry `res` → 等 epoch 安全后 `give_back`/retire（或对 alloc origin 直接 free），替代直接 free，并消费/清 RETIRING 槽。
4. **Slot RETIRING 延迟清理**：01b invalidate 在 PASSIVE 内快速取字段清 EMPTY；若 01c 需让槽在 reader epoch 期间保留 RETIRING 状态，则 registry 容量会暂时减少，必须和 retired 队列/epoch 一起设计。

## 9. 离线模型 `m4/registry_model.py` 设计与运行结果

- 运行：`python plans/architecture-improvement/m4/registry_model.py`（Python 3.12.10，`EXIT=0`，约 2.5s）；输出存档 `m4/registry_model_output.txt`（120 行）。
- **旧协议部分** `OldSystem`：
  - `old_reg_pt`：非原子扫描/写 pa/va/追加 count（generator 在每步 yield）；
  - `old_split`：先写 PDE small 再注册（失败恢复 saved）；`old_reader` 读 PDE 后线性扫 registry，无则 MISS；`old_merge` 普通写 large、清槽、free；无同 PDE 串行。
- **新协议部分** `NewSystem`：generator 原子步骤交错；每槽 `ctl=(seq<<3)|state`、pa/va/res、`ResPool` 代际 handle；`split(reserve/alloc)` 走 4.1 发布/回滚/有界重试；`merge` 走 6.1 PDE CAS→invalidate→直接 free；`reader` 走 3.3 双快照/PDE 重查；`check_new` 在 quiescent 检查：
  1. 槽状态只 EMPTY/LEASED；字段完整/空；READY active PA 无重复；
  2. PDE small ↔ 恰好一个 LEASED 槽 & 存活 PT 且 pa/va/origin/handle 匹配；每个 LEASED 槽都恰好被一个 PDE small 引用（无 lost/orphan）；PDE large 无 live PT；
  3. 所有 PT wrapper 状态 live/rolled_back/freed；live 被引用且 free_events=0；freed free_events=1；rolled_back free_events=0；
  4. reserve TAKEN 句柄集合 == live LEASED reserve 句柄 + 01b merge `leaked_taken`（无 dup、gen/page/idx 全匹配；split 失败 rollback 后 give_back OK、gen 已递增）；
  5. `double_free==0, reader_miss==0, anomalies==0, merge_inv_fail==0`。
- **模型首跑发现的协议/返回值修正**：`merge_vs_merge` 初跑出现 `[OK, NOT_FOUND]`（第二 merge 在 registry 失效后才查，旧设计直接返回 NOT_FOUND）。已在 `merge` 加入 “registry miss 后重读 PDE：已 large→ALREADY/成功；另 small→有界重试；同一 small 才计 miss”；这正是 §6.1 设计条目。
- **运行读数（存档原文）**：

```text
== OLD protocol counterexamples (must be caught) ==
[old] registry_slot_claim_race: terminals=78 outcomes=1 nodes=301 violations=36
[old] pde_before_registry_reader_miss: terminals=105 outcomes=3 nodes=429 violations=60
[old] same_pde_two_splits_no_serial: terminals=10430 outcomes=3 nodes=41879 violations=8260
[old] same_pde_two_merges_double_free: terminals=2732 outcomes=5 nodes=9439 violations=2400
== NEW protocol exhaustive small-state interleavings ==
[exhaustive] split_safe_vs_reader(large): terminals=52 outcomes=2 nodes=303 incomplete_depth=0 capped=False violations=0
[exhaustive] split_safe_vs_split_safe(large): terminals=796 outcomes=4 nodes=2669 incomplete_depth=0 capped=False violations=0
[exhaustive] split_safe_vs_split_alloc(large): terminals=796 outcomes=4 nodes=2669 incomplete_depth=0 capped=False violations=0
[exhaustive] split_safe_vs_merge(from_small): terminals=77 outcomes=2 nodes=399 incomplete_depth=0 capped=False violations=0
[exhaustive] split_safe_vs_merge(from_large): terminals=64 outcomes=3 nodes=395 incomplete_depth=0 capped=False violations=0
[exhaustive] merge_vs_merge(small): terminals=9358 outcomes=2 nodes=38463 incomplete_depth=0 capped=False violations=0
[exhaustive] merge_vs_reader(small): terminals=3755 outcomes=2 nodes=14423 incomplete_depth=0 capped=False violations=0
== 01b boundary / 01c residual: reader holds VA while 01b merge frees PT ==
[01c-residual] reader got VA=VA_RP0 from PT T1; merge(OK) then freed PT (status=freed, free_events=1); held VA is now dangling -> 01c must defer free
== NEW protocol random interleaving stress (rounds=1500, seed=20261220) ==
[stress] rounds=1500 ops=2987 errors=0
[stress] counters={"anomalies": 0, "double_free": 0, "leaked_taken": 256, "leased_commit_lost": 0, "leased_commits": 414, "merge_already": 431, "merge_inv_fail": 0, "merge_invalid": 0, "merge_not_found": 0, "merge_ok": 413, "merge_retry": 0, "pt_freed": 413, "pt_miss": 0, "reader_miss": 0, "reader_nopt": 306, "reader_retry": 37, "reader_va": 325, "reg_aborts": 112, "reg_claims": 526, "reg_full": 0, "rolled_back": 112, "split_already": 929, "split_ok": 414, "split_ok_merged": 0, "split_refused_reg": 0, "split_refused_res": 169, "split_refused_retry": 0, "split_retry": 0}
[stress] overlap={"merge_merge": 124, "merge_reader": 199, "split_merge": 429, "split_reader": 302, "split_split": 371}
RESULT: ALL CHECKS PASSED
```

- 旧反例说明：`registry_slot_claim_race` 两注册都选 slot0，终态只剩 OPA2（OPA1 登记丢失）；`pde_before_registry_reader_miss` reader 在 PDE 已 small、槽未就绪时 MISS；`same_pde_two_splits_no_serial` 两个 split 都成功但一个 registry 条目成为孤儿（PDE 仅指向最后 PT）；`same_pde_two_merges_double_free` 两 merge 都 OK、同一 PT free_events=2。
- 新协议穷举/压力 0 violations 覆盖：槽不重复/不丢、PDE small ↔ LEASED 一致、无 orphan/无 leaked active、split 失败状态稳定（rolled_back + reserve handle give_back）、merge CAS 唯一赢家/free 一次、reader 无 MISS、split-vs-split（safe/safe、safe/alloc）、split-vs-merge、merge-vs-merge、merge-vs-reader、ABA/代际 handle 匹配。
- 模型局限：小 CAP=3、1 个 region、固定 4 次重试；单线程调度器上的原子步骤交错，不建模真实弱内存/编译器重排/IRQL/MM 页表缓存/TLB；不建模 leaf writer 与 merge（01c）；不建模普通 non-atomic reader 直接读 PDE 的硬件路径；不替代实现后的 static island gate、真实构建与上机验证。

## 10. 实施修改点（供后续 implementer；本轮不改驱动）与回退

| 文件/区域（当前行号） | 01b 改动 |
|---|---|
| `hv/common/npt.h:51-62` | `NPT_PT_REG_CAP=256` 保持；`npt_pt_reg_t` 换为含 `ctl/pa/va/res_valid/res` 定义（§3.1）；`npt_mgr_t.pt_reg_count` 改 `volatile LONG`；`YGHV_NPT_RES_HANDLE` 类型提升或等价平铺；函数原型不变。 |
| `hv/arch/npt_core.c:193-204/259-396`（ARCH-01a reserve） | 仅小扩展：slot/handle 增加 `pa`，init/topup PASSIVE 分配时 `MmGetPhysicalAddress` 记录；take 返回 `h.pa`；give_back 可校验；其余代际栈不动。 |
| `npt_core.c:574-690` registry | 实现 `ctl` 辅助 + `npt_reg_claim/commit_leased/invalidate/find_stable/has_room`；`npt_get_pt` 双快照/PDE 重查；`npt_pt_reg_stats` 高水位原子读；`npt_get_pt` miss 语义保持。 |
| `npt_core.c:767-826` split_fill/two entries | 用 `npt_split_publish` 替代先 PDE 后注册；两入口按 §4.2 回滚/retry/计数，保持签名/status/refusal；删/重写 `npt_split_fill` 旧顺序注释。 |
| `npt_core.c:857-955` merge | PDE small→large CAS 串行 + registry stable lookup（miss 重查 PDE） + invalidate；01b 保留 PASSIVE direct free；保留 fail_idx/detail；新增 retry 状态/计数。 |
| `npt_core.c:1181-1228` cleanup | PD walk 找回 PT 后用 `npt_reg_invalidate` 取 va/handle 再 free（仍不另 free pt_reg 自身）；保持 `RtlZeroMemory`。 |
| 门禁/测试 | 实现后重跑 `m4/registry_model.py`（旧反例必须 violations>0，新协议 0）；实跑 island_alloc/write/irql/passive_api、source_citation/docs、默认构建；实机加载/卸载须用户另行确认，本轮设计不执行。 |

- **回退点**：设计阶段不改源码；实现前备份 `npt_core.c`/`npt.h` 与 reserve 小扩展文件；若实现触发岛内门禁或模型回归，只撤回 01b 改动（restore backup），保留 ARCH-01a 最终 `43E7226F…` 已部署镜像与 `m4/reserve_model.py`、`m4/registry_model.py` 作为诊断/设计资产。
- **主要限制/风险提示**：`ctl` 序列/状态与字段布局须用 `static_assert` 冻结对齐；`npt_split_publish` 中 PA 必须取 PASSIVE 预存，禁止岛内 `MmGetPhysicalAddress`；merge 保留直接 free 的 01c UAF 窗口必须如实写入实现/记录报告，不得宣称 01b 已消除读者 UAF；leaf-writer vs merge 仍是 01c。
- **本轮只读验证**：未修改任何 `YuanGuardHV` 源码/构建/设备；仅新增 `m4/registry_model.py`、`m4/registry_model_output.txt`、本报告。
