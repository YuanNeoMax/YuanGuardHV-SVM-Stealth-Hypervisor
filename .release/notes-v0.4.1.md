# YuanGuardHV v0.4.1 — 配置不一致可见化 + 真 guest 下重测内存基准

> PATCH 版本。无 Breaking 变更，可直接从 v0.4.0 升级。

## 变更（相对 v0.4.0）

### 1. `RealGuestMode` 覆盖决定现在写进日志

**问题**：v0.4.0 反转了这个值的语义，于是带着旧约定 `RealGuestMode=1` 的机器会
**静默**退回桩模式。可观察症状是 `virt-counts: early-returns=0` ——
**而那在桩模式下也是正常读数**，所以用户分不清「你把它关了」和「它默认就是关的」。

**改法**：决定做出的那一刻（每轮加载一次）写两行日志，带上触发它的原始注册表值。

三种情形，全部实测：

| 注册表 | `early-returns` | 日志 |
|---|---|---|
| 键不存在 | 12 | **无**（默认开着，没什么可说的）|
| `=1`（旧约定）| **0** | **两行**（见下）|
| `=0` | 12 | **无**（与默认一致）|

实际输出：

```
s206 real guest DISABLED by registry (RealGuestMode non-zero = stub mode;
     9.577 inverted this meaning)
s206 RealGuestMode raw=0x0000000000000001
```

### 2. `mem-bench` 在真 guest 下重测

v0.4.0 之前所有 `mem-bench` 读数都是**桩模式**的。本轮用同一批字节重测，
判据按 9.449.4 的两道校验：`bytes` 相等（同一批字节）+ `hits` 相等（功能结论一致）。

| 模式 | B (pte) 中位数 | faster (A/B) |
|---|---|---|
| 桩 | 18,702,972 cycles | 2.16–2.47×（一个 5.12× 离群）|
| **真 guest** | **21,146,805 cycles** | **1.81–2.38×** |

**结论**：B（页表遍历 + 物理读）比 A（`MmCopyVirtualMemory`）快 **1.8–2.4×**；
真 guest 下 B 比桩模式**慢约 13%** —— 方向合理，因为 B 每次物理访问都要过 NPT 翻译。

> **判据纪律（值得单独读）**：A 的方差很大（44–89M cycles），那个 5.12× 就是
> A 抖到 88M 造成的 —— **比值不可靠，要看 B 的绝对值**。
>
> 另外，**9.449 的 3.96× 与这里的 2.4× 不能直接对比**：目标进程不同
> （javaw 32MB vs explorer 6MB）、范围不同、页密度不同。
> 只能说「同条件下重测得到上述数字」。

### 3. 修掉一份自相矛盾的文档

`docs/WINDOWS_AS_GUEST_FINDINGS.md` 在 9.573–9.577 之后同时写着「编译期封禁」和
「已打通」，而且第七节教人「删除那个 `return 0`」——**代码里已经没有那行了**。

下一个会话会照第七节操作，然后发现对不上。已修：编号归一（5.1–5.8，原本有两个
5.1/5.2/5.3/5.4），旧内容降为「历史」并保留教训，重写结论与第七节。

### 4. 新增 `docs/ISSUES.md` —— 唯一问题清单

此前清单散在 `TIER_LEDGER` / `RESUME_PROMPT` §8 / `README` 三处且互相冲突。
现在收敛为一份，按 P0–P3 分级，含版本规划与判据纪律。

## 未做（有意）

- **全核真 guest 挂机 ≥1 小时** —— operator 明确跳过。
  目前最长连续运行仍是约 30 秒 + G25 的 3 分钟。

## 验证

```
ALL SOURCE CHECKS PASS   （24 PASS / 0 FAIL）
docs_check PASS          （64 条记录，链接全通）
默认配置                 entries=12 / early-returns=12 / degraded=0
卸载                     0.406 s，invmrun at unload = 0x0
```

## 资产

| 文件 | 说明 |
|---|---|
| `yuanguard_hv_v0.4.1_20261108.sys` | 稳定镜像 |
| `…sys.sha256` / `.sha1` / `.md5` | 校验文件（标准 `hash  filename` 格式）|

```
SHA256 : 82ba3e70645b74b8146e7f4a52aa82224c92bbe514ea33457743c33dc969ba09
SHA1   : （见 .sha1 文件）
MD5    : （见 .md5 文件）
大小   : 198528 字节
```

**签名状态**：自签名 `CN=YuanGuardHV Test`（自签根，不在受信任根）。
`Get-AuthenticodeSignature` 会报 `UnknownError` —— 这是自签驱动的**正常表现**，
不是文件损坏。**校验请用哈希，不要用签名状态判断完整性。**

**运行需要**：管理员权限 + `testsigning=Yes`（+ 建议 `nointegritychecks=Yes`）。

**校验方式**：

```powershell
Get-FileHash .\yuanguard_hv_v0.4.1_20261108.sys -Algorithm SHA256
certutil -hashfile .\yuanguard_hv_v0.4.1_20261108.sys SHA256   # 交叉验证
```

## 升级注意

- **无 Breaking 变更**，注册表不用动。
- 如果你在 v0.4.0 之前写过 `RealGuestMode=1` 且**想保留真 guest**：
  删掉这个键，或改成 `0`。升级后 `progress.log` 会明确告诉你当前是哪种模式。
- 完整摘要见 [`CHANGELOG.md`](https://github.com/YuanNeoMax/YuanGuardHV-SVM-Stealth-Hypervisor/blob/main/CHANGELOG.md)。
