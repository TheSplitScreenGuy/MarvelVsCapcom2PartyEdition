// BC7 for the installer (2026-12-20): a full decoder (all 8 modes) and a small mode-6 encoder.
// Used to make the Party tile on the player's PC from their own MvC2 box art (menupatch.h): the box art is Capcom's,
// so the installer can't ship it; it decodes the game's own copy, tints it, draws our text over it and encodes it again.
// The partition tables were read off Pillow's decoder (one test block per partition), the rest follows the BC7 spec;
// checked block for block against Pillow on the game's own textures and on random blocks.
// The encoder is src\tools\partytile.py's bc7_mode6 (one subset, RGBA 7 bits + p-bit per endpoint, 4-bit indices;
// rounding half to even like numpy).
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>

namespace bc7 {

// subset of each pixel (pixel 0 = bit 0) for the 64 two-subset partitions
static const uint16_t kP2[64] = {
    52428, 34952, 61166, 60616, 51328, 65260, 65224, 60544, 51200, 65516, 65152, 59392, 65512, 65280, 65520, 61440,
    63248, 142, 28928, 2254, 140, 29456, 12544, 36046, 2188, 12560, 26214, 13932, 6120, 4080, 29070, 14748,
    43690, 61680, 23130, 13260, 15420, 21930, 38550, 42330, 29646, 5064, 12876, 15324, 27030, 49980, 39270, 1632,
    626, 1252, 20032, 10016, 51510, 37740, 14790, 25500, 37686, 40134, 33150, 59160, 52464, 4044, 30532, 60962};
// subset of each pixel for the 64 three-subset partitions (16 digits each, pixel 0 first)
static const char* const kP3[64] = {
    "0011001102212222", "0001001122112221", "0000200122112211", "0222002200110111", "0000000011221122", "0011001100220022",
    "0022002211111111", "0011001122112211", "0000000011112222", "0000111111112222", "0000111122222222", "0012001200120012",
    "0112011201120112", "0122012201220122", "0011011211221222", "0011200122002220", "0001001101121122", "0111001120012200",
    "0000112211221122", "0022002200221111", "0111011102220222", "0001000122212221", "0000001101220122", "0000110022102210",
    "0122012200110000", "0012001211222222", "0110122112210110", "0000011012211221", "0022110211020022", "0110011020022222",
    "0011012201220011", "0000200022112221", "0000000211221222", "0222002200120011", "0011001200220222", "0120012001200120",
    "0000111122220000", "0120120120120120", "0120201212010120", "0011220011220011", "0011112222000011", "0101010122222222",
    "0000000021212121", "0022112200221122", "0022001100220011", "0220122102201221", "0101222222220101", "0000212121212121",
    "0101010101012222", "0222011102220111", "0002111200021112", "0000211221122112", "0222011101110222", "0002111211120002",
    "0110011001102222", "0000000021122112", "0110011022222222", "0022001100110022", "0022112211220022", "0000000000002112",
    "0002000100020001", "0222122202221222", "0101222222222222", "0111201122012220"};
// anchor pixel of subset 1 (two subsets), and of subsets 1 and 2 (three subsets)
static const uint8_t kA2[64] = {
    15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
    15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
static const uint8_t kA3a[64] = {
    3, 3, 15, 15, 8, 3, 15, 15, 8, 8, 6, 6, 6, 5, 3, 3, 3, 3, 8, 15, 3, 3, 6, 10, 5, 8, 8, 6, 8, 5, 15, 15,
    8, 15, 3, 5, 6, 10, 8, 15, 15, 3, 15, 5, 15, 15, 15, 15, 3, 15, 5, 5, 5, 8, 5, 10, 5, 10, 8, 13, 15, 12, 3, 3};
static const uint8_t kA3b[64] = {
    15, 8, 8, 3, 15, 15, 3, 8, 15, 15, 15, 15, 15, 15, 15, 8, 15, 8, 15, 3, 15, 8, 15, 8, 3, 15, 6, 10, 15, 15, 10, 8,
    15, 3, 15, 10, 10, 8, 9, 10, 6, 15, 8, 15, 3, 6, 6, 8, 15, 3, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3, 15, 15, 8};
static const uint8_t kW2[4] = {0, 21, 43, 64};
static const uint8_t kW3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
static const uint8_t kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};

struct Mode { int ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2; };
static const Mode kModes[8] = {
    {3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
    {2, 6, 0, 0, 7, 0, 1, 0, 2, 0}, {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
    {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};

struct BitReader {
    const uint8_t* b; int pos = 0;
    uint32_t Get(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; i++, pos++) v |= uint32_t((b[pos >> 3] >> (pos & 7)) & 1) << i;
        return v;
    }
};

inline uint8_t Interp(int e0, int e1, int w) { return uint8_t(((64 - w) * e0 + w * e1 + 32) >> 6); }

// one 16-byte block -> 16 RGBA pixels (row by row)
inline void DecodeBlock(const uint8_t* blk, uint8_t out[64]) {
    int m = 0;
    while (m < 8 && !(blk[0] >> m & 1)) m++;
    if (m == 8) { memset(out, 0, 64); return; }   // reserved mode: transparent black
    const Mode& M = kModes[m];
    BitReader r{blk};
    r.Get(m + 1);
    const int part = int(r.Get(M.pb)), rot = int(r.Get(M.rb)), isb = int(r.Get(M.isb));
    int ep[3][2][4] = {};   // subset, endpoint, channel
    for (int c = 0; c < 3; c++)
        for (int s = 0; s < M.ns; s++)
            for (int e = 0; e < 2; e++) ep[s][e][c] = int(r.Get(M.cb));
    if (M.ab)
        for (int s = 0; s < M.ns; s++)
            for (int e = 0; e < 2; e++) ep[s][e][3] = int(r.Get(M.ab));
    int cbits = M.cb, abits = M.ab;
    if (M.epb || M.spb) {
        int pb[3][2] = {};
        for (int s = 0; s < M.ns; s++) {
            if (M.epb) { pb[s][0] = int(r.Get(1)); pb[s][1] = int(r.Get(1)); }
            else pb[s][0] = pb[s][1] = int(r.Get(1));
        }
        for (int s = 0; s < M.ns; s++)
            for (int e = 0; e < 2; e++)
                for (int c = 0; c < 4; c++)
                    if (c < 3 || M.ab) ep[s][e][c] = ep[s][e][c] << 1 | pb[s][e];
        cbits++; if (abits) abits++;
    }
    for (int s = 0; s < M.ns; s++)
        for (int e = 0; e < 2; e++)
            for (int c = 0; c < 4; c++) {
                const int n = c < 3 ? cbits : abits;
                if (c == 3 && !n) { ep[s][e][c] = 255; continue; }
                int v = ep[s][e][c] << (8 - n);
                ep[s][e][c] = v | v >> n;
            }
    int subset[16] = {}, anchor[3] = {0, 0, 0};
    for (int i = 0; i < 16; i++) {
        if (M.ns == 2) subset[i] = kP2[part] >> i & 1;
        else if (M.ns == 3) subset[i] = kP3[part][i] - '0';
    }
    if (M.ns == 2) anchor[1] = kA2[part];
    if (M.ns == 3) { anchor[1] = kA3a[part]; anchor[2] = kA3b[part]; }
    auto isAnchor = [&](int i) { for (int s = 0; s < M.ns; s++) if (anchor[s] == i) return true; return false; };
    int idx[16], idx2[16] = {};
    for (int i = 0; i < 16; i++) idx[i] = int(r.Get(isAnchor(i) ? M.ib - 1 : M.ib));
    if (M.ib2)
        for (int i = 0; i < 16; i++) idx2[i] = int(r.Get(i == 0 ? M.ib2 - 1 : M.ib2));
    auto weights = [](int bits) { return bits == 2 ? kW2 : bits == 3 ? kW3 : kW4; };
    for (int i = 0; i < 16; i++) {
        const int s = subset[i];
        int cw, aw;
        if (M.ib2) {
            if (isb) { cw = weights(M.ib2)[idx2[i]]; aw = weights(M.ib)[idx[i]]; }
            else { cw = weights(M.ib)[idx[i]]; aw = weights(M.ib2)[idx2[i]]; }
        } else cw = aw = weights(M.ib)[idx[i]];
        uint8_t* p = out + i * 4;
        for (int c = 0; c < 3; c++) p[c] = Interp(ep[s][0][c], ep[s][1][c], cw);
        p[3] = Interp(ep[s][0][3], ep[s][1][3], aw);
        if (rot) { const uint8_t t = p[3]; p[3] = p[rot - 1]; p[rot - 1] = t; }
    }
}

// w x h (multiples of 4) blocks in row order -> w x h RGBA
inline void Decode(const uint8_t* blocks, int w, int h, std::vector<uint8_t>& rgba) {
    rgba.assign(size_t(w) * h * 4, 0);
    uint8_t px[64];
    for (int by = 0; by < h / 4; by++)
        for (int bx = 0; bx < w / 4; bx++) {
            DecodeBlock(blocks + (size_t(by) * (w / 4) + bx) * 16, px);
            for (int y = 0; y < 4; y++) memcpy(&rgba[((size_t(by) * 4 + y) * w + bx * 4) * 4], px + y * 16, 16);
        }
}

// ---------------------------------------------------------------- mode 6 encoder (partytile.py's bc7_mode6)
struct BitWriter {
    uint8_t* b; int pos = 0;
    void Put(uint32_t v, int n) { for (int i = 0; i < n; i++, pos++) b[pos >> 3] |= uint8_t((v >> i & 1) << (pos & 7)); }
};

// 16 RGBA pixels (row by row) -> one block
inline void EncodeBlock6(const uint8_t px[64], uint8_t out[16]) {
    double mean[4] = {}, cov[4][4] = {};
    for (int i = 0; i < 16; i++) for (int c = 0; c < 4; c++) mean[c] += px[i * 4 + c] / 16.0;
    for (int i = 0; i < 16; i++)
        for (int a = 0; a < 4; a++)
            for (int b = 0; b < 4; b++) cov[a][b] += (px[i * 4 + a] - mean[a]) * (px[i * 4 + b] - mean[b]);
    double v[4] = {0.5, 0.5, 0.5, 0.5};
    for (int it = 0; it < 12; it++) {
        double nv[4] = {}, len = 0;
        for (int a = 0; a < 4; a++) { for (int b = 0; b < 4; b++) nv[a] += cov[a][b] * v[b]; len += nv[a] * nv[a]; }
        len = std::sqrt(len) + 1e-12;
        for (int a = 0; a < 4; a++) v[a] = nv[a] / len;
    }
    double tmin = 1e30, tmax = -1e30;
    for (int i = 0; i < 16; i++) {
        double t = 0;
        for (int c = 0; c < 4; c++) t += (px[i * 4 + c] - mean[c]) * v[c];
        if (t < tmin) tmin = t;
        if (t > tmax) tmax = t;
    }
    double lo[4], hi[4];
    for (int c = 0; c < 4; c++) { lo[c] = mean[c] + v[c] * tmin; hi[c] = mean[c] + v[c] * tmax; }
    long long bestErr = -1;
    int bq0[4], bq1[4], bp0 = 0, bp1 = 0, bidx[16];
    for (int p0 = 0; p0 < 2; p0++)
        for (int p1 = 0; p1 < 2; p1++) {
            int q0[4], q1[4], e0[4], e1[4], pal[16][4], idx[16];
            for (int c = 0; c < 4; c++) {
                q0[c] = int(std::nearbyint((lo[c] - p0) / 2)); q0[c] = q0[c] < 0 ? 0 : q0[c] > 127 ? 127 : q0[c];
                q1[c] = int(std::nearbyint((hi[c] - p1) / 2)); q1[c] = q1[c] < 0 ? 0 : q1[c] > 127 ? 127 : q1[c];
                e0[c] = q0[c] << 1 | p0; e1[c] = q1[c] << 1 | p1;
            }
            for (int k = 0; k < 16; k++)
                for (int c = 0; c < 4; c++) pal[k][c] = ((64 - kW4[k]) * e0[c] + kW4[k] * e1[c] + 32) >> 6;
            long long err = 0;
            for (int i = 0; i < 16; i++) {
                long long bd = -1;
                for (int k = 0; k < 16; k++) {
                    long long d = 0;
                    for (int c = 0; c < 4; c++) { const int x = px[i * 4 + c] - pal[k][c]; d += x * x; }
                    if (bd < 0 || d < bd) { bd = d; idx[i] = k; }
                }
                err += bd;
            }
            if (bestErr < 0 || err < bestErr) {
                bestErr = err; bp0 = p0; bp1 = p1;
                memcpy(bq0, q0, sizeof q0); memcpy(bq1, q1, sizeof q1); memcpy(bidx, idx, sizeof idx);
            }
        }
    if (bidx[0] >= 8) {   // the anchor index's top bit must be 0: swap the endpoints, flip the indices
        for (int c = 0; c < 4; c++) { const int t = bq0[c]; bq0[c] = bq1[c]; bq1[c] = t; }
        const int t = bp0; bp0 = bp1; bp1 = t;
        for (int i = 0; i < 16; i++) bidx[i] = 15 - bidx[i];
    }
    memset(out, 0, 16);
    BitWriter w{out};
    w.Put(1 << 6, 7);
    for (int c = 0; c < 4; c++) { w.Put(uint32_t(bq0[c]), 7); w.Put(uint32_t(bq1[c]), 7); }
    w.Put(uint32_t(bp0), 1); w.Put(uint32_t(bp1), 1);
    w.Put(uint32_t(bidx[0]), 3);
    for (int i = 1; i < 16; i++) w.Put(uint32_t(bidx[i]), 4);
}

// w x h RGBA (w, h multiples of 4) -> blocks in row order
inline void Encode6(const uint8_t* rgba, int w, int h, std::vector<uint8_t>& out) {
    out.assign(size_t(w / 4) * (h / 4) * 16, 0);
    uint8_t px[64];
    for (int by = 0; by < h / 4; by++)
        for (int bx = 0; bx < w / 4; bx++) {
            for (int y = 0; y < 4; y++) memcpy(px + y * 16, rgba + ((size_t(by) * 4 + y) * w + bx * 4) * 4, 16);
            EncodeBlock6(px, &out[(size_t(by) * (w / 4) + bx) * 16]);
        }
}

}  // namespace bc7
