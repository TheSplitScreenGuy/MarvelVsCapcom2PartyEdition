#include "atmos.h"
#include "game.h"
#include "gfx.h"
#include "shaderfx.h"
#include "stagecfg.h"
#include "stagelight.h"
#include "hyperbg.h"
#include "customstage.h"
#include "fxcolors.h"
#include "skins.h"

#include <windows.h>

#include <algorithm>
#include <intrin.h>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace atmos {
namespace {

void (*g_log)(const char*) = nullptr;
void Logf(const char* fmt, ...) {
    if (!g_log) return;
    char b[512];
    va_list a;
    va_start(a, fmt);
    _vsnprintf_s(b, sizeof(b), _TRUNCATE, fmt, a);
    va_end(a);
    g_log(b);
}

volatile LONG g_fx = 1, g_light = 1, g_any = 0;
volatile LONG g_fxPct = 100, g_lightPct = 100;   // strengths 0..200 % (100 = the look the TheSplitScreenGuy picked)
volatile float g_airClear = 0.f;   // airship weather: 0 in the clouds .. 1 clear sky (Rewrite, eased)
volatile LONG g_movePct = 100;      // special-move light strength % (0 = off); party.ini [gfx] moveLight
volatile LONG g_stageFill = 1;      // Hero Clash stage fixes on (party.ini [gfx] stageFill)
volatile LONG g_bypass = 0;         // Insert key: the vanilla look (nothing of atmos), not saved
int g_fxNow = 100, g_lightNow = 100;   // this frame's (draw thread): the stage's override or the global (stagecfg)
bool g_customNow = false;               // this frame's stage is a custom one (draw thread)
volatile LONG g_screenSpace = 0;                 // 1 = smoke / embers fixed to the screen instead of the stage
constexpr uintptr_t kStatePtr = 0x142EDF560;   // game::kStatePtr; stage id = byte S+0x6D04
constexpr int kSlots = 4;                      // Simultaneous matches 0..2 + the live frame (shadow::kLive = 3)
constexpr int kLava = 0x0E;

// pals = the on-screen fighters' sprite palettes (record +0x172 bank + 1, as shadow.cpp): only their tiles
// are lit (the HUD's hyper meters use the same tile range).
// camX = the game camera's x in world units (S+0x6914): smoke and embers are placed in the world, so they stay
// put when the camera pans (TheSplitScreenGuy 2026-11-25: in Hero Clash they moved with the screen).
// hyperFlag = S+0x3D50: nonzero (01 / 11) while a hyper background (blue rays) replaces the stage; found 2026-11-25
// by diffing state dumps against frames whose stage draw count dropped (copy at S+0x32576).
// banks / glow: for the special-move light - the fighters' palette banks (record +0x172) and, per working palette
// slot (S+0x2C40, 0x80 slots of 16 ARGB4444 colours; a tile's texture palette p uses slot p - 1), the palette's
// "glow": its colours averaged weighted by brightness squared (RGB) and that brightness (top byte, 0..255).
struct Snap {
    bool valid = false; int stage = -1; uint32_t pals[8] = {}; float camX = 0.f, camY = 95.f; uint8_t hyperFlag = 0;
    int nBanks = 0; uint8_t banks[6] = {}; uint32_t glow[128] = {};
    uint8_t bankRight[6] = {};   // the bank's fighter faces right (record +0x282 set; sprites are stored facing left)
    uint8_t meanLum[128] = {};   // plain average brightness of the palette's colours 1..15 (0..255)
    // effect colours of the bank's fighter (fxcolors.h / its skin): bit c of bankFx[b][rel] = colour c of palette rel
    // is an effect colour; bankFxOn false = no map (the old rule: palette 0 + other palettes inside the body)
    bool bankFxOn[6] = {}; uint16_t bankFx[6][8] = {};
    // per character record (0..5): on screen, position (record +0x50 / +0x54), super-freeze flag (+0x310: set on
    // the fighter doing a hyper) - glacier snow on the fighters (FighterSnowStep)
    bool recOn[6] = {}; float recX[6] = {}, recY[6] = {}; uint8_t recSuper[6] = {};
    // + floor height (+0x574), health (+0x578 u16), an attack box live now (the step's box record, pointer at +0x260:
    // u16 +0 / +2 = attack shapes, +2 bit 15 = a throw's reach box, not an attack - NOTES "Hit / hurt boxes")
    float recFloor[6] = {}; uint16_t recHealth[6] = {}; bool recAtk[6] = {};
    int bossBank = -1; float bossX = 0.f, bossY = 0.f, bossFx[5] = {}; uint32_t bossRgb = 0;   // Boss Clash: the boss's bank (index into banks), place, armor / crack / grow / flash / size
};
// Boss Clash's armor on the sprite (SetBossGlass): game thread -> snapshot -> draw thread
struct BossGlass { int rec = -1; float armor = 0.f, crack = 0.f, grow = 0.f, flash = 0.f, size = 1.f; uint32_t rgb = 0; };
BossGlass g_bossGlass;
ULONGLONG g_bossGlassAt = 0;
SRWLOCK g_bossTileLock = SRWLOCK_INIT; std::vector<float> g_bossTileW, g_bossTiles; uint64_t g_bossTilesAt = 0;   // BossTiles: being filled (draw thread) / the last whole frame's
Snap g_snap[kSlots];
SRWLOCK g_lock = SRWLOCK_INIT;

// The Hero Clash draw zoom (party.cpp ZoomFrame, draw thread): the screen shows 640 x zoom world units.
volatile float g_zoom = 1.f;
volatile ULONGLONG g_zoomTick = 0;
float Zoom() { return GetTickCount64() - g_zoomTick < 200 ? g_zoom : 1.f; }

// The game camera of the frame being drawn (Rewrite, draw thread): shaderfx anchors the water patterns to it.
float g_drawCamX = 0.f, g_drawCamY = 95.f;
ULONGLONG g_drawCamTick = 0;

// Timing breakdown of the glacier's effects (TheSplitScreenGuy 2026-12-04: "the snow really slowed the game down" on the Deck):
// PerfAdd(section, start) adds the time since start to the section and returns now; PerfReport formats the
// averages per frame since the last report (party.cpp logs it every 10 s on the glacier).
constexpr int kPerfN = 10;
const char* const kPerfName[kPerfN] = {"scan", "haze", "floor", "fields", "drift", "streaks", "snow", "flakes",
                                       "archshade", "fsnow"};
double g_perfMs[kPerfN] = {};
int g_perfFrames = 0;
double PerfNow() {
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) * 1000.0 / double(f.QuadPart);
}
double PerfAdd(int sec, double start) {
    const double now = PerfNow();
    g_perfMs[sec] += now - start;
    return now;
}

// The view this frame: world x at the screen centre and half the visible width (world units).
struct View { float camX, halfW, zoom; };
View g_view = {0.f, 320.f, 1.f};

struct Vtx {          // prim 0x4000 vertex (overlay.cpp)
    float x, y, z;
    float u, v;
    uint32_t argb;    // multiplies the texture
    uint32_t offset;  // added
};
static_assert(sizeof(Vtx) == 0x1C, "vertex size");

// ---- noise -----------------------------------------------------------------------------------------
float Hash(int x, int y, int z) {
    uint32_t h = uint32_t(x) * 0x8DA6B343u ^ uint32_t(y) * 0xD8163841u ^ uint32_t(z) * 0xCB1AB31Fu;
    h ^= h >> 13; h *= 0x5BD1E995u; h ^= h >> 15;
    return float(h & 0xFFFFFF) / 16777215.f;
}
float Fade(float t) { return t * t * (3.f - 2.f * t); }
float Noise(float x, float y, float z) {
    int xi = int(floorf(x)), yi = int(floorf(y)), zi = int(floorf(z));
    float fx = Fade(x - xi), fy = Fade(y - yi), fz = Fade(z - zi);
    auto L = [](float a, float b, float t) { return a + (b - a) * t; };
    float c[2];
    for (int k = 0; k < 2; k++) {
        float a = L(Hash(xi, yi, zi + k), Hash(xi + 1, yi, zi + k), fx);
        float b = L(Hash(xi, yi + 1, zi + k), Hash(xi + 1, yi + 1, zi + k), fx);
        c[k] = L(a, b, fy);
    }
    return L(c[0], c[1], fz);
}
float Fbm(float x, float y, float z) {
    return 0.55f * Noise(x, y, z) + 0.3f * Noise(x * 2.1f + 7.3f, y * 2.1f + 1.7f, z * 1.6f) +
           0.15f * Noise(x * 4.3f + 3.1f, y * 4.3f + 9.2f, z * 2.2f);
}
float Clamp01(float v) { return v < 0.f ? 0.f : v > 1.f ? 1.f : v; }
float Smooth(float e0, float e1, float v) { return Fade(Clamp01((v - e0) / (e1 - e0))); }
uint32_t Argb(float a, float r, float g, float b) {
    auto c = [](float v) { return uint32_t(Clamp01(v) * 255.f + 0.5f); };
    return c(a) << 24 | c(r) << 16 | c(g) << 8 | c(b);
}

// ---- command block -----------------------------------------------------------------------------------
struct Block {
    std::vector<uint8_t> b;
    int entries = 0;
    // The strip entry Quad() may still extend (its header's offset in b), or npos once anything else was added.
    static constexpr size_t npos = size_t(-1);
    size_t open = npos;
    void Header(uint32_t kind, uint32_t size, uint32_t count, uint32_t tex) {
        open = npos;
        uint32_t h[6] = {kind, size, count, tex, 0, 0};
        b.insert(b.end(), reinterpret_cast<uint8_t*>(h), reinterpret_cast<uint8_t*>(h) + sizeof(h));
        entries++;
    }
    void State(uint32_t kind, uint32_t v) {
        Header(kind, 4, 1, 0);
        b.insert(b.end(), reinterpret_cast<uint8_t*>(&v), reinterpret_cast<uint8_t*>(&v) + 4);
    }
    // Strip order TL, BL, TR, BR. Batched (2026-11-26, TheSplitScreenGuy: "the game seems to freeze whenever the arches pass over
    // the stage" - Hero Clash frames reached ~9 000 draw commands, one per snow quad, and the game's renderer stalled
    // for 1..3 s at a time; normal matches ~4 700): back-to-back quads go into one strip entry, joined by two
    // degenerate triangles (the last vertex and the next quad's first repeated: 6 more vertices, parity kept).
    void Quad(const Vtx* v) {
        // (batching OFF: it cut the commands to ~5 000 but the stalls got longer - the joins made the data ~50 %
        // bigger, and the data size per frame is what matters; kept for reference)
        constexpr uint32_t kMaxStrip = 2400;
        constexpr bool kBatch = false;
        if (kBatch && open != npos) {
            auto* h = reinterpret_cast<uint32_t*>(b.data() + open);
            if (h[2] + 6 <= kMaxStrip) {
                const Vtx last = *reinterpret_cast<const Vtx*>(b.data() + b.size() - sizeof(Vtx));
                Vtx add[6] = {last, v[0], v[0], v[1], v[2], v[3]};
                b.insert(b.end(), reinterpret_cast<const uint8_t*>(add), reinterpret_cast<const uint8_t*>(add) + sizeof(add));
                h = reinterpret_cast<uint32_t*>(b.data() + open);
                h[1] += uint32_t(sizeof(add)); h[2] += 6;
                return;
            }
        }
        const size_t at = b.size();
        Header(0x4000, 4 * sizeof(Vtx), 4, 0xFFFF);
        b.insert(b.end(), reinterpret_cast<const uint8_t*>(v), reinterpret_cast<const uint8_t*>(v) + 4 * sizeof(Vtx));
        open = at;
    }
    // A longer strip in one entry (prim 0x4000 with count n; unproven past 4 - see kStripOk).
    void Strip(const Vtx* v, int n) {
        Header(0x4000, uint32_t(n * sizeof(Vtx)), uint32_t(n), 0xFFFF);
        b.insert(b.end(), reinterpret_cast<const uint8_t*>(v), reinterpret_cast<const uint8_t*>(v) + n * sizeof(Vtx));
    }
    void Clear() { b.clear(); entries = 0; open = npos; }
    void Raw(const uint8_t* entry, size_t n) {   // a copy of one of the frame's own entries (header + data)
        open = npos;
        b.insert(b.end(), entry, entry + n);
        entries++;
    }
    void Data(const void* p, size_t n) { open = npos; b.insert(b.end(), reinterpret_cast<const uint8_t*>(p), reinterpret_cast<const uint8_t*>(p) + n); }
};

// State values: 1 = PVR blend (0x32 alpha, 0x12 src alpha + one = additive), 8 = blend-state object (sprites 2),
// 2 = texture / shading mode (sprites 0x30000).
constexpr uint32_t kAlpha = 0x32, kAdd = 0x12;

// Lava look: a field on a grid over the whole frame. Per vertex: smoke (alpha blended) and glow (additive).
constexpr int GX = 33, GY = 19;
struct Field { uint32_t smoke[GY][GX]; uint32_t glow[GY][GX]; };
Field g_back, g_front;

float GridX(int i) { return -1.04f + 2.08f * i / (GX - 1); }
float GridY(int j) { return 1.04f - 2.08f * j / (GY - 1); }

float Flicker(float t) { return 0.5f + 0.5f * (0.55f * sinf(t * 6.3f) + 0.3f * sinf(t * 11.7f + 1.3f) + 0.15f * sinf(t * 23.1f + 0.4f)); }

void BuildField(Field& f, float t, bool front) {
    const float fl = Flicker(t), amt = g_fxNow / 100.f;
    for (int j = 0; j < GY; j++) {
        float y = GridY(j);
        for (int i = 0; i < GX; i++) {
            float x = GridX(i);
            // noise space in world units (one noise cell ~200 units; the back layer pans at 0.7 for depth), so the
            // smoke stays put when the camera moves; it drifts right and rises on its own
            float par = front ? 1.f : 0.7f;
            float u = (g_view.camX * par + x * g_view.halfW) / 200.f + 1.6f, v = (y + 1.f) * 1.2f * g_view.zoom;
            float s;
            if (!front) s = Fbm(u * 1.1f - t * 0.035f, v * 1.1f - t * 0.09f, t * 0.06f);
            else s = Fbm(u * 1.5f + 11.f - t * 0.06f, v * 1.5f - t * 0.14f, t * 0.08f + 5.f);
            // denser under the cave roof and just over the lava, thinner around the fighters' heads
            float prof = front ? 0.25f + 0.75f * Smooth(-0.2f, -0.95f, y) : 0.55f + 0.45f * Smooth(0.f, 0.9f, y) + 0.3f * Smooth(-0.5f, -1.f, y);
            float d = Smooth(front ? 0.5f : 0.42f, 0.85f, s) * prof;
            float a = d * (front ? 0.22f : 0.42f) * amt;
            // smoke colour: dark warm grey, lit orange from below near the lava
            float lit = Smooth(0.1f, -1.f, y) * (0.75f + 0.25f * fl);
            f.smoke[j][i] = Argb(a, 0.20f + 0.45f * lit, 0.14f + 0.16f * lit, 0.12f + 0.02f * lit);
            // glow: rises from the bottom, wavers with a slow noise and the flicker
            float g = Smooth(0.25f, -1.05f, y);
            g = g * g * (0.65f + 0.35f * Fbm(u * 0.7f + 3.f, t * 0.25f, t * 0.4f)) * (0.8f + 0.2f * fl);
            if (front) g *= Smooth(-0.6f, -1.f, y) * 0.45f;   // only a thin band in front
            f.glow[j][i] = Argb(g * 0.55f * amt, 1.f, 0.38f, 0.08f);
        }
    }
}

void EmitField(Block& blk, const uint32_t (&c)[GY][GX], float z) {
    for (int j = 0; j + 1 < GY; j++)
        for (int i = 0; i + 1 < GX; i++) {
            uint32_t tl = c[j][i], bl = c[j + 1][i], tr = c[j][i + 1], br = c[j + 1][i + 1];
            if (((tl | bl | tr | br) >> 24) < 2) continue;   // all clear
            Vtx v[4] = {{GridX(i), GridY(j), z, 1.f, 0.f, tl, 0},
                        {GridX(i), GridY(j + 1), z, 1.f, 0.f, bl, 0},
                        {GridX(i + 1), GridY(j), z, 1.f, 0.f, tr, 0},
                        {GridX(i + 1), GridY(j + 1), z, 1.f, 0.f, br, 0}};
            blk.Quad(v);
        }
}

// Embers: soft dots (3 x 3 vertex grid, bright centre) rising from the lava with a sway. They live in the world
// (spread over the stage's +-1280 units, 4 x as many as fit one 640-wide screen) and are placed on screen from
// the camera, so they stay put when it pans; smaller when Hero Clash zooms out.
void EmitEmbers(Block& blk, float t, float z) {
    constexpr int kN = 176;
    for (int n = 0; n < kN; n++) {
        float h1 = Hash(n, 1, 7), h2 = Hash(n, 2, 7), h3 = Hash(n, 3, 7), h4 = Hash(n, 4, 7);
        float period = 4.5f + 4.f * h1;
        float p = t / period + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float hx = Hash(n, cycle, 11);   // a new column every rise
        float y = -1.08f + p * 2.0f;
        float wx = -1280.f + 2560.f * hx + 16.f * sinf(t * (1.1f + h3) + h4 * 6.28f) + 38.f * p * (h3 - 0.5f);
        float x = (wx - g_view.camX) / g_view.halfW;
        if (x < -1.1f || x > 1.1f) continue;   // off screen
        float life = sinf(3.14159f * p);
        float b = life * (0.55f + 0.45f * sinf(t * (8.f + 6.f * h4) + h1 * 20.f)) * (g_fxNow / 100.f);
        if (b < 0.05f) continue;
        float r = (1.6f + 2.4f * h4) / 320.f / g_view.zoom;   // ~2..4 px of the 640-wide frame
        float rx = r, ry = r * 1.333f;
        uint32_t c = Argb(Clamp01(b), 1.f, 0.55f + 0.3f * h3, 0.15f), e = Argb(0.f, 1.f, 0.4f, 0.05f);
        float xs[3] = {x - rx, x, x + rx}, ys[3] = {y + ry, y, y - ry};
        for (int qy = 0; qy < 2; qy++)
            for (int qx = 0; qx < 2; qx++) {
                auto col = [&](int ix, int iy) { return ix == 1 && iy == 1 ? c : e; };
                Vtx v[4] = {{xs[qx], ys[qy], z, 1.f, 0.f, col(qx, qy), 0},
                            {xs[qx], ys[qy + 1], z, 1.f, 0.f, col(qx, qy + 1), 0},
                            {xs[qx + 1], ys[qy], z, 1.f, 0.f, col(qx + 1, qy), 0},
                            {xs[qx + 1], ys[qy + 1], z, 1.f, 0.f, col(qx + 1, qy + 1), 0}};
                blk.Quad(v);
            }
    }
}

// ---- Final stage look (2026-11-25, TheSplitScreenGuy: "a green glow like the lava level, the green pool behind the
// characters... and whatever else u can think of") ----------------------------------------------------------
// Placed from the stage's own lights (stagelight.cpp, so the editor's Stage lights page moves them too):
//   - floor lights (the green pools): a green glow rising from the pool surface behind the fighters + green mist
//     over it + bubbles rising out of it; a thin green band at the bottom of the screen (the front pool)
//   - point lights (energy spheres, braziers): a soft halo in the light's colour, pulsing / flickering with it,
//     plus sparkles circling the spheres (the pulsing ones)
// Pool glow, halos and sparkles are tied to the stage (projected through the frame's stage camera); the mist
// and the bubbles follow the "Smoke and embers" screen / world setting as the lava's do.
constexpr int kFinal = 0x08;

// A soft dot (3 x 3 vertex grid, bright centre c, clear edge e).
void Dot(Block& blk, float x, float y, float rx, float ry, uint32_t c, uint32_t e, float z) {
    float xs[3] = {x - rx, x, x + rx}, ys[3] = {y + ry, y, y - ry};
    for (int qy = 0; qy < 2; qy++)
        for (int qx = 0; qx < 2; qx++) {
            auto col = [&](int ix, int iy) { return ix == 1 && iy == 1 ? c : e; };
            Vtx v[4] = {{xs[qx], ys[qy], z, 1.f, 0.f, col(qx, qy), 0},
                        {xs[qx], ys[qy + 1], z, 1.f, 0.f, col(qx, qy + 1), 0},
                        {xs[qx + 1], ys[qy], z, 1.f, 0.f, col(qx + 1, qy), 0},
                        {xs[qx + 1], ys[qy + 1], z, 1.f, 0.f, col(qx + 1, qy + 1), 0}};
            blk.Quad(v);
        }
}

// A round halo: 5 x 5 vertex grid, alpha falling off with the distance from the centre (squared).
void Halo(Block& blk, float x, float y, float rx, float ry, float a, float r, float g, float b, float z) {
    constexpr int N = 5;
    uint32_t c[N][N];
    float px[N], py[N];
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) {
            float dx = (i - 2) / 2.f, dy = (j - 2) / 2.f;
            float f = Clamp01(1.f - sqrtf(dx * dx + dy * dy));
            c[j][i] = Argb(a * f * f, r, g, b);
            px[i] = x + rx * dx;
            py[j] = y - ry * dy;
        }
    for (int j = 0; j + 1 < N; j++)
        for (int i = 0; i + 1 < N; i++) {
            if (((c[j][i] | c[j + 1][i] | c[j][i + 1] | c[j + 1][i + 1]) >> 24) < 2) continue;
            Vtx v[4] = {{px[i], py[j], z, 1.f, 0.f, c[j][i], 0},
                        {px[i], py[j + 1], z, 1.f, 0.f, c[j + 1][i], 0},
                        {px[i + 1], py[j], z, 1.f, 0.f, c[j][i + 1], 0},
                        {px[i + 1], py[j + 1], z, 1.f, 0.f, c[j + 1][i + 1], 0}};
            blk.Quad(v);
        }
}

// A light's animation (as shaderfx AnimFactor): 1 = full.
float LightAnim(const stagelight::Light& l, float t) {
    float s = l.speed, ph = l.phase;
    switch (l.anim) {
    case stagelight::kPulse: return l.fade * (0.75f + 0.25f * sinf(t * 3.f * s + ph));
    case stagelight::kFlicker: return l.fade * (0.8f + 0.2f * Flicker(t * s + ph));
    case stagelight::kBlink: return l.fade * (sinf(t * 3.f * s + ph) > 0.f ? 1.f : 0.15f);
    default: return l.fade;
    }
}

struct PoolScene {
    std::vector<stagelight::Light> lights;
    View world;   // always tied to the stage (pool glow, halos)
    bool cam = false;
    int stage = -1;
};

// Screen y (NDC) of the floor (height 0) and of height h at world x; a fixed guess without a stage camera.
void FloorY(const PoolScene& sc, float wx, float h, float* yFloor, float* yUp) {
    float nx, ny0, ny1;
    if (sc.cam && stagelight::Project(wx, 0.f, 0.f, &nx, &ny0) && stagelight::Project(wx, h, 0.f, &nx, &ny1)) {
        *yFloor = ny0; *yUp = ny1;
        return;
    }
    *yFloor = -0.62f; *yUp = -0.62f + h / 240.f / sc.world.zoom;
}

// How much world x is over a pool (the stage's floor lights), with its colour.
float PoolAt(const PoolScene& sc, float wx, float* r, float* g, float* b) {
    float best = 0.f;
    for (const auto& l : sc.lights) {
        if (l.type != stagelight::kFloor) continue;
        float m = Smooth(l.x0 - 90.f, l.x0 + 60.f, wx) * (1.f - Smooth(l.x1 - 60.f, l.x1 + 90.f, wx));
        if (m > best) { best = m; *r = l.r; *g = l.g; *b = l.b; }
    }
    return best;
}

void BuildFinalField(Field& f, const PoolScene& sc, float t, bool front) {
    // Abyss 3: the cave turns red, the green parts below with it (stagelight::SetFinalLook; the pools' own colour comes from Get)
    const float red = g_customNow ? customstage::GfxRed() : sc.stage == kFinal && stagelight::FrameStage() == kFinal ? stagelight::FinalRed() : 0.f;
    auto mix = [&](float green, float r) { return green + (r - green) * red; };
    const float amt = g_fxNow / 100.f;
    for (int i = 0; i < GX; i++) {
        float x = GridX(i);
        float wx = sc.world.camX + x * sc.world.halfW;   // stage x under this column (the fighters' plane)
        float yF, yU;
        FloorY(sc, wx, 170.f, &yF, &yU);
        float span = yU - yF;
        if (!(span > 0.02f)) span = 0.3f;
        float pr = 0.3f, pg = 1.f, pb = 0.35f;
        float pool = PoolAt(sc, wx, &pr, &pg, &pb);
        float u = (g_view.camX * (front ? 1.f : 0.8f) + x * g_view.halfW) / 200.f + 4.2f;
        for (int j = 0; j < GY; j++) {
            float y = GridY(j);
            float h = (y - yF) / span;   // 0 = pool surface, 1 = ~170 units up
            float v = (y + 1.f) * 1.2f * g_view.zoom;
            float s = Fbm(u * 1.2f - t * 0.03f, v * 1.2f - t * 0.05f, t * 0.05f + (front ? 9.f : 0.f));
            if (!front) {
                // green glow rising from the pool surface (and a little below it, the water itself)
                float prof = h >= 0.f ? Smooth(1.9f, 0.f, h) : Smooth(-0.45f, 0.f, h);
                float wav = 0.7f + 0.3f * Fbm(u * 0.8f + 2.f, t * 0.35f, t * 0.3f);
                float g = pool * prof * prof * wav;
                f.glow[j][i] = Argb(g * 0.55f * amt, pr * 0.85f, pg, pb * 0.9f);
                // mist: thin, hanging over the pools and low over the floor
                float mprof = Smooth(1.6f, 0.1f, h) * Smooth(-0.8f, -0.1f, h) * (0.35f + 0.65f * pool);
                float d = Smooth(0.45f, 0.85f, s) * mprof;
                f.smoke[j][i] = Argb(d * 0.30f * amt, mix(0.18f + 0.25f * pool, 0.42f + 0.4f * pool), mix(0.42f + 0.4f * pool, 0.12f), mix(0.34f + 0.1f * pool, 0.09f));
            } else {
                // the front pool at the bottom of the picture: a thin green band and a little mist
                float band = Smooth(-0.72f, -1.02f, y);
                float wav = 0.7f + 0.3f * Fbm(u * 0.9f + 5.f, t * 0.3f, t * 0.35f);
                f.glow[j][i] = Argb(band * band * wav * 0.30f * amt, mix(0.3f, 1.f), mix(1.f, 0.15f), mix(0.35f, 0.08f));
                float d = Smooth(0.5f, 0.85f, s) * Smooth(-0.55f, -1.f, y);
                f.smoke[j][i] = Argb(d * 0.16f * amt, mix(0.3f, 0.7f), mix(0.75f, 0.16f), mix(0.5f, 0.12f));
            }
        }
    }
}

// ---- Cave look (stage 0x05, 2026-11-25, TheSplitScreenGuy: "water drops coming down as fx, and a mist behind and in front of
// fighters") --------------------------------------------------------------------------------------------------
// The turquoise stream behind the fighters = the stage's floor light(s): a glow rising off it + glints on it;
// cool grey-green mist behind the fighters (over the whole floor, thicker over the water) and a thinner one low in
// front; drips falling from the roof with a splash where they land (behind and in front of the fighters).
constexpr int kCave = 0x05;

void BuildCaveField(Field& f, const PoolScene& sc, float t, bool front) {
    const float amt = g_fxNow / 100.f;
    for (int i = 0; i < GX; i++) {
        float x = GridX(i);
        float wx = sc.world.camX + x * sc.world.halfW;
        float yF, yU;
        FloorY(sc, wx, 170.f, &yF, &yU);
        float span = yU - yF;
        if (!(span > 0.02f)) span = 0.3f;
        float pr = 0.25f, pg = 0.9f, pb = 0.88f;
        float pool = PoolAt(sc, wx, &pr, &pg, &pb);
        float u = (g_view.camX * (front ? 1.f : 0.75f) + x * g_view.halfW) / 220.f + 8.1f;
        for (int j = 0; j < GY; j++) {
            float y = GridY(j);
            float h = (y - yF) / span;
            float v = (y + 1.f) * 1.1f * g_view.zoom;
            if (!front) {
                // turquoise glow off the stream
                float prof = h >= 0.f ? Smooth(1.5f, 0.f, h) : Smooth(-0.4f, 0.f, h);
                float wav = 0.7f + 0.3f * Fbm(u * 0.9f + 2.f, t * 0.4f, t * 0.35f);
                float g = pool * prof * prof * wav;
                f.glow[j][i] = Argb(g * 0.45f * amt, pr * 0.8f, pg, pb);
                // mist: rolls slowly sideways, a band from just under the floor line to ~2.2 x 170 units up,
                // thicker over the water
                float s = Fbm(u * 1.1f - t * 0.045f, v * 0.9f - t * 0.02f, t * 0.04f);
                float mprof = Smooth(2.4f, 0.4f, h) * Smooth(-0.7f, 0.f, h) * (0.6f + 0.4f * pool);
                float d = Smooth(0.38f, 0.8f, s) * mprof * 0.40f * amt;
                // 2026-12-06 (TheSplitScreenGuy: the cave "looks icy now ... make it a little darker"): the mist is a murky teal
                // (was pale grey-green, 0.48 / 0.62 / 0.6, which whitened the stage) over a thin dark veil on the
                // whole stage behind the fighters
                const float va = 0.22f * amt, vr = 0.02f, vg = 0.05f, vb = 0.06f;
                const float mr = 0.24f + 0.06f * pool, mg = 0.36f + 0.08f * pool, mb = 0.35f + 0.08f * pool;
                const float al = d + va * (1.f - d);
                const float k = al > 1e-4f ? 1.f / al : 0.f;
                f.smoke[j][i] = Argb(al, (mr * d + vr * va * (1.f - d)) * k, (mg * d + vg * va * (1.f - d)) * k,
                                     (mb * d + vb * va * (1.f - d)) * k);
            } else {
                // front mist: low, thin, drifting the other way
                float s = Fbm(u * 1.4f + 13.f + t * 0.06f, v * 1.2f - t * 0.03f, t * 0.05f + 4.f);
                float mprof = Smooth(0.9f, -0.2f, h) * (0.5f + 0.5f * Smooth(-0.2f, -1.f, y));
                float d = Smooth(0.45f, 0.85f, s) * mprof;
                f.smoke[j][i] = Argb(d * 0.24f * amt, 0.30f, 0.40f, 0.40f);   // (was 0.55 / 0.66 / 0.66)
                f.glow[j][i] = 0;
            }
        }
    }
}

// Drips: fall from above the picture (gravity), stretched while falling, then a small splash (a flat ring + 4
// droplets) where they land: on the floor line, a little behind or in front of it. 1 in 3 is in front of the
// fighters (front = true draws those). World-placed, so they stay put when the camera pans.
void EmitDrips(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    constexpr int kN = 54;
    const float amt = g_fxNow / 100.f;
    const float zm = sqrtf(sc.world.zoom);   // size: shrink less than the stage when Hero Clash zooms out
    for (int n = 0; n < kN; n++) {
        if ((n % 3 == 0) != front) continue;
        float h1 = Hash(n, 1, 41), h2 = Hash(n, 2, 41);
        float period = 2.2f + 3.5f * h1;
        float p = t / period + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float wx = -1280.f + 2560.f * Hash(n, cycle, 43);
        float x = (wx - sc.world.camX) / sc.world.halfW;
        if (x < -1.1f || x > 1.1f) continue;
        float yF, yU;
        FloorY(sc, wx, 170.f, &yF, &yU);
        float land = yF + (front ? -0.06f - 0.06f * Hash(n, cycle, 45) : 0.03f + 0.07f * Hash(n, cycle, 45)) / sc.world.zoom;
        float top = 1.08f;
        const float fallT = 0.75f + 0.3f * Hash(n, cycle, 47);   // seconds to fall
        float tt = p * period;
        float r = 2.2f / 320.f / zm;
        if (tt < fallT) {
            float q = tt / fallT;
            float y = top + (land - top) * q * q;
            float len = (4.f + 14.f * q) / 240.f / zm;   // stretches as it speeds up (TheSplitScreenGuy: 6 + 30 was too long)
            Dot(blk, x, y + len * 0.5f, r, len, Argb(Clamp01(0.85f * amt), 0.85f, 0.97f, 1.f), Argb(0.f, 0.6f, 0.85f, 1.f), z);
        } else if (tt < fallT + 0.35f) {
            float q = (tt - fallT) / 0.35f;   // splash 0..1
            float fade = (1.f - q) * amt;
            float rx = (8.f + 22.f * q) / 320.f / zm, ry = rx * 0.3f * 1.333f;
            // ring: 8 dots on a flat ellipse
            for (int k = 0; k < 8; k++) {
                float a = k * 0.785f;
                Dot(blk, x + cosf(a) * rx, land + sinf(a) * ry, r * 0.8f, r * 0.8f * 1.333f,
                    Argb(Clamp01(0.75f * fade), 0.75f, 0.92f, 1.f), Argb(0.f, 0.6f, 0.85f, 1.f), z);
            }
            // droplets thrown up and out
            for (int k = 0; k < 4; k++) {
                float dir = (k < 2 ? -1.f : 1.f) * (0.4f + 0.6f * Hash(n, cycle * 4 + k, 49));
                float dx = dir * (14.f / 320.f) * q / zm;
                float dy = (20.f * q - 30.f * q * q) / 240.f / zm;
                Dot(blk, x + dx, land + dy, r, r * 1.333f, Argb(Clamp01(0.85f * fade), 0.8f, 0.95f, 1.f), Argb(0.f, 0.6f, 0.85f, 1.f), z);
            }
        }
    }
}

// Glints: brief twinkles on the water (the floor lights' x ranges, at the floor line).
void EmitGlints(Block& blk, const PoolScene& sc, float t, float z) {
    constexpr int kN = 40;
    const float amt = g_fxNow / 100.f;
    std::vector<const stagelight::Light*> pools;
    for (const auto& l : sc.lights) if (l.type == stagelight::kFloor && l.x1 > l.x0) pools.push_back(&l);
    if (pools.empty()) return;
    for (int n = 0; n < kN; n++) {
        float period = 1.2f + 1.6f * Hash(n, 1, 51);
        float p = t / period + Hash(n, 2, 51);
        int cycle = int(floorf(p));
        p -= cycle;
        if (p > 0.35f) continue;   // short twinkle, then dark
        const stagelight::Light& pl = *pools[size_t(Hash(n, cycle, 53) * pools.size()) % pools.size()];
        float wx = pl.x0 + (pl.x1 - pl.x0) * Hash(n, cycle, 55);
        float x = (wx - sc.world.camX) / sc.world.halfW;
        if (x < -1.1f || x > 1.1f) continue;
        float yF, yU;
        FloorY(sc, wx, 170.f, &yF, &yU);
        float y = yF + (0.01f + 0.05f * Hash(n, cycle, 57)) / sc.world.zoom;   // on the stream, behind the floor line
        float b = sinf(3.14159f * p / 0.35f);
        b *= b * amt;
        float r = (1.5f + 2.f * Hash(n, cycle, 59)) / 320.f / sc.world.zoom;
        Dot(blk, x, y, r * 2.2f, r * 1.333f, Argb(Clamp01(b * 0.9f), 0.85f, 1.f, 1.f), Argb(0.f, pl.r, pl.g, pl.b), z);
    }
}

// Bubbles / green motes rising out of the pools (behind the fighters).
void EmitBubbles(Block& blk, const PoolScene& sc, float t, float z) {
    constexpr int kN = 120;
    const float amt = g_fxNow / 100.f;
    std::vector<const stagelight::Light*> pools;
    for (const auto& l : sc.lights) if (l.type == stagelight::kFloor && l.x1 > l.x0) pools.push_back(&l);
    if (pools.empty()) return;
    for (int n = 0; n < kN; n++) {
        float h1 = Hash(n, 1, 21), h2 = Hash(n, 2, 21), h3 = Hash(n, 3, 21), h4 = Hash(n, 4, 21);
        float period = 5.f + 4.f * h1;
        float p = t / period + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        const stagelight::Light& pl = *pools[size_t(Hash(n, cycle, 23) * pools.size()) % pools.size()];
        float wx = pl.x0 + (pl.x1 - pl.x0) * Hash(n, cycle, 25) + 12.f * sinf(t * (0.9f + h3) + h4 * 6.28f);
        float yF, yU;
        FloorY(sc, wx, 220.f, &yF, &yU);
        float y = yF + (yU - yF) * p;
        float x = (wx - g_view.camX) / g_view.halfW;
        if (g_screenSpace) x = (wx - sc.world.camX) / sc.world.halfW;   // (pools are stage features)
        if (x < -1.1f || x > 1.1f) continue;
        float life = sinf(3.14159f * p);
        float b = life * (0.6f + 0.4f * sinf(t * (3.f + 3.f * h4) + h1 * 20.f)) * amt;
        if (b < 0.05f) continue;
        float r = (2.2f + 3.f * h4) / 320.f / sc.world.zoom;
        Dot(blk, x, y, r, r * 1.333f, Argb(Clamp01(b), pl.r * 0.6f + 0.3f, pl.g, pl.b * 0.6f + 0.35f * (pl.g > 0.5f ? 1.f : 2.f * pl.g)),
            Argb(0.f, pl.r, pl.g, pl.b), z);
    }
}

// Airship (Night): the engine mask's own lamps (red / green eyes, cyan screen) stand far behind the fighters. Their lights sit
// near the fighters' plane to reach them, but a halo drawn there floated in mid-air and slid off the mask as the camera
// moved (user 2026-12-24): the halo goes on the lamp itself (positions from the stage model, C19).
struct LampAt { float lx, ly, x, y, z, size; };
constexpr LampAt kNightLamps[] = {{65.f, 130.f, 185.f, 290.f, -1400.f, 75.f}, {45.f, 160.f, 130.f, 435.f, -1400.f, 48.f},
                                  {85.f, 160.f, 228.f, 425.f, -1400.f, 48.f}};
// Halos on the stage's point lights + sparkles around the pulsing ones (the energy spheres).
void EmitHalos(Block& blk, const PoolScene& sc, float t, float z) {
    if (!sc.cam) return;
    const float amt = g_fxNow / 100.f;
    int li = 0;
    for (const auto& l : sc.lights) {
        li++;
        if (l.type != stagelight::kPoint || l.fade < 0.01f) continue;
        float nx, ny, rx, ry;
        // braziers (flicker): a smaller, warmer glow; others by their reach (final stage spheres 70, airship
        // night's engine ~67, its blinkers 30)
        float size = l.anim == stagelight::kFlicker ? 38.f : fminf(70.f, l.radius * 0.15f);
        float hx = l.x, hy = l.y, hz = 0.f;
        if (sc.stage == 0x09)
            for (const LampAt& k : kNightLamps)
                if (fabsf(l.x - k.lx) < 1.f && fabsf(l.y - k.ly) < 1.f) { hx = k.x; hy = k.y; hz = k.z; size = k.size; }
        if (!stagelight::Project(hx, hy, hz, &nx, &ny) || !stagelight::Project(hx + size, hy, hz, &rx, &ry)) continue;
        float rad = fabsf(rx - nx);
        if (nx < -1.3f || nx > 1.3f || rad <= 0.f) continue;
        float a = LightAnim(l, t);
        Halo(blk, nx, ny, rad * 1.25f, rad * 1.25f * 1.333f, 0.35f * a * amt, l.r, l.g, l.b, z);
        Halo(blk, nx, ny, rad * 0.6f, rad * 0.6f * 1.333f, 0.30f * a * a * amt, 0.6f + 0.4f * l.r, 0.6f + 0.4f * l.g,
             0.6f + 0.4f * l.b, z);
        if (l.anim != stagelight::kPulse || sc.stage != kFinal) continue;   // sparkles: the energy spheres only
        for (int k = 0; k < 7; k++) {   // sparkles on tilted orbits
            float h1 = Hash(li, k, 31), h2 = Hash(li, k, 32), h3 = Hash(li, k, 33);
            float ang = t * (0.8f + 1.2f * h1) * (h2 < 0.5f ? 1.f : -1.f) + h3 * 6.28f;
            float orb = rad * (0.9f + 0.6f * h2);
            float sx = nx + cosf(ang) * orb, sy = ny + sinf(ang) * orb * 1.333f * (0.35f + 0.5f * h3);
            float tw = 0.5f + 0.5f * sinf(t * (5.f + 4.f * h1) + h2 * 30.f);
            float b = tw * tw * a * amt;
            if (b < 0.05f) continue;
            float r = (1.5f + 1.5f * h3) / 320.f / sc.world.zoom;
            Dot(blk, sx, sy, r, r * 1.333f, Argb(Clamp01(b), 0.85f + 0.15f * l.r, 0.85f + 0.15f * l.g, 1.f),
                Argb(0.f, l.r, l.g, l.b), z);
        }
    }
}

// Light on a hero tile vertex at screen height y: warm ambient, darker towards the cave roof, orange
// light from the lava added towards the bottom.
void LightVertex(Vtx& v, float t) {
    const float amt = g_lightNow / 100.f;   // 0 = untouched, 1 = the default look, 2 = twice as much
    float L = Smooth(0.35f, -1.f, v.y) * amt;
    float fl = 0.8f + 0.2f * Flicker(t);
    auto lerp1 = [&](float m) { float r = 1.f + (m - 1.f) * amt; return r < 0.f ? 0.f : r; };
    float k = 0.86f + 0.14f * Smooth(0.35f, -1.f, v.y);   // ambient level
    float mr = lerp1(k), mg = lerp1(k * 0.93f), mb = lerp1(k * 0.84f);
    auto mul = [](uint32_t c, int sh, float m) {
        float x = ((c >> sh) & 0xFF) * m + 0.5f;
        return uint32_t(x > 255.f ? 255.f : x) << sh;
    };
    v.argb = (v.argb & 0xFF000000u) | mul(v.argb, 16, mr) | mul(v.argb, 8, mg) | mul(v.argb, 0, mb);
    float add[3] = {170.f * L * fl, 62.f * L * fl, 12.f * L};
    uint32_t o = v.offset & 0xFF000000u;
    for (int c = 0; c < 3; c++) {
        int sh = 16 - 8 * c;
        float s = float((v.offset >> sh) & 0xFF) + add[c];
        o |= uint32_t(s > 255.f ? 255.f : s) << sh;
    }
    v.offset = o;
}

// Fighter shade per stage: the fighters' sprite colour x rgb, so they sit in a dark stage instead of looking
// pasted on, and the stage lights (shaderfx) stand out more on them (TheSplitScreenGuy 2026-11-25, cave: "too bright compared
// to their background"). Scaled by the "Light strength" slider; part of "Stage light on fighters". Lava has its
// own (LightVertex).
// Amount: stagecfg Shade (% darker, per-stage setting; cave default 26). Tint per stage: how much each channel
// darkens relative to red (cave: a little cool, 26 % -> x 0.74 / 0.80 / 0.82). Same in the editor preview.
bool FighterShade(int stage, float* rgb) {
    float d = stagecfg::Shade(stage) / 100.f;
    if (d <= 0.f) return false;
    float w[3] = {1.f, 1.f, 1.f};
    if (stage == 0x05) { w[1] = 0.77f; w[2] = 0.69f; }
    if (stage == 0x09) { w[1] = 0.85f; w[2] = 0.6f; }   // airship night: bluer (red darkens most)
    if (stage == 0x01) { w[0] = 0.75f; w[2] = 0.65f; }  // desert sunset: purple-ish (green darkens most)
    if (stage == 0x07) { w[1] = 0.8f; w[2] = 0.45f; }   // glacier (polar night): cold blue (red darkens most)
    for (int k = 0; k < 3; k++) rgb[k] = 1.f - d * w[k];
    return true;
}
void ShadeVertex(Vtx& v, const float* rgb) {
    const float amt = g_lightNow / 100.f;
    uint32_t c = v.argb & 0xFF000000u;
    for (int k = 0; k < 3; k++) {
        int shf = 16 - 8 * k;
        float m = 1.f + (rgb[k] - 1.f) * amt;
        if (m < 0.f) m = 0.f;
        float x = float((v.argb >> shf) & 0xFF) * m + 0.5f;
        c |= uint32_t(x > 255.f ? 255.f : x) << shf;
    }
    v.argb = c;
}

struct Plan {
    std::vector<uint32_t> off;
    int ins = -1, first = -1, last = -1;
    float z = 1.f;
    uint32_t st1 = kAlpha, st2 = 0x30000, st8 = 2;   // state values in force after the last hero tile
    // the projection (kind 4) / model matrix (kind 7) entries in force at the back layer's place (ins) and after
    // the last hero tile (front layer): put back after 3D effects (-1 = none seen)
    int projIns = -1, modelIns = -1, projEnd = -1, modelEnd = -1;
    // the stage's sky planes (prims with the sky texture, PlanFrame's skyTex): the last one, the projection / model
    // matrix / states in force there, their centre (stage units), and the frame's first flat projection
    int skyEnd = -1, projSky = -1, modelSky = -1, flatProj = -1;
    uint32_t sky1 = kAlpha, sky2 = 0x30000, sky8 = 2;
    float skyCx = 0.f, skyCy = 0.f;
    uint32_t skyArgb = 0, skyOfs = 0;   // the sky planes' first vertex colour
    // airship weather tint: the first vertex colour of the LAST prim with the sky texture (one of the ship pieces
    // that share it - the game tints those FF737182 in the clouds, FFFFFFFF clear; the real far sky planes stay
    // white). 0 = none seen.
    uint32_t weatherArgb = 0;
};
Plan g_pl;
Block g_bBack, g_bFront, g_bSky;   // g_bSky: right after the stage's sky planes (airship streaks)

// The flat (2D) projection: x scale 1 and no perspective term. The Hero Clash zoom divides the stage's 3D
// projection by the zoom (P00 2.539 / zoom), so near 2.5x zoom its x scale is ~1 too; its perspective term
// m[9] (0.41 / zoom) is what tells them apart (2026-11-25: the fighter lighting dropped out every few frames).
// (no perspective term = flat; x scale only roughly 1: in some airship rain-phase frames the sprite projection's
// scale is off 1.0 - a screen shake? - and those frames lost their sprites, TheSplitScreenGuy 2026-11-26)
bool Flat(const float* d) { return d[0] > 0.5f && d[0] < 2.f && fabsf(d[9]) < 1e-3f; }

int g_lateLogs = 0;   // "tile after the mod's overlays" log lines written (a few only)

bool PlanFrame(const uint8_t* buf, int bytes, int count, Plan& pl, uint32_t skyTex) {
    pl.off.resize(size_t(count));
    pl.ins = pl.first = pl.last = -1;
    pl.projIns = pl.modelIns = pl.projEnd = pl.modelEnd = -1;
    pl.skyEnd = pl.projSky = pl.modelSky = pl.flatProj = -1;
    pl.skyArgb = pl.skyOfs = 0;
    pl.weatherArgb = 0;
    float skyMin[2] = {1e30f, 1e30f}, skyMax[2] = {-1e30f, -1e30f};
    int curProj = -1, curModel = -1;
    uint32_t cur1 = kAlpha, cur2 = 0x30000, cur8 = 2;
    // The mod's own overlays (Hero Clash panel, assist arrows, ...: textures 0xF80..0xFFE) are recorded after the
    // game's frame. The front layer goes before them: a "fighter" tile recorded after an overlay started (seen in
    // hyper freezes: the panel got the orange glow over it, 2026-11-25) doesn't move it any later.
    int overlayAt = -1;
    __try {
        int phase = 0;
        uint32_t p = 0;
        for (int i = 0; i < count; i++) {
            if (p + 0x18 > uint32_t(bytes)) return false;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            uint32_t kind = h[0], size = h[1], cnt = h[2], tex = h[3];
            if (p + 0x18 + size > uint32_t(bytes)) return false;
            pl.off[size_t(i)] = p;
            auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
            if (skyTex && kind >= 0x2000 && kind <= 0x2003 && (tex & 0xFFFF) == skyTex && phase == 0 && cnt &&
                size / cnt == 40)
                pl.weatherArgb = reinterpret_cast<const uint32_t*>(d)[8];   // (any of them; the last one counts)
            if (kind == 4 && size == 0x80) {
                // (phase 4 -> 3: an extra flat block, the sprites can come in a later one - shadow.cpp PlanFrame)
                if (Flat(d)) phase = phase == 0 ? 1 : (phase == 2 || phase == 4) ? 3 : phase;
                else if (phase == 1) phase = 2;
                else if (phase >= 3) phase = 4;
                curProj = i;
                if (pl.flatProj < 0 && Flat(d)) pl.flatProj = i;
            } else if (skyTex && kind >= 0x2000 && kind <= 0x2003 && (tex & 0xFFFF) == skyTex && phase == 0 && cnt &&
                       size / cnt == 40 && d[2] < -50000.f) {
                // a sky plane: world-space vertices, 40 bytes each, far away (the same texture is also used on
                // pieces of the ship around z -6000 - TheSplitScreenGuy 2026-11-26: the streaks went in after those, so the
                // mast drawn before them didn't cover the streaks)
                pl.skyEnd = i; pl.projSky = curProj; pl.modelSky = curModel;
                pl.sky1 = cur1; pl.sky2 = cur2; pl.sky8 = cur8;
                for (uint32_t v = 0; v < cnt; v++) {
                    const float* q = d + v * 10;
                    for (int k = 0; k < 2; k++) { skyMin[k] = fminf(skyMin[k], q[k]); skyMax[k] = fmaxf(skyMax[k], q[k]); }
                }
                pl.skyCx = (skyMin[0] + skyMax[0]) * 0.5f;
                pl.skyCy = (skyMin[1] + skyMax[1]) * 0.5f;
                pl.skyArgb = reinterpret_cast<const uint32_t*>(d)[8];
                pl.skyOfs = reinterpret_cast<const uint32_t*>(d)[9];
            } else if (kind == 7 && size == 0x40) {
                curModel = i;
            } else if (size == 4 && kind < 0x10) {
                uint32_t v = *reinterpret_cast<const uint32_t*>(buf + p + 0x18);
                if (kind == 1) cur1 = v;
                else if (kind == 2) cur2 = v;
                else if (kind == 8) cur8 = v;
            } else if (pl.first >= 0 && overlayAt < 0 && kind >= 0x2000 && (tex & 0xFFFF) >= 0xF80 && (tex & 0xFFFF) != 0xFFF &&
                       (tex & 0xFFFF) != 0xFFFF) {
                // (0x1000+: custom-stage pages since 2026-12-08, counted as before when they sat in the 0xFxx pool)
                overlayAt = i;
            } else if (kind == 0x4000 && phase == 3 && cnt == 4 && size == 4 * sizeof(Vtx) && (tex >> 16) &&
                       (tex & 0xFFFF) >= 0x10 && (tex & 0xFFFF) < 0x400) {
                if (overlayAt >= 0) {   // after the overlays: log what it is (a few times), never move the layer
                    if (g_lateLogs < 6) {
                        g_lateLogs++;
                        Logf("atmos: tile 0x%03X pal 0x%02X at #%d after the mod's overlays (#%d; last fighter tile #%d, phase %d)",
                             tex & 0xFFFF, (tex >> 16) & 0xFF, i, overlayAt, pl.last, phase);
                    }
                    p += 0x18 + size;
                    continue;
                }
                if (pl.first < 0) {
                    pl.first = i;
                    int k = i;
                    while (k > 0) {
                        auto* hk = reinterpret_cast<const uint32_t*>(buf + pl.off[size_t(k - 1)]);
                        if (hk[0] < 0x10 && hk[1] == 4) k--; else break;
                    }
                    pl.ins = k;
                    pl.z = d[2];
                    pl.projIns = curProj; pl.modelIns = curModel;
                }
                pl.last = i;
                pl.st1 = cur1; pl.st2 = cur2; pl.st8 = cur8;
                pl.projEnd = curProj; pl.modelEnd = curModel;
            }
            p += 0x18 + size;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return pl.first >= 0;
}

// ---- Airship looks (stages 0x00 day, 0x09 night; 2026-11-25) ------------------------------------------------------
// High in the sky on a moving ship: wind. Cloud wisps stretched sideways rush past behind the fighters (thicker
// up in the sky, thinner over the deck) and a few thin ones in front; fast wind streaks in both layers. Day: white
// cloud on the grey sky; night: dark blue-grey, plus halos on the engine light and the blinkers (point lights).
constexpr int kAirship = 0x00, kAirshipNight = 0x09;

void BuildAirField(Field& f, const PoolScene& sc, float t, bool front, bool night) {
    const float amt = g_fxNow / 100.f;
    for (int i = 0; i < GX; i++) {
        float x = GridX(i);
        float wx = sc.world.camX + x * sc.world.halfW;
        float yF, yU;
        FloorY(sc, wx, 170.f, &yF, &yU);
        float span = yU - yF;
        if (!(span > 0.02f)) span = 0.3f;
        // tied to the stage (x: stage x; y: height above the floor), so a camera move doesn't shift them (TheSplitScreenGuy:
        // the first version had a parallax layer that "shifts a bit when the camera moves")
        float u = wx / 300.f;
        for (int j = 0; j < GY; j++) {
            float y = GridY(j);
            float h = (y - yF) / span;
            float v = h * 0.9f;
            if (night) { f.smoke[j][i] = 0; f.glow[j][i] = 0; continue; }   // night: no clouds (they looked blurry)
            if (!front) {
                float s = Fbm(u * 0.45f + t * 0.28f, v * 1.1f, t * 0.05f);
                float prof = (0.35f + 0.65f * Smooth(0.6f, 2.6f, h)) * Smooth(-0.6f, 0.2f, h);   // more in the sky
                float d = Smooth(0.46f, 0.82f, s) * prof;
                f.smoke[j][i] = night ? Argb(d * 0.34f * amt, 0.2f, 0.25f, 0.38f) : Argb(d * 0.36f * amt * (1.f - 0.6f * g_airClear), 0.9f, 0.92f, 0.95f);
            } else {
                float s = Fbm(u * 0.6f + 21.f + t * 0.5f, v * 1.4f, t * 0.07f + 3.f);
                float prof = Smooth(2.2f, 0.4f, h) * Smooth(-0.8f, 0.f, h);
                float d = Smooth(0.6f, 0.9f, s) * prof;
                f.smoke[j][i] = night ? Argb(d * 0.2f * amt, 0.3f, 0.36f, 0.5f) : Argb(d * 0.2f * amt * (1.f - 0.6f * g_airClear), 0.92f, 0.94f, 0.97f);
            }
            f.glow[j][i] = 0;
        }
    }
}

// A line from (x0, y0) (colour c0) to (x1, y1) (c1), w px wide (in the 640 x 480 picture), NDC coordinates.
void LineQuad(Block& blk, float x0, float y0, float x1, float y1, float w, uint32_t c0, uint32_t c1, float z) {
    float dx = (x1 - x0) * 320.f, dy = (y1 - y0) * 240.f, l = sqrtf(dx * dx + dy * dy);
    if (l < 1e-3f) return;
    float nx = -dy / l * w * 0.5f / 320.f, ny = dx / l * w * 0.5f / 240.f;   // half width, back in NDC
    Vtx v[4] = {{x0 + nx, y0 + ny, z, 1.f, 0.f, c0, 0}, {x0 - nx, y0 - ny, z, 1.f, 0.f, c0, 0},
                {x1 + nx, y1 + ny, z, 1.f, 0.f, c1, 0}, {x1 - nx, y1 - ny, z, 1.f, 0.f, c1, 0}};
    blk.Quad(v);
}

// Wind streaks (airships, v3; TheSplitScreenGuy 2026-11-25: the camera is at the bow, so the wind must rush AWAY from it towards
// the stern; mostly along the ship's sides, few over the deck; "partially masked by the ship itself"). Each streak
// is a thin ribbon along the ship's length (stage z) in the stage's 3D space, projected through the stage camera
// (stagelight::Project) into flat quads, so perspective shrinks it into the distance. They start near the camera
// (z ~ +350) and fly to z ~ -3600. part 0: behind the fighters' plane (z < 0) - drawn right after the sky planes
// (Plan.skyEnd) where there are some, so the ship drawn after them covers them; part 1: z > 0, in front of the
// fighters (front layer). (Drawing them through the game's 3D path didn't show anything: prims 0x5001 / 0x4000
// under the stage projection draw nothing.)
void EmitStreaks(Block& blk, const PoolScene& sc, float t, float z, bool front, bool night) {
    if (!sc.cam) return;
    const float amt = g_fxNow / 100.f;
    // 64 main streaks + 150 in a cone around the ship (TheSplitScreenGuy 2026-11-25: "even more streaks, in like a cone around
    // the ship, a little smaller and slightly more faint"): all round its axis (above, beside, below the hull),
    // half as long, thinner, ~60 % as bright
    constexpr int kN = 64, kCone = 150;
    for (int n = 0; n < kN + kCone; n++) {
        const bool cone = n >= kN;
        float h1 = Hash(n, 1, 71), h2 = Hash(n, 2, 71);
        float period = cone ? 0.55f + 0.5f * h1 : 0.8f + 0.6f * h1;
        float p = t / period + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float r1 = Hash(n, cycle, 73), r2 = Hash(n, cycle, 75), r3 = Hash(n, cycle, 77);
        // The ship's long axis (TheSplitScreenGuy: "use the planks of wood on the floor as reference"): the deck plank texture
        // (0xC11) runs at 105 deg in stage x / z (logs\stage_00.obj, by area), i.e. turned 15 deg from the depth
        // axis: going away from the camera the deck drifts right by tan 15 = 0.268 per unit; its centre line
        // passes the deck's middle (208, z -1449). lat = sideways distance from that line (perpendicular).
        constexpr float kTan = 0.268f, kPx = 0.966f, kPz = 0.259f, kCx = 208.f, kCz = -1449.f;
        float lat, y;
        if (cone) {   // round the axis (centre ~150 up), 650..2000 out; none passing through the deck itself
            float ang = 6.2832f * r1, rad = 650.f + 1350.f * sqrtf(r2);
            lat = cosf(ang) * rad;
            y = 150.f + sinf(ang) * rad * 0.8f;
        }
        else if (n % 9 == 0) { lat = -260.f + 520.f * r1; y = 380.f + 320.f * r2; }               // a few high over the deck
        else { lat = (n & 1 ? 1.f : -1.f) * (420.f + 1100.f * r1); y = -120.f + 700.f * r2; }   // along the sides
        const float qx = kCx + kPx * lat, qz = kCz + kPz * lat;
        auto xAt = [&](float zz) { return qx - (zz - qz) * kTan; };   // the streak's line, along the planks
        float len = cone ? 110.f + 170.f * r3 : 240.f + 320.f * r3;
        float zh = 350.f - 3950.f * p, zt = zh + len;      // head (leading, far end) / tail (towards the camera)
        if (front != (zt > 0.f)) continue;
        if (front) { if (zh < 0.f) zh = 0.f; } else { if (zt > 0.f) zt = 0.f; }
        if (zt - zh < 20.f) continue;
        float b = (0.22f + 0.28f * Hash(n, cycle, 79)) * Smooth(0.f, 0.08f, p) * (1.f - Smooth(0.7f, 1.f, p)) * amt;
        if (cone) b *= 0.6f;
        if (b < 0.02f) continue;
        float x0, y0, x1, y1, xm, ym;
        const float zm = (zt + zh) * 0.5f;
        if (!stagelight::Project(xAt(zt), y, zt, &x0, &y0) || !stagelight::Project(xAt(zh), y, zh, &x1, &y1) ||
            !stagelight::Project(xAt(zm), y, zm, &xm, &ym)) continue;
        if (fabsf(x0) > 3.f || fabsf(y0) > 3.f || fabsf(x1) > 3.f || fabsf(y1) > 3.f) continue;
        // width: 3.2 stage units at the streak's middle depth, in px of the 640 x 480 picture
        float wx2, wy2;
        if (!stagelight::Project(xAt(zm), y + (cone ? 2.f : 3.2f), zm, &wx2, &wy2)) continue;
        float w = fmaxf(cone ? 0.55f : 0.7f, fminf(cone ? 2.5f : 4.f, fabsf(wy2 - ym) * 240.f));
        uint32_t c = night ? Argb(Clamp01(b * 0.9f), 0.65f, 0.75f, 1.f) : Argb(Clamp01(b), 1.f, 1.f, 1.f);
        uint32_t e = night ? Argb(0.f, 0.65f, 0.75f, 1.f) : Argb(0.f, 1.f, 1.f, 1.f);
        LineQuad(blk, x0, y0, x1, y1, w, e, c, z);
    }
}

// A soft-edged elliptical puff: a solid core (colour c) and a narrow rim fading to nothing (NDC centre / radii).
// kStripOk: draw it as two long strips (2 draws) instead of 2 quads per segment (20 draws).
constexpr bool kStripOk = true;
void Puff(Block& blk, float x, float y, float rx, float ry, uint32_t c, float z) {
    constexpr int kSeg = 12;
    const float edge = 0.72f;   // core radius / full radius
    const uint32_t e = c & 0x00FFFFFF;
    Vtx core[2 * kSeg + 2], rim[2 * kSeg + 2];
    for (int k = 0; k <= kSeg; k++) {
        float a = k * 6.2832f / kSeg, ca = cosf(a), sa = sinf(a);
        core[2 * k] = {x, y, z, 1.f, 0.f, c, 0};
        core[2 * k + 1] = {x + ca * rx * edge, y + sa * ry * edge, z, 1.f, 0.f, c, 0};
        rim[2 * k] = core[2 * k + 1];
        rim[2 * k + 1] = {x + ca * rx, y + sa * ry, z, 1.f, 0.f, e, 0};
    }
    if (kStripOk) { blk.Strip(core, 2 * kSeg + 2); blk.Strip(rim, 2 * kSeg + 2); return; }
    for (int k = 0; k < kSeg; k++) { blk.Quad(core + 2 * k); blk.Quad(rim + 2 * k); }
}

// Airship (day) clear-sky clouds (TheSplitScreenGuy 2026-11-26: "more moving clouds in the blue sky"): white cumulus far behind
// the ship (stage depth -3500 .. -17000 along the deck planks, 600..3600 up, up to 9000 to the sides), drifting away
// towards the stern like the wind streaks, each a cluster of 5 puffs (greyer underneath), fading in and out over its
// 32..46 s life. Drawn in the sky block (right after the sky planes) so the ship covers them; amount = AirshipClear.
void EmitSkyClouds(Block& blk, const PoolScene& sc, float t, float z) {
    if (!sc.cam) return;
    // (a custom stage: always - the game's sky tint that drives g_airClear isn't there; a "gfx" trigger fades them with
    // the kit. 2026-12-12 review: "no clouds in the decoded version")
    const float amt = (g_customNow ? 1.f : g_airClear) * (g_fxNow / 100.f);
    if (amt < 0.02f) return;
    constexpr float kTan = 0.268f, kPx = 0.966f, kPz = 0.259f;
    static const float kOff[5][3] = {{0, 0, 1.f}, {-0.75f, -0.18f, 0.62f}, {0.8f, -0.2f, 0.66f}, {-0.3f, 0.38f, 0.6f}, {0.35f, 0.32f, 0.55f}};
    constexpr int kN = 12;
    for (int n = 0; n < kN; n++) {
        float life = 32.f + 14.f * Hash(n, 1, 111);
        float p = t / life + Hash(n, 2, 111);
        int cycle = int(floorf(p));
        p -= cycle;
        float r1 = Hash(n, cycle, 113), r2 = Hash(n, cycle, 115), r3 = Hash(n, cycle, 117);
        float depth = -3500.f - 13500.f * p;                      // away from the camera, along the ship's axis
        float lat = (r1 * 2.f - 1.f) * 9000.f;
        float hgt = 1600.f + 3400.f * r2;   // (was 600..3600: too many low ones over the ship)
        float cz = depth + kPz * lat, cx = -(depth - 0.f) * kTan + kPx * lat;
        float size = 700.f + 900.f * r3;
        float a = Smooth(0.f, 0.15f, p) * (1.f - Smooth(0.75f, 1.f, p)) * amt * 0.6f;   // (0.85 first: too solid)
        if (a < 0.02f) continue;
        for (int k = 0; k < 5; k++) {
            float wx = cx + kOff[k][0] * size, wy = hgt + kOff[k][1] * size, r = size * kOff[k][2];
            float sx, sy, ex, ey;
            if (!stagelight::Project(wx, wy, cz, &sx, &sy) || !stagelight::Project(wx + r, wy, cz, &ex, &ey)) continue;
            float rx = fabsf(ex - sx), ry = rx * 1.333f * 0.62f;   // flattened
            if (sx - rx > 1.05f || sx + rx < -1.05f || sy - ry > 1.05f || sy + ry < -1.05f) continue;
            // only up in the sky: some ship parts (the central machine) are drawn before the sky planes, so a puff
            // low on the screen showed over them (first recording) - faded out by its lower edge
            float hi = Smooth(0.3f, 0.6f, sy - ry * 0.6f);   // (v2: 0.15..0.45 still overlapped the machine's top)
            if (hi < 0.02f) continue;
            float g = kOff[k][1] < 0.f ? 0.86f : 1.f;            // undersides a touch grey-blue
            Puff(blk, sx, sy, rx, ry, Argb(Clamp01(a * hi), g, g + 0.03f, fminf(1.f, g + 0.09f)), z);
        }
    }
}

// ---- Swamp (evening) cherry blossoms (stage 0x0D; TheSplitScreenGuy 2026-11-26: "some cherry blossoms gently falling would look
// nice") -------------------------------------------------------------------------------------------------------------
// Petals in the stage's 3D space (projected through the stage camera like the rain): they drift down slowly (55..90
// units / s) with a light breeze to the right, swaying side to side and tumbling (the petal's width follows |cos| of
// its spin, so it flickers between face-on and edge-on). Spread round the camera x, from far behind the fighters
// (z -1500) to just in front (z +450); the front layer takes those nearer than the fighters' plane.
void EmitPetals(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    if (!sc.cam) return;
    const float amt = g_fxNow / 100.f;
    // stage-fixed x range (TheSplitScreenGuy 2026-11-26: they "shifted as the camera moved" - the first version spread them round
    // the camera x): +-3000 covers the far petals at the Hero Clash 3x view; off-screen ones are skipped
    constexpr int kN = 280;
    for (int n = 0; n < kN; n++) {
        float h1 = Hash(n, 1, 131), h2 = Hash(n, 2, 131), h3 = Hash(n, 3, 131);
        const float vy = 55.f + 35.f * h1, top = 950.f;
        const float life = top / vy;
        float p = t / life + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float r1 = Hash(n, cycle, 133), r2 = Hash(n, cycle, 135);
        float wz = -1500.f + 1950.f * r2;
        if (front != (wz > 0.f)) continue;
        float tt = p * life;
        float sway = sinf(t * (0.9f + 0.6f * h3) + h1 * 6.f);
        float wx = -3000.f + 6000.f * r1 + 38.f * tt + 45.f * sway;
        float wy = top - vy * tt;
        float px, py, ex, ey;
        if (!stagelight::Project(wx, wy, wz, &px, &py)) continue;
        if (fabsf(px) > 1.1f || fabsf(py) > 1.1f) continue;
        const float size = 10.f + 6.f * h3;   // stage units (first try 5..8.5: specks)
        if (!stagelight::Project(wx + size, wy, wz, &ex, &ey)) continue;
        float s = fabsf(ex - px);              // petal length in NDC x
        if (s < 0.5f / 320.f) s = 0.5f / 320.f;
        float spin = t * (1.6f + 1.8f * h2) + h3 * 6.2832f;
        float ang = 0.6f * sway + h1 * 3.f;    // the petal's long axis turns with the sway
        float ca = cosf(ang), sa = sinf(ang);
        float w = s * (0.35f + 0.55f * fabsf(cosf(spin)));   // half width (tumbling)
        float l = s * 0.92f;                                   // half length
        float a = Smooth(0.f, 0.06f, p) * (1.f - Smooth(0.9f, 1.f, p)) * (0.88f + 0.1f * h1) * amt;
        float lit = 0.88f + 0.12f * fabsf(cosf(spin));          // a touch brighter face-on
        // (pinker than the first try, which read as white specks against the pale haze)
        uint32_t c = Argb(Clamp01(a), 1.f * lit, (0.55f + 0.12f * h2) * lit, (0.7f + 0.08f * h3) * lit);
        uint32_t e = Argb(Clamp01(a * 0.8f), 0.93f, 0.42f + 0.1f * h2, 0.62f);    // a deeper pink at the tips
        // a cherry-blossom petal (2026-12-12 review: "petal-shaped instead of plain ovals"; v1 a rhombus, v2 an oval):
        // a narrow base widening to two rounded lobes with a notch between them at the tip. Outline in petal space
        // (u = along -1..1 base to tip, v = across -1..1), 640 x 480 aspect; the base in the deeper pink.
        const float ky = 1.333f;
        static const float kU[5] = {-0.5f, 0.0f, 0.45f, 0.8f, 1.0f}, kV[5] = {0.3f, 0.66f, 0.95f, 0.88f, 0.5f};   // (v1 of this read as hearts: base narrower, notch shallower)
        auto P = [&](float u, float v, uint32_t col) {
            float cu = u * l, sv = v * w;
            return Vtx{px + ca * cu - sa * sv, py + (sa * cu + ca * sv) * ky, z, 1.f, 0.f, col, 0};
        };
        Vtx L[5], R[5];
        for (int k = 0; k < 5; k++) { L[k] = P(kU[k], kV[k], k ? c : e); R[k] = P(kU[k], -kV[k], k ? c : e); }
        const Vtx base = P(-1.f, 0.f, e), notch = P(0.86f, 0.f, c);
        // strip base L0 R0 L1 R1 L2 R2 L3 R3, then the lobes round the notch
        Vtx q0[4] = {base, L[0], R[0], L[1]}, q1[4] = {R[0], L[1], R[1], L[2]}, q2[4] = {R[1], L[2], R[2], L[3]};
        Vtx q3[4] = {R[2], L[3], R[3], R[3]};
        Vtx q4[4] = {L[3], R[3], notch, notch}, q5[4] = {L[3], notch, L[4], L[4]}, q6[4] = {R[3], notch, R[4], R[4]};
        blk.Quad(q0); blk.Quad(q1); blk.Quad(q2); blk.Quad(q3); blk.Quad(q4); blk.Quad(q5); blk.Quad(q6);
    }
}

// ---- Glacier snow and blizzard (stage 0x07; TheSplitScreenGuy 2026-11-26: "see if u can add snowflakes, maybe some blizzard
// type effects") -------------------------------------------------------------------------------------------------------
// One gust cycle drives everything: Gust(t) 0..1 - long calm stretches (~0.2) and gusts swelling to 1 every 14..26 s.
// The wind blows to the right at 120 + 900 x gust units / s; g_snowWind is its integral (so flakes keep their place
// when the speed changes). Three layers: flakes (3D, stage-fixed x range wrapped round, fall 50..110 / s, pushed by
// the wind, nearer ones faster; drawn as short streaks along their motion, longer in a gust), the blizzard haze (a
// noise field rushing with the wind, densest low; at a gust's peak it nearly whites out), and drift (fine snow
// skimming the floor).
float Gust(float t) {
    // (v2: a gust every ~20 s lasting several seconds, some stronger than others - v1's product of two slow sines
    // rarely reached a gust, a 45 s recording stayed calm)
    float a = 0.5f + 0.5f * sinf(t * 0.31f);                                        // ~20 s cycle
    float big = 0.65f + 0.35f * (0.5f + 0.5f * sinf(t * 0.083f + 2.f));              // stronger / weaker gusts
    float g = Smooth(0.4f, 0.9f, a) * big;
    float flutter = 0.5f + 0.5f * sinf(t * 2.3f + sinf(t * 0.7f) * 2.f);            // short pulses inside a gust
    return Clamp01(0.15f + 0.85f * g * (0.75f + 0.25f * flutter));
}
double g_snowWind = 0.0;
ULONGLONG g_snowTick = 0;
float g_gust = 0.f;
bool g_archDump = false;     // party.ini [debug] moveLog = 1 (SetMoveLog): ArchScan's prim dump
float g_archCover = 0.f;  // glacier: 0 open sky .. 1 under the arch (round the camera, eased; ArchScan below)
// Under the arch the snow thins out (sheltered) - streaks / flakes / haze x this (TheSplitScreenGuy: "lessen the streaks while it is
// under there")
float ArchSnow() { return 1.f - 0.7f * g_archCover; }
void SnowStep(float t) {
    ULONGLONG now = GetTickCount64();
    float dt = g_snowTick ? float(now - g_snowTick) / 1000.f : 0.f;
    if (dt > 0.1f) dt = 0.1f;
    g_snowTick = now;
    g_gust = Gust(t);
    g_snowWind += double(120.f + 900.f * g_gust) * dt;
    if (g_snowWind > 1e6) g_snowWind -= 1e6;
}
float WrapX(float x, float lo, float span) { x = fmodf(x - lo, span); if (x < 0.f) x += span; return lo + x; }

// Hero Clash zoomed out shows ~zoom x as much of the world, so the world-placed snow drew ~zoom x as many quads:
// frames reached 2..3.5 MB and the game's renderer stalled for seconds at a time (TheSplitScreenGuy 2026-11-26: "the game
// seems to freeze whenever the arches pass over the stage"; normal matches ~1 MB, no stalls). Keep a 1 / zoom
// share of the particles (by index, so the same ones stay) - about the same amount on screen as a normal match.
// v2: 1 / zoom^2 - at 1 / zoom the frames still stalled now and then (the fighters' sprite tiles, six of them in
// Hero Clash, share the flat path with these quads; the flakes are tiny that far out anyway).
bool ZoomThin(int n) {
    const float zm = Zoom();
    return zm > 1.01f && Hash(n, 7, 919) * zm * zm > 1.f;
}

// Snow lands on the floor (future-work item 33, TheSplitScreenGuy 2026-12-10: "flakes stop at the ground instead of falling past
// it; each flake's landing point is a y somewhere in a band on the floor, to fake depth"). A flake behind the fighters
// (wz <= 0) lands at the floor line of depth max(wz, kLandFar + kLandBand x h): those over the floor at their own depth
// on the ground, the far ones (behind the floor's back) where the floor's far band is on screen. It lies there kLandRest
// s, then fades over kLandFade s (gone until its next fall). wy0 = its height now without the landing (no wobble); true
// = draw it (wx / wy moved to where it lies, *a x its alpha, *landed set).
constexpr float kLandFar = -760.f, kLandBand = 460.f, kLandRest = 1.4f, kLandFade = 1.0f;
bool SnowLand(float& wx, float& wy, float wz, float wy0, float vy, float push, float windV, float h, float* a, bool* landed) {
    *landed = false;
    if (wz > 0.f) return true;
    const float wzL = fmaxf(wz, kLandFar + kLandBand * h);
    float wyL = 0.f;
    if (wzL > wz + 1.f) {   // the far floor's line on screen, at this flake's depth (screen y is linear in y at one depth)
        float x0, a0, x1, a1, xl, al;
        if (!stagelight::Project(wx, 0.f, wzL, &xl, &al) || !stagelight::Project(wx, 0.f, wz, &x0, &a0) ||
            !stagelight::Project(wx, 200.f, wz, &x1, &a1) || fabsf(a1 - a0) < 1e-6f) return true;
        wyL = 200.f * (al - a0) / (a1 - a0);
    }
    if (wy0 > wyL) return true;   // still falling
    const float dt = (wyL - wy0) / vy;   // seconds since it landed
    if (dt > kLandRest + kLandFade) return false;
    wx -= windV * push * dt;   // (where the wind had it then: it stays put on the ground)
    wy = wyL;
    *a *= 1.f - Smooth(kLandRest, kLandRest + kLandFade, dt);
    *landed = true;
    return true;
}

void EmitSnow(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    if (!sc.cam) return;
    const float amt = g_fxNow / 100.f * ArchSnow();
    const float gust = g_gust, windV = 120.f + 900.f * gust;
    constexpr int kN = 1600;   // (v2: 520 looked sparse; v3 900 -> 1600, TheSplitScreenGuy: "even heavier snowfall")
    for (int n = 0; n < kN; n++) {
        if (ZoomThin(n)) continue;   // (Hero Clash: a 1 / zoom share - see ZoomThin)
        float h1 = Hash(n, 1, 141), h2 = Hash(n, 2, 141), h3 = Hash(n, 3, 141), h4 = Hash(n, 4, 141);
        const float vy = 50.f + 60.f * h1, top = 1000.f;
        const float life = (top + 40.f) / vy;
        float p = t / life + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        // depth: 1 in 4 close to the camera (z +150..+600: big, fast flakes in front of the fighters), the rest
        // -1500..+450 (v3: the close band makes it read heavy)
        float wz = (n & 3) == 0 ? 150.f + 450.f * Hash(n, cycle, 143) : -1500.f + 1950.f * Hash(n, cycle, 143);
        if (front != (wz > 0.f)) continue;
        const float push = 0.6f + 0.25f * h3 + 0.25f * Clamp01((wz + 1500.f) / 2100.f);   // nearer = faster
        float wx = WrapX(-3300.f + 6600.f * Hash(n, cycle, 145) + float(fmod(g_snowWind * push, 6600.0)) +
                         18.f * sinf(t * (1.1f + h3) + h1 * 6.f), -3300.f, 6600.f);
        float wy = top - vy * p * life + 12.f * sinf(t * (2.f + h2) + h3 * 6.f) * (1.f - gust);
        float la = 1.f; bool landed = false;   // (item 33: it lands on the floor - SnowLand)
        if (!SnowLand(wx, wy, wz, top - vy * p * life, vy, push, windV, Hash(n, cycle, 147), &la, &landed)) continue;
        if (wy < -20.f) continue;
        float ax, ay, bx, by;
        // streak length in seconds of motion, per flake 0.4..1.6 x (v2: v1's all-equal dashes looked like rain), and
        // a steeper fall in a gust (the snow is driven down too, not only sideways)
        const float k = landed ? 0.f : (0.015f + 0.045f * gust) * (0.4f + 1.2f * h4);
        const float fallK = vy * (1.f + 2.5f * gust);
        if (!stagelight::Project(wx, wy, wz, &ax, &ay) || !stagelight::Project(wx - windV * push * k, wy + fallK * k, wz, &bx, &by)) continue;
        if (fabsf(ax) > 1.15f || fabsf(ay) > 1.15f) continue;
        {   // close flakes: keep the streak at most 0.18 of the screen width
            float dx = bx - ax, dy = (by - ay) * 0.75f, l = sqrtf(dx * dx + dy * dy);
            if (l > 0.18f) { float s2 = 0.18f / l; bx = ax + (bx - ax) * s2; by = ay + (by - ay) * s2; }
        }
        // size: 2..6 stage units, at least ~1.5 px (v1: 2.5..4.5, min 1.2)
        float sx, sy;
        if (!stagelight::Project(wx, wy + 2.f + 4.f * h1 * h1, wz, &sx, &sy)) continue;
        float w = fmaxf(1.6f, fminf(7.f, fabsf(sy - ay) * 240.f));   // (v3: up to 7 px for the close ones)
        float a = Smooth(0.f, 0.04f, p) * (0.65f + 0.35f * h2) * amt * la;
        uint32_t c = Argb(Clamp01(a), 0.93f, 0.96f, 1.f), e = Argb(Clamp01(a * 0.25f), 0.85f, 0.9f, 1.f);
        if (fabsf(ax - bx) * 320.f < 1.5f && fabsf(ay - by) * 240.f < 1.5f) {
            // barely moving on screen: a small soft diamond, one draw (v3; Dot was 4 draws a flake)
            // (small: up to ~3 px - at w x 0.6 the close ones grew to ~25 px diamonds that read as pale squares)
            float r = fminf(w, 3.f) * 0.5f / 320.f, ry = r * 1.333f;
            const uint32_t ce = Argb(0.f, 0.93f, 0.96f, 1.f);
            Vtx v[4] = {{ax - r, ay, z, 1.f, 0.f, ce, 0}, {ax, ay - ry, z, 1.f, 0.f, c, 0},
                        {ax, ay + ry, z, 1.f, 0.f, c, 0}, {ax + r, ay, z, 1.f, 0.f, ce, 0}};
            blk.Quad(v);
        } else {
            // (shape kept: the TheSplitScreenGuy likes them; v2 thinner - "some of the streaks look too thick": 0.55 x, at most 3 px,
            // the close ones reached 7)
            LineQuad(blk, bx, by, ax, ay, fminf(3.f, fmaxf(1.f, w * 0.55f)), e, c, z);
        }
    }
}

// A ton more thin streaks (TheSplitScreenGuy 2026-11-26: "add a ton more thinner streaks, alongside the existing ones ... don't
// make them have a bulbous end, just draw them as lines" - the existing streaks keep their shape): 2400
// hairlines (1 px, plain lines: one colour end to end), fainter (0.2..0.45), longer than the flakes' (x 1.6) - the wind made visible; short
// and few in the calm (alpha x 0.35 + 0.65 gust), sheets of them in a gust.
void EmitThinStreaks(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    if (!sc.cam) return;
    const float gust = g_gust, windV = 120.f + 900.f * gust;
    const float amt = g_fxNow / 100.f * (0.35f + 0.65f * gust) * ArchSnow();
    if (amt < 0.02f) return;
    constexpr int kN = 2400;
    for (int n = 0; n < kN; n++) {
        if (ZoomThin(n)) continue;   // (Hero Clash: a 1 / zoom share - see ZoomThin)
        float h1 = Hash(n, 1, 171), h2 = Hash(n, 2, 171), h3 = Hash(n, 3, 171), h4 = Hash(n, 4, 171);
        const float vy = 60.f + 60.f * h1, top = 1000.f;
        const float life = (top + 40.f) / vy;
        float p = t / life + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float wz = -1500.f + 2000.f * Hash(n, cycle, 173);
        if (front != (wz > 0.f)) continue;
        const float push = 0.7f + 0.4f * h3;
        float wx = WrapX(-3300.f + 6600.f * Hash(n, cycle, 175) + float(fmod(g_snowWind * push, 6600.0)), -3300.f, 6600.f);
        float wy = top - vy * p * life;
        if (wy < -20.f) continue;
        const float k = (0.03f + 0.07f * gust) * (0.5f + 1.1f * h4);   // seconds of motion
        const float fallK = vy * (1.f + 2.5f * gust);
        float ax, ay, bx, by;
        if (!stagelight::Project(wx, wy, wz, &ax, &ay) || !stagelight::Project(wx - windV * push * k, wy + fallK * k, wz, &bx, &by)) continue;
        if (fabsf(ax) > 1.15f || fabsf(ay) > 1.15f) continue;
        float dx = bx - ax, dy = (by - ay) * 0.75f, l = sqrtf(dx * dx + dy * dy);
        if (l < 0.004f) continue;   // too short to read as a line
        if (l > 0.22f) { float s2 = 0.22f / l; bx = ax + (bx - ax) * s2; by = ay + (by - ay) * s2; }
        float a = Smooth(0.f, 0.04f, p) * (0.2f + 0.25f * h2) * amt;
        uint32_t c = Argb(Clamp01(a), 0.9f, 0.94f, 1.f);
        LineQuad(blk, bx, by, ax, ay, 1.f, c, c, z);
    }
}

// Snowflake sprites (TheSplitScreenGuy 2026-11-26: "make a snowflake design sprite and add those"): a 64 x 64 texture drawn here
// (six arms with two pairs of side branches each, a small hexagon at the centre, a faint glow; white, alpha =
// coverage), registered as engine texture kFlakeTex on the game thread (TakeSnapshot) - only into a free slot, and
// again whenever the engine lost it. EmitFlakes draws 260 of them as tumbling textured quads.
constexpr uint32_t kFlakeTex = 0xF9E;   // between the "?" art (0xF9B) and the name tags (0xFA0..)
void* volatile g_flakeObj = nullptr;    // our engine texture object (null = not made / not ours)
volatile LONG g_flakeReady = 0;

float SegDist(float px, float py, float ax, float ay, float bx, float by) {
    float dx = bx - ax, dy = by - ay;
    float t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy + 1e-6f);
    t = Clamp01(t);
    float ex = ax + dx * t - px, ey = ay + dy * t - py;
    return sqrtf(ex * ex + ey * ey);
}
// N = 64 (the detailed sprite) or 16 (small sprites, drawn about that size: texels ~ pixels). There are no mipmaps,
// so the 64 px picture squeezed to 10..20 px samples as ragged white blobs ("squares" in the captures); the 16 px one
// keeps a clean six-armed star there. Strokes are scaled to stay ~1 px wide at 16.
void MakeFlakeImage(gfx::Image& img, bool thick = false, int N = 64) {
    img.width = img.height = uint32_t(N);
    img.px.assign(size_t(N) * N, 0);
    const float k = N / 64.f, th = (thick ? 2.2f : 1.f) * (N < 64 ? 1.6f : 1.f);   // geometry scale, stroke thickening
    const float c = (N - 1) * 0.5f, R = 29.f * k;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            // 4 x 4 supersampling for clean edges
            float cov = 0.f;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    float px = x + (sx + 0.5f) / 4.f - 0.5f - c, py = y + (sy + 0.5f) / 4.f - 0.5f - c;
                    float d = 1e9f;
                    for (int k = 0; k < 6; k++) {
                        float a = k * 1.0472f + 0.5236f, ca = cosf(a), sa = sinf(a);
                        d = fminf(d, SegDist(px, py, 0.f, 0.f, ca * R, sa * R) - 1.6f * k * th);   // arm
                        for (int b = 0; b < 2; b++) {                                             // side branches
                            float at = b ? 0.68f : 0.4f, len = (b ? 7.f : 9.5f) * k;
                            float bx = ca * R * at, by = sa * R * at;
                            for (int s = -1; s <= 1; s += 2) {
                                float ba = a + s * 1.0472f * 0.95f;
                                d = fminf(d, SegDist(px, py, bx, by, bx + cosf(ba) * len, by + sinf(ba) * len) - 1.1f * k * th);
                            }
                        }
                        d = fminf(d, sqrtf((px - ca * R) * (px - ca * R) + (py - sa * R) * (py - sa * R)) - 2.f * k * th);   // tips
                    }
                    // centre hexagon (ring)
                    float r = sqrtf(px * px + py * py);
                    d = fminf(d, fabsf(r - 5.f * k) - 1.2f * k * th);
                    if (d <= 0.f) cov += 1.f;
                    else if (d < 1.f) cov += 1.f - d;
                }
            cov /= 16.f;
            float r = sqrtf((x - c) * (x - c) + (y - c) * (y - c));
            float glow = 0.18f * Clamp01(1.f - r / (31.f * k));
            float a = fminf(1.f, cov + glow * (1.f - cov));
            uint32_t A = uint32_t(a * 255.f + 0.5f);
            // premultiplied: RGB = A (white x alpha), black where clear. v1 stored white everywhere with A = 0
            // outside the flake; in later captures the sprites drew as pale squares with the flake inside - the
            // see-through parts adding their white, as a premultiplied blend does. Premultiplied is right for both.
            img.px[size_t(y) * N + x] = (A << 24) | (A << 16) | (A << 8) | A;   // bytes R, G, B, A
        }
}
// The small sprite (64 x 64, thicker strokes) for flakes drawn under ~16 px (TheSplitScreenGuy 2026-11-26: the close ones down to
// 30 % "while maintaining their shape" - the thin-stroked picture squeezed that small loses its branches).
constexpr uint32_t kFlakeTexSmall = 0xF9F;
void* volatile g_flakeObjSmall = nullptr;
volatile LONG g_flakeSmallReady = 0;
// One texture slot: made into an empty slot (or kept when it's ours), else none.
bool EnsureTexSlot(uint32_t id, bool thick, void* volatile* mine, gfx::Image** img) {
    void* obj = gfx::EngineTexture(id);
    if (obj && obj == *mine) return true;
    if (obj) return false;   // the slot is someone else's
    obj = gfx::CreateTexture(id, 64, 64);
    if (!obj) return false;
    if (!*img) { *img = new gfx::Image(); MakeFlakeImage(**img, thick); }
    if (!gfx::Write(obj, **img)) return false;
    *mine = obj;
    return true;
}
// Game thread (TakeSnapshot), while on the glacier: make / remake the texture. One 128 x 64 atlas: the thin-stroked
// snowflake on the left half, the thick-stroked one (for small sprites) on the right (v2 used a second texture slot,
// 0xF9F, and those sprites drew as plain white squares - a second slot didn't take the picture here).
gfx::Image* MakeFlakeAtlas() {
    gfx::Image a, b;
    MakeFlakeImage(a, false);
    MakeFlakeImage(b, true);
    auto* img = new gfx::Image();
    img->width = 128; img->height = 64;
    img->px.assign(128 * 64, 0);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            img->px[size_t(y) * 128 + x] = a.px[size_t(y) * 64 + x];
            img->px[size_t(y) * 128 + 64 + x] = b.px[size_t(y) * 64 + x];
        }
    return img;
}
// v4: back to the one 64 x 64 thin-stroked texture that drew correctly (both the second 32 x 32 slot and a 128 x 64
// atlas drew as plain white squares - cause not found; MakeFlakeAtlas / EnsureTexSlot are kept for a later look).
// Small sprites use the same picture (g_flakeSmallReady stays 0).
// v5: + the 16 x 16 picture in 0xF9F for small sprites (the "squares" were the 64 px picture minified, not a broken
// texture).
// Checks over the first ~2 s after creation (every 15th call): read the texture back; while its corner (which our
// picture leaves clear) still reads opaque, write the picture again. The read-back right after the first write
// showed the whole texture opaque white (FFFFFFFF) - the write doesn't stick at first (the engine seems to set up
// the GPU texture later, from its own blank contents), which is what drew the sprites as pale squares.
int g_texChecks[2] = {}, g_texCall[2] = {};
bool EnsureOneTex(uint32_t id, int n, void* volatile* mine, gfx::Image** img) {
    void* obj = gfx::EngineTexture(id);
    const int ci = id == kFlakeTex ? 0 : 1;
    if (obj && obj == *mine) {
        if (g_texChecks[ci] < 8 && ++g_texCall[ci] % 15 == 0) {
            g_texChecks[ci]++;
            gfx::Image chk;
            if (gfx::Read(obj, &chk) && !chk.px.empty() && (chk.px[0] >> 24) != 0 && *img) {
                bool ok = gfx::Write(obj, **img);
                Logf("atmos: snowflake texture %03X still blank (corner %08X) - written again%s", id, chk.px[0], ok ? "" : " (failed)");
            } else if (!chk.px.empty()) {
                Logf("atmos: snowflake texture %03X holds the picture (corner %08X, centre %08X)", id, chk.px[0],
                     chk.px[size_t(chk.height / 2) * chk.width + chk.width / 2]);
                g_texChecks[ci] = 99;   // done
            }
        }
        return true;
    }
    static int logged[2] = {};
    int li = id == kFlakeTex ? 0 : 1;
    if (obj) {   // someone else's slot
        if (!logged[li]) { logged[li] = 1; Logf("atmos: snowflake texture %03X: the slot is taken by another texture - no sprites", id); }
        return false;
    }
    obj = gfx::CreateTexture(id, uint32_t(n), uint32_t(n));
    if (!obj) {
        if (!logged[li]) { logged[li] = 1; Logf("atmos: snowflake texture %03X: create failed", id); }
        return false;
    }
    if (!*img) { *img = new gfx::Image(); MakeFlakeImage(**img, false, n); }
    if (!gfx::Write(obj, **img)) { Logf("atmos: snowflake texture %03X: write failed", id); return false; }
    *mine = obj;
    {   // diagnostics: read it back (the sprites drew as plain squares)
        gfx::Image chk;
        if (gfx::Read(obj, &chk))
            Logf("atmos: snowflake texture %03X made: %ux%u fmt %d, centre %08X, corner %08X, mid-arm %08X", id, chk.width,
                 chk.height, gfx::LastFormat(), chk.px.empty() ? 0u : chk.px[size_t(chk.height / 2) * chk.width + chk.width / 2],
                 chk.px.empty() ? 0u : chk.px[0], chk.px.empty() ? 0u : chk.px[size_t(chk.height / 4) * chk.width + chk.width / 2]);
        else
            Logf("atmos: snowflake texture %03X made, read-back failed", id);
    }
    return true;
}
void EnsureFlakeTex() {
    static gfx::Image* img64 = nullptr;
    static gfx::Image* img16 = nullptr;
    __try {
        g_flakeReady = EnsureOneTex(kFlakeTex, 64, &g_flakeObj, &img64) ? 1 : 0;
        g_flakeSmallReady = EnsureOneTex(kFlakeTexSmall, 16, &g_flakeObjSmall, &img16) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_flakeReady = g_flakeSmallReady = 0;
    }
}

// The sprite flakes: tumbling (turning + a squash for the tilt), 9..30 px, nearer ones bigger; the wind pushes them
// like the small flakes; fewer / fainter in a strong gust (the driven streaks take over then).
void EmitFlakes(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    // v6: drawn from lines (no texture): the engine texture never took our picture (read-backs stayed opaque white
    // after every write, so the sprites drew as pale squares) - three crossing lines = six arms, bigger flakes add a
    // pair of side branches per arm; crisp at any size, tumbling kept (the arms squash with the tilt).
    if (!sc.cam) return;
    const float amt = g_fxNow / 100.f * (1.f - 0.6f * Smooth(0.5f, 1.f, g_gust)) * ArchSnow();
    if (amt < 0.02f) return;
    constexpr int kN = 300;   // (v2: 260 -> 450, TheSplitScreenGuy: "increase snowflake density"; v6 300: 3..15 lines each)
    for (int n = 0; n < kN; n++) {
        if (ZoomThin(n)) continue;   // (Hero Clash: a 1 / zoom share - see ZoomThin)
        float h1 = Hash(n, 1, 161), h2 = Hash(n, 2, 161), h3 = Hash(n, 3, 161), h4 = Hash(n, 4, 161);
        const float vy = 45.f + 45.f * h1, top = 1000.f;
        const float life = (top + 60.f) / vy;
        float p = t / life + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float wz = (n % 3 == 0) ? 120.f + 420.f * Hash(n, cycle, 163) : -1200.f + 1600.f * Hash(n, cycle, 163);
        if (front != (wz > 0.f)) continue;
        const float push = 0.5f + 0.3f * h3;
        float wx = WrapX(-3300.f + 6600.f * Hash(n, cycle, 165) + float(fmod(g_snowWind * push, 6600.0)) +
                         30.f * sinf(t * (0.8f + 0.6f * h3) + h1 * 6.f), -3300.f, 6600.f);
        float wy = top - vy * p * life + 20.f * sinf(t * (1.3f + h2) + h4 * 6.f);
        float la = 1.f; bool landed = false;   // (item 33: it lands on the floor - SnowLand)
        {
            const float windV = 120.f + 900.f * g_gust;
            if (!SnowLand(wx, wy, wz, top - vy * p * life, vy, push, windV, Hash(n, cycle, 167), &la, &landed)) continue;
        }
        if (wy < -30.f) continue;
        float cx, cy, ex, ey;
        if (!stagelight::Project(wx, wy, wz, &cx, &cy)) continue;
        if (fabsf(cx) > 1.1f || fabsf(cy) > 1.1f) continue;
        if (!stagelight::Project(wx + 10.f + 8.f * h4, wy, wz, &ex, &ey)) continue;
        // half size, NDC x (v2: 10 % smaller and the closest capped at 24 instead of 30 - TheSplitScreenGuy: "a little too big,
        // at least the ones closest to the camera")
        float r = fminf(24.f, fmaxf(8.f, fabsf(ex - cx) * 320.f * 0.9f)) / 320.f;
        // the close band (1 in 3, nearest the camera): 30 % of that (TheSplitScreenGuy 2026-11-26: "the snowflakes closest to the
        // camera look too big, ... shrink them to 30% of their size while maintaining their shape")
        if (n % 3 == 0) r *= 0.3f;
        const bool smallTex = r * 320.f < 10.f && g_flakeSmallReady;   // under ~20 px across: the 16 px picture
        float spin = landed ? h3 * 6.28f : t * (0.6f + 1.2f * h1) * (h2 > 0.5f ? 1.f : -1.f) + h3 * 6.28f;
        float tilt = landed ? 0.3f : 0.55f + 0.45f * fabsf(cosf(t * (0.7f + 0.8f * h4) + h2 * 6.f));   // tumbling squash (landed: lying flat)
        float ca = cosf(spin), sa = sinf(spin);
        float a = Smooth(0.f, 0.05f, p) * (0.55f + 0.4f * h4) * amt * la;
        uint32_t col = Argb(Clamp01(a), 0.92f, 0.96f, 1.f);
        (void)smallTex;
        // a point of the flake's own frame (u along, v across, -1..1) on screen: turned by the spin, squashed by the tilt
        auto P = [&](float u, float v, float* x, float* y) {
            float lx = u * r, ly = v * r * tilt;
            *x = cx + lx * ca - ly * sa;
            *y = cy + (lx * sa + ly * ca) * 1.333f;
        };
        const float px = r * 320.f;                       // radius in px of the 640 x 480 picture
        const float lw = px < 6.f ? 1.f : px < 12.f ? 1.2f : 1.5f;
        for (int k = 0; k < 3; k++) {                     // three crossing lines = six arms
            float an = k * 1.0472f, cu = cosf(an), sv = sinf(an), x0, y0, x1, y1;
            P(-cu, -sv, &x0, &y0); P(cu, sv, &x1, &y1);
            LineQuad(blk, x0, y0, x1, y1, lw, col, col, z);
        }
        if (px >= 7.f)                                    // side branches: a V on each arm at 60 % of its length
            for (int k = 0; k < 6; k++) {
                float an = k * 1.0472f, cu = cosf(an), sv = sinf(an);
                float bx = cu * 0.6f, by = sv * 0.6f;
                for (int s = -1; s <= 1; s += 2) {
                    float ba = an + s * 0.9f, x0, y0, x1, y1;
                    P(bx, by, &x0, &y0); P(bx + cosf(ba) * 0.32f, by + sinf(ba) * 0.32f, &x1, &y1);
                    LineQuad(blk, x0, y0, x1, y1, lw * 0.85f, col, col, z);
                }
            }
    }
}

// ---- Glacier: the arch's shadow and the aurora on the floor and the fighters (TheSplitScreenGuy 2026-11-26: "an aurora borealis
// shader on the stage floor as well as the characters (world space)"; "there is an arch the floor appears to move under
// ... if it doesn't [have a shadow], we should add one, and adjust the lighting and lessen the streaks while it is under
// there" - the vanilla game draws none: the floor stays white under it) ----------------------------------------------
// The floor is only a few big polygons (16 pieces, 80 vertices), too coarse to shade per vertex, so both go on a
// floor grid of our own (kAGX x kAGZ points at height 0, stage x round the camera, depth -1400..+300), drawn as flat
// quads in the back layer. Arch cover: from each grid point a ray straight up; covered when any of the stage's own
// triangles (transformed by its model matrix - the scenery moves) lies over it between 150 and 5000 units up. Blurred
// once, eased over time (g_archCover = the share covered round the camera). Aurora: drifting bands of green / violet
// in stage x / z (Aurora()), the same on the fighters at each corner's stage position.
// (v5: 61 points over 4.4 half-widths, was 41 over 2.7 - the anchor on the left, x ~-680, was outside the grid)
// (v6, TheSplitScreenGuy: "a piece of an arch at the top left of the screen [at the match start] ... the shadows for this one,
// but only on the part of the stage that goes underneath": that piece (C11, x -4400..-700, 700..3000 up, passing
// ~5..8 s in) shades the far-left floor, which the grid didn't reach - now 81 points over 8.4 half-widths
// (+-1344 at zoom 1: the floor's visible width at z -2600) and depth -2600..+300 in 13 rows)
// v7 (TheSplitScreenGuy circled it: the band across the top left at the match start - not the leaning pillar in front of
// it; a moving piece, C11, x -5800..-1230, 1800..3100 up, approaching from z -11000): its shadow lands left of and
// behind the v6 grid (only a thin strip touched it) - now +-8 half-widths (+-2560 at zoom 1) and depth
// -7000..+300, so the floor and the low scenery under it on screen (the moving walls on the left) darken as it
// passes. The aurora tint stays on the old area (EmitFloorGrid).
constexpr int kAGX = 121, kAGZ = 25;
constexpr float kAGZ0 = -7000.f, kAGZ1 = 300.f;
float g_cover[kAGZ][kAGX];
float g_coverEase[kAGZ][kAGX];
// v8: the top-left band's (C11) shade, straight down, on a grid of its own (the same points): read at (x, z)
// directly, while the main arch's (slanted) grid is read at z + kArchSlant x height
float g_coverDownEase[kAGZ][kAGX];
float g_coverMax = 0.f;   // the largest eased cover on the grid this frame (ArchShadePrim skips work when ~0)
ULONGLONG g_archScanTick = 0;   // when ArchScan last ran (ArchFloorShade: stale = no shade)
float g_aGridX0 = 0.f, g_aGridDX = 1.f;
// The arch's light direction: a point at height h shades the floor at z + kArchSlant x h (see ArchScan v4).
constexpr float kArchSlant = 1.3f;

float AGridZ(int j) { return kAGZ0 + (kAGZ1 - kAGZ0) * j / (kAGZ - 1); }

// Colour and strength of the aurora at stage (x, z) and time t: bands drifting slowly sideways, rippled by depth,
// green fading to violet along x. rgb at full value; returns the strength 0..1.
float Aurora(float x, float z, float t, float* r, float* g, float* b) {
    float ph = x / 950.f + 0.55f * sinf(z / 650.f + t * 0.13f) + t * 0.05f;
    float b1 = 0.5f + 0.5f * sinf(ph * 6.2832f);
    float ph2 = x / 410.f - 0.4f * sinf(z / 380.f - t * 0.21f) - t * 0.08f;
    float b2 = 0.5f + 0.5f * sinf(ph2 * 6.2832f);
    float s = Smooth(0.45f, 1.f, b1) * (0.55f + 0.45f * b2);
    float pulse = 0.75f + 0.25f * sinf(t * 0.35f + x / 3000.f);
    float mixv = 0.5f + 0.5f * sinf(x / 2600.f + t * 0.04f + 1.f);   // 0 green .. 1 violet
    *r = 0.25f + 0.5f * mixv; *g = 1.f - 0.6f * mixv; *b = 0.55f + 0.45f * mixv;
    return Clamp01(s * pulse);
}

// The arch cover on the grid, from the frame's stage prims (entries before the first flat projection).
void ArchScan(const uint8_t* buf, const Plan& pl, const PoolScene& sc) {
    g_aGridX0 = sc.world.camX - 8.f * sc.world.halfW;
    g_aGridDX = 16.f * sc.world.halfW / (kAGX - 1);
    float cov[kAGZ][kAGX] = {};
    float covD[kAGZ][kAGX] = {};
    // v2: every 3D prim up to the fighters' sprites, not only the first stage group (before the first flat
    // projection): the moving scenery (the arch) may come in the 3D group after the HUD's flat block - v1 found the
    // arch for under a second while it was overhead for several. Prims under a flat projection are skipped.
    const int end = pl.ins >= 0 ? pl.ins : (pl.flatProj >= 0 ? pl.flatProj : 0);
    const float* model = nullptr;
    bool flat = false;
    // [debug] moveLog = 1: every 2 s a dump of the frame's 3D prims (world bbox after the model matrix) - to find
    // where the arch is drawn
    static ULONGLONG lastDump = 0;
    const bool dump = g_archDump && GetTickCount64() - lastDump > 2000;
    if (dump) { lastDump = GetTickCount64(); Logf("atmos: prim dump: %d entries, ins %d, flatProj %d", int(pl.off.size()), pl.ins, pl.flatProj); }
    struct Agg { uint32_t tex; bool flat; int n, first, last; float mn[3], mx[3]; };
    static Agg agg[64];
    int nAgg = 0;
    __try {
        const float* dm = nullptr;
        bool dflat = false;
        for (int i = 0; dump && i < int(pl.off.size()); i++) {
            auto* h = reinterpret_cast<const uint32_t*>(buf + pl.off[size_t(i)]);
            if (h[0] == 7 && h[1] == 0x40) { dm = reinterpret_cast<const float*>(h + 6); continue; }
            if (h[0] == 4 && h[1] == 0x80) { dm = nullptr; dflat = Flat(reinterpret_cast<const float*>(h + 6)); continue; }
            if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] / h[2] != 40) continue;
            float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
            for (uint32_t v = 0; v < h[2] && v < 4096; v++) {
                const float* q = reinterpret_cast<const float*>(h + 6) + v * 10;
                float o[3];
                if (dm) for (int c = 0; c < 3; c++) o[c] = q[0] * dm[c] + q[1] * dm[4 + c] + q[2] * dm[8 + c] + dm[12 + c];
                else for (int c = 0; c < 3; c++) o[c] = q[c];
                for (int c = 0; c < 3; c++) { mn[c] = fminf(mn[c], o[c]); mx[c] = fmaxf(mx[c], o[c]); }
            }
            const uint32_t tx = h[3] & 0xFFFF;
            // per texture (and flat / 3D): prims, first / last index, world bbox
            int a = 0;
            while (a < nAgg && !(agg[a].tex == tx && agg[a].flat == dflat)) a++;
            if (a == nAgg) {
                if (nAgg == 64) continue;
                agg[nAgg++] = {tx, dflat, 0, i, i, {1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
            }
            agg[a].n++; agg[a].last = i;
            for (int c = 0; c < 3; c++) { agg[a].mn[c] = fminf(agg[a].mn[c], mn[c]); agg[a].mx[c] = fmaxf(agg[a].mx[c], mx[c]); }
        }
        for (int q = 0; q < nAgg; q++)
            Logf("atmos:  tex %X %s n%d [%d..%d] x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f", agg[q].tex,
                 agg[q].flat ? "FLAT" : "3D", agg[q].n, agg[q].first, agg[q].last, agg[q].mn[0], agg[q].mx[0],
                 agg[q].mn[1], agg[q].mx[1], agg[q].mn[2], agg[q].mx[2]);
        for (int i = 0; i < end; i++) {
            auto* h = reinterpret_cast<const uint32_t*>(buf + pl.off[size_t(i)]);
            if (h[0] == 7 && h[1] == 0x40) { model = reinterpret_cast<const float*>(h + 6); continue; }
            if (h[0] == 4) { model = nullptr; if (h[1] == 0x80) flat = Flat(reinterpret_cast<const float*>(h + 6)); continue; }
            if (flat) continue;
            if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] / h[2] != 40) continue;
            const uint32_t cnt = h[2] < 2048 ? h[2] : 2048;
            const bool strip = (h[0] & 1) == 0;
            const uint32_t ntri = strip ? (cnt >= 3 ? cnt - 2 : 0) : cnt / 3;
            auto P = [&](uint32_t v, float* o) {
                const float* q = reinterpret_cast<const float*>(h + 6) + v * 10;
                if (model) {
                    o[0] = q[0] * model[0] + q[1] * model[4] + q[2] * model[8] + model[12];
                    o[1] = q[0] * model[1] + q[1] * model[5] + q[2] * model[9] + model[13];
                    o[2] = q[0] * model[2] + q[1] * model[6] + q[2] * model[10] + model[14];
                } else { o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; }
            };
            for (uint32_t k = 0; k < ntri; k++) {
                float a[3], b[3], c[3];
                if (strip) { P(k, a); P(k + 1, b); P(k + 2, c); } else { P(3 * k, a); P(3 * k + 1, b); P(3 * k + 2, c); }
                float mny = fminf(a[1], fminf(b[1], c[1])), mxy = fmaxf(a[1], fmaxf(b[1], c[1]));
                // v4 (the prim dump, 2026-11-26): the arch is texture C18 pieces 400..3300 up, sliding towards the
                // camera with the rest of the scenery at ~2000 units/s; the static rocks behind the fighters (up to
                // ~700 up) made a constant false 10% cover - only geometry reaching above 900 counts now.
                if (mny < 150.f || mxy < 900.f || mxy > 20000.f) continue;
                // v2: the shadow falls along a light from behind and above (the glacier's backlit sky, the aurora),
                // not straight down: each vertex goes to the floor at z + kSlant x height. Straight down, the arch's
                // shadow only touched the floor in view for under a second (it is off the top of the screen once it
                // is right overhead); slanted, it sweeps over the visible floor while the arch is in view.
                // v3: the slant reversed: the arch passes between the fighters and the camera (z ~ +300..+800, the
                // rows showed it), so light from the camera's side and above (-0.9) throws its shadow back onto the
                // floor round the fighters while it's overhead; +0.8 sent it towards the camera, where no floor is.
                // v4: wrong again - the dump shows the arch only sits at the top of the screen while it is still far
                // ahead (z ~-5000..-3000); right over the fighters it is out of view. Light from the bright sky behind
                // it (+1.3: a piece 2500 up at z -3300 shades z 0) lines the shadow up with what the player sees.
                // v7: the top-left band (C11) straight down - the TheSplitScreenGuy wants its shade "only on the part of the stage
                // that goes underneath" it; slanted, a piece that high threw it thousands of units forward
                const bool down = (h[3] & 0xFFFF) == 0xC11;
                float (*cv)[kAGX] = down ? covD : cov;
                if (!down) { a[2] += kArchSlant * a[1]; b[2] += kArchSlant * b[1]; c[2] += kArchSlant * c[1]; }
                float x0 = fminf(a[0], fminf(b[0], c[0])), x1 = fmaxf(a[0], fmaxf(b[0], c[0]));
                float z0 = fminf(a[2], fminf(b[2], c[2])), z1 = fmaxf(a[2], fmaxf(b[2], c[2]));
                int i0 = int(ceilf((x0 - g_aGridX0) / g_aGridDX)), i1 = int(floorf((x1 - g_aGridX0) / g_aGridDX));
                if (i1 < 0 || i0 >= kAGX) continue;
                if (i0 < 0) i0 = 0;
                if (i1 >= kAGX) i1 = kAGX - 1;
                // xz barycentric test
                float d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
                if (fabsf(d) < 1e-3f) continue;
                for (int j = 0; j < kAGZ; j++) {
                    float pz = AGridZ(j);
                    if (pz < z0 || pz > z1) continue;
                    for (int ii = i0; ii <= i1; ii++) {
                        if (cv[j][ii] >= 1.f) continue;
                        float px = g_aGridX0 + ii * g_aGridDX;
                        float l1 = ((b[2] - c[2]) * (px - c[0]) + (c[0] - b[0]) * (pz - c[2])) / d;
                        float l2 = ((c[2] - a[2]) * (px - c[0]) + (a[0] - c[0]) * (pz - c[2])) / d;
                        if (l1 >= 0.f && l2 >= 0.f && l1 + l2 <= 1.f) cv[j][ii] = 1.f;
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    // blur once (soft edges), ease over time (no popping when the arch's edge crosses a grid line)
    float sum = 0.f, wsum = 0.f;
    g_coverMax = 0.f;
    g_archScanTick = GetTickCount64();
    for (int j = 0; j < kAGZ; j++)
        for (int i = 0; i < kAGX; i++) {
            float s = 0.f, w = 0.f;
            for (int dj = -1; dj <= 1; dj++)
                for (int di = -1; di <= 1; di++) {
                    int jj = j + dj, ii = i + di;
                    if (jj < 0 || jj >= kAGZ || ii < 0 || ii >= kAGX) continue;
                    float k = (di == 0 && dj == 0) ? 2.f : 1.f;
                    s += cov[jj][ii] * k; w += k;
                }
            g_cover[j][i] = s / w;
            g_coverEase[j][i] += (g_cover[j][i] - g_coverEase[j][i]) * 0.25f;
            {   // the band's straight-down grid: blurred and eased the same way
                float sd = 0.f, wd = 0.f;
                for (int dj = -1; dj <= 1; dj++)
                    for (int di = -1; di <= 1; di++) {
                        int jj = j + dj, ii = i + di;
                        if (jj < 0 || jj >= kAGZ || ii < 0 || ii >= kAGX) continue;
                        float k = (di == 0 && dj == 0) ? 2.f : 1.f;
                        sd += covD[jj][ii] * k; wd += k;
                    }
                g_coverDownEase[j][i] += (sd / wd - g_coverDownEase[j][i]) * 0.25f;
                g_coverMax = fmaxf(g_coverMax, g_coverDownEase[j][i]);
            }
            g_coverMax = fmaxf(g_coverMax, g_coverEase[j][i]);
            float px = g_aGridX0 + i * g_aGridDX, pz = AGridZ(j);
            if (fabsf(px - sc.world.camX) < 0.7f * sc.world.halfW && pz > -600.f && pz < 250.f) { sum += g_coverEase[j][i]; wsum += 1.f; }
        }
    float target = wsum > 0.f ? sum / wsum : 0.f;
    g_archCover += (target - g_archCover) * (target > g_archCover ? 0.08f : 0.03f);   // (lingers a little after it)
    {   // diagnostics: once a second while anything is covered, the covered share per depth row (far -> near)
        static ULONGLONG last = 0;
        float any = 0.f;
        char rows[192] = {};
        size_t o = 0;
        for (int j = 0; j < kAGZ; j++) {
            float rs = 0.f;
            for (int i = 0; i < kAGX; i++) rs += cov[j][i];
            rs /= kAGX;
            any = fmaxf(any, rs);
            o += size_t(sprintf_s(rows + o, sizeof(rows) - o, " %.2f", rs));
        }
        if (any > 0.f && GetTickCount64() - last > 1000) {
            last = GetTickCount64();
            Logf("atmos: arch cover rows (z -7000 .. +300):%s, overall %.2f", rows, g_archCover);
        }
    }
}
float CoverAt(float x, float z);
float CoverDownAt(float x, float z);
// Glacier props under the arch (TheSplitScreenGuy 2026-11-26: "additional pieces of the stage that need to be darkened as well.
// The frozen ship mast in the center, ... an anchor to the left, as well as smaller ice chunks in front that bob up
// and down"): every stage prim's vertex colour is multiplied down by the arch's cover where the arch's light ray
// through it meets the floor grid (z + kArchSlant x height; depth clamped onto the grid, so props just in front of /
// behind it still follow the nearest row). Not: the floor (texture C16: the floor grid shades it already), the sky
// planes (FFFF) and the moving scenery itself (C11..C15, C18, C1A: the arch and the walls sliding past).
void ArchShadePrim(uint8_t* e, const float* m) {
    auto* h = reinterpret_cast<const uint32_t*>(e);
    if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] / h[2] != 40) return;
    const uint32_t tx = h[3] & 0xFFFF;
    // v2 (TheSplitScreenGuy: "the mast ... making the x shape in the center remains lit under the arch"): the X mast is C18 like
    // the arch (static pieces at z ~-2000..-1000, up to ~700 high), so no texture rule for the scenery any more -
    // by position instead (below): near the fighters' depth and low; the far / tall moving pieces fall outside.
    if (tx == 0xFFFF || tx == 0xC16) return;
    static const float kId[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (!m) m = kId;
    const float amt = g_fxNow / 100.f;
    for (uint32_t v = 0; v < h[2]; v++) {
        float* q = reinterpret_cast<float*>(e + 0x18 + v * 40);
        const float px = q[0] * m[0] + q[1] * m[4] + q[2] * m[8] + m[12];
        const float py = q[0] * m[1] + q[1] * m[5] + q[2] * m[9] + m[13];
        const float pz = q[0] * m[2] + q[1] * m[6] + q[2] * m[10] + m[14];
        if (pz < -7000.f || pz > 900.f || py > 2500.f) continue;   // (far / very tall pieces)
        float cov = 0.f;
        if (py <= 1000.f) {   // the main arch, along its slanted light (props round the fighters)
            float zf = pz + kArchSlant * (py > 0.f ? py : 0.f);
            zf = fminf(kAGZ1 - 1.f, fmaxf(kAGZ0 + 1.f, zf));
            cov = CoverAt(px, zf);
        }
        // v8: the top-left band, straight down: whatever lies under it (the ice and cliffs on the left, up to 2500)
        if (tx != 0xC11) cov = fmaxf(cov, CoverDownAt(px, pz));   // (not the band itself: always over its own shade)
        if (cov < 0.01f) continue;
        const float dark = 1.f - 0.5f * cov * amt;   // (the floor grid: alpha 0.5 of a dark blue - about the same)
        uint32_t& c = reinterpret_cast<uint32_t*>(q)[8];
        uint32_t o = c & 0xFF000000u;
        for (int k = 0; k < 3; k++) {
            const int sh = 16 - 8 * k;
            // a little bluer than grey: blue keeps 10 % more (the floor grid's shadow colour is dark blue)
            const float f = k == 2 ? fminf(1.f, dark + 0.1f * (1.f - dark)) : dark;
            o |= uint32_t(float((c >> sh) & 0xFF) * f + 0.5f) << sh;
        }
        c = o;
    }
}
// The cover at stage (x, z) from a grid (0 outside it): the main arch's (slanted - CoverAt) or the band's
// (straight down - CoverDownAt).
float GridAt(const float (*g)[kAGX], float x, float z) {
    float fi = (x - g_aGridX0) / g_aGridDX, fj = (z - kAGZ0) / (kAGZ1 - kAGZ0) * (kAGZ - 1);
    if (fi < 0.f || fj < 0.f || fi > kAGX - 1 || fj > kAGZ - 1) return 0.f;
    int i = int(fi), j = int(fj);
    if (i >= kAGX - 1) i = kAGX - 2;
    if (j >= kAGZ - 1) j = kAGZ - 2;
    float u = fi - i, v = fj - j;
    float a = g[j][i] + (g[j][i + 1] - g[j][i]) * u;
    float b = g[j + 1][i] + (g[j + 1][i + 1] - g[j + 1][i]) * u;
    return a + (b - a) * v;
}
float CoverAt(float x, float z) { return GridAt(g_coverEase, x, z); }
float CoverDownAt(float x, float z) { return GridAt(g_coverDownEase, x, z); }

// The floor grid: the aurora's tint on the floor, as flat quads (alpha blended). (The arch's shadow moved to
// shadow.cpp's depth-tested block in v8.)
// v9 (2026-12-04, TheSplitScreenGuy: "the snow really slowed the game down" on the Deck - this was the costliest part, 1.2 ms a
// frame on the PC): only the grid points the tint can reach (x camera +-2.2 half-widths, depth -1400..+300, one point
// of margin) are projected and coloured - v8 still did all 121 x 25 of the arch's widened grid - and each point's
// colour is worked out once, not once per quad corner. Same points, same colours: the same picture.
void EmitFloorGrid(Block& blk, const PoolScene& sc, float t, float z) {
    if (!sc.cam) return;
    const float amt = g_fxNow / 100.f;
    if (amt <= 0.f) return;
    int i0 = int(floorf((sc.world.camX - 2.2f * sc.world.halfW - g_aGridX0) / g_aGridDX)) - 1;
    int i1 = int(ceilf((sc.world.camX + 2.2f * sc.world.halfW - g_aGridX0) / g_aGridDX)) + 1;
    int j0 = int(floorf((-1400.f - kAGZ0) / (kAGZ1 - kAGZ0) * (kAGZ - 1))) - 1;
    int j1 = kAGZ - 1;
    if (i0 < 0) i0 = 0;
    if (i1 > kAGX - 1) i1 = kAGX - 1;
    if (j0 < 0) j0 = 0;
    if (i1 <= i0 || j1 <= j0) return;
    static float nx[kAGZ][kAGX], ny[kAGZ][kAGX];
    static uint32_t col[kAGZ][kAGX];
    static bool ok[kAGZ][kAGX], lit[kAGZ][kAGX];
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            const float px = g_aGridX0 + i * g_aGridDX, pz = AGridZ(j);
            ok[j][i] = stagelight::Project(px, 0.f, pz, &nx[j][i], &ny[j][i]);
            const float ax = fabsf(px - sc.world.camX) / sc.world.halfW;
            const float old = (1.f - Smooth(1.9f, 2.2f, ax)) * Smooth(-1400.f, -975.f, pz) * (1.f - Smooth(-20.f, 300.f, pz));
            float a = 0.f, r = 0.f, g = 0.f, b = 0.f;
            if (old > 0.f) {
                const float s = Aurora(px, pz, t, &r, &g, &b);
                a = 0.32f * s * (1.f - 0.85f * g_coverEase[j][i]) * old * amt;
            }
            col[j][i] = Argb(Clamp01(a), r * 0.7f, g * 0.85f, b * 0.8f);   // a little deeper than the light
            lit[j][i] = a > 0.01f;
        }
    blk.State(1, kAlpha);
    for (int j = j0; j < j1; j++)
        for (int i = i0; i < i1; i++) {
            if (!ok[j][i] || !ok[j][i + 1] || !ok[j + 1][i] || !ok[j + 1][i + 1]) continue;
            if (!lit[j][i] && !lit[j][i + 1] && !lit[j + 1][i] && !lit[j + 1][i + 1]) continue;
            const int ci[4] = {i, i, i + 1, i + 1}, cj[4] = {j + 1, j, j + 1, j};   // TL BL TR BR (far row = top)
            Vtx v[4];
            for (int k = 0; k < 4; k++) v[k] = {nx[cj[k]][ci[k]], ny[cj[k]][ci[k]], z, 1.f, 0.f, col[cj[k]][ci[k]], 0};
            blk.Quad(v);
        }
    blk.State(1, kAlpha);
}

// The fighters' share: a tile vertex at NDC (x, y) -> its stage position (x from the view, height via the stage
// camera, depth 0) -> the aurora there added through the offset colour (the sprite shaders add it), dimmed under the
// arch; and the arch's shade (multiplied into the vertex colour).
void AuroraVertex(Vtx& v, float t) {
    float wx = g_view.camX + v.x * g_view.halfW;
    float ax, ay, bx, by;
    float wy = 100.f;
    if (stagelight::Project(wx, 0.f, 0.f, &ax, &ay) && stagelight::Project(wx, 200.f, 0.f, &bx, &by) && fabsf(by - ay) > 1e-4f)
        wy = 200.f * (v.y - ay) / (by - ay);
    float r, g, b;
    float s = Aurora(wx, -200.f + wy * 0.6f, t, &r, &g, &b);   // (height ripples the bands like the floor's depth)
    float cov = CoverAt(wx, 0.f);
    float k = 70.f * s * (1.f - 0.85f * cov) * (g_fxNow / 100.f);
    auto add = [&](int sh, float a) {
        int c = int((v.offset >> sh) & 255) + int(a * k);
        v.offset = (v.offset & ~(255u << sh)) | (uint32_t(c > 255 ? 255 : c) << sh);
    };
    add(16, r); add(8, g); add(0, b);
    const float dark = 1.f - 0.3f * cov;   // under the arch: darker
    uint32_t c = v.argb & 0xFF000000u;
    for (int q = 0; q < 3; q++) {
        int shf = 16 - 8 * q;
        float x = float((v.argb >> shf) & 0xFF) * dark + 0.5f;
        c |= uint32_t(x > 255.f ? 255.f : x) << shf;
    }
    v.argb = c;
}

// The blizzard haze: rushing with the wind (u follows g_snowWind), densest near the floor, more in a gust.
void BuildSnowField(Field& f, const PoolScene& sc, float t, bool front) {
    const float amt = g_fxNow / 100.f * (0.4f + 0.6f * ArchSnow());   // (the haze thins less than the falling snow)
    const float gust = g_gust;
    const float shift = float(fmod(g_snowWind, 100000.0)) / 300.f;
    // Hero Clash zoomed out: the haze thins towards the top of the screen so the darkened sky top shows (TheSplitScreenGuy,
    // 2026-12-04: "in the original i kinda like how top of the screen was darker") - 0 at zoom 1, full at zoom 3.
    const float topThin = 0.85f * Clamp01((Zoom() - 1.f) * 0.5f);
    for (int i = 0; i < GX; i++) {
        float x = GridX(i);
        float wx = sc.world.camX + x * sc.world.halfW;
        float yF, yU;
        FloorY(sc, wx, 400.f, &yF, &yU);
        float span = yU - yF;
        if (!(span > 0.02f)) span = 0.5f;
        float u = wx / 300.f;
        for (int j = 0; j < GY; j++) {
            float y = GridY(j);
            float h = (y - yF) / span;   // 0 at the floor, 1 at 400 units up
            float s = Fbm(u * (front ? 0.9f : 0.6f) - shift * (front ? 1.25f : 1.f) + (front ? 31.f : 0.f), h * 1.3f, t * 0.15f);
            float prof = front ? Smooth(1.2f, -0.1f, h) * Smooth(-0.9f, -0.2f, h) : Smooth(2.4f, 0.f, h) * Smooth(-0.6f, 0.f, h);
            float d = Smooth(0.36f - 0.12f * gust, 0.8f, s) * prof;
            // (v2: a faint haze always - v1's 0.08 base didn't show in the calm)
            float a = d * ((front ? 0.13f : 0.21f) + (front ? 0.27f : 0.45f) * gust) * amt;   // (v3: a bit thicker)
            a += (front ? 0.04f : 0.08f) * gust * gust * amt;   // a gust's whiteout over everything
            if (topThin > 0.f) a *= 1.f - topThin * Smooth(0.f, 0.8f, y);
            f.smoke[j][i] = Argb(Clamp01(a), 0.86f, 0.9f, 0.97f);
            f.glow[j][i] = 0;
        }
    }
}

// Drift: fine snow skimming the floor with the wind (like the desert's sand, faster in a gust).
void EmitDrift(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    const float amt = g_fxNow / 100.f * (0.25f + 0.75f * g_gust);
    constexpr int kN = 200;
    for (int n = 0; n < kN; n++) {
        if (ZoomThin(n)) continue;   // (Hero Clash: a 1 / zoom share - see ZoomThin)
        if ((n % 3 == 0) != front) continue;
        float h1 = Hash(n, 1, 151), h2 = Hash(n, 2, 151), h3 = Hash(n, 3, 151);
        float wx = WrapX(-3200.f + 6400.f * h2 + float(fmod(g_snowWind * (1.1f + 0.5f * h1), 6400.0)), -3200.f, 6400.f);
        int cycle = int(floorf((float(g_snowWind) * (1.1f + 0.5f * h1) + 6400.f * h2) / 6400.f));
        float hgt = 3.f + 60.f * Hash(n, cycle, 153) * Hash(n, cycle, 154) + 6.f * sinf(t * (3.f + 2.f * h3) + h1 * 9.f);
        float yF, yU;
        FloorY(sc, wx, hgt, &yF, &yU);
        float y = yU + (front ? -0.05f : 0.03f) * Hash(n, cycle, 155) / sc.world.zoom;
        float x = (wx - g_view.camX) / g_view.halfW;
        if (x < -1.1f || x > 1.1f) continue;
        float b = (0.3f + 0.35f * Hash(n, cycle, 156)) * amt;
        float len = (4.f + 22.f * g_gust) / 320.f / sqrtf(sc.world.zoom);
        LineQuad(blk, x - len, y, x, y, 1.3f, Argb(0.f, 0.9f, 0.94f, 1.f), Argb(Clamp01(b), 0.92f, 0.95f, 1.f), z);
    }
}

// ---- Desert looks (stages 0x01 sunset, 0x0A day; 2026-11-25) ------------------------------------------------------
// Wind across the desert floor: a low dust haze rolling to the right (behind the fighters, a thinner band in front)
// and sand grains blown along low over the ground (1 in 3 in front). Sunset: orange dust and a soft sun glow over the
// rock arch at the centre (where the sun sets in the stage art); day: pale sand.
constexpr int kDesert = 0x01, kDesertDay = 0x0A;

void BuildDesertField(Field& f, const PoolScene& sc, float t, bool front, bool sunset) {
    const float amt = g_fxNow / 100.f;
    for (int i = 0; i < GX; i++) {
        float x = GridX(i);
        float wx = sc.world.camX + x * sc.world.halfW;
        float yF, yU;
        FloorY(sc, wx, 170.f, &yF, &yU);
        float span = yU - yF;
        if (!(span > 0.02f)) span = 0.3f;
        float u = wx / 260.f;
        for (int j = 0; j < GY; j++) {
            float y = GridY(j);
            float h = (y - yF) / span;
            float v = h * 1.1f;
            float s = Fbm(u * 0.7f - t * (front ? 0.5f : 0.35f) + (front ? 17.f : 0.f), v, t * 0.08f);
            float prof = front ? Smooth(0.7f, -0.1f, h) * Smooth(-1.f, -0.3f, h)
                               : Smooth(1.3f, 0.f, h) * Smooth(-0.6f, 0.f, h);
            float d = Smooth(0.42f, 0.82f, s) * prof;
            float a = d * (front ? 0.2f : 0.3f) * amt;
            f.smoke[j][i] = sunset ? Argb(a, 0.85f, 0.5f, 0.32f) : Argb(a, 0.88f, 0.78f, 0.62f);
            f.glow[j][i] = 0;
        }
    }
}

// Sand grains: tiny specks blown to the right low over the floor, bobbing a little (alpha blended).
void EmitSand(Block& blk, const PoolScene& sc, float t, float z, bool front, bool sunset) {
    // (stage-fixed: blown across x -3200..3200 and round again - the first version ran round the camera x, so the
    // grains slid along when it panned; TheSplitScreenGuy 2026-11-26)
    constexpr int kN = 220;
    const float amt = g_fxNow / 100.f;
    for (int n = 0; n < kN; n++) {
        if ((n % 3 == 0) != front) continue;
        float h1 = Hash(n, 1, 81), h2 = Hash(n, 2, 81), h3 = Hash(n, 3, 81);
        float speed = 260.f + 260.f * h1;                   // stage units / s, to the right
        float run = 6400.f;
        float p = fmodf(t * speed + h2 * run, run);
        int cycle = int((t * speed + h2 * run) / run);
        float wx = -3200.f + p;
        float hgt = 4.f + 150.f * Hash(n, cycle, 83) * Hash(n, cycle, 84);   // mostly low
        hgt += 10.f * sinf(t * (2.f + 2.f * h3) + h1 * 9.f);
        float yF, yU;
        FloorY(sc, wx, hgt, &yF, &yU);
        float y = yU + (front ? -0.05f : 0.03f) * Hash(n, cycle, 85) / sc.world.zoom;
        float x = (wx - g_view.camX) / g_view.halfW;
        if (x < -1.1f || x > 1.1f) continue;
        float b = (0.35f + 0.3f * Hash(n, cycle, 86)) * amt;
        float r = (1.1f + 1.3f * h3) / 320.f / sqrtf(sc.world.zoom);
        uint32_t c = sunset ? Argb(Clamp01(b), 0.95f, 0.6f, 0.35f) : Argb(Clamp01(b), 0.92f, 0.82f, 0.62f);
        uint32_t e = sunset ? Argb(0.f, 0.95f, 0.6f, 0.35f) : Argb(0.f, 0.92f, 0.82f, 0.62f);
        Dot(blk, x, y, r * 1.6f, r * 1.333f, c, e, z);   // a little stretched along the wind
    }
}

// Sunset: a soft warm glow where the sun sits in the rock arch at the centre. Anchored far back at the arch's depth
// (TheSplitScreenGuy 2026-11-25: on the fighters' plane it slid off the arch when the camera moved): the stage camera at the
// normal view sits at (0, 95, +812) (logs\stage_01.txt view matrix); the ray from there through the first spot
// (x -100, height 125, z 0) reaches z -9000 at (-1208, 457) - every size x 12 to look the same from the normal view.
// A bit smaller / fainter than the first version.
void EmitSunGlare(Block& blk, const PoolScene& sc, float t, float z) {
    if (!sc.cam) return;
    constexpr float kX = -1208.f, kY = 457.f, kZ = -9000.f;
    float nx, ny, rx, ry;
    if (!stagelight::Project(kX, kY, kZ, &nx, &ny) || !stagelight::Project(kX + 2600.f, kY, kZ, &rx, &ry)) return;
    float rad = fabsf(rx - nx);
    const float amt = g_fxNow / 100.f;
    float a = (0.9f + 0.1f * sinf(t * 0.7f)) * amt;
    Halo(blk, nx, ny, rad * 1.3f, rad * 1.3f * 1.333f, 0.16f * a, 1.f, 0.55f, 0.25f, z);
    Halo(blk, nx, ny, rad * 0.45f, rad * 0.45f * 1.333f, 0.22f * a, 1.f, 0.85f, 0.55f, z);
}

// Airship (day) rain (TheSplitScreenGuy 2026-11-26: "heavy rain during the cloud phase that lets up when the sky turns blue"):
// amount = 1 - AirshipClear (the game's own sky tint), so it fades with the weather. Drops are 3D streaks falling
// at 1900 units / s, pushed by the wind towards the stern (along the deck planks, away from the camera), projected
// through the stage camera (nearer = bigger / faster on screen); where they reach the deck (height 0) a small
// splash. front: the part nearer than the fighters' plane (z > 0).
void EmitRain(Block& blk, const PoolScene& sc, float t, float z, bool front) {
    if (!sc.cam) return;
    // (a custom stage: the rain doesn't follow the game's weather - it keeps going unless a "gfx" trigger fades it;
    // 2026-12-12 review. Over 100 % strength the drop count grows, up to x2 at 200 %: "more heavy rain")
    const float rain = (g_customNow ? 1.f : Clamp01((1.f - g_airClear) * 1.15f - 0.05f)) * (g_fxNow / 100.f);
    if (rain < 0.02f) return;
    // (first try 320, thinner / fainter: "heavy" needed more; x2 since they're spread over a stage-fixed range twice
    // as wide as the old camera-relative one - off-screen drops are skipped)
    const int kN = int(1400.f * fminf(2.f, fmaxf(1.f, rain)));
    const float vy = -1900.f, vx = 0.259f * 520.f, vz = -0.966f * 520.f;   // fall + wind to the stern
    for (int n = 0; n < kN; n++) {
        if (Hash(n, 9, 91) > rain) continue;                       // fewer drops as it lets up
        float h1 = Hash(n, 1, 91), h2 = Hash(n, 2, 91);
        const float fall = 0.55f + 0.25f * h1;                      // seconds from the top to the deck
        float p = t / fall + h2;
        int cycle = int(floorf(p));
        p -= cycle;
        float x0 = -3300.f + 6600.f * Hash(n, cycle, 93);   // stage-fixed (was round the camera x)
        float z0 = -1600.f + 2100.f * Hash(n, cycle, 95);          // -1600 .. +500 around the fighters
        const bool dropHere = front == (z0 > 0.f);                  // (the splash below has its own layer test)
        float top = -vy * fall;                                     // start height
        float tt = p * fall;
        float y = top + vy * tt, x = x0 + vx * tt, zz = z0 + vz * tt;
        float a = (0.4f + 0.25f * Hash(n, cycle, 97)) * Clamp01(rain * 1.3f);
        float ax, ay, bx, by;
        const float k = 0.05f;
        if (dropHere && y > 0.f &&   // falling: a streak along the velocity (0.05 s long)
            stagelight::Project(x, y, zz, &ax, &ay) && stagelight::Project(x - vx * k, y - vy * k, zz - vz * k, &bx, &by) &&
            fabsf(ax) <= 1.3f && fabsf(ay) <= 1.3f) {
            LineQuad(blk, bx, by, ax, ay, 1.6f, Argb(0.f, 0.8f, 0.85f, 0.92f), Argb(Clamp01(a), 0.82f, 0.87f, 0.95f), z);
        }
        // Splash where this slot's previous drop landed (it reached the deck at p = 1), for 0.24 s (TheSplitScreenGuy 2026-11-26:
        // "add rain drops on the floor, when the rain hits it"; the first version's 6 tiny dots didn't read): a ring
        // on the deck widening and fading, plus a little crown of droplets thrown up and falling back. Every other
        // drop only (each piece is one draw).
        // (v2: bigger, rounder rings and higher droplets - the camera looks along the deck, so v1's read as dashes)
        const float dur = 0.28f, tq = p * fall;
        if ((n & 1) == 0 && tq < dur) {
            float q = tq / dur;
            float lx = -3300.f + 6600.f * Hash(n, cycle - 1, 93) + vx * fall;
            float lz = -1600.f + 2100.f * Hash(n, cycle - 1, 95) + vz * fall;
            if (front != (lz > 0.f)) continue;
            float sx, sy, rx, ry, ux, uy;
            const float rad = 8.f + 46.f * sqrtf(q);
            if (!stagelight::Project(lx, 0.f, lz, &sx, &sy) || !stagelight::Project(lx + rad, 0.f, lz, &rx, &ry) ||
                !stagelight::Project(lx, 0.f, lz - rad, &ux, &uy)) continue;
            if (fabsf(sx) > 1.2f || fabsf(sy) > 1.2f) continue;
            float ex = fabsf(rx - sx), ey = fmaxf(fabsf(uy - sy), ex * 0.3f);   // the ring seen at the camera's angle
            float fade = Clamp01((1.f - q) * (1.f - q) * a * 2.f);
            uint32_t cr = Argb(fade, 0.88f, 0.92f, 1.f);
            constexpr int kSeg = 7;
            for (int k = 0; k < kSeg; k++) {
                float a0 = k * 6.2832f / kSeg, a1 = (k + 1) * 6.2832f / kSeg;
                LineQuad(blk, sx + cosf(a0) * ex, sy + sinf(a0) * ey, sx + cosf(a1) * ex, sy + sinf(a1) * ey, 1.6f, cr, cr, z);
            }
            // crown: 4 droplets, thrown out and up (380 up, 2400 gravity: ~30 high), short streaks along their motion
            for (int k = 0; k < 4; k++) {
                float ang = 6.2832f * Hash(n * 4 + k, cycle, 99), out = 70.f + 90.f * Hash(n * 4 + k, cycle, 101);
                auto at = [&](float tt2, float* ox, float* oy) {
                    float hy = 380.f * tt2 - 1200.f * tt2 * tt2;
                    return hy > -1.f && stagelight::Project(lx + cosf(ang) * out * tt2, fmaxf(hy, 0.f), lz + sinf(ang) * out * tt2, ox, oy);
                };
                float d0x, d0y, d1x, d1y;
                if (!at(tq, &d1x, &d1y) || !at(fmaxf(tq - 0.025f, 0.f), &d0x, &d0y)) continue;
                LineQuad(blk, d0x, d0y, d1x, d1y, 1.8f, Argb(0.f, 0.9f, 0.94f, 1.f), Argb(Clamp01(fade * 1.3f), 0.9f, 0.94f, 1.f), z);
            }
        }
    }
}

// The final stage's / cave's back / front layers into g_bBack / g_bFront (separate from Rewrite: it holds objects, and
// Rewrite uses __try).
// ---- Glacier: snow on the fighters (TheSplitScreenGuy 2026-11-26: "when they do a hyper, the snow flies off them, then
// reaccumulates during the match"). Per character record: the snow amount 0..1 (full at the match start, builds up
// again over kSnowRegrow s); the fighter's super-freeze flag (record +0x310) turning on = a hyper: the amount drops
// to 0 and a burst of snow flies off the body (drawn in the front layer, also over the hyper background). The
// shader (normal_pass.hlsl) gets each fighter's screen x + amount (FighterSnow) and uses the nearest one.
constexpr float kSnowRegrow = 25.f;
bool g_snowTest = false;   // party.ini [debug] snowTest (SetSnowTest)
// v2 (TheSplitScreenGuy: "if the character does an action besides being idle, it makes some snow fall off and reduces the overall
// amount ... if they move a little, make a minimal amount fall out, big actions like attacking make more fall off.
// Jumping makes more fall off, like attacking does. Oh also, getting hit should make snow fall off"): per action the
// amount drops by a share and that share falls off as bits (kBitsPerAmount bits per 1.0):
//   attack (an attack box comes up)  -0.06, thrown off      take-off (leaves the floor)  -0.07
//   hit (health drops)               -0.10, knocked off     moving: -0.012 per 200 units/s, a trickle
//   hyper                            all of it, a burst
// It builds back up all the time (not while frozen in a hyper) at 1/kSnowRegrow per s.
struct FSnow {
    bool on; float amt; uint8_t superWas;
    float px, py; uint16_t hp; bool atk, air; float trickle;   // last frame's values / the movement's pending bits
};
FSnow g_fsnow[6];
// (item 33, TheSplitScreenGuy 2026-12-10: "the snow that falls off the characters" lands on the floor - each bit at a height in a
// band round the feet (landY: below the floor line = nearer the camera, above = farther: fake depth), lies there
// kBitRest s, then fades over kBitFade s; tLand = when it gets there (y has no wind term: known at the throw);
// landed / lx = where the wind had it then (set by the draw, so it stays put))
constexpr float kBitRest = 1.2f, kBitFade = 0.8f, kBitGrav = 260.f;
struct SnowBit { float x, y, z, vx, vy, vz, t0, life, size, shade, landY, tLand; bool landed; float lx; };
float BitY(const SnowBit& b, float a) { return b.y + b.vy * a / (1.f + 1.2f * a) - kBitGrav * a * a; }
SnowBit g_bits[512];
int g_nBits = 0;
int g_bitSeed = 0;
SRWLOCK g_fsLock = SRWLOCK_INIT;
float g_fsX[6], g_fsAmt[6];   // published for the shader: NDC x, amount
int g_fsN = 0;
constexpr float kBitsPerAmount = 260.f;   // (an attack at full snow: ~16 bits)

// n bits off a fighter at (x, y feet): power 1 = a hyper's burst (thrown out and up), lower = shaken / knocked off
// (slower, more falling); dir = a push sideways (-1 / 0 / +1: a hit knocks them away from the hitter's side)
void SpawnBits(float x, float y, float floorY, int n, float power, float dir, float t) {
    for (int k = 0; k < n && g_nBits < 512; k++) {
        const int sd = g_bitSeed++;
        float h1 = Hash(sd, 1, 701), h2 = Hash(sd, 2, 702), h3 = Hash(sd, 3, 703), h4 = Hash(sd, 4, 704);
        float side = h1 < 0.5f ? -1.f : 1.f;
        if (dir != 0.f && h4 < 0.7f) side = dir;
        SnowBit& b = g_bits[g_nBits++];
        b.x = x + side * (5.f + 45.f * h2);
        b.y = y + (power >= 0.9f ? 90.f + 140.f * h3 : 60.f + 180.f * h3);   // (small sheds: anywhere on the body)
        b.z = -20.f + 40.f * h4;
        b.vx = side * (20.f + 260.f * power * h2 * (0.4f + 0.6f * h4));
        b.vy = (power >= 0.9f ? 120.f : 10.f) + 250.f * power * h3 * (0.5f + 0.5f * h1);
        b.vz = -100.f * power + 200.f * power * Hash(sd, 5, 705);
        b.t0 = t;
        b.life = (power >= 0.9f ? 1.2f : 0.8f) + 0.9f * Hash(sd, 6, 706);
        b.size = (power >= 0.9f ? 3.f : 2.5f) + 5.f * Hash(sd, 7, 707) * Hash(sd, 8, 708);
        b.shade = 0.88f + 0.12f * h4;
        b.landY = floorY - 30.f + 55.f * Hash(sd, 9, 709);
        b.landed = false; b.lx = 0.f;
        float lo = 0.f, hi = -1.f;   // the first time it is down at landY: a scan, then halving
        for (float a = 0.02f; a < 8.f; a += 0.02f) { if (BitY(b, a) <= b.landY) { hi = a; break; } lo = a; }
        if (hi < 0.f) hi = 8.f;
        for (int q = 0; q < 12; q++) { const float m = 0.5f * (lo + hi); (BitY(b, m) <= b.landY ? hi : lo) = m; }
        b.tLand = hi;
        b.life = b.tLand + kBitRest + kBitFade + 0.4f * Hash(sd, 10, 710);
    }
}

void FighterSnowStep(const Snap& s, float t) {
    static float lastT = -1.f, matchT = 0.f;
    static int lastStage = -1;
    float dt = lastT < 0.f ? 0.f : t - lastT;
    const bool gap = lastT < 0.f || dt > 1.f || dt < 0.f;   // no glacier frames for a while: a new match / round
    lastT = t;
    if (dt < 0.f || dt > 0.2f) dt = 0.f;
    // a new match (another stage, or the glacier again after a gap - v3, TheSplitScreenGuy: "have the characters start out with
    // full snow at the beginning of the match, so people can at least see how that looks"): everyone snowed on, and
    // nothing falls off for the first kSnowHold s (the intro poses jump / swing - they'd shake it off at once)
    if (s.stage != lastStage || gap) {
        lastStage = s.stage;
        for (auto& f : g_fsnow) f = {};
        for (auto& f : g_fsnow) f.amt = 1.f;
        g_nBits = 0;
        matchT = t;
    }
    const bool hold = t - matchT < 4.f;
    float xs[6], as[6];
    int n = 0;
    for (int i = 0; i < 6; i++) {
        FSnow& f = g_fsnow[i];
        if (!s.recOn[i]) { f.on = false; continue; }
        const float x = s.recX[i], y = s.recY[i];
        const bool air = y - s.recFloor[i] > 8.f;
        if (!f.on) {   // came on screen: keeps its amount, no events from the jump in its values
            f.on = true; f.superWas = s.recSuper[i]; f.px = x; f.py = y; f.hp = s.recHealth[i]; f.atk = s.recAtk[i];
            f.air = air; f.trickle = 0.f;
        }
        bool sup = s.recSuper[i] != 0;
        // [debug] snowTest = 1: a pretend hyper on the first fighter for 0.5 s every 12 s (tests the burst / regrowth)
        if (g_snowTest && n == 0 && fmodf(t, 12.f) < 0.5f) sup = true;
        auto shed = [&](float share, float power, float dir, const char* why) {
            const float d = fminf(f.amt, share);
            f.amt -= d;
            const int nb = int(d * kBitsPerAmount + 0.5f);
            if (nb > 0) SpawnBits(x, y, s.recFloor[i], nb, power, dir, t);
            static ULONGLONG lastLog = 0;
            if (why && GetTickCount64() - lastLog > 500) {
                lastLog = GetTickCount64();
                Logf("atmos: glacier snow: record %d %s - %d bits off, amount %.2f", i, why, nb, f.amt);
            }
        };
        if (sup && !f.superWas) {   // a hyper: the snow flies off
            // (v2: v1's 30..120 bits of 1.5..4.5 flew high and read as ordinary snowfall - now more, bigger, a lower
            // arc round the body; v3: no puffs - soft diamonds that size read as pale squares)
            const float was = f.amt;
            const int nb = int(60.f + 160.f * was);
            SpawnBits(x, y, s.recFloor[i], nb, 1.f, 0.f, t);
            f.amt = 0.f;
            Logf("atmos: glacier snow: record %d hyper at x %.0f - %d bits fly off (amount was %.2f)", i, x, nb, was);
        } else if (!sup && dt > 0.f && !hold) {
            // (tuned after a Versus test: at 0.10 / 0.15 / 0.10 a CPU combo stripped a fighter in ~1.5 s and a fight
            // kept everyone bare - now 0.06 / 0.10 / 0.07, regrowth 25 s)
            if (s.recAtk[i] && !f.atk) shed(0.06f, 0.6f, 0.f, "attack");
            if (s.recHealth[i] < f.hp && f.hp - s.recHealth[i] < 0x90) {
                // knocked away from the hitter: the side the nearest other fighter isn't on
                float dir = 0.f, best = 1e9f;
                for (int j = 0; j < 6; j++)
                    if (j != i && s.recOn[j] && fabsf(s.recX[j] - x) < best) { best = fabsf(s.recX[j] - x); dir = s.recX[j] < x ? 1.f : -1.f; }
                shed(0.10f, 0.8f, dir, "hit");
            }
            if (air && !f.air) shed(0.07f, 0.6f, 0.f, "jump");
            // moving (walking, dashing, being pushed): a trickle by speed; pending bits carry over between frames
            // (v3 took it out on TheSplitScreenGuy's word, then: "keep the snow loss when walking" - back as it was)
            const float speed = sqrtf((x - f.px) * (x - f.px) + (y - f.py) * (y - f.py)) / dt;
            if (speed > 30.f && speed < 5000.f) {
                const float d = fminf(f.amt, 0.012f * (speed / 200.f) * dt);
                f.amt -= d;
                f.trickle += d * kBitsPerAmount;
                const int nb = int(f.trickle);
                if (nb > 0) { f.trickle -= nb; SpawnBits(x, y, s.recFloor[i], nb, 0.25f, 0.f, t); }
            }
        }
        f.superWas = sup ? 1 : 0;
        f.px = x; f.py = y; f.hp = s.recHealth[i]; f.atk = s.recAtk[i]; f.air = air;
        if (!sup) f.amt = fminf(1.f, f.amt + dt / kSnowRegrow);
        float nx, ny;
        if (stagelight::Project(x, y + 100.f, 0.f, &nx, &ny)) { xs[n] = nx; as[n] = f.amt; n++; }
        else { xs[n] = (x - g_view.camX) / g_view.halfW; as[n] = f.amt; n++; }
    }
    AcquireSRWLockExclusive(&g_fsLock);
    for (int k = 0; k < n; k++) { g_fsX[k] = xs[k]; g_fsAmt[k] = as[k]; }
    g_fsN = n;
    ReleaseSRWLockExclusive(&g_fsLock);
    // drop finished bits
    int w = 0;
    for (int k = 0; k < g_nBits; k++)
        if (t - g_bits[k].t0 < g_bits[k].life && t >= g_bits[k].t0) g_bits[w++] = g_bits[k];
    g_nBits = w;
}

// The flying snow: small soft diamonds thrown out and falling (gravity + the wind), fading at the end.
// which: 0 = every bit, 1 = only the ones in the air, 2 = only the ones lying on the floor. TheSplitScreenGuy 2026-12-10: drawn with
// the floor (the back block, just over it, under the fighters' sprites), falling ones too; under a hyper background
// (it covers the stage and the back block) the ones in the air stay in front.
void EmitSnowBits(Block& blk, float t, float z, int which) {
    if (!g_nBits) return;
    const float amt = g_fxNow / 100.f;
    for (int k = 0; k < g_nBits; k++) {
        SnowBit& b = g_bits[k];
        float a = t - b.t0;
        const bool down = a >= b.tLand;   // lying on the floor (item 33)
        if ((which == 1 && down) || (which == 2 && !down)) continue;
        const float af = down ? b.tLand : a;
        const bool puff = b.size < 0.f;
        const float grav = puff ? 60.f : 260.f;   // (snow is light: a floaty arc; v2 520 dropped them in 0.5 s)
        const float drag = 1.f / (1.f + 1.2f * a);   // the throw slows in the air
        const float dragF = 1.f / (1.f + 1.2f * af);
        float wx = b.x + b.vx * af * dragF + 80.f * g_gust * af * af, wy = down ? b.landY : b.y + b.vy * af * dragF - grav * af * af,
              wz = b.z + b.vz * af * dragF;
        (void)drag;
        if (down) { if (!b.landed) { b.landed = true; b.lx = wx; } wx = b.lx; }
        const float size = puff ? -b.size * (1.f + 1.6f * a / b.life) : b.size;   // puffs spread out
        float ax, ay, sx, sy;
        if (!stagelight::Project(wx, wy, wz, &ax, &ay) || !stagelight::Project(wx, wy + size, wz, &sx, &sy)) continue;
        float r = fmaxf(1.5f, fabsf(sy - ay) * 240.f) / 320.f, ry = r * 1.333f;
        float al = (1.f - Smooth(b.tLand + kBitRest, b.tLand + kBitRest + kBitFade, a)) * Smooth(0.f, 0.05f, a) * amt * (puff ? 0.45f : 1.f);
        // (v3: white on the glacier's white ice vanished - the log showed them there, the frames didn't: each bit
        // gets a blue-grey edge first, so it reads on bright ice and on the dark sky; puffs a pale blue-grey)
        auto diamond = [&](float rr, uint32_t c, uint32_t ce) {
            const float rry = rr * (down ? 0.6f : 1.333f);   // (lying: flatter)
            Vtx v[4] = {{ax - rr, ay, z, 1.f, 0.f, ce, 0}, {ax, ay - rry, z, 1.f, 0.f, c, 0},
                        {ax, ay + rry, z, 1.f, 0.f, c, 0}, {ax + rr, ay, z, 1.f, 0.f, ce, 0}};
            blk.Quad(v);
        };
        if (puff) {
            diamond(r, Argb(Clamp01(al), 0.78f, 0.84f, 0.95f), Argb(0.f, 0.78f, 0.84f, 0.95f));
        } else {
            diamond(r * 1.7f, Argb(Clamp01(al * 0.55f), 0.42f, 0.5f, 0.66f), Argb(0.f, 0.42f, 0.5f, 0.66f));
            diamond(r, Argb(Clamp01(al), 0.95f * b.shade, 0.97f * b.shade, b.shade), Argb(Clamp01(al * 0.4f), 0.9f, 0.94f, 1.f));
        }
        (void)ry;
    }
}

int g_lightStage = -1;   // draw thread: the real stage of the frame (lights / camera), set by Rewrite
void BuildFinal(const uint8_t* buf, const Snap& s, const Plan& pl, float t) {
    PoolScene sc;
    sc.lights = stagelight::Get(g_lightStage);   // (a custom stage: its own lights under its base stage's id)
    float zm = Zoom();
    sc.world = View{s.camX, 320.f * zm, zm};
    sc.cam = stagelight::FrameStage() == g_lightStage;
    sc.stage = s.stage;
    if (s.stage == kDesert || s.stage == kDesertDay) {
        const bool sunset = s.stage == kDesert;
        BuildDesertField(g_back, sc, t, false, sunset);
        BuildDesertField(g_front, sc, t, true, sunset);
        g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
        EmitField(g_bBack, g_back.smoke, pl.z);
        EmitSand(g_bBack, sc, t, pl.z, false, sunset);
        if (sunset) { g_bBack.State(1, kAdd); EmitSunGlare(g_bBack, sc, t, pl.z); }
        g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
        EmitField(g_bFront, g_front.smoke, pl.z);
        EmitSand(g_bFront, sc, t, pl.z, true, sunset);
        g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
        return;
    }
    if (s.stage == 0x07) {   // glacier: snow and blizzard, the arch's shadow, the aurora
        double q = PerfNow();
        SnowStep(t);
        {   // (v9, perf: the scan ~30 times a second, not every frame - the arch moves ~30 units a frame and its
            // cover is eased anyway; 0.45 ms a frame on the PC before)
            static ULONGLONG lastScan = 0;
            const ULONGLONG nowMs = GetTickCount64();
            if (nowMs - lastScan >= 30) { lastScan = nowMs; ArchScan(buf, pl, sc); }
        }
        PerfAdd(0, q);
        {
            static int lastArch = -1;
            int st = g_archCover > 0.5f ? 1 : 0;
            if (st != lastArch) { lastArch = st; Logf("atmos: glacier arch %s (cover %.2f)", st ? "overhead" : "clear", g_archCover); }
        }
        q = PerfNow();
        BuildSnowField(g_back, sc, t, false);
        BuildSnowField(g_front, sc, t, true);
        PerfAdd(1, q);
        g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
        q = PerfNow();
        EmitFloorGrid(g_bBack, sc, t, pl.z);   // (first: the floor, under the snow)
        PerfAdd(2, q);
        q = PerfNow(); EmitField(g_bBack, g_back.smoke, pl.z); q = PerfAdd(3, q);
        EmitDrift(g_bBack, sc, t, pl.z, false); q = PerfAdd(4, q);
        EmitThinStreaks(g_bBack, sc, t, pl.z, false); q = PerfAdd(5, q);
        EmitSnow(g_bBack, sc, t, pl.z, false); q = PerfAdd(6, q);
        EmitFlakes(g_bBack, sc, t, pl.z, false); PerfAdd(7, q);
        g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
        q = PerfNow(); EmitField(g_bFront, g_front.smoke, pl.z); q = PerfAdd(3, q);
        EmitDrift(g_bFront, sc, t, pl.z, true); q = PerfAdd(4, q);
        EmitThinStreaks(g_bFront, sc, t, pl.z, true); q = PerfAdd(5, q);
        EmitSnow(g_bFront, sc, t, pl.z, true); q = PerfAdd(6, q);
        EmitFlakes(g_bFront, sc, t, pl.z, true); PerfAdd(7, q);
        g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
        return;
    }
    if (s.stage == 0x0D) {   // swamp (evening): cherry blossoms
        g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
        EmitPetals(g_bBack, sc, t, pl.z, false);
        g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
        EmitPetals(g_bFront, sc, t, pl.z, true);
        g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
        return;
    }
    if (s.stage == kAirship || s.stage == kAirshipNight) {
        const bool night = s.stage == kAirshipNight;
        BuildAirField(g_back, sc, t, false, night);
        BuildAirField(g_front, sc, t, true, night);
        g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
        EmitField(g_bBack, g_back.smoke, pl.z);
        g_bBack.State(1, kAdd);
        if (night) EmitHalos(g_bBack, sc, t, pl.z);
        if (!night) { g_bBack.State(1, kAlpha); EmitRain(g_bBack, sc, t, pl.z, false); g_bBack.State(1, kAdd); }
        if (pl.skyEnd >= 0 && pl.flatProj >= 0 && pl.projSky >= 0) {
            // right after the sky planes: flat projection + identity model, the streaks, then everything back
            const float id[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            g_bSky.Raw(buf + pl.off[size_t(pl.flatProj)], 0x18 + 0x80);
            g_bSky.Header(7, 0x40, 1, 0); g_bSky.Data(id, sizeof(id));
            g_bSky.State(8, 2); g_bSky.State(2, 0x30000);
            if (!night) { g_bSky.State(1, kAlpha); EmitSkyClouds(g_bSky, sc, t, pl.z); }
            g_bSky.State(1, kAdd);
            EmitStreaks(g_bSky, sc, t, pl.z, false, night);
            g_bSky.State(1, pl.sky1); g_bSky.State(8, pl.sky8); g_bSky.State(2, pl.sky2);
            g_bSky.Raw(buf + pl.off[size_t(pl.projSky)], 0x18 + 0x80);
            if (pl.modelSky >= 0) g_bSky.Raw(buf + pl.off[size_t(pl.modelSky)], 0x18 + 0x40);
        } else {
            EmitStreaks(g_bBack, sc, t, pl.z, false, night);   // no sky planes (night): over the stage
        }
        g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
        EmitField(g_bFront, g_front.smoke, pl.z);
        g_bFront.State(1, kAdd);
        EmitStreaks(g_bFront, sc, t, pl.z, true, night);
        if (!night) { g_bFront.State(1, kAlpha); EmitRain(g_bFront, sc, t, pl.z, true); }
        g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
        return;
    }
    if (s.stage == kCave) {
        BuildCaveField(g_back, sc, t, false);
        BuildCaveField(g_front, sc, t, true);
        g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
        EmitField(g_bBack, g_back.smoke, pl.z);
        g_bBack.State(1, kAdd);
        EmitField(g_bBack, g_back.glow, pl.z);
        EmitGlints(g_bBack, sc, t, pl.z);
        EmitDrips(g_bBack, sc, t, pl.z, false);
        g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
        EmitField(g_bFront, g_front.smoke, pl.z);
        g_bFront.State(1, kAdd);
        EmitDrips(g_bFront, sc, t, pl.z, true);
        g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
        return;
    }
    BuildFinalField(g_back, sc, t, false);
    BuildFinalField(g_front, sc, t, true);
    g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
    EmitField(g_bBack, g_back.smoke, pl.z);
    g_bBack.State(1, kAdd);
    EmitField(g_bBack, g_back.glow, pl.z);
    EmitHalos(g_bBack, sc, t, pl.z);
    EmitBubbles(g_bBack, sc, t, pl.z);
    g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
    EmitField(g_bFront, g_front.smoke, pl.z);
    g_bFront.State(1, kAdd);
    EmitField(g_bFront, g_front.glow, pl.z);
    g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
}

// ---- Hero Clash gap filling (TheSplitScreenGuy 2026-11-25: "dupe some of the terrain pieces and move them to cover up some
// spots") ---------------------------------------------------------------------------------------------------------
// Zoomed out, some stages show the clear colour past the edges of their pieces (never meant to be seen that wide).
// Rules per stage: a stage prim (0x2000..0x2003, 40-byte world-space vertices) with this texture whose bounding box
// passes the filter gets one extra copy, shifted by (dx, dy, dz), drawn right after it. Only while zoomed out.
struct GapRule {
    int stage;
    uint16_t tex;
    float zMaxBelow;   // only pieces entirely farther than this (z max < it); 1e9 = any
    float zMaxAbove;   // only pieces reaching nearer than this (z max > it); -1e9 = any
    bool flat;         // only flat ground pieces (y within -200..20)
    float dx, dy, dz;
    // Mirror (instead of dx): x' = 2 xm - x, a reflection about the original's own edge x = xm, so the copy joins it
    // with the same silhouette (TheSplitScreenGuy 2026-11-25: a shifted copy showed "a sharp cutoff ... the end of that
    // texture"). The triangle winding is flipped too (the stage culls back faces).
    bool mirror = false;
    float xm = 0.f;
    float cxMin = -1e9f, cxMax = 1e9f;   // only the piece(s) whose bounding-box centre x is in this range
    float sy = 1.f;                      // height stretch about the piece's own bottom (before dy)
};
// Desert (both): texture groups' x extents (stagesum): far backdrop C11 + C12 -16250..5515, middle ground C12
// -4833..4538, hills ring C10 -5431..6241. Ring 1 = mirrored about the original's edge; ring 2 = shifted so that
// its unmirrored edge meets ring 1's mirrored far edge (also seamless).
#define DESERT_GAPS(ST)                                                                                               \
    {ST, 0xC12, -20000.f, -1e9f, false, 0.f, 0.f, 0.f, true, -16250.f},                                               \
    {ST, 0xC11, -20000.f, -1e9f, false, 0.f, 0.f, 0.f, true, -16250.f},                                               \
    {ST, 0xC12, -20000.f, -1e9f, false, 0.f, 0.f, 0.f, true, 5515.f},                                                 \
    {ST, 0xC11, -20000.f, -1e9f, false, 0.f, 0.f, 0.f, true, 5515.f},                                                 \
    {ST, 0xC12, 1e9f, -20000.f, false, 0.f, 0.f, 0.f, true, -4833.f},                                                 \
    {ST, 0xC12, 1e9f, -20000.f, false, 0.f, 0.f, 0.f, true, 4538.f},                                                  \
    {ST, 0xC10, 1e9f, -1e9f, false, 0.f, 0.f, 0.f, true, -5431.f},                                                    \
    {ST, 0xC10, 1e9f, -1e9f, false, 0.f, 0.f, 0.f, true, 6241.f},                                                     \
    {ST, 0xC10, 1e9f, -1e9f, false, -23344.f, 0.f, 0.f}, {ST, 0xC10, 1e9f, -1e9f, false, 24344.f, 0.f, 0.f},         \
    /* right side (TheSplitScreenGuy: "put another mountain in front of it to cover up the edge"): the flat mesa picture at       \
       z -9093 ends at x 5298 with a straight cut, its mirrored copy starts with the same cut at 7184; a copy of the \
       3D rock formation in front of it (x 2160..6065, centre ~4112, z -9555..-6760) moved over the seam (centre     \
       ~6241) and a little nearer */                                                                                 \
    /* (raised 700 so its top reaches the mesa's height; first try at 0 left the face showing above it) */            \
    {ST, 0xC10, 1e9f, -1e9f, false, 2500.f, 700.f, 300.f, false, 0.f, 4000.f, 4200.f},                               \
    /* and the same rock mirrored, joined at its right end (TheSplitScreenGuy: "add the same mountain but flipped, so their edges  \
       combine"): the copy's right edge is at 6065 + 2500 = 8565; mirroring the original about x 7315 puts its own   \
       6065 edge there too, so both halves meet with the same outline */                                              \
    {ST, 0xC10, 1e9f, -1e9f, false, 0.f, 700.f, 300.f, true, 7315.f, 4000.f, 4200.f},                                \
    /* the tall dark "spire" at the right end of the middle mesas (user's green circle, mountain.png) = the original  \
       mesa picture's cut edge at x 5298: a copy of the other 3D rock formation (x 429..2980, centre ~1704, top 808)  \
       moved over it, raised 900 to the mesa tops and 400 nearer so it stands in front */                             \
    /* (moved 1100 left after the first try, TheSplitScreenGuy: "move it a little more to the left") */                            \
    /* (then stretched 2.2x taller: the spire reaches ~3500, the rock only ~1700) */                                  \
    {ST, 0xC10, 1e9f, -1e9f, false, 2494.f, 900.f, 400.f, false, 0.f, 1600.f, 1800.f, 2.2f},                         \
    /* the flat front ground strips (C17 x -1856..1117, C18 x -1493..1821; z -1550..236): one more towards the     \
       camera, and mirrored copies at both sides (also of the forward ones) for a low camera */                     \
    {ST, 0xC17, 1e9f, -1e9f, true, 0.f, 0.f, 1780.f}, {ST, 0xC18, 1e9f, -1e9f, true, 0.f, 0.f, 1780.f},             \
    {ST, 0xC17, 1e9f, -1e9f, true, 0.f, 0.f, 0.f, true, -1856.f}, {ST, 0xC17, 1e9f, -1e9f, true, 0.f, 0.f, 0.f, true, 1117.f}, \
    {ST, 0xC17, 1e9f, -1e9f, true, 0.f, 0.f, 1780.f, true, -1856.f}, {ST, 0xC17, 1e9f, -1e9f, true, 0.f, 0.f, 1780.f, true, 1117.f}, \
    {ST, 0xC18, 1e9f, -1e9f, true, 0.f, 0.f, 0.f, true, -1493.f}, {ST, 0xC18, 1e9f, -1e9f, true, 0.f, 0.f, 0.f, true, 1821.f}, \
    {ST, 0xC18, 1e9f, -1e9f, true, 0.f, 0.f, 1780.f, true, -1493.f}, {ST, 0xC18, 1e9f, -1e9f, true, 0.f, 0.f, 1780.f, true, 1821.f},
const GapRule kGapRules[] = {
    // Desert (sunset 01 / day 0A, same geometry); the last slivers: the background quad's colour (Rewrite)
    DESERT_GAPS(0x01) DESERT_GAPS(0x0A)
};
bool HasGapRules(int stage) {
    for (const auto& r : kGapRules) if (r.stage == stage) return true;
    return false;
}
// The extra copies of entry e (already in out at w, n bytes), written before it; returns the bytes added.
size_t GapCopies(int stage, uint8_t* outBase, size_t w, size_t n, size_t cap, int* added) {
    auto* h = reinterpret_cast<const uint32_t*>(outBase + w);
    if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] / h[2] != 40 || h[1] + 0x18 != n) return 0;
    const bool strip = (h[0] & 1) == 0;   // 0x2000 / 0x2002 strips, 0x2001 / 0x2003 triangle lists
    const uint32_t cnt = h[2];
    uint16_t tex = uint16_t(h[3] & 0xFFFF);
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    bool box = false;
    size_t add = 0;
    for (const auto& r : kGapRules) {
        if (r.stage != stage || r.tex != tex) continue;
        if (!box) {
            for (uint32_t v = 0; v < cnt; v++) {
                const float* q = reinterpret_cast<const float*>(outBase + w + 0x18 + v * 40);
                for (int k = 0; k < 3; k++) { mn[k] = fminf(mn[k], q[k]); mx[k] = fmaxf(mx[k], q[k]); }
            }
            box = true;
        }
        if (!(mx[2] < r.zMaxBelow) || !(mx[2] > r.zMaxAbove)) continue;
        if (r.flat && (mn[1] < -200.f || mx[1] > 20.f)) continue;
        const float cx = (mn[0] + mx[0]) * 0.5f;
        if (cx < r.cxMin || cx > r.cxMax) continue;
        // a mirrored strip gets one extra (degenerate) first vertex: that flips the winding of every triangle
        const size_t cn = n + (r.mirror && strip ? 40 : 0);
        if (w + n + add + cn > cap) break;
        uint8_t* c = outBase + w + n + add;
        if (r.mirror && strip) {
            memcpy(c, outBase + w, 0x18);
            memcpy(c + 0x18, outBase + w + 0x18, 40);
            memcpy(c + 0x18 + 40, outBase + w + 0x18, size_t(cnt) * 40);
            auto* hc = reinterpret_cast<uint32_t*>(c);
            hc[1] = (cnt + 1) * 40;
            hc[2] = cnt + 1;
        } else {
            memcpy(c, outBase + w, n);
        }
        const uint32_t cc = reinterpret_cast<uint32_t*>(c)[2];
        for (uint32_t v = 0; v < cc; v++) {
            auto* q = reinterpret_cast<float*>(c + 0x18 + v * 40);
            if (r.mirror) { q[0] = 2.f * r.xm - q[0]; q[3] = -q[3]; }   // (and the normal's x)
            else q[0] += r.dx;
            q[1] = mn[1] + (q[1] - mn[1]) * r.sy + r.dy; q[2] += r.dz;        }
        if (r.mirror && !strip) {   // triangle lists: swap two corners of each triangle
            uint8_t tmp[40];
            for (uint32_t t = 0; t + 2 < cc; t += 3) {
                uint8_t* a = c + 0x18 + (t + 1) * 40;
                uint8_t* b = c + 0x18 + (t + 2) * 40;
                memcpy(tmp, a, 40); memcpy(a, b, 40); memcpy(b, tmp, 40);
            }
        }
        add += cn;
        (*added)++;
    }
    // the copies go BEFORE the original: where they overlap it the original is drawn over them, so they only show
    // in the gaps
    if (add) std::rotate(outBase + w, outBase + w + n, outBase + w + n + add);
    return add;
}

// ---- Hero Clash: far backdrops scaled up (TheSplitScreenGuy 2026-11-26: "swamp and clocktower look pretty broken on hero clash
// mode") --------------------------------------------------------------------------------------------------------------
// Their farthest picture (the sky / misty distance) is only ~40-55 % as wide as the 3x zoomed-out view, so grey shows
// all round. Like the airship's sky (skyFix): the matching prims (texture, first vertex farther than zBelow) are
// scaled by max(1, Zoom * kPerZoom) about (cx, ay) - ay = the edge that must stay put (the swamp's horizon, so the
// distance still meets the water; the clock tower's sky about its own middle).
// darkFrom / darkTo / darkCol (optional): while scaled, vertices fade towards darkCol by their own (unscaled) height -
// none below darkFrom, all of it from darkTo up - times how far the zoom has gone (0 at no scaling, 1 at 3x).
// about0: the prims are a mesh in its own model space (its own model matrix) - scaled on all three axes about that
// space's origin instead; cx is then an extra widening (x and z) reached at full zoom-out, ay unused.
struct SkyRule { int stage; uint16_t tex; float zBelow, cx, ay, kPerZoom; float darkFrom = 0.f, darkTo = 0.f; uint32_t darkCol = 0;
                 bool about0 = false; };
const SkyRule kSkyRules[] = {
    // swamp: the misty distance (C12, x -8500..10090, y -29..8486 at z -17551); needs ~2.3x wide / 1.9x tall at 3x
    {0x04, 0xC12, -17000.f, 795.f, -29.f, 0.85f},
    // swamp (evening): the pink distance (C12, x -9823..8767, y -358..8945) and the plain water colour plane below
    // it (untextured, y -7817..-77 at z -17382)
    {0x0D, 0xC12, -17000.f, -528.f, -358.f, 0.85f},
    {0x0D, 0xFFFF, -17000.f, 0.f, -77.f, 0.85f},
    // clock tower: the two sky planes (C1B, x -31806..34822, y -15541..29762 at z ~ -49400)
    {0x06, 0xC1B, -40000.f, 1508.f, 7110.f, 0.7f},
    // clock tower (snow): C1B x -33344..36399, y -20825..29229 at z ~ -61100
    {0x0F, 0xC1B, -40000.f, 1527.f, 4202.f, 0.75f},
    // glacier (TheSplitScreenGuy 2026-12-04: "when the camera is at maximum view ... you can see the cutoff of the skyplane that
    // holds the aurora borealis"): its sky is three untextured planes (FFFF, x -53742..52366, y -2109..32731, z
    // -103672..-42652); at 3x the view reaches above their top edge. Scaled about the bottom edge (the horizon stays
    // put): 2.1x at full zoom-out, untouched below ~1.4x.
    // (v2, TheSplitScreenGuy: "in the original i kinda like how top of the screen was darker" - that was the night background
    // colour above the cut-off: the upper sky now fades to it, from 14000 up to the top edge, as the view widens)
    {0x07, 0xFFFF, -30000.f, -688.f, -2109.f, 0.7f, 6000.f, 26000.f, 0xFF12121Cu},   // (v2b: 14000..32731 was too faint)
    // glacier, the aurora curtains (TheSplitScreenGuy 2026-12-04: "increase the size of the auora borealis in the sky,
    // specifically for hero clash, have it fill up more of the sky"): three ribbon meshes, texture C19 (kind 2002, n28,
    // model space x ~-4800..9500, y ~-11200..8100 round their own origin, drawn under their own model matrix) -
    // scaled about that origin.
    // (v1, 0.8 / zoom on all axes: taller but still thin ribbons, mostly behind the ice - now 3x tall, 3 x 1.7 wide)
    {0x07, 0xC19, 1e30f, 1.7f, 0.f, 1.f, 0.f, 0.f, 0u, true},
    // airship (night) (TheSplitScreenGuy 2026-12-06: "airship night had the small skyplane issue"): the night sky is a curved
    // band of untextured planes (FFFF #951-961, x +-49888, y -1881..38064 - purple / navy at the horizon, black from
    // ~28000 up - z -110000 in the middle, -75768 at its ends); zoomed out, the navy horizon glow ended a third of the
    // way in from each side and the band's curved lower corners showed. Scaled about its bottom edge, x about 0, with
    // the stars on it (C12 quads ~600 wide at z -62000..-73000) and the big C16 quad (z -90000) so they stay put on it.
    {0x09, 0xFFFF, -70000.f, 0.f, -1881.f, 0.85f},
    {0x09, 0xC12, -60000.f, 0.f, -1881.f, 0.85f},
    {0x09, 0xC16, -85000.f, 0.f, -1881.f, 0.85f},
};
bool HasSkyRules(int stage) {
    for (const auto& r : kSkyRules) if (r.stage == stage) return true;
    return false;
}
void BigSky(int stage, uint8_t* e) {
    auto* h = reinterpret_cast<const uint32_t*>(e);
    if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] / h[2] != 40) return;
    const float* first = reinterpret_cast<const float*>(e + 0x18);
    for (const auto& r : kSkyRules) {
        if (r.stage != stage || r.tex != (h[3] & 0xFFFF) || !(first[2] < r.zBelow)) continue;
        const float k = fmaxf(1.f, Zoom() * r.kPerZoom);
        if (r.about0) {   // a mesh in its own model space: all three axes about its origin
            // the editor's "Hero Clash aurora size" (stagecfg auroraSize, 100 = as tuned, 0 = the original size):
            // scales the growth, not the size itself
            const float amt = stagecfg::AuroraSize(stage) / 100.f;
            const float kw0 = k * (1.f + (r.cx - 1.f) * Clamp01((k - 1.f) / fmaxf(0.01f, 3.f * r.kPerZoom - 1.f)));
            const float kh = 1.f + (k - 1.f) * amt, kw = 1.f + (kw0 - 1.f) * amt;
            if (kh == 1.f && kw == 1.f) return;
            for (uint32_t v = 0; v < h[2]; v++) {
                auto* q = reinterpret_cast<float*>(e + 0x18 + v * 40);
                q[0] *= kw; q[1] *= kh; q[2] *= kw;
            }
            return;
        }
        const float kMax = fmaxf(1.f, 3.f * r.kPerZoom);
        const float fade = r.darkTo > r.darkFrom && kMax > 1.f ? Clamp01((k - 1.f) / (kMax - 1.f)) : 0.f;
        for (uint32_t v = 0; v < h[2]; v++) {
            auto* q = reinterpret_cast<float*>(e + 0x18 + v * 40);
            if (fade > 0.f) {   // by the vertex's own height, before scaling
                const float f = fade * Smooth(r.darkFrom, r.darkTo, q[1]);
                uint32_t& c = reinterpret_cast<uint32_t*>(q)[8];
                uint32_t o = c & 0xFF000000u;
                for (int sh = 0; sh <= 16; sh += 8) {
                    const float a = float((c >> sh) & 0xFF), b = float((r.darkCol >> sh) & 0xFF);
                    o |= uint32_t(a + (b - a) * f + 0.5f) << sh;
                }
                c = o;
            }
            q[0] = r.cx + (q[0] - r.cx) * k;
            q[1] = r.ay + (q[1] - r.ay) * k;
        }
        return;
    }
}
// The background quad's colours per stage (top / bottom; see Rewrite), picked from the stages' own sky and ground.
bool BackgroundColours(int stage, uint32_t* top, uint32_t* bot) {
    uint32_t t = 0, b = 0;
    switch (stage) {
        case 0x01: t = 0xFFD0743Cu; b = 0xFFB45E36u; break;   // desert sunset: horizon orange / dusty orange
        case 0x04: t = 0xFFB4C0B0u; b = 0xFFAEB4A0u; break;   // swamp: pale green mist / misty water
        case 0x0D: t = 0xFFC896A8u; b = 0xFFC8BEC2u; break;   // swamp evening: pink haze / pale water
        case 0x06: t = 0xFF2F74D0u; b = 0xFF948879u; break;   // clock tower: sky blue / paving stone
        case 0x0F: t = 0xFF8A9096u; b = 0xFFB4B6B8u; break;   // clock tower snow: grey snow sky / snow
        case 0x07: t = 0xFF12121Cu; b = 0xFF3C4650u; break;   // glacier: night sky / dark ice water
        case 0x10: t = 0xFF7090C0u; b = 0xFF5A6A74u; break;   // river raft: sky blue / river
        default: return false;
    }
    if (top) *top = t;
    if (bot) *bot = b;
    return true;
}

// A tile's fighter (index into s.banks) and its palette within that fighter's 8 (0 = main body); -1 = none.
int TileBank(const uint8_t* e, const Snap& s, int* rel) {
    const int q = int((reinterpret_cast<const uint32_t*>(e)[3] >> 16) & 0xFF) - 1;   // texture palette p uses slot p - 1
    for (int b = 0; b < s.nBanks; b++) {
        const int r = q - int(s.banks[b]);
        if (r >= 0 && r < 8) { if (rel) *rel = r; return b; }
    }
    return -1;
}
bool TileFacesRight(const uint8_t* e, const Snap& s) {   // a hero tile's fighter, by its palette bank
    const int b = TileBank(e, s, nullptr);
    return b >= 0 && s.bankRight[b] != 0;
}
// Fighters drawn with more than their main palette (TheSplitScreenGuy 2026-12-06: "tron, her mech suit gets the shaders but not
// her" - Gustaff is palette 0 of her bank, Tron herself another of her 8): the box round each fighter's palette-0
// tiles this frame (as the move light's ScanGlows v3); a tile on any other palette of that fighter's 8 whose centre lies
// inside the box (grown 15 %) counts as the fighter too. (A projectile leaving the body stays out.)
struct BodyBox { float x0 = 9.f, y0 = 9.f, x1 = -9.f, y1 = -9.f; };
bool TileRect(const uint8_t* e, float* x0, float* y0, float* x1, float* y1) {
    auto* h = reinterpret_cast<const uint32_t*>(e);
    if (h[0] != 0x4000 || h[2] != 4 || h[1] != 4 * sizeof(Vtx)) return false;
    auto* v = reinterpret_cast<const Vtx*>(e + 0x18);
    *x0 = fminf(fminf(v[0].x, v[1].x), fminf(v[2].x, v[3].x)); *x1 = fmaxf(fmaxf(v[0].x, v[1].x), fmaxf(v[2].x, v[3].x));
    *y0 = fminf(fminf(v[0].y, v[1].y), fminf(v[2].y, v[3].y)); *y1 = fmaxf(fmaxf(v[0].y, v[1].y), fmaxf(v[2].y, v[3].y));
    return true;
}
bool IsHeroTile(const uint8_t* e, const Snap& s) {
    auto* h = reinterpret_cast<const uint32_t*>(e);
    uint32_t pal = (h[3] >> 16) & 0xFF;
    return h[0] == 0x4000 && h[2] == 4 && h[1] == 4 * sizeof(Vtx) && pal && (h[3] & 0xFFFF) >= 0x10 &&
           (h[3] & 0xFFFF) < 0x400 && (s.pals[pal >> 5] >> (pal & 31) & 1);
}
void BodyBoxes(const uint8_t* buf, const Plan& pl, const Snap& s, BodyBox* box) {
    if (pl.first < 0) return;
    for (int i = pl.first; i <= pl.last; i++) {
        const uint8_t* e = buf + pl.off[size_t(i)];
        float x0, y0, x1, y1;
        int rel = -1;
        if (!IsHeroTile(e, s) || !TileRect(e, &x0, &y0, &x1, &y1)) continue;
        const int b = TileBank(e, s, &rel);
        if (b < 0 || rel != 0) continue;
        BodyBox& bx = box[b];
        bx.x0 = fminf(bx.x0, x0); bx.y0 = fminf(bx.y0, y0); bx.x1 = fmaxf(bx.x1, x1); bx.y1 = fmaxf(bx.y1, y1);
    }
}
// IsHeroTile, or a tile on another of a fighter's palettes inside that fighter's body box (BodyBoxes).
bool IsHeroTileEx(const uint8_t* e, const Snap& s, const BodyBox* box) {
    if (IsHeroTile(e, s)) return true;
    auto* h = reinterpret_cast<const uint32_t*>(e);
    if ((h[3] & 0xFFFF) < 0x10 || (h[3] & 0xFFFF) >= 0x400) return false;
    float x0, y0, x1, y1;
    int rel = -1;
    if (!TileRect(e, &x0, &y0, &x1, &y1)) return false;
    const int b = TileBank(e, s, &rel);
    if (b < 0 || rel <= 0) return false;
    const BodyBox& bx = box[b];
    if (!(bx.x1 > bx.x0)) return false;
    const float mx = (bx.x1 - bx.x0) * 0.15f, my = (bx.y1 - bx.y0) * 0.15f;
    const float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
    return cx > bx.x0 - mx && cx < bx.x1 + mx && cy > bx.y0 - my && cy < bx.y1 + my;
}
// A sprite tile as the fighter shading sees it (fxcolors.h): 0 = not a fighter's (an effect, the HUD...), 1 = the
// fighter (every colour), 2 = mixed: *fx = the palette's effect colours (those pixels stay unshaded, fighter_ps.hlsl).
// Fighters without an effect-colour map: the old rule (IsHeroTileEx).
int TileFx(const uint8_t* e, const Snap& s, const BodyBox* box, uint16_t* fx) {
    auto* h = reinterpret_cast<const uint32_t*>(e);
    if (h[0] != 0x4000 || h[2] != 4 || h[1] != 4 * sizeof(Vtx) || !((h[3] >> 16) & 0xFF)) return 0;
    if ((h[3] & 0xFFFF) < 0x10 || (h[3] & 0xFFFF) >= 0x400) return 0;
    int rel = -1;
    const int b = TileBank(e, s, &rel);
    if (b < 0) return 0;
    if (!s.bankFxOn[b]) return IsHeroTileEx(e, s, box) ? 1 : 0;
    const uint16_t m = s.bankFx[b][rel] & 0xFFFE;
    if (!m) return 1;
    if (m == 0xFFFE) return 0;
    *fx = m;
    return 2;
}
// Mixed tiles' masks this frame: the offset-alpha marker 0x40 + row * 2 + (facing right) points the sprite shader
// at row `row` of these (shaderfx::SetFxRows). 32 rows; more distinct masks in one frame count as fighter.
uint16_t g_fxRows[32];
int g_nFxRows = 0;
int FxRow(uint16_t m) {
    for (int k = 0; k < g_nFxRows; k++) if (g_fxRows[k] == m) return k;
    if (g_nFxRows >= 32) return -1;
    g_fxRows[g_nFxRows] = m;
    return g_nFxRows++;
}

}  // namespace

void SetLog(void (*log)(const char*)) { g_log = log; }
void SetFx(bool on) {
    if (Fx() != on) Logf("atmos: stage effects %s", on ? "on" : "off");
    InterlockedExchange(&g_fx, on ? 1 : 0);
}
bool Fx() { return g_fx != 0; }
void SetLight(bool on) {
    if (Light() != on) Logf("atmos: stage light on fighters %s", on ? "on" : "off");
    InterlockedExchange(&g_light, on ? 1 : 0);
}
bool Light() { return g_light != 0; }
void SetFxStrength(int pct) {
    pct = pct < 0 ? 0 : pct > 200 ? 200 : pct;
    if (pct != g_fxPct) Logf("atmos: stage effects strength %d%%", pct);
    InterlockedExchange(&g_fxPct, pct);
}
int FxStrength() { return int(g_fxPct); }
void SetLightStrength(int pct) {
    pct = pct < 0 ? 0 : pct > 200 ? 200 : pct;
    if (pct != g_lightPct) Logf("atmos: stage light strength %d%%", pct);
    InterlockedExchange(&g_lightPct, pct);
}
int LightStrength() { return int(g_lightPct); }
void SetScreenSpace(bool on) {
    if ((g_screenSpace != 0) != on) Logf("atmos: smoke and embers %s", on ? "fixed to the screen" : "follow the stage");
    InterlockedExchange(&g_screenSpace, on ? 1 : 0);
}
bool ScreenSpace() { return g_screenSpace != 0; }
float AirshipClear() { return g_airClear; }
float DrawZoom() { return Zoom(); }
bool DrawCamera(float* x, float* y, float* zoom) {
    if (GetTickCount64() - g_drawCamTick > 200) return false;
    *x = g_drawCamX; *y = g_drawCamY; *zoom = Zoom();
    return true;
}
float ArchCover() { return g_archCover; }
void PerfReport(int frames, char* out, size_t n) {
    size_t o = 0;
    double sum = 0.0;
    for (int k = 0; k < kPerfN; k++) sum += g_perfMs[k];
    const double f = frames > 0 ? double(frames) : 1.0;
    o += size_t(sprintf_s(out + o, n - o, "glacier fx %.2f ms/frame:", sum / f));
    for (int k = 0; k < kPerfN && o < n; k++) o += size_t(sprintf_s(out + o, n - o, " %s %.2f", kPerfName[k], g_perfMs[k] / f));
    for (auto& v : g_perfMs) v = 0.0;
}
float ArchFloorShade(float x, float z) {
    if (GetTickCount64() - g_archScanTick > 500) return 0.f;   // (no glacier frames lately / effects off)
    // (as v1-v7's flat floor quads: alpha 0.5 x cover; the floor is at the grid's height, so the band's straight-down
    // grid and the arch's slanted one are read at the same point)
    return 0.5f * fmaxf(CoverAt(x, z), CoverDownAt(x, z)) * (g_fxNow / 100.f);
}
void SetBossGlass(int rec, float armor, float crack, float grow, float flash, float size, uint32_t rgb) {
    g_bossGlass = {rec, armor, crack, grow, flash, size, rgb};   // (the snapshot is taken on the same thread)
    g_bossGlassAt = GetTickCount64();
}
int BossTiles(float* out, int max) {
    AcquireSRWLockShared(&g_bossTileLock);
    const int n = GetTickCount64() - g_bossTilesAt > 500 ? 0 : (std::min)(max, int(g_bossTiles.size() / 4));   // (shaders turned off since: no old place)
    if (n) memcpy(out, g_bossTiles.data(), size_t(n) * 16);
    ReleaseSRWLockShared(&g_bossTileLock);
    return n;
}
void SetSnowTest(bool on) { g_snowTest = on; if (on) Logf("atmos: snowTest - a pretend hyper every 12 s on the glacier"); }
int FighterSnow(float* ndcX, float* amount, int max) {
    AcquireSRWLockShared(&g_fsLock);
    int n = g_fsN < max ? g_fsN : max;
    for (int k = 0; k < n; k++) { ndcX[k] = g_fsX[k]; amount[k] = g_fsAmt[k]; }
    ReleaseSRWLockShared(&g_fsLock);
    return n;
}
void SetZoom(float zoom) {
    g_zoom = zoom < 1.f ? 1.f : zoom;
    g_zoomTick = GetTickCount64();
}
void SetAnyStage(bool on) {
    if (on) Logf("atmos: lava look on every stage (stageFxAny)");
    InterlockedExchange(&g_any, on ? 1 : 0);
}

void TakeSnapshot(int slot, bool valid) {
    if (slot < 0 || slot >= kSlots) return;
    Snap s;
    if (valid) {
        __try {
            uintptr_t st = *reinterpret_cast<uintptr_t*>(kStatePtr);
            if (st) {
                s.stage = *reinterpret_cast<uint8_t*>(st + 0x6D04);
                s.camX = *reinterpret_cast<float*>(st + 0x6914);   // camera x (world units)
                if (!(s.camX > -1e5f && s.camX < 1e5f)) s.camX = 0.f;
                s.camY = *reinterpret_cast<float*>(st + 0x6918);   // camera height (normal 95; + = the view lower)
                if (!(s.camY > -1e5f && s.camY < 1e5f)) s.camY = 95.f;
                s.hyperFlag = *reinterpret_cast<uint8_t*>(st + 0x3D50);   // hyper background up (01 / 11), else 0
                if (!hyperbg::StageHidden()) s.hyperFlag = 0;   // "no effect": the stage stays (hyperbg.h)
                const uint8_t teamPhase = *reinterpret_cast<uint8_t*>(st + 0x324E0);   // 2..3 intro, 4 fight, 5 KO, 6+ win
                s.valid = true;
                // (the snowflake texture is off: the flakes are drawn from lines - EnsureFlakeTex never got its picture to
                // stick; kept for a later look)
                // if (s.stage == 0x07 && g_fxPct > 0) EnsureFlakeTex();
                for (int i = 0; i < 6; i++) {
                    auto* r = reinterpret_cast<uint8_t*>(st + game::kCharRecBase + size_t(i) * game::kSideBlockStride);
                    if (!r[0]) continue;
                    {
                        float fx = *reinterpret_cast<float*>(r + 0x50), fy = *reinterpret_cast<float*>(r + 0x54);
                        if (fx > -1e5f && fx < 1e5f && fy > -1e5f && fy < 1e5f) {
                            s.recOn[i] = true; s.recX[i] = fx; s.recY[i] = fy; s.recSuper[i] = r[0x310];
                            float fl = *reinterpret_cast<float*>(r + 0x574);
                            s.recFloor[i] = fl > -2000.f && fl < 2000.f ? fl : 0.f;
                            s.recHealth[i] = *reinterpret_cast<uint16_t*>(r + 0x578);
                            const uint8_t* box = *reinterpret_cast<uint8_t* const*>(r + 0x260);
                            if (box) {
                                const uint16_t a1 = *reinterpret_cast<const uint16_t*>(box);
                                const uint16_t a2 = *reinterpret_cast<const uint16_t*>(box + 2);
                                s.recAtk[i] = (a1 & 0x1FFF) != 0 || ((a2 & 0x1FFF) != 0 && !(a2 & 0x8000));
                            }
                        }
                    }
                    uint8_t pal = uint8_t(r[0x172] + 1);
                    s.pals[pal >> 5] |= 1u << (pal & 31);
                    if (s.nBanks < 6) {
                        const int nb = s.nBanks;
                        const int chId = r[game::kRecCharId];
                        s.bankFxOn[nb] = skins::FxOverride(i, chId, s.bankFx[nb]) || fxcolors::Masks(chId, s.bankFx[nb]);
                        // intro (team phase 2..3) / win pose (6+): helpers that only appear there stay shaded
                        uint16_t pm[8];
                        if (s.bankFxOn[nb] && ((teamPhase >= 2 && teamPhase <= 3) || (teamPhase >= 6 && teamPhase <= 9)) && fxcolors::PoseMasks(chId, pm))
                            for (int k = 0; k < 8; k++) s.bankFx[nb][k] &= pm[k];
                        if (i == g_bossGlass.rec && GetTickCount64() - g_bossGlassAt < 250) {
                            const BossGlass& g = g_bossGlass;
                            const float v[5] = {g.armor, g.crack, g.grow, g.flash, g.size};
                            s.bossBank = nb; memcpy(s.bossFx, v, sizeof(v)); s.bossRgb = g.rgb;
                            s.bossX = *reinterpret_cast<float*>(r + 0x50); s.bossY = *reinterpret_cast<float*>(r + 0x54);
                        }
                        s.bankRight[nb] = r[0x282] ? 1 : 0; s.banks[s.nBanks++] = r[0x172];
                    }
                }
                if (g_movePct > 0) {
                    const uint16_t* pr = reinterpret_cast<const uint16_t*>(st + 0x2C40);
                    // a fighter's palette that mixes body and effect colours: the glow's colour from its effect colours only
                    uint16_t qfx[128];
                    for (uint16_t& m : qfx) m = 0xFFFE;
                    for (int b = 0; b < s.nBanks; b++)
                        if (s.bankFxOn[b])
                            for (int rel = 0; rel < 8; rel++)
                                if (s.banks[b] + rel < 128 && (s.bankFx[b][rel] & 0xFFFE)) qfx[s.banks[b] + rel] = s.bankFx[b][rel];
                    for (int q = 0; q < 128; q++) {
                        float sr = 0.f, sg = 0.f, sb = 0.f, sw = 0.f, lmax = 0.f, lsum = 0.f;
                        int ln = 0, kMax = -1;
                        float cr[16] = {}, cg[16] = {}, cb[16] = {}, cl[16] = {};
                        bool ok[16] = {};
                        for (int k = 1; k < 16; k++) {
                            uint16_t c = pr[q * 16 + k];
                            if (!(c >> 12)) continue;   // transparent
                            if (!((qfx[q] >> k) & 1)) continue;   // a body colour of a mixed palette
                            float r4 = ((c >> 8) & 15) / 15.f, g4 = ((c >> 4) & 15) / 15.f, b4 = (c & 15) / 15.f;
                            float l = 0.3f * r4 + 0.59f * g4 + 0.11f * b4;
                            float wgt = l * l + 1e-4f;
                            sr += r4 * wgt; sg += g4 * wgt; sb += b4 * wgt; sw += wgt;
                            if (l > lmax) { lmax = l; kMax = k; }
                            lsum += l; ln++;
                            cr[k] = r4; cg[k] = g4; cb[k] = b4; cl[k] = l; ok[k] = true;
                        }
                        // The glow's hue (TheSplitScreenGuy 2026-11-26: "find the colors adjacent to white in the effect ... ryu's
                        // hadoken has an almost white center surrounded by blue"): effect palettes are brightness ramps,
                        // so the entries next to the brightest (near-white) one in palette order are the colour round
                        // the white core. Take the saturated, not-dark entries within 4 of it, weighted by saturation x
                        // brightness; if there are none there, the most saturated bright entry anywhere; else white-ish.
                        {
                            float hr = 0.f, hg = 0.f, hb = 0.f, hw = 0.f;
                            for (int pass = 0; pass < 2 && hw <= 0.f; pass++)
                                for (int k = 1; k < 16; k++) {
                                    if (!ok[k] || k == kMax || (pass == 0 && abs(k - kMax) > 4)) continue;
                                    float mxc = fmaxf(cr[k], fmaxf(cg[k], cb[k])), mnc = fminf(cr[k], fminf(cg[k], cb[k]));
                                    float sat = mxc > 1e-3f ? (mxc - mnc) / mxc : 0.f;
                                    if (sat < 0.25f || cl[k] < 0.25f) continue;
                                    float w = sat * cl[k];
                                    hr += cr[k] * w; hg += cg[k] * w; hb += cb[k] * w; hw += w;
                                }
                            if (hw > 0.f) { sr = hr; sg = hg; sb = hb; sw = hw; }   // the hue replaces the plain mean
                        }
                        s.meanLum[q] = uint8_t(Clamp01(ln ? lsum / ln : 0.f) * 255.f);
                        if (sw <= 0.f) { s.glow[q] = 0; continue; }
                        // brightness: of the weighted mean, pulled towards the brightest colour
                        float mr = sr / sw, mg = sg / sw, mb = sb / sw;
                        float lum = 0.5f * (0.3f * mr + 0.59f * mg + 0.11f * mb) + 0.5f * lmax;
                        float mx = fmaxf(mr, fmaxf(mg, mb));
                        if (mx > 1e-3f) { mr /= mx; mg /= mx; mb /= mx; }   // colour at full value
                        s.glow[q] = (uint32_t(Clamp01(lum) * 255.f) << 24) | (uint32_t(mr * 255.f) << 16) |
                                    (uint32_t(mg * 255.f) << 8) | uint32_t(mb * 255.f);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            s.valid = false;
        }
    }
    AcquireSRWLockExclusive(&g_lock);
    g_snap[slot] = s;
    ReleaseSRWLockExclusive(&g_lock);
}

// ---- Special-move light (TheSplitScreenGuy 2026-11-26: "lighting for character special moves, lighting up characters and also
// the environment") ------------------------------------------------------------------------------------------------
// Each frame the sprite blocks' tiles that are not the fighters' own body colours (a fighter's palettes 0-2 / 5-7 of
// its bank; 3 / 4 are the shared effect colours, and anything outside the banks = extra effect / system palettes)
// are weighed by their size on screen x their palette's brightness (Snap.glow; x 1.5 when drawn additively). Nearby
// tiles merge into one source; the strongest 4 become lights. Effects often blink every other frame, so the lights
// are kept between frames: a source found again near a light moves / recolours it, a light not seen fades out.
struct Glow { float x, y, w, r, g, b; };   // NDC centre, weight (NDC area x brightness), colour (sums -> mean)
struct MoveL { float x, y, k, r, g, b, rad; };
constexpr int kMoveMax = 4;
MoveL g_moveL[kMoveMax];
int g_nMoveL = 0;
SRWLOCK g_moveLock = SRWLOCK_INIT;
MoveLightOut g_moveOut[kMoveMax];
int g_nMoveOut = 0;
ULONGLONG g_moveTick = 0;

// A palette slot within a fighter's 8 (0 = main body colours), or -1 (outside every bank).
int RelOf(const Snap& s, int slotQ) {
    for (int i = 0; i < s.nBanks; i++) {
        int rel = slotQ - s.banks[i];
        if (rel >= 0 && rel < 8) return rel;
    }
    return -1;
}
// v2 (TheSplitScreenGuy 2026-11-26: Ryu's hadoken didn't light up): v1 took palettes 0-2 / 5-7 of every bank as body colours,
// but effects use them too (a fight with projectile characters: hundreds to thousands of tiles per 3 s on 1/2/5/6/7
// during specials). Now only palette 0 is the body; 3 / 4 (shared effect colours) always count; the others
// counted when the palette was bright on average (Snap.meanLum, still filled for diagnostics) - didn't work, v3:
// v3 (same day, a fight with Ryu / Iron Man / Cable / Sentinel / Ken / Mega Man): every one of those palettes is
// bright on average (0x84..0xD8), and several are steady BODY parts (Cable's palette 2, Iron Man's / Sentinel's
// extra colours...) - the fighters glowed all the time. So: palette 0 = body; 3 / 4 = effect; any other palette of
// a fighter's 8 = effect only where its tile lies outside that fighter's body (the box round its palette-0 tiles,
// grown by a margin) - a hadoken / beam leaves the body, an arm piece doesn't. Tiles outside every bank = effect.

// The frame's effect sources (NDC) into g; returns how many. Sprite blocks = every flat block after the first one
// (the HUD's), so an extra flat block (the airship's lightning flash) doesn't hide the sprites after it.
int g_gsTiles = 0, g_gsBody = 0, g_gsDim = 0, g_gsOk = 0;   // diagnostics (logged every few seconds)
int g_gsFrames = 0, g_gsSrcFrames = 0, g_gsLightFrames = 0;
int g_gsRel[8] = {};   // body tiles per palette within the fighter's 8 (0 = main body colours)
bool g_gsVerbose = false;   // party.ini [debug] moveLog = 1: the move-light log every 3 s instead of 30
float g_gsMaxW = 0.f, g_gsMaxK = 0.f;
char g_gsLight[120] = {};
char g_gsSample[320] = {};
uint8_t g_gsSeen[256] = {};
int ScanGlows(const uint8_t* buf, int bytes, int count, const Snap& s, Glow* g, int maxG) {
    struct Box { float x0 = 9.f, y0 = 9.f, x1 = -9.f, y1 = -9.f; };
    Box body[6];
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        int flats = 0;
        bool inFlat = false;
        uint32_t cur1 = kAlpha;
        uint32_t p = 0;
        for (int i = 0; i < count; i++) {
            if (p + 0x18 > uint32_t(bytes)) break;
            auto* h = reinterpret_cast<const uint32_t*>(buf + p);
            uint32_t kind = h[0], size = h[1], cnt = h[2], tex = h[3];
            if (p + 0x18 + size > uint32_t(bytes)) break;
            auto* d = reinterpret_cast<const float*>(buf + p + 0x18);
            p += 0x18 + size;
            if (kind == 4 && size == 0x80) {
                bool f = Flat(d);
                if (f && !inFlat) flats++;
                inFlat = f;
                continue;
            }
            if (kind == 1 && size == 4) { cur1 = *reinterpret_cast<const uint32_t*>(d); continue; }
            if (!(inFlat && flats >= 2 && kind == 0x4000 && cnt == 4 && size == 4 * sizeof(Vtx) && (tex >> 16))) continue;
            uint32_t tile = tex & 0xFFFF, pal = (tex >> 16) & 0xFF;
            if (tile < 0x10 || tile >= 0xC00 || pal < 1 || pal > 128) continue;
            const int q = int(pal) - 1;
            int bank = -1, rel = -1;
            for (int b = 0; b < s.nBanks; b++) {
                int r = q - s.banks[b];
                if (r >= 0 && r < 8) { bank = b; rel = r; break; }
            }
            auto* v = reinterpret_cast<const Vtx*>(d);
            float x0 = fminf(fminf(v[0].x, v[1].x), fminf(v[2].x, v[3].x)), x1 = fmaxf(fmaxf(v[0].x, v[1].x), fmaxf(v[2].x, v[3].x));
            float y0 = fminf(fminf(v[0].y, v[1].y), fminf(v[2].y, v[3].y)), y1 = fmaxf(fmaxf(v[0].y, v[1].y), fmaxf(v[2].y, v[3].y));
            float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
            if (pass == 0) {   // the fighters' bodies
                if (rel == 0) {
                    Box& bx = body[bank];
                    bx.x0 = fminf(bx.x0, x0); bx.y0 = fminf(bx.y0, y0); bx.x1 = fmaxf(bx.x1, x1); bx.y1 = fmaxf(bx.y1, y1);
                }
                continue;
            }
            g_gsTiles++;
            bool effect;
            // v4 (2026-12-07): a fighter with an effect-colour map (fxcolors.h): its palette glows if it has effect
            // colours, wherever it is (a summoned helper's body palette never does, a beam inside the body does)
            if (bank >= 0 && s.bankFxOn[bank]) effect = (s.bankFx[bank][rel] & 0xFFFE) != 0;
            else if (rel == 0) effect = false;
            // (palettes 3 / 4 too: one of the test fighters drew body parts with its palette 3 in every frame)
            else if (bank < 0) effect = true;
            else {
                const Box& bx = body[bank];
                float mx = (bx.x1 - bx.x0) * 0.15f + 0.02f, my = (bx.y1 - bx.y0) * 0.15f + 0.02f;
                effect = !(bx.x1 > bx.x0 && cx > bx.x0 - mx && cx < bx.x1 + mx && cy > bx.y0 - my && cy < bx.y1 + my);
            }
            if (!g_gsSeen[pal] && rel != 0) {
                g_gsSeen[pal] = 1;   // one sample per palette: b = inside its fighter's body, e = effect
                size_t sl = strlen(g_gsSample);
                if (sl < 280) sprintf_s(g_gsSample + sl, sizeof(g_gsSample) - sl, " %c%02X r%d", effect ? 'e' : 'b', pal, rel);
            }
            if (!effect) {
                g_gsBody++;
                if (rel >= 0) g_gsRel[rel]++;
                continue;
            }
            uint32_t gl = s.glow[q];
            float lum = float(gl >> 24) / 255.f;
            if (lum <= 0.45f) { g_gsDim++; continue; }
            g_gsOk++;
            if (!(cx > -1.2f && cx < 1.2f && cy > -1.2f && cy < 1.2f)) continue;
            float area = (x1 - x0) * (y1 - y0);
            float wgt = area * (lum - 0.35f) * (cur1 == kAdd ? 1.5f : 1.f);
            float cr = ((gl >> 16) & 255) / 255.f, cg = ((gl >> 8) & 255) / 255.f, cb = (gl & 255) / 255.f;
            int k = 0;
            for (; k < n; k++) {
                float mx = g[k].x / g[k].w, my = g[k].y / g[k].w;
                if (fabsf(mx - cx) < 0.22f && fabsf(my - cy) < 0.3f) break;
            }
            if (k == n && n < maxG) { g[n] = {0, 0, 0, 0, 0, 0}; n++; }
            if (k < n) {
                g[k].x += cx * wgt; g[k].y += cy * wgt; g[k].w += wgt;
                g[k].r += cr * wgt; g[k].g += cg * wgt; g[k].b += cb * wgt;
            }
        }
    }
    return n;
}

// Updates the kept lights from this frame's sources (zoom: the Hero Clash zoom, effects drawn 1/zoom as big).
void UpdateMoveLights(const Glow* g, int n, float zoom) {
    const float pct = float(g_movePct) / 100.f;
    bool used[kMoveMax] = {};
    // strongest sources first
    int order[16];
    int m = n < 16 ? n : 16;
    for (int i = 0; i < m; i++) order[i] = i;
    std::sort(order, order + m, [&](int a, int b) { return g[a].w > g[b].w; });
    for (int oi = 0; oi < m; oi++) {
        const Glow& s = g[order[oi]];
        float w = s.w * zoom * zoom;                       // as big as it would be unzoomed
        g_gsMaxW = fmaxf(g_gsMaxW, w);
        if (w < 0.004f) break;
        float x = s.x / s.w, y = s.y / s.w;
        float r = s.r / s.w, gg = s.g / s.w, b = s.b / s.w;
        float k = fminf(1.6f, sqrtf(w / 0.03f)) * pct;
        float rad = fminf(0.9f, 0.22f + 1.4f * sqrtf(w)) / zoom;
        int best = -1;
        float bd = 0.35f / zoom;
        for (int j = 0; j < g_nMoveL; j++) {
            if (used[j]) continue;
            float d = fabsf(g_moveL[j].x - x) + fabsf(g_moveL[j].y - y);
            if (d < bd) { bd = d; best = j; }
        }
        if (best < 0 && g_nMoveL < kMoveMax) { best = g_nMoveL++; g_moveL[best] = {x, y, 0.f, r, gg, b, rad}; }
        if (best < 0) continue;
        MoveL& l = g_moveL[best];
        used[best] = true;
        l.x += (x - l.x) * 0.7f; l.y += (y - l.y) * 0.7f;
        l.r += (r - l.r) * 0.5f; l.g += (gg - l.g) * 0.5f; l.b += (b - l.b) * 0.5f;
        l.rad += (rad - l.rad) * 0.5f;
        l.k = k > l.k ? l.k + (k - l.k) * 0.6f : l.k + (k - l.k) * 0.25f;   // quick to light, slower to dim
    }
    for (int j = 0; j < g_nMoveL; j++) if (!used[j]) g_moveL[j].k *= 0.8f;   // not seen: fade
    int w = 0;
    for (int j = 0; j < g_nMoveL; j++) if (g_moveL[j].k > 0.03f) g_moveL[w++] = g_moveL[j];
    g_nMoveL = w;
    AcquireSRWLockExclusive(&g_moveLock);
    g_nMoveOut = g_nMoveL;
    for (int j = 0; j < g_nMoveL; j++) {
        const MoveL& l = g_moveL[j];
        g_moveOut[j] = {l.x, l.y, l.rad, l.r * l.k, l.g * l.k, l.b * l.k};
    }
    g_moveTick = GetTickCount64();
    ReleaseSRWLockExclusive(&g_moveLock);
}
MoveLightWorld g_moveWOut[kMoveMax];
int g_nMoveWOut = 0;

// The environment part: an additive glow round each light and a pool of light on the floor below it (the floor's
// height on screen from the stage camera, the light's world x from the view), into blk (the back layer).
// The stage geometry itself (TheSplitScreenGuy 2026-11-26: "not sure if the actual geometry of the stage is being lit up, I
// mostly see the glow"): each light also gets a position in the stage (x from the view, height from the stage camera,
// depth 0 = the fighters' plane), and the stage's own 3D prims (before the frame's first flat projection) get its
// colour ADDED through their vertex offset colour (the game's shaders do rgb = tex x colour + offset), falling off
// with distance (radius ~2.5 x the light's screen radius) and facing (vertex normal towards the light).
struct MoveW { float x, y, z, rad, r, g, b; };
MoveW g_moveW[kMoveMax];
int g_nMoveW = 0;
bool g_moveTest = false;   // party.ini [debug] moveTest = 1: a steady strong red light at stage (0, 150, 0) (tests)
void PlaceMoveLights() {
    g_nMoveW = 0;
    if (g_moveTest) g_moveW[g_nMoveW++] = {0.f, 150.f, 0.f, 900.f, 1.6f, 0.f, 0.f};
    for (int j = 0; j < g_nMoveL && g_nMoveW < kMoveMax; j++) {
        const MoveL& l = g_moveL[j];
        float wx = g_view.camX + l.x * g_view.halfW;
        float ax, ay, bx, by;
        if (!stagelight::Project(wx, 0.f, 0.f, &ax, &ay) || !stagelight::Project(wx, 200.f, 0.f, &bx, &by) || fabsf(by - ay) < 1e-4f) continue;
        float wy = 200.f * (l.y - ay) / (by - ay);
        float k = fminf(1.6f, l.k);
        g_moveW[g_nMoveW++] = {wx, wy, 0.f, fmaxf(250.f, l.rad * g_view.halfW * 2.5f), l.r * k, l.g * k, l.b * k};
    }
    AcquireSRWLockExclusive(&g_moveLock);   // for the secondary shadows (shadow.cpp, next frame)
    g_nMoveWOut = 0;
    for (int j = 0; j < g_nMoveW; j++) {
        const MoveW& m = g_moveW[j];
        g_moveWOut[g_nMoveWOut++] = {m.x, m.y, m.z, m.rad, fmaxf(m.r, fmaxf(m.g, m.b)), m.r, m.g, m.b};
    }
    ReleaseSRWLockExclusive(&g_moveLock);
}
// e = one stage prim (0x2000..0x2003, 40-byte vertices: xyz, normal, uv, colour, offset) already copied to the output.
// m = the model matrix in force (the latest kind-7 entry: row vectors, rows r0 r1 r2 t; the vertices are the piece's
// own local coordinates - the first test light landed on the wrong pieces without it), or null = identity.
void LightStagePrim(uint8_t* e, const float* m) {
    auto* h = reinterpret_cast<const uint32_t*>(e);
    if (h[0] < 0x2000 || h[0] > 0x2003 || !h[2] || h[1] / h[2] != 40) return;
    static const float kId[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    if (!m) m = kId;
    for (uint32_t v = 0; v < h[2]; v++) {
        float* q = reinterpret_cast<float*>(e + 0x18 + v * 40);
        if ((reinterpret_cast<const uint32_t*>(q)[9] >> 24) & 0x01) continue;   // a custom stage layer without "fxLight" (customstage kNoMoveLight)
        const float px = q[0] * m[0] + q[1] * m[4] + q[2] * m[8] + m[12];
        const float py = q[0] * m[1] + q[1] * m[5] + q[2] * m[9] + m[13];
        const float pz = q[0] * m[2] + q[1] * m[6] + q[2] * m[10] + m[14];
        float nx = q[3] * m[0] + q[4] * m[4] + q[5] * m[8];
        float ny = q[3] * m[1] + q[4] * m[5] + q[5] * m[9];
        float nz = q[3] * m[2] + q[4] * m[6] + q[5] * m[10];
        float nl = sqrtf(nx * nx + ny * ny + nz * nz);
        if (nl > 1e-6f && nl == nl) { nx /= nl; ny /= nl; nz /= nl; } else { nx = ny = nz = 0.f; }
        float ar = 0.f, ag = 0.f, ab = 0.f;
        for (int j = 0; j < g_nMoveW; j++) {
            const MoveW& L = g_moveW[j];
            float dx = L.x - px, dy = L.y - py, dz = L.z - pz;
            // reach: depth counts 45 % (the scenery is mostly far behind the fighters' plane the light sits on)
            float d2 = dx * dx + dy * dy + dz * dz * 0.2f;
            if (d2 >= L.rad * L.rad) continue;
            float d = sqrtf(d2) + 1e-3f;
            float f = 1.f - d / L.rad;
            f *= f;
            float ndl = (nx * dx + ny * dy + nz * dz) / d;   // normal towards the light
            f *= (nx == 0.f && ny == 0.f && nz == 0.f) ? 0.6f : 0.35f + 0.65f * Clamp01(ndl);   // (no normal: half)
            ar += L.r * f; ag += L.g * f; ab += L.b * f;
        }
        if (ar + ag + ab < 0.01f) continue;
        uint32_t& o = reinterpret_cast<uint32_t*>(q)[9];
        auto add = [&](int sh, float a) {
            int c = int((o >> sh) & 255) + int(a * 150.f);
            o = (o & ~(255u << sh)) | (uint32_t(c > 255 ? 255 : c) << sh);
        };
        add(16, ar); add(8, ag); add(0, ab);
    }
}

void EmitMoveGlow(Block& blk, float z) {
    if (!g_nMoveL) return;
    blk.State(1, kAdd); blk.State(8, 2); blk.State(2, 0x30000);
    for (int j = 0; j < g_nMoveL; j++) {
        const MoveL& l = g_moveL[j];
        float k = fminf(1.f, l.k);
        // (v2: brighter / wider - v1's 0.22 x radius 1.4 barely showed even on the dark factory; v3: the stage
        // geometry is lit now (LightStagePrim), so only a faint air glow is left)
        Halo(blk, l.x, l.y, l.rad * 1.5f, l.rad * 1.5f * 1.333f, 0.16f * k, l.r, l.g, l.b, z);
        Halo(blk, l.x, l.y, l.rad * 0.7f, l.rad * 0.7f * 1.333f, 0.1f * k, l.r, l.g, l.b, z);
        // (v2's flat pool of light on the floor is gone: the floor geometry itself is lit)
    }
}

void SetMoveLight(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 200) pct = 200;
    InterlockedExchange(&g_movePct, pct);
    Logf("atmos: special-move light %d%%", pct);
}
int MoveLight() { return int(g_movePct); }
void SetMoveLog(bool verbose) { g_gsVerbose = verbose; g_archDump = verbose; }
void SetMoveTest(bool on) { g_moveTest = on; }
void SetStageFill(bool on) {
    InterlockedExchange(&g_stageFill, on ? 1 : 0);
    Logf("atmos: Hero Clash stage fixes %s", on ? "on" : "off");
}
bool StageFill() { return g_stageFill != 0; }
void SetBypass(bool on) { InterlockedExchange(&g_bypass, on ? 1 : 0); }
bool Bypass() { return g_bypass != 0; }
int MoveLightsWorld(MoveLightWorld* out, int max) {
    AcquireSRWLockShared(&g_moveLock);
    int n = GetTickCount64() - g_moveTick < 200 ? g_nMoveWOut : 0;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = g_moveWOut[i];
    ReleaseSRWLockShared(&g_moveLock);
    return n;
}
int MoveLights(MoveLightOut* out, int max) {
    AcquireSRWLockShared(&g_moveLock);
    int n = GetTickCount64() - g_moveTick < 200 ? g_nMoveOut : 0;   // stale (no frames rewritten) = none
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = g_moveOut[i];
    ReleaseSRWLockShared(&g_moveLock);
    return n;
}

bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount) {
    if (!buf || bytes <= 0 || count <= 0 || slot < 0 || slot >= kSlots) return false;
    if (g_bypass) return false;   // Insert: the vanilla look
    AcquireSRWLockShared(&g_lock);
    Snap s = g_snap[slot];
    ReleaseSRWLockShared(&g_lock);
    if (!s.valid) return false;
    g_drawCamX = s.camX; g_drawCamY = s.camY; g_drawCamTick = GetTickCount64();
    // The lava look (haze / glow / embers, the per-vertex tint) is the lava stage's only; the fighter marker is
    // set on every stage with stage lights (stagelight.cpp): fighter tiles carry it in the offset colour's alpha,
    // which the game's sprite shader never reads and ours (fighter_ps.hlsl) puts into the fighter mask.
    // A custom stage (customstage.cpp) borrows a built-in stage's effects ("gfx" "kit"): fs = the stage whose
    // effects are drawn; its lights and settings stay under the real (base) stage id, which stagelight / stagecfg
    // answer with the custom stage's own while it is up.
    const int kitSt = customstage::FxStage(s.stage);
    const bool custom = kitSt != -2;
    const int fs = custom ? kitSt : s.stage;
    g_lightStage = s.stage;
    const bool lava = fs == kLava || (g_any && !custom);
    // the final stage's green pools / spheres look, the cave's mist / drips (BuildFinal)
    const bool final = !lava && (fs == kFinal || fs == kCave || fs == 0x00 || fs == 0x09 ||
                                 fs == 0x01 || fs == 0x0A || fs == 0x0D || fs == 0x07);
    Snap sk = s;
    sk.stage = fs;
    // on / off and strengths: the stage's override or the global setting (stagecfg, editor Game settings)
    const int cfgStage = g_any && !custom ? kLava : s.stage;
    const bool fxOn = stagecfg::Fx(cfgStage), lightOn = stagecfg::Light(cfgStage);
    g_fxNow = stagecfg::FxStrength(cfgStage);
    g_customNow = custom;
    if (custom) g_fxNow = int(std::lround(float(g_fxNow) * customstage::GfxScale()));   // (a "gfx" trigger effect fades the kit)
    g_lightNow = stagecfg::LightStrength(cfgStage);
    const bool fx = fxOn && (lava || final), light = lightOn && lava;
    float sh[3];
    const bool shade = lightOn && !lava && FighterShade(s.stage, sh);
    const bool mark = shaderfx::Enabled() && lightOn && (lava || stagelight::HasLights(s.stage));
    // Hero Clash on the airship: its sky planes (texture 0xC1B, ~97 000 wide at z -100 000) end inside the zoomed-out
    // view (grey beyond them, TheSplitScreenGuy 2026-11-25): scaled up around their centre while zoomed out
    const bool fill = g_stageFill != 0;   // (editor "Fill Hero Clash stage gaps")
    const bool skyFix = fill && s.stage == 0x00 && Zoom() > 1.01f;
    const bool gapFix = fill && Zoom() > 1.01f && HasGapRules(s.stage);   // Hero Clash: copies over the stage's gaps
    const bool bigSky = fill && Zoom() > 1.01f && HasSkyRules(s.stage);   // Hero Clash: far backdrops scaled up
    const bool bgFix = fill && Zoom() > 1.01f && BackgroundColours(s.stage, nullptr, nullptr);
    const bool moveOn = slot == 3 && g_movePct > 0 && (s.stage != 0x0B || custom);   // the live frame; not in Training's void
    const bool boss = s.bossBank >= 0 && shaderfx::Enabled();   // Boss Clash: the armor's glint / cracks
    if (!fx && !light && !mark && !shade && !boss && !skyFix && !gapFix && !bigSky && !bgFix && !moveOn) return false;
    Plan& pl = g_pl;
    if (!PlanFrame(buf, bytes, count, pl, s.stage == 0x00 ? 0xC1Bu : 0u)) return false;

    const float t = float(GetTickCount64() % 3600000ull) / 1000.f;
    if (s.stage == 0x00 && pl.weatherArgb) {
        // The airship's weather (TheSplitScreenGuy 2026-11-25: it flies through clouds with lightning, then clear blue sky):
        // the game tints its sky planes FF737182 while in the clouds and FFFFFFFF in clear sky (recorded in a 1 v 1:
        // the switch ~74 s in; the clouds' extra layer, texture 0xC14, goes away with it). Clear amount 0..1, eased.
        float c = float((pl.weatherArgb >> 16) & 0xFF) / 255.f;
        float target = Clamp01((c - 0.45f) / 0.55f);
        float cur = g_airClear;
        cur += (target - cur) * 0.04f;
        g_airClear = cur;
        static int lastState = -1;
        int st = target > 0.5f ? 1 : 0;
        if (st != lastState) { lastState = st; Logf("atmos: airship weather %s (tint %08X)", st ? "clear" : "clouds", pl.weatherArgb); }
    }
    // A hyper background (the blue rays) replaces the stage while S+0x3D50 != 0 (Snap.hyperFlag). The stage-tied
    // effects (pool glow, halos, bubbles) would float over it, so they're left out then.
    const bool hyperBg = s.hyperFlag != 0;
    {
        static bool wasHyper[kSlots] = {};
        if (hyperBg != wasHyper[slot]) {
            wasHyper[slot] = hyperBg;
            Logf("atmos: stage %02X %s (S+0x3D50 = %02X)", s.stage,
                 hyperBg ? "hyper background: stage effects paused" : "stage back", s.hyperFlag);
        }
    }
    {
        // world: smoke and embers stay put in the stage when the camera pans / zooms; screen (the first
        // version, a setting since 2026-11-25): a fixed view, so they stay where they are on the screen
        float zm = Zoom();
        g_view = g_screenSpace ? View{0.f, 320.f, 1.f} : View{s.camX, 320.f * zm, zm};
    }
    g_bBack.Clear();
    g_bFront.Clear();
    g_bSky.Clear();
    // glacier: the aurora / the arch's shade on the fighters (with the stage effects, not over a hyper background)
    const bool aurora = fx && fs == 0x07 && !hyperBg;
    const bool archShade = aurora && g_coverMax > 0.01f;
    if (fx && final) {
        if (!hyperBg) BuildFinal(buf, sk, pl, t);   // tied to stage features: always paused under a hyper background
    } else if (fx) {   // lava: stays during hypers too (the TheSplitScreenGuy likes it over the hyper background)
        BuildField(g_back, t, false);
        BuildField(g_front, t, true);
        g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
        EmitField(g_bBack, g_back.smoke, pl.z);
        g_bBack.State(1, kAdd);
        EmitField(g_bBack, g_back.glow, pl.z);
        g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
        EmitField(g_bFront, g_front.smoke, pl.z);
        g_bFront.State(1, kAdd);
        EmitField(g_bFront, g_front.glow, pl.z);
        EmitEmbers(g_bFront, t, pl.z);
        // put back what the frame had in force after its last hero tile
        g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
    }
    if (fx && fs == 0x07 && slot == 3) {   // glacier: the fighters' snow (also over a hyper background)
        const double q = PerfNow();
        FighterSnowStep(sk, t);
        if (g_nBits) {   // with the floor, under the fighters (all of them; only the lying ones under a hyper background)
            g_bBack.State(1, kAlpha); g_bBack.State(8, 2); g_bBack.State(2, 0x30000);
            EmitSnowBits(g_bBack, t, pl.z, hyperBg ? 2 : 0);
        }
        if (g_nBits && pl.last >= 0 && hyperBg) {   // a hyper background: the ones in the air over it
            g_bFront.State(1, kAlpha); g_bFront.State(8, 2); g_bFront.State(2, 0x30000);
            EmitSnowBits(g_bFront, t, pl.z, 1);
            g_bFront.State(1, pl.st1); g_bFront.State(8, pl.st8); g_bFront.State(2, pl.st2);
        }
        PerfAdd(9, q);
    } else if (fs != 0x07) {
        AcquireSRWLockExclusive(&g_fsLock); g_fsN = 0; ReleaseSRWLockExclusive(&g_fsLock);
    }
    if (moveOn) {
        Glow gl[16];
        int ng = 0;
        __try {
            ng = ScanGlows(buf, bytes, count, s, gl, 16);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ng = 0;
        }
        UpdateMoveLights(gl, ng, Zoom());
        PlaceMoveLights();
        g_gsFrames++;
        if (ng) g_gsSrcFrames++;
        if (g_nMoveL) {
            g_gsLightFrames++;
            const MoveL& l0 = g_moveL[0];
            if (l0.k >= g_gsMaxK) {
                g_gsMaxK = l0.k;
                sprintf_s(g_gsLight, "x %.2f y %.2f rad %.2f rgb %.2f %.2f %.2f (ins %d z %.3f)", l0.x, l0.y, l0.rad, l0.r, l0.g, l0.b, pl.ins, pl.z);
            }
        }
        static ULONGLONG lastGs = 0;
        if (GetTickCount64() - lastGs > (g_gsVerbose ? 3000u : 30000u)) {
            lastGs = GetTickCount64();
            Logf("atmos: move light: %d frames, %d with sources, %d with lights, max w %.4f, max k %.2f [%s], zoom %.2f; tiles %d body %d (by palette 0..7: %d %d %d %d %d %d %d %d) lit %d; samples%s",
                 g_gsFrames, g_gsSrcFrames, g_gsLightFrames, g_gsMaxW, g_gsMaxK, g_gsLight, Zoom(), g_gsTiles, g_gsBody,
                 g_gsRel[0], g_gsRel[1], g_gsRel[2], g_gsRel[3], g_gsRel[4], g_gsRel[5], g_gsRel[6], g_gsRel[7], g_gsOk, g_gsSample);
            for (int& r : g_gsRel) r = 0;
            memset(g_gsSeen, 0, sizeof(g_gsSeen));
            g_gsTiles = g_gsBody = g_gsDim = g_gsOk = 0;
            g_gsFrames = g_gsSrcFrames = g_gsLightFrames = 0;
            g_gsMaxW = g_gsMaxK = 0.f;
            g_gsSample[0] = g_gsLight[0] = 0;
        }
        if (pl.ins >= 0) EmitMoveGlow(g_bBack, pl.z);
    }
    BodyBox bodyBox[6];   // the fighters' palette-0 boxes: their other palettes inside count too (Tron in Gustaff)
    g_nFxRows = 0;   // the mixed tiles' effect-colour rows of this frame (TileFx / FxRow)
    if (light || mark || shade || aurora || boss) { __try { BodyBoxes(buf, pl, s, bodyBox); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    size_t cap = size_t(bytes) + g_bBack.b.size() + g_bFront.b.size() + g_bSky.b.size() + 0x400;
    if (gapFix) cap += size_t(bytes);   // room for the gap copies
    int gapAdded = 0;
    if (cap < 0x200000) cap = 0x200000;
    if (out.size() < cap) out.resize(cap);
    size_t w = 0;
    const float* curModel = nullptr;   // the stage's model matrix in force (LightStagePrim)
    uint32_t outBlend = kAlpha;   // the frame's PVR blend in force (state 1)
    __try {
        for (int i = 0; i <= count; i++) {
            if (i == pl.ins && !g_bBack.b.empty()) { memcpy(out.data() + w, g_bBack.b.data(), g_bBack.b.size()); w += g_bBack.b.size(); }
            if (pl.last >= 0 && i == pl.last + 1 && !g_bFront.b.empty()) { memcpy(out.data() + w, g_bFront.b.data(), g_bFront.b.size()); w += g_bFront.b.size(); }
            if (i == count) break;
            uint32_t end = i + 1 < count ? pl.off[size_t(i + 1)] : uint32_t(bytes);
            uint32_t n = end - pl.off[size_t(i)];
            if (w + n > out.size()) return false;
            uint8_t* e = out.data() + w;
            memcpy(e, buf + pl.off[size_t(i)], n);
            {   // the blend in force: additive fighter effects (glows, sparks) are not marked as fighter
                auto* hh = reinterpret_cast<const uint32_t*>(e);
                if (hh[0] == 1 && hh[1] == 4 && n >= 0x1C) outBlend = *reinterpret_cast<const uint32_t*>(e + 0x18);
            }
            uint16_t tileFx = 0;
            const int cls = (light || mark || shade || aurora || boss) && i >= pl.first && i <= pl.last ? TileFx(e, s, bodyBox, &tileFx) : 0;
            if (cls) {
                auto* v = reinterpret_cast<Vtx*>(e + 0x18);
                // the fighter marker (fighter_ps.hlsl): 0xA5 = facing left, 0xA6 = facing right (facing-aware sun light);
                // a mixed tile (body + effect colours): 0x40 + its mask row * 2 + facing right
                const bool right = TileFacesRight(e, s);
                uint32_t markA = right ? 0xA6000000u : 0xA5000000u;
                if (cls == 2) { const int row = FxRow(tileFx); if (row >= 0) markA = uint32_t(0x40 + row * 2 + (right ? 1 : 0)) << 24; }
                // the boss's tiles: 0xB0 + right + 2 x also lit; a mixed one 0x80 + row * 2 + right (rows 0..15)
                const bool glass = boss && TileBank(e, s, nullptr) == s.bossBank;
                if (glass && outBlend != kAdd && g_bossTileW.size() < 4 * 512) {
                    const float z = Zoom(), hx = 320.f * z, hy = 240.f * z;
                    const float bx0 = fminf(fminf(v[0].x, v[1].x), fminf(v[2].x, v[3].x)), bx1 = fmaxf(fmaxf(v[0].x, v[1].x), fmaxf(v[2].x, v[3].x));
                    const float by0 = fminf(fminf(v[0].y, v[1].y), fminf(v[2].y, v[3].y)), by1 = fmaxf(fmaxf(v[0].y, v[1].y), fmaxf(v[2].y, v[3].y));
                    for (float q : {s.camX + bx0 * hx, s.camY - 95.f + (by0 + 0.46f) * hy, s.camX + bx1 * hx, s.camY - 95.f + (by1 + 0.46f) * hy}) g_bossTileW.push_back(q);
                }
                if (glass) markA = markA >= 0x40000000u && markA < 0x60000000u ? markA + 0x40000000u : uint32_t(0xB0 + (right ? 1 : 0) + (mark ? 2 : 0)) << 24;
                // (vertex light / shade colour the whole tile: on a mixed tile only when it is mostly body colours)
                const bool vtxLight = cls == 1 || __popcnt16(tileFx) < 8;
                if (aurora && vtxLight) for (int k = 0; k < 4; k++) AuroraVertex(v[k], t);   // glacier: aurora + the arch's shade
                for (int k = 0; k < 4; k++) {
                    // (also in normal-map mode: the warm lava cast stays, the normal maps add the shape on top)
                    if (light && vtxLight) LightVertex(v[k], t);
                    if (shade && vtxLight) ShadeVertex(v[k], sh);
                    // (an additive quad would fill the fighter mask as a rectangle: the tint showed it, 2026-12-07)
                    if ((mark || glass) && outBlend != kAdd) v[k].offset = (v[k].offset & 0x00FFFFFFu) | markA;
                }
            }
            if (skyFix && i <= pl.skyEnd) {
                auto* hh = reinterpret_cast<const uint32_t*>(e);
                if (hh[0] >= 0x2000 && hh[0] <= 0x2003 && (hh[3] & 0xFFFF) == 0xC1B && hh[2] && hh[1] / hh[2] == 40 &&
                    reinterpret_cast<const float*>(e + 0x18)[2] < -50000.f) {   // only the far sky planes
                    const float k = Zoom() * 1.8f;
                    for (uint32_t v = 0; v < hh[2]; v++) {
                        auto* q = reinterpret_cast<float*>(e + 0x18 + v * 40);
                        q[0] = pl.skyCx + (q[0] - pl.skyCx) * k;
                        q[1] = pl.skyCy + (q[1] - pl.skyCy) * k;
                    }
                }
            }
            uint32_t bgTop = 0, bgBot = 0;
            if (i == 0 && fill && BackgroundColours(s.stage, &bgTop, &bgBot)) {
                // The frame's first command is a flat quad over the whole picture in the background colour (grey /
                // blue); wherever the stage has gaps (Hero Clash's wide view) it shows. Per stage: a colour from the
                // stage's own sky at the top fading to its floor / water at the bottom (TheSplitScreenGuy 2026-11-25: gaps).
                auto* hh = reinterpret_cast<const uint32_t*>(e);
                if (hh[0] == 0x4000 && hh[2] == 4 && hh[1] == 4 * sizeof(Vtx) && (hh[3] & 0xFFFF) == 0xFFFF) {
                    auto* v = reinterpret_cast<Vtx*>(e + 0x18);
                    static bool logged = false;
                    if (!logged) { logged = true; Logf("atmos: background quad colours %08X %08X %08X %08X", v[0].argb, v[1].argb, v[2].argb, v[3].argb); }
                    for (int k = 0; k < 4; k++) v[k].argb = v[k].y > 0.f ? bgTop : bgBot;
                }
            }
            if (bigSky && i < (pl.first >= 0 ? pl.first : count)) BigSky(s.stage, e);
            if (pl.flatProj >= 0 && i < pl.flatProj) {   // the stage: lit by effects, glacier props shaded by the arch
                auto* he = reinterpret_cast<const uint32_t*>(e);
                if (he[0] == 7 && he[1] == 0x40) curModel = reinterpret_cast<const float*>(buf + pl.off[size_t(i)] + 0x18);
                else {
                    if (archShade) { const double q = PerfNow(); ArchShadePrim(e, curModel); PerfAdd(8, q); }   // (first: the move light adds on top)
                    if (moveOn && g_nMoveW) LightStagePrim(e, curModel);
                }
            }
            if (gapFix && i < (pl.first >= 0 ? pl.first : count)) w += GapCopies(s.stage, out.data(), w, n, out.size(), &gapAdded);
            w += n;
            if (i == pl.skyEnd && !g_bSky.b.empty()) {
                if (w + g_bSky.b.size() > out.size()) return false;
                memcpy(out.data() + w, g_bSky.b.data(), g_bSky.b.size());
                w += g_bSky.b.size();
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    if (boss) {   // the pattern sits on the sprite: its feet in NDC (the ground is at -0.46 at every zoom, party.cpp kGroundNdc), its texels
        const float z = Zoom(), k = s.bossFx[4];
        const float v[11] = {(s.bossX - s.camX) / (320.f * z), -0.46f + (s.bossY - s.camY + 95.f) / (240.f * z), 5.f / 3.f * k / (320.f * z),
                            15.f / 7.f * k / (240.f * z), s.bossFx[0], s.bossFx[1], s.bossFx[2], s.bossFx[3],
                             (s.bossRgb >> 16 & 255) / 255.f, (s.bossRgb >> 8 & 255) / 255.f, (s.bossRgb & 255) / 255.f};
        shaderfx::SetBossGlass(v);
        AcquireSRWLockExclusive(&g_bossTileLock);
        g_bossTiles.swap(g_bossTileW);
        g_bossTilesAt = GetTickCount64();
        ReleaseSRWLockExclusive(&g_bossTileLock);
        g_bossTileW.clear();
    }
    shaderfx::SetFxRows(g_fxRows, g_nFxRows);   // (mixed tiles' effect colours -> fighter_ps.hlsl)
    outBytes = int(w);
    // (blocks not inserted - no hero tiles: pl.ins / pl.last < 0 - must not count)
    outCount = count + (pl.ins >= 0 ? g_bBack.entries : 0) + (pl.last >= 0 ? g_bFront.entries : 0) +
               (pl.skyEnd >= 0 ? g_bSky.entries : 0) + gapAdded;
    if (gapAdded) {
        static ULONGLONG last = 0;
        if (GetTickCount64() - last > 10000) { last = GetTickCount64(); Logf("atmos: Hero Clash gap fill: %d copies (stage %02X)", gapAdded, s.stage); }
    }
    static int logged = 0;
    if (logged < 3) {
        logged++;
        Logf("atmos: slot %d stage %02X: %d commands -> %d (back %d, front %d, heroes #%d..#%d, z %.4f)", slot, s.stage,
             count, outCount, g_bBack.entries, g_bFront.entries, pl.first, pl.last, pl.z);
    }
    return true;
}

}  // namespace atmos
