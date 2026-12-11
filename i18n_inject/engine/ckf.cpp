// Vanilla-Conquer optional CJK localisation layer -- .ckf bitmap font reader.
// See ckf.h for the format description and third-party notices.

#include "ckf.h"

#include <algorithm>
#include <fstream>

namespace vc_i18n {

namespace {

uint16_t ReadLE16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadLE32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
           | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

// Minimal LZ4 block decoder. Matches can reference already-decoded output,
// including bytes from previous blocks (linked-block frames are supported).
bool LZ4Block(const uint8_t* ip, size_t size, std::vector<uint8_t>& out)
{
    size_t i = 0;
    while (i < size) {
        const uint8_t token = ip[i++];

        size_t literals = token >> 4;
        if (literals == 15) {
            while (i < size) {
                const uint8_t v = ip[i++];
                literals += v;
                if (v != 255) {
                    break;
                }
            }
        }
        if (literals > size - i) {
            return false;
        }
        out.insert(out.end(), ip + i, ip + i + literals);
        i += literals;
        if (i >= size) {
            break; // last sequence has literals only
        }

        if (i + 2 > size) {
            return false;
        }
        const size_t offset = static_cast<size_t>(ip[i]) | (static_cast<size_t>(ip[i + 1]) << 8);
        i += 2;
        if (offset == 0 || offset > out.size()) {
            return false;
        }

        size_t match = token & 0x0F;
        if (match == 15) {
            while (i < size) {
                const uint8_t v = ip[i++];
                match += v;
                if (v != 255) {
                    break;
                }
            }
        }
        match += 4;

        const size_t start = out.size() - offset;
        out.reserve(out.size() + match);
        for (size_t n = 0; n < match; ++n) {
            out.push_back(out[start + n]); // byte-wise copy handles overlapping matches
        }
    }
    return true;
}

// Minimal LZ4 frame decoder (magic 0x184D2204). Only the features emitted by
// ckfont's lz4xx compressor are needed; content checksums are ignored.
bool LZ4Frame(const uint8_t* src, size_t size, std::vector<uint8_t>& out)
{
    if (size < 7 || ReadLE32(src) != 0x184D2204u) {
        return false;
    }
    const uint8_t flg = src[4];
    if ((flg >> 6) != 1) { // version must be 01
        return false;
    }

    size_t pos = 6; // magic + FLG + BD
    if (flg & 0x08) { // content size present
        pos += 8;
    }
    if (flg & 0x01) { // dictionary id present
        pos += 4;
    }
    ++pos; // header checksum
    if (pos > size) {
        return false;
    }

    out.clear();
    while (pos + 4 <= size) {
        const uint32_t raw = ReadLE32(src + pos);
        pos += 4;
        if (raw == 0) { // end mark
            return !out.empty();
        }
        const bool uncompressed = (raw & 0x80000000u) != 0;
        const size_t block = raw & 0x7FFFFFFFu;
        if (block > size - pos) {
            return false;
        }
        if (uncompressed) {
            out.insert(out.end(), src + pos, src + pos + block);
        } else if (!LZ4Block(src + pos, block, out)) {
            return false;
        }
        pos += block;
    }
    return false;
}

} // namespace

CKFFont::CKFFont()
    : valid_(false),
      flag_(0),
      line_height_(0),
      max_width_(0),
      spacing_x_(0),
      transparent_(0),
      count_(0),
      data_offset_(0)
{
    fallback_.pos = 0;
    fallback_.width = 0;
    fallback_.height = 0;
    fallback_.xadvance = 0;
    fallback_.xoffset = 0;
    fallback_.yoffset = 0;
}

bool CKFFont::Load(const std::string& path)
{
    valid_ = false;
    body_.clear();
    glyphs_.clear();

    std::ifstream fi(path.c_str(), std::ios::binary);
    if (!fi) {
        return false;
    }
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(fi)), std::istreambuf_iterator<char>());
    if (file.size() < 24 || file[0] != 'C' || file[1] != 'K' || file[2] != 'F') {
        return false;
    }

    if (file[3] != 0) {
        if (!LZ4Frame(file.data() + 4, file.size() - 4, body_)) {
            return false;
        }
    } else {
        body_.assign(file.begin() + 4, file.end());
    }

    if (body_.size() < 20) {
        return false;
    }
    const uint8_t* b = body_.data();
    flag_ = b[4];
    count_ = ReadLE16(b + 6);
    line_height_ = b[8];
    max_width_ = b[9];
    spacing_x_ = b[10];
    transparent_ = ReadLE32(b + 12);

    const size_t table_end = 20u + static_cast<size_t>(count_) * 16u;
    if (table_end > body_.size() || count_ == 0 || line_height_ == 0) {
        return false;
    }
    data_offset_ = table_end;
    const size_t data_size = body_.size() - data_offset_;
    const int bpp = (flag_ & 1) ? 4 : 3;

    glyphs_.reserve(count_);
    for (uint16_t i = 0; i < count_; ++i) {
        const uint8_t* c = b + 20u + static_cast<size_t>(i) * 16u;
        Glyph g;
        g.pos = ReadLE32(c + 4);
        g.width = c[8];
        g.height = c[9];
        g.xadvance = c[10];
        g.xoffset = static_cast<int8_t>(c[11]);
        g.yoffset = static_cast<int8_t>(c[12]);

        const size_t need = static_cast<size_t>(g.pos) + static_cast<size_t>(g.width) * g.height * bpp;
        if (need > data_size) {
            return false; // corrupt / truncated glyph data
        }
        glyphs_[ReadLE32(c)] = g;
    }

    valid_ = true;
    return true;
}

const Glyph* CKFFont::Find(uint32_t codepoint) const
{
    if (!valid_) {
        return 0;
    }
    std::unordered_map<uint32_t, Glyph>::const_iterator it = glyphs_.find(codepoint);
    return it == glyphs_.end() ? 0 : &it->second;
}

bool CKFFont::Sample(const Glyph& g, int x, int y, uint8_t& intensity) const
{
    if (x < 0 || y < 0 || x >= g.width || y >= g.height) {
        return false;
    }
    const int bpp = (flag_ & 1) ? 4 : 3;
    const size_t idx = data_offset_ + g.pos + (static_cast<size_t>(y) * g.width + x) * bpp;
    if (idx + bpp > body_.size()) {
        return false;
    }
    const uint8_t* p = body_.data() + idx;
    uint8_t a, r, gr, bl;
    if (bpp == 4) {
        a = p[0];
        r = p[1];
        gr = p[2];
        bl = p[3];
    } else {
        a = 255;
        r = p[0];
        gr = p[1];
        bl = p[2];
    }
    const uint32_t px = (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16)
                        | (static_cast<uint32_t>(gr) << 8) | bl;
    if (px == transparent_) {
        return false;
    }
    intensity = (bpp == 4) ? a : static_cast<uint8_t>((r * 77 + gr * 150 + bl * 29) >> 8);
    return true;
}

int CKFFont::Advance(uint32_t codepoint) const
{
    if (codepoint == '\n' || codepoint == '\r') {
        return 0;
    }
    const Glyph* g = Find(codepoint);
    const int base = g ? g->xadvance : std::max<int>(line_height_ / 2, 2);
    return base + spacing_x_;
}

} // namespace vc_i18n
