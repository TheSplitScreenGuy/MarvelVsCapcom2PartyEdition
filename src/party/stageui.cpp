#include "stageui.h"
#include <windows.h>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>
#include "cursor.h"
#include "gfx.h"
#include "input.h"
#include "overlay.h"
#include "selui.h"
#include "stages.h"
#include "skins.h"
#include "selgame.h"
#include "music.h"
#include "vsel.h"
#include "customstage.h"
#include "presetui.h"
#include "sprdata.h"
#include <string>

namespace stageui {
namespace {

// Layout in MvC2 frame pixels (game area 1544 x 1080: NDC x = -1 + px / 772, y = 1 - py / 540).
constexpr float kAreaW = 1544.f, kAreaH = 1080.f;
constexpr int kCols = 6, kRows = 3;                   // RANDOM + 17 stages
constexpr float kThumbW = 220.f, kThumbH = 124.f;     // 16:9 plate
constexpr float kCellW = 232.f, kCellH = 162.f;       // + name line + gap
constexpr float kPad = 22.f, kHeadH = 78.f, kFootH = 48.f;
constexpr float kNameH = 56.f;   // the highlighted stage's name, its own bar under the header (TheSplitScreenGuy 2026-12-15: long custom names)
constexpr uint32_t kPanelBg = 0xF0141420, kPlate = 0xFF2A2A38, kGold = 0xFFF0C040;
// Atlas: one 256x144 cell per selector index (index 0 = RANDOM stays empty), 6 x 3 -> 1536 x 432.
constexpr int kTW = 256, kTH = 144, kAtlasW = kTW * kCols, kAtlasH = kTH * kRows;
constexpr uint32_t kTexId = 0xF94;   // mod texture range (presets use 0xF88..0xF93)

std::wstring g_dir;
void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

float X(float px) { return -1.f + px / 772.f; }
float Y(float py) { return 1.f - py / 540.f; }
void Q(float x0, float y0, float x1, float y1, uint32_t argb) { overlay::Quad(X(x0), Y(y0), X(x1), Y(y1), argb); }
void Frame(float x0, float y0, float x1, float y1, float t, uint32_t argb) {
    Q(x0, y0, x1, y0 + t, argb); Q(x0, y1 - t, x1, y1, argb);
    Q(x0, y0, x0 + t, y1, argb); Q(x1 - t, y0, x1, y1, argb);
}
float TextW(const char* s, float px) { size_t n = strlen(s); return n ? n * 6.f * px - px : 0.f; }
void T(float x, float y, const char* s, float px, uint32_t argb) { selui::Text(X(x), Y(y), s, px, argb); }
void TC(float cx, float y, const char* s, float px, uint32_t argb) { T(cx - TextW(s, px) / 2.f, y, s, px, argb); }
uint32_t Alpha(uint32_t argb, float a) {
    uint32_t al = uint32_t(((argb >> 24) & 0xFF) * (std::max)(0.f, (std::min)(1.f, a)));
    return (al << 24) | (argb & 0xFFFFFF);
}

// ---- Thumbnails ---------------------------------------------------------------------------------------
// Pixels per selector index, 256 x 144 as R,G,B,A bytes, rows top-down; empty = no file.
std::vector<uint32_t> g_thumb[stages::kCount + 1];
bool g_loaded = false, g_any = false;

bool LoadBmp(const std::wstring& path, std::vector<uint32_t>* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(f, nullptr), got = 0;
    std::vector<uint8_t> b(size > 0 && size < (64u << 20) ? size : 0);
    bool ok = !b.empty() && ReadFile(f, b.data(), size, &got, nullptr) && got == size;
    CloseHandle(f);
    if (!ok || size < 54 || b[0] != 'B' || b[1] != 'M') return false;
    auto u32 = [&](size_t o) { uint32_t v; memcpy(&v, &b[o], 4); return v; };
    auto u16 = [&](size_t o) { uint16_t v; memcpy(&v, &b[o], 2); return v; };
    uint32_t off = u32(10);
    int w = int(u32(18)), h = int(u32(22));
    int bpp = u16(28);
    bool topDown = h < 0;
    if (topDown) h = -h;
    if (w <= 0 || h <= 0 || (bpp != 24 && bpp != 32) || u32(30) != 0 && u32(30) != 3) return false;
    size_t stride = (size_t(w) * (bpp / 8) + 3) & ~size_t(3);
    if (off + stride * h > size) return false;
    out->assign(size_t(kTW) * kTH, 0);
    // Box-average each target pixel's source area (the screenshots are much bigger than the cell).
    for (int y = 0; y < kTH; y++) {
        int sy0 = y * h / kTH, sy1 = (std::max)(sy0 + 1, (y + 1) * h / kTH);
        for (int x = 0; x < kTW; x++) {
            int sx0 = x * w / kTW, sx1 = (std::max)(sx0 + 1, (x + 1) * w / kTW);
            uint32_t r = 0, g = 0, bl = 0, n = 0;
            for (int sy = sy0; sy < sy1; sy += (std::max)(1, (sy1 - sy0) / 4))
                for (int sx = sx0; sx < sx1; sx += (std::max)(1, (sx1 - sx0) / 4)) {
                    int row = topDown ? sy : h - 1 - sy;
                    const uint8_t* p = &b[off + size_t(row) * stride + size_t(sx) * (bpp / 8)];
                    bl += p[0]; g += p[1]; r += p[2]; n++;
                }
            (*out)[size_t(y) * kTW + x] = 0xFF000000u | (bl / n) << 16 | (g / n) << 8 | (r / n);
        }
    }
    return true;
}

void LoadThumbs() {
    if (g_loaded) return;
    g_loaded = true;
    int n = 0;
    for (int i = 0; i < stages::kCount; i++) {
        wchar_t name[64];
        swprintf_s(name, L"\\party_stages\\stage_%02X.bmp", stages::kList[i].id);
        if (LoadBmp(g_dir + name, &g_thumb[i + 1])) { n++; g_any = true; }
        else g_thumb[i + 1].clear();
    }
    Logf("stage: %d stage thumbnails loaded", n);
}

// The atlas in the current match's texture table (each Simultaneous match has its own).
void* g_texObj[vsel::kInstances] = {};
bool Atlas() {
    if (!g_any) return false;
    void*& ts = g_texObj[vsel::Instance()];
    void* obj = gfx::EngineTexture(kTexId);
    if (obj && obj == ts) return true;
    if (!obj) obj = gfx::CreateTexture(kTexId, kAtlasW, kAtlasH);
    if (!obj) return false;
    gfx::Image img;
    img.width = kAtlasW; img.height = kAtlasH;
    img.px.assign(size_t(kAtlasW) * kAtlasH, 0xFF382A2A);
    for (int i = 1; i <= stages::kCount; i++) {
        if (g_thumb[i].empty()) continue;
        int ox = (i % kCols) * kTW, oy = (i / kCols) * kTH;
        for (int y = 0; y < kTH; y++)
            for (int x = 0; x < kTW; x++)
                img.px[size_t(kAtlasH - 1 - (oy + y)) * kAtlasW + ox + x] = g_thumb[i][size_t(y) * kTW + x];   // rows bottom-up
    }
    if (!gfx::Write(obj, img)) { ts = nullptr; return false; }
    ts = obj;
    return true;
}

// CUSTOM tab: the custom stages' thumbnails (customstage::List) in a second atlas, rebuilt when the list changes;
// one page = the grid's 18 cells. start = the list index in atlas slot 0 (a CUSTOM page: page x 18; the MVC2 tab's
// custom stages follow the game's own, so its pages start mid-list).
constexpr uint32_t kCustomTex = 0xFFD;
void* g_cTexObj[vsel::kInstances] = {};
int g_cGen[vsel::kInstances] = {-1, -1, -1};
int g_cPage[vsel::kInstances] = {-1, -1, -1};
bool CustomAtlas(int tab, int start) {
    const auto& list = vsel::TabStages(tab);   // the ones offered in this mode, in this tab
    // (a stage with platforms shows thumb_plat.png / thumb_noplat.png, as the match will look: Hero Clash with PLATFORMS ON /
    // OFF; regular matches have none (2026-12-21, customstage::PlatformsHidden), so thumb_noplat.png there)
    const bool noPlat = !selgame::HeroClash() || !customstage::PlatformsOn();
    const int gen = ((customstage::ListGen() * 4 + (selgame::HeroClash() ? 1 : 0) + (noPlat ? 2 : 0)) * 64 + tab) * 4096 + (tab == vsel::kTabFav ? vsel::FavGen() % 4096 : 0),
              k = vsel::Instance();
    void* obj = gfx::EngineTexture(kCustomTex);
    if (obj && obj == g_cTexObj[k] && g_cGen[k] == gen && g_cPage[k] == start) return true;
    if (!obj) obj = gfx::CreateTexture(kCustomTex, kAtlasW, kAtlasH);
    if (!obj) return false;
    gfx::Image img;
    img.width = kAtlasW; img.height = kAtlasH;
    img.px.assign(size_t(kAtlasW) * kAtlasH, 0xFF382A2A);
    for (int c = 0; c < kCols * kRows; c++) {
        const size_t i = size_t(start + c);
        if (i >= list.size() || list[i].thumb.size() != size_t(kTW) * kTH) continue;
        const auto& alt = noPlat && !list[i].platAlways ? list[i].thumbOff : list[i].thumbOn;   // ("platformsAlways": always pictured with them)
        const auto& th = alt.size() == size_t(kTW) * kTH ? alt : list[i].thumb;
        const int ox = (c % kCols) * kTW, oy = (c / kCols) * kTH;
        for (int y = 0; y < kTH; y++)
            for (int x = 0; x < kTW; x++)
                img.px[size_t(kAtlasH - 1 - (oy + y)) * kAtlasW + ox + x] = th[size_t(y) * kTW + x] | 0xFF000000u;
    }
    if (!gfx::Write(obj, img)) { g_cTexObj[k] = nullptr; return false; }
    g_cTexObj[k] = obj; g_cGen[k] = gen; g_cPage[k] = start;
    return true;
}

// Floor panel (TheSplitScreenGuy 2026-12-21): one picture per floor of the picked floor-break stage (thumb_floor<n>.png; floor 1
// and a floor without its own picture use the stage's selector picture), up to 18 in one atlas.
constexpr uint32_t kFloorTex = 0xFEE;
void* g_fTexObj[vsel::kInstances] = {};
std::string g_fKey[vsel::kInstances];
bool FloorAtlas(const customstage::Entry& e, bool* own) {
    const bool noPlat = !e.platAlways && (!selgame::HeroClash() || !customstage::PlatformsOn());
    const int k = vsel::Instance();
    const std::string key = e.id + "|" + std::to_string(customstage::ListGen()) + (noPlat ? "|n" : "|p");
    void* obj = gfx::EngineTexture(kFloorTex);
    const size_t n = size_t(kTW) * kTH;
    // (a floor's own picture: _noplat / _plat as the platforms are now, else the plain one)
    auto pic = [&](int f) -> const std::vector<uint32_t>* {
        if (f <= 0) return nullptr;
        const auto& alt = noPlat ? e.floorThumbOff : e.floorThumbOn;
        if (size_t(f) < alt.size() && alt[size_t(f)].size() == n) return &alt[size_t(f)];
        if (size_t(f) < e.floorThumb.size() && e.floorThumb[size_t(f)].size() == n) return &e.floorThumb[size_t(f)];
        return nullptr;
    };
    for (int f = 0; f < e.floorN && f < kCols * kRows; f++) own[f] = pic(f) != nullptr;
    if (obj && obj == g_fTexObj[k] && g_fKey[k] == key) return true;
    if (!obj) obj = gfx::CreateTexture(kFloorTex, kAtlasW, kAtlasH);
    if (!obj) return false;
    gfx::Image img;
    img.width = kAtlasW; img.height = kAtlasH;
    img.px.assign(size_t(kAtlasW) * kAtlasH, 0xFF382A2A);
    const auto& alt = noPlat ? e.thumbOff : e.thumbOn;
    const auto& top = alt.size() == n ? alt : e.thumb;
    for (int f = 0; f < e.floorN && f < kCols * kRows; f++) {
        const auto& th = own[f] ? *pic(f) : top;
        if (th.size() != n) continue;
        const int ox = (f % kCols) * kTW, oy = (f / kCols) * kTH;
        for (int y = 0; y < kTH; y++)
            for (int x = 0; x < kTW; x++)
                img.px[size_t(kAtlasH - 1 - (oy + y)) * kAtlasW + ox + x] = th[size_t(y) * kTW + x] | 0xFF000000u;
    }
    if (!gfx::Write(obj, img)) { g_fTexObj[k] = nullptr; return false; }
    g_fTexObj[k] = obj; g_fKey[k] = key;
    return true;
}

// A starred stage (vsel favourites): a gold star badge in the thumbnail's top-right corner.
void Star(float cx, float cy, float tw = kThumbW) {
    const float s = 3.f, bx = cx + tw - 6 * s - 8, by = cy + 6;
    Q(bx - 3, by - 3, bx + 5 * s + 3, by + 7 * s + 3, 0xC0000000);
    T(bx, by, "*", s, kGold);
}

void Chip(float x, float y, const char* s, float px, uint32_t bg, uint32_t fg, float* w) {
    float cw = TextW(s, px) + px * 4;
    Q(x, y, x + cw, y + px * 11, bg);
    T(x + px * 2, y + px * 2, s, px, fg);
    *w = cw;
}

}  // namespace

void SetDir(const std::wstring& gameDir) { g_dir = gameDir; }
void SetLog(void (*log)(const char*)) { g_log = log; }

// Simultaneous cell 2 / 3: one stage for every cell, cell 1 chooses it. Drawn by selui before the skin
// panels, so it sits underneath them (TheSplitScreenGuy 2026-11-24: it covered the skin lists).
void DrawWaiting(float boost) {
    vsel::StageView v = vsel::Stage();
    if (!v.waiting) return;
    const float px = 3.f * (boost > 1.f ? 1.5f : 1.f);
    static const char* const kSteps[] = {"MATCH %d IS CHOOSING THE STAGE", "MATCH %d IS CHOOSING THE MUSIC",
                                         "MATCH %d IS SETTING UP THE DANGER ROOM", "WAITING FOR THE OTHER PLAYERS"};
    char s[64];
    _snprintf_s(s, _TRUNCATE, kSteps[v.waitStep], v.waitMatch);
    const float w = TextW(s, px) + px * 12, h = px * 7 + px * 12;
    const float x0 = (kAreaW - w) / 2.f, y0 = kAreaH * 0.92f - h;   // low: the skin panels cover the middle
    Q(x0 - 3, y0 - 3, x0 + w + 3, y0 + h + 3, kGold);
    Q(x0, y0, x0 + w, y0 + h, kPanelBg);
    TC(kAreaW / 2.f, y0 + px * 6, s, px, 0xFFFFFFFF);
}

// Music selector (after the stage): a list panel in the stage selector's style. Rows: STAGE DEFAULT, the
// random choices, then every track with a MVC2 / CUSTOM tag; kVisible rows, scrolled to keep the cursor in.
void DrawMusic(float boost, const vsel::MusicView& v) {
    const auto e = music::Entries(v.tab);
    const int n = int(e.size());
    const float tk = boost > 1.f ? 1.5f : 1.f;
    constexpr int kVisible = 10;
    constexpr float kTabsH = 44.f;   // the game tabs row (LB / RB) under the title
    const float rowH = 54.f * (tk > 1.f ? 1.2f : 1.f), pw = 900.f;
    const float ph = kPad + kHeadH + kTabsH + kVisible * rowH + kFootH + kPad + 10;
    const float a = (std::min)(1.f, (v.frames + 1) / 8.f);
    Q(0, 0, kAreaW, kAreaH, Alpha(0xB0000000, a));
    const float x0 = (kAreaW - pw) / 2.f, y0 = (kAreaH - ph) / 2.f;
    const uint32_t hi = v.mover >= 0 ? cursor::ColorArgb(v.mover) : kGold;
    Q(x0 - 4, y0 - 4, x0 + pw + 4, y0 + ph + 4, Alpha(hi, a));
    Q(x0, y0, x0 + pw, y0 + ph, Alpha(kPanelBg, a));
    if (a < 0.99f) return;
    const float hpx = 3.4f;
    T(x0 + kPad, y0 + kPad + 4, "SELECT MUSIC", hpx, 0xFFFFFFFF);
    std::string cname = customstage::MatchStageName();
    for (auto& ch : cname) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));   // the font has capitals only
    const char* st = !cname.empty() ? cname.c_str() : v.stage >= 0 ? stages::Name(v.stage) : "";
    T(x0 + pw - kPad - TextW(st, 2.4f * tk), y0 + kPad + 10, st, 2.4f * tk, 0xFFA0A0B0);
    {   // tabs: FAVORITES, MVC2, the collection's other games, CUSTOM (LB / RB)
        int tabs[music::kSelectorTabs];
        const int nt = music::SelectorTabs(tabs);
        float tx = x0 + kPad, w;
        const float tpx = 1.9f * tk;
        if (nt > 1) { Chip(tx, y0 + kPad + kHeadH - 10, "LB", tpx, 0xFF2A2A36, 0xFF808090, &w); tx += w + 6.f; }
        for (int i = 0; i < nt; i++) {
            const bool on = tabs[i] == v.tab;
            Chip(tx, y0 + kPad + kHeadH - 10, music::TabName(tabs[i]), tpx, on ? kGold : 0xFF404050, on ? 0xFF000000 : 0xFFB0B0C0, &w);
            tx += w + 6.f;
        }
        if (nt > 1) Chip(tx, y0 + kPad + kHeadH - 10, "RB", tpx, 0xFF2A2A36, 0xFF808090, &w);
    }
    Q(x0 + kPad, y0 + kPad + kHeadH + kTabsH - 22, x0 + pw - kPad, y0 + kPad + kHeadH + kTabsH - 19, 0xFF404050);
    int top = v.sel - kVisible / 2;
    top = (std::max)(0, (std::min)(top, n - kVisible));
    const float ly = y0 + kPad + kHeadH + kTabsH;
    const float rpx = 2.6f * tk;
    for (int r = 0; r < kVisible && top + r < n; r++) {
        const int i = top + r, ent = e[size_t(i)];
        const bool sel = i == v.sel;
        const float ry = ly + r * rowH;
        Q(x0 + kPad, ry, x0 + pw - kPad, ry + rowH - 6, sel ? 0xFF3A3A52 : (r & 1) ? 0xFF1E1E2A : 0xFF22222F);
        std::string name = music::EntryName(ent);
        if (ent == music::kDefault) {   // a custom stage's own track (editor: Music)
            const std::string mm = customstage::MatchMusic();
            for (const auto& tr : music::Tracks()) if (!mm.empty() && tr.file == mm) { name += " - " + tr.name; break; }
            for (auto& ch : name) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        }
        const size_t maxc = size_t((pw - 2 * kPad - 200) / (6.f * rpx));
        if (name.size() > maxc) name.resize(maxc);
        T(x0 + kPad + 18, ry + (rowH - 6) / 2 - rpx * 3.5f, name.c_str(), rpx, sel ? 0xFFFFFFFF : 0xFFB0B0C0);
        if (ent >= 0 && music::IsFavorite(ent))   // a starred song (X; TheSplitScreenGuy 2026-12-18): gold star after the name
            T(x0 + kPad + 18 + TextW(name.c_str(), rpx) + rpx * 4, ry + (rowH - 6) / 2 - rpx * 3.5f, "*", rpx, kGold);
        const char* tag = ent < 0 ? (ent == music::kDefault ? "" : "RANDOM") : music::TabName(music::Tracks()[size_t(ent)].game);
        if (*tag) {
            const float cpx = 1.8f * tk;
            float w;
            const int gm = ent < 0 ? -1 : music::Tracks()[size_t(ent)].game;
            const uint32_t bg = ent < 0 ? 0xFF8060C0 : gm == music::kGameCustom ? 0xFF40A060 : gm == 0 ? 0xFF4060A0 : 0xFFA06040;
            Chip(x0 + pw - kPad - 18 - (TextW(tag, cpx) + cpx * 4), ry + (rowH - 6) / 2 - cpx * 5.5f, tag, cpx, bg, 0xFFFFFFFF, &w);
        }
        if (sel) Frame(x0 + kPad - 3, ry - 3, x0 + pw - kPad + 3, ry + rowH - 3, 3.f, hi);
    }
    if (top > 0) TC(x0 + pw / 2, ly - 18, "^", 2.f, 0xFFA0A0B0);
    if (top + kVisible < n) TC(x0 + pw / 2, ly + kVisible * rowH - 2, "v", 2.f, 0xFFA0A0B0);
    if (v.tab == music::kTabFav && music::FavoriteCount() == 0) {
        TC(x0 + pw / 2, ly + 3 * rowH, "NO FAVORITE SONGS YET", 3.f, 0xFFB0B0C0);
        TC(x0 + pw / 2, ly + 3 * rowH + 40, "PRESS X ON A SONG IN ANY TAB TO STAR IT", 2.f, 0xFF808090);
    }
    // Footer: leads + buttons.
    const float fpx = 2.2f * tk, fy = y0 + ph - kPad - fpx * 11;
    float x = x0 + kPad, w;
    for (int s = 0; s < 2; s++) {
        int p = v.leads[s];
        if (p < 0 || (s == 1 && p == v.leads[0])) continue;
        char tag[4] = {char('1' + input::RealPlayer(p)), 'P', 0};
        Chip(x, fy, tag, fpx, cursor::ColorArgb(p), 0xFF000000, &w);
        x += w + fpx * 2;
    }
    T(x + fpx, fy + fpx * 2, "MOVE", fpx, 0xFFFFFFFF);
    x += TextW("MOVE", fpx) + fpx * 8;
    Chip(x, fy, "A", fpx, 0xFF60D060, 0xFF000000, &w);
    x += w + fpx * 2;
    T(x, fy + fpx * 2, "CONFIRM", fpx, 0xFFFFFFFF);
    x += TextW("CONFIRM", fpx) + fpx * 8;
    Chip(x, fy, "X", fpx, 0xFF5090F0, 0xFF000000, &w);
    x += w + fpx * 2;
    T(x, fy + fpx * 2, "STAR", fpx, 0xFFFFFFFF);
    x += TextW("STAR", fpx) + fpx * 8;
    Chip(x, fy, "B", fpx, 0xFFE05050, 0xFF000000, &w);
    x += w + fpx * 2;
    T(x, fy + fpx * 2, "STAGE", fpx, 0xFFFFFFFF);
}

// Danger Room screens (TheSplitScreenGuy 2026-12-17, vsel DrRows): the music list's panel; STAGES / MUSIC page chips (LB / RB),
// rows with a check box (on / some / off), a value on the right, ">" where RIGHT opens the row's own list, and the
// START row; the count of stages / songs in use and the buttons at the bottom.
void DrawDr(float boost, const vsel::MusicView& v) {
    const auto rows = vsel::DrRows();
    const int n = int(rows.size()), sel = vsel::DrSel();
    const float tk = boost > 1.f ? 1.5f : 1.f;
    constexpr int kVisible = 11;   // (the stages page: 3 options + 7 tabs + START, all on screen)
    constexpr float kTabsH = 44.f;
    const float rowH = 54.f * (tk > 1.f ? 1.2f : 1.f), pw = 1000.f;
    const float ph = kPad + kHeadH + kTabsH + kVisible * rowH + kFootH * 2 + kPad + 10;
    const float a = (std::min)(1.f, (v.frames + 1) / 8.f);
    Q(0, 0, kAreaW, kAreaH, Alpha(0xB0000000, a));
    const float x0 = (kAreaW - pw) / 2.f, y0 = (kAreaH - ph) / 2.f;
    const uint32_t hi = v.mover >= 0 ? cursor::ColorArgb(v.mover) : kGold;
    Q(x0 - 4, y0 - 4, x0 + pw + 4, y0 + ph + 4, Alpha(hi, a));
    Q(x0, y0, x0 + pw, y0 + ph, Alpha(kPanelBg, a));
    if (a < 0.99f) return;
    const float hpx = 3.f;
    const std::string head = vsel::DrHeading();
    T(x0 + kPad, y0 + kPad + 4, head.c_str(), hpx, 0xFFFFFFFF);
    {
        float tx = x0 + kPad, w;
        const float tpx = 1.9f * tk, ty = y0 + kPad + kHeadH - 10;
        if (v.drSub < 0) {
            Chip(tx, ty, "LB", tpx, 0xFF2A2A36, 0xFF808090, &w); tx += w + 6.f;
            Chip(tx, ty, "STAGES", tpx, v.drPage == 0 ? kGold : 0xFF404050, v.drPage == 0 ? 0xFF000000 : 0xFFB0B0C0, &w); tx += w + 6.f;
            Chip(tx, ty, "MUSIC", tpx, v.drPage == 1 ? kGold : 0xFF404050, v.drPage == 1 ? 0xFF000000 : 0xFFB0B0C0, &w); tx += w + 6.f;
            Chip(tx, ty, "RB", tpx, 0xFF2A2A36, 0xFF808090, &w);
        } else {
            Chip(tx, ty, "LEFT / B", tpx, 0xFF2A2A36, 0xFFB0B0C0, &w); tx += w + 8.f;
            T(tx, ty + tpx * 2, "BACK", tpx, 0xFFB0B0C0);
        }
    }
    Q(x0 + kPad, y0 + kPad + kHeadH + kTabsH - 22, x0 + pw - kPad, y0 + kPad + kHeadH + kTabsH - 19, 0xFF404050);
    int top = sel - kVisible / 2;
    top = (std::max)(0, (std::min)(top, n - kVisible));
    const float ly = y0 + kPad + kHeadH + kTabsH;
    const float rpx = 2.5f * tk;
    for (int r = 0; r < kVisible && top + r < n; r++) {
        const int i = top + r;
        const vsel::DrRow& row = rows[size_t(i)];
        const bool on = i == sel;
        const float ry = ly + r * rowH, rh = rowH - 6, cy = ry + rh / 2;
        uint32_t bg = on ? 0xFF3A3A52 : (r & 1) ? 0xFF1E1E2A : 0xFF22222F;
        if (row.start) bg = on ? 0xFF2E6A3A : 0xFF1F4A28;
        Q(x0 + kPad, ry, x0 + pw - kPad, ry + rh, bg);
        float lx = x0 + kPad + 18;
        if (row.check >= 0) {   // check box: on = filled tick colour, some = half, off = empty
            const float bs = 26.f, bx = lx, by = cy - bs / 2;
            Q(bx, by, bx + bs, by + bs, 0xFF0C0C12);
            Frame(bx, by, bx + bs, by + bs, 3.f, row.check ? 0xFF60D060 : 0xFF707080);
            if (row.check == 1) Q(bx + 7, by + 7, bx + bs - 7, by + bs - 7, 0xFF60D060);
            if (row.check == 2) Q(bx + 7, cy - 3, bx + bs - 7, cy + 3, 0xFF60D060);
            lx += bs + 18;
        }
        std::string label = row.start ? "> " + row.label : row.label;
        std::string value = row.value;   // (a long preset name: cut so the label keeps its place)
        if (const size_t vmax = size_t((pw * 0.62f) / (6.f * 2.f * tk)); value.size() > vmax) value = value.substr(0, vmax - 2) + "..";
        const float valW = value.empty() ? 0.f : TextW(value.c_str(), 2.f * tk) + 30.f;
        const size_t maxc = size_t((x0 + pw - kPad - 60 - valW - lx) / (6.f * rpx));
        if (label.size() > maxc) label.resize(maxc);
        const uint32_t lc = row.check == 0 ? 0xFF808090 : on ? 0xFFFFFFFF : 0xFFC8C8D4;
        T(lx, cy - rpx * 3.5f, label.c_str(), rpx, row.start ? 0xFFFFFFFF : lc);
        float rx = x0 + pw - kPad - 18;
        if (row.more) { T(rx - TextW(">", rpx), cy - rpx * 3.5f, ">", rpx, on ? kGold : 0xFF707080); rx -= TextW(">", rpx) + 20; }
        if (!value.empty()) {
            const float vpx = 2.f * tk;
            const uint32_t vc = row.check < 0 ? kGold : row.more ? 0xFFB0B0C0 : 0xFFE09050;   // options gold, counts grey, notes orange
            T(rx - TextW(value.c_str(), vpx), cy - vpx * 3.5f, value.c_str(), vpx, vc);
        }
        if (on) Frame(x0 + kPad - 3, ry - 3, x0 + pw - kPad + 3, ry + rowH - 3, 3.f, hi);
    }
    if (top > 0) TC(x0 + pw / 2, ly - 18, "^", 2.f, 0xFFA0A0B0);
    if (top + kVisible < n) TC(x0 + pw / 2, ly + kVisible * rowH - 2, "v", 2.f, 0xFFA0A0B0);
    const std::string count = vsel::DrCount();
    const float cpx = 2.4f * tk;
    T(x0 + kPad, y0 + ph - kPad - kFootH - cpx * 9, count.c_str(), cpx, kGold);
    // Buttons.
    const float fpx = 2.f * tk, fy = y0 + ph - kPad - fpx * 11;
    float x = x0 + kPad, w;
    auto hint = [&](const char* btn, uint32_t col, const char* what) {
        Chip(x, fy, btn, fpx, col, 0xFF000000, &w);
        x += w + fpx * 2;
        T(x, fy + fpx * 2, what, fpx, 0xFFFFFFFF);
        x += TextW(what, fpx) + fpx * 7;
    };
    hint("A", 0xFF60D060, "ON / OFF");
    hint("RIGHT", 0xFFB0B0C0, "LIST");
    hint("Y", 0xFFF0C040, "START");
    hint("B", 0xFFE05050, v.drSub < 0 ? "STAGE" : "BACK");
}

// ---- The boss screen (vsel::BossView) ----
// The picture: the boss at the chosen size next to the first challenger, both at the same scale (the scale shrinks when the boss gets too big
// for the plate), on a floor line. One opaque texture, rebuilt when the boss, its skin or the size changes.
constexpr uint32_t kBossSetTex = 0xF9D;
constexpr int kBPW = 600, kBPH = 560;
bool BossPicture(const vsel::BossView& v, float* headX, float* headY, float* heroX) {
    static void* obj0[vsel::kInstances] = {};
    static std::string key0[vsel::kInstances];
    static float hx = 0, hy = 0, cx0 = 0;
    const int k = vsel::Instance();
    const std::string key = std::to_string(v.boss.ch) + "." + std::to_string(v.boss.color) + v.boss.skin + "|" + std::to_string(v.hero.ch) + "." +
                            std::to_string(v.hero.color) + v.hero.skin + "|" + std::to_string(v.set[0]) + "|" + std::to_string(presets::Generation()) + "|" + std::to_string(skins::Generation());
    void* obj = gfx::EngineTexture(kBossSetTex);
    if (!(obj && obj == obj0[k] && key0[k] == key)) {
        if (!obj) obj = gfx::CreateTexture(kBossSetTex, kBPW, kBPH);
        if (!obj) return false;
        gfx::Image img;
        img.width = kBPW; img.height = kBPH;
        img.px.assign(size_t(kBPW) * kBPH, 0);
        const int floorY = kBPH - 46;
        for (int y = 0; y < kBPH; y++) {   // a dark red wall, the floor lighter
            const float t = float(y) / kBPH;
            const uint32_t r = y >= floorY ? 70 : uint32_t(26 + 44 * t), g = y >= floorY ? 44 : uint32_t(20 + 8 * t), b = y >= floorY ? 56 : uint32_t(36 + 12 * t);
            for (int x = 0; x < kBPW; x++) img.px[size_t(kBPH - 1 - y) * kBPW + x] = 0xFF000000u | b << 16 | g << 8 | r;
        }
        int bw = 0, bh = 0, hw = 0, hh = 0;
        const std::vector<uint32_t> boss = [&] { const auto* p = presetui::IdlePose(v.boss, &bw, &bh); return p ? *p : std::vector<uint32_t>(); }();
        const std::vector<uint32_t> hero = [&] { const auto* p = presetui::IdlePose(v.hero, &hw, &hh); return p ? *p : std::vector<uint32_t>(); }();
        const float size = v.set[0] / 100.f;
        const float s = (std::min)(2.6f, (std::min)((floorY - 70.f) / (std::max)(1.f, (std::max)(bh * size, float(hh))), (kBPW - 60.f) / (std::max)(1.f, bw * size + hw)));
        auto put = [&](const std::vector<uint32_t>& px, int w, int h, float sc, float cx, bool flip) {
            const int dw = (std::max)(1, int(w * sc)), dh = (std::max)(1, int(h * sc)), x0 = int(cx - dw / 2.f), y0 = floorY + 14 - dh;
            for (int x = -dw / 2 - 6; x <= dw / 2 + 6; x++)   // a flat shadow under the feet
                for (int y = -7; y <= 7; y++) {
                    const float ex = x / (dw / 2.f + 6.f), ey = y / 7.f;
                    const int px2 = int(cx) + x, py2 = floorY + 12 + y;
                    if (ex * ex + ey * ey > 1.f || px2 < 0 || px2 >= kBPW || py2 < 0 || py2 >= kBPH) continue;
                    uint32_t& d = img.px[size_t(kBPH - 1 - py2) * kBPW + px2];
                    d = 0xFF000000u | ((d >> 17) & 0x7F) << 16 | ((d >> 9) & 0x7F) << 8 | ((d >> 1) & 0x7F);
                }
            for (int y = 0; y < dh; y++)
                for (int x = 0; x < dw; x++) {
                    int sx = (std::min)(w - 1, int(x / sc));
                    if (flip) sx = w - 1 - sx;
                    const uint32_t c = px[size_t((std::min)(h - 1, int(y / sc))) * w + sx];
                    const int px2 = x0 + x, py2 = y0 + y;
                    if (!(c >> 24) || px2 < 0 || px2 >= kBPW || py2 < 0 || py2 >= kBPH) continue;
                    img.px[size_t(kBPH - 1 - py2) * kBPW + px2] = 0xFF000000u | (c & 0xFFFFFF);
                }
        };
        const float total = bw * size * s + hw * s, gap = (kBPW - total) / 3.f;
        if (!hero.empty()) put(hero, hw, hh, s, gap + hw * s / 2.f, false);
        const float bx = kBPW - gap - bw * size * s / 2.f;
        if (!boss.empty()) put(boss, bw, bh, s * size, bx, true);
        hx = bx; hy = floorY + 14 - bh * size * s; cx0 = gap + hw * s / 2.f;
        if (!gfx::Write(obj, img)) { obj0[k] = nullptr; return false; }
        obj0[k] = obj;
        key0[k] = key;
    }
    *headX = hx; *headY = hy; *heroX = cx0;
    return true;
}
std::string Caps(std::string s) { for (auto& c : s) c = static_cast<char>(toupper(static_cast<unsigned char>(c))); return s; }
void DrawBoss(const vsel::BossView& v) {
    constexpr uint32_t kRed = 0xFFE02838;
    const float pw = 1440.f, ph = 800.f, x0 = (kAreaW - pw) / 2.f, y0 = (kAreaH - ph) / 2.f, a = (std::min)(1.f, (v.frames + 1) / 8.f);
    Q(0, 0, kAreaW, kAreaH, Alpha(0xB0000000, a));
    const uint32_t hi = v.mover >= 0 ? cursor::ColorArgb(v.mover) : kGold;
    Q(x0 - 4, y0 - 4, x0 + pw + 4, y0 + ph + 4, Alpha(kRed, a));
    Q(x0, y0, x0 + pw, y0 + ph, Alpha(kPanelBg, a));
    if (a < 0.99f) return;
    T(x0 + kPad, y0 + kPad + 4, v.list ? "BOSS PRESETS" : "THE BOSS", 3.4f, 0xFFFFFFFF);
    auto fitName = [](int ch) { const char* n = sprdata::CharName(ch); std::string s = Caps(n ? n : "?"); while (s.size() > 1 && TextW(s.c_str(), 1.7f) > 220.f) s.pop_back(); return s; };
    const std::string nm = Caps(sprdata::CharName(v.boss.ch) ? sprdata::CharName(v.boss.ch) : "?");
    // Left: the picture, the crown over the boss, its name and skin.
    const float px = x0 + kPad, py = y0 + kPad + 56.f;
    Q(px - 3, py - 3, px + kBPW + 3, py + kBPH + 3, 0xFF404050);
    float hx = 0, hy = 0, chx = 0;
    if (BossPicture(v, &hx, &hy, &chx)) {
        overlay::TexQuad(X(px), Y(py), X(px + kBPW), Y(py + kBPH), kBossSetTex, 0xFFFFFFFF);
        // who is who: the challenger beside the boss is there to show the size
        const std::string who = "1P " + fitName(v.hero.ch);
        const float ly = py + kBPH - 24.f;
        T(px + chx - TextW(who.c_str(), 1.7f) / 2.f, ly, who.c_str(), 1.7f, cursor::ColorArgb(0));
        T(px + hx - TextW("BOSS", 1.7f) / 2.f, ly, "BOSS", 1.7f, kGold);
        const float cx = px + hx, cy = py + (std::max)(8.f, hy - 40.f);   // a small crown
        Q(cx - 22, cy + 18, cx + 22, cy + 28, kGold);
        for (int i = -1; i <= 1; i++) { Q(cx + i * 18 - 4, cy + 4, cx + i * 18 + 4, cy + 18, kGold); Q(cx + i * 18 - 2, cy - 2, cx + i * 18 + 2, cy + 4, kGold); }
    }
    float npx = 3.f;
    while (npx > 1.8f && TextW(nm.c_str(), npx) > kBPW) npx -= 0.1f;
    T(px, py + kBPH + 14, nm.c_str(), npx, kGold);
    std::string sk = presetui::SkinName(v.boss);
    while (!sk.empty() && TextW(sk.c_str(), 2.f) > kBPW) sk.pop_back();
    T(px, py + kBPH + 44, sk.c_str(), 2.f, 0xFFB0B0C0);
    // Right: the rows, or the presets.
    const float rx = px + kBPW + 28.f, rw = x0 + pw - kPad - rx;
    const auto& list = presets::List(presets::kBossList);
    auto plate = [&](float ry, float rh, bool on, bool start) {
        Q(rx, ry, rx + rw, ry + rh, start ? (on ? 0xFF2E6A3A : 0xFF1F4A28) : on ? 0xFF3A3A52 : 0xFF1E1E2A);
        if (on) Frame(rx - 3, ry - 3, rx + rw + 3, ry + rh + 3, 3.f, hi);
    };
    auto fit = [&](std::string s, float p, float room) { while (!s.empty() && TextW(s.c_str(), p) > room) s.pop_back(); return s; };
    if (v.list) {
        constexpr int kVis = 5;
        const int n = int(list.size()), top = (std::max)(0, (std::min)(v.sel - kVis / 2, n - kVis));
        const float rh = 104.f;
        for (int r = 0; r < kVis && top + r < n; r++) {
            const presets::Preset& p = list[size_t(top + r)];
            const float ry = py + r * (rh + 8.f);
            plate(ry, rh, top + r == v.sel, false);
            T(rx + 16, ry + 13, fit(Caps(p.name.empty() ? "PRESET" : p.name), 2.5f, rw - 32).c_str(), 2.5f, top + r == v.sel ? 0xFFFFFFFF : 0xFFB8B8C8);
            // the settings on two lines in three columns (one line had to shrink: on the Deck's 800 lines its dots fell between the pixels, TheSplitScreenGuy 2026-12-31)
            const char* lab[6] = {"SIZE ", "HEALTH ", "DAMAGE ", "METER ", "BLOCKS ", p.boss[5] ? "ARMOR " : "HYPERS "};
            const int set[6] = {0, 8, 1, 2, 3, p.boss[5] ? 6 : 4};
            for (int c = 0; c < 6; c++) {
                static const float kCol[4] = {0.f, 0.28f, 0.68f, 1.f};   // (the middle one holds "BLOCKS WHEN BROKEN")
                const float tx = rx + 16 + kCol[c % 3] * (rw - 32), ty = ry + 45 + (c / 3) * 27.f;
                const std::string val = selgame::BossSetValue(set[c], p.boss[set[c]]);
                T(tx, ty, lab[c], 2.2f, 0xFFB0B0C0);
                T(tx + TextW(lab[c], 2.2f) + 2.2f, ty, fit(val, 2.2f, (kCol[c % 3 + 1] - kCol[c % 3]) * (rw - 32) - TextW(lab[c], 2.2f) - 6.f).c_str(), 2.2f, kGold);
            }
        }
        if (top > 0) TC(rx + rw / 2, py - 20, "\x01", 2.f, 0xFFFFFFFF);
        if (top + kVis < n) TC(rx + rw / 2, py + kVis * (rh + 8.f) + 2, "\x02", 2.f, 0xFFFFFFFF);
    } else {
        const float rh = 47.f, gap = 9.5f;
        for (int r = 0; r < vsel::kBossRows; r++) {
            const bool on = r == v.sel, start = r == vsel::kBossRows - 1;
            const float ry = py + r * (rh + gap), ty = ry + rh / 2 - 2.8f * 3.5f;
            plate(ry, rh, on, start);
            if (start) { T(rx + 18, ty, "> ON TO THE STAGE", 2.8f, 0xFFFFFFFF); continue; }
            const std::string label = r == 0 ? "PRESET" : selgame::BossSetLabel(selgame::BossRowSet(r - 1, v.set[5]));
            T(rx + 18, ty, label.c_str(), 2.8f, on ? 0xFFFFFFFF : 0xFFC8C8D4);
            std::string val = r == 0 ? (v.preset >= 0 ? Caps(list[size_t(v.preset)].name) : "CUSTOM") : selgame::BossSetValue(selgame::BossRowSet(r - 1, v.set[5]), v.set[selgame::BossRowSet(r - 1, v.set[5])]);
            val = fit(val, 2.6f, rw - TextW(label.c_str(), 2.8f) - 130.f);
            const float vw = TextW(val.c_str(), 2.6f), ex = rx + rw - 18;
            T(ex - TextW(">", 2.6f), ty + 1, ">", 2.6f, on ? kGold : 0xFF707080);
            T(ex - 34 - vw, ty + 1, val.c_str(), 2.6f, kGold);
            if (r > 0) T(ex - 34 - vw - 34, ty + 1, "<", 2.6f, on ? kGold : 0xFF707080);
        }
        // What the row under the cursor does, or a note.
        const char* help = v.msg ? v.msg : v.sel == 0 ? "A BOSS WITH ITS SKIN AND ALL OF THESE" : selgame::BossSetHelp(v.sel <= selgame::kBossRowN ? selgame::BossRowSet(v.sel - 1, v.set[5]) : v.set[5] ? 6 : 4);
        T(rx, py + vsel::kBossRows * (rh + gap) + 6, fit(help, 1.9f, rw).c_str(), 1.9f, v.msg ? 0xFF60D060 : 0xFFB0B0C0);
    }
    const float fpx = 2.f, fy = y0 + ph - kPad - fpx * 11;
    float x = x0 + kPad, w;
    for (int s = 0; s < 2; s++) {
        const int p = v.leads[s];
        if (p < 0 || (s == 1 && p == v.leads[0])) continue;
        char tag[4] = {char('1' + input::RealPlayer(p)), 'P', 0};
        Chip(x, fy, tag, fpx, cursor::ColorArgb(p), 0xFF000000, &w);
        x += w + fpx * 3;
    }
    auto hint = [&](const char* btn, uint32_t col, const char* what) {
        Chip(x, fy, btn, fpx, col, 0xFF000000, &w);
        x += w + fpx * 2;
        T(x, fy + fpx * 2, what, fpx, 0xFFFFFFFF);
        x += TextW(what, fpx) + fpx * 7;
    };
    if (v.list) { hint("A", 0xFF60D060, "USE THIS BOSS"); hint("B", 0xFFE05050, "BACK"); return; }
    hint("A", 0xFF60D060, v.sel == vsel::kBossRows - 1 ? "STAGE" : v.sel == 0 ? "PRESETS" : "CHANGE");
    hint("X", 0xFF5090F0, "SAVE THE BOSS");
    hint("Y", 0xFFF0C040, selgame::BossChallengers() == 1 ? "SAVE THE CHALLENGER" : "SAVE THE CHALLENGERS");
}

void Draw(float boost) {
    if (const vsel::BossView bv = vsel::Boss(); bv.open) { DrawBoss(bv); return; }
    vsel::MusicView mv = vsel::Music();
    if (mv.open && mv.dr) { DrawDr(boost, mv); return; }
    if (mv.open) { DrawMusic(boost, mv); return; }
    vsel::StageView v = vsel::Stage();
    if (v.waiting || !v.open) return;
    LoadThumbs();
    const float tk = boost > 1.f ? 1.5f : 1.f;   // split cells: bigger text
    const float a = (std::min)(1.f, (v.frames + 1) / 8.f);
    Q(0, 0, kAreaW, kAreaH, Alpha(0xB0000000, a));
    // Almost the whole screen (TheSplitScreenGuy 2026-12-19: on the Deck the stage names were cut off): the grid scales up to the
    // frame (s), every name gets two lines in a bigger size.
    const float npx0 = 2.4f * (tk > 1.f ? 1.15f : 1.f), lineH0 = npx0 * 9.f;
    const float ch0 = kThumbH + 7.f + 2.f * lineH0 + 8.f;
    const float fixedH = kPad + kHeadH + kNameH + kFootH + kPad;
    const float s = (std::max)(1.f, (std::min)((kAreaW - 24.f - 2 * kPad) / (kCols * kCellW - (kCellW - kThumbW)),
                                               (kAreaH - 24.f - fixedH) / (kRows * ch0)));
    const float TW = kThumbW * s, TH = kThumbH * s, CW = kCellW * s, CH = ch0 * s, npx = npx0 * s;
    const float pw = kCols * CW + 2 * kPad - (CW - TW);
    const float ph = fixedH + kRows * CH;
    const float x0 = (kAreaW - pw) / 2.f, y0 = (kAreaH - ph) / 2.f;
    // a stage's name under its plate: two lines (split at a space), cut only past them
    auto Name = [&](float cx, float cy, std::string nm, bool sel) {
        for (auto& ch : nm) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        const size_t maxc = size_t(TW / (6.f * npx));
        std::string l1 = nm, l2;
        if (nm.size() > maxc) {
            size_t cut = nm.rfind(' ', maxc);
            if (cut == std::string::npos || cut == 0) cut = maxc;
            l1 = nm.substr(0, cut);
            l2 = nm.substr(cut);
            while (!l2.empty() && l2[0] == ' ') l2.erase(0, 1);
            if (l2.size() > maxc) l2.resize(maxc);
        }
        const uint32_t col = sel ? 0xFFFFFFFF : 0xFFA0A0B0;
        T(cx, cy + TH + 7, l1.c_str(), npx, col);
        if (!l2.empty()) T(cx, cy + TH + 7 + npx * 9.f, l2.c_str(), npx, col);
    };
    const uint32_t hi = v.mover >= 0 ? cursor::ColorArgb(v.mover) : kGold;
    Q(x0 - 4, y0 - 4, x0 + pw + 4, y0 + ph + 4, Alpha(hi, a));
    Q(x0, y0, x0 + pw, y0 + ph, Alpha(kPanelBg, a));
    if (a < 0.99f) return;   // contents once faded in

    // Header: title, the MVC2 / CUSTOM tabs (LB / RB) + the highlighted stage's name.
    const float hpx = 3.4f;
    T(x0 + kPad, y0 + kPad + 4, "SELECT STAGE", hpx, 0xFFFFFFFF);
    const auto& clist = vsel::TabStages(v.tab);
    const bool grid = v.tab == 0 || v.tab == vsel::kTabFav;   // MVC2 / FAVORITES: the game's stages, then custom ones
    int cells[stages::kCount + 1];
    const int ncells = vsel::TabCells(v.tab, cells);   // the stages offered in this mode, packed
    if (grid && v.msel < 0 && v.sel < 1 && ncells > 0) v.sel = cells[0];   // (FAVORITES before its first step)
    {   // MVC2, the collection's games that have stages here, CUSTOM
        float tx = x0 + kPad + TextW("SELECT STAGE", hpx) + 40.f, w;
        float tpx = 2.4f;
        int tabs[vsel::kStageTabMax];
        const int nt = vsel::StageTabs(tabs);
        for (;;) {   // smaller chips when they'd run past the panel (all the tabs + FAVORITES)
            float sum = 0.f;
            for (int q = 0; q < nt; q++) sum += TextW(vsel::StageTabName(tabs[q]), tpx) + tpx * 4 + 8.f;
            if (tx + sum <= x0 + pw - kPad || tpx <= 1.6f) break;
            tpx -= 0.1f;
        }
        // still too many at the smallest size (custom tabs, TheSplitScreenGuy 2026-12-17): start late enough that the open tab shows,
        // and stop at the panel's edge; ".." marks tabs left out on either side
        const float right = x0 + pw - kPad, dots = TextW("..", tpx) + 8.f;
        auto cw = [&](int q) { return TextW(vsel::StageTabName(tabs[q]), tpx) + tpx * 4 + 8.f; };
        int first = 0, cur = 0;
        for (int q = 0; q < nt; q++) if (tabs[q] == v.tab) cur = q;
        for (;;) {
            float sum = first > 0 ? dots : 0.f;
            for (int q = first; q <= cur; q++) sum += cw(q);
            if (tx + sum + (cur + 1 < nt ? dots : 0.f) <= right || first >= cur) break;
            first++;
        }
        if (first > 0) { T(tx, y0 + kPad + 8 + tpx, "..", tpx, 0xFFB0B0C0); tx += dots; }
        for (int q = first; q < nt; q++) {
            if (q > cur && tx + cw(q) + (q + 1 < nt ? dots : 0.f) > right) { T(tx, y0 + kPad + 8 + tpx, "..", tpx, 0xFFB0B0C0); break; }
            const bool on = tabs[q] == v.tab;
            Chip(tx, y0 + kPad + 8, vsel::StageTabName(tabs[q]), tpx, on ? kGold : 0xFF404050, on ? 0xFF000000 : 0xFFB0B0C0, &w);
            tx += w + 8.f;
        }
    }
    std::string curS = !grid ? (clist.empty() ? std::string("") : clist[size_t((std::min)(v.csel, int(clist.size()) - 1))].name)
                     : v.msel >= 0 && v.msel < int(clist.size()) ? clist[size_t(v.msel)].name   // (a custom stage in the grid)
                     : v.sel == 0 ? std::string(v.tab == 0 ? "RANDOM" : "")
                     : v.sel > 0 && v.sel <= stages::kCount ? std::string(stages::kList[v.sel - 1].name) : std::string();
    {   // a starred stage: its name gets the star too
        const bool st = !grid ? (!clist.empty() && vsel::IsFavCustom(clist[size_t((std::min)(v.csel, int(clist.size()) - 1))].id))
                      : v.msel >= 0 && v.msel < int(clist.size()) ? vsel::IsFavCustom(clist[size_t(v.msel)].id)
                      : v.sel > 0 && v.sel <= stages::kCount && vsel::IsFavStage(stages::kList[v.sel - 1].id);
        if (st) curS = "* " + curS;
    }
    for (auto& ch : curS) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));   // the font has capitals only
    Q(x0 + kPad, y0 + kPad + kHeadH - 22, x0 + pw - kPad, y0 + kPad + kHeadH - 19, 0xFF404050);
    {   // Name bar: the whole name, centred; long names get a smaller size, cut only past the smallest one.
        const float bx0 = x0 + kPad, bx1 = x0 + pw - kPad, by0 = y0 + kPad + kHeadH - 10, by1 = by0 + kNameH - 14;
        Q(bx0, by0, bx1, by1, 0xFF1E1E2C);
        Q(bx0, by0, bx0 + 5, by1, hi);
        const float room = bx1 - bx0 - 40.f;
        float npx = 3.6f;
        while (npx > 2.2f && TextW(curS.c_str(), npx) > room) npx -= 0.1f;
        const size_t maxc = size_t(room / (6.f * npx));
        if (curS.size() > maxc) curS.resize(maxc);
        TC((bx0 + bx1) / 2.f, (by0 + by1) / 2.f - npx * 3.5f, curS.c_str(), npx, kGold);
    }

    const float gy = y0 + kPad + kHeadH + kNameH;
    if (!grid) {   // a game's tab / CUSTOM: custom stages
        const int cn = int(clist.size()), per = kCols * kRows, page = cn ? (std::min)(v.csel, cn - 1) / per : 0;
        if (cn == 0) {
            TC(x0 + pw / 2, gy + kRows * CH / 2 - 30, "NO CUSTOM STAGES YET", 3.f, 0xFFB0B0C0);
            TC(x0 + pw / 2, gy + kRows * CH / 2 + 10, "MAKE ONE ON THE EDITOR'S STAGES PAGE (F11)", 2.f, 0xFF808090);
        }
        const bool catlas = cn > 0 && CustomAtlas(v.tab, page * per);
        for (int c = 0; c < per; c++) {
            const int i = page * per + c;
            if (i >= cn) break;
            const float cx = x0 + kPad + (c % kCols) * CW, cy = gy + (c / kCols) * CH;
            const bool sel = i == v.csel;
            Q(cx, cy, cx + TW, cy + TH, kPlate);
            const auto& e = clist[size_t(i)];
            if (catlas && e.thumb.size() == size_t(kTW) * kTH) {
                const float u0 = float((c % kCols) * kTW) / kAtlasW, u1 = float((c % kCols + 1) * kTW) / kAtlasW;
                const float vt = 1.f - float((c / kCols) * kTH) / kAtlasH, vb = 1.f - float((c / kCols + 1) * kTH) / kAtlasH;
                overlay::TexQuadUV(X(cx), Y(cy), X(cx + TW), Y(cy + TH), kCustomTex, sel ? 0xFFFFFFFF : 0xFF909090, u0, vt, u1, vb);
            }
            Name(cx, cy, e.name, sel);
            if (vsel::IsFavCustom(e.id)) Star(cx, cy, TW);
            if (sel) Frame(cx - 5, cy - 5, cx + TW + 5, cy + TH + 5, 4.f, hi);
        }
        if (cn > per) {
            char pg[24];
            snprintf(pg, sizeof(pg), "PAGE %d / %d", page + 1, (cn + per - 1) / per);
            T(x0 + pw - kPad - TextW(pg, 2.f), y0 + ph - kPad - 22.f, pg, 2.f, 0xFF808090);
        }
    }
    const bool atlas = grid && Atlas();
    // MVC2 tab: the game's own stages, then the custom stages under MVC2 (clist = TabStages(0)), 18 a page
    const int per = kCols * kRows, mn = grid ? int(clist.size()) : 0, total = ncells + mn;
    int spot = 0;
    for (int c = 0; c < ncells; c++) if (cells[c] == v.sel) spot = c;
    if (v.msel >= 0 && v.msel < mn) spot = ncells + v.msel;
    const int mpage = spot / per, mstart = (std::max)(0, mpage * per - ncells);
    const bool matlas = grid && mn > 0 && mpage * per + per > ncells && CustomAtlas(v.tab, mstart);
    if (grid && total > per) {
        char pg[24];
        snprintf(pg, sizeof(pg), "PAGE %d / %d", mpage + 1, (total + per - 1) / per);
        T(x0 + pw - kPad - TextW(pg, 2.f), y0 + ph - kPad - 22.f, pg, 2.f, 0xFF808090);
    }
    if (v.tab == vsel::kTabFav && total == 0) {
        TC(x0 + pw / 2, gy + kRows * CH / 2 - 30, "NO FAVORITES YET", 3.f, 0xFFB0B0C0);
        TC(x0 + pw / 2, gy + kRows * CH / 2 + 10, "PRESS X ON A STAGE IN ANY TAB TO STAR IT", 2.f, 0xFF808090);
    }
    for (int c = 0; c < per && grid; c++) {
        const int gi = mpage * per + c;
        if (gi >= total) break;
        const float cx = x0 + kPad + (c % kCols) * CW, cy = gy + (c / kCols) * CH;
        if (gi >= ncells) {   // a custom stage under MVC2
            const int k = gi - ncells, slot = k - mstart;
            const auto& e = clist[size_t(k)];
            const bool sel = k == v.msel;
            Q(cx, cy, cx + TW, cy + TH, kPlate);
            if (matlas && slot >= 0 && slot < per && e.thumb.size() == size_t(kTW) * kTH) {
                const float u0 = float((slot % kCols) * kTW) / kAtlasW, u1 = float((slot % kCols + 1) * kTW) / kAtlasW;
                const float vt = 1.f - float((slot / kCols) * kTH) / kAtlasH, vb = 1.f - float((slot / kCols + 1) * kTH) / kAtlasH;
                overlay::TexQuadUV(X(cx), Y(cy), X(cx + TW), Y(cy + TH), kCustomTex, sel ? 0xFFFFFFFF : 0xFF909090, u0, vt, u1, vb);
            }
            Name(cx, cy, e.name, sel);
            if (vsel::IsFavCustom(e.id)) Star(cx, cy, TW);
            if (sel) Frame(cx - 5, cy - 5, cx + TW + 5, cy + TH + 5, 4.f, hi);
            continue;
        }
        const int i = cells[gi];   // grid spot c shows stage cell i (its thumbnail sits at spot i in the atlas)
        const bool sel = i == v.sel && v.msel < 0;
        Q(cx, cy, cx + TW, cy + TH, kPlate);
        const char* name = i == 0 ? "RANDOM" : stages::kList[i - 1].name;
        if (i == 0) {
            TC(cx + TW / 2, cy + TH / 2 - 28 * s, "?", 8.f * s, sel ? kGold : 0xFF9090A0);
        } else if (atlas && !g_thumb[i].empty()) {
            const float u0 = float((i % kCols) * kTW) / kAtlasW, u1 = float((i % kCols + 1) * kTW) / kAtlasW;
            const float vt = 1.f - float((i / kCols) * kTH) / kAtlasH, vb = 1.f - float((i / kCols + 1) * kTH) / kAtlasH;
            overlay::TexQuadUV(X(cx), Y(cy), X(cx + TW), Y(cy + TH), kTexId, sel ? 0xFFFFFFFF : 0xFF909090, u0, vt,
                               u1, vb);
        } else {
            TC(cx + TW / 2, cy + TH / 2 - 8, name, 2.2f, sel ? 0xFFFFFFFF : 0xFF9090A0);
        }
        Name(cx, cy, name, sel);   // under the plate: two lines
        if (i > 0 && vsel::IsFavStage(stages::kList[i - 1].id)) Star(cx, cy, TW);
        if (sel) Frame(cx - 5, cy - 5, cx + TW + 5, cy + TH + 5, 4.f, hi);
    }

    // Footer: who steers it + buttons.
    const float fpx = 2.2f * tk, fy = y0 + ph - kPad - fpx * 11;
    float x = x0 + kPad, w;
    for (int s = 0; s < 2; s++) {
        int p = v.leads[s];
        if (p < 0 || (s == 1 && p == v.leads[0])) continue;
        char tag[4] = {char('1' + input::RealPlayer(p)), 'P', 0};
        Chip(x, fy, tag, fpx, cursor::ColorArgb(p), 0xFF000000, &w);
        x += w + fpx * 2;
    }
    T(x + fpx, fy + fpx * 2, "MOVE", fpx, 0xFFFFFFFF);
    x += TextW("MOVE", fpx) + fpx * 8;
    Chip(x, fy, "A", fpx, 0xFF60D060, 0xFF000000, &w);
    x += w + fpx * 2;
    T(x, fy + fpx * 2, "CONFIRM", fpx, 0xFFFFFFFF);
    x += TextW("CONFIRM", fpx) + fpx * 8;
    Chip(x, fy, "LB", fpx, 0xFFB0B0C0, 0xFF000000, &w);
    x += w + fpx;
    Chip(x, fy, "RB", fpx, 0xFFB0B0C0, 0xFF000000, &w);
    x += w + fpx * 2;
    T(x, fy + fpx * 2, "TABS", fpx, 0xFFFFFFFF);
    x += TextW("TABS", fpx) + fpx * 8;   // X: star / unstar (FAVORITES tab; TheSplitScreenGuy 2026-12-16)
    Chip(x, fy, "X", fpx, 0xFF5090F0, 0xFF000000, &w);
    x += w + fpx * 2;
    T(x, fy + fpx * 2, "* FAVORITE", fpx, 0xFFFFFFFF);
    // Y: platforms on / off (custom stages' "platform" layers; TheSplitScreenGuy 2026-12-13). Not on the DANGER ROOM tab: its own
    // STAGES page has a PLATFORMS row (TheSplitScreenGuy 2026-12-19).
    if (selgame::HeroClash() && v.tab != customstage::kTabDangerRoom) {
        x += TextW("* FAVORITE", fpx) + fpx * 8;
        Chip(x, fy, "Y", fpx, 0xFFE0C040, 0xFF000000, &w);
        x += w + fpx * 2;
        T(x, fy + fpx * 2, "PLATFORMS", fpx, 0xFFFFFFFF);
        x += TextW("PLATFORMS", fpx) + fpx * 3;
        const bool always = vsel::PlatformsAlwaysHere(), on = always || customstage::PlatformsOn();
        Chip(x, fy, always ? "ALWAYS ON" : on ? "ON" : "OFF", fpx, on ? 0xFF40A060 : 0xFF904040, 0xFFFFFFFF, &w);
    }
    if (selgame::BossClash()) {   // B: back to the boss screen
        const float bw = TextW("BOSS", fpx), ex = x0 + pw - kPad - bw;
        T(ex, fy + fpx * 2, "BOSS", fpx, 0xFFFFFFFF);
        Chip(ex - fpx * 12, fy, "B", fpx, 0xFFE05050, 0xFF000000, &w);
    }

    // The floor panel over it all (TheSplitScreenGuy 2026-12-21): the picked floor-break stage's floors, A starts the match there.
    const auto& flist = vsel::TabStages(v.floorTab);
    if (v.floorN > 1 && v.floorIdx >= 0 && v.floorIdx < int(flist.size())) {
        const auto& e = flist[size_t(v.floorIdx)];
        const int n = (std::min)(v.floorN, kCols * kRows), cols = (std::min)(n, kCols), rows = (n + kCols - 1) / kCols;
        const float fa = (std::min)(1.f, (v.floorFrames + 1) / 6.f);
        Q(x0, y0, x0 + pw, y0 + ph, Alpha(0xC8000000, fa));
        const float lh = 2.2f * s * 9.f + 10.f, cellH = TH + lh + 14.f, bw = cols * CW - (CW - TW) + 2 * kPad;
        const float bh = kPad + 64.f + rows * cellH + 56.f + kPad;
        const float bx = (kAreaW - bw) / 2.f, by = (kAreaH - bh) / 2.f;
        Q(bx - 4, by - 4, bx + bw + 4, by + bh + 4, Alpha(hi, fa));
        Q(bx, by, bx + bw, by + bh, Alpha(kPanelBg, fa));
        if (fa >= 0.99f) {
            std::string nm = e.name;
            for (auto& ch : nm) ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
            const std::string head = "START ON WHICH FLOOR?";
            T(bx + kPad, by + kPad, head.c_str(), 3.2f, 0xFFFFFFFF);
            float npx = 2.4f;
            const float room = bw - 2 * kPad - TextW(head.c_str(), 3.2f) - 30.f;
            while (npx > 1.6f && TextW(nm.c_str(), npx) > room) npx -= 0.1f;
            while (!nm.empty() && TextW(nm.c_str(), npx) > room) nm.pop_back();
            T(bx + bw - kPad - TextW(nm.c_str(), npx), by + kPad + (3.2f - npx) * 3.5f, nm.c_str(), npx, kGold);
            Q(bx + kPad, by + kPad + 40.f, bx + bw - kPad, by + kPad + 43.f, 0xFF404050);
            bool own[kCols * kRows] = {};
            const bool fat = FloorAtlas(e, own);
            const float gy0 = by + kPad + 64.f;
            for (int f = 0; f < n; f++) {
                const float cx = bx + kPad + (f % kCols) * CW, cy = gy0 + (f / kCols) * cellH;
                const bool sel = f == v.floorSel;
                Q(cx, cy, cx + TW, cy + TH, kPlate);
                if (fat) {
                    const float u0 = float((f % kCols) * kTW) / kAtlasW, u1 = float((f % kCols + 1) * kTW) / kAtlasW;
                    const float vt = 1.f - float((f / kCols) * kTH) / kAtlasH, vb = 1.f - float((f / kCols + 1) * kTH) / kAtlasH;
                    overlay::TexQuadUV(X(cx), Y(cy), X(cx + TW), Y(cy + TH), kFloorTex, sel ? 0xFFFFFFFF : 0xFF909090, u0, vt, u1, vb);
                }
                if (f > 0 && !own[f]) {   // (no picture of this floor yet: the stage's own, its number big over it)
                    char big[8]; snprintf(big, sizeof(big), "%d", f + 1);
                    Q(cx, cy, cx + TW, cy + TH, 0x90000000);
                    TC(cx + TW / 2, cy + TH / 2 - 3.5f * 8.f * s, big, 8.f * s, sel ? kGold : 0xFFB0B0C0);
                }
                char lab[24]; snprintf(lab, sizeof(lab), f == 0 ? "FLOOR 1 TOP" : f == n - 1 ? "FLOOR %d BOTTOM" : "FLOOR %d", f + 1);
                T(cx, cy + TH + 8, lab, 2.2f * s, sel ? 0xFFFFFFFF : 0xFFA0A0B0);
                if (sel) Frame(cx - 5, cy - 5, cx + TW + 5, cy + TH + 5, 4.f, hi);
            }
            const float qy = by + bh - kPad - fpx * 11;
            float qx = bx + kPad;
            Chip(qx, qy, "A", fpx, 0xFF60D060, 0xFF000000, &w);
            qx += w + fpx * 2;
            T(qx, qy + fpx * 2, "START HERE", fpx, 0xFFFFFFFF);
            qx += TextW("START HERE", fpx) + fpx * 8;
            Chip(qx, qy, "B", fpx, 0xFFE06060, 0xFF000000, &w);
            qx += w + fpx * 2;
            T(qx, qy + fpx * 2, "BACK", fpx, 0xFFFFFFFF);
            if (selgame::HeroClash() && v.floorTab != customstage::kTabDangerRoom) {   // Y: platforms on / off here too (TheSplitScreenGuy 2026-12-21)
                qx += TextW("BACK", fpx) + fpx * 8;
                Chip(qx, qy, "Y", fpx, 0xFFE0C040, 0xFF000000, &w);
                qx += w + fpx * 2;
                T(qx, qy + fpx * 2, "PLATFORMS", fpx, 0xFFFFFFFF);
                qx += TextW("PLATFORMS", fpx) + fpx * 3;
                const bool always = vsel::PlatformsAlwaysHere(), pon = always || customstage::PlatformsOn();
                Chip(qx, qy, always ? "ALWAYS ON" : pon ? "ON" : "OFF", fpx, pon ? 0xFF40A060 : 0xFF904040, 0xFFFFFFFF, &w);
            }
        }
    }
}

}  // namespace stageui
