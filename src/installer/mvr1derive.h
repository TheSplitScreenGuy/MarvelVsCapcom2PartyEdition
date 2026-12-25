// MVR1 stage-recipe kinds added on 2026-12-20 ("fix 5"): files the installer works out from the player's own MvC2 data
// instead of storing them. Python reference: src\tools\stagerecipe.py (rebuild(); the format is in its docstring).
//   kind 5  model: like kind 2, plus per point flags (1 drawn white, 2 own colour, 8 blended from the scene file's key
//           shapes - the game's own vertex animation table, e.g. Carnival's clown -, 16 copied from another model of
//           the recipe, e.g. the clown's hat lights)
//   kind 6  picture made from the stage's own game textures the way its gap script made it (stagederive.py families:
//           1-4 Clock Tower town / castle / strip / gate, 5 Carnival bulbs, 6 Swamp wall card in shade, 7 Swamp water,
//           8 Carnival carousel drum, 9 Swamp misty hills, 10 Swamp cave plates, 11 Carnival skylines / fairground fence,
//           the last drawn from the stage's rebuilt model; 12 the desert's softened far ground, 13 a normal map made from
//           a game texture, 14 the softened ground repeated in its picture, 2026-12-24), plus an optional stored correction
//   kind 7  model v3 (2026-12-24): points in the middle of the game's triangles (a mix of three points: the desert's sky
//           cut small, Training's light bands), copies of another model's points through a matrix
// Included by rebuild.h (after its MVR1 code, outside namespace rebuild); Build() keeps one Ctx per recipe.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace rebuild {
namespace mvr1derive {

struct Pt { double x, y, z, u, v; uint32_t c; };
struct Ctx {
    std::map<std::string, std::vector<Pt>> models;   // kind-5 models built so far (for the ones that copy their points)
    std::map<std::string, std::string> texts;        // ... and their OBJ text (for the pictures drawn from a model)
    std::wstring why;                                // why a record can't be made (Build() shows it), when it isn't damage
};

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

// "%.<d>f" as Python writes it: an exact tie rounds to even (the Windows C runtime rounds it away from zero)
inline void AppendF(std::string& t, double v, int d) {
    char b[160];
    static const double p10[] = {1, 10, 100, 1000, 10000, 100000, 1000000};
    const double s = std::fabs(v) * p10[d];
    if (!(s < 1e15) || std::fabs((s - std::floor(s)) - 0.5) > 1e-6) { t.append(b, size_t(snprintf(b, sizeof(b), "%.*f", d, v))); return; }
    const int n = snprintf(b, sizeof(b), "%.100f", v);   // (the exact value: a double this size has fewer digits)
    if (n <= 0 || n >= int(sizeof(b))) { t.append(b, size_t(snprintf(b, sizeof(b), "%.*f", d, v))); return; }
    std::string q(b, size_t(n));
    const size_t dot = q.find('.'), keep = dot + 1 + size_t(d);
    bool up = q[keep] > '5';
    if (q[keep] == '5') {
        bool rest = false;
        for (size_t i = keep + 1; i < q.size(); i++) rest |= q[i] != '0';
        const char last = d ? q[keep - 1] : q[dot - 1];
        up = rest || ((last - '0') & 1);
    }
    q.resize(d ? keep : dot);
    if (up) {
        size_t i = q.size();
        for (;;) {
            if (i == 0 || q[i - 1] == '-') { q.insert(i, 1, '1'); break; }
            i--;
            if (q[i] == '.') continue;
            if (q[i] == '9') { q[i] = '0'; continue; }
            q[i]++;
            break;
        }
    }
    t += q;
}

inline bool Model(Recipe& r, Ctx& x, const std::string& name, const std::wstring& path) {
    Cur& c = r.cur;
    const size_t hl = c.Get<uint16_t>();
    const uint8_t* head = c.Take(hl);
    const size_t n = c.Get<uint32_t>(), nt = c.Get<uint32_t>(), nm = c.Get<uint16_t>(), nl = c.Get<uint32_t>(), nc = c.Get<uint32_t>();
    const size_t bl = c.Get<uint16_t>();
    const uint8_t* bn = c.Take(bl);
    if (!c.ok || n > (1u << 24) || nt > (1u << 24) || nl > n || nc > n) return false;
    const std::vector<Pt>* base = nullptr;
    if (bl) {
        auto it = x.models.find(std::string(reinterpret_cast<const char*>(bn), bl));
        if (it == x.models.end()) return false;
        base = &it->second;
    }
    const uint8_t *off = c.Take(n * 4), *mat = c.Take(n), *fl = c.Take(n), *M = c.Take(nm * 96), *L = c.Take(nl * 20), *LC = c.Take(nl * 4), *OC = c.Take(nc * 4);
    if (!c.ok) return false;
    size_t nkey = 0;
    for (size_t i = 0; i < n; i++) nkey += (fl[i] & 8) != 0;
    uint32_t kt = 0, kn = 0;
    std::vector<std::pair<uint16_t, double>> kw;
    const uint8_t* ks = nullptr;
    if (nkey) {
        kt = c.Get<uint32_t>();
        const size_t nz = c.Get<uint8_t>();
        for (size_t j = 0; j < nz && c.ok; j++) { const uint16_t k = c.Get<uint16_t>(); kw.push_back({k, c.Get<double>()}); }
        ks = c.Take(nkey * 2);
        if (!c.ok || size_t(kt) + 8 > r.scene.second) return false;
        const int32_t a = At<int32_t>(r.scene.first + kt), b = At<int32_t>(r.scene.first + kt, 1);
        if (a <= 0 || b <= 0 || a > (1 << 20) || b > 4096) return false;
        kn = uint32_t(a);
        if (size_t(kt) + 8 + 4 * size_t(a) + size_t(a) * size_t(b) * 12 > r.scene.second) return false;
        for (auto& q : kw) if (q.first >= uint32_t(b)) return false;
    }
    const uint8_t* F = c.Take(nt * 12);
    if (!c.ok) return false;
    std::string t(reinterpret_cast<const char*>(head), hl);
    t.reserve(hl + n * 72 + nt * 36);
    std::vector<Pt> mine(n);
    char b[512];
    int32_t o = 0;
    size_t k = 0, kc = 0, kk = 0;
    for (size_t i = 0; i < n; i++) {
        o = int32_t(uint32_t(o) + At<uint32_t>(off, i));
        double p[3], u, v;
        uint32_t col;
        if (fl[i] & 16) {
            if (!base || o < 0 || size_t(o) >= base->size()) return false;
            const Pt& q = (*base)[size_t(o)];
            p[0] = q.x; p[1] = q.y; p[2] = q.z; u = q.u; v = q.v; col = q.c;
        } else if (o < 0) {
            if (k >= nl) return false;
            for (size_t q = 0; q < 3; q++) p[q] = At<float>(L, k * 5 + q);
            u = At<float>(L, k * 5 + 3); v = At<float>(L, k * 5 + 4);
            col = At<uint32_t>(LC, k++);
        } else {
            if (size_t(o) + 32 > r.scene.second) return false;
            const uint8_t* s = r.scene.first + o;
            for (size_t q = 0; q < 3; q++) p[q] = At<float>(s, q);
            col = At<uint32_t>(s, 4);
            u = At<float>(s, 6); v = 1.0 - At<float>(s, 7);
            if (fl[i] & 8) {
                if (kk >= nkey) return false;
                const uint16_t slot = At<uint16_t>(ks, kk++);
                if (slot >= kn) return false;
                p[0] = p[1] = p[2] = 0.0;
                for (auto& q : kw) {
                    const uint8_t* e = r.scene.first + kt + 8 + 4 * size_t(kn) + (size_t(q.first) * kn + slot) * 12;
                    for (size_t d = 0; d < 3; d++) p[d] += q.second * double(At<float>(e, d));
                }
            }
            if (mat[i]) {
                if (mat[i] > nm) return false;
                const uint8_t* m = M + size_t(mat[i] - 1) * 96;
                double w[3];
                for (size_t q = 0; q < 3; q++) w[q] = p[0] * At<double>(m, q) + p[1] * At<double>(m, 3 + q) + p[2] * At<double>(m, 6 + q) + At<double>(m, 9 + q);
                for (size_t q = 0; q < 3; q++) p[q] = w[q];
            }
        }
        if (o >= 0 || (fl[i] & 16)) {
            if (fl[i] & 1) col = 0xFFFFFFu;
            if (fl[i] & 2) { if (kc >= nc) return false; col = At<uint32_t>(OC, kc++); }
        }
        mine[i] = Pt{p[0], p[1], p[2], u, v, col};
        const double vals[8] = {p[0], p[1], p[2], (col >> 16 & 255) / 255.0, (col >> 8 & 255) / 255.0, (col & 255) / 255.0, u, v};
        t += "v";
        for (int j = 0; j < 8; j++) {
            t += j == 6 ? "\nvt " : " ";
            AppendF(t, vals[j], j < 3 ? 3 : j < 6 ? 4 : 5);
        }
        t += "\n";
    }
    int32_t f = 0;
    for (size_t i = 0; i < nt; i++) {
        int32_t q[3];
        for (size_t j = 0; j < 3; j++) { f = int32_t(uint32_t(f) + At<uint32_t>(F, i * 3 + j)); if (f < 0 || size_t(f) >= n) return false; q[j] = f + 1; }
        t.append(b, size_t(snprintf(b, sizeof(b), "f %d/%d %d/%d %d/%d\n", q[0], q[0], q[1], q[1], q[2], q[2])));
    }
    x.models[name] = std::move(mine);
    x.texts[name] = t;   // (family 11 reads the model as written)
    return WriteFileAll(path, t.data(), t.size());
}

// kind 7 (stagerecipe.py: mix, matrix, last step - the same operations in the same order)
inline bool Model3(Recipe& r, Ctx& x, const std::string& name, const std::wstring& path) {
    Cur& c = r.cur;
    const size_t hl = c.Get<uint16_t>();
    const uint8_t* head = c.Take(hl);
    const size_t bl = c.Get<uint16_t>();
    const uint8_t* bn = c.Take(bl);
    const size_t n = c.Get<uint32_t>(), nt = c.Get<uint32_t>(), nm = c.Get<uint16_t>(), nl = c.Get<uint32_t>(), nc = c.Get<uint32_t>(), nx = c.Get<uint32_t>();
    const int step = c.Get<uint8_t>();
    double sp[4], duv[2];   // the last step's a, cx, cy, cz; the uv shift
    for (double& v : sp) v = c.Get<double>();
    for (double& v : duv) v = c.Get<double>();
    if (!c.ok || step > 2 || n > (1u << 24) || nt > (1u << 24) || nl > n || nc > n || nx > n) return false;
    const std::vector<Pt>* base = nullptr;
    if (bl) {
        auto it = x.models.find(std::string(reinterpret_cast<const char*>(bn), bl));
        if (it == x.models.end()) return false;
        base = &it->second;
    }
    const uint8_t *off = c.Take(n * 4), *mat = c.Take(n), *fl = c.Take(n), *M = c.Take(nm * 96), *L = c.Take(nl * 20), *LC = c.Take(nl * 4), *OC = c.Take(nc * 4),
                  *MO = c.Take(nx * 8), *MW = c.Take(nx * 8), *F = c.Take(nt * 12);
    if (!c.ok) return false;
    auto point = [&](int32_t q, bool fromBase, Pt& p) {
        if (q < 0) return false;
        if (fromBase) { if (!base || size_t(q) >= base->size()) return false; p = (*base)[size_t(q)]; return true; }
        if (size_t(q) + 32 > r.scene.second) return false;
        const uint8_t* s = r.scene.first + q;
        p.x = At<float>(s, 0); p.y = At<float>(s, 1); p.z = At<float>(s, 2);
        p.c = At<uint32_t>(s, 4) & 0xFFFFFFu;
        p.u = double(At<float>(s, 6)) + duv[0]; p.v = 1.0 - double(At<float>(s, 7)) + duv[1];
        return true;
    };
    std::string t(reinterpret_cast<const char*>(head), hl);
    t.reserve(hl + n * 72 + nt * 36);
    std::vector<Pt> mine(n);
    char b[512];
    int32_t o = 0;
    size_t k = 0, kc = 0, kx = 0;
    for (size_t i = 0; i < n; i++) {
        o = int32_t(uint32_t(o) + At<uint32_t>(off, i));
        Pt p{};
        if (o < 0) {
            if (k >= nl) return false;
            p.x = At<float>(L, k * 5); p.y = At<float>(L, k * 5 + 1); p.z = At<float>(L, k * 5 + 2); p.u = At<float>(L, k * 5 + 3); p.v = At<float>(L, k * 5 + 4);
            p.c = At<uint32_t>(LC, k++);
        } else {
            const bool fb = (fl[i] & 16) != 0;
            if (!point(o, fb, p)) return false;
            if (fl[i] & 4) {
                Pt q, s;
                if (kx >= nx || !point(At<int32_t>(MO, kx * 2), fb, q) || !point(At<int32_t>(MO, kx * 2 + 1), fb, s)) return false;
                const double w1 = At<float>(MW, kx * 2), w2 = At<float>(MW, kx * 2 + 1), w0 = 1.0 - w1 - w2;
                kx++;
                uint32_t col = 0;
                for (int h = 16; h >= 0; h -= 8) col |= (uint32_t(int(w0 * double(p.c >> h & 255) + w1 * double(q.c >> h & 255) + w2 * double(s.c >> h & 255) + 0.5)) & 255u) << h;
                p.c = col;
                p.x = p.x * w0 + q.x * w1 + s.x * w2; p.y = p.y * w0 + q.y * w1 + s.y * w2; p.z = p.z * w0 + q.z * w1 + s.z * w2;
                p.u = p.u * w0 + q.u * w1 + s.u * w2; p.v = p.v * w0 + q.v * w1 + s.v * w2;
            }
            if (mat[i]) {
                if (mat[i] > nm) return false;
                const uint8_t* m = M + size_t(mat[i] - 1) * 96;
                double w[3];
                for (size_t q = 0; q < 3; q++) w[q] = p.x * At<double>(m, q) + p.y * At<double>(m, 3 + q) + p.z * At<double>(m, 6 + q) + At<double>(m, 9 + q);
                p.x = w[0]; p.y = w[1]; p.z = w[2];
            }
            if (step == 1 && p.z < sp[0]) {
                const double s = (sp[3] - sp[0]) / (sp[3] - p.z);
                p.x = sp[1] + (p.x - sp[1]) * s; p.y = sp[2] + (p.y - sp[2]) * s; p.z = sp[3] + (p.z - sp[3]) * s;
            } else if (step == 2) {
                const double d0 = sp[1] - p.x, d1 = sp[2] - p.y, d2 = sp[3] - p.z, l = std::sqrt(d0 * d0 + d1 * d1 + d2 * d2);
                if (l > 0) { p.x = p.x + sp[0] * d0 / l; p.y = p.y + sp[0] * d1 / l; p.z = p.z + sp[0] * d2 / l; }
            }
            if (fl[i] & 1) p.c = 0xFFFFFFu;
            if (fl[i] & 2) { if (kc >= nc) return false; p.c = At<uint32_t>(OC, kc++); }
        }
        mine[i] = p;
        const double vals[8] = {p.x, p.y, p.z, (p.c >> 16 & 255) / 255.0, (p.c >> 8 & 255) / 255.0, (p.c & 255) / 255.0, p.u, p.v};
        t += "v";
        for (int j = 0; j < 8; j++) {
            t += j == 6 ? "\nvt " : " ";
            AppendF(t, vals[j], j < 3 ? 3 : j < 6 ? 4 : 5);
        }
        t += "\n";
    }
    int32_t f = 0;
    for (size_t i = 0; i < nt; i++) {
        int32_t q[3];
        for (size_t j = 0; j < 3; j++) { f = int32_t(uint32_t(f) + At<uint32_t>(F, i * 3 + j)); if (f < 0 || size_t(f) >= n) return false; q[j] = f + 1; }
        t.append(b, size_t(snprintf(b, sizeof(b), "f %d/%d %d/%d %d/%d\n", q[0], q[0], q[1], q[1], q[2], q[2])));
    }
    x.models[name] = std::move(mine);
    x.texts[name] = t;
    return WriteFileAll(path, t.data(), t.size());
}

// ================================================================================================ kind 6: pictures
// Python reference: src\tools\stagederive.py (families), pilport.py (Pillow's steps), detmath.py (exp / atan2 / sin).
// Every step here is the same IEEE operation in the same order as there, so the result is the same on every system;
// nothing may be fused (no FMA contraction) - hence the pragmas (at the top; std::fma only where numpy's matmul fuses).

struct Img {   // 8-bit picture, c channels (1 L, 3 RGB, 4 RGBA)
    int w = 0, h = 0, c = 0;
    std::vector<uint8_t> p;
    Img() {}
    Img(int w_, int h_, int c_, uint8_t v = 0) : w(w_), h(h_), c(c_), p(size_t(w_) * h_ * c_, v) {}
    uint8_t* at(int x, int y) { return &p[(size_t(y) * w + x) * c]; }
    const uint8_t* at(int x, int y) const { return &p[(size_t(y) * w + x) * c]; }
};

struct Par {   // a kind-6 record's parameters
    const uint8_t* p; size_t left; bool ok = true;
    const uint8_t* Take(size_t n) { if (!ok || n > left) { ok = false; return nullptr; } const uint8_t* q = p; p += n; left -= n; return q; }
    template <class T> T Get() { T v{}; if (const uint8_t* q = Take(sizeof(T))) memcpy(&v, q, sizeof(T)); return v; }
    Par Blob() { const size_t n = Get<uint32_t>(); const uint8_t* q = Take(n); return Par{q, q ? n : 0, q != nullptr}; }
};

constexpr double kPi = 3.14159265358979311600e+00;

// ---- the game's texture as a kind-1 record makes it (rebuild.h Picture()), R G B A
inline bool TextureIn(std::pair<const uint8_t*, size_t> pics, Par rec, Img& out) {
    const size_t off = rec.Get<uint32_t>(), w = rec.Get<uint16_t>(), h = rec.Get<uint16_t>();
    const int fmt = rec.Get<uint8_t>(), op = rec.Get<uint8_t>();
    size_t y0 = rec.Get<uint16_t>(), y1 = rec.Get<uint16_t>();
    const uint8_t* alpha = op == 4 ? rec.Take(w * h) : nullptr;
    if (!rec.ok || !w || !h || w > 2048 || h > 2048 || off > pics.second || w * h * 2 > pics.second - off) return false;
    if (op != 2 && op != 3) { y0 = 0; y1 = h; }
    if (y0 >= y1 || y1 > h) return false;
    out = Img(int(w), int(y1 - y0), 4);
    for (size_t y = y0; y < y1; y++)
        for (size_t x = 0; x < w; x++) {
            size_t i = 0;
            for (int b = 0; b < 11; b++) i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
            if (i >= w * h) return false;
            const unsigned v = At<uint16_t>(pics.first + off, i);
            unsigned a = 255, R, G, B;
            if (fmt == 1) { R = (v >> 11 & 31) * 255 / 31; G = (v >> 5 & 63) * 255 / 63; B = (v & 31) * 255 / 31; }
            else if (fmt == 2) { a = (v >> 12) * 17; R = (v >> 8 & 15) * 17; G = (v >> 4 & 15) * 17; B = (v & 15) * 17; }
            else { a = v >> 15 ? 255 : 0; R = (v >> 10 & 31) * 255 / 31; G = (v >> 5 & 31) * 255 / 31; B = (v & 31) * 255 / 31; }
            if (op == 1) a = 255;
            if (alpha) a = alpha[y * w + x];
            uint8_t* d = out.at(int(x), int(op == 3 ? y1 - 1 - y : y - y0));
            d[0] = uint8_t(R); d[1] = uint8_t(G); d[2] = uint8_t(B); d[3] = uint8_t(a);
        }
    return true;
}
inline bool Texture(const Recipe& r, Par rec, Img& out) { return TextureIn(r.pics, rec, out); }

inline Img Channels(const Img& a, int c0, int n) {   // channels c0 .. c0 + n - 1
    Img o(a.w, a.h, n);
    for (size_t i = 0; i < size_t(a.w) * a.h; i++) for (int k = 0; k < n; k++) o.p[i * n + k] = a.p[i * a.c + c0 + k];
    return o;
}
inline Img Crop(const Img& a, int x0, int y0, int x1, int y1) {
    Img o(x1 - x0, y1 - y0, a.c);
    for (int y = y0; y < y1; y++) memcpy(o.at(0, y - y0), a.at(x0, y), size_t(x1 - x0) * a.c);
    return o;
}
inline Img FlipX(const Img& a) { Img o(a.w, a.h, a.c); for (int y = 0; y < a.h; y++) for (int x = 0; x < a.w; x++) memcpy(o.at(a.w - 1 - x, y), a.at(x, y), size_t(a.c)); return o; }
inline Img FlipY(const Img& a) { Img o(a.w, a.h, a.c); for (int y = 0; y < a.h; y++) memcpy(o.at(0, a.h - 1 - y), a.at(0, y), size_t(a.w) * a.c); return o; }

// ---- Pillow's Resample.c (8 bits a channel, fixed point; pilport.resize)
inline double FilterBilinear(double x) { if (x < 0.0) x = -x; return x < 1.0 ? 1.0 - x : 0.0; }
inline double FilterBicubic(double x) {
    const double a = -0.5;
    if (x < 0.0) x = -x;
    if (x < 1.0) return ((a + 2.0) * x - (a + 3.0)) * x * x + 1;
    if (x < 2.0) return (((x - 5) * x + 8) * x - 4) * a;
    return 0.0;
}
inline double Sinc(double x) { if (x == 0.0) return 1.0; x = x * kPi; return std::sin(x) / x; }
inline double FilterLanczos(double x) { return (-3.0 <= x && x < 3.0) ? Sinc(x) * Sinc(x / 3) : 0.0; }
enum Flt { kBilinear, kBicubic, kLanczos };

struct Coeffs { int ksize = 0; std::vector<int> xmin, n; std::vector<int64_t> k; };
inline Coeffs MakeCoeffs(int inSize, int outSize, Flt f) {
    double (*fn)(double) = f == kBilinear ? FilterBilinear : f == kBicubic ? FilterBicubic : FilterLanczos;
    const double sup = f == kBilinear ? 1.0 : f == kBicubic ? 2.0 : 3.0;
    double scale = double(inSize - 0) / outSize, filterscale = scale;
    if (filterscale < 1.0) filterscale = 1.0;
    const double support = sup * filterscale;
    Coeffs c;
    c.ksize = int(std::ceil(support)) * 2 + 1;
    c.xmin.resize(size_t(outSize)); c.n.resize(size_t(outSize)); c.k.assign(size_t(outSize) * c.ksize, 0);
    std::vector<double> kk(size_t(c.ksize));
    for (int xx = 0; xx < outSize; xx++) {
        const double center = 0 + (xx + 0.5) * scale;
        double ww = 0.0;
        const double ss = 1.0 / filterscale;
        int xmin = int(center - support + 0.5);
        if (xmin < 0) xmin = 0;
        int xmax = int(center + support + 0.5);
        if (xmax > inSize) xmax = inSize;
        xmax -= xmin;
        std::fill(kk.begin(), kk.end(), 0.0);
        for (int x = 0; x < xmax; x++) { const double w = fn((x + xmin - center + 0.5) * ss); kk[size_t(x)] = w; ww += w; }
        for (int x = 0; x < xmax; x++) if (ww != 0.0) kk[size_t(x)] /= ww;
        for (int x = 0; x < c.ksize; x++) {
            const double v = kk[size_t(x)];
            c.k[size_t(xx) * c.ksize + x] = int64_t(v < 0 ? std::trunc(-0.5 + v * double(1 << 22)) : std::trunc(0.5 + v * double(1 << 22)));
        }
        c.xmin[size_t(xx)] = xmin; c.n[size_t(xx)] = xmax;
    }
    return c;
}
inline uint8_t Clip8(int64_t ss) { const int64_t v = ss >> 22; return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }
// one pass along x (horizontal) or y; rows / columns [from, from + count) of a
inline Img PassX(const Img& a, const Coeffs& c, int y0, int y1) {
    Img o(int(c.xmin.size()), y1 - y0, a.c);
    for (int y = y0; y < y1; y++)
        for (int xx = 0; xx < o.w; xx++) {
            const int64_t* k = &c.k[size_t(xx) * c.ksize];
            for (int ch = 0; ch < a.c; ch++) {
                int64_t ss = int64_t(1) << 21;
                for (int x = 0; x < c.n[size_t(xx)]; x++) ss += int64_t(a.at(c.xmin[size_t(xx)] + x, y)[ch]) * k[x];
                o.at(xx, y - y0)[ch] = Clip8(ss);
            }
        }
    return o;
}
inline Img PassY(const Img& a, const Coeffs& c, int shift, int x0, int x1) {
    Img o(x1 - x0, int(c.xmin.size()), a.c);
    for (int yy = 0; yy < o.h; yy++) {
        const int64_t* k = &c.k[size_t(yy) * c.ksize];
        const int ymin = c.xmin[size_t(yy)] - shift;
        for (int x = x0; x < x1; x++)
            for (int ch = 0; ch < a.c; ch++) {
                int64_t ss = int64_t(1) << 21;
                for (int y = 0; y < c.n[size_t(yy)]; y++) ss += int64_t(a.at(x, ymin + y)[ch]) * k[y];
                o.at(x - x0, yy)[ch] = Clip8(ss);
            }
    }
    return o;
}
inline Img Resize(const Img& a, int w, int h, Flt f) {
    if (a.w == w && a.h == h) return a;
    const Coeffs ch = MakeCoeffs(a.w, w, f), cv = MakeCoeffs(a.h, h, f);
    const bool needH = w != a.w, needV = h != a.h;
    if (!(a.h - h > 0 && a.h - h > (a.w - w) * 2)) {   // (Resample.c: the vertical pass first when the height shrinks more than twice the width does)
        const int yf = cv.xmin.front(), yl = cv.xmin.back() + cv.n.back();
        if (needH) { Img t = PassX(a, ch, yf, yl); return needV ? PassY(t, cv, yf, 0, t.w) : t; }
        return PassY(a, cv, 0, 0, a.w);
    }
    const int xf = ch.xmin.front(), xl = ch.xmin.back() + ch.n.back();
    if (needV) {
        Img t = PassY(a, cv, 0, xf, xl);
        if (!needH) return t;
        Coeffs c2 = ch;
        for (int& v : c2.xmin) v -= xf;
        return PassX(t, c2, 0, t.h);
    }
    return PassX(a, ch, 0, a.h);
}
inline Img Premultiply(const Img& a) {
    Img o = a;
    for (size_t i = 0; i < o.p.size(); i += 4)
        for (int k = 0; k < 3; k++) { const unsigned t = unsigned(a.p[i + k]) * a.p[i + 3] + 128; o.p[i + k] = uint8_t(((t >> 8) + t) >> 8); }
    return o;
}
inline Img Unpremultiply(const Img& a) {
    Img o = a;
    for (size_t i = 0; i < o.p.size(); i += 4) {
        const unsigned al = a.p[i + 3];
        if (al == 0 || al == 255) continue;
        for (int k = 0; k < 3; k++) { const unsigned v = 255 * unsigned(a.p[i + k]) / al; o.p[i + k] = uint8_t(v > 255 ? 255 : v); }
    }
    return o;
}
inline Img ResizeRgba(const Img& a, int w, int h, Flt f) {
    if (a.w == w && a.h == h) return a;
    return Unpremultiply(Resize(Premultiply(a), w, h, f));
}

// ---- Pillow's BoxBlur.c (GaussianBlur: 3 box blurs each way; pilport.gaussian_blur)
inline float BlurRadius(float radius) {
    const float sigma2 = radius * radius / 3.0f;
    const float L = float(std::sqrt(12.0 * double(sigma2) + 1.0));
    const float l = float(std::floor((double(L) - 1.0) / 2.0));
    float a = (2.0f * l + 1.0f) * (l * (l + 1.0f) - 3.0f * sigma2);
    a = a / (6.0f * (sigma2 - (l + 1.0f) * (l + 1.0f)));
    return l + a;
}
// blurs n values (stride st) of every channel run in place; line = a scratch buffer of n values
inline void LineBlur(uint8_t* p, int n, size_t st, float rf, std::vector<int64_t>& line) {
    const int radius = int(rf);
    const uint32_t ww = uint32_t(float(1 << 24) / (rf * 2.0f + 1.0f));
    const uint32_t fw = (uint32_t(1 << 24) - uint32_t(radius * 2 + 1) * ww) / 2;
    const int lastx = n - 1, edgeA = (std::min)(radius + 1, n), edgeB = (std::max)(n - radius - 1, 0);
    line.resize(size_t(n));
    for (int i = 0; i < n; i++) line[size_t(i)] = p[size_t(i) * st];
    auto L = [&](int i) { return line[size_t(i)]; };
    int64_t acc = L(0) * (radius + 1);
    for (int x = 0; x < edgeA - 1; x++) acc += L(x);
    acc += L(lastx) * (radius - edgeA + 1);
    auto step = [&](int x, int sub, int add, int l, int r) {
        acc += L(add) - L(sub);
        const uint32_t bulk = uint32_t(acc) * ww + uint32_t(L(l) + L(r)) * fw;
        p[size_t(x) * st] = uint8_t((uint64_t(bulk) + (1u << 23)) >> 24);
    };
    if (edgeA <= edgeB) {
        for (int x = 0; x < edgeA; x++) step(x, 0, x + radius, 0, x + radius + 1);
        for (int x = edgeA; x < edgeB; x++) step(x, x - radius - 1, x + radius, x - radius - 1, x + radius + 1);
        for (int x = edgeB; x <= lastx; x++) step(x, x - radius - 1, lastx, x - radius - 1, lastx);
    } else {
        for (int x = 0; x < edgeB; x++) step(x, 0, x + radius, 0, x + radius + 1);
        for (int x = edgeB; x < edgeA; x++) step(x, 0, lastx, 0, lastx);
        for (int x = edgeA; x <= lastx; x++) step(x, x - radius - 1, lastx, x - radius - 1, lastx);
    }
}
inline void GaussianBlur(Img& a, float radius) {
    const float r = BlurRadius(radius);
    if (r == 0) return;
    std::vector<int64_t> line;
    for (int y = 0; y < a.h; y++)
        for (int ch = 0; ch < a.c; ch++)
            for (int i = 0; i < 3; i++) LineBlur(a.at(0, y) + ch, a.w, size_t(a.c), r, line);
    for (int x = 0; x < a.w; x++)
        for (int ch = 0; ch < a.c; ch++)
            for (int i = 0; i < 3; i++) LineBlur(a.at(x, 0) + ch, a.h, size_t(a.w) * a.c, r, line);
}

// ---- AlphaComposite.c (dst = dst over src)
inline void AlphaComposite(Img& d, const Img& s) {
    for (size_t i = 0; i < d.p.size(); i += 4) {
        const uint32_t sa = s.p[i + 3], da = d.p[i + 3];
        if (sa == 0) continue;
        const uint32_t blend = da * (255 - sa), outa255 = sa * 255 + blend;
        const uint32_t coef1 = sa * 255 * 255 * (1 << 7) / outa255, coef2 = 255 * (1 << 7) - coef1;
        for (int k = 0; k < 3; k++) {
            const uint32_t t = s.p[i + k] * coef1 + d.p[i + k] * coef2 + (0x80 << 7);
            d.p[i + k] = uint8_t((((t >> 8) + t) >> 8) >> 7);
        }
        const uint32_t t = outa255 + 0x80;
        d.p[i + 3] = uint8_t(((t >> 8) + t) >> 8);
    }
}

// ---- detmath.py
namespace dm {
inline double Exp(double x) {
    if (x > 709.0) return HUGE_VAL;
    if (x < -745.0) return 0.0;
    const double k = std::nearbyint(x * 1.44269504088896338700e+00);
    const double hi = x - k * 6.93147180369123816490e-01, lo = k * 1.90821492927058770002e-10, r = hi - lo, t = r * r;
    const double c = r - t * (1.66666666666666019037e-01 + t * (-2.77777777770155933842e-03 + t * (6.61375632143793436117e-05 + t * (-1.65339022054652515390e-06 + t * 4.13813679705723846039e-08))));
    const double y = 1.0 - ((lo - (r * c) / (2.0 - c)) - hi);
    return std::ldexp(y, int(k));
}
inline double Log(double x) {   // (x > 0)
    int e;
    double m = std::frexp(x, &e);
    if (m < 7.07106781186547524401e-01) { m = m * 2.0; e--; }
    const double k = e, f = m - 1.0, s = f / (2.0 + f), z = s * s, w = z * z;
    const double t1 = w * (3.999999999940941908e-01 + w * (2.222219843214978396e-01 + w * 1.531383769920937332e-01));
    const double t2 = z * (6.666666666666735130e-01 + w * (2.857142874366239149e-01 + w * (1.818357216161805012e-01 + w * 1.479819860511658591e-01)));
    const double r = t2 + t1, h = 0.5 * f * f;
    return k * 6.93147180369123816490e-01 - ((h - (s * (h + r) + k * 1.90821492927058770002e-10)) - f);
}
inline double Pow(double x, double p) { return x <= 0.0 ? 0.0 : Exp(p * Log(x)); }
inline double Atan(double x) {
    static const double AT[11] = {3.33333333333329318027e-01, -1.99999999998764832476e-01, 1.42857142725034663711e-01, -1.11111104054623557880e-01,
                                  9.09088713343650656196e-02, -7.69187620504482999495e-02, 6.66107313738753120669e-02, -5.83357013379057348645e-02,
                                  4.97687799461593236017e-02, -3.65315727442169155270e-02, 1.62858201153657823623e-02};
    static const double HI[4] = {4.63647609000806093515e-01, 7.85398163397448278999e-01, 9.82793723247329054082e-01, 1.57079632679489655800e+00};
    static const double LO[4] = {2.26987774529616870924e-17, 3.06161699786838301793e-17, 1.39033110312309984516e-17, 6.12323399573676603587e-17};
    const double s = x < 0 ? -1.0 : 1.0, a = std::fabs(x);
    const int i = a < 0.4375 ? -1 : a < 0.6875 ? 0 : a < 1.1875 ? 1 : a < 2.4375 ? 2 : 3;
    const double xr = i == 0 ? (2.0 * a - 1.0) / (2.0 + a) : i == 1 ? (a - 1.0) / (a + 1.0) : i == 2 ? (a - 1.5) / (1.0 + 1.5 * a) : i == 3 ? -1.0 / (a == 0 ? 1.0 : a) : a;
    const double z = xr * xr, w = z * z;
    const double s1 = z * (AT[0] + w * (AT[2] + w * (AT[4] + w * (AT[6] + w * (AT[8] + w * AT[10])))));
    const double s2 = w * (AT[1] + w * (AT[3] + w * (AT[5] + w * (AT[7] + w * AT[9]))));
    const int ii = i < 0 ? 0 : i;
    const double r = i < 0 ? xr - xr * (s1 + s2) : HI[ii] - ((xr * (s1 + s2) - LO[ii]) - xr);
    return s * r;
}
inline double Atan2(double y, double x) {
    const double PI = 3.14159265358979311600e+00, PI_LO = 1.2246467991473531772e-16;
    const double q = x == 0 ? 0.0 : y / x;
    const double z = Atan(std::fabs(q));
    double r = x > 0 ? z : x < 0 ? PI - (z - PI_LO) : PI / 2;
    if (x == 0 && y == 0) r = 0.0;
    if (x < 0 && y == 0) r = PI;
    return y < 0 ? -r : r;
}
inline double Sin(double x) {
    const double n = std::nearbyint(x * 6.36619772367581382433e-01);
    const double r = x - n * 1.57079632673412561417e+00, w = n * 6.07710050650619224932e-11;
    const double y0 = r - w, y1 = (r - y0) - w;
    const int q = int(int64_t(n) & 3);
    const double z = y0 * y0;
    double s, c;
    {
        const double v = z * y0, rr = 8.33333333332248946124e-03 + z * (-1.98412698298579493134e-04 + z * (2.75573137070700676789e-06 + z * (-2.50507602534068634195e-08 + z * 1.58969099521155010221e-10)));
        s = y0 - ((z * (0.5 * y1 - v * rr) - y1) - v * -1.66666666666666324348e-01);
    }
    {
        const double rr = z * (4.16666666666666019037e-02 + z * (-1.38888888888741095749e-03 + z * (2.48015872894767294178e-05 + z * (-2.75573143513906633035e-07 + z * (2.08757232129817482790e-09 + z * -1.13596475577881948265e-11)))));
        const double hz = 0.5 * z, ww = 1.0 - hz;
        c = ww + (((1.0 - ww) - hz) + (z * rr - y0 * y1));
    }
    return q == 0 ? s : q == 1 ? c : q == 2 ? -s : -c;
}
inline double Hypot(double x, double y) { return std::sqrt(x * x + y * y); }
}  // namespace dm

inline double Smooth(double a, double b, double x) {
    double t = (x - a) / (b - a);
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t * t * (3 - 2 * t);
}
inline uint8_t U8(double v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }   // (np.clip(0, 255).astype(uint8))

// ---- the families (stagederive.py run_*)
inline bool Town(const Recipe& r, Par& q, Img& out) {
    Img a, b;
    if (!Texture(r, q.Blob(), a) || !Texture(r, q.Blob(), b)) return false;
    uint8_t haze[3];
    for (auto& v : haze) v = q.Get<uint8_t>();
    const int LV = q.Get<uint8_t>();
    if (!q.ok || LV < 1 || LV > 8) return false;
    const Img im[2] = {Resize(Channels(a, 0, 3), 512, 512, kLanczos), Resize(Channels(b, 0, 3), 512, 512, kLanczos)};
    out = Img(1024, 512 * LV, 4, 255);
    for (int lv = 0; lv < LV; lv++) {
        const float al = float(.05 + .15 * lv);
        for (int n = 0; n < 2; n++)
            for (int y = 0; y < 512; y++)
                for (int x = 0; x < 512; x++)
                    for (int k = 0; k < 3; k++) {
                        const int v = im[n].at(x, y)[k];
                        out.at(512 * n + x, 512 * lv + y)[k] = uint8_t(int(float(v) + al * float(int(haze[k]) - v)));
                    }
    }
    return true;
}

// ct_build enlarge(): colours (doubles, 3 a pixel) + clear (true = sky) -> RGBA 4 x as big
inline Img Enlarge(int W, int H, std::vector<double> col, const std::vector<uint8_t>& clear, float soft) {
    std::vector<double> m(size_t(W) * H), n(col.size()), qn(m.size());
    for (size_t i = 0; i < m.size(); i++) m[i] = clear[i] ? 0.0 : 1.0;
    for (int it = 0; it < 6; it++) {
        std::fill(n.begin(), n.end(), 0.0); std::fill(qn.begin(), qn.end(), 0.0);
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                for (int y = 0; y < H; y++)
                    for (int x = 0; x < W; x++) {
                        const size_t s = size_t((y - dy + H) % H) * W + size_t((x - dx + W) % W), i = size_t(y) * W + x;
                        for (int k = 0; k < 3; k++) n[i * 3 + k] += col[s * 3 + k] * m[s];
                        qn[i] += m[s];
                    }
        for (size_t i = 0; i < m.size(); i++)
            if (m[i] == 0 && qn[i] > 0) { for (int k = 0; k < 3; k++) col[i * 3 + k] = n[i * 3 + k] / qn[i]; m[i] = 1; }
    }
    Img C(W, H, 3), A(W, H, 1);
    for (size_t i = 0; i < col.size(); i++) C.p[i] = U8(col[i]);
    for (size_t i = 0; i < m.size(); i++) A.p[i] = clear[i] ? 0 : 255;
    C = Resize(C, W * 4, H * 4, soft > 2 ? kBicubic : kLanczos);
    A = Resize(A, W * 4, H * 4, kBicubic);
    GaussianBlur(A, soft);
    Img o(W * 4, H * 4, 4);
    for (size_t i = 0; i < A.p.size(); i++) {
        for (int k = 0; k < 3; k++) o.p[i * 4 + k] = C.p[i * 3 + k];
        o.p[i * 4 + 3] = uint8_t(Smooth(.35, .75, double(A.p[i]) / 255) * 255);
    }
    return o;
}

inline bool Castle(const Recipe& r, Par& q, Img& out) {
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    const int lim = q.Get<uint8_t>();
    if (!q.ok) return false;
    std::vector<double> col(size_t(t.w) * t.h * 3);
    std::vector<uint8_t> clear(size_t(t.w) * t.h);
    for (size_t i = 0; i < clear.size(); i++) { for (int k = 0; k < 3; k++) col[i * 3 + k] = t.p[i * 4 + k]; clear[i] = t.p[i * 4 + 3] < lim; }
    out = Enlarge(t.w, t.h, std::move(col), clear, 2.6f);
    return true;
}

inline bool Tile(const Recipe& r, Par& q, Img& out) {
    const int snow = q.Get<uint8_t>();
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    t = FlipY(t);
    const int x0 = q.Get<uint16_t>(), y0 = q.Get<uint16_t>(), x1 = q.Get<uint16_t>(), y1 = q.Get<uint16_t>();
    if (!q.ok || x0 >= x1 || y0 >= y1 || x1 > t.w || y1 > t.h) return false;
    const Img a = Crop(t, x0, y0, x1, y1);
    const int W = a.w, H = a.h;
    std::vector<double> col(size_t(W) * H * 3);
    std::vector<uint8_t> clear(size_t(W) * H);
    for (size_t i = 0; i < clear.size(); i++) for (int k = 0; k < 3; k++) col[i * 3 + k] = a.p[i * 4 + k];
    if (snow) {
        for (size_t i = 0; i < clear.size(); i++) clear[i] = a.p[i * 4 + 3] <= 100;
    } else {
        const uint8_t* ref = a.at(2, 0);
        std::vector<uint8_t> ok(clear.size());
        for (size_t i = 0; i < ok.size(); i++) {
            const int R = a.p[i * 4], G = a.p[i * 4 + 1], B = a.p[i * 4 + 2];
            const bool sky = std::abs(R - ref[0]) + std::abs(G - ref[1]) + std::abs(B - ref[2]) < 60 || (B > 195 && B - R > 48 && B >= G);
            ok[i] = sky || (B > 180 && B - R > 80);
        }
        std::vector<std::pair<int, int>> st;
        for (int x = 0; x < W; x++) { st.push_back({0, x}); st.push_back({H - 1, x}); }
        for (int y = 0; y < H; y++) { st.push_back({y, 0}); st.push_back({y, W - 1}); }
        while (!st.empty()) {
            const auto [y, x] = st.back();
            st.pop_back();
            if (y < 0 || y >= H || x < 0 || x >= W) continue;
            const size_t i = size_t(y) * W + x;
            if (clear[i] || !ok[i]) continue;
            clear[i] = 1;
            st.push_back({y + 1, x}); st.push_back({y - 1, x}); st.push_back({y, x + 1}); st.push_back({y, x - 1});
        }
    }
    out = Enlarge(W, H, std::move(col), clear, 1.2f);
    return true;
}

inline bool Strip(const Recipe& r, Par& q, Img& out) {
    Img T;
    if (!Tile(r, q, T)) return false;
    const int W = int(q.Get<uint32_t>()), H = int(q.Get<uint32_t>()), end = int(q.Get<uint32_t>());
    double haze[3];
    uint8_t hz8[3], hc[3];
    for (int k = 0; k < 3; k++) { hz8[k] = q.Get<uint8_t>(); haze[k] = hz8[k]; }
    for (auto& v : hc) v = q.Get<uint8_t>();
    const uint8_t* top = q.Take(size_t(W) * 2);
    if (!q.ok || W < 1 || H < 1 || W > 16384 || H > 4096) return false;
    Img hill(W, H, 1);
    for (int x = 0; x < W; x++) { const int t0 = At<uint16_t>(top, size_t(x)); for (int y = (std::max)(t0, 0); y < H; y++) hill.at(x, y)[0] = 255; }
    GaussianBlur(hill, 1.5f);
    Img img(W, H, 4), hp(W, H, 4);
    for (size_t i = 0; i < size_t(W) * H; i++) {
        for (int k = 0; k < 3; k++) { img.p[i * 4 + k] = hz8[k]; hp.p[i * 4 + k] = hc[k]; }
        hp.p[i * 4 + 3] = hill.p[i];
    }
    AlphaComposite(img, hp);
    const int nc = q.Get<uint8_t>();
    for (int j = 0; j < nc; j++) {
        const int px = q.Get<int32_t>(), flip = q.Get<uint8_t>(), cut = q.Get<uint16_t>(), nw = q.Get<uint16_t>(), nh = q.Get<uint16_t>();
        if (!q.ok || cut >= T.w || nw < 1 || nh < 1) return false;
        Img t = flip ? FlipX(T) : T;
        if (cut) t = Crop(t, cut, 0, t.w, t.h);
        t = ResizeRgba(t, nw, nh, kLanczos);
        Img c(W, H, 4);
        const int y = H - nh, xa = (std::max)(px, 0), xb = (std::min)(px + nw, W), ya = (std::max)(y, 0), yb = (std::min)(y + nh, H);
        for (int yy = ya; yy < yb; yy++) if (xa < xb) memcpy(c.at(xa, yy), t.at(xa - px, yy - y), size_t(xb - xa) * 4);
        AlphaComposite(img, c);
    }
    out = Img(W, H, 4);
    for (int x = 0; x < W; x++) {
        const double xs = x;
        const double hz = (.14 + .62 * (1 - Smooth(0, end * 1.02, xs))) * std::sqrt(1 - Smooth(end * .93, end * 1.12, xs));
        const double lowx = 1 - Smooth(end * .9, end * 1.1, xs), sx = Smooth(0, 60, xs);
        for (int y = 0; y < H; y++) {
            const uint8_t* s = img.at(x, y);
            uint8_t* d = out.at(x, y);
            for (int k = 0; k < 3; k++) { double v = s[k]; v += (haze[k] - v) * hz; d[k] = U8(v); }
            const double yy = double(y) / H;
            const double low = Smooth(.80, 1., yy) * lowx;
            double al = s[3];
            al *= 1 - low;
            al *= sx;
            double c3 = double(y) / 3.;
            c3 = c3 < 0 ? 0 : c3 > 1 ? 1 : c3;
            al *= c3;
            d[3] = U8(al);
        }
    }
    return true;
}

inline bool Inflate1(Par b, size_t n, std::vector<uint8_t>& out) {   // a zlib blob of exactly n bytes
    if (!b.ok || b.left < 2) return false;
    Bytes v;
    if (!Inflate(b.p, b.left, v, n) || v.size() != n) return false;
    out.assign(v.begin(), v.end());
    return true;
}

inline bool Gate(const Recipe& r, Par& q, Img& out) {
    Img b;
    if (!Texture(r, q.Blob(), b)) return false;
    const int bx = q.Get<uint16_t>(), by = q.Get<uint16_t>();
    const int W = int(q.Get<uint32_t>()), H = int(q.Get<uint32_t>());
    const int snow = q.Get<uint8_t>();
    double v9[9];
    for (double& v : v9) v = q.Get<double>();
    const double L0 = v9[0], y1 = v9[1], S = v9[2], cx = v9[3], hw = v9[4], foot = v9[5], spring = v9[6], tor = v9[7], gk = v9[8];
    const uint8_t* n64 = q.Take(64 * 64);
    if (!q.ok || W < 1 || H < 1 || W > 8192 || H > 8192 || bx + 141 > b.w || by + 113 > b.h) return false;
    std::vector<uint8_t> ov1, ov2;
    if (!Inflate1(q.Blob(), size_t(W) * H * 4, ov1) || !Inflate1(q.Blob(), size_t(W) * H * 4, ov2)) return false;
    const Img br = Resize(Channels(Crop(b, bx, by, bx + 141, by + 113), 0, 3), 141 * 3, 113 * 3, kLanczos);
    Img wall(W, H, 3);
    for (int y = -60; y < H; y += br.h)
        for (int x = 0; x < W; x += br.w)
            for (int yy = (std::max)(y, 0); yy < (std::min)(y + br.h, H); yy++)
                memcpy(wall.at(x, yy), br.at(0, yy - y), size_t((std::min)(x + br.w, W) - x) * 3);
    Img n64i(64, 64, 1);
    memcpy(n64i.p.data(), n64, 64 * 64);
    const Img noiseI = Resize(n64i, W, H, kBicubic);
    out = Img(W, H, 4, 255);
    std::vector<double> a(size_t(W) * H * 3);
    std::vector<uint8_t> ins(size_t(W) * H);
    const double stone[3] = {snow ? 190. : 205., snow ? 180. : 188., snow ? 150. : 140.};
    const double kp[3] = {1.05, .95, .82}, kh[3] = {1.0, .74, .46};
    for (int y = 0; y < H; y++) {
        const double Y = y1 - (y + .5) / S;
        for (int x = 0; x < W; x++) {
            const double X = (x + .5) / S + L0;
            const size_t i = size_t(y) * W + x;
            const double rr = dm::Hypot(X - cx, (std::max)(Y - spring, 0.0));
            const double dist = Y > spring ? rr : std::fabs(X - cx);
            auto inside = [&](double m) { return dist < hw + m && Y > foot - 60; };
            const bool fr = inside(34) && !inside(0);
            const double ang = dm::Atan2(Y - spring, X - cx);
            const double seg = Y > spring ? ang / (kPi / 11) : (Y - foot) / 46;
            const double fs = std::fabs(seg - std::nearbyint(seg));
            const double edge = dist - hw;
            const double noise = double(noiseI.p[i]) / 255;
            double tone = .80 + .16 * dm::Sin(std::nearbyint(seg) * 2.4) * .5 + .22 * (noise - .5);
            tone *= 1 - .55 * (1 - Smooth(.02, .09, fs)) - .5 * (1 - Smooth(0, 6, (std::min)(edge, 34 - edge)));
            tone += .16 * Smooth(22, 32, edge) * (1 - Smooth(30, 34, edge));
            double px[3];
            for (int k = 0; k < 3; k++) px[k] = fr ? stone[k] * tone : double(wall.p[i * 3 + k]);
            ins[i] = inside(0);
            if (ins[i]) {
                double u = dist / hw;
                u = u < 0 ? 0 : u > 1 ? 1 : u;
                const double depth = Smooth(.30, 1., u);
                const int xr = ((x - 37) % W + W) % W;
                const uint8_t* b2 = wall.at(xr, y);
                double pas[3];
                for (int k = 0; k < 3; k++) pas[k] = double(b2[k]) * (.10 + .26 * (depth * depth)) * kp[k];
                const double r2s[2] = {76, 49}, sp2s[2] = {262, 240}, lits[2] = {.62, 1.05};
                for (int qq = 0; qq < 2; qq++) {
                    const double e = Y > sp2s[qq] ? dm::Hypot(X - cx, Y - sp2s[qq]) : std::fabs(X - cx);
                    const bool ring = e < r2s[qq] + 9 - 2 * qq && Y > 138 - 10 * (1 - qq), hole = e < r2s[qq] && Y > 138 - 10 * (1 - qq);
                    if (ring) { const double c3[3] = {104, 86, 58.}; for (int k = 0; k < 3; k++) pas[k] = c3[k] * (.75 + .35 * (noise - .5)); }
                    if (hole) {
                        const double g1 = (X - cx) / 60., g2 = (Y - 175) / 70.;
                        const double f = .20 + lits[qq] * .55 * dm::Exp(-(g1 * g1) - g2 * g2);
                        for (int k = 0; k < 3; k++) pas[k] = double(b2[k]) * kh[k] * f;
                    }
                }
                double uc = u - .4;
                uc = uc < 0 ? 0 : uc;
                const bool fl = Y < 138 - 30 * uc;
                if (fl) { const double c3[3] = {60, 52, 40.}; for (int k = 0; k < 3; k++) pas[k] = c3[k] * (.5 + .5 * depth); }
                if (!snow && fl && std::fabs(X - cx) < 80) {
                    const bool ed = std::fabs(std::fabs(X - cx) - 70) < 4;
                    const double c3[3] = {92, 26, 30.}, c4[3] = {150, 116, 40.};
                    for (int k = 0; k < 3; k++) pas[k] = ed ? c4[k] : c3[k];
                }
                for (int k = 0; k < 3; k++) px[k] = pas[k];
            }
            const double sh = (1 - .50 * Smooth(300, 560, Y)) * (1 - .45 * (1 - Smooth(-289, -289 + 120, X))) * (1 - .25 * (1 - Smooth(100, 170, Y)));
            for (int k = 0; k < 3; k++) { double v = px[k]; v *= gk; v *= sh; a[i * 3 + k] = v; }
        }
    }
    const double tk[3] = {1.35, .85, .35};
    for (int y = 0; y < H; y++) {
        const double Y = y1 - (y + .5) / S;
        for (int x = 0; x < W; x++) {
            const double X = (x + .5) / S + L0;
            const size_t i = size_t(y) * W + x;
            double v[3];
            for (int k = 0; k < 3; k++) v[k] = ov1[i * 4 + 3] == 255 ? double(ov1[i * 4 + k]) : double(U8(a[i * 3 + k]));
            if (!ins[i])
                for (const double tx : {cx - tor, cx + tor}) {
                    const double rq = dm::Hypot(X - tx, (Y - 330) * .9) / 80;
                    const double kk = dm::Exp(-(rq * rq));
                    for (int k = 0; k < 3; k++) v[k] = v[k] * (1 + kk * tk[k]);
                }
            for (int k = 0; k < 3; k++) out.p[i * 4 + k] = ov2[i * 4 + 3] == 255 ? ov2[i * 4 + k] : U8(v[k]);
        }
    }
    return true;
}

// cg_light's ndimage.gaussian_filter along one axis (float32 values, double weights, 'symmetric' edges)
inline void Gauss1(std::vector<float>& a, int W, int H, int C, const std::vector<double>& k, bool alongY) {
    const int r = int(k.size() - 1) / 2, n = alongY ? H : W;
    std::vector<int> idx(size_t(n + 2 * r));
    for (int i = -r; i < n + r; i++) {
        int j = i;
        while (j < 0 || j >= n) j = j < 0 ? -j - 1 : 2 * n - 1 - j;
        idx[size_t(i + r)] = j;
    }
    std::vector<float> o(a.size(), 0.0f);   // (each output: o += k[j] * a[...] in the order of j, as numpy does it)
    const size_t row = size_t(W) * C;
    if (alongY) {
        for (size_t j = 0; j < k.size(); j++)
            for (int i = 0; i < n; i++) {
                float* d = &o[size_t(i) * row];
                const float* s = &a[size_t(idx[size_t(i) + j]) * row];
                for (size_t e = 0; e < row; e++) d[e] = float(double(d[e]) + k[j] * double(s[e]));
            }
    } else {
        for (int l = 0; l < H; l++) {
            float* d = &o[size_t(l) * row];
            const float* s = &a[size_t(l) * row];
            for (size_t j = 0; j < k.size(); j++)
                for (int i = 0; i < n; i++) {
                    const size_t si = size_t(idx[size_t(i) + j]) * C;
                    for (int ch = 0; ch < C; ch++) d[size_t(i) * C + ch] = float(double(d[size_t(i) * C + ch]) + k[j] * double(s[si + ch]));
                }
        }
    }
    a.swap(o);
}
inline void Gauss2(std::vector<float>& a, int W, int H, int C, const std::vector<double>& k) { Gauss1(a, W, H, C, k, true); Gauss1(a, W, H, C, k, false); }

inline bool Bulbs(const Recipe& r, Par& q, Img& out) {
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    const int g8 = q.Get<uint8_t>(), grp = g8 < 128 ? g8 : g8 - 256, ng = q.Get<uint8_t>(), nskip = q.Get<uint8_t>();   // (grp: i8, -1 = all)
    std::vector<std::array<int, 4>> skips;
    for (int i = 0; i < nskip; i++) skips.push_back({q.Get<uint16_t>(), q.Get<uint16_t>(), q.Get<uint16_t>(), q.Get<uint16_t>()});
    std::vector<double> K[4];
    for (auto& k : K) {
        const size_t n = q.Get<uint16_t>();
        const uint8_t* p = q.Take(n * 8);
        if (!p || !(n & 1)) return false;
        for (size_t i = 0; i < n; i++) k.push_back(At<double>(p, i));
    }
    if (!q.ok || ng < 1) return false;
    const int W = t.w, H = t.h;
    const size_t N = size_t(W) * H;
    std::vector<float> qq(N * 3), l(N);
    for (size_t i = 0; i < N; i++) {
        for (int k = 0; k < 3; k++) qq[i * 3 + k] = float(t.p[i * 4 + k]) / 255.0f;
        const float c0 = qq[i * 3], c1 = qq[i * 3 + 1], c2 = qq[i * 3 + 2];
        const float mx = (std::max)((std::max)(c0, c1), c2), mean = ((c0 + c1) + c2) / 3.0f;
        l[i] = mx * 0.5f + mean * 0.5f;
    }
    std::vector<float> gl = l;
    Gauss2(gl, W, H, 1, K[0]);
    std::vector<uint8_t> core(N);
    for (size_t i = 0; i < N; i++) core[i] = l[i] > float(0.58) && l[i] - gl[i] > float(0.085);
    for (auto& s : skips) for (int y = s[1]; y < (std::min)(s[3], H); y++) for (int x = s[0]; x < (std::min)(s[2], W); x++) core[size_t(y) * W + x] = 0;
    std::vector<int> lab(N, 0);
    std::vector<int64_t> cnt(1, 0);
    std::vector<double> sy(1, 0), sx(1, 0);
    int k = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            if (!core[size_t(y) * W + x] || lab[size_t(y) * W + x]) continue;
            k++;
            cnt.push_back(0); sy.push_back(0); sx.push_back(0);
            std::vector<std::pair<int, int>> st{{y, x}};
            lab[size_t(y) * W + x] = k;
            while (!st.empty()) {
                const auto [a, b] = st.back();
                st.pop_back();
                const int nb[4][2] = {{a + 1, b}, {a - 1, b}, {a, b + 1}, {a, b - 1}};
                for (auto& c : nb)
                    if (c[0] >= 0 && c[0] < H && c[1] >= 0 && c[1] < W && core[size_t(c[0]) * W + c[1]] && !lab[size_t(c[0]) * W + c[1]]) {
                        lab[size_t(c[0]) * W + c[1]] = k;
                        st.push_back({c[0], c[1]});
                    }
            }
        }
    for (int y = 0; y < H; y++)   // (bincount: in reading order)
        for (int x = 0; x < W; x++) { const int lb = lab[size_t(y) * W + x]; cnt[size_t(lb)]++; sy[size_t(lb)] += y; sx[size_t(lb)] += x; }
    std::vector<int> ok;
    for (int i = 0; i < k; i++) if (cnt[size_t(i + 1)] >= 4 && cnt[size_t(i + 1)] <= 130) ok.push_back(i);
    auto cyv = [&](int i) { return sy[size_t(i + 1)] / double((std::max)(cnt[size_t(i + 1)], int64_t(1))); };
    auto cxv = [&](int i) { return sx[size_t(i + 1)] / double((std::max)(cnt[size_t(i + 1)], int64_t(1))); };
    std::stable_sort(ok.begin(), ok.end(), [&](int a, int b) {
        const double ra = std::nearbyint(cyv(a) / 14), rb = std::nearbyint(cyv(b) / 14);
        if (ra != rb) return ra < rb;
        return cxv(a) < cxv(b);
    });
    std::vector<int> gr(size_t(k + 1), -1);
    for (size_t j = 0; j < ok.size(); j++) gr[size_t(ok[j] + 1)] = int(j % size_t(ng));
    std::vector<float> m(N);
    for (size_t i = 0; i < N; i++) { const int g = gr[size_t(lab[i])]; m[i] = (grp < 0 ? g >= 0 : g == grp) ? 1.0f : 0.0f; }
    std::vector<float> g22 = m, g5 = m, g3 = m, qm(N * 3);
    Gauss2(g22, W, H, 1, K[1]); Gauss2(g5, W, H, 1, K[2]); Gauss2(g3, W, H, 1, K[3]);
    for (size_t i = 0; i < N; i++) for (int c = 0; c < 3; c++) qm[i * 3 + c] = qq[i * 3 + c] * m[i];
    Gauss2(qm, W, H, 3, K[3]);
    out = Img(W, H, 4);
    auto c01 = [](float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; };
    for (size_t i = 0; i < N; i++) {
        float a = c01(m[i] * float(0.9) + g22[i] * 1.0f + g5[i] * float(0.8));
        a = a * (a > float(0.04) ? 1.0f : 0.0f);
        const float den = (std::max)(g3[i], float(1e-3));
        for (int c = 0; c < 3; c++) {
            const float col = c01((qm[i * 3 + c] / den) * float(1.1));
            out.p[i * 4 + c] = uint8_t(c01(col) * 255.0f + 0.5f);
        }
        out.p[i * 4 + 3] = uint8_t(c01(a) * 255.0f + 0.5f);
    }
    return true;
}

// ---- numpy's and sg_build's helpers (stagederive.py pw_sum, MT, noise, paste_mask, smooth32, interp)
inline float PwSum(const float* a, size_t n) {   // numpy's pairwise float32 sum
    if (n < 8) { float r = -0.0f; for (size_t i = 0; i < n; i++) r = r + a[i]; return r; }
    if (n <= 128) {
        float r[8];
        for (int j = 0; j < 8; j++) r[j] = a[j];
        size_t i = 8;
        for (; i < n - (n % 8); i += 8) for (int j = 0; j < 8; j++) r[j] = r[j] + a[i + j];
        float res = ((r[0] + r[1]) + (r[2] + r[3])) + ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; i++) res = res + a[i];
        return res;
    }
    size_t n2 = n / 2;
    n2 -= n2 % 8;
    return PwSum(a, n2) + PwSum(a + n2, n - n2);
}
inline float Mean3(float a, float b, float c) { return ((a + b) + c) / 3.0f; }
inline float Smooth32(float x, double a, double b) {
    float t = (x - float(a)) / float(b - a);
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    return t * t * (3.0f - 2.0f * t);
}
inline float C01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }
inline double C01d(double v) { return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v; }
inline float Linspace(int i, int n, double a, double b) {   // np.linspace(a, b, n, dtype=float32)[i]
    if (i == n - 1) return float(b);
    const double step = (b - a) / double(n - 1);
    return float(double(i) * step + a);
}
inline double Interp(double x, const std::vector<double>& xp, const std::vector<double>& fp) {
    if (x <= xp.front()) return fp.front();
    if (x >= xp.back()) return fp.back();
    size_t j = size_t(std::upper_bound(xp.begin(), xp.end(), x) - xp.begin()) - 1;
    if (x == xp[j]) return fp[j];
    return (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]) * (x - xp[j]) + fp[j];
}

struct MT {   // np.random.RandomState(seed).rand
    uint32_t mt[624]; int i = 624;
    explicit MT(uint32_t seed) { mt[0] = seed; for (int k = 1; k < 624; k++) mt[k] = 1812433253u * (mt[k - 1] ^ (mt[k - 1] >> 30)) + uint32_t(k); }
    uint32_t U32() {
        if (i >= 624) {
            for (int k = 0; k < 624; k++) {
                const uint32_t y = (mt[k] & 0x80000000u) | (mt[(k + 1) % 624] & 0x7fffffffu);
                mt[k] = mt[(k + 397) % 624] ^ (y >> 1) ^ ((y & 1) ? 0x9908b0dfu : 0u);
            }
            i = 0;
        }
        uint32_t y = mt[i++];
        y ^= y >> 11; y ^= (y << 7) & 0x9d2c5680u; y ^= (y << 15) & 0xefc60000u; y ^= y >> 18;
        return y;
    }
    double Rand() { const uint32_t a = U32() >> 5, b = U32() >> 6; return (a * 67108864.0 + b) / 9007199254740992.0; }
};

struct ImgF { int w = 0, h = 0; std::vector<float> p; ImgF() {} ImgF(int w_, int h_) : w(w_), h(h_), p(size_t(w_) * h_, 0.0f) {} };
// 'F' resampling passes (Resample.c 32bpc: double sums, the normalised weights)
inline ImgF PassXF(const ImgF& a, const Coeffs& c, const std::vector<double>& kk, int y0, int y1) {
    ImgF o(int(c.xmin.size()), y1 - y0);
    for (int y = y0; y < y1; y++)
        for (int xx = 0; xx < o.w; xx++) {
            double ss = 0.0;
            for (int x = 0; x < c.n[size_t(xx)]; x++) ss = ss + double(a.p[size_t(y) * a.w + c.xmin[size_t(xx)] + x]) * kk[size_t(xx) * c.ksize + x];
            o.p[size_t(y - y0) * o.w + xx] = float(ss);
        }
    return o;
}
inline ImgF PassYF(const ImgF& a, const Coeffs& c, const std::vector<double>& kk, int shift, int x0, int x1) {
    ImgF o(x1 - x0, int(c.xmin.size()));
    for (int yy = 0; yy < o.h; yy++)
        for (int x = x0; x < x1; x++) {
            double ss = 0.0;
            for (int y = 0; y < c.n[size_t(yy)]; y++) ss = ss + double(a.p[size_t(c.xmin[size_t(yy)] - shift + y) * a.w + x]) * kk[size_t(yy) * c.ksize + y];
            o.p[size_t(yy) * o.w + (x - x0)] = float(ss);
        }
    return o;
}
// the normalised double weights (MakeCoeffs keeps only the fixed-point ones)
inline std::vector<double> Weights(int inSize, int outSize, Flt f, Coeffs& c) {
    double (*fn)(double) = f == kBilinear ? FilterBilinear : f == kBicubic ? FilterBicubic : FilterLanczos;
    c = MakeCoeffs(inSize, outSize, f);
    double scale = double(inSize) / outSize, filterscale = scale;
    if (filterscale < 1.0) filterscale = 1.0;
    std::vector<double> kk(size_t(outSize) * c.ksize, 0.0);
    for (int xx = 0; xx < outSize; xx++) {
        const double center = 0 + (xx + 0.5) * scale, ss = 1.0 / filterscale;
        double ww = 0.0;
        const int xmin = c.xmin[size_t(xx)], n = c.n[size_t(xx)];
        for (int x = 0; x < n; x++) { const double w = fn((x + xmin - center + 0.5) * ss); kk[size_t(xx) * c.ksize + x] = w; ww += w; }
        for (int x = 0; x < n; x++) if (ww != 0.0) kk[size_t(xx) * c.ksize + x] /= ww;
    }
    return kk;
}
inline ImgF ResizeF(const ImgF& a, int w, int h, Flt f) {
    if (a.w == w && a.h == h) return a;
    Coeffs ch, cv;
    const std::vector<double> kh = Weights(a.w, w, f, ch), kv = Weights(a.h, h, f, cv);
    const bool needH = w != a.w, needV = h != a.h;
    if (!(a.h - h > 0 && a.h - h > (a.w - w) * 2)) {
        const int yf = cv.xmin.front(), yl = cv.xmin.back() + cv.n.back();
        if (needH) { ImgF t = PassXF(a, ch, kh, yf, yl); return needV ? PassYF(t, cv, kv, yf, 0, t.w) : t; }
        return PassYF(a, cv, kv, 0, 0, a.w);
    }
    const int xf = ch.xmin.front(), xl = ch.xmin.back() + ch.n.back();
    if (needV) {
        ImgF t = PassYF(a, cv, kv, 0, xf, xl);
        if (!needH) return t;
        Coeffs c2 = ch;
        for (int& v : c2.xmin) v -= xf;
        return PassXF(t, c2, kh, 0, t.h);
    }
    return PassXF(a, ch, kh, 0, a.h);
}

inline std::vector<float> Noise(int h, int w, double cell, uint32_t seed, int octs = 3) {   // sg_build.noise
    MT rng(seed);
    std::vector<float> out(size_t(w) * h, 0.0f);
    double a = 1.0;
    for (int k = 0; k < octs; k++) {
        const double c = (std::max)(2.0, cell / double(1 << k));
        const int gh = int(h / c) + 3, gw = int(w / c) + 3;
        ImgF g(gw, gh);
        for (float& v : g.p) v = float(rng.Rand());
        const ImgF res = ResizeF(g, w, h, kBicubic);
        const float af = float(a);
        for (size_t i = 0; i < out.size(); i++) out[i] = out[i] + af * res.p[i];
        a *= .5;
    }
    float mn = out[0], mx = out[0];
    for (float v : out) { mn = (std::min)(mn, v); mx = (std::max)(mx, v); }
    for (float& v : out) v = (v - mn) / (mx - mn);
    return out;
}

inline void PasteMask(Img& d, const Img& s, const Img& m, int x0, int y0) {   // Image.paste(s, (x0, y0), m) ('L' mask)
    for (int y = 0; y < s.h; y++)
        for (int x = 0; x < s.w; x++) {
            const uint32_t mv = m.at(x, y)[0];
            uint8_t* o = d.at(x0 + x, y0 + y);
            for (int k = 0; k < d.c; k++) { const uint32_t t = o[k] * (255 - mv) + s.at(x, y)[k] * mv + 128; o[k] = uint8_t(((t >> 8) + t) >> 8); }
        }
}

// ---- 6 cliff shade (sg_build shaded_card)
inline bool Shade(const Recipe& r, Par& q, Img& out) {
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    const int x0 = q.Get<uint16_t>(), y0 = q.Get<uint16_t>(), x1 = q.Get<uint16_t>(), y1 = q.Get<uint16_t>();
    float card[3];
    for (float& v : card) v = q.Get<float>();
    if (!q.ok || x0 >= x1 || y0 >= y1 || x1 > t.w || y1 > t.h) return false;
    out = Img(x1 - x0, y1 - y0, 4, 255);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float c[3];
            for (int k = 0; k < 3; k++) c[k] = float(t.at(x, y)[k]) / 255.0f;
            const float l = Mean3(c[0], c[1], c[2]);
            const float l2 = l < float(.28) ? l * float(.98) : float(.2744) + (l - float(.28)) * float(.62);
            for (float& v : c) v = v * l2 / (std::max)(l, float(1e-3));
            const float g = Mean3(c[0], c[1], c[2]);
            uint8_t* o = out.at(x - x0, y - y0);
            for (int k = 0; k < 3; k++) o[k] = uint8_t(C01((g + (c[k] - g) * float(1.12)) * card[k]) * 255.0f);
        }
    return true;
}

// ---- 7 water, right (sg_build water_right)
inline bool Water(const Recipe& r, Par& q, Img& out) {
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    const float med = q.Get<float>();
    if (!q.ok) return false;
    const int W = 1500, H = 306;
    const Img tile = Resize(Channels(t, 0, 3), 64 * 24, 64 * 2, kBicubic);
    if (tile.w < W) return false;
    std::vector<float> l(size_t(W) * H);
    for (int y = 0; y < H; y++) {
        const int ty = y < 128 ? y : y < 256 ? 255 - y : y - 256;
        for (int x = 0; x < W; x++) {
            const uint8_t* s = tile.at(x, ty);
            l[size_t(y) * W + x] = Mean3(float(s[0]) / 255.0f, float(s[1]) / 255.0f, float(s[2]) / 255.0f);
        }
    }
    const std::vector<float> n = Noise(H, W, 300, 12);
    const double cDeep[3] = {.25, .55, .48}, cMid[3] = {.50, .72, .64}, cFar[3] = {.80, .89, .81};   // (not 'far': a windows.h macro)
    out = Img(W, H, 4);
    for (int y = 0; y < H; y++) {
        const float v = Linspace(y, H, 0, 1);
        const float s1 = Smooth32(v, .02, .34), s2 = Smooth32(v, .28, .62), f = float(.2) + float(.9) * Smooth32(v, .15, .6);
        const float rm = PwSum(&l[size_t(y) * W], size_t(W)) / float(W);
        for (int x = 0; x < W; x++) {
            const size_t i = size_t(y) * W + x;
            const float l2 = rm * float(.7) + l[i] * float(.3);
            const float add = (l2 - med) * f, nk = float(.94) + float(.12) * n[i];
            uint8_t* o = out.at(x, y);
            for (int k = 0; k < 3; k++) {
                double c = cFar[k] + (cMid[k] - cFar[k]) * double(s1) + (cDeep[k] - cMid[k]) * double(s2);
                c = c + double(add);
                c = c * double(nk);
                o[k] = uint8_t(C01d(c) * 255.0);
            }
            o[3] = uint8_t(double(Smooth32(Linspace(x, W, 0, 1), .03, .40) * 1.0f) * 255.0);
        }
    }
    return true;
}

// ---- 8 carousel drum (cg_build carousel)
inline bool Drum(const Recipe& r, Par& q, Img& out) {
    Img t4;
    if (!Texture(r, q.Blob(), t4)) return false;
    const double q62 = q.Get<double>();
    float bc[3];
    for (float& v : bc) v = q.Get<float>();
    const uint8_t* sh = q.Take(512 * 4);
    std::vector<uint8_t> bm;
    if (!q.ok || !Inflate1(q.Blob(), 512 * 640, bm) || t4.w < 500 || t4.h < 330) return false;
    const Img t = Channels(t4, 0, 3);
    const int W = 512, H = 640;
    Img pn = Resize(Crop(t, 365, 190, 435, 330), W, H, kBicubic);
    GaussianBlur(pn, 6);
    const Img f = Resize(Crop(t, 296, 66, 500, 182), W, 190, kLanczos);
    Img mk(W, 190, 1);
    for (size_t i = 0; i < mk.p.size(); i++) {
        const float m = float((std::max)((std::max)(f.p[i * 3], f.p[i * 3 + 1]), f.p[i * 3 + 2]));
        float v = (m - 26.0f) * 6.0f;
        v = v < 0.0f ? 0.0f : v > 255.0f ? 255.0f : v;
        mk.p[i] = uint8_t(v);
    }
    PasteMask(pn, f, mk, 0, 0);
    PasteMask(pn, FlipY(f), FlipY(mk), 0, H - 190);
    const Img orn = FlipY(Crop(t, 226, 58, 277, 118));
    Img om(orn.w, orn.h, 1);
    for (size_t i = 0; i < om.p.size(); i++) {
        const float oa = Mean3(float(orn.p[i * 3]), float(orn.p[i * 3 + 1]), float(orn.p[i * 3 + 2]));
        om.p[i] = U8((double(oa) - q62) * 7);
    }
    const Img orr = Resize(orn, 214, 252, kLanczos);
    om = Resize(om, 214, 252, kLanczos);
    GaussianBlur(om, 1.5f);
    PasteMask(pn, orr, om, (W - 214) / 2, (H - 252) / 2);
    Img bmi(W, H, 1), h = bmi, co = bmi;
    bmi.p = bm; h.p = bm; co.p = bm;
    GaussianBlur(h, 13);
    GaussianBlur(co, 2);
    out = Img(W, H, 4, 255);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float s = At<float>(sh, size_t(x));
            const size_t i = size_t(y) * W + x;
            const float hv = float(h.p[i]) / 255.0f, cv = float(co.p[i]) / 255.0f;
            for (int k = 0; k < 3; k++) {
                float v = float(pn.p[i * 3 + k]) / 255.0f;
                v = v * s;
                v = v + bc[k] * hv * float(.8);
                v = v * (1.0f - cv) + (bc[k] * float(.4) + float(.6)) * cv;
                out.p[i * 4 + k] = uint8_t(C01(v) * 255.0f);
            }
        }
    return true;
}

// ---- 9 misty hill (sg_build hill)
inline bool Hill(const Recipe& r, Par& q, Img& out) {
    Img tx;
    if (!Texture(r, q.Blob(), tx)) return false;
    double prm[5];
    for (double& v : prm) v = q.Get<double>();
    const double xa = prm[0], xs = prm[1], y0 = prm[2], y1 = prm[3], stretch = prm[4];
    const int nt = q.Get<uint16_t>();
    const uint8_t* tri = q.Take(size_t(nt) * 96);
    const int nc = q.Get<uint8_t>();
    const uint8_t* cv = q.Take(size_t(nc) * 16);
    if (!q.ok || tx.w != 512 || tx.h != 512) return false;
    std::vector<double> cxs, cys;
    for (int i = 0; i < nc; i++) { cxs.push_back(At<double>(cv, size_t(i) * 2)); cys.push_back(At<double>(cv, size_t(i) * 2 + 1)); }
    const int k = 4, W = int((xs - xa) * k), H = int((y1 - y0) * k);
    if (W < 1 || H < 1 || W > 4096 || H > 4096) return false;
    std::vector<float> col(size_t(W) * H * 3, 0.0f);
    std::vector<uint8_t> cov(size_t(W) * H, 0);
    for (int ti = 0; ti < nt; ti++) {
        double v[12];
        for (int j = 0; j < 12; j++) v[j] = At<double>(tri, size_t(ti) * 12 + j);
        const double ax = v[0], ay = v[1], bx = v[2], by = v[3], cx = v[4], cy = v[5];
        const double ar = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay);
        if (std::fabs(ar) < 1e-6) continue;
        for (int y = 0; y < H; y++) {
            const double Y = (y + .5) / k + y0;
            for (int x = 0; x < W; x++) {
                const double X = (x + .5) / k + xa;
                const double b1 = ((X - ax) * (cy - ay) - (cx - ax) * (Y - ay)) / ar;
                const double b2 = ((bx - ax) * (Y - ay) - (X - ax) * (by - ay)) / ar;
                if (!(b1 >= -1e-4 && b2 >= -1e-4 && b1 + b2 <= 1.0001)) continue;
                const double qu = v[6] + b1 * (v[8] - v[6]) + b2 * (v[10] - v[6]);
                const double qv = v[7] + b1 * (v[9] - v[7]) + b2 * (v[11] - v[7]);
                double fx = qu * 512 - .5, fy = (std::min)(qv, .985) * 512 - .5;
                const double fxf = std::floor(fx), fyf = std::floor(fy);
                const int ix = int(fxf), iy = int(fyf);
                fx = fx - fxf; fy = fy - fyf;
                auto px = [&](int j, int i, int c) {
                    const int yy = (std::min)((std::max)(iy + j, 0), 511), xx = (std::min)((std::max)(ix + i, 0), 511);
                    return double(float(tx.at(xx, yy)[c]) / 255.0f);
                };
                const size_t o = size_t(y) * W + x;
                for (int c = 0; c < 3; c++)
                    col[o * 3 + c] = float((px(0, 0, c) * (1 - fx) + px(0, 1, c) * fx) * (1 - fy) + (px(1, 0, c) * (1 - fx) + px(1, 1, c) * fx) * fy);
                cov[o] = 1;
            }
        }
    }
    Img L(W, H, 4);
    for (size_t i = 0; i < cov.size(); i++) {
        for (int c = 0; c < 3; c++) L.p[i * 4 + c] = uint8_t(col[i * 3 + c] * 255.0f);
        L.p[i * 4 + 3] = cov[i] ? 255 : 0;
    }
    const Img R = ResizeRgba(FlipX(L), int(double(W) * stretch), H, kBicubic);
    const int w2 = W + R.w;
    Img full(w2, H, 4);
    for (int y = 0; y < H; y++) { memcpy(full.at(0, y), L.at(0, y), size_t(W) * 4); memcpy(full.at(W, y), R.at(0, y), size_t(R.w) * 4); }
    Img al8 = Channels(full, 3, 1);
    GaussianBlur(al8, float(2 * k));
    std::vector<float> nz;
    if (nc) nz = Noise(H, w2, 30.0 * k, 5);
    const double sxl = (w2 - 1 + .5) / k + xa;
    Img pad(w2 + 16, H + 16, 4);
    for (size_t i = 0; i < pad.p.size(); i += 4) { pad.p[i] = 190; pad.p[i + 1] = 208; pad.p[i + 2] = 184; }
    for (int y = 0; y < H; y++) {
        const double yy = (y + .5) / k + y0;
        for (int x = 0; x < w2; x++) {
            const size_t i = size_t(y) * w2 + x;
            const float al = Smooth32(float(al8.p[i]) / 255.0f, .45, 1.0);
            uint8_t* o = pad.at(x + 8, y + 8);
            if (nc) {
                const double sx = (x + .5) / k + xa;
                const double top = Interp(sx, cxs, cys);
                double a = double(al) * Smooth(-4, 10, (yy - top) + double((nz[i] - 0.5f) * 16.0f));
                a = a * (Smooth(xa, xa + 60, sx) * (1 - Smooth(sxl - 130, sxl, sx)));
                for (int c = 0; c < 3; c++) o[c] = uint8_t(C01d(double(float(full.p[i * 4 + c]) / 255.0f)) * 255.0);
                o[3] = uint8_t(C01d(a) * 255.0);
            } else {
                for (int c = 0; c < 3; c++) o[c] = uint8_t(C01(float(full.p[i * 4 + c]) / 255.0f) * 255.0f);
                o[3] = uint8_t(C01(al) * 255.0f);
            }
        }
    }
    out = ResizeRgba(pad, pad.w / 2, pad.h / 2, kLanczos);
    return true;
}

// ---- more of Pillow (pilport.py to_l / paste / bbox / crop / affine_bicubic)
inline Img ToL(const Img& a) {   // Convert.c rgb2l
    Img o(a.w, a.h, 1);
    for (size_t i = 0; i < o.p.size(); i++) {
        const uint8_t* s = &a.p[i * a.c];
        o.p[i] = uint8_t((uint32_t(s[0]) * 19595 + uint32_t(s[1]) * 38470 + uint32_t(s[2]) * 7471 + 0x8000) >> 16);
    }
    return o;
}
inline void Paste(Img& d, const Img& s, int x, int y) {   // Image.paste(s, (x, y)), no mask, clipped
    const int xa = (std::max)(x, 0), ya = (std::max)(y, 0), xb = (std::min)(x + s.w, d.w), yb = (std::min)(y + s.h, d.h);
    for (int yy = ya; yy < yb; yy++)
        if (xa < xb) memcpy(d.at(xa, yy), s.at(xa - x, yy - y), size_t(xb - xa) * d.c);
}
inline bool Bbox(const Img& m, int& x0, int& y0, int& x1, int& y1) {   // getbbox of an 'L' picture
    x0 = m.w; y0 = m.h; x1 = y1 = -1;
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++)
            if (m.p[size_t(y) * m.w + x]) { x0 = (std::min)(x0, x); x1 = (std::max)(x1, x); y0 = (std::min)(y0, y); y1 = (std::max)(y1, y); }
    if (x1 < 0) return false;
    x1++; y1++;
    return true;
}
inline Img CropZ(const Img& a, int x0, int y0, int x1, int y1) { Img o(x1 - x0, y1 - y0, a.c); Paste(o, a, -x0, -y0); return o; }
inline double Cub(double v1, double v2, double v3, double v4, double d) {
    const double p1 = v2, p2 = -v1 + v3, p3 = 2 * (v1 - v2) + v3 - v4, p4 = -v1 + v2 - v3 + v4;
    return p1 + d * (p2 + d * (p3 + d * p4));
}
inline Img Affine(const Img& a, int w, int h, const double* m) {   // Geometry.c affine BICUBIC (output -> input matrix)
    Img o(w, h, a.c);
    const int W = a.w, H = a.h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const double xi = x + 0.5, yi = y + 0.5;
            double xin = m[0] * xi + m[1] * yi + m[2], yin = m[3] * xi + m[4] * yi + m[5];
            if (!(xin >= 0.0 && xin < W && yin >= 0.0 && yin < H)) continue;
            xin = xin - 0.5; yin = yin - 0.5;
            const double xf = std::floor(xin), yf = std::floor(yin), dx = xin - xf, dy = yin - yf;
            const int ix = int(xf) - 1, iy = int(yf) - 1;
            int cx[4];
            for (int i = 0; i < 4; i++) cx[i] = (std::min)((std::max)(ix + i, 0), W - 1);
            for (int c = 0; c < a.c; c++) {
                auto row = [&](int yy) {
                    yy = (std::min)((std::max)(yy, 0), H - 1);
                    return Cub(a.at(cx[0], yy)[c], a.at(cx[1], yy)[c], a.at(cx[2], yy)[c], a.at(cx[3], yy)[c], dx);
                };
                const double v1 = row(iy);
                const double v2 = (iy + 1 >= 0 && iy + 1 < H) ? row(iy + 1) : v1;
                const double v3 = (iy + 2 >= 0 && iy + 2 < H) ? row(iy + 2) : v2;
                const double v4 = (iy + 3 >= 0 && iy + 3 < H) ? row(iy + 3) : v3;
                const double v = Cub(v1, v2, v3, v4, dy);
                o.at(x, y)[c] = uint8_t(v <= 0.0 ? 0 : v >= 255.0 ? 255 : std::trunc(v));
            }
        }
    return o;
}
inline float F32(double v) { return float(v); }
inline float Rf(double v) { volatile float f = float(v); return f; }   // (rounded to float for sure: MSVC may skip a float cast between double and int)

// ---- 10 cave plate (sg_build Plate: pieces of the stage's sheets in our outlines, stamped, graded)
struct CavePiece { int t, x0, y0, x1, y1; Img mask; int seed, el, er, cw; };
inline Img CavePieceImg(const Img& sheet, const CavePiece& pc) {   // sg_build Sheets.piece
    const int k = 6;
    const Img rgb = Resize(Crop(Channels(sheet, 0, 3), pc.x0, pc.y0, pc.x1, pc.y1), (pc.x1 - pc.x0) * k, (pc.y1 - pc.y0) * k, kBicubic);
    const int H = pc.mask.h, W = pc.mask.w;
    Img mb = pc.mask;
    GaussianBlur(mb, float(2.2 * k));
    std::vector<float> a(size_t(W) * H);
    const std::vector<float> n1 = Noise(H, W, 9.0 * k, uint32_t(pc.seed));
    for (size_t i = 0; i < a.size(); i++) {
        float v = float(mb.p[i]) / 255.0f;
        v = v + ((n1[i] - 0.5f) * F32(.55)) * (1.0f - std::fabs(v * 2.0f - 1.0f));
        a[i] = C01((v - 0.5f) / F32(.07) + 0.5f);
    }
    if (pc.el || pc.er) {
        const std::vector<float> n2 = Noise(H, W, 26.0 * k, 77);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const size_t i = size_t(y) * W + x;
                const float u = Linspace(x, W, 0, 1) + (n2[i] - 0.5f) * F32(.26);
                if (pc.el) a[i] = a[i] * C01((u - F32(.13)) / F32(.012));
                if (pc.er) a[i] = a[i] * C01((F32(.87) - u) / F32(.012));
            }
    }
    if (pc.cw) {
        const std::vector<float> n3 = Noise(H, W, 16.0 * k, 91);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) {
                const size_t i = size_t(y) * W + x;
                const float v = Linspace(y, H, 0, 1) + (n3[i] - 0.5f) * F32(.30);
                a[i] = a[i] * (Smooth32(v, .06, .30) * (1.0f - Smooth32(v, .72, .95)));
            }
    }
    Img dark = ToL(rgb);
    GaussianBlur(dark, float(k * .7));
    Img o(W, H, 4);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const size_t i = size_t(y) * W + x;
            const float v = a[i] * C01((float(dark.p[i]) - 7.0f) / 9.0f);
            uint8_t* d = o.at(x, H - 1 - y);
            memcpy(d, rgb.at(x, y), 3);
            d[3] = uint8_t(v * 255.0f);
        }
    return o;
}
// a family-10 sheet: u8 0 = a texture of this stage; 1 = u16 AFS entry + u32 crc32 of that file, a texture there, then
// u8 x 256 x 3 (brightness -> colour; the evening swamp's slabs: the day stage's C12 in the evening's colours)
inline bool CaveSheet(const Recipe& r, Par& q, Ctx& x, Img& out) {
    const int src = q.Get<uint8_t>();
    if (src == 0) return Texture(r, q.Blob(), out);
    const uint16_t entry = q.Get<uint16_t>();
    const uint32_t crc = q.Get<uint32_t>();
    Par rec = q.Blob();
    const uint8_t* lut = q.Take(768);
    if (src != 1 || !q.ok || !r.src) return false;
    const auto f = r.src->File(entry);
    if (!f.first || Crc32(f.first, f.second) != crc) { x.why = L"the game's stage data (another stage's pictures) isn't the version this was made for (game updated?)"; return false; }
    Img t;
    if (!TextureIn(f, rec, t)) return false;
    out = Img(t.w, t.h, 3);
    for (size_t i = 0; i < size_t(t.w) * t.h; i++) {
        const uint8_t* s = &t.p[i * 4];
        const int g = int(Mean3(float(s[0]), float(s[1]), float(s[2])));
        for (int k = 0; k < 3; k++) out.p[i * 3 + k] = lut[g * 3 + k];
    }
    return true;
}inline bool Cave(const Recipe& r, Par& q, Ctx& cx, Img& out) {
    std::vector<Img> sheets(q.Get<uint8_t>());
    for (Img& s : sheets) if (!CaveSheet(r, q, cx, s)) return false;
    std::vector<std::vector<float>> pows(q.Get<uint8_t>());
    for (auto& p : pows) { q.Get<double>(); const uint8_t* t = q.Take(256 * 4); if (!t) return false; p.resize(256); for (int i = 0; i < 256; i++) p[size_t(i)] = At<float>(t, size_t(i)); }
    std::vector<CavePiece> pcs(q.Get<uint8_t>());
    for (CavePiece& pc : pcs) {
        pc.t = q.Get<uint8_t>(); pc.x0 = q.Get<uint16_t>(); pc.y0 = q.Get<uint16_t>(); pc.x1 = q.Get<uint16_t>(); pc.y1 = q.Get<uint16_t>();
        if (pc.t >= int(sheets.size()) || pc.x1 <= pc.x0 || pc.y1 <= pc.y0 || pc.x1 > sheets[size_t(pc.t)].w || pc.y1 > sheets[size_t(pc.t)].h) return false;
        pc.mask = Img((pc.x1 - pc.x0) * 6, (pc.y1 - pc.y0) * 6, 1);
        if (!Inflate1(q.Blob(), pc.mask.p.size(), pc.mask.p)) return false;
        pc.seed = q.Get<uint16_t>(); pc.el = q.Get<uint8_t>(); pc.er = q.Get<uint8_t>(); pc.cw = q.Get<uint8_t>();
    }
    const int W = q.Get<uint16_t>(), H = q.Get<uint16_t>(), maxw = q.Get<uint16_t>();
    if (!q.ok || W < 1 || H < 1 || W > 8192 || H > 8192) return false;
    std::map<int, Img> cache;
    Img img(W, H, 4);
    const int nops = q.Get<uint16_t>();
    for (int oi = 0; oi < nops && q.ok; oi++) {
        const int op = q.Get<uint8_t>();
        if (op == 1) {   // fill: a dark body behind the stamps
            Img m(W, H, 1);
            if (!Inflate1(q.Blob(), m.p.size(), m.p)) return false;
            float col[3];
            for (float& v : col) v = float(q.Get<double>());
            const std::vector<float> n = Noise(H, W, 60, q.Get<uint16_t>());
            Img s(W, H, 4);
            for (size_t i = 0; i < m.p.size(); i++) {
                for (int c = 0; c < 3; c++) s.p[i * 4 + c] = uint8_t(C01(col[c] * (F32(.6) + F32(.8) * n[i])) * 255.0f);
                s.p[i * 4 + 3] = m.p[i];
            }
            AlphaComposite(img, s);
        } else if (op == 2) {   // a stamp of a piece
            const int pi = q.Get<uint8_t>(), up = q.Get<uint8_t>(), flip = q.Get<uint8_t>(), w = q.Get<uint16_t>(), h = q.Get<uint16_t>(), rot = q.Get<uint8_t>();
            if (!q.ok || pi >= int(pcs.size()) || w < 1 || h < 1) return false;
            if (!cache.count(pi)) cache[pi] = CavePieceImg(sheets[size_t(pcs[size_t(pi)].t)], pcs[size_t(pi)]);
            Img src = cache[pi];
            if (up) src = FlipY(src);
            if (flip) src = FlipX(src);
            Img rr = ResizeRgba(src, w, h, kLanczos);
            if (rot) {
                double m[6];
                for (double& v : m) v = q.Get<double>();
                const int nw = q.Get<uint16_t>(), nh = q.Get<uint16_t>();
                if (!q.ok || nw < 1 || nh < 1) return false;
                rr = Unpremultiply(Affine(Premultiply(rr), nw, nh, m));
            }
            const int pw = q.Get<uint8_t>();
            const float sat = float(q.Get<double>()), bright = float(q.Get<double>());
            float tint[3];
            for (float& v : tint) v = float(q.Get<double>());
            const double shadow = q.Get<double>();
            const int px = q.Get<int32_t>(), py = q.Get<int32_t>(), sdy = q.Get<int32_t>();
            if (!q.ok || (pw != 255 && pw >= int(pows.size()))) return false;
            for (size_t i = 0; i < rr.p.size(); i += 4) {
                float c[3];
                for (int k = 0; k < 3; k++) c[k] = pw == 255 ? float(rr.p[i + k]) / 255.0f : pows[size_t(pw)][rr.p[i + k]];
                const float g = Mean3(c[0], c[1], c[2]);
                for (int k = 0; k < 3; k++) rr.p[i + k] = uint8_t(C01((g + (c[k] - g) * sat) * bright * tint[k]) * 255.0f);
                rr.p[i + 3] = uint8_t((float(rr.p[i + 3]) / 255.0f) * 255.0f);
            }
            if (shadow != 0.0) {
                Img m(W, H, 1);
                Paste(m, Channels(rr, 3, 1), px, py + sdy);
                GaussianBlur(m, float(7 * 2));
                const float sh = float(shadow);
                for (size_t i = 0; i < m.p.size(); i++) {
                    const float f = 1.0f - sh * (float(m.p[i]) / 255.0f);
                    for (int k = 0; k < 3; k++) img.p[i * 4 + k] = uint8_t(float(img.p[i * 4 + k]) * f);
                }
            }
            Img t(W, H, 4);
            Paste(t, rr, px, py);
            AlphaComposite(img, t);
        } else if (op == 3) {   // the plate's grade (sg_build roof / roof_lip / left_wall / inner_wall / back_wall .g)
            const int kind = q.Get<uint8_t>(), x0 = q.Get<int32_t>(), y0 = q.Get<int32_t>();
            float warm[3]; double fog[3];
            for (float& v : warm) v = float(q.Get<double>());
            for (double& v : fog) v = q.Get<double>();
            const double mist = q.Get<double>();
            if (!q.ok || kind < 1 || kind > 5) return false;
            std::vector<float> n;
            if (kind == 1) n = Noise(H, W, 260, 5);
            else if (kind == 2) n = Noise(H, W, 200, 9);
            else if (kind == 3) n = Noise(H, W, 220, 15);
            const float m16 = F32(1 - mist * .16), m12 = F32(1 - mist * .12), fm = F32(mist);
            for (int y = 0; y < H; y++) {
                const float Y = float(y) / 2.0f + float(y0);
                for (int x = 0; x < W; x++) {
                    const float X = float(x) / 2.0f + float(x0);
                    const size_t i = size_t(y) * W + x;
                    uint8_t* p = &img.p[i * 4];
                    float c[3];
                    for (int k = 0; k < 3; k++) c[k] = float(p[k]) / 255.0f;
                    double o[3];
                    if (kind == 1) {
                        float v = (F32(.95) - F32(.30) * Smooth32(Y, 60, 235)) * (F32(.78) + F32(.42) * n[i]);
                        v = v * (F32(.72) + F32(.28) * Smooth32(X, 120, 420));
                        for (int k = 0; k < 3; k++) o[k] = double(c[k] * v * warm[k] * m16) + fog[k] * mist * .16;
                    } else if (kind == 2) {
                        const float v = (F32(.82) + F32(.34) * n[i]) * (1.0f - F32(.35) * Smooth32(Y, 150, 200)) * (F32(.8) + F32(.2) * Smooth32(X, 200, 420));
                        for (int k = 0; k < 3; k++) o[k] = double(c[k] * v * warm[k] * m12) + fog[k] * mist * .12;
                    } else if (kind == 3) {
                        const float v = (F32(.80) + F32(.35) * n[i]) * (F32(.66) + F32(.34) * Smooth32(X, -40, 190)) * (1.0f - F32(.25) * Smooth32(Y, 250, 330) * (1.0f - Smooth32(Y, 340, 420)));
                        for (int k = 0; k < 3; k++) o[k] = double(c[k] * v * warm[k]);
                    } else if (kind == 4) {
                        const float s = F32(.70) + F32(.40) * Smooth32(X, 270, 400), f = (F32(.20) + F32(.25) * Smooth32(Y, 480, 600)) * fm;
                        for (int k = 0; k < 3; k++) o[k] = double(c[k] * s * warm[k] * (1.0f - f)) + fog[k] * double(f);
                    } else {
                        const float v = F32(.70) + F32(.30) * Smooth32(Y, 230, 420), f = (F32(.12) + F32(.22) * Smooth32(Y, 330, 440)) * fm;
                        for (int k = 0; k < 3; k++) o[k] = double(c[k] * v * (1.0f - f)) + fog[k] * double(f);
                    }
                    for (int k = 0; k < 3; k++) p[k] = uint8_t(float(C01d(o[k])) * 255.0f);
                    p[3] = uint8_t((float(p[3]) / 255.0f) * 255.0f);
                }
            }
        } else if (op == 4) {   // near_edge: fades into the old cliff on its left
            const int x0 = q.Get<int32_t>();
            const std::vector<float> n = Noise(H, W, 40, 31);
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    const size_t i = size_t(y) * W + x;
                    const double X = double(x) / 2 + x0;
                    img.p[i * 4 + 3] = uint8_t(Rf(double(float(img.p[i * 4 + 3])) * Smooth(150, 205, X + double((n[i] - 0.5f) * 50.0f))));
                }
        } else return false;
    }
    if (!q.ok) return false;
    // Plate.finish: colours spread under the clear parts
    {
        const size_t N = size_t(W) * H;
        std::vector<float> qq(N * 3), wt(N), a(N);
        Img acc[3] = {Img(W, H, 1), Img(W, H, 1), Img(W, H, 1)}, al(W, H, 1);
        for (size_t i = 0; i < N; i++) {
            a[i] = float(img.p[i * 4 + 3]) / 255.0f;
            wt[i] = a[i];
            for (int k = 0; k < 3; k++) { qq[i * 3 + k] = float(img.p[i * 4 + k]); acc[k].p[i] = uint8_t((std::min)((std::max)(qq[i * 3 + k] * a[i], 0.0f), 255.0f)); }
            al.p[i] = uint8_t((std::min)((std::max)(a[i] * 255.0f, 0.0f), 255.0f));
        }
        for (const float rad : {2.0f, 6.0f, 18.0f, 54.0f}) {
            Img pm[3] = {acc[0], acc[1], acc[2]}, wb = al;
            for (Img& b : pm) GaussianBlur(b, rad);
            GaussianBlur(wb, rad);
            for (size_t i = 0; i < N; i++) {
                const float w = float(wb.p[i]) / 255.0f;
                if (wt[i] < F32(.02) && w > F32(.05)) {
                    for (int k = 0; k < 3; k++) qq[i * 3 + k] = float(pm[k].p[i]) / (std::max)(w, F32(1e-4));
                    wt[i] = 1.0f;
                }
            }
        }
        for (size_t i = 0; i < N; i++) for (int k = 0; k < 3; k++) img.p[i * 4 + k] = uint8_t((std::min)((std::max)(qq[i * 3 + k], 0.0f), 255.0f));
    }
    int bx0, by0, bx1, by1;
    if (!Bbox(Channels(img, 3, 1), bx0, by0, bx1, by1)) return false;
    out = CropZ(img, bx0 - 6, by0 - 6, bx1 + 6, by1 + 6);
    const double k = (std::min)({1.0, double(maxw) / out.w, double(maxw) / out.h});
    if (k < 1) out = ResizeRgba(out, int(out.w * k), int(out.h * k), kLanczos);
    return true;
}

// ---- 11 carnival plate (cg_build: the stage's buildings drawn from its model, our tent and bulbs, hills, haze)
struct FImg { int w = 0, h = 0; std::vector<float> p; FImg() {} FImg(int w_, int h_) : w(w_), h(h_), p(size_t(w_) * h_ * 4, 0.0f) {} };   // RGBA
struct Obj { std::vector<std::array<double, 3>> V, C; std::vector<std::array<double, 2>> T; std::vector<std::array<int, 6>> F; };   // F: v0 t0 v1 t1 v2 t2
inline bool ParseObj(const std::string& s, Obj& o) {   // sg_view.load_obj
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find('\n', i);
        if (e == std::string::npos) e = s.size();
        const std::string l = s.substr(i, e - i);
        i = e + 1;
        const char* c = l.c_str();
        char* end = nullptr;
        if (l.compare(0, 2, "v ") == 0) {
            std::array<double, 3> v{}, col{1, 1, 1};
            c += 2;
            for (double& q : v) { q = std::strtod(c, &end); if (end == c) return false; c = end; }
            double t[3]; int k = 0;
            for (; k < 3; k++) { t[k] = std::strtod(c, &end); if (end == c) break; c = end; }
            if (k == 3) col = {t[0], t[1], t[2]};
            o.V.push_back(v); o.C.push_back(col);
        } else if (l.compare(0, 3, "vt ") == 0) {
            c += 3;
            const double u = std::strtod(c, &end); if (end == c) return false; c = end;
            const double v = std::strtod(c, &end); if (end == c) return false;
            o.T.push_back({u, 1 - v});
        } else if (l.compare(0, 2, "f ") == 0) {
            c += 2;
            std::vector<std::array<int, 2>> q;
            for (;;) {
                const long a = std::strtol(c, &end, 10);
                if (end == c) break;
                c = end;
                long b = a;
                if (*c == '/') { c++; b = std::strtol(c, &end, 10); if (end == c) return false; c = end; }
                while (*c && *c != ' ' && *c != '\t' && *c != '\r') c++;
                q.push_back({int(a - 1), int(b - 1)});
            }
            for (size_t t = 1; t + 1 < q.size(); t++) o.F.push_back({q[0][0], q[0][1], q[t][0], q[t][1], q[t + 1][0], q[t + 1][1]});
        }
    }
    for (auto& f : o.F)
        for (int j = 0; j < 3; j++)
            if (f[size_t(j) * 2] < 0 || size_t(f[size_t(j) * 2]) >= o.V.size() || f[size_t(j) * 2 + 1] < 0 || size_t(f[size_t(j) * 2 + 1]) >= o.T.size()) return false;
    return true;
}
inline std::vector<int> Comps(const Obj& o) {   // sg_view.comps: loose parts joined by position -> a part number per triangle
    const size_t n = o.V.size();
    std::vector<std::array<double, 3>> r(n);
    for (size_t i = 0; i < n; i++) for (int k = 0; k < 3; k++) r[i][size_t(k)] = std::nearbyint(o.V[i][size_t(k)] * 10) / 10;   // (np.round(V, 1))
    std::vector<size_t> ord(n);
    for (size_t i = 0; i < n; i++) ord[i] = i;
    auto less = [&](size_t a, size_t b) { for (int k = 0; k < 3; k++) { if (r[a][size_t(k)] < r[b][size_t(k)]) return true; if (r[b][size_t(k)] < r[a][size_t(k)]) return false; } return false; };
    std::stable_sort(ord.begin(), ord.end(), less);
    std::vector<int> ix(n);
    int u = -1;
    for (size_t j = 0; j < n; j++) { if (j == 0 || less(ord[j - 1], ord[j])) u++; ix[ord[j]] = u; }
    std::vector<int> par(size_t(u + 1));
    for (int j = 0; j <= u; j++) par[size_t(j)] = j;
    auto f = [&](int a) { while (par[size_t(a)] != a) { par[size_t(a)] = par[size_t(par[size_t(a)])]; a = par[size_t(a)]; } return a; };
    for (auto& t : o.F) {
        const int a = f(ix[size_t(t[0])]), b = f(ix[size_t(t[2])]), c = f(ix[size_t(t[4])]);
        par[size_t(b)] = a;
        par[size_t(f(c))] = a;
    }
    std::vector<int> root(o.F.size());
    for (size_t i = 0; i < o.F.size(); i++) root[i] = f(ix[size_t(o.F[i][0])]);
    std::vector<int> s = root;
    std::sort(s.begin(), s.end());
    s.erase(std::unique(s.begin(), s.end()), s.end());
    for (int& v : root) v = int(std::lower_bound(s.begin(), s.end(), v) - s.begin());
    return root;
}
// cg_view.raster with the points already on the screen (P: x, y, w per point); opacity 1, not additive.
// (b @ T as numpy's matmul does it here: one pixel plain sums, more pixels fused multiply-adds)
inline void Raster(std::vector<float>& img, std::vector<float>& zb, std::vector<float>& alpha, int Wd, int H, const std::vector<std::array<double, 3>>& P,
                   const Obj& o, const std::vector<size_t>& tris, const Img& tx) {
    const int th = tx.h, tw = tx.w;
    struct Px { int x, y; double b[3], w; };
    std::vector<Px> px;
    for (size_t ti : tris) {
        const auto& t = o.F[ti];
        const std::array<double, 3>* p[3] = {&P[size_t(t[0])], &P[size_t(t[2])], &P[size_t(t[4])]};
        if ((*p[0])[2] < 5 || (*p[1])[2] < 5 || (*p[2])[2] < 5) continue;
        const double mnx = (std::min)({(*p[0])[0], (*p[1])[0], (*p[2])[0]}), mxx = (std::max)({(*p[0])[0], (*p[1])[0], (*p[2])[0]});
        const double mny = (std::min)({(*p[0])[1], (*p[1])[1], (*p[2])[1]}), mxy = (std::max)({(*p[0])[1], (*p[1])[1], (*p[2])[1]});
        const int x0 = (std::max)(0, int(std::floor(mnx))), x1 = (std::min)(Wd, int(std::ceil(mxx)) + 1);
        const int y0 = (std::max)(0, int(std::floor(mny))), y1 = (std::min)(H, int(std::ceil(mxy)) + 1);
        if (x0 >= x1 || y0 >= y1) continue;
        const double ax = (*p[0])[0], ay = (*p[0])[1], bx = (*p[1])[0], by = (*p[1])[1], dx = (*p[2])[0], dy = (*p[2])[1];
        const double ar = (bx - ax) * (dy - ay) - (dx - ax) * (by - ay);
        if (std::fabs(ar) < 1e-6) continue;
        px.clear();
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                const double X = x + .5, Y = y + .5;
                const double b1 = ((X - ax) * (dy - ay) - (dx - ax) * (Y - ay)) / ar;
                const double b2 = ((bx - ax) * (Y - ay) - (X - ax) * (by - ay)) / ar;
                const double b0 = 1 - b1 - b2;
                if (!(b0 >= 0 && b1 >= 0 && b2 >= 0)) continue;
                Px q{x, y, {b0 / (*p[0])[2], b1 / (*p[1])[2], b2 / (*p[2])[2]}, 0};
                q.w = 1 / (q.b[0] + q.b[1] + q.b[2]);
                if (!(q.w < double(zb[size_t(y) * Wd + x]))) continue;
                for (double& v : q.b) v = v * q.w;
                px.push_back(q);
            }
        const bool one = px.size() == 1;
        auto dot = [&](const double* b, double e0, double e1, double e2) { return one ? b[0] * e0 + b[1] * e1 + b[2] * e2 : std::fma(b[2], e2, std::fma(b[1], e1, b[0] * e0)); };
        const auto &T0 = o.T[size_t(t[1])], &T1 = o.T[size_t(t[3])], &T2 = o.T[size_t(t[5])];
        const auto &C0 = o.C[size_t(t[0])], &C1 = o.C[size_t(t[2])], &C2 = o.C[size_t(t[4])];
        for (const Px& q : px) {
            const double u = dot(q.b, T0[0], T1[0], T2[0]), v = dot(q.b, T0[1], T1[1], T2[1]);
            double col[3];
            for (size_t k = 0; k < 3; k++) col[k] = dot(q.b, C0[k], C1[k], C2[k]);
            double fx = u * tw - .5, fy = v * th - .5;
            const double fxf = std::floor(fx), fyf = std::floor(fy);
            const int ix = int(fxf), iy = int(fyf);
            fx = fx - fxf; fy = fy - fyf;
            auto g = [&](int j, int i, int c) {
                const int yy = ((iy + j) % th + th) % th, xx = ((ix + i) % tw + tw) % tw;
                return double(float(tx.at(xx, yy)[c]) / 255.0f);
            };
            double s[4];
            for (int c = 0; c < 4; c++) s[c] = (g(0, 0, c) * (1 - fx) + g(0, 1, c) * fx) * (1 - fy) + (g(1, 0, c) * (1 - fx) + g(1, 1, c) * fx) * fy;
            const double a = s[3] * 1.0;
            if (!(a > .03)) continue;
            const size_t i = size_t(q.y) * Wd + q.x;
            for (int c = 0; c < 3; c++) img[i * 3 + size_t(c)] = float(double(img[i * 3 + size_t(c)]) * (1 - a) + (s[c] * col[c]) * a);
            zb[i] = float(q.w);
            alpha[i] = float(1 - double(1.0f - alpha[i]) * (1 - a));
        }
    }
}
inline FImg ToFImg(const Img& a) { FImg o(a.w, a.h); for (size_t i = 0; i < a.p.size(); i++) o.p[i] = float(a.p[i]) / 255.0f; return o; }
inline FImg CarnSprite(const Obj& o, const std::vector<int>& part, const Img& tx, const double* cam, int k, double hpx) {   // cg_build.sprite
    std::vector<size_t> tri;
    std::vector<char> used(o.V.size(), 0);
    for (size_t i = 0; i < o.F.size(); i++) if (part[i] == k) { tri.push_back(i); for (int j = 0; j < 3; j++) used[size_t(o.F[i][size_t(j) * 2])] = 1; }
    std::vector<std::array<double, 3>> P3(o.V.size());
    for (size_t i = 0; i < o.V.size(); i++) {   // sg_view.proj(CAM, V, 1600, 900)
        const double w = 812 - o.V[i][2];
        P3[i] = {((o.V[i][0] - cam[4]) * cam[0] / w + 1) / 2 * 1600, (1 - ((o.V[i][1] - cam[3]) * cam[1] - w * cam[2]) / w) / 2 * 900, w};
    }
    double a0 = INFINITY, a1 = INFINITY, b0 = -INFINITY, b1 = -INFINITY;
    for (size_t i = 0; i < used.size(); i++)
        if (used[i]) { a0 = (std::min)(a0, P3[i][0]); a1 = (std::min)(a1, P3[i][1]); b0 = (std::max)(b0, P3[i][0]); b1 = (std::max)(b1, P3[i][1]); }
    if (tri.empty()) return FImg();
    const double s = hpx / (b1 - a1) * 1.5;
    const int Wd = int(std::ceil((b0 - a0) * s)) + 4, H = int(std::ceil((b1 - a1) * s)) + 4;
    if (Wd < 1 || H < 1 || Wd > 8192 || H > 8192) return FImg();
    for (auto& p : P3) p = {(p[0] - a0) * s + 2, (p[1] - a1) * s + 2, p[2]};
    std::vector<float> img(size_t(Wd) * H * 3, 0.0f), al(size_t(Wd) * H, 0.0f), zb(size_t(Wd) * H, INFINITY);
    Raster(img, zb, al, Wd, H, P3, o, tri, tx);
    Img im(Wd, H, 4);
    for (size_t i = 0; i < al.size(); i++) {
        const bool on = al[i] > .5f;
        for (int c = 0; c < 3; c++) im.p[i * 4 + c] = on ? uint8_t(C01(img[i * 3 + size_t(c)]) * 255.0f) : 0;
        im.p[i * 4 + 3] = on ? 255 : 0;
    }
    return ToFImg(ResizeRgba(im, int(Wd / 1.5), int(H / 1.5), kLanczos));
}
inline FImg CarnTent(const Obj& o, const Img& tx, double scale) {   // cg_build.fence_fair draw()
    const int Wd = 960, H = 840;
    std::vector<std::array<double, 3>> P(o.V.size());
    for (size_t i = 0; i < o.V.size(); i++) P[i] = {Wd / 2.0 + o.V[i][0] * 4, H - 20 - o.V[i][1] * 4 + o.V[i][2] * .34, 900 - o.V[i][2]};
    std::vector<size_t> tri(o.F.size());
    for (size_t i = 0; i < tri.size(); i++) tri[i] = i;
    std::vector<float> img(size_t(Wd) * H * 3, 0.0f), al(size_t(Wd) * H, 0.0f), zb(size_t(Wd) * H, INFINITY);
    Raster(img, zb, al, Wd, H, P, o, tri, tx);
    int x0 = Wd, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; y++) for (int x = 0; x < Wd; x++) if (al[size_t(y) * Wd + x] > .5f) { x0 = (std::min)(x0, x); x1 = (std::max)(x1, x); y0 = (std::min)(y0, y); y1 = (std::max)(y1, y); }
    if (x1 < 0) return FImg();
    Img im(x1 - x0 + 1, y1 - y0 + 1, 4);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            const size_t i = size_t(y) * Wd + x;
            const float m = al[i] > .5f ? 1.0f : 0.0f;
            uint8_t* d = im.at(x - x0, y - y0);
            for (int c = 0; c < 3; c++) d[c] = uint8_t(C01(img[i * 3 + size_t(c)] * m) * 255.0f);
            d[3] = uint8_t(m * 255.0f);
        }
    const double k = scale * 2 / im.h;
    return ToFImg(ResizeRgba(im, int(im.w * k), int(scale * 2), kLanczos));
}
struct CarnPlate {   // cg_build.Plate: premultiplied float32 over wide-view pixels
    int x0, y0, W, H;
    std::vector<float> q;   // RGBA, premultiplied
    CarnPlate(int x0_, int y0_, int x1, int y1) : x0(x0_), y0(y0_), W((x1 - x0_) * 2), H((y1 - y0_) * 2), q(size_t(W) * H * 4, 0.0f) {}
    float X(int x) const { return (float(x) + F32(.5)) / 2.0f + float(x0); }
    float Y(int y) const { return (float(y) + F32(.5)) / 2.0f + float(y0); }
    void Over(size_t i, const float* rgb, float a) {
        float* d = &q[i * 4];
        for (int c = 0; c < 3; c++) d[c] = rgb[c] * a + d[c] * (1.0f - a);
        d[3] = a + d[3] * (1.0f - a);
    }
    void Stamp(const FImg& sp0, double cx, double base, bool flip, double haze, const float* hcol, double bright, double foot) {
        const int h = sp0.h, w = sp0.w;
        if (!w || !h) return;
        const int x = int((cx - x0) * 2 - w / 2.0), y = int((base - y0) * 2 - h);
        const int sx0 = (std::max)(0, -x), sy0 = (std::max)(0, -y), sx1 = (std::min)(w, W - x), sy1 = (std::min)(h, H - y);
        if (sx1 <= sx0 || sy1 <= sy0) return;
        const float hz = float(haze), ft = float(foot), br = float(bright);
        for (int yy = sy0; yy < sy1; yy++) {
            const float f = C01(hz + ft * Smooth32(Linspace(yy, h, 0, 1), .35, 1));
            for (int xx = sx0; xx < sx1; xx++) {
                const float* p = &sp0.p[(size_t(yy) * w + (flip ? w - 1 - xx : xx)) * 4];
                float* d = &q[(size_t(y + yy) * W + (x + xx)) * 4];
                for (int c = 0; c < 3; c++) d[c] = (p[c] * br * (1.0f - f) + hcol[c] * f * p[3]) + d[c] * (1.0f - p[3]);
                d[3] = p[3] + d[3] * (1.0f - p[3]);
            }
        }
    }
    Img Write(int maxw) const {
        const size_t N = size_t(W) * H;
        std::vector<float> rgb(N * 3), wt(N);
        Img acc[3] = {Img(W, H, 1), Img(W, H, 1), Img(W, H, 1)}, al(W, H, 1);
        for (size_t i = 0; i < N; i++) {
            const float a = q[i * 4 + 3];
            for (int c = 0; c < 3; c++) {
                rgb[i * 3 + c] = a > F32(.004) ? q[i * 4 + c] / (std::max)(a, F32(.004)) : 0.0f;
                acc[c].p[i] = uint8_t((std::min)((std::max)(rgb[i * 3 + c] * a * 255.0f, 0.0f), 255.0f));
            }
            wt[i] = a;
            al.p[i] = uint8_t((std::min)((std::max)(a * 255.0f, 0.0f), 255.0f));
        }
        for (const float rad : {2.0f, 8.0f, 32.0f}) {
            Img pm[3] = {acc[0], acc[1], acc[2]}, wb = al;
            for (Img& b : pm) GaussianBlur(b, rad);
            GaussianBlur(wb, rad);
            for (size_t i = 0; i < N; i++) {
                const float w = float(wb.p[i]) / 255.0f;
                if (wt[i] < F32(.02) && w > F32(.02)) {
                    for (int c = 0; c < 3; c++) rgb[i * 3 + c] = (float(pm[c].p[i]) / 255.0f) / (std::max)(w, F32(.01));
                    wt[i] = 1.0f;
                }
            }
        }
        Img im(W, H, 4);
        for (size_t i = 0; i < N; i++) {
            for (int c = 0; c < 3; c++) im.p[i * 4 + c] = uint8_t(C01(rgb[i * 3 + c]) * 255.0f + F32(.5));
            im.p[i * 4 + 3] = uint8_t(C01(q[i * 4 + 3]) * 255.0f + F32(.5));
        }
        const double k = (std::min)({1.0, double(maxw) / im.w, double(maxw) / im.h});
        return k < 1 ? ResizeRgba(im, int(im.w * k), int(im.h * k), kLanczos) : im;
    }
};
inline bool Carn(const Recipe& r, Par& q, const Ctx& x, Img& out) {
    std::vector<Img> txs(q.Get<uint8_t>());
    for (Img& t : txs) if (!Texture(r, q.Blob(), t)) return false;
    Par mn = q.Blob();
    const std::string mname(reinterpret_cast<const char*>(mn.p), mn.ok ? mn.left : 0);
    double cam[5];
    for (double& v : cam) v = q.Get<double>();
    const int x0 = q.Get<int32_t>(), y0 = q.Get<int32_t>(), x1 = q.Get<int32_t>(), y1 = q.Get<int32_t>();
    const int maxw = q.Get<uint16_t>();
    if (!q.ok || x1 <= x0 || y1 <= y0 || (x1 - x0) > 4096 || (y1 - y0) > 4096) return false;
    Obj model;
    std::vector<int> part;
    if (!mname.empty()) {
        auto it = x.texts.find(mname);
        if (it == x.texts.end() || !ParseObj(it->second, model) || model.F.empty()) return false;
        part = Comps(model);
    }
    CarnPlate p(x0, y0, x1, y1);
    auto f3 = [&](float* v) { for (int c = 0; c < 3; c++) v[c] = q.Get<float>(); };
    auto stamp = [&](const FImg& sp) {
        const double cx = q.Get<double>(), base = q.Get<double>();
        const bool flip = q.Get<uint8_t>() != 0;
        const double haze = q.Get<double>();
        float hcol[3]; f3(hcol);
        const double bright = q.Get<double>(), foot = q.Get<double>();
        if (q.ok) p.Stamp(sp, cx, base, flip, haze, hcol, bright, foot);
    };
    const int nops = q.Get<uint16_t>();
    for (int oi = 0; oi < nops && q.ok; oi++) {
        const int op = q.Get<uint8_t>();
        if (op == 1) {   // hills
            const double hy0 = q.Get<double>(), amp = q.Get<double>();
            const int seed = q.Get<uint16_t>();
            float col[3], hz[3];
            f3(col);
            const double a = q.Get<double>();
            f3(hz);
            const std::vector<float> n = Noise(8, p.W, 420, uint32_t(seed), 4);
            for (int y = 0; y < p.H; y++)
                for (int xx = 0; xx < p.W; xx++) {
                    const float top = float(hy0) - (n[size_t(4) * p.W + xx] - F32(.5)) * 2.0f * float(amp);
                    const float d = p.Y(y) - top;
                    const float m = Smooth32(d, -1.2, 1.2) * float(a), t = Smooth32(d, 0, 70);
                    float c[3];
                    for (int k = 0; k < 3; k++) c[k] = col[k] * (1.0f - t) + hz[k] * t;
                    p.Over(size_t(y) * p.W + xx, c, m);
                }
        } else if (op == 2) {   // one of the stage's buildings
            const int ti = q.Get<uint8_t>(), k = q.Get<uint16_t>();
            const double hpx = q.Get<double>();
            if (!q.ok || ti >= int(txs.size()) || part.empty()) return false;
            const FImg sp = CarnSprite(model, part, txs[size_t(ti)], cam, k, hpx);
            if (sp.p.empty()) return false;
            stamp(sp);
        } else if (op == 3) {   // our tent with the stage's sheet
            Obj m;
            const uint32_t nv = q.Get<uint32_t>();
            if (!q.ok || nv > 100000) return false;
            m.V.resize(nv); m.C.resize(nv); m.T.resize(nv);
            for (auto& v : m.V) for (double& c : v) c = q.Get<double>();
            for (auto& v : m.C) for (double& c : v) c = q.Get<double>();
            for (auto& v : m.T) for (double& c : v) c = q.Get<double>();
            const uint32_t nf = q.Get<uint32_t>();
            if (!q.ok || nf > 200000) return false;
            m.F.resize(nf);
            for (auto& f : m.F) {
                for (int j = 0; j < 3; j++) { const int32_t v = q.Get<int32_t>(); if (v < 0 || uint32_t(v) >= nv) return false; f[size_t(j) * 2] = f[size_t(j) * 2 + 1] = v; }
            }
            const int ti = q.Get<uint8_t>();
            const double scale = q.Get<double>();
            if (!q.ok || ti >= int(txs.size())) return false;
            const FImg sp = CarnTent(m, txs[size_t(ti)], scale);
            if (sp.p.empty()) return false;
            stamp(sp);
        } else if (op == 4) {   // a string of bulbs (our wire and bulbs)
            Img wire(p.W, p.H, 1), mk(p.W, p.H, 1);
            if (!Inflate1(q.Blob(), wire.p.size(), wire.p) || !Inflate1(q.Blob(), mk.p.size(), mk.p)) return false;
            const double glow = q.Get<double>();
            float col[3]; f3(col);
            if (!q.ok) return false;
            const float wc[3] = {F32(.16), F32(.06), F32(.16)};
            for (size_t i = 0; i < wire.p.size(); i++) p.Over(i, wc, float(wire.p[i]) / 255.0f);
            Img h8 = mk, c8 = mk;
            GaussianBlur(h8, float(glow));
            GaussianBlur(c8, 0.5f);
            float bc[3];
            for (int k = 0; k < 3; k++) bc[k] = col[k] * F32(.5) + F32(.5);
            for (size_t i = 0; i < mk.p.size(); i++) {
                const float h = float(h8.p[i]) / 255.0f, hh = h * F32(1.1);
                for (int k = 0; k < 3; k++) p.q[i * 4 + k] = p.q[i * 4 + k] + col[k] * hh;
                p.q[i * 4 + 3] = (std::max)(p.q[i * 4 + 3], C01(hh));
            }
            for (size_t i = 0; i < mk.p.size(); i++) p.Over(i, bc, float(c8.p[i]) / 255.0f);
        } else if (op == 5) {   // haze along the ground
            float hz[3], low[3];
            f3(hz); f3(low);
            const std::vector<float> n = Noise(p.H, p.W, 240, 8);
            float c[3];
            for (int k = 0; k < 3; k++) c[k] = hz[k] * F32(.8) + low[k] * F32(.2);
            for (int y = 0; y < p.H; y++)
                for (int xx = 0; xx < p.W; xx++) {
                    const size_t i = size_t(y) * p.W + xx;
                    const float a = Smooth32(p.Y(y), 500, 600) * F32(.55) * (F32(.7) + F32(.6) * n[i]);
                    const float m = p.q[i * 4 + 3] > F32(.5) ? (std::min)((std::max)(a, 0.0f), F32(.8)) : 0.0f;
                    p.Over(i, c, m);
                }
        } else return false;
    }
    if (!q.ok) return false;
    out = p.Write(maxw);
    return true;
}

// ---- 12 softened ground (desert_ground_lod.py): block averages as light, detail pulled towards the mean colour
inline bool Soft(const Recipe& r, Par& q, Img& out) {
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    const int w = q.Get<uint16_t>(), h = q.Get<uint16_t>();
    const double keep = q.Get<double>();
    if (!q.ok || !w || !h || t.w % w || t.h % h) return false;
    double lut[256], mean[3] = {0, 0, 0};
    for (int i = 0; i < 256; i++) lut[i] = dm::Pow(double(i) / 255.0, 2.2);
    for (size_t i = 0; i < size_t(t.w) * t.h; i++) for (int k = 0; k < 3; k++) mean[k] += lut[t.p[i * 4 + k]];
    for (double& m : mean) m = m / double(t.w * t.h);
    const int bh = t.h / h, bw = t.w / w;
    out = Img(w, h, 4, 255);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            for (int k = 0; k < 3; k++) {
                double s = 0;
                for (int dy = 0; dy < bh; dy++) for (int dx = 0; dx < bw; dx++) s = s + lut[t.at(x * bw + dx, y * bh + dy)[k]];
                s = s / double(bh * bw);
                double v = mean[k] + (s - mean[k]) * keep;
                v = v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v;
                out.at(x, y)[k] = U8(dm::Pow(v, 1 / 2.2) * 255.0 + 0.5);
            }
    return true;
}

// ---- 14 the same picture kx times across and ky times down (desert_fast.py)
inline bool SoftRepeat(const Recipe& r, Par& q, Img& out) {
    Img a;
    if (!Soft(r, q, a)) return false;
    const int kx = q.Get<uint16_t>(), ky = q.Get<uint16_t>();
    if (!q.ok || !kx || !ky || a.w * kx > 4096 || a.h * ky > 4096) return false;
    out = Img(a.w * kx, a.h * ky, 4, 255);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++)
            for (int k = 0; k < 4; k++) out.at(x, y)[k] = a.at(x % a.w, y % a.h)[k];
    return true;
}

// ---- 13 normal map (the editor's csGenMap): brightness = height, softened twice, its slopes
inline bool NormalMap(const Recipe& r, Par& q, Img& out) {
    Img t;
    if (!Texture(r, q.Blob(), t)) return false;
    const double strength = q.Get<double>();
    if (!q.ok) return false;
    const int W = t.w, H = t.h, rad = (std::max)(1, ((std::max)(W, H) + 256) / 512);
    std::vector<float> h(size_t(W) * H), tmp(h.size());
    for (size_t i = 0; i < h.size(); i++) h[i] = float((0.3 * t.p[i * 4] + 0.59 * t.p[i * 4 + 1] + 0.11 * t.p[i * 4 + 2]) / 255 * (t.p[i * 4 + 3] / 255.0));
    auto at = [&](const std::vector<float>& v, int x, int y) { return double(v[size_t((std::max)(0, (std::min)(H - 1, y))) * W + (std::max)(0, (std::min)(W - 1, x))]); };
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { double s = 0; for (int k = -rad; k <= rad; k++) s = s + at(h, x + k, y); tmp[size_t(y) * W + x] = float(s / (2 * rad + 1)); }
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) { double s = 0; for (int k = -rad; k <= rad; k++) s = s + at(tmp, x, y + k); h[size_t(y) * W + x] = float(s / (2 * rad + 1)); }
    }
    double lo = 1.0, hi = 0.0;
    for (float v : h) { lo = (std::min)(lo, double(v)); hi = (std::max)(hi, double(v)); }
    const double span = (std::max)(1e-4, hi - lo);
    for (float& v : h) v = float((double(v) - lo) / span);
    out = Img(W, H, 4, 255);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const double nx = -(at(h, x + 1, y) - at(h, x - 1, y)) * 4 * strength, ny = (at(h, x, y + 1) - at(h, x, y - 1)) * 4 * strength, l = std::sqrt(nx * nx + ny * ny + 1.0);
            const double v[3] = {nx / l, ny / l, 1.0 / l};
            for (int k = 0; k < 3; k++) out.at(x, y)[k] = uint8_t(std::floor((v[k] * 0.5 + 0.5) * 255 + 0.5));
        }
    return true;
}

inline bool DerivedPicture(Recipe& r, Ctx& x, IWICImagingFactory* wic, const std::wstring& path) {
    const size_t n = r.cur.Get<uint32_t>();
    const uint8_t* p = r.cur.Take(n);
    if (!p) return false;
    Par rec{p, n};
    const int fam = rec.Get<uint8_t>();
    Par q = rec.Blob();
    Img o;
    bool ok = false;
    if (fam == 1) ok = Town(r, q, o);
    else if (fam == 2) ok = Castle(r, q, o);
    else if (fam == 3) ok = Strip(r, q, o);
    else if (fam == 4) ok = Gate(r, q, o);
    else if (fam == 5) ok = Bulbs(r, q, o);
    else if (fam == 6) ok = Shade(r, q, o);
    else if (fam == 7) ok = Water(r, q, o);
    else if (fam == 8) ok = Drum(r, q, o);
    else if (fam == 9) ok = Hill(r, q, o);
    else if (fam == 10) ok = Cave(r, q, x, o);
    else if (fam == 11) ok = Carn(r, q, x, o);
    else if (fam == 12) ok = Soft(r, q, o);
    else if (fam == 13) ok = NormalMap(r, q, o);
    else if (fam == 14) ok = SoftRepeat(r, q, o);
    if (!ok || !q.ok || q.left || o.c != 4) return false;
    Par cor = rec.Blob();
    if (!rec.ok || rec.left) return false;
    if (cor.left) {
        std::vector<uint8_t> c;
        if (!Inflate1(cor, o.p.size(), c)) return false;
        for (size_t i = 0; i < c.size(); i++) o.p[i] = uint8_t(o.p[i] + c[i]);
    }
    Bytes bgra(o.p.size());
    for (size_t i = 0; i < o.p.size(); i += 4) { bgra[i] = o.p[i + 2]; bgra[i + 1] = o.p[i + 1]; bgra[i + 2] = o.p[i]; bgra[i + 3] = o.p[i + 3]; }
    return WritePng(wic, path, unsigned(o.w), unsigned(o.h), bgra);
}

// One kind-5/6/7 record (Build()'s hook). name: the file's name as stored (UTF-8).
inline bool File(Recipe& r, Ctx& x, IWICImagingFactory* wic, int kind, const std::string& name, const std::wstring& path) {
    if (kind == 5) return Model(r, x, name, path);
    if (kind == 6) return DerivedPicture(r, x, wic, path);
    if (kind == 7) return Model3(r, x, name, path);
    return false;
}

}  // namespace mvr1derive
}  // namespace rebuild
