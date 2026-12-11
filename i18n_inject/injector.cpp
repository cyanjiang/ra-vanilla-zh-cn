// vc_inject.exe -- launch a Vanilla-Conquer game suspended, inject the
// localisation DLL via the classic LoadLibraryW remote thread, then resume.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static void Print(const char* fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    printf("%s\n", buf);
}

// The DLL is a 64-bit module: refuse 32-bit targets with a clear message
// instead of letting LoadLibraryW fail silently inside the child process.
static bool IsX64Exe(const char* path)
{
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    unsigned char head[0x200] = {0};
    size_t n = fread(head, 1, sizeof(head), f);
    fclose(f);
    if (n < 0x40 || head[0] != 'M' || head[1] != 'Z') return false;
    uint32_t pe = 0;
    memcpy(&pe, head + 0x3c, 4);
    if (pe + 24 > n) return false;
    if (memcmp(head + pe, "PE\0\0", 4) != 0) return false;
    uint16_t machine = 0;
    memcpy(&machine, head + pe + 4, 2);
    return machine == IMAGE_FILE_MACHINE_AMD64;
}

int main(int argc, char** argv)
{
    if (argc < 2) {
        printf("usage: vc_inject.exe <game.exe> [game args...]\n"
               "  e.g. vc_inject.exe vanillara.exe\n"
               "       vc_inject.exe vanillara.exe -window\n");
        return 2;
    }

    char exePath[MAX_PATH];
    GetFullPathNameA(argv[1], MAX_PATH, exePath, nullptr);

    // DLL path next to this injector.
    char dllPathA[MAX_PATH];
    GetModuleFileNameA(nullptr, dllPathA, MAX_PATH);
    char* slash = strrchr(dllPathA, '\\');
    if (slash) *(slash + 1) = 0;
    strcat_s(dllPathA, "vc_i18n_inject.dll");

    if (GetFileAttributesA(dllPathA) == INVALID_FILE_ATTRIBUTES) {
        Print("ERROR: missing %s", dllPathA);
        Print("Keep vc_i18n_inject.exe and vc_i18n_inject.dll in the same folder.");
        return 1;
    }
    if (GetFileAttributesA(exePath) == INVALID_FILE_ATTRIBUTES) {
        Print("ERROR: game exe not found: %s", exePath);
        Print("Run this command from the game folder, or pass the full exe path.");
        return 1;
    }
    if (!IsX64Exe(exePath)) {
        Print("ERROR: %s is not a 64-bit Windows exe.", exePath);
        Print("This injector only supports the win-x86_64 builds (MSVC or GCC).");
        return 1;
    }

    wchar_t dllPathW[MAX_PATH];
    MultiByteToWideChar(CP_ACP, 0, dllPathA, -1, dllPathW, MAX_PATH);

    std::string cmdLine = "\"";
    cmdLine += exePath;
    cmdLine += "\"";
    for (int i = 2; i < argc; ++i) { cmdLine += " "; cmdLine += argv[i]; }

    STARTUPINFOA si; memset(&si, 0, sizeof(si)); si.cb = sizeof(si);
    PROCESS_INFORMATION pi; memset(&pi, 0, sizeof(pi));

    if (!CreateProcessA(nullptr, const_cast<char*>(cmdLine.c_str()), nullptr, nullptr,
                        FALSE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) {
        Print("ERROR: CreateProcess failed: %lu", GetLastError());
        return 1;
    }
    Print("launched pid=%u", pi.dwProcessId);

    // Write the wide DLL path into the target.
    size_t pathBytes = (wcslen(dllPathW) + 1) * sizeof(wchar_t);
    void* remotePath = VirtualAllocEx(pi.hProcess, nullptr, pathBytes,
                                      MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remotePath) {
        Print("ERROR: VirtualAllocEx failed: %lu", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    if (!WriteProcessMemory(pi.hProcess, remotePath, dllPathW, pathBytes, nullptr)) {
        Print("ERROR: WriteProcessMemory failed: %lu", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }

    // LoadLibraryW address is identical across processes (same system DLL mapping).
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    LPTHREAD_START_ROUTINE loadLib =
        reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryW"));

    HANDLE th = CreateRemoteThread(pi.hProcess, nullptr, 0, loadLib, remotePath, 0, nullptr);
    if (!th) {
        Print("ERROR: CreateRemoteThread failed: %lu", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }
    WaitForSingleObject(th, INFINITE);
    DWORD exitCode = 0;
    GetExitCodeThread(th, &exitCode);
    Print("LoadLibrary returned=%p", (void*)(uintptr_t)exitCode);
    CloseHandle(th);

    if (exitCode == 0) {
        Print("ERROR: the game process could not load the localisation DLL.");
        Print("Check that vc_i18n_inject.dll and its i18n/zh-cn folder are intact.");
        TerminateProcess(pi.hProcess, 1);
        return 1;
    }

    ResumeThread(pi.hThread);
    Print("resumed. pid=%u", pi.dwProcessId);
    // Wait briefly and report exit code to diagnose crashes.
    if (getenv("VC_INJECT_WAIT")) {
        DWORD res = WaitForSingleObject(pi.hProcess, 8000);
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        Print("wait=%lu exitcode=0x%lx", res, code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
