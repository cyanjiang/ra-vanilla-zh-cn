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
| `ra-vanilla-zh-cn-v4.9.1-bin.zip` | 1,834,674 B | `05122D4B8111234FE4DB94E8BDBC95CAED03AD12F8B7CA263A3DD14C310B1F5A` |

源码包 SHA-256 与单文件启动器 MD5 写在 Release 页面附件列表中，避免自引用。
单文件启动器 MD5：`f5d98d558f1ecc560861fb7b0e3f1099`。

## 使用

与 v4.9 相同：把 `红色警戒中文启动器.exe` 放入 `vanillara.exe` 目录，
将 `i18n` 目录整个复制到同一目录，双击启动器并手动确认游戏目录。
