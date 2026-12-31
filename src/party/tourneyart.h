// The drawing pieces of the tournaments' look "Comic Splash" (tourney.cpp = knockout, robinart.cpp = round robin).
#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include "menuovl.h"

namespace tourney {
namespace art {
int Percent(int hp);        // health left of the whole team
uint32_t Col(int p);        // a player's colour (p < 0 = grey)
bool Human(int p);
int Heroes();
// which picture slots are filled, and where the head is in each (u from the left, v from the top, 0..1).
bool Has(int slot);
float HeadU(int slot);
float HeadV(int slot);
constexpr uint32_t kGold = 0xFFFFD040, kWhite = 0xFFFFFFFF, kSoft = 0xFFB8C0D8, kDim = 0xFF707890;

constexpr float kPi = 3.14159265f, kW = 1920.f, kH = 1080.f, kTip = 26.f;
constexpr uint32_t kBlack = 0xFF000000, kInk = 0xFF14102E, kNight = 0xFF0A0820, kSteel = 0xFF9FB4E8, kSteelInk = 0xFF10143A,
                   kEdge = 0xFF1A0840, kDepth = 0xFF3A46D8, kKoRed = 0xFFFF4050, kKoEdge = 0xFF300008, kKoDepth = 0xFF8A0018;
struct Box { float x, y, w, h; };

inline float Ease(float t, float a, float b) { float u = (t - a) / (b - a); u = u < 0 ? 0 : u > 1 ? 1 : u; return u * u * (3 - 2 * u); }
inline uint32_t Fade(uint32_t c, float a) { return (uint32_t(float(c >> 24) * (a < 0 ? 0 : a > 1 ? 1 : a)) << 24) | (c & 0xFFFFFF); }
inline float Rnd(unsigned n) { n = (n ^ 61u) ^ (n >> 16); n *= 9u; n ^= n >> 4; n *= 0x27d4eb2du; n ^= n >> 15; return float(n & 0xFFFF) / 65536.f; }
inline uint32_t Mix(uint32_t a, uint32_t b, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    uint32_t o = 0;
    for (int s = 0; s < 32; s += 8) { const float x = float((a >> s) & 255), y = float((b >> s) & 255); o |= uint32_t(x + (y - x) * t + 0.5f) << s; }
    return o;
}
inline uint32_t Dark(uint32_t c, float keep) { return Mix(c, c & 0xFF000000, 1 - keep); }
inline uint32_t Light(uint32_t c, float f) { return Mix(c, c | 0x00FFFFFF, f); }
// HSV (h 0..1) -> opaque ARGB.
inline uint32_t Hsv(float h, float s, float v) {
    h = (h - std::floor(h)) * 6.f;
    const int i = int(h);
    const float f = h - i, p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
    float r, g, b;
    switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    auto c = [](float x) { return uint32_t(x < 0 ? 0 : x > 1 ? 255 : x * 255.f + 0.5f); };
    return 0xFF000000u | (c(r) << 16) | (c(g) << 8) | c(b);
}
// The menu font, set a little smaller and higher: the sizes below were laid out with capitals of 0.55 x size, starting 0.1 x size down.
inline float Txt(float x, float y, const char* s, float size, uint32_t c, int align = 0, bool shadow = true) {
    return menuovl::FontText(x, y - size * 0.06f, s, size * 0.92f, c, align, shadow);
}
inline float TxtW(const char* s, float size) { return menuovl::FontWidth(s, size * 0.92f); }
inline float StyW(const char* s, float px) { return menuovl::TextWidth(s, px) + 6.f * px * 0.32f; }

inline void Q(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t c) {
    const float q[8] = {x0, y0, x1, y1, x2, y2, x3, y3};
    menuovl::Quad(q, c);
}
// Corners: top left, top right, bottom right, bottom left; a top -> bottom gradient.
inline void QV(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3, uint32_t top, uint32_t bot) {
    menuovl::TriC(x0, y0, top, x1, y1, top, x2, y2, bot);
    menuovl::TriC(x0, y0, top, x2, y2, bot, x3, y3, bot);
}
inline void Dot(float cx, float cy, float r, uint32_t c) { menuovl::Sprite(menuovl::kSprCircle, cx - r, cy - r, cx + r, cy + r, c); }
inline void Star(float cx, float cy, float r, uint32_t c) {
    float x[10], y[10];
    for (int k = 0; k < 10; k++) {
        const float a = (-90.f + k * 36.f) * kPi / 180.f, rr = k % 2 ? r * 0.42f : r;
        x[k] = cx + rr * std::cos(a); y[k] = cy + rr * std::sin(a);
    }
    for (int k = 0; k < 10; k += 2) Q(x[k], y[k], x[(k + 1) % 10], y[(k + 1) % 10], cx, cy, x[(k + 9) % 10], y[(k + 9) % 10], c);
}
// n rays round a point; part = how much of each step a ray fills.
inline void Burst(float cx, float cy, float r, int n, uint32_t c, float rot, float part = 0.5f) {
    for (int k = 0; k < n; k++) {
        const float a0 = rot + (k - part / 2) * 2 * kPi / n, a1 = rot + (k + part / 2) * 2 * kPi / n;
        menuovl::Tri(cx, cy, cx + r * std::cos(a0), cy + r * std::sin(a0), cx + r * std::cos(a1), cy + r * std::sin(a1), c);
    }
}
// The overlay draws past its 1920x1080 canvas into the bars of a 16:10 screen (Steam Deck): what the full screens let stick out is covered.
inline void Mask() {
    menuovl::Rect(-4000, -4000, 6000, 0, kBlack); menuovl::Rect(-4000, kH, 6000, 5000, kBlack);
    menuovl::Rect(-4000, 0, 0, kH, kBlack); menuovl::Rect(kW, 0, 6000, kH, kBlack);
}
inline void Halftone(uint32_t bottomLeft, uint32_t topRight) {
    for (int r = 0; r < 9; r++)
        for (int c = 0; c < 16 - r; c++) {
            const float rad = 13.f - r * 1.3f - c * 0.5f;
            if (rad <= 1.5f) continue;
            Dot(22.f + c * 34 + (r % 2) * 17, kH - 20 - r * 30, rad, bottomLeft);
            Dot(kW - 22 - c * 34 - (r % 2) * 17, 20.f + r * 30, rad, topRight);
        }
}
inline void Bands(float t, uint32_t c) {   // wide diagonal bands, drifting slowly
    for (int k = -3; k < 9; k++) {
        const float x = k * 300.f + std::fmod(t * 20.f, 300.f);
        Q(x, 0, x + 130, 0, x - 250, kH, x - 380, kH, c);
    }
}
// The hall: blue, drifting bands, rays turning round (cx, cy), dots in two corners. (No crowd: it didn't match MvC2, TheSplitScreenGuy 2026-12-29.)
inline void Backdrop(float t, uint32_t rays, float cx, float cy) {
    menuovl::RectV(0, 0, kW, kH, 0xFF1C1478, 0xFF10409E);
    Bands(t, 0x0EFFFFFF);
    Burst(cx, cy, 1700, 22, rays ? rays : 0x12FFFFFF, t * 0.08f);
    Halftone(0x3040D8FF, 0x30FF60D0);
}
// A slanted heading.
inline void Ribbon(float cx, float y, const char* s, uint32_t bg = kGold, uint32_t fg = kInk, float size = 36) {
    const float w = TxtW(s, size) + 64, h = size + 12, k = 12, l = cx - w / 2, r = cx + w / 2;
    Q(l + k + 5, y + 6, r + k + 5, y + 6, r - k + 5, y + h + 6, l - k + 5, y + h + 6, 0xA0000000);
    Q(l + k - 4, y - 4, r + k + 4, y - 4, r - k + 4, y + h + 4, l - k - 4, y + h + 4, kBlack);
    QV(l + k, y, r + k, y, r - k, y + h, l - k, y + h, Light(bg, 0.25f), bg);
    Txt(cx, y + 5, s, size, fg, 1, false);
}
// A box with an arrow end on the right, grown by g on every side and moved by (dx, dy).
inline void Arrow(const Box& b, float g, uint32_t top, uint32_t bot, float dx = 0, float dy = 0) {
    const float x0 = b.x - g + dx, y0 = b.y - g + dy, y1 = b.y + b.h + g + dy, xr = b.x + b.w - kTip + g * 0.4f + dx, xt = b.x + b.w + g * 1.4f + dx;
    menuovl::RectV(x0, y0, xr, y1, top, bot);
    menuovl::TriC(xr, y0, top, xt, (y0 + y1) / 2, Mix(top, bot, 0.5f), xr, y1, bot);
}
// A player's chip: their number on their colour. p < 0 = "?", out = lost.
inline void Chip(float x, float y, float w, float h, int p, bool out = false) {
    menuovl::Rect(x - 4, y - 4, x + w + 4, y + h + 4, kBlack);
    char t[8] = "?";
    if (p >= 0) _snprintf_s(t, _TRUNCATE, "%dP", p + 1);
    const float s = h * 0.86f, ty = y + (h - s) / 2 - 1;
    if (p < 0) {
        menuovl::Rect(x, y, x + w, y + h, 0xFF2A3488); menuovl::Rect(x + 3, y + 3, x + w - 3, y + h - 3, 0xFF141A5C);
        Txt(x + w / 2, ty, t, s, 0x80A8B8FF, 1, false);
    } else if (out) {
        menuovl::Rect(x, y, x + w, y + h, 0xFF2B3158);
        Txt(x + w / 2, ty, t, s, Mix(Col(p), 0xFF30365C, 0.5f), 1, false);
    } else {
        menuovl::RectV(x, y, x + w, y + h, Light(Col(p), 0.2f), Dark(Col(p), 0.72f));
        Txt(x + w / 2, ty, t, s, kWhite, 1);
    }
}
// The portrait is 256x256 with its rows bottom-up: the face = the upper middle of it, as much as fits the box's shape.
inline void Face(int p, float x0, float y0, float x1, float y1, uint32_t tint, bool mirror = false) {
    if (p < 0 || x1 <= x0) return;
    const float v1 = 0.97f - 0.80f * (y1 - y0) / (x1 - x0);
    menuovl::Image(p, x0, y0, x1, y1, tint, mirror ? 0.90f : 0.10f, 0.97f, mirror ? 0.10f : 0.90f, v1);
}
inline void Whole(int p, float x, float y, float side, uint32_t tint, bool mirror = false) {
    if (p >= 0) menuovl::Image(p, x, y, x + side, y + side, tint, mirror ? 1.f : 0.f, 1.f, mirror ? 0.f : 1.f, 0.f);
}
// ---- Teams of 2 or 3 heroes (TheSplitScreenGuy 2026-12-30: "show all the heroes that they have") ----
// Picture slot of player p's hero h (0 = the point hero). The point heroes keep the slots 0..5, so with one hero each
// nothing here draws and every screen looks as before.
inline int Slot(int p, int h) { return p + 6 * h; }
// The heroes of player p that have a picture, the point hero first.
inline int Team(int p, int slot[3]) {
    if (p < 0) return 0;
    int n = 0;
    slot[n++] = p;
    for (int h = 1; h < 3 && h < Heroes(); h++) if (Has(Slot(p, h))) slot[n++] = Slot(p, h);
    return n;
}
inline int TeamSize(int p) { int s[3]; return Team(p, s); }
// A slanted cut of a portrait between xa and xb: the edges lean la / lb px to the right at the top (and as far to the left at
// the bottom). The head lies at (hx, hy); size = canvas px of the whole portrait.
inline void Cut(int slot, float xa, float la, float xb, float lb, float y0, float y1, float hx, float hy, float size, uint32_t tint, bool mirror) {
    const float xy[8] = {xa + la, y0, xb + lb, y0, xb - lb, y1, xa - la, y1};
    float uv[8];
    for (int k = 0; k < 4; k++) {
        const float du = (xy[2 * k] - hx) / size;
        uv[2 * k] = HeadU(slot) + (mirror ? -du : du);
        uv[2 * k + 1] = 1.f - (HeadV(slot) + (xy[2 * k + 1] - hy) / size);
    }
    menuovl::ImageQ(slot, xy, uv, tint);
}
// A team in a face box (two or three heroes): everybody is drawn whole, overlapping; the point hero in front, largest and in
// full colour with the hard shadow, the partners behind it, smaller and darker (TheSplitScreenGuy 2026-12-30: no black slashes
// between them, "the other two more in the background"). out = knocked out: everybody darkened. mirror = the point hero on
// the right, looking left. Every picture is cut at the box's edge.
inline void TeamFace(int p, float x0, float y0, float x1, float y1, bool out, bool mirror = false) {
    int s[3];
    const int n = Team(p, s);
    if (n < 2) return;
    const float w = x1 - x0, h = y1 - y0, size = w * 1.16f;
    // head = how far the head is from the point hero's outer edge
    auto draw = [&](int slot, float head, float hy, float sz, uint32_t tint, float ox, float oy) {
        const float hx = (mirror ? x1 - head : x0 + head) + (mirror ? -ox : ox);
        Cut(slot, x0, 0, x1, 0, y0, y1, hx, y0 + hy + oy, sz, tint, mirror);
    };
    if (n == 3) draw(s[2], w * 0.87f, h * 0.25f, size * 0.74f, out ? 0xFF3A4068 : 0xFF9898A8, 0, 0);
    draw(s[1], w * (n == 3 ? 0.63f : 0.76f), h * 0.27f, size * 0.84f, out ? 0xFF444A76 : 0xFFC0C0CC, 0, 0);
    if (!out) draw(s[0], w * (n == 3 ? 0.28f : 0.33f), h * 0.33f, size, 0x90000000, w * 0.05f, h * 0.05f);   // the hard comic shadow
    draw(s[0], w * (n == 3 ? 0.28f : 0.33f), h * 0.33f, size, out ? 0xFF4E5684 : kWhite, 0, 0);
}
// The partners behind a whole portrait at (x, y, side): each lay[k] = {to the back, down, size}, in parts of `side`
// ("to the back" = left of the point hero, right when mirrored). Drawn before the point hero, with the same hard shadow.
struct Lay { float back, down, size; };
inline void Partners(int p, float x, float y, float side, bool mirror, const Lay* lay2, const Lay* lay3, uint32_t tint = 0xFFD2D2D2) {
    int s[3];
    const int n = Team(p, s);
    for (int k = n - 1; k >= 1; k--) {
        const Lay& l = (n == 2 ? lay2 : lay3)[k - 1];
        const float sz = side * l.size, px = mirror ? x + side + side * l.back - sz : x - side * l.back, py = y + side * l.down;
        const uint32_t c = k == 2 ? Mix(tint, 0xFF000000, 0.12f) : tint;
        menuovl::Image(s[k], px + (mirror ? -8.f : 8.f), py + 7, px + (mirror ? -8.f : 8.f) + sz, py + 7 + sz, 0x80000000, mirror ? 1.f : 0.f, 1.f, mirror ? 0.f : 1.f, 0.f);
        menuovl::Image(s[k], px, py, px + sz, py + sz, c, mirror ? 1.f : 0.f, 1.f, mirror ? 0.f : 1.f, 0.f);
    }
}
// "K.O." with its middle at (cx, cy).
inline void Ko(float cx, float cy, float px) {
    menuovl::StyledText(cx - StyW("K.O.", px) / 2, cy - 3.5f * px, "K.O.", px, kWhite, kKoRed, kKoEdge, kKoDepth, 0);
}
// A bracket card (350 x 116). out 0..1 = how far the losing player is knocked out: darkened, then the stamp lands.
// pct >= 0: the health they won with (noteA = how visible). hi = gold outline (who is up next, who waits).
inline void Card(const Box& b, int p, float out, int pct, float noteA, float hi = 0) {
    const float x = b.x, y = b.y, w = b.w, h = b.h;
    const uint32_t col = Col(p);
    char t[16];
    _snprintf_s(t, _TRUNCATE, "%dP", p + 1);
    Arrow(b, 5, 0xB0000000, 0xB0000000, 8, 9);
    if (hi > 0) Arrow(b, 13, Fade(kGold, hi), Fade(kGold, hi));
    Arrow(b, 5, kBlack, kBlack);
    if (out >= 0.5f) {
        const float u = (out - 0.5f) * 2;
        Arrow(b, 0, 0xFF2B3158, 0xFF161A36);
        menuovl::RectV(x, y, x + 160, y + h, 0xFF22274A, 0xFF10132A);
        if (TeamSize(p) > 1) TeamFace(p, x, y, x + 160, y + h, true);
        else Face(p, x + 2, y + 6, x + 161, y + h, 0xFF4E5684);
        menuovl::Rect(x + 160, y, x + 165, y + h, kBlack);
        Txt(x + 178, y + 2, t, 50, Mix(col, 0xFF30365C, 0.45f), 0, false);
        Ko(x + 176 + StyW("K.O.", 6.5f) / 2 + (u < 1 ? 4.f * std::sin(u * 40.f) * (1 - u) : 0.f), y + 58 + 3.5f * 6.5f, 6.5f * (1.f + 0.6f * (1 - u)));
        return;
    }
    Arrow(b, 0, Light(col, 0.18f), Dark(col, 0.60f));
    menuovl::RectV(x, y, x + 160, y + h, Dark(col, 0.55f), Dark(col, 0.25f));
    Q(x + 96, y, x + 132, y, x + 62, y + h, x + 26, y + h, 0x20FFFFFF);
    if (TeamSize(p) > 1) TeamFace(p, x, y, x + 160, y + h, false);
    else {
    Face(p, x + 10, y + 6, x + 160, y + h, 0x80000000);   // the same picture in black: a hard comic shadow
    Face(p, x + 2, y + 6, x + 161, y + h, kWhite);
    }
    menuovl::Rect(x + 160, y, x + 165, y + h, kBlack);
    menuovl::Rect(x, y, x + w - kTip, y + 5, 0x50FFFFFF);
    const float tw = Txt(x + 178, y - 4, t, 84, kWhite, 0);
    if (!Human(p)) {
        menuovl::Rect(x + 186 + tw, y + 16, x + 248 + tw, y + 50, kBlack);
        Txt(x + 217 + tw, y + 17, "CPU", 28, kWhite, 1, false);
    }
    if (pct >= 0 && noteA > 0) {   // health left: a bar and the number
        menuovl::Rect(x + 176, y + 76, x + 262, y + 102, Fade(kBlack, noteA));
        menuovl::RectV(x + 180, y + 80, x + 180 + 78.f * pct / 100, y + 98, Fade(0xFFFFF080, noteA), Fade(0xFFFF9A20, noteA));
        _snprintf_s(t, _TRUNCATE, "%d%%", pct);
        Txt(x + 270, y + 70, t, 38, Fade(kWhite, noteA), 0);
    }
    if (out > 0) Arrow(b, 0, Fade(0xFF161A36, out * 1.7f), Fade(0xFF161A36, out * 1.7f));
}
inline void Empty(const Box& b) {
    Arrow(b, 3, 0x70A8B8FF, 0x70A8B8FF);
    Arrow(b, 0, 0xFF141A5C, 0xFF0C1040);
    Txt(b.x + b.w / 2 - 10, b.y + 20, "?", 80, 0x60A8B8FF, 1, false);
}
// A way along n corners, right-angled; u 0..1 = how much of it is drawn. In the player's colour on a black edge.
inline void Way(const float* x, const float* y, int n, float u, uint32_t c) {
    float len = 0;
    for (int k = 0; k + 1 < n; k++) len += std::fabs(x[k + 1] - x[k]) + std::fabs(y[k + 1] - y[k]);
    for (int pass = 0; pass < 2; pass++) {
        const float w = pass ? 4.f : 8.f;
        float left = len * u;
        for (int k = 0; k + 1 < n && left > 0; k++) {
            const float l = std::fabs(x[k + 1] - x[k]) + std::fabs(y[k + 1] - y[k]), f = l < 1 ? 1 : (std::min)(1.f, left / l);
            const float ex = x[k] + (x[k + 1] - x[k]) * f, ey = y[k] + (y[k + 1] - y[k]) * f;
            menuovl::Rect((std::min)(x[k], ex) - w, (std::min)(y[k], ey) - w, (std::max)(x[k], ex) + w, (std::max)(y[k], ey) + w, pass ? c : kBlack);
            left -= l;
        }
    }
}
// The way from a won fight's card to the next slot: right, up or down, right; u 0..1 = how much of it is drawn.
// under > 0: on its way it goes along this height, below the boxes in between.
inline void Path(const Box& a, const Box& b, float midX, float u, uint32_t c, float under = 0) {
    const float ay = a.y + a.h / 2, by = b.y + b.h / 2, x2 = b.x - 30;
    const float x[6] = {a.x + a.w, midX, midX, under > 0 ? x2 : b.x, x2, b.x}, y[6] = {ay, ay, under > 0 ? under : by, under > 0 ? under : by, by, by};
    Way(x, y, under > 0 ? 6 : 4, u, c);
}
inline void Trophy(float cx, float y, float s) {
    constexpr uint32_t g1 = 0xFFFFE868, g2 = 0xFFE89818, dk = 0xFFA86410;
    auto X = [&](float v) { return cx + v * s; };
    auto Y = [&](float v) { return y + v * s; };
    for (int k = -1; k <= 1; k += 2) menuovl::Frame(X(k * 88.f - 34), Y(16), X(k * 88.f + 34), Y(92), 13 * s, dk);   // handles
    QV(X(-78), Y(6), X(78), Y(6), X(64), Y(72), X(-64), Y(72), g1, g2);
    QV(X(-64), Y(72), X(64), Y(72), X(30), Y(124), X(-30), Y(124), g2, dk);
    Q(X(-30), Y(124), X(30), Y(124), X(12), Y(142), X(-12), Y(142), dk);
    Q(X(-60), Y(12), X(-40), Y(12), X(-28), Y(116), X(-38), Y(116), 0x70FFFFFF);
    menuovl::RectV(X(-88), Y(-10), X(88), Y(8), 0xFFFFF2A0, g1);
    Star(cx, Y(58), 27 * s, 0xFFFFF8D0);
    menuovl::Rect(X(-10), Y(142), X(10), Y(174), dk); menuovl::Rect(X(-24), Y(152), X(24), Y(162), g2);
    menuovl::RectV(X(-52), Y(174), X(52), Y(192), g1, g2); menuovl::RectV(X(-74), Y(192), X(74), Y(224), dk, 0xFF7A4408);
    menuovl::RectV(X(-40), Y(199), X(40), Y(216), g1, g2);
}
// A dark box with a gold edge (what comes next, who waits).
inline void Note(float x0, float y0, float x1, float y1, float a = 1) {
    menuovl::Rect(x0 + 8, y0 + 9, x1 + 8, y1 + 9, Fade(0xA0000000, a));
    menuovl::Rect(x0 - 5, y0 - 5, x1 + 5, y1 + 5, Fade(kGold, a));
    menuovl::RectV(x0, y0, x1, y1, Fade(0xFF0E0C2C, a), Fade(0xFF16123E, a));
}
// A panel next to the fights: a heading bar on a blue field.
inline void Panel(float x0, float y0, float x1, float y1, const char* title, uint32_t bg = kGold) {
    menuovl::Rect(x0 - 5, y0 - 5, x1 + 5, y1 + 5, kBlack);
    menuovl::RectV(x0, y0, x1, y1, 0xFF1C1F78, 0xFF0E1244);
    for (float x = x0 + 150; x + 120 < x1; x += 150) Q(x + 60, y0, x + 120, y0, x - 60, y1, x - 120, y1, 0x0CFFFFFF);
    menuovl::RectV(x0, y0, x1, y0 + 64, Light(bg, 0.25f), bg);
    menuovl::Rect(x0, y0 + 64, x1, y0 + 69, kBlack);
    Txt((x0 + x1) / 2, y0 + 6, title, 50, bg == kGold ? kInk : kSteelInk, 1, false);
}
// Health left, growing toward `dir`.
inline void Bar(float x0, float y0, float x1, float y1, int hp, bool right) {
    menuovl::Rect(x0 - 4, y0 - 4, x1 + 4, y1 + 4, kBlack);
    menuovl::Rect(x0, y0, x1, y1, 0xFF22264A);
    const float w = (x1 - x0) * Percent(hp) / 100.f;
    if (w <= 0) return;
    if (right) menuovl::RectV(x1 - w, y0, x1, y1, 0xFFFFF080, 0xFFFF9A20);
    else menuovl::RectV(x0, y0, x0 + w, y1, 0xFFFFF080, 0xFFFF9A20);
}
// Where the partners stand behind the champion in a box (they must stay inside it: the overlay cannot clip).
constexpr Lay kBoxLay2[1] = {{0.03f, 0.02f, 0.62f}}, kBoxLay3[2] = {{0.03f, 0.02f, 0.60f}, {-0.46f, 0.0f, 0.60f}};
// The same on the big "VS" screens: the partners stand behind the point hero's back; `CoverIn` = how far the point hero
// moves toward the middle to make room.
constexpr Lay kCoverLay2[1] = {{0.30f, 0.20f, 0.80f}}, kCoverLay3[2] = {{0.40f, 0.24f, 0.76f}, {0.12f, 0.0f, 0.66f}};
inline float CoverIn(int p) { const int n = TeamSize(p); return n == 2 ? 50.f : n == 3 ? 90.f : 0.f; }
// Round robin's three fight panels at once: the point hero moves toward the middle, the partners stand at the panel's edge.
constexpr Lay kPanelLay2[1] = {{0.26f, 0.06f, 0.70f}}, kPanelLay3[2] = {{0.27f, 0.28f, 0.72f}, {-0.50f, 0.40f, 0.60f}};
inline float PanelIn(int p, float side) { return TeamSize(p) > 1 ? side * 0.27f : 0.f; }
// The champion's box: their colour, rays, the whole portrait, their number. d = seconds since they arrived.
inline void ChampWon(const Box& c, int p, float d) {
    const uint32_t col = Col(p);
    char t[8];
    _snprintf_s(t, _TRUNCATE, "%dP", p + 1);
    menuovl::Rect(c.x + 3, c.y + 4, c.x + c.w + 17, c.y + c.h + 18, 0xB0000000);
    menuovl::Rect(c.x - 14, c.y - 14, c.x + c.w + 14, c.y + c.h + 14, kBlack);
    menuovl::Rect(c.x - 9, c.y - 9, c.x + c.w + 9, c.y + c.h + 9, kGold);
    menuovl::Rect(c.x - 2, c.y - 2, c.x + c.w + 2, c.y + c.h + 2, kBlack);
    menuovl::RectV(c.x, c.y, c.x + c.w, c.y + c.h, Light(col, 0.30f), Dark(col, 0.50f));
    Burst(c.x + c.w / 2, c.y + 170, 186, 16, Fade(Light(col, 0.75f), 0.42f), d * 0.4f);
    const float up = (1 - Ease(d, 0.f, 0.35f)) * 60;   // the portrait comes up into place
    Partners(p, c.x + 12, c.y + 2 + up, 346, false, kBoxLay2, kBoxLay3);
    const float in = TeamSize(p) == 2 ? 26.f : 0.f;   // two heroes: the point hero moves over a little
    Whole(p, c.x + 22 + in, c.y + 2 + up, 346, 0x90000000);
    Whole(p, c.x + 12 + in, c.y + 2 + up, 346, kWhite);
    menuovl::Rect(c.x, c.y + c.h - 92, c.x + c.w, c.y + c.h, kNight);
    menuovl::Rect(c.x, c.y + c.h - 96, c.x + c.w, c.y + c.h - 90, kGold);
    menuovl::StyledText(c.x + c.w / 2 - 6, c.y + c.h - 78, t, 9, kWhite, col, kBlack, Dark(col, 0.45f), 1);
    if (d < 0.4f) menuovl::Rect(c.x, c.y, c.x + c.w, c.y + c.h, Fade(kWhite, 1 - d / 0.4f));   // a flash as they arrive
}
inline void Confetti(float d) {
    static const uint32_t col[6] = {0xFFFFD040, 0xFFFF5060, 0xFF50A0FF, 0xFF60E090, 0xFFFFFFFF, 0xFFC060FF};
    for (unsigned k = 0; k < 130; k++) {
        const float x = Rnd(k * 31u + 5u) * kW + 30.f * std::sin(d * 3 + k), y = -40.f - Rnd(k * 77u + 9u) * 900.f + d * (330.f + 200.f * Rnd(k + 400u));
        if (y > kH || y < -20) continue;
        const float w = 16 + 8 * Rnd(k + 7u), h = 6 + 9 * std::fabs(std::sin(d * 6 + k)), sk = 8 * std::sin(d * 4 + k * 2.f);
        Q(x + sk, y, x + w + sk, y, x + w - sk, y + h, x - sk, y + h, k % 7 < 6 ? (k % 13 < 6 ? Col(int(k % 13)) : col[k % 6]) : kWhite);
    }
}
// away 0 = in place, 1 = off the screen (arriving and leaving).
inline float Away(float in, float out) { const float i = 1 - in; return (std::min)(1.f, i * i * i + out * out * out); }
// A small tag above the life bars, in the free strip between the "nP" corner and MvC2's own line next to the timer (TheSplitScreenGuy
// 2026-12-29: "way at the top, like above the health bars"; under them it hid too much with three heroes' bars). p, q = players
// shown as chips after the text (q too: "p VS q"). Long texts are set smaller, so they always fit.
inline void TopTag(bool right, const char* s, int p = -1, int q = -1) {
    constexpr float y = 11, h = 42, room = 336, pad = 16, cw = 58, gap = 10;
    const float chips = p < 0 ? 0.f : q < 0 ? gap + cw : gap + 2 * cw + 44;
    float size = 32;
    size = (std::min)(size, size * (room - 2 * pad - chips) / (std::max)(1.f, TxtW(s, size)));
    const float tw = TxtW(s, size), w = tw + 2 * pad + chips, x = right ? 1776 - w : 144.f, sl = right ? -8.f : 8.f;
    Q(x + sl - 4, y - 4, x + w + sl + 4, y - 4, x + w + 4, y + h + 4, x - 4, y + h + 4, kBlack);
    QV(x + sl, y, x + w + sl, y, x + w, y + h, x, y + h, 0xFFFFE070, kGold);
    const float tx = x + pad + sl / 2;
    Txt(tx, y + h / 2 - size * 0.55f, s, size, kInk, 0, false);
    if (p < 0) return;
    const float cx = tx + tw + gap;
    Chip(cx, y + 6, cw, h - 12, p);
    if (q >= 0) { Txt(cx + cw + 22, y + 9, "VS", 24, kInk, 1, false); Chip(cx + cw + 44, y + 6, cw, h - 12, q); }
}
// The two arrows that chase each other in a ring (was tourney.cpp ArrowRing).
inline void Arrows(float cx, float cy, float r, float w, float rot, uint32_t c) {
    for (int pass = 0; pass < 2; pass++) {
        const float grow = pass ? 0.f : 7.f, lead = pass ? 0.f : 1.f;
        const uint32_t col = pass ? c : kBlack;
        for (int k = 0; k < 2; k++) {
            const float a0 = rot + k * kPi, span = 128.f * kPi / 180.f, ri = r - w / 2 - grow, ro = r + w / 2 + grow;
            for (int i = 0; i < 12; i++) {
                const float t0 = a0 + span * i / 12, t1 = a0 + span * (i + 1) / 12 + 0.01f;
                Q(cx + ri * std::cos(t0), cy + ri * std::sin(t0), cx + ro * std::cos(t0), cy + ro * std::sin(t0),
                  cx + ro * std::cos(t1), cy + ro * std::sin(t1), cx + ri * std::cos(t1), cy + ri * std::sin(t1), col);
            }
            const float e = a0 + span - 0.02f * lead, tip = a0 + span + 34.f * kPi / 180.f + 0.05f * lead, hw = w * 1.05f + grow * 1.4f;
            menuovl::Tri(cx + (r - hw) * std::cos(e), cy + (r - hw) * std::sin(e), cx + (r + hw) * std::cos(e), cy + (r + hw) * std::sin(e),
                         cx + r * std::cos(tip), cy + r * std::sin(tip), col);
        }
    }
}
// A diamond, R = from its middle to a corner: night blue in a gold frame.
inline void Diamond(float cx, float cy, float R, uint32_t fill) {
    auto D = [&](float r, float dx, float dy, uint32_t c) { Q(cx + dx, cy - r + dy, cx + r + dx, cy + dy, cx + dx, cy + r + dy, cx - r + dx, cy + dy, c); };
    D(R + 8, 9, 10, 0xA0000000); D(R + 8, 0, 0, kBlack); D(R, 0, 0, kGold); D(R * 0.86f, 0, 0, kBlack); D(R * 0.86f - 4, 0, 0, fill);
}
// The "VS" between two fighters: a diamond (picked by TheSplitScreenGuy 2026-12-30 over a spiky circle). r = 84 on the big
// screens, 48 on round robin's strips; scale > 1 while it lands (no letters then).
inline void VsBadge(float cx, float cy, float r, float scale, float px, bool letters) {
    Diamond(cx, cy, r * 1.42f * scale, kNight);
    if (letters) menuovl::StyledText(cx - px * 1.31f, cy - px * 1.08f * 3.4f, "VS", px * 1.08f, kWhite, kGold, kBlack, 0xFF6A3C00, 1);
}
}  // namespace art
}  // namespace tourney
