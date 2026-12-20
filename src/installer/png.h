// A small PNG writer for the Linux / Steam Deck installer (2026-12-17): stands in for Windows' WIC encoder.
// Per-row filters (the smallest of None/Sub/Up/Average/Paeth), then deflate with LZ77 (hash chains) and dynamic
// Huffman blocks, inside zlib. Input rows are B,G,R(,A) like the WIC path; the file gets R,G,B(,A), 8 bits a channel.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace png {
using Bytes = std::vector<uint8_t>;

inline uint32_t Crc(uint32_t crc, const uint8_t* p, size_t n) {
    static uint32_t t[256];
    static bool made = [] { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; } return true; }();
    (void)made;
    uint32_t c = ~crc;
    while (n--) c = t[(c ^ *p++) & 255] ^ (c >> 8);
    return ~c;
}
inline uint32_t Adler(const uint8_t* p, size_t n) {
    uint32_t a = 1, b = 0;
    while (n) {
        size_t k = n < 5552 ? n : 5552;
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521; b %= 65521;
    }
    return b << 16 | a;
}

class Deflate {
    Bytes& o_;
    uint64_t acc_ = 0;
    int n_ = 0;
    void Put(uint32_t v, int bits) { acc_ |= uint64_t(v) << n_; n_ += bits; while (n_ >= 8) { o_.push_back(uint8_t(acc_)); acc_ >>= 8; n_ -= 8; } }

    // Code lengths (at most `limit` bits) from frequencies: Huffman by two queues; too deep -> flatter counts, again.
    static void Lengths(const uint32_t* freq, int n, int limit, uint8_t* len) {
        std::vector<uint64_t> f(freq, freq + n);
        for (;;) {
            memset(len, 0, size_t(n));
            std::vector<int> s;
            for (int i = 0; i < n; i++) if (f[size_t(i)]) s.push_back(i);
            if (s.empty()) return;
            if (s.size() == 1) { len[s[0]] = 1; return; }
            std::stable_sort(s.begin(), s.end(), [&](int a, int b) { return f[size_t(a)] < f[size_t(b)]; });
            const size_t L = s.size();
            std::vector<uint64_t> w(2 * L - 1);
            std::vector<int> parent(2 * L - 1, -1);
            for (size_t i = 0; i < L; i++) w[i] = f[size_t(s[i])];
            size_t a = 0, b = L, made = L;   // a: next leaf, b: next internal node
            auto take = [&]() { return (a < L && (b >= made || w[a] <= w[b])) ? a++ : b++; };
            while (made < 2 * L - 1) {
                const size_t x = take(), y = take();
                w[made] = w[x] + w[y];
                parent[x] = parent[y] = int(made);
                made++;
            }
            std::vector<int> depth(2 * L - 1, 0);
            int most = 0;
            for (size_t i = 2 * L - 1; i-- > 0;) if (parent[i] >= 0) { depth[i] = depth[size_t(parent[i])] + 1; if (i < L) most = std::max(most, depth[i]); }
            if (most <= limit) { for (size_t i = 0; i < L; i++) len[s[i]] = uint8_t(depth[i]); return; }
            for (auto& v : f) if (v) v = (v >> 1) + 1;
        }
    }
    // Canonical codes, bit-reversed (deflate sends them from the top bit, Put from the bottom).
    static void Codes(const uint8_t* len, int n, uint16_t* code) {
        int count[16] = {}, next[16] = {};
        for (int i = 0; i < n; i++) count[len[i]]++;
        count[0] = 0;
        for (int b = 1, c = 0; b < 16; b++) { c = (c + count[b - 1]) << 1; next[b] = c; }
        for (int i = 0; i < n; i++) {
            if (!len[i]) { code[i] = 0; continue; }
            uint32_t v = uint32_t(next[len[i]]++), r = 0;
            for (int k = 0; k < len[i]; k++) r |= (v >> k & 1) << (len[i] - 1 - k);
            code[i] = uint16_t(r);
        }
    }
    static constexpr uint16_t kLb[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr uint8_t kLe[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr uint16_t kDb[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr uint8_t kDe[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static int LenCode(int len) { int c = 28; while (kLb[c] > len) c--; return c; }
    static int DistCode(int d) { int c = 29; while (kDb[c] > d) c--; return c; }

    struct Tok { uint16_t len, dist; };   // dist 0 = a literal (len = the byte)
    void Block(const std::vector<Tok>& t, bool last) {
        uint32_t lf[286] = {}, df[30] = {};
        for (const Tok& k : t) {
            if (!k.dist) lf[k.len]++;
            else { lf[257 + LenCode(k.len)]++; df[DistCode(k.dist)]++; }
        }
        lf[256] = 1;
        if (!lf[0]) lf[0] = 1;            // (at least two codes in each: complete codes for every inflater)
        if (!df[0]) df[0] = 1;
        if (!df[1]) df[1] = 1;
        uint8_t ll[286], dl[30];
        Lengths(lf, 286, 15, ll);
        Lengths(df, 30, 15, dl);
        int hlit = 286, hdist = 30;
        while (hlit > 257 && !ll[hlit - 1]) hlit--;
        while (hdist > 1 && !dl[hdist - 1]) hdist--;
        // the code lengths, run-length coded (16 repeat previous, 17/18 zeros)
        std::vector<uint8_t> all(ll, ll + hlit);
        all.insert(all.end(), dl, dl + hdist);
        struct Rl { uint8_t sym, extra; };
        std::vector<Rl> rl;
        for (size_t i = 0; i < all.size();) {
            size_t j = i;
            while (j < all.size() && all[j] == all[i]) j++;
            size_t run = j - i;
            if (all[i] == 0) {
                while (run >= 11) { const size_t k = std::min<size_t>(run, 138); rl.push_back({18, uint8_t(k - 11)}); run -= k; }
                if (run >= 3) { rl.push_back({17, uint8_t(run - 3)}); run = 0; }
                while (run--) rl.push_back({0, 0});
            } else {
                rl.push_back({all[i], 0});
                run--;
                while (run >= 3) { const size_t k = std::min<size_t>(run, 6); rl.push_back({16, uint8_t(k - 3)}); run -= k; }
                while (run--) rl.push_back({all[i], 0});
            }
            i = j;
        }
        uint32_t cf[19] = {};
        for (const Rl& r : rl) cf[r.sym]++;
        uint8_t cl[19];
        Lengths(cf, 19, 7, cl);
        static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        int hclen = 19;
        while (hclen > 4 && !cl[order[hclen - 1]]) hclen--;
        uint16_t lc[286], dc[30], cc[19];
        Codes(ll, 286, lc);
        Codes(dl, 30, dc);
        Codes(cl, 19, cc);
        Put(last ? 1 : 0, 1);
        Put(2, 2);
        Put(uint32_t(hlit - 257), 5);
        Put(uint32_t(hdist - 1), 5);
        Put(uint32_t(hclen - 4), 4);
        for (int i = 0; i < hclen; i++) Put(cl[order[i]], 3);
        for (const Rl& r : rl) {
            Put(cc[r.sym], cl[r.sym]);
            if (r.sym == 16) Put(r.extra, 2);
            else if (r.sym == 17) Put(r.extra, 3);
            else if (r.sym == 18) Put(r.extra, 7);
        }
        for (const Tok& k : t) {
            if (!k.dist) { Put(lc[k.len], ll[k.len]); continue; }
            const int c = LenCode(k.len), d = DistCode(k.dist);
            Put(lc[257 + c], ll[257 + c]);
            if (kLe[c]) Put(uint32_t(k.len - kLb[c]), kLe[c]);
            Put(dc[d], dl[d]);
            if (kDe[d]) Put(uint32_t(k.dist - kDb[d]), kDe[d]);
        }
        Put(lc[256], ll[256]);
    }

public:
    explicit Deflate(Bytes& out) : o_(out) {}
    void Run(const uint8_t* p, size_t n) {
        constexpr size_t kWin = 32768, kHash = 1 << 16, kMaxChain = 48, kNice = 128;
        std::vector<int32_t> head(kHash, -1), prev(kWin, -1);
        auto hash = [&](size_t i) { return (uint32_t(p[i]) << 16 ^ uint32_t(p[i + 1]) << 8 ^ p[i + 2]) * 2654435761u >> 16; };
        auto insert = [&](size_t i) { if (i + 2 < n) { const uint32_t h = hash(i); prev[i & (kWin - 1)] = head[h]; head[h] = int32_t(i); } };
        std::vector<Tok> t;
        t.reserve(1 << 16);
        size_t i = 0;
        while (i < n) {
            int best = 0, bestD = 0;
            if (i + 2 < n) {
                const size_t most = std::min<size_t>(258, n - i);
                int32_t c = head[hash(i)];
                for (size_t chain = 0; c >= 0 && chain < kMaxChain && i - size_t(c) <= kWin - 1; chain++) {
                    const uint8_t* a = p + c;
                    const uint8_t* b = p + i;
                    if (a[best] == b[best] || best == 0) {
                        size_t l = 0;
                        while (l < most && a[l] == b[l]) l++;
                        if (int(l) > best) { best = int(l); bestD = int(i - size_t(c)); if (l >= kNice || l == most) break; }
                    }
                    const int32_t nx = prev[size_t(c) & (kWin - 1)];
                    if (nx >= c) break;   // (an old slot of the ring: older than the window)
                    c = nx;
                }
            }
            if (best >= 3) {
                t.push_back({uint16_t(best), uint16_t(bestD)});
                for (int k = 0; k < best; k++) insert(i + size_t(k));
                i += size_t(best);
            } else {
                t.push_back({p[i], 0});
                insert(i);
                i++;
            }
            if (t.size() >= (1 << 16) - 1) { Block(t, false); t.clear(); }
        }
        Block(t, true);
        if (n_ > 0) { o_.push_back(uint8_t(acc_)); acc_ = 0; n_ = 0; }
    }
};

// Writes path as a PNG. px: h rows of w pixels, B,G,R,A (bpp 4) or B,G,R (bpp 3).
inline bool Write(const std::string& path, unsigned w, unsigned h, const uint8_t* px, unsigned bpp) {
    if (!w || !h || (bpp != 3 && bpp != 4)) return false;
    const size_t row = size_t(w) * bpp;
    Bytes raw;
    raw.reserve((row + 1) * h);
    std::vector<uint8_t> cur(row), up(row, 0), best(row), tryRow(row);
    for (unsigned y = 0; y < h; y++) {
        const uint8_t* s = px + size_t(y) * row;
        for (size_t x = 0; x < row; x += bpp) { cur[x] = s[x + 2]; cur[x + 1] = s[x + 1]; cur[x + 2] = s[x]; if (bpp == 4) cur[x + 3] = s[x + 3]; }
        int bestF = 0;
        uint64_t bestSum = ~uint64_t(0);
        for (int f = 0; f < 5; f++) {
            uint64_t sum = 0;
            for (size_t x = 0; x < row; x++) {
                const int a = x >= bpp ? cur[x - bpp] : 0, b = up[x], c = x >= bpp ? up[x - bpp] : 0;
                int pr = 0;
                if (f == 1) pr = a;
                else if (f == 2) pr = b;
                else if (f == 3) pr = (a + b) >> 1;
                else if (f == 4) { const int pp = a + b - c, pa = abs(pp - a), pb = abs(pp - b), pc = abs(pp - c); pr = pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
                const uint8_t v = uint8_t(cur[x] - pr);
                tryRow[x] = v;
                sum += uint64_t(v < 128 ? v : 256 - v);
            }
            if (sum < bestSum) { bestSum = sum; bestF = f; best.swap(tryRow); }
        }
        raw.push_back(uint8_t(bestF));
        raw.insert(raw.end(), best.begin(), best.end());
        up.swap(cur);
    }
    Bytes z{0x78, 0x9C};
    Deflate(z).Run(raw.data(), raw.size());
    const uint32_t ad = Adler(raw.data(), raw.size());
    for (int k = 3; k >= 0; k--) z.push_back(uint8_t(ad >> (8 * k)));
    Bytes f{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    auto chunk = [&](const char* type, const uint8_t* d, size_t n) {
        for (int k = 3; k >= 0; k--) f.push_back(uint8_t(n >> (8 * k)));
        const size_t at = f.size();
        f.insert(f.end(), type, type + 4);
        f.insert(f.end(), d, d + n);
        const uint32_t c = Crc(0, f.data() + at, n + 4);
        for (int k = 3; k >= 0; k--) f.push_back(uint8_t(c >> (8 * k)));
    };
    const uint8_t ihdr[13] = {uint8_t(w >> 24), uint8_t(w >> 16), uint8_t(w >> 8), uint8_t(w), uint8_t(h >> 24), uint8_t(h >> 16), uint8_t(h >> 8), uint8_t(h),
                              8, uint8_t(bpp == 4 ? 6 : 2), 0, 0, 0};
    chunk("IHDR", ihdr, 13);
    chunk("IDAT", z.data(), z.size());
    chunk("IEND", nullptr, 0);
    FILE* o = fopen(path.c_str(), "wb");
    if (!o) return false;
    const bool ok = fwrite(f.data(), 1, f.size(), o) == f.size();
    return fclose(o) == 0 && ok;
}
}  // namespace png
