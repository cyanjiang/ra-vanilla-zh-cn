// Minimal x64 inline hook.
//   FF 25 00 00 00 00 <imm64>  (14 bytes, absolute, no register clobber)
// or, when we need to stop before a RIP-relative instruction:
//   48 B8 <imm64> FF E0        (12 bytes, clobbers rax which is volatile)
//
// Original functions are called with patch-and-call: temporarily restore the
// original bytes, call the target directly, then re-apply the hook. This
// avoids copying a prolog into a trampoline, where relative jumps / RIP-relative
// operands cannot be relocated across the large distance to a separate page.
#ifndef VC_INJECT_HOOK_H
#define VC_INJECT_HOOK_H

#include <cstdint>
#include <type_traits>
#include <utility>
#include <windows.h>

namespace hook {

struct Hook {
    uint8_t* target;
    uint8_t  original[64];
    void*    detour;
    int      patchSize;   // bytes overwritten by the hook
    int      jmpSize;     // 12 or 14
    bool     installed;
};

// Installs the hook. `ripDispOffset`, when >= 0, is the start offset of a
// RIP-relative instruction in the prolog; patching stops before it and uses
// the 12-byte form. Returns the target address on success, nullptr otherwise.
void* Install(Hook& h, void* target, void* detour, int patchSize, int ripDispOffset = -1);
void Remove(Hook& h);

void Unpatch(Hook& h);
void Repatch(Hook& h);

// Call the original function safely (no trampoline involved).
template <typename F, typename... A>
auto CallOriginal(Hook& h, F fn, A&&... a) -> decltype(fn(std::forward<A>(a)...))
{
    using R = decltype(fn(std::forward<A>(a)...));
    Unpatch(h);
    if constexpr (std::is_void_v<R>) {
        fn(std::forward<A>(a)...);
        Repatch(h);
    } else {
        R r = fn(std::forward<A>(a)...);
        Repatch(h);
        return r;
    }
}

} // namespace hook

#endif
