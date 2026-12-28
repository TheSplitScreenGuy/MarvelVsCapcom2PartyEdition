#include "hyperbg.h"
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "game.h"
#include "input.h"
#include "selgame.h"
#include "skins.h"

namespace hyperbg {
namespace {

volatile LONG g_parts = kAllParts, g_clashParts = kAllParts, g_teamParts = kAllParts;   // hyper effect pieces on (Part bits)
volatile LONG g_mode = kParty, g_clashMode = kNone;   // Hero Clash default: No effect (TheSplitScreenGuy 2026-12-17: so the stages' own hyper effects show)
volatile LONG g_soloMode = kGame;   // a regular match, Arcade or Training with one person playing (user 2026-12-26: the original blue)
volatile LONG g_teamMode = kNone;   // Team Play and Arcade's Team Brawl (user 2026-12-26: Hero Clash with teams, so the same default)
uint32_t (*g_colorFn)(int) = nullptr;
void (*g_log)(const char*) = nullptr;

void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_log(buf);
}

// Only one person is playing: one controller (or the keyboard) on a seat that this game has. Looked up twice a second.
bool OnePerson() {
    static DWORD at = 0;
    static bool one = false;
    const DWORD now = GetTickCount();
    if (at && now - at < 500) return one;
    at = now ? now : 1;
    input::PadInfo pads[24];
    const int n = input::Pads(pads, 24), mode = selgame::VersusMode();
    unsigned seats = 0;
    for (int i = 0; i < n; i++) {
        const int p = pads[i].player;
        if (p < 0 || p > 5) continue;
        if (selgame::ArcadeLaunch() ? (p & 1) || p / 2 >= selgame::ArcadePlayers() : mode >= 0 && p / 2 >= selgame::VersusSize(mode, p & 1)) continue;
        seats |= 1u << p;
    }
    one = seats && !(seats & (seats - 1));
    return one;
}

constexpr int kSlots = 4;
constexpr size_t kHyperFlag = 0x3D50;   // S+0x3D50: 01 / 11 while a hyper background replaces the stage
constexpr size_t kSuperFreeze = 0x310;  // record +0x310: set on the fighter whose hyper froze the others

// What the draw thread needs for one slot (written on the game thread).
struct Snap {
    bool valid = false, up = false, black = false;   // black = the game's black screen (BlackScreenNow)
    int mode = kGame;        // effective: kGame / kParty (tint = rgb) / kNone
    uint32_t rgb = 0x0000FF;
    int parts = kAllParts;
};
Snap g_snap[kSlots];
SRWLOCK g_lock = SRWLOCK_INIT;
bool g_lastHidden = false;

// Game-thread tracking per slot: each record's super-freeze flag last time, and the hyper's owner (the
// record whose flag rose last; a DHC / another hero's hyper takes over).
uint8_t g_prevFreeze[kSlots][6] = {};
int g_owner[kSlots] = {-1, -1, -1, -1};
bool g_prevHyper[kSlots] = {};

uint8_t ReadU8(uintptr_t a) {
    __try { return *reinterpret_cast<uint8_t*>(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Tint of one colour: the part where blue rises above the grey (max of red / green) is replaced by the
// same amount of the tint (normalised so its brightest channel is full).
void TintRgb(float& r, float& g, float& b, uint32_t rgb) {
    float grey = (std::max)(r, g);
    if (b <= grey + 0.02f) return;   // not the blue background
    float k = b - grey;
    float tr = float((rgb >> 16) & 0xFF), tg = float((rgb >> 8) & 0xFF), tb = float(rgb & 0xFF);
    float mx = (std::max)((std::max)(tr, tg), (std::max)(tb, 1.f));
    tr /= mx; tg /= mx; tb /= mx;
    r = (std::min)(1.f, grey + k * tr);
    g = (std::min)(1.f, grey + k * tg);
    b = (std::min)(1.f, grey + k * tb);
}
uint32_t TintArgb(uint32_t c, uint32_t rgb) {
    float r = ((c >> 16) & 0xFF) / 255.f, g = ((c >> 8) & 0xFF) / 255.f, b = (c & 0xFF) / 255.f;
    float r0 = r, g0 = g, b0 = b;
    TintRgb(r, g, b, rgb);
    if (r == r0 && g == g0 && b == b0) return c;
    auto q = [](float v) { return uint32_t(std::lround(v * 255.f)) & 0xFF; };
    return (c & 0xFF000000u) | q(r) << 16 | q(g) << 8 | q(b);
}

// d[9] = 0 too: a zoomed perspective projection can have d[0] near 1 (Hero Clash: the whole stage then read as flat HUD and the base stage drew through, TheSplitScreenGuy 2026-12-05)
bool FlatProj(const float* d) { return d[0] > 0.99f && d[0] < 1.01f && fabsf(d[9]) < 1e-3f; }

// How far in front of the fighters a 3D camera stands (projection, view): the match camera ~812, the hit sparks' own one ~81.
float EyeZ(const float* cam) {
    const float* V = cam + 16;
    return -(V[12] * V[2] + V[13] * V[6] + V[14] * V[10]);
}
bool StageCam(const float* cam) { return std::fabs(EyeZ(cam)) > 400.f; }

// Per slot (draw thread): the stage block of the last frame without a hyper background.
struct Cache { std::vector<uint8_t> bytes; int count = 0; float cam[32] = {}, last[32] = {}; bool haveCam = false; };   // (last: the newest match camera seen)
Cache g_cache[kSlots];

// Byte offset / entry count of the frame's first 3D block (up to the first flat projection).
void SplitFrame(const uint8_t* buf, int bytes, int count, int* splitBytes, int* splitCount, const float** firstCam) {
    *splitBytes = bytes; *splitCount = count; *firstCam = nullptr;
    int off = 0;
    for (int i = 0; i < count && off + 0x18 <= bytes; i++) {
        auto* h = reinterpret_cast<const uint32_t*>(buf + off);
        if (h[0] == 4 && h[1] == 0x80 && off + 0x18 + 0x80 <= bytes) {
            auto* d = reinterpret_cast<const float*>(buf + off + 0x18);
            if (FlatProj(d)) { *splitBytes = off; *splitCount = i; return; }
            if (!*firstCam) *firstCam = d;
        }
        off += int(h[1]) + 0x18;
    }
}
bool SafeSplit(const uint8_t* buf, int bytes, int count, int* splitBytes, int* splitCount, const float** firstCam) {
    __try { SplitFrame(buf, bytes, count, splitBytes, splitCount, firstCam); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// The first match camera anywhere in the frame, never the hit sparks' close one (under a hyper the stage block may be empty: then the
// fighters' shadows' camera after the HUD block).
const float* FirstCam(const uint8_t* buf, int bytes, int count) {
    int off = 0;
    for (int i = 0; i < count && off + 0x18 <= bytes; i++) {
        auto* h = reinterpret_cast<const uint32_t*>(buf + off);
        if (h[0] == 4 && h[1] == 0x80 && off + 0x18 + 0x80 <= bytes) {
            auto* d = reinterpret_cast<const float*>(buf + off + 0x18);
            if (!FlatProj(d) && StageCam(d)) return d;
        }
        off += int(h[1]) + 0x18;
    }
    return nullptr;
}

}  // namespace

// The game's screen effect (S+0x6CE4 what the draw does now, +0x6CE8 kind, +0x6CEC ticks left, +0x6CF0 colour; set by
// FUN_140619B50, counted by FUN_140619970, drawn by FUN_140620960): draw 1 + kind 0 + colour 0 = black, no stage and no
// fighters. Akuma's Raging Demon holds it from the moment it connects (FUN_1406DD190 / 1406DD200) until the damage; the
// same kind of move of Rogue (14068E270), Hayato (1406B11C0) and Sakura (1406EDF50) uses it too. White flashes are kinds 1..6, the K.O. ones 7..9.
bool BlackScreenNow() {
    __try {
        const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return false;
        auto* e = reinterpret_cast<const int32_t*>(st + 0x6CE4);
        return e[0] == 1 && e[1] == 0 && e[3] == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool BlackScreen(int slot) {
    if (slot < 0 || slot >= kSlots) return false;
    AcquireSRWLockShared(&g_lock);
    const bool b = g_snap[slot].valid && g_snap[slot].black;
    ReleaseSRWLockShared(&g_lock);
    return b;
}
void SetMode(int mode) {
    mode = mode < kGame || mode > kNone ? kParty : mode;
    if (mode != g_mode) Logf("hyperbg: hyper background = %d (0 game, 1 player colour, 2 none)", mode);
    InterlockedExchange(&g_mode, mode);
}
void SetClashMode(int mode) {
    mode = mode < kGame || mode > kNone ? kParty : mode;
    if (mode != g_clashMode) Logf("hyperbg: Hero Clash hyper background = %d (0 game, 1 player colour, 2 none)", mode);
    InterlockedExchange(&g_clashMode, mode);
}
void SetParts(int mask) { mask &= kAllParts; if (mask != g_parts) Logf("hyperbg: hyper effect pieces = %X", mask); InterlockedExchange(&g_parts, mask); }
void SetClashParts(int mask) { mask &= kAllParts; if (mask != g_clashParts) Logf("hyperbg: Hero Clash hyper effect pieces = %X", mask); InterlockedExchange(&g_clashParts, mask); }
void SetTeamMode(int mode) {
    mode = mode < kGame || mode > kNone ? kNone : mode;
    if (mode != g_teamMode) Logf("hyperbg: Team Play hyper background = %d (0 game, 1 player colour, 2 none)", mode);
    InterlockedExchange(&g_teamMode, mode);
}
void SetTeamParts(int mask) { mask &= kAllParts; if (mask != g_teamParts) Logf("hyperbg: Team Play hyper effect pieces = %X", mask); InterlockedExchange(&g_teamParts, mask); }
void SetSoloMode(int mode) {
    mode = mode < kGame || mode > kNone ? kGame : mode;
    if (mode != g_soloMode) Logf("hyperbg: one-player hyper background = %d (0 game, 1 player colour, 2 none)", mode);
    InterlockedExchange(&g_soloMode, mode);
}
int SoloModeSetting() { return int(g_soloMode); }
int TeamModeSetting() { return int(g_teamMode); }
int TeamPartsSetting() { return int(g_teamParts); }
int PartsSetting() { return int(g_parts); }
int ClashPartsSetting() { return int(g_clashParts); }
int ModeSetting() { return int(g_mode); }
int ClashModeSetting() { return int(g_clashMode); }
void SetColorFn(uint32_t (*fn)(int)) { g_colorFn = fn; }
void SetLog(void (*log)(const char*)) { g_log = log; }

void TakeSnapshot(int slot, bool valid) {
    if (slot < 0 || slot >= kSlots) return;
    Snap s;
    s.valid = valid;
    uintptr_t st = 0;
    __try { st = *reinterpret_cast<uintptr_t*>(game::kStatePtr); } __except (EXCEPTION_EXECUTE_HANDLER) { st = 0; }
    if (valid && st) {
        s.up = ReadU8(st + kHyperFlag) != 0;
        s.black = BlackScreenNow();
        static bool wasBlack[kSlots] = {};
        if (s.black != wasBlack[slot]) Logf("hyperbg: slot %d black screen %s", slot, s.black ? "up (Raging Demon)" : "gone");
        wasBlack[slot] = s.black;
        int rising = -1, anySet = -1;
        for (int r = 0; r < 6; r++) {
            uint8_t f = ReadU8(st + game::kCharRecBase + size_t(r) * game::kSideBlockStride + kSuperFreeze);
            if (f && !g_prevFreeze[slot][r]) rising = r;
            if (f && anySet < 0) anySet = r;
            g_prevFreeze[slot][r] = f;
        }
        if (rising >= 0) g_owner[slot] = rising;
        else if (s.up && !g_prevHyper[slot] && g_owner[slot] < 0) g_owner[slot] = anySet;
        if (!s.up && anySet < 0) g_owner[slot] = -1;
        const bool versus = selgame::VersusMode() >= 0, clash = selgame::HeroClash() && versus;
        const bool team = selgame::TeamPlay() && (versus || selgame::ArcadeBrawlLive());   // (both run as a Hero Clash fight too)
        const bool solo = !team && !clash && OnePerson();
        s.mode = team ? int(g_teamMode) : clash ? int(g_clashMode) : solo ? int(g_soloMode) : int(g_mode);
        s.parts = team ? int(g_teamParts) : clash ? int(g_clashParts) : int(g_parts);
        int owner = g_owner[slot];
        if (owner >= 0) {
            s.rgb = g_colorFn ? g_colorFn(owner) & 0xFFFFFF : 0x0000FF;
            int ch = ReadU8(st + game::kCharRecBase + size_t(owner) * game::kSideBlockStride + game::kRecCharId);
            int over = -1;
            uint32_t color = 0;
            if (skins::HyperOverride(owner, ch, &over, &color)) {
                if (over == 0) s.mode = kGame;
                else if (over == 1) s.mode = kParty;
                else if (over == 2) { s.mode = kParty; s.rgb = color & 0xFFFFFF; }
                else if (over == 3) s.mode = kNone;
            }
        } else if (s.mode == kParty) {
            s.mode = kGame;   // nobody known: the game's own blue
        }
        if (s.up != g_prevHyper[slot])
            Logf("hyperbg: slot %d hyper background %s (owner record %d, mode %d%s, colour %06X)", slot,
                 s.up ? "up" : "gone", owner, s.mode, team ? " Team Play" : clash ? " Hero Clash" : solo ? " one player" : "", s.rgb);
        g_prevHyper[slot] = s.up;
    }
    g_lastHidden = s.valid && s.up && s.mode != kNone;
    AcquireSRWLockExclusive(&g_lock);
    g_snap[slot] = s;
    ReleaseSRWLockExclusive(&g_lock);
}

bool StageHidden() { return g_lastHidden; }
namespace { volatile LONG g_spliced[8] = {}; }
int SplicedCount(int slot) { return slot >= 0 && slot < 8 ? int(g_spliced[slot]) : 0; }

bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes,
             int& outCount) {
    if (slot < 0 || slot >= kSlots || !buf || bytes <= 0) return false;
    if (slot < 8) g_spliced[slot] = 0;
    AcquireSRWLockShared(&g_lock);
    Snap s = g_snap[slot];
    ReleaseSRWLockShared(&g_lock);
    if (!s.valid) return false;
    int splitB = 0, splitN = 0;
    const float* cam = nullptr;
    if (!SafeSplit(buf, bytes, count, &splitB, &splitN, &cam)) return false;

    Cache& c = g_cache[slot];
    if (!s.up) {
        // Remember the stage block (a real one: with a 3D camera) for "no effect".
        if (cam && StageCam(cam) && splitN > 2 && splitB < bytes) {
            c.bytes.assign(buf, buf + splitB);
            c.count = splitN;
            memcpy(c.cam, cam, sizeof(c.cam));
            memcpy(c.last, cam, sizeof(c.last));
            c.haveCam = true;
        }
        return false;
    }
    // Pieces switched off (Part bits; No effect always drops the beams and the far glow). Each piece by kind / texture,
    // the glow also by its matrix: C55 under a matrix far behind the fighters (z ~ -400 .. -1400, flying away, x ~ +-530:
    // off screen in a normal match, in view with Hero Clash's wide camera); C55 at the fighters stays.
    // (TheSplitScreenGuy 2026-12-17: No effect still showed meteor-like streaks -> it drops the flash streaks C50 / C51 too)
    const int drop = (~s.parts & kAllParts) | (s.mode == kNone ? (kBeams | kGlow | kStreaks) : 0);
    auto pieceOf = [](const uint32_t* h, float lastZ) -> int {
        if (h[0] != 0x2003) return 0;
        const uint32_t tx = h[3] & 0xFFFF;
        if (tx == 0xC5F || tx == 0xC62) return kBeams;
        if (tx == 0xC55 && lastZ < -150.f) return kGlow;
        if (tx == 0xC50 || tx == 0xC51) return kStreaks;
        if (tx == 0xC60) return kSpin;
        return 0;
    };
    // Copies [from, count) of src into out, leaving out the dropped pieces; returns the commands kept.
    auto copyKeep = [&](const uint8_t* src, int srcBytes, int fromOff, int fromIdx, int cnt, std::vector<uint8_t>& o, int* dropped) {
        float lastZ = 0.f;
        int kept = 0, off = fromOff;
        for (int i = fromIdx; i < cnt && off + 0x18 <= srcBytes; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(src + off);
            const int len = int(h[1]) + 0x18;
            if (off + len > srcBytes) break;
            if (h[0] == 7 && h[1] == 0x40) lastZ = reinterpret_cast<const float*>(src + off + 0x18)[14];
            if (i >= splitN && (pieceOf(h, lastZ) & drop)) { if (dropped) ++*dropped; }
            else { o.insert(o.end(), src + off, src + off + len); kept++; }
            off += len;
        }
        return kept;
    };
    if (s.mode == kGame) {
        if (!drop) return false;
        out.clear();
        out.reserve(size_t(bytes));
        outCount = copyKeep(buf, bytes, 0, 0, count, out, nullptr);
        outBytes = int(out.size());
        return true;
    }
    // Later in the frame the hyper background has more pieces (Hero Clash dumps, 2026-12-04): C5F / C62 = giant
    // see-through planes hanging from the box's ceiling (y 1350, 65 000 deep) = the purple / white light beams
    // (TheSplitScreenGuy: "the streaks still appear" with No effect), C55 = a small bluish glow. Fighter effects (sparks C5B /
    // C5C, debris, shadows C67) are left alone.
    auto beam = [](const uint32_t* h) { uint32_t tx = h[3] & 0xFFFF; return h[0] == 0x2003 && (tx == 0xC5F || tx == 0xC62); };
    auto tintable = [&](const uint32_t* h, int i) {
        if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] % h[2] || h[1] / h[2] < 0x28) return false;
        uint32_t tx = h[3] & 0xFFFF;
        return i < splitN || (h[0] == 0x2003 && (tx == 0xC5F || tx == 0xC62 || tx == 0xC55));
    };
    if (s.mode == kParty) {
        out.assign(buf, buf + bytes);
        int off = 0;
        for (int i = 0; i < count && off + 0x18 <= bytes; i++) {
            auto* h = reinterpret_cast<uint32_t*>(out.data() + off);
            uint8_t* d = out.data() + off + 0x18;
            if (i < splitN && h[0] == 6 && h[1] >= 12) {   // fog colour (floats r, g, b, ...)
                auto* f = reinterpret_cast<float*>(d);
                TintRgb(f[0], f[1], f[2], s.rgb);
            } else if (tintable(h, i)) {
                uint32_t stride = h[1] / h[2];
                for (uint32_t v = 0; v < h[2]; v++) {
                    auto* col = reinterpret_cast<uint32_t*>(d + v * stride + 0x20);
                    *col = TintArgb(*col, s.rgb);
                }
            }
            off += int(h[1]) + 0x18;
        }
        if (drop) {
            std::vector<uint8_t> tinted;
            tinted.swap(out);
            out.reserve(tinted.size());
            outCount = copyKeep(tinted.data(), bytes, 0, 0, count, out, nullptr);
            outBytes = int(out.size());
            return true;
        }
        outBytes = bytes;
        outCount = count;
        return true;
    }
    // No effect: the cached stage block instead of this frame's (hyper background) block, aimed with the
    // live camera (its projections equal to the cached frame's camera get this frame's); the beams dropped.
    if (c.bytes.empty() || !c.haveCam) return false;
    // (A hyper that starts while another one's background is up: frames with no match camera at all, only the hit sparks' close one -
    // the stage was drawn ten times as big for the whole freeze, Marrowgate Museum 2026-12-27. The last match camera then.)
    const float* now = cam && StageCam(cam) ? cam : FirstCam(buf, bytes, count);
    if (now) memcpy(c.last, now, sizeof(c.last));
    else {
        now = c.last;
        static int kept = 0;
        if (kept < 6) { kept++; Logf("hyperbg: no match camera in this frame (first 3D camera at %.0f): the last one kept", cam ? EyeZ(cam) : 0.f); }
    }
    out.clear();
    out.reserve(c.bytes.size() + size_t(bytes - splitB));
    out.insert(out.end(), c.bytes.begin(), c.bytes.end());
    int dropped = 0;
    int n = c.count + copyKeep(buf, bytes, splitB, splitN, count, out, &dropped);
    if (now) {
        int off = 0;
        for (int i = 0; i < c.count && off + 0x18 + 0x80 <= int(c.bytes.size()); i++) {
            auto* h = reinterpret_cast<uint32_t*>(out.data() + off);
            if (h[0] == 4 && h[1] == 0x80) {
                auto* d = reinterpret_cast<float*>(out.data() + off + 0x18);
                bool same = true;
                for (int k = 0; k < 32 && same; k++) same = std::fabs(d[k] - c.cam[k]) <= 1e-3f * (1.f + std::fabs(c.cam[k]));
                if (same) memcpy(d, now, 0x80);
            }
            off += int(h[1]) + 0x18;
        }
    }
    static int logged = 0;
    if (dropped && logged < 3) { logged++; Logf("hyperbg: no effect: %d hyper effect draws dropped (pieces off %X)", dropped, drop); }
    outBytes = int(out.size());
    outCount = n;
    if (slot < 8) g_spliced[slot] = c.count;
    return true;
}
}  // namespace hyperbg
