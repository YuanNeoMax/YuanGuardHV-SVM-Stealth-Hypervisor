# ARCH-02c F2 Info 后续 + control_ioctl.h:277 注释修正（t69，2026-12-25）

- 证据类别：静态/离线模型 + 干净重建（不改 C 行为；无新实机操作）。
- 背景：ARCH-02c 复审 arch02c-review 的 F2 Info（telemetry 模型盲区：reset 竞态/布局抽取断言）与 t54 遗留的可选一行注释（control_ioctl.h:277 旧窗口措辞 0x60..0x8D）。

## 1. control_ioctl.h:277 注释修正
- 改：`YuanGuardHV/hv/common/control_ioctl.h` 第 277 行注释 `(of 0x60..0x8D)` → `(of 0x40..0x8D)`（与 `YGHV_HV_EXITCODE_LO 0x40` 实际窗口一致）。纯注释、行数不变（1560 行）。
- 哈希：`C5AE5CBE…`（t54 后）→ `D95A52D7B57FD5231DE34B474A167220E2D1166AD8BB9222C3761E93D279C511`；备份 `work/m3arch03/backup/control_ioctl.h.t69pre.bak`。
- 测试：`ioctl_parity.ps1`、`command_parity.ps1`、`ioctl_buffer_size.ps1`、`ioctl_output_bounds.ps1`、`op_table_check.ps1`、`struct_layout_check.ps1` 全部 exit 0。
- 干净默认重建：`BUILD_ID=20261225_192704`，BUILD_EXIT=0，Build SUCCESS，check stats 48/178/122；镜像仍逐字节 **`0FA2281DF03C0DC670E1B1034544AFD5AD4C800BD4B7E56F8EF3F97A845C3972`/338,304**（map `C03B1F95…`/256,789 同）；manifest 刷新 `198E3CAB…` 19:30:50；`bin==C:\yghv_pa.sys==0FA2281D…`，服务 STOPPED；未部署新镜像（同一镜像）。

## 2. telemetry_model.py F2 Info 后续（T10/T11）
- 改：`plans/architecture-improvement/m4/telemetry_model.py` 188→262 行；SHA `50C6B270…` → `347DE15D9501C0706E47D9E62D74FC50ACD66D5DF6A8524805EBB92895C2E0DE`；备份 `work/m4-arch02c/backup/telemetry_model.py.t69pre.bak`（50C6B270…）。
- **T10 reset 竞态语义**（reset 非停止世界）：并发 writer + reset_tsc 后 (a) reset 永不清 exits/byCode/vmmcalls（8000/8000 保留），quiesce 后 tsc total/count 归零；(b) 并发快照不出现负值、total≥count×5（允许 total/count 跨槽瞬时非配对窗口）。3 条断言。
- **T11 源码布局抽取**（仅 --source）：剥注释后从 `yghv_hv.cpp` 正则抽取 `YGHV_HV_TELE_SLOT` 结构字段顺序 exits/byCode/vmmcalls/handlerTscTotal/handlerTscCount/pad、偏移 exits@0/byCode@8/vmmcalls@632/tscTotal@640/tscCount@648/pad@656、字段求和 sizeof=704=STRIDE、4 条 static_assert 文本（sizeof 704/64B 对齐/byCode 8B 对齐/SLOTS==SVM206_MAX_VPD）、宏 SLOTS 64/CODES 78/PAD 48、HvTeleSlot mask `((UINT64)(UINT_PTR)VpData >> 12) & YGHV_HV_TELE_MASK`、读 helper 至少 3 处 `HvTeleLoad64(&g_yghv_hvTele[i].`、reset 循环 InterlockedExchange64 total/count。10 条断言。
- 运行结果（2026-12-25）：基础 `ARCH02C_TELEMETRY pass=30 fail=0`（T11 无源时 INFO 跳过不计）；`--source D:\yuanguard\YuanGuardHV\hv\arch\yghv_hv.cpp` → **`ARCH02C_TELEMETRY pass=43 fail=0`**（30 + T10 3 + T11 10），exit 0。
- 局限：模型仍为手写 Python 镜像 + 文本抽取（非编译后执行证据）；T10 的粗锁模型只验证语义不变量，不模拟 x64 内存序；T11 依赖当前源码命名/格式。

## 3. 记录
- records.txt：ARCH-02 的 evidence_ref/limitations 追加 t69（ARCH-02c 复审 F2 Info 后续 DONE；control_ioctl.h:277 注释已修 D95A52D7…；重建 192704 镜像仍 0FA2281D…）；计数不变（ok=9 partial=11 todo=2）。
- README（plans）：ARCH-02c 局限 6 的 F2 Info 标 DONE（t69），新增 t69 小段；NEXT 更新模型计数与剩余待办。
