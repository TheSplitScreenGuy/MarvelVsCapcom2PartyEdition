// The stage effects (rain, snow, petals, sand, lava ...) for the editor's preview: the game's own atmos.cpp compiled to
// WebAssembly (src\editor\fx.wasm, built by build.ps1 here), so the preview draws what a match draws.
// The page (index.html, csKit*) sets the camera and the stage's lights, calls fxBuild and draws the quads with WebGL.
#include <windows.h>
ULONGLONG g_fxClock = 100000;
#include <atmos.cpp>   // (src\party, on the include path)

namespace {
float g_p00 = 2.539f, g_p11 = 3.385f, g_m9 = 0.41f, g_cx = 0.f, g_cy = 95.f;
std::vector<stagelight::Light> g_lts;
std::vector<float> g_outV;    // x, y, argb (bits) per vertex, 4 per quad: TL BL TR BR
std::vector<int> g_outR;      // runs: additive (0 / 1), first quad, quads
int g_nBackRuns = 0;
uint32_t g_heroOut[2] = {0xFFFFFFFFu, 0};
constexpr int kBase = 0x0B;   // (any id: the effects ask for the lights of the stage being drawn)

void Flatten(const atmos::Block& b) {
    size_t at = 0;
    int add = 0;
    bool fresh = true;   // (a new block starts a new run)
    while (at + 24 <= b.b.size()) {
        uint32_t h[6];
        memcpy(h, b.b.data() + at, 24);
        const uint8_t* d = b.b.data() + at + 24;
        if (h[0] == 1) { uint32_t v; memcpy(&v, d, 4); add = v == atmos::kAdd; }
        else if (h[0] == 0x4000 && h[2] == 4) {
            const int q = int(g_outV.size() / 12);
            if (fresh || g_outR[g_outR.size() - 3] != add) { g_outR.push_back(add); g_outR.push_back(q); g_outR.push_back(0); }
            fresh = false;
            g_outR.back()++;
            for (int k = 0; k < 4; k++) {
                atmos::Vtx v;
                memcpy(&v, d + size_t(k) * sizeof(v), sizeof(v));
                float c;
                memcpy(&c, &v.argb, 4);
                g_outV.push_back(v.x); g_outV.push_back(v.y); g_outV.push_back(c);
            }
        }
        at += 24 + h[1];
    }
}
}  // namespace

// ---- what atmos.cpp asks the rest of the mod for
namespace stagelight {
std::vector<Light> Get(int) { return g_lts; }
bool HasLights(int) { return !g_lts.empty(); }
int FrameStage() { return kBase; }
bool Project(float x, float y, float z, float* nx, float* ny) {   // (index.html csProj)
    const float vz = z - 812.f, w = -vz;
    if (!(fabsf(w) > 1e-6f)) return false;
    *nx = (x - g_cx) * g_p00 / w;
    *ny = ((y - g_cy) * g_p11 + vz * g_m9) / w;
    return true;
}
}  // namespace stagelight
namespace stagecfg {
bool Fx(int) { return true; }
bool Light(int) { return true; }
int FxStrength(int) { return 100; }
int LightStrength(int) { return 100; }
int Shade(int) { return 0; }
int AuroraSize(int) { return 0; }
}  // namespace stagecfg
namespace customstage { int FxStage(int) { return -1; } float GfxScale() { return 1.f; } float GfxRed() { return 0.f; } }
namespace shaderfx { bool Enabled() { return false; } void SetFxRows(const uint16_t*, int) {} }
namespace hyperbg { bool StageHidden() { return false; } }
namespace skins { bool FxOverride(int, int, uint16_t*) { return false; } }
namespace fxcolors { bool Masks(int, uint16_t*) { return false; } bool PoseMasks(int, uint16_t*) { return false; } }
namespace gfx {
void* EngineTexture(uint32_t) { return nullptr; }
void* CreateTexture(uint32_t, uint32_t, uint32_t) { return nullptr; }
bool Read(void*, Image*) { return false; }
bool Write(void*, const Image&) { return false; }
int LastFormat() { return 0; }
}  // namespace gfx

#define FX_API(name) extern "C" __attribute__((export_name(#name)))
FX_API(fxCam) void fxCam(float p00, float p11, float m9, float x, float y, float zoom) {
    g_p00 = p00; g_p11 = p11; g_m9 = m9; g_cx = x; g_cy = y;
    atmos::g_zoom = zoom;
}
FX_API(fxLightsClear) void fxLightsClear() { g_lts.clear(); }
FX_API(fxLight) void fxLight(int type, float x, float y, float depth, float radius, float x0, float x1, float r, float g, float b,
                             float intensity, int anim, float speed, float phase, float swing) {
    stagelight::Light l;
    l.type = type; l.x = x; l.y = y; l.depth = depth; l.radius = radius; l.x0 = x0; l.x1 = x1; l.r = r; l.g = g; l.b = b;
    l.intensity = intensity; l.anim = anim; l.speed = speed; l.phase = phase; l.swing = swing;
    g_lts.push_back(l);
}
// Builds the frame of effects kit `stage` (a built-in stage's id) at `ms`, strength in %, fixed to the screen or not.
FX_API(fxBuild) void fxBuild(int stage, double ms, float pct, int screen) {
    using namespace atmos;
    if (!(ms > 0)) ms = 0;
    g_fxClock = 100000 + ULONGLONG(ms);
    g_zoomTick = g_fxClock;
    const float t = float(g_fxClock % 3600000ull) / 1000.f;
    g_fxNow = int(pct + 0.5f);
    g_customNow = true;
    g_lightStage = kBase;
    const float zm = Zoom();
    g_view = screen ? View{0.f, 320.f, 1.f} : View{g_cx, 320.f * zm, zm};
    g_drawCamX = g_cx; g_drawCamY = g_cy; g_drawCamTick = g_fxClock;
    g_bBack.Clear(); g_bFront.Clear(); g_bSky.Clear();
    if (stage == kLava) {   // (as Rewrite)
        BuildField(g_back, t, false);
        BuildField(g_front, t, true);
        g_bBack.State(1, kAlpha); EmitField(g_bBack, g_back.smoke, 1.f);
        g_bBack.State(1, kAdd); EmitField(g_bBack, g_back.glow, 1.f);
        g_bFront.State(1, kAlpha); EmitField(g_bFront, g_front.smoke, 1.f);
        g_bFront.State(1, kAdd); EmitField(g_bFront, g_front.glow, 1.f);
        EmitEmbers(g_bFront, t, 1.f);
    } else {
        Snap s;
        s.valid = true; s.stage = stage; s.camX = g_cx; s.camY = g_cy;
        Plan pl;
        BuildFinal(nullptr, s, pl, t);
    }
    g_outV.clear(); g_outR.clear();
    Flatten(g_bBack);
    g_nBackRuns = int(g_outR.size() / 3);
    Flatten(g_bFront);
}
FX_API(fxVerts) const float* fxVerts() { return g_outV.data(); }
FX_API(fxQuads) int fxQuads() { return int(g_outV.size() / 12); }
FX_API(fxRuns) const int* fxRuns() { return g_outR.data(); }
FX_API(fxRunCount) int fxRunCount() { return int(g_outR.size() / 3); }
FX_API(fxBackRuns) int fxBackRuns() { return g_nBackRuns; }
// The light the kit puts on a fighter's picture at NDC (x, y): colour multiplied, then added (two ARGB values); lava, snow.
FX_API(fxHero) const uint32_t* fxHero(int stage, float x, float y, int lightPct) {
    atmos::Vtx v{x, y, 1.f, 0.f, 0.f, 0xFFFFFFFFu, 0};
    const float t = float(g_fxClock % 3600000ull) / 1000.f;
    atmos::g_lightNow = lightPct;
    if (stage == atmos::kLava) atmos::LightVertex(v, t);
    else if (stage == 0x07) atmos::AuroraVertex(v, t);
    g_heroOut[0] = v.argb; g_heroOut[1] = v.offset;
    return g_heroOut;
}
