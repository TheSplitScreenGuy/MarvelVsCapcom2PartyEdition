// Unpacks the payload's compressed files (2026-12-17, src\tools\packfiles.py makes them). Codecs:
//   0 stored as it is
//   1 LZMA1 (lc 3, lp 0, pb 2, no header): the file itself
//   2 WAV: LZMA1 of { u32 bytes before the samples, u32 frames, u8 channels, u8 difference order 0-2, u8 right = right - left, u8 0,
//     the bytes before, every sample's low byte then every high byte (channel after channel), the bytes after }
//   3 / 4 picture: a lossless WebP (VP8L) -> PNG with the same pixels, colours under transparent pixels included (3 RGBA, 4 RGB)
//   5 a song: Vorbis packets -> a WAV of the same length (vorbis.h; the only one that isn't lossless)
// Each record carries a CRC32: of the file (1, 2), of the RGBA pixels (3, 4) or of the packed data (5: rounding may differ per compiler),
// checked before anything is written.
#pragma once
#include "rebuild.h"
#include "vorbis.h"

namespace unpack {
using rebuild::Bytes;

// ---- LZMA1, after the decoder in Igor Pavlov's LZMA specification (public domain)
class Lzma {
    const uint8_t *p_, *e_;
    uint32_t range_ = 0xFFFFFFFFu, code_ = 0;
    bool bad_ = false;
    using P = uint16_t;
    void Norm() {
        if (range_ < (1u << 24)) { range_ <<= 8; if (p_ >= e_) { bad_ = true; return; } code_ = code_ << 8 | *p_++; }
    }
    unsigned Bit(P& pr) {
        const uint32_t bound = (range_ >> 11) * pr;
        unsigned b;
        if (code_ < bound) { pr = P(pr + ((2048 - pr) >> 5)); range_ = bound; b = 0; }
        else { pr = P(pr - (pr >> 5)); code_ -= bound; range_ -= bound; b = 1; }
        Norm();
        return b;
    }
    unsigned Direct(int n) {
        unsigned r = 0;
        while (n--) { range_ >>= 1; code_ -= range_; const uint32_t t = 0u - (code_ >> 31); code_ += range_ & t; Norm(); r = (r << 1) + t + 1; }
        return r;
    }
    unsigned Tree(P* t, int bits) { unsigned m = 1; for (int i = 0; i < bits; i++) m = (m << 1) + Bit(t[m]); return m - (1u << bits); }
    unsigned Reverse(P* t, int bits) { unsigned m = 1, s = 0; for (int i = 0; i < bits; i++) { const unsigned b = Bit(t[m]); m = (m << 1) + b; s |= b << i; } return s; }
    struct Len { P c, c2, low[16][8], mid[16][8], high[256]; };
    unsigned Length(Len& l, unsigned ps) {
        if (!Bit(l.c)) return Tree(l.low[ps], 3);
        if (!Bit(l.c2)) return 8 + Tree(l.mid[ps], 3);
        return 16 + Tree(l.high, 8);
    }
    struct Probs { P lit[8][0x300], match[12][16], rep[12], g0[12], g1[12], g2[12], r0l[12][16], slot[4][64], align[16], pos[128]; Len len, rlen; };
public:
    Lzma(const uint8_t* p, size_t n) : p_(p), e_(p + n) {}
    bool Run(Bytes& out, size_t size) {
        constexpr int lc = 3, pb = 2;
        auto holder = std::vector<Probs>(1);
        Probs& q = holder[0];
        for (P *a = reinterpret_cast<P*>(&q), *b = a + sizeof(Probs) / sizeof(P); a < b; a++) *a = 1024;
        out.resize(size);
        uint8_t* o = out.data();
        size_t n = 0;
        if (e_ - p_ < 5 || *p_++ != 0) return false;
        for (int i = 0; i < 4; i++) code_ = code_ << 8 | *p_++;
        unsigned st = 0;
        size_t r0 = 0, r1 = 0, r2 = 0, r3 = 0;
        while (n < size && !bad_) {
            const unsigned ps = unsigned(n) & ((1u << pb) - 1);
            if (!Bit(q.match[st][ps])) {
                P* l = q.lit[n ? o[n - 1] >> (8 - lc) : 0];
                unsigned s = 1;
                if (st >= 7) {
                    unsigned m = o[n - r0 - 1];
                    do { const unsigned mb = m >> 7 & 1; m <<= 1; const unsigned b = Bit(l[((1 + mb) << 8) + s]); s = s << 1 | b; if (mb != b) break; } while (s < 0x100);
                }
                while (s < 0x100) s = s << 1 | Bit(l[s]);
                o[n++] = uint8_t(s);
                st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
                continue;
            }
            unsigned len;
            if (Bit(q.rep[st])) {
                if (!n) return false;
                if (!Bit(q.g0[st])) {
                    if (!Bit(q.r0l[st][ps])) {
                        st = st < 7 ? 9 : 11;
                        if (r0 >= n) return false;
                        o[n] = o[n - r0 - 1];
                        n++;
                        continue;
                    }
                } else {
                    size_t d;
                    if (!Bit(q.g1[st])) d = r1;
                    else { if (!Bit(q.g2[st])) d = r2; else { d = r3; r3 = r2; } r2 = r1; }
                    r1 = r0; r0 = d;
                }
                len = Length(q.rlen, ps);
                st = st < 7 ? 8 : 11;
            } else {
                r3 = r2; r2 = r1; r1 = r0;
                len = Length(q.len, ps);
                st = st < 7 ? 7 : 10;
                const unsigned slot = Tree(q.slot[len < 3 ? len : 3], 6);
                if (slot < 4) r0 = slot;
                else {
                    const int nb = int(slot >> 1) - 1;
                    uint32_t d = (2 | (slot & 1)) << nb;
                    if (slot < 14) d += Reverse(q.pos + d - slot, nb);
                    else { d += Direct(nb - 4) << 4; d += Reverse(q.align, 4); }
                    if (d == 0xFFFFFFFFu) return false;   // an end mark before the end
                    r0 = d;
                }
            }
            len += 2;
            if (r0 >= n || len > size - n) return false;
            for (; len--; n++) o[n] = o[n - r0 - 1];
        }
        return !bad_ && n == size;
    }
};

// ---- WAV
inline bool Wav(const uint8_t* p, size_t n, size_t size, Bytes& out) {
    Bytes b;
    if (!Lzma(p, n).Run(b, size + 12)) return false;
    const size_t head = rebuild::At<uint32_t>(b.data()), frames = rebuild::At<uint32_t>(b.data() + 4), ch = b[8];
    const int order = b[9];
    if (ch < 1 || ch > 2 || order > 2 || head > size || frames * ch * 2 > size - head) return false;
    const size_t cnt = frames * ch;
    const uint8_t *h = b.data() + 12, *lo = h + head, *hi = lo + cnt;
    out.resize(size);
    memcpy(out.data(), h, head);
    std::vector<uint16_t> s(cnt);
    for (size_t c = 0; c < ch; c++) {
        uint16_t v = 0, d = 0;
        for (size_t i = 0; i < frames; i++) {
            const uint16_t x = uint16_t(lo[c * frames + i] | hi[c * frames + i] << 8);
            if (order == 2) { d = uint16_t(d + x); v = uint16_t(v + d); } else v = order ? uint16_t(v + x) : x;
            s[i * ch + c] = uint16_t(c && b[10] ? v + s[i * ch] : v);
        }
    }
    memcpy(out.data() + head, s.data(), cnt * 2);
    memcpy(out.data() + head + cnt * 2, hi + cnt, size - head - cnt * 2);
    return true;
}

// ---- lossless WebP (VP8L), after the WebP Lossless Bitstream Specification. Pixels are 0xAARRGGBB.
class WebP {
    using Px = std::vector<uint32_t>;
    const uint8_t *p_ = nullptr, *e_ = nullptr;
    uint64_t bits_ = 0;
    int have_ = 0;
    size_t over_ = 0;
    void Fill() {
        if (e_ - p_ >= 8) { uint64_t v; memcpy(&v, p_, 8); bits_ |= v << have_; const int k = (63 - have_) >> 3; p_ += k; have_ += k * 8; return; }
        while (have_ <= 56) { if (p_ < e_) bits_ |= uint64_t(*p_++) << have_; else over_++; have_ += 8; }
    }
    uint32_t Read(int n) { if (have_ < n) Fill(); const uint32_t v = uint32_t(bits_ & ((uint64_t(1) << n) - 1)); bits_ >>= n; have_ -= n; return v; }
    bool Bad() const { return over_ > 8; }

    static constexpr int kRoot = 9;
    struct Code {
        uint16_t fast[1 << kRoot];   // symbol << 4 | length (0 = longer than kRoot)
        std::vector<uint16_t> sym;
        uint32_t first[17], count[17], index[17];
        int one = -1;
    };
    static bool Make(Code& c, const std::vector<uint8_t>& len) {
        uint32_t cnt[17] = {};
        int used = 0, last = 0;
        for (size_t i = 0; i < len.size(); i++) if (len[i]) { cnt[len[i]]++; used++; last = int(i); }
        if (!used) { c.one = 0; return true; }
        if (used == 1) { c.one = last; return true; }
        uint32_t code = 0, idx = 0, next[17], left = 1;
        for (int l = 1; l <= 15; l++) {
            left <<= 1;
            if (cnt[l] > left) return false;
            left -= cnt[l];
            code <<= 1; c.first[l] = next[l] = code; c.count[l] = cnt[l]; c.index[l] = idx; code += cnt[l]; idx += cnt[l];
        }
        if (left) return false;
        c.sym.resize(idx);
        memset(c.fast, 0, sizeof(c.fast));
        for (size_t i = 0; i < len.size(); i++) {
            const int l = len[i];
            if (!l) continue;
            const uint32_t v = next[l]++;
            c.sym[c.index[l] + v - c.first[l]] = uint16_t(i);
            if (l > kRoot) continue;
            uint32_t r = 0;
            for (int b = 0; b < l; b++) r |= (v >> b & 1) << (l - 1 - b);
            for (; r < (1u << kRoot); r += 1u << l) c.fast[r] = uint16_t(i << 4 | size_t(l));
        }
        return true;
    }
    uint32_t Sym(const Code& c) {
        if (c.one >= 0) return uint32_t(c.one);
        if (have_ < 15) Fill();
        if (const uint16_t f = c.fast[bits_ & ((1 << kRoot) - 1)]) { bits_ >>= f & 15; have_ -= f & 15; return f >> 4; }
        uint32_t v = 0;
        for (int l = 1; l <= 15; l++) {
            v = v << 1 | uint32_t(bits_ >> (l - 1) & 1);
            if (l > kRoot && v - c.first[l] < c.count[l]) { bits_ >>= l; have_ -= l; return c.sym[c.index[l] + v - c.first[l]]; }
        }
        over_ = 100;
        return 0;
    }
    bool ReadCode(Code& c, size_t alphabet) {
        std::vector<uint8_t> len(alphabet);
        if (Read(1)) {
            const int n = int(Read(1)) + 1;
            const uint32_t a = Read(Read(1) ? 8 : 1), b = n == 2 ? Read(8) : a;
            if (a >= alphabet || b >= alphabet) return false;
            len[a] = len[b] = 1;
            return Make(c, len);
        }
        static const uint8_t order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
        std::vector<uint8_t> cl(19);
        const int n = 4 + int(Read(4));
        for (int i = 0; i < n; i++) cl[order[i]] = uint8_t(Read(3));
        Code lc;
        if (!Make(lc, cl)) return false;
        size_t most = alphabet;
        if (Read(1)) { const int nb = 2 + 2 * int(Read(3)); most = 2 + Read(nb); if (most > alphabet) return false; }
        uint8_t prev = 8;
        for (size_t i = 0; i < alphabet && most--;) {
            const uint32_t s = Sym(lc);
            if (s < 16) { len[i++] = uint8_t(s); if (s) prev = uint8_t(s); continue; }
            size_t rep = s == 16 ? 3 + Read(2) : s == 17 ? 3 + Read(3) : 11 + Read(7);
            if (Bad() || i + rep > alphabet) return false;
            while (rep--) len[i++] = s == 16 ? prev : uint8_t(0);
        }
        return !Bad() && Make(c, len);
    }
    size_t Prefix(uint32_t s) {
        if (s < 4) return s + 1;
        const int x = int(s - 2) >> 1;
        return (size_t(2 + (s & 1)) << x) + Read(x) + 1;
    }
    struct Group { Code c[5]; };
    bool Image(size_t iw, size_t ih, bool top, Px& out) {
        const int cb = Read(1) ? int(Read(4)) : 0;
        if (cb > 11) return false;
        Px meta;
        int mb = 0;
        size_t groups = 1, mw = 0;
        if (top && Read(1)) {
            mb = int(Read(3)) + 2;
            mw = (iw + (size_t(1) << mb) - 1) >> mb;
            if (!Image(mw, (ih + (size_t(1) << mb) - 1) >> mb, false, meta)) return false;
            for (uint32_t& m : meta) { m = m >> 8 & 0xFFFF; if (m >= groups) groups = size_t(m) + 1; }
        }
        std::vector<Group> g(groups);
        for (Group& q : g) {
            const size_t al[5] = {280 + (cb ? size_t(1) << cb : 0), 256, 256, 256, 40};
            for (int i = 0; i < 5; i++) if (!ReadCode(q.c[i], al[i])) return false;
        }
        Px cache(cb ? size_t(1) << cb : 0);
        static const int8_t map[120][2] = {
            {0,1},{1,0},{1,1},{-1,1},{0,2},{2,0},{1,2},{-1,2},{2,1},{-2,1},{2,2},{-2,2},{0,3},{3,0},{1,3},{-1,3},{3,1},{-3,1},{2,3},{-2,3},
            {3,2},{-3,2},{0,4},{4,0},{1,4},{-1,4},{4,1},{-4,1},{3,3},{-3,3},{2,4},{-2,4},{4,2},{-4,2},{0,5},{3,4},{-3,4},{4,3},{-4,3},{5,0},
            {1,5},{-1,5},{5,1},{-5,1},{2,5},{-2,5},{5,2},{-5,2},{4,4},{-4,4},{3,5},{-3,5},{5,3},{-5,3},{0,6},{6,0},{1,6},{-1,6},{6,1},{-6,1},
            {2,6},{-2,6},{6,2},{-6,2},{4,5},{-4,5},{5,4},{-5,4},{3,6},{-3,6},{6,3},{-6,3},{0,7},{7,0},{1,7},{-1,7},{5,5},{-5,5},{7,1},{-7,1},
            {4,6},{-4,6},{6,4},{-6,4},{2,7},{-2,7},{7,2},{-7,2},{3,7},{-3,7},{7,3},{-7,3},{5,6},{-5,6},{6,5},{-6,5},{8,0},{4,7},{-4,7},{7,4},
            {-7,4},{8,1},{8,2},{6,6},{-6,6},{8,3},{5,7},{-5,7},{7,5},{-7,5},{8,4},{6,7},{-6,7},{7,6},{-7,6},{8,5},{7,7},{-7,7},{8,6},{8,7}};
        out.resize(iw * ih);
        uint32_t* o = out.data();
        const size_t end = iw * ih;
        size_t n = 0, x = 0, y = 0, seen = 0;
        const size_t mask = mb ? (size_t(1) << mb) - 1 : ~size_t(0);
        const Group* q = &g[0];
        auto remember = [&] { for (; seen < n; seen++) cache[0x1E35A7BDu * o[seen] >> (32 - cb)] = o[seen]; };
        while (n < end) {
            if (mb && !(x & mask)) q = &g[meta[(y >> mb) * mw + (x >> mb)]];
            const uint32_t s = Sym(q->c[0]);
            if (s < 256) {
                const uint32_t r = Sym(q->c[1]), b = Sym(q->c[2]), a = Sym(q->c[3]);
                o[n++] = a << 24 | r << 16 | s << 8 | b;
                if (++x == iw) { x = 0; y++; if (Bad()) return false; }
                continue;
            }
            if (s >= 280) {
                remember();
                o[n++] = cache[s - 280];
                if (++x == iw) { x = 0; y++; }
                continue;
            }
            size_t len = Prefix(s - 256);
            const size_t dc = Prefix(Sym(q->c[4]));
            ptrdiff_t d = dc > 120 ? ptrdiff_t(dc - 120) : map[dc - 1][0] + map[dc - 1][1] * ptrdiff_t(iw);
            if (d < 1) d = 1;
            if (Bad() || size_t(d) > n || len > end - n) return false;
            for (size_t i = 0; i < len; i++, n++) o[n] = o[n - size_t(d)];
            x += len;
            while (x >= iw) { x -= iw; y++; }
            if (mb && n < end) q = &g[meta[(y >> mb) * mw + (x >> mb)]];
        }
        return !Bad();
    }
    static uint32_t Add(uint32_t a, uint32_t b) { return ((a & 0xFF00FF00u) + (b & 0xFF00FF00u) & 0xFF00FF00u) | ((a & 0xFF00FFu) + (b & 0xFF00FFu) & 0xFF00FFu); }
    static uint32_t Avg(uint32_t a, uint32_t b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }
    static int Ch(uint32_t v, int s) { return int(v >> s & 255); }
    static uint32_t Clip(int v) { return uint32_t(v < 0 ? 0 : v > 255 ? 255 : v); }
    static uint32_t Predict(int m, uint32_t L, uint32_t T, uint32_t TR, uint32_t TL) {
        switch (m) {
            case 1: return L;
            case 2: return T;
            case 3: return TR;
            case 4: return TL;
            case 5: return Avg(Avg(L, TR), T);
            case 6: return Avg(L, TL);
            case 7: return Avg(L, T);
            case 8: return Avg(TL, T);
            case 9: return Avg(T, TR);
            case 10: return Avg(Avg(L, TL), Avg(T, TR));
            case 11: {
                int pl = 0, pt = 0;
                for (int s = 0; s < 32; s += 8) { pl += abs(Ch(T, s) - Ch(TL, s)); pt += abs(Ch(L, s) - Ch(TL, s)); }
                return pl < pt ? L : T;
            }
            case 12: { uint32_t r = 0; for (int s = 0; s < 32; s += 8) r |= Clip(Ch(L, s) + Ch(T, s) - Ch(TL, s)) << s; return r; }
            case 13: { const uint32_t a = Avg(L, T); uint32_t r = 0; for (int s = 0; s < 32; s += 8) r |= Clip(Ch(a, s) + (Ch(a, s) - Ch(TL, s)) / 2) << s; return r; }
            default: return 0xFF000000u;
        }
    }
public:
    size_t w = 0, h = 0;
    bool Run(const uint8_t* p, size_t n, Px& px) {
        if (n < 25 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WEBPVP8L", 8) || p[20] != 0x2F) return false;
        const size_t len = rebuild::At<uint32_t>(p + 16);
        if (len > n - 20) return false;
        p_ = p + 21; e_ = p + 20 + len;
        w = Read(14) + 1; h = Read(14) + 1;
        Read(1);
        if (Read(3)) return false;
        struct T { int type, bits; size_t w; Px d; };
        std::vector<T> ts;
        size_t cw = w;
        while (Read(1)) {
            if (ts.size() == 4) return false;
            T t{int(Read(2)), 0, cw, {}};
            if (t.type < 2) {
                t.bits = int(Read(3)) + 2;
                const size_t r = (size_t(1) << t.bits) - 1;
                if (!Image((cw + r) >> t.bits, (h + r) >> t.bits, false, t.d)) return false;
            } else if (t.type == 3) {
                const size_t k = Read(8) + 1;
                if (!Image(k, 1, false, t.d)) return false;
                for (size_t i = 1; i < k; i++) t.d[i] = Add(t.d[i], t.d[i - 1]);
                t.bits = k <= 2 ? 3 : k <= 4 ? 2 : k <= 16 ? 1 : 0;
                t.d.resize(256);
                cw = (cw + (size_t(1) << t.bits) - 1) >> t.bits;
            }
            ts.push_back(std::move(t));
        }
        if (!Image(cw, h, true, px)) return false;
        while (!ts.empty()) {
            const T t = std::move(ts.back());
            ts.pop_back();
            const size_t bw = t.type < 2 ? (t.w + (size_t(1) << t.bits) - 1) >> t.bits : 0;
            uint32_t* o = px.data();
            if (t.type == 0) {
                for (size_t y = 0; y < h; y++)
                    for (size_t x = 0; x < t.w; x++, o++) {
                        if (!y) { *o = Add(*o, x ? o[-1] : 0xFF000000u); continue; }
                        const uint32_t* up = o - t.w;
                        if (!x) { *o = Add(*o, *up); continue; }
                        *o = Add(*o, Predict(int(t.d[(y >> t.bits) * bw + (x >> t.bits)] >> 8 & 15), o[-1], up[0], up[1], up[-1]));
                    }
            } else if (t.type == 1) {
                for (size_t y = 0; y < h; y++)
                    for (size_t x = 0; x < t.w; x++, o++) {
                        const uint32_t m = t.d[(y >> t.bits) * bw + (x >> t.bits)];
                        auto f = [](uint32_t a, uint32_t c) { return int(int8_t(a)) * int(int8_t(c)) >> 5; };
                        const uint32_t g = *o >> 8 & 255, r = (*o >> 16) + uint32_t(f(m, g)) & 255, b = *o + uint32_t(f(m >> 8, g) + f(m >> 16, r)) & 255;
                        *o = *o & 0xFF00FF00u | r << 16 | b;
                    }
            } else if (t.type == 2) {
                for (uint32_t& v : px) { const uint32_t g = v >> 8 & 255; v = v & 0xFF00FF00u | ((v & 0xFF00FFu) + (g << 16 | g) & 0xFF00FFu); }
            } else {
                const size_t from = (t.w + (size_t(1) << t.bits) - 1) >> t.bits;
                const int each = 8 >> t.bits;
                Px q(t.w * h);
                for (size_t y = 0; y < h; y++)
                    for (size_t x = 0; x < t.w; x++)
                        q[y * t.w + x] = t.d[px[y * from + (x >> t.bits)] >> 8 >> ((x & ((size_t(1) << t.bits) - 1)) * size_t(each)) & ((1u << each) - 1)];
                px.swap(q);
            }
        }
        return px.size() == w * h;
    }
};

// ---- one payload file -> path (pictures) or bytes. false = damaged data / couldn't write
inline uint32_t PixelCrc(const std::vector<uint32_t>& px) { return rebuild::Crc32(reinterpret_cast<const uint8_t*>(px.data()), px.size() * 4); }   // B, G, R, A bytes
inline bool ToBytes(int codec, const uint8_t* p, size_t n, size_t size, uint32_t crc, Bytes& out) {
    if (codec == 5) return rebuild::Crc32(p, n) == crc && Song(p, n, size, out);
    if (codec == 0) out.assign(p, p + n);
    else if (codec == 1) { if (!Lzma(p, n).Run(out, size)) return false; }
    else if (codec == 2) { if (!Wav(p, n, size, out)) return false; }
    else return false;
    return out.size() == size && rebuild::Crc32(out.data(), out.size()) == crc;
}
#if !MVC2_WIN
inline bool PictureToFile(IWICImagingFactory*, int codec, const uint8_t* p, size_t n, uint32_t crc, const std::wstring& path) {
    WebP d;
    std::vector<uint32_t> px;
    if (!d.Run(p, n, px) || PixelCrc(px) != crc) return false;
    const unsigned bpp = codec == 4 ? 3u : 4u;
    const uint8_t* src = reinterpret_cast<const uint8_t*>(px.data());
    Bytes rgb;
    if (bpp == 3) { rgb.resize(px.size() * 3); for (size_t i = 0; i < px.size(); i++) memcpy(&rgb[i * 3], src + i * 4, 3); src = rgb.data(); }
    return png::Write(rebuild::SysPath(path), unsigned(d.w), unsigned(d.h), src, bpp);
}
#else
inline bool PictureToFile(IWICImagingFactory* wic, int codec, const uint8_t* p, size_t n, uint32_t crc, const std::wstring& path) {
    WebP d;
    std::vector<uint32_t> px;
    if (!d.Run(p, n, px) || PixelCrc(px) != crc) return false;
    const UINT w = UINT(d.w), h = UINT(d.h), bpp = codec == 4 ? 3u : 4u;
    const uint8_t* src = reinterpret_cast<const uint8_t*>(px.data());
    Bytes rgb;
    if (bpp == 3) { rgb.resize(px.size() * 3); for (size_t i = 0; i < px.size(); i++) memcpy(&rgb[i * 3], src + i * 4, 3); src = rgb.data(); }
    IWICStream* st = nullptr;
    IWICBitmapEncoder* en = nullptr;
    IWICBitmapFrameEncode* fr = nullptr;
    const WICPixelFormatGUID wantPf = bpp == 3 ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA;
    WICPixelFormatGUID pf = wantPf;
    bool ok = SUCCEEDED(wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &en)) && SUCCEEDED(en->Initialize(st, WICBitmapEncoderNoCache)) &&
              SUCCEEDED(en->CreateNewFrame(&fr, nullptr)) && SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(w, h)) &&
              SUCCEEDED(fr->SetPixelFormat(&pf)) && IsEqualGUID(pf, wantPf);
    for (UINT y = 0; ok && y < h;) {   // in strips (WritePixels takes a UINT size)
        const UINT k = h - y < 256 ? h - y : 256;
        ok = SUCCEEDED(fr->WritePixels(k, w * bpp, k * w * bpp, const_cast<BYTE*>(src + size_t(y) * w * bpp)));
        y += k;
    }
    ok = ok && SUCCEEDED(fr->Commit()) && SUCCEEDED(en->Commit());
    if (fr) fr->Release();
    if (en) en->Release();
    if (st) st->Release();
    return ok;
}
#endif
}  // namespace unpack
