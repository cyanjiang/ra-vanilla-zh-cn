// Resolve game-internal function/global addresses at injection time.
// The game exe is never patched on disk; all addresses are derived from the
// loaded module base plus a per-build RVA profile.
#ifndef VC_INJECT_SYMBOLS_H
#define VC_INJECT_SYMBOLS_H

#include <cstdint>

struct GameSymbols {
    uint64_t BufferPrint;       // common/font.cpp::Buffer_Print
    uint64_t StringPixelWidth;  // common/font.cpp::String_Pixel_Width
    uint64_t CharPixelWidth;    // common/font.cpp::Char_Pixel_Width(char)
    uint64_t FontHeight;        // char global
    uint64_t FontYSpacing;      // int global, 0 if unknown
    uint64_t ColorXlat;         // unsigned char[16][16] (also the font palette)
    uint64_t ProgEnd;           // redalert/startup.cpp::Prog_End(why, fatal), 0 if unknown
    uint64_t ForceCD;           // Force_CD_Available(int), 0 if unknown
    uint64_t BGMessageBox;      // redalert/scenario.cpp::BGMessageBox(msg, btn1, btn2)
    // redalert/msgbox.cpp::WWMessageBox::Process(char const*, int, int, int, bool)
    // Hooked so the message and button labels are Chinese BEFORE the upstream
    // Format_Window_String() measures the dialog; otherwise the box keeps the
    // (much wider) English layout and the buttons end up far apart.
    uint64_t WWMessageBoxProcess;
    uint64_t VisiblePage;       // GraphicViewPortClass global, 0 if unknown
    uint64_t HiddenPage;        // GraphicViewPortClass global, 0 if unknown
    uint64_t GamePalette;       // PaletteClass (256 RGBClass entries), 0 if unknown
    // redalert/score.cpp::ScorePrintClass. When present, the DLL hooks the
    // int-text-ID constructor and Update() to translate score labels by their
    // upstream text ID (no coordinate/character guessing). 0 when unknown.
    uint64_t ScorePrintCtor;    // ScorePrintClass(int string,int x,int y,const void* pal,int bg)
    uint64_t ScorePrintUpdate;  // ScorePrintClass::Update()
    // redalert/inline.h::Text_String -> Extract_String(SystemStrings, id).
    // Hooked because the int-ID ScorePrintClass constructor is inlined at its
    // call sites; this is where the upstream text ID is still observable.
    uint64_t ExtractString;     // Extract_String(void* table,int id) -> const char*
    // Optional FMV subtitle hooks (cutscene captions). All are 0 when a build
    // does not expose them; the subtitle feature then stays disabled.
    uint64_t VQAOpen;           // common/vqatask.cpp::VQA_Open(handle, name, config), 0 if unknown
    uint64_t VQAPlay;           // common/vqatask.cpp::VQA_Play(handle, mode), 0 if unknown
    int      vqaOpenPatchSize;  // instruction boundary for VQA_Open hook
    int      vqaPlayPatchSize;  // instruction boundary for VQA_Play hook
    int      bpPatchSize;       // instruction boundary, >= 14
    int      swPatchSize;       // instruction boundary, >= 14
    int      cwPatchSize;       // instruction boundary, >= 14, 0 if unknown
    int      bgPatchSize;       // instruction boundary, >= 14, 0 if unknown
    int      mbPatchSize;       // instruction boundary, >= 14, 0 if unknown
    int      swRipDispOffset;   // start of RIP-relative instruction in SW prolog, or -1
    int      profile;           // 1..6 = known build, 7 = signature scan
    bool     valid;
};

// `moduleBase` is the loaded exe image base. Reads the in-memory PE headers,
// matches a known build fingerprint (or falls back to byte-signature scan),
// and fills in the hook targets. Returns false when nothing safe was found.
bool ResolveSymbols(uint64_t moduleBase, GameSymbols& out);

const char* SymbolProfileName(int profile);

#endif
