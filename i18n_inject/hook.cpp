#include "hook.h"
#include <cstring>

namespace hook {

static const int kJmpSize = 14; // FF 25 00 00 00 00 + imm64

static void EmitAbsJmp(uint8_t* p, void* target)
{
    p[0] = 0xFF; p[1] = 0x25;
    p[2] = p[3] = p[4] = p[5] = 0x00;
    uint64_t addr = reinterpret_cast<uint64_t>(target);
    for (int i = 0; i < 8; ++i) p[6 + i] = static_cast<uint8_t>(addr >> (8 * i));
}

// 12-byte absolute jump: mov rax, imm64 ; jmp rax. rax is volatile in the
// x64 calling convention, so clobbering it at function entry is harmless.
static void EmitMovRaxJmp(uint8_t* p, void* target)
{
    p[0] = 0x48; p[1] = 0xB8;
    uint64_t addr = reinterpret_cast<uint64_t>(target);
    for (int i = 0; i < 8; ++i) p[2 + i] = static_cast<uint8_t>(addr >> (8 * i));
    p[10] = 0xFF; p[11] = 0xE0;
}

static void WriteJump(Hook& h)
{
    if (h.jmpSize == 12) EmitMovRaxJmp(h.target, h.detour);
    else                 EmitAbsJmp(h.target, h.detour);
    for (int i = h.jmpSize; i < h.patchSize; ++i) h.target[i] = 0x90;
}

void* Install(Hook& h, void* target, void* detour, int patchSize, int ripDispOffset)
{
    // If a RIP-relative instruction starts at `ripDispOffset`, stop patching
    // before it and use the shorter 12-byte jump form.
    const bool shortJmp = ripDispOffset >= 0;
    const int patch = shortJmp ? ripDispOffset : patchSize;
    const int jmpSize = shortJmp ? 12 : kJmpSize;

    if (!target || !detour || patch < jmpSize || patch > 64)
        return nullptr;

    h.target = static_cast<uint8_t*>(target);
    h.detour = detour;
    h.patchSize = patch;
    h.jmpSize = jmpSize;
    h.installed = false;

    std::memcpy(h.original, h.target, sizeof(h.original));

    DWORD oldProtect;
    VirtualProtect(h.target, patch, PAGE_EXECUTE_READWRITE, &oldProtect);
    WriteJump(h);
    FlushInstructionCache(GetCurrentProcess(), h.target, patch);
    VirtualProtect(h.target, patch, oldProtect, &oldProtect);

    h.installed = true;
    return target;
}

void Unpatch(Hook& h)
{
    if (!h.installed) return;
    DWORD oldProtect;
    VirtualProtect(h.target, h.patchSize, PAGE_EXECUTE_READWRITE, &oldProtect);
    std::memcpy(h.target, h.original, h.patchSize);
    FlushInstructionCache(GetCurrentProcess(), h.target, h.patchSize);
    VirtualProtect(h.target, h.patchSize, oldProtect, &oldProtect);
}

void Repatch(Hook& h)
{
    if (!h.installed) return;
    DWORD oldProtect;
    VirtualProtect(h.target, h.patchSize, PAGE_EXECUTE_READWRITE, &oldProtect);
    WriteJump(h);
    FlushInstructionCache(GetCurrentProcess(), h.target, h.patchSize);
    VirtualProtect(h.target, h.patchSize, oldProtect, &oldProtect);
}

void Remove(Hook& h)
{
    if (!h.installed) return;
    Unpatch(h);
    h.installed = false;
}

} // namespace hook
