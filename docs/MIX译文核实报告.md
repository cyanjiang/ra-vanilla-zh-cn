# MIX 文本全量提取与译文表核实报告

日期：2026-12-10
范围：当前游戏目录 `D:\Games\RTS\WestWood\Red Alert` 下全部 MIX，含嵌套 MIX 递归展开。
方式：纯静态解析 + dipthong 解码，未启动任何游戏进程。

---

## 1. 为什么要重新提取

上一版提取清单（`mix_strings_xcc.tsv`，6,593 条）在读取 stringtable 时用
`all(32 <= c < 127)` 过滤了所有高位字节，而 RA 的 `conquer.eng` 使用 Westwood
dipthong 压缩（字节 >= 0x80 代表常见字母组合）。因此旧清单漏掉了大量真实字符串，
不能直接用于核实译文是否被误删。

本次提取器 `github_publish/verify_mix_coverage.py`：
- 从 `i18n_inject/engine/vc_i18n.cpp` 逐字复制 `kDipCommon`/`kDipPair` 与 `Undipthong()` 逻辑；
- 用 XCC 文件名数据库（`xcc_hash_db.json`）限定真实文本成员，排除 SHP/VOC 等二进制；
- 递归展开嵌套 MIX（`general.mix`、`local.mix`、`editor.mix` 等），跳过 >60MB 的视频/音乐包；
- 校验：解码后 `Sell Structure`、`Time:%02d:%02d`、`Yes/No` 等已知条目均正确。

## 2. 提取结果

| 项目 | 数值 |
| --- | --- |
| MIX 顶层文件 | 8 个 |
| 解码后文本条目 | 69,132 条 |
| 其中 stringtable（UI 字符串） | 5,632 条 |
| 含 dipthong 编码的条目 | 3,258 条 |
| 唯一文本 | 4,573 条（stringtable 2,366 条） |

输出：`github_publish/mix_strings_full.tsv`

## 3. 与译文表核实

### 3.1 清理误删核查（本次核心）

从 git 历史 `fb7e78c`（TD/TS 清理前）取出全部原文 key，与清理后五个副本的当前表比对，
得到被删 key 共 1,574 条（`ui.tsv` 775、`vc.tsv` 64、`local.json` 735，
另有 8 条因补回而不计入）。逐条在解码后的 MIX 文本中查找：

- **命中 1 条**：`Mission failed.` → `任务失败了`
  - 原属 `local.json` 的 `ts_tutorial` 分组，被分组清理连带删除；
  - 但它真实存在于 RA 的 `EXPAND.MIX`/`EXPAND2.MIX`/`REDALERT.MIX` 的 `conquer.eng` 中，属误删。
- 已补回至 RA 专用 `vc.tsv`（引擎查表支持精确 + 归一化，可命中大小写变体），
  五个副本哈希一致：`6f520e7a4b00573dd09fff6a300606e3`。
- 补回后重新核查：**MIX 中仍存在但译文已删的条目 = 0**。

其余 1,573 条被删 key 在 RA MIX 中均无对应文本，确认清理正确。

### 3.2 覆盖率参考

当前译文表 key 合计 6,240 条（`ui.tsv` 4,179 / `vc.tsv` 406 / `ra.tsv` 542 /
`local.json` 1,113，含跨表重复）。MIX stringtable 唯一文本 2,366 条中，
686 条有译文 key、1,680 条无 key。未覆盖中仅 131 条为多英文词文本，
抽查后绝大多数是：
- `rules.ini` 等配置行与开发注释（本来就不翻译）；
- dipthong 在 `WOLAPI.MIX` 的 `.pkt` 等非 `.eng` 成员上解码不成立产生的乱码；
- 少数从未翻译过的 RA 文本（非本次清理删除，保持现状，不擅自新增）。

因此覆盖率数字不能按“未翻译率”解读，也不影响本次误删核查结论。

## 4. 产出与同步

- 核实脚本：`github_publish/verify_mix_coverage.py`、`github_publish/check_deleted_vs_mix.py`
- 完整提取清单：`github_publish/mix_strings_full.tsv`
- 误删命中明细：`github_publish/deleted_hits.tsv`（修复后为空表）
- 五个译文副本（源码、发布、构建、GitHub 暂存、游戏目录）全部同步，TD/TS 残留仍为 0。

发布包已重建：
- `ra-vanilla-zh-cn-v4.9.1-bin.zip` — 1,835,992 B，
  SHA-256 `E138899C7030CEBFB8A2BB8C31534C7ED6EB0629D9F7E5E617C2D042B269742B`
- `ra-vanilla-zh-cn-v4.9.1-source.zip` — 1,577,543 B，
  SHA-256 `5B3B7D71B5A4C52B9676ACA7BEBAE3460C34A400B54416890B2ADE02B7C303F0`

## 5. 约束

未启动游戏。运行效果（任务失败提示是否显示中文）请按约定手工测试。
GitHub 推送与 Release 仍待 PAT（`gh_token.txt`），本次未执行。
