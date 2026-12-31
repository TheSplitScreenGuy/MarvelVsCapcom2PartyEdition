#include "artrep.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <vector>
#include "skins.h"
#include "game.h"
#include "sndrep.h"
#include "sprdata.h"

namespace artrep {
namespace {

std::wstring g_dir;
bool g_bossArt = false;   // SetBossArt: Abyss art allowed in the game's texture fills (party-picked Abyss only)
void (*g_log)(const char*) = nullptr;
volatile LONG g_gen = 0;
LONG g_haveGen = -1;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

// card = the select screen's portrait strip of a pick (64x256 column of the side banner, tex 0x810 / 0x811).
enum Kind { kVersus, kWinner, kIcon, kCard, kKinds };
const char* kName[kKinds] = {"versus", "winner", "icon", "card"};
const int kW[kKinds] = {128, 256, 32, 64}, kH[kKinds] = {128, 256, 32, 256};
const uint32_t kPixFmt[kKinds] = {1, 2, 1, 1};   // RGB565, ARGB4444, RGB565, RGB565

// MvC2's word LZ (FUN_140611E90).
std::vector<uint8_t> Unlz16(const std::vector<uint8_t>& d, size_t pos) {
    std::vector<uint16_t> out;
    out.reserve(0x10000);
    uint32_t flags = 0, bit = 0;
    auto word = [&](uint16_t* v) { if (pos + 2 > d.size()) return false; memcpy(v, &d[pos], 2); pos += 2; return true; };
    while (out.size() < 0x20000) {
        uint16_t w, f16;
        if (!bit) { if (!word(&f16)) break; flags = f16; bit = 0x8000; }
        if (!word(&w)) break;
        bool f = (flags & bit) != 0;
        bit >>= 1;
        if (!f) { out.push_back(w); continue; }
        uint32_t len = w >> 11, dist = w & 0x7FF;
        if (!len) { uint16_t l; if (!word(&l)) break; len = l; dist = w; }
        if (!dist) { if (!len) break; out.insert(out.end(), len, 0); continue; }
        if (dist > out.size()) break;
        for (uint32_t k = 0; k < len; k++) out.push_back(out[out.size() - dist]);
    }
    std::vector<uint8_t> b(out.size() * 2);
    if (!out.empty()) memcpy(b.data(), out.data(), b.size());
    return b;
}

int ScreenFile(int c) { return c >= 0x18 && c <= 0x1A ? 0x1B : 0x03 + c; }
int WinFile(int c) { return c < 0x18 ? 0x99 + c : c <= 0x1A ? 0x99 : 0x99 + c - 3; }

// The game's original art of character c (unpacked once).
std::map<int, std::vector<uint8_t>> g_orig;   // key c * 4 + kind
const std::vector<uint8_t>& Original(int c, int kind) {
    int key = c * 4 + kind;
    auto it = g_orig.find(key);
    if (it != g_orig.end()) return it->second;
    std::vector<uint8_t>& o = g_orig[key];
    std::vector<uint8_t> f;
    if (kind == kWinner) {
        if (sprdata::FileBytes(WinFile(c), &f)) o = Unlz16(f, 0);
    } else if (sprdata::FileBytes(ScreenFile(c), &f) && f.size() >= 12) {
        uint32_t off[3];
        memcpy(off, f.data(), 12);
        if (kind == kVersus && off[2] < f.size()) o = Unlz16(f, off[2]);
        if (kind == kIcon && off[0] < f.size()) {
            std::vector<uint8_t> all = Unlz16(f, off[0]);
            if (all.size() >= 0x1000) o.assign(all.begin() + 0x800, all.begin() + 0x1000);   // icon #1
        }
    }
    return o;
}

uint32_t Twiddle(uint32_t x, uint32_t y) {
    uint32_t r = 0;
    for (int i = 0; i < 10; i++) r |= ((y >> i) & 1) << (2 * i) | ((x >> i) & 1) << (2 * i + 1);
    return r;
}

// Replacement images: path -> twiddled 16-bit texture data (empty = no file).
std::map<std::wstring, std::shared_ptr<std::vector<uint8_t>>> g_imgs;
std::shared_ptr<std::vector<uint8_t>> LoadArt(const std::wstring& path, int kind) {
    auto it = g_imgs.find(path);
    if (it != g_imgs.end()) return it->second;
    auto& slot = g_imgs[path];
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return slot;
    std::vector<uint8_t> b;
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) b.insert(b.end(), buf, buf + n);
    fclose(f);
    const int w = kW[kind], h = kH[kind];
    if (b.size() != 8 + size_t(w) * h * 4 || memcmp(b.data(), "PART", 4) != 0) { Logf("artrep: %ls: wrong size / format", path.c_str()); return slot; }
    auto out = std::make_shared<std::vector<uint8_t>>(size_t(w) * h * 2);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t* p = &b[8 + (size_t(y) * w + x) * 4];   // RGBA, top-down
            uint16_t v = kPixFmt[kind] == 2
                ? uint16_t(((p[3] >> 4) << 12) | ((p[0] >> 4) << 8) | ((p[1] >> 4) << 4) | (p[2] >> 4))
                : uint16_t(((p[0] >> 3) << 11) | ((p[1] >> 2) << 5) | (p[2] >> 3));
            // Textures are stored bottom-up. The select portrait strip stays row by row (ReplaceBanner
            // twiddles it into its banner column); the others are whole twiddled textures.
            uint32_t i = kind == kCard ? uint32_t((h - 1 - y) * w + x) : Twiddle(uint32_t(x), uint32_t(h - 1 - y));
            memcpy(&(*out)[size_t(i) * 2], &v, 2);
        }
    slot = out;
    return slot;
}

uintptr_t StatePtr() {
    __try { return *reinterpret_cast<uintptr_t*>(game::kStatePtr); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// The character chosen for record r (+0x6C0: what the VERSUS / winner screens and the fighter loader read;
// +0x001 is only set once the fight runs).
int RecChar(uintptr_t st, int r) {
    __try { return static_cast<int8_t>(*reinterpret_cast<uint8_t*>(st + game::kCharRecBase + size_t(r) * game::kSideBlockStride + 0x6C0)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool SameBytes(const void* a, const void* b, size_t n) {
    __try { return memcmp(a, b, n) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool SafeCopy(void* dst, const void* src, size_t n) {
    __try { memcpy(dst, src, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int KindOf(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt) {
    if (id >= 0x812 && id <= 0x817 && w == 128 && h == 128 && fmt == 0x301) return kVersus;
    if (id >= 0x81D && id <= 0x81F && w == 256 && h == 256 && fmt == 0x102) return kWinner;
    if (w == 32 && h == 32 && fmt == 0x101 && id >= 0xC00 && id < 0xD00) return kIcon;
    return -1;
}

}  // namespace

void SetDir(const std::wstring& paletteDir) { g_dir = paletteDir; }
void SetLog(void (*log)(const char*)) { g_log = log; }
void SetBossArt(bool on) { g_bossArt = on; }
void Invalidate() { InterlockedIncrement(&g_gen); }

bool KindOk(const std::string& kind, int* w, int* h) {
    for (int k = 0; k < kKinds; k++)
        if (kind == kName[k]) { if (w) *w = kW[k]; if (h) *h = kH[k]; return true; }
    return false;
}

// A select portrait strip made from the skin's winner portrait, framed like the game's strips (they are the
// winner art mirrored and zoomed ~2x on the face: measured x1.77-2.14, strip left = winner x ~105-126,
// top = winner y ~3-36): zoom 2, mirrored, winner x 117..149, y 15..143; transparent parts on white.
// Same storage as a card file (RGB565, texture rows bottom-up, row by row). Empty if no winner file.
std::shared_ptr<std::vector<uint8_t>> CardFromWinner(const std::wstring& winnerPath) {
    std::wstring key = winnerPath + L"#card";
    auto it = g_imgs.find(key);
    if (it != g_imgs.end()) return it->second;
    auto& slot = g_imgs[key];
    FILE* f = nullptr;
    if (_wfopen_s(&f, winnerPath.c_str(), L"rb") || !f) return slot;
    std::vector<uint8_t> b(8 + 256 * 256 * 4);
    size_t got = fread(b.data(), 1, b.size(), f);
    fclose(f);
    if (got != b.size() || memcmp(b.data(), "PART", 4) != 0) return slot;
    const float zoom = 2.f, x0 = 117.f, y0 = 15.f;
    auto out = std::make_shared<std::vector<uint8_t>>(64 * 256 * 2);
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 64; x++) {
            // Bilinear sample of the winner art (RGBA, top-down) at the mirrored, zoomed position.
            float sx = x0 + (63.5f - x) / zoom - 0.5f, sy = y0 + (y + 0.5f) / zoom - 0.5f;
            int ix = int(sx), iy = int(sy);
            float fx = sx - ix, fy = sy - iy, acc[4] = {0, 0, 0, 0};
            for (int k = 0; k < 4; k++) {
                int px = ix + (k & 1), py = iy + (k >> 1);
                px = px < 0 ? 0 : px > 255 ? 255 : px; py = py < 0 ? 0 : py > 255 ? 255 : py;
                float wgt = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
                const uint8_t* p = &b[8 + (size_t(py) * 256 + px) * 4];
                for (int c = 0; c < 4; c++) acc[c] += p[c] * wgt;
            }
            float a = acc[3] / 255.f;   // over white, like the game's strips
            int r = int(acc[0] + 255.f * (1 - a) + 0.5f), g = int(acc[1] + 255.f * (1 - a) + 0.5f), bl = int(acc[2] + 255.f * (1 - a) + 0.5f);
            r = r > 255 ? 255 : r; g = g > 255 ? 255 : g; bl = bl > 255 ? 255 : bl;
            uint16_t v = uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (bl >> 3));
            memcpy(&(*out)[size_t((255 - y) * 64 + x) * 2], &v, 2);
        }
    slot = out;
    return slot;
}

// Abyss forms (0x18..0x1A, TheSplitScreenGuy 2026-12-14): the game has no winner portrait or select strip for them (winner
// file -> Ryu's), only the VERSUS hexagon art (screen file 0x1B section 2: 128x128 VQ RGB565). That art, decoded
// to RGBA (texture rows bottom-up, like the twiddled originals), stands in for both.
bool IsBoss(int ch) { return ch >= 0x18 && ch <= 0x1A; }
const std::vector<uint32_t>& BossHex(int ch) {
    static std::vector<uint32_t> img;
    if (!img.empty() || !IsBoss(ch)) return img;
    const std::vector<uint8_t>& o = Original(ch, kVersus);
    if (o.size() < 0x800 + 64 * 64) return img;
    img.assign(128 * 128, 0);
    auto rgba = [](uint16_t v) {
        uint32_t r = ((v >> 11) & 31) * 255 / 31, g = ((v >> 5) & 63) * 255 / 63, b = (v & 31) * 255 / 31;
        return r | g << 8 | b << 16 | 0xFF000000u;
    };
    for (uint32_t y = 0; y < 128; y += 2)
        for (uint32_t x = 0; x < 128; x += 2) {
            const uint8_t e = o[0x800 + Twiddle(x / 2, y / 2)];
            uint16_t c[4];
            memcpy(c, &o[size_t(e) * 8], 8);
            img[y * 128 + x] = rgba(c[0]); img[(y + 1) * 128 + x] = rgba(c[1]);
            img[y * 128 + x + 1] = rgba(c[2]); img[(y + 1) * 128 + x + 1] = rgba(c[3]);
        }
    return img;
}
// Bilinear sample of the boss art at (sx, sy) in 128-px units.
uint32_t BossSample(const std::vector<uint32_t>& h, float sx, float sy) {
    sx -= 0.5f; sy -= 0.5f;
    int ix = int(std::floor(sx)), iy = int(std::floor(sy));
    float fx = sx - ix, fy = sy - iy, acc[4] = {};
    for (int k = 0; k < 4; k++) {
        int px = ix + (k & 1), py = iy + (k >> 1);
        px = px < 0 ? 0 : px > 127 ? 127 : px; py = py < 0 ? 0 : py > 127 ? 127 : py;
        float w = ((k & 1) ? fx : 1 - fx) * ((k >> 1) ? fy : 1 - fy);
        uint32_t c = h[size_t(py) * 128 + px];
        for (int j = 0; j < 4; j++) acc[j] += float((c >> (8 * j)) & 0xFF) * w;
    }
    uint32_t o = 0;
    for (int j = 0; j < 4; j++) o |= uint32_t(acc[j] + 0.5f) << (8 * j);
    return o;
}
// Abyss 2 / 3 select strips from their standing sprite's face (TheSplitScreenGuy 2026-12-14): the first frame of anim (0, 0)
// rendered into 512x512 with the feet at (256, 500); a window centred on the head (cx, top at row `top`) at an
// integer zoom, nearest-neighbour (pixel art), transparent parts on white like the game's strips. Faces measured
// from renders of those frames: Abyss 2's head x 247..263 y 391..407; Abyss 3's (the beast's front) x 153..183
// y 425..465.
std::shared_ptr<std::vector<uint8_t>> BossSpriteCard(int ch) {
    struct Win { float cx, top; int zoom; };
    static const Win kWin[2] = {{255.f, 381.f, 3}, {168.f, 413.f, 2}};
    static std::shared_ptr<std::vector<uint8_t>> cards[2];
    if (ch != 0x19 && ch != 0x1A) return nullptr;
    auto& card = cards[ch - 0x19];
    if (card) return card;
    std::vector<sprdata::Step> st;
    bool loops = false;
    gfx::Image img;
    if (!sprdata::GetAnim(ch, 0, 0, &st, &loops) || st.empty() ||
        !sprdata::RenderFrame(ch, st[0].frame, 0, &img, 512, 512, 256, 500) || img.width != 512 || img.height != 512)
        return nullptr;
    const Win& w = kWin[ch - 0x19];
    card = std::make_shared<std::vector<uint8_t>>(64 * 256 * 2);
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 64; x++) {
            const int sx = int(std::floor(w.cx + (x - 32) / float(w.zoom))), sy = int(std::floor(w.top + y / float(w.zoom)));
            uint32_t c = 0;
            if (sx >= 0 && sx < 512 && sy >= 0 && sy < 512) c = img.px[size_t(sy) * 512 + sx];
            const uint32_t a = c >> 24;
            const int r = int(((c & 0xFF) * a + 255 * (255 - a)) / 255);
            const int g = int((((c >> 8) & 0xFF) * a + 255 * (255 - a)) / 255);
            const int b = int((((c >> 16) & 0xFF) * a + 255 * (255 - a)) / 255);
            const uint16_t v = uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            memcpy(&(*card)[size_t((255 - y) * 64 + x) * 2], &v, 2);
        }
    return card;
}

// Abyss 2 / 3 life-bar icons from their standing sprite (TheSplitScreenGuy 2026-12-14: "use the actual character sprites"):
// the same render as BossSpriteCard, a square window on the head scaled to 32x32 (box filter), over the corner
// colour of the game's Abyss icon. Twiddled RGB565, rows bottom-up (as the icon textures).
std::shared_ptr<std::vector<uint8_t>> BossSpriteIcon(int ch) {
    struct Win { float cx, cy, size; };
    static const Win kWin[2] = {{255.f, 401.f, 26.f}, {170.f, 446.f, 44.f}};
    static std::shared_ptr<std::vector<uint8_t>> icons[2];
    if (ch != 0x19 && ch != 0x1A) return nullptr;
    auto& icon = icons[ch - 0x19];
    if (icon) return icon;
    std::vector<sprdata::Step> st;
    bool loops = false;
    gfx::Image img;
    if (!sprdata::GetAnim(ch, 0, 0, &st, &loops) || st.empty() ||
        !sprdata::RenderFrame(ch, st[0].frame, 0, &img, 512, 512, 256, 500) || img.width != 512 || img.height != 512)
        return nullptr;
    uint32_t bg[3] = {0x40, 0x10, 0x10};
    const std::vector<uint8_t>& o = Original(0x18, kIcon);
    if (o.size() >= 32 * 32 * 2) {   // the game icon's top-left corner (stored bottom-up: row 31)
        uint16_t v;
        memcpy(&v, &o[size_t(Twiddle(0, 31)) * 2], 2);
        bg[0] = ((v >> 11) & 31) * 255 / 31; bg[1] = ((v >> 5) & 63) * 255 / 63; bg[2] = (v & 31) * 255 / 31;
    }
    const Win& w = kWin[ch - 0x19];
    const float step = w.size / 32.f, x0 = w.cx - w.size / 2, y0 = w.cy - w.size / 2;
    icon = std::make_shared<std::vector<uint8_t>>(32 * 32 * 2);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            float acc[3] = {};
            int n = 0;
            for (int sy = int(y0 + y * step); sy < int(y0 + (y + 1) * step + 0.999f); sy++)
                for (int sx = int(x0 + x * step); sx < int(x0 + (x + 1) * step + 0.999f); sx++) {
                    uint32_t c = (sx >= 0 && sx < 512 && sy >= 0 && sy < 512) ? img.px[size_t(sy) * 512 + sx] : 0;
                    const uint32_t a = c >> 24;
                    for (int j = 0; j < 3; j++) acc[j] += float((((c >> (8 * j)) & 0xFF) * a + bg[j] * (255 - a)) / 255);
                    n++;
                }
            const int r = int(acc[0] / n), g = int(acc[1] / n), b = int(acc[2] / n);
            const uint16_t v = uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            memcpy(&(*icon)[size_t(Twiddle(uint32_t(x), uint32_t(31 - y))) * 2], &v, 2);
        }
    return icon;
}

// Abyss 2 / 3 VERSUS hexagons from their standing sprite (TheSplitScreenGuy 2026-12-14: "by looking at the actual sprite"; Abyss 1
// keeps the game's): the BossSpriteCard render (512x512, feet at 256,500), a 64-px window on the head and upper
// body (measured: Abyss 2's head x 247..263 y 391..407, Abyss 3's front x 153..183 y 425..465), zoom 2
// nearest-neighbour (pixel art) over a dark purple backdrop. The sprite data faces left; mirror = the team 1 side,
// facing team 2 (TheSplitScreenGuy). Twiddled RGB565, rows bottom-up (as the hexagon textures).
std::shared_ptr<std::vector<uint8_t>> BossVersus(int ch, bool mirror) {
    struct Win { int x0, y0; };
    static const Win kWin[2] = {{223, 383}, {136, 410}};
    static std::shared_ptr<std::vector<uint8_t>> hex[2][2];
    if (ch != 0x19 && ch != 0x1A) return nullptr;
    auto& out = hex[ch - 0x19][mirror ? 1 : 0];
    if (out) return out;
    std::vector<sprdata::Step> st;
    bool loops = false;
    gfx::Image img;
    if (!sprdata::GetAnim(ch, 0, 0, &st, &loops) || st.empty() ||
        !sprdata::RenderFrame(ch, st[0].frame, 0, &img, 512, 512, 256, 500) || img.width != 512 || img.height != 512)
        return nullptr;
    const Win& k = kWin[ch - 0x19];
    out = std::make_shared<std::vector<uint8_t>>(128 * 128 * 2);
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++) {
            const int sx = k.x0 + (mirror ? 127 - x : x) / 2, sy = k.y0 + y / 2;
            const uint32_t c = (sx >= 0 && sx < 512 && sy >= 0 && sy < 512) ? img.px[size_t(sy) * 512 + sx] : 0;
            const uint32_t a = c >> 24;
            const float bg[3] = {48.f - y * 0.2f, 16.f, 56.f - y * 0.2f};
            int rgb[3];
            for (int j = 0; j < 3; j++) rgb[j] = int((((c >> (8 * j)) & 0xFF) * a + bg[j] * (255 - a)) / 255);
            const uint16_t v = uint16_t(((rgb[0] >> 3) << 11) | ((rgb[1] >> 2) << 5) | (rgb[2] >> 3));
            memcpy(&(*out)[size_t(Twiddle(uint32_t(x), uint32_t(127 - y))) * 2], &v, 2);
        }
    return out;
}

// Select portrait strip (64x256 RGB565, texture rows bottom-up, row by row): the art's middle, zoom 2.
std::shared_ptr<std::vector<uint8_t>> BossCard(int ch) {
    if (ch != 0x18)   // Abyss 2 / 3: their sprite's face (TheSplitScreenGuy 2026-12-14; Abyss 1 keeps his card)
        if (auto sc = BossSpriteCard(ch)) return sc;
    // Abyss 1: the hexagon card below (TheSplitScreenGuy 2026-12-14: keep it, also now that he has default winner art).
    if (ch != 0x18 && !g_dir.empty()) {   // the mod's default winner art for this form, framed like the game's strips
        wchar_t tail[64];
        swprintf_s(tail, L"\\%02X\\art\\_default\\winner.bin", ch);
        auto made = CardFromWinner(g_dir + tail);
        if (made && !made->empty()) return made;
    }
    static std::shared_ptr<std::vector<uint8_t>> card;
    if (card) return card;
    const auto& h = BossHex(ch);
    if (h.empty()) return nullptr;
    card = std::make_shared<std::vector<uint8_t>>(64 * 256 * 2);
    for (int y = 0; y < 256; y++)
        for (int x = 0; x < 64; x++) {
            uint32_t c = BossSample(h, 32.f + (x + 0.5f) / 2.f, (y + 0.5f) / 2.f);
            uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF;
            uint16_t v = uint16_t(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            memcpy(&(*card)[size_t(y * 64 + x) * 2], &v, 2);
        }
    return card;
}

// The replacement image of `kind` for the skin worn by record `rec` (character ch), or null. A missing
// select portrait is made from the skin's winner portrait.
std::shared_ptr<std::vector<uint8_t>> ArtFor(int rec, int ch, int kind) {
    std::string skin = skins::AssignedSkinName(rec, ch);
    if (skin.empty()) return kind == kCard && IsBoss(ch) && g_bossArt ? BossCard(ch) : nullptr;
    std::string file = sndrep::SkinFileName(skin);
    if (file.empty()) return nullptr;
    wchar_t tail[64];
    swprintf_s(tail, L"\\%02X\\art\\", ch);
    std::wstring dir = g_dir + tail + std::wstring(file.begin(), file.end()) + L"\\";
    std::string kn = kName[kind];
    auto img = LoadArt(dir + std::wstring(kn.begin(), kn.end()) + L".bin", kind);
    if (img && !img->empty()) return img;
    if (kind == kCard) {
        auto made = CardFromWinner(dir + L"winner.bin");
        if (made && !made->empty()) return made;
    }
    return kind == kCard && IsBoss(ch) && g_bossArt ? BossCard(ch) : nullptr;
}

// Select screen side banner (tex 0x810 = P1 side, 0x811 = P2 side; 256x256 twiddled RGB565): column 0 is
// the name strip, columns 1..3 the picks' portrait strips (exe table 0x140A6C210: record r -> sheet r & 1,
// column r / 2 + 1). The game copies a pick's strip in when the pick is entered, then re-uploads the banner;
// in party mode the last pick is entered after the colour step, so the skins are known by then.
bool ReplaceBanner(uint32_t id, const uint8_t* src, std::vector<uint8_t>* data) {
    uintptr_t st = StatePtr();
    if (!st) return false;
    int side = int(id - 0x810);
    bool any = false;
    for (int pick = 0; pick < 3; pick++) {
        int rec = side + pick * 2, ch = RecChar(st, rec);
        if (ch < 0 || ch > 0x3A) continue;
        auto img = ArtFor(rec, ch, kCard);
        if (!img) continue;
        if (!any) {
            data->resize(256 * 256 * 2);
            if (!SafeCopy(data->data(), src, data->size())) return false;
            any = true;
        }
        // The strip image is stored row by row (texture rows, bottom-up); twiddle each texel into the column.
        const int col = pick + 1;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 64; x++) {
                uint32_t from = uint32_t(y * 64 + x);
                uint32_t to = Twiddle(uint32_t(col * 64 + x), uint32_t(y));
                memcpy(&(*data)[size_t(to) * 2], &(*img)[size_t(from) * 2], 2);
            }
        static int logged = 0;
        if (logged++ < 20) Logf("artrep: select portrait of record %d (char 0x%02X) <- skin art", rec, ch);
    }
    return any;
}

// The select banner's staging (emulated texture memory + 0xDB0000 / 0xDD0000): only those fills are the
// banners (the VERSUS screen reuses tex 0x810 for its background, filled from its texture pack).
bool FromBannerStaging(uint32_t id, const uint8_t* src) {
    __try {
        uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        uintptr_t ram = gfx ? *reinterpret_cast<uintptr_t*>(gfx + 8) : 0;
        return ram && reinterpret_cast<uintptr_t>(src) == ram + 0xDB0000 + (id - 0x810) * 0x20000;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

namespace {
bool WriteStrip(int side, int pick, const std::vector<uint8_t>* card) {
    __try {
        uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        uintptr_t ram = gfx ? *reinterpret_cast<uintptr_t*>(gfx + 8) : 0;
        if (!ram) return false;
        uint8_t* stg = reinterpret_cast<uint8_t*>(ram + 0xDB0000 + size_t(side) * 0x20000);
        const int col = pick + 1;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 64; x++)
                memcpy(stg + size_t(Twiddle(uint32_t(col * 64 + x), uint32_t(y))) * 2, card->data() + size_t(y * 64 + x) * 2, 2);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}  // namespace

// Select-tile face for an Abyss form: party_palettes\<ch>\art\_default\face.bin (64x64 "PART" RGBA, rows top-down,
// cropped from its winner art at install by bossface.py). Abyss 1 has none (TheSplitScreenGuy: keep its tile).
bool BossTileFace(int ch, std::vector<uint32_t>* out) {
    if (!IsBoss(ch) || g_dir.empty()) return false;
    wchar_t tail[64];
    swprintf_s(tail, L"\\%02X\\art\\_default\\face.bin", ch);
    HANDLE f = CreateFileW((g_dir + tail).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    uint8_t hdr[8] = {};
    DWORD got = 0;
    bool ok = ReadFile(f, hdr, 8, &got, nullptr) && got == 8 && !memcmp(hdr, "PART", 4) && hdr[4] == 64 && hdr[5] == 0 && hdr[6] == 64 && hdr[7] == 0;
    if (ok) {
        out->assign(64 * 64, 0);
        ok = ReadFile(f, out->data(), 64 * 64 * 4, &got, nullptr) && got == 64 * 64 * 4;
    }
    CloseHandle(f);
    return ok;
}

bool BossFaceRgba(int ch, std::vector<uint32_t>* out) {
    if (!IsBoss(ch)) return false;
    const auto& h = BossHex(ch);
    if (h.size() != 128 * 128) return false;
    *out = h;
    return true;
}

namespace {
// Form digit for the Abyss name strip: rendered once with GDI (Impact, like the game's name lettering), scaled to a
// cap height of 26 px. Coverage 0..255, upright (gx right, gy down).
struct Digit { int w = 0, h = 0; std::vector<uint8_t> a; };
const Digit& DigitMask(int d) {
    static Digit cache[10];
    Digit& out = cache[d];
    if (out.w) return out;
    const int S = 96;
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = S; bi.bmiHeader.biHeight = -S; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dc || !bmp || !bits) { if (bmp) DeleteObject(bmp); if (dc) DeleteDC(dc); out.w = 1; out.h = 1; out.a.assign(1, 0); return out; }
    HGDIOBJ ob = SelectObject(dc, bmp);
    HFONT f = CreateFontW(-80, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Impact");
    HGDIOBJ of = SelectObject(dc, f);
    memset(bits, 0, size_t(S) * S * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    RECT rc = {0, 0, S, S};
    wchar_t t[2] = {wchar_t(L'0' + d), 0};
    DrawTextW(dc, t, 1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    GdiFlush();
    const uint8_t* p = static_cast<const uint8_t*>(bits);
    int x0 = S, x1 = -1, y0 = S, y1 = -1;
    for (int y = 0; y < S; y++)
        for (int x = 0; x < S; x++)
            if (p[(y * S + x) * 4 + 1] > 40) { x0 = (std::min)(x0, x); x1 = (std::max)(x1, x); y0 = (std::min)(y0, y); y1 = (std::max)(y1, y); }
    if (x1 >= x0 && y1 >= y0) {
        const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
        out.h = 26;
        out.w = (std::max)(1, int(bw * 26.f / bh + 0.5f));
        out.a.assign(size_t(out.w) * out.h, 0);
        for (int y = 0; y < out.h; y++)
            for (int x = 0; x < out.w; x++) {   // box filter over the source area
                const int sx0 = x0 + x * bw / out.w, sx1 = (std::max)(sx0 + 1, x0 + (x + 1) * bw / out.w);
                const int sy0 = y0 + y * bh / out.h, sy1 = (std::max)(sy0 + 1, y0 + (y + 1) * bh / out.h);
                int sum = 0, n = 0;
                for (int sy = sy0; sy < sy1; sy++)
                    for (int sx = sx0; sx < sx1; sx++) { sum += p[(sy * S + sx) * 4 + 1]; n++; }
                out.a[size_t(y) * out.w + x] = uint8_t(sum / (std::max)(1, n));
            }
    } else {
        out.w = out.h = 1;
        out.a.assign(1, 0);
    }
    SelectObject(dc, of);
    DeleteObject(f);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
    return out;
}

// The game's own "ABYSS" name strip (shared by the three forms) with the form number after it, into the side's
// select banner (staging column 0, 32 x 256, twiddled RGB565). Returns true when the staging changed.
bool WriteBossName(int side, int ch, const Digit& dg) {
    __try {
        uintptr_t gfx = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        uintptr_t ram = gfx ? *reinterpret_cast<uintptr_t*>(gfx + 8) : 0;
        uintptr_t sel = *reinterpret_cast<uintptr_t*>(0x142EDF580);
        if (!ram || !sel) return false;
        // As FUN_140616730: the name sheet holding the character's name, by the select art (S+0x94).
        const int s94 = *reinterpret_cast<int*>(sel + 0x94);
        const uint8_t s29 = *reinterpret_cast<uint8_t*>(sel + 0x29);
        const int8_t* tab = reinterpret_cast<const int8_t*>(s29 == 4 ? 0x140A6C0C0 : 0x140A6C100);
        const int e = tab[ch];
        if (e < 0) return false;
        const int off = int(uint32_t((e & 0xF8) * 4 - 0xBE20) << 12) + s94;
        const uint8_t* sheet = reinterpret_cast<const uint8_t*>(ram + intptr_t(off));
        uint16_t strip[32 * 256];   // rows bottom-up as stored
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 32; x++)
                memcpy(&strip[y * 32 + x], sheet + size_t(Twiddle(uint32_t((e & 7) * 32 + x), uint32_t(y))) * 2, 2);
        // The lettering runs bottom to top (glyph tops to the left, x = 1); "ABYSS" ends at display row ~88. The digit
        // goes after it: display rows (yEnd - w .. yEnd - 1), with the letters' cyan outline (2 px) around white.
        const int yEnd = 81, xTop = 1;
        auto cov = [&](int dx, int dy) -> int {   // digit coverage at display (dx, dy)
            const int gy = dx - xTop, gx = yEnd - 1 - dy;
            if (gx < 0 || gx >= dg.w || gy < 0 || gy >= dg.h) return 0;
            return dg.a[size_t(gy) * dg.w + gx];
        };
        auto put = [&](int dx, int dy, int r, int g, int b, int a) {
            uint16_t& px = strip[(255 - dy) * 32 + dx];
            const int pr = (px >> 11) * 255 / 31, pg = ((px >> 5) & 63) * 255 / 63, pb = (px & 31) * 255 / 31;
            const int nr = pr + (r - pr) * a / 255, ng = pg + (g - pg) * a / 255, nb = pb + (b - pb) * a / 255;
            px = uint16_t((nr * 31 / 255) << 11 | (ng * 63 / 255) << 5 | (nb * 31 / 255));
        };
        for (int dy = yEnd - dg.w - 3; dy < yEnd + 3; dy++)
            for (int dx = 0; dx < 32; dx++) {
                if (dy < 0 || dy > 255) continue;
                int glow = 0;
                for (int oy = -2; oy <= 2; oy++)
                    for (int ox = -2; ox <= 2; ox++)
                        if (ox * ox + oy * oy <= 5) glow = (std::max)(glow, cov(dx + ox, dy + oy));
                if (glow) put(dx, dy, 0, 214, 255, glow);
                if (int c = cov(dx, dy)) put(dx, dy, 255, 255, 255, c);
            }
        uint8_t* stg = reinterpret_cast<uint8_t*>(ram + 0xDB0000 + size_t(side) * 0x20000);
        bool changed = false;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 32; x++) {
                uint8_t* d = stg + size_t(Twiddle(uint32_t(x), uint32_t(y))) * 2;
                if (memcmp(d, &strip[y * 32 + x], 2)) { memcpy(d, &strip[y * 32 + x], 2); changed = true; }
            }
        return changed;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}  // namespace

bool BossName(int side, int ch) {
    if (!IsBoss(ch) || side < 0 || side > 1) return false;
    return WriteBossName(side, ch, DigitMask(ch - 0x18 + 1));
}

bool BossStrip(int side, int pick, int ch) {
    auto card = BossCard(ch);
    if (!card || side < 0 || side > 1 || pick < 0 || pick > 2) return false;
    return WriteStrip(side, pick, card.get());
}

bool WinnerRgba(int rec, std::vector<uint32_t>* out) {
    uintptr_t st = StatePtr();
    if (!st || rec < 0 || rec > 5) return false;
    int ch = RecChar(st, rec);
    if (ch < 0 || ch > 0x3A) return false;
    return WinnerRgbaFor(ch, skins::AssignedSkinName(rec, ch), out);
}

bool WinnerRgbaFor(int ch, const std::string& skin, std::vector<uint32_t>* out) {
    if (ch < 0 || ch > 0x3A) return false;
    out->assign(256 * 256, 0);
    // The skin's own winner art ("PART" RGBA rows top-down).
    std::string file = skin.empty() ? std::string() : sndrep::SkinFileName(skin);
    if (!file.empty()) {
        wchar_t tail[64];
        swprintf_s(tail, L"\\%02X\\art\\", ch);
        std::wstring path = g_dir + tail + std::wstring(file.begin(), file.end()) + L"\\winner.bin";
        FILE* f = nullptr;
        if (!_wfopen_s(&f, path.c_str(), L"rb") && f) {
            std::vector<uint8_t> b(8 + 256 * 256 * 4);
            size_t got = fread(b.data(), 1, b.size(), f);
            fclose(f);
            if (got == b.size() && memcmp(b.data(), "PART", 4) == 0) {
                for (int y = 0; y < 256; y++)
                    memcpy(&(*out)[size_t(255 - y) * 256], &b[8 + size_t(y) * 256 * 4], 256 * 4);
                return true;
            }
        }
    }
    if (IsBoss(ch)) {
        // Abyss: the mod's default art (<paletteDir>\<CH>\art\_default\winner.bin, e.g. Abyss 3's from
        // src\party\art via tools\bosswinner.py), else its VERSUS art, zoom 2 (the game's winner file is Ryu's).
        wchar_t tail[64];
        swprintf_s(tail, L"\\%02X\\art\\_default\\winner.bin", ch);
        FILE* f = nullptr;
        if (!g_dir.empty() && !_wfopen_s(&f, (g_dir + tail).c_str(), L"rb") && f) {
            std::vector<uint8_t> b(8 + 256 * 256 * 4);
            size_t got = fread(b.data(), 1, b.size(), f);
            fclose(f);
            if (got == b.size() && memcmp(b.data(), "PART", 4) == 0) {
                for (int y = 0; y < 256; y++)
                    memcpy(&(*out)[size_t(255 - y) * 256], &b[8 + size_t(y) * 256 * 4], 256 * 4);
                return true;
            }
        }
        const auto& h = BossHex(ch);
        if (h.empty()) return false;
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++) (*out)[size_t(y) * 256 + x] = BossSample(h, (x + 0.5f) / 2.f, (y + 0.5f) / 2.f);
        return true;
    }
    // The game's: twiddled ARGB4444, texture rows bottom-up.
    const std::vector<uint8_t>& o = Original(ch, kWinner);
    if (o.size() < 256 * 256 * 2) return false;
    for (uint32_t y = 0; y < 256; y++)
        for (uint32_t x = 0; x < 256; x++) {
            uint16_t v;
            memcpy(&v, &o[size_t(Twiddle(x, y)) * 2], 2);
            uint32_t a = ((v >> 12) & 15) * 17, r = ((v >> 8) & 15) * 17, g = ((v >> 4) & 15) * 17, b = (v & 15) * 17;
            (*out)[size_t(y) * 256 + x] = r | g << 8 | b << 16 | a << 24;
        }
    return true;
}

std::string BannerSignature() {
    uintptr_t st = StatePtr();
    if (!st) return {};
    LONG gen = g_gen;
    if (gen != g_haveGen) { g_imgs.clear(); g_haveGen = gen; }
    std::string sig = std::to_string(gen);
    for (int rec = 0; rec < 6; rec++) {
        int ch = RecChar(st, rec);
        sig += "|" + std::to_string(ch);
        if (ch >= 0 && ch <= 0x3A && ArtFor(rec, ch, kCard)) sig += "+" + skins::AssignedSkinName(rec, ch);
    }
    return sig;
}

namespace {
std::vector<uint32_t> g_winArt[3];
bool g_winArtOn = false;
void Pack4444(const std::vector<uint32_t>& rgba, std::vector<uint8_t>* data) {   // RGBA rows bottom-up -> the engine's twiddled 4-4-4-4
    data->assign(256 * 256 * 2, 0);
    for (uint32_t y = 0; y < 256; y++)
        for (uint32_t x = 0; x < 256; x++) {
            uint32_t c = rgba[size_t(y) * 256 + x];
            uint16_t v = uint16_t(((c >> 28) << 12) | (((c >> 4) & 15) << 8) | (((c >> 12) & 15) << 4) | ((c >> 20) & 15));
            memcpy(&(*data)[size_t(Twiddle(x, y)) * 2], &v, 2);
        }
}
}  // namespace
void SetWinnerArt(const std::vector<uint32_t>* art3) {
    g_winArtOn = art3 && art3[0].size() == 256 * 256;
    for (int k = 0; k < 3; k++) if (g_winArtOn) g_winArt[k] = art3[k]; else g_winArt[k].clear();
}

bool Replace(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const uint8_t* src, std::vector<uint8_t>* data, uint32_t* outFmt) {
    if ((id == 0x810 || id == 0x811) && w == 256 && h == 256 && fmt == 0x101 && src && !g_dir.empty() && FromBannerStaging(id, src)) {
        LONG gen = g_gen;
        if (gen != g_haveGen) { g_imgs.clear(); g_haveGen = gen; }
        if (!ReplaceBanner(id, src, data)) return false;
        *outFmt = fmt;
        return true;
    }
    int kind = KindOf(id, w, h, fmt);
    if (kind < 0 || !src || g_dir.empty()) return false;
    LONG gen = g_gen;
    if (gen != g_haveGen) { g_imgs.clear(); g_haveGen = gen; }
    if (kind == kWinner && g_winArtOn && g_winArt[id - 0x81D].size() == 256 * 256) {
        Pack4444(g_winArt[id - 0x81D], data);
        *outFmt = 0x100 | kPixFmt[kind];
        Logf("artrep: tex 0x%03X (winner) <- the tournament champion's portrait", id);
        return true;
    }
    uintptr_t st = StatePtr();
    if (!st) return false;
    // Which fighter's art is this: compare with the originals of the six characters in the block.
    int rec = -1, ch = -1;
    for (int r = 0; r < 6 && rec < 0; r++) {
        int c = RecChar(st, r);
        if (c < 0 || c > 0x3A) continue;
        const std::vector<uint8_t>& o = Original(c, kind);
        if (o.empty() || !SameBytes(o.data(), src, o.size())) continue;
        // A mirror match (same character on both sides): the VERSUS hexagons are per side (0x812 + side*3).
        if (kind == kVersus && (r % 2) != int((id - 0x812) / 3)) {
            bool otherSide = false;
            for (int r2 = r + 1; r2 < 6; r2++)
                if (RecChar(st, r2) == c && (r2 % 2) == int((id - 0x812) / 3)) otherSide = true;
            if (otherSide) continue;
        }
        rec = r; ch = c;
    }
    // Abyss 2 / 3 life-bar icons (TheSplitScreenGuy 2026-12-14): all three forms share one icon original, so the content match
    // above can't tell them apart; the HUD setup (FUN_14060D560) fills tex 0xC9A + side*3 + pick (slot table
    // 0x140A6AAC8 = 00 03 01 04 02 05, measured), so the id names the fighter.
    if (kind == kIcon && IsBoss(ch) && g_bossArt && id >= 0xC9A && id <= 0xC9F) {
        const int slot = int(id - 0xC9A), r = slot / 3 + (slot % 3) * 2, c = RecChar(st, r);
        if (auto ic = BossSpriteIcon(c)) {
            *data = *ic;
            *outFmt = 0x100 | kPixFmt[kind];
            Logf("artrep: tex 0x%03X (icon) <- Abyss %d sprite face (record %d)", id, c - 0x17, r);
            return true;
        }
    }
    // Abyss 2 / 3 VERSUS hexagons: tex 0x812 + side*3 + pick names the fighter (the forms share one original).
    if (kind == kVersus && IsBoss(ch) && g_bossArt) {
        const int slot = int(id - 0x812), r = slot / 3 + (slot % 3) * 2, c = RecChar(st, r);
        if (auto vh = BossVersus(c, slot / 3 == 0)) {
            *data = *vh;
            *outFmt = 0x100 | kPixFmt[kind];
            Logf("artrep: tex 0x%03X (versus) <- Abyss %d winner art (record %d)", id, c - 0x17, r);
            return true;
        }
    }
    if (rec < 0) return false;
    // Winner portraits of an Abyss team: the forms share one original (Ryu's file), so the match above always finds
    // the first form; tex 0x81D + pick names the winner's pick (TheSplitScreenGuy 2026-12-14: each form showed Abyss 1's art).
    // Ryu shares that original too, so a Ryu on the team is resolved the same way.
    // The textures follow the team order at the win (+0x569: 0 = point), not the picks (seen: Abyss 3 tagged in as
    // point, its partners showed the wrong forms).
    if (kind == kWinner && (IsBoss(ch) || ch == 0) && g_bossArt) {
        const int want = int(id - 0x81D);
        for (int k = 0; k < 3; k++) {
            const int r = (rec & 1) + k * 2;
            uint8_t ord = 0xFF;
            SafeCopy(&ord, reinterpret_cast<const void*>(st + game::kCharRecBase + size_t(r) * game::kSideBlockStride + 0x569), 1);
            const int c = RecChar(st, r);
            if (ord == want && (IsBoss(c) || c == 0)) { rec = r; ch = c; break; }
        }
    }
    std::string skin = skins::AssignedSkinName(rec, ch);
    if (kind == kWinner && IsBoss(ch) && g_bossArt) {   // Abyss: its own art instead of the Ryu portrait the game loads
        std::vector<uint32_t> rgba;
        if (!WinnerRgbaFor(ch, skin, &rgba) || rgba.size() != 256 * 256) return false;
        data->assign(256 * 256 * 2, 0);
        for (uint32_t y = 0; y < 256; y++)
            for (uint32_t x = 0; x < 256; x++) {
                uint32_t c = rgba[size_t(y) * 256 + x];
                uint16_t v = uint16_t(((c >> 28) << 12) | (((c >> 4) & 15) << 8) | (((c >> 12) & 15) << 4) | ((c >> 20) & 15));
                memcpy(&(*data)[size_t(Twiddle(x, y)) * 2], &v, 2);
            }
        *outFmt = 0x100 | kPixFmt[kind];
        Logf("artrep: tex 0x%03X (winner) <- Abyss art (char 0x%02X, record %d)", id, ch, rec);
        return true;
    }
    if (skin.empty()) return false;
    std::string file = sndrep::SkinFileName(skin);
    if (file.empty()) return false;
    wchar_t tail[64];
    swprintf_s(tail, L"\\%02X\\art\\", ch);
    std::wstring path = g_dir + tail + std::wstring(file.begin(), file.end()) + L"\\";
    std::string kn = kName[kind];
    path += std::wstring(kn.begin(), kn.end()) + L".bin";
    auto img = LoadArt(path, kind);
    if (!img || img->empty()) return false;
    *data = *img;
    *outFmt = 0x100 | kPixFmt[kind];   // twiddled, same colour format
    static int logged = 0;
    if (logged++ < 40) Logf("artrep: tex 0x%03X (%s) <- skin %s of char 0x%02X (record %d)", id, kName[kind], skin.c_str(), ch, rec);
    return true;
}

}  // namespace artrep
