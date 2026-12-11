# Red Alert 95 简体中文注入汉化（RA-only）

针对 **Vanilla-Conquer 版《红色警戒》（RA95 / `vanillara.exe`）** 的非官方简体中文汉化。
**不修改游戏源码，不修改游戏原始 exe/MIX**，而是在运行时由图形启动器把汉化 DLL 注入游戏进程，
挂钩文本绘制与字体函数，把英文原文实时译为中文并用自带 CKF 点阵字体绘制到游戏原有的 8 位表面。

当前版本：**v5.0.4**（2026-12-11）。仅支持 RA，已移除 TD/C&C 相关代码与资源。

## 主要特性

- **单文件启动器**：内嵌注入器与汉化 DLL，译文/字库独立放在 `i18n/<语言>/`，不打包游戏本体。
- **图形化目录选择**：手动选择 `vanillara.exe` 所在目录，支持 `vanillara.exe` / `.msvc` / `.gcc` 构建。
- **单一译文表**：UI 译文合并为 `i18n/<语言>/strings.tsv` 一个文件，内含
  `[STRINGS]`（英文原文→中文，含归一化变体）、`[IDS]`（RA 字符串表数字 id）
  两个分区；不再有多表叠加与优先级覆盖。
- **过场动画字幕（单一 SRT 文件）**：hook `VQA_Open` / `VQA_Play`，在 320×200 解码帧缓冲内绘制中文；
  全部字幕集中在 `i18n/<语言>/subtitles.srt` 一个文件，以 `# movie: <影片>.vqa` 分段
  （36 部、533 条），时段用标准 SRT 时码，锚定到音轨真实语音帧；改时间只改对应时码即可。
- **动态符号定位**：启动器运行时解析 PE/.pdata 枚举函数边界，按 RIP 引用与指令语义定位
  `BufferPrint` / `StringPixelWidth` / `ProgEnd` / `ForceCD` / `VQA_Open` / `VQA_Play`，
  生成 `vc_hooks_<ts>_<img>.txt`；内置 profile 仅作兜底。
- **MSVC/GCC 双构建适配**：内置两份 profile，GCC 简报 hook 地址已按反汇编语义补齐。

## 快速开始（二进制包）

1. 从 [Releases](../../releases) 下载 `ra-vanilla-zh-cn-v5.0.4-bin.zip` 并解压。
2. 把 `红色警戒中文启动器.exe` 放到 `vanillara.exe` 所在目录
   （例如 `D:\Games\RTS\WestWood\Red Alert\`）。
3. 把压缩包里的 `i18n` 目录**整个**复制到同一目录，得到 `<游戏目录>\i18n\zh-cn\`。
4. 双击启动器；如未自动识别，手动选择游戏目录，语言选 `zh-cn`，点击启动。

> 压缩包内**不含**游戏原始 exe、MIX 或其他游戏资源；请自行准备合法的游戏数据。
> 根目录的 `vc_i18n_inject.dll` 仅用于校验，启动器使用自己内嵌的 DLL。

## 目录结构

```
i18n_inject/        汉化 DLL 源码（hook、CJK 引擎、符号解析、CKF 字库）
  engine/            ckf/vc_i18n 引擎与 fnt*.ckf 字库
ra_launcher/        单文件 GUI 启动器源码（C++/Win32）与动态扫描器
assets/zh-cn/       发布用单一译文表 strings.tsv 与 CKF 字库
docs/               需求规格、审计报告与复核结论
tools/make_unified_table.py  由旧表重建 strings.tsv 的脚本
tools/legacy_tables/ 旧五表的只读归档（仅供重建，不随发布包分发）
tools/build_inject.bat   DLL 构建脚本（相对路径，可移植）
translations/       翻译过程表（批次原文/译文）
```

## 从源码构建

环境：Visual Studio 2022 Build Tools（MSVC 14.52.37025）、Windows SDK 10.0.26100.0、CMake + Ninja。

1. `tools\build_inject.bat` → 生成 `build_inject\vc_i18n_inject.dll` 及配套 `i18n/zh-cn/`。
2. 把生成的 DLL 复制到 `ra_launcher\vc_i18n_inject.dll`（`ra_launcher.rc` 通过 `RCDATA` 内嵌它）。
3. `ra_launcher\build_launcher.bat` → 生成 `ra_launcher\ra_launcher.exe`，即单文件启动器。

两个 `.bat` 都使用 `%~dp0` 相对路径，换机器时需按本机 MSVC/SDK 版本修改顶部变量。

## 已知限制

- `CharPixelWidth` / `BGMessageBox` 两个简报 hook 目前仍来自内置 profile，
  启动器的动态扫描器尚不能定位它们；全新构建需依赖内置地址或人工更新 profile。
- VQA 字幕依赖 `VQAConfig+0` 的回调槽、帧缓冲句柄 `+0x10` 与 320×200 分辨率；
  非标准分辨率或改过 VQA 实现的构建可能不生效。
- 当前仅提供 `zh-cn` 语言包；引擎只读取每个语言包目录中的 `strings.tsv`，
  增加语言包时只需提供该文件与 CKF 字库，无需改代码。
- 审计详情与已修复项见 `docs/` 下的审计报告与复核结论。

## 许可与署名

非官方社区作品，与 Electronic Arts 无关联；不授予任何 EA 商标权。
上游 Vanilla-Conquer 引擎按 GPLv3 + EA 附加条款发布，完整条款见
`GPLv3_EA_ADDITIONAL_TERMS.txt`；其他组件与字体说明见 `LICENSES.txt`。
若公开分发，请注意 CKF 字库由 SimHei/SimSun 字形生成，微软字体再分发需遵循其 EULA，
必要时应替换为可再分发字体后重新生成 CKF。
