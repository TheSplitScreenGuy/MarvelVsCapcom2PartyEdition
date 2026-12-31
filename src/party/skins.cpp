#include "skins.h"
#include "animedit.h"
#include "boxedit.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <vector>
#include "fxcolors.h"
#include "game.h"
#include "sprdata.h"

namespace skins {
namespace {

std::wstring g_dir;
volatile LONG g_want[0x3B];      // bumped by Invalidate (server thread)
LONG g_have[0x3B];               // generation loaded (game thread); -1 = never
bool g_haveInit = false;
std::vector<Palette> g_pals[0x3B];
volatile LONG g_gen = 0;

struct Assignment { int ch = -1, c = 0; };
Assignment g_assign[6];

// Edited graphics blocks per character / custom palette (built on first use). Blocks handed to the game
// are never freed (a fighter may still point at one): replaced ones move to g_retired.
struct Block { bool built = false; std::unique_ptr<sprdata::SkinData> data; };
std::vector<Block> g_blocks[0x3B];
std::vector<std::unique_ptr<sprdata::SkinData>> g_retired;
std::set<uintptr_t> g_ours;   // every graphics / frame block address ever given to the game
void (*g_log)(const char*) = nullptr;

constexpr uintptr_t kStatePtr = 0x142EDF560;
constexpr size_t kPalSlots = 0x1040, kPalSlotSize = 0x38, kPalSlotColors = 0x18, kPalSlotFlags = 8;
constexpr size_t kRecPalBank = 0x172;

bool ReadFileA(const std::wstring& path, std::string* out) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return false;
    char buf[4096];
    size_t n;
    out->clear();
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && out->size() < 8 * 1024 * 1024) out->append(buf, n);
    fclose(f);
    return true;
}

// Minimal reader for the editor's JSON: "name", "base", "created", "colors" (8 arrays of 16 numbers).
bool Parse(const std::string& s, Palette* p, double* created) {
    if (s.find("\"kind\":\"palette\"") == std::string::npos && s.find("\"colors\"") == std::string::npos) return false;
    size_t k = s.find("\"name\"");
    if (k != std::string::npos) {
        size_t q = s.find('"', s.find(':', k) + 1);
        size_t e = q == std::string::npos ? q : s.find('"', q + 1);
        if (e != std::string::npos) p->name = s.substr(q + 1, e - q - 1);
    }
    k = s.find("\"base\"");
    p->base = k == std::string::npos ? 0 : atoi(s.c_str() + s.find(':', k) + 1);
    if (p->base < 0 || p->base >= kBuiltIn) p->base = 0;
    k = s.find("\"created\"");
    *created = k == std::string::npos ? 0 : atof(s.c_str() + s.find(':', k) + 1);
    // "hyperBg": "game" | "player" | "color" | "none" (absent / "setting" = the Game settings choice)
    k = s.find("\"hyperBg\"");
    if (k != std::string::npos) {
        size_t q = s.find('"', s.find(':', k) + 1);
        size_t e = q == std::string::npos ? q : s.find('"', q + 1);
        std::string v = e == std::string::npos ? "" : s.substr(q + 1, e - q - 1);
        p->hyperBg = v == "game" ? 0 : v == "player" ? 1 : v == "color" ? 2 : v == "none" ? 3 : -1;
    }
    k = s.find("\"hyperColor\"");
    if (k != std::string::npos) {
        size_t q = s.find('#', k);
        if (q != std::string::npos && q < k + 24) p->hyperColor = uint32_t(strtoul(s.c_str() + q + 1, nullptr, 16)) & 0xFFFFFF;
    }
    k = s.find("\"armorColor\"");
    if (k != std::string::npos) {
        size_t q = s.find('#', k);
        if (q != std::string::npos && q < k + 24) { p->armorColor = uint32_t(strtoul(s.c_str() + q + 1, nullptr, 16)) & 0xFFFFFF; p->hasArmor = true; }
    }
    k = s.find("\"steady\"");
    if (k != std::string::npos) {   // "steady": true
        size_t v = s.find(':', k) + 1;
        while (v < s.size() && s[v] == ' ') v++;
        p->steady = s.compare(v, 4, "true") == 0;
    }
    k = s.find("\"fx\":");   // "fx": [8 numbers] = effect-colour masks per palette (fxcolors.h)
    if (k != std::string::npos) {
        size_t lb = s.find('[', k), rb = lb == std::string::npos ? lb : s.find(']', lb);
        int n = 0;
        for (size_t j = lb + 1; rb != std::string::npos && j < rb && n < 8; j++) {
            if (s[j] >= '0' && s[j] <= '9') {
                char* end = nullptr;
                p->fx[n++] = uint16_t(strtoul(s.c_str() + j, &end, 10) & 0xFFFE);
                j = size_t(end - s.c_str()) - 1;
            }
        }
        p->hasFx = n == 8;
    }
    k = s.find("\"colors\"");
    if (k == std::string::npos) return false;
    size_t i = s.find('[', k);
    if (i == std::string::npos) return false;
    int n = 0;
    for (i++; i < s.size() && n < 128; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            char* end = nullptr;
            unsigned long v = strtoul(s.c_str() + i, &end, 10);
            p->colors[n / 16][n % 16] = static_cast<uint16_t>(v);
            n++;
            i = size_t(end - s.c_str()) - 1;
        }
    }
    if (n != 128) return false;
    // "edits": {"<graphics index>": [x, y, colour, ...], ...}
    k = s.find("\"edits\"");
    if (k != std::string::npos) {
        size_t open = s.find('{', k);
        size_t pos = open == std::string::npos ? s.size() : open + 1;
        while (pos < s.size()) {
            size_t q = s.find_first_of("\"}", pos);
            if (q == std::string::npos || s[q] == '}') break;
            sprdata::PieceEdit e;
            e.gi = atoi(s.c_str() + q + 1);
            size_t lb = s.find('[', q), rb = lb == std::string::npos ? lb : s.find(']', lb);
            if (rb == std::string::npos) break;
            for (size_t j = lb + 1; j < rb; j++) {
                if (s[j] >= '0' && s[j] <= '9') {
                    char* end = nullptr;
                    e.xyc.push_back(int(strtol(s.c_str() + j, &end, 10)));
                    j = size_t(end - s.c_str()) - 1;
                }
            }
            if (e.xyc.size() >= 3) p->edits.push_back(std::move(e));
            pos = rb + 1;
        }
    }
    // "redraws": {"<frame>": {"on": true, "x0": .., "y0": .., "w": .., "h": .., "rle": [count, value, ...], "keep": [x, y, w, h, ...]}, ...}
    // ("keep" after "rle": keep-direction boxes, sprdata.h; mods from before 2026-12-24 read the first list only)
    k = s.find("\"redraws\"");
    if (k != std::string::npos) {
        size_t open = s.find('{', k);
        size_t pos = open == std::string::npos ? s.size() : open + 1;
        auto num = [&](size_t from, size_t to, const char* key, long def) {
            size_t q = s.find(key, from);
            if (q == std::string::npos || q > to) return def;
            return strtol(s.c_str() + s.find(':', q) + 1, nullptr, 10);
        };
        while (pos < s.size()) {
            size_t q = s.find_first_of("\"}", pos);
            if (q == std::string::npos || s[q] == '}') break;
            int frame = atoi(s.c_str() + q + 1);
            size_t ob = s.find('{', q), cb = ob == std::string::npos ? ob : s.find('}', ob);
            if (cb == std::string::npos) break;
            size_t onPos = s.find("\"on\"", ob);
            bool on = onPos != std::string::npos && onPos < cb && s.compare(s.find(':', onPos) + 1, 4, "true") == 0;
            sprdata::FrameRedraw r;
            r.frame = frame;
            r.x0 = int(num(ob, cb, "\"x0\"", 0)); r.y0 = int(num(ob, cb, "\"y0\"", 0));
            r.w = int(num(ob, cb, "\"w\"", 0)); r.h = int(num(ob, cb, "\"h\"", 0));
            size_t lb = s.find('[', ob), rb = lb == std::string::npos ? lb : s.find(']', lb);
            if (on && r.w > 0 && r.h > 0 && size_t(r.w) * r.h <= 1024u * 1024u && rb != std::string::npos && rb < cb) {
                r.px.assign(size_t(r.w) * r.h, 0);
                size_t o = 0;
                long cnt = -1;
                for (size_t j = lb + 1; j < rb; j++) {
                    if (s[j] >= '0' && s[j] <= '9') {
                        char* end = nullptr;
                        long v = strtol(s.c_str() + j, &end, 10);
                        j = size_t(end - s.c_str()) - 1;
                        if (cnt < 0) { cnt = v; continue; }
                        for (long c = 0; c < cnt && o < r.px.size(); c++) r.px[o++] = uint16_t(v);
                        cnt = -1;
                    }
                }
                size_t kp = s.find("\"keep\"", rb);
                if (kp != std::string::npos && kp < cb) {
                    size_t kl = s.find('[', kp), kr = kl == std::string::npos ? kl : s.find(']', kl);
                    for (size_t j = kl == std::string::npos ? cb : kl + 1; j < kr && kr < cb && r.keep.size() < 64; j++) {
                        if (s[j] == '-' || (s[j] >= '0' && s[j] <= '9')) {
                            char* end = nullptr;
                            r.keep.push_back(int(strtol(s.c_str() + j, &end, 10)));
                            j = size_t(end - s.c_str()) - 1;
                        }
                    }
                }
                p->redraws.push_back(std::move(r));
            }
            pos = cb + 1;
        }
    }
    return true;
}

// ---- Random palette (the editor's randomPalette(), ported): colours grouped into families by hue (30Â° bins, the same
// family in every palette row) get a random new hue each + a saturation factor; lightness is kept, so every row's
// dark-to-light order (the shading) stays. Outlines (very dark), near-white highlights and skin tones stay; greys are
// tinted half the time. Only the fighter's own colours (clear bits of the effect-colour masks).
bool g_rndPal = true;
constexpr const char* kRandomName = "RANDOM COLOURS";
uint32_t g_rng = 0;
float Rnd01() {
    if (!g_rng) g_rng = uint32_t(GetTickCount64()) | 1u;
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return float(g_rng & 0xFFFFFF) / float(0x1000000);
}
void ToHsl(float r, float g, float b, float* h, float* s, float* l) {
    float mx = (std::max)({r, g, b}), mn = (std::min)({r, g, b});
    *l = (mx + mn) / 2; *h = 0; *s = 0;
    if (mx == mn) return;
    float d = mx - mn;
    *s = *l > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
    *h = mx == r ? (g - b) / d + (g < b ? 6.f : 0.f) : mx == g ? (b - r) / d + 2 : (r - g) / d + 4;
    *h *= 60;
}
void FromHsl(float h, float s, float l, float out[3]) {
    h = fmodf(fmodf(h, 360.f) + 360.f, 360.f) / 360.f;
    if (s <= 0) { out[0] = out[1] = out[2] = l; return; }
    float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    auto f = [&](float t) { t = fmodf(t + 1.f, 1.f); return t < 1.f / 6 ? p + (q - p) * 6 * t : t < 0.5f ? q : t < 2.f / 3 ? p + (q - p) * (2.f / 3 - t) * 6 : p; };
    out[0] = f(h + 1.f / 3); out[1] = f(h); out[2] = f(h - 1.f / 3);
}
void Generate(int ch, Palette* p) {
    p->base = 0;
    uint16_t fx[8];
    if (!fxcolors::Masks(ch, fx)) { fx[0] = 0; for (int i = 1; i < 8; i++) fx[i] = 0xFFFE; }   // (no map: palette 0 = body)
    struct Fam { bool set = false; float h = 0, k = 1; bool tint = false; float s = 0; } fam[13];   // 12 hue bins + grey
    for (int i = 0; i < 8; i++) {
        uint16_t src[16];
        if (!sprdata::GetPaletteRaw(ch, i, src)) { memset(p->colors[i], 0, 32); continue; }
        for (int c = 0; c < 16; c++) {
            uint16_t v = src[c];
            p->colors[i][c] = v;
            if (c == 0 || ((fx[i] >> c) & 1)) continue;
            float h, s, l;
            ToHsl(((v >> 8) & 15) / 15.f, ((v >> 4) & 15) / 15.f, (v & 15) / 15.f, &h, &s, &l);
            if (l < 0.1f || l > 0.95f) continue;                                         // outlines, highlights
            if (h >= 15 && h <= 45 && s >= 0.2f && l >= 0.4f && l <= 0.9f) continue;     // skin
            if (s < 0.12f) {
                Fam& g = fam[12];
                if (!g.set) { g.set = true; g.tint = Rnd01() < 0.5f; g.h = Rnd01() * 360; g.s = 0.15f + Rnd01() * 0.35f; }
                if (!g.tint) continue;
                h = g.h; s = g.s;
            } else {
                int bin = int(fmodf(h + 15, 360.f) / 30) % 12;
                Fam& f = fam[bin];
                if (!f.set) { f.set = true; f.h = Rnd01() * 360; f.k = 0.6f + Rnd01() * 0.75f; }
                h = f.h + (h - bin * 30); s = (std::min)(1.f, s * f.k);
            }
            float rgb[3];
            FromHsl(h, s, l, rgb);
            auto q = [](float x) { int n = int(x * 15 + 0.5f); return uint16_t(n < 0 ? 0 : n > 15 ? 15 : n); };
            p->colors[i][c] = uint16_t((v & 0xF000) | q(rgb[0]) << 8 | q(rgb[1]) << 4 | q(rgb[2]));
        }
    }
}

// The palettes in dir (oldest "created" first), at most max.
void LoadDir(const std::wstring& dir, size_t max, bool named, std::vector<Palette>* out) {
    std::vector<std::pair<double, Palette>> list;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.json").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::string text;
            Palette p;
            double created = 0;
            if (ReadFileA(dir + L"\\" + fd.cFileName, &text) && Parse(text, &p, &created)) { p.named = named; list.push_back({created, p}); }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (size_t i = 0; i < list.size() && i < max; i++) out->push_back(std::move(list[i].second));
}

void Load(int ch) {
    wchar_t sub[8];
    swprintf_s(sub, L"\\%02X", ch);
    for (auto& b : g_blocks[ch]) if (b.data) g_retired.push_back(std::move(b.data));
    g_blocks[ch].clear();
    g_pals[ch].clear();
    // First (TheSplitScreenGuy 2026-12-16: "move the random palette option closer to the top"): the generated "RANDOM COLOURS"
    // skin, right after the built-in sets, so it doesn't sit below 30 own skins + 30 named palettes.
    if (g_rndPal) {
        Palette r;
        r.name = kRandomName;
        r.generated = true;
        Generate(ch, &r);
        g_pals[ch].push_back(std::move(r));
    }
    LoadDir(g_dir + sub, size_t(kMax), false, &g_pals[ch]);                // the player's own skins
    LoadDir(g_dir + L"\\named" + sub, size_t(kMaxNamed), true, &g_pals[ch]); // then the named palettes
}

void Ensure(int ch) {
    if (!g_haveInit) { for (auto& v : g_have) v = -1; g_haveInit = true; }
    LONG want = g_want[ch];
    if (g_have[ch] == want) return;
    g_have[ch] = want;
    Load(ch);
    InterlockedIncrement(&g_gen);
}

bool CopyIn(uintptr_t slot, const uint16_t* colors) {
    __try {
        uint16_t* dst = reinterpret_cast<uint16_t*>(slot + kPalSlotColors);
        if (memcmp(dst, colors, 32) == 0) return false;
        memcpy(dst, colors, 32);
        int* flags = reinterpret_cast<int*>(slot + kPalSlotFlags);
        if (*flags == 0) *flags = 1;   // dirty -> copied to the working palette and uploaded
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SlotEquals(uintptr_t slot, const uint16_t* colors) {
    __try {
        return memcmp(reinterpret_cast<const void*>(slot + kPalSlotColors), colors, 32) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool SlotRead(uintptr_t slot, uint16_t out[16]) {
    __try {
        memcpy(out, reinterpret_cast<const void*>(slot + kPalSlotColors), 32);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// A palette flash: colours 1..14 all one colour (Iceman's white flash).
bool Flash(const uint16_t slot[16]) {
    for (int c = 2; c < 15; c++) if ((slot[c] & 0xFFF) != (slot[1] & 0xFFF)) return false;
    return true;
}

// Palette shimmer (TheSplitScreenGuy 2026-12-16: Iceman's and Silver Samurai's bodies shimmer back to their own colours with a skin
// on). The game animates their shine by copying OTHER colours of the same built-in palette into some entries (logged:
// Iceman's colours 9-10 become colour 11 as a light sweep; Silver Samurai's 12-15 become 7-10), so the slot no longer
// equals the built-in set and the skin was left out for those frames. When most entries still hold their own built-in
// colour and every other one is a copy of some built-in colour, the skin's colours are copied the same way. Flashes
// (all white, all one colour) keep few of their own colours and are left alone. False = not such a slot.
//
// 2026-12-19 (TheSplitScreenGuy: Colossus and Shuma-Gorath do it too) - widened into AnimSkin. Their palette files hold the
// animation palettes the game loads (sprdata::FindTablePalette; logged from the data, mvc2spr palette dump):
//   - Shuma-Gorath set 0: table palettes 64-68 fade colours 9-15 of palette 1 into colours 2-8 (5 steps), 69-73 fade
//     palette 0's colours 2-8 the other way (his stone / body fade) - in-between colours exist nowhere else.
//   - Colossus set 0: 62-70 = a shine sweep (other entries' colours copied in, like Iceman; 62 also nudges colour 7
//     F146 -> F136), 56-61 / 74-79 = darker metal with a bright band (his armour glow), 71-72 outline -> light,
//     73 all white. Every colour set has its own run (set 1: 87-98 ...).
// So each changed colour is matched as: a copy of a built-in colour (any of the set's 8 palettes) -> the skin's
// colour there; a fade from its own colour towards a built-in colour -> the same fade between the skin's two
// colours; else a shift -> the skin's colour moved the same way (darker / lighter per channel). Accepted when
// copies / fades explain every colour and at least 4 keep their own, or when the slot is one of the character's
// own table palettes (beyond the 48 built-in) sharing a coloured (non-grey) colour with the set. Flashes (all one
// colour) are left alone. Colours the skin doesn't change come out exactly as the game wrote them (or the skin's
// colour where the game copied one in).
//
// 2026-12-26 (TheSplitScreenGuy: Cyclops' super glow flips a skin back to his own colours). His palette file (mvc2spr dump,
// table 48-147): 136 + set * 2 = the body a little darker, 137 + set * 2 = the body lit red by the blast (blue suit ->
// magenta), which a super flickers between; 88 + set * 8 .. +7 = an 8-step fade to dark (56-71 / 77-80 = older copies
// for sets 0-1). The darker step happened to share a colour with the set and was accepted, the lit step and half the
// fade steps did not, so the skin flickered with the game's own colours. In every character's file the table
// palettes 48-55 are the same eight hit looks (orange / yellow, blue / light blue, violet, pink, hand-fitted per
// character), and the character's own animation palettes start at 56 (kFirstOwnAnim). So: a slot that is a table palette
// from 56 on is the character's animation and is accepted as it is (mostly shifts: the skin's colours lighter / darker by
// the same brightness, so a skin gets the flicker without the red tint); 48-55 keep the old shared-colour test.
namespace {
constexpr int kFirstOwnAnim = sprdata::kColorSets * 8 + 8;   // table palettes: 48 built-in, 8 hit looks, then the character's own
int Ch4(uint16_t v, int s) { return (v >> s) & 0xF; }
bool Grey(uint16_t v) { return Ch4(v, 8) == Ch4(v, 4) && Ch4(v, 4) == Ch4(v, 0); }
float Lum(uint16_t v) { return 0.3f * Ch4(v, 8) + 0.59f * Ch4(v, 4) + 0.11f * Ch4(v, 0); }
// Skin colour s made darker / lighter the way the game moved built-in colour b to g (brightness ratio).
uint16_t ShiftLum(uint16_t s, uint16_t b, uint16_t g) {
    float lb = Lum(b), lg = Lum(g);
    uint16_t v = uint16_t(s & 0xF000);
    for (int sh = 0; sh <= 8; sh += 4) {
        float x = float(Ch4(s, sh));
        if (lg < lb) x = lb > 0 ? x * lg / lb : 0;
        else if (lg > lb) x = lb < 15 ? x + (15 - x) * (lg - lb) / (15 - lb) : 15;
        int n = int(std::lround(x));
        v |= uint16_t((n < 0 ? 0 : n > 15 ? 15 : n) << sh);
    }
    return v;
}
}  // namespace

struct AnimStats { int own = 0, copied = 0, faded = 0, shifted = 0; };

// True the first time an animation kind is seen (log once; at most 400 kinds).
bool FirstAnim(uint64_t key) {
    static std::set<uint64_t> seen;
    return seen.size() < 400 && seen.insert(key).second;
}

bool AnimSkin(int ch, int i, const uint16_t slot[16], const uint16_t builtIn[8][16], const uint16_t skin[8][16],
              uint16_t out[16], AnimStats* st, int* tableIdx) {
    AnimStats s;
    out[0] = slot[0];
    const uint16_t* bi = builtIn[i];
    auto Recol = [&](int j, int k) { return skin[j][k] != builtIn[j][k]; };
    for (int c = 1; c < 16; c++) {
        uint16_t g = slot[c];
        if (g == bi[c]) { out[c] = skin[i][c]; s.own++; continue; }
        // Targets must match this colour's kind: recoloured by the skin (body) or not (effects). Else a recoloured
        // colour could fade towards an effect colour the skin keeps (orange in an ice-blue Colossus).
        bool mine = Recol(i, c);
        // a copy of a built-in colour: this palette first
        int fj = -1, fk = -1;
        for (int jj = 0; jj < 8 && fj < 0; jj++) {
            int j = jj == 0 ? i : (jj <= i ? jj - 1 : jj);
            for (int k = 1; k < 16; k++) if (builtIn[j][k] == g && (!mine || Recol(j, k))) { fj = j; fk = k; break; }
        }
        if (fj >= 0) { out[c] = skin[fj][fk]; s.copied++; continue; }
        // a colour the skin keeps: exactly what the game wrote
        if (!mine) { out[c] = g; s.copied++; continue; }
        // a fade from its own colour towards a built-in colour (least squares t, within half a step per channel)
        float bestErr = 0.6f, bestT = 0;
        for (int jj = 0; jj < 8; jj++) {
            int j = jj == 0 ? i : (jj <= i ? jj - 1 : jj);
            for (int k = 1; k < 16; k++) {
                uint16_t a = builtIn[j][k];
                if (!Recol(j, k)) continue;
                int dA[3], dG[3], n2 = 0, dot = 0;
                for (int q = 0; q < 3; q++) {
                    dA[q] = Ch4(a, 8 - q * 4) - Ch4(bi[c], 8 - q * 4);
                    dG[q] = Ch4(g, 8 - q * 4) - Ch4(bi[c], 8 - q * 4);
                    n2 += dA[q] * dA[q]; dot += dA[q] * dG[q];
                }
                if (n2 < 4) continue;
                float t = float(dot) / float(n2);
                if (t < 0.08f || t > 0.95f) continue;
                float err = 0;
                for (int q = 0; q < 3; q++) err = (std::max)(err, std::fabs(dA[q] * t - dG[q]));
                if (err < bestErr) { bestErr = err; bestT = t; fj = j; fk = k; }
            }
        }
        if (fj >= 0) {
            uint16_t s0 = skin[i][c], s1 = skin[fj][fk];
            uint16_t v = uint16_t(s0 & 0xF000);
            for (int q = 0; q < 3; q++) {
                int sh = 8 - q * 4;
                int x = int(std::lround(Ch4(s0, sh) + (Ch4(s1, sh) - Ch4(s0, sh)) * bestT));
                v |= uint16_t((x < 0 ? 0 : x > 15 ? 15 : x) << sh);
            }
            out[c] = v; s.faded++; continue;
        }
        // a shift: the skin's colour made darker / lighter as much as the game's (by brightness, so the skin keeps
        // its own hue: per channel, Colossus' gold-to-red armour glow turned an ice-blue skin red)
        out[c] = ShiftLum(skin[i][c], bi[c], g); s.shifted++;
    }
    if (st) *st = s;
    if (tableIdx) *tableIdx = -1;
    if (s.copied + s.faded + s.shifted == 0) return false;
    if (Flash(slot)) return false;
    if (s.shifted == 0 && s.own >= 4) return true;
    // one of the character's own animation palettes (not a built-in set) that shares a coloured colour with the set
    int t = sprdata::FindTablePalette(ch, slot, sprdata::kColorSets * 8);
    if (tableIdx) *tableIdx = t;
    if (t < 0) return false;
    if (t >= kFirstOwnAnim) return true;   // the character's own animation palette (Cyclops' glow / fade share no colour with the set)
    // (the caller logs which animations each character plays, once per kind)
    for (int c = 1; c < 16; c++) {
        if (Grey(slot[c])) continue;
        for (int j = 0; j < 8; j++)
            for (int k = 1; k < 16; k++) if (builtIn[j][k] == slot[c]) return true;
    }
    return false;
}
}  // namespace

void SetDir(const std::wstring& dir) { g_dir = dir; }

void Invalidate(int ch) {
    if (ch >= 0 && ch < 0x3B) InterlockedIncrement(&g_want[ch]);
}

int Count(int ch) {
    if (ch < 0 || ch >= 0x3B || g_dir.empty()) return 0;
    Ensure(ch);
    return int(g_pals[ch].size());
}

const Palette* Get(int ch, int i) {
    if (ch < 0 || ch >= 0x3B) return nullptr;
    Ensure(ch);
    return i >= 0 && i < int(g_pals[ch].size()) ? &g_pals[ch][size_t(i)] : nullptr;
}

int Generation() { return int(g_gen); }

void SetRandomPalette(bool on) {
    if (on == g_rndPal) return;
    g_rndPal = on;
    for (int ch = 0; ch < 0x3B; ch++) Invalidate(ch);
}

bool RandomPaletteSetting() { return g_rndPal; }

void Reroll(int ch) {
    if (ch < 0 || ch >= 0x3B) return;
    Ensure(ch);
    if (g_pals[ch].empty() || !g_pals[ch].front().generated) return;
    Generate(ch, &g_pals[ch].front());
    InterlockedIncrement(&g_gen);
}

bool IsGenerated(int ch, int c) {
    const Palette* p = c >= kBuiltIn ? Get(ch, c - kBuiltIn) : nullptr;
    return p && p->generated;
}

const sprdata::SkinData* Skin(int ch, int i) {
    const Palette* p = Get(ch, i);
    if (!p || (p->edits.empty() && p->redraws.empty())) return nullptr;
    auto& blocks = g_blocks[ch];
    if (blocks.size() < g_pals[ch].size()) blocks.resize(g_pals[ch].size());
    Block& b = blocks[size_t(i)];
    if (!b.built) {
        b.built = true;
        auto data = std::make_unique<sprdata::SkinData>();
        if (sprdata::BuildSkin(ch, p->edits, p->redraws, data.get(), g_log) && (data->editedPieces || data->redrawnFrames)) {
            g_ours.insert(reinterpret_cast<uintptr_t>(data->gfx.data()));
            if (!data->frm.empty()) g_ours.insert(reinterpret_cast<uintptr_t>(data->frm.data()));
            if (!data->frmLeft.empty()) g_ours.insert(reinterpret_cast<uintptr_t>(data->frmLeft.data()));
            if (!data->anm.empty()) g_ours.insert(reinterpret_cast<uintptr_t>(data->anm.data()));
            if (g_log) {
                char m[240];
                snprintf(m, sizeof(m), "skin %02X/%s: %d edited pieces, %d redrawn frames (%d new pieces; %zu pre-cached frames moved, %d steps)",
                         ch, p->name.c_str(), data->editedPieces, data->redrawnFrames, data->newPieces, data->moved.size(), data->movedSteps);
                g_log(m);
            }
            b.data = std::move(data);
        }
    }
    return b.data ? b.data.get() : nullptr;
}

void SetLog(void (*log)(const char*)) { g_log = log; }

namespace {
uintptr_t ReadPtr(uintptr_t a) {
    __try { return *reinterpret_cast<uintptr_t*>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void WritePtr(uintptr_t a, uintptr_t v) {
    __try { *reinterpret_cast<uintptr_t*>(a) = v; } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
int ReadU8(uintptr_t a) {
    __try { return *reinterpret_cast<uint8_t*>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
constexpr size_t kRecGfxTable = 0x1A8;      // graphics table pointer, read every frame by FUN_140612430
constexpr size_t kRecFrmTable = 0x1B0;      // frame table pointer
constexpr size_t kEffectLists = 0x2EDE8;    // + layer * 8: effect / projectile objects (next at +0x10)
// FUN_140612180(fighter, slot): builds the slot's pre-cached frames (0..n-1) from +0x1A8 / +0x1B0; the
// game runs it right after loading each fighter. Re-run after swapping in a skin so those frames use it.
using PrecacheFn = int(__fastcall*)(uintptr_t rec, int slot);
const PrecacheFn kPrecache = reinterpret_cast<PrecacheFn>(0x140612180);

int CallPrecache(uintptr_t rec, int slot) {
    __try { return kPrecache(rec, slot); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// Each fighter slot has its own loaded copy of its character's data (e.g. 0x11391020 for slot 0), so
// +0x1A8 / +0x1B0 point into that copy. The game's pointers per record are remembered so they can be
// restored, and effects / projectiles (which copy their owner's pointers) can be matched to their owner.
constexpr size_t kRecAnmBlock = 0x1C0;      // animation block pointer (scripts)
constexpr int kPtrs = 5;   // + box records +0x1C8 / shapes +0x1D0 (boxedit: edited hit / hurt boxes)
struct SlotPtrs { uintptr_t game[kPtrs], ours[kPtrs], precached[2]; };
SlotPtrs g_slot[6];
const size_t kPtrOfs[kPtrs] = {kRecGfxTable, kRecFrmTable, kRecAnmBlock, 0x1C8, 0x1D0};

// Changed animations (animedit) are built in for every fighter, the CPU's too, but never online.
bool AnimWanted(uintptr_t rec, int ch) {
    return rec && animedit::Has(ch) && ReadPtr(game::kSessionPtr) == 0;
}

// Skins with pixel edits / redrawn frames: fighters draw from the skin's blocks; so do their effects.
// Fighters without one get the game's pointers back. Matches only.
void ApplyGraphics(uintptr_t st) {
    for (int r = 0; r < 6; r++) {
        uintptr_t rec = st + game::kCharRecBase + size_t(r) * game::kSideBlockStride;
        int ch = ReadU8(rec + game::kRecCharId);
        const Assignment& a = g_assign[r];
        const sprdata::SkinData* skin = (ch >= 0 && ch < 0x3B && a.ch == ch && a.c >= kBuiltIn) ? Skin(ch, a.c - kBuiltIn) : nullptr;
        SlotPtrs& sp = g_slot[r];
        bool changed = false;
        // Keep-direction boxes: the frame table follows the way the fighter faces (+0x282 set = right).
        const bool turned = skin && !skin->frmLeft.empty() && ReadU8(rec + 0x282) == 0;
        for (int k = 0; k < kPtrs; k++) {
            uintptr_t cur = ReadPtr(rec + kPtrOfs[k]);
            if (cur && !g_ours.count(cur) && !boxedit::IsOurs(cur) && !animedit::IsOurs(cur)) sp.game[k] = cur;   // the game (re)loaded this slot
            const std::vector<uint8_t>* blk = skin && k < 3 ? (k == 0 ? &skin->gfx : k == 1 ? (turned ? &skin->frmLeft : &skin->frm) : &skin->anm) : nullptr;
            uintptr_t mine = blk && !blk->empty() ? reinterpret_cast<uintptr_t>(blk->data()) : 0;
            if (k >= 2 && boxedit::Has(ch)) {   // edited boxes: our record / shape tables, steps re-pointed in an anim copy
                const uint8_t* b = k == 3 ? boxedit::Records(ch) : k == 4 ? boxedit::Shapes(ch)
                                 : boxedit::Anim(ch, mine ? blk->data() : nullptr, mine ? blk->size() : 0);
                if (b) mine = reinterpret_cast<uintptr_t>(b);
            }
            bool animOnly = false;   // only the script block differs: pictures stay as they are
            if (k == 2 && animedit::Has(ch)) {
                const bool skinBlk = mine && blk && mine == reinterpret_cast<uintptr_t>(blk->data());
                const uintptr_t was = mine ? mine : sp.game[k];
                if (AnimWanted(rec, ch))
                    if (const uint8_t* b = animedit::Anim(ch, reinterpret_cast<const uint8_t*>(mine), skinBlk ? blk->size() : 0))
                        mine = reinterpret_cast<uintptr_t>(b);
                if (cur && mine != cur && animedit::InTail(cur, ReadPtr(rec + 0x198))) { sp.ours[k] = cur; continue; }   // mid-walk: later
                animOnly = cur == was || animedit::IsOurs(cur);
            }
            uintptr_t want = mine ? mine : sp.game[k];
            sp.ours[k] = mine;
            if (!want || !cur) continue;
            if (cur != want) {
                WritePtr(rec + kPtrOfs[k], want);
                // only turned round: the pre-cached frames are the same in both tables (redraws never replace them)
                if (k == 1 && skin && !skin->frmLeft.empty() && g_ours.count(cur) && g_ours.count(want) &&
                    (cur == uintptr_t(skin->frm.data()) || cur == uintptr_t(skin->frmLeft.data()))) { if (sp.precached[1] == cur) sp.precached[1] = want; continue; }
                if (animOnly) continue;
                changed = true;
                if (k == 3 && mine && g_log) {
                    char m[96];
                    snprintf(m, sizeof(m), "boxes: slot %d (char %02X) uses its edited hit / hurt boxes", r, ch);
                    g_log(m);
                }
            }
        }
        // Pre-cached frames were built from the game's data at load: rebuild them from what's in place now.
        uintptr_t g = ReadPtr(rec + kRecGfxTable), f = ReadPtr(rec + kRecFrmTable);
        if ((changed || sp.precached[0] != g || sp.precached[1] != f) && (sp.ours[0] || sp.ours[1] || sp.ours[2] || changed) &&
            sprdata::PrecachedFrames(ch) > 0) {
            int bytes = CallPrecache(rec, r);
            if (g_log) {
                char m[160];
                snprintf(m, sizeof(m), "skin: rebuilt pre-cached frames of slot %d (char %02X, %d bytes)", r, ch, bytes);
                g_log(m);
            }
        }
        sp.precached[0] = g; sp.precached[1] = f;
    }
    // Effects / projectiles copy their owner's pointers when spawned: swap the ones still on a skinned
    // fighter's game pointers. (Effects already on a block keep it until they end.)
    for (int layer = 0; layer < 8; layer++) {
        uintptr_t obj = ReadPtr(st + kEffectLists + size_t(layer) * 8);
        for (int n = 0; obj && n < 512; n++) {
            for (int k = 0; k < kPtrs; k++) {
                uintptr_t cur = ReadPtr(obj + kPtrOfs[k]);
                for (int r = 0; r < 6 && cur; r++)
                    if (cur == g_slot[r].game[k] && g_slot[r].ours[k]) { WritePtr(obj + kPtrOfs[k], g_slot[r].ours[k]); break; }
            }
            obj = ReadPtr(obj + 0x10);
        }
    }
}
}  // namespace

int BaseSet(int ch, int c) {
    if (c < kBuiltIn) return c < 0 ? 0 : c;
    const Palette* p = Get(ch, c - kBuiltIn);
    return p ? p->base : 0;
}

void Assign(int rec, int ch, int c) {
    if (rec < 0 || rec >= 6) return;
    g_assign[rec].ch = ch;
    g_assign[rec].c = c;
}

void ClearAssignments() {
    for (auto& a : g_assign) a = Assignment{};
}

std::string AssignedSkinName(int rec, int ch) {
    if (rec < 0 || rec >= 6) return {};
    const Assignment& a = g_assign[rec];
    if (a.ch != ch || a.c < kBuiltIn) return {};
    const Palette* p = Get(ch, a.c - kBuiltIn);
    return p ? p->name : std::string();
}

bool HyperOverride(int rec, int ch, int* mode, uint32_t* rgb) {
    if (rec < 0 || rec >= 6) return false;
    const Assignment& a = g_assign[rec];
    if (a.ch != ch || a.c < kBuiltIn) return false;
    const Palette* p = Get(ch, a.c - kBuiltIn);
    if (!p || p->hyperBg < 0) return false;
    *mode = p->hyperBg;
    *rgb = p->hyperColor;
    return true;
}

bool ArmorColor(int rec, int ch, uint32_t* rgb) {
    if (rec < 0 || rec >= 6) return false;
    const Assignment& a = g_assign[rec];
    if (a.ch != ch || a.c < kBuiltIn) return false;
    const Palette* p = Get(ch, a.c - kBuiltIn);
    if (!p || !p->hasArmor) return false;
    *rgb = p->armorColor;
    return true;
}

bool FxOverride(int rec, int ch, uint16_t out[8]) {
    if (rec < 0 || rec >= 6) return false;
    const Assignment& a = g_assign[rec];
    if (a.ch != ch || a.c < kBuiltIn) return false;
    const Palette* p = Get(ch, a.c - kBuiltIn);
    if (!p || !p->hasFx) return false;
    for (int i = 0; i < 8; i++) out[i] = p->fx[i];
    return true;
}

// Simultaneous select: assignments and remembered game pointers per match (parked while not live).
namespace {
struct CPark { Assignment assign[6]; SlotPtrs slot[6]; };
CPark g_cpark[3];
int g_cinst = 0;
void ApplyPalettes(uintptr_t st, const Assignment* assign, int inst);
}  // namespace

// MvC2 started again (rematch from the results): its mode bytes still say "in a match" for a moment while the fighters'
// records are already cleared, and rebuilding their frames then ran into a null pointer (caught; 2026-12-29). The fighters'
// graphics are left alone until the old match is seen to be over (at most 300 calls).
volatile long g_restartHold = 0;
void GameRestarted() { g_restartHold = 300; }

void Apply(bool inMatch) {
    uintptr_t st = 0;
    __try { st = *reinterpret_cast<uintptr_t*>(kStatePtr); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!st) return;
    bool anySkin = false;
    for (const Assignment& a : g_assign)
        if (a.ch >= 0 && a.c >= kBuiltIn) {
            const Palette* p = Get(a.ch, a.c - kBuiltIn);
            anySkin |= p && (!p->edits.empty() || !p->redraws.empty());
        }
    bool anyAnim = false;
    for (int r = 0; r < 6; r++)
        anyAnim |= animedit::Has(ReadU8(st + game::kCharRecBase + size_t(r) * game::kSideBlockStride + game::kRecCharId));
    if (!inMatch) g_restartHold = 0;
    else if (g_restartHold > 0) g_restartHold = g_restartHold - 1;
    if (inMatch && !g_restartHold && (anySkin || !g_ours.empty() || boxedit::Any() || anyAnim)) ApplyGraphics(st);
    if (!inMatch) for (auto& sp : g_slot) sp.precached[0] = sp.precached[1] = 0;
    ApplyPalettes(st, g_assign, g_cinst);
}

namespace {
// The skins' colours in the fighters' palette source slots: match k's choices, the state block of the live match.
void ApplyPalettes(uintptr_t st, const Assignment* assign, int inst) {
    for (int r = 0; r < 6; r++) {
        const Assignment& a = assign[r];
        if (a.ch < 0 || a.c < kBuiltIn) continue;
        const Palette* p = Get(a.ch, a.c - kBuiltIn);
        if (!p) continue;
        uintptr_t rec = st + game::kCharRecBase + size_t(r) * game::kSideBlockStride;
        int ch = -1, bank = -1;
        __try {
            ch = *reinterpret_cast<uint8_t*>(rec + game::kRecCharId);
            bank = *reinterpret_cast<uint8_t*>(rec + kRecPalBank);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            continue;
        }
        if (ch != a.ch || bank < 0 || bank + 8 > 0x80) continue;
        uint16_t builtIn[8][16];
        bool haveAll = true;
        for (int i = 0; i < 8; i++) haveAll &= sprdata::GetPaletteRaw(a.ch, p->base * 8 + i, builtIn[i]);
        if (!haveAll) continue;
        for (int i = 0; i < 8; i++) {
            uintptr_t slot = st + kPalSlots + size_t(bank + i) * kPalSlotSize;
            // Only replace the built-in colours (loaded by the game); flashes and other effects are left alone.
            if (SlotEquals(slot, builtIn[i])) { CopyIn(slot, p->colors[i]); continue; }
            uint16_t cur[16], shifted[16];
            static uint16_t lastShift[3][6][8][16];   // what we last wrote there for an animation (not re-mapped)
            if (!SlotRead(slot, cur) || memcmp(cur, p->colors[i], 32) == 0 || memcmp(cur, lastShift[inst][r][i], 32) == 0) continue;
            AnimStats as;
            int tIdx = -1;
            if (AnimSkin(a.ch, i, cur, builtIn, p->colors, shifted, &as, &tIdx)) {
                // (log) which palette animations each character plays, once per kind (Colossus / Shuma-Gorath check)
                uint64_t key = uint64_t(a.ch) << 40 | uint64_t(i) << 32 | uint64_t(uint32_t(tIdx + 1)) << 16 |
                               uint64_t(as.own) << 12 | uint64_t(as.copied) << 8 | uint64_t(as.faded) << 4 | uint64_t(as.shifted);
                if (g_log && FirstAnim(key)) {
                    char m[200];
                    snprintf(m, sizeof(m), "skin anim: char %02X (%s) set %d pal %d: table palette %d, own %d copied %d faded %d shifted %d%s",
                             a.ch, sprdata::CharName(a.ch), p->base, i, tIdx, as.own, as.copied, as.faded, as.shifted, p->steady ? " (steady)" : "");
                    g_log(m);
                }
                if (p->steady) { CopyIn(slot, p->colors[i]); continue; }   // steady skin: no shine at all
                CopyIn(slot, shifted); memcpy(lastShift[inst][r][i], shifted, 32); continue;
            }
            if (p->steady && Flash(cur)) { CopyIn(slot, p->colors[i]); continue; }   // steady skin: no white flash
            // (debug, a few lines per character) what else the game writes into a skinned fighter's slots
            static int logged[0x3B];
            if (g_log && a.ch < 0x3B && logged[a.ch] < 12) {
                char m[400];
                int n = snprintf(m, sizeof(m), "skin slot: char %02X pal %d table %d other colours:", a.ch, i,
                                 sprdata::FindTablePalette(a.ch, cur));
                for (int c = 1; c < 16 && n > 0 && n < int(sizeof(m)) - 6; c++) n += snprintf(m + n, sizeof(m) - n, " %03X/%03X", cur[c] & 0xFFF, builtIn[i][c] & 0xFFF);
                g_log(m);
                logged[a.ch]++;
            }
        }
    }
}
}  // namespace

// 2026-12-26: right before the game uploads its palettes (FUN_140613390, detoured in party.cpp). Apply runs after the frame is
// drawn, so every colour the game's step wrote (Iceman's ice shine) was on screen for one frame in the character's own colours.
void BeforeUpload(int live) {
    if (live < 0 || live > 2) return;
    uintptr_t st = 0;
    __try { st = *reinterpret_cast<uintptr_t*>(kStatePtr); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (st) ApplyPalettes(st, live == g_cinst ? g_assign : g_cpark[live].assign, live);
}

void SetInstance(int k) {
    if (k < 0 || k > 2 || k == g_cinst) return;
    using std::swap;
    swap(g_assign, g_cpark[g_cinst].assign); swap(g_slot, g_cpark[g_cinst].slot);
    swap(g_assign, g_cpark[k].assign); swap(g_slot, g_cpark[k].slot);
    g_cinst = k;
}

}  // namespace skins
