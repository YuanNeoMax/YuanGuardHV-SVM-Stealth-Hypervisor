# M0 实机复验报告：冻结镜像 mem-bp（NPF / INT3）

- 日期：2026-12-19 22:36–22:38（本地，Asia/Shanghai）
- 证据类别：**实机验证（device-current）**；本轮实际加载/卸载驱动并运行探针。
- 镜像：`C:\yghv_pa.sys` / `bin\yuanguard_hv.sys`，SHA256 `9296DB9D9C9817503D65B8053AA3364951A944F4F9E16BFB63BAEFD3536F2D6E`，314,752 字节（与 M0 基线包一致）。
- 构建配置：`206 + coexist + gnpt`（`logs/run_build729.ps1`）。
- 服务：`yghvpa`（`\??\C:\yghv_pa.sys`，DEMAND_START）。系统启动时间 2026-12-19 17:48:36，复验前后未变。
- 探针：`YuanGuardHV/tools/yghv_probe_membp.ps1`（未修改；子进程自建测试页）。
- 加载：`sc start yghvpa` → RUNNING（设备链接名 `YuanGuardHV_8123f59a`，progress log `hv entry rc=0`）。
- 卸载：`sc stop yghvpa` → STOPPED（exit 0）。

## 复验判据与实际读数

| 项 | 判据（计划 M0） | 实测 | 结果 |
|---|---|---|---|
| NPF 自建私有页 | 命中且环记录 mode/GPA/CR3 匹配 | `mem-bp add 0x301183000 0 w` → add OK；`count=1 hits=12 recorded=12 refusals=0 missed=0`；`by mode: npf=1`；drain 记录 `#1..#8 NPF W cpl=3 rip=0x7FFCF379D282 va=0x0 gpa=0x301183000 cr3=0x13CD5F000`；GPA 页 `0x301183000` | PASS |
| INT3 命中 | 命中、环匹配、`leaf_flips > 0`、`aligns ≥ 1` | `mem-bp int3 0x355C18000 0x11CF6630000 x` → int3 OK；`sys-bp-int3: intercept=1`、`applied: 12 core-flip(s), mask=0xFFF (12 core(s))`（两次读数一致）；`count=1 hits=13 recorded=13 refusals=0 missed=0`、`by mode: int3=1`、`shadow leaf flips=1`、`shadow refusals=0 last reason=0`；drain 记录 `#13 INT3 X cpl=3 rip=0x11CF6630000 va=0x11CF6630000 gpa=0x355C18000 cr3=0x2ACB85000` | PASS |
| clear/remove 无残留 | 完成后 clear/remove 无残留 | `mem-bp clear 1` → `clear OK (1)`；`mem-bp clear 2` → `clear OK (1)`；`engine selection restored to auto`（前置由 auto 设为 pte，结束后恢复 auto） | PASS |
| 正常卸载核对 | vmrun/hide/VPD 无残留 | progress log：`hv vpd residual before=0xc` → `invmrun=0x0` → `stopped=0xc` → `freed=0xc` → `slots cleared=0xc` → `reason=0x0`；`hide live at unload=0x0`；`hv live vpd after clear=0x0`；`hv live vpd at end of unload=0x0`；`regchan requests/handled/replies/reenters/rejects=0`；`dr hits/injected/stale at unload=0x0` | PASS |
| bugcheck / 事件 | 无新事件 1001/6008 | 复验时段 2026-12-19 22:31–22:38 后查询 System 日志（近 1 天）无 1001/6008；`C:\Windows\Minidump` 最新仍为 2026-12-12 23:48:12；系统启动时间仍为 2026-12-19 17:48:36（未蓝屏/未重启） | PASS |

## 附注

- INT3 阶段 `sys-bp-int3` 读数：`intercept=1 (#BP exits are ours)`；`#BP exit translation: live-walk misses=1 served from arm gpa=1 last arm gpa=0x355C18000`。
- `hide installs/restores/failures` 均为 0：本轮探针不执行 hide 操作，不属于本次 mem-bp 判据失败。
- 引擎选择：前置 `auto` → 探针设为 `pte` → 结束后恢复 `auto`。
- 范围声明：本报告只证明当前冻结镜像在本次实机加载/卸载与 mem-bp NPF/INT3 判据下通过；不代表 M1 及之后任何修复已实机验证。
- 原始输出已由工具作业 `pwsh-49a3c973ba9e43a9` 返回并据此整理；探针退出码 `PROBE_EXIT=0`。
