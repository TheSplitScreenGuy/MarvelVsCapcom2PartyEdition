#include "colfont.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

namespace colfont {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(b);
}

// ---- inflate (zlib stream), after Mark Adler's "puff" ------------------------------------------------
struct In {
    const uint8_t* src; size_t len, pos;
    uint32_t bitbuf; int bitcnt;
    std::vector<uint8_t>* out;
    bool bad;
};
int Bits(In& s, int need) {
    uint32_t v = s.bitbuf;
    while (s.bitcnt < need) {
        if (s.pos >= s.len) { s.bad = true; return 0; }
        v |= (uint32_t)s.src[s.pos++] << s.bitcnt;
        s.bitcnt += 8;
    }
    s.bitbuf = v >> need;
    s.bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}
struct Huff { short count[16]; short symbol[288]; };
int Decode(In& s, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= Bits(s, 1);
        if (s.bad) return -1;
        int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    s.bad = true;
    return -1;
}
int Construct(Huff& h, const short* length, int n) {
    for (int len = 0; len < 16; len++) h.count[len] = 0;
    for (int sym = 0; sym < n; sym++) h.count[length[sym]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) { left <<= 1; left -= h.count[len]; if (left < 0) return left; }
    short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + h.count[len];
    for (int sym = 0; sym < n; sym++) if (length[sym]) h.symbol[offs[length[sym]]++] = (short)sym;
    return left;
}
const short kLBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const short kLExt[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const short kDBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const short kDExt[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
bool Codes(In& s, const Huff& lc, const Huff& dc) {
    for (;;) {
        int sym = Decode(s, lc);
        if (sym < 0) return false;
        if (sym < 256) { s.out->push_back((uint8_t)sym); continue; }
        if (sym == 256) return true;
        sym -= 257;
        if (sym >= 29) return false;
        int len = kLBase[sym] + Bits(s, kLExt[sym]);
        int ds = Decode(s, dc);
        if (ds < 0 || ds >= 30) return false;
        size_t dist = (size_t)(kDBase[ds] + Bits(s, kDExt[ds]));
        if (s.bad || dist > s.out->size()) return false;
        size_t from = s.out->size() - dist;
        for (int i = 0; i < len; i++) s.out->push_back((*s.out)[from + i]);
    }
}
bool Stored(In& s) {
    s.bitbuf = 0; s.bitcnt = 0;
    if (s.pos + 4 > s.len) return false;
    unsigned len = s.src[s.pos] | s.src[s.pos + 1] << 8;
    s.pos += 4;
    if (s.pos + len > s.len) return false;
    s.out->insert(s.out->end(), s.src + s.pos, s.src + s.pos + len);
    s.pos += len;
    return true;
}
bool Fixed(In& s) {
    static Huff lc, dc;
    static bool built = false;
    if (!built) {
        short l[288];
        int i = 0;
        for (; i < 144; i++) l[i] = 8;
        for (; i < 256; i++) l[i] = 9;
        for (; i < 280; i++) l[i] = 7;
        for (; i < 288; i++) l[i] = 8;
        Construct(lc, l, 288);
        for (i = 0; i < 30; i++) l[i] = 5;
        Construct(dc, l, 30);
        built = true;
    }
    return Codes(s, lc, dc);
}
bool Dynamic(In& s) {
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    short lengths[320];
    int nlen = Bits(s, 5) + 257, ndist = Bits(s, 5) + 1, ncode = Bits(s, 4) + 4;
    if (s.bad || nlen > 286 || ndist > 30) return false;
    int i = 0;
    for (; i < ncode; i++) lengths[order[i]] = (short)Bits(s, 3);
    for (; i < 19; i++) lengths[order[i]] = 0;
    Huff lc, dc;
    if (Construct(lc, lengths, 19) != 0) return false;
    int index = 0;
    while (index < nlen + ndist) {
        int sym = Decode(s, lc);
        if (sym < 0) return false;
        if (sym < 16) { lengths[index++] = (short)sym; continue; }
        short len = 0;
        int rep;
        if (sym == 16) { if (index == 0) return false; len = lengths[index - 1]; rep = 3 + Bits(s, 2); }
        else if (sym == 17) rep = 3 + Bits(s, 3);
        else rep = 11 + Bits(s, 7);
        if (index + rep > nlen + ndist) return false;
        while (rep--) lengths[index++] = len;
    }
    if (lengths[256] == 0) return false;
    int err = Construct(lc, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) return false;
    err = Construct(dc, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) return false;
    return Codes(s, lc, dc);
}
bool Inflate(const uint8_t* src, size_t len, std::vector<uint8_t>& out, size_t expect) {
    if (len < 2 || (src[0] & 0x0F) != 8) return false;   // zlib header: deflate
    In s{src + 2, len - 2, 0, 0, 0, &out, false};
    out.clear();
    out.reserve(expect);
    int last;
    do {
        last = Bits(s, 1);
        int type = Bits(s, 2);
        bool ok = type == 0 ? Stored(s) : type == 1 ? Fixed(s) : type == 2 ? Dynamic(s) : false;
        if (!ok || s.bad) return false;
    } while (!last);
    return true;
}

// ---- msg.arc ------------------------------------------------------------------------------------------
Font g_font;
bool g_ok = false;
INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;

bool ReadFile(const std::wstring& path, std::vector<uint8_t>& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(f, &sz);
    out.resize((size_t)sz.QuadPart);
    DWORD got = 0;
    bool ok = ::ReadFile(f, out.data(), (DWORD)out.size(), &got, nullptr) && got == out.size();
    CloseHandle(f);
    return ok;
}

bool Entry(const std::vector<uint8_t>& arc, const char* name, std::vector<uint8_t>& out) {
    if (arc.size() < 8 || memcmp(arc.data(), "ARC\0", 4) != 0) return false;
    uint16_t n = *reinterpret_cast<const uint16_t*>(&arc[6]);
    for (uint32_t i = 0; i < n; i++) {
        size_t base = 8 + (size_t)i * 80;
        if (base + 80 > arc.size()) return false;
        if (strncmp(reinterpret_cast<const char*>(&arc[base]), name, 64) != 0) continue;
        uint32_t cs, ds, off;
        memcpy(&cs, &arc[base + 68], 4);
        memcpy(&ds, &arc[base + 72], 4);
        memcpy(&off, &arc[base + 76], 4);
        if ((size_t)off + cs > arc.size()) return false;
        return Inflate(&arc[off], cs, out, ds & 0xFFFFFF) && out.size() == (ds & 0xFFFFFF);
    }
    return false;
}

BOOL CALLBACK Load(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir = exe;
    dir = dir.substr(0, dir.find_last_of(L"\\/"));
    std::vector<uint8_t> arc;
    if (!ReadFile(dir + L"\\nativeDX11x64\\arc\\pc\\msg.arc", arc)) { Logf("collection font: msg.arc not readable"); return TRUE; }
    std::vector<uint8_t> gfd;
    if (!Entry(arc, "ui\\0_system\\00_font\\Font_jpn", gfd) || gfd.size() < 0x48 || memcmp(gfd.data(), "GFD\0", 4) != 0) {
        Logf("collection font: Font_jpn missing / not a GFD");
        return TRUE;
    }
    // Header: +0x18 sheet count, +0x1C glyph count, +0x40 path length; records (36 bytes) after the path.
    uint32_t sheets, count, plen;
    memcpy(&sheets, &gfd[0x18], 4);
    memcpy(&count, &gfd[0x1C], 4);
    memcpy(&plen, &gfd[0x40], 4);
    size_t off = 0x44 + plen + 1;
    if (sheets == 0 || sheets > 16 || off + (size_t)count * 36 > gfd.size()) { Logf("collection font: unexpected GFD header"); return TRUE; }
    for (uint32_t i = 0; i < count; i++, off += 36) {
        uint32_t code;
        float f[6];
        memcpy(&code, &gfd[off], 4);
        memcpy(f, &gfd[off + 4], 24);
        if (code >= 128) continue;
        Glyph& g = g_font.glyph[code];
        g.w = f[0]; g.h = f[1]; g.xo = f[2]; g.yo = f[3]; g.adv = f[4];
        g_font.lineH = f[5];
        g.sheet = gfd[off + 28];
        uint32_t xy = gfd[off + 29] | gfd[off + 30] << 8 | gfd[off + 31] << 16;
        g.x = (float)(xy & 0xFFF);
        g.y = (float)(xy >> 12);
        g.ok = g.sheet < (int)sheets;
    }
    // Sheets: TEX (24-byte header) + BC7 blocks, 1024 wide (16 bytes per 4x4 block -> 4096 bytes per 4 rows).
    for (uint32_t k = 0; k < sheets; k++) {
        char name[80];
        _snprintf_s(name, sizeof(name), _TRUNCATE, "ui\\0_system\\00_font\\Font_jpn_%02u_ID_HQ", k);
        std::vector<uint8_t> tex;
        if (!Entry(arc, name, tex) || tex.size() <= 24 || memcmp(tex.data(), "TEX\0", 4) != 0) {
            Logf("collection font: sheet %u missing", k);
            return TRUE;
        }
        size_t data = tex.size() - 24;
        int rows = (int)(data / 4096) * 4;
        if (rows <= 0 || rows > 1024) { Logf("collection font: sheet %u has an unexpected size", k); return TRUE; }
        g_font.bc7.emplace_back(tex.begin() + 24, tex.begin() + 24 + (size_t)rows / 4 * 4096);
        g_font.rows.push_back(rows);
    }
    g_ok = g_font.lineH > 0 && g_font.glyph['A'].ok;
    Logf("collection font: %s (%u glyphs, %u sheets, line height %.2f)", g_ok ? "loaded" : "incomplete", count, sheets,
         g_font.lineH);
    return TRUE;
}

}  // namespace

const Font* Get() {
    InitOnceExecuteOnce(&g_once, Load, nullptr, nullptr);
    return g_ok ? &g_font : nullptr;
}

void SetLog(void (*log)(const char*)) { g_log = log; }

}  // namespace colfont
