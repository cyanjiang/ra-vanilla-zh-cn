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
typedef int  (*WWMessageBoxProcessFn)(void* self, const char* msg,
                                      const char* b1, const char* b2,
                                      const char* b3, bool preserve);
typedef void (*ProgEndFn)(const char* why, bool fatal);
typedef bool (*ForceCDFn)(int cd);
// Cutscene (VQA) hooks. VQA_Open(handle, name, config) carries a VQAConfig*
// whose field 0 is the per-frame DrawerCallback. VQA_Play(handle, mode) covers
// movies launched from a pre-opened handle (choose-side intro), which bypass
// the by-name path. VQ_Call_Back(buffer, frame) draws before 2x scale.
typedef int  (*VQAOpenFn)(void* handle, const char* name, void* config);
typedef int  (*VQAPlayFn)(void* handle, int mode);
typedef int  (*VQCallBackFn)(unsigned char* framebuffer, int frame);
typedef void (*ScorePrintCtorFn)(void* self, int textId, int x, int y,
                                 const void* palette, int bg);
typedef void (*ScorePrintUpdateFn)(void* self);
typedef const char* (*ExtractStringFn)(void* table, int index);

static GameSymbols g_sym;
static uint64_t    g_moduleBase = 0;
static hook::Hook  g_hookBufferPrint;
static hook::Hook  g_hookStringWidth;
static hook::Hook  g_hookCharWidth;
static hook::Hook  g_hookBGMessageBox;
static hook::Hook  g_hookWWMessageBox;
static hook::Hook  g_hookProgEnd;
static hook::Hook  g_hookForceCD;
static hook::Hook  g_hookVQAOpen;
static hook::Hook  g_hookVQAPlay;
static hook::Hook  g_hookScorePrintCtor;
static hook::Hook  g_hookScorePrintUpdate;
static hook::Hook  g_hookExtractString;
static BufferPrintFn g_origBufferPrint = nullptr;
static StringPixelWidthFn g_origStringWidth = nullptr;
static CharPixelWidthFn g_origCharWidth = nullptr;
static BGMessageBoxFn g_origBGMessageBox = nullptr;
static WWMessageBoxProcessFn g_origWWMessageBox = nullptr;
static ProgEndFn g_origProgEnd = nullptr;
static ForceCDFn g_origForceCD = nullptr;
static VQAOpenFn g_origVQAOpen = nullptr;
static VQAPlayFn g_origVQAPlay = nullptr;
static ScorePrintCtorFn g_origScorePrintCtor = nullptr;
static ScorePrintUpdateFn g_origScorePrintUpdate = nullptr;
static ExtractStringFn g_origExtractString = nullptr;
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

// ---- score-screen typewriter probe (VC_I18N_SCORE=1) -------------------
// The end-of-mission score screen prints labels one BYTE at a time through
// Buffer_Print (ScorePrintClass::Update), so the whole-string lookup used by
// every other screen never sees "LEADERSHIP:" as a unit. This probe records
// the raw per-character calls (surface / x / y / char / palette) so the exact
// reassembly rule can be derived offline. Diagnostic only: when the env var
// is absent nothing is written and behaviour is byte-for-byte unchanged.
static bool g_scoreProbe = false;

// ---- score-screen DIAGNOSTIC (marker file vc_score_diag.on) -------------
// Read-only runtime probe to settle how the vanilla English score glyphs get
// their vertical gradient. When enabled, score-screen ASCII glyphs bypass all
// translation / label replacement and are painted by the ORIGINAL blitter,
// while we snapshot (a) ColorXlat[0][0..15] and (b) the actual palette-index
// bytes the blitter writes into the surface. That is the missing runtime
// evidence: which ramp slots the English font consults and what lands on the
// surface. Enabling changes rendering ONLY on the score screen, and ONLY while
// the marker file exists; with the marker absent this code is completely dead.
static bool   g_scoreDiag = false;
static bool   g_scoreDiagActive = false;   // arms at the fixed "TIME:" label
static int    g_scoreDiagCount = 0;
static wchar_t g_scoreDiagPath[MAX_PATH] = L"vc_score_diag.txt";

// ---- score-screen label replacement ------------------------------------
// The vanilla score screen prints each label ONE BYTE at a time through
// Buffer_Print (ScorePrintClass::Update), so the whole-string lookup used by
// every other UI surface can never see "LEADERSHIP:" as a unit. The probe
// confirmed every label has a fixed baseline Y and a fixed first-glyph X,
// advances 12px per glyph, and is redrawn on every surface the game touches
// (highlight + body + outline). Labels and coordinates are invariant, so we
// match them directly and paint the translated label on the current surface,
// swallowing the original English strokes.
// Upstream redalert/score.cpp builds every score label with one of four
// hard-coded 16-byte font ramps and paints it with Set_Font_Palette(ramp) +
// Print().  font.cpp:610 writes ColorXlat[0][glyph_intensity] into the surface;
// the dark slots are the anti-aliased edges and the top slot (index 15) is the
// solid body colour.  The probe confirmed the runtime ramps byte-for-byte:
//   green = [70,71,7C,73,7D,75,7E,77,7F,79,7A,7B,7C,7D,7C,7F] -> top 0x7F
//   red   = [D0,D1,D7,D3,D9,D5,DA,D7,DB,D9,DA,DB,DC,DD,D6,DF] -> top 0xDF
//   blue  = [C0,C1,C1,C3,C2,C5,C3,C7,C4,C9,CA,CB,CC,CD,C0,CF] -> top 0xCF
// A CJK glyph is single-colour, so it must use that top slot to match the
// solid stroke of the Latin label it replaces.  No runtime pixel sampling is
// involved -- the values come straight from the upstream palette tables.
// Fixed 16-slot font ramps, byte-for-byte from upstream score.cpp:391-396.
// These are SAME-HUE dark->bright index sequences: Westwood picked the 16
// palette indices so reading them in order yields a smooth, pure faction
// gradient (the Latin SCOREFNT glyph stores a 4-bit intensity per pixel and
// font.cpp:610 writes ColorXlat[0][intensity] to the surface). Hard-coding them
// avoids the two failure modes of reading the live ColorXlat: the "just typed"
// pass installs an all-white ramp (0x0F x16) -> white text, and several passes
// install a variant with slots 0/1 zeroed -> hue splicing. We draw ONLY on the
// faction-colour pass (xlat[15] == ink) using this fixed ramp, so each glyph is
// painted once in one clean gradient with no pass mixing.
static const unsigned char kScoreGreenPal[16] =
    {0x70,0x71,0x7C,0x73,0x7D,0x75,0x7E,0x77,0x7F,0x79,0x7A,0x7B,0x7C,0x7D,0x7C,0x7F};
static const unsigned char kScoreRedPal[16] =
    {0xD0,0xD1,0xD7,0xD3,0xD9,0xD5,0xDA,0xD7,0xDB,0xD9,0xDA,0xDB,0xDC,0xDD,0xD6,0xDF};
static const unsigned char kScoreBluePal[16] =
    {0xC0,0xC1,0xC1,0xC3,0xC2,0xC5,0xC3,0xC7,0xC4,0xC9,0xCA,0xCB,0xCC,0xCD,0xC0,0xCF};

// Score labels are resolved by their UPSTREAM TEXT ID, not by row, first
// letter or colour. score.cpp builds every label with
//   new ScorePrintClass(TXT_XXX, x, y, palette)
// where TXT_XXX is a compile-time constant (conquer.h):
//   TXT_SOVIET=474, TXT_ALLIES=473, TXT_SCORE_ENDCRED=281, ...
// The player's house only swaps WHICH (id,x,y) triple is printed at a given
// row, so the text ID is the single stable semantic anchor. We hook the
// ScorePrintClass(int,...) constructor to capture (object -> text ID) and its
// Update() to know which object is currently printing. Coordinates come from
// the live object fields (already scaled by RESFACTOR), so screen resolution
// and build layout cannot invalidate them.
struct ScoreTextIdInfo {
    int  id;
    const char* key;
    const unsigned char* ramp;
};
static const ScoreTextIdInfo kScoreTextIds[] = {
    {271, "Time:",           kScoreGreenPal }, // TXT_SCORE_TIME
    {272, "LEADERSHIP:",     kScoreGreenPal }, // TXT_SCORE_LEAD
    {273, "ECONOMY:",        kScoreGreenPal }, // TXT_SCORE_EFFI
    {274, "TOTAL SCORE:",    kScoreGreenPal }, // TXT_SCORE_TOTA
    {275, "CASUALTIES:",     kScoreGreenPal }, // TXT_SCORE_CASU
    {277, "BUILDINGS LOST",  kScoreGreenPal }, // TXT_SCORE_BUIL
    {280, "TOP SCORES",      kScoreGreenPal }, // TXT_SCORE_TOP
    {281, "ENDING CREDITS:", kScoreGreenPal }, // TXT_SCORE_ENDCRED
    {473, "Allies",          kScoreBluePal  }, // TXT_ALLIES
    {474, "Soviet",          kScoreRedPal   }, // TXT_SOVIET
};
// text ID captured at construction, keyed by the ScorePrintClass object.
// This only fires for the rare non-inlined constructor; see g_stringPtrTextId.
static std::unordered_map<void*, int> g_scoreObjTextId;
// The int-ID constructor is INLINED in this build, so the reliable anchor is
// upstream Text_String(id) -> Extract_String(SystemStrings, id). We record the
// returned string pointer -> upstream ID and look it up via the object's own
// DataPtr (+0x20). No character/colour/coordinate guessing is involved.
static std::unordered_map<const char*, int> g_stringPtrTextId;
// Set by the Update() hook for the duration of one Update call: the object
// whose bytes are currently reaching Buffer_Print.
static void* g_currentScoreObj = nullptr;

// Save/load list rows are built at runtime by loaddlg.cpp::Fill_List:
//   sprintf(fdata->Descr, "(%s) ", Text_String(TXT_SOVIET=474 / TXT_ALLIES=473));
//   strcpy(fdata->Descr, Text_String(TXT_OLD_GAME=342))   // "(old)"
// then the saved scenario description is strncat()'d. The bracketed prefix is
// assembled from upstream text IDs, so it is never a whole-string table key.
// We capture the exact bytes Extract_String returns for those three IDs and
// translate only the leading prefix; the trailing description is left intact.
// No letter, colour, coordinate or screen-layout guessing is involved.
static std::string g_upTokenAllies;   // Text_String(TXT_ALLIES)  = "Allies"
static std::string g_upTokenSoviet;   // Text_String(TXT_SOVIET)  = "Soviet"
static std::string g_upTokenOld;      // Text_String(TXT_OLD_GAME)= "(old)"

// Reflection of GraphicViewPortClass (x64, common/graphicsviewport.h):
//   +0 intptr_t Offset; +8 Width; +12 Height; +16 XAdd; +20 XPos; +24 YPos; +28 Pitch
struct VPView {
    intptr_t Offset;
    int Width, Height, XAdd, XPos, YPos, Pitch;
};

static void ScoreProbe(void* thisptr, const char* s, int x, int y, int fg, int bg, uint64_t callerRVA)
{
    if (!g_scoreProbe || !s || !*s || s[1] != '\0') return;
    static int count = 0;
    if (count++ > 6000) return;
    const unsigned char c = static_cast<unsigned char>(s[0]);
    // Only ASCII graphics; UTF-8 multi-byte glyphs are handled elsewhere.
    if (c < 0x20 || c > 0x7e) return;
    const char* surf = "?";
    if (g_sym.VisiblePage && reinterpret_cast<uint64_t>(thisptr) == g_sym.VisiblePage) surf = "SEEN";
    else if (g_sym.HiddenPage && reinterpret_cast<uint64_t>(thisptr) == g_sym.HiddenPage) surf = "HID";
    const unsigned char* xlat = reinterpret_cast<const unsigned char*>(g_sym.ColorXlat);
    FILE* f = fopen("vc_score_probe.txt", "a");
    if (!f) return;
    fprintf(f, "%s x=%d y=%d fg=%d bg=%d ch=0x%02x(%c) pal=[%d,%d,%d,%d] call=0x%llx",
            surf, x, y, fg, bg, c, (c >= 0x20 && c <= 0x7e) ? (char)c : '?',
            xlat ? xlat[0] : -1, xlat ? xlat[1] : -1,
            xlat ? xlat[4] : -1, xlat ? xlat[15] : -1,
            (unsigned long long)callerRVA);
    fputc('\n', f);
    fclose(f);
}

// Capture one raw-English score glyph: snapshot the live ramp, let the
// original blitter paint it, then read back the palette-index bytes actually
// written to the surface. Returns true when it CONSUMED the glyph (caller must
// return immediately and must NOT run the Chinese replacement).
static bool ScoreDiagGlyph(void* thisptr, const char* s, int x, int y,
                           int fg, int bg, uint64_t callerRVA)
{
    if (!g_scoreDiag || !s || s[0] == '\0' || s[1] != '\0') return false;
    const unsigned char c = static_cast<unsigned char>(s[0]);
    if (c < 0x20 || c > 0x7e) return false;

    // Arm only when the score screen actually starts: the "TIME:" label is
    // the first fixed label, drawn at x=408 y=18 with three outline rows.
    if (!g_scoreDiagActive) {
        if (c == 'T' && x >= 406 && x <= 410 && y >= 17 && y <= 19)
            g_scoreDiagActive = true;
        else
            return false;
    }
    if (g_scoreDiagCount++ > 12000) return false;

    const VPView* vp = static_cast<const VPView*>(thisptr);
    const int pitch = vp->XAdd + vp->Width + vp->Pitch;
    const bool canRead = vp && pitch > 0 && vp->Width > x && vp->Height > y + 9;
    unsigned char* surf = canRead
        ? reinterpret_cast<unsigned char*>(vp->Offset) + y * pitch + x
        : nullptr;

    const unsigned char* xlat = reinterpret_cast<const unsigned char*>(g_sym.ColorXlat);
    unsigned char xlatBefore[16] = { 0 }, xlatAfter[16] = { 0 };
    if (xlat) {
        for (int i = 0; i < 16; ++i) xlatBefore[i] = xlat[i];
    }

    // 12 rows starting one above the baseline; 12 columns of glyph advance.
    const int ROWS = 12, COLS = 12;
    unsigned char before[ROWS * COLS], after[ROWS * COLS];
    if (surf) memcpy(before, surf, sizeof(before));
    else       memset(before, 0xEE, sizeof(before));

    // *** Let the ORIGINAL Westwood blitter draw the raw English glyph ***
    int rc = hook::CallOriginal(g_hookBufferPrint, g_origBufferPrint,
                                thisptr, s, x, y, fg, bg);

    if (surf) memcpy(after, surf, sizeof(after));
    else      memcpy(after, before, sizeof(after));
    if (xlat) {
        for (int i = 0; i < 16; ++i) xlatAfter[i] = xlat[i];
    }

    const char* surfName = "?";
    uint64_t self = reinterpret_cast<uint64_t>(thisptr);
    if (g_sym.VisiblePage && self == g_sym.VisiblePage) surfName = "SEEN";
    else if (g_sym.HiddenPage && self == g_sym.HiddenPage) surfName = "HID";

    FILE* f = _wfopen(g_scoreDiagPath, L"a");
    if (f) {
        fprintf(f, "n=%d surf=%s call=0x%llx x=%d y=%d ch=0x%02x(%c) fg=%d bg=%d rc=%d\n",
                g_scoreDiagCount, surfName, (unsigned long long)callerRVA,
                x, y, c, static_cast<char>(c), fg, bg, rc);
        fprintf(f, "  xlatB=[");
        for (int i = 0; i < 16; ++i) fprintf(f, "%s%02x", i ? "," : "", xlatBefore[i]);
        fprintf(f, "] xlatA=[");
        for (int i = 0; i < 16; ++i) fprintf(f, "%s%02x", i ? "," : "", xlatAfter[i]);
        fprintf(f, "]\n");
        // Only emit rows whose bytes changed, with column index, so the exact
        // palette indices the English glyph paints are unambiguous.
        fprintf(f, "  written:");
        bool any = false;
        for (int r = 0; r < ROWS; ++r) {
            bool rowShown = false;
            for (int cc = 0; cc < COLS; ++cc) {
                int o = r * COLS + cc;
                if (after[o] != before[o]) {
                    if (!rowShown) { fprintf(f, " y%+d{", r - 1); rowShown = true; any = true; }
                    fprintf(f, "%s%d=%02x", cc ? "," : "", cc, after[o]);
                }
            }
            if (rowShown) fprintf(f, "}");
        }
        if (!any) fprintf(f, " (none)");
        fprintf(f, "\n");
        fclose(f);
    }
    return true;   // consumed: the raw glyph was drawn + logged
}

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

// ---- crash stack dump ---------------------------------------------------
// On an access violation, unwind the stack and record each frame as a game
// RVA plus a raw stack scan. Written independently of VC_I18N_PROBE so a
// single crash reproduction gives the full call chain.
static PVOID g_crashVeh = nullptr;
static volatile LONG g_crashOnce = 0;

typedef PRUNTIME_FUNCTION (NTAPI *LookupFn)(ULONG64, PULONG64, PVOID*);
typedef PVOID (NTAPI *UnwindFn)(ULONG, ULONG64, ULONG64, PRUNTIME_FUNCTION,
                                PCONTEXT, PVOID*, PULONG64, PKNONVOLATILE_CONTEXT_POINTERS);

static wchar_t g_crashLogPath[MAX_PATH] = L"vc_crash.log";

static LONG CALLBACK CrashVeh(PEXCEPTION_POINTERS ep)
{
    // Only a genuine access violation may consume the one-shot guard. The
    // game constantly raises non-fatal exceptions (OutputDebugString
    // 0x4001000a/0x40010006); consuming the guard on those silently starved
    // the real crash of its dump -- the reason no vc_crash.log ever appeared.
    if (ep->ExceptionRecord->ExceptionCode != STATUS_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (_InterlockedCompareExchange(&g_crashOnce, 1, 0) != 0)
        return EXCEPTION_CONTINUE_SEARCH;
    __try {
        {
            FILE* f = _wfopen(g_crashLogPath, L"a");
            if (f) {
                CONTEXT* c = ep->ContextRecord;
                const uint64_t base = g_moduleBase;
                const uint64_t rip = (uint64_t)c->Rip;
                fprintf(f, "=== AV rip=0x%llx gameRVA=0x%llx fault=0x%llx ===\n",
                        (unsigned long long)rip, (unsigned long long)(rip - base),
                        (unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
                HMODULE nt = GetModuleHandleW(L"ntdll.dll");
                LookupFn lookup = nt ? (LookupFn)GetProcAddress(nt, "RtlLookupFunctionEntry") : nullptr;
                UnwindFn unwind = nt ? (UnwindFn)GetProcAddress(nt, "RtlVirtualUnwind") : nullptr;
                if (lookup && unwind) {
                    CONTEXT ctx = *c;
                    for (int i = 0; i < 40; ++i) {
                        const uint64_t pc = (uint64_t)ctx.Rip;
                        if (pc >= base && pc < base + 0x400000)
                            fprintf(f, "  #%02d gameRVA=0x%llx\n", i,
                                    (unsigned long long)(pc - base));
                        else
                            fprintf(f, "  #%02d VA=0x%llx\n", i, (unsigned long long)pc);
                        ULONG64 imgBase = 0; PVOID extra = nullptr;
                        PRUNTIME_FUNCTION fe = lookup(pc, &imgBase, &extra);
                        if (!fe) break;
                        PVOID handlerData = nullptr; ULONG64 estFrame = 0;
                        KNONVOLATILE_CONTEXT_POINTERS cp = {};
                        unwind(0, imgBase, pc, fe, &ctx, &handlerData, &estFrame, &cp);
                        if (!ctx.Rip) break;
                    }
                }
                uint64_t* sp = (uint64_t*)(uint64_t)c->Rsp;
                fprintf(f, "--- raw stack (game RVAs) ---\n");
                for (int i = 0; i < 160; ++i) {
                    uint64_t v = sp[i];
                    if (v >= base && v < base + 0x400000)
                        fprintf(f, "  sp+%03d gameRVA=0x%llx\n", i * 8,
                                (unsigned long long)(v - base));
                }
                fclose(f);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return EXCEPTION_CONTINUE_SEARCH;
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

// Mission-end banner ("Mission Accomplished" / "Mission Failed") is printed
// with TPF_VCR: the genuine Latin text is the 16-pixel VCR gradient font.
// The generic SelectFont() shrinks any legacy height >= 15 by 3 (a rule meant
// for hires menu fonts with real ascender/descender space), so a VCR banner
// got drawn with the 12-pixel CJK face and looked far smaller than the English
// original. Detect the two translated banner strings and draw them at the true
// 16-pixel face instead. Kept byte-exact like IsTopTabLabel so no other UI text
// can accidentally match.
static bool IsMissionBanner(const char* text)
{
    static const char kAccomplished[] = "\xe4\xbb\xbb\xe5\x8a\xa1\xe5\xae\x8c\xe6\x88\x90";
    static const char kFailed[]       = "\xe4\xbb\xbb\xe5\x8a\xa1\xe5\xa4\xb1\xe8\xb4\xa5";
    if (!text) return false;
    return std::strcmp(text, kAccomplished) == 0 || std::strcmp(text, kFailed) == 0;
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
// forceInk >= 0 overrides colour selection with one flat palette index.
// gradient = true instead reproduces the score screen's Latin gradient font:
// the engine maps each stroke pixel's row to the installed ColorXlat ramp, so
// the Chinese label gets the same dark-to-bright, faction-coloured gradient
// as the English text it replaces (green/red/blue per _greenpal/_redpal/_bluepal).
static int DrawCjkString(void* thisptr, const char* text, int x, int y, int fg, int bg,
                         int forceInk = -1, bool gradient = false,
                         const unsigned char* gradientRamp = 0)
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
    surface.gradient = gradient;
    surface.gradientRamp = gradientRamp;

    // A CJK glyph is 1-bit, so it can only be inked with ONE palette index.
    // The Latin blitter paints each glyph through the ColorXlat ramp. Slots
    // 0..3 are background/foreground markers and shadow colours; the actual
    // stroke body is in slots 4..15. PickInk() ignores the shadow slots and
    // selects the body colour from that range. Only the briefing typewriter
    // (TBLACK/TBLACK) keeps the explicit WHITE override.
    int ink = vc_i18n::Ink();
    if (forceInk >= 0)
        surface.color = forceInk;
    else if (ink >= 0)
        surface.color = ink;
    else
        surface.color = PickInk(fg, bg, g_sym.ColorXlat);
    // A caller-supplied ink (score-screen label) is authoritative: none of
    // the scene-specific overrides below may second-guess the ramp top slot
    // taken from upstream score.cpp.
    if (forceInk >= 0) {
        surface.color = forceInk;
    } else {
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
    }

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
    // TPF_VCR mission banners use the 16-pixel VCR gradient font in the
    // original. SelectFont(16) would apply the hires "-3" rule and pick the
    // 12-pixel face, making the Chinese banner far smaller than the English.
    // The user wants the banner roughly DOUBLE the original size, so pin the
    // 32-pixel CJK face (fnt32.ckf) instead; restore it after drawing.
    const bool banner = IsMissionBanner(text);
    const int savedFace = vc_i18n::FacePx();
    if (banner) vc_i18n::SetFacePx(32);
    if (vc_i18n::FacePx() > 0) vc_i18n::SelectFace(vc_i18n::FacePx());
    else vc_i18n::SelectFont(legacy_height);
    // Mission banners get the VCR-style solid beam + black outline + symmetric
    // red gradient (vc_i18n.cpp). No other text path sets this flag.
    surface.banner = banner;
    vc_i18n::Draw(surface, text, 0, 0);
    if (banner) vc_i18n::SetFacePx(savedFace);
    else if (top_tab) vc_i18n::SetFacePx(0);
    return 0;
}

// ---- ScorePrintClass semantic hooks ------------------------------------
// score.cpp builds each score label with
//   new ScorePrintClass(TXT_ID, x, y, palette[, bg])
// Capturing TXT_ID at construction gives a stable semantic identity that
// survives house swaps (which change the row/faction, not the ID). Update()
// sets the "current object" so Buffer_Print strokes can be attributed to it.
static void Hooked_ScorePrintCtor(void* self, int textId, int x, int y,
                                  const void* palette, int bg)
{
    // The int-ID overload is the only one we track. DataPtr (obj+0x20) holds
    // Text_String(textId); recording the ID here is the authoritative signal.
    g_scoreObjTextId[self] = textId;
    if (g_origScorePrintCtor)
        hook::CallOriginal(g_hookScorePrintCtor, g_origScorePrintCtor,
                           self, textId, x, y, palette, bg);
}

static void Hooked_ScorePrintUpdate(void* self)
{
    void* prev = g_currentScoreObj;
    g_currentScoreObj = self;
    if (g_origScorePrintUpdate)
        hook::CallOriginal(g_hookScorePrintUpdate, g_origScorePrintUpdate, self);
    g_currentScoreObj = prev;
}

static bool IsTrackedScoreTextId(int id)
{
    for (const ScoreTextIdInfo& s : kScoreTextIds)
        if (s.id == id) return true;
    return false;
}

// inline.h::Text_String(id) calls Extract_String(SystemStrings, id). The int-ID
// ScorePrintClass constructor is inlined at every call site in this build, so
// this hook is where the upstream text ID is actually observable. Recording the
// returned pointer (not the string bytes) keeps the later lookup purely
// semantic: DataPtr in the live object is the exact pointer returned here.
static const char* Hooked_ExtractString(void* table, int index)
{
    const char* result = hook::CallOriginal(g_hookExtractString, g_origExtractString,
                                            table, index);
    if (result && IsTrackedScoreTextId(index))
        g_stringPtrTextId[result] = index;
    // Capture the upstream (possibly dipthong-compressed) bytes for the
    // save/load row prefixes keyed by their text IDs. loaddlg.cpp::Fill_List
    // sprintf()s these exact bytes into the row, so a byte-prefix match in
    // Buffer_Print is exact and never a guess from letters or colours.
    if (result) {
        if (index == 473)      g_upTokenAllies = result;
        else if (index == 474) g_upTokenSoviet = result;
        else if (index == 342) g_upTokenOld = result;
    }
    return result;
}

// Replace one byte belonging to a fixed score-screen label with the whole
// translated line, and return true when the call was consumed.
//
// Colour comes from a FIXED 16-slot ramp selected by the upstream text ID.
// font.cpp:610 writes ColorXlat[0][glyph_intensity], so each Latin stroke is a
// dark-to-bright vertical gradient in the faction colour. The CJK engine maps
// every stroke pixel's row onto the FIXED 16-slot ramp declared above (a copy
// of the upstream table), so the hue is identical to the English digits but is
// immune to the other passes. ScorePrintClass::Update prints each glyph through
// several ColorXlat states: white highlight, shadow, faction, faction-variant.
// We repaint the SAME fixed-ramp CJK line on every one of those passes, which
// keeps the label visible and gives one clean gradient instead of a per-pass
// colour splice.
static bool TryScoreLabel(void* thisptr, const char* string, int x, int y, int fg, int bg)
{
    if (!vc_i18n::Active() || !string || string[0] == '\0' || string[1] != '\0')
        return false;
    const unsigned char c = static_cast<unsigned char>(string[0]);
    if (c < 0x20 || c > 0x7e) return false;

    // Only a ScorePrintClass mid-Update prints score labels. Every other
    // Buffer_Print (briefing, UI, etc.) has no current object and passes through.
    void* obj = g_currentScoreObj;
    if (!obj) return false;

    // Live object fields (score.h + verified ctor/update disassembly):
    //   +0x08 XPos (already * RESFACTOR), +0x0c YPos,
    //   +0x20 DataPtr -> Text_String(textId) (the full English label).
    const char* objBytes = static_cast<const char*>(obj);
    const int baseX = *reinterpret_cast<const int*>(objBytes + 0x08);
    const int baseY = *reinterpret_cast<const int*>(objBytes + 0x0c);
    const char* const* dataPtr = reinterpret_cast<const char* const*>(objBytes + 0x20);
    const char* full = *dataPtr;
    if (!full) return false;

    // Primary anchor: the pointer returned by upstream Extract_String(id).
    // The out-of-line constructor hook is kept only as a harmless secondary
    // path; in this build the constructor is inlined and never calls it.
    int textId = -1;
    auto ctorIt = g_scoreObjTextId.find(obj);
    if (ctorIt != g_scoreObjTextId.end()) {
        textId = ctorIt->second;
    } else {
        auto ptrIt = g_stringPtrTextId.find(full);
        if (ptrIt == g_stringPtrTextId.end()) return false;
        textId = ptrIt->second;
    }

    const ScoreTextIdInfo* info = nullptr;
    for (const ScoreTextIdInfo& s : kScoreTextIds) {
        if (s.id == textId) { info = &s; break; }
    }
    if (!info) return false;           // text ID we intentionally do not touch

    // Upstream score.cpp::Update() issues every Print() for THIS object while
    // g_currentScoreObj is set: the previous glyph DataPtr[Stage-1] and the
    // current glyph DataPtr[Stage], at pos = XPos + Stage*(6*RESFACTOR).
    // Those are the only Buffer_Print calls in the window, so the object
    // pointer alone is an exact semantic anchor. No letter, colour, glyph
    // advance (12 px = 6*RESFACTOR) or fixed coordinate is consulted, hence
    // the match is independent of resolution and of which faction owns the row.
    // The whole line is repainted at the object's live origin on every stroke
    // pass and each original English byte is swallowed.
    (void)y; (void)x;

    const char* zh = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, info->key);
    if (!zh || !*zh) return false;     // no translation: let the byte through

    // Fixed same-hue ramp on every pass keeps the glyph independent of the
    // transient ColorXlat (white highlight / shadow / variant). The ramp is
    // chosen by the TEXT ID (faction), never by the rendered colour.
    DrawCjkString(thisptr, zh, baseX, baseY, fg, bg, -1, true, info->ramp);
    return true;                       // swallow the original English stroke
}

// Translate one save/load list row built at runtime by loaddlg.cpp::Fill_List:
//   "(Allies) " + description / "(Soviet) " + description / "(old)" + description
// The bracketed token is sprintf()'d from Text_String(TXT_ALLIES/SOVIET/OLD_GAME),
// captured verbatim (dipthong bytes intact) by Hooked_ExtractString, so the
// prefix match is byte-exact against what the game itself assembled -- no
// letter, colour, coordinate or screen-layout guessing. The trailing saved
// description is kept; only the upstream-ID token is replaced by its table
// translation. Returns true when the row was consumed.
static bool TrySaveEntry(void* thisptr, const char* string, int x, int y, int fg, int bg)
{
    if (!vc_i18n::Active() || !string || !*string || string[0] != '(') return false;

    struct RowPrefix { const std::string* up; int id; bool parens; };
    static const RowPrefix rows[] = {
        { &g_upTokenAllies, 473, true  },  // "(" + "Allies" + ") "
        { &g_upTokenSoviet, 474, true  },  // "(" + "Soviet" + ") "
        { &g_upTokenOld,    342, false },  // TXT_OLD_GAME already == "(old)"
    };
    for (const RowPrefix& r : rows) {
        if (r.up->empty()) continue;
        std::string prefix;
        if (r.parens) { prefix = "("; prefix += *r.up; prefix += ") "; }
        else          { prefix = *r.up; }
        if (strncmp(string, prefix.c_str(), prefix.size()) != 0) continue;

        // Translate strictly by upstream text ID (NS_RA), never by the letters
        // on screen. The ID→译文 rows exist in strings.tsv for all three.
        const char* zh = vc_i18n::Translate(r.id, nullptr);
        if (!zh || !*zh) return false;     // no translation: pass original through

        // Upstream loaddlg builds the row as "(" + Text_String(id) + ") " +
        // descr, i.e. the parentheses come from the C format string, NOT from
        // Text_String. Translate(473/474) is "盟军"/"苏联" without brackets
        // (the score screen needs the bare label), so restore the bracket pair
        // here. Translate(342) is "（旧）" which already carries its own.
        std::string line;
        if (r.parens) {
            line = "("; line += zh; line += ") ";
        } else {
            line = zh;
        }
        // The remaining saved description is a raw game string that may carry
        // dipthong bytes (>=0x80). Expand it before concatenating so the line
        // handed to the CJK blitter is valid UTF-8.
        const char* rest = string + prefix.size();
        if (*rest) line += vc_i18n::ExpandDipthong(rest);

        DrawCjkString(thisptr, line.c_str(), x, y, fg, bg);
        return true;
    }
    return false;
}

// ---- hooked Buffer_Print ------------------------------------------------
static int Hooked_BufferPrint(void* thisptr, const char* string, int x, int y, int fg, int bg)
{
    if (!string || !g_origBufferPrint) return 0;

    // Diagnostic mode: draw the raw English glyph with the untouched blitter
    // and log the live ramp + the palette indices it writes to the surface.
    // This runs first so no translation / replacement can contaminate the data.
    if (g_scoreDiag) {
        uint64_t dr = reinterpret_cast<uint64_t>(_ReturnAddress());
        if (ScoreDiagGlyph(thisptr, string, x, y, fg, bg,
                           g_moduleBase ? dr - g_moduleBase : 0))
            return 0;
    }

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
    if (g_scoreProbe) {
        uint64_t ret = reinterpret_cast<uint64_t>(_ReturnAddress());
        ScoreProbe(thisptr, string, x, y, fg, bg,
                   g_moduleBase ? ret - g_moduleBase : 0);
    }
    // Score-screen labels are printed one ASCII byte at a time; the normal
    // whole-string lookup below cannot translate them. Reassemble against the
    // fixed coordinate table and paint the translated line instead.
    if (TryScoreLabel(thisptr, string, x, y, fg, bg))
        return 0;
    if (!vc_i18n::Active())
        return hook::CallOriginal(g_hookBufferPrint, g_origBufferPrint,
                                  thisptr, string, x, y, fg, bg);

    // Save/load rows are runtime sprintf concatenations; the plain whole-string
    // lookup below cannot match them. Handle the known upstream-ID prefixes first.
    if (TrySaveEntry(thisptr, string, x, y, fg, bg))
        return 0;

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
    // Keep banner width measurement on the same 32px face used for drawing,
    // otherwise String_Pixel_Width() centres a small box under 32px glyphs.
    const bool banner = IsMissionBanner(translated);
    const int savedFace = vc_i18n::FacePx();
    if (banner) vc_i18n::SetFacePx(32);
    if (vc_i18n::FacePx() > 0) vc_i18n::SelectFace(vc_i18n::FacePx());
    else vc_i18n::SelectFont(legacy_height);
    unsigned width = vc_i18n::Measure(translated);
    if (banner) {
        // Banner strokes now use the natural glyph advance (no dilation
        // padding), so Measure() already matches what Draw() paints.
        vc_i18n::SetFacePx(savedFace);
    } else if (top_tab) {
        vc_i18n::SetFacePx(0);
    }
    return width;
}

// ---- hooked Char_Pixel_Width ---------------------------------------------
// The briefing typewriter advances xprint by this function after each byte.
// Returning the CJK advance on the LAST byte of a UTF-8 sequence keeps the
// Chinese text from being overprinted on the same column.
static int Hooked_CharPixelWidth(char ch)
{
    if (!g_origCharWidth) return 0;
    // Format_Window_String() measures text with Char_Pixel_Width(), not
    // String_Pixel_Width(). Once WWMessageBox::Process hands Chinese text to
    // the upstream layout code, this is the only place that can give it the
    // real CJK advance; otherwise every UTF-8 byte is charged as one Latin
    // glyph and the dialog stays (or grows) far too wide.
    if (vc_i18n::Active()) {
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

// ---- hooked WWMessageBox::Process(char const*, ...) ----------------------
// The int-ID overload (scenario.cpp: WWMessageBox().Process(TXT_TO_REPLAY,
// TXT_YES, TXT_NO)) resolves the English strings and jumps here. Translating
// at draw time is too late: Format_Window_String() has already sized the box
// from the English text, so the Chinese dialog keeps the wide English box and
// its buttons end up at opposite corners. Mirror the upstream i18n build:
// translate before the layout code measures the string.
static int Hooked_WWMessageBoxProcess(void* self, const char* msg,
                                      const char* b1, const char* b2,
                                      const char* b3, bool preserve)
{
    if (!g_origWWMessageBox) return 0;

    static thread_local std::string tmsg;
    static thread_local std::string tb1;
    static thread_local std::string tb2;
    static thread_local std::string tb3;

    auto translated = [](const char* s) -> const char* {
        if (!s || !vc_i18n::Active()) return s;
        const char* t = vc_i18n::TranslateNs(vc_i18n::NS_NONE, -1, s);
        return (t && *t) ? t : s;
    };

    const char* useMsg  = translated(msg);
    const char* useB1   = translated(b1);
    const char* useB2   = translated(b2);
    const char* useB3   = translated(b3);

    // Own the bytes for the whole call: TranslateNs returns a pointer into a
    // shared lookup buffer which a nested call could overwrite.
    tmsg = useMsg ? useMsg : "";
    tb1  = useB1  ? useB1  : "";
    tb2  = useB2  ? useB2  : "";
    tb3  = useB3  ? useB3  : "";
    const char* pMsg = msg ? tmsg.c_str() : nullptr;
    const char* pB1  = b1  ? tb1.c_str()  : nullptr;
    const char* pB2  = b2  ? tb2.c_str()  : nullptr;
    const char* pB3  = b3  ? tb3.c_str()  : nullptr;

    Log("msgbox msg=[%s] -> [%s] buttons=[%s|%s|%s] -> [%s|%s|%s]",
        msg ? msg : "(null)", pMsg ? pMsg : "(null)",
        b1 ? b1 : "(null)", b2 ? b2 : "(null)", b3 ? b3 : "(null)",
        pB1 ? pB1 : "(null)", pB2 ? pB2 : "(null)", pB3 ? pB3 : "(null)");

    return hook::CallOriginal(g_hookWWMessageBox, g_origWWMessageBox,
                              self, pMsg, pB1, pB2, pB3, preserve);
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
// Content-based palette search can lock onto a different 768-byte candidate
// from frame to frame as the decoder reuses its buffer. Cache the pointer for
// the whole movie so every frame rewrites the SAME live palette the hardware
// actually consumes. Reset on movie open.
static unsigned char* g_fmvPalCached = nullptr;
static void*          g_fmvPalCachedHandle = nullptr;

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
    void* h = g_fmvHandle;
    if (g_fmvPalCached && g_fmvPalCachedHandle == h) {
        // Keep the cached pointer as long as its page is still committed.
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery(g_fmvPalCached, &mbi, sizeof(mbi)) == sizeof(mbi) &&
            mbi.State == MEM_COMMIT) {
            return g_fmvPalCached;
        }
    }
    unsigned char* found = const_cast<unsigned char*>(FindPaletteFromHandle());
    g_fmvPalCached = found;
    g_fmvPalCachedHandle = h;
    return found;
}

// Pick a bright warm caption index and a dark index for the outline from the
// movie's current palette.
//
// The VQA palette drifts slightly from frame to frame. Re-picking the darkest
// entry every frame made the outline alternate between neighbouring dark
// indexes, which reads as the whole caption flickering. The outline index is
// now LOCKED per movie: keep it while it is still clearly dark, and only
// re-pick once it has brightened well above the current darkest entry.
static void FmvPickInk(unsigned char* pal, int& ink, int& outline, int forcedInk)
{
    int darkIdx = 0, darkLum = 0x7fffffff;
    for (int i = 0; i < 256; ++i) {
        const int lum = (pal[i*3] & 0x3f) + (pal[i*3+1] & 0x3f) + (pal[i*3+2] & 0x3f);
        if (lum < darkLum) { darkLum = lum; darkIdx = i; }
    }
    // Locked once at the first frame of a movie and never re-picked. The old
    // "re-pick when clearly brighter" rule still jumped between two dark
    // indexes of different hue whenever the palette drifted past the margin.
    if (g_fmvOutlineLocked >= 0 && g_fmvOutlineLocked < 256) {
        darkIdx = g_fmvOutlineLocked;
    }
    g_fmvOutline = outline = g_fmvOutlineLocked = darkIdx;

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
// bright warm yellow. The slot is LOCKED for the whole movie: re-scanning every
// frame made the ink index jump between 255/254/... as the picture changed.
// We keep the locked slot as long as the picture leaves it free, and only move
// when the frame genuinely starts using it.
static int FmvReserveCaptionSlot(unsigned char* pal, const unsigned char* frame)
{
    // Once chosen, the slot is kept for the ENTIRE movie. The previous rule
    // re-scanned the picture every frame and moved to another slot whenever
    // even one pixel happened to use the locked one; that index jump is itself
    // a visible flicker. Repainting the same slot bright yellow every frame is
    // enough to keep the caption independent of the movie's palette drift.
    if (g_fmvInkLocked >= 1 && g_fmvInkLocked <= 255) {
        const int s = g_fmvInkLocked;
        __try {
            pal[s*3+0] = 0x3f;
            pal[s*3+1] = 0x3f;
            pal[s*3+2] = 0x00;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
        return s;
    }
    // First frame of this movie: take the highest slot the picture does not
    // use at all. If every slot is occupied, still fix on 255 instead of
    // drifting between indexes from frame to frame.
    int chosen = -1;
    for (int i = 255; i >= 1; --i) {
        bool used = false;
        for (int p = 0; p < 320 * 200; ++p) {
            if (frame[p] == (unsigned char)i) { used = true; break; }
        }
        if (!used) { chosen = i; break; }
    }
    if (chosen < 0) chosen = 255;
    __try {
        pal[chosen*3+0] = 0x3f;
        pal[chosen*3+1] = 0x3f;
        pal[chosen*3+2] = 0x00;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    g_fmvInkLocked = chosen;
    return chosen;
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
            g_fmvPalCached = nullptr;
            g_fmvPalCachedHandle = nullptr;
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
                g_fmvPalCached = nullptr;
                g_fmvPalCachedHandle = nullptr;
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
    // Optional score-screen probe: only writes when explicitly requested via
    // VC_I18N_SCORE, never changes rendering, self-limits to 6000 lines.
    g_scoreProbe = getenv("VC_I18N_SCORE") != nullptr;
    if (g_scoreProbe) {
        FILE* f = fopen("vc_score_probe.txt", "wb"); // truncate stale probe
        if (f) fclose(f);
        Log("score probe mode ON");
    }
    if (g_capture) {
        FILE* f = fopen("vc_capture.txt", "wb"); // truncate stale capture
        if (f) fclose(f);
        Log("capture mode ON");
    }

    HMODULE hExe = GetModuleHandleW(nullptr);
    uint64_t base = reinterpret_cast<uint64_t>(hExe);
    g_moduleBase = base;
    // Resolve an absolute log path next to the game exe BEFORE any hook can
    // fault; a relative fopen would land in whatever CWD the process has.
    {
        wchar_t exePath[MAX_PATH] = { 0 };
        GetModuleFileNameW(hExe, exePath, MAX_PATH);
        wchar_t* slash = wcsrchr(exePath, L'\\');
        if (slash) {
            *slash = 0;
            swprintf_s(g_crashLogPath, MAX_PATH, L"%s\\vc_crash.log", exePath);
            // Score-gradient diagnostic: enabled by a marker file next to the
            // exe. Presence-only, so the user just drops/removes the file.
            wchar_t marker[MAX_PATH], diagLog[MAX_PATH];
            swprintf_s(marker, MAX_PATH, L"%s\\vc_score_diag.on", exePath);
            swprintf_s(diagLog, MAX_PATH, L"%s\\vc_score_diag.txt", exePath);
            if (GetFileAttributesW(marker) != INVALID_FILE_ATTRIBUTES) {
                g_scoreDiag = true;
                wcscpy_s(g_scoreDiagPath, MAX_PATH, diagLog);
                FILE* f = _wfopen(g_scoreDiagPath, L"wb"); // truncate stale log
                if (f) fclose(f);
            }
        }
    }
    // Always dump a crash stack (independent of VC_I18N_PROBE).
    g_crashVeh = AddVectoredExceptionHandler(1, CrashVeh);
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
    Log("score diag %s (marker vc_score_diag.on)", g_scoreDiag ? "ON" : "OFF");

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

    // Score-screen labels by upstream text ID. The int-ID constructor is
    // inlined, so Extract_String is the primary ID anchor and Update() is what
    // marks the current ScorePrintClass object. Without either one the score
    // screen stays English rather than guessing from letters/colours/coords.
    bool extractOk = false;
    {
        // Extract_String prolog: test rcx,rcx; je; test edx,edx; js;
        // cmp edx,0x11d6. First boundary after the 14-byte jump is 15 bytes.
        static const unsigned char kExtractSig[] = {
            0x48, 0x85, 0xc9, 0x74, 0x2b, 0x85, 0xd2, 0x78
        };
        if (g_sym.ExtractString
            && !memcmp(reinterpret_cast<const void*>(g_sym.ExtractString),
                       kExtractSig, sizeof(kExtractSig))
            && hook::Install(g_hookExtractString,
                             reinterpret_cast<void*>(g_sym.ExtractString),
                             reinterpret_cast<void*>(Hooked_ExtractString), 15)) {
            g_origExtractString = reinterpret_cast<ExtractStringFn>(g_sym.ExtractString);
            extractOk = true;
            Log("ExtractString hook installed at %llx",
                (unsigned long long)g_sym.ExtractString);
        } else {
            Log("ExtractString hook unavailable/signature mismatch - score labels stay English");
        }
    }

    bool updateOk = false;
    static const unsigned char kUpdSig[] = {
        0x41, 0x54, 0x56, 0x53, 0x48, 0x83, 0xec, 0x60
    };
    if (g_sym.ScorePrintUpdate
        && !memcmp(reinterpret_cast<const void*>(g_sym.ScorePrintUpdate),
                   kUpdSig, sizeof(kUpdSig))
        && hook::Install(g_hookScorePrintUpdate,
                         reinterpret_cast<void*>(g_sym.ScorePrintUpdate),
                         reinterpret_cast<void*>(Hooked_ScorePrintUpdate), 14)) {
        g_origScorePrintUpdate = reinterpret_cast<ScorePrintUpdateFn>(g_sym.ScorePrintUpdate);
        updateOk = true;
        Log("ScorePrint Update hook installed at %llx",
            (unsigned long long)g_sym.ScorePrintUpdate);
    } else {
        Log("ScorePrint Update hook unavailable/signature mismatch - score labels stay English");
    }

    // Secondary only: this out-of-line constructor has no call sites in the
    // shipped build, but keeping the hook is harmless for other builds.
    static const unsigned char kCtorSig[] = {
        0x55, 0x57, 0x56, 0x53, 0x48, 0x83, 0xec, 0x38
    };
    if (g_sym.ScorePrintCtor
        && !memcmp(reinterpret_cast<const void*>(g_sym.ScorePrintCtor),
                   kCtorSig, sizeof(kCtorSig))
        && hook::Install(g_hookScorePrintCtor,
                         reinterpret_cast<void*>(g_sym.ScorePrintCtor),
                         reinterpret_cast<void*>(Hooked_ScorePrintCtor), 14)) {
        g_origScorePrintCtor = reinterpret_cast<ScorePrintCtorFn>(g_sym.ScorePrintCtor);
        Log("ScorePrint ctor hook installed at %llx (secondary)",
            (unsigned long long)g_sym.ScorePrintCtor);
    }
    if (!extractOk || !updateOk)
        Log("Score label semantic path disabled - score labels stay English");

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

    // Message boxes (Yes/No, OK, save/load confirmations) must be translated
    // BEFORE Format_Window_String measures them, otherwise the Chinese text
    // sits in a box sized for the original English sentence.
    if (g_sym.WWMessageBoxProcess && g_sym.mbPatchSize >= 14) {
        static const unsigned char kMbSig[] = {
            0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54
        };
        const unsigned char* mb =
            reinterpret_cast<const unsigned char*>(g_sym.WWMessageBoxProcess);
        if (!memcmp(mb, kMbSig, sizeof(kMbSig)) && mb[12] == 0x48) {
            if (hook::Install(g_hookWWMessageBox, reinterpret_cast<void*>(g_sym.WWMessageBoxProcess),
                              reinterpret_cast<void*>(Hooked_WWMessageBoxProcess), g_sym.mbPatchSize)) {
                g_origWWMessageBox = reinterpret_cast<WWMessageBoxProcessFn>(g_sym.WWMessageBoxProcess);
                Log("WWMessageBox::Process hook installed at %llx",
                    (unsigned long long)g_sym.WWMessageBoxProcess);
            } else {
                Log("WWMessageBox::Process hook failed");
            }
        } else {
            Log("WWMessageBox::Process signature MISMATCH at %llx - hook skipped",
                (unsigned long long)g_sym.WWMessageBoxProcess);
        }
    } else {
        Log("WWMessageBox::Process unavailable for this build");
    }

    // Optional third hook: swallow the game's deliberate fatal-error crash.
    // Safety check: a mis-scanned ProgEnd once pointed at
    // BuildingTypeClass::Occupy_List (both contain `sub rsp,0x28` +
    // `test dl,dl`), and patching it crashed every scenario load. Require the
    // real Prog_End entry `sub rsp,0x28; test dl,dl; je` before patching.
    if (g_sym.ProgEnd) {
        static const unsigned char kProgEndSig[] = {
            0x48, 0x83, 0xec, 0x28, 0x84, 0xd2, 0x74
        };
        const unsigned char* pe = reinterpret_cast<const unsigned char*>(g_sym.ProgEnd);
        bool sigOk = false;
        for (int off = 0; off <= 6; ++off) {
            if (!memcmp(pe + off, kProgEndSig, sizeof(kProgEndSig))) { sigOk = true; break; }
        }
        if (!sigOk) {
            Log("ProgEnd signature MISMATCH at %llx - hook skipped",
                (unsigned long long)g_sym.ProgEnd);
        } else if (hook::Install(g_hookProgEnd, reinterpret_cast<void*>(g_sym.ProgEnd),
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

    // Cutscene subtitle on/off switch. The launcher passes VC_I18N_NOVQA=1 via
    // the child process environment (sourced from its ini). "1" disables both
    // VQA hooks; unset/"0" keeps them enabled. Equivalent to the old
    // vc_novqa.off marker but with a single config source and no stray files.
    {
        char novqa[8] = { 0 };
        GetEnvironmentVariableA("VC_I18N_NOVQA", novqa, sizeof(novqa));
        if (novqa[0] == '1') {
            Log("VC_I18N_NOVQA=1 - VQA hooks DISABLED");
            g_sym.VQAOpen = 0;
            g_sym.VQAPlay = 0;
        }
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

    Log("hooks installed (BufferPrint +%d / StringWidth +%d / CharWidth +%d / BriefMsg +%d / MsgBox +%d)",
        g_sym.bpPatchSize, g_sym.swPatchSize, g_sym.cwPatchSize, g_sym.bgPatchSize, g_sym.mbPatchSize);
    return 0;
}

extern "C" __declspec(dllexport) int VC_Inject_Shutdown()
{
    if (g_crashVeh) { RemoveVectoredExceptionHandler(g_crashVeh); g_crashVeh = nullptr; }
    hook::Remove(g_hookVQAPlay);
    hook::Remove(g_hookVQAOpen);
    hook::Remove(g_hookForceCD);
    hook::Remove(g_hookProgEnd);
    hook::Remove(g_hookBGMessageBox);
    hook::Remove(g_hookWWMessageBox);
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
