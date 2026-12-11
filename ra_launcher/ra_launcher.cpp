// RA 中文启动器 — 原生 Win32，无外部依赖
// 内嵌图形界面 + 注入器逻辑 + 汉化 DLL（RCDATA）。
// 译文表 i18n/zh-cn 放在所选游戏目录；不含游戏原始 exe。
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdint.h>
#include <vector>
#include "universal.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")

static const int WIN_W = 560;
static const int WIN_H = 560;

static const int ID_TITLE  = 1001;
static const int ID_SUB    = 1002;
static const int ID_STATUS = 1003;
static const int ID_LABEL_DIR = 1004;
static const int ID_EDIT_DIR  = 1005;
static const int ID_BROWSE    = 1006;
static const int ID_INFO1  = 1007;
static const int ID_INFO2  = 1008;
static const int ID_LABEL_LANG = 1009;
static const int ID_COMBO_LANG = 1010;
static const int ID_LABEL_GAME = 1011;
static const int ID_COMBO_GAME = 1012;
static const int ID_CHK_SUB   = 1013;   // 过场中文字幕复选框
static const int ID_RULE1     = 1014;   // 分区横线（自绘）
static const int ID_RULE2     = 1015;
static const int ID_BIG    = 2001;
static const int ID_EN     = 2002;
static const int ID_HELP   = 2003;
static const int ID_OPEN   = 2004;
static const int ID_FOOT   = 9999;

static HFONT g_fontTitle = nullptr;
static HFONT g_fontSub   = nullptr;
static HFONT g_fontBody  = nullptr;
static HFONT g_fontBtn   = nullptr;
static HFONT g_fontSmall = nullptr;
static HBRUSH g_redBrush = nullptr;
static HBRUSH g_badgeBrush = nullptr;   // 浅绿底：就绪
static HBRUSH g_badgeErrBrush = nullptr;// 浅红底：未就绪
static HPEN   g_rulePen = nullptr;      // 分区线
static bool g_ready = false;
static bool g_subtitles = true;         // 过场中文字幕开关（写入 VC_I18N_NOVQA）

// 配置：游戏目录 + 界面语言，保存在启动器同目录的 ra_launcher.ini
static wchar_t g_gameDir[MAX_PATH] = { 0 };
static wchar_t g_gameExePath[MAX_PATH] = { 0 };
static wchar_t g_iniPath[MAX_PATH] = { 0 };
static int  g_lang = 0;              // 0 = 简体中文, 1 = English (界面语言)
static bool g_noLangEvent = false;
static wchar_t g_gameLang[64] = { 0 }; // 游戏内语言包目录名，如 zh-cn
static std::vector<wchar_t*> g_langPacks; // i18n/ 下可用的语言包目录名

// ---- 双语文本表 --------------------------------------------------------
struct UiText {
    const wchar_t* winTitle;
    const wchar_t* title;
    const wchar_t* sub;
    const wchar_t* ready;
    const wchar_t* notReady;
    const wchar_t* labelDir;
    const wchar_t* browse;
    const wchar_t* browseTitle;
    const wchar_t* infoI18n;
    const wchar_t* infoAdapt;
    const wchar_t* labelLang;
    const wchar_t* labelGameLang;
    const wchar_t* chkSubtitles;
    const wchar_t* noLangPack;
    const wchar_t* langZh;
    const wchar_t* langEn;
    const wchar_t* big;
    const wchar_t* en;
    const wchar_t* help;
    const wchar_t* openDir;
    const wchar_t* foot;
    const wchar_t* errIncomplete;
    const wchar_t* errTitle;
    const wchar_t* errLaunchTitle;
    const wchar_t* errNotFoundFmt;
    const wchar_t* errNotX64;
    const wchar_t* errExtract;
    const wchar_t* errCreateFmt;
    const wchar_t* errAllocFmt;
    const wchar_t* errWriteFmt;
    const wchar_t* errThreadFmt;
    const wchar_t* errLoad;
    const wchar_t* msgLaunched;
};

static const UiText kZh = {
    L"红色警戒 中文启动器",
    L"  红色警戒  ·  简体中文版",
    L"  汉化启动器 · 可自定义游戏目录",
    L"组件已就绪（译文表独立）",
    L"组件不完整：请检查游戏目录",
    L"游戏目录：",
    L"浏览...",
    L"选择红色警戒游戏目录",
    L"译文表：i18n\\<语言包>（独立，可随时更新）",
    L"通用适配：任意编译器/版本主程序自动识别",
    L"界面语言：",
    L"游戏语言：",
    L"播放过场时显示中文字幕",
    L"（未找到语言包）",
    L"简体中文",
    L"English",
    L"开始游戏",
    L"英文原版",
    L"使用说明",
    L"打开目录",
    L"启动后本窗口自动隐藏，游戏退出后清理并关闭",
    L"组件不完整。\n请确认所选目录中有 vanillara.exe（或 .msvc/.gcc 变体）和 i18n\\zh-cn 译文表文件夹。",
    L"无法启动",
    L"启动失败",
    L"找不到游戏：%s",
    L"游戏 exe 不是 64 位版本，无法注入。",
    L"无法从程序内释放汉化 DLL。",
    L"启动游戏失败：%lu",
    L"注入失败：VirtualAllocEx %lu",
    L"注入失败：WriteProcessMemory %lu",
    L"注入失败：CreateRemoteThread %lu",
    L"游戏进程无法加载内嵌的汉化 DLL。",
    L"游戏已启动（已注入汉化）"
};

static const UiText kEn = {
    L"Red Alert Chinese Launcher",
    L"  Red Alert  ·  Chinese Edition",
    L"  Chinese language launcher · Custom game folder",
    L"Ready (translation tables are external)",
    L"Incomplete: check the game folder",
    L"Game folder:",
    L"Browse...",
    L"Select the Red Alert game folder",
    L"Translations: i18n\\<pack> (external, updatable)",
    L"Auto-adapt: detects any compiler / build",
    L"UI language:",
    L"Game language:",
    L"Show Chinese subtitles during cutscenes",
    L"(no language pack found)",
    L"\x7b80\x4f53\x4e2d\x6587",   // 简体中文
    L"English",
    L"Start Game",
    L"English Original",
    L"Read Me",
    L"Open Folder",
    L"Window hides on launch; temporary files cleaned when game exits",
    L"Components missing.\nMake sure vanillara.exe (or a .msvc/.gcc variant) and i18n\\zh-cn exist in the game folder.",
    L"Cannot Start",
    L"Launch Failed",
    L"Game not found: %s",
    L"The game exe is not 64-bit; injection unavailable.",
    L"Failed to extract the language DLL.",
    L"Failed to start game: %lu",
    L"Injection failed: VirtualAllocEx %lu",
    L"Injection failed: WriteProcessMemory %lu",
    L"Injection failed: CreateRemoteThread %lu",
    L"The game process could not load the language DLL.",
    L"Game started (Chinese patch injected)"
};

static const UiText& T() { return g_lang == 0 ? kZh : kEn; }

static HFONT MakeFont(int pt, int weight, const wchar_t* face) {
    HDC dc = GetDC(nullptr);
    int px = -MulDiv(pt, GetDeviceCaps(dc, LOGPIXELSY), 72);
    ReleaseDC(nullptr, dc);
    LOGFONTW lf = {};
    lf.lfHeight = px;
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = DEFAULT_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    wcscpy_s(lf.lfFaceName, LF_FACESIZE, face);
    HFONT f = CreateFontIndirectW(&lf);
    if (!f) f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    return f;
}

// 启动器自身所在目录（用于读 ini / 说明文件），与游戏目录分离
static void LauncherDir(wchar_t* out) {
    GetModuleFileNameW(nullptr, out, MAX_PATH);
    wchar_t* slash = wcsrchr(out, L'\\');
    if (slash) *(slash + 1) = 0;
}

// 去掉路径末尾的反斜杠（根目录保留）
static void TrimTrailingSlash(wchar_t* p) {
    size_t n = wcslen(p);
    while (n > 3 && p[n - 1] == L'\\') { p[n - 1] = 0; --n; }
}

static void LoadConfig() {
    LauncherDir(g_iniPath);
    wcscat_s(g_iniPath, MAX_PATH, L"ra_launcher.ini");

    GetPrivateProfileStringW(L"Launcher", L"GameDir", L"",
                             g_gameDir, MAX_PATH, g_iniPath);
    TrimTrailingSlash(g_gameDir);
    if (!g_gameDir[0]) {
        // 首次运行：默认启动器所在目录（兼容直接放在游戏目录的用法）
        LauncherDir(g_gameDir);
        TrimTrailingSlash(g_gameDir);
    }
    g_lang = GetPrivateProfileIntW(L"Launcher", L"Language", 0, g_iniPath);
    if (g_lang < 0 || g_lang > 1) g_lang = 0;

    GetPrivateProfileStringW(L"Launcher", L"GameLang", L"zh-cn",
                             g_gameLang, 64, g_iniPath);
    // NoVqa=1 关闭过场字幕;缺省 0 表示开启。内部用 g_subtitles 表示"开启"。
    g_subtitles = GetPrivateProfileIntW(L"Launcher", L"NoVqa", 0, g_iniPath) == 0;
}

static void SaveConfig() {
    WritePrivateProfileStringW(L"Launcher", L"GameDir", g_gameDir, g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"Language",
                               g_lang ? L"1" : L"0", g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"GameLang", g_gameLang, g_iniPath);
    WritePrivateProfileStringW(L"Launcher", L"NoVqa",
                               g_subtitles ? L"0" : L"1", g_iniPath);
}

// 扫描 <gameDir>\i18n\* 下含 fnt*.ckf 的子目录，作为可选的游戏语言包。
// 语言包只需带字体与译文表即可被发现；不依赖任何硬编码语言列表。
static void ScanLangPacks() {
    for (auto* p : g_langPacks) delete[] p;
    g_langPacks.clear();

    wchar_t pattern[MAX_PATH];
    swprintf_s(pattern, MAX_PATH, L"%s\\i18n\\*", g_gameDir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
        wchar_t fontTest[MAX_PATH];
        swprintf_s(fontTest, MAX_PATH, L"%s\\i18n\\%s\\fnt10.ckf", g_gameDir, fd.cFileName);
        if (GetFileAttributesW(fontTest) == INVALID_FILE_ATTRIBUTES) continue;
        size_t n = wcslen(fd.cFileName) + 1;
        wchar_t* name = new wchar_t[n];
        wcscpy_s(name, n, fd.cFileName);
        g_langPacks.push_back(name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    // 上次选择的语言包不在了：回退到 zh-cn 或第一个可用包
    bool found = false;
    for (auto* p : g_langPacks) {
        if (!_wcsicmp(p, g_gameLang)) { found = true; break; }
    }
    if (!found) {
        wcscpy_s(g_gameLang, 64, g_langPacks.empty() ? L"zh-cn" : g_langPacks[0]);
    }
}

// 把目录名显示成友好名称；未知语言直接显示目录名。
static const wchar_t* LangDisplayName(const wchar_t* dir) {
    if (!_wcsicmp(dir, L"zh-cn")) return g_lang == 0 ? L"简体中文" : L"Chinese (Simplified)";
    if (!_wcsicmp(dir, L"zh-tw")) return g_lang == 0 ? L"繁體中文" : L"Chinese (Traditional)";
    if (!_wcsicmp(dir, L"zh-hk")) return g_lang == 0 ? L"繁體中文(香港)" : L"Chinese (HK)";
    if (!_wcsicmp(dir, L"en"))    return L"English";
    if (!_wcsicmp(dir, L"ja"))    return g_lang == 0 ? L"日语" : L"Japanese";
    if (!_wcsicmp(dir, L"ko"))    return g_lang == 0 ? L"韩语" : L"Korean";
    if (!_wcsicmp(dir, L"fr"))    return g_lang == 0 ? L"法语" : L"French";
    if (!_wcsicmp(dir, L"de"))    return g_lang == 0 ? L"德语" : L"German";
    if (!_wcsicmp(dir, L"es"))    return g_lang == 0 ? L"西班牙语" : L"Spanish";
    if (!_wcsicmp(dir, L"ru"))    return g_lang == 0 ? L"俄语" : L"Russian";
    return dir;
}

static bool FileInGame(const wchar_t* rel) {
    wchar_t path[MAX_PATH];
    swprintf_s(path, MAX_PATH, L"%s\\%s", g_gameDir, rel);
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

// Accept the stock name and the two build variants shipped for testing.
// Users can still force a build by renaming it to vanillara.exe.
static void DetectGameExe() {
    static const wchar_t* candidates[] = {
        L"vanillara.exe", L"vanillara.exe.msvc", L"vanillara.exe.gcc"
    };
    g_gameExePath[0] = 0;
    for (const wchar_t* name : candidates) {
        wchar_t path[MAX_PATH];
        swprintf_s(path, MAX_PATH, L"%s\\%s", g_gameDir, name);
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
            wcscpy_s(g_gameExePath, MAX_PATH, path);
            return;
        }
    }
}

static void CheckReady() {
    // dll 已内嵌；译文表按当前选择的语言包校验
    DetectGameExe();
    wchar_t rel[MAX_PATH];
    swprintf_s(rel, MAX_PATH, L"i18n\\%s\\strings.tsv", g_gameLang);
    bool ok = g_gameExePath[0] && FileInGame(rel);
    if (ok) {
        swprintf_s(rel, MAX_PATH, L"i18n\\%s\\fnt10.ckf", g_gameLang);
        ok = FileInGame(rel);
    }
    g_ready = ok;
}

// ---- 内嵌注入器 --------------------------------------------------------

static bool IsX64Exe(const wchar_t* path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    unsigned char head[0x200] = {};
    DWORD n = 0;
    ReadFile(f, head, sizeof(head), &n, nullptr);
    CloseHandle(f);
    if (n < 0x40 || head[0] != 'M' || head[1] != 'Z') return false;
    uint32_t pe = 0; memcpy(&pe, head + 0x3c, 4);
    if (pe + 24 > n) return false;
    if (memcmp(head + pe, "PE\0\0", 4) != 0) return false;
    uint16_t machine = 0; memcpy(&machine, head + pe + 4, 2);
    return machine == IMAGE_FILE_MACHINE_AMD64;
}

// 把 RCDATA 里的 DLL 写到目标路径
static bool ExtractDll(const wchar_t* outPath) {
    HMODULE hMod = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(hMod, MAKEINTRESOURCEW(101), RT_RCDATA);
    if (!res) return false;
    HGLOBAL gbl = LoadResource(hMod, res);
    if (!gbl) return false;
    void* data = LockResource(gbl);
    DWORD size = SizeofResource(hMod, res);
    if (!data || !size) return false;

    HANDLE f = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);
    return ok && written == size;
}

struct InjectResult {
    bool ok;
    wchar_t msg[512];
};

// 游戏退出后删除临时释放的 DLL，让目录回到干净状态。
struct CleanupCtx {
    HANDLE hProcess;
    wchar_t dllPath[MAX_PATH];
};
static DWORD WINAPI CleanupThread(LPVOID p) {
    CleanupCtx* c = reinterpret_cast<CleanupCtx*>(p);
    WaitForSingleObject(c->hProcess, INFINITE);
    CloseHandle(c->hProcess);
    for (int i = 0; i < 40; ++i) {
        if (DeleteFileW(c->dllPath)) break;
        Sleep(250);
    }
    delete c;
    // 清理完成，退出启动器进程（窗口已隐藏，无需再保留）
    ExitProcess(0);
    return 0;
}

// 在所选游戏目录释放 DLL，CreateProcess(SUSPENDED) + LoadLibraryW 远程线程注入。
// DLL 与 i18n/<语言包> 同目录树，通过 VC_I18N_DIR 指向所选语言包。
static InjectResult LaunchInjected(HWND hwnd) {
    InjectResult r = {};
    r.ok = false;

    wchar_t gameExe[MAX_PATH], dllPath[MAX_PATH];
    DetectGameExe();
    if (!g_gameExePath[0]) {
        wcscpy_s(r.msg, 512, T().errIncomplete);
        return r;
    }
    wcscpy_s(gameExe, MAX_PATH, g_gameExePath);
    // 释放到游戏目录；DLL 会把自己所在目录作为译文表根目录。
    swprintf_s(dllPath, MAX_PATH, L"%s\\vc_i18n_inject.dll", g_gameDir);

    if (GetFileAttributesW(gameExe) == INVALID_FILE_ATTRIBUTES) {
        swprintf_s(r.msg, 512, T().errNotFoundFmt, gameExe);
        return r;
    }
    if (!IsX64Exe(gameExe)) {
        wcscpy_s(r.msg, 512, T().errNotX64);
        return r;
    }
    if (!ExtractDll(dllPath)) {
        wcscpy_s(r.msg, 512, T().errExtract);
        return r;
    }

    // 通用适配：扫描当前 exe 生成 profile 文件，放到 DLL 同目录。
    // 对任意编译器/版本编译的 vanillara.exe 都能自动定位 hook 点。
    // 扫描失败也不阻断启动 —— 内置 profile / 签名扫描仍会接管。
    {
        UniversalProfile up = {};
        if (AdaptExe(gameExe, up)) {
            WriteProfileFile(g_gameDir, up);
        }
    }

    // 让子进程加载所选语言包：设置到启动器进程环境，子进程继承。
    // DLL 用 GetEnvironmentVariableA 读取，因此同时写 ANSI 版本（CP_ACP）。
    wchar_t langDirW[MAX_PATH];
    swprintf_s(langDirW, MAX_PATH, L"%s\\i18n\\%s", g_gameDir, g_gameLang);
    char langDirA[MAX_PATH * 2];
    WideCharToMultiByte(CP_ACP, 0, langDirW, -1, langDirA, sizeof(langDirA), nullptr, nullptr);
    SetEnvironmentVariableA("VC_I18N_DIR", langDirA);

    // 过场中文字幕开关:关闭时 DLL 会跳过两个 VQA 钩子。
    SetEnvironmentVariableA("VC_I18N_NOVQA", g_subtitles ? "0" : "1");

    STARTUPINFOW si = {}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(nullptr, gameExe, nullptr, nullptr, FALSE,
                        CREATE_SUSPENDED, nullptr, g_gameDir, &si, &pi)) {
        swprintf_s(r.msg, 512, T().errCreateFmt, GetLastError());
        return r;
    }

    size_t pathBytes = (wcslen(dllPath) + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(pi.hProcess, nullptr, pathBytes,
                                  MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        TerminateProcess(pi.hProcess, 1);
        swprintf_s(r.msg, 512, T().errAllocFmt, GetLastError());
        return r;
    }
    if (!WriteProcessMemory(pi.hProcess, remote, dllPath, pathBytes, nullptr)) {
        TerminateProcess(pi.hProcess, 1);
        swprintf_s(r.msg, 512, T().errWriteFmt, GetLastError());
        return r;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));
    HANDLE th = CreateRemoteThread(pi.hProcess, nullptr, 0, loadLib, remote, 0, nullptr);
    if (!th) {
        TerminateProcess(pi.hProcess, 1);
        swprintf_s(r.msg, 512, T().errThreadFmt, GetLastError());
        return r;
    }
    WaitForSingleObject(th, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeThread(th, &exitCode);
    CloseHandle(th);

    if (exitCode == 0) {
        TerminateProcess(pi.hProcess, 1);
        wcscpy_s(r.msg, 512, T().errLoad);
        return r;
    }

    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    // 后台等待游戏退出后清理临时 DLL（进程句柄交给线程关闭）
    CleanupCtx* c = new CleanupCtx();
    c->hProcess = pi.hProcess;
    wcscpy_s(c->dllPath, MAX_PATH, dllPath);
    HANDLE cleanup = CreateThread(nullptr, 0, CleanupThread, c, 0, nullptr);
    if (cleanup) CloseHandle(cleanup); else { CloseHandle(pi.hProcess); delete c; }

    // 隐藏启动器窗口：游戏接管屏幕，同时避免用户误关窗口中断清理线程
    if (hwnd) ShowWindow(hwnd, SW_HIDE);

    r.ok = true;
    wcscpy_s(r.msg, 512, T().msgLaunched);
    return r;
}

static void StartEnglish() {
    wchar_t gameExe[MAX_PATH];
    DetectGameExe();
    wcscpy_s(gameExe, MAX_PATH, g_gameExePath[0] ? g_gameExePath : g_gameDir);
    if (!g_gameExePath[0]) {
        swprintf_s(gameExe, MAX_PATH, L"%s\\vanillara.exe", g_gameDir);
    }
    STARTUPINFOW si = {}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    CreateProcessW(nullptr, gameExe, nullptr, nullptr, FALSE,
                   0, nullptr, g_gameDir, &si, &pi);
    if (pi.hThread) CloseHandle(pi.hThread);
    if (pi.hProcess) CloseHandle(pi.hProcess);
}

static HWND Child(HWND parent, int id) { return GetDlgItem(parent, id); }

static void RefreshUI(HWND hwnd) {
    const UiText& t = T();
    SetWindowTextW(hwnd, t.winTitle);
    SetWindowTextW(Child(hwnd, ID_TITLE), t.title);
    SetWindowTextW(Child(hwnd, ID_SUB), t.sub);
    SetWindowTextW(Child(hwnd, ID_STATUS), g_ready ? t.ready : t.notReady);
    SetWindowTextW(Child(hwnd, ID_LABEL_DIR), t.labelDir);
    SetWindowTextW(Child(hwnd, ID_EDIT_DIR), g_gameDir);
    SetWindowTextW(Child(hwnd, ID_BROWSE), t.browse);
    SetWindowTextW(Child(hwnd, ID_INFO1), t.infoI18n);
    SetWindowTextW(Child(hwnd, ID_INFO2), t.infoAdapt);
    SetWindowTextW(Child(hwnd, ID_LABEL_LANG), t.labelLang);
    SetWindowTextW(Child(hwnd, ID_LABEL_GAME), t.labelGameLang);
    SetWindowTextW(Child(hwnd, ID_CHK_SUB), t.chkSubtitles);
    SendMessageW(Child(hwnd, ID_CHK_SUB), BM_SETCHECK, g_subtitles ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(Child(hwnd, ID_BIG), t.big);
    SetWindowTextW(Child(hwnd, ID_EN), t.en);
    SetWindowTextW(Child(hwnd, ID_HELP), t.help);
    SetWindowTextW(Child(hwnd, ID_OPEN), t.openDir);
    SetWindowTextW(Child(hwnd, ID_FOOT), t.foot);

    // 下拉框项跟随语言，但不要触发 CBN_SELCHANGE 递归
    HWND combo = Child(hwnd, ID_COMBO_LANG);
    g_noLangEvent = true;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)t.langZh);
    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)t.langEn);
    SendMessageW(combo, CB_SETCURSEL, g_lang, 0);

    // 游戏语言下拉框：列出 i18n/ 下实际存在的语言包
    HWND gcombo = Child(hwnd, ID_COMBO_GAME);
    SendMessageW(gcombo, CB_RESETCONTENT, 0, 0);
    if (g_langPacks.empty()) {
        SendMessageW(gcombo, CB_ADDSTRING, 0, (LPARAM)t.noLangPack);
    } else {
        int selected = 0;
        for (size_t i = 0; i < g_langPacks.size(); ++i) {
            SendMessageW(gcombo, CB_ADDSTRING, 0, (LPARAM)LangDisplayName(g_langPacks[i]));
            if (!_wcsicmp(g_langPacks[i], g_gameLang)) selected = (int)i;
        }
        SendMessageW(gcombo, CB_SETCURSEL, selected, 0);
    }
    g_noLangEvent = false;

    InvalidateRect(hwnd, nullptr, TRUE);
}

static int CALLBACK BrowseCallback(HWND h, UINT msg, LPARAM /*lp*/, LPARAM data) {
    if (msg == BFFM_INITIALIZED)
        SendMessageW(h, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

static void DoBrowse(HWND hwnd) {
    wchar_t current[MAX_PATH];
    GetWindowTextW(Child(hwnd, ID_EDIT_DIR), current, MAX_PATH);
    TrimTrailingSlash(current);

    BROWSEINFOW bi = {};
    bi.hwndOwner = hwnd;
    bi.lpszTitle = T().browseTitle;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_EDITBOX | BIF_NEWDIALOGSTYLE;
    bi.lParam = (LPARAM)current;
    bi.lpfn = BrowseCallback;
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t sel[MAX_PATH];
    if (SHGetPathFromIDListW(pidl, sel)) {
        TrimTrailingSlash(sel);
        wcscpy_s(g_gameDir, MAX_PATH, sel);
        ScanLangPacks();
        SaveConfig();
        CheckReady();
        RefreshUI(hwnd);
    }
    CoTaskMemFree(pidl);
}

static void DoAction(HWND hwnd, int id) {
    switch (id) {
    case ID_BIG: {
        CheckReady();
        if (!g_ready) {
            MessageBoxW(hwnd, T().errIncomplete, T().errTitle, MB_ICONWARNING | MB_OK);
            return;
        }
        // 编辑框里手输的路径也要生效
        wchar_t typed[MAX_PATH];
        GetWindowTextW(Child(hwnd, ID_EDIT_DIR), typed, MAX_PATH);
        TrimTrailingSlash(typed);
        if (wcscmp(typed, g_gameDir) != 0) {
            wcscpy_s(g_gameDir, MAX_PATH, typed);
            ScanLangPacks();
            SaveConfig();
            CheckReady();
            RefreshUI(hwnd);
        }
        if (!g_ready) {
            MessageBoxW(hwnd, T().errIncomplete, T().errTitle, MB_ICONWARNING | MB_OK);
            return;
        }
        InjectResult r = LaunchInjected(hwnd);
        if (!r.ok) MessageBoxW(hwnd, r.msg, T().errLaunchTitle, MB_ICONERROR | MB_OK);
        break;
    }
    case ID_EN: {
        wchar_t typed[MAX_PATH];
        GetWindowTextW(Child(hwnd, ID_EDIT_DIR), typed, MAX_PATH);
        TrimTrailingSlash(typed);
        if (wcscmp(typed, g_gameDir) != 0) {
            wcscpy_s(g_gameDir, MAX_PATH, typed);
            ScanLangPacks();
            SaveConfig();
        }
        StartEnglish();
        break;
    }
    case ID_BROWSE:
        DoBrowse(hwnd);
        break;
    case ID_HELP: {
        // The bundled guide is named 使用说明.txt; an older build looked for
        // VC汉化说明.txt and silently failed. Prefer the game folder, then the
        // launcher folder, and fall back to the original ReadMe if neither has it.
        wchar_t path[MAX_PATH];
        const wchar_t* names[] = { L"使用说明.txt", L"ReadMe.TXT" };
        bool found = false;
        for (const wchar_t* name : names) {
            swprintf_s(path, MAX_PATH, L"%s\\%s", g_gameDir, name);
            if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) { found = true; break; }
            LauncherDir(path);   // ends with a trailing backslash
            wcscat_s(path, MAX_PATH, name);
            if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) { found = true; break; }
        }
        if (found) {
            ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            MessageBoxW(nullptr, L"找不到使用说明文件（使用说明.txt）。",
                        T().errTitle, MB_OK | MB_ICONINFORMATION);
        }
        break;
    }
    case ID_OPEN:
        ShellExecuteW(nullptr, L"open", g_gameDir, nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
}

static HWND AddStatic(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font, DWORD extra = 0) {
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT | extra,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static HWND AddButton(HWND parent, int id, const wchar_t* text, int x, int y, int w, int h, HFONT font) {
    HWND c = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                             x, y, w, h, parent, (HMENU)(INT_PTR)id, nullptr, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_fontTitle = MakeFont(24, FW_BOLD, L"Microsoft YaHei UI");
        g_fontSub   = MakeFont(11, FW_NORMAL, L"Microsoft YaHei UI");
        g_fontBody  = MakeFont(12, FW_NORMAL, L"Microsoft YaHei UI");
        g_fontBtn   = MakeFont(13, FW_BOLD, L"Microsoft YaHei UI");
        g_fontSmall = MakeFont(11, FW_NORMAL, L"Microsoft YaHei UI");
        g_redBrush  = CreateSolidBrush(RGB(150, 28, 28));
        g_badgeBrush = CreateSolidBrush(RGB(232, 246, 236));
        g_badgeErrBrush = CreateSolidBrush(RGB(252, 232, 232));
        g_rulePen    = CreatePen(PS_SOLID, 1, RGB(224, 224, 224));
        CheckReady();

        // Header (white text drawn on the red band painted in WM_PAINT).
        AddStatic(hwnd, ID_TITLE, L"", 0, 0, WIN_W - 16, 60, g_fontTitle, SS_CENTERIMAGE);
        AddStatic(hwnd, ID_SUB, L"", 0, 60, WIN_W - 16, 24, g_fontSub, SS_CENTERIMAGE);

        // Status badge (background painted in WM_CTLCOLORSTATIC via ID_STATUS).
        AddStatic(hwnd, ID_STATUS, L"", 24, 104, WIN_W - 48, 30, g_fontBody, SS_CENTERIMAGE);

        AddStatic(hwnd, ID_LABEL_DIR, L"", 24, 152, 76, 26, g_fontBody, SS_CENTERIMAGE);
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            104, 151, 340, 26, hwnd, (HMENU)(INT_PTR)ID_EDIT_DIR, nullptr, nullptr);
        SendMessageW(Child(hwnd, ID_EDIT_DIR), WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
        AddButton(hwnd, ID_BROWSE, L"", 452, 150, 84, 28, g_fontSmall);

        AddStatic(hwnd, ID_INFO1, L"", 24, 188, WIN_W - 48, 20, g_fontSmall);
        AddStatic(hwnd, ID_INFO2, L"", 24, 210, WIN_W - 48, 20, g_fontSmall);

        // Rule 1 (painted in WM_PAINT).
        AddStatic(hwnd, ID_RULE1, L"", 24, 238, WIN_W - 48, 2, g_fontSmall);

        AddStatic(hwnd, ID_LABEL_LANG, L"", 24, 256, 76, 26, g_fontBody, SS_CENTERIMAGE);
        HWND combo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            104, 255, 200, 120, hwnd, (HMENU)(INT_PTR)ID_COMBO_LANG, nullptr, nullptr);
        SendMessageW(combo, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

        AddStatic(hwnd, ID_LABEL_GAME, L"", 24, 294, 76, 26, g_fontBody, SS_CENTERIMAGE);
        HWND gcombo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            104, 293, 280, 120, hwnd, (HMENU)(INT_PTR)ID_COMBO_GAME, nullptr, nullptr);
        SendMessageW(gcombo, WM_SETFONT, (WPARAM)g_fontBody, TRUE);

        HWND chk = CreateWindowExW(0, L"BUTTON", L"",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_LEFT | BS_VCENTER,
            104, 331, 340, 26, hwnd, (HMENU)(INT_PTR)ID_CHK_SUB, nullptr, nullptr);
        SendMessageW(chk, WM_SETFONT, (WPARAM)g_fontBody, TRUE);
        SendMessageW(chk, BM_SETCHECK, g_subtitles ? BST_CHECKED : BST_UNCHECKED, 0);

        // Rule 2.
        AddStatic(hwnd, ID_RULE2, L"", 24, 368, WIN_W - 48, 2, g_fontSmall);

        AddButton(hwnd, ID_BIG, L"", 24, 384, WIN_W - 48, 58, g_fontBtn);
        int third = (WIN_W - 48 - 16) / 3;
        AddButton(hwnd, ID_EN,   L"", 24, 454, third, 42, g_fontBody);
        AddButton(hwnd, ID_HELP, L"", 24 + third + 8, 454, third, 42, g_fontBody);
        AddButton(hwnd, ID_OPEN, L"", 24 + third * 2 + 16, 454, third, 42, g_fontBody);

        AddStatic(hwnd, ID_FOOT, L"", 0, 508, WIN_W - 16, 26, g_fontSmall, SS_CENTERIMAGE);
        ScanLangPacks();
        CheckReady();
        RefreshUI(hwnd);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        // Red header band.
        HBRUSH old = (HBRUSH)SelectObject(hdc, g_redBrush);
        Rectangle(hdc, 0, 0, rc.right, 84);
        SelectObject(hdc, old);
        // Divider rules.
        HPEN oldPen = (HPEN)SelectObject(hdc, g_rulePen);
        for (int y : {239, 369}) {
            MoveToEx(hdc, 24, y, nullptr);
            LineTo(hdc, rc.right - 24, y);
        }
        SelectObject(hdc, oldPen);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wp;
        int id = GetDlgCtrlID((HWND)lp);
        if (id == ID_TITLE || id == ID_SUB) {
            SetBkMode(hdc, OPAQUE);
            SetBkColor(hdc, RGB(150, 28, 28));
            SetTextColor(hdc, id == ID_TITLE ? RGB(255, 255, 255) : RGB(255, 224, 168));
            return (LRESULT)g_redBrush;
        }
        if (id == ID_STATUS) {
            SetBkMode(hdc, OPAQUE);
            SetBkColor(hdc, g_ready ? RGB(232, 246, 236) : RGB(252, 232, 232));
            SetTextColor(hdc, g_ready ? RGB(24, 120, 52) : RGB(178, 36, 36));
            return (LRESULT)(g_ready ? g_badgeBrush : g_badgeErrBrush);
        }
        SetBkMode(hdc, TRANSPARENT);
        if (id == ID_FOOT) SetTextColor(hdc, RGB(140, 140, 140));
        else if (id == ID_INFO1 || id == ID_INFO2) SetTextColor(hdc, RGB(110, 110, 110));
        else SetTextColor(hdc, RGB(50, 50, 50));
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        int code = HIWORD(wp);
        if (id == ID_COMBO_LANG && code == CBN_SELCHANGE) {
            if (g_noLangEvent) return 0;
            int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel <= 1 && sel != g_lang) {
                g_lang = sel;
                SaveConfig();
                RefreshUI(hwnd);
            }
            return 0;
        }
        if (id == ID_COMBO_GAME && code == CBN_SELCHANGE) {
            if (g_noLangEvent || g_langPacks.empty()) return 0;
            int sel = (int)SendMessageW((HWND)lp, CB_GETCURSEL, 0, 0);
            if (sel >= 0 && sel < (int)g_langPacks.size()) {
                wcscpy_s(g_gameLang, 64, g_langPacks[sel]);
                SaveConfig();
                CheckReady();
                SetWindowTextW(Child(hwnd, ID_STATUS),
                               g_ready ? T().ready : T().notReady);
            }
            return 0;
        }
        if (id == ID_CHK_SUB && code == BN_CLICKED) {
            g_subtitles = SendMessageW((HWND)lp, BM_GETCHECK, 0, 0) == BST_CHECKED;
            SaveConfig();
            return 0;
        }
        DoAction(hwnd, id);
        return 0;
    }
    case WM_DESTROY:
        DeleteObject(g_fontTitle); DeleteObject(g_fontSub); DeleteObject(g_fontBody);
        DeleteObject(g_fontBtn); DeleteObject(g_fontSmall); DeleteObject(g_redBrush);
        DeleteObject(g_badgeBrush); DeleteObject(g_badgeErrBrush); DeleteObject(g_rulePen);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int) {
    const wchar_t* cls = L"RAChineseLauncherClass4";
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = cls;
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 48, 48, LR_SHARED);
    wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                   16, 16, LR_SHARED);
    if (!RegisterClassExW(&wc)) return 1;

    LoadConfig();

    int sx = (GetSystemMetrics(SM_CXSCREEN) - WIN_W) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - WIN_H) / 2;
    HWND hwnd = CreateWindowExW(0, cls, T().winTitle,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        sx, sy, WIN_W, WIN_H, nullptr, nullptr, hInst, nullptr);
    if (!hwnd) return 1;
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
