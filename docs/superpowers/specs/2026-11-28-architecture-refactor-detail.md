# 架构细化设计（v0.4.17 · 补充第 1 轮）

> 依据实测：dispatch_ioctl 61 个 case / 约 3,650 行 / 0 个 goto / 129 处 info= / 241 处 break；
> protect.c 149 个顶层符号；svm_simplevm206.cpp 224 个 static|extern / 66 个顶层函数 / 33 处 island 标记；
> main.c 自测只依赖 yghv_trace() 与同文件 static。

## 1. 控制面：ctx 契约（先把契约定死，再搬代码）

```c
typedef struct {
    PVOID  buf;      /* METHOD_BUFFERED: in 和 out 是同一块内存 */
    ULONG  in_len;
    ULONG  out_len;
    PIRP   irp;      /* 少数 case 要 IoGetRequestorProcess */
    ULONG  info;     /* 回复长度，由 handler 写；不是指针 */
} yghv_ctl_req_t;

typedef NTSTATUS (*yghv_ctl_handler_t)(yghv_ctl_req_t *r);

static NTSTATUS handle_proc_set_target(yghv_ctl_req_t *r) {
    yghv_ioctl_set_target_t *in = (yghv_ioctl_set_target_t *)r->buf;
    if (r->in_len < sizeof(*in)) return STATUS_BUFFER_TOO_SMALL;
    return yghv_protect_set_target(in->pid);
}
```

三条纪律，每一条都对应一个已经发生过的缺陷形态：

- **不提供 in 指针**。METHOD_BUFFERED 下 in 与 out 同址（9.591 已记录），任何按「分开的缓冲区」写的分支恒定只走一边。
- **整段搬函数，不逐行改 break**。241 个 break 里有内层 for/while 的 break，按花括号深度机械替换必错。
- **info 一律走 r->info**。129 处 info= 漏一处就是回复长度 0，而长度为 0 的回复一个字节都不拷回用户态 —— 正是 9.684「失败把错误码一起吞掉」的形态。

## 2. 控制面：域划分（61 个 case 的真实归属与体积）

| 域文件 | case（原行数） | 目标体积 |
|---|---|---|
| ctl/proc.c | SET_TARGET 9, GET_TARGET 11, ADD_PAGE 12, REMOVE_PAGE 12, ADD_PAGE_FOR_PID 13, REMOVE_PAGE_FOR_PID 9, GET_TARGETS 14 | ~120 行 |
| ctl/protect.c | START/STOP 3+3, GET_STATE 14, GET_PAGES 12, GET_LASTHIT 15, CLEAR 3, SET_CONFIG 9, GET_CONFIG 10, SET_FAKE_MODE 20, SET_FAKE_TLB 20, SET_SYNC 21 | ~230 行 |
| ctl/hook.c | INSTALL_HOOK 43, REMOVE_HOOK 21, GET_HOOKS 12 | ~130 行 |
| ctl/mem.c | MEM_READ/WRITE 116, MEM_ENGINE 46, MEM_BENCH 80, MEM_SCAN 79, SELFMAP 49, CACHE 64, WIN 19, PA 99, FRAME 75 | ~640 行 |
| ctl/pt.c | PTE_PROBE 77 | ~90 行 |
| ctl/bp.c | BP 163 | ~180 行 |
| ctl/watch.c | WATCH 140 | ~155 行 |
| ctl/guard.c | GUARD 169 | ~185 行 |
| ctl/sentry.c | SENTRY 209 | ~225 行 |
| ctl/vm.c | GUEST_START 35, VIRT_COUNTS 29, HANDLER_COST 38, EXIT_CODES 40, EXITMASK 136 | ~300 行 |
| ctl/diag.c | FAIL 21 | ~40 行 |
| ctl/dispatch.c | acquire / authorize / reserve_topup / 查表 | ~150 行 |

dispatch 用表而不是 switch：

```c
static const struct { ULONG code; yghv_ctl_handler_t fn; const char *name; } k_ops[] = { ... };
```

好处：`op_table_check` 现有的「每个 define 有 handler」判据改成查这张表，比扫 case 标签更硬 —— 表里没登记就是没 handler，不依赖源码写法。

## 3. 层与依赖方向（新门禁 layer_dep_check）

```
L0  arch/     svm 指令、vmcb、vcpu、asm、trampoline
L0  mem/      npt、frame、view、bp 原语、watch 原语、scan、pte、selfmap、reserve
L1  features/ protect、guard、inject、integrity、hide、trace、sentry
L2  control/  ctl/*.c 域 handler + dispatch
L3  loader/   main、unload、资源台账
```

规则：只许上层引用下层；同层平级引用必须在头文件注释里写理由。门禁实现：解析每个 .c 的 `#include "..."` 集合，映射层号，出现反向边即 FAIL。

这条门禁比「目录好看」重要得多 —— 它让 20 个 300 行文件真的比 1 个 6,000 行文件好维护。没有它，拆分只是把一个长文件剪成十个长文件。

## 4. 岛内隔离（把最硬的约束变成目录结构）

```
vmexit/island/   只放岛内可达函数（无分配、无阻塞）
vmexit/npf.c exception.c cpuid.c msr.c io.c hlt.c
```

`island_alloc_check` 的扫描面从「全树 123 个岛函数」缩到「island/ 目录 + 显式标注入口」，判定更快也更严。
新增 `island_entry_check`：island/ 下的函数不得被非 VMEXIT 路径调用，反之亦然。

## 5. svm_simplevm206.cpp（8,594 行 / 单 TU）的四步拆分

1. **抽表**：只读数据表、字符串表、exit 名表搬到 `svm_tables.c`（无行为变化）。
2. **抽记录/统计**：`S206RecordFatal` / `S206ExitCount` / `S206StormWatch` / `yghv_s206_tsc_per_ms` 这类低耦合辅助搬走。
3. **按 exit code 拆 handler**：`S206HandleNpf` / `...Exception` / `...Cpuid` / `...Msr` / `...Io`，各自一个 TU，统一签名 `S206Status fn(S206Ctx *c)`；`S206Ctx` 是 `PVIRTUAL_PROCESSOR_DATA` 的窄视图，只暴露 handler 真需要的字段。
4. **asm stub 与岛内**：最后动。`svm_simplevm206_x64.asm` 与 `svm_trampoline.S` 引用的符号集中进 `svm_simplevm206_internal.h`，新门禁 `tu_export_check` 判「头文件声明数 == .c 中非 static 定义数」。

**packing 陷阱（最高危）**：该文件第 476–484 行有 `#include <pshpack1.h>` … `#include <poppack.h>` 包着结构体。拆 TU 时 pragma 必须随结构体一起走，否则结构体布局会**静默**变化（编译通过、运行时字段错位）。判据写进 `tu_export_check`：pshpack1 与 poppack 必须成对出现在同一文件内。

## 6. 验收矩阵（每个拆分提交都跑）

| 项 | 判据 |
|---|---|
| 构建 | `build.bat` 绿、签名成功 |
| 静态门 | 42 脚本 / 166 PASS / 120 自检 全绿 |
| map 门 | `page_layout_check` + `string_encryption_check` PASS |
| 上机 | `pt rev` / `mem-bp` / `inject ctx` 任选一条有读数 |
| **体积** | 镜像大小变化 ≤ ±2% |
| 回滚 | 每批打轻量 tag `v0.4.17-ctl-NN`，出问题直接 reset |

体积这条是这次新加的：`S206ExitCount` / `S206StormWatch` 是 `__forceinline`，跨 TU 之后内联会失效，热路径变成一次真调用 —— 体积和 `handler-cost` 读数会先告诉我们。

## 7. 易错点登记（施工时逐条对照）

| # | 陷阱 | 形态 | 防法 |
|---|---|---|---|
| 1 | METHOD_BUFFERED 同址 | 加了 in/out 分开的分支，永远只走一边 | 契约里不提供 in 指针 |
| 2 | 内层 break 被当 case break | 循环提前退出，逻辑错但编译过 | 整段搬函数 |
| 3 | info 漏改 | 回复长度 0，用户态读回全 0（9.684 形态） | 拆完后 `info =` 的 grep 必须为 0 |
| 4 | pshpack1 未跟随 | 结构体布局静默变化 | tu_export_check 判 pragma 成对同文件 |
| 5 | forceinline 跨 TU 失效 | 体积暴增 / 热路径多一次调用 | ±2% 体积门 + handler-cost 读数 |
| 6 | static 变非 static | 符号泄露，string_encryption 门禁失守 | tu_export_check 判导出数 |
| 7 | 岛内函数被非岛路径调用 | 热路径出现分配/阻塞 | island_entry_check |

## 8. 与上一版计划的差异

- 版本里程碑：**v0.4.17**（不留 v0.5.0）。
- 控制面从「抽 handle_opNN」细化为「ctx 契约 + 12 个域文件 + {code,handler} 表」，并把 op_table_check 的判据升级为查表。
- 新增三张门禁：`layer_dep_check`、`island_entry_check`、`tu_export_check`。
- 新增体积门（±2%）与 7 条易错点登记。
- svm.cpp 拆成四步，每步单独可回滚。
