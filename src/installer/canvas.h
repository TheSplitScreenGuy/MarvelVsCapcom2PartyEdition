// Software drawing for the Linux installer's window (2026-12-17): a 0x00RRGGBB picture with anti-aliased rounded
// boxes, polygons, thick lines and text from font_atlas.h. Also saves a PNG (--screenshot) through png.h.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include "font_atlas.h"
#include "png.h"

namespace canvas {
using Color = uint32_t;   // 0x00RRGGBB
constexpr Color RGB(int r, int g, int b) { return Color(r) << 16 | Color(g) << 8 | Color(b); }
inline Color Mix(Color a, Color b, double t) {
    auto ch = [&](int s) { const int x = int(a >> s & 255), y = int(b >> s & 255); return Color(int(x + (y - x) * t + 0.5)) << s; };
    return ch(16) | ch(8) | ch(0);
}
struct Rect { int l = 0, t = 0, r = 0, b = 0; bool In(int x, int y) const { return x >= l && x < r && y >= t && y < b; } int W() const { return r - l; } int H() const { return b - t; } };

// UTF-8 -> code points (bad bytes become '?')
inline std::vector<uint32_t> Cps(const std::string& s) {
    std::vector<uint32_t> o;
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = uint8_t(s[i]);
        const int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0 || i + size_t(k) >= s.size() + (k ? 0 : 1)) { o.push_back('?'); i++; continue; }
        uint32_t v = k == 0 ? c : k == 1 ? c & 0x1F : k == 2 ? c & 0x0F : c & 0x07;
        for (int j = 1; j <= k; j++) v = v << 6 | (uint8_t(s[i + size_t(j)]) & 0x3F);
        o.push_back(v);
        i += size_t(k) + 1;
    }
    return o;
}
inline const atlas::Glyph* Find(const atlas::Font& f, uint32_t cp) {
    for (int i = 0; i < f.n; i++) if (f.g[i].cp == cp) return &f.g[i];
    if (cp >= 'a' && cp <= 'z') return Find(f, cp - 32);   // (the title font has capitals only)
    return cp == '?' ? nullptr : Find(f, '?');
}
inline int Width(const atlas::Font& f, const std::string& s) {
    int64_t a = 0;
    for (uint32_t cp : Cps(s)) if (const atlas::Glyph* g = Find(f, cp)) a += g->adv64;
    return int((a + 63) / 64);
}
inline int LineH(const atlas::Font& f) { return f.ascent + f.descent; }
// Cut to fit `w` pixels with an ellipsis.
inline std::string Fit(const atlas::Font& f, const std::string& s, int w) {
    if (Width(f, s) <= w) return s;
    std::vector<uint32_t> c = Cps(s);
    std::string out;
    while (!c.empty()) {
        c.pop_back();
        out.clear();
        for (uint32_t v : c) {
            if (v < 0x80) out += char(v);
            else if (v < 0x800) { out += char(0xC0 | v >> 6); out += char(0x80 | (v & 0x3F)); }
            else { out += char(0xE0 | v >> 12); out += char(0x80 | (v >> 6 & 0x3F)); out += char(0x80 | (v & 0x3F)); }
        }
        if (Width(f, out + "\xE2\x80\xA6") <= w) return out + "\xE2\x80\xA6";
    }
    return "";
}
// Word wrap (also at '\n') to `w` pixels.
inline std::vector<std::string> Wrap(const atlas::Font& f, const std::string& s, int w) {
    std::vector<std::string> lines;
    size_t a = 0;
    while (a <= s.size()) {
        size_t e = s.find('\n', a);
        const std::string para = s.substr(a, e == std::string::npos ? std::string::npos : e - a);
        std::string line;
        size_t p = 0;
        while (p < para.size()) {
            size_t q = para.find(' ', p);
            const std::string word = para.substr(p, q == std::string::npos ? std::string::npos : q - p);
            const std::string tryLine = line.empty() ? word : line + " " + word;
            if (!line.empty() && Width(f, tryLine) > w) { lines.push_back(line); line = word; }
            else line = tryLine;
            if (q == std::string::npos) break;
            p = q + 1;
        }
        lines.push_back(line);
        if (e == std::string::npos) break;
        a = e + 1;
    }
    return lines;
}

class Canvas {
public:
    int w = 0, h = 0;
    std::vector<Color> px;
    Rect clip;
    void Resize(int W, int H) { w = W; h = H; px.assign(size_t(W) * size_t(H), 0); clip = {0, 0, W, H}; }
    void Blend(int x, int y, Color c, double a) {
        if (a <= 0 || x < clip.l || y < clip.t || x >= clip.r || y >= clip.b) return;
        Color& d = px[size_t(y) * size_t(w) + size_t(x)];
        d = a >= 1 ? c : Mix(d, c, a);
    }
    void Fill(Rect r, Color c) {
        r.l = std::max(r.l, clip.l); r.t = std::max(r.t, clip.t); r.r = std::min(r.r, clip.r); r.b = std::min(r.b, clip.b);
        for (int y = r.t; y < r.b; y++) std::fill(px.begin() + y * w + r.l, px.begin() + y * w + std::max(r.l, r.r), c);
    }
    void Shade(Rect r, Color c, double a) { for (int y = r.t; y < r.b; y++) for (int x = r.l; x < r.r; x++) Blend(x, y, c, a); }
    // A rounded rectangle; rad = the corner's radius.
    void Round(Rect r, double rad, Color c, double alpha = 1) {
        for (int y = r.t; y < r.b; y++)
            for (int x = r.l; x < r.r; x++) {
                const double fx = x + 0.5, fy = y + 0.5;
                const double dx = std::max({r.l + rad - fx, fx - (r.r - rad), 0.0}), dy = std::max({r.t + rad - fy, fy - (r.b - rad), 0.0});
                double cov = 1;
                if (dx > 0 && dy > 0) cov = std::clamp(rad - std::sqrt(dx * dx + dy * dy) + 0.5, 0.0, 1.0);
                Blend(x, y, c, cov * alpha);
            }
    }
    // As the Windows RoundBox: `diam` is the corner's diameter, the edge `pen` pixels wide.
    void Box(Rect r, Color fill, Color edge, int diam, int pen = 1) {
        Round(r, diam / 2.0, edge);
        Rect in{r.l + pen, r.t + pen, r.r - pen, r.b - pen};
        if (in.r > in.l && in.b > in.t) Round(in, std::max(diam / 2.0 - pen, 0.0), fill);
    }
    void Poly(const std::vector<std::pair<double, double>>& p, Color c) {   // convex, 4 x 4 samples a pixel
        double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        for (auto& q : p) { x0 = std::min(x0, q.first); y0 = std::min(y0, q.second); x1 = std::max(x1, q.first); y1 = std::max(y1, q.second); }
        auto inside = [&](double x, double y) {
            int sgn = 0;
            for (size_t i = 0; i < p.size(); i++) {
                const auto& a = p[i]; const auto& b = p[(i + 1) % p.size()];
                const double cr = (b.first - a.first) * (y - a.second) - (b.second - a.second) * (x - a.first);
                const int s = cr > 0 ? 1 : cr < 0 ? -1 : 0;
                if (s && sgn && s != sgn) return false;
                if (s) sgn = s;
            }
            return true;
        };
        for (int y = int(std::floor(y0)); y < int(std::ceil(y1)); y++)
            for (int x = int(std::floor(x0)); x < int(std::ceil(x1)); x++) {
                int n = 0;
                for (int sy = 0; sy < 4; sy++) for (int sx = 0; sx < 4; sx++) n += inside(x + (sx + 0.5) / 4, y + (sy + 0.5) / 4);
                Blend(x, y, c, n / 16.0);
            }
    }
    void Line(double ax, double ay, double bx, double by, double width, Color c) {
        const double r = width / 2;
        const int x0 = int(std::floor(std::min(ax, bx) - r - 1)), x1 = int(std::ceil(std::max(ax, bx) + r + 1));
        const int y0 = int(std::floor(std::min(ay, by) - r - 1)), y1 = int(std::ceil(std::max(ay, by) + r + 1));
        const double vx = bx - ax, vy = by - ay, l2 = vx * vx + vy * vy;
        for (int y = y0; y < y1; y++)
            for (int x = x0; x < x1; x++) {
                const double px_ = x + 0.5, py = y + 0.5;
                double t = l2 > 0 ? ((px_ - ax) * vx + (py - ay) * vy) / l2 : 0;
                t = std::clamp(t, 0.0, 1.0);
                const double dx = px_ - (ax + t * vx), dy = py - (ay + t * vy);
                Blend(x, y, c, std::clamp(r - std::sqrt(dx * dx + dy * dy) + 0.5, 0.0, 1.0));
            }
    }
    // Text with its top at y. Returns the width.
    int Text(const atlas::Font& f, const std::string& s, int x, int y, Color c) {
        int64_t pen = int64_t(x) * 64;
        for (uint32_t cp : Cps(s)) {
            const atlas::Glyph* g = Find(f, cp);
            if (!g) continue;
            const int gx = int(pen / 64) + g->x, gy = y + g->y;
            const uint8_t* b = f.bits + g->off;
            for (int j = 0; j < g->h; j++)
                for (int i = 0; i < g->w; i++)
                    if (const uint8_t a = b[j * g->w + i]) Blend(gx + i, gy + j, c, a / 255.0);
            pen += g->adv64;
        }
        return int(pen / 64) - x;
    }
    enum { kLeft = 0, kCenter = 1, kRight = 2, kVCenter = 4, kEllipsis = 8 };
    void TextIn(const atlas::Font& f, std::string s, Rect r, Color c, int how) {
        if (how & kEllipsis) s = Fit(f, s, r.W());
        const int tw = Width(f, s);
        const int x = (how & 3) == kCenter ? r.l + (r.W() - tw) / 2 : (how & 3) == kRight ? r.r - tw : r.l;
        const int y = (how & kVCenter) ? r.t + (r.H() - LineH(f)) / 2 : r.t;
        const Rect old = clip;
        clip = {std::max(clip.l, r.l), std::max(clip.t, r.t), std::min(clip.r, r.r), std::min(clip.b, r.b)};
        Text(f, s, x, y, c);
        clip = old;
    }
    bool SavePng(const std::string& path) const {
        std::vector<uint8_t> bgra(px.size() * 4);
        for (size_t i = 0; i < px.size(); i++) { bgra[i * 4] = uint8_t(px[i]); bgra[i * 4 + 1] = uint8_t(px[i] >> 8); bgra[i * 4 + 2] = uint8_t(px[i] >> 16); bgra[i * 4 + 3] = 255; }
        return png::Write(path, unsigned(w), unsigned(h), bgra.data(), 4);
    }
};
}  // namespace canvas
