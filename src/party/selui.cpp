#include "selui.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>
#include <windows.h>
#include "game.h"
#include "cursor.h"
#include "gfx.h"
#include "overlay.h"
#include "cardart.h"
#include "sprcap.h"
#include "sprdata.h"
#include "vsel.h"
#include "skins.h"
#include "input.h"
#include "presetui.h"
#include "stageui.h"
#include "selgame.h"
#include "artrep.h"

int ClashKos(int r);   // party.cpp: K.O.s record r scored in this Hero Clash
bool ClashResult(int r, int* place, int* dmg, int* hp, int* lives);   // party.cpp (Hero Clash results)
namespace selui {
bool ExtraTileCentre(int x, int y, float* nx, float* ny);   // below, after the anonymous namespace
namespace {

// ---- Screen geometry (measured, see NOTES.md) ------------------------------------------------------
// Window calibration: px = 960 + 772 * ndcX, py = 540 - 540 * ndcY (MvC2 frame NDC).
constexpr float kColPx[8] = {584, 682, 793, 905, 1010, 1125, 1233, 1329};
constexpr float kRowPx[8] = {168, 241, 332, 431, 526, 630, 722, 799};
constexpr float kRowSqueeze[8] = {0.86f, 0.96f, 1.0f, 1.0f, 1.0f, 1.0f, 0.95f, 0.89f};  // sphere curvature
constexpr float kCx = 958.f;
uint32_t g_frame = 0;      // render frame counter (ring spin)
void (*g_log)(const char*) = nullptr;
constexpr bool kShowMiniMenu = false;  // compact per-cursor assist menu (standby, TheSplitScreenGuy request)
float g_ringHalfPx = 54.f;  // half size of the ring quad in window px (tunable: matches the real ring)

float PxToNdcX(float px) { return (px - 960.f) / 772.f; }
float PxToNdcY(float py) { return (540.f - py) / 540.f; }
float NdcW(float px) { return px / 772.f; }   // width in px -> NDC
float NdcH(float px) { return px / 540.f; }   // height in px -> NDC

// Extra tiles ("?" box, Abyss cells): their projected centre this frame (DrawExtraTiles), used for their cursors
// instead of the table.

// Party Edition Arcade: the grid table above is the Versus sphere's. In Arcade the sphere's camera differs, so
// FitArcadeCells maps the table onto where the portraits really are this frame: nx' = a nx + b, ny' = c ny + d.
bool g_cellFitOk = false;
float g_cellFit[4] = {1.f, 0.f, 1.f, 0.f};
// ... and the portraits' own screen centres this frame (Arcade; false = not seen: the fit above).
bool g_cellPosOk[8][8] = {};
float g_cellPos[8][8][2] = {};

void CellCentre(int x, int y, float* nx, float* ny) {
    if (ExtraTileCentre(x, y, nx, ny)) return;
    float px = kCx + (kColPx[x] - kCx) * kRowSqueeze[y];
    *nx = PxToNdcX(px);
    *ny = PxToNdcY(kRowPx[y]);
    if (g_cellFitOk && g_cellPosOk[y][x]) { *nx = g_cellPos[y][x][0]; *ny = g_cellPos[y][x][1]; return; }
    if (g_cellFitOk) {
        *nx = g_cellFit[0] * *nx + g_cellFit[1];
        *ny = g_cellFit[2] * *ny + g_cellFit[3];
    }
}

// How the sphere bends a grid cell (TheSplitScreenGuy 2026-12-14: angle the rings like the character boxes): the cell grid's
// local slope, as screen px per px of a middle cell. ax/ay = where a step right goes, bx/by = a step down.
// Corner cells come out narrower and skewed. Extra tiles ("?" box, Abyss) have no grid: flat.
void CellShape(int x, int y, float* ax, float* ay, float* bx, float* by) {
    float tx, ty;
    *ax = 1.f; *ay = 0.f; *bx = 0.f; *by = 1.f;
    if (x < 0 || x > 7 || y < 0 || y > 7 || ExtraTileCentre(x, y, &tx, &ty)) return;
    auto px = [](int c, int r) { return kCx + (kColPx[c] - kCx) * kRowSqueeze[r]; };
    const int x0 = x > 0 ? x - 1 : x, x1 = x < 7 ? x + 1 : x, y0 = y > 0 ? y - 1 : y, y1 = y < 7 ? y + 1 : y;
    const float refX = 105.f, refY = 97.f;   // middle cells' spacing (cols 3-4, rows 3-4)
    *ax = (px(x1, y) - px(x0, y)) / float(x1 - x0) / refX;
    *ay = 0.f;                                // rows are level across the sphere
    *bx = (px(x, y1) - px(x, y0)) / float(y1 - y0) / refY;
    *by = (kRowPx[y1] - kRowPx[y0]) / float(y1 - y0) / refY;
}

// Rectangle in pixel units relative to a centre given in NDC.
void Rect(float cx, float cy, float x0, float y0, float x1, float y1, uint32_t argb) {
    overlay::Quad(cx + NdcW(x0), cy - NdcH(y0), cx + NdcW(x1), cy - NdcH(y1), argb);
}

// ---- 5x7 pixel font ---------------------------------------------------------------------------------
// Capitals, digits, common punctuation; 'a' 'b' 'g' are alpha / beta / gamma (assist types); '\x01' / '\x02'
// are small up / down arrows. Other characters draw as a blank.
struct GlyphDef { char c; const char* r[7]; };
const GlyphDef kGlyphs[] = {
    {'A', {".XXX.", "X...X", "X...X", "XXXXX", "X...X", "X...X", "X...X"}},
    {'B', {"XXXX.", "X...X", "X...X", "XXXX.", "X...X", "X...X", "XXXX."}},
    {'C', {".XXX.", "X...X", "X....", "X....", "X....", "X...X", ".XXX."}},
    {'D', {"XXXX.", "X...X", "X...X", "X...X", "X...X", "X...X", "XXXX."}},
    {'E', {"XXXXX", "X....", "X....", "XXXX.", "X....", "X....", "XXXXX"}},
    {'F', {"XXXXX", "X....", "X....", "XXXX.", "X....", "X....", "X...."}},
    {'G', {".XXX.", "X...X", "X....", "X.XXX", "X...X", "X...X", ".XXXX"}},
    {'H', {"X...X", "X...X", "X...X", "XXXXX", "X...X", "X...X", "X...X"}},
    {'I', {".XXX.", "..X..", "..X..", "..X..", "..X..", "..X..", ".XXX."}},
    {'J', {"..XXX", "...X.", "...X.", "...X.", "...X.", "X..X.", ".XX.."}},
    {'K', {"X...X", "X..X.", "X.X..", "XX...", "X.X..", "X..X.", "X...X"}},
    {'L', {"X....", "X....", "X....", "X....", "X....", "X....", "XXXXX"}},
    {'M', {"X...X", "XX.XX", "X.X.X", "X.X.X", "X...X", "X...X", "X...X"}},
    {'N', {"X...X", "X...X", "XX..X", "X.X.X", "X..XX", "X...X", "X...X"}},
    {'O', {".XXX.", "X...X", "X...X", "X...X", "X...X", "X...X", ".XXX."}},
    {'P', {"XXXX.", "X...X", "X...X", "XXXX.", "X....", "X....", "X...."}},
    {'Q', {".XXX.", "X...X", "X...X", "X...X", "X.X.X", "X..X.", ".XX.X"}},
    {'R', {"XXXX.", "X...X", "X...X", "XXXX.", "X.X..", "X..X.", "X...X"}},
    {'S', {".XXXX", "X....", "X....", ".XXX.", "....X", "....X", "XXXX."}},
    {'T', {"XXXXX", "..X..", "..X..", "..X..", "..X..", "..X..", "..X.."}},
    {'U', {"X...X", "X...X", "X...X", "X...X", "X...X", "X...X", ".XXX."}},
    {'V', {"X...X", "X...X", "X...X", "X...X", "X...X", ".X.X.", "..X.."}},
    {'W', {"X...X", "X...X", "X...X", "X.X.X", "X.X.X", "X.X.X", ".X.X."}},
    {'X', {"X...X", "X...X", ".X.X.", "..X..", ".X.X.", "X...X", "X...X"}},
    {'Y', {"X...X", "X...X", ".X.X.", "..X..", "..X..", "..X..", "..X.."}},
    {'Z', {"XXXXX", "....X", "...X.", "..X..", ".X...", "X....", "XXXXX"}},
    {'0', {".XXX.", "X...X", "X..XX", "X.X.X", "XX..X", "X...X", ".XXX."}},
    {'1', {"..X..", ".XX..", "..X..", "..X..", "..X..", "..X..", ".XXX."}},
    {'2', {".XXX.", "X...X", "....X", "...X.", "..X..", ".X...", "XXXXX"}},
    {'3', {"XXXX.", "....X", "....X", ".XXX.", "....X", "....X", "XXXX."}},
    {'4', {"...X.", "..XX.", ".X.X.", "X..X.", "XXXXX", "...X.", "...X."}},
    {'5', {"XXXXX", "X....", "XXXX.", "....X", "....X", "X...X", ".XXX."}},
    {'6', {".XXX.", "X....", "X....", "XXXX.", "X...X", "X...X", ".XXX."}},
    {'7', {"XXXXX", "....X", "...X.", "..X..", "..X..", "..X..", "..X.."}},
    {'8', {".XXX.", "X...X", "X...X", ".XXX.", "X...X", "X...X", ".XXX."}},
    {'9', {".XXX.", "X...X", "X...X", ".XXXX", "....X", "....X", ".XXX."}},
    {'-', {".....", ".....", ".....", ".XXX.", ".....", ".....", "....."}},
    {'_', {".....", ".....", ".....", ".....", ".....", ".....", "XXXXX"}},
    {'.', {".....", ".....", ".....", ".....", ".....", ".XX..", ".XX.."}},
    {',', {".....", ".....", ".....", ".....", ".XX..", "..X..", ".X..."}},
    {'!', {"..X..", "..X..", "..X..", "..X..", "..X..", ".....", "..X.."}},
    {'?', {".XXX.", "X...X", "....X", "...X.", "..X..", ".....", "..X.."}},
    {'\'', {"..X..", "..X..", ".X...", ".....", ".....", ".....", "....."}},
    {'(', {"...X.", "..X..", ".X...", ".X...", ".X...", "..X..", "...X."}},
    {')', {".X...", "..X..", "...X.", "...X.", "...X.", "..X..", ".X..."}},
    {'&', {".XX..", "X..X.", "X.X..", ".X...", "X.X.X", "X..X.", ".XX.X"}},
    {'+', {".....", "..X..", "..X..", "XXXXX", "..X..", "..X..", "....."}},
    {':', {".....", ".XX..", ".XX..", ".....", ".XX..", ".XX..", "....."}},
    {'/', {"....X", "...X.", "...X.", "..X..", ".X...", ".X...", "X...."}},
    {'#', {".X.X.", ".X.X.", "XXXXX", ".X.X.", "XXXXX", ".X.X.", ".X.X."}},
    {'<', {"...X.", "..X..", ".X...", "X....", ".X...", "..X..", "...X."}},
    {'>', {".X...", "..X..", "...X.", "....X", "...X.", "..X..", ".X..."}},
    {'=', {".....", ".....", "XXXXX", ".....", "XXXXX", ".....", "....."}},
    {'%', {"XX...", "XX..X", "...X.", "..X..", ".X...", "X..XX", "...XX"}},
    {'*', {"..X..", "..X..", "XXXXX", ".XXX.", ".XXX.", ".X.X.", "X...X"}},   // star (stage favourites)
    {'a', {".....", ".....", ".XX.X", "X..X.", "X..X.", "X..X.", ".XX.X"}},   // alpha
    {'b', {".XX..", "X..X.", "X.X..", "X..X.", "X...X", "XXXX.", "X...."}},   // beta
    {'g', {".....", "X...X", ".X.X.", "..X..", ".X...", ".X...", ".X..."}},   // gamma
    {'\x01', {".....", "..X..", ".XXX.", "XXXXX", ".....", ".....", "....."}},   // up arrow
    {'\x02', {".....", ".....", ".....", "XXXXX", ".XXX.", "..X..", "....."}},   // down arrow
};
const GlyphDef* Glyph(char c) {
    for (const GlyphDef& g : kGlyphs) if (g.c == c) return &g;
    return nullptr;
}

// Draws text with its top-left at (px offsets from centre), pixel size px.
void Text(float cx, float cy, float ox, float oy, const char* s, float px, uint32_t argb) {
    for (int i = 0; s[i]; i++) {
        if (const GlyphDef* g = Glyph(s[i]))
            for (int r = 0; r < 7; r++)
                for (int c = 0; c < 5;) {   // one quad per horizontal run of lit pixels
                    if (g->r[r][c] != 'X') { c++; continue; }
                    int e = c;
                    while (e < 5 && g->r[r][e] == 'X') e++;
                    Rect(cx, cy, ox + c * px, oy + r * px, ox + e * px, oy + (r + 1) * px, argb);
                    c = e;
                }
        ox += 6 * px;
    }
}

// Ring (ellipse in NDC so it looks round on screen) around a centre, radius / thickness in px.
void Ring(float cx, float cy, float radiusPx, float thickPx, uint32_t argb) {
    const int kSeg = 28;
    for (int i = 0; i < kSeg; i++) {
        float a0 = 6.2831853f * i / kSeg, a1 = 6.2831853f * (i + 1) / kSeg;
        float ro = radiusPx, ri = radiusPx - thickPx;
        float p[8] = {
            cx + NdcW(ro * std::cos(a0)), cy + NdcH(ro * std::sin(a0)),
            cx + NdcW(ro * std::cos(a1)), cy + NdcH(ro * std::sin(a1)),
            cx + NdcW(ri * std::cos(a1)), cy + NdcH(ri * std::sin(a1)),
            cx + NdcW(ri * std::cos(a0)), cy + NdcH(ri * std::sin(a0)),
        };
        overlay::Quad4(p, argb);
    }
}

// ---- Per-player copies of the game's ring art ------------------------------------------------------
// Spare texture ids (the engine's select screen uses 0x810..0x81D; 0xFFF is its palette texture).
constexpr uint32_t kRingTexBase = 0xFF0;

struct RingTex {
    void* obj = nullptr;     // engine object we last filled
    uint32_t color = 0;      // colour it was filled with
};
RingTex g_ring[6];

// Ensures texture kRingTexBase+player holds the player's ring. Returns false if not available.
bool PrepareRing(int player) {
    uint32_t id = kRingTexBase + player;
    RingTex& r = g_ring[player];
    void* obj = gfx::EngineTexture(id);
    uint32_t col = cursor::ColorArgb(player);
    if (obj && obj == r.obj && col == r.color) return true;
    gfx::Image img;
    if (!cursor::RingImage(player, &img)) return false;
    if (!obj) obj = gfx::CreateTexture(id, img.width, img.height);
    if (!obj || !gfx::Write(obj, img)) { r.obj = nullptr; return false; }
    r.obj = obj;
    r.color = col;
    return true;
}

// ---- 3D tag ring ("1P 1P 1P ..." orbiting the sphere through the cursor's cell) ----------------------
// The game draws it per real cursor: state commands, cmd 4 (projection/view, 0x80 bytes), cmd 7 (model
// matrix, row-major rows r0 r1 r2 t), then ~34 prim-0x2000 quads (stride 0x28, texture 0x813) of a
// circle (radius 202.8) in the local YZ plane. r2 = direction from the sphere centre to the cell,
// r0/r1 = a fixed 45-degree tilt around it; the motion is UV scrolling baked into the vertices.
// We copy one side's commands each frame and re-emit them with a matrix for the virtual cursor's cell
// and a per-player copy of the tag texture.
constexpr uint32_t kTagTexBase = 0xFA0;  // + A*6 + B (0xFA0..0xFC3)
constexpr float kArcMin = 14.f, kArcMax = 100.f;   // kept part of each ring (degrees from the cell)
constexpr float kSlotTurnDeg = 45.f;                // trimmed rings: turn per slot (P1 top, P3 side, P5 bottom)
constexpr float kLonDeg[8] = {-39.2f, -28.1f, -16.75f, -5.5f, 5.5f, 16.75f, 28.1f, 39.2f};
constexpr float kLatDeg[8] = {35.0f, 25.0f, 15.16f, 4.91f, -4.91f, -15.16f, -25.0f, -35.0f};

struct SideRing {
    bool found = false;
    float proj[32];                    // cmd 4 data
    float model[16];                   // cmd 7 data
    int state1 = -1, state2 = -1, state8 = -1, state9 = -1;
    std::vector<float> verts;          // segments, 40 floats each (4 vertices x 10)
    std::vector<uint32_t*> hdrs;       // the game's recorded segment command headers (this frame)
    std::vector<float> arrows;         // near-side arrow triangles, 30 floats each (3 vertices x 10)
};
SideRing g_side[2];

// The game's standing preview of a side's real cursor (texture 0x81C / 0x81D): states, matrices and
// one 6-vertex triangle list (a 168x215 quad around the origin, placed by cmd 7's translation).
struct SidePreview {
    bool found = false;
    float proj[32], model[16];
    int state1 = -1, state2 = -1, state8 = -1, state9 = -1;
    float verts[60];
    uint32_t* hdr = nullptr;   // the game's command (collapsed when we redraw)
};
SidePreview g_prev[2];
// A side nobody steers yet during a party select (e.g. the CPU team one player picks for after their own,
// TheSplitScreenGuy 2026-12-04): the game's static preview of its idle real cursor is replaced by the animated one.
bool g_idleSide[2] = {false, false};
int g_endState[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};

struct Vec3 { float x, y, z; };
float Dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 Norm(Vec3 a) { float l = std::sqrt(Dot(a, a)); return l > 0 ? Vec3{a.x / l, a.y / l, a.z / l} : a; }

// Tangent basis at direction d: e1 horizontal, e2 "up" along the sphere.
void Basis(Vec3 d, Vec3* e1, Vec3* e2) {
    *e1 = Norm({d.z, 0.f, -d.x});
    *e2 = Cross(d, *e1);
}

// Collapses a recorded draw (all vertices onto the first) so it renders nothing.
void Collapse(float* d, uint32_t count, uint32_t strideWords) {
    for (uint32_t v = 1; v < count; v++)
        for (int c = 0; c < 3; c++) d[v * strideWords + c] = d[c];
}

uint32_t g_turnTint[2] = {0, 0};   // ARGB tint for each side's game assist menu (0 = none)
constexpr float kMenuScale = 0.6f, kMenuShiftX = 40.f, kMenuShiftY = -6.f;   // shrunk game assist menu
SideRing g_tmpSide[2];
SidePreview g_tmpPrev[2];

// The game's tag rings are cut to a short arc only when the sphere is crowded: with up to two players per
// side (1 vs 1, 2 vs 2, 1 vs 2, 1 vs 1 with 3 heroes each, every Simultaneous cell) there is room, so the
// full original ring stays (TheSplitScreenGuy 2026-11-20). Counted by players (distinct pickers), not picks.
bool g_fullRings = false;   // this frame (set by ScanRings)
int PlayersOnSide(int s) {
    int seen[3], n = 0;
    for (int k = 0; k < 3; k++) {
        vsel::View v = vsel::Get(s + 2 * k);
        if (!v.active || v.picker < 0) continue;
        bool dup = false;
        for (int i = 0; i < n; i++) dup |= seen[i] == v.picker;
        if (!dup) seen[n++] = v.picker;
    }
    return n;
}
bool FullRings() {
    for (int s = 0; s < 2; s++)
        if (vsel::TeamPhase(s) != vsel::Phase::None && PlayersOnSide(s) >= 3) return false;
    return true;
}

// Select screen fly-in: the sphere moves into place for the first frames, while the mod's cursors are drawn
// at fixed cell positions (and its tag rings at fixed angles). They stay hidden until the game's own
// cursor-ring transform (projection + model matrix) has stopped changing; then latched until select ends.
constexpr int kSettleFrames = 6;     // identical frames in a row = settled
constexpr int kSettleTimeout = 240;  // shown anyway after this many frames (if the transform never settles)
long g_newGame = 0;   // ++ per game launched from the settings panel (NewGame); every instance resets once
float g_hov[8][8] = {};   // sphere portraits: hover amount per cell (0..1), eased per drawn frame (FixHover)
struct Settle {
    long gen = 0;   // g_newGame this state belongs to
    bool inSelect = false, settled = false;
    int frames = 0, same = 0;
    float sig[48] = {};
    bool haveSig = false;
};
Settle g_settle;

void UpdateSettle() {
    Settle& s = g_settle;
    bool inSel = vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None;
    const long gen = s.gen;
    if (!inSel) { s = Settle{}; s.gen = gen; return; }
    if (!s.inSelect) { s = Settle{}; s.gen = gen; s.inSelect = true; }
    if (s.settled) return;
    s.frames++;
    const SideRing* r = g_tmpSide[0].found ? &g_tmpSide[0] : g_tmpSide[1].found ? &g_tmpSide[1] : nullptr;
    if (r) {
        float sig[48];
        memcpy(sig, r->proj, sizeof(r->proj));
        memcpy(sig + 32, r->model, sizeof(r->model));
        bool same = s.haveSig;
        for (int i = 0; i < 48 && same; i++)
            same = std::fabs(sig[i] - s.sig[i]) <= 1e-4f * (1.f + std::fabs(sig[i]));
        s.same = same ? s.same + 1 : 0;
        memcpy(s.sig, sig, sizeof(sig));
        s.haveSig = true;
    } else {
        s.same = 0;   // no ring drawn this frame: not settled yet
    }
    if (s.same >= kSettleFrames || s.frames >= kSettleTimeout) {
        s.settled = true;
        if (g_log) {
            char buf[96];
            snprintf(buf, sizeof(buf), s.same >= kSettleFrames ? "selui: sphere settled after %d frames"
                                                               : "selui: sphere settle timeout (%d frames)", s.frames);
            g_log(buf);
        }
    }
}

void ScanRingsInner(const bool* busy, const bool* managed);
bool CursorOnFiller(int s);

// Scans this frame's commands: captures ring / preview geometry (kept from earlier frames when the game
// doesn't draw them), cuts the rings, hides the game's assist menu while the feeder works, and hides
// the real cursors entirely on sides the mod manages.
void ScanRings() {
    bool busy[2], managed[2] = {vsel::Managed(0), vsel::Managed(1)};
    for (int s = 0; s < 2; s++) {
        vsel::Phase ph = vsel::TeamPhase(s);
        // Hide the game's assist menu while the mod moves the cursor, and during the colour phase (the
        // team's last menu stays open, waiting for its held confirm).
        busy[s] = vsel::FeederBusy(s) || ph == vsel::Phase::Colors || ph == vsel::Phase::Commit ||
                  vsel::AutoTurn(s);   // no visible menu for picks the mod confirms itself
        // A smaller team whose hidden cursor is on a filler (also once the team is done: the game's own
        // standing preview / cursor would show the last pick, a filler): all of the real cursor stays hidden.
        if (CursorOnFiller(s)) busy[s] = managed[s] = true;
        if (vsel::SpeedMenuHidden(s)) busy[s] = true;
        if (vsel::SpeedMenuOpen(s)) busy[s] = false;   // the game speed menu ("Free Select") is always shown
    }
    for (int s = 0; s < 2; s++)   // (only while the other team is choosing: the party previews are drawn then)
        g_idleSide[s] = !managed[s] && managed[s ^ 1] && vsel::InSelect() && vsel::TeamPhase(s) == vsel::Phase::None;
    for (int s = 0; s < 2; s++) {
        // P1/P2 keep the original menu colours; players 3..6 tint it.
        int turn = vsel::AssistTurn(s);
        int picker = turn >= 0 ? vsel::Get(turn).picker : -1;
        g_turnTint[s] = input::RealPlayer(picker) >= 2 ? cursor::ColorArgb(picker) : 0;
    }
    for (auto& s : g_tmpSide) { s.found = false; s.verts.clear(); s.hdrs.clear(); s.arrows.clear(); }
    for (auto& pv : g_tmpPrev) { pv.found = false; pv.hdr = nullptr; }
    g_fullRings = FullRings();
    ScanRingsInner(busy, managed);
    // A new select: the cached geometry is the last select's (its standing preview spot, its rings). Kept,
    // the party previews drew the players' start characters there, animated, while the new screen was
    // still flying in (TheSplitScreenGuy, after leaving a match and starting another). Only this select's draws count.
    // The mod doesn't step in the collection's menus, so leaving a match and launching a new game may never
    // show this overlay a frame without a select: a launch (NewGame) resets it explicitly.
    bool inSel = vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None;
    if (g_settle.gen != g_newGame) {
        g_settle = Settle{};
        g_settle.gen = g_newGame;
        memset(g_hov, 0, sizeof(g_hov));
    }
    if (inSel && !g_settle.inSelect)
        for (int i = 0; i < 2; i++) { g_side[i] = SideRing{}; g_prev[i] = SidePreview{}; }
    UpdateSettle();
    for (int i = 0; i < 2; i++) {
        if (g_tmpSide[i].found) std::swap(g_side[i], g_tmpSide[i]);
        else g_side[i].hdrs.clear();                 // keep cached geometry, drop stale pointers
        if (g_tmpPrev[i].found) g_prev[i] = g_tmpPrev[i];
        else g_prev[i].hdr = nullptr;
    }
}

void ScanRingsInner(const bool* busy, const bool* managed) {
    SideRing* g_side = g_tmpSide;      // fill the per-frame copies (shadowing the caches on purpose)
    SidePreview* g_prev = g_tmpPrev;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        const float* proj = nullptr; const float* model = nullptr;
        const float* lastScaled = nullptr;   // menu matrix already shrunk this frame
        int st[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            uint32_t kind = h[0], size = h[1];
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (kind == 4 && size == 0x80) proj = d;
            else if (kind == 7 && size == 0x40) model = d;
            else if (kind < 10 && size == 4) st[kind] = *reinterpret_cast<int*>(d);
            else if ((kind == 0x2000 || kind == 0x2001) && model &&
                     (h[3] & 0xFFFF) >= 0x816 && (h[3] & 0xFFFF) <= 0x81A && model[14] > 270.f &&
                     std::fabs(model[12]) > 60.f && std::fabs(model[12]) < 200.f &&
                     h[2] > 0 && size % h[2] == 0) {
                // The game's full-size assist menu (side by x sign). Hidden while the mod moves the real
                // cursor; tinted in the turn player's colour while they use it.
                int sd = model[12] < 0 ? 0 : 1;
                uint32_t stride = size / h[2] / 4;
                if (managed[sd] && !busy[sd] && model != lastScaled) {
                    // Shrink the menu so the preview carousel stays visible: scale each piece's matrix
                    // around the middle block and shift it towards the screen centre.
                    float* m = const_cast<float*>(model);
                    const float dir = sd == 0 ? -1.f : 1.f;               // menu x sign for this side
                    const float ax = dir * 115.f, ay = 68.f, az = 310.f, k = kMenuScale;
                    for (int i = 0; i < 12; i++) if (i % 4 != 3) m[i] *= k;
                    m[12] = ax + (m[12] - ax) * k - dir * kMenuShiftX;
                    m[13] = ay + (m[13] - ay) * k + kMenuShiftY;
                    m[14] = az + (m[14] - az) * k;
                    lastScaled = model;
                }
                if (busy[sd]) {
                    Collapse(d, h[2], stride);
                } else if (g_turnTint[sd] && stride >= 9 && (h[3] & 0xFFFF) == 0x819) {
                    // Tint only the menu's background grid (texture 0x819), not the option blocks.
                    uint32_t tint = g_turnTint[sd];
                    auto* du = reinterpret_cast<uint32_t*>(d);
                    for (uint32_t v = 0; v < h[2]; v++) {
                        uint32_t c = du[v * stride + 8], out = c & 0xFF000000u;
                        for (int sh = 0; sh < 24; sh += 8) {
                            float k = 0.35f + 0.65f * ((tint >> sh) & 0xFF) / 255.f;
                            out |= static_cast<uint32_t>(((c >> sh) & 0xFF) * k) << sh;
                        }
                        du[v * stride + 8] = out;
                    }
                }
            }
            else if ((kind == 0x2000 || kind == 0x2001) && model && (h[3] & 0xFFFF) >= 0x816 &&
                     (h[3] & 0xFFFF) <= 0x81A && std::fabs(model[12]) > 1.f &&
                     (vsel::AutoTurn(model[12] < 0 ? 0 : 1) || CursorOnFiller(model[12] < 0 ? 0 : 1) || vsel::SpeedMenuHidden(model[12] < 0 ? 0 : 1)) && !vsel::SpeedMenuOpen(model[12] < 0 ? 0 : 1) &&
                     !((h[3] & 0xFFFF) == 0x819 && kind == 0x2000) &&
                     h[2] > 0 && size % h[2] == 0) {
                // A pick the mod confirms itself, or a filler's menu (incl. its close animation when the
                // held last pick is released): its whole assist menu stays hidden, including the
                // fly-in (matrices further back than the open menu's). Excluded: the sphere's own tiles
                // and backdrop (tex 0x819 as 0x2000; the menu grid is 0x2001 x36) and centred pieces (x = 0).
                Collapse(d, h[2], size / h[2] / 4);
            }
            else if (kind == 0x2001 && size == 0xF0 && proj && model &&
                     ((h[3] & 0xFFFF) == 0x81C || (h[3] & 0xFFFF) == 0x81D)) {
                SidePreview& pv = g_prev[(h[3] & 0xFFFF) - 0x81C];
                pv.found = true;
                memcpy(pv.proj, proj, sizeof(pv.proj));
                memcpy(pv.model, model, sizeof(pv.model));
                pv.state1 = st[1]; pv.state2 = st[2]; pv.state8 = st[8]; pv.state9 = st[9];
                memcpy(pv.verts, d, sizeof(pv.verts));
                pv.hdr = h;
                int sd = (h[3] & 0xFFFF) - 0x81C;
                if (managed[sd] || g_idleSide[sd]) Collapse(d, 6, 10);   // we draw all previews
            }
            else if (kind == 0x2000 && ((h[3] & 0xFFFF) == 0x814 || (h[3] & 0xFFFF) == 0x815) &&
                     h[2] > 0 && size % h[2] == 0) {
                // The real cursor's 2D comet ring: hidden on managed sides.
                if (managed[(h[3] & 0xFFFF) - 0x814]) Collapse(d, h[2], size / h[2] / 4);
            }
            else if (kind == 0x2001 && (h[3] & 0xFFFF) == 0x816 && model && model[12] == 0.f &&
                     model[13] == 190.f && model[14] == 0.f && h[2] > 0 && size % h[2] == 0) {
                // The real cursor's small "1P"/"2P" corner tags on the sphere (P1 box u 0.5..0.69).
                if (managed[d[6] < 0.69f ? 0 : 1]) Collapse(d, h[2], size / h[2] / 4);
            }
            else if (kind == 0x2001 && (h[3] & 0xFFFF) == 0x813 && size == 0x78 && model) {
                // Arrow chevrons (2 triangles each) on both sides of the cell at about +-6..10 degrees.
                // Drop the ones past the character (local y < 0, kept with full rings); keep the near ones
                // for copying.
                float yy = d[1] + d[11] + d[21];
                if (yy < 0 && !g_fullRings) {
                    for (int v = 1; v < 3; v++)
                        for (int c = 0; c < 3; c++) d[v * 10 + c] = d[c];
                } else {
                    // Side by u: P1 arrows u 0.77..0.98, P2 0.52..0.73.
                    int sd = d[6] > 0.75f || d[16] > 0.75f ? 0 : 1;
                    SideRing& s = g_side[sd];
                    if (s.arrows.size() < 30 * 8) s.arrows.insert(s.arrows.end(), d, d + 30);
                    if (managed[sd]) Collapse(d, 3, 10);
                }
            }
            else if (kind == 0x2000 && (h[3] & 0xFFFF) == 0x813 && size == 0xA0 && proj && model) {
                SideRing& s = g_side[d[6] > 0.25f ? 0 : 1];   // u: P1 column 0.27..0.48, P2 lower
                // Cut the ring: keep only the arc that runs from the cell (local angle 0) back over the
                // sphere; collapse the rest (incl. the part continuing past the character).
                float yy = 0, zz = 0;
                for (int v = 0; v < 4; v++) { yy += d[v * 10 + 1]; zz += d[v * 10 + 2]; }
                float deg = std::atan2(yy, zz) * 57.29578f;
                if (!g_fullRings && (deg < kArcMin || deg > kArcMax)) {
                    for (int v = 1; v < 4; v++)
                        for (int c = 0; c < 3; c++) d[v * 10 + c] = d[c];
                    p += size + 0x18;
                    continue;
                }
                if (!s.found) {
                    s.found = true;
                    memcpy(s.proj, proj, sizeof(s.proj));
                    memcpy(s.model, model, sizeof(s.model));
                    s.state1 = st[1]; s.state2 = st[2]; s.state8 = st[8]; s.state9 = st[9];
                }
                if (&s == &g_side[1] && !g_fullRings) {
                    // P2's tags scroll away from the cell along the kept arc. All segments share the same
                    // v phase (tags repeat every 0.5 in v); shifting v by -2*phase reverses the motion
                    // without flipping the glyphs.
                    float phase = std::fmod(d[7], 0.5f);
                    if (phase < 0) phase += 0.5f;
                    for (int v = 0; v < 4; v++) d[v * 10 + 7] -= 2.f * phase;
                }
                if (s.verts.size() < 40 * 64) {
                    s.verts.insert(s.verts.end(), d, d + 40);
                    s.hdrs.push_back(h);
                }
                if (managed[&s == &g_side[0] ? 0 : 1]) Collapse(d, 4, 10);   // real cursor hidden
            }
            p += size + 0x18;
        }
        memcpy(g_endState, st, sizeof(st));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        for (int i = 0; i < 2; i++) { g_side[i].found = false; g_prev[i].found = false; }
    }
}

// Restores the state values the game's frame ended with (our 2D overlay was tuned against them).
void RestoreEndState() {
    for (int k : {1, 2, 8, 9})
        if (g_endState[k] >= 0) overlay::RawState(k, &g_endState[k], 4);
}

// Tag textures for an (A, B) player pair: id kTagTexBase + A*6 + B.
struct TagTex { void* obj = nullptr; uint32_t colA = 0, colB = 0; };
TagTex g_tagTex[36];

uint32_t PairTex(int a, int b) {
    int i = a * 6 + b;
    uint32_t id = kTagTexBase + i;
    TagTex& t = g_tagTex[i];
    void* obj = gfx::EngineTexture(id);
    uint32_t ca = cursor::ColorArgb(a), cb = cursor::ColorArgb(b);
    if (obj && obj == t.obj && ca == t.colA && cb == t.colB) return id;
    gfx::Image img;
    if (!cursor::TagImage(a, b, &img)) return 0;
    if (!obj) obj = gfx::CreateTexture(id, img.width, img.height);
    if (!obj || !gfx::Write(obj, img)) { t.obj = nullptr; return 0; }
    t.obj = obj; t.colA = ca; t.colB = cb;
    return id;
}

// Texture for ring segment j of a group of k players (sorted): segment shows tags 2j and 2j+1 of the
// repeating sequence m0 m1 .. m(k-1) m0 ...
uint32_t SegmentTex(const int* members, int k, size_t j) {
    return PairTex(members[(2 * j) % k], members[(2 * j + 1) % k]);
}

void DrawTagRing(const int* members, int k, int x, int y) {
    int side = members[0] % 2;
    if (!g_side[side].found) side ^= 1;
    const SideRing& s = g_side[side];
    if (!s.found || s.verts.empty()) return;
    for (int j = 0; j < k; j++) if (!SegmentTex(members, k, j)) return;
    // Source orientation: express r0/r1 in the tangent basis of the source cell, re-apply at ours.
    Vec3 r0{s.model[0], s.model[1], s.model[2]}, r1{s.model[4], s.model[5], s.model[6]};
    Vec3 sd{s.model[8], s.model[9], s.model[10]}, se1, se2;
    Basis(sd, &se1, &se2);
    const float kRad = 3.14159265f / 180.f;
    float lon = kLonDeg[x] * kRad, lat = kLatDeg[y] * kRad;
    Vec3 d{std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon)}, e1, e2;
    Basis(d, &e1, &e2);
    auto remap = [&](Vec3 r) {
        float a = Dot(r, se1), b = Dot(r, se2), c = Dot(r, sd);
        return Vec3{a * e1.x + b * e2.x + c * d.x, a * e1.y + b * e2.y + c * d.y, a * e1.z + b * e2.z + c * d.z};
    };
    Vec3 n0 = remap(r0), n1 = remap(r1);
    {
        // Per player (TheSplitScreenGuy 2026-11-20): 1P / 2P's ring leaves the cell towards the top corner like the
        // game's own, 3P / 4P's sideways, 5P / 6P's towards the bottom corner - trimmed or full: turn the
        // ring's plane about the cell axis d, mirrored on the P2 side. By the steering player (a player
        // running several slots, e.g. a Simultaneous cell, keeps one direction).
        int pk = vsel::Get(members[0]).picker;
        int slot = (pk >= 0 ? pk : members[0]) / 2;
        float a = kSlotTurnDeg * slot * (members[0] % 2 == 0 ? 1.f : -1.f) * 3.14159265f / 180.f;
        float c = std::cos(a), sn = std::sin(a);
        auto turn = [&](Vec3 v) {   // v is perpendicular to d: v' = v cos + (d x v) sin
            Vec3 x = Cross(d, v);
            return Vec3{v.x * c + x.x * sn, v.y * c + x.y * sn, v.z * c + x.z * sn};
        };
        n0 = turn(n0); n1 = turn(n1);
    }
    float m[16] = {n0.x, n0.y, n0.z, 0, n1.x, n1.y, n1.z, 0, d.x, d.y, d.z, 0,
                   s.model[12], s.model[13], s.model[14], 1};
    if (s.state1 >= 0) overlay::RawState(1, &s.state1, 4);
    if (s.state2 >= 0) overlay::RawState(2, &s.state2, 4);
    if (s.state8 >= 0) overlay::RawState(8, &s.state8, 4);
    if (s.state9 >= 0) overlay::RawState(9, &s.state9, 4);
    overlay::RawState(4, s.proj, sizeof(s.proj));
    overlay::RawState(7, m, sizeof(m));
    for (size_t i = 0; i + 40 <= s.verts.size(); i += 40)
        overlay::RawDraw(0x2000, &s.verts[i], 0x28, 4, SegmentTex(members, k, i / 40));
    // Arrow chevrons (their art is the right half of the tag texture, kept as-is in the pair textures).
    for (size_t i = 0; i + 30 <= s.arrows.size(); i += 30)
        overlay::RawDraw(0x2001, &s.arrows[i], 0x28, 3, SegmentTex(members, k, 0));
}

// Re-labels the game's own ring of a side (its recorded segment commands) for a shared cell.
void RelabelGameRing(int side, const int* members, int k) {
    for (size_t j = 0; j < g_side[side].hdrs.size(); j++) {
        uint32_t id = SegmentTex(members, k, j);
        if (!id) return;
        uint32_t* h = g_side[side].hdrs[j];
        h[3] = (h[3] & 0xFFFF0000u) | id;
    }
}

// ---- Standing previews for players 3..6 ---------------------------------------------------------------
constexpr uint32_t kPrevTexBase = 0xFC8;  // + player (0xFCA..0xFCD used)
int g_prevChar[6] = {-1, -1, -1, -1, -1, -1};
void* g_prevObj[6] = {};

const void* PreviewSource(int ch) {
    if (ch < 0 || ch > 0x3A || (ch >= 0x18 && ch <= 0x1A)) return nullptr;
    __try {
        uintptr_t gfxp = *reinterpret_cast<uintptr_t*>(0x142EF0AB0);
        uintptr_t sel = *reinterpret_cast<uintptr_t*>(game::kSelObjPtr);
        if (!gfxp || !sel) return nullptr;
        uintptr_t g8 = *reinterpret_cast<uintptr_t*>(gfxp + 8);
        int idx = ch < 0x1B ? ch : ch - 3;
        int off = idx * static_cast<int>(game::kPreviewSize) + *reinterpret_cast<int*>(sel + 0x94);
        return reinterpret_cast<const void*>(g8 - 0xBD20000 + static_cast<intptr_t>(off));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// Makes texture kPrevTexBase+player show character ch. Returns its id or 0.
uint32_t PreviewTex(int player, int ch) {
    uint32_t id = kPrevTexBase + player;
    void* obj = gfx::EngineTexture(id);
    if (obj && obj == g_prevObj[player] && ch == g_prevChar[player]) return id;
    const void* src = PreviewSource(ch);
    if (!src) return 0;
    if (!obj) obj = gfx::CreateTexture(id, 256, 256);
    if (!obj || !gfx::Upload(id, 256, 256, 0x300, src)) { g_prevObj[player] = nullptr; return 0; }
    g_prevObj[player] = obj;
    g_prevChar[player] = ch;
    return id;
}

// Draws one preview quad with the side's captured states, scaled around the feet and offset.
void DrawPreview(const SidePreview& pv, uint32_t tex, float scale, float dx, float dy, uint32_t argb) {
    float m[16];
    memcpy(m, pv.model, sizeof(m));
    for (int i = 0; i < 12; i++) if (i % 4 != 3) m[i] *= scale;   // scale the rotation rows
    m[12] += dx;
    m[13] += dy - 107.5f * (1.f - scale);                         // keep the feet on the floor
    if (pv.state1 >= 0) overlay::RawState(1, &pv.state1, 4);
    if (pv.state2 >= 0) overlay::RawState(2, &pv.state2, 4);
    if (pv.state8 >= 0) overlay::RawState(8, &pv.state8, 4);
    if (pv.state9 >= 0) overlay::RawState(9, &pv.state9, 4);
    overlay::RawState(4, pv.proj, sizeof(pv.proj));
    overlay::RawState(7, m, sizeof(m));
    float v[60];
    memcpy(v, pv.verts, sizeof(v));
    for (int i = 0; i < 6; i++) memcpy(&v[i * 10 + 8], &argb, 4);
    overlay::RawDraw(0x2001, v, 0x28, 6, tex);
}

// Per side: back to front, the slot-3 then slot-2 players' previews (smaller, dimmer, offset towards the
// centre and up), then the real cursor's preview in front (slightly shrunk to make room).
// ---- Animated idle previews (captured in matches by sprcap) ----------------------------------------
constexpr uint32_t kAnimTexBase = 0xFD0;   // + owner (0xFD0..0xFD5)
constexpr float kSpriteUnits = 1.25f;      // world units per sprite texel (static art is ~0.91)
struct AnimState { void* obj = nullptr; int ch = -1, frame = -1; };
AnimState g_anim[6];

// Puts frame `fi` of an idle into the owner's texture. Returns its id or 0.
uint32_t AnimTex(int owner, int ch, const sprcap::Idle& id, int fi) {
    uint32_t tex = kAnimTexBase + owner;
    AnimState& a = g_anim[owner];
    void* obj = gfx::EngineTexture(tex);
    if (obj && obj == a.obj && a.ch == ch && a.frame == fi) return tex;
    if (!obj) obj = gfx::CreateTexture(tex, 256, 256);
    if (!obj) return 0;
    const gfx::Image& f = id.frames[fi];
    gfx::Image img;
    img.width = img.height = 256;
    img.px.assign(256 * 256, 0);
    for (uint32_t y = 0; y < f.height && y < 256; y++)
        for (uint32_t x = 0; x < f.width && x < 256; x++) {
            uint32_t p = f.px[size_t(y) * f.width + x];   // stored 0xAARRGGBB-ish as read from the palette
            img.px[size_t(y) * 256 + x] = p;
        }
    if (!gfx::Write(obj, img)) { a.obj = nullptr; return 0; }
    a.obj = obj; a.ch = ch; a.frame = fi;
    return tex;
}

// Draws an idle frame standing on the preview floor (feet at local y = -107.5).
void DrawSprite(const SidePreview& pv, uint32_t tex, const gfx::Image& f, int ax, int ay, bool mirror,
                float scale, float dx, float dy, uint32_t argb) {
    float m[16];
    memcpy(m, pv.model, sizeof(m));
    for (int i = 0; i < 12; i++) if (i % 4 != 3) m[i] *= scale;
    m[12] += dx;
    m[13] += dy - 107.5f * (1.f - scale);
    if (pv.state1 >= 0) overlay::RawState(1, &pv.state1, 4);
    if (pv.state2 >= 0) overlay::RawState(2, &pv.state2, 4);
    if (pv.state8 >= 0) overlay::RawState(8, &pv.state8, 4);
    if (pv.state9 >= 0) overlay::RawState(9, &pv.state9, 4);
    overlay::RawState(4, pv.proj, sizeof(pv.proj));
    overlay::RawState(7, m, sizeof(m));
    const float k = kSpriteUnits;
    float xl = -ax * k, xr = (float(f.width) - ax) * k;
    float yt = -107.5f + ay * k, yb = -107.5f - (float(f.height) - ay) * k;
    float ul = 0.f, ur = f.width / 256.f, vt = 0.f, vb = f.height / 256.f;
    if (mirror) std::swap(ul, ur);
    // Corners: TL, BL, TR, BR -> two triangles (TL, BL, TR) (TR, BR, BL) like the game's preview list.
    float c[4][4] = {{xl, yt, ul, vt}, {xl, yb, ul, vb}, {xr, yt, ur, vt}, {xr, yb, ur, vb}};
    const int order[6] = {0, 1, 2, 3, 2, 1};
    float v[60];
    for (int i = 0; i < 6; i++) {
        memcpy(&v[i * 10], &pv.verts[0], 10 * sizeof(float));   // z, normal, offset colour from the template
        const float* cc = c[order[i]];
        v[i * 10 + 0] = cc[0]; v[i * 10 + 1] = cc[1];
        v[i * 10 + 6] = cc[2]; v[i * 10 + 7] = cc[3];
        memcpy(&v[i * 10 + 8], &argb, 4);
    }
    overlay::RawDraw(0x2001, v, 0x28, 6, tex);
}

// ---- Animated previews from the game's sprite data (sprdata) ---------------------------------------
constexpr int kDataW = 256, kDataH = 256, kDataOx = 128, kDataOy = 248;   // feet position in the texture
struct AnimCache { int ch = -1; std::vector<sprdata::Step> steps; int total = 0; };
AnimCache g_idleCache[6];
gfx::Image g_dataImg;          // size/anchor template for DrawSprite (contents unused)
struct DataTexState { void* obj = nullptr; int ch = -1, frame = -1, set = -1, gen = -1; };
DataTexState g_dataTex[6];

AnimCache g_tauntCache[6];
int g_doneFrame[2] = {-1, -1};   // render frame when the team's picks were all entered (taunt start)

// Taunt animation of a character (per-character (group, anim) table, found by src\tools\tauntscan.ps1).
const AnimCache* TauntOf(int owner, int ch) {
    AnimCache& c = g_tauntCache[owner];
    if (c.ch != ch) {
        c.ch = ch; c.total = 0; c.steps.clear();
        if (ch >= 0 && ch < int(sizeof(game::kTaunt) / sizeof(game::kTaunt[0])) && game::kTaunt[ch][0] >= 0) {
            bool loops = false;
            if (sprdata::GetAnim(ch, game::kTaunt[ch][0], game::kTaunt[ch][1], &c.steps, &loops))
                for (const auto& s : c.steps) c.total += s.dur;
        }
    }
    return c.total > 0 ? &c : nullptr;
}

const AnimCache* IdleOf(int owner, int ch) {
    AnimCache& c = g_idleCache[owner];
    if (c.ch != ch) {
        c.ch = ch; c.total = 0; c.steps.clear();
        bool loops = false;
        if (ch == 0x38) {
            // Captain Commando (TheSplitScreenGuy 2026-12-16: no idle in the preview): his stand (group 0 anim 0) is one still frame
            // (81, held 48 ticks) - the only character without a moving stand in the data. He has three stances
            // (frames 81 / 82 / 83, anims 10..12) with a short switch into each (anims 16..18: 93 / 94 / 95 for 4
            // ticks, then the stance), so his preview cycles 82 -> 83 -> 81 through those switches.
            for (int a : {17, 18, 16}) {
                std::vector<sprdata::Step> part;
                if (sprdata::GetAnim(ch, 0, a, &part, &loops)) c.steps.insert(c.steps.end(), part.begin(), part.end());
            }
            if (c.steps.size() < 6) c.steps.clear();   // (not the expected data: the plain stand below)
        }
        if (!c.steps.empty() || sprdata::GetAnim(ch, 0, 0, &c.steps, &loops))
            for (const auto& s : c.steps) c.total += s.dur;
    }
    return c.total > 0 ? &c : nullptr;
}

// Renders frame `frame` of character ch (colour set) into the owner's texture when it changes.
uint32_t DataTex(int owner, int ch, int frame, int set) {
    uint32_t tex = kAnimTexBase + owner;
    DataTexState& s = g_dataTex[owner];
    void* obj = gfx::EngineTexture(tex);
    const skins::Palette* cp = set >= skins::kBuiltIn ? skins::Get(ch, set - skins::kBuiltIn) : nullptr;
    int gen = skins::Generation();
    if (obj && obj == s.obj && s.ch == ch && s.frame == frame && s.set == set && (!cp || s.gen == gen)) return tex;
    if (!obj) obj = gfx::CreateTexture(tex, kDataW, kDataH);
    if (!obj) return 0;
    gfx::Image img;
    bool ok = cp ? sprdata::RenderFrameWith(ch, frame, cp->colors, &img, kDataW, kDataH, kDataOx, kDataOy,
                                            skins::Skin(ch, set - skins::kBuiltIn))
                 : sprdata::RenderFrame(ch, frame, set < skins::kBuiltIn ? set : 0, &img, kDataW, kDataH, kDataOx, kDataOy);
    if (!ok) return 0;
    if (!gfx::Write(obj, img)) { s.obj = nullptr; return 0; }
    s.obj = obj; s.ch = ch; s.frame = frame; s.set = set; s.gen = gen;
    g_dataImg.width = kDataW; g_dataImg.height = kDataH;
    return tex;
}

// ---- Colour phase: line-up + palette panels --------------------------------------------------------
// Per slot, towards the centre: each team spread evenly over its half of the 4:3 game area (~3.2 px per
// unit at 1080p, area about Â±228 units): x = -200, -125, -50 for the P1 side; mirrored for P2.
constexpr float kLineScale = 0.62f, kLineX0 = -35.f, kLineStep = 75.f;
constexpr float kDuoX0 = -30.f, kDuoStep = 112.f;   // two-fighter line-up (full size; panels Ã—1.25 fit)
constexpr float kWideScale = 0.78f, kWideStep = 95.f, kWideStepVs2 = 85.f;   // three fighters vs a smaller team
constexpr float kHeadUnits = 150.f;                                      // panel anchor above the feet
float g_headX[6], g_headY[6];
bool g_headOk[6];

// Projects a point (local x, y) of a preview quad drawn with model matrix m to NDC, like the game:
// clip = p * model * view * proj (row vectors; cmd 4 = projection then view).
bool Project(const SidePreview& pv, const float* m, float lx, float ly, float* nx, float* ny) {
    const float* proj = pv.proj;        // first 16 floats
    const float* view = pv.proj + 16;   // next 16
    float p[4] = {lx, ly, 0.f, 1.f}, a[4], b[4], c[4];
    for (int j = 0; j < 4; j++) a[j] = p[0] * m[j] + p[1] * m[4 + j] + p[2] * m[8 + j] + p[3] * m[12 + j];
    for (int j = 0; j < 4; j++) b[j] = a[0] * view[j] + a[1] * view[4 + j] + a[2] * view[8 + j] + a[3] * view[12 + j];
    for (int j = 0; j < 4; j++) c[j] = b[0] * proj[j] + b[1] * proj[4 + j] + b[2] * proj[8 + j] + b[3] * proj[12 + j];
    if (std::fabs(c[3]) < 1e-5f) return false;
    *nx = c[0] / c[3];
    *ny = c[1] / c[3];
    return true;
}

// Turntable angle per side (degrees). Slot s stands at s*120 + angle; 0 = front. During assist turns
// the table turns so the turn player's character faces front.
float g_tableAng[2] = {0.f, 0.f};

void DrawPreviews(const vsel::View* views) {
    for (int side = 0; side < 2; side++) {
        SidePreview& pv = g_prev[side];
        if (pv.found && g_idleSide[side]) {
            // Nobody steers this side yet: the character under its idle real cursor, animated (was the game's
            // static art until a player started picking for it).
            uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
            int cx = st ? *reinterpret_cast<uint8_t*>(st + game::kCursorX + side) : -1;
            int cy = st ? *reinterpret_cast<uint8_t*>(st + game::kCursorY + side) : -1;
            int ch = cx >= 0 && cy >= 0 && cx < game::kGridW && cy < game::kGridH ? game::kGrid[cy][cx] : -1;
            if (selgame::BossClash() && side == selgame::kBossRec % 2)   // the boss's mark stands over it from the start (Draw)
                g_headOk[selgame::kBossRec] = Project(pv, pv.model, 0.f, -107.5f + kHeadUnits, &g_headX[selgame::kBossRec], &g_headY[selgame::kBossRec]);
            const AnimCache* ac = ch >= 0 ? IdleOf(side, ch) : nullptr;
            if (ac) {
                int t = int((g_frame + side * 17) % ac->total), frame = ac->steps.back().frame;
                for (const auto& s : ac->steps) { if (t < s.dur) { frame = s.frame; break; } t -= s.dur; }
                if (uint32_t tex = DataTex(side, ch, frame, 0))
                    DrawSprite(pv, tex, g_dataImg, kDataOx, kDataOy, side == 0, 1.f, 0.f, 0.f, 0xFFFFFFFF);
            } else if (uint32_t tex = ch >= 0 ? PreviewTex(side, ch) : 0) {
                DrawPreview(pv, tex, 1.f, 0.f, 0.f, 0xFFFFFFFF);
            }
            continue;
        }
        if (!pv.found || vsel::TeamPhase(side) == vsel::Phase::None) continue;   // geometry is cached
        float dir = side == 0 ? 1.f : -1.f;   // towards the screen centre

        // Ease the table towards its target (shortest way round).
        int turn = vsel::AssistTurn(side);
        int teamSize = vsel::TeamSize(side);
        float step = teamSize == 2 ? 180.f : 120.f;   // two fighters stand opposite each other
        float target = turn >= 0 ? -(turn / 2) * step : 0.f;
        float diff = std::fmod(target - g_tableAng[side] + 540.f, 360.f) - 180.f;
        g_tableAng[side] += std::fabs(diff) < 0.5f ? diff : diff * 0.15f;

        struct Item { int owner; float depth, x; };
        Item items[3];
        int n = 0;
        for (int s = 0; s < 3; s++) {
            int owner = side + s * 2;
            if (!views[owner].active) continue;
            float a = (s * step + g_tableAng[side]) * 3.14159265f / 180.f;
            items[n++] = {owner, std::cos(a), std::sin(a)};
        }
        for (int i = 0; i < n; i++)            // back to front
            for (int j = i + 1; j < n; j++)
                if (items[j].depth < items[i].depth) std::swap(items[i], items[j]);
        for (int i = 0; i < n; i++) {
            int owner = items[i].owner;
            const vsel::View& v = views[owner];
            int ch = v.state == vsel::State::Browse ? v.charId : v.lockId;
            float f = (items[i].depth + 1.f) * 0.5f;          // 1 = front, 0 = back
            float scale = 0.72f + 0.10f * f;
            if (turn >= 0) scale += 0.22f * f * f;             // the turn player's character steps up
            float dx = -14.f + 44.f * items[i].x;              // + = towards the centre
            float dy = 12.f * (1.f - f);
            uint32_t g = static_cast<uint32_t>(0xA8 + (0xFF - 0xA8) * f);
            uint32_t argb = 0xFF000000u | (g << 16) | (g << 8) | g;
            vsel::Phase ph = vsel::TeamPhase(side);
            bool lineUp = ph == vsel::Phase::Colors || ph == vsel::Phase::Commit || ph == vsel::Phase::Done;
            if (teamSize == 1) {
                // One fighter: no turntable / line-up, it stands where the game's own preview stands.
                scale = 1.f; dx = 0.f; dy = 0.f; argb = 0xFFFFFFFF;
            } else if (teamSize == 2 && lineUp) {
                // Two fighters: full size, side by side.
                scale = 1.f; dx = kDuoX0 + (owner / 2) * kDuoStep; dy = 0.f; argb = 0xFFFFFFFF;
            } else if (teamSize == 2) {
                // Two fighters on the turntable: full size in front, a little smaller behind.
                scale = 0.84f + 0.16f * f;
            } else if (lineUp && vsel::TeamSize(side ^ 1) < 3) {
                // Three fighters facing a smaller team: the free space in the middle lets the line-up
                // spread further in, a bit larger.
                int s = owner / 2;
                float stepW = vsel::TeamSize(side ^ 1) == 1 ? kWideStep : kWideStepVs2;   // vs a duo: less room
                scale = kWideScale; dx = kLineX0 + s * stepW; dy = 0.f; argb = 0xFFFFFFFF;
            } else if (lineUp) {
                // Colour phase and after: the three stand evenly spaced at the same depth and size.
                int s = owner / 2;
                scale = kLineScale; dx = kLineX0 + s * kLineStep; dy = 0.f; argb = 0xFFFFFFFF;
            }
            // Remember where this character stands (for the colour panel above its head).
            {
                float m[16];
                memcpy(m, pv.model, sizeof(m));
                for (int k = 0; k < 12; k++) if (k % 4 != 3) m[k] *= scale;
                m[12] += dir * dx;
                m[13] += dy - 107.5f * (1.f - scale);
                g_headOk[owner] = Project(pv, m, 0.f, -107.5f + kHeadUnits, &g_headX[owner], &g_headY[owner]);
            }
            if (ch < 0) continue;   // an empty cell: no preview ("?" box: vsel's cycling show character)
            // Animated idle rendered live from the game's sprite data (group 0, anim 0), else the static art.
            // Once the team's picks are all in, each character taunts once (staggered by slot), then idles again.
            const AnimCache* ac = nullptr;
            int t = 0;
            if (g_doneFrame[side] >= 0) {
                int since = int(g_frame) - g_doneFrame[side] - (owner / 2) * 12;
                if (since >= 0 && (ac = TauntOf(owner, ch)) != nullptr) {
                    if (since < ac->total) t = since;
                    else ac = nullptr;   // taunt finished: back to the idle loop
                }
            }
            if (!ac && (ac = IdleOf(owner, ch)) != nullptr) t = int((g_frame + owner * 17) % ac->total);
            if (ac) {
                int frame = ac->steps.back().frame;
                for (const auto& s : ac->steps) { if (t < s.dur) { frame = s.frame; break; } t -= s.dur; }
                if (uint32_t tex = DataTex(owner, ch, frame, v.colorSet)) {
                    DrawSprite(pv, tex, g_dataImg, kDataOx, kDataOy, side == 0,   // data faces left; mirror on the P1 side
                               scale, dir * dx, dy, argb);
                    continue;
                }
            }
            uint32_t tex = PreviewTex(owner, ch);
            if (!tex) continue;
            DrawPreview(pv, tex, scale, dir * dx, dy, argb);
        }
    }
}

// Skin list above a character during the colour phase: one row per choice (the 6 built-in colours, then
// the character's skins), each with an 8-colour strip and the name. Shows kSkinRows rows and scrolls to
// keep the choice in view (arrows when there is more). Player-coloured frame; "OK" once locked. Only
// that slot's picker can move it (vsel: up/down, left/right = page, right stick = fast).
constexpr int kSkinRows = 7, kSkinRowsClash = 11;
constexpr float kPanelScaleClash6 = 1.2f;   // 6-fighter Hero Clash
constexpr float kPanelScaleSolo = 1.5f, kPanelScaleDuo = 1.25f;   // panel size for 1- / 2-fighter teams
constexpr float kPanelScaleSoloFull = 2.1f;   // one fighter on a full screen (not a split cell): more room (TheSplitScreenGuy)
constexpr float kPanelScaleDuoFull = 1.55f;   // two fighters on a full screen (TheSplitScreenGuy: 2v2 panels larger)
constexpr float kPanelScaleWide = 1.1f;                            // 3 fighters vs a smaller team
int g_skinTop[6];   // first row shown, per owner
float g_panelBoost = 1.f;   // Simultaneous split: cells are drawn at about half size, the panel is enlarged

void DrawColorPanel(int owner, const vsel::View& v) {
    if (!g_headOk[owner]) return;
    // Enlarged panels of one team would overlap: only the slot its player is choosing now has one.
    if (g_panelBoost > 1.f && vsel::TeamSize(owner % 2) > 1 && !v.colorTurn) return;
    int ch = v.lockId;
    float cx = g_headX[owner], cy = g_headY[owner];
    // 6-fighter Hero Clash (TheSplitScreenGuy 2026-12-09: the panel "looks small"): a little larger and a taller list, using the
    // screen's height (the panels of one side sit next to each other, so the width can't grow much).
    const bool clash6 = selgame::HeroClash() && vsel::TeamSize(0) == 3 && vsel::TeamSize(1) == 3 && g_panelBoost <= 1.f;
    const int shownRows = g_panelBoost > 1.f ? 10 : clash6 ? kSkinRowsClash : kSkinRows;   // split cells: a taller list too
    // List rows: 0 = RANDOM, then colour set = row - 1 (vsel).
    const int sets = skins::kBuiltIn + skins::Count(ch), total = sets + 1, rows = (std::min)(total, shownRows);
    const int selRow = v.rndSkin ? 0 : v.colorSet + 1;
    // Scroll so the current choice is visible.
    int& top = g_skinTop[owner];
    if (selRow < top) top = selRow;
    if (selRow >= top + rows) top = selRow - rows + 1;
    top = (std::max)(0, (std::min)(top, total - rows));

    // Fewer fighters on the team = more room: the panel is drawn larger (all sizes below are unscaled
    // units, multiplied by k when drawn).
    const int teamSize = vsel::TeamSize(owner % 2);
    const float solo = g_panelBoost > 1.f ? kPanelScaleSolo : kPanelScaleSoloFull;
    const float duo = g_panelBoost > 1.f ? kPanelScaleDuo : kPanelScaleDuoFull;
    const float k = (teamSize == 1 ? solo : teamSize == 2 ? duo :
                     vsel::TeamSize((owner % 2) ^ 1) < 3 ? kPanelScaleWide : 1.f) *
                    (g_panelBoost > 1.f ? g_panelBoost * (teamSize == 1 ? 1.f : 1.25f) : 1.f) * (clash6 ? kPanelScaleClash6 : 1.f);
    auto R = [&](float a, float b, float c, float d, uint32_t argb) { Rect(cx, cy, a * k, b * k, c * k, d * k, argb); };
    auto T = [&](float ox, float oy, const char* s, float px, uint32_t argb) { Text(cx, cy, ox * k, oy * k, s, px * k, argb); };
    const float fpx = 1.5f;                                   // font pixel size (name text)
    const float rowH = 15.f, stripW = 40.f, pad = 5.f, headH = 13.f;
    float pw = 196.f;
    const float ph = headH + rows * rowH + 2 * pad;
    float x0 = -pw / 2, y0 = -ph - 6.f;                       // panel sits just above the anchor
    uint32_t col = cursor::ColorArgb(v.picker >= 0 ? v.picker : owner);
    float border = v.colorLocked ? 4.f : 2.f;
    // Panels of one side next to each other (TheSplitScreenGuy 2026-12-10: "too close together"): every panel of the side gets
    // the same width, the widest that leaves a gap between neighbours once the outer one is kept on screen, and
    // they are laid out left to right in that width (border counted as the locked one, 4).
    bool laidOut = false;
    if (teamSize >= 2) {
        float a[6]; int n = 0, me = -1;
        for (int o = owner % 2; o < 6; o += 2)
            if (g_headOk[o]) { if (o == owner) me = n; a[n++] = g_headX[o] * 772.f / k; }
        if (n >= 2 && me >= 0) {
            int ord[6]; for (int i = 0; i < n; i++) ord[i] = i;
            std::sort(ord, ord + n, [&](int p, int q) { return a[p] < a[q]; });
            const float b = 4.f, gap = 14.f, lo = -772.f / k + 4.f, hi = 772.f / k - 4.f;
            float L[6] = {};
            for (float w = 196.f; w >= 120.f; w -= 4.f) {
                bool ok = true;
                for (int i = 0; i < n; i++) {
                    int p = ord[i];
                    L[p] = (std::max)(lo, (std::min)(a[p] - w / 2 - b, hi - w - 2 * b));
                    if (i && L[p] < L[ord[i - 1]] + w + 2 * b + gap) ok = false;
                }
                pw = w;
                if (ok) break;
            }
            x0 = L[me] + b - a[me];   // (at 120 wide they may still touch: as narrow as they get)
            laidOut = true;
        }
    }
    // Keep the panel inside the game area (NDC -1..1) with a small margin.
    {
        float left = cx + NdcW((x0 - border - 4.f) * k), right = cx + NdcW((x0 + pw + border + 4.f) * k);
        if (laidOut) {}
        else if (left < -1.f) x0 += (-1.f - left) * 772.f / k;
        else if (right > 1.f) x0 -= (right - 1.f) * 772.f / k;
        float topY = cy - NdcH((y0 - 22.f) * k);              // the owner tag sits above the panel
        if (topY > 1.f) y0 += (topY - 1.f) * 540.f / k;
    }
    R(x0 - border, y0 - border, x0 + pw + border, y0 + ph + border, v.colorLocked ? col : 0xFF000000);
    R(x0, y0, x0 + pw, y0 + ph, 0xF0181818);
    // Header: "SKIN  3/12", arrows when the list continues.
    {
        char head[32];
        if (v.rndSkin) snprintf(head, sizeof(head), "SKIN ?/%d", sets);
        else snprintf(head, sizeof(head), "SKIN %d/%d", v.colorSet + 1, sets);
        T(x0 + pad, y0 + pad, head, fpx, 0xFFB0B0B0);
        if (top > 0) T(x0 + pw - pad - 20.f, y0 + pad, "\x01", fpx, 0xFFFFFFFF);
        if (top + rows < total) T(x0 + pw - pad - 10.f, y0 + pad, "\x02", fpx, 0xFFFFFFFF);
    }
    static const char* kBuiltInNames[skins::kBuiltIn] = {"LP COLOUR", "LK COLOUR", "HP COLOUR", "HK COLOUR", "A1 COLOUR", "A2 COLOUR"};
    const int maxChars = int((pw - 2 * pad - stripW - 6.f) / (6.f * fpx));
    for (int i = 0; i < rows; i++) {
        const int row = top + i, set = row - 1;   // set -1 = RANDOM
        float ry = y0 + pad + headH + i * rowH;
        bool sel = row == selRow;
        if (sel) {   // highlighted row: white bar, or the player's colour once locked
            R(x0 + 2, ry - 1, x0 + pw - 2, ry + rowH - 1, v.colorLocked ? col : 0xFFE8E8E8);
        } else if ((set == 0 || set == skins::kBuiltIn) && row > top) {   // dividers: RANDOM | built-ins | skins
            R(x0 + pad, ry - 1.5f, x0 + pw - pad, ry - 0.5f, 0xFF505050);
        }
        if (set < 0) {   // RANDOM: a "?" strip
            const float sx = x0 + pad, sy = ry + 1.5f;
            R(sx, sy, sx + stripW, sy + rowH - 5.f, 0xFF3A2A5A);
            T(sx + stripW / 2 - 2.5f * fpx, ry + 2.5f, "?", fpx, 0xFFFFE08A);
            T(sx + stripW + 6.f, ry + 2.5f, "RANDOM", fpx, sel ? 0xFF000000 : 0xFFFFE08A);
            continue;
        }
        // Colour strip: 8 chips from the main palette.
        uint32_t pal[16];
        std::string name;
        if (set < skins::kBuiltIn) {
            if (!sprdata::GetPalette(ch, set, 0, pal)) for (auto& c : pal) c = 0xFF404040;
            name = kBuiltInNames[set];
        } else {
            const skins::Palette* cp = skins::Get(ch, set - skins::kBuiltIn);
            if (!cp) continue;
            for (int c = 0; c < 16; c++) {
                uint16_t w = cp->colors[0][c];
                pal[c] = 0xFF000000u | ((w >> 8) & 15) * 17u << 16 | ((w >> 4) & 15) * 17u << 8 | (w & 15) * 17u;
            }
            name = cp->name.empty() ? "SKIN" : cp->name;
        }
        static const int kIdx[8] = {1, 3, 5, 7, 9, 11, 13, 15};
        const float chipW = stripW / 8.f, sx = x0 + pad, sy = ry + 1.5f;
        for (int c = 0; c < 8; c++)
            R(sx + c * chipW, sy, sx + (c + 1) * chipW, sy + rowH - 5.f, 0xFF000000u | (pal[kIdx[c]] & 0xFFFFFF));
        // Name: capitals, cut with ".." when too long.
        for (auto& c : name) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        if (int(name.size()) > maxChars) name = name.substr(0, size_t((std::max)(1, maxChars - 2))) + "..";
        uint32_t textCol = sel ? 0xFF000000 : (set < skins::kBuiltIn ? 0xFFA0A0A0 : 0xFFFFFFFF);
        T(sx + stripW + 6.f, ry + 2.5f, name.c_str(), fpx, textCol);
    }
    // Owner tag ("nP") on the panel's top-left; "OK" on the right when locked.
    int shown = input::RealPlayer(owner) >= 0 || v.picker < 0 ? owner : v.picker;   // owner absent: its picker
    char tag[3] = {static_cast<char>('1' + input::RealPlayer(shown)), 'P', 0};
    R(x0 - 2, y0 - 18, x0 + 26, y0 - 2, col);
    T(x0 + 1, y0 - 16, tag, 2.f, 0xFF000000);
    if (v.colorLocked) {
        R(x0 + pw - 26, y0 - 18, x0 + pw + 2, y0 - 2, col);
        T(x0 + pw - 23, y0 - 16, "OK", 2.f, 0xFF000000);
    }
}

uint32_t Darken(uint32_t argb, float f) {
    auto ch = [&](int s) { return static_cast<uint32_t>(((argb >> s) & 0xFF) * f) << s; };
    return (argb & 0xFF000000u) | ch(16) | ch(8) | ch(0);
}

// Boss Clash (TheSplitScreenGuy 2026-12-30: "some kind of distinguishing mark on the character that is chosen to be the boss"): a gold
// crown and BOSS on a red plate. x = middle, y = the plate's top (NDC), px = font pixel; the crown stands on the plate.
void DrawBossMark(float x, float y, float px) {
    const float w = cardart::Width("BOSS", px) + NdcW(5 * px), h = NdcH(12 * px), x0 = x - w / 2, o = NdcW(px), ov = NdcH(px);
    const float cw = NdcW(11 * px), ch = NdcH(9 * px), by = y + ov * 0.5f, band = ch * 0.3f;
    for (int pass = 0; pass < 2; pass++) {   // the crown: a black copy a little larger, then gold
        const float e = pass ? 0.f : o, ev = pass ? 0.f : ov;
        const uint32_t c = pass ? cardart::kGold : 0xFF000000;
        overlay::Quad(x - cw - e, by + band + ev, x + cw + e, by - ev, c);
        for (int k = -1; k <= 1; k++) {
            const float m = x + k * cw * 0.72f, hw = cw * 0.40f, tip = by + ch * (k ? 0.88f : 1.1f), tx = m + k * cw * 0.26f;
            const float t[8] = {m - hw - e, by + band, tx, tip + ev * 2.2f, tx, tip + ev * 2.2f, m + hw + e, by + band};
            overlay::Quad4(t, c);
        }
    }
    overlay::Quad(x0 - o, y + ov, x0 + w + o, y - h - ov, 0xFF000000);
    overlay::QuadV(x0, y, x0 + w, y - h, 0xFFF03040, 0xFF8C0818);
    overlay::Quad(x0, y - h + ov, x0 + w, y - h, cardart::kGold);
    cardart::Plain(x0 + NdcW(2.5f * px), y - NdcH(2.5f * px), "BOSS", px, 0xFFFFFFFF);
}
// The same mark upright (the fight card: TheSplitScreenGuy 2026-12-30, the wide one covered the face): the crown on a narrow plate, the
// letters under each other. xr = right edge, y = the crown's top.
void BossMarkUpright(float xr, float y, float px) {
    const float w = NdcW(9 * px), h = NdcH(35 * px), x0 = xr - w, xm = xr - w / 2, o = NdcW(px * 0.8f), ov = NdcH(px * 0.8f);
    const float cw = NdcW(6.5f * px), ch = NdcH(7 * px), by = y - ch * 1.1f, band = ch * 0.3f, top = by;
    for (int pass = 0; pass < 2; pass++) {
        const float e = pass ? 0.f : o, ev = pass ? 0.f : ov;
        const uint32_t c = pass ? cardart::kGold : 0xFF000000;
        overlay::Quad(xm - cw - e, by + band + ev, xm + cw + e, by - ev, c);
        for (int k = -1; k <= 1; k++) {
            const float m = xm + k * cw * 0.72f, hw = cw * 0.40f, tip = by + ch * (k ? 0.88f : 1.1f), tx = m + k * cw * 0.26f;
            const float t[8] = {m - hw - e, by + band, tx, tip + ev * 2.f, tx, tip + ev * 2.f, m + hw + e, by + band};
            overlay::Quad4(t, c);
        }
    }
    overlay::Quad(x0 - o, top, xr + o, top - h - ov, 0xFF000000);
    overlay::QuadV(x0, top - ov, xr, top - h, 0xFFF03040, 0xFF8C0818);
    overlay::Quad(x0, top - h + ov, xr, top - h, cardart::kGold);
    const char* s[4] = {"B", "O", "S", "S"};
    for (int i = 0; i < 4; i++) cardart::Plain(x0 + NdcW(2 * px), top - NdcH((2.2f + i * 8.f) * px), s[i], px, 0xFFFFFFFF);
}
void DrawCursor(int player, const vsel::View& v) {
    float cx, cy;
    CellCentre(v.x, v.y, &cx, &cy);
    // A slot whose owner isn't playing (a Simultaneous cell's slots 2 / 3) is its picker's: their tag
    // and colour (the ring texture stays the slot's).
    int shown = input::RealPlayer(player) >= 0 || v.picker < 0 ? player : v.picker;
    uint32_t col = cursor::ColorArgb(shown);
    bool locked = v.state == vsel::State::Locked;

    // Ring: dark outline + coloured ring (thicker when locked).
    // Ring sized to the cell (rows are ~95 px apart); slot 2 players get a slightly smaller ring so two
    // cursors on one cell stay distinguishable.
    int slot = player / 2;
    float rad = 48.f - slot * 4.f;
    if (PrepareRing(player)) {
        // The game's glow ring art, recoloured; drawn at the size of the real cursor ring.
        float half = g_ringHalfPx * (1.06f - slot * 0.08f);
        // Test variants: texture mode (1,1) / (1,2) / (1,0) / (2,1), all with blend 4/5.
        // This draw path ignores texture alpha (only vertex alpha blends), so the texture is stored
        // premultiplied (transparent texels black) and drawn additively (ONE, ONE), like a glow.
        // The art is two comet arcs; the game spins it. Locked cursors spin slower.
        float ang = g_frame * (locked ? -0.03f : -0.07f) + player * 1.3f;
        float p[8];
        const float corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};  // TL TR BR BL (screen)
        float ax, ay, bx, by;   // lies on the sphere like the cell under it (spins in that plane)
        CellShape(v.x, v.y, &ax, &ay, &bx, &by);
        for (int i = 0; i < 4; i++) {
            float dx = corner[i][0] * half, dy = corner[i][1] * half;
            float rx = dx * std::cos(ang) - dy * std::sin(ang), ry = dx * std::sin(ang) + dy * std::cos(ang);
            const float sx = rx * ax + ry * bx, sy = rx * ay + ry * by;
            p[i * 2] = cx + NdcW(sx);
            p[i * 2 + 1] = cy - NdcH(sy);
        }
        overlay::SetBlendFunc(1, 1);
        overlay::TexQuad4(p, kRingTexBase + player, 0xFFFFFFFF);
        overlay::SetBlendFunc(1, 0);  // back to opaque for the flat quads
    } else {
        Ring(cx, cy, rad + 2.f, locked ? 10.f : 7.f, 0xFF000000);
        Ring(cx, cy, rad, locked ? 6.f : 3.f, col);
    }

    // Tag "nP" on a plate over the ring's upper corner: P1-side players (3, 5) top-left, P2-side (4, 6)
    // top-right; slot 2 players sit lower so same-side tags on one cell don't overlap.
    char tag[3] = {static_cast<char>('1' + input::RealPlayer(shown)), 'P', 0};
    const float s = 2.5f, tw = 2 * 6 * s - s, th = 7 * s;
    float tx = (player % 2 ? 46.f - tw : -46.f), ty = -50.f + slot * 24.f;   // stacked by slot
    Rect(cx, cy, tx - 3, ty - 3, tx + tw + 3, ty + th + 3, locked ? col : 0xF0101010);
    Text(cx, cy, tx, ty, tag, s, locked ? 0xFF000000 : col);

    if (selgame::BossClash() && player == selgame::kBossRec) DrawBossMark(cx, cy + NdcH(rad + 22.f), 3.f);

    // Compact alpha/beta/gamma menu below the cell (on standby: the game's own menu is used now);
    // "OK" when the character is locked, the assist letter once it's chosen.
    if (v.state == vsel::State::Menu && kShowMiniMenu) {
        const char* names[3] = {"a", "b", "g"};
        float w = 21.f, h = 21.f, bx = -(3 * w + 4) / 2, by = rad - 6.f;
        Rect(cx, cy, bx - 3, by - 3, bx + 3 * w + 4 + 3, by + h + 3, 0xFF000000);
        for (int i = 0; i < 3; i++) {
            float x0 = bx + i * (w + 2);
            bool sel = (i == v.menu);
            Rect(cx, cy, x0, by, x0 + w, by + h, sel ? col : 0xFF202020);
            Text(cx, cy, x0 + 4.f, by + 2.f, names[i], 2.5f, sel ? 0xFF000000 : Darken(col, 0.8f));
        }
    } else if (locked) {
        // Character locked: "OK"; once the assist type is chosen, show its letter.
        float by = rad - 6.f;
        Rect(cx, cy, -18.f, by - 2, 18.f, by + 21.f, 0xFF000000);
        Rect(cx, cy, -16.f, by, 16.f, by + 19.f, col);
        if (v.assistDone) {
            const char* names[3] = {"a", "b", "g"};
            Text(cx, cy, -6.5f, by + 1.5f, names[v.lockAssist % 3], 2.5f, 0xFF000000);
        } else {
            Text(cx, cy, -12.f, by + 1.5f, "OK", 2.5f, 0xFF000000);
        }
    }
}

// ---- The game's "YOUR n HERO" cards (left / right of the sphere) for smaller teams ------------------
// Each side has three 100x300 cards, model translation (+-300, 260, z) with z = -50 (front), -245, -450.
// The game shuffles them (the newest pick comes to the front), but each pick keeps its own slice of the
// side's card texture (0x810 P1 / 0x811 P2, u0 = 0.25 + 0.25 * pick), placeholder "YOUR n HERO" included.
// Every card piece (frame quads 0x812, art, "TYPE" label) is drawn under its own cmd-7 matrix at the
// card's position. For a team smaller than 3, the filler picks' cards are collapsed; a one-fighter
// team's card is moved to the front slot and enlarged.
// The name banner under the preview ((+-146, 36, 260), art slice u 0..0.123 of the same texture) shows the
// last pick entered, so it is hidden once the feeder enters the filler picks.
constexpr float kCardX = 300.f, kCardY = 260.f, kCardFrontZ = -50.f, kCardMidZ = -245.f;
constexpr float kCardSoloZ = -200.f, kCardSoloY = 235.f, kCardSoloScale = 1.25f;   // between front and middle
constexpr float kBannerX = 146.f, kBannerY = 36.f, kBannerZ = 260.f;

bool CardMatrix(const float* m) {
    return std::fabs(std::fabs(m[12]) - kCardX) < 3.f && std::fabs(m[13] - kCardY) < 3.f;
}
bool BannerMatrix(const float* m) {
    return std::fabs(std::fabs(m[12]) - kBannerX) < 3.f && std::fabs(m[13] - kBannerY) < 3.f &&
           std::fabs(m[14] - kBannerZ) < 3.f;
}

float g_soloRest[2][16];
bool g_soloRestOk[2] = {};
// Abyss forms (TheSplitScreenGuy 2026-12-14): the game has no name art for them, so the banner (which still names the last
// character it copied) is collapsed and "ABYSS n" is drawn at its projected centre (DrawBossBanners).
bool g_bossBannerOk[2] = {};
float g_bossBannerNdc[2][2] = {};

int g_arcTeam = 0;   // SetArcadeTeam
// Arcade's stage roulette between two matches (02-01-02-01) shows both teams' cards again, the fillers' too (2026-12-26).
bool ArcadeRoulette() {
    if (!g_arcTeam) return false;
    __try {
        const uint8_t* mb = *reinterpret_cast<uint8_t**>(game::kModePtr);
        return mb && mb[0] == 2 && mb[1] == 1 && mb[2] == 2 && mb[3] == 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void FixHeroCards() {
    const bool roulette = ArcadeRoulette();
    int size[2];
    bool any = false;
    // The name banner also goes while the side's skin panels are up (TheSplitScreenGuy 2026-12-04: it showed under them).
    bool skinPanel[2];
    for (int s = 0; s < 2; s++) {
        // The team size is known from the select's start, also for a side nobody has joined yet (its
        // three "YOUR n HERO" placeholders would show otherwise).
        size[s] = vsel::InSelect() ? vsel::TeamSize(s) : roulette && s == 0 ? g_arcTeam : 3;
        // (and after it: the banner would come back over the line-up once the skins are locked)
        vsel::Phase ph = vsel::TeamPhase(s);
        skinPanel[s] = vsel::InSelect() && (ph == vsel::Phase::Colors || ph == vsel::Phase::Commit || ph == vsel::Phase::Done);
        any |= size[s] < 3 || skinPanel[s] || vsel::BannerBoss(s) >= 0;
        g_bossBannerOk[s] = false;
    }
    if (!any) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        bool hideBanner[2] = {skinPanel[0], skinPanel[1]};
        if (uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr))
            for (int s = 0; s < 2; s++)
                hideBanner[s] |= size[s] < 3 &&
                    *reinterpret_cast<uint8_t*>(st + game::kPickCount + s * game::kSideBlockStride) >= size[s];
        auto* p0 = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        // Pass 1: where each pick's card stands this frame (from its art slice).
        float cardZ[2][3];
        bool have[2][3] = {};
        // Filler cards away from the resting spots (flying in when the filler is entered, dropping out
        // when the next pick takes the front): every piece of such a card shares its art's translation.
        float fillerAt[8][3];
        int nFiller = 0;
        // A one-fighter team's card away from its resting spot (the game's shuffle when the filler picks are
        // entered: it drops out and flies back). TheSplitScreenGuy 2026-12-09: in 1 vs 1 the art panel should stay still, so
        // its pieces are pinned to the pose it last had at rest.
        float soloFly[2][3];
        bool haveFly[2] = {};
        const float* model = nullptr;
        uint8_t* p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            uint32_t tex = h[3] & 0xFFFF;
            if (h[0] == 7 && h[1] == 0x40) model = d;
            else if (h[0] == 0x2001 && h[1] == 0xF0 && (tex == 0x810 || tex == 0x811) && model) {
                int side = int(tex - 0x810);
                int pick = static_cast<int>(std::floor((d[6] - 0.25f) / 0.25f + 0.5f));
                bool slice = d[6] > 0.2f && pick >= 0 && pick < 3;
                if (slice && CardMatrix(model)) {
                    cardZ[side][pick] = model[14];
                    have[side][pick] = true;
                } else if (slice && pick == 0 && size[side] == 1 && !BannerMatrix(model) &&
                           std::fabs(std::fabs(d[0]) - 50.22f) < 1.f && std::fabs(std::fabs(d[1]) - 150.2f) < 1.f) {
                    memcpy(soloFly[side], model + 12, 3 * sizeof(float));
                    haveFly[side] = true;
                } else if (slice && pick >= size[side] && nFiller < 8 && !BannerMatrix(model) &&
                           std::fabs(std::fabs(d[0]) - 50.22f) < 1.f && std::fabs(std::fabs(d[1]) - 150.2f) < 1.f) {
                    // (a 100x300 card quad: not the VERSUS screen's background, which reuses tex 0x810)
                    memcpy(fillerAt[nFiller++], model + 12, 3 * sizeof(float));
                }
            }
            p += h[1] + 0x18;
        }
        auto fillerPiece = [&](const float* m) {
            for (int k = 0; k < nFiller; k++)
                if (std::fabs(m[12] - fillerAt[k][0]) < 3.f && std::fabs(m[13] - fillerAt[k][1]) < 3.f &&
                    std::fabs(m[14] - fillerAt[k][2]) < 3.f) return true;   // the "TYPE" label sits ~1 off
            return false;
        };
        // Pass 2: hide filler cards, move / enlarge a solo card.
        bool hide = false;
        const float* proj = nullptr;
        p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 4 && h[1] == 0x80) proj = d;
            if (h[0] == 7 && h[1] == 0x40) {
                hide = false;
                int flySide = -1;
                for (int s = 0; s < 2; s++)
                    if (haveFly[s] && g_soloRestOk[s] && !CardMatrix(d) && std::fabs(d[12] - soloFly[s][0]) < 3.f &&
                        std::fabs(d[13] - soloFly[s][1]) < 3.f && std::fabs(d[14] - soloFly[s][2]) < 3.f) flySide = s;
                if (flySide >= 0) {
                    float off[3] = {d[12] - soloFly[flySide][0], d[13] - soloFly[flySide][1], d[14] - soloFly[flySide][2]};
                    memcpy(d, g_soloRest[flySide], 16 * sizeof(float));
                    for (int k = 0; k < 3; k++) d[12 + k] += off[k];
                } else if (!CardMatrix(d) && fillerPiece(d)) {
                    hide = true;
                } else if (BannerMatrix(d)) {
                    const int bs = d[12] < 0 ? 0 : 1;
                    hide = hideBanner[bs];
                    // Abyss: the banner keeps showing - vsel writes "ABYSS n" into its name strip (artrep::BossName).
                    // The projected centre is still kept (unused unless the staging write fails).
                    if (!hide && vsel::BannerBoss(bs) >= 0 && proj) {
                        const float* view = proj + 16;
                        float a[4] = {d[12], d[13], d[14], 1.f}, b[4], c[4];
                        for (int j = 0; j < 4; j++) b[j] = a[0] * view[j] + a[1] * view[4 + j] + a[2] * view[8 + j] + a[3] * view[12 + j];
                        for (int j = 0; j < 4; j++) c[j] = b[0] * proj[j] + b[1] * proj[4 + j] + b[2] * proj[8 + j] + b[3] * proj[12 + j];
                        if (std::fabs(c[3]) > 1e-5f) {
                            g_bossBannerNdc[bs][0] = c[0] / c[3];
                            g_bossBannerNdc[bs][1] = c[1] / c[3];
                            g_bossBannerOk[bs] = true;
                        }
                    }
                } else if (CardMatrix(d)) {
                    int side = d[12] < 0 ? 0 : 1, pick = -1;
                    for (int k = 0; k < 3; k++)
                        if (have[side][k] && std::fabs(d[14] - cardZ[side][k]) < 3.f) pick = k;
                    if (pick >= size[side]) hide = true;
                    else if (size[side] == 2 && have[side][0] && have[side][1]) {
                        // Two cards: the nearer one takes the front slot, the other the middle one.
                        bool nearer = cardZ[side][pick] >= cardZ[side][pick ^ 1];
                        d[14] = (nearer ? kCardFrontZ : kCardMidZ) + (d[14] - cardZ[side][pick]);
                    } else if (pick == 0 && size[side] == 1) {
                        for (int k = 0; k < 12; k++) if (k % 4 != 3) d[k] *= kCardSoloScale;
                        d[13] = kCardSoloY + (d[13] - kCardY);              // keeps small offsets (labels)
                        d[14] = kCardSoloZ + (d[14] - cardZ[side][0]);
                        // the art's own matrix (its slice sits exactly at the card's z) = the resting pose
                        if (std::fabs(d[14] - kCardSoloZ) < 0.5f) { memcpy(g_soloRest[side], d, 16 * sizeof(float)); g_soloRestOk[side] = true; }
                    }
                }
            } else if (hide && (h[0] == 0x2000 || h[0] == 0x2001) && h[2] > 0 && h[1] % h[2] == 0) {
                Collapse(d, h[2], h[1] / h[2] / 4);
            }
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void DrawBossBanners() {
    for (int s = 0; s < 2; s++) {
        const int ch = vsel::BannerBoss(s);
        if (ch < 0 || !g_bossBannerOk[s]) continue;
        char name[16];
        snprintf(name, sizeof(name), "ABYSS %d", ch - 0x18 + 1);
        const float px = 5.f, w = (6.f * 7 - 1.f) * px;
        Text(g_bossBannerNdc[s][0], g_bossBannerNdc[s][1], -w / 2.f + 2.f, -3.5f * px + 2.f, name, px, 0xFF000000u);
        Text(g_bossBannerNdc[s][0], g_bossBannerNdc[s][1], -w / 2.f, -3.5f * px, name, px, 0xFFFFFFFFu);
    }
}

// ---- Hovered portraits on the sphere ------------------------------------------------------------------
// Each sphere portrait is one draw (0x2001, 6 vertices, tex 0x81B) plus its yellow frame (0x2000, 10
// vertices, tex 0x819), each under its own cmd-7 matrix (yaw only, translation (x, row y, z); the frame
// 0.5 in front). Unhovered: vertex colour FFB2B2B2, unit scale. The game's hovered tile (its real cursor):
// FFFFFFFF, scale ~1.15 (popping to ~1.2), yaw kept, pushed out ~6 in z and ~2 in x (away from the middle)
// - measured 2026-11-20 at (4,3), (3,3), (5,4). The party select hides the real cursors, so the mod does
// the hover itself: every visible cursor (virtual ones, and a real cursor still shown) lights its cell with
// an eased pop; every other tile - incl. the hidden real cursor's and the fillers' - is drawn unhovered.
constexpr float kTileRowY[8] = {304.f, 274.f, 242.f, 207.f, 173.f, 138.f, 106.f, 76.f};
constexpr uint32_t kTileDim = 0xFFB2B2B2u;
constexpr float kHoverScale = 0.15f, kHoverPop = 0.06f, kHoverPushZ = 6.3f, kHoverPushX = 2.f;

// Where the sphere's middle stands sideways this frame (world units; FindSphereShift). Versus: 0. Arcade: about 72 = two
// columns to the right, which made TileCell read every tile two columns too far right, so the lit tile was two columns
// left of the real cursor (TheSplitScreenGuy 2026-12-26: Captain Commando lit, Hulk picked).
float g_sphereX = 0.f;

bool TileCell(const float* m, int* cx, int* cy) {
    int row = -1;
    for (int r = 0; r < 8; r++) if (std::fabs(m[13] - kTileRowY[r]) < 6.f) row = r;
    if (row < 0) return false;
    float col = (m[12] - g_sphereX) / (36.f * kRowSqueeze[row]) + 3.5f;
    *cx = static_cast<int>(std::floor(col + 0.5f));
    *cy = row;
    return *cx >= 0 && *cx < 8;
}

// The game's hidden cursor of a smaller team is on (or just left) a filler: while it enters one, in the
// colour step (its last, filler, menu is held open there) and once the team is done (VERSUS only starts
// after every phase is None).
bool CursorOnFiller(int s) {
    if (vsel::TeamSize(s) >= 3) return false;
    vsel::Phase ph = vsel::TeamPhase(s);
    return vsel::FillerTurn(s) || ph == vsel::Phase::Colors || ph == vsel::Phase::Done;
}

// Moves a tile matrix (unhovered) to hover scale `scale` (1 = none): rows scaled, pushed out.
void HoverPose(float* m, float scale) {
    float a = (scale - 1.f) / kHoverScale;   // 1 at the resting hover scale
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) m[r * 4 + c] *= scale;
    const float mx = m[12] - g_sphereX;
    float sx = mx > 1.f ? 1.f : mx < -1.f ? -1.f : 0.f;
    m[12] += sx * kHoverPushX * a;
    m[14] += kHoverPushZ * a;
}

void FixHover(const vsel::View* views) {
    // VERSUS / fights untouched (every team phase is None there); the fly-in is the game's.
    if (!vsel::InSelect() || !g_settle.settled ||
        (vsel::TeamPhase(0) == vsel::Phase::None && vsel::TeamPhase(1) == vsel::Phase::None)) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
    if (!app || !st) return;
    __try {
        // Cells lit this frame: every cursor drawn on the sphere (the mod's), plus a real cursor the game
        // still shows (a side not under the party select, not parked on a filler).
        bool tgt[8][8] = {};
        for (int s = 0; s < 2; s++) {
            if (vsel::Managed(s) || CursorOnFiller(s)) continue;
            int x = *reinterpret_cast<uint8_t*>(st + game::kCursorX + s), y = *reinterpret_cast<uint8_t*>(st + game::kCursorY + s);
            if (x < 8 && y < 8) tgt[y][x] = true;
        }
        for (int p = 0; p < 6; p++)
            if (views[p].active && !views[p].fed && views[p].x >= 0 && views[p].x < 8 && views[p].y >= 0 && views[p].y < 8)
                tgt[views[p].y][views[p].x] = true;
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                float& h = g_hov[y][x];
                h = tgt[y][x] ? (std::min)(1.f, h + 0.2f) : (std::max)(0.f, h - 0.15f);
            }

        auto* p0 = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        float* model = nullptr;
        float* done = nullptr;   // matrix already posed (one per piece)
        uint8_t* p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            uint32_t tex = h[3] & 0xFFFF;
            // Piece: 0 = portrait, 1 = frame, -1 = anything else.
            int k = (h[0] == 0x2001 && h[1] == 0xF0 && h[2] == 6 && tex == 0x81B) ? 0 :
                    (h[0] == 0x2000 && h[1] == 0x190 && h[2] == 10 && tex == 0x819) ? 1 : -1;
            int x, y;
            if (h[0] == 7 && h[1] == 0x40) model = d;
            else if (k >= 0 && model && TileCell(model, &x, &y)) {
                float hv = g_hov[y][x];
                if (model != done) {
                    // Back to the unhovered pose (undo the game's own hover, if any), then ours.
                    float len = std::sqrt(model[0] * model[0] + model[1] * model[1] + model[2] * model[2]);
                    if (len > 1.01f) {
                        float a = (len - 1.f) / kHoverScale;
                        for (int r = 0; r < 3; r++)
                            for (int c = 0; c < 3; c++) model[r * 4 + c] /= len;
                        const float mx = model[12] - g_sphereX;
                        float sx = mx > 1.f ? 1.f : mx < -1.f ? -1.f : 0.f;
                        model[12] -= sx * kHoverPushX * a;
                        model[14] -= kHoverPushZ * a;
                    }
                    if (hv > 0.f) HoverPose(model, 1.f + kHoverScale * hv + kHoverPop * std::sin(3.14159265f * hv));
                    done = model;
                }
                if (k == 0) {
                    // Colour: dim 0xB2 -> full white with the hover.
                    uint32_t g = static_cast<uint32_t>(0xB2 + (0xFF - 0xB2) * hv + 0.5f);
                    uint32_t c = 0xFF000000u | (g << 16) | (g << 8) | g;
                    auto* du = reinterpret_cast<uint32_t*>(d);
                    for (int v = 0; v < 6; v++) du[v * 10 + 8] = c;
                }
            }
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ---- Pre-match VERSUS screen: one hexagon per fighter ------------------------------------------------
// Each hexagon = frame (0x2000 tex 0x811, 6 pieces) + art (0x2000, 5 vertices, tex 0x812 + side*3 + pick)
// under their own cmd-7 matrices with the same translation. Resting spots: P1 (-130,243) (-130,140)
// (-40.5,90), P2 (40.5,250) (130,200) (130,97), z 400; they fly in from elsewhere. Filler picks' hexagons
// are collapsed; a one-fighter team's hexagon is moved (offset, so the fly-in stays) and enlarged.
constexpr float kHexHome[2][3][2] = {{{-130.f, 243.f}, {-130.f, 140.f}, {-40.5f, 90.f}},
                                      {{40.5f, 250.f}, {130.f, 200.f}, {130.f, 97.f}}};
constexpr float kHexSolo[2][2] = {{-100.f, 205.f}, {105.f, 100.f}};       // one fighter: face-off spot
constexpr float kHexSoloScale = 1.4f;
constexpr float kHexSoloVs3[2][2] = {{-110.f, 160.f}, {110.f, 180.f}};   // one fighter vs three
constexpr float kHexDuo[2][2][2] = {{{-130.f, 230.f}, {-95.f, 118.f}},    // two fighters: a diagonal pair
                                    {{95.f, 222.f}, {130.f, 110.f}}};      // centred on the VERSUS letters

// Boss Clash (TheSplitScreenGuy 2026-12-30: "one big hexagon on the right for the boss, and then the other up to 5 ... interlock the
// hexagons to make them more bunched up"): the challengers in a honeycomb, by count, 1P first. The game's own hexagons touch at 89.5
// across / 51.5 up, times the scale.
constexpr float kHexBoss[3] = {103.f, 165.f, 1.72f};
constexpr float kCombScale[5] = {1.4f, 1.15f, 1.f, 0.95f, 0.95f}, kCombMid[2] = {-108.f, 165.f};
constexpr float kComb[5][5][2] = {   // columns, half rows from the middle
    {{0, 0}},
    {{-0.3f, 1}, {-0.3f, -1}},   // (above and below the word VERSUS, as the inner column of the bigger ones)
    {{-0.5f, 0}, {0.5f, 1}, {0.5f, -1}},
    {{-0.5f, 2}, {0.5f, 1}, {-0.5f, 0}, {0.5f, -1}},
    {{-0.5f, 2}, {0.5f, 1}, {-0.5f, 0}, {0.5f, -1}, {-0.5f, -2}},   // (nobody in the middle of the screen: the word VERSUS lands there)
};
bool BossHexSpot(int side, int pick, float* x, float* y, float* scale) {   // false = no fighter there
    const int rec = side + pick * 2, n = selgame::BossChallengers();
    if (!selgame::ClashSeat(rec)) return false;
    if (rec == selgame::kBossRec) { *x = kHexBoss[0]; *y = kHexBoss[1]; *scale = kHexBoss[2]; return true; }
    const int k = rec ? rec - 1 : 0;
    *scale = kCombScale[n - 1];
    *x = kCombMid[0] + kComb[n - 1][k][0] * 89.5f * *scale;
    *y = kCombMid[1] + kComb[n - 1][k][1] * 51.5f * *scale;
    return true;
}

void FixVersusHexes() {
    int size[2] = {vsel::TeamSize(0), vsel::TeamSize(1)};
    const bool boss = selgame::BossClash();
    if (size[0] >= 3 && size[1] >= 3 && !boss) return;
    if (vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p0 = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        float hexT[6][3];
        bool have[6] = {};
        int found = 0;
        const float* model = nullptr;
        uint8_t* p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            uint32_t tex = h[3] & 0xFFFF;
            if (h[0] == 7 && h[1] == 0x40) model = reinterpret_cast<float*>(p + 0x18);
            else if (h[0] == 0x2000 && h[2] == 5 && h[1] == 5 * 40 && tex >= 0x812 && tex <= 0x817 && model &&
                     !have[tex - 0x812]) {
                int k = tex - 0x812;
                for (int c = 0; c < 3; c++) hexT[k][c] = model[12 + c];
                have[k] = true;
                found++;
            }
            p += h[1] + 0x18;
        }
        if (found < 4) return;   // not the VERSUS screen
        bool hide = false;
        p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 7 && h[1] == 0x40) {
                hide = false;
                int slot = -1;
                for (int k = 0; k < 6; k++)
                    if (have[k] && std::fabs(d[12] - hexT[k][0]) < 0.5f && std::fabs(d[13] - hexT[k][1]) < 0.5f &&
                        std::fabs(d[14] - hexT[k][2]) < 0.5f) slot = k;
                if (slot >= 0) {
                    int side = slot / 3, pick = slot % 3;
                    float bx, by, bs;
                    if (boss) {
                        if (BossHexSpot(side, pick, &bx, &by, &bs)) {
                            for (int k = 0; k < 12; k++) if (k % 4 != 3) d[k] *= bs;
                            d[12] += bx - kHexHome[side][pick][0];
                            d[13] += by - kHexHome[side][pick][1];
                        } else hide = true;
                    } else if (pick >= size[side]) hide = true;
                    else if (size[side] == 1) {
                        // Facing three: lower on its own side, clear of the other team's top hexagon.
                        const float* to = size[side ^ 1] == 3 ? kHexSoloVs3[side] : kHexSolo[side];
                        for (int k = 0; k < 12; k++) if (k % 4 != 3) d[k] *= kHexSoloScale;
                        d[12] += to[0] - kHexHome[side][0][0];
                        d[13] += to[1] - kHexHome[side][0][1];
                    } else if (size[side] == 2) {
                        d[12] += kHexDuo[side][pick][0] - kHexHome[side][pick][0];
                        d[13] += kHexDuo[side][pick][1] - kHexHome[side][pick][1];
                    }
                }
            } else if (hide && (h[0] == 0x2000 || h[0] == 0x2001) && h[2] > 0 && h[1] % h[2] == 0) {
                Collapse(d, h[2], h[1] / h[2] / 4);
            }
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ---- Winner screen ("2P WIN" with the winning team's art) ------------------------------------------
// The winners' portraits are 9.75x9.75 quads (0x2001, 6 vertices, tex 0x81D + pick), each under its own
// matrix, drawn back to front (pick 2, 1, 0). Filler picks of the winning team are collapsed. The winner
// is the side with a real fighter still above 0 health (fillers are held at 0); if that can't be told,
// the smaller team size is used.
int WinnerSize() {
    int size[2] = {vsel::TeamSize(0), vsel::TeamSize(1)};
    __try {
        uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (st) {
            bool alive[2] = {false, false};
            for (int s = 0; s < 2; s++)
                for (int k = 0; k < size[s]; k++)
                    alive[s] |= *reinterpret_cast<uint16_t*>(st + game::kCharRecBase + (s + k * 2) * game::kSideBlockStride +
                                                             game::kCharHealth) != 0;
            if (alive[0] != alive[1]) return size[alive[0] ? 0 : 1];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return (std::min)(size[0], size[1]);
}

// Simultaneous game end (party sets it): the "1P WIN" / "2P WIN" logo (3D letters, tex 0x811 strips, only
// on this screen with the three portraits) is folded away and "TEAM n / WINS" drawn in its place.
bool g_teamWin = false;
int g_champ = -1, g_champSide = 0;   // knockout tournament: the winner is this player
int WinningSide() {
    __try {
        uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return -1;
        bool alive[2] = {false, false};
        for (int r = 0; r < 6; r++)
            alive[r % 2] |= *reinterpret_cast<uint16_t*>(st + game::kCharRecBase + r * game::kSideBlockStride + game::kCharHealth) != 0;
        return alive[0] == alive[1] ? -1 : alive[0] ? 0 : 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
void DrawTeamWin(int side) {
    RestoreEndState();
    overlay::SetZ(0.0f);
    char l1[16];
    _snprintf_s(l1, _TRUNCATE, "TEAM %d", side + 1);
    const float px = 22.f;
    const char* lines[2] = {l1, "WINS"};
    for (int i = 0; i < 2; i++) {
        float w = float(strlen(lines[i])) * 6.f * px / 772.f;
        float x = 0.42f - w / 2.f, y = 0.86f - i * 0.36f;
        Text(x + 4.f / 772.f, y - 4.f / 540.f, 0.f, 0.f, lines[i], px, 0xFF1A0A40);   // shadow
        Text(x, y, 0.f, 0.f, lines[i], px, side == 0 ? 0xFF40E0FF : 0xFFFFD040);
    }
}

// Hero Clash (free-for-all): the winner is one player - the record left standing (at time-over the one with
// the most health). Its pick slot is the portrait to keep; "nP / WINS" in the player's colour.
bool g_playerWin = false;
bool g_vanillaWin = false;   // test (clash_cmd "vanillawin 1"): the game's own win logo left on, nothing of ours drawn
int WinningRecord() {
    __try {
        uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
        if (!st) return -1;
        int best = -1, bestHp = 0;
        for (int r = 0; r < 6; r++) {
            int hp = *reinterpret_cast<uint16_t*>(st + game::kCharRecBase + r * game::kSideBlockStride + game::kCharHealth);
            hp += selgame::ClashLivesLeft(r) * 144;   // Hero Clash lives (item 21): a time over goes to the most lives + health
            if (hp > bestHp) { bestHp = hp; best = r; }
        }
        return best;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
void DrawPlayerWin(int player) {
    RestoreEndState();
    overlay::SetZ(0.0f);
    char l1[16];
    _snprintf_s(l1, _TRUNCATE, "%dP", player + 1);
    const float px = 22.f;
    const char* lines[2] = {l1, "WINS"};
    uint32_t col = cursor::ColorArgbReal(player) | 0xFF000000;
    for (int i = 0; i < 2; i++) {
        float w = float(strlen(lines[i])) * 6.f * px / 772.f;
        float x = 0.42f - w / 2.f, y = 0.86f - i * 0.36f;
        Text(x + 4.f / 772.f, y - 4.f / 540.f, 0.f, 0.f, lines[i], px, 0xFF1A0A40);   // shadow
        Text(x, y, 0.f, 0.f, lines[i], px, i == 0 ? col : 0xFFFFFFFF);
    }
}

// MvC2-style win text (TheSplitScreenGuy 2026-12-20: "should look more like Marvel vs. Capcom's own"; test "winstyle 1" until
// approved 2026-12-21, on by default; "winstyle 0" = the old pixel text): the game's "1P WIN" is slanted chunky 3D lettering, a light gradient face over a dark blue extrusion. Ours: the
// pixel font slanted, a face from white to the player's colour, a dark outline and an extrusion down-right. keepWin: the
// game's own "WIN" letters are still drawn (FixWinnerScreen folds only its "1P" / "2P"), so only the left word is ours.
bool g_winStyle = true;
void StyledText(float cx, float cy, float ox, float oy, const char* s, float px, uint32_t top, uint32_t bot, uint32_t edge, uint32_t depth) {
    const float slant = 0.32f;   // x per row up (italic)
    auto pass = [&](float dx, float dy, int mode, uint32_t flat) {   // mode 0 extrusion / outline (flat colour), 1 face (gradient)
        float x = ox;
        for (int i = 0; s[i]; i++) {
            if (const GlyphDef* g = Glyph(s[i]))
                for (int r = 0; r < 7; r++) {
                    const float sh = (6 - r) * px * slant;
                    auto lerp = [&](float t) {
                        uint32_t o = 0xFF000000;
                        for (int c = 0; c < 24; c += 8) {
                            const float a = float((top >> c) & 255), b = float((bot >> c) & 255);
                            o |= uint32_t(a + (b - a) * t + 0.5f) << c;
                        }
                        return o;
                    };
                    for (int c = 0; c < 5;) {
                        if (g->r[r][c] != 'X') { c++; continue; }
                        int e = c;
                        while (e < 5 && g->r[r][e] == 'X') e++;
                        const float x0 = x + sh + c * px + dx, x1 = x + sh + e * px + dx, y0 = oy + r * px + dy, y1 = oy + (r + 1) * px + dy;
                        if (mode == 0) Rect(cx, cy, x0, y0, x1, y1, flat);
                        else overlay::QuadV(cx + NdcW(x0), cy - NdcH(y0), cx + NdcW(x1), cy - NdcH(y1), lerp(r / 7.f), lerp((r + 1) / 7.f));
                        c = e;
                    }
                }
            x += 6 * px;
        }
    };
    const float e = px * 0.45f;
    for (int k = 6; k >= 1; k--) pass(k * px * 0.18f + e, k * px * 0.18f + e, 0, depth);      // extrusion, down-right
    for (int a = 0; a < 9; a++) if (a != 4) pass(e * float(a % 3 - 1), e * float(a / 3 - 1), 0, edge);   // dark outline, 8 ways
    pass(0.f, 0.f, 1, 0);                                                                     // the face
}
void DrawStyledWin(const char* left, uint32_t col, bool keepWin, const char* right = "WINS") {
    RestoreEndState();
    overlay::SetZ(0.0f);
    const uint32_t top = 0xFFFFFFFF, edge = 0xFF06102E, depth = 0xFF14306A;
    if (keepWin) {   // beside the game's own "WIN": where its "1P" sat (NDC -0.32 .. 0.04, top 0.80; vanilla screen 2026-12-21)
        const float px = 23.f, w = NdcW(float(strlen(left)) * 6.f * px);
        StyledText(0.04f - w, 0.80f, 0.f, 0.f, left, px, top, col, edge, depth);
        return;
    }
    // both words ours, on one line where the game's logo was (NDC -0.32 .. 0.92, top 0.80), "nP" in the player's colour, "WINS"
    // in the game's light blue; smaller when long ("TEAM 2 WINS")
    const float chars = float(strlen(left) + strlen(right)) + 1.f;
    const float px = (std::min)(23.f, 1.24f * 772.f / (chars * 6.f));
    const float top0 = 0.80f - NdcH((23.f - px) * 3.5f);   // (centred on the big size's middle)
    // (TheSplitScreenGuy 2026-12-29: "that win screen as well" - the family of the tournament's graphics: the words stand on a
    // dark slanted banner with a gold line and a "WINNER" label (cardart.h); a black edge, the extrusion in the player's own
    // colour darkened, "WINS" in gold. Before: no banner, a dark blue edge and extrusion, "WINS" in the game's light blue.)
    cardart::WinBanner(-0.38f, 1.08f, 0.87f, 0.43f, "WINNER");
    StyledText(-0.32f, top0, 0.f, 0.f, left, px, top, col, 0xFF000000, cardart::Dark(col, 0.35f));
    StyledText(-0.32f, top0, (float(strlen(left)) + 1.f) * 6.f * px, 0.f, right, px, top, cardart::kGold, 0xFF000000, 0xFF6A3C00);
}

// Hero Clash results table (TheSplitScreenGuy 2026-12-20: "placings + stats") under "nP WINS": every fighter's place, life left
// and damage taken (party.cpp clash::Stats / ClashResult; % of one life bar, 144 = 100%), lives left with lives on.
DWORD g_clashTableAt = 0;   // GetTickCount of the table's last frame
// The life bars' pictures are gone from memory on the winner screen: copied early in the fight (KeepFace, 2026-12-27).
gfx::Image g_face[6]; bool g_faceNew[6];
constexpr uint32_t kFaceTex = 0xFFF0;   // six of the mod's own ids, at the far end of the custom stages' range
bool FaceReady(int r) {
    if (g_face[r].px.empty() || !gfx::InstallExt()) return false;
    void* o = gfx::ExtTexture(kFaceTex + r);
    static uint32_t fw[6], fh[6];
    if (!o || fw[r] != g_face[r].width || fh[r] != g_face[r].height) {
        o = gfx::CreateLoose(g_face[r].width, g_face[r].height, 0xFDD);   // (0xFDD: customstage's kScratchId)
        if (!o) return false;
        fw[r] = g_face[r].width; fh[r] = g_face[r].height; g_faceNew[r] = true;
        gfx::SetExt(kFaceTex + r, o);
    }
    if (g_faceNew[r]) { if (!gfx::Write(o, g_face[r])) return false; g_faceNew[r] = false; }
    return true;
}
void DrawClashResults() {
    struct Row { int rec, place, dmg, hp, lives; };
    Row rows[6];
    int n = 0;
    for (int r = 0; r < 6; r++) {
        Row w{r, 0, 0, 0, 0};
        if (ClashResult(r, &w.place, &w.dmg, &w.hp, &w.lives)) rows[n++] = w;
    }
    if (n < 2) return;
    g_clashTableAt = GetTickCount();
    std::sort(rows, rows + n, [](const Row& a, const Row& b) { return a.place != b.place ? a.place < b.place : a.rec < b.rec; });
    const bool lives = selgame::ClashLives() > 1, boss = selgame::BossClash();
    const float px = 4.5f, rowH = 7.f * px + 12.f;   // (pixel units of the 772 x 540 frame)
    // (2026-12-26, user: the small character picture of regular matches' life bars next to the player number, and a K.O. count)
    const float x0 = lives ? -0.055f : 0.02f, y0 = 0.20f;            // top-left, NDC
    const float cx[6] = {0.f, 106.f, 226.f, 334.f, 512.f, 692.f};   // PLACE, picture + PLAYER, K.O.S, LIFE LEFT, DMG TAKEN, LIVES
    const float wPx = lives ? 782.f : 674.f, icon = rowH - 5.f;
    Rect(x0, y0, -10.f, -10.f, wPx + 10.f, rowH * float(n + 1) + 2.f, 0xB0100828);
    static const char* kHead[6] = {"PLACE", "PLAYER", "K.O.S", "LIFE LEFT", "DMG TAKEN", "LIVES"};
    for (int c = 0; c < (lives ? 6 : 5); c++) Text(x0, y0, cx[c], 0.f, boss && !c ? "SIDE" : kHead[c], 3.f, 0xFFB0A8D0);
    for (int i = 0; i < n; i++) {
        const Row& w = rows[i];
        const float oy = rowH * float(i + 1);
        static const char* kSuf[7] = {"", "ST", "ND", "RD", "TH", "TH", "TH"};
        char b[64];
        if (boss) strcpy_s(b, w.rec == selgame::kBossRec ? "BOSS" : "HERO");
        else _snprintf_s(b, _TRUNCATE, "%d%s", w.place, kSuf[w.place < 7 ? w.place : 6]);
        const uint32_t pc = w.place == 1 ? 0xFFFFD040 : 0xFFFFFFFF;
        Text(x0, y0, 0.f, boss ? oy + 2.f : oy, b, boss ? 3.8f : px, pc);
        _snprintf_s(b, _TRUNCATE, "%dP", w.rec + 1);
        const uint32_t own = cursor::ColorArgbReal(w.rec) | 0xFF000000;
        Text(x0, y0, cx[1] + icon + 8.f, oy, b, px, own);
        // the life bar's picture (texture 0xC9A + side * 3 + pick, the skin's own where it has one), framed in the player's colour
        if (const uint32_t tex = kFaceTex + w.rec; FaceReady(w.rec)) {
            const float iy = oy + 3.5f * px - icon * 0.5f, l = x0 + NdcW(cx[1]), t = y0 - NdcH(iy);
            Rect(x0, y0, cx[1] - 2.f, iy - 2.f, cx[1] + icon + 2.f, iy + icon + 2.f, own);
            overlay::TexQuad(l, t, l + NdcW(icon), t - NdcH(icon), tex, 0xFFFFFFFF);
        }
        _snprintf_s(b, _TRUNCATE, "%d", ClashKos(w.rec));
        Text(x0, y0, cx[2] + 27.f, oy, b, px, 0xFFFFFFFF);
        // (TheSplitScreenGuy 2026-12-21: with lives, against the whole pool - lives x one bar; 100% left = every life full)
        const int pool = 144 * (std::max)(1, selgame::ClashLives()), left = w.lives * 144 + w.hp;
        _snprintf_s(b, _TRUNCATE, "%3d%%", left * 100 / pool);
        Text(x0, y0, cx[3], oy, b, px, left ? 0xFF80FF80 : 0xFF808080);
        // (TheSplitScreenGuy 2026-12-21: right-aligned to the end of its header)
        _snprintf_s(b, _TRUNCATE, "%d%%", (std::min)(w.dmg, pool) * 100 / pool);
        const float headEnd = cx[4] + 9.f * 6.f * 3.f - 3.f, valW = float(strlen(b)) * 6.f * px - px;
        Text(x0, y0, headEnd - valW, oy, b, px, 0xFFFF9070);
        if (lives) { _snprintf_s(b, _TRUNCATE, "%d", w.hp ? w.lives + 1 : 0); Text(x0, y0, cx[5], oy, b, px, 0xFFFFFFFF); }
    }
}

// The winner screen is on (this frame's commands have the three winner portraits). Remembered per select
// instance (Simultaneous: per cell) until the next select starts.
bool g_winSeen = false;
void DetectWinnerScreen() {
    if (vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None) { g_winSeen = false; return; }
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C), mask = 0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            uint32_t tex = h[3] & 0xFFFF;
            if (h[0] == 0x2001 && h[2] == 6 && h[1] == 0xF0 && tex >= 0x81D && tex <= 0x81F &&
                std::fabs(d[0] + 4.875f) < 0.01f && std::fabs(d[1] + 4.875f) < 0.01f)
                mask |= 1 << (tex - 0x81D);
            p += h[1] + 0x18;
        }
        if (mask == 7) g_winSeen = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Abyss point on the winner screen (2026-12-14, TheSplitScreenGuy: "only 2 abysses"): the game leaves the point portrait's
// (tex 0x81D) matrix at the origin for an Abyss form (its spot comes from per-character data the boss forms don't
// have), so it never shows. Measured: a regular point at (-37,-29,55), pick 1 (0x81E) at (-35,-29,49), both s0.47 -
// the point takes 0x81E's matrix, moved by (-2, 0, +6). Party Edition with a player-picked Abyss only.
void FixAbyssWinner() {
    if (!vsel::BossPicked(0) && !vsel::BossPicked(1)) return;
    if (vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        uint8_t* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        float *model = nullptr, *m[3] = {};
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 7 && h[1] == 0x40) model = d;
            uint32_t tex = h[3] & 0xFFFF;
            if (h[0] == 0x2001 && h[2] == 6 && h[1] == 0xF0 && tex >= 0x81D && tex <= 0x81F &&
                std::fabs(d[0] + 4.875f) < 0.01f && std::fabs(d[1] + 4.875f) < 0.01f)
                m[tex - 0x81D] = model;
            p += h[1] + 0x18;
        }
        if (!m[0] || !m[1] || m[0] == m[1]) return;
        if (std::fabs(m[0][12]) > 0.01f || std::fabs(m[0][13]) > 0.01f || std::fabs(m[0][14]) > 0.01f) return;
        memcpy(m[0], m[1], 16 * sizeof(float));
        m[0][12] -= 2.f;
        m[0][14] += 6.f;
        static int logged = 0;
        if (!logged++ && g_log) g_log("selui: Abyss point portrait put in the winner screen's point spot");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Arcade (user 2026-12-26: lost with one hero, the ranking / Continue screens showed the fillers too): those screens
// always show the players' own team, won or lost, so its size counts and not the winner's.
void FixWinnerScreen() {
    bool fullTeams = g_arcTeam ? g_arcTeam >= 3 : vsel::TeamSize(0) >= 3 && vsel::TeamSize(1) >= 3;
    if (fullTeams && !g_teamWin && !g_playerWin) return;
    if (vsel::TeamPhase(0) != vsel::Phase::None || vsel::TeamPhase(1) != vsel::Phase::None) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p0 = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        auto portrait = [](const uint32_t* h, const float* d) {
            uint32_t tex = h[3] & 0xFFFF;
            if (g_arcTeam && tex >= 0x819 && tex <= 0x81B) tex += 4;   // (Arcade's ranking / Continue / win screens: the same quads on 0x819 + pick)
            return h[0] == 0x2001 && h[2] == 6 && h[1] == 0xF0 && tex >= 0x81D && tex <= 0x81F &&
                   std::fabs(d[0] + 4.875f) < 0.01f && std::fabs(d[1] + 4.875f) < 0.01f ? int(tex - 0x81D) : -1;
        };
        int mask = 0;
        float* modelOf[3] = {};   // each portrait's own matrix (cmd 7 right before it)
        float* model = nullptr;
        uint8_t* p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            if (h[0] == 7 && h[1] == 0x40) model = reinterpret_cast<float*>(p + 0x18);
            int k = portrait(h, reinterpret_cast<float*>(p + 0x18));
            if (k >= 0) { mask |= 1 << k; modelOf[k] = model; }
            p += h[1] + 0x18;
        }
        if (mask != 7) return;   // not the winner screen
        int keep = fullTeams ? 3 : g_arcTeam ? g_arcTeam : WinnerSize();
        // Boss Clash: the boss alone ("BOSS WINS"), or the three heroes the game shows for the five ("HEROES WIN").
        const bool boss = g_playerWin && selgame::BossClash();
        bool bossWon = false;
        if (boss) { int pl = 0, a, b, c; bossWon = ClashResult(selgame::kBossRec, &pl, &a, &b, &c) && pl == 1; }
        int teamSide = boss ? (bossWon ? -1 : 0) : !g_teamWin ? -1 : g_champ >= 0 ? g_champSide : WinningSide();
        int winRec = boss ? (bossWon ? selgame::kBossRec : -1) : g_playerWin ? WinningRecord() : -1;   // Hero Clash: only the winner's portrait
        // Hero Clash (TheSplitScreenGuy 2026-11-25): the winner always stands in the first fighter's spot, whatever their
        // place in the team - its portrait takes pick 0's matrix (live, so the slide-in follows that spot).
        if (winRec >= 0 && winRec / 2 != 0 && modelOf[0] && modelOf[winRec / 2] && modelOf[0] != modelOf[winRec / 2])
            memcpy(modelOf[winRec / 2], modelOf[0], 16 * sizeof(float));
        bool logo = false;
        struct LogoCmd { float* d; uint32_t n; int st; float x0, x1; };
        LogoCmd logoCmd[64];
        int nLogo = 0;
        p = p0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            int k = portrait(h, d);
            if (winRec >= 0 ? (k >= 0 && k != winRec / 2) : k >= keep) Collapse(d, 6, 10);
            // The "nP WIN" logo: extruded 3D letters in small units (|x|, |y| < ~3). Its texture id is 0x811 in a team
            // game but 0x812 in Hero Clash (seen 2026-11-25: "logo NOT found", the game's "2P WIN" stayed), so
            // it is matched by shape on 0x810..0x813 (the background swirls 0x814 / 0x815 are in the thousands).
            const uint32_t lt = h[3] & 0xFFFF;
            if ((teamSide >= 0 || winRec >= 0) && !g_vanillaWin && lt >= 0x810 && lt <= 0x813 && h[0] >= 0x2000 && h[0] <= 0x2003 && h[2] > 0 &&
                std::fabs(d[0]) < 10.f && std::fabs(d[1]) < 10.f) {
                // (MvC2-style text, test "winstyle 1": the game's own "WIN" letters stay - only its "1P" / "2P" part is folded,
                // below; each piece's x span is noted to tell the two words apart)
                if (g_winStyle && nLogo < 64) {
                    const int st = int(h[1] / h[2] / 4);
                    float x0 = 1e9f, x1 = -1e9f;
                    for (uint32_t v = 0; v < h[2]; v++) { x0 = (std::min)(x0, d[v * st]); x1 = (std::max)(x1, d[v * st]); }
                    logoCmd[nLogo] = {d, h[2], st, x0, x1};
                    nLogo++;
                } else Collapse(d, h[2], h[1] / h[2] / 4);
                logo = true;
            }
            p += h[1] + 0x18;
        }
        // MvC2-style: the logo's pieces sorted by x; the widest gap between them splits "1P" (left, folded) from "WIN" (kept).
        bool styled = false;
        if (g_winStyle && nLogo > 0) {
            // (by each piece's centre: one piece spans both words - x -1.34..2.32 in the 2026-12-21 log - and goes with "WIN")
            auto mid = [](const LogoCmd& a) { return (a.x0 + a.x1) * 0.5f; };
            std::sort(logoCmd, logoCmd + nLogo, [&](const LogoCmd& a, const LogoCmd& b) { return mid(a) < mid(b); });
            int split = -1;
            float best = 0.f;
            for (int q = 1; q < nLogo; q++) {
                const float gap = mid(logoCmd[q]) - mid(logoCmd[q - 1]);
                if (gap > best) { best = gap; split = q; }
            }
            static int dl = 0;
            if (dl++ < 3 && g_log) {
                char b[512]; int m = _snprintf_s(b, _TRUNCATE, "selui: win logo %d pieces, split at %d (gap %.2f):", nLogo, split, best);
                for (int q = 0; q < nLogo && m > 0 && m < 480; q++) m += _snprintf_s(b + m, sizeof(b) - size_t(m), _TRUNCATE, " %.2f..%.2f/%u", logoCmd[q].x0, logoCmd[q].x1, logoCmd[q].n);
                g_log(b);
            }
            // (TheSplitScreenGuy 2026-12-21: "hide the original win text and make your own" - kWinKeepGame false: the whole logo is
            // folded and both words are ours; true: the game's "WIN" kept beside our "nP", the first preview)
            constexpr bool kWinKeepGame = false;
            if (kWinKeepGame && split > 0 && best > 0.05f) {
                for (int q = 0; q < split; q++) Collapse(logoCmd[q].d, logoCmd[q].n, logoCmd[q].st);
                styled = true;
            } else for (int q = 0; q < nLogo; q++) Collapse(logoCmd[q].d, logoCmd[q].n, logoCmd[q].st);   // (one piece: all ours)
        }
        {
            static int logged = 0;   // diagnostics: once per winner screen (first frame it's seen)
            static bool was = false;
            if (!was && g_log && logged < 10) {
                logged++;
                char b[256];
                auto t = [&](int k, int c) { return modelOf[k] ? modelOf[k][12 + c] : 0.f; };
                _snprintf_s(b, _TRUNCATE, "selui: winner screen: record %d (pick %d), logo %s, picks at (%.0f %.0f %.0f) (%.0f %.0f %.0f) (%.0f %.0f %.0f)",
                            winRec, winRec >= 0 ? winRec / 2 : -1, logo ? "found" : "NOT found", t(0, 0), t(0, 1), t(0, 2),
                            t(1, 0), t(1, 1), t(1, 2), t(2, 0), t(2, 1), t(2, 2));
                g_log(b);
            }
            was = true;
        }
        if (logo && g_winStyle && (winRec >= 0 || teamSide >= 0)) {
            char l[16];
            if (boss) strcpy_s(l, bossWon ? "BOSS" : "HEROES");
            else if (winRec >= 0) _snprintf_s(l, _TRUNCATE, "%dP", winRec + 1);
            else if (g_champ >= 0) _snprintf_s(l, _TRUNCATE, "%dP", g_champ + 1);
            else _snprintf_s(l, _TRUNCATE, "TEAM %d", teamSide + 1);
            const uint32_t col = boss ? (bossWon ? 0xFFFF4048 : 0xFF58C8FF) : winRec >= 0 ? (cursor::ColorArgbReal(winRec) | 0xFF000000) : g_champ >= 0 ? (cursor::ColorArgbReal(g_champ) | 0xFF000000) : teamSide == 0 ? 0xFF40E0FF : 0xFFFFD040;
            DrawStyledWin(l, col, styled, boss && !bossWon ? "WIN" : "WINS");
            if (winRec >= 0 || boss) DrawClashResults();
        }
        else if (logo && winRec >= 0) { DrawPlayerWin(winRec); DrawClashResults(); }
        else if (logo && g_champ >= 0) DrawPlayerWin(g_champ);
        else if (logo) DrawTeamWin(teamSide);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ---- Assist arrow ("1P" / "2P" over an incoming assist) per calling player --------------------------
// Drawn by the match HUD as one 0x2002 pentagon (5 vertices, first = tip (0, -4.707)) with texture
// 0xC67, a 256x256 atlas stored upside down: the "1P" arrow is the 64x64 cell x 0..63, y 64..127, the
// "2P" arrow the cell x 64..127 (u0 at the tip 0.127 / 0.377). Red frame, yellow box, white "1P" with a
// red outline; the "1" sits at x 18..27, y 95..112 (stored rows, glyph upside down).
// For players 3..6 a copy of the atlas gets both arrow cells recoloured (frame = player colour, box =
// light tint) with the digit redrawn; the arrow's texture id is switched to that copy.
constexpr uint32_t kArrowAtlas = 0xC67, kArrowTexBase = 0xF80;   // + player (0xF82..0xF85)
int g_assistCaller[2] = {-1, -1};
void* g_arrowSrcObj = nullptr;
gfx::Image g_arrowSrc;
void* g_arrowObj[6] = {};

// Digits 3..6, 9 wide x 17 tall (display orientation) = the size of the game's "P" stroke work (white
// rows 96..112 of the cell): 3-pixel strokes around 3-pixel counters, which get the same 1-pixel outline
// as the P's bowl.
constexpr int kDigitW = 9, kDigitH = 17;
const char* kArrowDigit[4][kDigitH] = {
    {".XXXXXXX.", "XXXXXXXXX", "XXX...XXX", "......XXX", "......XXX", "......XXX", "...XXXXX.", "...XXXXX.",
     "...XXXXXX", "......XXX", "......XXX", "......XXX", "......XXX", "XXX...XXX", "XXXXXXXXX", "XXXXXXXXX",
     ".XXXXXXX."},  // 3
    {"......XXX", ".....XXXX", "....XXXXX", "...XXXXXX", "..XXX.XXX", ".XXX..XXX", "XXX...XXX", "XXX...XXX",
     "XXXXXXXXX", "XXXXXXXXX", "XXXXXXXXX", "......XXX", "......XXX", "......XXX", "......XXX", "......XXX",
     "......XXX"},  // 4
    {"XXXXXXXXX", "XXXXXXXXX", "XXX......", "XXX......", "XXX......", "XXX......", "XXXXXXXX.", "XXXXXXXXX",
     "XXXXXXXXX", "......XXX", "......XXX", "......XXX", "......XXX", "XXX...XXX", "XXXXXXXXX", "XXXXXXXXX",
     ".XXXXXXX."},  // 5
    {".XXXXXXX.", "XXXXXXXXX", "XXX...XXX", "XXX......", "XXX......", "XXX......", "XXXXXXXX.", "XXXXXXXXX",
     "XXXXXXXXX", "XXX...XXX", "XXX...XXX", "XXX...XXX", "XXX...XXX", "XXX...XXX", "XXXXXXXXX", "XXXXXXXXX",
     ".XXXXXXX."},  // 6
};

uint32_t& Pix(gfx::Image& img, int x, int y) { return img.px[size_t(y) * img.width + x]; }

// Recolours one arrow cell (x0, y0 = top-left of the 64x64 cell) for player p and redraws the digit.
void PaintArrowCell(gfx::Image& img, int x0, int y0, int p) {
    uint32_t pc = cursor::ColorArgb(p);   // 0xAARRGGBB
    float cr = ((pc >> 16) & 0xFF) / 255.f, cg = ((pc >> 8) & 0xFF) / 255.f, cb = (pc & 0xFF) / 255.f;
    auto q = [](float v) { return static_cast<uint32_t>((std::max)(0.f, (std::min)(1.f, v)) * 255.f + 0.5f); };
    auto make = [&](float r, float g, float b, uint32_t a) { return (a << 24) | (q(b) << 16) | (q(g) << 8) | q(r); };
    // Digit area first: clear to the box colour, then white glyph with a 1-pixel outline.
    uint32_t box = Pix(img, x0 + 14, y0 + 100 - 64);   // yellow box pixel left of the digit
    uint32_t outline = Pix(img, x0 + 22, y0 + 96 - 64), white = 0xFFFFFFFFu;   // the "1"'s own outline red
    for (int y = 94; y <= 114; y++)
        for (int x = 16; x <= 29; x++) Pix(img, x0 + x, y0 + y - 64) = box;
    const char* const* g = kArrowDigit[p + 1 - 3];
    auto ink = [&](int gx, int gy) { return gx >= 0 && gx < kDigitW && gy >= 0 && gy < kDigitH && g[gy][gx] == 'X'; };
    for (int gy = -1; gy <= kDigitH; gy++)
        for (int gx = -1; gx <= kDigitW; gx++) {
            int sx = x0 + 18 + gx, sy = y0 + (112 - gy) - 64;        // x 18..26; stored upside down: rows 112..96
            if (ink(gx, gy)) { Pix(img, sx, sy) = white; continue; }
            bool edge = false;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) edge |= ink(gx + dx, gy + dy);
            if (edge) Pix(img, sx, sy) = outline;
        }
    // Recolour: reds / oranges -> player colour (same brightness), yellows -> light tint; white stays.
    for (int y = y0; y < y0 + 64; y++)
        for (int x = x0; x < x0 + 64; x++) {
            uint32_t& px = Pix(img, x, y);
            uint32_t a = px >> 24;
            if (a < 8) continue;
            float r = (px & 0xFF) / 255.f, gg = ((px >> 8) & 0xFF) / 255.f, b = ((px >> 16) & 0xFF) / 255.f;
            float mx = (std::max)(r, (std::max)(gg, b)), mn = (std::min)(r, (std::min)(gg, b));
            if (mx - mn < 0.15f) continue;                  // white / grey / black
            if (gg > 0.55f * r && r > 0.5f)                 // yellow-ish box fill -> tint
                px = make(0.45f + 0.55f * cr, 0.45f + 0.55f * cg, 0.45f + 0.55f * cb, a);
            else                                            // red frame / outline -> player colour
                px = make(cr * mx, cg * mx, cb * mx, a);
        }
}

// Texture id of player p's arrow atlas (players 2..5), building it when needed; 0 if unavailable.
uint32_t ArrowTex(int p) {
    if (p < 2 || p > 5) return 0;
    void* src = gfx::EngineTexture(kArrowAtlas);
    if (!src) return 0;
    if (src != g_arrowSrcObj) {                             // atlas (re)loaded: rebuild all copies
        gfx::Image img;
        if (!gfx::Read(src, &img) || img.width != 256 || img.height != 256) return 0;
        g_arrowSrc = std::move(img);
        g_arrowSrcObj = src;
        for (auto& o : g_arrowObj) o = nullptr;
    }
    uint32_t id = kArrowTexBase + p;
    void* obj = gfx::EngineTexture(id);
    if (!obj) obj = gfx::CreateTexture(id, 256, 256);
    if (!obj) return 0;
    if (obj != g_arrowObj[p]) {
        gfx::Image img = g_arrowSrc;
        for (int y = 64; y < 128; y++)                      // the "2P" cell becomes a copy of the "1P" one
            for (int x = 0; x < 64; x++) Pix(img, 64 + x, y) = Pix(img, x, y);
        PaintArrowCell(img, 0, 64, p);
        PaintArrowCell(img, 64, 64, p);
        if (!gfx::Write(obj, img)) return 0;
        g_arrowObj[p] = obj;
    }
    return id;
}

void FixAssistArrows() {
    if (g_assistCaller[0] < 2 && g_assistCaller[1] < 2) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 0x2002 && h[2] == 5 && h[1] == 5 * 40 && (h[3] & 0xFFFF) == kArrowAtlas &&
                d[0] == 0.f && std::fabs(d[1] + 4.707f) < 0.01f) {
                int side = d[6] < 0.25f ? 0 : 1;           // tip u: 0.127 = "1P" cell, 0.377 = "2P" cell
                if (uint32_t tex = ArrowTex(g_assistCaller[side])) h[3] = (h[3] & 0xFFFF0000u) | tex;
            }
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// Simultaneous select: one overlay state per match. The live globals belong to g_inst; the other
// instances are parked here. Switching swaps them (std::swap moves vectors / images, cheap).
struct Parked {
    decltype(g_ring) ring; decltype(g_side) side; decltype(g_prev) prev; decltype(g_endState) endState;
    decltype(g_turnTint) turnTint; decltype(g_tagTex) tagTex; decltype(g_prevChar) prevChar;
    decltype(g_prevObj) prevObj; decltype(g_anim) anim; decltype(g_idleCache) idleCache;
    decltype(g_dataTex) dataTex; decltype(g_tauntCache) tauntCache; decltype(g_doneFrame) doneFrame;
    decltype(g_headX) headX; decltype(g_headY) headY; decltype(g_headOk) headOk; decltype(g_tableAng) tableAng;
    decltype(g_skinTop) skinTop; decltype(g_assistCaller) assistCaller; decltype(g_arrowSrcObj) arrowSrcObj;
    decltype(g_arrowSrc) arrowSrc; decltype(g_arrowObj) arrowObj;
    uint32_t frame = 0;   // Draw counter: per match, else 3 cells animate previews / rings 3x as fast
    Settle settle;
    float hov[8][8] = {};
    bool winSeen = false;
    bool init = false;
};
Parked g_parked[3];
int g_inst = 0;

void SwapWith(Parked& p) {
    using std::swap;
    swap(g_ring, p.ring); swap(g_side, p.side); swap(g_prev, p.prev); swap(g_endState, p.endState);
    swap(g_turnTint, p.turnTint); swap(g_tagTex, p.tagTex); swap(g_prevChar, p.prevChar); swap(g_prevObj, p.prevObj);
    swap(g_anim, p.anim); swap(g_idleCache, p.idleCache); swap(g_dataTex, p.dataTex); swap(g_tauntCache, p.tauntCache);
    swap(g_doneFrame, p.doneFrame); swap(g_headX, p.headX); swap(g_headY, p.headY); swap(g_headOk, p.headOk);
    swap(g_tableAng, p.tableAng); swap(g_skinTop, p.skinTop); swap(g_assistCaller, p.assistCaller);
    swap(g_arrowSrcObj, p.arrowSrcObj); swap(g_arrowSrc, p.arrowSrc); swap(g_arrowObj, p.arrowObj);
    swap(g_frame, p.frame);
    swap(g_settle, p.settle);
    swap(g_hov, p.hov);
    swap(g_winSeen, p.winSeen);
}

// A fresh instance starts like the globals do at program start.
void InitParked(Parked& p) {
    p = Parked{};
    for (int& v : p.endState) v = -1;
    for (int& v : p.prevChar) v = -1;
    for (int& v : p.doneFrame) v = -1;
    for (int& v : p.assistCaller) v = -1;
    p.init = true;
}

}  // namespace

void SetInstance(int k) {
    if (k < 0 || k > 2 || k == g_inst) return;
    for (auto& p : g_parked) if (!p.init) InitParked(p);
    // Live state -> slot of the current instance; then slot k -> live.
    SwapWith(g_parked[g_inst]);   // slot g_inst = its live state; globals = that slot's unused contents
    SwapWith(g_parked[k]);        // globals = instance k; slot k gets the unused contents
    g_inst = k;
}

void Text(float ndcX, float ndcY, const char* s, float px, uint32_t argb) {
    Text(ndcX, ndcY, 0.f, 0.f, s, px, argb);   // the 7-argument helper in the anonymous namespace
}

const char* const* GlyphRows(char c) {
    const GlyphDef* g = Glyph(c);
    return g ? g->r : nullptr;
}

void BossMark(float xr, float y, float px) { BossMarkUpright(xr, y, px); }
void SetTeamWin(bool on) { g_teamWin = on; }
void SetChampion(int player, int side) { g_champ = player; g_champSide = side & 1; }
void SetPlayerWin(bool on) { g_playerWin = on; }
void SetVanillaWin(bool on) { g_vanillaWin = on; }
void SetWinStyle(bool on) { g_winStyle = on; }
void SetPanelBoost(float f) { g_panelBoost = f < 1.f ? 1.f : f; }
bool WinnerScreenSeen() { return g_winSeen; }
void KeepFace(int r) {
    if (r < 0 || r > 5) return;
    g_face[r] = gfx::Image(); g_faceNew[r] = true;
    void* o = gfx::EngineTexture(0xC9A + (r & 1) * 3 + r / 2);
    const bool ok = o && gfx::Read(o, &g_face[r]);
    if (!ok) g_face[r].px.clear();
    char b[96]; _snprintf_s(b, _TRUNCATE, "selui: results picture of rec%d: %s %ux%u", r, ok ? "kept" : "NOT found", g_face[r].width, g_face[r].height);
    if (g_log) g_log(b);
}
bool ClashTableShown() { return g_clashTableAt && GetTickCount() - g_clashTableAt < 500; }
void SetLog(void (*log)(const char*)) { g_log = log; }
void NewGame() { g_newGame++; }

void SetAssistCaller(int side, int player) {
    if (side == 0 || side == 1) g_assistCaller[side] = player;
}

void DrawTagRings(const vsel::View* views);

// Extra sphere tiles in the grid's empty corners, drawn as real sphere tiles (TheSplitScreenGuy 2026-11-25: angled like the
// others, and flying in with them): the "?" random box (vsel::kRandomX / kRandomY) and, since 2026-12-14, the three
// Abyss cells (vsel::kBossCells; Party Edition Versus / Training only). Every frame the portrait + frame draws of the
// two tiles next to each one in its row - n1 (adjacent) and n2 (one further) - are captured; the step between them,
// D = inv(M(n2)) * M(n1) (row vectors: world = p * M), is applied once more to n1: M(cell) = M(n1) * D, the same for
// the frame. That follows the sphere's fly-in and its tilt, since it is recomputed from the live matrices. The
// portrait gets the mod's texture (UVs over the copied quad), the frame stays the game's (tex 0x819). Hover pop /
// brightness as FixHover's tiles.
constexpr uint32_t kRandTex = 0xF9B;   // 64x64 "?" art
constexpr uint32_t kBossTex = 0xF9C;   // 128x128: the three Abyss faces (quadrants 0..2)
struct RandTile {
    bool have1 = false, have2 = false, haveF = false;
    float proj[32];
    int st[10];
    float m1[16], m2[16], f1[16];
    float pv[60], fv[100];
    int fst[10];
    uint32_t frameTex = 0x819;
};
struct ExtraTile {
    int x, y, n1x, n2x;   // the cell, and its row neighbours' columns
    int boss;             // Abyss quadrant 0..2, -1 = the "?" box
    int ord[2];           // portrait / frame draw numbers of the neighbours (learned once the sphere lands)
    bool known;           // false = not drawn yet (a wrong tile would fly in elsewhere)
    RandTile rt;
    bool ok = false;      // drawn this frame: projected centre below
    float nx = 0.f, ny = 0.f;
};
// The "?" box's neighbours (1,1) / (2,1): the game's order seen 2026-11-25 (log "neighbour tiles are portrait draws
// 17 / 2"), checked again by LearnTileOrder once the sphere lands. The Abyss cells' are learned the same way.
ExtraTile g_tiles[4] = {
    {vsel::kRandomX, vsel::kRandomY, vsel::kRandomX + 1, vsel::kRandomX + 2, -1, {17, 2}, true},
    {vsel::kBossCells[0][0], vsel::kBossCells[0][1], 1, 2, 0, {-1, -1}, false},
    {vsel::kBossCells[1][0], vsel::kBossCells[1][1], 1, 2, 1, {-1, -1}, false},
    {vsel::kBossCells[2][0], vsel::kBossCells[2][1], 6, 5, 2, {-1, -1}, false},
};
void* g_randObj[4] = {};   // texture objects already holding the art (one per Simultaneous match's table)
void* g_bossObj[4] = {};
bool g_randOrderLogged = false;

void Mul4(const float* a, const float* b, float* o) {   // o = a * b (row-major 4x4)
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0.f;
            for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
            r[i * 4 + j] = s;
        }
    memcpy(o, r, sizeof(r));
}
bool InvAffine(const float* m, float* o) {   // inverse of [R 0; t 1] (row vectors)
    const float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
    const float A = e * i - f * h, B = -(d * i - f * g), C = d * h - e * g;
    const float det = a * A + b * B + c * C;
    if (std::fabs(det) < 1e-8f) return false;
    const float inv[9] = {A / det, -(b * i - c * h) / det, (b * f - c * e) / det,
                          B / det, (a * i - c * g) / det, -(a * f - c * d) / det,
                          C / det, -(a * h - b * g) / det, (a * e - b * d) / det};
    memset(o, 0, 16 * sizeof(float));
    for (int r = 0; r < 3; r++) for (int k = 0; k < 3; k++) o[r * 4 + k] = inv[r * 3 + k];
    for (int k = 0; k < 3; k++) o[12 + k] = -(m[12] * inv[k] + m[13] * inv[3 + k] + m[14] * inv[6 + k]);
    o[15] = 1.f;
    return true;
}
// Undoes the game's own hover pose on a tile matrix (as FixHover does) so the step between tiles is clean.
void Unhover(float* m) {
    float len = std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    if (len <= 1.01f || !g_settle.settled) return;
    float a = (len - 1.f) / kHoverScale;
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) m[r * 4 + c] /= len;
    const float mx = m[12] - g_sphereX;
    float sx = mx > 1.f ? 1.f : mx < -1.f ? -1.f : 0.f;
    m[12] -= sx * kHoverPushX * a;
    m[14] -= kHoverPushZ * a;
}

// This frame's portrait matrices in draw order (CaptureTiles).
float g_allM[80][16];
int g_allN = 0;
// Landed sphere: find each extra tile's two row neighbours among this frame's portraits (hover-normalised) and
// remember their draw numbers (once per game run).
void LearnTileOrder() {
    if (!g_settle.settled || g_randOrderLogged || g_allN <= 2) return;
    int cellOf[80][2];
    std::string order;
    for (int k = 0; k < g_allN; k++) {
        float m[16];
        memcpy(m, g_allM[k], sizeof(m));
        Unhover(m);
        int x, y;
        cellOf[k][0] = cellOf[k][1] = -1;
        if (!TileCell(m, &x, &y)) { order += " ?"; continue; }
        cellOf[k][0] = x; cellOf[k][1] = y;
        char c[16];
        snprintf(c, sizeof(c), " %d%d", x, y);
        order += c;
    }
    g_randOrderLogged = true;
    std::string found;
    for (ExtraTile& t : g_tiles) {
        int o1 = -1, o2 = -1;
        for (int k = 0; k < g_allN; k++) {
            if (cellOf[k][0] == t.n1x && cellOf[k][1] == t.y) o1 = k;
            if (cellOf[k][0] == t.n2x && cellOf[k][1] == t.y) o2 = k;
        }
        if (o1 >= 0 && o2 >= 0) {
            if (o1 != t.ord[0] || o2 != t.ord[1]) t.rt.have1 = t.rt.have2 = t.rt.haveF = false;   // used old numbers
            t.ord[0] = o1; t.ord[1] = o2;
            t.known = true;
        }
        found += " (" + std::to_string(t.x) + "," + std::to_string(t.y) + "): " + std::to_string(o1) + "/" + std::to_string(o2);
    }
    if (g_log) {
        std::string s = "selui: extra tiles: neighbour portrait draws" + found + "; order (xy):" + order;
        g_log(s.substr(0, 1000).c_str());
    }
}

// Before FixHover changes this frame's tile matrices: each extra tile's two neighbour portraits / neighbour's frame.
void CaptureTiles() {
    for (ExtraTile& t : g_tiles) t.rt.have1 = t.rt.have2 = t.rt.haveF = false;
    if (!vsel::InSelect()) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        const float* proj = nullptr; const float* model = nullptr;
        int st[10] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
        int np = 0, nf = 0;
        g_allN = 0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            const uint32_t kind = h[0], size = h[1], tex = h[3] & 0xFFFF;
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (kind == 4 && size == 0x80) proj = d;
            else if (kind == 7 && size == 0x40) model = d;
            else if (kind < 10 && size == 4) st[kind] = *reinterpret_cast<int*>(d);
            else if (kind == 0x2001 && size == 0xF0 && h[2] == 6 && tex == 0x81B && model && proj) {
                if (g_allN < 80) memcpy(g_allM[g_allN++], model, sizeof(g_allM[0]));
                for (ExtraTile& t : g_tiles) {
                    if (np == t.ord[0]) {
                        memcpy(t.rt.m1, model, sizeof(t.rt.m1));
                        memcpy(t.rt.pv, d, sizeof(t.rt.pv));
                        memcpy(t.rt.proj, proj, sizeof(t.rt.proj));
                        memcpy(t.rt.st, st, sizeof(st));
                        t.rt.have1 = true;
                    } else if (np == t.ord[1]) {
                        memcpy(t.rt.m2, model, sizeof(t.rt.m2));
                        t.rt.have2 = true;
                    }
                }
                np++;
            } else if (kind == 0x2000 && size == 0x190 && h[2] == 10 && tex == 0x819 && model) {
                for (ExtraTile& t : g_tiles)
                    if (nf == t.ord[0]) {
                        memcpy(t.rt.f1, model, sizeof(t.rt.f1));
                        memcpy(t.rt.fv, d, sizeof(t.rt.fv));
                        memcpy(t.rt.fst, st, sizeof(st));
                        t.rt.frameTex = h[3] & 0xFFFF;
                        t.rt.haveF = true;
                    }
                nf++;
            }
            p += size + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        for (ExtraTile& t : g_tiles) t.rt.have1 = t.rt.have2 = t.rt.haveF = false;
        g_allN = 0;
    }
    LearnTileOrder();
}

// The "?" art: dark purple tile, gold "?" (5x7 glyph, 7 px per dot) with a drop shadow.
uint32_t RandomTex() {
    void* obj = gfx::EngineTexture(kRandTex);
    for (void* o : g_randObj) if (obj && obj == o) return kRandTex;
    if (!obj) obj = gfx::CreateTexture(kRandTex, 64, 64);
    if (!obj) return 0;
    gfx::Image img;
    img.width = img.height = 64;
    img.px.resize(64 * 64);
    auto abgr = [](uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | b << 16 | g << 8 | r; };
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float t = y / 63.f;   // top-down: lighter at the top
            img.px[size_t(63 - y) * 64 + x] = abgr(uint32_t(0x5C - 0x28 * t), uint32_t(0x40 - 0x1C * t), uint32_t(0x98 - 0x40 * t));
        }
    const GlyphDef* g = Glyph('?');
    auto dot = [&](int gx, int gy, int ox, int oy, uint32_t c) {
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 7; x++) {
                int px = 14 + ox + gx * 7 + x, py = 7 + oy + gy * 7 + y;
                if (px >= 0 && px < 64 && py >= 0 && py < 64) img.px[size_t(63 - py) * 64 + px] = c;
            }
    };
    if (g)
        for (int pass = 0; pass < 2; pass++)
            for (int r = 0; r < 7; r++)
                for (int c = 0; c < 5; c++)
                    if (g->r[r][c] == 'X') dot(c, r, pass ? 0 : 3, pass ? 0 : 3, pass ? abgr(0xFF, 0xE0, 0x8A) : abgr(0x14, 0x0C, 0x24));
    if (!gfx::Write(obj, img)) return 0;
    static int next = 0;
    g_randObj[next++ & 3] = obj;
    return kRandTex;
}

// The Abyss faces: the forms' VERSUS art (artrep::BossFaceRgba, 128x128) halved into quadrant q = form, with the
// form number (gold, drop shadow) in the lower right corner. Rows bottom-up like the game's textures.
uint32_t BossTex() {
    void* obj = gfx::EngineTexture(kBossTex);
    for (void* o : g_bossObj) if (obj && obj == o) return kBossTex;
    std::vector<uint32_t> face;
    if (!artrep::BossFaceRgba(0x18, &face) || face.size() != 128 * 128) return 0;
    if (!obj) obj = gfx::CreateTexture(kBossTex, 128, 128);
    if (!obj) return 0;
    gfx::Image img;
    img.width = img.height = 128;
    img.px.assign(128 * 128, 0xFF201020u);
    auto abgr = [](uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | b << 16 | g << 8 | r; };
    for (int q = 0; q < 3; q++) {
        const int c0 = (q & 1) * 64, r0 = (q >> 1) * 64;   // quadrant in storage (columns, rows bottom-up)
        std::vector<uint32_t> own;   // Abyss 2 / 3: the face cropped from the winner art (TheSplitScreenGuy 2026-12-14)
        if (q > 0 && artrep::BossTileFace(0x18 + q, &own)) {
            for (int y = 0; y < 64; y++)
                for (int x = 0; x < 64; x++) img.px[size_t(r0 + 63 - y) * 128 + c0 + x] = own[size_t(y) * 64 + x] | 0xFF000000u;
        } else
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) {
                uint32_t acc[4] = {};
                for (int k = 0; k < 4; k++) {
                    uint32_t c = face[size_t(y * 2 + (k >> 1)) * 128 + x * 2 + (k & 1)];
                    for (int j = 0; j < 4; j++) acc[j] += (c >> (8 * j)) & 0xFF;
                }
                img.px[size_t(r0 + y) * 128 + c0 + x] = abgr(acc[0] / 4, acc[1] / 4, acc[2] / 4);
            }
        const GlyphDef* g = Glyph(char('1' + q));
        for (int pass = 0; pass < 2 && g; pass++)
            for (int gr = 0; gr < 7; gr++)
                for (int gc = 0; gc < 5; gc++) {
                    if (g->r[gr][gc] != 'X') continue;
                    for (int y = 0; y < 3; y++)
                        for (int x = 0; x < 3; x++) {
                            int px = 44 + gc * 3 + x + (pass ? 0 : 1), py = 36 + gr * 3 + y + (pass ? 0 : 1);   // top-down in the quadrant
                            if (px < 64 && py < 64)
                                img.px[size_t(r0 + 63 - py) * 128 + c0 + px] = pass ? abgr(0xFF, 0xE0, 0x8A) : abgr(0x14, 0x0C, 0x24);
                        }
                }
    }
    if (!gfx::Write(obj, img)) return 0;
    static int next = 0;
    g_bossObj[next++ & 3] = obj;
    return kBossTex;
}

void DrawTile(ExtraTile& t) {
    t.ok = false;
    if (!t.known || !t.rt.have1 || !t.rt.have2) return;
    const RandTile& rt = t.rt;
    float m1[16], m2[16], inv2[16], dm[16], m0[16];
    memcpy(m1, rt.m1, sizeof(m1));
    memcpy(m2, rt.m2, sizeof(m2));
    Unhover(m1);
    Unhover(m2);
    if (!InvAffine(m2, inv2)) return;
    Mul4(inv2, m1, dm);
    Mul4(m1, dm, m0);
    const uint32_t tex = t.boss < 0 ? RandomTex() : BossTex();
    if (!tex) return;
    // UV window of the tile's art in its texture.
    float ua = 0.f, ub = 1.f, va = 0.f, vb = 1.f;
    if (t.boss >= 0) { ua = (t.boss & 1) * 0.5f; ub = ua + 0.5f; va = (t.boss >> 1) * 0.5f; vb = va + 0.5f; }
    // Hover (a cursor on the tile): the eased pop of FixHover's tiles.
    const float hv = g_hov[t.y][t.x];
    const float pose = 1.f + kHoverScale * hv + kHoverPop * std::sin(3.14159265f * hv);
    // Portrait quad: the copied vertices with the tile's art (UVs from the copy's own UV range).
    float v[60];
    memcpy(v, rt.pv, sizeof(v));
    float u0 = 1e9f, u1 = -1e9f, w0 = 1e9f, w1 = -1e9f, cx = 0.f, cy = 0.f;
    for (int i = 0; i < 6; i++) {
        u0 = (std::min)(u0, v[i * 10 + 6]); u1 = (std::max)(u1, v[i * 10 + 6]);
        w0 = (std::min)(w0, v[i * 10 + 7]); w1 = (std::max)(w1, v[i * 10 + 7]);
        cx += v[i * 10 + 0] / 6.f; cy += v[i * 10 + 1] / 6.f;
    }
    if (u1 - u0 < 1e-6f || w1 - w0 < 1e-6f) return;
    const uint32_t g8 = static_cast<uint32_t>(0xB2 + (0xFF - 0xB2) * hv + 0.5f);
    const uint32_t col = 0xFF000000u | (g8 << 16) | (g8 << 8) | g8;
    for (int i = 0; i < 6; i++) {
        v[i * 10 + 6] = ua + (v[i * 10 + 6] - u0) / (u1 - u0) * (ub - ua);
        v[i * 10 + 7] = va + (v[i * 10 + 7] - w0) / (w1 - w0) * (vb - va);
        memcpy(&v[i * 10 + 8], &col, 4);
    }
    float mp[16];
    memcpy(mp, m0, sizeof(mp));
    if (hv > 0.f) HoverPose(mp, pose);
    for (int k : {1, 2, 8, 9}) if (rt.st[k] >= 0) overlay::RawState(uint32_t(k), &rt.st[k], 4);
    overlay::RawState(4, rt.proj, sizeof(rt.proj));
    overlay::RawState(7, mp, sizeof(mp));
    overlay::RawDraw(0x2001, v, 0x28, 6, tex);
    // Frame: the neighbour frame's step applied the same way.
    if (rt.haveF) {
        float f1[16], f0[16];
        memcpy(f1, rt.f1, sizeof(f1));
        Unhover(f1);
        Mul4(f1, dm, f0);
        if (hv > 0.f) HoverPose(f0, pose);
        for (int k : {1, 2, 8, 9}) if (rt.fst[k] >= 0) overlay::RawState(uint32_t(k), &rt.fst[k], 4);
        overlay::RawState(7, f0, sizeof(f0));
        overlay::RawDraw(0x2000, rt.fv, 0x28, 10, rt.frameTex);
    }
    // Its centre on screen, for the cursors on it (CellCentre).
    {
        const float* proj = rt.proj;
        const float* view = rt.proj + 16;
        float pt[4] = {cx, cy, 0.f, 1.f}, a[4], b[4], c[4];
        for (int j = 0; j < 4; j++) a[j] = pt[0] * m0[j] + pt[1] * m0[4 + j] + pt[2] * m0[8 + j] + pt[3] * m0[12 + j];
        for (int j = 0; j < 4; j++) b[j] = a[0] * view[j] + a[1] * view[4 + j] + a[2] * view[8 + j] + a[3] * view[12 + j];
        for (int j = 0; j < 4; j++) c[j] = b[0] * proj[j] + b[1] * proj[4 + j] + b[2] * proj[8 + j] + b[3] * proj[12 + j];
        if (std::fabs(c[3]) > 1e-5f) { t.nx = c[0] / c[3]; t.ny = c[1] / c[3]; t.ok = true; }
    }
    RestoreEndState();
}

bool ExtraTileCentre(int x, int y, float* nx, float* ny) {
    for (const ExtraTile& t : g_tiles)
        if (t.x == x && t.y == y && t.ok) { *nx = t.nx; *ny = t.ny; return true; }
    return false;
}

void DrawExtraTiles() {
    const bool boss = vsel::BossCellsOn();
    for (ExtraTile& t : g_tiles) {
        if (t.boss >= 0 && !boss) { t.ok = false; continue; }
        DrawTile(t);
    }
}

// ---- Party Edition Arcade: the select camera centred (TheSplitScreenGuy 2026-12-19) ----------------------------------------
// With one side playing, the arcade's character select uses a camera panned / turned to one side, so the sphere sits
// right of centre and its right columns are cut off (the mod's cursors follow it: they are placed from the same
// matrices). Versus (both sides) looks at the sphere straight on. Every perspective camera of the frame (cmd 4:
// projection then view, row vectors) is changed before anything reads it: the turn around the vertical axis is undone
// (rotating the world about the sphere's centre, world (0, 190, 0)), the camera slides sideways until the centre is
// straight ahead, and an off-centre projection is squared up, so the sphere's centre lands in the middle of the
// screen. Run before ScanRings, so the mod's rings, cursors and tiles take the centred camera too. A frame already
// centred is left as it is (nothing to undo), so a second pass changes nothing.
bool g_arcCam = false;
void SetArcadeCamera(bool on) { g_arcCam = on; }
void SetArcadeTeam(int heroes) { g_arcTeam = heroes; }
void CamMul(const float* a, const float* b, float* out) {   // out = a * b (row vectors: p * a * b)
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(out, r, sizeof(r));
}
void CentreArcadeCamera() {
    static bool wasOn = false;
    static int logged = 0;
    if (!g_arcCam) { wasOn = false; return; }
    if (!wasOn) { wasOn = true; logged = 0; }
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        const int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        const float S[4] = {0.f, 190.f, 0.f, 1.f};   // the sphere's centre
        // The sphere's camera: the one in force at the first sphere portrait (0x2001, texture 0x81B). Only cameras
        // equal to it are changed (the backdrop or other 3D pieces may have their own).
        float ref[32];
        bool haveRef = false;
        {
            uint8_t* q = p;
            const float* cam = nullptr;
            for (int i = 0; i < n && !haveRef; i++) {
                auto* h = reinterpret_cast<uint32_t*>(q);
                auto* d = reinterpret_cast<float*>(q + 0x18);
                if (h[0] == 4 && h[1] == 0x80) cam = d;
                else if (h[0] == 0x2001 && (h[3] & 0xFFFF) == 0x81B && cam) { memcpy(ref, cam, sizeof(ref)); haveRef = true; }
                q += h[1] + 0x18;
            }
        }
        if (!haveRef || std::fabs(ref[11]) < 1e-4f || std::fabs(ref[15]) > 1e-4f) return;   // (perspective only)
        float fix[32];
        memcpy(fix, ref, sizeof(fix));
        float yaw = 0.f, sx = 0.f, ndc = 0.f;
        {
            float* proj = fix;
            float* view = fix + 16;
            // 1. the turn about the vertical axis: the view's x axis in world space (view[0], view[4], view[8]) loses its z
            const float r = std::sqrt(view[0] * view[0] + view[8] * view[8]);
            yaw = r > 1e-6f ? std::atan2(-view[8], view[0]) : 0.f;
            if (std::fabs(yaw) > 1e-5f) {
                const float c = std::cos(yaw), s = std::sin(yaw);
                const float tN[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -S[0], -S[1], -S[2], 1};
                const float rot[16] = {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, 0, 0, 0, 1};
                const float tP[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, S[0], S[1], S[2], 1};
                float w[16];
                CamMul(tN, rot, w);
                CamMul(w, tP, w);
                CamMul(w, view, view);
            }
            // 2. sideways: the centre straight ahead (view-space x = 0)
            sx = S[0] * view[0] + S[1] * view[4] + S[2] * view[8] + view[12];
            view[12] -= sx;
            // 3. an off-centre projection: the centre in the middle of the screen
            float b[4], cc[4];
            for (int j = 0; j < 4; j++) b[j] = S[0] * view[j] + S[1] * view[4 + j] + S[2] * view[8 + j] + S[3] * view[12 + j];
            for (int j = 0; j < 4; j++) cc[j] = b[0] * proj[j] + b[1] * proj[4 + j] + b[2] * proj[8 + j] + b[3] * proj[12 + j];
            ndc = std::fabs(cc[3]) > 1e-5f ? cc[0] / cc[3] : 0.f;
            if (std::fabs(ndc) > 1e-4f && std::fabs(ndc) < 2.f)
                for (int k = 0; k < 4; k++) proj[k * 4] -= ndc * proj[k * 4 + 3];
            else ndc = 0.f;
        }
        if (std::fabs(yaw) < 1e-5f && std::fabs(sx) < 1e-3f && ndc == 0.f) return;   // centred already
        int fixedN = 0;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            const uint32_t size = h[1];
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 4 && size == 0x80 && memcmp(d, ref, sizeof(ref)) == 0) { memcpy(d, fix, sizeof(fix)); fixedN++; }
            p += size + 0x18;
        }
        if (fixedN && logged < 3 && g_log) {
            logged++;
            char buf[160];
            snprintf(buf, sizeof(buf), "selui: arcade select camera centred (%d cameras; turn %.2f deg, slide %.1f, screen shift %.3f)",
                     fixedN, yaw * 57.29578f, sx, ndc);
            g_log(buf);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// The sphere's middle this frame: halfway between the outermost portraits of the four full rows (8 columns, 36 units
// apart). Only taken from a landed sphere (the rows are 7 x 36 wide); until then the last value stays. Run before
// anything asks TileCell.
void FindSphereShift() {
    static bool logged = false;
    if (!vsel::InSelect()) { g_sphereX = 0.f; logged = false; return; }
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    float lo = 1e9f, hi = -1e9f;
    int cnt = 0;
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        const int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        const float* model = nullptr;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            if (h[0] == 7 && h[1] == 0x40) model = d;
            else if (h[0] == 0x2001 && h[1] == 0xF0 && h[2] == 6 && (h[3] & 0xFFFF) == 0x81B && model) {
                for (int r = 2; r < 6; r++)
                    if (std::fabs(model[13] - kTileRowY[r]) < 6.f) {
                        lo = (std::min)(lo, model[12]); hi = (std::max)(hi, model[12]);
                        cnt++;
                    }
            }
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    if (cnt < 28 || std::fabs(hi - lo - 252.f) > 10.f) return;
    const float x = (lo + hi) / 2.f;
    g_sphereX = std::fabs(x) < 5.f ? 0.f : x;   // (Versus: 0, give or take the hovered tile's push)
    if (!logged && g_log) {
        logged = true;
        char buf[120];
        snprintf(buf, sizeof(buf), "selui: sphere middle at x %.1f (%d portraits, %.1f wide) = %.2f columns", x, cnt, hi - lo, x / 36.f);
        g_log(buf);
    }
}

// Arcade: the mod's flat cursors sit at the Versus grid table (CellCentre). The TheSplitScreenGuy saw them still shifted left after
// the camera fix (2026-12-19: leftmost cursor off the sphere, rightmost only at its middle), so the table is fitted
// to the portraits' real screen spots each frame: every sphere portrait (0x2001, 6 vertices, tex 0x81B) gives its
// cell (TileCell) and its centre (the model's origin through the camera in force: view, then projection, row
// vectors). A least-squares line per axis (table NDC -> drawn NDC) moves and scales the whole grid of cursors.
// Versus keeps the table as it is (no fit).
void FitArcadeCells() {
    static int logged = 0, loggedVs = 0;
    static bool wasOn = false;
    g_cellFitOk = g_cellFitOk && g_arcCam;
    if (!g_arcCam) wasOn = false;
    else if (!wasOn) { wasOn = true; logged = 0; }
    // Outside Arcade the fit is only measured and logged once (how well the table matches Versus), never applied.
    if (!g_arcCam && (loggedVs >= 1 || !vsel::InSelect() || !g_settle.settled)) return;
    uintptr_t app = *reinterpret_cast<uintptr_t*>(game::kAppPtr);
    if (!app) return;
    double sx = 0, sxx = 0, sxp = 0, sp = 0, sy = 0, syy = 0, syq = 0, sq = 0;
    int cnt = 0;
    bool seen[8][8] = {};
    __try {
        auto* p = *reinterpret_cast<uint8_t**>(app + 0xDBD08);
        const int n = *reinterpret_cast<int*>(app + 0xDBD2C);
        const float* cam = nullptr; const float* model = nullptr;
        for (int i = 0; i < n; i++) {
            auto* h = reinterpret_cast<uint32_t*>(p);
            auto* d = reinterpret_cast<float*>(p + 0x18);
            int cx, cy;
            if (h[0] == 4 && h[1] == 0x80) cam = d;
            else if (h[0] == 7 && h[1] == 0x40) model = d;
            else if (h[0] == 0x2001 && h[1] == 0xF0 && h[2] == 6 && (h[3] & 0xFFFF) == 0x81B && cam && model &&
                     TileCell(model, &cx, &cy)) {
                const float* proj = cam;
                const float* view = cam + 16;
                float l[3] = {0.f, 0.f, 0.f};   // the portrait's own centre (its 6 vertices, 10 floats each)
                for (int v = 0; v < 6; v++)
                    for (int k = 0; k < 3; k++) l[k] += d[v * 10 + k] / 6.f;
                float w[4];
                for (int k = 0; k < 3; k++) w[k] = l[0] * model[k] + l[1] * model[4 + k] + l[2] * model[8 + k] + model[12 + k];
                w[3] = 1.f;
                float b[4], c[4];
                for (int j = 0; j < 4; j++) b[j] = w[0] * view[j] + w[1] * view[4 + j] + w[2] * view[8 + j] + w[3] * view[12 + j];
                for (int j = 0; j < 4; j++) c[j] = b[0] * proj[j] + b[1] * proj[4 + j] + b[2] * proj[8 + j] + b[3] * proj[12 + j];
                if (std::fabs(c[3]) > 1e-5f) {
                    const float tx = PxToNdcX(kCx + (kColPx[cx] - kCx) * kRowSqueeze[cy]), ty = PxToNdcY(kRowPx[cy]);
                    const float px = c[0] / c[3], py = c[1] / c[3];
                    if (g_arcCam) { seen[cy][cx] = true; g_cellPos[cy][cx][0] = px; g_cellPos[cy][cx][1] = py; }
                    sx += tx; sxx += double(tx) * tx; sxp += double(tx) * px; sp += px;
                    sy += ty; syy += double(ty) * ty; syq += double(ty) * py; sq += py;
                    cnt++;
                }
            }
            p += h[1] + 0x18;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;   // keep last frame's fit
    }
    if (cnt < 8) return;   // (fly-in / no sphere this frame: keep the last fit)
    const double vx = sxx - sx * sx / cnt, vy = syy - sy * sy / cnt;
    if (vx < 1e-6 || vy < 1e-6) return;
    const float a = float((sxp - sx * sp / cnt) / vx), c = float((syq - sy * sq / cnt) / vy);
    if (a < 0.4f || a > 2.5f || c < 0.4f || c > 2.5f) return;   // nonsense: leave the cursors as they are
    if (!g_arcCam) {
        loggedVs++;
        if (g_log) {
            char buf[160];
            snprintf(buf, sizeof(buf), "selui: versus grid table vs portraits (%d): x %.3f*nx%+.3f, y %.3f*ny%+.3f (not applied)",
                     cnt, a, (sp - a * sx) / cnt, c, (sq - c * sy) / cnt);
            g_log(buf);
        }
        return;
    }
    g_cellFit[0] = a; g_cellFit[1] = float((sp - a * sx) / cnt);
    g_cellFit[2] = c; g_cellFit[3] = float((sq - c * sy) / cnt);
    g_cellFitOk = true;
    memcpy(g_cellPosOk, seen, sizeof(seen));
    if (logged < 3 && g_log && (g_frame % 60) == 0) {
        logged++;
        char buf[160];
        snprintf(buf, sizeof(buf), "selui: arcade cursors fitted to %d portraits (x %.3f*nx%+.3f, y %.3f*ny%+.3f)",
                 cnt, g_cellFit[0], g_cellFit[1], g_cellFit[2], g_cellFit[3]);
        g_log(buf);
    }
}

void Draw() {
    g_frame++;
    CentreArcadeCamera();   // Arcade: the Versus camera (before anything reads the frame's matrices)
    FindSphereShift();      // where the sphere stands (Arcade: two columns to the right)
    FitArcadeCells();       // Arcade: the cursors' grid follows the portraits as drawn
    ScanRings();  // also cuts the game's own P1/P2 rings
    FixHeroCards();
    FixVersusHexes();
    DetectWinnerScreen();
    FixAbyssWinner();
    FixWinnerScreen();
    FixAssistArrows();
    bool any = false, anyActive = false;
    vsel::View views[6] = {};
    for (int p = 0; p < 6; p++) {
        views[p] = vsel::Get(p);
        // A slot a teammate will steer later (one player picking 2-3 fighters) shows nothing until then.
        if (views[p].waiting) views[p].active = false;
        any |= views[p].active && !views[p].fed;
        anyActive |= views[p].active;
    }
    CaptureTiles();    // the tiles next to the "?" box / Abyss cells, before FixHover poses them
    FixHover(views);   // the sphere's hovered portraits follow the visible cursors
    DrawExtraTiles();  // "?" box + Abyss cells as sphere tiles (also during the fly-in)
    for (int s = 0; s < 2; s++) {   // taunt start: the frame the team's picks were all entered
        bool done = vsel::TeamPhase(s) == vsel::Phase::Done;
        if (done && g_doneFrame[s] < 0) g_doneFrame[s] = int(g_frame);
        if (!done) g_doneFrame[s] = -1;
    }
    for (int p = 0; p < 6; p++) g_headOk[p] = false;
    // Order (overlays have no depth against each other): 3D tag rings, then the standing previews (so a
    // full ring crossing the sphere passes behind the other team's characters - TheSplitScreenGuy 2026-11-20), the
    // colour panels, and the flat 2D cursor parts on top. Rings / cursors wait for the fly-in to settle.
    const bool cursors = any && g_settle.settled;
    if (cursors) DrawTagRings(views);
    // Cursors that already picked (tag + "OK" + ring stay on the cell) go under the standing previews too (user
    // 2026-12-14: a pick on a bottom-left / bottom-right cell sat on top of the characters); the cursor still moving
    // stays on top (below).
    if (cursors) {
        RestoreEndState();
        overlay::SetZ(0.0f);
        for (int p = 0; p < 6; p++)
            if (views[p].active && !views[p].fed && views[p].state != vsel::State::Browse) DrawCursor(p, views[p]);
        RestoreEndState();
    }
    // Standing previews also wait for the fly-in: on a repeat select (e.g. after leaving a match) the game
    // already issues its preview draw during the fly-in (not visible itself), and the party previews,
    // placed from it, stood in the corners from the first frame (TheSplitScreenGuy 2026-11-20). In a first select the
    // game shows them as the sphere lands, which is when this lets them in.
    if (anyActive && g_settle.settled) DrawPreviews(views);
    if (selgame::BossClash() && g_settle.settled && g_headOk[selgame::kBossRec]) {   // over the boss's character; at its feet while the skin list is up
        const bool list = vsel::TeamPhase(selgame::kBossRec % 2) == vsel::Phase::Colors;
        if (g_idleSide[selgame::kBossRec % 2]) {   // nobody steers the boss yet: also on the game's own 2P cursor
            const uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
            const int gx = st ? *reinterpret_cast<uint8_t*>(st + game::kCursorX + selgame::kBossRec % 2) : 255, gy = st ? *reinterpret_cast<uint8_t*>(st + game::kCursorY + selgame::kBossRec % 2) : 255;
            float nx, ny;
            if (gx < game::kGridW && gy < game::kGridH) { CellCentre(gx, gy, &nx, &ny); DrawBossMark(nx, ny + NdcH(70.f), 3.f); }
        }
        RestoreEndState();
        overlay::SetZ(0.0f);
        DrawBossMark(g_headX[selgame::kBossRec], list ? -0.82f : g_headY[selgame::kBossRec] + 0.02f, 5.f);
    }
    // Simultaneous cells 2 / 3 waiting for cell 1's stage: their plate goes under the skin panels.
    if (g_settle.settled) {
        RestoreEndState();
        overlay::SetZ(0.0f);
        stageui::DrawWaiting(g_panelBoost);
    }
    // Colour phase: palette grids above each character (2D, after the 3D previews).
    if (vsel::TeamPhase(0) == vsel::Phase::Colors || vsel::TeamPhase(1) == vsel::Phase::Colors) {
        RestoreEndState();
        overlay::SetZ(0.0f);
        for (int p = 0; p < 6; p++)
            if (views[p].active && vsel::TeamPhase(p % 2) == vsel::Phase::Colors) DrawColorPanel(p, views[p]);
    }
    if (!cursors) {
        if (anyActive) RestoreEndState();
        if (g_settle.settled) {   // presets panel / save prompt (also after every pick is entered)
            RestoreEndState();
            overlay::SetZ(0.0f);
            presetui::Draw(g_panelBoost);
            stageui::Draw(g_panelBoost);
        }
        return;
    }
    RestoreEndState();
    overlay::SetZ(0.0f);
    for (int p = 0; p < 6; p++)
        if (views[p].active && !views[p].fed && views[p].state == vsel::State::Browse) DrawCursor(p, views[p]);
    presetui::Draw(g_panelBoost);   // presets panel over the cursors
    stageui::Draw(g_panelBoost);    // stage selector over everything
}

// 3D tag rings of every visible cursor. Players on the same cell share one ring whose tags cycle through
// them in player order ("1P 3P 5P ..."); if a real cursor is among them, the game's own ring carries the
// labels.
void DrawTagRings(const vsel::View* views) {
    struct Member { int player, x, y; bool real; int side; };
    Member ms[8];
    int n = 0;
    uintptr_t st = *reinterpret_cast<uintptr_t*>(game::kStatePtr);
    for (int s = 0; s < 2 && st; s++)
        if (!vsel::Managed(s) && !g_side[s].hdrs.empty())   // a visible real cursor (unmanaged side)
            ms[n++] = {cursor::Actor(s), *reinterpret_cast<uint8_t*>(st + game::kCursorX + s),
                       *reinterpret_cast<uint8_t*>(st + game::kCursorY + s), true, s};
    for (int p = 0; p < 6; p++)
        if (views[p].active && !views[p].fed) ms[n++] = {p, views[p].x, views[p].y, false, p % 2};
    bool done[8] = {};
    for (int i = 0; i < n; i++) {
        if (done[i]) continue;
        int members[8], k = 0, realSide = -1;
        for (int j = i; j < n; j++) {
            if (done[j] || ms[j].x != ms[i].x || ms[j].y != ms[i].y) continue;
            done[j] = true;
            if (ms[j].real && realSide < 0) realSide = ms[j].side;
            bool dup = false;
            for (int q = 0; q < k; q++) dup |= members[q] == ms[j].player;
            if (!dup) members[k++] = ms[j].player;
        }
        for (int a = 0; a < k; a++)       // sort by player number
            for (int b = a + 1; b < k; b++)
                if (members[b] < members[a]) std::swap(members[a], members[b]);
        if (realSide >= 0) {
            if (k > 1) RelabelGameRing(realSide, members, k);
        } else {
            DrawTagRing(members, k, ms[i].x, ms[i].y);
        }
    }
    RestoreEndState();
}

}  // namespace selui
