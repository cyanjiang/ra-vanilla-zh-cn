// Compiler-agnostic hook-point discovery for Vanilla-Conquer RA x64 exe.
//
// The old scanner used MSVC/GCC prolog byte patterns. Those patterns were only
// templates for the two compilers we happened to know, so a different
// optimisation level could silently move every patch point. This version uses
// the x64 exception table (.pdata) to enumerate real function boundaries and
// then classifies functions by data references and call relationships. The
// resulting RVA profile is written next to the DLL and consumed at runtime.
#include "universal.h"
#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <vector>

struct Section {
    uint32_t va, vsize, rawOff, rawSize;
    char name[16];
};

struct Func {
    uint32_t b, e;
    std::vector<unsigned char> code;
};

static bool ReadFileAll(const wchar_t* path, std::vector<unsigned char>& buf)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(f, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0) { CloseHandle(f); return false; }
    buf.resize(sz);
    DWORD got = 0;
    BOOL ok = ReadFile(f, buf.data(), sz, &got, nullptr);
    CloseHandle(f);
    return ok && got == sz;
}

static bool IsDataSection(const Section& s)
{
    return !strncmp(s.name, ".data", 5) || !strncmp(s.name, ".rdata", 5);
}

static bool IsTextSection(const Section& s)
{
    return !strncmp(s.name, ".text", 5);
}

static uint32_t RvaToOff(const std::vector<Section>& secs, uint32_t rva,
                         const std::vector<unsigned char>& d)
{
    for (const auto& s : secs) {
        uint32_t span = s.vsize > s.rawSize ? s.vsize : s.rawSize;
        if (rva >= s.va && rva < s.va + span) {
            uint32_t off = s.rawOff + (rva - s.va);
            return off < d.size() ? off : 0;
        }
    }
    return 0;
}

static uint32_t OffToRva(const std::vector<Section>& secs, size_t off)
{
    for (const auto& s : secs) {
        if (off >= s.rawOff && off < s.rawOff + s.rawSize)
            return s.va + static_cast<uint32_t>(off - s.rawOff);
    }
    return 0;
}

static size_t FindDataSig(const std::vector<unsigned char>& d,
                          const std::vector<Section>& secs,
                          const unsigned char* sig, size_t sigLen)
{
    for (const auto& s : secs) {
        if (!IsDataSection(s)) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + sigLen <= end; ++i)
            if (!memcmp(&d[i], sig, sigLen)) return i;
    }
    return 0;
}

static size_t FindFontGlobals(const std::vector<unsigned char>& d,
                              const std::vector<Section>& secs,
                              uint32_t xlatRva)
{
    // FontHeight and FontWidth are two adjacent bytes initialised to 8.
    // The first byte is FontHeight (FONTINFOMAXHEIGHT offset 4 in the font
    // info block), the second is FontWidth (offset 5). Older scanners treated
    // this pair as the width table and were off by one.
    static const unsigned char sig[] = { 8, 8, 0, 0, 0, 0, 0, 0 };
    size_t best = 0;
    int64_t bestDist = INT64_MAX;
    for (const auto& s : secs) {
        if (!IsDataSection(s)) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + sizeof(sig) <= end; ++i) {
            if (memcmp(&d[i], sig, sizeof(sig))) continue;
            uint32_t rva = OffToRva(secs, i);
            int64_t dist = std::llabs((int64_t)rva - (int64_t)xlatRva);
            if (!best || dist < bestDist) { best = i; bestDist = dist; }
        }
    }
    return best;
}

static size_t SigInText(const std::vector<unsigned char>& d,
                        const std::vector<Section>& secs,
                        const unsigned char* sig, size_t sigLen)
{
    for (const auto& s : secs) {
        if (!IsTextSection(s)) continue;
        size_t begin = s.rawOff, end = begin + s.rawSize;
        if (end > d.size()) end = d.size();
        for (size_t i = begin; i + sigLen <= end; ++i)
            if (!memcmp(&d[i], sig, sigLen)) return i;
    }
    return 0;
}

// x86-64 instruction length decoder. It only needs to be good enough to walk
// prologs and find RIP-relative operands; it is not a full disassembler.
static int InsLen(const unsigned char* p, size_t avail)
{
    size_t i = 0;
    while (i < avail) {
        unsigned char b = p[i];
        if (b == 0x66 || b == 0x67 || b == 0xf0 || b == 0xf2 || b == 0xf3 ||
            b == 0x2e || b == 0x36 || b == 0x3e || b == 0x26 || b == 0x64 || b == 0x65) { ++i; continue; }
        if ((b & 0xf0) == 0x40) { ++i; continue; }
        break;
    }
    if (i >= avail) return 1;
    unsigned char op = p[i++];
    if (op == 0x0f) {
        if (i >= avail) return (int)i;
        unsigned char op2 = p[i++];
        if (op2 >= 0x80) {
            unsigned char modrm = i < avail ? p[i++] : 0;
            int mod = modrm >> 6, rm = modrm & 7;
            int disp = 0;
            if (mod == 1) disp = 1;
            else if (mod == 2) disp = 4;
            else if (mod == 0 && rm == 5) disp = 4;
            if (mod != 3 && rm == 4 && i < avail) ++i; // SIB
            return (int)(i + disp);
        }
        return (int)i;
    }
    int modrmNeeded = 0;
    if (op <= 0x3f) modrmNeeded = 1;
    else if (op >= 0x50 && op <= 0x5f) modrmNeeded = 0;
    else if (op == 0x68 || op == 0x6a) return (int)(i + (op == 0x68 ? 4 : 1));
    else if (op >= 0x70 && op <= 0x7f) return (int)(i + 1);
    else if (op == 0x90 || op == 0x91 || op == 0x98 || op == 0x99) modrmNeeded = 0;
    else if (op >= 0xa0 && op <= 0xa3) return (int)(i + 8);
    else if (op >= 0xa4 && op <= 0xa7) modrmNeeded = 0;
    else if (op >= 0xb0 && op <= 0xb7) return (int)(i + 1);
    else if (op >= 0xb8 && op <= 0xbf) return (int)(i + 8);
    else if (op == 0xc2 || op == 0xc3 || op == 0xcc) modrmNeeded = 0;
    else modrmNeeded = 1;

    if (!modrmNeeded) return (int)i;
    if (i >= avail) return (int)i;
    unsigned char modrm = p[i++];
    int mod = modrm >> 6, rm = modrm & 7;
    int disp = 0;
    if (mod == 1) disp = 1;
    else if (mod == 2) disp = 4;
    else if (mod == 0 && rm == 5) disp = 4;
    if (mod != 3 && rm == 4 && i < avail) {
        unsigned char sib = p[i++];
        if (mod == 0 && (sib & 7) == 5) disp = 4;
    }
    i += disp;
    if (op == 0x69 || op == 0x6b || op == 0xc1 || op == 0xd1 || op == 0x83 || op == 0x81)
        i += (op == 0x6b || op == 0x83 ? 1 : 4);
    return (int)i < 1 ? 1 : (int)i;
}

static bool EndsWithTerminator(const std::vector<unsigned char>& code)
{
    size_t n = code.size();
    if (!n) return false;
    if (code[n - 1] == 0xc3) return true;                    // ret
    if (n >= 3 && code[n - 3] == 0xc2) return true;          // ret imm16
    if (n >= 2 && code[n - 2] == 0xeb) return true;          // jmp rel8
    if (n >= 5 && code[n - 5] == 0xe9) return true;          // jmp rel32
    if (n >= 2 && code[n - 2] == 0xff && (code[n - 1] & 0x38) == 0x20) return true;
    return false;
}

static std::vector<Func> BuildFunctions(const std::vector<unsigned char>& d,
                                        const std::vector<Section>& secs,
                                        uint32_t pdataRva, uint32_t pdataSize)
{
    std::vector<Func> funcs;
    uint32_t off = RvaToOff(secs, pdataRva, d);
    if (!off) return funcs;
    auto makeCode = [&](uint32_t b, uint32_t e) {
        std::vector<unsigned char> code;
        uint32_t o = RvaToOff(secs, b, d);
        if (!o) return code;
        uint32_t n = e - b;
        if (o + n > d.size()) n = static_cast<uint32_t>(d.size() - o);
        code.assign(d.begin() + o, d.begin() + o + n);
        return code;
    };
    for (uint32_t i = 0; i + 12 <= pdataSize; i += 12) {
        uint32_t b, e, u;
        memcpy(&b, &d[off + i], 4);
        memcpy(&e, &d[off + i + 4], 4);
        memcpy(&u, &d[off + i + 8], 4);
        (void)u;
        if (b == 0 && e == 0) break;
        if (e <= b || e - b > 0x40000) continue;
        if (!funcs.empty() && b >= funcs.back().e && b - funcs.back().e <= 16
            && !EndsWithTerminator(funcs.back().code)) {
            funcs.back().e = e;
            funcs.back().code = makeCode(funcs.back().b, e);
        } else {
            Func f = {}; f.b = b; f.e = e; f.code = makeCode(b, e);
            if (!f.code.empty()) funcs.push_back(f);
        }
    }
    return funcs;
}

static bool HasBytes(const std::vector<unsigned char>& code,
                     const unsigned char* sig, size_t n, size_t limit)
{
    if (code.size() < n) return false;
    size_t end = std::min(code.size(), limit);
    if (end < n) end = code.size();
    for (size_t i = 0; i + n <= end; ++i)
        if (!memcmp(&code[i], sig, n)) return true;
    return false;
}

// lea r64, [rcx+0xb8] -- VQAConfig::DrawerCallback lives at +0xb8.
// The ModRM byte differs between compilers, so mask it out.
static bool HasLeaConfigCallback(const std::vector<unsigned char>& code)
{
    for (size_t i = 0; i + 6 <= code.size(); ++i)
        if (code[i] == 0x8d && code[i + 2] == 0xb8 && code[i + 3] == 0
            && code[i + 4] == 0 && code[i + 5] == 0)
            return true;
    return false;
}

static int CountPushes(const std::vector<unsigned char>& code)
{
    int n = 0, steps = 0;
    size_t off = 0;
    while (off < code.size() && steps++ < 12) {
        const unsigned char* p = &code[off];
        if ((p[0] >= 0x50 && p[0] <= 0x57) ||
            (p[0] == 0x41 && off + 1 < code.size() && p[1] >= 0x50 && p[1] <= 0x57)) ++n;
        int len = InsLen(p, code.size() - off);
        if (len < 1) len = 1;
        off += len;
    }
    return n;
}

static int PrologScore(const std::vector<unsigned char>& code)
{
    int score = 0, steps = 0;
    size_t off = 0;
    while (off < code.size() && steps++ < 10) {
        const unsigned char* p = &code[off];
        if ((p[0] >= 0x50 && p[0] <= 0x57) ||
            (p[0] == 0x41 && off + 1 < code.size() && p[1] >= 0x50 && p[1] <= 0x57))
            score += 1;
        else if ((p[0] == 0x48 && p[1] == 0x83 && p[2] == 0xec) ||
                 (p[0] == 0x48 && p[1] == 0x81 && p[2] == 0xec))
            score += 2;
        else if (p[0] == 0x48 && p[1] == 0x89 && off + 4 < code.size()
                 && (p[2] & 0xc7) == 0x44 && p[3] == 0x24)
            score += 1;
        int len = InsLen(p, code.size() - off);
        if (len < 1) len = 1;
        off += len;
    }
    return score;
}

// Scan instruction bytes for RIP-relative operands into [lo,hi).
static bool RipRefs(const Func& f, uint32_t lo, uint32_t hi)
{
    size_t off = 0;
    while (off < f.code.size()) {
        const unsigned char* p = &f.code[off];
        int len = InsLen(p, f.code.size() - off);
        if (len < 2) { ++off; continue; }
        for (int k = 1; k + 5 <= len; ++k) {
            unsigned char modrm = p[k];
            if ((modrm >> 6) != 0 || (modrm & 7) != 5) continue;
            int32_t disp = 0;
            memcpy(&disp, p + k + 1, 4);
            int64_t target = (int64_t)f.b + (int64_t)off + (k + 1 + 4) + disp;
            if (target >= lo && target < hi) return true;
        }
        off += len;
    }
    return false;
}

// The two font globals are adjacent bytes initialised to 8. Compilers do not
// agree on their order, so use RIP-reference density: FontHeight is read all
// over the UI code, FontWidth only inside the font helpers.
static int CountRipRefs(const std::vector<Func>& funcs, uint32_t target)
{
    int count = 0;
    for (const auto& f : funcs) {
        size_t off = 0;
        while (off < f.code.size()) {
            const unsigned char* p = &f.code[off];
            int len = InsLen(p, f.code.size() - off);
            if (len >= 2) {
                for (int k = 1; k + 5 <= len; ++k) {
                    unsigned char modrm = p[k];
                    if ((modrm >> 6) != 0 || (modrm & 7) != 5) continue;
                    int32_t disp = 0;
                    memcpy(&disp, p + k + 1, 4);
                    int64_t rva = (int64_t)f.b + (int64_t)off + (k + 1 + 4) + disp;
                    if (rva == target) ++count;
                }
            }
            off += (len > 0 ? len : 1);
        }
    }
    return count;
}

static int FindRipDispOffset(const Func& f, int minOffset)
{
    size_t off = 0;
    while (off < f.code.size()) {
        const unsigned char* p = &f.code[off];
        int len = InsLen(p, f.code.size() - off);
        if (len >= 2) {
            for (int k = 1; k + 5 <= len; ++k) {
                unsigned char modrm = p[k];
                if ((modrm >> 6) == 0 && (modrm & 7) == 5 && (int)off >= minOffset)
                    return (int)off;
            }
        }
        off += (len > 0 ? len : 1);
    }
    return -1;
}

static int PatchSize(const Func& f, int minimum = 14)
{
    size_t off = 0;
    int total = 0;
    while (off < f.code.size() && total < minimum) {
        int len = InsLen(&f.code[off], f.code.size() - off);
        if (len < 1) len = 1;
        off += len;
        total += len;
    }
    return (total >= minimum && total <= 64) ? total : 0;
}

struct Cand {
    const Func* f;
    int pushes;
    int prolog;
    int callers;
    bool xlat;
};

static const Cand* Pick(const std::vector<Cand>& v)
{
    return v.empty() ? nullptr : &v.front();
}

bool AdaptExe(const wchar_t* exePath, UniversalProfile& out)
{
    std::vector<unsigned char> d;
    if (!ReadFileAll(exePath, d) || d.size() < 0x200) return false;
    if (d[0] != 'M' || d[1] != 'Z') return false;
    uint32_t peOff = 0; memcpy(&peOff, &d[0x3c], 4);
    if (peOff + 24 > d.size()) return false;
    if (memcmp(&d[peOff], "PE\0\0", 4)) return false;
    uint16_t machine = 0; memcpy(&machine, &d[peOff + 4], 2);
    if (machine != 0x8664) return false;

    uint32_t ts = 0; memcpy(&ts, &d[peOff + 8], 4);
    uint16_t nsec = 0; memcpy(&nsec, &d[peOff + 6], 2);
    uint16_t optsz = 0; memcpy(&optsz, &d[peOff + 20], 2);
    uint32_t img = 0; memcpy(&img, &d[peOff + 24 + 56], 4);
    uint64_t base = 0; memcpy(&base, &d[peOff + 24 + 24], 8);

    std::vector<Section> secs;
    uint32_t so = peOff + 24 + optsz;
    for (uint16_t i = 0; i < nsec; ++i) {
        size_t o = so + (size_t)40 * i;
        if (o + 40 > d.size()) break;
        Section s = {};
        memcpy(s.name, &d[o], 8); s.name[7] = 0;
        memcpy(&s.vsize,  &d[o + 8], 4);
        memcpy(&s.va,     &d[o + 12], 4);
        memcpy(&s.rawSize,&d[o + 16], 4);
        memcpy(&s.rawOff, &d[o + 20], 4);
        secs.push_back(s);
    }

    uint32_t pdataRva = 0, pdataSize = 0;
    // NumberOfRvaAndSizes is a DWORD at optional-header offset 108 (PE32+);
    // the exception table is data directory 3 at offset 112.
    uint32_t nrva = 0; memcpy(&nrva, &d[peOff + 24 + 108], 4);
    if (nrva > 3) {
        size_t dd = peOff + 24 + 112 + 3 * 8;
        if (dd + 8 <= d.size()) {
            memcpy(&pdataRva, &d[dd], 4);
            memcpy(&pdataSize, &d[dd + 4], 4);
        }
    }

    // 1) compiler-invariant data signatures
    unsigned char xlatSig[20];
    for (int i = 0; i < 16; ++i) xlatSig[i] = static_cast<unsigned char>(i);
    xlatSig[16] = 1; xlatSig[17] = xlatSig[18] = xlatSig[19] = 0;
    size_t xlatOff = FindDataSig(d, secs, xlatSig, sizeof(xlatSig));
    if (!xlatOff) return false;
    uint32_t xlatRva = OffToRva(secs, xlatOff);
    size_t fontOff = FindFontGlobals(d, secs, xlatRva);
    if (!fontOff) return false;
    uint32_t fontPairRva = OffToRva(secs, fontOff);

    std::vector<Func> funcs = BuildFunctions(d, secs, pdataRva, pdataSize);
    int refs0 = CountRipRefs(funcs, fontPairRva);
    int refs1 = CountRipRefs(funcs, fontPairRva + 1);
    uint32_t fontRva = (refs1 > refs0) ? fontPairRva + 1 : fontPairRva;

    // Build caller counts from direct relative calls.
    std::vector<uint32_t> targets;
    targets.reserve(funcs.size() * 2);
    for (const auto& f : funcs) {
        size_t off = 0;
        while (off + 5 <= f.code.size()) {
            const unsigned char* p = &f.code[off];
            if (p[0] == 0xe8) {
                int32_t disp = 0;
                memcpy(&disp, p + 1, 4);
                targets.push_back((uint32_t)((int64_t)f.b + (int64_t)off + 5 + disp));
            }
            int len = InsLen(p, f.code.size() - off);
            off += (len > 0 ? len : 1);
        }
    }
    std::sort(targets.begin(), targets.end());

    std::vector<Cand> cands;
    cands.reserve(funcs.size());
    for (const auto& f : funcs) {
        Cand c = {};
        c.f = &f;
        c.pushes = CountPushes(f.code);
        c.prolog = PrologScore(f.code);
        c.xlat = RipRefs(f, xlatRva, xlatRva + 0x110);
        uint32_t callTarget = f.b;
        c.callers = (int)(std::upper_bound(targets.begin(), targets.end(), callTarget)
                          - std::lower_bound(targets.begin(), targets.end(), callTarget));
        cands.push_back(c);
    }

    // 2) Buffer_Print: references the colour palette, large prolog-heavy body.
    std::vector<Cand> bpC;
    for (const auto& c : cands)
        if (c.xlat && c.f->e - c.f->b >= 400 && c.f->e - c.f->b <= 3000
            && c.pushes >= 5 && c.callers <= 8) bpC.push_back(c);
    std::sort(bpC.begin(), bpC.end(), [](const Cand& a, const Cand& b) {
        if (a.pushes != b.pushes) return a.pushes > b.pushes;
        if (a.prolog != b.prolog) return a.prolog > b.prolog;
        return a.callers < b.callers;
    });
    const Cand* bp = Pick(bpC);

    // 3) String_Pixel_Width: null check + first byte read, many callers.
    static const unsigned char nullCheck[] = { 0x48, 0x85, 0xc9 };
    static const unsigned char firstByte[] = { 0x0f, 0xb6, 0x01 };
    std::vector<Cand> swC;
    for (const auto& c : cands) {
        uint32_t sz = c.f->e - c.f->b;
        if (sz < 24 || sz > 400 || c.callers < 2 || c.xlat) continue;
        if (HasBytes(c.f->code, nullCheck, sizeof(nullCheck), 0x60)
            && HasBytes(c.f->code, firstByte, sizeof(firstByte), 0x60))
            swC.push_back(c);
    }
    std::sort(swC.begin(), swC.end(), [](const Cand& a, const Cand& b) {
        if (a.callers != b.callers) return a.callers > b.callers;
        return (a.f->e - a.f->b) < (b.f->e - b.f->b);
    });
    const Cand* sw = Pick(swC);

    // 4) ProgEnd: sub rsp,0x28 + test dl,dl near entry.
    static const unsigned char peStack[] = { 0x48, 0x83, 0xec, 0x28 };
    static const unsigned char peTest[]  = { 0x84, 0xd2 };
    const Cand* pe = nullptr;
    for (const auto& c : cands) {
        if (c.f->e - c.f->b > 600) continue;
        if (HasBytes(c.f->code, peStack, sizeof(peStack), 0x40)
            && HasBytes(c.f->code, peTest, sizeof(peTest), 0x40)) { pe = &c; break; }
    }

    // 5) ForceCD: cmp ecx,-2 near entry.
    static const unsigned char cdCmp[] = { 0x83, 0xf9, 0xfe };
    const Cand* cd = nullptr;
    for (const auto& c : cands) {
        if (c.f->e - c.f->b <= 400 && HasBytes(c.f->code, cdCmp, sizeof(cdCmp), 0x40)) {
            cd = &c; break;
        }
    }

    // 6) VQA cutscene hooks. These are found from compiler-invariant semantics,
    //    not from a prolog byte template:
    //      VQA_Open : lea reg,[rcx+0xb8] (DrawerCallback) + mov edx,3
    //      VQA_Play : mov edx,0x80 + read [owner+0x10] then [+0x6c0]
    static const unsigned char vqaOpenArg3[] = { 0xba, 0x03, 0x00, 0x00, 0x00 };
    static const unsigned char vqaPlayArg80[] = { 0xba, 0x80, 0x00, 0x00, 0x00 };
    static const unsigned char vqaPlayFlags[] = { 0xc0, 0x06, 0x00, 0x00 };
    const Func* vqaOpen = nullptr;
    const Func* vqaPlay = nullptr;
    for (const auto& c : cands) {
        uint32_t sz = c.f->e - c.f->b;
        if (!vqaOpen && sz <= 5000 && HasLeaConfigCallback(c.f->code)
            && HasBytes(c.f->code, vqaOpenArg3, sizeof(vqaOpenArg3), 0x100))
            vqaOpen = c.f;
        if (!vqaPlay && sz <= 4000
            && HasBytes(c.f->code, vqaPlayArg80, sizeof(vqaPlayArg80), 0x100)
            && HasBytes(c.f->code, vqaPlayFlags, sizeof(vqaPlayFlags), sz))
            vqaPlay = c.f;
    }

    memset(&out, 0, sizeof(out));
    out.ts = ts; out.img = img; out.imageBase = base;
    out.ColorXlat = xlatRva;
    out.FontHeight = fontRva;
    out.FontWidth = (fontRva == fontPairRva) ? fontPairRva + 1 : fontPairRva;

    if (bp) {
        out.BufferPrint = bp->f->b;
        out.bpPatch = PatchSize(*bp->f);
    }
    if (sw) {
        out.StringPixelWidth = sw->f->b;
        out.swPatch = PatchSize(*sw->f);
        int rip = FindRipDispOffset(*sw->f, 12);
        if (rip >= 12 && out.swPatch > rip) out.swRipDisp = rip;
        else out.swRipDisp = -1;
    }
    if (pe) out.ProgEnd = pe->f->b;
    if (cd) out.ForceCD = cd->f->b;
    if (vqaOpen) {
        out.VQAOpen = vqaOpen->b;
        out.vqaOpenPatch = PatchSize(*vqaOpen);
    }
    if (vqaPlay) {
        out.VQAPlay = vqaPlay->b;
        out.vqaPlayPatch = PatchSize(*vqaPlay);
    }

    return out.BufferPrint && out.StringPixelWidth && out.ColorXlat
           && out.bpPatch >= 14 && out.swPatch >= 14;
}

// Write a profile file in the DLL's key=value format.
bool WriteProfileFile(const wchar_t* dir, const UniversalProfile& p)
{
    wchar_t path[MAX_PATH];
    swprintf_s(path, MAX_PATH, L"%s\\vc_hooks_%08x_%08x.txt", dir, p.ts, p.img);
    FILE* f = _wfopen(path, L"w");
    if (!f) return false;
    fwprintf(f, L"# auto-generated by launcher (dynamic .pdata scanner)\n");
    fwprintf(f, L"# ts=%08x img=%08x\n", p.ts, p.img);
    fwprintf(f, L"ColorXlat=0x%08x\n", p.ColorXlat);
    fwprintf(f, L"FontHeight=0x%08x\n", p.FontHeight);
    fwprintf(f, L"BufferPrint=0x%08x\n", p.BufferPrint);
    fwprintf(f, L"bpPatchSize=%d\n", p.bpPatch >= 14 ? p.bpPatch : 19);
    if (p.StringPixelWidth) {
        fwprintf(f, L"StringPixelWidth=0x%08x\n", p.StringPixelWidth);
        fwprintf(f, L"swPatchSize=%d\n", p.swPatch >= 14 ? p.swPatch : 19);
        fwprintf(f, L"swRipDisp=%d\n", p.swRipDisp);
    }
    if (p.ForceCD)  fwprintf(f, L"ForceCD=0x%08x\n", p.ForceCD);
    if (p.ProgEnd)  fwprintf(f, L"ProgEnd=0x%08x\n", p.ProgEnd);
    if (p.VQAOpen) {
        fwprintf(f, L"VQAOpen=0x%08x\n", p.VQAOpen);
        fwprintf(f, L"VQAOpenPatch=%d\n", p.vqaOpenPatch);
    }
    if (p.VQAPlay) {
        fwprintf(f, L"VQAPlay=0x%08x\n", p.VQAPlay);
        fwprintf(f, L"VQAPlayPatch=%d\n", p.vqaPlayPatch);
    }
    fclose(f);
    return true;
}
