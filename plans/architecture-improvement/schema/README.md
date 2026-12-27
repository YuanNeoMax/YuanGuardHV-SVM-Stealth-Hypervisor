# 计划 schema（ENG-02）

本目录把 `plans/architecture-improvement/README.md` 第 2.1/2.2 节的计划规范记录落地为可校验文件。
唯一计划入口仍是上级 `README.md`；本目录只做字段、ID 与汇总校验，不改变 M0→M6 顺序。

## 文件

| 文件 | 作用 |
|---|---|
| `validate-plan.ps1` | 计划 schema 校验器（纯静态断言，只读文件、不写仓库） |
| `records.txt` | 规范记录：ENG-01..07、DEF-01..10、ARCH-01..05 共 22 条 |

## 运行

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1
```

- 退出码 0：`PASS records=<N>`；退出码 1：逐条打印 `FAIL <规则>: <ID>`。
- 可选 `-Path <文件>` 校验指定记录文件；默认读取同目录 `records.txt`。
- 不调用 `run_source_checks.ps1`、不构建、不签名、不触碰驱动或服务。

## 记录格式

每条记录 5 行（空行与 `#` 注释忽略）：

```text
id | track | priority | readiness
implementation | verification
source_commit=.. | build_config=.. | source_refs=..
evidence_ref=.. | artifact_id=.. | limitations=..
next_action=.. | rollback_ref=.. | replacement_id=..
```

文件头部用 `TOTAL ids=.. ok=.. partial=.. rejected=.. todo=..` 与 `GROUP <前缀> total=.. ok=.. partial=.. rejected=.. todo=..` 声明汇总；
校验器从记录重新派生并逐项比对，任何不一致直接 FAIL。

## 校验规则（对应 README 2.1/2.2）

- 枚举：`track`（capability/defect/engineering/architecture/research）、`priority`（P0–P3）、`readiness`（fix-ready/design-gate/evidence-needed）、`implementation`（absent/partial/present/rejected）、`verification`（unrun/static/built-current/device-historical/device-current）。
- ID 唯一；同前缀（DEF/ENG/ARCH/RSCH）编号从 1 到最大值连续，漏号 FAIL。
- 条件必填：`implementation=rejected` 时 `replacement_id` 必填；`verification=built-current|device-current` 时 `artifact_id` 必填；`implementation=present` 且 `verification=unrun` 非法。
- 必填：`source_commit`、`build_config`、`evidence_ref`、`rollback_ref`、`source_refs`。
- 派生显示：✅ 仅当 `implementation=present` 且 `verification=device-current`；🟡=`present`（非 device-current）或 `partial`；⬜=`absent`；🔴=`rejected`。
- 汇总与分组声明必须等于派生值。

## 设计假设（README 未显式规定的细节）

- `implementation=present` 但 `verification` 不是 `device-current`（如 static/built-current/device-historical）时，派生显示归为 🟡（partial），不显示 ✅，以满足“✅ 仅当 present 且 device-current”。
- `source_commit`/`build_config`/`source_refs`/`evidence_ref`/`artifact_id`/`limitations`/`next_action`/`rollback_ref` 按必填处理；`artifact_id` 仅在 built-current/device-current 时必填，其余可为空。
- RSCH 暂无具体条目，校验器只在出现时检查其连续性，不预造记录。

## 当前状态（静态断言层）

- 22 条记录（2026-12-20 01:55 本地同步）：`ok=6 partial=14 rejected=0 todo=2`；`DEF-06` 为 `present/device-current`（最终镜像 `D49DA108…` 实机加载/卸载通过）；`ENG-06`、`DEF-01`、`DEF-02`、`DEF-03`、`DEF-04` 为 `present/device-current`（见 `reports/M0-membp-device-20261219.md`、`M1-device-20261219.md`、`M1-leftovers-20261219.md`）；`DEF-05`、`DEF-07`、`DEF-08`、`DEF-10`、`ENG-04`、`ENG-05` 为 `present/built-current`；`ENG-01`、`ENG-02`、`ENG-03`、`ENG-07`、`DEF-09`、`ARCH-01`、`ARCH-02`、`ARCH-03` 为 static 层；未完成的 `ARCH-04`、`ARCH-05` 为 `absent/unrun`。
- 仅 `present` 且 `verification=device-current` 的记录计为 ✅；历史实机读数不作为本轮通过。

## 回退

- 本目录只新增文件，不修改上级 README 或仓库既有文件；回退即删除本目录（或仅删除 `records.txt` 后由上级 README 恢复）。
