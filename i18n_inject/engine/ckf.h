// Vanilla-Conquer optional CJK localisation layer -- .ckf bitmap font reader.
//
// The .ckf container format is defined by ChenKe404/ckfont (MIT), used by the
// SUN_I18N project for Tiberian Sun. This is an independent, dependency-free
// reader of that format (including the LZ4 frame compression used by the
// released font files). It deliberately does NOT link ckfont: Vanilla-Conquer
// is C++11 and cross platform, while ckfont requires C++17 and Lz4++.
//
// Layout (little endian, natural alignment, no packing):
//   "CKF" | uint8 compressed | [LZ4 frame] | Header(20) | Char(16)*count | pixels
//
// Header offsets: 0 lang[4], 4 flag, 6 count:u16, 8 lineHeight, 9 maxWidth,
//                 10 spacingX, 12 transparent:u32, 16 padding[4].
// Char offsets:   0 code:u32, 4 pos:u32, 8 width, 9 height, 10 xadvance,
//                 11 xoffset:i8, 12 yoffset:i8, 13..15 padding.
// Pixels: 3 bytes/px RGB when flag bit0 clear, else 4 bytes/px ARGB.

#ifndef VC_I18N_CKF_H
#define VC_I18N_CKF_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace vc_i18n {

struct Glyph
{
    uint32_t pos;
    uint8_t width;
    uint8_t height;
    uint8_t xadvance;
    int8_t xoffset;
    int8_t yoffset;
};

class CKFFont
{
public:
    bool Load(const std::string& path);
    bool Valid() const
    {
        return valid_;
    }

    const Glyph* Find(uint32_t codepoint) const;

    // Returns false when the pixel is the font's transparent colour.
    // Otherwise intensity is the luminance (or alpha for 32bpp) in 0..255.
    bool Sample(const Glyph& g, int x, int y, uint8_t& intensity) const;

    uint8_t LineHeight() const
    {
        return line_height_;
    }
    uint8_t SpacingX() const
    {
        return spacing_x_;
    }
    size_t GlyphCount() const
    {
        return glyphs_.size();
    }

    // Horizontal advance for a codepoint, including the font's spacing.
    int Advance(uint32_t codepoint) const;

private:
    bool valid_;
    uint8_t flag_;
    uint8_t line_height_;
    uint8_t max_width_;
    uint8_t spacing_x_;
    uint32_t transparent_;
    uint16_t count_;
    size_t data_offset_;
    std::vector<uint8_t> body_;
    std::unordered_map<uint32_t, Glyph> glyphs_;
    Glyph fallback_;

public:
    CKFFont();
};

} // namespace vc_i18n

#endif // VC_I18N_CKF_H
