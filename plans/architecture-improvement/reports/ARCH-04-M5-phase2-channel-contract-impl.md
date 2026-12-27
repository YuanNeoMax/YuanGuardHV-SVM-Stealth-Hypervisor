# ARCH-04 M5 phase-2 — 通道契约（鉴权矩阵 / 生命周期 / 协议版本）实施报告

- 任务：ARCH-04 M5 剩余三项（README M5 第 3/4/5 条）。子代理两次被上游拒绝（429 / access_rejected），由 captain 接管完成。
- 状态：离线实现与门禁完成；未改 YuanGuardHV/hv/** 运行时 C，未构建/签名/部署/加载驱动/操作设备，未重算镜像 hash。
- 基线（计划记录 t70 部署镜像）：5FD21463743DC9DF4C31DFDE55F4460790FB9D13AEE58FEDB1C037A6EB93B462 / 338,304 字节。

## 1. 目标与结论

把 M5 仍缺的三条契约从「人工描述」变成「读取真实 C 源码、可机器校验、能防回归」：

| 契约 | 结论 | 真实证据（本树实读） |
|---|---|---|
| 通道鉴权 | IOCTL 侧三项检查齐备且早于命令分派；registry 侧不存在任何 Se/owner/CR3 检查（仅 key 写 ACL） | control_device.c:725 yghv_control_ioctl_authorized（owner_process 相等、SeSinglePrivilegeCheck(SE_DEBUG_PRIVILEGE)、owner_cr3 取自 +0x028 非 0 且相等）；yghv_control_dispatch_ioctl 在 switch (code) 之前调用授权（gate@5432），失败返回 STATUS_ACCESS_DENIED；registry 源文件无 Se*/owner/CR3 字样 |
| 通道生命周期 | 先建 volatile key 再注册回调；停止时先 CmUnRegisterCallback 再清 cookie；两处 volatile key 句柄各自 close | yghv_regchan.c:371 yghv_regchan_start（REG_OPTION_VOLATILE → ZwClose → CmRegisterCallbackEx）；:411 yghv_regchan_stop（CmUnRegisterCallback(g_rc_cookie) + 清 cookie + 清 started）；:79 yghv_rc_write_response（volatile key + ZwSetValueKey + ZwClose）；g_rc_rejects 6 处拒绝计数 |
| 协议版本 / 能力位 | PING 报 protocol version 1、ops-known 由真实枚举推导；6 条命令 0..5 与枚举顺序一致，只增不改号 | yghv_regchan.c:117-120 PING（out[0]=1、out[1]=YGHV_RC_APC_RUN+1）；yghv_regchan.h 枚举；metadata registry.commands 6 条双向比对 |

结论：三条契约全部由真实源码证明，门禁 exit 0；ARCH-04 仍 absent | unrun，计划计数不变。

## 2. 交付物与改动

| 路径 | 行数 | 字节 | SHA-256（前16） | 性质 |
|---|---:|---:|---|---|
| plans/architecture-improvement/m5/channel_contract.py | 345 | 16,610 | 7D8104FC1E0DDCD3 | 新增：通道契约门禁（鉴权矩阵 / 生命周期 / 协议版本） |
| plans/architecture-improvement/m5/command_metadata_model.py | 1,347 | 67,748 | 8713D5A3F130E224 | 修改：--check 调 channel_contract.validate、--self-test 追加 15 条、打印 [INFO] 诊断 |
| README.md / docs/archive/v0.4.3/QUICKSTART.md / YuanGuardHV/tests/README.md / m5/README.md | — | — | — | 修改：统计同步 52/264/203 |

未触碰运行时 C：yghv_regchan.c（432 行 C6A3577D4F67F05D）与 control_device.c（6078 行 08BF5FA7A6137D73）哈希与本轮开始时一致；git status --porcelain -- YuanGuardHV/hv 仍为 19 项（全部来自更早轮次）。

## 3. 门禁规则

复用主模型的 mask_c_like（注释、字符串、恒假预处理全部掩码且保持行号）后再解析；未新增 PowerShell 检查器（脚本数仍 52）。

- 鉴权矩阵（IOCTL）：定位 yghv_control_ioctl_authorized 函数体，要求函数体内出现 owner_process、owner_cr3、SeSinglePrivilegeCheck、SE_DEBUG_PRIVILEGE、IoGetRequestorProcess（词边界匹配，owner_cr3_shadow 不能满足 owner_cr3），并要求存在 cr3 == ctx->owner_cr3 比较；再要求 yghv_control_dispatch_ioctl 的授权调用位置早于 switch (code)、且拒绝走 STATUS_ACCESS_DENIED。
- 鉴权矩阵（registry）：registry 源文件出现任一 SeSinglePrivilegeCheck / SePrivilegeCheck / SE_DEBUG_PRIVILEGE / owner_process / owner_cr3 / PsGetCurrentProcessId / IoGetRequestorProcess 即失败（key 写 ACL 是唯一边界；magic 只识别格式）。
- 生命周期：回调体必须使用 RegNtPostSetValueKey + yghv_rc_dispatch + yghv_rc_write_response；start 体必须含 CmRegisterCallbackEx / REG_OPTION_VOLATILE / ZwCreateKey / ZwClose / g_rc_started；stop 体必须含 CmUnRegisterCallback 且引用 g_rc_cookie；ZwCreateKey( 计数 >=2、ZwClose( 计数 >= create 计数、REG_OPTION_VOLATILE >= create 计数；g_rc_rejects 计数点 >=3。
- 协议版本：PING 的 out[0] 必须是字面量 1；out[1] 必须形如 (uint64_t)<枚举> + <n>，其基必须是枚举最后一条（YGHV_RC_APC_RUN）且推导值等于枚举条目数；6 条规范命令按 0..5 顺序编码，任何命令改号或新命令复用已有值均报错；回调必须校验 req.magic 且在 dispatch 之前；metadata registry.commands 与头文件枚举双向一致。

## 4. 负自测（15 条，全部捕获）

| 变异 | 期望错误 | 结果 |
|---|---|---|
| 删掉 SeSinglePrivilegeCheck | ioctl auth matrix broken: missing SeSinglePrivilegeCheck | PASS |
| 把 SE_DEBUG_PRIVILEGE 换成别的 LUID 名 | missing SE_DEBUG_PRIVILEGE | PASS |
| 把 owner_cr3 改名为 owner_cr3_shadow | missing owner_cr3 / owner CR3 comparison missing | PASS |
| 把授权调用改成 if (0) | dispatch does not call yghv_control_ioctl_authorized | PASS |
| registry 里塞一个假 SeSinglePrivilegeCheck | registry auth conflict: contains SeSinglePrivilegeCheck | PASS |
| 去掉 CmUnRegisterCallback | stop does not call CmUnRegisterCallback | PASS |
| REG_OPTION_VOLATILE 改成 0 | a control key is not REG_OPTION_VOLATILE | PASS |
| 去掉 ZwClose(key) | 2 ZwCreateKey vs 0 ZwClose | PASS |
| PING protocol version 1->2 | registry protocol version drift | PASS |
| ops-known 基改成 YGHV_RC_UNHIDE | registry ops-known drift: base YGHV_RC_UNHIDE | PASS |
| 命令名改号（YGHV_RC_APC_RUN -> ...RUN9） | missing command YGHV_RC_APC_RUN | PASS |
| g_rc_rejects 改名 | reject counter sites 0 < 3 | PASS |
| 去掉 yghv_rc_write_response 调用 | callback does not use yghv_rc_write_response | PASS |
| 去掉 magic 校验 | callback no longer validates the request magic | PASS |
| 基线（原始工作树 + 现元数据） | 0 错误 | PASS |

变异基线取已掩码源码，因此打在注释里的 token 不会假通过；替换用全文替换而非首个出现，避免声明行残留使变异看起来在睡觉（这两点由首轮 3 条失败暴露后修正）。

## 5. 真实命令与退出码

| 命令 | 退出码 | 关键输出 |
|---|---:|---|
| python -X utf8 plans/architecture-improvement/m5/channel_contract.py | 0 | 3 条 [INFO]：ioctl 鉴权三项（authorized@725、gate@5432）；registry 仅 key ACL（register@371 / unregister@411、volatile 2/2、rejects 6）；protocol v1、6 命令 0..5 |
| python -X utf8 .../channel_contract.py --self-test | 0 | 15 条自测全 PASS |
| python -X utf8 .../command_metadata_model.py --check --self-test | 0 | 82 条 [PASS]（含 78 条 self-test）+ 通道契约与外部子 op 的 [INFO] 诊断 |
| python -m unittest discover -s plans/architecture-improvement/m5 -p test_*.py | 0 | Ran 149 tests ... OK（本项未新增 unittest 文件） |
| YuanGuardHV/tests/arch04_metadata_check.ps1 | 0 | gate complete（model exit 0） |
| YuanGuardHV/tests/run_source_checks.ps1 -StatsPath work/m5arch04/phase2-channel/verify/check_stats.txt（干净 5.1 PSModulePath） | 0 | ALL SOURCE CHECKS PASS；scripts=52 passes=264 selftests=203 |
| plans/architecture-improvement/schema/validate-plan.ps1 | 0 | PASS records=22 |
| YuanGuardHV/tests/docs_check.ps1（YGHV_CHECK_STATS=本轮 stats） | 0 | docs PASS（43 md / 25 links / 88 records） |
| YuanGuardHV/tests/source_citation_check.ps1 | 0 | citations PASS |

统计口径：52/249/188 -> 52/264/203（+15 条 self-test，脚本数不变）。tests 目录仍 54 个检查器（52 计入 + 2 docs 只判门）。

## 6. 不变量

- 未改 IOCTL/registry 数值、ABI、结构体布局、鉴权与上下文语义；未改 build.bat；未新增/删除检查器脚本。
- 诊断行走 [INFO]，不参与 runner 的 [PASS] 计数（避免重演 9.608 类「文档计数与门禁互相牵动」死锁）。
- registry 侧的「无 Se/owner/CR3」是否定断言，删除或新增任何一项都会被读到。

## 7. 局限（如实）

- 门禁证明的是契约的形状与位置（谁在什么位置检查什么），不是运行时语义正确性：不验证 SeDebug 在真实令牌下的行为、不验证 registry ACL 的实际 DACL、不验证并发/IRQL 下的回调行为。
- 解析为文本/结构解析（掩码注释、字符串与可求值恒假预处理），依赖当前命名与格式；非常量 #if 按活跃处理。
- 协议版本判定把 out[0]=1 视为唯一合法值；未来若真的升版，必须同时改 PROTOCOL_VERSION 常量与本报告，属刻意摩擦。
- 未构建/未部署/未实机；ARCH-04 仍 absent | unrun。未做独立第二方复审（子代理两次被上游拒绝），由 captain 自跑门禁、15 条变异与 runner 替代。

## 8. 回退

- 删除 m5/channel_contract.py；撤掉 command_metadata_model.py 中 channel contract 的三处接入（validate / self-test / summary）。
- 文档计数改回 52/249/188，重跑 command_metadata_model.py --check --self-test、arch04_metadata_check.ps1、run_source_checks.ps1、validate-plan、docs_check、source_citation_check。
- 未触碰 hv/**，运行时无需回退；部署镜像保持 t70 基线 5FD21463… / 338,304 字节。
