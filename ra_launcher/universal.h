#ifndef RA_UNIVERSAL_H
#define RA_UNIVERSAL_H

#include <cstdint>

struct UniversalProfile {
    uint32_t ts, img;
    uint64_t imageBase;
    uint32_t ColorXlat, FontWidth, FontHeight;
    uint32_t BufferPrint, StringPixelWidth, CharPixelWidth;
    uint32_t ProgEnd, ForceCD, BGMessageBox;
    uint32_t VQAOpen, VQAPlay;
    int bpPatch, swPatch, cwPatch, bgPatch;
    int vqaOpenPatch, vqaPlayPatch;
    int swRipDisp;   // -1 = full patch; >=0 = stop before RIP-relative op (GCC SW at +12)
};

// Scan a 64-bit vanillara.exe and discover all hook points without any
// compiler-specific profile. Returns true when the mandatory points were found.
bool AdaptExe(const wchar_t* exePath, UniversalProfile& out);

// Write the discovered profile into the DLL's key=value file format, named by
// exe fingerprint, so the DLL picks it up on injection.
bool WriteProfileFile(const wchar_t* dir, const UniversalProfile& p);

#endif
