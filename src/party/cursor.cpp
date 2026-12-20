#define NOMINMAX
#include "cursor.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "gfx.h"
#include "input.h"

namespace cursor {
namespace {

struct Rgb { float r, g, b; };

// Defaults: P3 green, P4 orange, P5 purple, P6 yellow (P1/P2 = original magenta/cyan).
Rgb g_colors[6] = {
    {1.00f, 0.00f, 1.00f}, {0.40f, 0.80f, 1.00f},
    {0.15f, 0.90f, 0.15f}, {1.00f, 0.55f, 0.00f},
    {0.60f, 0.25f, 1.00f}, {1.00f, 0.90f, 0.00f},
};

struct Tex {
    uint32_t id;
    uint32_t w, h;          // expected size (guards against the id meaning something else)
    void* obj = nullptr;    // engine texture object the original was read from
    gfx::Image original;
    int applied0 = -2, applied1 = -2;  // actors last applied (-2 = original restored / untouched)
};

// Per Simultaneous match (SetInstance): the select textures are per-match clones, so originals / applied
// actors are kept per match.
struct CState {
    Tex tex[4] = {{0x813, 64, 64}, {0x814, 64, 64}, {0x815, 64, 64}, {0x816, 128, 128}};
    int actor[2] = {0, 1};
};
CState g_cs[3];
CState* g_cstate = &g_cs[0];
#define g_tex (g_cstate->tex)
#define g_actor (g_cstate->actor)

enum class Hue { Other, Magenta, Cyan };

Hue Classify(float r, float g, float b, float* value, float* sat) {
    float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
    *value = mx;
    *sat = mx > 0 ? (mx - mn) / mx : 0;
    // Low threshold so pale anti-aliased edge pixels (e.g. around the "P") are recoloured too.
    if (*sat < 0.06f || mx < 0.08f) return Hue::Other;
    float d = mx - mn, h;
    if (mx == r) h = 60.f * std::fmod((g - b) / d, 6.f);
    else if (mx == g) h = 60.f * ((b - r) / d + 2.f);
    else h = 60.f * ((r - g) / d + 4.f);
    if (h < 0) h += 360.f;
    if (h >= 270.f && h <= 345.f) return Hue::Magenta;   // magenta / pink
    if (h >= 170.f && h <= 230.f) return Hue::Cyan;      // cyan / light blue
    return Hue::Other;
}

// Rebuild a pixel with the target hue, keeping brightness (value), whiteness (1 - sat) and alpha.
uint32_t Recolor(uint32_t p, const Rgb& c, float value, float sat) {
    float r = ((1 - sat) + sat * c.r) * value;
    float g = ((1 - sat) + sat * c.g) * value;
    float b = ((1 - sat) + sat * c.b) * value;
    auto q = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    return (p & 0xFF000000u) | (q(b) << 16) | (q(g) << 8) | q(r);
}

// ---- Digit glyphs for "3P".."6P" ----------------------------------------------------------------
// Drawn in the style of the game's own "2" glyphs (X = filled). Index: digit 3..6 -> [digit - 3].
// Wide font (9x10, 3px strokes): rotated trail tags in texture 0x813.
const char* kWide[4][10] = {
    {".XXXXXXX.", "XXXXXXXXX", "XXX...XXX", "......XXX", "...XXXXX.", "...XXXXX.", "......XXX", "XXX...XXX", "XXXXXXXXX", ".XXXXXXX."},  // 3
    {".....XXX.", "....XXXX.", "...XXXXX.", "..XX.XXX.", ".XX..XXX.", "XXXXXXXXX", "XXXXXXXXX", ".....XXX.", ".....XXX.", ".....XXX."},  // 4
    {"XXXXXXXXX", "XXXXXXXXX", "XXX......", "XXXXXXXX.", "XXXXXXXXX", "......XXX", "......XXX", "XXX...XXX", "XXXXXXXXX", ".XXXXXXX."},  // 5
    {".XXXXXXX.", "XXXXXXXX.", "XXX......", "XXXXXXXX.", "XXXXXXXXX", "XXX...XXX", "XXX...XXX", "XXX...XXX", "XXXXXXXXX", ".XXXXXXX."},  // 6
};
// Narrow font (6x10, 2px strokes): tag boxes in texture 0x816.
const char* kNarrow[4][10] = {
    {".XXXX.", "XXXXXX", "XX..XX", "....XX", "..XXX.", "..XXX.", "....XX", "XX..XX", "XXXXXX", ".XXXX."},  // 3
    {"...XX.", "..XXX.", ".XXXX.", "XX.XX.", "XX.XX.", "XXXXXX", "XXXXXX", "...XX.", "...XX.", "...XX."},  // 4
    {"XXXXXX", "XXXXXX", "XX....", "XXXXX.", "XXXXXX", "....XX", "....XX", "XX..XX", "XXXXXX", ".XXXX."},  // 5
    {".XXXX.", "XXXXX.", "XX....", "XXXXX.", "XXXXXX", "XX..XX", "XX..XX", "XX..XX", "XXXXXX", ".XXXX."},  // 6
};

uint32_t& Px(gfx::Image& img, int x, int y) { return img.px[size_t(y) * img.width + x]; }

// 0x813: rotated tags. side 0 = magenta column (glyph x = 28 - gy), side 1 = cyan column (12 - gy);
// glyph column gx maps to texture row base - gx, for both copies (base rows 30 and 62).
void DrawDigit813(gfx::Image& img, int side, int digit) {
    int x0 = side == 0 ? 28 : 12;
    uint32_t ink = Px(img, side == 0 ? 24 : 8, 9);  // solid tag colour from the "P" glyph
    for (int base : {30, 62}) {
        for (int gx = 0; gx < 9; gx++)
            for (int gy = 0; gy < 10; gy++) {
                uint32_t& p = Px(img, x0 - gy, base - gx);
                p = kWide[digit - 3][gy][gx] == 'X' ? ink : 0;
            }
    }
}

// 0x816: horizontal tag boxes (stored vertically flipped). side 0 box starts at x=64, side 1 at x=88.
// Digit cell = box+4..box+9, rows 3..12 (glyph row gy -> texture row 12 - gy).
void DrawDigit816(gfx::Image& img, int side, int digit) {
    int box = side == 0 ? 64 : 88;
    uint32_t fill = Px(img, box + 2, 6), ink = 0xFFFFFFFFu;
    for (int gy = 0; gy < 10; gy++)
        for (int gx = 0; gx < 6; gx++)
            Px(img, box + 4 + gx, 12 - gy) = kNarrow[digit - 3][gy][gx] == 'X' ? ink : fill;
}

void Apply(Tex& t, int actor0, int actor1, void (*log)(const char*)) {
    gfx::Image img = t.original;
    // Swap the "1"/"2" digits for the acting player's number (players 3..6).
    int digit[2] = {actor0 + 1, actor1 + 1};
    for (int side = 0; side < 2; side++) {
        if (digit[side] < 3 || digit[side] > 6) continue;
        if (t.id == 0x813) DrawDigit813(img, side, digit[side]);
        if (t.id == 0x816) DrawDigit816(img, side, digit[side]);
    }
    bool re0 = actor0 >= 2, re1 = actor1 >= 2;  // players 1/2 keep the original art
    if (re0 || re1) {
        for (auto& p : img.px) {
            float r = (p & 0xFF) / 255.f, g = ((p >> 8) & 0xFF) / 255.f, b = ((p >> 16) & 0xFF) / 255.f;
            float v, s;
            Hue hue = Classify(r, g, b, &v, &s);
            if (hue == Hue::Magenta && re0) p = Recolor(p, g_colors[actor0], v, s);
            else if (hue == Hue::Cyan && re1) p = Recolor(p, g_colors[actor1], v, s);
        }
    }
    if (gfx::Write(t.obj, img)) {
        t.applied0 = actor0;
        t.applied1 = actor1;
        char msg[128];
        snprintf(msg, sizeof(msg), "cursor colours: tex 0x%03X -> P1 side player %d, P2 side player %d",
                 t.id, actor0 + 1, actor1 + 1);
        if (log) log(msg);
    }
}

void Restore(Tex& t) {
    if (t.obj && t.applied0 != -2 && gfx::EngineTexture(t.id) == t.obj) gfx::Write(t.obj, t.original);
    t.applied0 = t.applied1 = -2;
}

}  // namespace

void SetInstance(int k) { g_cstate = &g_cs[k < 0 || k > 2 ? 0 : k]; }

uint32_t ColorArgb(int player) {
    return ColorArgbReal(input::RealPlayer(player));   // Simultaneous select: virtual players 1/2 are the cell's pair
}

uint32_t ColorArgbReal(int player) {
    if (player < 0 || player > 5) return 0xFFFFFFFF;
    const Rgb& c = g_colors[player];
    auto q = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    return 0xFF000000u | (q(c.r) << 16) | (q(c.g) << 8) | q(c.b);
}

// 0x813 layout: the P1 tag column is x 16..31, the P2 column x 0..15 (same art, 16 px apart).
// Builds an image where BOTH columns show the player's tag in the player's colour.
bool TagImageOne(int player, gfx::Image* out) {
    const Tex& t = g_tex[0];  // 0x813, trail tags
    if (player < 0 || player > 5 || t.original.px.empty() || t.original.width != 64) return false;
    *out = t.original;
    int side = player % 2;
    int src = side == 0 ? 16 : 0, dst = side == 0 ? 0 : 16;
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 16; x++) Px(*out, dst + x, y) = Px(*out, src + x, y);
    if (player >= 2) {
        DrawDigit813(*out, 0, player + 1);
        DrawDigit813(*out, 1, player + 1);
        for (auto& p : out->px) {
            float r = (p & 0xFF) / 255.f, g = ((p >> 8) & 0xFF) / 255.f, b = ((p >> 16) & 0xFF) / 255.f;
            float v, s;
            if (Classify(r, g, b, &v, &s) != Hue::Other) p = Recolor(p, g_colors[player], v, s);
        }
    }
    return true;
}

bool TagImage(int playerA, int playerB, gfx::Image* out) {
    playerA = input::RealPlayer(playerA);
    playerB = input::RealPlayer(playerB);
    gfx::Image b;
    if (!TagImageOne(playerA, out) || !TagImageOne(playerB, &b)) return false;
    for (int y = 32; y < 64; y++)
        for (int x = 0; x < 64; x++) Px(*out, x, y) = Px(b, x, y);
    return true;
}

int Actor(int side) { return side >= 0 && side < 2 ? g_actor[side] : -1; }

bool RingImage(int player, gfx::Image* out) {
    player = input::RealPlayer(player);
    const Tex& t = g_tex[1];  // 0x814, magenta P1 ring
    if (player < 0 || player > 5 || t.original.px.empty()) return false;
    *out = t.original;
    // Glow version for additive drawing: player colour (with a little white in the pale core) scaled by
    // brightness and alpha, i.e. premultiplied; transparent texels end up black.
    const Rgb& c = g_colors[player];
    auto q = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
    for (auto& p : out->px) {
        float r = (p & 0xFF) / 255.f, g = ((p >> 8) & 0xFF) / 255.f, b = ((p >> 16) & 0xFF) / 255.f;
        float a = (p >> 24) / 255.f;
        float v, s;
        Classify(r, g, b, &v, &s);
        float w = 0.3f * (1.f - s);                    // white share
        float k = v * a;
        p = 0xFF000000u | (q((c.b * (1 - w) + w) * k) << 16) | (q((c.g * (1 - w) + w) * k) << 8) |
            q((c.r * (1 - w) + w) * k);
    }
    return true;
}

void SetColor(int player, uint8_t r, uint8_t g, uint8_t b) {
    if (player < 0 || player > 5) return;
    g_colors[player] = {r / 255.f, g / 255.f, b / 255.f};
}

void Update(bool inSelect, int actor0, int actor1, void (*log)(const char*)) {
    for (auto& t : g_tex) {
        void* obj = gfx::EngineTexture(t.id);
        if (!inSelect) {
            if (t.applied0 != -2) Restore(t);
            continue;
        }
        if (!obj) { t.obj = nullptr; continue; }
        if (obj != t.obj) {
            // New texture object (select screen (re)entered): capture the original art.
            gfx::Image img;
            if (!gfx::Read(obj, &img) || img.width != t.w || img.height != t.h) { t.obj = nullptr; continue; }
            t.obj = obj;
            t.original = std::move(img);
            t.applied0 = t.applied1 = -2;
        }
        int a0 = actor0 < 0 ? 0 : actor0, a1 = actor1 < 0 ? 1 : actor1;
        g_actor[0] = a0;   // virtual (callers map it themselves)
        g_actor[1] = a1;
        // The art is recoloured for the real players (Simultaneous select remaps the cell's pair to 1 / 2).
        if (input::RealPlayer(a0) >= 0) a0 = input::RealPlayer(a0);
        if (input::RealPlayer(a1) >= 0) a1 = input::RealPlayer(a1);
        if (a0 != t.applied0 || a1 != t.applied1) Apply(t, a0, a1, log);
    }
}

}  // namespace cursor
