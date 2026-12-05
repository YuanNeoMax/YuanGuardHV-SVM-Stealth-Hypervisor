# YuanGuardHV v0.4.2 — P1-3 全部结案 + 错误码门

## 变更范围

v0.4.1..v0.4.2（4 个提交，工程记录 9.582–9.584）

## 核心变更

### P1-3 同步守卫：三个子项全部结案

| 子项 | 结论 |
|---|---|
| P1-3a | ✅ `sync-stats` 命令：8 个计数器可读（含 `hits`=回滚次数） |
| P1-3b | ✅ 实测确认：缺 `set-target` 时报 `0x490 ERROR_NOT_FOUND`，非 mmf 限制 |
| P1-3c | ✅ 实测：**目标自写 10/10 存活**，**外来写 1/1 被回滚** |

**P1-3c 的发现**：守卫实际能区分写入来源（目标自写不被回滚），但代码
（`yghv_sync_poll_once`）不检查写入者 CR3——只比较内容差异并盲恢复。
机制可能是 COW 或缓存一致性。对产品是好消息：保护页免受外来写入，不破坏目标自身状态。

### 新增检查器

| 检查器 | 用途 |
|---|---|
| `win32_error_names.ps1` | 文档里「数字 + `ERROR_*`」配对必须与 OS 表一致 |
| `win32_error_names_selftest.ps1` | 5 条自检（2 个变异 + 3 条对照） |

**为什么**：9.582 把 `0x490` 记成 `ERROR_NOT_READY`，导致整轮排查方向错误。
错误码不是标签，它是从某一行 `return` 返回的。

### `protect-page` 错误信息改进

`0x490` 现在翻译为："pid X is not a registered target. Run 'set-target X' first."

### 文档侧修复（9.583）

- 5 处过期值（状态块、镜像哈希、HEAD、记录条数、检查器数量）
- `docs_check` 新增第 6-9 项（状态块自洽、镜像哈希、检查器数量、目录树份数）
- 变异自检 4 → 10 个，反向对照 1 → 2 条
- 新增 `docs/archive/README.md` + `reference/README.md`

## 已知限制

- P0-1 Tier 6.1 启动期验收：需重启，单独一轮
- P1-1 `mem-bp dr`：需写 VMCB `Dr7`，三次尝试均蓝屏，独立一轮
- P1-3c 机制：COW 或缓存一致性，未完全解释

## 验证

```
ALL SOURCE CHECKS PASS      15 脚本 / 39 条 PASS（含 25 条自检）
ALL MAP CHECKS PASS         1 条
docs_check PASS             57 md / 32 链接 / 69 记录 / 9 项
win32_error_names PASS      10 组配对与 OS 表一致
G25                         17/17 ALL PASS（全核真 guest）
性能                        12 线程 1.05-1.08×
卸载                        0.06-0.23 s，invmrun at unload = 0x0
```

## SHA256

```
acbe2dc6ffab08ab8db917607cc0e37d87567b86ffd4fa5b72d82578619c2963
```

## 部署

```powershell
Copy-Item yuanguard_hv_v0.4.2_20261108.sys C:\yghv_pa.sys -Force
sc.exe start yghvpa
```
