# M2 设计门槛汇总（2026-12-19，静态断言 + 离线模型/夹具；驱动源码未改、未做实机行为验收）

## 产物与实跑结果

| 门槛项 | 产物 | 实跑结果 |
|---|---|---|
| ARCH-01 reserve 旧协议反例 | `m2/npt_model.py` | `[topup vs take]` 1 违规、`[give vs topup]` 1 违规（free≠非空槽数/覆盖丢失）；候选代际栈随机交错 `errors=0` |
| ARCH-01 registry/PDE/读者代际 | `m2/registry_epoch_model.py` | 有界 BFS：`[old] violations=4`（读者持 VA 时合并释放→UAF）；`[new] violations=0` |
| ARCH-01 扩展（表满/池空/两区域/retired 队列） | `m2/npt_extended_model.py` | `CANDIDATE_EXTENDED_BFS states=347 violations=0`；旧协议 5 类已登记反例（来自前述模型，本脚本以登记清单汇总） |
| ARCH-02 入口/上下文清单 | `m2/verify_entry_list.py`、`ARCH-02-vmexit-context.md §1` | `ENTRY_LIST_OK entries=2`：206 主线 `yghv_hv_x64.asm:402 call SvHandleVmExit`；legacy trampoline `yghv_trampoline.S` VMEXIT return marker 197（clgi@194, VMRUN@195, stgi@233）；两套上下文分别记录 |
| ARCH-02 根清单 | `m2/entry_api_scan.py`、`m2/full_callgraph_scan.py` | 29 个 Sv* 定义，17 个不在 SvHandleVmExit 闭包（证明“全 Sv* 当根”有假阳性）；Sv* 闭包 12 个；全源近似闭包 978 函数解析、115 可达 |
| ARCH-02 纯解码 | `m2/prototype/cr_decode_pure.h` + check | `clang-cl /W4 /WX` 编译 exit 0；host 自测 `CR_PROTO_SELFTEST=PASS` |
| ARCH-02 差分语料 | `m2/cr_decode_model.py`、`m2/island_range_model.py` | `CR_DECODE_CORPUS pass=10 fail=0`；`ISLAND_RANGE_CORPUS pass=11 fail=0` |

## 状态机 / 验收对照（ARCH-01）

- 状态机：`FREE → RESERVED/PUBLISHING → READY → LEASED → RETIRED → FREE`（quiescent 后回收），详见 `ARCH-01-npt-ownership.md §2`。
- 旧协议反例（模型枚举）：topup/take 计数竞争、give/topup 覆盖+free 双计、merge 在读者持 VA 时 free（UAF）、PDE 先发/registry 后登记窗口 miss、同 PDE 无写者所有权并发 split（TOCTOU has_room）。
- 候选协议：每槽代际标签 + 单字 CAS 空闲栈（pop/push 无锁、无等待、无分配；过期 give_back 拒绝）；先 registry READY 再发布 PDE；merge 后 PT RETIRED 按读者 epoch 安全后才回收；岛内不 free（失败归 RETIRED 交 PASSIVE）。
- 稳定状态：池空 take 返回 NULL、表满 has_room/reg 拒绝并回滚、部分发布失败恢复 saved PDE/归还页（设计已定义；扩展模型含 reg 满与 retired 满阻塞边界，深度≤9）。
- GIF=0：候选 take/give_back 仅 CAS 无锁/阻塞/分配/释放；旧 `npt_reserve_give_back` 失败路径的 `MmFreeContiguousMemory` 列为 M4 必须移除项。

## 局限（如实记录）

- 模型为抽象页/区域/epoch 级，非 C 实现；`npt_extended_model.py` 的旧协议失败清单为登记汇总而非独立枚举；状态空间均有界（深度/队列/区域数限制）。
- 全源调用图是去注释后的正则近似解析（无宏/预处理器/typedef 解析）；热/冷分类表中仍有函数需逐调用点在 M4 前置中确认。
- 纯解码原型是旁路文件，未经驱动接入，未验证 RIP/EventInj/返回语义；未做实机行为验收。
- 结论：M2 设计/离线门槛项已产出并自检通过；M4 实施前仍需把候选协议落为受审查的 C 设计与回归测试，并逐根 API 分类定稿。
