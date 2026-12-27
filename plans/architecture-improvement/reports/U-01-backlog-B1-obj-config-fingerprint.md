# U-01 遗留 backlog B-1：obj 缓存不感知 `-D` 定义集（captain 只读审计）

> 2026-12-27，captain 只读审计。来源：U-01 期间 audit-dev 对 captain 裁决的反驳（经 captain 核实成立）。
> 本文件是工作项固化，不是修复；修复需另立切片。

## 缺陷确认（逐行证据）

| 位置 | 现行为 | 缺陷 |
|---|---|---|
| `YuanGuardHV/build.bat:434-437` | `if exist "%BIN_DIR%\%~n1.obj" ( echo %1.c ^(cached^) & exit /b 0 )` | 只问「obj 存在吗」，不问「obj 是否由本次配置产出」 |
| `YuanGuardHV/tools/obj_freshness.ps1:87-100` | 三种删除条件：obj 缺失 / obj 比 `.c` 旧 / obj 比最新 `.h` 旧 | **只比 `LastWriteTimeUtc`，完全不看 `-D` 定义集** |

两者叠加 ⇒ **obj 缓存不保证与本次编译配置（`CFLAGS` / `YGHV_HV_DEFS` 里的 `-D`）一致**。

## 可观测后果

同一 `bin\` 目录先后服务两种配置（ship = 206+B+GNPT，legacy = 其它 step）时，第二次构建会**直接复用第一次的 obj**，链出的镜像既非纯 206 也非纯 legacy。

实测印证（U-01 期间，同一批 73 个 obj、只换编译定义后按 `:no206` 链接）：
- `LNK1120` 自报 **62** 个未解析符号
- 前缀分布：58×`yghv_hv_*` + 3×`Yghv*`（`YghvHvCoopUnload`/`YghvHvEntry` 等）+ 1×`Sv*`（`SvInvlpgaByVa`）
- audit-dev 独立 73-obj 链接得 **51**；`51 ⊆ 62`，反向差集为空 —— 两个数都是正确读数，差异来自两个定义集

## 为什么这不是「注释数字写错」

`build.bat:43` 注释写「62 unresolved」，数字本身正确。真正的问题是**该数字会随 obj 定义集变化**，因此：
- 它不是一个稳定的、可写进文档的量；
- 任何依赖它的断言都会在不同的 obj 状态下产生不同的结论。

## 收敛方向（三选一，需评估）

| 方案 | 做法 | 代价 | 风险 |
|---|---|---|---|
| **A. 按定义指纹分目录** | `bin\206\` 与 `bin\legacy\`，obj/sys/map 各归其位 | 改 build.bat 产物路径；门禁读路径需同步 | 中（路径涟漪广） |
| **B. obj 旁存配置指纹文件** | 编译后写 `x.obj.cfg`（`-D` 集合哈希）；`:compile` 命中前比对该文件 | 改 build.bat + obj_freshness | 低（增量小） |
| **C. 只登记不改** | 文档写明「切配置前必须清理 `bin\*.obj`」 | 零改动 | 依赖人记得（最弱的保证） |

**captain 倾向 B**：改动面最小、不牵动产物的既有路径、可被门禁静态断言（「obj 存在但 `.cfg` 缺失或哈希不符 ⇒ 必须重编」），且能给出可执行的验收命令。

## 建议验收（若采纳 B）

1. 用配置 X 构建 → 记录 `bin\*.obj` 与其 `.cfg` 哈希；
2. 切配置 Y 再构建 → `obj_freshness` 必须删除全部 obj（因 `.cfg` 哈希不符），日志出现 `stale obj removed: ... [config changed]`；
3. 同一配置连跑两次 → 第二次全部 `(cached)` 且产物哈希与第一次相同（`/Brepro` 同源同像）；
4. 产物哈希：配置 X 两次构建均 == `E8DE39AB25591B446DF05AB0E3EAF9ABC19F8E13E20B12C4EE2B49A3BA698451`。

## 定位

- **不属于 U-01**（U-01 是执行环境唯一化，已关闭）；
- 属构建系统卫生，**登记为 U-09（构建系统整体迁移）的候选前置项**；
- 在 U-02 / U-03 / U-04 / Rust 化推进期间不阻塞任何一项，但**任何涉及 build.bat 的新切片都必须先知道自己会受此影响**。