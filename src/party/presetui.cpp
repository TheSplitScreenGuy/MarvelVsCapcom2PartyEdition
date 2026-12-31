#include "presetui.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "artrep.h"
#include "cursor.h"
#include "skins.h"
#include "gfx.h"
#include "input.h"
#include "overlay.h"
#include "presets.h"
#include "selui.h"
#include "sprdata.h"
#include "vsel.h"
#include "selgame.h"

namespace presetui {
namespace {

// Layout in MvC2 frame pixels (game area 1544 x 1080: NDC x = -1 + px / 772, y = 1 - py / 540), before the
// split-cell scale k.
constexpr float kAreaW = 1544.f, kAreaH = 1080.f;
constexpr float kMargin = 10.f;                 // panel / prompt distance from the frame edge
constexpr float kPromptH = 34.f;                // corner prompt plate
// Portrait size follows the column width (TheSplitScreenGuy 2026-11-24: bigger portraits in the wider panel), up to
// kPortraitMax; the row = name line + portrait + skin line + palette strip + gap. Set by DrawPanel (Layout).
constexpr float kPortraitMax = 200.f, kNameH = 24.f, kStripH = 11.f;
float kPortrait = 124.f, kRowH = 192.f, kSkinY = kNameH + 124.f + 5.f, kStripY = kNameH + 124.f + 24.f;
void Layout(float colW, float tpx = 1.5f) {   // tpx: the skin name's text size (its line's height)
    kPortrait = (std::min)(kPortraitMax, colW - 10.f);
    kSkinY = kNameH + kPortrait + 5.f;
    kStripY = kSkinY + 8.f * tpx + 7.f;
    kRowH = kStripY + kStripH + 12.f;
}
constexpr float kPad = 14.f, kHeadH = 40.f, kFootH = 32.f;
constexpr uint32_t kPanelBg = 0xFF141420;       // opaque: the portrait texture carries the same colour
constexpr uint32_t kPortraitBg = 0xFF2A2A38;
// Texture ids (mod range 0xF80+): 0xF88 + (split * 2 + side) * 3 + size - 1 -> 0xF88..0xF93 for team sizes;
// Hero Clash line-ups (sizes 4..6, never split): 0xF95 + side * 3 + size - 4 -> 0xF95..0xF9A (0xF94 = stageui).
constexpr uint32_t kTexBase = 0xF88, kTexWhole = 0xF95;
uint32_t TexId(bool split, int side, int size) {
    return size <= 3 ? kTexBase + uint32_t(((split ? 1 : 0) * 2 + side) * 3 + size - 1) : kTexWhole + uint32_t(side * 3 + size - 4);
}

float X(float px) { return -1.f + px / 772.f; }
float Y(float py) { return 1.f - py / 540.f; }
void Q(float x0, float y0, float x1, float y1, uint32_t argb) { overlay::Quad(X(x0), Y(y0), X(x1), Y(y1), argb); }
void Frame(float x0, float y0, float x1, float y1, float t, uint32_t argb) {
    Q(x0, y0, x1, y0 + t, argb); Q(x0, y1 - t, x1, y1, argb);
    Q(x0, y0, x0 + t, y1, argb); Q(x1 - t, y0, x1, y1, argb);
}
float TextW(const std::string& s, float px) { return s.empty() ? 0.f : s.size() * 6.f * px - px; }
void T(float x, float y, const std::string& s, float px, uint32_t argb) { selui::Text(X(x), Y(y), s.c_str(), px, argb); }
void TShadow(float x, float y, const std::string& s, float px, uint32_t argb) {
    T(x + px * 0.7f, y + px * 0.7f, s, px, 0xC0000000);
    T(x, y, s, px, argb);
}
// Capitals (the pixel font has no lower case; its 'a' 'b' 'g' are the assist letters), cut with "..".
std::string Upper(std::string s, size_t maxChars) {
    for (auto& c : s) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
    if (s.size() > maxChars) s = s.substr(0, maxChars > 2 ? maxChars - 2 : 1) + "..";
    return s;
}

const char* kBuiltInNames[6] = {"LP COLOUR", "LK COLOUR", "HP COLOUR", "HK COLOUR", "A1 COLOUR", "A2 COLOUR"};
std::string SkinLabel(const presets::Pick& q) {
    if (q.skin.empty()) return kBuiltInNames[q.color >= 0 && q.color < 6 ? q.color : 0];
    for (int i = 0, n = skins::Count(q.ch); i < n; i++)
        if (const skins::Palette* p = skins::Get(q.ch, i)) if (p->name == q.skin) return q.skin;
    return q.skin + " (MISSING)";
}

// The pick's main palette (row 0) as ARGB: the skin's colours, or the built-in colour set; false = unknown.
bool PickPalette(const presets::Pick& q, uint32_t pal[16]) {
    if (q.skin.empty()) return sprdata::GetPalette(q.ch, q.color >= 0 && q.color < 6 ? q.color : 0, 0, pal);
    for (int i = 0, n = skins::Count(q.ch); i < n; i++) {
        const skins::Palette* p = skins::Get(q.ch, i);
        if (!p || p->name != q.skin) continue;
        for (int c = 0; c < 16; c++) {
            uint16_t w = p->colors[0][c];
            pal[c] = 0xFF000000u | ((w >> 8) & 15) * 17u << 16 | ((w >> 4) & 15) * 17u << 8 | (w & 15) * 17u;
        }
        return true;
    }
    return false;
}

// Winner portraits (256x256 RGBA rows bottom-up), cached per character + skin until the presets reload.
std::map<std::string, std::vector<uint32_t>> g_art;
int g_artGen = -1;
const std::vector<uint32_t>& Art(int ch, const std::string& skin) {
    char k[8];
    snprintf(k, sizeof(k), "%02X|", ch);
    std::string key = k + skin;
    auto it = g_art.find(key);
    if (it != g_art.end()) return it->second;
    std::vector<uint32_t>& a = g_art[key];
    if (!artrep::WinnerRgbaFor(ch, skin, &a) || a.size() != 256 * 256) a.clear();
    return a;
}

// The pick's idle pose (TheSplitScreenGuy 2026-12-19: "the idle pose should also appear in game, in the preset selectors", as
// the editor's Presets page shows it): the first frame of the stand animation in the pick's colours (built-in set or
// the skin's palettes, with the skin's own pixel edits / redrawn frame - TheSplitScreenGuy 2026-12-21), cropped to the
// drawn pixels. RGBA top-down (R low byte, as sprdata renders). Cached per character + skin + colour until the presets
// or skins reload.
struct IdleImg { std::vector<uint32_t> px; int w = 0, h = 0; };
std::map<std::string, IdleImg> g_idle;
const IdleImg& Idle(const presets::Pick& q) {
    char k[16];
    snprintf(k, sizeof(k), "%02X|%d|", q.ch, q.color);
    std::string key = k + q.skin;
    auto it = g_idle.find(key);
    if (it != g_idle.end()) return it->second;
    IdleImg& out = g_idle[key];
    std::vector<sprdata::Step> steps;
    bool loops = false;
    if (!sprdata::GetAnim(q.ch, 0, 0, &steps, &loops) || steps.empty()) return out;
    constexpr int W = 384, H = 384, OX = 192, OY = 372;   // room for the big ones (Sentinel, the Abyss)
    gfx::Image img;
    img.width = W; img.height = H;
    img.px.assign(size_t(W) * H, 0);
    bool ok = false;
    if (!q.skin.empty()) {
        for (int i = 0, n = skins::Count(q.ch); i < n; i++)
            if (const skins::Palette* p = skins::Get(q.ch, i))
                if (p->name == q.skin) { ok = sprdata::RenderFrameWith(q.ch, steps[0].frame, p->colors, &img, W, H, OX, OY, skins::Skin(q.ch, i)); break; }
    } else {
        ok = sprdata::RenderFrame(q.ch, steps[0].frame, q.color >= 0 && q.color < 6 ? q.color : 0, &img, W, H, OX, OY);
    }
    if (!ok || img.px.size() != size_t(W) * H) return out;
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (img.px[size_t(y) * W + x] >> 24) { x0 = (std::min)(x0, x); x1 = (std::max)(x1, x); y0 = (std::min)(y0, y); y1 = (std::max)(y1, y); }
    if (x1 < 0) return out;
    out.w = x1 - x0 + 1; out.h = y1 - y0 + 1;
    out.px.resize(size_t(out.w) * out.h);
    for (int y = 0; y < out.h; y++)
        for (int x = 0; x < out.w; x++) out.px[size_t(y) * out.w + x] = img.px[size_t(y0 + y) * W + x0 + x];
    return out;
}

// The portrait block of the visible rows as one opaque texture (panel colour between the portraits),
// rebuilt when the rows shown change. Per Simultaneous instance (each match has its own texture table).
struct TexState { void* obj = nullptr; std::string key; };
TexState g_tex[vsel::kInstances][24];   // index = id - kTexBase

// colW = one pick's column (portrait centred in it); texW = the texture's width: the same for every list that shares the
// id (gfx::Write refuses another size), so the boss list's narrower column leaves the rest of it empty.
bool BuildTex(uint32_t id, TexState& ts, const std::string& key, const std::vector<presets::Preset>& list, int top,
              int rows, int size, float colW, float texW) {
    const int w = int(texW), h = int(rows * kRowH);
    void* obj = gfx::EngineTexture(id);
    if (obj && obj == ts.obj && ts.key == key) return true;
    if (!obj) obj = gfx::CreateTexture(id, uint32_t(w), uint32_t(h));
    if (!obj) return false;
    gfx::Image img;
    img.width = uint32_t(w); img.height = uint32_t(h);
    auto rgba = [](uint32_t argb) { return 0xFF000000u | (argb & 0xFF) << 16 | (argb & 0xFF00) | ((argb >> 16) & 0xFF); };
    img.px.assign(size_t(w) * h, rgba(kPanelBg));
    const uint32_t pbg = kPortraitBg;
    const int pw = int(kPortrait);
    for (int r = 0; r < rows; r++) {
        int idx = top + r;
        if (idx >= int(list.size())) break;
        const presets::Preset& pr = list[size_t(idx)];
        for (int c = 0; c < size; c++) {
            const std::vector<uint32_t>& a = Art(pr.picks[c].ch, pr.picks[c].skin);
            int ox = int(c * colW + (colW - kPortrait) / 2.f), oy = int(r * kRowH + kNameH);
            for (int y = 0; y < pw; y++)
                for (int x = 0; x < pw; x++) {
                    uint32_t R = (pbg >> 16) & 0xFF, G = (pbg >> 8) & 0xFF, B = pbg & 0xFF;
                    if (!a.empty()) {
                        // 2x2 samples of the 256 art (top-down y -> bottom-up rows).
                        uint32_t sr = 0, sg = 0, sb = 0, sa = 0;
                        for (int k = 0; k < 4; k++) {
                            int sx = int((x + 0.25f + 0.5f * (k & 1)) * 256.f / pw);
                            int sy = int((y + 0.25f + 0.5f * (k >> 1)) * 256.f / pw);
                            sx = (std::min)(sx, 255); sy = (std::min)(sy, 255);
                            uint32_t s = a[size_t(255 - sy) * 256 + sx];
                            uint32_t al = s >> 24;
                            sr += (s & 0xFF) * al; sg += ((s >> 8) & 0xFF) * al; sb += ((s >> 16) & 0xFF) * al; sa += al;
                        }
                        if (sa) {
                            uint32_t al = sa / 4;
                            R = (sr / sa * al + R * (255 - al)) / 255;
                            G = (sg / sa * al + G * (255 - al)) / 255;
                            B = (sb / sa * al + B * (255 - al)) / 255;
                        }
                    }
                    int py = oy + y, px = ox + x;
                    img.px[size_t(h - 1 - py) * w + px] = 0xFF000000u | B << 16 | G << 8 | R;   // rows bottom-up
                }
            // The idle pose in the portrait's lower left (the assist badge is lower right, the name top left), feet on
            // the portrait's bottom, with a dark shadow offset so it reads over the art. Whole-pixel scale when it
            // fits at 1x or more, else nearest-neighbour shrink.
            const IdleImg& id = Idle(pr.picks[c]);
            if (id.w > 0) {
                const float bw = pw * 0.46f, bh = pw * 0.64f;
                float s = (std::min)(bw / id.w, bh / id.h);
                if (s >= 1.f) s = float(int(s));
                const int dw = (std::max)(1, int(id.w * s)), dh = (std::max)(1, int(id.h * s));
                const int sx0 = ox + 3, sy0 = oy + pw - 3 - dh;
                for (int pass = 0; pass < 2; pass++) {
                    const int off = pass == 0 ? (std::max)(1, int(s + 0.5f)) : 0;
                    for (int y = 0; y < dh; y++)
                        for (int x = 0; x < dw; x++) {
                            const uint32_t s0 = id.px[size_t((std::min)(id.h - 1, int(y / s))) * id.w + (std::min)(id.w - 1, int(x / s))];
                            if (!(s0 >> 24)) continue;
                            const int px = sx0 + x + off, py = sy0 + y + off;
                            if (px < ox || px >= ox + pw || py < oy || py >= oy + pw) continue;
                            uint32_t& d = img.px[size_t(h - 1 - py) * w + px];
                            if (pass == 0) {   // shadow: darken to 35%
                                const uint32_t r = (d & 0xFF) * 35 / 100, g = ((d >> 8) & 0xFF) * 35 / 100, b = ((d >> 16) & 0xFF) * 35 / 100;
                                d = 0xFF000000u | b << 16 | g << 8 | r;
                            } else {
                                d = 0xFF000000u | (s0 & 0xFFFFFF);   // same byte order (R low)
                            }
                        }
                }
            }
        }
    }
    if (!gfx::Write(obj, img)) { ts.obj = nullptr; return false; }
    ts.obj = obj;
    ts.key = key;
    return true;
}

void KeyChip(float x, float y, const char* key, float px, uint32_t bg, float* w) {
    float tw = TextW(key, px), cw = tw + px * 4;
    Q(x, y, x + cw, y + px * 11, bg);
    T(x + px * 2, y + px * 2, key, px, 0xFF000000);
    *w = cw;
}

// "LB PRESETS" / "Y SAVE TEAM AS PRESET" / messages in the team's top corner.
void Prompt(int side, float k, const char* key, uint32_t keyBg, const std::string& text, uint32_t col, int lead, int line = 0) {
    const float px = 2.6f * k, h = kPromptH * k;
    float keyW = key ? TextW(key, px) + px * 4 + px * 2 : 0.f;
    std::string tag = lead >= 0 ? std::string(1, char('1' + input::RealPlayer(lead))) + "P" : "";
    float tagW = tag.empty() ? 0.f : TextW(tag, px) + px * 4 + px * 2;
    float w = tagW + keyW + TextW(text, px) + px * 4;
    // Split cells: simul's corner label ("nP" box, ~100 x 70 frame px) sits in the corner; start beside it.
    const float inset = k > 1.f ? 112.f : 0.f;
    float x0 = side == 0 ? kMargin * k + inset : kAreaW - kMargin * k - inset - w, y0 = kMargin * k + line * (h + 8.f * k);
    Q(x0 - 2, y0 - 2, x0 + w + 2, y0 + h + 2, col);
    Q(x0, y0, x0 + w, y0 + h, 0xF0101018);
    float x = x0 + px * 2, cy = y0 + (h - px * 11) / 2, cw;
    if (!tag.empty()) { KeyChip(x, cy, tag.c_str(), px, col, &cw); x += cw + px * 2; }
    if (key) { KeyChip(x, cy, key, px, keyBg, &cw); x += cw + px * 2; }
    T(x, cy + px * 2, text, px, 0xFFFFFFFF);
}

void DrawPanel(int side, const vsel::PanelView& pv, float k, bool split) {
    const auto& list = presets::List(pv.list);
    const bool bossList = pv.list == presets::kBossList, chalList = pv.list > presets::kChalList;   // Boss Clash
    const int n = int(list.size());
    const int size = pv.size;
    // Almost half the game area wide (TheSplitScreenGuy 2026-11-24: room for the names); each pick gets an equal column
    // with its portrait centred, the skin name and palette strip centred under it.
    // (a whole Hero Clash line-up - never split - takes the whole width, TheSplitScreenGuy 2026-12-19: on the Deck the 6-hero
    // skin names were tiny in the half-width panel)
    const bool wide = size > 3;
    const float pw = wide ? kAreaW - kMargin * 2.f : kAreaW / 2.f - kMargin * 3.f;   // frame px; in split cells (k > 1) the contents scale, not the width
    const float tpx = wide ? 2.2f : 1.5f;   // character / skin name text
    const float blockW = pw / k - 2 * kPad;
    float colW = (std::max)(size > 3 ? 60.f : 130.f, blockW / size);
    Layout(colW, tpx);
    const float texW = size * colW;
    if (bossList) colW = (std::min)(colW, kPortrait + 60.f);   // the boss at the left, its settings beside it (they ran over the right edge, 2026-12-31)
    const float top = (kMargin + kPromptH + 8.f) * k;           // below the corner prompt line
    int rows = int((kAreaH / k - kMargin * 2 - kPromptH - 8.f - kHeadH - kFootH - 2 * kPad) / kRowH);
    rows = (std::max)(1, (std::min)(rows, size > 3 ? 7 : 5));   // line-ups: smaller rows, more of them
    const float ph = (kHeadH + rows * kRowH + kFootH + 2 * kPad) * k;
    const float full = pw;
    float e = pv.slide; e = 1.f - (1.f - e) * (1.f - e);             // ease out
    const float vis = full * e;                                    // the panel slides out of its edge
    const float edge = side == 0 ? 0.f : kAreaW;
    const float x0 = side == 0 ? edge + kMargin * k - (full - vis) : edge - kMargin * k - vis;
    const float x1 = x0 + full;
    // Only the part inside the frame is drawn while it slides (the rest would land outside the game area).
    const float cx0 = (std::max)(x0, 0.f), cx1 = (std::min)(x1, kAreaW);
    if (cx1 - cx0 < 4.f) return;
    uint32_t col = cursor::ColorArgb(pv.lead >= 0 ? pv.lead : side);
    Q(cx0 - 3, top - 3, cx1 + 3, top + ph + 3, col);
    Q(cx0, top, cx1, top + ph, kPanelBg);
    if (pv.slide < 0.999f) return;   // contents once it's out

    const float px = 2.4f * k;
    // Header: "FULL TEAM PRESETS   2 / 7", player tag. Hero Clash: a tab strip "1 HERO | 3 HEROES | 6 HEROES".
    static const char* kTitle[3] = {"SINGLE HERO PRESETS", "2 HEROES PRESETS", "FULL TEAM PRESETS"};
    float hx = x0 + kPad * k, hy = top + kPad * k;
    if (bossList || chalList) {
        char lab[32];
        snprintf(lab, sizeof(lab), bossList ? "BOSS PRESETS" : size == 1 ? "PRESETS FOR 1 CHALLENGER" : "PRESETS FOR %d CHALLENGERS", size);
        T(hx, hy, lab, px, 0xFFFFFFFF);
    } else if (pv.nTabs > 1) {
        float tx = hx;
        for (int i = 0; i < pv.nTabs; i++) {
            char lab[16];
            snprintf(lab, sizeof(lab), pv.tabs[i] == 1 ? "1 HERO" : "%d HEROES", pv.tabs[i]);
            const float tw = TextW(lab, px) + px * 6, th = px * 11;
            const bool on = i == pv.tab;
            Q(tx, hy - px * 2, tx + tw, hy - px * 2 + th, on ? col : 0xFF2A2A38);
            T(tx + px * 3, hy, lab, px, on ? 0xFF000000 : 0xFFA0A0B0);
            tx += tw + px * 2;
        }
    } else {
        T(hx, hy, kTitle[(std::max)(0, (std::min)(size, 3) - 1)], px, 0xFFFFFFFF);
    }
    if (n > 0) {
        char cnt[16];
        snprintf(cnt, sizeof(cnt), "%d/%d", pv.sel + 1, n);
        T(x1 - kPad * k - TextW(cnt, px), hy, cnt, px, 0xFFA0A0B0);
    }
    Q(x0 + kPad * k, top + (kPad + kHeadH - 10.f) * k, x1 - kPad * k, top + (kPad + kHeadH - 8.f) * k, 0xFF404050);
    const float ly = top + (kPad + kHeadH) * k;                    // list top
    const float bx = bossList ? x0 + kPad * k : x0 + (pw / k - size * colW) / 2.f * k;        // picks block left (centred)

    if (n == 0) {
        T(x0 + kPad * k, ly + 30.f * k, "NO PRESETS YET", px, 0xFFFFFFFF);
        T(x0 + kPad * k, ly + 60.f * k, bossList ? "ON THE BOSS SCREEN PRESS X" : chalList ? "ON THE BOSS SCREEN PRESS Y" : "PICK A TEAM, THEN PRESS Y", 1.8f * k, 0xFFA0A0B0);
        T(x0 + kPad * k, ly + 80.f * k, "TO SAVE IT. OR MAKE ONE IN", 1.8f * k, 0xFFA0A0B0);
        T(x0 + kPad * k, ly + 100.f * k, "THE EDITOR'S PRESETS PAGE.", 1.8f * k, 0xFFA0A0B0);
    } else {
        // Scroll so the highlighted row is visible (kept per side across frames).
        static int s_top[vsel::kInstances][2];
        int& tp = s_top[vsel::Instance()][side];
        if (pv.sel < tp) tp = pv.sel;
        if (pv.sel >= tp + rows) tp = pv.sel - rows + 1;
        tp = (std::max)(0, (std::min)(tp, (std::max)(0, n - rows)));
        // Portraits (one texture for the visible rows).
        uint32_t id = TexId(split, side, size);
        std::string key = std::to_string(presets::Generation()) + "." + std::to_string(skins::Generation()) + "/" + std::to_string(tp) + "/" + std::to_string(rows);
        for (int r = 0; r < rows && tp + r < n; r++)
            for (int c = 0; c < size; c++) key += "|" + std::to_string(list[size_t(tp + r)].picks[c].ch) + "." + std::to_string(list[size_t(tp + r)].picks[c].color) + list[size_t(tp + r)].picks[c].skin;
        TexState& ts = g_tex[vsel::Instance()][id - kTexBase];
        key += "/" + std::to_string(int(colW));
        if (BuildTex(id, ts, key, list, tp, rows, size, colW, texW))
            overlay::TexQuad(X(bx), Y(ly), X(bx + texW * k), Y(ly + rows * kRowH * k), id, 0xFFFFFFFF);
        const size_t nameMax = size_t((pw / k - 2 * kPad) / (6.f * 2.2f));
        const size_t charMax = size_t(kPortrait / (6.f * tpx));             // over the portrait
        const size_t skinMax = size_t((colW - 6.f) / (6.f * tpx));          // under it: the whole column
        for (int r = 0; r < rows && tp + r < n; r++) {
            const presets::Preset& pr = list[size_t(tp + r)];
            const float ry = ly + r * kRowH * k;
            const bool sel = tp + r == pv.sel;
            T(x0 + kPad * k, ry + 4.f * k, Upper(pr.name.empty() ? "PRESET" : pr.name, nameMax), 2.2f * k,
              sel ? 0xFFFFFFFF : 0xFFB8B8C8);
            for (int c = 0; c < size; c++) {
                const presets::Pick& q = pr.picks[c];
                const float colX = bx + c * colW * k, colMid = colX + colW * k / 2.f;
                const float cx = colX + (colW - kPortrait) / 2.f * k, cy = ry + kNameH * k;
                if (size > 1 && size <= 3 && !chalList) {   // assist type badge on the portrait's lower right (alpha / beta / gamma)
                    const float bw = 22.f * k;
                    Q(cx + kPortrait * k - bw, cy + kPortrait * k - bw, cx + kPortrait * k, cy + kPortrait * k, 0xE0000000);
                    const char as[2] = {"abg"[q.assist % 3], 0};
                    T(cx + kPortrait * k - bw + 4.f * k, cy + kPortrait * k - bw + 2.f * k, as, 2.5f * k, col);
                }
                TShadow(cx + 2.f * k, cy + 2.f * k, Upper(sprdata::CharName(q.ch) ? sprdata::CharName(q.ch) : "?", charMax), tpx * k, 0xFFFFFFFF);
                const std::string skin = Upper(SkinLabel(q), skinMax);
                T(colMid - TextW(skin, tpx * k) / 2.f, ry + kSkinY * k, skin, tpx * k, q.skin.empty() ? 0xFFA0A0B0 : 0xFFFFFFFF);
                // Palette strip under the skin name: 8 chips of the main palette (as the select's skin panel).
                uint32_t pal[16];
                const float sy0 = ry + kStripY * k, sy1 = sy0 + kStripH * k, chipW = kPortrait * k / 8.f;
                if (PickPalette(q, pal)) {
                    static const int kIdx[8] = {1, 3, 5, 7, 9, 11, 13, 15};
                    Q(cx - 1.f, sy0 - 1.f, cx + kPortrait * k + 1.f, sy1 + 1.f, 0xFF000000);
                    for (int c = 0; c < 8; c++)
                        Q(cx + c * chipW, sy0, cx + (c + 1) * chipW, sy1, 0xFF000000u | (pal[kIdx[c]] & 0xFFFFFF));
                } else {
                    Q(cx, sy0, cx + kPortrait * k, sy1, 0xFF303040);   // skin missing: an empty strip
                }
            }
            if (bossList)   // the boss's settings, right of its portrait
                for (int row = 0; row < selgame::kBossRowN; row++) {
                    const int q = selgame::BossRowSet(row, pr.boss[5]);
                    const float bxs = bx + (colW + 10.f) * k, bys = ry + (kNameH + 6.f + row * (kPortrait - 6.f) / selgame::kBossRowN) * k;
                    T(bxs, bys, selgame::BossSetLabel(q), 1.9f * k, 0xFFA0A0B0);
                    T(bxs + 232.f * k, bys, selgame::BossSetValue(q, pr.boss[q]), 1.9f * k, 0xFFF0C040);
                }
            if (sel) Frame(x0 + 5.f * k, ry - 2.f * k, x1 - 5.f * k, ry + (kRowH - 6.f) * k, 3.f * k, col);
        }
        if (tp > 0) T(x1 - kPad * k - 12.f * k, ly - 4.f * k, "\x01", 2.f * k, 0xFFFFFFFF);
        if (tp + rows < n) T(x1 - kPad * k - 12.f * k, ly + rows * kRowH * k - 10.f * k, "\x02", 2.f * k, 0xFFFFFFFF);
    }
    // Footer: buttons.
    const float fy = top + ph - (kPad + kFootH - 8.f) * k;
    float x = x0 + kPad * k, cw;
    const float fpx = 2.f * k;
    if (n > 0) {
        KeyChip(x, fy, "A", fpx, 0xFF60D060, &cw); x += cw + fpx * 2;
        T(x, fy + fpx * 2, "LOAD", fpx, 0xFFFFFFFF); x += TextW("LOAD", fpx) + fpx * 6;
    }
    KeyChip(x, fy, "B", fpx, 0xFFE05050, &cw); x += cw + fpx * 2;
    T(x, fy + fpx * 2, "CLOSE", fpx, 0xFFFFFFFF); x += TextW("CLOSE", fpx) + fpx * 6;
    if (pv.nTabs > 1) {
        KeyChip(x, fy, "LB", fpx, 0xFFE8E8E8, &cw); x += cw + fpx;
        KeyChip(x, fy, "RB", fpx, 0xFFE8E8E8, &cw); x += cw + fpx * 2;
        T(x, fy + fpx * 2, "HEROES", fpx, 0xFFFFFFFF);
    }
}

}  // namespace

const std::vector<uint32_t>* IdlePose(const presets::Pick& q, int* w, int* h) {
    const IdleImg& i = Idle(q);
    *w = i.w; *h = i.h;
    return i.w > 0 ? &i.px : nullptr;
}
std::string SkinName(const presets::Pick& q) { return Upper(SkinLabel(q), 64); }

void Draw(float boost) {
    const bool split = boost > 1.f;
    const float k = split ? 1.6f : 1.f;
    // (before drawing: a picture built now must not come from the old lists and then keep the new key)
    if (presets::Generation() != g_artGen) { g_art.clear(); g_idle.clear(); g_artGen = presets::Generation(); }
    static int idleGen = -1;
    if (skins::Generation() != idleGen) { g_idle.clear(); idleGen = skins::Generation(); }
    for (int side = 0; side < 2; side++) {
        vsel::PanelView pv = vsel::Panel(side);
        if (pv.slide > 0.f) DrawPanel(side, pv, k, split);
        uint32_t col = cursor::ColorArgb(pv.lead >= 0 ? pv.lead : side);
        if (pv.canOpen && pv.slide <= 0.f) Prompt(side, k, "LB", 0xFFE8E8E8, "PRESETS", col, pv.lead);
        else if (pv.canSave) {   // X (blue) when the other team's player picked this team, so Y doesn't save both
            if (pv.saveX) Prompt(side, k, "X", 0xFF4A8CF0, "SAVE TEAM AS PRESET", col, -1);
            else Prompt(side, k, "Y", 0xFFF0D040, "SAVE TEAM AS PRESET", col, -1);
        }
        else if (pv.saveMsg == 1) Prompt(side, k, nullptr, 0, "SAVED AS PRESET", 0xFF50C050, -1);
        else if (pv.saveMsg == 2) Prompt(side, k, nullptr, 0, "ALREADY SAVED", 0xFF808090, -1);
        else if (pv.saveMsg == 3) Prompt(side, k, nullptr, 0, "COULD NOT SAVE", 0xFFE05050, -1);
        // Hero Clash: the whole line-up, on a second line under team 1's prompt.
        char all[40];
        if (pv.canSaveAll) {
            snprintf(all, sizeof(all), "SAVE ALL %d HEROES AS PRESET", pv.total);
            Prompt(side, k, "RB", 0xFFE8E8E8, all, 0xFFF0D040, -1, 1);
        } else if (pv.saveAllMsg == 1) Prompt(side, k, nullptr, 0, "LINE-UP SAVED AS PRESET", 0xFF50C050, -1, 1);
        else if (pv.saveAllMsg == 2) Prompt(side, k, nullptr, 0, "LINE-UP ALREADY SAVED", 0xFF808090, -1, 1);
        else if (pv.saveAllMsg == 3) Prompt(side, k, nullptr, 0, "LINE-UP NOT SAVED", 0xFFE05050, -1, 1);
    }
}

}  // namespace presetui
