// Stage atmosphere (2026-11-24): per-stage haze, glow and embers drawn into the frame, and the stage's light
// on the fighters' sprites. First (and so far only) stage: 0x0E CAVE (LAVA).
//
// Runs on the draw thread as a second command rewrite after shadow.cpp (party.cpp chains them). In the
// frame's second flat block (the sprite tiles, see shadow.cpp "Frame phases"):
//   - behind the fighters (before the first hero tile): drifting smoke (a CPU noise field on a grid of
//     vertex-coloured quads, alpha blended) and the lava glow rising from the bottom (the same grid, additive);
//   - the hero tiles (0x10..0x3FF with a palette): vertex colour warmed / darkened towards the top, plus an
//     orange offset colour (added) that grows towards the bottom of the screen and flickers = lit from below;
//   - in front of the fighters (after the last hero tile): a thinner smoke layer and rising embers.
// The haze is screen space (works with the Hero Clash zoom and per Simultaneous cell).
//
// party.ini [gfx] stageFx = 1/0 (haze, glow, embers), stageLight = 1/0 (light on the fighters);
// [gfx] stageFxAny = 1 = use the lava look on every stage (testing). Editor Game settings -> Graphics.
#pragma once
#include <cstdint>
#include <vector>

namespace atmos {

void SetLog(void (*log)(const char*));
void SetFx(bool on);
bool Fx();
void SetLight(bool on);
bool Light();
// Strengths in percent, 0..200 (100 = default look). party.ini [gfx] stageFxStrength / stageLightStrength.
void SetFxStrength(int pct);
int FxStrength();
void SetLightStrength(int pct);
int LightStrength();
void SetAnyStage(bool on);
// Smoke and embers: false = placed in the stage (follow camera pans / zoom, default), true = fixed to the
// screen (the first version). party.ini [gfx] stageFxSpace = 0 / 1; editor Game settings.
void SetScreenSpace(bool on);
bool ScreenSpace();
// Airship (stage 00) weather, read from its sky planes' tint: 0 flying through clouds .. 1 clear sky (eased).
float AirshipClear();
// The game camera of the frame being drawn (world units: x, height y, Hero Clash zoom). False when none is recent.
bool DrawCamera(float* x, float* y, float* zoom);
// Glacier (stage 07): how much of the stage round the camera is under the ice arch right now, 0..1 (eased).
float ArchCover();
// Glacier timing: the effects' average ms per frame since the last call (frames = live frames in that time)
void PerfReport(int frames, char* out, size_t n);
// Glacier: the fighters' snow for the shader - each on-screen fighter's NDC x and snow amount 0..1 (0 right after a
// hyper, building back up); returns the count (0 off the glacier).
int FighterSnow(float* ndcX, float* amount, int max);
// Glacier: the arch's shade on the floor at stage (x, z), as an alpha 0..0.5 (0 when the glacier's effects aren't
// running); shadow.cpp draws it as depth-tested floor pieces.
float ArchFloorShade(float x, float z);
// Boss Clash (game thread, every frame): the super armor on the boss's sprite (fighter_ps.hlsl BossGlass). rec = its character record,
// armor 0..1 = the glint, crack 0..1 = the broken glass, grow 0..1 = how far the cracks have run, flash 0..1, size = its scale.
// Lapses 250 ms after the last call; needs the in-game shaders (shaderfx).
void SetBossGlass(int rec, float armor, float crack, float grow, float flash, float size, uint32_t rgb);
// The boss's body tiles of the last drawn frame, in world units: x0 y0 x1 y1 each (glassfx breaks a pane of that shape). Returns the count.
int BossTiles(float* out, int max);
void SetSnowTest(bool on);   // party.ini [debug] snowTest = 1: a pretend hyper every 12 s (testing)
// Draw thread, every frame: the Hero Clash draw zoom (the screen shows 640 x zoom world units).
void SetZoom(float zoom);
// The zoom set last (1 when none for 200 ms): custom-stage layers' zoomGrow.
float DrawZoom();

// Special-move light (2026-11-26): bright effect sprites (fireballs, beams, hyper flashes, hit sparks) light the
// stage behind them (additive glow + a pool of light on the floor) and the fighters (point lights for the lighting
// shaders). Strength in percent, 0 = off .. 200; party.ini [gfx] moveLight (default 100); editor Game settings.
void SetMoveLight(int pct);
int MoveLight();
void SetMoveLog(bool verbose);
void SetMoveTest(bool on);       // party.ini [debug] moveTest = 1: a steady red test light on the stage geometry   // party.ini [debug] moveLog = 1: its diagnostics line every 3 s (default 30)
struct MoveLightOut { float x, y, radius, r, g, b; };   // NDC centre + radius (x units), colour x strength
// The current frame's effect lights (draw thread writes, the lighting pass reads); returns how many (<= max).
int MoveLights(MoveLightOut* out, int max);

// The same lights placed in the stage (x, y, z stage units, reach radius, strength 0..1.6) for the secondary shadows
// (shadow.cpp; the previous frame's - the shadows are built before atmos runs). Returns how many (<= max).
struct MoveLightWorld { float x, y, z, rad, k, r, g, b; };   // r, g, b: its colour (customstage normal maps)
int MoveLightsWorld(MoveLightWorld* out, int max);

// Hero Clash stage fixes (far backdrops scaled up, gap-filling copies, the background colour per stage, the airship
// sky): party.ini [gfx] stageFill = 1 (default) / 0; editor Game settings "Fill Hero Clash stage gaps".
void SetStageFill(bool on);
bool StageFill();
// Insert key "vanilla look": everything atmos draws or changes is skipped while on (not saved).
void SetBypass(bool on);
bool Bypass();

// Game thread: remember the stage of the state that was just recorded (slot as shadow::TakeSnapshot).
void TakeSnapshot(int slot, bool valid);

// Draw thread: rebuild the commands into out. False = nothing to change.
bool Rewrite(const uint8_t* buf, int bytes, int count, int slot, std::vector<uint8_t>& out, int& outBytes, int& outCount);

}  // namespace atmos
