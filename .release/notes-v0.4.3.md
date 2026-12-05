# YuanGuardHV v0.4.3 — 进程/线程控制面接入

## 变更范围

v0.4.2..v0.4.3（工程记录 9.588–9.591）

## 核心变更

### `IOCTL_YGHV_PROC`（函数号 0x838）与 `hv/yghv_proc.c`

**10 个 op**，这是底层能力第一次能被外部问到：

| op | 功能 |
|---|---|
| 0 | `SNAPSHOT` 进程快照（最多 120 条） |
| 1 | `QUERY` 单进程 |
| 2 | `PROT` 写 PP/PPL protection 字节 |
| 3/4 | `SUSPEND` / `RESUME` |
| 5 | `OFFSETS` 偏移表诊断 |
| 6 | `SIG` 特征码诊断 |
| 7 | `THREADS` 线程枚举（含 freeze count） |
| 8 | `TOKEN` 主令牌偷取 |
| 9 | `HIDE` 摘链隐藏 |

### 偏移表 v2

`YGHV_OFF_VERSION` 1→2，append-only 追加 `inherited_pid` / `exit_status` /
`thread_list_entry` / `token`，位 `YGHV_OFF_PPID 0x400` / `XSTAT 0x800` /
`TLIST 0x1000` / `TOKEN 0x2000`。

### 两个运行时探针

ETHREAD.`ThreadListEntry` 与 EPROCESS token（EX_FAST_REF）扫 `0x100..0x900`
步长 8，**命中数必须恰为 1**，否则字段保持 NOT DERIVED 并打日志拒绝。

### 四块底层（9.589–9.590）

原生结构体定义、全局系统偏移初始化、内核未导出函数特征码定位、编译期字符串加密。

## 修复

### METHOD_BUFFERED 单缓冲别名

`in` 与 `out` 同一个地址，第一版先 `RtlZeroMemory(out)` 再读请求 → `r.op` 读回 0，
**每次调用都静默退化成 SNAPSHOT**。正确顺序是先 `RtlCopyMemory(&r, in, sizeof(r))` 再清零 out。

### `YGHV_PROC_TERM_CLEAR_PROT` 的顺序

受保护进程的 `ZwOpenProcess(PROCESS_TERMINATE)` 一开始就失败，所以清保护字节必须
发生在**第一次 ZwOpenProcess 之前**。

## 验证

- 源级检查：**17 脚本 / 49 条 PASS / 33 条自检，ALL PASS**
- map 检查：**ALL MAP CHECKS PASS**
- 镜像 SHA256：`f3b88948110f2ab9d6f8aba160e3af66ffe2f0a7e66ffd8dbe2615f626a4f3cd`（已签名）
- 导入符号：99（全部 ntoskrnl.exe），新增 6 条已验证在列

> 本镜像从 tag `v0.4.3`（`bc2b417`）重新构建，哈希与 CHANGELOG 记录逐位一致 —— 构建可复现。

## ⚠️ 已知限制

**本版本全部新增能力均未上机验证。** 编译通过、门检查通过、导入表已确认，
但没有一项在真实内核里跑过。逐项清单见 [`docs/ISSUES.md`](docs/ISSUES.md)。

- P1-1 `mem-bp dr`（9.588）：代码完成，未上机
- P1-4 进程控制 10 op：未上机
- `PsGetProcessSignatureLevel` / `PsGetThreadFreezeCount` / `PsIsProtectedProcess`
  三个导出会派生错，不加进偏移表
- 摘链隐藏没拿 `EPROCESS.ProcessLock`，是记录在案的取舍

## 构建

```
set YGHV_BAREMETAL_STEP=206
set YGHV_206B_COEXIST=1
set YGHV_206B_GNPT=1
build.bat
```

**完整说明见 [`docs/RELEASE_0.4.3.md`](docs/RELEASE_0.4.3.md)。**
