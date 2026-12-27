# M4 ARCH-02a 重新设计（captain 代写，fi-designer 上游模型连续 INVALID_REQUEST 后接手）

- 日期：2026-12-20（本地）
- 输入证据：`reports/M4-ARCH-02a-context-device-20261220.md`（两次事故+ t39 复测）、`M4-ARCH-02a-context-impl.md` §7–§9、`M4-ARCH-02a-crash-fix-review.md`、`work/device-arch02a-fix/arch02a-t39-load.progress.log`、`work/device-arch02a-fix/arch02a-fix-crash.progress.log`、`mem_island.c`（init_fail_stage 1..18）、`main.c:5773-5817`、`yghv_hv.cpp` CR-write 处理块（当前 ARCH-01c 旧实现）。
- 当前源码/部署状态：`bin == C:/yghv_pa.sys == 84DC9D5BA1E1CFEB1242514E0D3233EBA2E2DD8FE5584954551F87467558DCDB`（334,208 字节，BUILD_ID=20261220_113508），服务 STOPPED，boot 11:10:14；records ARCH-02 = `partial | device-current`；ARCH-02a t30/t35 热路径改动已回退到 ARCH-01c。

## 1. 已确证事实（不再重复调查）

1. **t35 的 trace 证明 `yghv_ctx_dm_init` 实机返回 0**：`ctx dm init rc=0 / ready=0 / base=0 / ram ranges=0 / max phys=0 / init failures=1` → `g_ctx_dm.valid` 从未发布，所有 bounded 读在 `valid!=1` 时提前返回 0（`ctx refusals=0`），所以 ARCH-02a 的 direct-map plain load/MmIsAddressValid 路径从未执行，**不是**崩溃原因。
2. **t39 的 trace 定位到失败点**：`ctx dm init fail stage=0x2`（`base_a != base_b`）。probe 值：`pa a=0xc7b30000, va a=0xffffb380bb33b000 → derived base a=0xffffb37ff380b000`；`pa b=0xc7b2f000, va b=0xffffb380bb33e000 → derived base b=0xffffb37ff380f000`，两者相差 `0x4000`（两页 VA 差 `0x3000`、PA 差 `0x1000`）。→ **`MmGetVirtualForPhysical(PA)` 返回的 VA 不是“固定 direct-map base + PA”的线性别名**（至少对这类 pool/page-table 页不是）；用两个 probe 的 `(va&~FFF)-(pa&~FFF)` 推同一 base 的假设在实机不成立。
3. **崩溃根因链**（与两次事故的 6008/无 dump/停在不同核心 idx 的现象吻合）：`ctx_dm_init` 失败 → 缓存无效 → CR-write 自取指（DecodeAssist=0 时）永远失败 → 全部 CR3/CR4 写进入硬件 `ExitInfo1` 回退解码；该回退只处理 `RAX/RCX/RDX/RBX` 与部分 `R8–R11`（缺 `RSI/RDI/R12–R15`）→ 写错 `newCr` 到 `StateSaveArea.Cr3/Cr4` 与 `Padding1` → guest 立即三重故障/复位（无 dump）。t39 恢复 ARCH-01c 的 CR 自取指与 `yghv_protect_guest_va_to_pa` 后正常加载/运行/卸载。
4. 历史旁证：`mem_pa.c` 9.321（direct map 不覆盖所有物理帧，base+PA 处 0x50）、`yghv_sync.c` 9.299/`npt_core.c` 9.280 注释（MmGetVirtualForPhysical 的可靠性问题）、`docs/archive` 9.250d/e（硬件 ExitInfo1 仅覆盖部分源寄存器，靠自取指补充）。

## 2. 重新设计决策

### 决策（推荐并立即采用）
- **A. 保持 ARCH-01c 已验证热路径作为受控例外（不宣称 ARCH-02a 达成）**：CR-write 自取指、NPF `HvReadGuestPt/HvDecodeStoreGva`、`yghv_protect_guest_va_to_pa`（`yghv_pt_read`）暂时保留旧实现（`MmGetVirtualForPhysical`）。在 README/records 明确写：这是有实机证据支持的受控例外，ARCH-02a 的“GIF=0 热路径零 MmGet*”目标未达成。
- **B. 先消除最脆弱的依赖：ARCH-02b 纯解码/适配器 + 完整 CR 写解码回退**。把纯解码函数（`m2/prototype/cr_decode_pure.h` + `m2/cr_decode_model.py` 的规则）接入 CR-write 处理，使其覆盖全部 16 个 GPR（RAX..R15，包含 RSI/RDI/R12–R15），并核对硬件 `ExitInfo1` 的官方位段/或直接不使用不完整的硬件字段作为唯一依据；任何解码失败不得写猜测的 `newCr`（保留旧的有校验自取指作为主路径，或将失败转为显式 bugcheck/不写）。该步不改变 RIP/NRIP/EventInj/Cr3/Cr4/TlbControl 顺序与 ABI。
- **C. bounded direct-map 方案搁置，待可靠 base 来源**：在新的 `M4-ARCH-02a-directmap-notes` 结论给出可靠、可实机验证的 direct-map base 获取方法之前，不再把 bounded 读接到热路径。若将来重启该方案，必须满足下列全部 gating 条件。

### 若要重启 bounded direct-map 读：强制 gating（不可跳过）
1. **PASSIVE 自检先行**：deriving base 必须用 ≥4 个跨越不同大小/不同分配类型的页对且全部一致（不接受两对巧合一致），或在 OS 中查到确定的 direct-map base 来源；`yghv_ctx_dm_init` 返回失败时在 trace 打印 stage。
2. **实机 PASSIVE 证据**：在部署的镜像上必须看到 `ctx dm init rc=1 / ready=1 / base!=0 / ram ranges>0 / init failures=0 / init_fail_stage=0` 之后，才允许把任何热路径切换到 bounded 路径；否则保持旧路径。
3. **hot 路径仍保留 `MmIsAddressValid(va)` 与 `MmIsAddressValid(last)` 双检**，拒绝时 fail-closed；首次启用用单独构建/单独确认的实机测试逐步验证（先 CR 读再 NPF 读），并在失败时立即回退到 `1E270791…`/`84DC9D5B…` 已知良好。
4. 任何字符串/注解不得再把“两 probe 推 base”写成已验证事实。

## 3. 分阶段实施与回退

| 阶段 | 内容 | 验证 | 回退 |
|---|---|---|---|
| S0（已完成） | t39 回退热路径到 ARCH-01c；reserve `84DC9D5B…` 并通过实机正常路径；records `partial/device-current` | 本次实机报告/证据 | `work/device-arch02a-fix/yghv_pa.1E270791.known-good.sys` + `work/m4-arch02a/backup/*.bak` |
| S1（并行） | F3 `build.bat` 加固（t44）| 默认产物保持 `84DC9D5B…` 不变；负向测试报错 | `work/f3/` backup |
| S2（下一步） | ARCH-02b：纯解码接入 CR-write 适配器，16 GPR 覆盖、失败不写猜测值；离线模型扩展（含 RSI/RDI/R12–R15、硬件 ExitInfo1 位段核对）；静态门禁 | `cr_decode` 模型 + 新增 16-GPR 用例；构建+新镜像实机加载/卸载与控制面 | 改前源码备份；基线 `84DC9D5B…` |
| S3（可选，先看 directmap-notes） | 若找到可靠 base 获取：按 §2 gating 重启 bounded 读；否则记录 ARCH-02a 关闭为 partial（例外说明） | PASSIVE trace + 分步实机 | 回到 S0 镜像 |

## 4. 需要修正的注释/文档
- `main.c:5775-5776` 注释 “The probe VAs must be direct-map aliases … MmGetVirtualForPhysical is used HERE ONLY … to obtain those aliases” 需改为已实测不成立的说明；`mem_island.c` 头注释中“direct map = base + PA”安全假设需注明 ctx_dm_init 实机失败（stage=2）。
- `yghv_hv.cpp` CR 回退块注释 “bit63 additionally means GPR is one of R8-R15” 不准确（代码仅 2 位→R8–R11），且缺 RSI/RDI/R12–R15；顺手修正注释或在 ARCH-02b 修解码。
- `docs/HANDOFF.md`/`README`/`NEXT` 已在 t42 更新为 partial/device-current 口径；后续实现若再改镜像，按硬规则同步 image-hash 并重跑 `emit_current.ps1`。

## 5. 结论

- 不把“direct-map 覆盖校验失败”继续当作根因；真正的根因是 `ctx_dm_init` 无法用 `MmGetVirtualForPhysical` 两个 probe 推出线性的 direct-map base，导致 bounded 路径从未启用，进而暴露了 CR 硬件回退解码只覆盖部分 GPR 的缺陷。
- 立即路径：保持已知良好热路径 + 推进 ARCH-02b 纯解码（补齐全 16 GPR 解码/失败不写猜测值），这是能从根上消除“CR3/CR4 写错→guest 复位”风险的最小改动；direct-map bounded 方案在此之后视可靠 base 来源再评估。
