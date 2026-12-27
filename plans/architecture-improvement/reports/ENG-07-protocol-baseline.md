# ENG-07 协议基准（静态基线 + VIEW 回复长度契约）

- 来源：S3 只读基准（2026-12-19，lead 抽查复核关键行）+ DEF-02 实机验证读数。
- 性质：静态断言为主；`sizeof/offsetof` 未经独立编译器探针固化（本次构建已编译通过，类型尺寸见下）。

## IOCTL family 与 VIEW 数值

| 项 | 值 | 依据 |
|---|---|---|
| DeviceType | `0x5947` | `hv/common/control_ioctl.h:6-11` |
| METHOD | `0`（BUFFERED） | 同上 |
| ACCESS | `0`（FILE_ANY_ACCESS） | 同上 |
| `IOCTL_YGHV_VIEW` | fn=`0x81F` → `(0x5947<<16)|(0x81F<<2)` = **`0x5947207C`** | `control_ioctl.h:143-144` |
| `YGHV_VIEW_OUT_QWORDS` | 8（64 字节） | `control_ioctl.h:145` |
| `yghv_ioctl_view_t` | `ULONG op; ULONG _pad; ULONG_PTR a,b,c;` → 32 字节（注释“40-byte input”为文档漂移） | `control_ioctl.h:140,146-152` |
| 客户端常量 | PS `IoCtl(fn)=(0x5947<<16)|(fn<<2)`；JNI `ioctl_code`；Java `ctl(fn)`；Java `FN_VIEW=0x81F` | `yghv_ctl_native.cs`、`yghv_ctl_jni.c:7-9`、`YghvCtl.java:61,149-151` |

## VIEW op 回复长度契约（DEF-02 后现状）

| op | case 位置（修复后文件） | 最少/实际写入 | `info` 设置 | 备注 |
|---|---|---|---|---|
| 9 | `control_device.c:3557` | 8 qword | `8*sizeof(UINT64)`=64 | yghv_vprobe_op |
| 10 | `:3581` | 4 qword | 32 | own/disown/allow |
| 11 | `:3610` | 4 qword | 32 | observer_at |
| 12 | `:3631` | 8 qword | 64 | hv_storm_stats |
| 13 | `:3647` | 3 qword | 24 | hv_storm_state |
| 14 | `:3677` | 8 qword | 64 | channel_stats |
| 15 | `:3711` | 8 qword | 64 | channel_selftest |
| 16 | `:3730` | 8 qword | 64 | integrity_op |

- 入口门：`in_len == 0 && out_len >= 64` 走统计路径（`out_len >= 80` 时 `info=80`）；`in_len >= sizeof(yghv_ioctl_view_t) && out_len >= 64` 进 switch；否则 `STATUS_INVALID_PARAMETER`、`info` 保持 0。
- 公共尾部（op 0–6 等）`info = 8*sizeof(UINT64)`；修复前 op 9–16 在 case 内以 `info` 初值 0 提前 return（DEF-02 根因）。
- 客户端：PS `Invoke-YghvIoctl` 保留并校验 `$returned`（`>OutputLength` 或 `OutputLength>0 && returned==0` 判失败；`-MinReturned` 声明最低必需字节）；JNI `ioctl` 仍只返回 Win32 错误码、`returned` 丢给 `ReleaseByteArrayElements` 之外未回传（**DEF-02 客户端侧 JNI 未改造**，未纳入本轮通过）。
- 夹具用例（设计，未全部落地为自动化）：returned=0 / 不足 / 恰好 / 超出 / 陈旧缓冲 / ok=false / 旧驱动等，见 `plans/architecture-improvement/schema/` 之外 S3 报告；PS 侧 `core.ps1` 校验已完成，离线 mock 未固化。
## 编译器静态断言探针（fixtures/view_layout_probe.c）

- 编译命令（实际执行）：`clang-cl /c /kernel /GS- /Zl /W0 ... /D_KERNEL_MODE /D_AMD64_ /DNTDDI_VERSION=0x0A000005 /I WDK 10.0.19041.0 {km,shared,um} /I YuanGuardHV/hv/common view_layout_probe.c` → `CL_EXIT=0`（obj 593 字节，输出到 `%TEMP%\yghv_probe_view.obj`）。
- 通过断言：`sizeof(yghv_ioctl_view_t)==32`；`offsetof(op)=0`、`_pad=4`、`a=8`、`b=16`、`c=24`；`YGHV_VIEW_OUT_QWORDS==8`；`YGHV_IOCTL_DEVICE_TYPE==0x5947`；`YGHV_METHOD_BUFFERED==0`；`YGHV_FILE_ANY_ACCESS==0`。
- 通过 IOCTL 码断言：`IOCTL_YGHV_VIEW==0x5947207C`、`IOCTL_YGHV_GET_STATE==0x59472014`、`IOCTL_YGHV_GET_PAGES==0x5947201C`、`IOCTL_YGHV_GET_TARGETS==0x59472038`、`IOCTL_YGHV_GET_CONFIG==0x5947202C`。
- 更正：早先报告中的 `0x5947087C` 是把 `Fn` 误当 `0x01F` 手算的结果，正确为 `0x5947207C`（`Fn=0x81F<<2`）。

## 离线夹具（fixtures/test_returned_contract.ps1）

- dot-source 真实 `YuanGuardHV/tools/core.ps1` 并调用纯函数 `Test-YghvReplyLength`（`Invoke-YghvIoctl` 亦调用它做返回长度校验）。
- 9 条用例全部通过（`FIXTURE_RESULT pass=9 fail=0`）：returned=0/OutLen>0 拒绝；returned=24<Min64 拒绝；returned=64==OutLen==Min 接受；returned=24==Min<OutLen 接受前缀；returned=96>OutLen 拒绝；returned=65 边界拒绝；陈旧缓冲（returned=0 带旧字节）拒绝；OutLen=0/returned=0 接受；Min=0 时 0<returned<OutLen 接受前缀。
- 局限：这是纯规则夹具，不模拟 DeviceIoControl 传输；JNI/Java 侧 returned 透传另按代码与实机测试验证。
