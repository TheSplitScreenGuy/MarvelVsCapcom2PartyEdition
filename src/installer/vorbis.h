// Ogg Vorbis audio packets -> 16-bit samples, written after the Vorbis I specification (Xiph.Org, free to implement). 2026-12-23
// Only what libvorbis writes: floor type 1, residues 0-2, one or two channels. The Ogg pages are already taken off (packfiles.py).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace unpack {
class Vorbis {
    // ---- bits, lowest first; past the end of a packet: zeros and end_
    const uint8_t* p_ = nullptr;
    size_t n_ = 0, at_ = 0;   // bytes, bit position
    bool end_ = false;
    uint32_t Peek32() const {
        uint64_t v = 0;
        const size_t b = at_ >> 3;
        if (b + 8 <= n_) memcpy(&v, p_ + b, 8);
        else for (size_t i = 0; b + i < n_ && i < 8; i++) v |= uint64_t(p_[b + i]) << (8 * i);
        return uint32_t(v >> (at_ & 7));
    }
    void Skip(int n) { at_ += size_t(n); if (at_ > n_ * 8) end_ = true; }
    uint32_t Get(int n) {
        if (!n) return 0;
        const uint32_t v = Peek32();
        Skip(n);
        return end_ ? 0 : n == 32 ? v : v & ((1u << n) - 1);
    }
    void Open(const uint8_t* p, size_t n) { p_ = p; n_ = n; at_ = 0; end_ = false; }
    static int Ilog(uint32_t v) { int n = 0; while (v) { n++; v >>= 1; } return n; }
    static uint32_t Rev(uint32_t v) {
        v = (v >> 16) | (v << 16); v = (v >> 8 & 0x00FF00FFu) | (v & 0x00FF00FFu) << 8; v = (v >> 4 & 0x0F0F0F0Fu) | (v & 0x0F0F0F0Fu) << 4;
        v = (v >> 2 & 0x33333333u) | (v & 0x33333333u) << 2; return (v >> 1 & 0x55555555u) | (v & 0x55555555u) << 1;
    }

    // ---- code books
    static constexpr int kFast = 10;
    struct Book {
        uint32_t dims = 0, entries = 0;
        std::vector<int32_t> fast;                       // entry << 6 | length, -1 = longer
        struct Long { uint32_t code; int32_t entry; int len; };   // the code at the top of 32 bits, sorted
        std::vector<Long> all;
        std::vector<float> vec;                          // entries x dims, empty = no values
    };
    static float Float32(uint32_t x) {
        const double m = double(x & 0x1FFFFF);
        return float(std::ldexp(x & 0x80000000u ? -m : m, int((x & 0x7FE00000u) >> 21) - 788));
    }
    bool ReadBook(Book& b) {
        if (Get(24) != 0x564342) return false;
        b.dims = Get(16); b.entries = Get(24);
        if (!b.entries || !b.dims || b.entries > 65536 || b.dims > 256) return false;
        std::vector<uint8_t> len(b.entries);
        if (Get(1)) {   // ordered
            int l = int(Get(5)) + 1;
            for (uint32_t i = 0; i < b.entries; l++) {
                const uint32_t k = Get(Ilog(b.entries - i));
                if (end_ || l > 32 || k > b.entries - i) return false;
                for (uint32_t j = 0; j < k; j++) len[i++] = uint8_t(l);
            }
        } else {
            const bool sparse = Get(1) != 0;
            for (uint8_t& l : len) if (!sparse || Get(1)) l = uint8_t(Get(5) + 1);
        }
        const uint32_t type = Get(4);
        if (type > 2 || end_) return false;
        if (type) {
            const float lo = Float32(Get(32)), step = Float32(Get(32));
            const int bits = int(Get(4)) + 1;
            const bool seq = Get(1) != 0;
            size_t nv = size_t(b.entries) * b.dims;
            if (type == 1) {   // the largest nv with nv ^ dims <= entries
                for (nv = 1;; nv++) {
                    uint64_t w = 1;
                    for (uint32_t i = 0; i < b.dims && w <= b.entries; i++) w *= nv + 1;
                    if (w > b.entries) break;
                }
            }
            if (nv > (n_ * 8)) return false;
            std::vector<float> m(nv);
            for (float& v : m) v = float(Get(bits));
            if (end_) return false;
            b.vec.resize(size_t(b.entries) * b.dims);
            for (uint32_t e = 0; e < b.entries; e++) {
                float last = 0;
                size_t div = 1;
                for (uint32_t j = 0; j < b.dims; j++) {
                    const size_t o = type == 1 ? e / div % nv : size_t(e) * b.dims + j;
                    const float v = m[o] * step + lo + last;
                    if (seq) last = v;
                    b.vec[size_t(e) * b.dims + j] = v;
                    if (type == 1 && div <= b.entries) div *= nv;
                }
            }
        }
        // each entry takes the lowest free code of its length
        uint32_t mark[33] = {};
        b.fast.assign(size_t(1) << kFast, -1);
        for (uint32_t i = 0; i < b.entries; i++) {
            const int l = len[i];
            if (!l) continue;
            uint32_t c = mark[l];
            if (l < 32 && c >> l) return false;
            const uint32_t top = c << (32 - l);
            b.all.push_back({top, int32_t(i), l});
            if (l <= kFast) for (uint32_t r = Rev(top); r < (1u << kFast); r += 1u << l) b.fast[r] = int32_t(i << 6 | uint32_t(l));
            for (int j = l; j > 0; j--) {
                if (mark[j] & 1) { if (j == 1) mark[1]++; else mark[j] = mark[j - 1] << 1; break; }
                mark[j]++;
            }
            for (int j = l + 1; j < 33; j++) {
                if (mark[j] >> 1 != c) break;
                c = mark[j];
                mark[j] = mark[j - 1] << 1;
            }
        }
        std::sort(b.all.begin(), b.all.end(), [](const Book::Long& x, const Book::Long& y) { return x.code < y.code; });
        return !b.all.empty();
    }
    int Decode(const Book& b) {   // -1 = the packet is over
        const uint32_t w = Peek32();
        const int32_t f = b.fast[w & ((1u << kFast) - 1)];
        if (f >= 0) { Skip(f & 63); return end_ ? -1 : f >> 6; }
        // Peek32 has at least 32 bits (8 bytes less the odd bits), enough for the longest code
        const uint32_t v = Rev(w);
        auto it = std::upper_bound(b.all.begin(), b.all.end(), v, [](uint32_t x, const Book::Long& q) { return x < q.code; });
        if (it == b.all.begin()) { end_ = true; return -1; }
        --it;
        if (it->len < 32 && (v ^ it->code) >> (32 - it->len)) { end_ = true; return -1; }
        Skip(it->len);
        return end_ ? -1 : it->entry;
    }

    // ---- set-up
    struct Floor {
        std::vector<int> part;
        int dim[16] = {}, sub[16] = {}, master[16] = {}, books[16][8] = {}, mult = 1;
        std::vector<int> x, order, lo, hi;
    };
    struct Residue { int type = 0; uint32_t begin = 0, end = 0, size = 1, classes = 1; int book = 0; std::vector<int> books; };   // classes x 8, -1 = none
    struct Mapping { std::vector<std::pair<int, int>> pairs; int mux[2] = {}; int floor[16] = {}, residue[16] = {}; };
    struct Mode { bool big = false; int map = 0; };
    int ch_ = 0;
    size_t bs_[2] = {};
    std::vector<Book> books_;
    std::vector<Floor> floors_;
    std::vector<Residue> res_;
    std::vector<Mapping> maps_;
    std::vector<Mode> modes_;
    bool BookOk(int b, bool values) const { return b >= 0 && size_t(b) < books_.size() && (!values || !books_[size_t(b)].vec.empty()); }
    bool Setup() {
        books_.resize(Get(8) + 1);
        for (Book& b : books_) if (!ReadBook(b)) return false;
        for (int n = int(Get(6)) + 1; n--;) if (Get(16)) return false;
        floors_.resize(Get(6) + 1);
        for (Floor& f : floors_) {
            if (Get(16) != 1) return false;
            f.part.resize(Get(5));
            int most = -1;
            for (int& c : f.part) { c = int(Get(4)); most = (std::max)(most, c); }
            for (int c = 0; c <= most; c++) {
                f.dim[c] = int(Get(3)) + 1; f.sub[c] = int(Get(2));
                if (f.sub[c] && !BookOk(f.master[c] = int(Get(8)), false)) return false;
                for (int k = 0; k < 1 << f.sub[c]; k++) if ((f.books[c][k] = int(Get(8)) - 1) >= 0 && !BookOk(f.books[c][k], false)) return false;
            }
            f.mult = int(Get(2)) + 1;
            const int rb = int(Get(4));
            f.x = {0, 1 << rb};
            for (int c : f.part) for (int k = 0; k < f.dim[c]; k++) f.x.push_back(int(Get(rb)));
            const size_t n = f.x.size();
            f.order.resize(n); f.lo.assign(n, 0); f.hi.assign(n, 1);
            for (size_t i = 0; i < n; i++) f.order[i] = int(i);
            std::sort(f.order.begin(), f.order.end(), [&](int a, int b) { return f.x[size_t(a)] < f.x[size_t(b)]; });
            for (size_t i = 1; i < n; i++) if (f.x[size_t(f.order[i])] == f.x[size_t(f.order[i - 1])]) return false;
            for (size_t i = 2; i < n; i++)
                for (size_t j = 0; j < i; j++) {
                    if (f.x[j] < f.x[i] && f.x[j] > f.x[size_t(f.lo[i])]) f.lo[i] = int(j);
                    if (f.x[j] > f.x[i] && f.x[j] < f.x[size_t(f.hi[i])]) f.hi[i] = int(j);
                }
        }
        res_.resize(Get(6) + 1);
        for (Residue& r : res_) {
            r.type = int(Get(16));
            r.begin = Get(24); r.end = Get(24); r.size = Get(24) + 1; r.classes = Get(6) + 1; r.book = int(Get(8));
            if (r.type > 2 || r.end < r.begin || !BookOk(r.book, false)) return false;
            std::vector<uint32_t> casc(r.classes);
            for (uint32_t& c : casc) { c = Get(3); if (Get(1)) c |= Get(5) << 3; }
            r.books.assign(size_t(r.classes) * 8, -1);
            for (size_t c = 0; c < r.classes; c++)
                for (size_t k = 0; k < 8; k++)
                    if (casc[c] >> k & 1) {
                        const int b = int(Get(8));
                        if (!BookOk(b, true) || r.size % books_[size_t(b)].dims) return false;
                        r.books[c * 8 + k] = b;
                    }
        }
        maps_.resize(Get(6) + 1);
        for (Mapping& m : maps_) {
            if (Get(16)) return false;
            const int subs = Get(1) ? int(Get(4)) + 1 : 1;
            if (Get(1)) {
                m.pairs.resize(Get(8) + 1);
                const int b = Ilog(uint32_t(ch_ - 1));
                for (auto& q : m.pairs) { q.first = int(Get(b)); q.second = int(Get(b)); if (q.first == q.second || q.first >= ch_ || q.second >= ch_) return false; }
            }
            if (Get(2)) return false;
            if (subs > 1) for (int c = 0; c < ch_; c++) if ((m.mux[c] = int(Get(4))) >= subs) return false;
            for (int s = 0; s < subs; s++) {
                Get(8); m.floor[s] = int(Get(8)); m.residue[s] = int(Get(8));
                if (size_t(m.floor[s]) >= floors_.size() || size_t(m.residue[s]) >= res_.size()) return false;
            }
        }
        modes_.resize(Get(6) + 1);
        for (Mode& m : modes_) { m.big = Get(1) != 0; if (Get(16) || Get(16)) return false; m.map = int(Get(8)); if (size_t(m.map) >= maps_.size()) return false; }
        return Get(1) && !end_;
    }

    // ---- one block
    static int Point(int x0, int y0, int x1, int y1, int x) { const int d = y1 - y0, o = std::abs(d) * (x - x0) / (x1 - x0); return d < 0 ? y0 - o : y0 + o; }
    bool ReadFloor(const Floor& f, std::vector<int>& y) {   // false = a silent channel
        static const int range[4] = {256, 128, 86, 64};
        if (!Get(1)) return false;
        const int bits = Ilog(uint32_t(range[f.mult - 1] - 1));
        y.clear();
        y.push_back(int(Get(bits))); y.push_back(int(Get(bits)));
        for (int c : f.part) {
            int v = 0;
            if (f.sub[c] && (v = Decode(books_[size_t(f.master[c])])) < 0) return false;
            for (int k = 0; k < f.dim[c]; k++) {
                const int b = f.books[c][v & ((1 << f.sub[c]) - 1)];
                v >>= f.sub[c];
                const int q = b >= 0 ? Decode(books_[size_t(b)]) : 0;
                if (q < 0) return false;
                y.push_back(q);
            }
        }
        return !end_;
    }
    void ApplyFloor(const Floor& f, const std::vector<int>& y, float* v, int n) {
        static const int range[4] = {256, 128, 86, 64};
        const int r = range[f.mult - 1];
        const size_t k = f.x.size();
        std::vector<int> fy(y);
        std::vector<char> on(k, 0);
        on[0] = on[1] = 1;
        for (size_t i = 2; i < k; i++) {
            const size_t l = size_t(f.lo[i]), h = size_t(f.hi[i]);
            const int pr = Point(f.x[l], fy[l], f.x[h], fy[h], f.x[i]), q = y[i], up = r - pr, down = pr;
            if (!q) { fy[i] = pr; continue; }
            on[l] = on[h] = on[i] = 1;
            if (q >= 2 * (std::min)(up, down)) fy[i] = up > down ? q - down + pr : pr - q + up - 1;
            else fy[i] = q & 1 ? pr - (q + 1) / 2 : pr + q / 2;
        }
        auto gain = [&](int g) { return db_[size_t(g < 0 ? 0 : g > 255 ? 255 : g)]; };
        int x0 = 0, y0 = fy[0] * f.mult;
        for (size_t i = 1; i < k; i++) {
            const size_t o = size_t(f.order[i]);
            if (!on[o]) continue;
            const int x1 = f.x[o], y1 = fy[o] * f.mult, dy = y1 - y0, adx = x1 - x0, base = dy / adx, sy = dy < 0 ? base - 1 : base + 1, ady = std::abs(dy) - std::abs(base) * adx;
            for (int x = x0, e = 0, g = y0; x < x1 && x < n; x++) {
                v[x] *= gain(g);
                e += ady;
                if (e >= adx) { e -= adx; g += sy; } else g += base;
            }
            x0 = x1; y0 = y1;
        }
        for (int x = x0; x < n; x++) v[x] *= gain(y0);
    }
    void ReadResidue(const Residue& r, const std::vector<float*>& v, size_t n) {   // v: null = skip that channel
        if (std::find_if(v.begin(), v.end(), [](float* q) { return q != nullptr; }) == v.end()) return;
        std::vector<float> mix;
        std::vector<float*> d = v;
        size_t len = n;
        if (r.type == 2) { len = n * v.size(); mix.assign(len, 0.f); d.assign(1, mix.data()); }
        const size_t from = (std::min)(size_t(r.begin), len), to = (std::min)(size_t(r.end), len), parts = (to - from) / r.size;
        const Book& cb = books_[size_t(r.book)];
        std::vector<std::vector<uint8_t>> cls(d.size(), std::vector<uint8_t>(parts + cb.dims));
        for (size_t pass = 0; pass < 8 && !end_; pass++)
            for (size_t pc = 0; pc < parts && !end_;) {
                if (!pass)
                    for (size_t c = 0; c < d.size() && !end_; c++) {
                        if (!d[c]) continue;
                        int t = Decode(cb);
                        if (t < 0) break;
                        for (size_t i = cb.dims; i--; t /= int(r.classes)) cls[c][pc + i] = uint8_t(t % int(r.classes));
                    }
                for (size_t i = 0; i < cb.dims && pc < parts && !end_; i++, pc++)
                    for (size_t c = 0; c < d.size() && !end_; c++) {
                        if (!d[c]) continue;
                        const int bi = r.books[size_t(cls[c][pc]) * 8 + pass];
                        if (bi < 0) continue;
                        const Book& b = books_[size_t(bi)];
                        float* o = d[c] + from + pc * r.size;
                        const size_t steps = r.size / b.dims;
                        for (size_t s = 0; s < steps; s++) {
                            const int e = Decode(b);
                            if (e < 0) break;
                            const float* q = &b.vec[size_t(e) * b.dims];
                            if (r.type == 0) for (size_t j = 0; j < b.dims; j++) o[s + j * steps] += q[j];
                            else for (size_t j = 0; j < b.dims; j++) o[s * b.dims + j] += q[j];
                        }
                    }
            }
        if (r.type == 2) for (size_t c = 0; c < v.size(); c++) if (v[c]) for (size_t i = 0; i < n; i++) v[c][i] = mix[i * v.size() + c];
    }

    // ---- inverse MDCT: m values -> 2 m samples, through a DCT-IV by a complex FFT of m / 2
    struct Cx { float r, i; };
    struct Trans { size_t m = 0; std::vector<Cx> pre, post, tw; std::vector<uint32_t> rev; std::vector<float> win; };
    Trans tr_[2];
    std::vector<float> db_;
    static constexpr double kPi_ = 3.14159265358979323846;
    static void Prepare(Trans& t, size_t bs) {
        const size_t m = t.m = bs / 2, h = m / 2;
        t.pre.resize(h); t.post.resize(h); t.tw.resize(h / 2 + 1); t.rev.resize(h); t.win.resize(m);
        for (size_t k = 0; k < h; k++) {
            const double a = -kPi_ * double(k) / double(m), b = -kPi_ * (double(k) + .25) / double(m);
            t.pre[k] = {float(std::cos(a)), float(std::sin(a))}; t.post[k] = {float(std::cos(b)), float(std::sin(b))};
        }
        for (size_t k = 0; k < h / 2; k++) { const double a = -2 * kPi_ * double(k) / double(h); t.tw[k] = {float(std::cos(a)), float(std::sin(a))}; }
        const int lg = Ilog(uint32_t(h)) - 1;
        for (size_t k = 0; k < h; k++) t.rev[k] = lg ? Rev(uint32_t(k)) >> (32 - lg) : 0;
        for (size_t k = 0; k < m; k++) { const double s = std::sin((double(k) + .5) / double(m) * kPi_ / 2); t.win[k] = float(std::sin(kPi_ / 2 * s * s)); }
    }
    static Cx Mul(Cx a, Cx b) { return {a.r * b.r - a.i * b.i, a.r * b.i + a.i * b.r}; }
    static void Inverse(const Trans& t, const float* x, float* y) {
        const size_t m = t.m, h = m / 2;
        std::vector<Cx> z(h);
        std::vector<float> u(m);
        for (size_t k = 0; k < h; k++) z[t.rev[k]] = Mul({x[2 * k], x[m - 1 - 2 * k]}, t.pre[k]);
        for (size_t s = 1; s < h; s *= 2)
            for (size_t a = 0; a < h; a += 2 * s)
                for (size_t k = 0; k < s; k++) {
                    const Cx p = z[a + k], q = Mul(z[a + k + s], t.tw[k * (h / (2 * s))]);
                    z[a + k] = {p.r + q.r, p.i + q.i}; z[a + k + s] = {p.r - q.r, p.i - q.i};
                }
        for (size_t k = 0; k < h; k++) { const Cx q = Mul(z[k], t.post[k]); u[2 * k] = q.r; u[m - 1 - 2 * k] = -q.i; }
        for (size_t i = 0; i < 2 * m; i++) { const size_t j = i + m / 2; y[i] = j < m ? u[j] : j < 2 * m ? -u[2 * m - 1 - j] : -u[j - 2 * m]; }
    }

public:
    // The packets one after the other (the three headers first), their lengths in len; exactly `frames` frames of `ch` channels into out.
    bool Run(const uint8_t* p, size_t n, const std::vector<uint16_t>& len, size_t frames, int ch, int16_t* out) {
        size_t sum = 0;
        for (uint16_t l : len) sum += l;
        if (len.size() < 5 || sum > n || ch < 1 || ch > 2) return false;
        ch_ = ch;
        for (int i = 0; i < 3; p += len[size_t(i)], i++) {
            if (len[size_t(i)] < 7 || p[0] != 1 + 2 * i || memcmp(p + 1, "vorbis", 6)) return false;
            Open(p + 7, size_t(len[size_t(i)]) - 7);
            if (i == 0) {
                if (Get(32) || int(Get(8)) != ch) return false;
                Get(32); Get(32); Get(32); Get(32);
                const uint32_t a = Get(4), b = Get(4);
                if (a < 6 || b < a || b > 13 || !Get(1)) return false;
                bs_[0] = size_t(1) << a; bs_[1] = size_t(1) << b;
            } else if (i == 2 && !Setup()) return false;
        }
        for (int i = 0; i < 2; i++) Prepare(tr_[i], bs_[i]);
        db_.resize(256);
        for (int i = 0; i < 256; i++) db_[size_t(i)] = float(std::exp(std::log(1.0649863e-07) * double(255 - i) / 255.0));
        const int mb = Ilog(uint32_t(modes_.size() - 1));
        const size_t chs = size_t(ch);
        std::vector<std::vector<float>> spec(chs, std::vector<float>(bs_[1] / 2)), now(chs, std::vector<float>(bs_[1])), old = now;
        std::vector<std::vector<int>> fy(chs);
        size_t done = 0, before = 0;
        for (size_t k = 3; k < len.size() && done < frames; p += len[k], k++) {
            Open(p, len[k]);
            if (Get(1)) return false;
            const uint32_t mi = Get(mb);
            if (end_ || mi >= modes_.size()) return false;
            const Mode& mo = modes_[mi];
            const Mapping& mp = maps_[size_t(mo.map)];
            const size_t bs = bs_[mo.big], h = bs / 2;
            size_t left = bs, right = bs;   // the lengths of the slopes
            if (mo.big) { if (!Get(1)) left = bs_[0]; if (!Get(1)) right = bs_[0]; }
            bool has[2] = {}, use[2] = {};
            for (int c = 0; c < ch; c++) {
                has[c] = use[c] = ReadFloor(floors_[size_t(mp.floor[mp.mux[c]])], fy[size_t(c)]);
                std::fill(spec[size_t(c)].begin(), spec[size_t(c)].end(), 0.f);
            }
            for (auto& q : mp.pairs) if (use[q.first] || use[q.second]) use[q.first] = use[q.second] = true;
            const int subs = 1 + (ch > 1 ? (std::max)(mp.mux[0], mp.mux[1]) : mp.mux[0]);
            for (int s = 0; s < subs; s++) {
                std::vector<float*> v;
                bool any = false;
                const Residue& r = res_[size_t(mp.residue[s])];
                for (int c = 0; c < ch; c++) if (mp.mux[c] == s) { any = any || use[c]; v.push_back(use[c] ? spec[size_t(c)].data() : nullptr); }
                if (any) ReadResidue(r, v, h);
            }
            for (size_t q = mp.pairs.size(); q--;) {
                float *m = spec[size_t(mp.pairs[q].first)].data(), *a = spec[size_t(mp.pairs[q].second)].data();
                for (size_t i = 0; i < h; i++) {
                    const float M = m[i], A = a[i];
                    if (M > 0) { if (A > 0) a[i] = M - A; else { a[i] = M; m[i] = M + A; } }
                    else { if (A > 0) a[i] = M + A; else { a[i] = M; m[i] = M - A; } }
                }
            }
            const std::vector<float>&wl = tr_[left == bs_[1] && mo.big].win, &wr = tr_[right == bs_[1] && mo.big].win;
            const size_t l0 = bs / 4 - left / 4, r0 = bs * 3 / 4 - right / 4;
            for (size_t c = 0; c < size_t(ch); c++) {
                float* y = now[c].data();
                if (has[c]) ApplyFloor(floors_[size_t(mp.floor[mp.mux[c]])], fy[c], spec[c].data(), int(h));
                else std::fill(spec[c].begin(), spec[c].end(), 0.f);
                Inverse(tr_[mo.big], spec[c].data(), y);
                std::fill(y, y + l0, 0.f);
                for (size_t i = 0; i < left / 2; i++) y[l0 + i] *= wl[i];
                for (size_t i = 0; i < right / 2; i++) y[r0 + i] *= wr[right / 2 - 1 - i];
                std::fill(y + r0 + right / 2, y + bs, 0.f);
            }
            if (before) {   // from the middle of the block before to the middle of this one
                const size_t cnt = before / 4 + bs / 4;
                const ptrdiff_t o = ptrdiff_t(bs / 4) - ptrdiff_t(before / 4);
                for (size_t i = 0; i < cnt && done < frames; i++, done++)
                    for (size_t c = 0; c < size_t(ch); c++) {
                        float v = i < before / 2 ? old[c][before / 2 + i] : 0.f;
                        if (ptrdiff_t(i) + o >= 0) v += now[c][size_t(ptrdiff_t(i) + o)];
                        v *= 32768.f;
                        out[done * size_t(ch) + c] = int16_t(v >= 32767.f ? 32767 : v <= -32768.f ? -32768 : int(std::floor(v + .5f)));
                    }
            }
            old.swap(now);
            before = bs;
        }
        return done == frames;
    }
};

// Codec 5: { u32 bytes before the samples, u32 frames, u8 channels, u8 0, u16 0, u32 packets, u32 bytes after the samples, the bytes before,
// the bytes after, u16 length of every packet, the packets } -> the WAV file, same length as it was
inline bool Song(const uint8_t* p, size_t n, size_t size, std::vector<uint8_t>& out) {
    if (n < 20) return false;
    uint32_t head, frames, packets, tail;
    memcpy(&head, p, 4); memcpy(&frames, p + 4, 4); memcpy(&packets, p + 12, 4); memcpy(&tail, p + 16, 4);
    const size_t ch = p[8], pcm = size_t(frames) * ch * 2;
    if (ch < 1 || ch > 2 || size_t(head) + pcm + tail != size || 20 + size_t(head) + tail + size_t(packets) * 2 > n) return false;
    const uint8_t *q = p + 20 + head + tail, *d = q + size_t(packets) * 2;
    std::vector<uint16_t> len(packets);
    memcpy(len.data(), q, size_t(packets) * 2);
    std::vector<int16_t> s(size_t(frames) * ch);
    if (!Vorbis().Run(d, n - size_t(d - p), len, frames, int(ch), s.data())) return false;
    out.resize(size);
    memcpy(out.data(), p + 20, head);
    memcpy(out.data() + head, s.data(), pcm);
    memcpy(out.data() + head + pcm, p + 20 + head, tail);
    return true;
}
}  // namespace unpack
