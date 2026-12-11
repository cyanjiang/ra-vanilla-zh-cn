#include "symbols.h"
#include <windows.h>
#include <cstring>
#include <cstdio>
#include <cstdlib>

// ---------------------------------------------------------------------------
// Universal profile file support (route 1: auto-adaptation).
//
// The launcher's scanner writes vc_hooks_<ts>_<img>.txt next to the DLL with
// RVA values discovered by compiler-agnostic analysis. If such a file exists
// for the current exe fingerprint, it takes priority over built-in profiles,
// so a freshly compiled exe can be localised without ever editing C++.
//
// Format (one key=value per line, '#' comments, hex values with 0x):
//   ColorXlat=0x207900
//   FontHeight=0x207a01
//   BufferPrint=0x181f40
//   bpPatchSize=19
//   StringPixelWidth=0x1819e0
//   swPatchSize=19
//   CharPixelWidth=0x...        (optional)
//   cwPatchSize=14
//   ForceCD=0x...               (optional)
//   ProgEnd=0x...               (optional)
//   BGMessageBox=0x...          (optional)
//   bgPatchSize=16
//   WWMessageBoxProcess=0x...   (optional)
//   mbPatchSize=19
// ---------------------------------------------------------------------------
static uint64_t ParseHexValue(const char* s)
{
    while (*s == ' ' || *s == '\t') ++s;
    return strtoull(s, nullptr, 0);
}

// Read a "key=value" profile for this exe. Returns true when the mandatory
// fields (ColorXlat, FontHeight, BufferPrint, StringPixelWidth) were found.
static bool LoadProfileFile(uint32_t ts, uint32_t img, uint64_t moduleBase,
                            GameSymbols& out)
{
    char path[MAX_PATH];
    HMODULE hDll = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&LoadProfileFile), &hDll);
    GetModuleFileNameA(hDll, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (slash) *(slash + 1) = 0; else path[0] = 0;

    char file[MAX_PATH];
    snprintf(file, MAX_PATH, "%svc_hooks_%08x_%08x.txt", path, ts, img);
    FILE* f = fopen(file, "r");
    if (!f) return false;

    bool haveXlat = false, haveFh = false, haveBP = false, haveSW = false;
    char line[256];
    uint64_t xlat = 0, fh = 0, bp = 0, sw = 0, cw = 0, cd = 0, pe = 0, bg = 0;
    uint64_t vqaOpen = 0, vqaPlay = 0;
    uint64_t scoreCtor = 0, scoreUpdate = 0, extractString = 0, msgBoxProcess = 0;
    int bpPatch = 19, swPatch = 19, cwPatch = 0, bgPatch = 0, mbPatch = 0;
    int vqaOpenPatch = 0, vqaPlayPatch = 0;
    bool haveSwRip = false;
    // -1 = full-length patch (MSVC StringPixelWidth has no RIP-relative op in
    // its prolog). >=0 = stop before that offset and use the 12-byte jump
    // (GCC's SW has a RIP-relative mov at +12). NEVER leave this at 0: the
    // launcher-generated profile must carry the value explicitly.
    int swRipDisp = -1;

    while (fgets(line, sizeof(line), f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == 0) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        // trim key trailing space
        char* kEnd = eq - 1;
        while (kEnd > p && (*kEnd == ' ' || *kEnd == '\t')) *kEnd-- = 0;
        uint64_t v = ParseHexValue(eq + 1);
        if (!strcmp(p, "ColorXlat"))        { xlat = v; haveXlat = true; }
        else if (!strcmp(p, "FontHeight"))  { fh = v;   haveFh = true; }
        else if (!strcmp(p, "BufferPrint")) { bp = v;   haveBP = true; }
        else if (!strcmp(p, "bpPatchSize")) { bpPatch = (int)v; }
        else if (!strcmp(p, "StringPixelWidth")) { sw = v; haveSW = true; }
        else if (!strcmp(p, "swPatchSize")) { swPatch = (int)v; }
        else if (!strcmp(p, "swRipDisp"))   { swRipDisp = (int)v; haveSwRip = true; }
        else if (!strcmp(p, "CharPixelWidth"))   { cw = v; }
        else if (!strcmp(p, "cwPatchSize")) { cwPatch = (int)v; }
        else if (!strcmp(p, "ForceCD"))     { cd = v; }
        else if (!strcmp(p, "ProgEnd"))     { pe = v; }
        else if (!strcmp(p, "BGMessageBox")){ bg = v; }
        else if (!strcmp(p, "bgPatchSize")) { bgPatch = (int)v; }
        else if (!strcmp(p, "WWMessageBoxProcess")) { msgBoxProcess = v; }
        else if (!strcmp(p, "mbPatchSize")) { mbPatch = (int)v; }
        else if (!strcmp(p, "VQAOpen"))     { vqaOpen = v; }
        else if (!strcmp(p, "VQAOpenPatch")){ vqaOpenPatch = (int)v; }
        else if (!strcmp(p, "VQAPlay"))     { vqaPlay = v; }
        else if (!strcmp(p, "VQAPlayPatch")){ vqaPlayPatch = (int)v; }
        else if (!strcmp(p, "ScorePrintCtor"))   { scoreCtor = v; }
        else if (!strcmp(p, "ScorePrintUpdate")) { scoreUpdate = v; }
        else if (!strcmp(p, "ExtractString"))    { extractString = v; }
    }
    fclose(f);

    if (!(haveXlat && haveFh && haveBP && haveSW)) return false;

    memset(&out, 0, sizeof(out));
    out.ColorXlat = moduleBase + xlat;
    out.FontHeight = moduleBase + fh;
    out.BufferPrint = moduleBase + bp;
    out.StringPixelWidth = moduleBase + sw;
    out.CharPixelWidth = cw ? moduleBase + cw : 0;
    out.ForceCD = cd ? moduleBase + cd : 0;
    out.ProgEnd = pe ? moduleBase + pe : 0;
    out.BGMessageBox = bg ? moduleBase + bg : 0;
    out.WWMessageBoxProcess = msgBoxProcess ? moduleBase + msgBoxProcess : 0;
    out.bpPatchSize = bpPatch >= 14 ? bpPatch : 19;
    out.swPatchSize = swPatch >= 14 ? swPatch : 19;
    // 0 means "key absent" and lets a built-in profile keep its verified value.
    out.swRipDispOffset = haveSwRip ? ((swRipDisp == 0) ? -1 : swRipDisp) : 0;
    out.cwPatchSize = cwPatch;
    out.bgPatchSize = bgPatch;
    out.mbPatchSize = mbPatch >= 14 ? mbPatch : 0;
    out.VQAOpen = vqaOpen ? moduleBase + vqaOpen : 0;
    out.VQAPlay = vqaPlay ? moduleBase + vqaPlay : 0;
    out.vqaOpenPatchSize = vqaOpenPatch;
    out.vqaPlayPatchSize = vqaPlayPatch;
    out.ScorePrintCtor = scoreCtor ? moduleBase + scoreCtor : 0;
    out.ScorePrintUpdate = scoreUpdate ? moduleBase + scoreUpdate : 0;
    out.ExtractString = extractString ? moduleBase + extractString : 0;
    out.profile = 8; // external profile file
    out.valid = true;
    return true;
}

// ---------------------------------------------------------------------------
// Known builds. Every entry was extracted from the matching PDB / COFF symbol
// table; the byte signatures are verified before a hook is installed so a
// wrong fingerprint can never patch an arbitrary address.
//
//  ts      = PE TimeDateStamp
//  img     = SizeOfImage
//  bp/sw   = RVA of Buffer_Print / String_Pixel_Width
//  fh      = RVA of the 1-byte FontHeight global
//  xlat    = RVA of ColorXlat[16][16] (Get_Font_Palette_Ptr returns this)
//  bpPatch / swPatch = hook size, ending exactly on an instruction boundary.
// ---------------------------------------------------------------------------
struct Profile {
    uint32_t ts;
    uint32_t img;
    const char* name;
    uint64_t bp, sw, cw, fh, fys, xlat, pe, cd, bg, vp, hp, gp;
    int bpPatch, swPatch, cwPatch, bgPatch;
    int swRipDisp;   // start offset of the RIP-relative instruction in SW prolog, or -1
    uint8_t bpSig[8], swSig[8], cwSig[8], peSig[8], cdSig[8], bgSig[8];
};

static const Profile kProfiles[] = {
    // exe bundled in the package (locally compiled MSVC, VC_I18N=OFF)
    // Red Alert only. (Tiberian Dawn support was removed intentionally.)
    {0x6b0c360f, 0x263000, "bundled-msvc-ra",
     0x0fbd40, 0x0fc2c0, 0x0fc110, 0x189bb1, 0x246cfc, 0x189bc0, 0, 0x4c2a0, 0xa87e0, 0x1dac80, 0x1dad60, 0x1db450,
     19, 14, 14, 16, -1,
     {0x48,0x8b,0xc4,0x48,0x89,0x48,0x08,0x57},
     {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b},
     {0x48,0x8b,0x05,0xe9,0xab,0x14,0x00,0x0f},
     {0},
     {0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83},
     {0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57}},

    // official GitHub release, win-msvc-x86_64 (commit 9103a8e)
    {0x6afd74f4, 0x278000, "release-msvc-ra",
     0x107220, 0x1076b0, 0x1075e0, 0x158181, 0x2165ac, 0x158190, 0xbac40, 0x4c2a0, 0xa89e0, 0x1a91c0, 0x1a9280, 0x1a9a60,
     21, 14, 14, 16, -1,
     {0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57},
     {0x48,0x83,0xec,0x08,0x4c,0x8b,0xc9,0x48},
     {0x48,0x8b,0x05,0xc9,0xef,0x10,0x00,0x0f},
     {0x48,0x83,0xec,0x28,0x84,0xd2,0x74,0x0b},
     {0x40,0x53,0x48,0x83,0xec,0x20,0x8b,0xd9},
     {0x48,0x89,0x5c,0x24,0x20,0x55,0x56,0x57}},

    // official GitHub release, win-gcc-x86_64 (MinGW build, symbols stripped).
    // Briefing hooks resolved by semantic disassembly (no PDB available):
    //   Char_Pixel_Width @ 0x1819c0: reads FontWidthBlockPtr[chr] + FontXSpacing.
    //     mov rax,[rip+..]; movzx ecx,cl; movzx eax,[rax+rcx]; add eax,[rip+..]; ret
    //     First 3 instructions = 14 bytes; +14 is a RIP-relative op, so patch=14.
    //   BGMessageBox @ 0xf8480: unique caller of the "MORE" button string;
    //     8 pushes + `sub rsp,0x778` end at +19, matching the 511-byte buffer
    //     zeroing that follows. patch=19.
    {0, 0x33e000, "release-gcc-ra",
     0x181f40, 0x1819e0, 0x1819c0, 0x207a00, 0, 0x207900, 0x117500, 0x76ad0, 0xf8480, 0, 0, 0,
     19, 19, 14, 19, 12,
     {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54},
     {0x48,0x85,0xc9,0x74,0x5b,0x0f,0xb6,0x01},
     {0x48,0x8b,0x05,0xf9,0x2b,0x19,0x00,0x0f},
     {0x41,0x54,0x53,0x48,0x83,0xec,0x28,0x84},
     {0x83,0xf9,0xfe,0x74,0x21,0x48,0x8b,0x05},
     {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54}},
};

static bool MatchesSig(const uint8_t* code, const uint8_t* sig)
{
    return std::memcmp(code, sig, 8) == 0;
}

// ---------------------------------------------------------------------------
// Byte-signature fallback for builds not in the table.
// mask byte 1 = compare, 0 = ignore (used for short-branch displacements).
// ---------------------------------------------------------------------------
struct Pattern {
    uint8_t bytes[32];
    uint8_t mask[32];
    int len;
    int patch;
};

static Pattern MakePattern(const uint8_t* b, const uint8_t* m, int len, int patch)
{
    Pattern p;
    memset(&p, 0, sizeof(p));
    memcpy(p.bytes, b, len);
    if (m) memcpy(p.mask, m, len); else memset(p.mask, 1, len);
    p.len = len;
    p.patch = patch;
    return p;
}

static uint64_t Scan(const uint8_t* begin, size_t size, const Pattern& p)
{
    if (size < static_cast<size_t>(p.len)) return UINT64_MAX;
    for (size_t i = 0; i + p.len <= size; ++i) {
        bool ok = true;
        for (int j = 0; j < p.len; ++j) {
            if (p.mask[j] && begin[i + j] != p.bytes[j]) { ok = false; break; }
        }
        if (ok) return i;
    }
    return UINT64_MAX;
}

// Count exact matches of a pattern in a range (capped), used to enforce the
// "exactly one hit" safety rule for optional FMV hook signatures.
static int CountMatches(const uint8_t* begin, size_t size, const Pattern& p, int cap)
{
    int n = 0;
    size_t i = 0;
    while (i + p.len <= size) {
        uint64_t off = Scan(begin + i, size - i, p);
        if (off == UINT64_MAX) break;
        if (++n >= cap) return n;
        i += static_cast<size_t>(off) + 1;
    }
    return n;
}

// ---------------------------------------------------------------------------
// Optional FMV (cutscene) subtitles.
//
// RA and TD share the same VQA engine (common/vqatask.cpp). VQA_Open is
// called with a VQAConfig* whose field 0 is the per-frame DrawerCallback. We
// hook VQA_Open and swap that pointer at runtime to draw Chinese captions into
// the 320x200 indexed frame buffer -- no static VQ_Call_Back address needed.
// The signatures below are verified to match exactly once in the reference
// RA (release-msvc) exe. On any build where they do not match uniquely, the
// subtitle hooks are simply left disabled; core localisation is unaffected.
// ---------------------------------------------------------------------------
static void ScanVQSymbols(uint8_t* base, int nsec, IMAGE_SECTION_HEADER* secFirst,
                          uint64_t moduleBase, GameSymbols& out)
{
    if (out.VQAOpen && out.VQAPlay) return; // already supplied via profile file

    // VQA_Open prolog (MSVC, shared with TD). 24-byte prolog; patch at 20.
    static const uint8_t vqaOpenSig[] = {
        0x40,0x53,0x55,0x41,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0x41,
        0x08,0x48,0x8d,0xa9,0xb8,0x00,0x00,0x00,0x4d,0x8b,0xf8,0x45};
    // VQA_Play prolog needs 32 bytes: its first 24 are a generic MSVC
    // stack-store sequence that occurs many times; the tail disambiguates.
    static const uint8_t vqaPlaySig[] = {
        0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x48,0x89,
        0x74,0x24,0x18,0x48,0x89,0x7c,0x24,0x20,0x41,0x54,0x41,0x56,
        0x41,0x57,0x48,0x83,0xec,0x20,0x45,0x33};

    // MinGW/GCC emits a different register-save order. These were verified
    // against the official win-gcc-x86_64 build with its COFF debug symbols:
    // VQA_Open=RVA 0x16d7e0, VQA_Play=RVA 0x16e300. The GCC VQA_Play pattern
    // masks the four-byte RIP displacement so a neighbouring compiler change
    // cannot create a false negative. Patch sizes stop on instruction
    // boundaries (19 bytes for Open, 17 bytes for Play).
    static const uint8_t gccOpenSig[] = {
        0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x57,0x56,0x53,
        0x48,0x83,0xec,0x38,0x45,0x31,0xc9,0x4c,0x89,0xc7,0x48,0x89};
    static const uint8_t gccPlaySig[] = {
        0x41,0x55,0x41,0x54,0x56,0x53,0x48,0x83,0xec,0x28,0x48,0x8b,
        0x1d,0x00,0x00,0x00,0x00,0x89,0xd6,0x49,0x89,0xcc};
    static const uint8_t gccPlayMask[] = {
        1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,1,1,1,1,1};

    Pattern openPats[2] = {
        MakePattern(vqaOpenSig, nullptr, sizeof(vqaOpenSig), 20),
        MakePattern(gccOpenSig, nullptr, sizeof(gccOpenSig), 19),
    };
    Pattern playPats[2] = {
        MakePattern(vqaPlaySig, nullptr, sizeof(vqaPlaySig), 15),
        MakePattern(gccPlaySig, gccPlayMask, sizeof(gccPlaySig), 17),
    };
    int openPatch[2] = {0, 0};
    int playPatch[2] = {0, 0};

    IMAGE_SECTION_HEADER* sec = secFirst;
    uint64_t openRva = UINT64_MAX, playRva = UINT64_MAX;
    for (int i = 0; i < nsec; ++i, ++sec) {
        bool isCode = (sec->Characteristics & IMAGE_SCN_CNT_CODE) != 0
                   || std::memcmp(sec->Name, ".text", 5) == 0;
        if (!isCode) continue;
        size_t n = sec->Misc.VirtualSize;
        uint8_t* s = base + sec->VirtualAddress;
        for (int k = 0; k < 2; ++k) {
            if (openRva == UINT64_MAX && CountMatches(s, n, openPats[k], 2) == 1) {
                uint64_t off = Scan(s, n, openPats[k]);
                if (off != UINT64_MAX) {
                    openRva = sec->VirtualAddress + off;
                    openPatch[0] = openPats[k].patch;
                }
            }
            if (playRva == UINT64_MAX && CountMatches(s, n, playPats[k], 2) == 1) {
                uint64_t off = Scan(s, n, playPats[k]);
                if (off != UINT64_MAX) {
                    playRva = sec->VirtualAddress + off;
                    playPatch[0] = playPats[k].patch;
                }
            }
        }
    }
    if (openRva != UINT64_MAX) {
        out.VQAOpen = moduleBase + openRva;
        out.vqaOpenPatchSize = openPatch[0];
    }
    if (playRva != UINT64_MAX) {
        out.VQAPlay = moduleBase + playRva;
        out.vqaPlayPatchSize = playPatch[0];
    }
}

const char* SymbolProfileName(int profile)
{
    if (profile > 0 && profile <= (int)(sizeof(kProfiles) / sizeof(kProfiles[0])))
        return kProfiles[profile - 1].name;
    if (profile == 7) return "signature-scan";
    if (profile == 8) return "dynamic-profile";
    return "unknown";
}

// A dynamic profile is authoritative for the addresses it carries. Anything
// it omits (font globals, briefing hooks, palette pages, VQA hooks) is filled
// from a matching built-in profile, so a fresh build never loses features that
// only the legacy profile knows about.
static void OverlaySymbols(GameSymbols& dst, const GameSymbols& src)
{
    // For a known build, keep the hand-verified patch boundaries when the
    // dynamic scanner lands on the same function. Unknown builds use the
    // freshly calculated boundaries.
    if (src.BufferPrint) {
        if (dst.BufferPrint != src.BufferPrint || dst.bpPatchSize < 14)
            dst.bpPatchSize = src.bpPatchSize;
        dst.BufferPrint = src.BufferPrint;
    }
    if (src.StringPixelWidth) {
        const bool same = dst.StringPixelWidth == src.StringPixelWidth && dst.swPatchSize >= 14;
        if (!same) {
            dst.swPatchSize = src.swPatchSize;
            if (src.swRipDispOffset) dst.swRipDispOffset = src.swRipDispOffset;
        }
        dst.StringPixelWidth = src.StringPixelWidth;
    }
    if (src.CharPixelWidth)   dst.CharPixelWidth = src.CharPixelWidth;
    if (src.FontHeight)       dst.FontHeight = src.FontHeight;
    if (src.FontYSpacing)     dst.FontYSpacing = src.FontYSpacing;
    if (src.ColorXlat)        dst.ColorXlat = src.ColorXlat;
    if (src.ProgEnd)          dst.ProgEnd = src.ProgEnd;
    if (src.ForceCD)          dst.ForceCD = src.ForceCD;
    if (src.BGMessageBox)     dst.BGMessageBox = src.BGMessageBox;
    if (src.WWMessageBoxProcess) {
        dst.WWMessageBoxProcess = src.WWMessageBoxProcess;
        if (src.mbPatchSize >= 14) dst.mbPatchSize = src.mbPatchSize;
    }
    if (src.VisiblePage)      dst.VisiblePage = src.VisiblePage;
    if (src.HiddenPage)       dst.HiddenPage = src.HiddenPage;
    if (src.GamePalette)      dst.GamePalette = src.GamePalette;
    if (src.VQAOpen)          dst.VQAOpen = src.VQAOpen;
    if (src.VQAPlay)          dst.VQAPlay = src.VQAPlay;
    if (src.ScorePrintCtor)   dst.ScorePrintCtor = src.ScorePrintCtor;
    if (src.ScorePrintUpdate) dst.ScorePrintUpdate = src.ScorePrintUpdate;
    if (src.ExtractString)    dst.ExtractString = src.ExtractString;
    if (src.vqaOpenPatchSize) dst.vqaOpenPatchSize = src.vqaOpenPatchSize;
    if (src.vqaPlayPatchSize) dst.vqaPlayPatchSize = src.vqaPlayPatchSize;
    if (src.cwPatchSize)      dst.cwPatchSize = src.cwPatchSize;
    if (src.bgPatchSize)      dst.bgPatchSize = src.bgPatchSize;
}

// The launcher regenerates vc_hooks_*.txt on every start and its scanner does
// not emit ScorePrint/Extract RVAs. For the known Red Alert build we ship with
// (stripped PE, Buffer_Print @ 0x181f40), fill in the verified code addresses
// when the profile omits them. The int-ID ScorePrintClass constructor is
// INLINED at its call sites, so Extract_String(SystemStrings, id) at 0x180670
// is the reliable place to observe the upstream text ID. All addresses were
// verified byte-for-byte against the runtime exe and are resolution-independent.
static void ApplyScorePrintFallback(uint32_t ts, uint32_t img,
                                    uint64_t moduleBase, GameSymbols& out)
{
    (void)ts; // TimeDateStamp is 0 in this stripped build; never gate on it.
    // Fingerprint the build by SizeOfImage + the verified Buffer_Print RVA.
    // The previous version gated bpRva on (ts && img); ts==0 made bpRva=0 and
    // the function returned early, so ExtractString/ScorePrintUpdate stayed 0
    // and every score label fell back to the original English bytes.
    const uint64_t bpRva = out.BufferPrint ? (out.BufferPrint - moduleBase) : 0;
    if (img != 0x33e000 || bpRva != 0x181f40) return;
    if (!out.ExtractString)    out.ExtractString    = moduleBase + 0x180670;
    // WWMessageBox::Process(char const*, int, int, int, bool). Translating the
    // message here (before the upstream Format_Window_String call) is what
    // makes the dialog shrink to the Chinese text instead of keeping the wide
    // English layout. 19-byte prolog ends on an instruction boundary.
    if (!out.WWMessageBoxProcess) {
        out.WWMessageBoxProcess = moduleBase + 0x0d4fa0;
        out.mbPatchSize = 19;
    }
    if (out.ScorePrintCtor || out.ScorePrintUpdate) return; // profile supplied them
    out.ScorePrintCtor = moduleBase + 0x0ffee0;
    out.ScorePrintUpdate = moduleBase + 0x0ff1c0;
}

bool ResolveSymbols(uint64_t moduleBase, GameSymbols& out)
{
    memset(&out, 0, sizeof(out));
    auto* base = reinterpret_cast<uint8_t*>(moduleBase);

    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return false;

    uint32_t ts = nt->FileHeader.TimeDateStamp;
    uint32_t img = nt->OptionalHeader.SizeOfImage;
    int nsec = nt->FileHeader.NumberOfSections;
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);

    // 1) Legacy profiles are only a compatibility fallback now. They carry
    //    extras (pages, palette, briefing hooks) that the dynamic scan does
    //    not expose, but their RVA table is never used as the primary source.
    GameSymbols builtin = {};
    for (int i = 0; i < (int)(sizeof(kProfiles) / sizeof(kProfiles[0])); ++i) {
        const Profile& p = kProfiles[i];
        if (p.ts != ts || p.img != img) continue;
        if (!MatchesSig(base + p.bp, p.bpSig) || !MatchesSig(base + p.sw, p.swSig))
            continue;
        if (p.cw && !MatchesSig(base + p.cw, p.cwSig)) continue;
        if (p.bg && !MatchesSig(base + p.bg, p.bgSig)) continue;
        builtin.BufferPrint = moduleBase + p.bp;
        builtin.StringPixelWidth = moduleBase + p.sw;
        builtin.CharPixelWidth = (p.cw && MatchesSig(base + p.cw, p.cwSig)) ? moduleBase + p.cw : 0;
        builtin.FontHeight = moduleBase + p.fh;
        builtin.FontYSpacing = p.fys ? moduleBase + p.fys : 0;
        builtin.ColorXlat = moduleBase + p.xlat;
        builtin.ProgEnd = (p.pe && MatchesSig(base + p.pe, p.peSig)) ? moduleBase + p.pe : 0;
        builtin.ForceCD = (p.cd && MatchesSig(base + p.cd, p.cdSig)) ? moduleBase + p.cd : 0;
        builtin.BGMessageBox = (p.bg && MatchesSig(base + p.bg, p.bgSig)) ? moduleBase + p.bg : 0;
        builtin.VisiblePage = p.vp ? moduleBase + p.vp : 0;
        builtin.HiddenPage = p.hp ? moduleBase + p.hp : 0;
        builtin.GamePalette = p.gp ? moduleBase + p.gp : 0;
        builtin.bpPatchSize = p.bpPatch;
        builtin.swPatchSize = p.swPatch;
        builtin.cwPatchSize = p.cwPatch;
        builtin.bgPatchSize = p.bgPatch;
        builtin.swRipDispOffset = p.swRipDisp;
        builtin.profile = i + 1;
        builtin.valid = true;
        break;
    }

    // 2) Runtime-discovered profile written by the launcher. This is now the
    //    authoritative source for hook addresses; the legacy table only fills
    //    fields the scanner intentionally does not emit.
    GameSymbols dynamic = {};
    if (LoadProfileFile(ts, img, moduleBase, dynamic)) {
        out = builtin.valid ? builtin : dynamic;
        if (builtin.valid) OverlaySymbols(out, dynamic);
        out.profile = 8;
        out.valid = true;
        ScanVQSymbols(base, nsec, sec, moduleBase, out);
        ApplyScorePrintFallback(ts, img, moduleBase, out);
        return true;
    }

    if (builtin.valid) {
        out = builtin;
        ScanVQSymbols(base, nsec, sec, moduleBase, out);
        ApplyScorePrintFallback(ts, img, moduleBase, out);
        return true;
    }

    // 2) signature scan over executable / data sections
    static const uint8_t bp1[] = {0x48,0x8b,0xc4,0x48,0x89,0x48,0x08,0x57,0x41,0x55,0x41,0x56,0x48,0x81,0xec};
    static const uint8_t bp2[] = {0x48,0x89,0x4c,0x24,0x08,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x57,0x48,0x81,0xec};
    static const uint8_t bp3[] = {0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x55,0x57,0x56,0x53,0x48,0x81,0xec};
    static const uint8_t sw1[] = {0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9,0x48,0x85,0xc9,0x75,0x08,0x33,0xc0};
    static const uint8_t sw2[] = {0x48,0x83,0xec,0x08,0x4c,0x8b,0xc9,0x48,0x85,0xc9,0x75,0x07,0x33,0xc0};
    static const uint8_t sw3[] = {0x48,0x85,0xc9,0x74,0x5b,0x0f,0xb6,0x01,0x84,0xc0,0x74,0x54,0x4c,0x8b,0x15};
    static const uint8_t sw3mask[] = {1,1,1,1,0,1,1,1,1,1,1,0,1,1,1};
    static const uint8_t xlat[] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,1,0,0,0};
    static const uint8_t fontw[] = {8,8,0,0,0,0,0,0};

    Pattern bpPatterns[3] = {
        MakePattern(bp1, nullptr, sizeof(bp1), 19),
        MakePattern(bp2, nullptr, sizeof(bp2), 21),
        MakePattern(bp3, nullptr, sizeof(bp3), 19),
    };
    Pattern swPatterns[3] = {
        MakePattern(sw1, nullptr, sizeof(sw1), 14),
        MakePattern(sw2, nullptr, sizeof(sw2), 14),
        MakePattern(sw3, sw3mask, sizeof(sw3), 19),
    };
    Pattern xlatPat = MakePattern(xlat, nullptr, sizeof(xlat), 0);
    Pattern fontwPat = MakePattern(fontw, nullptr, sizeof(fontw), 0);

    uint64_t bpRva = UINT64_MAX, swRva = UINT64_MAX;
    uint64_t xlatRva = UINT64_MAX, fwRva = UINT64_MAX;
    int bpPatch = 0, swPatch = 0, swRip = -1;

    for (int i = 0; i < nsec; ++i, ++sec) {
        size_t n = sec->Misc.VirtualSize;
        uint8_t* s = base + sec->VirtualAddress;
        bool isCode = (sec->Characteristics & IMAGE_SCN_CNT_CODE) != 0
                   || std::memcmp(sec->Name, ".text", 5) == 0;
        bool isData = std::memcmp(sec->Name, ".data", 5) == 0;

        if (isCode) {
            if (bpRva == UINT64_MAX) {
                for (int k = 0; k < 3; ++k) {
                    uint64_t off = Scan(s, n, bpPatterns[k]);
                    if (off != UINT64_MAX) {
                        bpRva = sec->VirtualAddress + off;
                        bpPatch = bpPatterns[k].patch;
                        break;
                    }
                }
            }
            if (swRva == UINT64_MAX) {
                for (int k = 0; k < 3; ++k) {
                    uint64_t off = Scan(s, n, swPatterns[k]);
                    if (off != UINT64_MAX) {
                        swRva = sec->VirtualAddress + off;
                        swPatch = swPatterns[k].patch;
                        swRip = (k == 2) ? 12 : -1;
                        break;
                    }
                }
            }
        }
        if (isData) {
            if (xlatRva == UINT64_MAX) {
                uint64_t off = Scan(s, n, xlatPat);
                if (off != UINT64_MAX) xlatRva = sec->VirtualAddress + off;
            }
            if (xlatRva != UINT64_MAX && fwRva == UINT64_MAX) {
                // FontHeight/FontWidth sit near ColorXlat, but the distance
                // differs between the MSVC and MinGW layouts.
                uint64_t lo = xlatRva > 0x400 ? xlatRva - 0x400 : 0;
                uint64_t hi = xlatRva + 0x400;
                uint64_t beginSec = sec->VirtualAddress;
                uint64_t endSec = beginSec + n;
                if (lo < beginSec) lo = beginSec;
                if (hi > endSec) hi = endSec;
                if (lo < hi) {
                    uint64_t off = Scan(base + lo, static_cast<size_t>(hi - lo), fontwPat);
                    if (off != UINT64_MAX) fwRva = lo + off;
                }
            }
        }
    }

    if (bpRva == UINT64_MAX || swRva == UINT64_MAX ||
        xlatRva == UINT64_MAX || fwRva == UINT64_MAX ||
        bpPatch < 14 || swPatch < 14)
        return false;

    out.BufferPrint = moduleBase + bpRva;
    out.StringPixelWidth = moduleBase + swRva;
    out.FontHeight = moduleBase + fwRva + 1;
    out.ColorXlat = moduleBase + xlatRva;
    out.bpPatchSize = bpPatch;
    out.swPatchSize = swPatch;
    out.swRipDispOffset = swRip;
    out.profile = 7;
    out.valid = true;
    ScanVQSymbols(base, nsec, IMAGE_FIRST_SECTION(nt), moduleBase, out);
    ApplyScorePrintFallback(ts, img, moduleBase, out);
    return true;
}
