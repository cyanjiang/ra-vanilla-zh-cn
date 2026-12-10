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
//   strings.tsv  the single unified translation table, three sections:
//                [STRINGS] English-literal lookup (expanded, final form)
//                [IDS]     Red Alert TXT_ numeric ids
//                [FMV]     frame-accurate cutscene subtitles
//   *.ckf        multi-size Chinese bitmap fonts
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

    Surface()
        : pixels(0), width(0), height(0), pitch(0), palette(0), color(-1)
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

// Frame-accurate cutscene subtitles, loaded from the [FMV] section of
// strings.tsv. Columns: movie, start_frame, end_frame, speaker, english,
// chinese. An absent table simply disables FMV captions.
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
