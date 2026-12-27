# ARCH-04 M5 phase-2 — HIDEPAGE typed shared service 契约设计与现状盘点

- 任务：t1（captain 接管，attempt ae4f26c5-ce8d-4f70-8991-504fdad833e2）
- 状态：只读设计规格；未修改任何源码，未构建/签名/部署/设备操作，未重算镜像 hash。
- 基线：计划记录最新报告 t70 部署镜像 5FD21463…B462 / 338,304 字节、yghvpa STOPPED。

## 1. 现有 hide 引擎对外 API（实读）

| API | 位置 | 语义 |
|---|---|---|
| `int yghv_hide_page(uint64_t gpa, uint64_t va, uint64_t pid, uint64_t decoy_spa_hint, uint64_t *why)` | yghv_hide.h:139-140；yghv_hide.c:656 | 隐藏一个 4K guest page；va/pid 任一为 0 → 可执行性判定 UNKNOWN 并拒绝；成功返回 1，拒绝返回 0，*why 为 yghv_hide_reason_t |
| `int yghv_unhide_page(uint64_t gpa, uint64_t *why)` | yghv_hide.h:143；yghv_hide.c:804 | 恢复页面原样；返回 1/0，*why 给出原因 |
| `uint64_t yghv_hide_count(void)` | yghv_hide.h:146；yghv_hide.c:132 | 当前隐藏页数 |
| `uint64_t yghv_hide_zero_page(void)` | yghv_hide.h:149；yghv_hide.c:136 | 已使用的零页地址（尚未创建时为 0） |
| `void yghv_hide_stats(uint64_t *installs, uint64_t *restores, uint64_t *failures, uint64_t *live)` | yghv_hide.h:162-163；yghv_hide.c:640 | 四个计数器输出 |
| `uint64_t yghv_hide_last_risk(void)` | yghv_hide.h:167；yghv_hide.c:636 | 最近一次可执行性分级（0 safe/1 neighbour/2 executable/3 unknown，未分级 0xFFFFFFFF） |
| `uint64_t yghv_xpage_last_stage(void)`（extern，无公共头声明） | yghv_hide.c 既有调用处；yghv_xpage.c:617 | 最近 xpage 阶段 |
| `yghv_hide_init/release_all/teardown/release_for_pid` | yghv_hide.h:160/172/177/181 | 生命周期/卸载路径，保持不动（不属于命令通道） |

注意：hide 引擎内部有 ERESOURCE 锁与状态（g_hide_rec 等），typed service 只是薄 facade：**自身无状态、无分配、无锁、不做鉴权**；锁/IRQL/生命周期仍由 `yghv_hide.c` 既有实现拥有。

## 2. 现有两通道适配器（实读）

### 2.1 IOCTL：`yghv_ctl_op_hidepage`（control_device.c:5241-5300）

- 输入 `yghv_ioctl_hidereq_t`（control_ioctl.h:1552-1559，40 字节）：`{ULONG op; ULONG _pad; ULONG_PTR gpa; ULONG_PTR va; ULONG_PTR decoy; ULONG_PTR pid;}`。
- 门槛：`r->in_len < sizeof(in)` → `STATUS_BUFFER_TOO_SMALL`；`r->out_len < 8*sizeof(UINT64)` → 同样（注意即便 COUNT 只需 1 qword 也按 8 qword 门槛）。
- `RtlCopyMemory(&in, buf, sizeof(in))` 后按 `in.op` 分派：

| IOCTL op | switch 行 | 调用的引擎 API | 输出（o[] 为 UINT64 数组） | info 长度 |
|---|---|---|---|---|
| `YGHV_HIDE_OP_HIDE` (0) | 5254 | `yghv_hide_page(gpa, va, pid, decoy, &why)` | o[0]=ok, o[1]=why, o[2]=yghv_hide_count(), o[3]=yghv_hide_zero_page(), o[4]=yghv_hide_last_risk(), o[5]=yghv_xpage_last_stage() | 6*8=48 |
| `YGHV_HIDE_OP_UNHIDE` (1) | 5273 | `yghv_unhide_page(gpa, &why)` | o[0]=ok, o[1]=why, o[2]=yghv_hide_count() | 3*8=24 |
| `YGHV_HIDE_OP_STATS` (2) | 5282 | `yghv_hide_stats(&ins,&res,&fail,&live)` | o[0]=ins, o[1]=res, o[2]=fail, o[3]=live | 4*8=32 |
| `YGHV_HIDE_OP_COUNT` (3) | 5289 | `yghv_hide_count()` | o[0]=count | 1*8=8 |
| default | — | 无 | info=0，status=`STATUS_INVALID_PARAMETER` | 0 |

- 所有分支对 IOCTL 都返回 `STATUS_SUCCESS`（只有 default 例外）；功能级拒绝由 o[0]=ok 与 o[1]=why 表达，不通过 NTSTATUS 传递。
- 鉴权：进入 switch 之前统一执行 `yghv_control_ioctl_authorized`（owner_process + SeDebugPrivilege + owner_cr3），本 handler 内无额外鉴权；typed service 不复制鉴权。

### 2.2 registry：`YGHV_RC_HIDE_PAGE` / `YGHV_RC_UNHIDE`（yghv_regchan.c:159-179）

| registry cmd | 行 | 输入 | 调用 | rsp->out | rsp->reason 映射 |
|---|---|---|---|---|---|
| `YGHV_RC_HIDE_PAGE` (3) | 159 | arg0=gpa arg1=va arg2=pid arg3=decoy（全部 uint64 直传） | `yghv_hide_page(arg0,arg1,arg2,arg3,&why)` | out[0]=reason(ok), out[1]=why | ok ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED |
| `YGHV_RC_UNHIDE` (4) | 172 | arg0=gpa | `yghv_unhide_page(arg0,&why)` | out[0]=reason(ok), out[1]=why | 同上 |

两分支均 `return STATUS_SUCCESS`。registry 无 SeDebug/owner/CR3 检查（鉴权边界为 key 写 ACL）；magic 仅格式识别。dispatch 开头 `rsp->magic=YGHV_REGCHAN_MAGIC; rsp->reason=YGHV_REGCHAN_OK;`（BAD_OP 值 4，CALL_FAILED 值 6）。

### 2.3 必须兼容的既有差异总表

- IOCTL HIDE 有 6 qword（额外 count/zero_page/last_risk/xpage_last_stage）；registry HIDE_PAGE 只 2 qword。
- IOCTL UNHIDE 有 3 qword（额外 count）；registry UNHIDE 只 2 qword。
- IOCTL 有 STATS/COUNT 两 op，registry 无对应 cmd（不得新增/删除 registry 命令）。
- IOCTL 失败仍以 STATUS_SUCCESS 承载结果；registry 用 `ok != 0` 决定 OK/CALL_FAILED。
- registry HIDE 的 arg0..arg3 映射顺序为 gpa,va,pid,decoy；IOCTL 结构体字段顺序为 gpa,va,decoy,pid（适配器需按字段名转换，**不可按位置对拷**）。
- IOCTL out 门槛 8 qword 对全部 op（含 COUNT=1 qword 的输出）。

## 3. Typed shared service 契约（试点设计）

### 3.1 文件与构建

- 新增 `YuanGuardHV/hv/common/yghv_hide_service.h`
- 新增 `YuanGuardHV/hv/features/yghv_hide_service.c`（`#include <ntifs.h>`, `#include <stdint.h>`, `#include "common/yghv_hide_service.h"`，与 `yghv_etw_service.c` 同风格）
- 在 `YuanGuardHV/build.bat` 的 `HV_MODULES` 列表中加入 `features/yghv_hide_service`（沿用 ETW 试点方式；不改 206+coexist+gnpt 配置）。

### 3.2 接口草案

```c
typedef enum _YGHV_HIDE_SVC_OP {
    YGHV_HIDE_SVC_OP_HIDE   = 0,  /* gpa/va/pid/decoy -> ok/why/count/zero_page/last_risk/xpage_last_stage */
    YGHV_HIDE_SVC_OP_UNHIDE = 1,  /* gpa -> ok/why/count */
    YGHV_HIDE_SVC_OP_STATS  = 2,  /* -> installs/restores/failures/live */
    YGHV_HIDE_SVC_OP_COUNT  = 3   /* -> count */
} yghv_hide_svc_op_t;

typedef struct _YGHV_HIDE_SVC_REQ {
    uint32_t op;      /* yghv_hide_svc_op_t，非 wire op */
    uint32_t reserved;
    uint64_t gpa;     /* HIDE/UNHIDE */
    uint64_t va;      /* HIDE */
    uint64_t pid;     /* HIDE */
    uint64_t decoy;   /* HIDE */
} yghv_hide_svc_req_t;

typedef struct _YGHV_HIDE_SVC_RSP {
    int32_t  ok;               /* HIDE/UNHIDE: 引擎返回值 1/0 */
    int32_t  reserved0;
    uint64_t why;              /* HIDE/UNHIDE 原因 */
    uint64_t count;            /* HIDE/UNHIDE/COUNT */
    uint64_t zero_page;        /* HIDE */
    uint64_t last_risk;        /* HIDE */
    uint64_t xpage_last_stage; /* HIDE */
    uint64_t installs;         /* STATS */
    uint64_t restores;         /* STATS */
    uint64_t failures;         /* STATS */
    uint64_t live;             /* STATS */
} yghv_hide_svc_rsp_t;

#define YGHV_HIDE_SVC_BAD_REQ ((int)-1)
int yghv_hide_svc_exec(const yghv_hide_svc_req_t *req, yghv_hide_svc_rsp_t *rsp);
```

### 3.3 service 语义

- 入口先 `if (rsp == NULL) return YGHV_HIDE_SVC_BAD_REQ; RtlZeroMemory(rsp, sizeof(*rsp)); if (req == NULL) return YGHV_HIDE_SVC_BAD_REQ;`。
- 用 if/else 链比较 `req->op`（不要用 `case YGHV_*_OP_*`，避免被 `op_table_check.ps1` 误判为多出来的 wire op）。
- HIDE：`why=0; ok=yghv_hide_page(req->gpa,req->va,req->pid,req->decoy,&why);` 填 `rsp->ok, why, count=yghv_hide_count(), zero_page=yghv_hide_zero_page(), last_risk=yghv_hide_last_risk(), xpage_last_stage=yghv_xpage_last_stage()`；返回 ok。
- UNHIDE：`why=0; ok=yghv_unhide_page(req->gpa,&why);` 填 `ok, why, count=yghv_hide_count()`；返回 ok。
- STATS：`uint64_t ins=0,res=0,fail=0,live=0; yghv_hide_stats(&ins,&res,&fail,&live);` 填四个字段；返回 1（非错误）。
- COUNT：`rsp->count=yghv_hide_count();` 返回 1。
- 其他 op / NULL 参数：返回 `YGHV_HIDE_SVC_BAD_REQ`（-1）；rsp 已零化。
- service 不持有状态、不分配、不加锁、不做鉴权、不写 trace、不改变 yghv_hide.c 的任何锁/IRQL/生命周期逻辑；对底层引擎的调用次数、顺序、参数保持与现适配器一致（含参数为 0 时的拒绝由引擎处理）。

### 3.4 适配器与 service 的职责边界

- IOCTL 适配器：`in_len/out_len` 门槛不变；解析 `yghv_ioctl_hidereq_t`；按 `in.op` 映射到 `yghv_hide_svc_op_t`（未知 op 仍 `STATUS_INVALID_PARAMETER`+info=0）；填 `yghv_hide_svc_req_t`（gpa/va/pid/decoy 按字段名）；调用 `yghv_hide_svc_exec`；把 `rsp` 投影回既有 `o[]` 与 `info`；NTSTATUS 仍 `STATUS_SUCCESS`。
- registry 适配器：`arg0=gpa,arg1=va,arg2=pid,arg3=decoy` 填 typed req；调 service；`rsp->out[0]=ok, out[1]=why`；`rsp->reason = (svc ok != YGHV_HIDE_SVC_BAD_REQ && rsp.ok != 0) ? YGHV_REGCHAN_OK : YGHV_REGCHAN_CALL_FAILED`。
- magic/reason 初始化、default 分支 `YGHV_REGCHAN_BAD_OP`、鉴权、回调上下文均不动。

## 4. 不变量清单

1. IOCTL family/op 数值与 registry cmd 枚举值不变（63 个 IOCTL、6 个 registry cmd；hide IOCTL 4 op + default）。
2. 响应 qword 槽位顺序与 info 长度：HIDE 6（48） / UNHIDE 3（24） / STATS 4（32） / COUNT 1（8）；registry 2 qword（out[0]=ok,out[1]=why）。
3. NTSTATUS：IOCTL 全分支 STATUS_SUCCESS（default INVALID_PARAMETER）；registry 两分支 STATUS_SUCCESS，rsp->reason 按 ok 映射 OK/CALL_FAILED。
4. 输入门槛：IOCTL in_len ≥ 40、out_len ≥ 64（8 qword）。
5. 鉴权与上下文不变：IOCTL 统一 owner/SeDebug/CR3；registry key 写 ACL+POST；service 无鉴权无锁无分配。
6. 失败/拒绝语义：gpa/va/pid=0 等由 yghv_hide_page 拒绝，适配器不提前改写；why 原样投影。
7. 未改 yghv_hide.c 引擎、未新增 registry 命令、未改 ABI/结构体布局；ETW 试点产物保持不动。

## 5. 验证策略

- 离线：`plans/architecture-improvement/m5/hide_service_model.py`（Python 旧适配器/typed service 双镜像 + 投影 parity）与 `test_hide_service_model.py`（含 `--check-source`）。
- **源码级门禁**：必须读取真实 C 源码（control_device.c 的 `yghv_ctl_op_hidepage`、yghv_regchan.c 的 `HIDE_PAGE`/`UNHIDE`、yghv_hide_service.c/.h），校验投影槽位顺序、info 常量、reason 映射、参数按字段名转换（gpa,va,pid,decoy vs gpa,va,decoy,pid）、BAD_REQ/fail-closed、适配器不再直接调用 `yghv_hide_*`（仅 service 调用）。
- 负向变异自测：在内存/隔离副本交换 IOCTL o 槽位或 registry out 槽位、漂移 info 常量、改映射、把参数顺序对拷，门禁必须返回非零。
- 新门禁须接入 `YuanGuardHV/tests/run_source_checks.ps1` 作为普通计入的脚本（`hidden_service_source_check.ps1` 一类名字待 impl 定，以实际为准），同步 README/QUICKSTART(archive)/tests README/m5 README 的 tests 计数与 stats 新值（50/234/173 基础上增加）。
- 门禁命令：新脚本 + `run_source_checks.ps1 -StatsPath` + `validate-plan.ps1` + `docs_check.ps1`（YGHV_CHECK_STATS）+ `source_citation_check.ps1` + `emit_current.ps1`；不构建/不部署/不重算镜像 hash。

## 6. 回退点

- 改动前备份到 `work/m5arch04/phase2-hide/backup/`：control_device.c、yghv_regchan.c、build.bat、README.md、docs/archive/v0.4.3/QUICKSTART.md、YuanGuardHV/tests/run_source_checks.ps1、YuanGuardHV/tests/README.md、plans/architecture-improvement/m5/README.md、records.txt、README 等；新增文件回退时删除。
- 若行为不一致或门禁不可闭合：恢复备份、删新增文件、把 runner/文档计数回退到 50/234/173 并重跑 validate-plan/docs_check/source_citation_check/emit_current。

## 7. 局限

- 本设计为 captain 对当前源码的只读核对（行号来自 2026-12-25 23:xx 的 rg/读文件），未做编译验证；C 语法/编译兼容性由后续构建阶段验证（本轮不构建）。
- `yghv_hide_page` 内部状态/锁/IRQL/grade 细节仅核对到公共 API 层；typed service 不改其实现。
- 上一轮 spec 成员在 t1 上长时间未产出，本报告由 captain 接管产出（attempt 2）；未改变任务范围。
