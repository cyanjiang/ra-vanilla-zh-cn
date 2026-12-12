# Red Alert 95 简体中文注入汉化（RA-only）

![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)
![Version](https://img.shields.io/badge/version-v5.0.4-brightgreen.svg)

针对 **Vanilla-Conquer 版《红色警戒》（RA95 / `vanillara.exe`）** 的非官方简体中文汉化。
**不修改游戏源码，不修改磁盘上的游戏原始 exe/MIX**，而是在运行时由图形启动器把汉化 DLL 注入游戏进程，
挂钩文本绘制与字体函数，把英文原文实时译为中文并用自带的 CKF 点阵字体绘制到游戏原有的 8 位表面。

当前版本：**v5.0.4**（2026-12-11）。仅支持 RA，已移除 TD/C&C 相关代码与资源。

关闭启动器、直接运行原版 `vanillara.exe`，游戏就是原汁原味的英文版；汉化层只在注入后的进程里生效。

## 目录

- [汉化效果预览](#汉化效果预览)
- [为什么是注入，而且是真修](#为什么是注入而且是真修)
- [功能状态](#功能状态)
- [快速开始（二进制包）](#快速开始二进制包)
- [启动器与配置](#启动器与配置)
- [译文表与字幕可以单独改](#译文表与字幕可以单独改)
- [技术原理](#技术原理)
- [从源码构建](#从源码构建)
- [项目结构](#项目结构)
- [版本历史](#版本历史)
- [已知限制](#已知限制)
- [许可与署名](#许可与署名)

---

## 汉化效果预览

以下截图均取自真实游戏画面（Vanilla-Conquer `vanillara.exe`），展示注入汉化后的实际效果；
底层游戏美术归其权利人所有，这里只展示汉化层。

### 主菜单与设置

| 主菜单 | 战役难度设置 |
| --- | --- |
| <img src="docs/screenshots/01-main-menu.png" width="440" alt="主菜单汉化"><br><sub>主菜单：反戈一击 / 余波任务 / 开始新游戏 / 加载任务 / 多人游戏</sub> | <img src="docs/screenshots/02-difficulty.png" width="440" alt="难度设置对话框"><br><sub>难度对话框：简单 / 正常 / 困难 / 确定</sub> |

### 任务选择

| 反戈一击任务列表 | 余波任务列表 |
| --- | --- |
| <img src="docs/screenshots/03-counterstrike-missions.png" width="440" alt="反戈一击任务列表"><br><sub>阵营前缀「盟军 / 苏联」随任务名一并汉化</sub> | <img src="docs/screenshots/04-aftershock-missions.png" width="440" alt="余波任务列表"><br><sub>任务标题按条目逐项翻译</sub> |

<div align="center">
<img src="docs/screenshots/05-briefing-map.png" width="560" alt="任务简报地图"><br>
<sub>任务简报：目标文字与顶部「选项 / 动听栏」一体汉化</sub>
</div>

### 过场动画字幕

| 苏军过场 | 盟军过场 |
| --- | --- |
| <img src="docs/screenshots/06-subtitle-soviet.png" width="440" alt="苏军过场字幕"><br><sub>字幕在 VQA 解码帧缓冲内绘制，随影片调色板稳定取色</sub> | <img src="docs/screenshots/07-subtitle-allies.png" width="440" alt="盟军过场字幕"><br><sub>按真实语音帧对齐，长片不逐渐错位</sub> |

### 结算与任务横幅

| 战役结算画面 | 任务完成横幅 |
| --- | --- |
| <img src="docs/screenshots/08-score-screen.png" width="440" alt="战役结算画面"><br><sub>时间 / 指挥 / 经济 / 总得分 / 伤亡 / 建筑损失 / 阵营，按上游 ramp 取色与纵向渐变</sub> | <img src="docs/screenshots/09-mission-complete.png" width="440" alt="任务完成横幅"><br><sub>「任务完成 / 任务失败」使用专用 32px 点阵字，对称红渐变</sub> |

---

## 为什么是注入，而且是真修

《红色警戒》是一次性编译的老程序，界面文字写死在 exe 和 MIX 资源里，字体表只有 255 个单字节字形——装不下汉字。
社区里常见的做法是盖一层半透明窗口把中文"贴"上去，但那样文字和按钮是两张皮：鼠标热区、按钮按下效果、
字体颜色、字幕动画全都对不上，看着就假。

这里走的是另一条路：**用一个启动器把汉化 DLL 注入游戏进程，在游戏内部改写它自己的绘制逻辑。**

- 游戏以挂起状态（`CREATE_SUSPENDED`）启动，启动器通过 `VirtualAllocEx` + 远程线程调用 `LoadLibraryW` 把 DLL 加载进去；
- DLL 挂钩文本提取、字体绘制、按钮绘制、字幕绘制、结算面板等关键函数；
- 当游戏请求一段英文时，DLL 换成中文；当游戏要画字符时，DLL 用它自己的 CKF 点阵字库按 Unicode 码点取字模，
  按游戏原有的调色板和强度渐变规则上色。

结果就是中文直接长在游戏原本的按钮、菜单和字幕位置上：按钮还是那个按钮，按下效果和原版一模一样；
过场字幕还是在 320×200 的解码帧缓冲里逐字绘制；结算标签的颜色和纵向渐变也按上游 `SCOREFNT.FNT` 的
intensity 机制复刻，和英文版同一质感。**没有任何覆盖层，没有改写一个字节的游戏文件，关闭启动器就是原版英文游戏。**

### 贯穿项目的硬性约束

1. **不改上游源码** —— 不 fork、不重编主程序；
2. **不改磁盘上的游戏文件** —— `vanillara.exe` 与各 MIX 包保持原样；
3. **不写死 RVA 作为主路径** —— hook 地址以运行时动态扫描为主，内置精确 profile 只作兜底；
4. **兼容 MSVC 与 GCC 两种编译器** —— 两种 `vanillara.exe` 的汉化表现一致。

---

## 功能状态

| 功能 | 状态 |
| --- | --- |
| 主菜单、任务选择、阵营选择 | 已汉化；按钮与字体为真修，阵营名称颜色与英文版一致；余波任务名逐条翻译（如「盟军：弃子」） |
| 任务简报 / 任务说明 | 已汉化；按字符边界换行，不截断、不挤压 |
| 选项页 | 已汉化；OK 按钮与主界面对话框均已汉化 |
| 消息框 / 确认框 | 已汉化；绘制前按中文真实字宽测量布局，不出现超大对话框；Yes / No 显示「是 / 否」 |
| 战役结算 / 统计面板 | 已汉化；标签逐项按上游 ramp 取色并复刻纵向渐变 |
| 任务结束横幅 | "Mission Accomplished / Failed" → "任务完成 / 任务失败"，对称红渐变，32px 宋体点阵 |
| 过场动画字幕 | 在 VQA 320×200 帧缓冲内、缩放之前绘制；单文件 SRT 按真实语音时间对齐，颜色与影片调色板解耦 |
| 游戏中单位 / 建筑名称 | 依赖游戏原有文本路径，随界面一并汉化 |
| 多人游戏 | 未专门测试；汉化层对联网流程不敏感，但不在承诺范围内 |

已验证环境：Vanilla-Conquer 构建的 `vanillara.exe`，Windows；MSVC 与 GCC 两种构建均支持。

---

## 快速开始（二进制包）

你需要：

- Vanilla-Conquer 构建的 `vanillara.exe`（MSVC / GCC 两种构建均可）及配套游戏数据；
- 本项目的汉化文件。从 [Releases](../../releases) 下载 `ra-vanilla-zh-cn-v5.0.4-bin.zip` 并解压。

然后：

1. 把 `红色警戒中文启动器.exe` 放到 `vanillara.exe` 所在目录。
2. 把压缩包里的 `i18n` 目录**整个**复制到同一目录，得到 `<游戏目录>\i18n\zh-cn\`。
3. 双击启动器；如未自动识别，手动选择游戏目录，语言选 `zh-cn`，点击启动。
   启动器把内嵌 DLL 释放到游戏目录，以挂起状态启动 `vanillara.exe`，注入后恢复运行；后台线程在游戏退出后清理临时 DLL。
4. 首次运行若 Windows 弹出 SmartScreen 提示，选 *更多信息* → *仍要运行*。

> 压缩包内**不含**游戏原始 exe、MIX 或其他游戏资源；请自行准备合法的游戏数据。
> 根目录的 `vc_i18n_inject.dll` 仅用于校验，启动器使用自己内嵌的 DLL。

---

## 启动器与配置

启动器为单文件图形界面，界面语言随 `Language` 在中文 / English 间切换：

- **游戏目录**：可手动浏览选择，自动识别 `vanillara.exe` / `vanillara.exe.msvc` / `vanillara.exe.gcc` 三种文件名；
- **界面语言 / 游戏语言**：游戏语言下拉框扫描 `i18n\` 下带 `fnt10.ckf` 的子目录（未找到语言包时提示）；
- **播放过场时显示中文字幕**：勾选（默认）则在 VQA 过场中绘制中文字幕，取消勾选则关闭字幕钩子、播放原版无字幕过场；
- **开始游戏**：以注入方式启动汉化版；另有「英文原版」「使用说明」「打开目录」三个按钮。
  「使用说明」依次查找游戏目录与启动器目录下的 `使用说明.txt`（回退 `ReadMe.TXT`），找不到时弹提示。

顶部状态徽章显示组件是否就绪（绿=就绪 / 红=不完整）。启动后窗口自动隐藏，游戏退出时清理临时 DLL 并关闭。

配置保存在启动器同目录的 `ra_launcher.ini`，不读取注册表；`GameDir` 留空即可，首次运行手动选择一次后会自动记住。相关键：

| ini 键 | 含义 |
| --- | --- |
| `GameDir` | 游戏目录；留空表示首次运行手动选择 |
| `Language` | `0`=中文界面，`1`=英文界面 |
| `GameLang` | 游戏语言包目录名，默认 `zh-cn` |
| `NoVqa` | `0`=显示过场中文字幕（默认），`1`=关闭字幕钩子 |

---

## 译文表与字幕可以单独改

游戏里的译文来自 `<游戏目录>\i18n\zh-cn\strings.tsv`，两个分区共用一个文件：

- `[STRINGS]`：英文原文 → 中文（含大小写归一化变体）；
- `[IDS]`：RA 字符串表数字 id → 中文。

改完保存、重启游戏即可生效，**不需要重新编译 DLL**。DLL 查表带大小写不敏感回退，译文写法可任意。

过场字幕在独立的 `<游戏目录>\i18n\zh-cn\subtitles.srt`（36 部影片、533 条），以
`# movie: <影片>.vqa` 分段，时间用标准 SRT 时码（HH:MM:SS,mmm），锚定到音轨真实语音帧；
想调某句出现时间，找到对应 `# movie:` 段改那句的时码即可，改完同样无需重编译。
该文件缺失只是不显示过场字幕，不影响其它汉化。启动器里取消勾选「播放过场时显示中文字幕」时，
它会给游戏进程设置 `VC_I18N_NOVQA=1`，DLL 随即停用字幕钩子——这同样不需要重编译。

新增语言包：复制 `i18n\zh-cn\` 整个目录改名为 `i18n\<语言>\`，目录内只需 `strings.tsv` 和 `fnt*.ckf` 字库
（需要任务横幅时可加 `fnt32.ckf`）。

---

## 技术原理

### 运行链路

1. 启动器以 `CREATE_SUSPENDED` 启动游戏，`VirtualAllocEx` 写入 DLL 路径，
   `CreateRemoteThread(LoadLibraryW)` 注入后 `ResumeThread` 恢复运行；
2. DLL 运行时解析 exe 的 `.pdata` 异常表枚举函数边界，按引用与指令语义定位
   `Buffer_Print` / `String_Pixel_Width` / `ProgEnd` / `ForceCD` / `VQA_Open` / `VQA_Play` /
   `WWMessageBox::Process`，生成 `vc_hooks_<ts>_<img>.txt`；内置 profile 仅作兜底；
3. 文本路径经 `Hooked_BufferPrint → TranslateNs(...)` 换成中文，宽度由 `Hooked_StringWidth` 同步计算；
4. 字符路径由 CKF 引擎按码点取字模，写回游戏原有的 8 位表面；结算标签按上游 ramp 取色、复刻纵向渐变。

### 关键实现要点

- **字幕颜色与调色板解耦**：主体色槽与描边索引在影片打开时一次性锁定、全片复用，调色板指针也只定位一次，
  字幕颜色不再随 VQA 逐帧调色板漂移而闪动。
- **字幕时间对齐**：以音轨 ASR 的真实语音帧（15fps）为锚，第一句即与语音同步，长片不逐渐错位。
- **双构建适配**：内置 MSVC / GCC 两份 profile；GCC 精简符号通过反汇编语义补齐
  `Char_Pixel_Width`、`BGMessageBox` 等 hook。
- **渐变复刻**：结算标签照 `SCOREFNT.FNT` 字模内建的纵向 intensity 分档取色，中文与英文同一质感；
  任务横幅照 `VCR.FNT` 机制用对称红渐变绘制。

---

## 从源码构建

环境：Visual Studio 2022 Build Tools（MSVC 14.52.37025）、Windows SDK 10.0.26100.0、CMake + Ninja。

1. `tools\build_inject.bat` → 生成 `build_inject\vc_i18n_inject.dll` 及配套 `i18n/zh-cn/`。
2. 把生成的 DLL 复制到 `ra_launcher\vc_i18n_inject.dll`（`ra_launcher.rc` 通过 `RCDATA` 内嵌它）。
3. `ra_launcher\build_launcher.bat` → 生成 `ra_launcher\ra_launcher.exe`，即单文件启动器。

两个 `.bat` 都使用 `%~dp0` 相对路径；`i18n_inject/CMakeLists.txt` 顶部的 SDK 工具路径按本机实际安装位置修改。
`tools/build_srt.py` 与 `tools/make_unified_table.py` 是字幕/译文表的构建工具，依赖一次性生成的中间语料，
这些中间数据不随本仓库分发。

> 测试纪律：需要测试时先通知，由人手工进行；不要用脚本自动启动游戏、模拟按键点击、自动导航菜单或自动截图判断结果。

---

## 项目结构

```
README.md                 本文档
LICENSES.txt / GPLv3_EA_ADDITIONAL_TERMS.txt  许可与 EA 附加条款
docs/screenshots/         汉化效果截图
assets/zh-cn/             发布用单一译文表 strings.tsv 与字幕 subtitles.srt
i18n_inject/              汉化 DLL 源码（hook、CJK 引擎、符号解析、CKF 字库）
  engine/                 ckf/vc_i18n 引擎与 fnt*.ckf 字库
ra_launcher/              单文件 GUI 启动器源码（C++/Win32）与动态扫描器
tools/                    构建脚本（bat/Python）
```

---

## 版本历史

- **v5.0.4**：结算画面英文标签全部汉化，按上游 ramp 与纵向 intensity 渐变复刻质感；任务完成/失败横幅中文化并改用专用 `fnt32.ckf`（32px 宋体）放大一倍；
  补全 Yes / No 按钮与余波 `Allies: PAWN` 任务名译文；重玩确认框改为绘制前按中文字宽测量，不再出现超大对话框；
  启动器界面重排（修复底部文字截断），主按钮简化为「开始游戏」，「使用说明」改为打开 `使用说明.txt`，新增过场中文字幕开关。
- **v5.0.3**：补全 OK 按钮汉化（白名单补入 `OK → 确定`）。
- **v5.0.2**：彻底修复部分场景字幕颜色闪动——主体色槽、描边索引、调色板指针整部影片一次性锁定，不再重选。
- **v5.0.1**：修复过场字幕颜色逐帧闪动（主体色槽与描边索引不再每帧重挑）。
- **v5.0**：过场字幕独立为单文件 `subtitles.srt`（36 部 / 533 条），按真实语音帧对齐；补齐遗漏影片字幕。
- **v4.9.1**：译文表合并为单一 `strings.tsv` 并压缩去重；修复动态 profile 写入路径。
- **v4.9**：修复 GCC 版任务简报不翻译（补齐 GCC profile 的 `Char_Pixel_Width` / `BGMessageBox`）。
- **v4.8**：过场字幕位置下移约 20 像素。
- **v4.7 / v4.6**：字幕颜色改为挑选画面未用调色板槽并加滞回，不再随影片调色板改变或闪烁。
- **v4.5**：动态通用 hook 定位，不再依赖固定版本/编译器；识别 MSVC / GCC 三种 exe 文件名。
- **v4.4**：依据官方英文剧本全面校对过场字幕，统一专有名词译法。
- **v4.3 / v4.2**：全量过场动画字幕与字幕框架。
- **v4.0 及更早**：多语言包、图形启动器、全量汉化等基础功能。

---

## 已知限制

- `CharPixelWidth` / `BGMessageBox` / `WWMessageBox::Process`（确认框测量）三个 hook 目前仍来自内置 profile，
  启动器的动态扫描器尚不能定位它们；全新构建需依赖内置地址或人工更新 profile。
- VQA 字幕依赖 `VQAConfig+0` 的回调槽、帧缓冲句柄 `+0x10` 与 320×200 分辨率；
  非标准分辨率或改过 VQA 实现的构建可能不生效。
- 字幕颜色锁定色槽的代价：若某部影片恰好使用了被锁定色槽对应的颜色，该色在画面中会被统一显示为字幕黄；
  实测 VQA 通常留有未用索引，影响可忽略。
- 多人游戏未专门测试。
- 当前仅提供 `zh-cn` 语言包；引擎只读取每个语言包目录中的 `strings.tsv`。

---

## 许可与署名

非官方社区作品，与 Electronic Arts 无关联；不授予任何 EA 商标权。
上游 Vanilla-Conquer 引擎按 GPLv3 + EA 附加条款发布，完整条款见
`GPLv3_EA_ADDITIONAL_TERMS.txt`；其他组件与字体说明见 `LICENSES.txt`。
若公开分发，请注意 CKF 字库由 SimHei/SimSun 字形生成，微软字体再分发需遵循其 EULA，
必要时应替换为可再分发字体后重新生成 CKF。

*截图与游戏美术归其权利人所有，这里只展示汉化层。*
