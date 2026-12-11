// Vanilla-Conquer optional CJK localisation layer.
//
// Architecture borrowed from ChenKe404/SUN_I18N (MIT):
//   * keep the original game strings untouched, translate at runtime by
//     looking up the English original in an external table ("local.json");
//   * replace the 8-bit 256-glyph Westwood .FNT renderer with a UTF-32
//     indexed bitmap font (.ckf from ChenKe404/ckfont, MIT);
//   * draw into the game's existing 8-bit palettised surface by mapping
//     glyph intensity through the original ColorXlat 16-entry palette row.
//
// Everything is behind the VC_I18N compile definition. When the option is
// off, or when no i18n assets are found, the game behaves exactly as before.
//
// Translation assets (i18n/<lang>/):
//   strings.tsv   the unified UI table, two sections:
//                 [STRINGS] English-literal lookup (expanded, final form)
//                 [IDS]     Red Alert TXT_ numeric ids
//   subtitles.srt all cutscene captions in one file, split by "# movie:" headers
//   *.ckf         multi-size Chinese bitmap fonts
// No TD/TS assets: this build is Red Alert only.

#ifndef VC_I18N_H
#define VC_I18N_H

#include <cstdint>
#include <string>
#include <vector>

#include "ckf.h"

namespace vc_i18n {

enum GameNS
{
    NS_NONE = -1, // text-only lookup (hard-coded UI, already translated strings)
    NS_TD = 0,    // Tiberian Dawn string table ids
    NS_RA = 1,    // Red Alert string table ids
};

// A view onto a GraphicViewPortClass.
//
// `color` is the foreground palette index the caller asked for. The Chinese
// layer paints every lit pixel with it: the original 8-bit fonts encode their
// own 4-bit shading and the matching ColorXlat row only has meaning for the
// exact glyph data shipped with the game, so reusing it for CJK bitmaps
// produced wrong colours (magenta status bars). A negative value means "not
// set", in which case `palette[1]` is used. Zero is a real colour (palette
// index 0): the typewriter effect on the score/map screens erases the white
// "just typed" overlay by printing the character again in black, and treating
// that as "unset" made it repaint the glyph in the foreground colour instead.
//
// All coordinates are buffer pixels: a 320x200 layout drawn into the 640x400
// render buffer has already multiplied them by Get_Resolution_Factor() + 1
// before they reach us, and the glyph must be blitted at its own pixel size --
// magnifying it as well made every caption twice as tall as the line it sits
// in, which is what pushed the score screen rows into each other.
struct Surface
{
    uint8_t* pixels;
    int width;
    int height;
    int pitch;
    const uint8_t* palette;
    int color;
    // Score-screen typewriter labels are drawn with the Latin gradient font:
    // each glyph pixel's 4-bit intensity indexes ColorXlat[0][0..15], giving a
    // dark-at-top / bright-at-bottom ramp (see score.cpp _greenpal/_redpal/
    // _bluepal and font.cpp:610). CJK bitmaps are 1-bit, so when gradient is
    // true Draw() synthesises that intensity from the pixel's vertical position
    // and looks the colour up in the same 16-slot ramp. Slots 0/1 are skipped
    // because font.cpp overwrites them with bg/fg (transparent) before blitting.
    bool gradient;
    // Optional fixed 16-slot ramp for gradient text. When set, Draw() reads
    // the vertical gradient from THIS ramp instead of the live ColorXlat row.
    // The score screen's typewriter installs an all-white ramp while a glyph
    // is being typed, so reading the live row repaints the whole CJK label
    // white. A fixed ramp (copied from upstream score.cpp) keeps every pass
    // identical. NULL means use the live palette row.
    const uint8_t* gradientRamp;
    // Mission-end banner ("Mission Accomplished"/"Mission Failed"). The Latin
    // text uses the 4-bit VCR font whose strokes are a thick solid block with
    // a black outline (intensity 2 -> BLACK) and a SYMMETRIC red gradient
    // (intensities 15..11..15, reversed from the score screen). CKF glyphs are
    // 1-bit, so Draw() synthesises that look: dilate the stroke once so it
    // reads as a solid beam, paint a 1px black outline, then fill the beam
    // with the vertical VCR ramp. Only set for the two banner strings so no
    // other text path is affected.
    bool banner;

    Surface()
        : pixels(0), width(0), height(0), pitch(0), palette(0), color(-1),
          gradient(false), gradientRamp(0), banner(false)
    {
    }
};

// Explicit initialisation. The second (legacy JSON) path is ignored; the
// third path must point at strings.tsv. Returns true only when both a font
// and a translation table were loaded successfully.
bool Init(const std::string& font_path, const std::string& json_path, const std::string& table_path);

// Lazy initialisation from a directory hint (or VC_I18N_DIR / cwd fallbacks).
bool AutoInit();

bool Active();
void Shutdown();

std::u32string ToU32(const char* utf8);
std::string ToU8(const std::u32string& u32);
// Expand Westwood's 8-bit dipthong compression to plain ASCII. Callers that
// concatenate raw game bytes with UTF-8 translations must expand first, so the
// result stays valid UTF-8. Pure ASCII input is returned unchanged. This is a
// thin exported wrapper around the file-local Undipthong helper.
std::string ExpandDipthong(const char* s);
// Decodes the codepoint starting at `p` and advances `p` past it. Invalid
// bytes are returned as-is so text never desynchronises.
uint32_t NextCodepoint(const char*& p);

// Width of a UTF-8 string in pixels, measured with the current .ckf font.
unsigned Measure(const char* utf8);

// Draw a UTF-8 string at (x,y); returns the horizontal extent in pixels.
// English literals are translated before drawing, so hard-coded UI text is
// covered even when it never passes through Text_String().
int Draw(Surface& surface, const char* utf8, int x, int y);

// Face override ----------------------------------------------------------
// Buffer_Print sizes the ideograph from the legacy .FNT height it finds
// installed, which is right for ordinary UI text but wrong for the few
// places that have to squeeze a label into a fixed pixel box (the sidebar
// buttons, the map tooltip). Those call sites measure the box, pick the
// largest face that fits, and ask for it here; 0 means "work it out from
// the legacy font" again.
void SetFacePx(int line_height);
int FacePx();
void SelectFace(int line_height);

// Ink override -----------------------------------------------------------
// A CJK glyph is one bit deep, so Buffer_Print has to reduce whatever ramp the
// caller installed to a single palette entry. It normally does that by picking
// the entry that repeats, which is right for the gradient fonts, but a few
// banners install a ramp whose entries have nothing to do with the colour they
// asked for -- the VCR "MISSION ACCOMPLISHED" ramp ends in 200..205, a series
// of reds. Those call sites state the ink outright; -1 means "work it out".
void SetInk(int palette_index);
int Ink();

// Look up a translation: numeric string-table id first, then English text.
// Always returns a NUL-terminated string; falls back to `english` unchanged.
const char* Translate(int string_id, const char* english);
const char* TranslateNs(int ns, int string_id, const char* english);

// Font selection ---------------------------------------------------------
// Picks the .ckf size that fits inside the legacy Westwood font's cell height.
// Bitmap CJK needs roughly 75% of the em box the Latin font reports, so the
// largest font at least 3px shorter than the legacy height is used.
void SelectFont(int legacy_height);
int LineHeight();
unsigned Advance(char32_t codepoint);
// Cell height of the .ckf font that SelectFont() picked, i.e. the vertical
// extent actually painted. Used to keep the wrapped-text height correct.
int CellHeight();

// Codepoint-aware layout ------------------------------------------------------
// Wrap inserts '\n' between lines; western words are kept intact while CJK
// text is broken between ideographs. Truncate returns the longest prefix that
// fits max_width pixels.
std::string WrapUtf8(const char* utf8, int max_width);
std::u32string TruncateU32(const std::u32string& text, int max_width);
// Byte offset of the codepoint immediately before `byte_pos` in a UTF-8
// string. Used by edit controls for Backspace on multi-byte text.
size_t PrevCodepoint(const char* utf8, size_t byte_pos);

// Frame-accurate cutscene subtitles, loaded from one combined file at
// <i18n dir>/subtitles.srt ("# movie: <vqa name>" sections with SRT cues).
// Timecodes are converted to VQA frames. A missing file disables captions.
bool LoadFmvMovie(const char* vqa_filename);
const char* FmvSubtitleAt(int frame);
const char* FmvCurrentMovie();
size_t FmvMovieCount();
void ClearFmvMovie();

// Diagnostics ------------------------------------------------------------
size_t TableSize();
size_t GlyphCount();
size_t MissingGlyphs(const char* utf8);

} // namespace vc_i18n

// Hook used by tiberiandawn/function.h and redalert/inline.h.
const char* VC_I18N_Translate(int string_id, const char* english);
const char* VC_I18N_Translate_Ns(int ns, int string_id, const char* english);

#endif // VC_I18N_H
