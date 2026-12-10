// Vanilla-Conquer optional CJK localisation layer.
// See vc_i18n.h for the design and third-party notices.

#include "vc_i18n.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace vc_i18n {

namespace {

// Bitmap CJK fonts, sorted by cell height. SelectFont() picks the one that
// fits inside the legacy .FNT cell the game's layout was designed around.
std::vector<CKFFont> g_fonts;
size_t g_font_slot = 0;
int g_legacy_height = 0;
CKFFont& CurFont()
{
    static CKFFont empty;
    if (g_font_slot >= g_fonts.size()) {
        return empty;
    }
    return g_fonts[g_font_slot];
}

// Candidate file names, small to large. fnt8/fnt9 are for the 8-pixel metal
// tab buttons; the generated set (fnt10..fnt20) covers normal UI text. The
// older fnt12r/fnt16r names stay supported so an existing install keeps
// working after an upgrade.
const char* kFontFiles[] = {"fnt8.ckf",
                            "fnt9.ckf",
                            "fnt10.ckf",
                            "fnt11.ckf",
                            "fnt12.ckf",
                            "fnt13.ckf",
                            "fnt14.ckf",
                            "fnt15.ckf",
                            "fnt16.ckf",
                            "fnt17.ckf",
                            "fnt20.ckf",
                            "fnt10ro.ckf",
                            "fnt12r.ckf",
                            "fnt12ro.ckf",
                            "fnt16r.ckf",
                            "fnt16ro.ckf"};

// String-table ids are NOT shared between Tiberian Dawn and Red Alert, so each
// game gets its own id map. English-literal lookups are shared.
std::unordered_map<int, std::string> g_by_id[2];
std::unordered_map<std::string, std::string> g_by_text;
bool g_active = false;
int g_init_attempts = 0;

// Frame-accurate FMV captions (fmv_zh-cn.tsv).
struct FrameSubtitle
{
    int start;
    int end;
    std::string text;
};
std::unordered_map<std::string, std::vector<FrameSubtitle> > g_fmvTable;
std::string g_fmvCurrentMovie;
std::string g_fmvCurrentText;

/*
**	Ink override. -1 means "let Buffer_Print work the colour out of the ramp";
**	anything else is the palette index a one bit CJK glyph must be painted in.
*/
int g_ink = -1;

/*
**	Face override in pixels; 0 means "derive it from the installed .FNT". See
**	SetFacePx() in the header.
*/
int g_face_px = 0;

bool IsAscii(const char* s)
{
    if (!s) {
        return false;
    }
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ++p) {
        if (*p >= 0x80) {
            return false;
        }
    }
    return true;
}

bool FileExists(const std::string& path)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    return fi.good();
}

uint32_t Hex4(const char* p)
{
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') {
            v |= static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v |= static_cast<uint32_t>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v |= static_cast<uint32_t>(c - 'A' + 10);
        } else {
            return 0xFFFFFFFFu;
        }
    }
    return v;
}

void AppendUtf8(std::string& out, uint32_t cp)
{
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

void SkipWs(const char*& p, const char* end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        ++p;
    }
}

// Reads a JSON string literal, decoding escapes (including \uXXXX and
// surrogate pairs) into UTF-8. Leaves `p` just past the closing quote.
bool JsonString(const char*& p, const char* end, std::string& out)
{
    if (p >= end || *p != '"') {
        return false;
    }
    ++p;
    out.clear();
    while (p < end) {
        const unsigned char c = static_cast<unsigned char>(*p++);
        if (c == '"') {
            return true;
        }
        if (c != '\\') {
            out += static_cast<char>(c);
            continue;
        }
        if (p >= end) {
            return false;
        }
        const char e = *p++;
        switch (e) {
        case '"':
            out += '"';
            break;
        case '\\':
            out += '\\';
            break;
        case '/':
            out += '/';
            break;
        case 'b':
            out += '\b';
            break;
        case 'f':
            out += '\f';
            break;
        case 'n':
            out += '\n';
            break;
        case 'r':
            out += '\r';
            break;
        case 't':
            out += '\t';
            break;
        case 'u': {
            if (p + 4 > end) {
                return false;
            }
            uint32_t cp = Hex4(p);
            p += 4;
            if (cp == 0xFFFFFFFFu) {
                return false;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF && p + 6 <= end && p[0] == '\\' && p[1] == 'u') {
                const uint32_t low = Hex4(p + 2);
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    p += 6;
                }
            }
            AppendUtf8(out, cp);
            break;
        }
        default:
            out += e;
            break;
        }
    }
    return false;
}

void JsonSkipValue(const char*& p, const char* end)
{
    SkipWs(p, end);
    if (p >= end) {
        return;
    }
    if (*p == '"') {
        std::string tmp;
        JsonString(p, end, tmp);
        return;
    }
    int depth = 0;
    while (p < end) {
        const char c = *p++;
        if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            if (depth == 0) {
                --p;
                return;
            }
            --depth;
            if (depth == 0) {
                return;
            }
        } else if (c == ',' && depth == 0) {
            --p;
            return;
        }
    }
}

// SUN_I18N_Assets ships local.json as {"<group>": {"props": {...},
// "trans": {"English": "中文", ...}}}. Collect every `trans` object so the
// file can be dropped in unchanged.
size_t LoadJson(const std::string& path, std::unordered_map<std::string, std::string>& out)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) {
        return 0;
    }
    std::string src((std::istreambuf_iterator<char>(fi)), std::istreambuf_iterator<char>());
    const char* p = src.c_str();
    const char* end = p + src.size();
    const size_t before = out.size();

    while (p < end) {
        if (*p != '"') {
            ++p;
            continue;
        }
        const char* save = p;
        std::string key;
        if (!JsonString(p, end, key)) {
            p = save + 1;
            continue;
        }
        if (key != "trans") {
            continue;
        }
        SkipWs(p, end);
        if (p >= end || *p++ != ':') {
            continue;
        }
        SkipWs(p, end);
        if (p >= end || *p++ != '{') {
            continue;
        }
        while (p < end) {
            SkipWs(p, end);
            if (p >= end || *p == '}') {
                if (p < end) {
                    ++p;
                }
                break;
            }
            if (*p != '"') {
                break;
            }
            std::string k;
            if (!JsonString(p, end, k)) {
                break;
            }
            SkipWs(p, end);
            if (p >= end || *p++ != ':') {
                break;
            }
            SkipWs(p, end);
            if (p < end && *p == '"') {
                std::string v;
                if (!JsonString(p, end, v)) {
                    break;
                }
                if (!k.empty() && !v.empty()) {
                    out[k] = v;
                }
            } else {
                JsonSkipValue(p, end);
            }
            SkipWs(p, end);
            if (p < end && *p == ',') {
                ++p;
                continue;
            }
            if (p < end && *p == '}') {
                ++p;
            }
            break;
        }
        if (p <= save) {
            p = save + 1;
        }
    }
    return out.size() - before;
}

// TSV fields are one physical line each, so control characters are written as
// \r, \n, \t and \\ escapes. Mission briefings need this: the game feeds the
// blitter a single string whose paragraphs are separated by bare '\r'.
std::string UnescapeTsv(const std::string& in)
{
    if (in.find('\\') == std::string::npos) {
        return in;
    }
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '\\' || (i + 1) >= in.size()) {
            out += in[i];
            continue;
        }
        const char e = in[++i];
        switch (e) {
        case 'r':
            out += '\r';
            break;
        case 'n':
            out += '\n';
            break;
        case 't':
            out += '\t';
            break;
        case '\\':
            out += '\\';
            break;
        default:
            out += '\\';
            out += e;
            break;
        }
    }
    return out;
}

/*
**	Key canonicaliser. Multi-line text reaches us straight out of an INI/MIX text
**	block, so the very same briefing can arrive with "\r", "\n" or "\r\n" as the
**	separator depending on who read it (scenario parser, save file, dialog
**	wrapper). Trailing blank lines and spaces are dropped for the same reason.
**	Both sides of the lookup go through this so the table keeps matching no
**	matter which code path produced the string.
*/
std::string NormalizeKey(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        const char c = in[i];
        if (c == '\r' || c == '\n') {
            while ((i + 1) < in.size() && (in[i + 1] == '\r' || in[i + 1] == '\n')) {
                ++i;
            }
            out += '\r';
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t') {
            // Blanks at the end of a line are padding from the INI writer; the
            // reader may or may not keep them, so drop them on both sides.
            size_t j = i;
            while (j < in.size() && (in[j] == ' ' || in[j] == '\t')) {
                ++j;
            }
            if (j >= in.size() || in[j] == '\r' || in[j] == '\n') {
                i = j;
                continue;
            }
            out.append(in, i, j - i);
            i = j;
            continue;
        }
        out += c;
        ++i;
    }
    while (!out.empty() && out[out.size() - 1] == '\r') {
        out.erase(out.size() - 1);
    }
    return out;
}

/*
**	Second canonicalisation level: every run of blanks and line separators
**	becomes a single space. Saving a game rewrites the scenario INI, which
**	turns the '\r' separators of a briefing into spaces -- the same mission then
**	arrives as one long paragraph when it is restored from the save file, and
**	would never match the table again. Flattening both sides makes the lookup
**	indifferent to line breaks, which no translator can be expected to match.
*/
std::string FlattenKey(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    bool pending_space = false;
    for (size_t i = 0; i < in.size(); ++i) {
        const char c = in[i];
        // '@' is the paragraph separator Westwood's INIClass::Get_TextBlock
        // leaves inside briefing text (e.g. the LANDCOM dossiers). Translation
        // tables store those paragraphs separated by blanks/'\r', so treat '@'
        // as whitespace too. Otherwise expansion briefings with '@' can never
        // match their table entry and stay in English.
        if (c == '\r' || c == '\n' || c == ' ' || c == '\t' || c == '@') {
            pending_space = true;
            continue;
        }
        if (pending_space && !out.empty()) {
            out += ' ';
        }
        pending_space = false;
        out += c;
    }
    return out;
}

// Vanilla-Conquer specific table: "<numeric TXT_ id>\t中文" for string-table
// entries, or "<English literal>\t中文" for hard coded strings. '#' comments.
size_t LoadTsv(const std::string& path,
               int ns,
               std::unordered_map<std::string, std::string>& by_text)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) {
        return 0;
    }
    size_t added = 0;
    std::string line;
    while (std::getline(fi, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') {
            line.erase(line.size() - 1);
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const size_t tab = line.find('\t');
        if (tab == std::string::npos) {
            continue;
        }
        std::string key = UnescapeTsv(line.substr(0, tab));
        std::string val = UnescapeTsv(line.substr(tab + 1));
        if (key.empty() || val.empty()) {
            continue;
        }
        bool numeric = true;
        for (size_t i = 0; i < key.size(); ++i) {
            if (key[i] < '0' || key[i] > '9') {
                numeric = false;
                break;
            }
        }
        if (numeric && ns >= 0 && ns < 2) {
            g_by_id[ns][std::atoi(key.c_str())] = val;
        } else if (!numeric) {
            by_text[key] = val;
            const std::string normalized = NormalizeKey(key);
            if (normalized != key && !normalized.empty()) {
                by_text[normalized] = val;
            }
            const std::string flattened = FlattenKey(key);
            if (flattened != key && !flattened.empty() && flattened != normalized) {
                by_text[flattened] = val;
            }
        }
        ++added;
    }
    return added;
}

// Westwood's "dipthong" compression is still present in CONQUER.ENG: bytes
// >= 0x80 encode a frequent letter pair, and 0x1B (KA_EXTEND) escapes a high
// codepage byte. Translation tables are plain UTF-8 English, so normalise
// the original before looking it up. Pure ASCII is returned unchanged.
const char kDipCommon[16] = {' ', 'e', 't', 'a', 'i', 'n', 'o', 's',
                            'r', 'l', 'h', 'c', 'd', 'u', 'p', 'm'};
const char kDipPair[16][8] = {
    {'t', 'a', 's', 'i', 'o', ' ', 'w', 'b'}, {' ', 'r', 'n', 's', 'd', 'a', 'l', 'm'},
    {'h', ' ', 'i', 'e', 'o', 'r', 'a', 's'}, {'n', 'r', 't', 'l', 'c', ' ', 's', 'y'},
    {'n', 's', 't', 'c', 'l', 'o', 'e', 'r'}, {' ', 'd', 't', 'g', 'e', 's', 'i', 'o'},
    {'n', 'r', ' ', 'u', 'f', 'm', 's', 'w'}, {' ', 't', 'e', 'p', '.', 'i', 'c', 'a'},
    {'e', ' ', 'o', 'i', 'a', 'd', 'u', 'r'}, {' ', 'l', 'a', 'e', 'i', 'y', 'o', 'd'},
    {'e', 'i', 'a', ' ', 'o', 't', 'r', 'u'}, {'e', 't', 'o', 'a', 'k', 'h', 'l', 'r'},
    {' ', 'e', 'i', 'u', ',', '.', 'o', 'a'}, {'n', 's', 'r', 'c', 't', 'l', 'a', 'i'},
    {'l', 'e', 'o', 'i', 'r', 'a', 't', 'p'}, {'e', 'a', 'o', 'i', 'p', ' ', 'b', 'm'},
};

std::string Undipthong(const char* s)
{
    std::string out;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    while (*p) {
        unsigned char c = *p++;
        if (c == 0x1B) { // KA_EXTEND
            if (!*p) {
                break;
            }
            out += static_cast<char>(static_cast<unsigned char>(*p++ + 127));
            continue;
        }
        if (c & 0x80) {
            c &= 0x7F;
            const int common = (c & 0x78) >> 3;
            out += kDipCommon[common];
            c = static_cast<unsigned char>(kDipPair[common][c & 0x07]);
        }
        out += static_cast<char>(c);
    }
    return out;
}

// Loads every bundled .ckf found in `dir`, smallest cell height first.
size_t LoadFonts(const std::string& slash)
{
    g_fonts.clear();
    std::vector<int> used_heights;
    for (size_t i = 0; i < sizeof(kFontFiles) / sizeof(kFontFiles[0]); ++i) {
        const std::string path = slash + kFontFiles[i];
        if (!FileExists(path)) {
            continue;
        }
        CKFFont font;
        if (!font.Load(path)) {
            continue;
        }
        // The legacy names can describe the same size as a generated file;
        // keep the first one so the small set stays predictable.
        bool duplicate = false;
        for (size_t k = 0; k < used_heights.size(); ++k) {
            if (used_heights[k] == font.LineHeight()) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        used_heights.push_back(font.LineHeight());
        g_fonts.push_back(font);
    }
    // Insertion order is already ascending for the generated names, but the
    // legacy ones can arrive out of order.
    for (size_t i = 0; i + 1 < g_fonts.size(); ++i) {
        for (size_t k = 0; k + 1 < g_fonts.size() - i; ++k) {
            if (g_fonts[k].LineHeight() > g_fonts[k + 1].LineHeight()) {
                std::swap(g_fonts[k], g_fonts[k + 1]);
            }
        }
    }
    g_font_slot = g_fonts.empty() ? 0 : g_fonts.size() / 2;
    g_legacy_height = 0;
    return g_fonts.size();
}

// Loads all bundled assets from one directory. Order matters: the generated
// ui.tsv is authoritative over local.json (it contains the online dictionary
// plus RA completions), and a hand-edited vc.tsv is loaded last so users can
// override individual strings without regenerating anything.
// Red Alert only; Tiberian Dawn support was intentionally removed.
bool TryInitFrom(const std::string& dir, std::string& used_dir)
{
    const std::string slash = dir.empty() ? std::string() : (dir + "/");
    if (LoadFonts(slash) == 0) {
        return false;
    }

    if (FileExists(slash + "local.json")) {
        LoadJson(slash + "local.json", g_by_text);
    }
    if (FileExists(slash + "ui.tsv")) {
        LoadTsv(slash + "ui.tsv", NS_NONE, g_by_text);
    }
    if (FileExists(slash + "ra.tsv")) {
        LoadTsv(slash + "ra.tsv", NS_RA, g_by_text);
    }
    if (FileExists(slash + "vc.tsv")) {
        LoadTsv(slash + "vc.tsv", NS_NONE, g_by_text);
    }
    // Optional frame-accurate cutscene subtitles. Missing table is not fatal.
    if (FileExists(slash + "fmv_zh-cn.tsv")) {
        LoadFmvTable(slash + "fmv_zh-cn.tsv");
    }
    used_dir = dir;
    g_active = true;
    if (getenv("VC_I18N_PROBE")) {
        FILE* fp = fopen("vc_i18n.log", "a");
        if (fp) {
            fprintf(fp,
                    "i18n ready dir=[%s] by_id=%d by_text=%d Repair=[%s] Sell=[%s]\n",
                    dir.c_str(),
                    static_cast<int>(g_by_id[0].size() + g_by_id[1].size()),
                    static_cast<int>(g_by_text.size()),
                    TranslateNs(NS_NONE, -1, "Repair"),
                    TranslateNs(NS_NONE, -1, "Sell"));
            fclose(fp);
        }
    }
    return true;
}

} // namespace

bool Init(const std::string& font_path, const std::string& json_path, const std::string& tsv_path)
{
    g_active = false;
    g_by_id[0].clear();
    g_by_id[1].clear();
    g_by_text.clear();
    if (!font_path.empty()) {
        CKFFont font;
        if (!font.Load(font_path)) {
            return false;
        }
        g_fonts.clear();
        g_fonts.push_back(font);
        g_font_slot = 0;
        g_legacy_height = 0;
    }
    if (g_fonts.empty()) {
        return false;
    }
    if (!json_path.empty()) {
        LoadJson(json_path, g_by_text);
    }
    if (!tsv_path.empty()) {
        LoadTsv(tsv_path, NS_NONE, g_by_text);
    }
    g_active = CurFont().Valid();
    return g_active;
}

bool AutoInit()
{
    if (g_active) {
        return true;
    }
    if (g_init_attempts >= 3) {
        return false;
    }
    ++g_init_attempts;

    std::vector<std::string> dirs;
    const char* env = std::getenv("VC_I18N_DIR");
    if (env && *env) {
        dirs.push_back(env);
    }
    dirs.push_back("resources/i18n/zh-cn");
    dirs.push_back("i18n/zh-cn");
    dirs.push_back("../resources/i18n/zh-cn");
    dirs.push_back("../../resources/i18n/zh-cn");
    dirs.push_back(".");

    std::string used;
    for (size_t i = 0; i < dirs.size(); ++i) {
        if (TryInitFrom(dirs[i], used)) {
            return true;
        }
    }
    return false;
}

bool Active()
{
    return g_active && CurFont().Valid();
}

void SetInk(int palette_index)
{
    g_ink = palette_index;
}

int Ink()
{
    return g_ink;
}

void Shutdown()
{
    g_active = false;
    g_init_attempts = 0;
    g_fonts.clear();
    g_font_slot = 0;
    g_legacy_height = 0;
    g_by_id[0].clear();
    g_by_id[1].clear();
    g_by_text.clear();
    g_fmvTable.clear();
    g_fmvCurrentMovie.clear();
    g_fmvCurrentText.clear();
}

std::string ToU8(const std::u32string& u32)
{
    std::string out;
    for (size_t i = 0; i < u32.size(); ++i) {
        AppendUtf8(out, static_cast<uint32_t>(u32[i]));
    }
    return out;
}

std::u32string ToU32(const char* utf8)
{
    std::u32string out;
    if (!utf8) {
        return out;
    }
    const unsigned char* p = reinterpret_cast<const unsigned char*>(utf8);
    while (*p) {
        uint32_t cp;
        const unsigned char a = p[0];
        if (a < 0x80) {
            cp = a;
            p += 1;
        } else if ((a & 0xE0) == 0xC0 && p[1]) {
            cp = (static_cast<uint32_t>(a & 0x1F) << 6) | (p[1] & 0x3F);
            p += 2;
        } else if ((a & 0xF0) == 0xE0 && p[1] && p[2]) {
            cp = (static_cast<uint32_t>(a & 0x0F) << 12) | (static_cast<uint32_t>(p[1] & 0x3F) << 6)
                 | (p[2] & 0x3F);
            p += 3;
        } else if ((a & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            cp = (static_cast<uint32_t>(a & 0x07) << 18) | (static_cast<uint32_t>(p[1] & 0x3F) << 12)
                 | (static_cast<uint32_t>(p[2] & 0x3F) << 6) | (p[3] & 0x3F);
            p += 4;
        } else {
            cp = a; // invalid lead byte: keep it visible as a single codepoint
            p += 1;
        }
        out.push_back(static_cast<char32_t>(cp));
    }
    return out;
}

uint32_t NextCodepoint(const char*& p)
{
    const unsigned char* s = reinterpret_cast<const unsigned char*>(p);
    const unsigned char a = s[0];
    uint32_t cp;
    if (a < 0x80) {
        cp = a;
        p += 1;
    } else if ((a & 0xE0) == 0xC0 && s[1]) {
        cp = (static_cast<uint32_t>(a & 0x1F) << 6) | (s[1] & 0x3F);
        p += 2;
    } else if ((a & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = (static_cast<uint32_t>(a & 0x0F) << 12) | (static_cast<uint32_t>(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        p += 3;
    } else if ((a & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = (static_cast<uint32_t>(a & 0x07) << 18) | (static_cast<uint32_t>(s[1] & 0x3F) << 12)
             | (static_cast<uint32_t>(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        p += 4;
    } else {
        cp = a;
        p += 1;
    }
    return cp;
}

unsigned Measure(const char* utf8)
{
    if (!Active() || !utf8) {
        return 0;
    }
    // Hard-coded English UI literals never pass through Text_String(), so
    // resolve them here too. Measuring the translated text keeps centering,
    // clipping and button sizing consistent with what Draw() will render.
    const char* text = IsAscii(utf8) ? TranslateNs(NS_NONE, -1, utf8) : utf8;
    const std::u32string u = ToU32(text);
    unsigned width = 0;
    unsigned largest = 0;
    for (size_t i = 0; i < u.size(); ++i) {
        const char32_t cp = u[i];
        if (cp == '\n' || cp == '\r') {
            largest = std::max(largest, width);
            width = 0;
        } else {
            width += static_cast<unsigned>(CurFont().Advance(static_cast<uint32_t>(cp)));
        }
    }
    return std::max(largest, width);
}

int Draw(Surface& surface, const char* utf8, int x, int y)
{
    if (!surface.pixels || !Active() || !utf8) {
        return 0;
    }
    const char* text = IsAscii(utf8) ? TranslateNs(NS_NONE, -1, utf8) : utf8;
    const std::u32string u = ToU32(text);
    const int cell = CurFont().LineHeight();
    const int line_height = cell > 0 ? cell : 1;
    // Vertically centre the (shorter) CJK cell inside the legacy cell so the
    // text sits in the middle of buttons and list rows instead of hugging the
    // top border.
    int top = y;
    // Centre the shorter CJK cell inside the legacy cell -- but only when the
    // face was derived from that legacy height. A call site that pinned the
    // face itself (SetFacePx) has already laid the box out around this exact
    // cell; adding the legacy offset on top pushes the glyph one row past the
    // bottom of a button interior that just fits, and the descenders get cut.
    if (g_face_px <= 0 && g_legacy_height > cell) {
        top += ((g_legacy_height - cell) / 2);
    }
    const int start_x = x;
    int cx = x;
    int cy = top;
    int right = x;

    // The game asks for a specific palette index; every lit pixel uses it.
    // Using the .FNT gradient row instead made CJK text pick up whatever
    // colours the Latin glyph shading happened to reference. A negative value
    // means the caller did not decide, in which case slot 1 of the installed
    // ramp is the plain foreground colour.
    int color = surface.color;
    if (color < 0) {
        color = surface.palette ? surface.palette[1] : 255;
    }
    const uint8_t index = static_cast<uint8_t>(color);

    for (size_t i = 0; i < u.size(); ++i) {
        const uint32_t cp = static_cast<uint32_t>(u[i]);
        if (cp == '\n' || cp == '\r') {
            // Westwood's Format_Window_String wraps with a bare '\r', and the
            // original 8-bit blitter advances the line for both '\n' and '\r'.
            // Treating '\r' as a plain carriage return stacked every wrapped
            // line on top of the first one, which is what made the mission
            // briefing look like garbage. A "\r\n" pair counts as one break so
            // the dialog height computed by Format_Window_String still matches.
            if (cp == '\r' && (i + 1) < u.size() && u[i + 1] == '\n') {
                ++i;
            }
            cx = start_x;
            cy += line_height;
            continue;
        }

        const int advance = CurFont().Advance(cp);
        const Glyph* g = CurFont().Find(cp);

        if (!g) {
            // Missing glyph: draw a hollow "tofu" box so gaps are obvious.
            const int box_w = std::max(4, advance - 2);
            const int box_h = std::max(1, cell - 1);
            if (box_w > 0 && box_h > 0) {
                for (int t = 0; t < box_w; ++t) {
                    const int top_px = cy;
                    const int bottom = cy + box_h - 1;
                    if (top_px >= 0 && top_px < surface.height && cx + t >= 0 && cx + t < surface.width) {
                        surface.pixels[top_px * surface.pitch + cx + t] = index;
                    }
                    if (bottom >= 0 && bottom < surface.height && cx + t >= 0 && cx + t < surface.width) {
                        surface.pixels[bottom * surface.pitch + cx + t] = index;
                    }
                }
                for (int t = 0; t < box_h; ++t) {
                    const int py = cy + t;
                    if (py >= 0 && py < surface.height) {
                        if (cx >= 0 && cx < surface.width) {
                            surface.pixels[py * surface.pitch + cx] = index;
                        }
                        if (cx + box_w - 1 >= 0 && cx + box_w - 1 < surface.width) {
                            surface.pixels[py * surface.pitch + cx + box_w - 1] = index;
                        }
                    }
                }
            }
            cx += advance;
            right = std::max(right, cx);
            continue;
        }

        for (int gy = 0; gy < g->height; ++gy) {
            const int py = cy + g->yoffset + gy;
            if (py < 0 || py >= surface.height) {
                continue;
            }
            uint8_t* row = surface.pixels + py * surface.pitch;
            for (int gx = 0; gx < g->width; ++gx) {
                uint8_t intensity = 0;
                if (!CurFont().Sample(*g, gx, gy, intensity) || intensity < 96) {
                    continue;
                }
                const int dx = cx + g->xoffset + gx;
                if (dx < 0 || dx >= surface.width) {
                    continue;
                }
                row[dx] = index;
            }
        }
        cx += advance;
        right = std::max(right, cx);
    }
    return right - start_x;
}

const char* TranslateNs(int ns, int string_id, const char* english)
{
    if (!g_active) {
        AutoInit();
    }
    if (!g_active) {
        return english;
    }

    // 1. Per-game string-table id. TD and RA reuse the same numbers for
    //    completely different labels, so they must never share a table.
    if (ns >= 0 && ns < 2 && string_id >= 0) {
        std::unordered_map<int, std::string>::const_iterator it = g_by_id[ns].find(string_id);
        if (it != g_by_id[ns].end()) {
            return it->second.c_str();
        }
    }

    // 2. English literal (hard-coded UI, INI labels, mod strings).
    if (english && *english) {
        std::unordered_map<std::string, std::string>::const_iterator it = g_by_text.find(english);
        if (it != g_by_text.end()) {
            return it->second.c_str();
        }

        // Line separators in multi-line blocks vary by code path; retry with the
        // canonical form before giving up.
        const std::string normalized = NormalizeKey(english);
        if (normalized != english) {
            it = g_by_text.find(normalized);
            if (it != g_by_text.end()) {
                return it->second.c_str();
            }
        }
        const std::string flattened = FlattenKey(english);
        if (flattened != english) {
            it = g_by_text.find(flattened);
            if (it != g_by_text.end()) {
                return it->second.c_str();
            }
        }
        bool compressed = false;
        for (const char* p = english; *p; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            if (c >= 0x80 || c == 0x1B) {
                compressed = true;
                break;
            }
        }
        if (compressed) {
            // CONQUER.ENG is dipthong-compressed; the tables hold plain English.
            const std::string plain = Undipthong(english);
            it = g_by_text.find(plain);
            if (it != g_by_text.end()) {
                return it->second.c_str();
            }
        }
    }
    return english;
}

const char* Translate(int string_id, const char* english)
{
    return TranslateNs(NS_RA, string_id, english);
}

void SelectFace(int line_height)
{
    if (g_fonts.empty()) {
        g_font_slot = 0;
        return;
    }
    size_t best = 0;
    for (size_t i = 0; i < g_fonts.size(); ++i) {
        if (g_fonts[i].LineHeight() <= line_height) {
            best = i;
        }
    }
    g_font_slot = best;
}

void SelectFont(int legacy_height)
{
    g_legacy_height = legacy_height;
    // Bitmap CJK glyphs look right at roughly 80% of the cell height the Latin
    // .FNT reports, because that figure covers ascent plus descender space the
    // ideographs do not use. The legacy heights seen in the UI are 16 (the
    // 6pt/8pt hires font) and 12-13 (small labels).
    //
    // For the SMALL in-game faces (tooltips, sidebar rows, build buttons;
    // legacy height <= 14) use the FULL Latin height. Shrinking these by one
    // cell made the ideographs thinner and smaller than the surrounding Latin
    // text, which reads as blurry/muddy at 9-12px. Large menu faces (16) keep
    // the old 80%-style reduction because their extra ascent/descender is real.
    const int target = legacy_height >= 15 ? legacy_height - 3 : legacy_height;
    SelectFace(target);
}

void SetFacePx(int line_height)
{
    g_face_px = line_height;
}

int FacePx()
{
    return g_face_px;
}

int LineHeight()
{
    return Active() ? static_cast<int>(CurFont().LineHeight()) : 0;
}

int CellHeight()
{
    return Active() ? static_cast<int>(CurFont().LineHeight()) : 0;
}

unsigned Advance(char32_t codepoint)
{
    return Active() ? static_cast<unsigned>(CurFont().Advance(static_cast<uint32_t>(codepoint))) : 0;
}

// Break a translated string into lines that fit max_width pixels. Western
// words stay intact (break at the last space); CJK breaks between ideographs.
std::string WrapUtf8(const char* utf8, int max_width)
{
    if (!utf8) {
        return std::string();
    }
    if (!Active() || max_width <= 0) {
        return std::string(utf8);
    }
    const char* text = IsAscii(utf8) ? TranslateNs(NS_NONE, -1, utf8) : utf8;
    const std::u32string u = ToU32(text);
    std::u32string out;
    std::u32string line;
    size_t last_space = std::u32string::npos;
    int width = 0;

    for (size_t i = 0; i < u.size(); ++i) {
        const char32_t cp = u[i];
        if (cp == U'\n' || cp == U'\r') {
            out += line;
            out += U'\n';
            line.clear();
            width = 0;
            last_space = std::u32string::npos;
            continue;
        }
        const int cw = static_cast<int>(Advance(cp));
        if (width + cw > max_width && !line.empty()) {
            size_t cut = line.size();
            if (last_space != std::u32string::npos && last_space > 0) {
                cut = last_space;
            }
            out.append(line, 0, cut);
            out += U'\n';

            std::u32string rest = line.substr(cut);
            while (!rest.empty() && rest[0] == U' ') {
                rest.erase(rest.begin());
            }
            line = rest;
            width = 0;
            for (size_t k = 0; k < line.size(); ++k) {
                width += static_cast<int>(Advance(line[k]));
            }
            last_space = std::u32string::npos;
        }
        if (cp == U' ') {
            last_space = line.size();
        }
        line += cp;
        width += cw;
    }
    out += line;
    return ToU8(out);
}

std::u32string TruncateU32(const std::u32string& text, int max_width)
{
    if (!Active() || max_width <= 0) {
        return text;
    }
    std::u32string out;
    int width = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const int cw = static_cast<int>(Advance(text[i]));
        if (width + cw > max_width) {
            break;
        }
        out += text[i];
        width += cw;
    }
    return out;
}

size_t PrevCodepoint(const char* utf8, size_t byte_pos)
{
    if (!utf8 || byte_pos == 0) {
        return 0;
    }
    size_t p = byte_pos - 1;
    while (p > 0 && (static_cast<unsigned char>(utf8[p]) & 0xC0) == 0x80) {
        --p;
    }
    return p;
}

// Strip path and extension, lowercase: matches the bare VQA name that
// VQA_Open / Play_Movie receive.
static std::string NormalizeMovieName(const char* name)
{
    if (!name || !*name) return std::string();
    std::string s(name);
    size_t slash = s.find_last_of("/\\");
    if (slash != std::string::npos) s.erase(0, slash + 1);
    size_t dot = s.find_last_of('.');
    if (dot != std::string::npos) s.erase(dot);
    for (size_t i = 0; i < s.size(); ++i)
        s[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
    return s;
}

// --- Frame-accurate FMV captions -------------------------------------------
bool LoadFmvTable(const std::string& path)
{
    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) return false;
    g_fmvTable.clear();
    g_fmvCurrentMovie.clear();
    g_fmvCurrentText.clear();

    std::string line;
    while (std::getline(fi, line)) {
        if (!line.empty() && line[line.size() - 1] == '\r') line.erase(line.size() - 1);
        if (line.empty() || line[0] == '#') continue;
        std::string field[6];
        std::stringstream ss(line);
        for (int i = 0; i < 6; ++i) {
            if (!std::getline(ss, field[i], '\t')) field[i].clear();
        }
        if (field[0] == "movie") continue;
        const std::string movie = NormalizeMovieName(field[0].c_str());
        if (movie.empty() || field[5].empty()) continue;

        std::string text = field[5];
        for (size_t p = 0; (p = text.find("\\n", p)) != std::string::npos; p += 1) {
            text.replace(p, 2, "\n");
        }
        FrameSubtitle sub;
        sub.start = std::atoi(field[1].c_str());
        sub.end = std::atoi(field[2].c_str());
        sub.text = text;
        if (sub.end <= sub.start) continue;
        g_fmvTable[movie].push_back(sub);
    }
    return !g_fmvTable.empty();
}

bool LoadFmvMovie(const char* vqa_filename)
{
    g_fmvCurrentMovie = NormalizeMovieName(vqa_filename);
    g_fmvCurrentText.clear();
    if (g_fmvCurrentMovie.empty()) return false;
    if (g_fmvTable.find(g_fmvCurrentMovie) != g_fmvTable.end()) return true;
    // A "*" row is a fallback caption for any movie without an exact match.
    // It makes a single test table useful before full per-movie transcription.
    return g_fmvTable.find("*") != g_fmvTable.end();
}

const char* FmvSubtitleAt(int frame)
{
    g_fmvCurrentText.clear();
    if (g_fmvCurrentMovie.empty()) return "";
    std::unordered_map<std::string, std::vector<FrameSubtitle> >::const_iterator it =
        g_fmvTable.find(g_fmvCurrentMovie);
    if (it == g_fmvTable.end()) it = g_fmvTable.find("*");
    if (it == g_fmvTable.end()) return "";
    for (size_t i = 0; i < it->second.size(); ++i) {
        const FrameSubtitle& s = it->second[i];
        if (frame >= s.start && frame < s.end) {
            g_fmvCurrentText = s.text;
            break;
        }
    }
    return g_fmvCurrentText.c_str();
}

const char* FmvCurrentMovie()
{
    return g_fmvCurrentMovie.c_str();
}

size_t FmvMovieCount()
{
    return g_fmvTable.size();
}

void ClearFmvMovie()
{
    g_fmvCurrentMovie.clear();
    g_fmvCurrentText.clear();
}

size_t TableSize()
{
    return g_by_text.size() + g_by_id[0].size() + g_by_id[1].size();
}

size_t GlyphCount()
{
    return Active() ? CurFont().GlyphCount() : 0;
}

size_t MissingGlyphs(const char* utf8)
{
    if (!Active() || !utf8) {
        return 0;
    }
    const std::u32string u = ToU32(utf8);
    size_t missing = 0;
    for (size_t i = 0; i < u.size(); ++i) {
        const uint32_t cp = static_cast<uint32_t>(u[i]);
        if (cp < 0x20 || cp == 0x20) {
            continue;
        }
        if (!CurFont().Find(cp)) {
            ++missing;
        }
    }
    return missing;
}

} // namespace vc_i18n

const char* VC_I18N_Translate(int string_id, const char* english)
{
    return vc_i18n::Translate(string_id, english);
}

const char* VC_I18N_Translate_Ns(int ns, int string_id, const char* english)
{
    return vc_i18n::TranslateNs(ns, string_id, english);
}
