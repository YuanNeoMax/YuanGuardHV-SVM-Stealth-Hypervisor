# M1 遗漏补齐报告（2026-12-19 22:52–23:10）

证据类别：静态断言 + 离线夹具（临时目录/计划 fixtures）+ 实机验证（单独标注）。

## 1. ENG-07 固化（静态/离线层）

- **ABI 探针** `plans/architecture-improvement/fixtures/view_layout_probe.c`：用真实 clang-cl + WDK 10.0.19041.0 km 头编译（仅 /c，不链接，输出 `%TEMP%\yghv_probe_view.obj`），`CL_EXIT=0`。断言通过：`sizeof(yghv_ioctl_view_t)==32`、offsetof op=0/_pad=4/a=8/b=16/c=24、`YGHV_VIEW_OUT_QWORDS==8`、设备类型/方法/权限常量。
- **纠正**：`IOCTL_YGHV_VIEW` 实测编码 `0x5947207C`（`Fn=0x81F<<2`），早先 S3/报告里的 `0x5947087C` 是把 Fn 误当 `0x01F` 的手算错误；同时验证 GET_STATE `0x59472014`、GET_PAGES `0x5947201C`、GET_TARGETS `0x59472038`、GET_CONFIG `0x5947202C`。
- **离线 returned 契约夹具** `plans/architecture-improvement/fixtures/test_returned_contract.ps1`：dot-source 真实 `tools/core.ps1` 的纯函数 `Test-YghvReplyLength`，9/9 用例通过（`FIXTURE_RESULT pass=9 fail=0`）：returned=0/OutLen>0 拒绝、returned=24<Min64 拒绝、returned=64==OutLen==Min 接受、24==Min<OutLen 接受前缀、96>64 拒绝、65 边界拒绝、陈旧缓冲 returned=0 拒绝、OutLen=0/returned=0 接受、Min=0 时有效前缀接受。

## 2. DEF-02 客户端补齐（实机验证）

- **JNI** `yghv_ctl_jni.c`：抽出 `do_ioctl`，新增 `ioctlReturned(..., jintArray returnedOut)` 返回 Win32 错误码并带出 `lpBytesReturned`；失败时输出数组以 `JNI_ABORT` 丢弃（不把部分缓冲交回 Java）；旧 `ioctl` 保留。JNI DLL 已重编。
- **Java** `YghvCtl.java`：新增 `ioctlChecked`（`state`/`target`/`list-pages`/`list-hooks`/`list-targets`/`config`/`unprotect` 的 GET_* 走它），规则：returned==0 或 > 数组长度 → 错误码 13；returned<最低必需长度 → 错误码 13；`list-pages`/`list-targets` 额外校验 `returned` 字段与 `lpBytesReturned` 的一致性（8+n*24 不超过返回长度）；`config` 缓冲修正为驱动 `yghv_protect_config_t` 的 16 字节（此前 8 字节会导致 0x7A ERROR_INSUFFICIENT_BUFFER）。
- **实机读数**（加载镜像 `95198C36…`，服务 RUNNING 期间）：
  - `java YghvCtl state` → `state: active=0 pid=0 page_count=0` exit 0
  - `java YghvCtl list-pages` → `list-pages: returned=0` exit 0
  - `java YghvCtl list-targets` → `list-targets: returned=1`（清零占位槽 `active=0 pid=0 cr3=0x0 pages=0 hooks=0`）exit 0
  - `java YghvCtl target` → `target: active=0 pid=0 cr3=0x0 page_count=0 hook_count=0` exit 0
  - `java YghvCtl list-hooks` → `returned=0` exit 0
  - `java YghvCtl config` → `config: auto_disarm=1 deny_status=0xC0000022` exit 0（修正后）
  - `java YghvCtl unprotect` → `unprotect: OK (...)` exit 0
- 离线：`Test-YghvReplyLength` 夹具 9/9（见上）；PS `Invoke-YghvIoctl` 已改为调用该纯函数。

## 3. DEF-03 Java protect→unprotect 闭环（部分验证）

- 尝试：启动 `test/Sleepy` 靶子 JVM（pid 6864，自建 4096 字节缓冲），`java YghvCtl protect 6864 4` 结果为 `set-target OK`、`enumerated 32 pages`、所有 `ADD_PAGE` 返回 Win32 error 0x5，故 `start()` 未执行；随后 `java YghvCtl unprotect` 仍输出清零 OK，`state` active=0/pid=0/page_count=0，`list-pages returned=0`。
- 结论：unprotect → FN_CLEAR 与零残留校验路径在“无保护状态”和“protect 部分失败（target 已设置）”两种实机状态下均通过；**完整的 armed→unprotect 闭环未取得**（ADD_PAGE 0x5 的拒绝原因未深究，留作后续）。

## 4. DEF-04 YGHV_NO_DEVICE=1 独立构建实机验证

- 构建：`YGHV_BAREMETAL_STEP=206 YGHV_206B_COEXIST=1 YGHV_206B_GNPT=1 YGHV_NO_DEVICE=1` 直接跑 `build.bat`（不走 run_build729.ps1 以免覆盖日志）→ `NODEVICE_BUILD_EXIT=0`、`Build SUCCESS`、`docs PASS`；镜像 `17BA89161D730084AC3F26257B58BD368D0D653E4FA33C3120EBE1AB5BFA2BCE`（290,688 字节）。
- 第一次尝试因 180 秒超时被杀（当时在 source_citation_check）；放宽等待后完整构建成功。随后发现第一次部署因服务仍在 RUNNING 导致 `Copy-Item C:\yghv_pa.sys` 失败（文件占用）而沿用旧镜像——先 `sc stop yghvpa` 后重新部署，确认 `deployed hash == 17BA8916…`。
- **实机加载**：`sc start yghvpa` → RUNNING；注册表 `DeviceName` 值 **absent**；progress log 无 `dev: link name` 行，出现 `hv entry rc=0x0`；`yghv_ctl.ps1 state` 失败 `CreateFile \\.\YuanGuardHV failed, Win32 error 0x2`（无设备符合 NO_DEVICE 契约）。
- **实机卸载**：`sc stop yghvpa` → STOPPED（exit 0，未挂起）；系统启动时间仍为 2026-12-19 17:48:36；近 15 分钟无 1001/6008；证明 cleanup 在未初始化 remove lock 时为 no-op（DEF-04 守卫生效）。
- **恢复**：从 `%TEMP%\yghv_bin_backup_95198` 恢复默认 `95198C36…` 的 sys/map/manifest 到 bin，重新部署到 `C:\yghv_pa.sys`，`verify_artifact.ps1 -DeployCheck` → PASS；服务最终 STOPPED。

## 5. 遗留

- Java armed→unprotect 完整闭环未跑通（ADD_PAGE 0x5 原因未查）。
- 离线夹具目前覆盖 PS 纯函数层；JNI/Java 的 returned 校验无独立 mock 自动化（以实机命令验证）。
- 未提交、未 push；工作树改动见 `git status`。
