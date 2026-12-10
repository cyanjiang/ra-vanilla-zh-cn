# v4.9.1 — 修复动态 profile 写入路径（RA-only）

在 v4.9 基础上的修复发布，对应本仓库当前源码。

## 本次变化

- **修复 P0：动态 profile 写入路径**。启动器 `WriteProfileFile()` 的格式串
  `%svc_hooks_*.txt` 缺少目录分隔符，扫描结果被写到游戏目录的**父目录**，
  DLL 只在自身目录（游戏目录）查找，导致动态 profile 链路实际从未生效。
  已改为 `%s\\vc_hooks_*.txt`，扫描结果现在落在游戏目录内。
- **清理 TD/SUN 遗留**：删除百分比字幕 API（`LoadSubtitles` /
  `LoadMovieSubtitles` / `SubtitleAt(double)` / `ClearSubtitles`）、`td.tsv`、
  TD 专属脚本、已停用的 `vc_inject` 构建目标与过时注释。
- **清理译文表中的 TD/TS 内容**：
  - `ui.tsv` 删除 775 行 TS/TD 专属条目（泰矿、GDI/NOD 战役、CABAL、凯恩等）。
  - `vc.tsv` 删除整个 Tiberian Dawn 任务简报段（68 行）及注释中的游戏名。
  - `local.json` 删除 5 个纯 TD/TS 分组（battle / fs_mission / fs_tutorial /
    ts_mission / ts_tutorial）和 149 条专属词条。
  - `ra.tsv`、`fmv_zh-cn.tsv` 原本干净，未改动；所有副本哈希一致。
  - RA 实际使用的盟军/苏军/斯大林/谭雅/超时空传送仪等译文全部保留。
- **清理译文重复条目**：`vc.tsv` 删除 37 行简报冗余（13 组重复 key），
  `local.json` 删除 26 条跨分组重复。按引擎覆盖顺序只保留最后出现的一份，
  模拟加载后最终译文表仍为 4,976 条、逐 key 差异为 0，显示结果不变。
  大小写/单复数变体等覆盖性设计未动。详见 `docs/译文重复成因分析.md`。
- **构建脚本可移植化**：`build_inject.bat` 改用 `%~dp0` 相对路径；
  DLL 构建改为从仓库内 `assets/zh-cn/` 读取译文表，不再依赖同级
  `Vanilla-Conquer` 源码副本。
- **统一为单一译文表**：`local.json` / `ui.tsv` / `ra.tsv` / `vc.tsv` /
  `fmv_zh-cn.tsv` 五张表合并为 `i18n/zh-cn/strings.tsv` 一个文件，分
  `[STRINGS]` / `[IDS]` / `[FMV]` 三段。引擎改为单文件加载，删除旧的
  JSON/TSV 分层加载代码；`Init()` 第三参数现在指向统一表。合并精确复现
  原加载顺序与归一化展开：最终 4,526 条文本 key、542 个 RA 数字 id、
  520 条字幕，逐项比对差异为 0。五个部署点均已切换到单表，旧表从运行时
  移除，仅以只读形式归档在 `tools/legacy_tables/` 供重建。
  `[STRINGS]` 段由 4,526 条压缩到 1,186 条，分三步：
  ① 按 ASCII 大小写折叠合并 1,737 条同义变体（仅 4 组译文确实不同、各自保留）；
  ② 删除跨作品词条（Visceroid / Veinhole / Ion Cannon / Scrin / Titan 等
  TD/TS/RA2/RA3 单位建筑）与外部国家统计数据（`$X.X BLN` GDP、
  `X SQ. MI.` 国土面积等）；
  ③ **以完整 MIX 文本为权威，删除全部无 MIX 出处的条目**（1,505 条）。
  第 ③ 步先用 `tools/extract_mix_complete.py` 穷尽提取全部 8 个 MIX（含嵌套、
  NUL 分隔字符串表、`.PKT` 与 hash 命名成员），得 387,166 条文本；
  再用 `tools/filter_by_mix.py` 机械判定（规范化整行 / 拆句 / 四词短语匹配），
  白名单固化为 `tools/mix_whitelist.txt`。任务简报、地图名等经确认在 MIX 中的
  文本（如 `A Soviet convoy of Sarin nerve gas`、`Hamburger Hill`、
  `Ore Regenerates`）全部保留；不在 MIX 中的 exe 硬编码文本（如
  `2nd National Bank`、`Temple of the Tacitus`、`%d Credits`）一律清除。
  引擎新增 `g_by_text_fold` 索引与大小写不敏感回退，静态等价性校验
  1,832 个 key 零差异。
  2026-12-10 修正：上一步的过滤脚本漏剥 `Name=` / `Allies:` / `Soviet:`
  前缀，且要求至少 4 词短语，把 141 条有确凿出处的 RA 文本误删
  （Aftermath/Counterstrike 全部任务名、两个资料片主菜单按钮等）。
  其中 110 条在完整 MIX 语料中有子串证据、31 条仅见于 RA 源码
  (`wolstrng.cpp` 等 exe 硬编码字符串)。已按证据全部补回，白名单由
  1,156 增至 1,297 条，`[STRINGS]` 由 1,045 增至 1,186 条；补回清单
  见 `tools/mix_rescue_keys.tsv`。误删的 TD/TS/RA2/RA3 与外部统计
  数据仍保持清除。等价性校验 2,073 个 key 零丢失。
- 统一表 MD5：`2B593780D3C72378F277EEB1E77BB764`（170,032 B）；
  新 DLL MD5：`AFE12534F53FC0F1E745929D29AA92E9`；
  单文件启动器 MD5：`68CE144BFCB61B56706DF862313445A9`。
  （译文表为外置文件，本次仅替换表内容，DLL 与启动器未改动。）

## 沿用 v4.9 的功能

- GCC 版任务简报翻译（`CharPixelWidth` / `BGMessageBox` 内置 profile 补齐）。
- 过场字幕颜色稳定、位置下移（底边距 28px）。
- 全片字幕 520 条 / 30 部影片，按帧查表。
- 单文件启动器（内嵌 DLL）、手动目录选择、多语言框架。

## 静态验证

- DLL 与启动器均重新编译通过；死代码符号已从 MAP 中消失。
- 启动器三处部署哈希一致，内嵌 DLL 字节校验通过。
- 修复后的格式串已在源码中核对；**未启动游戏**，运行效果按约定由用户手工测试。

## 已知限制

- `CharPixelWidth` / `BGMessageBox` 仍依赖内置 profile，动态扫描器不能定位。
- VQA 字幕依赖固定结构偏移与 320×200 帧缓冲。
- 仅提供 zh-cn 语言包；字幕表文件名在引擎内固定。

## 发布包

- `ra-vanilla-zh-cn-v4.9.1-bin.zip`：单文件启动器 + `i18n/zh-cn/` + 使用说明。
- `ra-vanilla-zh-cn-v4.9.1-source.zip`：仓库源码快照。

| 附件 | 大小 | SHA-256 |
| --- | --- | --- |
| `ra-vanilla-zh-cn-v4.9.1-bin.zip` | 1,763,970 B | `CC2F120D1207F0F1C2229049403E968331241027F6568A3B05BAE67DA26EA0A3` |

源码包 SHA-256 与单文件启动器 MD5 写在 Release 页面附件列表中，避免自引用。
单文件启动器 MD5：`f5d98d558f1ecc560861fb7b0e3f1099`。

## 使用

与 v4.9 相同：把 `红色警戒中文启动器.exe` 放入 `vanillara.exe` 目录，
将 `i18n` 目录整个复制到同一目录，双击启动器并手动确认游戏目录。
