// A small PNG decoder for the installers (2026-12-19): the stage thumbnails are drawn on the player's PC now
// (thumbrender.h), from the stages' own PNG pictures. 8-bit gray / gray+alpha / RGB / RGBA / palette (+tRNS), 16-bit
// (the low byte dropped), 1/2/4-bit gray and palette, all five row filters; interlaced (Adam7) pictures are refused.
// Output: RGBA8, straight alpha, top row first. Inflate is rebuild.h's (after Mark Adler's "puff").
// Shared by installer.cpp and installer_linux.cpp (after rebuild.h).
#pragma once
#include "rebuild.h"

namespace pngread {
using rebuild::Bytes;

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;   // w * h * 4, R G B A
};

inline uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }

// Decodes a PNG file's bytes. false + why on anything it can't read.
inline bool Decode(const uint8_t* data, size_t n, Image& img, std::string& why) {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    if (n < 8 + 25 || memcmp(data, sig, 8) != 0) { why = "not a PNG"; return false; }
    size_t pos = 8;
    uint32_t w = 0, h = 0;
    int depth = 0, ctype = -1, interlace = 0;
    Bytes idat;
    uint8_t pal[256][4];
    int palN = 0;
    for (int i = 0; i < 256; i++) { pal[i][0] = pal[i][1] = pal[i][2] = 0; pal[i][3] = 255; }
    bool haveTrnsKey = false;
    uint16_t trnsKey[3] = {0, 0, 0};
    bool sawHdr = false, sawEnd = false;
    while (pos + 12 <= n) {
        const uint32_t len = Be32(data + pos);
        const uint8_t* type = data + pos + 4;
        if (len > n - pos - 12) { why = "truncated chunk"; return false; }
        const uint8_t* d = data + pos + 8;
        if (!memcmp(type, "IHDR", 4)) {
            if (len < 13) { why = "bad IHDR"; return false; }
            w = Be32(d); h = Be32(d + 4); depth = d[8]; ctype = d[9]; interlace = d[12];
            if (d[10] != 0 || d[11] != 0) { why = "unknown compression / filter method"; return false; }
            sawHdr = true;
        } else if (!memcmp(type, "PLTE", 4)) {
            palN = int((std::min)(256u, len / 3));
            for (int i = 0; i < palN; i++) { pal[i][0] = d[i * 3]; pal[i][1] = d[i * 3 + 1]; pal[i][2] = d[i * 3 + 2]; }
        } else if (!memcmp(type, "tRNS", 4)) {
            if (ctype == 3) { for (uint32_t i = 0; i < len && i < 256; i++) pal[i][3] = d[i]; }
            else if (ctype == 0 && len >= 2) { haveTrnsKey = true; trnsKey[0] = uint16_t(d[0] << 8 | d[1]); }
            else if (ctype == 2 && len >= 6) { haveTrnsKey = true; for (int k = 0; k < 3; k++) trnsKey[k] = uint16_t(d[k * 2] << 8 | d[k * 2 + 1]); }
        } else if (!memcmp(type, "IDAT", 4)) {
            idat.insert(idat.end(), d, d + len);
        } else if (!memcmp(type, "IEND", 4)) {
            sawEnd = true;
            break;
        }
        pos += 12 + size_t(len);
    }
    (void)sawEnd;
    if (!sawHdr) { why = "no IHDR"; return false; }
    if (interlace) { why = "interlaced PNG (not supported)"; return false; }
    if (!w || !h || w > 16384 || h > 16384) { why = "bad size"; return false; }
    int chans = 0;
    switch (ctype) {
        case 0: chans = 1; break;
        case 2: chans = 3; break;
        case 3: chans = 1; break;
        case 4: chans = 2; break;
        case 6: chans = 4; break;
        default: why = "unknown colour type"; return false;
    }
    const bool okDepth = (ctype == 0 && (depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) ||
                         (ctype == 3 && (depth == 1 || depth == 2 || depth == 4 || depth == 8)) ||
                         ((ctype == 2 || ctype == 4 || ctype == 6) && (depth == 8 || depth == 16));
    if (!okDepth) { why = "unsupported bit depth"; return false; }
    const size_t bitsPx = size_t(chans) * size_t(depth);
    const size_t stride = (size_t(w) * bitsPx + 7) / 8;
    const size_t bpp = (std::max)(size_t(1), bitsPx / 8);   // (filter distance in bytes)
    Bytes raw;
    if (!rebuild::Inflate(idat.data(), idat.size(), raw, (stride + 1) * size_t(h))) { why = "bad image data"; return false; }
    // un-filter in place (row by row; the previous row already done)
    for (uint32_t y = 0; y < h; y++) {
        uint8_t* row = &raw[size_t(y) * (stride + 1)];
        const int f = row[0];
        uint8_t* cur = row + 1;
        const uint8_t* up = y ? &raw[size_t(y - 1) * (stride + 1) + 1] : nullptr;
        switch (f) {
            case 0: break;
            case 1: for (size_t x = bpp; x < stride; x++) cur[x] = uint8_t(cur[x] + cur[x - bpp]); break;
            case 2: if (up) for (size_t x = 0; x < stride; x++) cur[x] = uint8_t(cur[x] + up[x]); break;
            case 3:
                for (size_t x = 0; x < stride; x++) {
                    const int a = x >= bpp ? cur[x - bpp] : 0, b = up ? up[x] : 0;
                    cur[x] = uint8_t(cur[x] + ((a + b) >> 1));
                }
                break;
            case 4:
                for (size_t x = 0; x < stride; x++) {
                    const int a = x >= bpp ? cur[x - bpp] : 0, b = up ? up[x] : 0, c = (up && x >= bpp) ? up[x - bpp] : 0;
                    const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                    cur[x] = uint8_t(cur[x] + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c));
                }
                break;
            default: why = "bad row filter"; return false;
        }
    }
    img.w = int(w); img.h = int(h);
    img.px.assign(size_t(w) * h * 4, 0);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* s = &raw[size_t(y) * (stride + 1) + 1];
        uint8_t* o = &img.px[size_t(y) * w * 4];
        for (uint32_t x = 0; x < w; x++, o += 4) {
            if (depth < 8) {   // gray / palette, packed from the top bit
                const size_t bit = size_t(x) * size_t(depth);
                const int v = (s[bit >> 3] >> (8 - depth - int(bit & 7))) & ((1 << depth) - 1);
                if (ctype == 3) { memcpy(o, pal[v], 4); }
                else {
                    const uint8_t g = uint8_t(v * 255 / ((1 << depth) - 1));
                    o[0] = o[1] = o[2] = g;
                    o[3] = haveTrnsKey && v == trnsKey[0] ? 0 : 255;
                }
                continue;
            }
            const int B = depth / 8;   // bytes a sample (1 or 2: the high byte first)
            const uint8_t* p = s + size_t(x) * size_t(chans) * size_t(B);
            auto smp = [&](int c) { return p[c * B]; };
            auto full = [&](int c) { return B == 2 ? uint16_t(p[c * 2] << 8 | p[c * 2 + 1]) : uint16_t(p[c]); };
            switch (ctype) {
                case 0: o[0] = o[1] = o[2] = smp(0); o[3] = haveTrnsKey && full(0) == trnsKey[0] ? 0 : 255; break;
                case 2:
                    o[0] = smp(0); o[1] = smp(1); o[2] = smp(2);
                    o[3] = haveTrnsKey && full(0) == trnsKey[0] && full(1) == trnsKey[1] && full(2) == trnsKey[2] ? 0 : 255;
                    break;
                case 3: memcpy(o, pal[p[0]], 4); break;
                case 4: o[0] = o[1] = o[2] = smp(0); o[3] = smp(1); break;
                default: o[0] = smp(0); o[1] = smp(1); o[2] = smp(2); o[3] = smp(3); break;
            }
        }
    }
    return true;
}
}  // namespace pngread
