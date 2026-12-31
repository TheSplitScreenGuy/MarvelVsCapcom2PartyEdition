// The look of Simultaneous' result cards (TheSplitScreenGuy 2026-12-29: "update the waiting on next match art that's in
// simultaneous"): one family with the tournament's graphics (tourney.cpp, "Comic Splash") - the winner's colour with a ray
// burst and dots, portraits with a hard black shadow, a gold ribbon, slanted pixel lettering with a black edge - but no
// bracket or trophy: the cards show in every Simultaneous game. Header only; simul.cpp (BuildCard / CaptureCard) calls it.
// The picture is made on the CPU once per change; the lettering is recorded each frame through the game's own draw list
// (overlay.h), opaque colours only: the card is drawn without blending.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "overlay.h"
#include "selui.h"

namespace cardart {

constexpr uint32_t kGold = 0xFFFFD040, kInk = 0xFF14102E, kNight = 0xFF0A0820, kBlack = 0xFF000000, kWhite = 0xFFFFFFFF;
constexpr int kBand = 58;   // rows of the dark strip along the bottom of a 384 row card (the status line)

inline uint32_t Mix(uint32_t a, uint32_t b, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    uint32_t o = 0xFF000000;
    for (int s = 0; s < 24; s += 8) { const float x = float((a >> s) & 255), y = float((b >> s) & 255); o |= uint32_t(x + (y - x) * t + 0.5f) << s; }
    return o;
}
inline uint32_t Dark(uint32_t c, float keep) { return Mix(c, kBlack, 1 - keep); }
inline uint32_t Light(uint32_t c, float f) { return Mix(c, kWhite, f); }

// The card's picture, W x H, RGBA bytes, rows bottom-up: the backdrop in `color`, the portraits (256 x 256, rows bottom-up)
// right-aligned with the first one in front (as the game's winner screen). band = the dark strip for a status line.
inline void Build(uint32_t color, const std::vector<const std::vector<uint32_t>*>& art, int W, int H, std::vector<uint32_t>* out, bool band) {
    const uint32_t top = Light(color, 0.22f), bot = Dark(color, 0.42f);
    std::vector<float> buf(size_t(W) * H * 3);
    const float bx = W * 0.68f, by = H * 0.56f;   // the burst's middle: behind the portraits
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float t = float(y) / H;
            float c[3];
            for (int k = 0; k < 3; k++) { const float a = float((top >> (16 - 8 * k)) & 255), b = float((bot >> (16 - 8 * k)) & 255); c[k] = a + (b - a) * t; }
            float white = 0.f, shade = 1.f;
            // rays
            const float ang = std::atan2(float(y) - by, float(x) - bx) * 18.f / 6.2831853f + 100.f;
            if (ang - std::floor(ang) < 0.5f) white += 0.11f;
            // dots thinning out from the top right corner
            {
                const int gy = y / 17, odd = gy & 1;
                const float cx = (std::floor((float(x) - odd * 8.5f) / 17.f) + 0.5f) * 17.f + odd * 8.5f, cy = (gy + 0.5f) * 17.f;
                const float far_ = (float(W) - cx) * 0.9f + cy * 1.3f, r = 6.5f - far_ * 0.030f;
                const float dx = float(x) + 0.5f - cx, dy = float(y) + 0.5f - cy;
                if (r > 0.8f && dx * dx + dy * dy < r * r) white += 0.20f;
            }
            // darker toward the left, where the lettering stands
            if (x < W * 0.5f) shade *= 1.f - 0.30f * (1.f - float(x) / (W * 0.5f));
            for (int k = 0; k < 3; k++) { const float v = c[k] * shade; buf[(size_t(y) * W + x) * 3 + k] = v + (255.f - v) * white; }
        }
    // Portraits: back ones first, each step further left, smaller and shaded; under each one the same shape in black, moved
    // down-right (a hard comic shadow).
    const int n = int(art.size());
    for (int i = n - 1; i >= 0; i--) {
        const std::vector<uint32_t>& src = *art[i];
        if (src.size() != 256 * 256) continue;
        // The art is centred in its 256 box, so teammates step well to the left to stay visible.
        const float size = (i == 0 ? 360.f : 290.f) * (n >= 3 ? 0.9f : 1.f) * H / 384.f;
        const float shadeP = i == 0 ? 1.f : 0.68f;
        const float front = (n >= 3 ? 0.9f : 1.f) * 360.f * H / 384.f;
        const float px0 = W - 8.f - front + (front - size) * 0.5f - float(i) * (n >= 3 ? 150.f : 205.f) * H / 384.f;
        const float py0 = H - size + (i == 0 ? 0.f : 6.f);
        for (int pass = 0; pass < 2; pass++) {
            const float x0 = px0 + (pass ? 0.f : 9.f), y0 = py0 + (pass ? 0.f : 7.f);
            for (int y = int(y0 > 0 ? y0 : 0); y < H && y < int(y0 + size); y++)
                for (int x = int(x0 > 0 ? x0 : 0); x < W && x < int(x0 + size); x++) {
                    const float u = (x + 0.5f - x0) / size * 256.f - 0.5f, v = (y + 0.5f - y0) / size * 256.f - 0.5f;
                    const int iu = int(std::floor(u)), iv = int(std::floor(v));
                    const float fu = u - iu, fv = v - iv;
                    float px[4] = {0, 0, 0, 0};
                    for (int q = 0; q < 4; q++) {
                        int su = iu + (q & 1), sv = iv + (q >> 1);
                        su = su < 0 ? 0 : su > 255 ? 255 : su; sv = sv < 0 ? 0 : sv > 255 ? 255 : sv;
                        const uint32_t p = src[size_t(255 - sv) * 256 + su];   // source rows bottom-up
                        const float w = ((q & 1) ? fu : 1 - fu) * ((q >> 1) ? fv : 1 - fv);
                        const float a = float(p >> 24) / 255.f;
                        px[0] += float(p & 0xFF) * a * w; px[1] += float((p >> 8) & 0xFF) * a * w;
                        px[2] += float((p >> 16) & 0xFF) * a * w; px[3] += a * w;
                    }
                    if (px[3] <= 0.f) continue;
                    float* d = &buf[(size_t(y) * W + x) * 3];
                    if (pass) for (int c = 0; c < 3; c++) d[c] = d[c] * (1.f - px[3]) + px[c] * shadeP;
                    else for (int c = 0; c < 3; c++) d[c] *= 1.f - px[3] * 0.62f;
                }
        }
    }
    // The strip for the status line, a gold line on a black one above it; a black and gold frame round the card.
    const int bandTop = H - kBand * H / 384;
    auto put = [&](int x, int y, uint32_t c) { float* d = &buf[(size_t(y) * W + x) * 3]; d[0] = float((c >> 16) & 255); d[1] = float((c >> 8) & 255); d[2] = float(c & 255); };
    if (band)
        for (int y = bandTop - 7; y < H; y++)
            for (int x = 0; x < W; x++) put(x, y, y < bandTop - 4 ? kBlack : y < bandTop ? kGold : Mix(kNight, 0xFF16123E, float(y - bandTop) / (H - bandTop)));
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const int e = (std::min)((std::min)(x, W - 1 - x), (std::min)(y, H - 1 - y));
            if (e < 6) put(x, y, e < 3 ? kBlack : kGold);
        }
    out->assign(size_t(W) * H, 0);
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            const float* s = &buf[(size_t(y) * W + x) * 3];
            const uint32_t r = uint32_t(s[0] > 255.f ? 255.f : s[0]), g = uint32_t(s[1] > 255.f ? 255.f : s[1]), b = uint32_t(s[2] > 255.f ? 255.f : s[2]);
            (*out)[size_t(H - 1 - y) * W + x] = r | g << 8 | b << 16 | 0xFF000000u;   // texture rows bottom-up
        }
}

// ---- Lettering, recorded each frame. Places are NDC of the game frame (x -1 .. 1, y 1 = top), sizes in the pixel font's
// own unit: one px is 1/772 of the frame's width and 1/540 of its height (as selui::Text).
inline float NW(float px) { return px / 772.f; }
inline float NH(float px) { return px / 540.f; }
inline float Width(const char* s, float px) { const int n = int(strlen(s)); return n ? NW((n * 6 - 1) * px) : 0.f; }

// The pixel font slanted, a face from `top` to `bot`, a black edge and a short extrusion down-right (tourney's lettering,
// with fewer layers: three cards are recorded every frame).
inline void Styled(float x, float y, const char* s, float px, uint32_t top, uint32_t bot, uint32_t edge, uint32_t depth) {
    const float slant = 0.32f, e = px * 0.45f;
    auto pass = [&](float dx, float dy, bool face, uint32_t flat) {
        float ox = 0.f;
        for (int i = 0; s[i]; i++, ox += 6 * px) {
            const char* const* rows = selui::GlyphRows(s[i]);
            if (!rows) continue;
            for (int r = 0; r < 7; r++)
                for (int k = 0; k < 5;) {
                    if (rows[r][k] != 'X') { k++; continue; }
                    int end = k;
                    while (end < 5 && rows[r][end] == 'X') end++;
                    const float sh = (6 - r) * px * slant;
                    const float x0 = x + NW(ox + sh + k * px + dx), x1 = x + NW(ox + sh + end * px + dx), y0 = y - NH(r * px + dy), y1 = y - NH((r + 1) * px + dy);
                    if (face) overlay::QuadV(x0, y0, x1, y1, Mix(top, bot, r / 7.f), Mix(top, bot, (r + 1) / 7.f));
                    else overlay::Quad(x0, y0, x1, y1, flat);
                    k = end;
                }
        }
    };
    for (int k = 3; k >= 1; k--) pass(k * px * 0.34f + e, k * px * 0.34f + e, false, depth);
    for (int a = 0; a < 4; a++) pass(e * float(a % 2 * 2 - 1), e * float(a / 2 * 2 - 1), false, edge);   // (the four corners cover the sides too)
    pass(0.f, 0.f, true, 0);
}
// Plain pixel text with a black copy down-right.
inline void Plain(float x, float y, const char* s, float px, uint32_t argb) {
    selui::Text(x + NW(px * 0.5f), y - NH(px * 0.5f), s, px, kBlack);
    selui::Text(x, y, s, px, argb);
}
// A slanted gold label with dark pixel text, its top left at (x, y).
inline void Ribbon(float x, float y, const char* s, float px, uint32_t bg = kGold, uint32_t fg = kInk) {
    const float w = Width(s, px) + NW(8 * px), h = NH(13 * px), k = NW(3 * px), o = NW(px), ov = NH(px);
    const float q0[8] = {x + k - o, y + ov, x + w + k + o, y + ov, x + w - k + o, y - h - ov, x - k - o, y - h - ov};
    overlay::Quad4(q0, kBlack);
    const float q1[8] = {x + k, y, x + w + k, y, x + w - k, y - h, x - k, y - h};
    overlay::Quad4(q1, bg);
    selui::Text(x + NW(4 * px), y - NH(3 * px), s, px, fg);
}
// Three squares that light up one after the other (something is still going on).
inline void Dots(float x, float y, float px, unsigned frame) {
    for (unsigned k = 0; k < 3; k++) {
        const float x0 = x + NW(k * px * 2.2f);
        overlay::Quad(x0 - NW(px * 0.2f), y + NH(px * 0.2f), x0 + NW(px * 1.2f), y - NH(px * 1.2f), kBlack);
        overlay::Quad(x0, y, x0 + NW(px), y - NH(px), frame / 20 % 3 == k ? kGold : 0xFF6A5A20);
    }
}

// One finished match's card. player = the winner's real number 0..5 (-1 = a draw), color = theirs.
// closing > 0: "CLOSING IN n"; else waiting: "WAITING FOR THE OTHER MATCHES".
inline void Cell(int match, int player, uint32_t color, int closing, bool waiting, unsigned frame) {
    const float L = -0.9f;
    char b[40];
    _snprintf_s(b, _TRUNCATE, "MATCH %d", match + 1);
    Ribbon(L, 0.90f, b, 5.f);
    if (player >= 0) {
        _snprintf_s(b, _TRUNCATE, "%dP", player + 1);
        Styled(L, 0.56f, b, 24.f, kWhite, Light(color, 0.35f), kBlack, Dark(color, 0.30f));
        Styled(L, 0.16f, "WINS", 13.f, kWhite, kGold, kBlack, 0xFF6A3C00);
    } else {
        Styled(L, 0.42f, "DRAW", 20.f, kWhite, 0xFFB8C0D8, kBlack, 0xFF30365C);
    }
    const float y = -1.f + 2.f * kBand / 384.f;   // the strip's top edge; it is 163 px high
    if (closing > 0) {
        Plain(L, y - NH(60.f), "CLOSING IN", 6.f, kWhite);
        _snprintf_s(b, _TRUNCATE, "%d", closing);
        Styled(L + Width("CLOSING IN ", 6.f) + NW(8.f), y - NH(52.f), b, 8.f, kWhite, kGold, kBlack, 0xFF6A3C00);
    } else if (waiting) {
        Plain(L, y - NH(66.f), "WAITING FOR THE OTHER MATCHES", 4.5f, kWhite);
        Dots(L + Width("WAITING FOR THE OTHER MATCHES", 4.5f) + NW(26.f), y - NH(73.f), 16.f, frame);
    }
}

// The card once every match is over. kind 0 = a team won, 1 = a draw, 2 = both teams have survivors: the final match.
// winner[k] = the real number of match k's winner (-1 = a draw), col[k] their colour.
inline void Team(int kind, int team, int w0, int w1, int matches, const int* winner, const uint32_t* col) {
    const float L = -0.9f;
    char b[40];
    if (kind == 2) Styled(L, 0.80f, "FINAL MATCH", 12.f, kWhite, kGold, kBlack, 0xFF6A3C00);
    else if (kind == 1) Styled(L, 0.80f, "DRAW", 18.f, kWhite, 0xFFB8C0D8, kBlack, 0xFF30365C);
    else {
        const uint32_t c = team == 0 ? 0xFFFF5060 : 0xFF50A0FF;
        _snprintf_s(b, _TRUNCATE, "TEAM %d", team + 1);
        Styled(L, 0.84f, b, 15.f, kWhite, Light(c, 0.2f), kBlack, Dark(c, 0.35f));
        Styled(L, 0.58f, "WINS", 15.f, kWhite, kGold, kBlack, 0xFF6A3C00);
    }
    _snprintf_s(b, _TRUNCATE, "%d - %d", w0, w1);
    const float sy = kind == 0 ? 0.26f : kind == 1 ? 0.36f : 0.50f;
    Ribbon(L, sy, b, 9.f);
    if (matches > 0) {   // a dark plate under the list: it lies over the portraits
        const float t = sy - 0.255f, bt = sy - 0.30f - 0.15f * (matches - 1) - NH(35.f) - 0.045f, r = L + NW(40.f) + Width("MATCH 1   1P WINS", 5.f) + 0.04f;
        overlay::Quad(L - 0.04f - NW(5.f), t + NH(5.f), r + NW(5.f), bt - NH(5.f), kBlack);
        overlay::Quad(L - 0.04f, t, r, bt, kNight);
        overlay::Quad(L - 0.04f, t, r, t - NH(6.f), kGold);
    }
    for (int k = 0; k < matches; k++) {
        const float y = sy - 0.30f - 0.15f * k;
        if (winner[k] >= 0) {   // a chip in the winner's colour, then the line
            overlay::Quad(L - NW(3.f), y + NH(5.f), L + NW(27.f), y - NH(40.f), kBlack);
            overlay::Quad(L, y + NH(2.f), L + NW(24.f), y - NH(37.f), col[k]);
            _snprintf_s(b, _TRUNCATE, "MATCH %d   %dP WINS", k + 1, winner[k] + 1);
        } else _snprintf_s(b, _TRUNCATE, "MATCH %d   DRAW", k + 1);
        Plain(L + NW(40.f), y, b, 5.f, winner[k] >= 0 ? Light(col[k], 0.45f) : 0xFFD0D0D0);
    }
}

// The win screen's lettering backdrop (selui.cpp, every mode): a dark slanted banner with a gold line under it and a
// "WINNER" label on its top edge. x0 .. x1, top .. bottom in NDC.
inline void WinBanner(float x0, float x1, float top, float bottom, const char* label) {
    const float k = 0.035f, o = NW(7.f), ov = NH(7.f);
    const float q0[8] = {x0 + k - o, top + ov, x1 + k + o, top + ov, x1 - k + o, bottom - ov, x0 - k - o, bottom - ov};
    overlay::Quad4(q0, kBlack);
    const float q1[8] = {x0 + k, top, x1 + k, top, x1 - k, bottom, x0 - k, bottom};
    overlay::Quad4(q1, kNight);
    const float g = NH(9.f), kk = k * g / (top - bottom) * 2.f;
    const float q2[8] = {x0 - k + kk, bottom + g, x1 - k + kk, bottom + g, x1 - k, bottom, x0 - k, bottom};
    overlay::Quad4(q2, kGold);
    if (label) Ribbon(x0 + 0.06f, top + NH(34.f), label, 4.f);
}

}  // namespace cardart
