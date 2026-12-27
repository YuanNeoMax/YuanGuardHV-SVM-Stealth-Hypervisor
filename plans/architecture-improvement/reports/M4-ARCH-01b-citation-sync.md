# M4 ARCH-01b 文档行号引用同步记录（t20 / records-integrator）

- 日期：2026-12-20 06:42（本地，Asia/Shanghai）发起与修改；最终门禁见 §5。
- 角色：records-integrator（记录维护；未改源码/检查器/bin/部署、未执行设备操作、未 commit/push、未改 `.gitignore`）
- 任务：t20（attempt 1，attempt_id `198d2727-a54c-4935-8dd9-56b94bd7f6aa`）
- 写出范围：`docs/PLAN.md`（仅 242/243 两行中的 npt 引用数字）、`docs/HANDOFF.md`（仅 2836/2838/2879/2905/3032/5297/7843 的 npt 引用数字）、本报告。
- 结论：**source_citation_check PASS（exit 0）**；**docs_check PASS（exit 0，无 SKIP，带 `YGHV_CHECK_STATS`）**；**validate-plan PASS records=22（exit 0）**。引用计数与基线相同（123 citations / 122 resolved / 1 `[HIST]` / 28 fenced），仅把 12 处已语义漂移的 npt 数字更新到当前 ARCH-01b 源码的实读落点。

## 1. 开工只读核对

- 当前源码（t20 全程前后复核一致）：
  - `YuanGuardHV/hv/arch/npt_core.c`：**1549 行**，SHA-256 `2BB57E0EFF0D1CFEBB2AEBA60C6AFAF67766726072F5367466A6F415A104859A`，mtime `2026-12-20 06:29:35`。
  - `YuanGuardHV/hv/common/npt.h`：**172 行**，SHA-256 `28E65CAA3C4D9C962D987F1A4BE94F820392E594BD0A7000DB9F5BAB81E2DEF9`，mtime `2026-12-20 06:24:13`。
  - 候选构建产物 `bin/yuanguard_hv.sys`：`0811C5C2359983F69EE76ACFF1533407E01C7E1E2EDA7A7380346F8621CA99A4`/324,480（t16 最终构建 `BUILD_ID=20261220_062943`，未部署）；已部署 `C:\yghv_pa.sys` 仍 `43E7226F…`/321,920（ARCH-01a）；`yghvpa` STOPPED（只读查询）。t20 未触碰任何二进制/部署。
- 开工基线门禁（改动前）：`validate-plan` `PASS records=22`（exit 0）；`docs_check`（`YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt`）`[PASS] docs: 43 md files, 25 links, 88 records...`（exit 0 无 SKIP）；`source_citation_check` `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 [HIST]; 28 fenced`、`[PASS]`（exit 0）。**注意**：检查器只验证“文件存在、行号在范围内、该行非空”，不验证语义；本次漂移引用旧数字恰好都落在非空行上，故基线 PASS 不代表引用正确（与 t16 实施报告 §4.1 一致）。
- 依据：`reports/M4-ARCH-01b-registry-impl.md` §4.1 漂移清单。t20 未照抄数字，逐条实读当前 `npt_core.c`/`npt.h` 目标行确认语义（见 §2）。

## 2. 改动清单（旧 → 新，及当前目标行实读）

当前 `npt_core.c` 由 ARCH-01b 的 registry 原子槽/发布顺序/同 PDE 写者串行实现使 `:102` 之后整体下移（1549 行；`npt_get_pt` :783 注释/:804 定义、`npt_split_2mb_to_4kb` :1013、`npt_merge_4kb_to_2mb` :1088、`npt_page_is_large` :1229、`npt_set_page_perm` :1330、`npt_cleanup` :1458、`g_npt_res` :233、`npt_reserve_topup` :454-522）。

### 2.1 `docs/PLAN.md`（仍 588 行；242/243 两行共 5 处数字替换，npt.h:51 未动）

| 行 | 旧引用 | 新引用 | 当前目标行实读（SHA-256 `2BB57E0E…`） | 说明 |
|---|---|---|---|---|
| 242 | `main.c:581` 经 `npt_core.c:797` 的 `npt_split_2mb_to_4kb` | `main.c:581` 经 `npt_core.c:1013` 的 `npt_split_2mb_to_4kb` | `:1013`: `int npt_split_2mb_to_4kb(npt_mgr_t*m,uint64_t g){` | 旧 797 现为 `npt_get_pt` 附近注释；新 :1013 为函数定义行。保留符号+行号。 |
| 242 | `pt_reg` 只有 256 槽（`npt.h:51`） | **未改** | `npt.h:51`: `#define NPT_PT_REG_CAP 256` | 当前 `npt.h` 仍 :51，未漂移。 |
| 243 | `npt_merge_4kb_to_2mb`（`npt_core.c:857`） | `npt_merge_4kb_to_2mb`（`npt_core.c:1088`） | `:1088`: `int npt_merge_4kb_to_2mb(npt_mgr_t *m, uint64_t g, uint32_t *fail_idx, uint64_t *detail) {` | 旧 857 现为 `npt_pt_reg_stats` 附近；新 :1088 为函数定义。 |
| 243 | 建表时的 `npt_identity_map_range`（现 `npt_core.c:751`；… merge 也在 `npt_core.c:946` 写回） | 建表时的 `npt_identity_map_range`（现 `npt_core.c:926`；… merge 也在 `npt_core.c:1190-1191` 写回） | `:926`: `e2[p1].all=pa\|NPT_LARGE_PAGE_FLAGS;`；`:1190`: `desired_large = (base & 0x000FFFFFFFE00000ULL) \| refFlags \| NPT_LARGE_PAGE_FLAGS;`；`:1191`: `if (InterlockedCompareExchange64((volatile LONG64 *)&pd[p1].all,`（CAS 写回开始） | identity map 大页建表写入现 :926；merge 由直接写改为 `desired_large` 计算 + 64 位 CAS 写回，现 :1190-1191。 |
| 243 | `npt_set_page_perm`，现 `npt_core.c:1053`：`large_page` 时直接改 PDE，作用整 2MB | `npt_set_page_perm`，现 `npt_core.c:1330`：`large_page` 时直接改 PDE，作用整 2MB | `:1330`: `int npt_set_page_perm(npt_mgr_t*m,uint64_t g,uint64_t f){`；`:1338-1339`: `if(pd[p1].large_page){ e=&pd[p1];` | 旧 1053 现为 `npt_split_publish`/`npt_split_4k_safe` 附近；新 :1330 为函数定义，:1338-1339 证实 large_page 时改 PDE。 |

### 2.2 `docs/HANDOFF.md`（8135 行，未改动其它行；7 行共 7 处数字替换）

| 行 | 旧引用 | 新引用 | 当前目标行实读 | 说明 |
|---|---|---|---|---|
| 2836 | 现行 9.381b 注释见 `npt_core.c:583` | `npt_core.c:783` | `:783`: ` * 9.381b: NO MmGetVirtualForPhysical FALLBACK.` | 旧 583 现为旧 reserve 注释附近；新 :783 为该注释（`npt_get_pt` 定义现 :804）。 |
| 2838 | `npt_core.c:583` 明写 `9.381b: NO …` | `npt_core.c:783` | 同上 | 同上；“当时 302 行”历史措辞不变。 |
| 2879 | 表格 现行 9.381b 注释见 `npt_core.c:583` | `npt_core.c:783` | 同上 | 同上；保留旧行号 302 的历史引述。 |
| 2905 | （`npt_core.c:962-970`） | （`npt_core.c:1229-1237`） | `:1229`: `int npt_page_is_large(npt_mgr_t*m,uint64_t g){`；`:1233` `if(!m||!m->pml4_va)return 0;`；`:1235` `if(!pd||!pd[p1].present)return 0;`；`:1236` `return pd[p1].large_page?1:0;`；`:1237` `}` | 旧 962-970 现为 `npt_split_publish` 的 claim/CAS 段；本句主语是 `npt_page_is_large` 对三种情况返回 0，当前精确落在 :1229-1237（t16 报告 §4.1 给出定义 :1229，这里按实际函数体取完整范围）。 |
| 3032 | `npt_merge_4kb_to_2mb`（`npt_core.c:857`） | `npt_merge_4kb_to_2mb`（`npt_core.c:1088`） | 同 PLAN `:1088` | 旧 857 非 merge；新 :1088 定义。 |
| 4924 | 围栏内 `hv/common/npt.h:29  MmGetVirtualForPhysical is empirically unreliable…` | **未改** | `npt.h:29`: ` * MmGetVirtualForPhysical is empirically unreliable on this build (selective` | 未漂移，仍在围栏引文内，保留。 |
| 5297 | 新代际栈 `g_npt_res` 见 `npt_core.c:224` | `npt_core.c:233` | `:233`: `static YGHV_NPT_RESERVE g_npt_res;` | 旧 224 现为 reserve 结构/静态实例前注释；新 :233 为定义行。旧 `g_npt_res_va[]` 已删除的历史说明不变。 |
| 7843 | 新 `npt_reserve_topup` 见 `npt_core.c:442-508` | `npt_core.c:454-522` | `:454`: `void npt_reserve_topup(void) {`；`:522`: `}` | 旧 442 现为前序注释；新函数体 :454-522（含新增的 PA 记录/清空）。保留旧协议行号 194 的历史说明。 |

### 2.3 `npt.h` 引用核对

- `docs` 中的 `npt.h` 引用仅两处：`docs/PLAN.md:242` 的 `npt.h:51`（`#define NPT_PT_REG_CAP 256`，仍 :51）与 `docs/HANDOFF.md:4924` 围栏内 `npt.h:29`（仍为 MmGetVirtualForPhysical 说明）。t16 虽将 reserve API 声明移至 `npt.h:157-168`、新增 `YGHV_NPT_RES_HANDLE`/`npt_pt_reg_t` 字段，但 docs 未引用这些具体行号，故 **npt.h 引用无需改动**。

## 3. 修改方式与约束遵守

- 全部用 `tools.edit` 字面精确替换：PLAN.md 4 次 edit 共 5 处数字（其中 :751/:946 在同一 edit）；HANDOFF.md 5 次 edit 共 7 处数字（4 次单处 + `:583` 三处以 `replace_all` 一次同步）。合计 12 处数字、9 行。未改文字措辞、未改任何符号名、未新增/删除引用、未新增 `[HIST]`。
- 未改 `docs/HANDOFF.md` image-hash 行（仍 `43e7226f…` 对应仍部署的 ARCH-01a `43E7226F…`/321,920）与 t12 部署口径注释；未改 `docs/HANDOFF_NEXT_SESSION.md`、`docs/PLAN.md` 其他行、检查器、源码、`bin/`、`C:/yghv_pa.sys`、`plans/architecture-improvement/README.md`、`schema/records.txt`。
- 旧漂移 token 扫描：`PLAN.md`/`HANDOFF.md` 中 `npt_core.c:797/857/751/946/1053/583/962/224/442` 已无残留（仅新引用/历史“旧行号 302/113/194”文字保留）。

## 4. 范围外观察（未改，供后续记录任务参考）

- `docs/HANDOFF_NEXT_SESSION.md` 仍是 t12 的 ARCH-01a 同步版：踩坑 2 的锚点清单（`npt_core.c 115F880D…/1263 行`、`:797/:857/:993/:962-970/:1053/:1181/:224/:442-508/:583`、`npt.h:110/133-144`）及开工提示词中的当前镜像/部署/记录状态已于 ARCH-01b 后过时（当前源码 `2BB57E0E…`/1549 行、`npt.h 28E65CAA…`/172 行；候选 `0811C5C2…`/324,480 未部署）。t20 的写出范围仅 `docs/PLAN.md` 与 `docs/HANDOFF.md`，未改 NEXT；archive 后续记录任务（与 records/README 更新一起）重写 NEXT。
- `plans/architecture-improvement/README.md`：§1.2 ARCH-01 行的链接锚点（`#L92/#L259/#L329/#L622/#L797/#L857`）与「M4 执行记录」中 ARCH-01a 行号/状态待后续 records 任务更新为 ARCH-01b 当前态；`plans/architecture-improvement/m2/ARCH-01-npt-ownership.md` 的历史基线横幅仍适用（旧协议，非现行）。`schema/records.txt` 的 ARCH-01 仍为 ARCH-01a 的 `present/device-current`（待 ARCH-01b 记录任务按证据更新）。
- `npt.h` 行号本身因 t16 增加句柄/registry 结构而整体后移（`npt_reserve_free_count` 原 :133→现 :157，`npt_reserve_topup` 原 :141→现 :165，`npt_split_4k_safe` 原 :110→现 :134），但 docs 仅引用 `npt.h:51`/`:29`（未动），source_citation_check 不报错；t16 实施/设计报告中旧行号属历史记录，未改。

## 5. 最终门禁输出（改动之后，workdir `D:/yuanguard`）

| 命令 | 退出码 | 输出摘要 |
|---|---|---|
| `powershell -NoProfile -ExecutionPolicy Bypass -File plans/architecture-improvement/schema/validate-plan.ps1` | 0 | `PASS records=22` |
| `YGHV_CHECK_STATS=D:/yuanguard/logs/m3-gates-t4/check_stats.txt; powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/docs_check.ps1` | 0 | `[PASS] docs: 43 md files, 25 links, 88 records, index rows agree, highest number 9.783, archive counts agree`（无 SKIP） |
| `powershell -NoProfile -ExecutionPolicy Bypass -File YuanGuardHV/tests/source_citation_check.ps1` | 0 | `123 citation(s) in 5 document(s); 122 resolved to a real, non-blank line; 1 line(s) marked [HIST], 28 inside fenced blocks`；`[PASS] citations: every source citation points at a real, non-blank line`；自检 6 项全 PASS；两条 `[INFO]` 既有同名歧义提示（README.md 6 处、build.bat 2 处）非失败 |

- 改后只读复核：`docs/PLAN.md` 588 行，SHA-256 `CF66F0B00336E2A261812C43DBBD016865F0B8D7A801E2935CA0A6F5D1AC0919`，mtime 06:40:50；`docs/HANDOFF.md` 8135 行，SHA-256 `FE7B54B82349A4DCA09C78303B2A57663E4148FC1DF93FA5F6020E85488AAC4C`，mtime 06:40:50；源码 `npt_core.c` 仍 `2BB57E0E…`/1549 行、`npt.h` 仍 `28E65CAA…`/172 行（未变）。
- 最终门禁已复跑通过；源码哈希前后一致，未触发任何构建/部署/设备操作。
