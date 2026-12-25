// Rebuilds the decoded MvC2 stages from the player's own game (2026-12-17): a <id>.recipe in the payload + bin\mvsc2 inside
// nativeDX11x64\arc\pc\game_50.arc -> party_stages\custom\<id>\*. The format is described in src\tools\stagerecipe.py,
// whose rebuild() does the same in Python. Nothing of the game is changed; game_50.arc is only read.
// (2026-12-17) Also built for Linux / the Steam Deck (installer_linux.cpp, with MVC2_PORTABLE): the Windows-only parts
// (files, WIC pictures) have portable twins below; paths stay std::wstring with '\' and become UTF-8 '/' paths there.
// (2026-12-18) Also the arcade (CPS2) stages: a "CPR2" recipe + the game's own ROM package bin\<set> in game_NN.arc
// (Cps2Picture; format and reference: src\tools\cps2recipe.py). Open() loads whichever game data a recipe needs.
#pragma once
#if defined(_WIN32) && !defined(MVC2_PORTABLE)
#define MVC2_WIN 1
#include <windows.h>
#include <wincodec.h>
#else
#define MVC2_WIN 0
#include <cwchar>
#include "png.h"
struct IWICImagingFactory;   // (not used off Windows: png.h writes the pictures)
#endif
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cctype>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace rebuild {
using Bytes = std::vector<uint8_t>;

#if !MVC2_WIN
// UTF-8 <-> wide (wchar_t = UTF-32 there). Utf8ToWide is strict: false on a bad sequence.
inline bool Utf8ToWide(const uint8_t* p, size_t n, std::wstring& out) {
    out.clear();
    for (size_t i = 0; i < n;) {
        const uint8_t c = p[i];
        const int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0 || i + size_t(k) >= n) return false;
        uint32_t v = k == 0 ? c : k == 1 ? c & 0x1F : k == 2 ? c & 0x0F : c & 0x07;
        for (int j = 1; j <= k; j++) { if ((p[i + size_t(j)] & 0xC0) != 0x80) return false; v = v << 6 | (p[i + size_t(j)] & 0x3F); }
        if ((k == 1 && v < 0x80) || (k == 2 && v < 0x800) || (k == 3 && (v < 0x10000 || v > 0x10FFFF)) || (v >= 0xD800 && v < 0xE000)) return false;
        out += wchar_t(v);
        i += size_t(k) + 1;
    }
    return true;
}
inline std::string WideToUtf8(const std::wstring& w) {
    std::string s;
    for (wchar_t wc : w) {
        const uint32_t v = uint32_t(wc);
        if (v < 0x80) s += char(v);
        else if (v < 0x800) { s += char(0xC0 | v >> 6); s += char(0x80 | (v & 0x3F)); }
        else if (v < 0x10000) { s += char(0xE0 | v >> 12); s += char(0x80 | (v >> 6 & 0x3F)); s += char(0x80 | (v & 0x3F)); }
        else { s += char(0xF0 | v >> 18); s += char(0x80 | (v >> 12 & 0x3F)); s += char(0x80 | (v >> 6 & 0x3F)); s += char(0x80 | (v & 0x3F)); }
    }
    return s;
}
// A path as the system wants it: UTF-8 with '/'.
inline std::string SysPath(const std::wstring& w) {
    std::string s = WideToUtf8(w);
    for (char& c : s) if (c == '\\') c = '/';
    return s;
}
#endif

// ---- inflate (zlib stream), after Mark Adler's "puff" (as src\party\colfont.cpp)
struct In { const uint8_t* src; size_t len, pos; uint32_t bitbuf; int bitcnt; Bytes* out; bool bad; };
inline int Bits(In& s, int need) {
    uint32_t v = s.bitbuf;
    while (s.bitcnt < need) {
        if (s.pos >= s.len) { s.bad = true; return 0; }
        v |= uint32_t(s.src[s.pos++]) << s.bitcnt;
        s.bitcnt += 8;
    }
    s.bitbuf = v >> need;
    s.bitcnt -= need;
    return int(v & ((1u << need) - 1));
}
struct Huff { short count[16]; short symbol[288]; };
inline int Decode(In& s, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= Bits(s, 1);
        if (s.bad) return -1;
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    s.bad = true;
    return -1;
}
inline int Construct(Huff& h, const short* length, int n) {
    for (int len = 0; len < 16; len++) h.count[len] = 0;
    for (int sym = 0; sym < n; sym++) h.count[length[sym]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) { left <<= 1; left -= h.count[len]; if (left < 0) return left; }
    short offs[16] = {};
    for (int len = 1; len < 15; len++) offs[len + 1] = short(offs[len] + h.count[len]);
    for (int sym = 0; sym < n; sym++) if (length[sym]) h.symbol[offs[length[sym]]++] = short(sym);
    return left;
}
inline bool Codes(In& s, const Huff& lc, const Huff& dc) {
    static const short lb[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const short le[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const short db[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const short de[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int sym = Decode(s, lc);
        if (sym < 0) return false;
        if (sym < 256) { s.out->push_back(uint8_t(sym)); continue; }
        if (sym == 256) return true;
        sym -= 257;
        if (sym >= 29) return false;
        const int len = lb[sym] + Bits(s, le[sym]);
        const int ds = Decode(s, dc);
        if (ds < 0 || ds >= 30) return false;
        const size_t dist = size_t(db[ds] + Bits(s, de[ds]));
        if (s.bad || dist > s.out->size()) return false;
        const size_t from = s.out->size() - dist;
        for (int i = 0; i < len; i++) { const uint8_t b = (*s.out)[from + size_t(i)]; s.out->push_back(b); }
    }
}
inline bool Block(In& s, int type) {
    if (type == 0) {
        s.bitbuf = 0; s.bitcnt = 0;
        if (s.pos + 4 > s.len) return false;
        const size_t len = size_t(s.src[s.pos] | s.src[s.pos + 1] << 8);
        s.pos += 4;
        if (s.pos + len > s.len) return false;
        s.out->insert(s.out->end(), s.src + s.pos, s.src + s.pos + len);
        s.pos += len;
        return true;
    }
    short l[320];
    Huff lc, dc;
    if (type == 1) {
        for (int i = 0; i < 288; i++) l[i] = short(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
        Construct(lc, l, 288);
        for (int i = 0; i < 30; i++) l[i] = 5;
        Construct(dc, l, 30);
        return Codes(s, lc, dc);
    }
    if (type != 2) return false;
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int nlen = Bits(s, 5) + 257, ndist = Bits(s, 5) + 1, ncode = Bits(s, 4) + 4;
    if (s.bad || nlen > 286 || ndist > 30) return false;
    for (int i = 0; i < 19; i++) l[order[i]] = i < ncode ? short(Bits(s, 3)) : short(0);
    if (Construct(lc, l, 19) != 0) return false;
    for (int i = 0; i < nlen + ndist;) {
        const int sym = Decode(s, lc);
        if (sym < 0) return false;
        if (sym < 16) { l[i++] = short(sym); continue; }
        short v = 0;
        int rep;
        if (sym == 16) { if (!i) return false; v = l[i - 1]; rep = 3 + Bits(s, 2); }
        else rep = sym == 17 ? 3 + Bits(s, 3) : 11 + Bits(s, 7);
        if (i + rep > nlen + ndist) return false;
        while (rep--) l[i++] = v;
    }
    if (!l[256]) return false;
    int err = Construct(lc, l, nlen);
    if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) return false;
    err = Construct(dc, l + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) return false;
    return Codes(s, lc, dc);
}
inline bool Inflate(const uint8_t* src, size_t len, Bytes& out, size_t expect) {
    if (len < 2 || (src[0] & 0x0F) != 8) return false;
    In s{src + 2, len - 2, 0, 0, 0, &out, false};
    out.clear();
    out.reserve(expect);
    for (;;) {
        const int last = Bits(s, 1), type = Bits(s, 2);
        if (s.bad || !Block(s, type) || s.bad) return false;
        if (last) return out.size() == expect;
    }
}
inline uint32_t Crc32(const uint8_t* p, size_t n) {
    static uint32_t t[256];
    if (!t[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = t[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}

// ---- bounds-checked reading
struct Cur {
    const uint8_t* p; size_t left; bool ok = true;
    const uint8_t* Take(size_t n) {
        if (!ok || n > left) { ok = false; return nullptr; }
        const uint8_t* r = p;
        p += n; left -= n;
        return r;
    }
    template <class T> T Get() { T v{}; if (const uint8_t* r = Take(sizeof(T))) memcpy(&v, r, sizeof(T)); return v; }
};
template <class T> T At(const uint8_t* p, size_t i = 0) { T v; memcpy(&v, p + i * sizeof(T), sizeof(T)); return v; }

// ---- an entry of one of the game's .arc files (nativeDX11x64\arc\pc\<arc>), unpacked; "" = fine, else why not
inline std::wstring ReadArcEntry(const std::wstring& game, const std::string& arcName, const std::string& entry, Bytes& out) {
    out.clear();
    const std::wstring an(arcName.begin(), arcName.end());
    const std::wstring missing = an + L" isn't there (is the game fully installed?)", bad = an + L" couldn't be read";
#if !MVC2_WIN
    FILE* f = fopen(SysPath(game + L"\\nativeDX11x64\\arc\\pc\\" + an).c_str(), "rb");
    if (!f) return missing;
    fseek(f, 0, SEEK_END);
    const long long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 8 || sz > (1ll << 30)) { fclose(f); return bad; }
    Bytes arc(static_cast<size_t>(sz));
    const bool ok = fread(arc.data(), 1, arc.size(), f) == arc.size();
    fclose(f);
#else
    HANDLE f = CreateFileW((game + L"\\nativeDX11x64\\arc\\pc\\" + an).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return missing;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    if (sz.QuadPart < 8 || sz.QuadPart > (1ll << 30)) { CloseHandle(f); return bad; }
    Bytes arc(size_t(sz.QuadPart));
    DWORD got = 0;
    const bool ok = ReadFile(f, arc.data(), DWORD(arc.size()), &got, nullptr) && got == arc.size();
    CloseHandle(f);
#endif
    if (!ok || memcmp(arc.data(), "ARC\0", 4) != 0) return bad;
    const uint16_t n = At<uint16_t>(&arc[6]);
    for (size_t i = 0; i < n && 8 + (i + 1) * 80 <= arc.size(); i++) {
        const uint8_t* e = &arc[8 + i * 80];
        if (strncmp(reinterpret_cast<const char*>(e), entry.c_str(), 64) != 0) continue;
        const size_t cs = At<uint32_t>(e + 68), ds = At<uint32_t>(e + 72) & 0x1FFFFFFF, off = At<uint32_t>(e + 76);
        if (off > arc.size() || cs > arc.size() - off || !Inflate(&arc[off], cs, out, ds) || out.size() < 0x48 || memcmp(&out[0], "IBIS", 4) != 0) {
            out.clear();
            return L"the data in " + an + L" couldn't be unpacked";
        }
        return L"";
    }
    return bad;
}

// ---- the game's MvC2 image (bin\mvsc2: "IBIS" header, then an AFS archive at 0x40), and one CPS2 game's ROM package
// at a time (bin\<set> in game_NN.arc: the arcade stages, 2026-12-18)
struct Source {
    Bytes image;
    std::wstring error;   // why it can't be used ("" = fine)
    bool tried = false;   // (any game data asked for yet)
    bool mvc2Tried = false;
    std::string cpsKey;   // "<arc>|<entry>" of cps
    Bytes cps;
    std::wstring cpsError;
    uint32_t cpsCrc = 0;

    bool Load(const std::wstring& game) {
        tried = true;
        if (mvc2Tried) return error.empty();
        mvc2Tried = true;
        error = ReadArcEntry(game, "game_50.arc", "bin\\mvsc2", image);
        if (error.empty() && memcmp(&image[0x40], "AFS", 3) != 0) error = L"the MvC2 data in game_50.arc couldn't be unpacked";
        if (!error.empty()) image.clear();
        return error.empty();
    }
    bool LoadCps(const std::wstring& game, const std::string& arc, const std::string& entry) {
        tried = true;
        const std::string key = arc + "|" + entry;
        if (key == cpsKey) return cpsError.empty();
        cpsKey = key;
        cpsError = ReadArcEntry(game, arc, entry, cps);
        cpsCrc = cpsError.empty() ? Crc32(cps.data(), cps.size()) : 0;
        return cpsError.empty();
    }
    std::pair<const uint8_t*, size_t> File(size_t i) const {
        if (image.size() < 0x48 || i >= At<uint32_t>(&image[0x44]) || 0x48 + i * 8 + 8 > image.size()) return {nullptr, 0};
        const size_t off = At<uint32_t>(&image[0x48 + i * 8]), size = At<uint32_t>(&image[0x4C + i * 8]);
        if (off > image.size() - 0x40 || size > image.size() - 0x40 - off) return {nullptr, 0};
        return {&image[0x40 + off], size};
    }
};

// A whole CPS2 stage layer as pens (0xFFFF = none); the format: src\tools\cps2recipe.py (pen_grid).
struct Grid { size_t w = 0, h = 0; std::vector<uint16_t> pen; };

struct Recipe {
    Bytes body;
    std::pair<const uint8_t*, size_t> scene, pics;   // MvC2
    const Source* src = nullptr;                      // MvC2: all of the game's data (fix 5: another stage's texture)
    bool cps2 = false;
    const uint8_t *prog = nullptr, *gfx = nullptr;    // CPS2: the 68000 program (byte-swapped, as stored) and the graphics
    size_t progLen = 0, gfxLen = 0;
    std::vector<Grid> grids;
    uint32_t files = 0;
    Cur cur{nullptr, 0};
};

inline bool MakeGrid(const Recipe& r, uint32_t entry, size_t tpx, size_t ct, size_t bc, bool colmajor, uint32_t codeoff, Grid& g) {
    bool ok = true;
    auto b8 = [&](uint64_t a) -> unsigned { if (a >= r.progLen) { ok = false; return 0; } return r.prog[a ^ 1]; };
    auto u16 = [&](uint64_t a) -> uint32_t { return b8(a) << 8 | b8(a + 1); };
    auto u32 = [&](uint64_t a) -> uint32_t { return u16(a) << 16 | u16(a + 2); };
    if ((tpx != 8 && tpx != 16 && tpx != 32) || !ct || ct > 8 || !bc || bc > 8) return false;
    const uint32_t m = u32(entry), blocks = u32(uint64_t(entry) + 4), chunks = u32(uint64_t(entry) + 8);
    if (!ok || m == 0) return false;
    const size_t w = b8(uint64_t(m) + 4), h = b8(uint64_t(m) + 5);
    if (!ok || w * h == 0 || w * h > 64) return false;
    const size_t bt = ct * bc, csize = ct * ct * 4, bsize = bc * bc * 2;
    g.w = w * bt * tpx; g.h = h * bt * tpx;
    g.pen.assign(g.w * g.h, 0xFFFF);
    for (size_t by = 0; by < h; by++)
        for (size_t bx = 0; bx < w; bx++) {
            const uint64_t b = b8(uint64_t(m) + 6 + by * w + bx);
            for (size_t cy = 0; cy < bc; cy++)
                for (size_t cx = 0; cx < bc; cx++) {
                    const uint64_t ca = uint64_t(chunks) + uint64_t(u16(uint64_t(blocks) + b * bsize + (cy * bc + cx) * 2)) * csize;
                    for (size_t tx = 0; tx < ct; tx++)
                        for (size_t ty = 0; ty < ct; ty++) {
                            const uint64_t a = (ca + (colmajor ? tx * ct + ty : ty * ct + tx) * 4) & ~uint64_t(1);
                            const uint32_t code = u16(a), attr = u16(a + 2);
                            if (!ok) return false;
                            const size_t row = by * bt + cy * ct + ty, col = bx * bt + cx * ct + tx;
                            const uint64_t n = uint64_t(code) + codeoff, rb = tpx / 2;
                            const uint64_t base = tpx == 8 ? n * 64 + (col & 1) * 4 : n * rb * tpx;
                            const uint64_t last = tpx == 8 ? base + 7 * 8 + 3 : base + (tpx - 1) * rb + rb - 1;
                            if (last >= r.gfxLen) return false;
                            for (size_t y = 0; y < tpx; y++)
                                for (size_t x = 0; x < tpx; x++) {
                                    const size_t sx = attr & 0x20 ? tpx - 1 - x : x, sy = attr & 0x40 ? tpx - 1 - y : y;
                                    const uint8_t v = r.gfx[base + sy * (tpx == 8 ? 8 : rb) + sx / 2];
                                    const unsigned p = sx & 1 ? v >> 4 : v & 15;
                                    g.pen[(row * tpx + y) * g.w + col * tpx + x] = p == 15 ? 0xFFFF : uint16_t((attr & 31) * 16 + p);
                                }
                        }
                }
        }
    return ok;
}

// (2026-12-23) The song names in a payload's tracks.txt ("id|gain|name" lines), for the extra tracks option.
inline std::vector<std::string> TrackNames(const Bytes& v) {
    std::vector<std::string> out;
    const std::string t(v.begin(), v.end());
    for (size_t a = 0; a < t.size();) {
        size_t e = t.find('\n', a);
        if (e == std::string::npos) e = t.size();
        std::string l = t.substr(a, e - a);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        const size_t k = l.rfind('|');
        if (k != std::string::npos && k + 1 < l.size()) out.push_back(l.substr(k + 1));
        a = e + 1;
    }
    return out;
}
// The header of a CPS2 recipe (no unpacking): the stage's name and its size on the disk. False for other recipes.
inline bool RecipeInfo(const Bytes& blob, std::string& name, uint64_t& disk) {
    if (blob.size() < 18 || memcmp(blob.data(), "CPR2", 4) != 0) return false;
    const size_t nl = At<uint16_t>(&blob[16]);
    if (18 + nl > blob.size()) return false;
    disk = At<uint64_t>(&blob[8]);
    name.assign(reinterpret_cast<const char*>(&blob[18]), nl);
    return true;
}

// Unpacks a recipe and checks that the player's game has exactly the data it was made from (loading it when needed).
inline bool Open(const Bytes& blob, Source& src, const std::wstring& game, Recipe& r, std::wstring& why) {
    why = L"the recipe is damaged";
    if (blob.size() >= 18 && memcmp(blob.data(), "CPR2", 4) == 0) {   // an arcade (CPS2) stage (CPR2: 2026-12-20, kind 4 / 5 pictures)
        const size_t nl = At<uint16_t>(&blob[16]);
        if (18 + nl >= blob.size() || !Inflate(&blob[18 + nl], blob.size() - 18 - nl, r.body, At<uint32_t>(&blob[4]))) return false;
        r.cps2 = true;
        r.cur = Cur{r.body.data(), r.body.size()};
        std::string names[2];   // the .arc file, its entry
        for (std::string& s : names) {
            const size_t l = r.cur.Get<uint8_t>();
            const uint8_t* p = r.cur.Take(l);
            if (!p || !l) return false;
            s.assign(reinterpret_cast<const char*>(p), l);
        }
        if (names[0].find_first_of("\\/:") != std::string::npos || names[0].find("..") != std::string::npos) return false;
        const uint32_t size = r.cur.Get<uint32_t>(), crc = r.cur.Get<uint32_t>();
        if (!r.cur.ok) return false;
        if (!src.LoadCps(game, names[0], names[1])) { why = src.cpsError; return false; }
        const Bytes& p = src.cps;
        if (p.size() != size || src.cpsCrc != crc) { why = L"the game's arcade data isn't the version this was made for (game updated?)"; return false; }
        if (p.size() < 24 || At<uint32_t>(&p[4]) < 2) return false;
        const size_t po = At<uint32_t>(&p[8]), ps = At<uint32_t>(&p[12]), go = At<uint32_t>(&p[16]), gs = At<uint32_t>(&p[20]);
        if (po > p.size() || ps > p.size() - po || go > p.size() || gs > p.size() - go || gs % 128) return false;
        r.prog = &p[po]; r.progLen = ps; r.gfx = &p[go]; r.gfxLen = gs;
        const size_t nlay = r.cur.Get<uint16_t>();
        r.grids.resize(nlay);
        for (Grid& g : r.grids) {
            const uint32_t entry = r.cur.Get<uint32_t>();
            const size_t tpx = r.cur.Get<uint8_t>(), ct = r.cur.Get<uint8_t>(), bc = r.cur.Get<uint8_t>();
            const bool colmajor = r.cur.Get<uint8_t>() != 0;
            const uint32_t codeoff = r.cur.Get<uint32_t>();
            if (!r.cur.ok) return false;
            if (!MakeGrid(r, entry, tpx, ct, bc, colmajor, codeoff, g)) { why = L"the game's arcade data couldn't be read"; return false; }
        }
        r.files = r.cur.Get<uint32_t>();
        if (!r.cur.ok) return false;
        why.clear();
        return true;
    }
    if (blob.size() < 10 || memcmp(blob.data(), "MVR1", 4) != 0 || !Inflate(&blob[8], blob.size() - 8, r.body, At<uint32_t>(&blob[4]))) return false;
    r.cur = Cur{r.body.data(), r.body.size()};
    const size_t sid = r.cur.Get<uint8_t>();
    const uint32_t c1 = r.cur.Get<uint32_t>(), c2 = r.cur.Get<uint32_t>();
    r.files = r.cur.Get<uint32_t>();
    if (!r.cur.ok) return false;
    if (!src.Load(game)) { why = src.error; return false; }
    r.scene = src.File(0x321 + 2 * sid);
    r.pics = src.File(0x322 + 2 * sid);
    r.src = &src;
    if (!r.scene.first || !r.pics.first || Crc32(r.scene.first, r.scene.second) != c1 || Crc32(r.pics.first, r.pics.second) != c2) {
        why = L"the game's own stage data isn't the version this was made for (game updated?)";
        return false;
    }
    why.clear();
    return true;
}

#if !MVC2_WIN
inline bool WriteFileAll(const std::wstring& path, const void* p, size_t n) {
    FILE* o = fopen(SysPath(path).c_str(), "wb");
    if (!o) return false;
    const bool ok = fwrite(p, 1, n, o) == n;
    return fclose(o) == 0 && ok;
}
inline bool WritePng(IWICImagingFactory*, const std::wstring& path, unsigned w, unsigned h, Bytes& bgra) {
    return png::Write(SysPath(path), w, h, bgra.data(), 4);
}
#else
inline bool WriteFileAll(const std::wstring& path, const void* p, size_t n) {
    HANDLE o = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (o == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    const bool ok = WriteFile(o, p, DWORD(n), &w, nullptr) && w == n;
    return CloseHandle(o) && ok;
}
inline bool WritePng(IWICImagingFactory* wic, const std::wstring& path, UINT w, UINT h, Bytes& bgra) {
    IWICStream* st = nullptr;
    IWICBitmapEncoder* en = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    const bool ok = SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
                    SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &en)) && SUCCEEDED(en->Initialize(st, WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(en->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w, h)) &&
                    SUCCEEDED(fr->SetPixelFormat(&pf)) && IsEqualGUID(pf, GUID_WICPixelFormat32bppBGRA) &&
                    SUCCEEDED(fr->WritePixels(h, w * 4, UINT(bgra.size()), bgra.data())) && SUCCEEDED(fr->Commit()) && SUCCEEDED(en->Commit());
    if (fr) fr->Release();
    if (en) en->Release();
    if (st) st->Release();
    return ok;
}
#endif

inline bool Picture(Recipe& r, IWICImagingFactory* wic, const std::wstring& path) {
    Cur& c = r.cur;
    const size_t off = c.Get<uint32_t>(), w = c.Get<uint16_t>(), h = c.Get<uint16_t>();
    const int fmt = c.Get<uint8_t>(), op = c.Get<uint8_t>();
    size_t y0 = c.Get<uint16_t>(), y1 = c.Get<uint16_t>();
    const uint8_t* alpha = op == 4 ? c.Take(w * h) : nullptr;
    if (!c.ok || !w || !h || off > r.pics.second || w * h * 2 > r.pics.second - off) return false;
    if (op != 2 && op != 3) { y0 = 0; y1 = h; }
    if (y0 >= y1 || y1 > h) return false;
    Bytes px(w * (y1 - y0) * 4);
    for (size_t y = y0; y < y1; y++)
        for (size_t x = 0; x < w; x++) {
            size_t i = 0;   // twiddled: y bits low, x bits high
            for (int b = 0; b < 11; b++) i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
            if (i >= w * h) return false;
            const unsigned v = At<uint16_t>(r.pics.first + off, i);
            unsigned a = 255, R, G, B;
            if (fmt == 1) { R = (v >> 11 & 31) * 255 / 31; G = (v >> 5 & 63) * 255 / 63; B = (v & 31) * 255 / 31; }
            else if (fmt == 2) { a = (v >> 12) * 17; R = (v >> 8 & 15) * 17; G = (v >> 4 & 15) * 17; B = (v & 15) * 17; }
            else { a = v >> 15 ? 255 : 0; R = (v >> 10 & 31) * 255 / 31; G = (v >> 5 & 31) * 255 / 31; B = (v & 31) * 255 / 31; }
            if (op == 1) a = 255;
            if (alpha) a = alpha[y * w + x];
            uint8_t* d = &px[((op == 3 ? y1 - 1 - y : y - y0) * w + x) * 4];
            d[0] = uint8_t(B); d[1] = uint8_t(G); d[2] = uint8_t(R); d[3] = uint8_t(a);
        }
    return WritePng(wic, path, unsigned(w), unsigned(y1 - y0), px);
}

namespace mvr1derive { inline void AppendF(std::string& t, double v, int d); }   // (mvr1derive.h: "%.<d>f" with Python's rounding)
inline bool Model(Recipe& r, const std::wstring& path) {
    Cur& c = r.cur;
    const size_t hl = c.Get<uint16_t>();
    const uint8_t* head = c.Take(hl);
    const size_t n = c.Get<uint32_t>(), nt = c.Get<uint32_t>(), nm = c.Get<uint16_t>(), nl = c.Get<uint32_t>();
    if (!c.ok || n > (1u << 24) || nt > (1u << 24) || nl > n) return false;
    const uint8_t *off = c.Take(n * 4), *mat = c.Take(n), *white = c.Take(n), *M = c.Take(nm * 96), *L = c.Take(nl * 20), *LC = c.Take(nl * 4), *F = c.Take(nt * 12);
    if (!c.ok) return false;
    std::string t(reinterpret_cast<const char*>(head), hl);
    t.reserve(hl + n * 72 + nt * 36);
    char b[512];
    int32_t o = 0;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        o = int32_t(uint32_t(o) + At<uint32_t>(off, i));
        double p[3], u, v;
        uint32_t col;
        if (o < 0) {
            if (k >= nl) return false;
            for (size_t q = 0; q < 3; q++) p[q] = At<float>(L, k * 5 + q);
            u = At<float>(L, k * 5 + 3); v = At<float>(L, k * 5 + 4);
            col = At<uint32_t>(LC, k++);
        } else {
            if (size_t(o) + 32 > r.scene.second) return false;
            const uint8_t* s = r.scene.first + o;
            for (size_t q = 0; q < 3; q++) p[q] = At<float>(s, q);
            col = white[i] ? 0xFFFFFFu : At<uint32_t>(s, 4);
            u = At<float>(s, 6); v = 1.0 - At<float>(s, 7);
            if (mat[i]) {
                if (mat[i] > nm) return false;
                const uint8_t* m = M + size_t(mat[i] - 1) * 96;
                double w[3];
                for (size_t q = 0; q < 3; q++) w[q] = p[0] * At<double>(m, q) + p[1] * At<double>(m, 3 + q) + p[2] * At<double>(m, 6 + q) + At<double>(m, 9 + q);
                for (size_t q = 0; q < 3; q++) p[q] = w[q];
            }
        }
        const double vals[8] = {p[0], p[1], p[2], (col >> 16 & 255) / 255.0, (col >> 8 & 255) / 255.0, (col & 255) / 255.0, u, v};
        t += "v";
        for (int j = 0; j < 8; j++) { t += j == 6 ? "\nvt " : " "; mvr1derive::AppendF(t, vals[j], j < 3 ? 3 : j < 6 ? 4 : 5); }   // (2026-12-24: exact ties as Python)
        t += "\n";
    }
    int32_t f = 0;
    for (size_t i = 0; i < nt; i++) {
        int32_t q[3];
        for (size_t j = 0; j < 3; j++) { f = int32_t(uint32_t(f) + At<uint32_t>(F, i * 3 + j)); if (f < 0 || size_t(f) >= n) return false; q[j] = f + 1; }
        t.append(b, size_t(snprintf(b, sizeof(b), "f %d/%d %d/%d %d/%d\n", q[0], q[0], q[1], q[1], q[2], q[2])));
    }
    return WriteFileAll(path, t.data(), t.size());
}

// A CPS2 picture (kind 4, "CPR2" 2026-12-20): fills, placed layers, 8 x 8 graphics blocks, layer rows, leftovers
// (cps2recipe.py rebuild() / render()).
// Kind 6 (2026-12-24): the same with "masked blocks" before the leftovers: 8 x 8 graphics blocks of which a mask's pixels are drawn.
// Kind 7: 6, and at the end cells of a sheet coloured from two other cells of it (cross-fade frames).
inline bool Cps2Picture(Recipe& r, IWICImagingFactory* wic, const std::wstring& path, int kind = 4) {
    Cur& c = r.cur;
    const size_t w = c.Get<uint16_t>(), h = c.Get<uint16_t>();
    if (!c.ok || !w || !h) return false;
    const size_t hb = (h + 7) / 8, wb = (w + 7) / 8, mrow = (wb + 7) / 8;
    std::vector<uint32_t> o(w * h, 0), lut(65536);
    std::vector<uint8_t> listed(65536, 0);
    {   // fills: runs of one colour in raster order (a run may go on into the next rows)
        const uint32_t ncol = c.Get<uint32_t>();
        if (!c.ok || ncol > 65536) return false;
        const uint8_t* col = c.Take(size_t(ncol) * 4);
        const uint32_t nf = c.Get<uint32_t>();
        if (!c.ok || nf > w * h) return false;
        const uint8_t *gap = c.Take(size_t(nf) * 4), *len = c.Take(size_t(nf) * 4), *ci = c.Take(size_t(nf) * 2);
        if (!c.ok) return false;
        uint64_t at = 0;
        for (size_t i = 0; i < nf; i++) {
            at += At<uint32_t>(gap, i);
            const uint64_t n = At<uint32_t>(len, i);
            const size_t k = At<uint16_t>(ci, i);
            if (k >= ncol || at + n > uint64_t(w) * h) return false;
            std::fill(o.begin() + ptrdiff_t(at), o.begin() + ptrdiff_t(at + n), At<uint32_t>(col, k));
            at += n;
        }
    }
    const size_t np = c.Get<uint16_t>();
    for (size_t i = 0; i < np; i++) {   // a pen the placement doesn't list is left alone
        const size_t li = c.Get<uint16_t>();
        const int32_t dy = c.Get<int32_t>();
        const uint32_t dx = c.Get<uint32_t>();
        const size_t n = c.Get<uint16_t>();
        if (!c.ok || li >= r.grids.size()) return false;
        std::fill(listed.begin(), listed.end(), uint8_t(0));
        for (size_t k = 0; k < n; k++) { const uint16_t pen = c.Get<uint16_t>(); lut[pen] = c.Get<uint32_t>(); listed[pen] = 1; }
        const uint8_t* mask = c.Take(hb * mrow);
        if (!c.ok) return false;
        const Grid& g = r.grids[li];
        for (size_t y = 0; y < h; y++) {
            const int64_t sy = int64_t(y) + dy;
            if (sy < 0 || sy >= int64_t(g.h)) continue;
            const uint16_t* row = &g.pen[size_t(sy) * g.w];
            for (size_t x = 0; x < w; x++) {
                if (!(mask[(y / 8) * mrow + x / 64] >> (7 - (x / 8) % 8) & 1)) continue;
                const uint16_t pen = row[(uint64_t(x) + dx) % g.w];
                if (listed[pen]) o[y * w + x] = lut[pen];
            }
        }
    }
    const size_t npal = c.Get<uint16_t>();
    const uint8_t* pals = c.Take(npal * 64);   // 16 colours each; pen 15's colour 0 = pen 15 left alone
    const uint32_t nt = c.Get<uint32_t>();
    if (!c.ok || nt > (1u << 24)) return false;
    const uint8_t *cu = c.Take(size_t(nt) * 4), *cx = c.Take(size_t(nt) * 4), *cy = c.Take(size_t(nt) * 4), *cp = c.Take(size_t(nt) * 2);
    if (!c.ok) return false;
    const uint64_t n1 = r.gfxLen / 32;
    int64_t uf = 0, tx = 0, ty = 0;
    for (size_t i = 0; i < nt; i++) {
        uf += At<int32_t>(cu, i); tx += At<int32_t>(cx, i); ty += At<int32_t>(cy, i);
        const size_t pi = At<uint16_t>(cp, i);
        if (uf < 0 || pi >= npal) return false;
        const uint64_t u = uint64_t(uf) >> 2, v = u - n1;
        const uint64_t base = u < n1 ? (u >> 1) * 64 + (u & 1) * 4 : (v >> 2) * 128 + (v & 3) * 4, stride = u < n1 ? 8 : 16;
        if (base + 7 * stride + 3 >= r.gfxLen) return false;
        for (int yy = 0; yy < 8; yy++) {
            const int64_t y = ty + yy;
            if (y < 0 || y >= int64_t(h)) continue;
            const size_t sr = uf & 2 ? 7 - yy : yy;
            for (int xx = 0; xx < 8; xx++) {
                const int64_t x = tx + xx;
                if (x < 0 || x >= int64_t(w)) continue;
                const size_t sc = uf & 1 ? 7 - xx : xx;
                const uint8_t b = r.gfx[base + sr * stride + sc / 2];
                const unsigned e = sc & 1 ? b >> 4 : b & 15;
                const uint32_t col = At<uint32_t>(pals, pi * 16 + e);
                if (e != 15 || col != 0) o[size_t(y) * w + size_t(x)] = col;
            }
        }
    }
    struct Run { size_t li, s0, n, set; int32_t x, y; };   // (each row with one of the colour sets: palette cycle frames)
    const uint32_t nr = c.Get<uint32_t>();
    if (!c.ok || nr > (1u << 24)) return false;
    std::vector<Run> runs(nr);
    for (Run& q : runs) { q.li = c.Get<uint16_t>(); q.s0 = c.Get<uint32_t>(); q.x = c.Get<int32_t>(); q.y = c.Get<int32_t>(); q.n = c.Get<uint16_t>(); q.set = c.Get<uint16_t>(); }
    const uint32_t nc = c.Get<uint32_t>();
    if (!c.ok || nc > (1u << 24)) return false;
    std::vector<std::pair<uint64_t, uint32_t>> rp(nc);   // (set << 32 | layer << 16 | pen, colour), sorted by the maker
    for (auto& e : rp) {
        const uint64_t set = c.Get<uint16_t>(), li = c.Get<uint16_t>(), pen = c.Get<uint16_t>();
        e = {set << 32 | li << 16 | pen, c.Get<uint32_t>()};
    }
    if (!c.ok) return false;
    for (const Run& q : runs) {
        if (q.li >= r.grids.size() || q.s0 + q.n > r.grids[q.li].pen.size()) return false;
        for (size_t k = 0; k < q.n; k++) {
            const uint16_t pen = r.grids[q.li].pen[q.s0 + k];
            if (pen == 0xFFFF) continue;
            const uint64_t key = uint64_t(q.set) << 32 | uint64_t(q.li) << 16 | pen;
            const auto it = std::lower_bound(rp.begin(), rp.end(), std::make_pair(key, 0u));
            if (it == rp.end() || it->first != key) return false;
            const int64_t x = int64_t(q.x) + int64_t(k);
            if (q.y >= 0 && size_t(q.y) < h && x >= 0 && x < int64_t(w)) o[size_t(q.y) * w + size_t(x)] = it->second;
        }
    }
    if (kind >= 6) {
        const size_t mp = c.Get<uint16_t>();
        const uint8_t* mpal = c.Take(mp * 64);
        const uint32_t nb = c.Get<uint32_t>();
        if (!c.ok || nb > (1u << 24)) return false;
        const uint8_t *bu = c.Take(size_t(nb) * 4), *bx = c.Take(size_t(nb) * 4), *by = c.Take(size_t(nb) * 4), *bp = c.Take(size_t(nb) * 2), *bm = c.Take(size_t(nb) * 8);
        if (!c.ok) return false;
        uf = tx = ty = 0;
        for (size_t i = 0; i < nb; i++) {
            uf += At<int32_t>(bu, i); tx += At<int32_t>(bx, i); ty += At<int32_t>(by, i);
            const size_t pi = At<uint16_t>(bp, i);
            if (uf < 0 || pi >= mp) return false;
            const uint64_t u = uint64_t(uf) >> 2, v = u - n1;
            const uint64_t base = u < n1 ? (u >> 1) * 64 + (u & 1) * 4 : (v >> 2) * 128 + (v & 3) * 4, stride = u < n1 ? 8 : 16;
            if (base + 7 * stride + 3 >= r.gfxLen) return false;
            for (size_t yy = 0; yy < 8; yy++)
                for (size_t xx = 0; xx < 8; xx++) {
                    if (!(bm[i * 8 + yy] >> (7 - xx) & 1)) continue;
                    const int64_t y = ty + int64_t(yy), x = tx + int64_t(xx);
                    if (y < 0 || y >= int64_t(h) || x < 0 || x >= int64_t(w)) return false;
                    const size_t sr = uf & 2 ? 7 - yy : yy, sc = uf & 1 ? 7 - xx : xx;
                    const uint8_t b = r.gfx[base + sr * stride + sc / 2];
                    o[size_t(y) * w + size_t(x)] = At<uint32_t>(mpal, pi * 16 + (sc & 1 ? b >> 4 : b & 15));
                }
        }
    }
    const int lk = c.Get<uint8_t>();   // leftovers: u8 / u16 / u32 index per pixel, 0 = left alone, k = colour k-1 (0 too)
    if (lk == 1 || lk == 2 || lk == 4) {
        const uint32_t n = c.Get<uint32_t>();
        if (!c.ok || n > w * h) return false;
        const uint8_t* tab = c.Take(size_t(n) * 4);
        const uint8_t* idx = c.Take(w * h * size_t(lk));
        if (!c.ok) return false;
        for (size_t i = 0; i < w * h; i++) {
            const size_t k = lk == 1 ? idx[i] : lk == 2 ? At<uint16_t>(idx, i) : At<uint32_t>(idx, i);
            if (k > n) return false;
            if (k) o[i] = At<uint32_t>(tab, k - 1);
        }
    } else if (lk != 0) return false;
    if (kind == 7) {
        const size_t cells = c.Get<uint16_t>();
        for (size_t i = 0; i < cells; i++) {
            size_t p[9];   // x, y, w, h, ax, ay, bx, by, pairs
            for (size_t& q : p) q = c.Get<uint16_t>();
            const uint8_t* t = c.Take(p[8] * 12);   // {colour a, colour b, colour}, sorted by a, b
            if (!c.ok || p[0] + p[2] > w || p[1] + p[3] > h || p[4] + p[2] > w || p[5] + p[3] > h || p[6] + p[2] > w || p[7] + p[3] > h) return false;
            for (size_t y = 0; y < p[3]; y++)
                for (size_t x = 0; x < p[2]; x++) {
                    const uint64_t k = uint64_t(o[(p[5] + y) * w + p[4] + x]) << 32 | o[(p[7] + y) * w + p[6] + x];
                    size_t lo = 0, hi = p[8];
                    while (lo < hi) {
                        const size_t m = (lo + hi) / 2;
                        if ((uint64_t(At<uint32_t>(t, m * 3)) << 32 | At<uint32_t>(t, m * 3 + 1)) < k) lo = m + 1; else hi = m;
                    }
                    if (lo < p[8] && (uint64_t(At<uint32_t>(t, lo * 3)) << 32 | At<uint32_t>(t, lo * 3 + 1)) == k) o[(p[1] + y) * w + p[0] + x] = At<uint32_t>(t, lo * 3 + 2);
                }
        }
    }
    if (!c.ok) return false;
    Bytes px(w * h * 4);   // ARGB -> B G R A
    for (size_t i = 0; i < w * h; i++) memcpy(&px[i * 4], &o[i], 4);
    return WritePng(wic, path, unsigned(w), unsigned(h), px);
}

}  // namespace rebuild
#include "cps2decode.h"   // (CPR2 kind 5, 2026-12-20)
namespace rebuild {

// A CPS2 picture of kind 5 ("decoded", 2026-12-20): u16 w, u16 h, u8 decoder, u32 n, n bytes of its data; drawn by
// following the game's own code over the ROM (cps2decode.h; reference src\tools\cps2decode.py).
inline bool Cps2Decoded(Recipe& r, IWICImagingFactory* wic, const std::wstring& path) {
    Cur& c = r.cur;
    const size_t w = c.Get<uint16_t>(), h = c.Get<uint16_t>();
    const int sub = c.Get<uint8_t>();
    const uint32_t n = c.Get<uint32_t>();
    const uint8_t* data = c.Take(n);
    if (!c.ok || !w || !h) return false;
    cps2decode::Rom rom;
    rom.prog = r.prog; rom.progLen = r.progLen; rom.gfx = r.gfx; rom.gfxLen = r.gfxLen;
    std::vector<uint32_t> o;
    if (!cps2decode::Render(sub, data, n, rom, w, h, o)) return false;
    Bytes px(w * h * 4);   // ARGB -> B G R A
    for (size_t i = 0; i < w * h; i++) memcpy(&px[i * 4], &o[i], 4);
    return WritePng(wic, path, unsigned(w), unsigned(h), px);
}

}  // namespace rebuild
#include "mvr1derive.h"   // (MVR1 kinds 5 and 6, fix 5 2026-12-20)
namespace rebuild {

// Writes every file of the recipe into dir (which exists). -> files written, -1 = failed (why says where).
inline int Build(Recipe& r, const std::wstring& dir, std::wstring& why) {
    IWICImagingFactory* wic = nullptr;
#if MVC2_WIN
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) { why = L"Windows' picture writer isn't available"; return -1; }
#endif
    int done = 0;
    why.clear();
    mvr1derive::Ctx dctx;
    for (uint32_t i = 0; i < r.files && why.empty(); i++) {
        const int kind = r.cur.Get<uint8_t>();
        const size_t nl = r.cur.Get<uint16_t>();
        const uint8_t* np = r.cur.Take(nl);
        wchar_t nw[260] = {};
#if MVC2_WIN
        if (!r.cur.ok || !nl || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, reinterpret_cast<const char*>(np), int(nl), nw, 259) <= 0 ||
            wcspbrk(nw, L"\\/:") || wcsstr(nw, L"..")) { why = L"bad file name"; break; }
#else
        std::wstring nws;
        if (!r.cur.ok || !nl || !Utf8ToWide(np, nl, nws) || nws.empty() || nws.size() > 259 || nws.find(L'\0') != std::wstring::npos) { why = L"bad file name"; break; }
        wcsncpy(nw, nws.c_str(), 259);
        if (wcspbrk(nw, L"\\/:") || wcsstr(nw, L"..")) { why = L"bad file name"; break; }
#endif
        const std::wstring path = dir + L"\\" + nw;
        bool ok = false;
        if (kind == 0) {
            const size_t n = r.cur.Get<uint32_t>();
            const uint8_t* p = r.cur.Take(n);
            ok = p && WriteFileAll(path, p, n);
        } else if (kind == 1 && !r.cps2) ok = Picture(r, wic, path);
        else if (kind == 2 && !r.cps2) ok = Model(r, path);
        else if ((kind == 5 || kind == 6 || kind == 7) && !r.cps2) {   // (7: 2026-12-24)
            ok = mvr1derive::File(r, dctx, wic, kind, std::string(reinterpret_cast<const char*>(np), nl), path);
            if (!ok && !dctx.why.empty()) { why = dctx.why; break; }
        }
        else if (kind == 4 && r.cps2) ok = Cps2Picture(r, wic, path);
        else if ((kind == 6 || kind == 7) && r.cps2) ok = Cps2Picture(r, wic, path, kind);
        else if (kind == 5 && r.cps2) ok = Cps2Decoded(r, wic, path);
        if (ok) done++;
        else why = std::wstring(L"couldn't write ") + nw;
    }
#if MVC2_WIN
    wic->Release();
#endif
    return why.empty() ? done : -1;
}

// A rebuilt MvC2 stage ("decoded-<name>", TheSplitScreenGuy 2026-12-18) shows in the stage selector's MVC2 tab in place of the
// game's own stage it was decoded from: hide that built-in one (party_stages\plays.ini [plays] "<base hex>"=3, read by
// customstage.cpp LoadBuiltinPlays). Only when the player hasn't set that stage themselves (the key is missing), so
// the editor's choice always wins. Returns the built-in id hidden, -1 = none.
inline int HideReplacedBuiltin(const std::wstring& game, const std::wstring& stage) {
    if (stage.compare(0, 8, L"decoded-") != 0) return -1;
    auto openf = [](const std::wstring& p, const char* m) -> FILE* {
#if MVC2_WIN
        FILE* f = nullptr;
        return _wfopen_s(&f, p.c_str(), m[0] == 'w' ? L"wb" : L"rb") == 0 ? f : nullptr;
#else
        return fopen(SysPath(p).c_str(), m);
#endif
    };
    auto slurp = [&](const std::wstring& p, std::string& out) {
        out.clear();
        FILE* f = openf(p, "rb");
        if (!f) return false;
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
        fclose(f);
        return true;
    };
    std::string js, ini;
    if (!slurp(game + L"\\party_stages\\custom\\" + stage + L"\\stage.json", js)) return -1;
    if (js.find("\"MVC2\"") == std::string::npos) return -1;   // (only one that sits in the MVC2 tab)
    const size_t b = js.find("\"base\"");
    if (b == std::string::npos) return -1;
    size_t p = js.find(':', b);
    if (p == std::string::npos) return -1;
    while (++p < js.size() && (js[p] == ' ' || js[p] == '\t')) {}
    if (p >= js.size() || js[p] < '0' || js[p] > '9') return -1;
    const int id = atoi(js.c_str() + p);
    if (id < 0 || id >= 0x20) return -1;
    char key[8];
    snprintf(key, sizeof key, "%02X=", id);
    const std::wstring path = game + L"\\party_stages\\plays.ini";
    slurp(path, ini);
    // the player's own setting for it (any line "<key>=" in the file): leave it
    for (size_t at = 0; at < ini.size();) {
        size_t e = ini.find('\n', at);
        if (e == std::string::npos) e = ini.size();
        size_t s = at;
        while (s < e && (ini[s] == ' ' || ini[s] == '\t')) s++;
        if (e - s >= 3 && toupper(uint8_t(ini[s])) == key[0] && toupper(uint8_t(ini[s + 1])) == key[1] && ini[s + 2] == '=') return -1;
        at = e + 1;
    }
    const size_t sec = ini.find("[plays]");
    const std::string line = std::string(key) + "3\r\n";
    if (sec == std::string::npos) {
        if (!ini.empty() && ini.back() != '\n') ini += "\r\n";
        ini += "[plays]\r\n" + line;
    } else {
        size_t e = ini.find('\n', sec);
        if (e == std::string::npos) { ini += "\r\n"; e = ini.size() - 1; }
        ini.insert(e + 1, line);
    }
    FILE* o = openf(path, "wb");
    if (!o) return -1;
    const bool ok = fwrite(ini.data(), 1, ini.size(), o) == ini.size();
    fclose(o);
    return ok ? id : -1;
}
}  // namespace rebuild
