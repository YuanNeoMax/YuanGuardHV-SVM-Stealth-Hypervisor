# YuanGuardHV v0.5.1 — M0–M5 架构改进与工程治理落地 + U-01..U-04 + M6 结构拆分

> PATCH 版本：无 Breaking 变更，可直接从 v0.5.0 升级。

## 变更范围

v0.5.0..v0.5.1（M0–M5 架构改进 + U-01..U-04 + M6 结构拆分 + 仓库卫生）。

## M0–M5 — 架构改进与工程治理（首次随本版发布）

- **M0 可信基线与工程门禁**：独立构建入口（compile-only / link / gates / sign / verify）、签名顺序、产物身份清单、`verify_artifact -DeployCheck`、`emit_current.ps1`。
- **M1 协议与设备可用性修复**：DEF-01 设备发现统一（`YghvDevice\DeviceName`）、DEF-02 回复长度契约、DEF-03 Java unprotect、DEF-04 NO_DEVICE 清理。
- **M2 设计门槛**：ARCH-01 NPT 所有权/回收模型 + ARCH-02 VMEXIT 上下文清单与纯 CR 解码（离线模型 + 反例）。
- **M3 生命周期与就绪**：DEF-05 局部回滚（FI-1..FI-4 实机 PASS）、DEF-06 核心状态 + 启动屏障（created=12 ready=12 failed=0）、ARCH-03 owner/phase 台账（13 项，U-02 后 13→15）。
- **M4 低层落地**：ARCH-01a reserve 代际空闲栈、ARCH-01b PT registry、ARCH-01c reader-epoch 延迟回收、ARCH-02a 岛内上下文、ARCH-02b 纯解码 + DECODEASSIST、ARCH-02c 每 VCPU 遥测（avg_ticks 1195.7 → 1108.3，改善 7.3%）。
- **M5 服务/注册表/通道边界**：`command_metadata.json` 单一来源 + `arch04_metadata_check.ps1`；ARCH-04 M5 ETW/HIDE/APC typed shared services（`*_svc_exec`）；IOCTL 与 registry 鉴权各自定义；追加式能力位（U-03）。

## Added — 新能力

### U-03 能力注册表（协议 v1.1，追加式）

`YGHV_RC_PING` 保持 v1 契约 `out[0]=1`（协议版本）与 `out[1]=(uint64_t)YGHV_RC_APC_RUN + 1`（ops 数）**逐字不变**，追加 `out[2]` op 位图、`out[3]` 能力位图（ETW/HIDE/APC/GNPT/READER_EPOCH/TYPED_SVC）、`out[4]`/`out[5]` 位宽（64）。

位定义在 `hv/common/yghv_capability.h`；每个能力位由编译期宏推导（`#if defined(YGHV_ETW_SERVICE_H)`、`YGHV_206B_GNPT`、`YGHV_NPT_READER_SLOTS > 0`），另有「能力位 ⇄ op 位图」自洽断言。**实机读数：`out=[0x1,0x6,0x3F,0x3F,0x40,0x40]`**。

### U-03 客户端常量生成

`plans/architecture-improvement/m5/gen_client_consts.py` 从 `command_metadata.json` + 头文件布局 + 适配器回复投影三层交叉校验，生成 `tools/yghv_client_consts.ps1` 与 `tools/yghv_client/YghvClientConsts.java`（各 117 常量）；`--check` 检测漂移、`--verify-clients` 19/19 组与现网客户端一致。

### U-01 构建主线唯一化

`build.bat` 在三个变量为空时自动补齐 `206 / COEXIST=1 / GNPT=1`（无需 env）；非 206 目标在编译前 fail-closed（exit 1，提示 `YGHV_LEGACY_OPT_IN=1`）；旧路径保留为显式 legacy 实验目标。

### U-02 NPT 代际回收

ARCH-01a/b/c（reserve 代际空闲栈、PT registry、reader-epoch 退休）；F-1 协议硬化 —— claim 成功后复检 `min_active`，不再静默则原子回滚到 RETIRING（防御性硬化；当前源码路径不可达，不是线上 UAF 修复）。

### U-04 VMEXIT 测试元数据表

`plans/.../m2/vmexit_route_table.json` 覆盖 `SvHandleVmExit` 全部 38 个 `case VMEXIT_*`（rip_class：ADVANCE 31 / INJECT 4 / HOLD 3）；**热路径仍是显式 switch，不做函数指针插件化**（按规划结论）。

## Changed

- **M6 结构拆分（纯搬运，行为不变）**：`control/` 域（`control_protect.c`、`control_mem.c`）、`features/*_adapter.c`（7 个）、`protect_*.c`、`common/yghv_trace.c`；`main.c` 旧实验代码由 `YGHV_EXPERIMENT` 门控（默认 1）。
- `run_source_checks.ps1`：并行 + 结果缓存；`build.bat` 纳入缓存键；缓存键扩展 `.psm1`。
- 共享 PowerShell 模块 `Yghv.CScan.psm1`、`Yghv.ProbeCommon.psm1`。
- `tests/` 各检查器适配拆分后的文件布局。

## Fixed

- `irql_contract_check.ps1` 的 `$badMsg` 从未 throw：间接调用违规只打印 `[irql] FAIL:` 仍 exit 0；现补 `throw $badMsg`（合成树：修前 exit 0 → 修后 exit 1）。
- 客户端 DEF-01/02：设备名由驱动发布到 `YghvDevice\DeviceName`；回复长度契约在每个回复调用处校验。

## Removed

- **不规范的孤儿 tag `v0.4.1` / `v0.4.2` / `v0.4.3` 及其 GitHub Release**：它们指向 `backup/pre-rewrite-20261129-1231` 分支上的提交（不在 main 历史里），且 Release 发布时间晚于 v0.5.0，使 GitHub「Latest」错误显示为 v0.4.3。镜像仍在 `.release/` 归档。
- `yghvtest.etl`（8 KB ETW 测试捕获，9.773 误提交）移出仓库；`.release/notes-v0.4.{1,2,3}-rel.md` 三份草稿移出。

## Breaking

无。

## Verification

- `run_source_checks.ps1`：ALL SOURCE CHECKS PASS，EXIT=0，[FAIL]=0，`scripts=56 passes=309 selftests=225`；`docs_check` / `eol_check` / `source_citation_check` 全 EXIT=0。
- 实机回归（镜像 `316095C3…`）：load 3/3、ioctl_channels 18/18、registry_channels 10/10、pt 10/10、apc 10/10、unload 4/4、final 7/7；inject 16/18（2 项为已知 early op14 未采到）；**hide 为偶发 flaky（两次分别在不同路径），已记录待跟踪**。
- 测试后系统状态干净：SCM STOPPED，boot 未变，无新 1001/6008/41/1000，Minidump 未变。

## 镜像

```
文件    yuanguard_hv_v0.5.1_20261227.sys
大小    340,352 字节
SHA256  316095C36EFD85A76277E551CF4605190682A85BF65CDD56D3AD3BF5DF55F8EF
```

## 已知限制

- hide 在 v0.5.1 实机回归中出现偶发 flaky（unhide 返回 ok=1 但目标 ticks 停止推进/页面仍为 0）；未确认回归，待跟踪。
- 裸函数指针 `g_cold_fn()` 仍不被 `irql_contract_check` 正则计为 badIndirect（未扩识别范围）。
- U-04 结论：VMEXIT 热路径不做插件化；冷路径函数指针适配器评估为暂不做（四项门槛无一全过）。
