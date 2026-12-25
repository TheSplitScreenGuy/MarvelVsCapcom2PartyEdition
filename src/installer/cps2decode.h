// CPS2 recipes, picture kind 5 "decoded" (2026-12-20): pictures the arcade game's own code draws, rebuilt by following
// that code over the player's ROM. Port of src\tools\cps2decode.py (the reference: formats and the work, in the same order;
// integer maths only). Included by rebuild.h (Cps2Decoded); needs nothing else from it.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace cps2decode {

enum { kCota = 1, kMvc = 2, kBugle = 3, kRapids = 4, kLvStill = 5, kRapids2 = 6 };

// The 68000 program as stored in the package (byte-swapped: byte at address a = prog[a ^ 1]) and the graphics.
struct Rom {
    const uint8_t* prog = nullptr;
    size_t progLen = 0;
    const uint8_t* gfx = nullptr;
    size_t gfxLen = 0;
    bool ok = true;
    uint32_t U8(uint64_t a) { if (a >= progLen) { ok = false; return 0; } return prog[a ^ 1]; }
    uint32_t U16(uint64_t a) { return U8(a) << 8 | U8(a + 1); }
    uint32_t U32(uint64_t a) { return U16(a) << 16 | U16(a + 2); }
    int32_t S16(uint64_t a) { return int32_t(int16_t(uint16_t(U16(a)))); }
    int32_t S8(uint64_t a) { return int32_t(int8_t(uint8_t(U8(a)))); }
    uint32_t G(uint64_t i) { if (i >= gfxLen) { ok = false; return 0; } return gfx[i]; }
};

// The decoder's data (little-endian)
struct Rd {
    const uint8_t* p;
    size_t n, o = 0;
    bool ok = true;
    template <class T> T Get() {
        T v{};
        if (!ok || n - o < sizeof(T)) { ok = false; return v; }
        memcpy(&v, p + o, sizeof(T));
        o += sizeof(T);
        return v;
    }
};

inline uint32_t Argb(uint32_t w) {   // a palette word (brightness OR 0xF000; cps2stage's formula) -> ARGB
    w |= 0xF000;
    const uint32_t b = 0x0F + ((w >> 12) << 1);
    uint32_t c = 0xFF000000u;
    for (int s = 8; s >= 0; s -= 4) c |= (std::min)(uint32_t(255), ((w >> s) & 15) * 0x11 * b / 0x2D) << (s * 2);
    return c;
}
inline uint32_t Paint(uint32_t pen, const uint32_t* col) { return pen % 16 == 15 ? col[pen] & 0xFFFFFFu : col[pen]; }

// A block map (u8 w, u8 h, u8 block[w*h]) -> tile codes / attrs
struct Map {
    size_t rows = 0, cols = 0, tpx = 16;
    uint32_t codeoff = 0;
    std::vector<uint16_t> code, attr;
};
inline bool MakeMap(Rom& R, uint64_t mp, uint64_t blocks, uint64_t chunks, size_t tpx, size_t ct, size_t bc, bool colmajor, uint32_t codeoff, Map& m) {
    if ((tpx != 16 && tpx != 32) || !ct || ct > 8 || !bc || bc > 8) return false;
    const size_t w = R.U8(mp), h = R.U8(mp + 1), bt = ct * bc;
    if (!R.ok || !w || !h) return false;
    m.rows = h * bt; m.cols = w * bt; m.tpx = tpx; m.codeoff = codeoff;
    m.code.assign(m.rows * m.cols, 0); m.attr.assign(m.rows * m.cols, 0);
    for (size_t by = 0; by < h; by++)
        for (size_t bx = 0; bx < w; bx++) {
            const uint64_t b = R.U8(mp + 2 + by * w + bx);
            for (size_t cy = 0; cy < bc; cy++)
                for (size_t cx = 0; cx < bc; cx++) {
                    const uint64_t ca = chunks + uint64_t(R.U16(blocks + b * bc * bc * 2 + (cy * bc + cx) * 2)) * ct * ct * 4;
                    for (size_t tx = 0; tx < ct; tx++)
                        for (size_t ty = 0; ty < ct; ty++) {
                            const uint64_t a = (ca + (colmajor ? tx * ct + ty : ty * ct + tx) * 4) & ~uint64_t(1);
                            const size_t i = (by * bt + cy * ct + ty) * m.cols + bx * bt + cx * ct + tx;
                            m.code[i] = uint16_t(R.U16(a)); m.attr[i] = uint16_t(R.U16(a + 2));
                        }
                }
        }
    return R.ok;
}
inline bool LayerMap(Rom& R, Rd& q, Map& m) {   // a layer record -> its map
    const uint32_t entry = q.Get<uint32_t>();
    const size_t tpx = q.Get<uint8_t>(), ct = q.Get<uint8_t>(), bc = q.Get<uint8_t>();
    const bool cm = q.Get<uint8_t>() != 0;
    const uint32_t codeoff = q.Get<uint32_t>();
    if (!q.ok) return false;
    const uint64_t mp = uint64_t(R.U32(entry)) + 4, blocks = R.U32(uint64_t(entry) + 4), chunks = R.U32(uint64_t(entry) + 8);
    return R.ok && MakeMap(R, mp, blocks, chunks, tpx, ct, bc, cm, codeoff, m);
}
// palette * 16 + pen of a tile pixel (code / attr given), pen 15 included
inline uint32_t TilePen(Rom& R, uint32_t code, uint32_t attr, uint32_t codeoff, size_t tpx, size_t y, size_t x) {
    const size_t sx = attr & 0x20 ? tpx - 1 - x : x, sy = attr & 0x40 ? tpx - 1 - y : y, rb = tpx / 2;
    const uint32_t b = R.G((uint64_t(code) + codeoff) * rb * tpx + sy * rb + sx / 2);
    return (attr & 31) * 16 + (sx & 1 ? b >> 4 : b & 15);
}
inline uint32_t MapPen(Rom& R, const Map& m, const uint16_t* code, const uint16_t* attr, size_t y, size_t x) {
    const size_t i = (y / m.tpx) * m.cols + x / m.tpx;
    return TilePen(R, code[i], attr[i], m.codeoff, m.tpx, y % m.tpx, x % m.tpx);
}
inline uint32_t MapPen(Rom& R, const Map& m, size_t y, size_t x) { return MapPen(R, m, m.code.data(), m.attr.data(), y, x); }

// ---- 1 COTA sprite sheets
struct Piece { uint32_t code, attr; int32_t x, y; };
inline std::vector<Piece> CotaPieces(Rom& R, uint64_t fp) {
    const uint32_t w0 = R.U16(fp), w1 = R.U16(fp + 2), w2 = R.U16(fp + 4);
    const uint64_t pt = R.U32(fp + 6);
    const uint32_t n = w1 ? w2 + 1 : w0;
    std::vector<Piece> out;
    int32_t x = R.S16(pt + 2), y = R.S16(pt + 4);
    const bool bytes = (R.U16(pt) & 2) != 0;
    for (uint32_t i = 0; i < n && R.ok; i++) {
        if (i) {
            if (bytes) { x += R.S8(pt + 6 + 2 * (i - 1)); y += R.S8(pt + 7 + 2 * (i - 1)); }
            else { x += R.S16(pt + 6 + 4 * uint64_t(i - 1)); y += R.S16(pt + 8 + 4 * uint64_t(i - 1)); }
        }
        if (w1) out.push_back({R.U16(fp + 10 + 4 * uint64_t(i)), R.U16(fp + 12 + 4 * uint64_t(i)), x, y});
        else out.push_back({R.U16(fp + 10 + 2 * uint64_t(i)), w2, x, y});
    }
    return out;
}
inline bool Cota(Rom& R, Rd& q, size_t W, size_t H, std::vector<uint32_t>& o) {
    const uint32_t ptab = q.Get<uint32_t>(), sb = q.Get<uint8_t>(), nf = q.Get<uint16_t>();
    std::vector<uint32_t> frames(nf);
    for (uint32_t& f : frames) f = q.Get<uint32_t>();
    const uint64_t base = uint64_t(R.U32(uint64_t(ptab) + 4 * sb)) - 0x2A0;
    const uint32_t nc = q.Get<uint32_t>();
    if (!q.ok || !R.ok) return false;
    std::map<uint32_t, std::vector<Piece>> pcs;
    for (uint32_t ci = 0; ci < nc && q.ok && R.ok; ci++) {
        const int64_t sx = q.Get<uint16_t>(), sy = q.Get<uint16_t>(), cw = q.Get<uint16_t>(), ch = q.Get<uint16_t>(), cx = q.Get<uint16_t>(), cy = q.Get<uint16_t>();
        const uint32_t k = q.Get<uint8_t>(), nd = q.Get<uint16_t>();
        uint32_t pal[16];
        for (int i = 0; i < 16; i++) pal[i] = Argb(R.U16(base + 32 * k + 2 * uint64_t(i)));
        for (uint32_t di = 0; di < nd && q.ok; di++) {
            const uint32_t fi = q.Get<uint8_t>(), flip = q.Get<uint8_t>();
            const int32_t ox = q.Get<uint16_t>(), oy = q.Get<uint16_t>();
            const size_t k0 = q.Get<uint8_t>(), n = q.Get<uint8_t>();
            if (!q.ok || fi >= nf) return false;
            auto it = pcs.find(frames[fi]);
            if (it == pcs.end()) it = pcs.emplace(frames[fi], CotaPieces(R, frames[fi])).first;
            const std::vector<Piece>& P = it->second;
            for (size_t pi = k0; pi < (std::min)(P.size(), k0 + n); pi++) {
                uint32_t a = P[pi].attr;
                int32_t px = P[pi].x;
                const int32_t nx = int32_t((a >> 8) & 15) + 1, ny = int32_t((a >> 12) & 15) + 1;
                if (flip & 1) { px = -px - 16 * nx; a ^= 0x20; }
                const int32_t rx = (ox + px) & 0x3FF, ry = (oy + P[pi].y) & 0x3FF;
                const int64_t X0 = (rx < 768 ? rx + 256 : rx - 768) - cx, Y0 = (ry < 768 ? ry + 256 : ry - 768) - cy;
                for (int32_t by = 0; by < ny; by++)
                    for (int32_t bx = 0; bx < nx; bx++) {
                        const int64_t X = X0 + 16 * bx, Y = Y0 + 16 * by;
                        if (X >= cw || Y >= ch || X + 16 <= 0 || Y + 16 <= 0) continue;
                        const uint32_t fx = a & 0x20 ? uint32_t(nx - 1 - bx) : uint32_t(bx), fy = a & 0x40 ? uint32_t(ny - 1 - by) : uint32_t(by);
                        const uint64_t tn = uint64_t(P[pi].code) + 0x10000 + fx + 16 * fy;
                        if ((tn + 1) * 128 > R.gfxLen) return false;
                        const int64_t ya = (std::max)(int64_t(0), -Y), xa = (std::max)(int64_t(0), -X);
                        const int64_t yb = (std::min)((std::min)(int64_t(16), ch - Y), int64_t(H) - sy - Y);
                        const int64_t xb = (std::min)((std::min)(int64_t(16), cw - X), int64_t(W) - sx - X);
                        for (int64_t yy = ya; yy < yb; yy++)
                            for (int64_t xx = xa; xx < xb; xx++) {
                                const int64_t tx = a & 0x20 ? 15 - xx : xx, ty = a & 0x40 ? 15 - yy : yy;
                                const uint8_t b = R.gfx[tn * 128 + uint64_t(ty) * 8 + uint64_t(tx) / 2];
                                const uint32_t e = tx & 1 ? b >> 4 : b & 15u;
                                if (e != 15) o[size_t(sy + Y + yy) * W + size_t(sx + X + xx)] = pal[e];
                            }
                    }
            }
        }
    }
    return q.ok && R.ok;
}

// ---- 2 MvC Control Room tile animators
struct Ev { int64_t t; uint32_t a, b; };
inline bool Mvc(Rom& R, Rd& q, size_t W, size_t H, std::vector<uint32_t>& o) {
    Map m;
    if (!LayerMap(R, q, m)) return false;
    const uint32_t ptab = q.Get<uint32_t>(), stage = q.Get<uint8_t>(), scripts = q.Get<uint32_t>(), paltab = q.Get<uint32_t>();
    const int64_t start = q.Get<uint16_t>(), end = q.Get<uint16_t>(), N = q.Get<uint16_t>();
    struct Obj { uint32_t sub, x, y, t, palf; };
    std::vector<Obj> objs(q.Get<uint8_t>());
    for (Obj& b : objs) { b.sub = q.Get<uint8_t>(); b.x = q.Get<uint16_t>(); b.y = q.Get<uint16_t>(); b.t = q.Get<uint16_t>(); b.palf = q.Get<uint8_t>(); }
    const size_t x = q.Get<uint16_t>(), y = q.Get<uint16_t>(), wd = q.Get<uint16_t>(), ht = q.Get<uint16_t>(), cols = q.Get<uint16_t>();
    std::vector<uint8_t> keep(m.rows * m.cols, 0);
    const size_t ng = q.Get<uint8_t>();
    for (size_t i = 0; i < ng; i++) {
        const size_t r = q.Get<uint8_t>(), a = q.Get<uint8_t>(), b = q.Get<uint8_t>();
        for (size_t c = a; c < (std::min)(b, m.cols) && r < m.rows; c++) keep[r * m.cols + c] = 1;
    }
    std::vector<int64_t> snaps(q.Get<uint16_t>());
    for (int64_t& s : snaps) s = q.Get<uint16_t>();
    if (!q.ok || !cols || snaps.empty()) return false;
    const size_t z = m.tpx;
    if ((y + ht + z - 1) / z > m.rows || (x + wd + z - 1) / z > m.cols) return false;
    const uint64_t pb = R.U32(uint64_t(ptab) + 4 * stage);
    std::vector<uint32_t> pw(512);
    for (size_t i = 0; i < 512; i++) pw[i] = R.U16(pb + 2 * i) | 0xF000;
    std::map<uint32_t, std::vector<Ev>> ev;   // tile: row * 64 + col; colour: 4096 + index
    for (const Obj& b : objs) {
        const uint64_t a0 = uint64_t(scripts) + R.U16(uint64_t(scripts) + 2 * b.sub);
        struct Step { uint32_t flags, dur, fr; };
        std::vector<Step> st;
        size_t lp = 0;
        for (uint64_t a = a0;; a += 8) {
            if (!R.ok || st.size() >= 4096) return false;
            st.push_back({R.U16(a), R.U16(a + 2) & 0x7FFF, R.U32(a + 4)});
            if (R.U16(a + 2) & 0x8000) {
                const uint64_t tgt = R.U32(a + 8);
                if (tgt < a0 || (tgt - a0) / 8 >= st.size()) return false;
                lp = size_t((tgt - a0) / 8);
                break;
            }
        }
        int64_t t = b.t;
        size_t k = 0;
        while (t < N) {
            const Step& s = st[k];
            if (!s.dur || !R.ok) return false;
            const uint32_t rows = R.U16(uint64_t(s.fr) + 2) + 1, cl = R.U16(uint64_t(s.fr) + 4) + 1;
            uint64_t a = uint64_t(s.fr) + 6;
            for (uint32_t c = 0; c < cl; c++)
                for (uint32_t r = 0; r < rows; r++, a += 4)
                    ev[(((b.y >> 4) + r) & 63) * 64 + (((b.x >> 4) + c) & 63)].push_back({t, R.U16(a), R.U16(a + 2)});
            if ((s.flags & 0x8000) && b.palf) {
                const uint64_t p = R.U32(uint64_t(paltab) + ((s.flags >> 8) & 0x7F)), base = pb + 0x400;
                const uint32_t np = R.U16(p) + 1;
                for (uint32_t i = 0; i < np && R.ok; i++) {
                    const uint32_t dst = R.U16(p + 2 + 4 * uint64_t(i)), src = R.U16(p + 4 + 4 * uint64_t(i));
                    for (uint32_t e = 0; e < 16; e++) ev[4096 + dst / 2 + e].push_back({t + 1, R.U16(base + src + 2 * e), 0});
                }
            }
            t += s.dur;
            k = k + 1 < st.size() ? k + 1 : lp;
        }
    }
    if (!R.ok) return false;
    struct Mv { bool c = false, a = false; };
    std::map<uint32_t, Mv> mv;   // the words that change in runs start .. end
    for (auto& e : ev) {
        std::stable_sort(e.second.begin(), e.second.end(), [](const Ev& p, const Ev& r) { return p.t < r.t; });
        std::vector<Ev> seq;
        const Ev* prev = nullptr;
        for (const Ev& v : e.second) if (v.t < start) prev = &v;
        if (prev) seq.push_back(*prev);
        else if (e.first >= 4096) seq.push_back({0, 0, 0});
        for (const Ev& v : e.second) if (start <= v.t && v.t < end - 1) seq.push_back(v);
        Mv f;
        for (const Ev& v : seq) { f.c |= v.a != seq[0].a; f.a |= v.b != seq[0].b; }
        if (e.first >= 4096) f.a = false;
        mv[e.first] = f;
    }
    const size_t r0 = y / z, q0 = x / z, n = snaps.size();
    std::vector<uint32_t> M(wd * ht), base(wd * ht), A(n * wd * ht);
    auto img = [&](const uint16_t* code, const uint16_t* attr, const std::vector<uint32_t>& p2, uint32_t* out) {
        uint32_t col[512];
        for (size_t i = 0; i < 512; i++) col[i] = Argb(p2[i]);
        for (size_t yy = 0; yy < ht; yy++)
            for (size_t xx = 0; xx < wd; xx++) out[yy * wd + xx] = Paint(MapPen(R, m, code, attr, y + yy, x + xx), col);
    };
    (void)r0; (void)q0;
    for (size_t yy = 0; yy < ht; yy++)
        for (size_t xx = 0; xx < wd; xx++) M[yy * wd + xx] = keep[((y + yy) / z) * m.cols + (x + xx) / z];
    img(m.code.data(), m.attr.data(), pw, base.data());
    std::vector<uint16_t> c2, a2;
    std::vector<uint32_t> p2;
    for (size_t si = 0; si < n; si++) {
        c2 = m.code; a2 = m.attr; p2 = pw;
        for (const auto& e : ev) {
            const Ev* v = nullptr;
            for (const Ev& x_ : e.second) { if (x_.t > snaps[si]) break; v = &x_; }
            const Mv& f = mv[e.first];
            if (e.first < 4096) {
                const size_t r = e.first / 64, c = e.first % 64;
                if (r >= m.rows || c >= m.cols || !v) continue;
                if (f.c) c2[r * m.cols + c] = uint16_t(v->a);
                if (f.a) a2[r * m.cols + c] = uint16_t(v->b);
            } else if (f.c && (e.first - 4096) % 16 != 15) {
                if (e.first - 4096 >= 512) return false;
                p2[e.first - 4096] = (v ? v->a : 0) | 0xF000;
            }
        }
        uint32_t* im = &A[si * wd * ht];
        img(c2.data(), a2.data(), p2, im);
        for (size_t i = 0; i < wd * ht; i++) if (!M[i]) im[i] = 0;
    }
    if (!R.ok) return false;
    for (size_t i = 0; i < wd * ht; i++) {
        bool ch = M[i] && A[i] != base[i];
        for (size_t si = 1; si < n && !ch; si++) ch = A[si * wd * ht + i] != A[i];
        if (!ch) for (size_t si = 0; si < n; si++) A[si * wd * ht + i] = 0;
    }
    for (size_t si = 0; si < n; si++) {
        const size_t Y = si / cols * (ht + 2), X = si % cols * (wd + 2);
        if (Y + ht > H || X + wd > W) return false;
        for (size_t yy = 0; yy < ht; yy++) memcpy(&o[(Y + yy) * W + X], &A[si * wd * ht + yy * wd], wd * 4);
    }
    return true;
}

// ---- 3 / 5 MSH palette animation objects (0x1C, 0x4C)
struct Sets { uint32_t a[4]; };
inline bool AnimApply(Rom& R, const Sets& sets, uint32_t stage, uint64_t desc, std::vector<uint32_t>& ram) {
    for (int k = 0; k < 4096 && R.ok; k++, desc += 6) {
        const uint32_t off = R.U16(desc), sel = R.U16(desc + 2), so = R.U16(desc + 4);
        const uint64_t src = uint64_t(R.U32(uint64_t(sets.a[(sel / 4) & 3]) + stage * 4)) + (so & 0x7FFF);
        if (off / 2 + 15 > ram.size()) return false;
        for (uint32_t i = 0; i < 15; i++) ram[off / 2 + i] = (ram[off / 2 + i] & 0xF000) | R.U16(src + 2 * i);
        if (so & 0x8000) return R.ok;
    }
    return false;
}
inline std::vector<uint32_t> StageRam(Rom& R, const Sets& sets, uint32_t stage) {
    std::vector<uint32_t> ram(0x800, 0);
    for (size_t k = 1; k <= 3; k++) {
        const uint64_t p = R.U32(uint64_t(sets.a[k]) + stage * 4);
        for (size_t i = 0; i < 512; i++) ram[k * 512 + i] = R.U16(p + 2 * i) | 0xF000;
    }
    return ram;
}
struct Anim { bool on; int32_t w; int64_t n; uint64_t nx; };
inline uint64_t AnimEntry(Rom& R, uint64_t a, Anim& s) {   // -> descriptor
    const uint64_t d = R.U32(a);
    const uint32_t n = R.U16(a + 6);
    s.w = R.S16(a + 4); s.n = n & 0x7FFF; s.nx = n & 0x8000 ? R.U32(a + 8) : a + 8;
    return d;
}

inline bool Bugle(Rom& R, Rd& q, size_t W, size_t H, std::vector<uint32_t>& o) {
    Sets sets;
    for (uint32_t& s : sets.a) s = q.Get<uint32_t>();
    const uint32_t stage = q.Get<uint8_t>(), table = q.Get<uint32_t>();
    std::vector<uint32_t> subs(q.Get<uint8_t>());
    for (uint32_t& s : subs) s = q.Get<uint8_t>();
    Map m;
    if (!LayerMap(R, q, m)) return false;
    const size_t extra = q.Get<uint16_t>(), times = q.Get<uint8_t>(), y0r = q.Get<uint16_t>(), y1r = q.Get<uint16_t>();
    const uint32_t pal = q.Get<uint8_t>(), pmask = q.Get<uint16_t>();
    const size_t bx = q.Get<uint16_t>(), by = q.Get<uint16_t>(), bw = q.Get<uint16_t>(), bh = q.Get<uint16_t>();
    const size_t mh = m.rows * m.tpx, mw = m.cols * m.tpx, gh = (mh + extra * times) / 16 + 1, gw = mw / 16 + 1;
    std::vector<uint8_t> cg(gh * gw, 0);
    const size_t nc = q.Get<uint16_t>();
    for (size_t i = 0; i < nc; i++) {
        const size_t cy = q.Get<uint16_t>(), cx = q.Get<uint16_t>();
        if (cy < gh && cx < gw) cg[cy * gw + cx] = 1;
    }
    std::vector<uint32_t> frames(q.Get<uint8_t>());
    for (uint32_t& f : frames) f = q.Get<uint16_t>();
    if (!q.ok || frames.empty() || !extra || extra > mh || by + bh > mh + extra * times || bx + bw > mw || pal > 31) return false;
    // the objects: frame 0 = the spawn frame (start + first entry), one step a frame after; the colours at each frame asked
    std::vector<uint32_t> ram = StageRam(R, sets, stage);
    std::vector<Anim> st(subs.size());
    for (size_t i = 0; i < subs.size(); i++) {
        st[i].on = true;
        if (!AnimApply(R, sets, stage, AnimEntry(R, uint64_t(table) + R.U16(uint64_t(table) + 2 * subs[i]), st[i]), ram)) return false;
    }
    const uint32_t last = *std::max_element(frames.begin(), frames.end());
    std::vector<std::vector<uint32_t>> cl(frames.size(), std::vector<uint32_t>(16));
    for (uint32_t f = 0; f <= last; f++) {
        if (f)
            for (Anim& s : st) {
                if (!s.on) continue;
                if (s.w < 0) { s.on = false; continue; }
                if (--s.n) continue;
                if (!AnimApply(R, sets, stage, AnimEntry(R, s.nx, s), ram)) return false;
            }
        for (size_t i = 0; i < frames.size(); i++)
            if (frames[i] == f)
                for (size_t e = 0; e < 16; e++) cl[i][e] = Argb(ram[3 * 512 + pal * 16 + e]);
    }
    std::vector<uint32_t> I(bw * bh, 0xFFFFFFFFu);   // pen of a masked pixel, else none
    for (size_t yy = 0; yy < bh; yy++) {
        const size_t Y = by + yy, sy = Y < mh ? Y : mh - extra + (Y - mh) % extra;
        if (Y < y0r || Y >= y1r) continue;
        for (size_t xx = 0; xx < bw; xx++) {
            const size_t X = bx + xx;
            const uint32_t p = MapPen(R, m, sy, X), pen = p % 16;
            if (p / 16 == pal && (pmask >> pen & 1) && pen != 15 && cg[(Y / 16) * gw + X / 16]) I[yy * bw + xx] = pen;
        }
    }
    for (size_t i = 0; i < frames.size(); i++) {
        const size_t X0 = i * (bw + 2);
        for (size_t yy = 0; yy < (std::min)(bh, H); yy++)
            for (size_t xx = 0; xx < bw && X0 + xx < W; xx++) {
                const uint32_t p = I[yy * bw + xx];
                o[yy * W + X0 + xx] = p == 0xFFFFFFFFu ? 0 : cl[i][p];
            }
    }
    return R.ok;
}

// ---- 4 MSH Rocky Mountains rapids
inline uint32_t Shade(uint32_t c, uint64_t bits) {   // floor(c * d), the product rounded to the nearest (even) double first
    const uint64_t e = bits >> 52 & 0x7FF, M = (uint64_t(1) << 52) | (bits & ((uint64_t(1) << 52) - 1));
    uint64_t P = c * M;
    if (!P) return 0;
    int nb = 0;
    for (uint64_t v = P; v; v >>= 1) nb++;
    if (nb > 53) {
        const int sh = nb - 53;
        uint64_t qv = P >> sh;
        const uint64_t rem = P & ((uint64_t(1) << sh) - 1), half = uint64_t(1) << (sh - 1);
        if (rem > half || (rem == half && (qv & 1))) qv++;
        P = qv << sh;
    }
    return 1075 - e >= 64 ? 0 : uint32_t(P >> (1075 - e));
}
inline bool Rapids(Rom& R, Rd& q, size_t W, size_t H, std::vector<uint32_t>& o, bool cut = false) {   // (cut: 6, 2026-12-24)
    const uint32_t ptab = q.Get<uint32_t>(), stage = q.Get<uint8_t>(), blocks = q.Get<uint32_t>(), chunks = q.Get<uint32_t>();
    const size_t tpx = q.Get<uint8_t>(), ct = q.Get<uint8_t>(), bc = q.Get<uint8_t>();
    const bool cm = q.Get<uint8_t>() != 0;
    const uint32_t codeoff = q.Get<uint32_t>();
    struct Cell { uint32_t mp; size_t x, y; };
    std::vector<Cell> cells(q.Get<uint8_t>());
    for (Cell& c : cells) { c.mp = q.Get<uint32_t>(); c.x = q.Get<uint16_t>(); c.y = q.Get<uint16_t>(); }
    const size_t ww = q.Get<uint16_t>(), wh = q.Get<uint16_t>(), EX = q.Get<uint16_t>(), m0 = q.Get<uint8_t>(), m1 = q.Get<uint8_t>(), cols = q.Get<uint8_t>();
    std::vector<uint64_t> sb(EX);
    for (uint64_t& s : sb) s = q.Get<uint64_t>();
    if (!q.ok || cells.empty() || !cols || !ww || !wh) return false;
    const uint64_t pb = R.U32(uint64_t(ptab) + 4 * stage);
    uint32_t col[512];
    for (size_t i = 0; i < 512; i++) col[i] = Argb(R.U16(pb + 2 * i));
    std::map<uint32_t, Map> maps;
    std::vector<uint16_t> A(cells.size() * ww * wh);
    for (size_t i = 0; i < cells.size(); i++) {
        auto it = maps.find(cells[i].mp);
        if (it == maps.end()) {
            Map m;
            if (!MakeMap(R, cells[i].mp, blocks, chunks, tpx, ct, bc, cm, codeoff, m)) return false;
            it = maps.emplace(cells[i].mp, std::move(m)).first;
        }
        const Map& m = it->second;
        if (cells[i].y + wh > m.rows * m.tpx || cells[i].x + ww > m.cols * m.tpx) return false;
        for (size_t y = 0; y < wh; y++)
            for (size_t x = 0; x < ww; x++) A[(i * wh + y) * ww + x] = uint16_t(MapPen(R, m, cells[i].y + y, cells[i].x + x));
    }
    if (!R.ok) return false;
    size_t r0 = wh, full = wh;   // the first row any cell shows something; the last row every cell covers (the least)
    for (size_t i = 0; i < cells.size(); i++) {
        size_t lastFull = wh;
        for (size_t y = 0; y < wh; y++) {
            bool any = false, all = true;
            for (size_t x = 0; x < ww; x++) { const bool op = A[(i * wh + y) * ww + x] % 16 != 15; any |= op; all &= op; }
            if (any) r0 = (std::min)(r0, y);
            if (all) lastFull = y;
        }
        if (lastFull == wh) return false;
        full = (std::min)(full, lastFull);
    }
    if (r0 > full) return false;
    size_t k = full + 1 - r0;
    if (cut) { r0 = q.Get<uint16_t>(); k = q.Get<uint16_t>(); if (!q.ok || r0 + k > wh) return false; }
    const size_t L = m0 - m1, Hc = k + EX;
    if (m0 <= m1 || k < m0 || EX > 4 * L) return false;
    std::vector<uint32_t> lut(256);
    for (size_t i = 0; i < cells.size(); i++) {
        const size_t Y = i / cols * Hc, X = i % cols * ww;
        if (Y + Hc > H || X + ww > W) return false;
        for (size_t y = 0; y < k; y++)
            for (size_t x = 0; x < ww; x++) o[(Y + y) * W + X + x] = Paint(A[(i * wh + r0 + y) * ww + x], col);
        for (size_t j = 0; j < EX; j++) {
            const size_t s = j / L, f = j % L, src = k - m0 + (s % 2 == 0 ? L - 1 - f : f);   // (rows k-m0 .. k-m1 mirrored, as is, ...)
            for (uint32_t v = 0; v < 256; v++) lut[v] = Shade(v, sb[j]);
            for (size_t x = 0; x < ww; x++) {
                const uint32_t v = o[(Y + src) * W + X + x];
                o[(Y + k + j) * W + X + x] = 0xFF000000u | lut[v >> 16 & 255] << 16 | lut[v >> 8 & 255] << 8 | lut[v & 255];
            }
        }
    }
    return true;
}

// ---- 5 MSH Latverian Submarine still floor
inline bool LvStill(Rom& R, Rd& q, size_t W, size_t H, std::vector<uint32_t>& o) {
    Sets sets;
    for (uint32_t& s : sets.a) s = q.Get<uint32_t>();
    const uint32_t stage = q.Get<uint8_t>();
    Map m;
    if (!LayerMap(R, q, m)) return false;
    const uint32_t tab = q.Get<uint32_t>();
    const size_t roff = q.Get<uint16_t>(), nrows = q.Get<uint16_t>(), RW = m.cols * m.tpx;
    const std::vector<uint32_t> base = StageRam(R, sets, stage);
    const uint64_t a0 = uint64_t(tab) + R.U16(tab);
    std::map<uint32_t, std::vector<uint32_t>> sc;
    for (size_t ri = 0; ri < nrows && q.ok; ri++) {
        const size_t y = q.Get<uint16_t>();
        const int64_t d = q.Get<int16_t>();
        q.Get<uint16_t>();   // (cover from: the first run starts there)
        const size_t R_ = q.Get<uint16_t>();
        std::vector<std::pair<size_t, uint32_t>> runs(q.Get<uint8_t>());
        for (auto& r : runs) { r.first = q.Get<uint16_t>(); r.second = q.Get<uint8_t>(); }
        if (!q.ok || y >= H || y + roff >= m.rows * m.tpx) return false;
        for (size_t k = 0; k < runs.size(); k++) {
            const uint32_t s = runs[k].second;
            auto it = sc.find(s);
            if (it == sc.end()) {
                std::vector<uint32_t> ram = base, c(512);
                if (!AnimApply(R, sets, stage, R.U32(a0 + 8 * uint64_t(s)), ram)) return false;
                for (size_t i = 0; i < 512; i++) c[i] = Argb(ram[1024 + i]);
                it = sc.emplace(s, std::move(c)).first;
            }
            const size_t x1 = (std::min)(k + 1 < runs.size() ? runs[k + 1].first : R_, W);
            for (size_t x = runs[k].first; x < x1; x++) {
                const size_t sx = size_t(((int64_t(x) + d) % int64_t(RW) + int64_t(RW)) % int64_t(RW));
                o[y * W + x] = Paint(MapPen(R, m, y + roff, sx), it->second.data());
            }
        }
    }
    return q.ok && R.ok;
}

// A kind 5 picture -> ARGB (w * h, starts as 0). False = damaged data or not the ROM it was made for.
inline bool Render(int sub, const uint8_t* data, size_t n, Rom& R, size_t w, size_t h, std::vector<uint32_t>& o) {
    o.assign(w * h, 0);
    Rd q{data, n};
    bool ok = false;
    if (sub == kCota) ok = Cota(R, q, w, h, o);
    else if (sub == kMvc) ok = Mvc(R, q, w, h, o);
    else if (sub == kBugle) ok = Bugle(R, q, w, h, o);
    else if (sub == kRapids) ok = Rapids(R, q, w, h, o);
    else if (sub == kRapids2) ok = Rapids(R, q, w, h, o, true);
    else if (sub == kLvStill) ok = LvStill(R, q, w, h, o);
    return ok && R.ok && q.ok && q.o == n;
}

}  // namespace cps2decode
