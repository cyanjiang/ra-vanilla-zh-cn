// vc_i18n_inject.dll -- runtime DLL injection localisation for Vanilla-Conquer.
//
// Does NOT modify the game executable on disk. The game is launched as an
// untouched original (VC_I18N=OFF) by the GUI launcher, which injects this DLL
// while the main thread is suspended. At load time we install inline hooks on
// the shared text-rendering functions (Buffer_Print / String_Pixel_Width) and
// translate + draw Chinese at runtime using the self-contained vc_i18n CJK
// engine bundled into this DLL.
//
// The GUI launcher extracts this DLL next to the game and injects it while
// the main thread is suspended; no command-line injector is required.
#include "hook.h"
#include "symbols.h"
#include "engine/vc_i18n.h"

#include <windows.h>
#include <intrin.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <unordered_set>
#include <unordered_map>
#include <vector>
#include <string>

typedef int  (*BufferPrintFn)(void* thisptr, const char* str, int x, int y, int fg, int bg);
typedef unsigned (*StringPixelWidthFn)(const char* str);
typedef int  (*CharPixelWidthFn)(char ch);
typedef int  (*BGMessageBoxFn)(const char* msg, int btn1, int btn2);
typedef void (*ProgEndFn)(const char* why, bool fatal);
typedef bool (*ForceCDFn)(int cd);
// Cutscene (VQA) hooks. VQA_Open(handle, name, config) carries a VQAConfig*
// whose field 0 is the per-frame DrawerCallback. VQA_Play(handle, mode) covers
// movies launched from a pre-opened handle (choose-side intro), which bypass
// the by-name path. VQ_Call_Back(buffer, frame) draws before 2x scale.
typedef int  (*VQAOpenFn)(void* handle, const char* name, void* config);
typedef int  (*VQAPlayFn)(void* handle, int mode);
typedef int  (*VQCallBackFn)(unsigned char* framebuffer, int frame);

static GameSymbols g_sym;
static uint64_t    g_moduleBase = 0;
static hook::Hook  g_hookBufferPrint;
static hook::Hook  g_hookStringWidth;
static hook::Hook  g_hookCharWidth;
static hook::Hook  g_hookBGMessageBox;
static hook::Hook  g_hookProgEnd;
static hook::Hook  g_hookForceCD;
static hook::Hook  g_hookVQAOpen;
static hook::Hook  g_hookVQAPlay;
static BufferPrintFn g_origBufferPrint = nullptr;
static StringPixelWidthFn g_origStringWidth = nullptr;
static CharPixelWidthFn g_origCharWidth = nullptr;
static BGMessageBoxFn g_origBGMessageBox = nullptr;
static ProgEndFn g_origProgEnd = nullptr;
static ForceCDFn g_origForceCD = nullptr;
static VQAOpenFn g_origVQAOpen = nullptr;
static VQAPlayFn g_origVQAPlay = nullptr;
// Runtime-discovered DrawerCallback from VQAConfig field 0 (compiler-agnostic).
static VQCallBackFn g_origVQCallBackFromConfig = nullptr;
// Maps VQAHandle* -> the VQA name it was opened with (choose-side intro plays
// a pre-opened handle via VQA_Play, never entering the by-name path).
static std::unordered_map<void*, std::string> g_vqaHandleNames;
// The live handle is the compiler-agnostic anchor for locating the movie's
// palette inside its heap block at runtime.
static void* g_fmvHandle = nullptr;
static bool g_installed = false;

// State for the original BGMessageBox typewriter, which prints ONE BYTE per
// Buffer_Print call. UTF-8 codepoints have to be reassembled before drawing.
static bool        g_briefActive = false;
static std::string g_briefPrintSeq;
static std::string g_briefWidthSeq;
static std::string g_briefDrawnSeq;   // last completed glyph, replayed on 2nd surface
static unsigned char g_briefLastByte = 0;
static bool        g_briefDupPending = false;
static size_t      g_briefPrintNeed = 0;
static size_t      g_briefWidthNeed = 0;

// ---- runtime string capture (VC_I18N_CAPTURE=1) ------------------------
// Dumps every distinct English string the game asks to render, in the exact
// byte form the engine sees (dipthong-compressed bytes included). Used to
// discover untranslated strings across all screens before translating them.
static bool g_capture = false;
static std::unordered_set<std::string> g_captured;

static void CaptureString(const char* s)
{
    if (!g_capture || !s || !*s) return;
    std::string key(s);
    if (key.size() > 8192) return;            // ignore pathological blobs
    if (!g_captured.insert(key).second) return; // already written
    FILE* f = fopen("vc_capture.txt", "ab");
    if (!f) return;
    // One record per line: hex-encode so embedded \r\n\t and bytes >=0x80
    // survive byte-for-byte and are easy to decode offline.
    static const char* hex = "0123456789abcdef";
    for (unsigned char c : key) {
        fputc(hex[c >> 4], f);
        fputc(hex[c & 15], f);
    }
    fputc('\n', f);
    fclose(f);
}

// Reflection of GraphicViewPortClass (x64, common/graphicsviewport.h):
//   +0 intptr_t Offset; +8 Width; +12 Height; +16 XAdd; +20 XPos; +24 YPos; +28 Pitch
struct VPView {
    intptr_t Offset;
    int Width, Height, XAdd, XPos, YPos, Pitch;
};

static void Log(const char* fmt, ...)
{
    if (!getenv("VC_I18N_PROBE")) return;   // silent unless diagnostics requested
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    FILE* f = fopen("vc_inject.log", "a");
    if (f) { fprintf(f, "%s\n", buf); fclose(f); }
}

// Pick the single ink index used for a flat CJK glyph from the caller's
// gradient ramp.
//
// Slots 0..3 are NOT body colours: slot 0 is the caller's background, slot 1
// is the raw foreground marker and slots 2/3 are the shadow/back colours that
// Fancy_Text_Print() often sets to the same value. Counting those slots made
// the objective text pick palette index 12 -- BLUE in the RA palette -- which
// is exactly the blue/invisible glyph the user reported. The real glyph body
// lives in slots 4..15: either one colour repeated across all of them (plain
// non-gradient text) or a short ramp such as 144..149 (bright/gradient text).
// Prefer the repeated colour; when the ramp has no repeat, take its middle
// entry so the Chinese stroke matches the Latin stroke body.
static int PickInk(int fg, int bg, uint64_t colorXlat)
{
    if (!colorXlat) return fg;
    const unsigned char (*xlat)[16] = reinterpret_cast<const unsigned char(*)[16]>(colorXlat);
    int counts[256] = {0};
    int shades[16];
    int shade_count = 0;
    int slots = 0;
    for (int i = 4; i < 16; ++i) {
        int shade = xlat[0][i];
        if (shade == 0 || shade == bg) continue;
        ++slots;
        ++counts[shade];
        bool known = false;
        for (int n = 0; n < shade_count; ++n) {
            if (shades[n] == shade) { known = true; break; }
        }
        if (!known && shade_count < 16) shades[shade_count++] = shade;
    }
    if (slots >= 2) {
        int body = 0, best = 0;
        for (int s = 0; s < 256; ++s) {
            if (counts[s] > best) { best = counts[s]; body = s; }
        }
        if (best >= 2) return body;
        if (shade_count > 0) {
            // Keep the ramp in the order the game installed it; the colour
            // ramp is already ordered dark -> bright by PALETTE.CPS.
            return shades[shade_count / 2];
        }
    }
    return fg;
}

// The one-line mission objective is drawn at (0,16) with fg=146/bg=0.
// Its Latin font uses the 6pt gradient ramp in ColorXlat slots 10..15:
// 10..13 are shadow shades, 14 is the stroke body and 15 is the highlight.
// An unmodified RA95 run paints "Find Einstein." with slot 14, i.e. palette
// index 148 (RGB 156,188,116 in the snow mission). Use that same slot for the
// CJK glyphs so the translated objective keeps the original game's colour
// instead of an arbitrary white or the darker ramp middle.
static int ObjectiveInk(int fg)
{
    if (!g_sym.ColorXlat) return fg;
    const unsigned char* xlat = reinterpret_cast<const unsigned char*>(g_sym.ColorXlat);
    int body = xlat[14];
    return body ? body : fg;
}

// In-game metal tab captions ("Options" / "Sidebar") are drawn with
// TPF_METAL12 into a short metal plate. PickInk()'s repeated-shade rule
// lands on the grey shadow slot for that font, while the original Metal12
// glyph strokes use the bright end of the ramp. Match the Latin caption by
// and drawing at the original 12-pixel face. The fg-driven colour also lets
// the caption light up on click, just like the Latin Metal12 title.
static bool IsTopTabLabel(const char* text)
{
    // UTF-8 for the two translated Metal12 tab captions.
    static const char kOptions[] = "\xe9\x80\x89\xe9\xa1\xb9";
    static const char kSidebar[] = "\xe4\xbe\xa7\xe8\xbe\xb9\xe6\xa0\x8f";
    if (!text) return false;
    return std::strcmp(text, kOptions) == 0 || std::strcmp(text, kSidebar) == 0;
}

// The Latin Metal12 glyph paints its strokes through ColorXlat[0][1], and
// Buffer_Print sets that slot to the caller's foreground colour every frame.
// TabClass::Hilite_Tab() changes MetalScheme.Color from 128 to 134 on click,
// so using the incoming fg reproduces the original highlight automatically.
static int TopTabInk(int fg)
{
    return fg;
}

// Number of bytes expected after a UTF-8 lead byte. 0 = not a lead byte.
static size_t Utf8LeadLength(unsigned char lead)
{
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

// Paint a whole UTF-8 string into the game surface using the CJK engine.
static int DrawCjkString(void* thisptr, const char* text, int x, int y, int fg, int bg)
{
    if (!text || !*text || !g_origBufferPrint) return 0;
    const VPView* vp = static_cast<const VPView*>(thisptr);
    const int pitch = vp->XAdd + vp->Width + vp->Pitch;
    if (pitch <= 0 || vp->Width <= x || vp->Height <= y) return 0;

    const bool top_tab = IsTopTabLabel(text);

    vc_i18n::Surface surface;
    surface.pixels = reinterpret_cast<unsigned char*>(vp->Offset) + y * pitch + x;
    surface.width  = vp->Width - x;
    surface.height = vp->Height - y;
    // Keep the caption on the metal plate; a 10px face fits but must not
    // spill onto the map below.
    if (top_tab && surface.height > 12) surface.height = 12;
    surface.pitch  = pitch;
    // Get_Font_Palette_Ptr() in the game source just returns ColorXlat.
    // Using the address directly removes a dependency on another symbol.
    surface.palette = reinterpret_cast<const unsigned char*>(g_sym.ColorXlat);

    // A CJK glyph is 1-bit, so it can only be inked with ONE palette index.
    // The Latin blitter paints each glyph through the ColorXlat ramp. Slots
    // 0..3 are background/foreground markers and shadow colours; the actual
    // stroke body is in slots 4..15. PickInk() ignores the shadow slots and
    // selects the body colour from that range. Only the briefing typewriter
    // (TBLACK/TBLACK) keeps the explicit WHITE override.
    int ink = vc_i18n::Ink();
    if (ink >= 0)
        surface.color = ink;
    else
        surface.color = PickInk(fg, bg, g_sym.ColorXlat);
    if (g_briefActive && text[0] && std::strlen(text) <= 4)
        surface.color = 15;

    // Mission objective ticker: use exactly the gradient slot the original
    // Latin glyph would use for this line, so the Chinese text matches the
    // unmodified game's colour in every scenario palette.
    if (!g_briefActive && x == 0 && y == 16)
        surface.color = ObjectiveInk(fg);

    // Metal tab captions: the Latin Metal12 strokes use the bright end of
    // the ramp, not the grey body PickInk() finds in that font's remap.
    if (top_tab)
        surface.color = TopTabInk(fg);

    {
        static int cjkLogCount = 0;
        // Skip the per-frame objective ticker at (0,16); it floods the log and
        // hides the UI strings we actually want to inspect (tooltips, sidebar).
        if (!(x == 0 && y == 16) && cjkLogCount++ < 400) {
            Log("BP cjk=[%s] x=%d y=%d fg=%d bg=%d ink=%d brief=%d fh=%d vp=%dx%d xlat0=[%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d]",
                text, x, y, fg, bg, surface.color, (int)g_briefActive,
                g_sym.FontHeight ? (int)*reinterpret_cast<const int8_t*>(g_sym.FontHeight) : -1,
                vp->Width, vp->Height,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[0] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[1] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[2] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[3] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[4] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[5] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[6] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[7] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[8] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[9] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[10] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[11] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[12] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[13] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[14] : -1,
                g_sym.ColorXlat ? ((const unsigned char*)g_sym.ColorXlat)[15] : -1);
        }
    }

    int legacy_height = g_sym.FontHeight
        ? (int)*reinterpret_cast<const int8_t*>(g_sym.FontHeight) : 12;
    if (vc_i18n::FacePx() > 0) vc_i18n::SelectFace(vc_i18n::FacePx());
    else vc_i18n::SelectFont(legacy_height);
    vc_i18n::Draw(surface, text, 0, 0);
    if (top_tab) vc_i18n::SetFacePx(0);
    return 0;
}

// ---- hooked Buffer_Print ------------------------------------------------
static int Hooked_BufferPrint(void* thisptr, const char* string, int x, int y, int fg, int bg)
{
    if (!string || !g_origBufferPrint) return 0;

    // The vanilla briefing typewriter calls Print() once per byte. Rebuild a
    // UTF-8 codepoint from those calls and paint it as one CJK glyph.
    if (g_briefActive && vc_i18n::Active() && string[0] && string[1] == '\0') {
        const unsigned char c = static_cast<unsigned char>(string[0]);
        if (c >= 0x80) {
            // BGMessageBox prints every byte to BOTH SeenPage and
            // seen_buff_save. Pair the two consecutive calls so one UTF-8
            // logical byte is counted once and painted on both surfaces.
            if (g_briefDupPending && c == g_briefLastByte) {
                g_briefDupPending = false;
                if (!g_briefDrawnSeq.empty())
                    DrawCjkString(thisptr, g_briefDrawnSeq.c_str(), x, y, fg, bg);
                return 0;
            }
            g_briefDupPending = true;
            g_briefLastByte = c;
            g_briefDrawnSeq.clear();

            const size_t lead = Utf8LeadLength(c);
            if (lead) {
                g_briefPrintSeq.clear();
                g_briefPrintSeq.push_back(static_cast<char>(c));
                g_briefPrintNeed = lead;
                return 0;
            }
            if ((c & 0xC0) == 0x80 && !g_briefPrintSeq.empty()) {
                g_briefPrintSeq.push_back(static_cast<char>(c));
                if (g_briefPrintSeq.size() >= g_briefPrintNeed) {
                    g_briefDrawnSeq = g_briefPrintSeq;
                    DrawCjkString(thisptr, g_briefDrawnSeq.c_str(), x, y, fg, bg);
                    g_briefPrintSeq.clear();
                    g_briefPrintNeed = 0;
                }
                return 0;
            }
            g_briefPrintSeq.clear();
            g_briefPrintNeed = 0;
        } else {
            g_briefPrintSeq.clear();
            g_briefPrintNeed = 0;
            g_briefDrawnSeq.clear();
            g_briefDupPending = false;
        }
    }

    CaptureString(string);
    if (!vc_i18n::Active())
        return hook::CallOriginal(g_hookBufferPrint, g_origBufferPrint,
                                  thisptr, string, x, y, fg, bg);

    const char* translated = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, string);

    // Plain ASCII stays with the original Westwood blitter (keeps the
    // hand-drawn digits and Latin glyphs sharp).
    bool needs_cjk = false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(translated); *p; ++p) {
        if (*p >= 0x80) { needs_cjk = true; break; }
    }
    if (!needs_cjk)
        return hook::CallOriginal(g_hookBufferPrint, g_origBufferPrint,
                                  thisptr, translated, x, y, fg, bg);

    return DrawCjkString(thisptr, translated, x, y, fg, bg);
}

// ---- hooked String_Pixel_Width ------------------------------------------
static unsigned Hooked_StringWidth(const char* str)
{
    if (!str || !g_origStringWidth) return 0;
    CaptureString(str);
    if (!vc_i18n::Active())
        return hook::CallOriginal(g_hookStringWidth, g_origStringWidth, str);
    const char* translated = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, str);
    bool cjk = false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(translated); *p; ++p) {
        if (*p >= 0x80) { cjk = true; break; }
    }
    if (!cjk) return hook::CallOriginal(g_hookStringWidth, g_origStringWidth, translated);
    const bool top_tab = IsTopTabLabel(translated);
    int legacy_height = g_sym.FontHeight
        ? (int)*reinterpret_cast<const int8_t*>(g_sym.FontHeight) : 12;
    if (vc_i18n::FacePx() > 0) vc_i18n::SelectFace(vc_i18n::FacePx());
    else vc_i18n::SelectFont(legacy_height);
    unsigned width = vc_i18n::Measure(translated);
    if (top_tab) vc_i18n::SetFacePx(0);
    return width;
}

// ---- hooked Char_Pixel_Width ---------------------------------------------
// The briefing typewriter advances xprint by this function after each byte.
// Returning the CJK advance on the LAST byte of a UTF-8 sequence keeps the
// Chinese text from being overprinted on the same column.
static int Hooked_CharPixelWidth(char ch)
{
    if (!g_origCharWidth) return 0;
    if (g_briefActive && vc_i18n::Active()) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c >= 0x80) {
            const size_t lead = Utf8LeadLength(c);
            if (lead) {
                g_briefWidthSeq.clear();
                g_briefWidthSeq.push_back(static_cast<char>(c));
                g_briefWidthNeed = lead;
                return 0;
            }
            if ((c & 0xC0) == 0x80 && !g_briefWidthSeq.empty()) {
                g_briefWidthSeq.push_back(static_cast<char>(c));
                if (g_briefWidthSeq.size() >= g_briefWidthNeed) {
                    const char* p = g_briefWidthSeq.c_str();
                    const uint32_t cp = vc_i18n::NextCodepoint(p);
                    const int w = static_cast<int>(vc_i18n::Advance(static_cast<char32_t>(cp)));
                    g_briefWidthSeq.clear();
                    g_briefWidthNeed = 0;
                    return w;
                }
                return 0;
            }
            g_briefWidthSeq.clear();
            g_briefWidthNeed = 0;
        } else {
            g_briefWidthSeq.clear();
            g_briefWidthNeed = 0;
        }
    }
    return hook::CallOriginal(g_hookCharWidth, g_origCharWidth, ch);
}

// ---- hooked BGMessageBox -------------------------------------------------
// Translate and pre-wrap the WHOLE briefing before BGMessageBox copies it
// into its fixed 511-byte buffer and starts the one-byte-at-a-time typewriter.
static int Hooked_BGMessageBox(const char* msg, int btn1, int btn2)
{
    if (!g_origBGMessageBox) return 0;
    CaptureString(msg);

    static std::string prepared;
    prepared.clear();
    const char* use = msg;
    if (msg && vc_i18n::Active()) {
        const char* translated = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, msg);
        // 280px leaves headroom under the game's 300px wrap limit. The
        // original wrapper is byte-based, so give it pre-broken lines.
        std::string wrapped = vc_i18n::WrapUtf8(translated, 2000);
        for (size_t i = 0; i < wrapped.size(); ++i) {
            if (wrapped[i] == '\n' || wrapped[i] == '@') wrapped[i] = '\r';
        }
        if (wrapped.size() > 510) {
            size_t cut = 510;
            while (cut > 0 && (static_cast<unsigned char>(wrapped[cut]) & 0xC0) == 0x80)
                --cut;
            wrapped.resize(cut);
        }
        prepared = wrapped;
        use = prepared.c_str();
        Log("brief msg=[%s] -> [%s] bytes=%d", msg ? msg : "(null)",
            prepared.c_str(), (int)prepared.size());
    }

    g_briefActive = true;
    g_briefPrintSeq.clear();
    g_briefWidthSeq.clear();
    g_briefDrawnSeq.clear();
    g_briefLastByte = 0;
    g_briefDupPending = false;
    g_briefPrintNeed = 0;
    g_briefWidthNeed = 0;

    const int ret = hook::CallOriginal(g_hookBGMessageBox, g_origBGMessageBox,
                                       use, btn1, btn2);

    g_briefActive = false;
    g_briefPrintSeq.clear();
    g_briefWidthSeq.clear();
    g_briefDrawnSeq.clear();
    g_briefDupPending = false;
    g_briefPrintNeed = 0;
    g_briefWidthNeed = 0;
    return ret;
}

// ---- fatal-exit interception --------------------------------------------
// The game calls Prog_End(why, true) for many soft failures (CD checks,
// scenario INI reads, ...). Its "fatal" branch deliberately dereferences
// address 0, which is what terminates the process without any message on a
// modern Windows build. Log the reason and turn it into a normal exit so the
// localised UI stays usable.
static void Hooked_ProgEnd(const char* why, bool fatal)
{
    uint64_t from = reinterpret_cast<uint64_t>(_ReturnAddress());
    Log("Prog_End why=[%s] fatal=%d from=RVA=%llx",
        why ? why : "(null)", (int)fatal,
        (unsigned long long)(from - g_moduleBase));
    if (!g_origProgEnd) return;
    hook::CallOriginal(g_hookProgEnd, g_origProgEnd, why, false);
}

// All mission data ships in the game folder; the original CD-swap check is
// obsolete and kills the game when launching a campaign mission. Treat every
// CD request as satisfied.
static bool Hooked_ForceCD(int cd)
{
    Log("Force_CD_Available(%d) -> true", cd);
    return true;
}

// ---- Cutscene (VQA) subtitles --------------------------------------------
// A VQA frame is a 320x200 8-bit indexed image. We draw the caption into that
// buffer BEFORE the game's 2x interpolation, so it scales exactly like a
// native Westwood caption and needs no external overlay window.
//
// Each movie installs its own palette, so a fixed palette index is not safe:
// an index that is bright yellow in one movie can be black in another. We
// locate the decoder's live palette from the VQAHandle heap block at runtime
// (compiler-agnostic: content-based validation, no struct offsets) and pick a
// bright warm index plus a dark index for the outline. If the palette cannot
// be found we skip drawing that frame rather than paint an invisible caption.

static int  g_fmvInk = -1;       // last known good indices, used as fallback
static int  g_fmvOutline = -1;
// The palette can drift slightly from frame to frame in a single movie. Re-picking
// the brightest index on every frame makes the same caption alternate between
// neighbouring palette entries, which looks like flicker. Lock the choice per
// movie and only re-pick when the locked index has clearly gone dark.
static int  g_fmvInkLocked = -1;
static int  g_fmvOutlineLocked = -1;
static std::string g_fmvInkMovie;

static bool FmvOutlineEnabled()
{
    char v[8] = { 0 };
    GetEnvironmentVariableA("VC_I18N_FMV_OUTLINE", v, sizeof(v));
    if (!v[0]) return true;      // default: outline on
    return !(v[0] == '0' || v[0] == 'o' || v[0] == 'O' || v[0] == 'f' || v[0] == 'F');
}

// A real VQA palette: 256 RGB entries stored as 6-bit colour bytes, starting
// with a true-black transparent entry at index 0 and containing bright/warm
// entries. Content validation rejects the colour-translation table that also
// lives near the palette in some builds.
static bool PaletteLooksValid(const unsigned char* p)
{
    int bright = 0, dark = 0, nonzero = 0;
    for (int i = 0; i < 256; ++i) {
        const int r = p[i*3] & 0x3f, gch = p[i*3+1] & 0x3f, b = p[i*3+2] & 0x3f;
        const int lum = r + gch + b;
        if (lum > 120) ++bright;
        if (lum < 24) ++dark;
        if (lum) ++nonzero;
    }
    if (nonzero <= 200 || bright < 4 || dark < 4) return false;
    const int r0 = p[0] & 0x3f, g0 = p[1] & 0x3f, b0 = p[2] & 0x3f;
    if (r0 + g0 + b0 > 1) return false;              // index 0 must be black
    int warm = 0;
    for (int i = 0; i < 256; ++i) {
        const int r = p[i*3] & 0x3f, gch = p[i*3+1] & 0x3f, b = p[i*3+2] & 0x3f;
        if (r >= 45 && gch >= 40 && r + gch - b >= 60) ++warm;
    }
    return warm >= 3;
}

static const unsigned char* FindPaletteInBlock(const unsigned char* begin, size_t size)
{
    if (size < 4 + 768) return nullptr;
    for (size_t i = 0; i + 4 + 768 <= size; ++i) {
        uint32_t v;
        memcpy(&v, begin + i, 4);
        if (v != 256 && v != 384 && v != 512 && v != 768) continue;
        const unsigned char* cand = begin + i + 4;
        if (PaletteLooksValid(cand)) return cand;
    }
    return nullptr;
}

static const unsigned char* FindPaletteAt(const void* addr, size_t size)
{
    if (!addr || reinterpret_cast<uintptr_t>(addr) <= 0x10000) return nullptr;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) != sizeof(mbi) || mbi.State != MEM_COMMIT)
        return nullptr;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(addr);
    const unsigned char* regionEnd = reinterpret_cast<const unsigned char*>(mbi.BaseAddress) + mbi.RegionSize;
    if (base + size > regionEnd) size = static_cast<size_t>(regionEnd - base);
    return FindPaletteInBlock(base, size);
}

static const unsigned char* FindPaletteFromHandle()
{
    void* h = g_fmvHandle;
    if (!h || reinterpret_cast<uintptr_t>(h) <= 0x10000) return nullptr;
    void* vqabuf = nullptr;
    __try { vqabuf = *reinterpret_cast<void**>((unsigned char*)h + 0x10); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    const unsigned char* found = FindPaletteAt(vqabuf, 0x6f8);
    if (found) return found;
    found = FindPaletteAt(vqabuf, 0x2000);
    if (found) return found;
    return FindPaletteAt(h, 0x1000);
}

static bool FmvReadPalette(unsigned char* pal)
{
    const unsigned char* found = FindPaletteFromHandle();
    if (!found) return false;
    memcpy(pal, found, 768);
    return true;
}

// Mutable handle to the decoder's live 256-colour palette. The DrawerCallback
// runs BEFORE the game applies the palette to hardware, so rewriting one
// unused entry here gives the caption a colour that cannot drift with the
// movie's own palette changes.
static unsigned char* FmvPaletteSource()
{
    return const_cast<unsigned char*>(FindPaletteFromHandle());
}

// Pick a bright warm caption index and the darkest index for the outline from
// the movie's current palette. Cached per palette snapshot.
static void FmvPickInk(unsigned char* pal, int& ink, int& outline, int forcedInk)
{
    int darkIdx = 0, darkLum = 0x7fffffff;
    for (int i = 0; i < 256; ++i) {
        const int lum = (pal[i*3] & 0x3f) + (pal[i*3+1] & 0x3f) + (pal[i*3+2] & 0x3f);
        if (lum < darkLum) { darkLum = lum; darkIdx = i; }
    }
    g_fmvOutline = outline = darkIdx;

    // A dedicated slot whose palette entry we rewrite every frame always wins.
    // This makes the caption colour independent of whatever the movie does.
    if (forcedInk >= 0) {
        g_fmvInkLocked = g_fmvInk = ink = forcedInk;
        return;
    }

    // Fallback for a movie whose live palette cannot be safely rewritten:
    // pick the genuinely brightest entry, not merely a warm-looking one.
    int bestInk = -1, bestLum = -1;
    for (int i = 0; i < 256; ++i) {
        const int r = pal[i*3] & 0x3f, gch = pal[i*3+1] & 0x3f, b = pal[i*3+2] & 0x3f;
        const int lum = r + gch + b;
        const int score = lum + ((r > gch && gch > b) ? 8 : 0);
        if (score > bestLum) { bestLum = score; bestInk = i; }
    }
    if (bestInk >= 0) {
        g_fmvInkLocked = g_fmvInk = ink = bestInk;
    } else if (g_fmvInk >= 0) {
        ink = g_fmvInk;
    } else {
        ink = 1;
    }
}

// Reserve a palette slot not used by the current frame and paint it a constant
// bright warm yellow. 255 is tried first (VQA normally leaves it unused); if
// the frame really uses it, scan for another free slot.
static int FmvReserveCaptionSlot(unsigned char* pal, const unsigned char* frame)
{
    for (int i = 255; i >= 1; --i) {
        bool used = false;
        for (int p = 0; p < 320 * 200; ++p) {
            if (frame[p] == (unsigned char)i) { used = true; break; }
        }
        if (used) continue;
        __try {
            pal[i*3+0] = 0x3f;
            pal[i*3+1] = 0x3f;
            pal[i*3+2] = 0x00;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        return i;
    }
    return -1;
}

static void FmvDrawSubtitle(unsigned char* buffer, const char* text)
{
    if (!buffer || !text || !*text) return;
    unsigned char pal[768];
    int ink = 1, outline = 0;
    unsigned char* src = FmvPaletteSource();
    int forced = -1;
    if (src) {
        memcpy(pal, src, 768);
        forced = FmvReserveCaptionSlot(src, buffer);
        if (forced >= 0) {
            pal[forced*3+0] = 0x3f;
            pal[forced*3+1] = 0x3f;
            pal[forced*3+2] = 0x00;
        }
        FmvPickInk(pal, ink, outline, forced);
    } else if (g_fmvInk >= 0) {
        ink = g_fmvInk; outline = g_fmvOutline;
    } else {
        return; // no trustworthy palette: skip rather than paint invisibly
    }

    const int oldFace = vc_i18n::FacePx();
    vc_i18n::SelectFont(12);
    vc_i18n::Surface s;
    s.pixels = buffer;
    s.width = 320; s.height = 200; s.pitch = 320;
    s.palette = nullptr;
    s.color = ink;   // >= 0: Draw() writes this palette index directly

    std::string wrapped = vc_i18n::WrapUtf8(text, 288);
    std::vector<std::string> lines;
    size_t begin = 0;
    for (;;) {
        const size_t e = wrapped.find('\n', begin);
        lines.push_back(wrapped.substr(begin, e == std::string::npos ? std::string::npos : e - begin));
        if (e == std::string::npos) break;
        begin = e + 1;
    }
    if (lines.size() > 3) lines.resize(3);

    const int cell = vc_i18n::LineHeight();
    const int bottomMargin = 28;  // lowered per user feedback; keep clear of the very bottom edge
    int y = 200 - bottomMargin - static_cast<int>(lines.size()) * cell;
    if (y < 4) y = 4;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].empty()) continue;
        const int w = static_cast<int>(vc_i18n::Measure(lines[i].c_str()));
        int x = (320 - w) / 2;
        if (x < 2) x = 2;
        // 3-point lower-right drop shadow leaves the top/left glyph edges
        // clean, so strokes stay sharp after the 2x interpolation.
        if (FmvOutlineEnabled()) {
            s.color = outline;
            vc_i18n::Draw(s, lines[i].c_str(), x + 1, y + 1);
            vc_i18n::Draw(s, lines[i].c_str(), x + 1, y);
            vc_i18n::Draw(s, lines[i].c_str(), x, y + 1);
        }
        s.color = ink;
        vc_i18n::Draw(s, lines[i].c_str(), x, y);
        y += cell;
    }
    vc_i18n::SetFacePx(oldFace);
}

static int Hooked_VQCallBack(unsigned char* buffer, int frame);

// VQA_Open(handle, name, config): remember handle->name and the live handle,
// then replace config->DrawerCallback (field 0) with our callback BEFORE the
// original copies it into the handle. This is compiler-agnostic and works
// even on builds where a static VQ_Call_Back signature cannot be located.
static int Hooked_VQAOpen(void* handle, const char* name, void* config)
{
    if (handle) g_fmvHandle = handle;
    if (config) {
        void** fields = reinterpret_cast<void**>(config);
        void* cb = fields[0];
        if (cb && cb != reinterpret_cast<void*>(Hooked_VQCallBack)) {
            g_origVQCallBackFromConfig = reinterpret_cast<VQCallBackFn>(cb);
            fields[0] = reinterpret_cast<void*>(Hooked_VQCallBack);
            static int logged = 0;
            if (logged++ < 4)
                Log("VQAOpen DrawerCallback hooked cb=%p -> %p", cb,
                    reinterpret_cast<void*>(Hooked_VQCallBack));
        }
    }
    if (!g_origVQAOpen) return 0;
    int rc = hook::CallOriginal(g_hookVQAOpen, g_origVQAOpen, handle, name, config);
    if (rc == 0 && handle && name && *name) {
        g_vqaHandleNames[handle] = name;
        if (g_fmvInkMovie != name) {
            g_fmvInkMovie = name;
            g_fmvInkLocked = -1;
            g_fmvOutlineLocked = -1;
        }
        if (vc_i18n::Active()) {
            bool ok = vc_i18n::LoadFmvMovie(name);
            if (ok)
                Log("FMV movie=[%s] subtitles loaded", name);
        }
    }
    return rc;
}

// VQA_Play(handle, mode): for movies launched from a pre-opened handle
// (choose-side intro) that never pass through the by-name path, set the
// subtitle movie slot from the recorded handle->name before decoding starts.
static int Hooked_VQAPlay(void* handle, int mode)
{
    if (vc_i18n::Active()) {
        std::unordered_map<void*, std::string>::iterator it = g_vqaHandleNames.find(handle);
        if (it != g_vqaHandleNames.end()) {
            if (g_fmvInkMovie != it->second) {
                g_fmvInkMovie = it->second;
                g_fmvInkLocked = -1;
                g_fmvOutlineLocked = -1;
            }
            vc_i18n::LoadFmvMovie(it->second.c_str());
        }
    }
    if (!g_origVQAPlay) return 0;
    int rc = hook::CallOriginal(g_hookVQAPlay, g_origVQAPlay, handle, mode);
    vc_i18n::ClearFmvMovie();
    return rc;
}

// Per-frame callback: draw the caption for the current frame into the VQA
// buffer, then call the original DrawerCallback so the video still renders.
static int Hooked_VQCallBack(unsigned char* buffer, int frame)
{
    if (buffer && vc_i18n::Active() && vc_i18n::FmvCurrentMovie()[0] != '\0') {
        static const char* test = getenv("VC_I18N_FMV_TEST");
        if (test && *test) {
            FmvDrawSubtitle(buffer, "过场字幕测试 中文 ABC 123");
        } else {
            const char* text = vc_i18n::FmvSubtitleAt(frame);
            if (text && *text) FmvDrawSubtitle(buffer, text);
        }
    }
    if (g_origVQCallBackFromConfig) {
        return g_origVQCallBackFromConfig(buffer, frame);
    }
    return 0;
}

// ---- install ------------------------------------------------------------
static void SetI18nDir()
{
    // Respect VC_I18N_DIR pre-set by the launcher for multi-language packs.
    char current[MAX_PATH] = { 0 };
    DWORD n = GetEnvironmentVariableA("VC_I18N_DIR", current, MAX_PATH);
    if (n > 0 && n < MAX_PATH && current[0]) {
        // Validate dir (fnt10.ckf present); fall back to DLL dir if invalid.
        char test[MAX_PATH];
        _snprintf_s(test, MAX_PATH, _TRUNCATE, "%s\\fnt10.ckf", current);
        if (GetFileAttributesA(test) != INVALID_FILE_ATTRIBUTES) {
            Log("i18n dir (from env)=[%s]", current);
            return;
        }
    }

    wchar_t dllPath[MAX_PATH];
    HMODULE hDll = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&SetI18nDir), &hDll);
    GetModuleFileNameW(hDll, dllPath, MAX_PATH);
    wchar_t* slash = wcsrchr(dllPath, L'\\');
    if (slash) *slash = 0;
    char dir[MAX_PATH];
    WideCharToMultiByte(CP_ACP, 0, dllPath, -1, dir, MAX_PATH, nullptr, nullptr);
    SetEnvironmentVariableA("VC_I18N_DIR", dir); // fallback: assets live next to this DLL
    Log("i18n dir (fallback)=[%s]", dir);
}

// The game raises many non-fatal debug exceptions (0x4001000a/0x40010006).
// Installing a vectored handler keeps the exception dispatch path stable; it
// merely observes and passes them on.
static LONG WINAPI ObserveException(PEXCEPTION_POINTERS ep)
{
    uint64_t addr = reinterpret_cast<uint64_t>(ep->ExceptionRecord->ExceptionAddress);
    uint64_t rip = ep->ContextRecord ? ep->ContextRecord->Rip : 0;
    if (ep->ExceptionRecord->ExceptionCode == 0xc0000005) {
        Log("AV addr=%llx rip=%llx BP=%p..%p SW=%p..%p",
            (unsigned long long)addr, (unsigned long long)rip,
            g_hookBufferPrint.target, g_hookBufferPrint.target ? g_hookBufferPrint.target + g_hookBufferPrint.patchSize : nullptr,
            g_hookStringWidth.target, g_hookStringWidth.target ? g_hookStringWidth.target + g_hookStringWidth.patchSize : nullptr);
    } else {
        Log("EXCEPTION code=0x%lx", ep->ExceptionRecord->ExceptionCode);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

extern "C" __declspec(dllexport) int VC_Inject_Init()
{
    if (g_installed) return 0;
    g_installed = true;
    g_capture = getenv("VC_I18N_CAPTURE") != nullptr;
    if (g_capture) {
        FILE* f = fopen("vc_capture.txt", "wb"); // truncate stale capture
        if (f) fclose(f);
        Log("capture mode ON");
    }

    HMODULE hExe = GetModuleHandleW(nullptr);
    uint64_t base = reinterpret_cast<uint64_t>(hExe);
    g_moduleBase = base;
    if (!ResolveSymbols(base, g_sym)) {
        // Unknown exe layout: do NOT patch anything. The game keeps running
        // as plain English instead of crashing on a bogus hook address.
        Log("ResolveSymbols FAILED - hooks disabled, game runs unmodified");
        return 1;
    }
    Log("profile=%s BP=%llx(+%d) SW=%llx(+%d) xlat=%llx fh=%llx",
        SymbolProfileName(g_sym.profile),
        (unsigned long long)g_sym.BufferPrint, g_sym.bpPatchSize,
        (unsigned long long)g_sym.StringPixelWidth, g_sym.swPatchSize,
        (unsigned long long)g_sym.ColorXlat,
        (unsigned long long)g_sym.FontHeight);

    // Initialise the CJK engine BEFORE hooks can fire.
    SetI18nDir();
    bool ok = vc_i18n::AutoInit();
    Log("base=%p BufferPrint=%llx active=%d", (void*)base,
        (unsigned long long)g_sym.BufferPrint, vc_i18n::Active());
    if (!ok) return 2;

    // Patch sizes are per-build instruction boundaries resolved above.
    // The "original" pointers are the real function addresses; calls go
    // through hook::CallOriginal (temporary unpatch) rather than a trampoline.
    if (!hook::Install(g_hookBufferPrint, reinterpret_cast<void*>(g_sym.BufferPrint),
                       reinterpret_cast<void*>(Hooked_BufferPrint), g_sym.bpPatchSize)) {
        Log("BufferPrint hook failed");
        return 3;
    }
    if (!hook::Install(g_hookStringWidth, reinterpret_cast<void*>(g_sym.StringPixelWidth),
                       reinterpret_cast<void*>(Hooked_StringWidth), g_sym.swPatchSize,
                       g_sym.swRipDispOffset)) {
        hook::Remove(g_hookBufferPrint);
        Log("StringWidth hook failed");
        return 4;
    }
    g_origBufferPrint = reinterpret_cast<BufferPrintFn>(g_sym.BufferPrint);
    g_origStringWidth = reinterpret_cast<StringPixelWidthFn>(g_sym.StringPixelWidth);

    // Briefing support: translate the whole message before the byte-wise
    // typewriter, and advance one CJK glyph per completed UTF-8 sequence.
    if (g_sym.CharPixelWidth && g_sym.cwPatchSize >= 14) {
        if (hook::Install(g_hookCharWidth, reinterpret_cast<void*>(g_sym.CharPixelWidth),
                          reinterpret_cast<void*>(Hooked_CharPixelWidth), g_sym.cwPatchSize)) {
            g_origCharWidth = reinterpret_cast<CharPixelWidthFn>(g_sym.CharPixelWidth);
            Log("CharPixelWidth hook installed at %llx", (unsigned long long)g_sym.CharPixelWidth);
        } else {
            Log("CharPixelWidth hook failed");
        }
    } else {
        Log("CharPixelWidth symbol unavailable for this build");
    }

    if (g_hookCharWidth.installed && g_sym.BGMessageBox && g_sym.bgPatchSize >= 14) {
        if (hook::Install(g_hookBGMessageBox, reinterpret_cast<void*>(g_sym.BGMessageBox),
                          reinterpret_cast<void*>(Hooked_BGMessageBox), g_sym.bgPatchSize)) {
            g_origBGMessageBox = reinterpret_cast<BGMessageBoxFn>(g_sym.BGMessageBox);
            Log("BGMessageBox hook installed at %llx", (unsigned long long)g_sym.BGMessageBox);
        } else {
            Log("BGMessageBox hook failed");
        }
    } else {
        Log("BGMessageBox support unavailable for this build");
    }

    // Optional third hook: swallow the game's deliberate fatal-error crash.
    if (g_sym.ProgEnd) {
        if (hook::Install(g_hookProgEnd, reinterpret_cast<void*>(g_sym.ProgEnd),
                          reinterpret_cast<void*>(Hooked_ProgEnd), 14)) {
            g_origProgEnd = reinterpret_cast<ProgEndFn>(g_sym.ProgEnd);
            Log("ProgEnd hook installed at %llx", (unsigned long long)g_sym.ProgEnd);
        } else {
            Log("ProgEnd hook failed");
        }
    } else {
        Log("ProgEnd symbol unavailable for this build");
    }

    if (g_sym.ForceCD) {
        if (hook::Install(g_hookForceCD, reinterpret_cast<void*>(g_sym.ForceCD),
                          reinterpret_cast<void*>(Hooked_ForceCD), 14)) {
            g_origForceCD = reinterpret_cast<ForceCDFn>(g_sym.ForceCD);
            Log("ForceCD hook installed at %llx", (unsigned long long)g_sym.ForceCD);
        } else {
            Log("ForceCD hook failed");
        }
    } else {
        Log("ForceCD symbol unavailable for this build");
    }

    // Cutscene subtitles (optional). VQA_Open is the essential hook: it swaps
    // the per-frame DrawerCallback at runtime, which is compiler-agnostic.
    // VQA_Play covers movies opened by handle (choose-side intro). A build
    // without these symbols simply runs without captions.
    if (g_sym.VQAOpen && g_sym.vqaOpenPatchSize >= 14) {
        if (hook::Install(g_hookVQAOpen, reinterpret_cast<void*>(g_sym.VQAOpen),
                          reinterpret_cast<void*>(Hooked_VQAOpen), g_sym.vqaOpenPatchSize)) {
            g_origVQAOpen = reinterpret_cast<VQAOpenFn>(g_sym.VQAOpen);
            Log("VQAOpen hook installed at %llx (+%d)",
                (unsigned long long)g_sym.VQAOpen, g_sym.vqaOpenPatchSize);
        } else {
            Log("VQAOpen hook failed");
        }
    } else {
        Log("VQAOpen symbol unavailable - cutscene subtitles disabled");
    }
    if (g_sym.VQAPlay && g_sym.vqaPlayPatchSize >= 14) {
        if (hook::Install(g_hookVQAPlay, reinterpret_cast<void*>(g_sym.VQAPlay),
                          reinterpret_cast<void*>(Hooked_VQAPlay), g_sym.vqaPlayPatchSize)) {
            g_origVQAPlay = reinterpret_cast<VQAPlayFn>(g_sym.VQAPlay);
            Log("VQAPlay hook installed at %llx (+%d)",
                (unsigned long long)g_sym.VQAPlay, g_sym.vqaPlayPatchSize);
        } else {
            Log("VQAPlay hook failed");
        }
    } else {
        Log("VQAPlay symbol unavailable - by-name movies still covered by VQAOpen");
    }
    Log("FMV subtitle table: %d movie(s) loaded", (int)vc_i18n::FmvMovieCount());

    Log("hooks installed (BufferPrint +%d / StringWidth +%d / CharWidth +%d / BriefMsg +%d)",
        g_sym.bpPatchSize, g_sym.swPatchSize, g_sym.cwPatchSize, g_sym.bgPatchSize);
    return 0;
}

extern "C" __declspec(dllexport) int VC_Inject_Shutdown()
{
    hook::Remove(g_hookVQAPlay);
    hook::Remove(g_hookVQAOpen);
    hook::Remove(g_hookForceCD);
    hook::Remove(g_hookProgEnd);
    hook::Remove(g_hookBGMessageBox);
    hook::Remove(g_hookCharWidth);
    hook::Remove(g_hookStringWidth);
    hook::Remove(g_hookBufferPrint);
    vc_i18n::Shutdown();
    g_installed = false;
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        AddVectoredExceptionHandler(1, ObserveException);
        DisableThreadLibraryCalls(hModule);
        // Main thread is still SUSPENDED here: patching is race-free.
        VC_Inject_Init();
    }
    return TRUE;
}
